import unittest
import hashlib
import io
import tempfile
import zipfile
from pathlib import Path

from loading_chain import base_gpu_window, loading_progress, phase_ranges, summarize, summarize_ranges
import datetime
from vanilla_performance import native_runtime_links, validate_sources
from test_chunk_interactions import InteractionTraceTest


class LoadingChainTest(unittest.TestCase):
    def test_single_pass_ranges_keep_overlaps_native_totals_and_worker_invocations(self):
        frames=[dict(frame=str(f),start_interval_ns=str(ns),wall_ns='10000000',render_thread_cpu_ns='1000000')
                for f,ns in [(1,-1),(2,11000000),(3,12000000)]]
        rows=[dict(frame=str(f),domain=d,stage=s,inclusive_ns=str(i),self_ns=str(own))
              for f,d,s,i,own in [(1,'java','root',10000000,10000000),
                                  (2,'java','root',10000000,10000000),
                                  (2,'0','overlay',5,5),(2,'0','overlay',10,10),
                                  (3,'0','overlay',7,7),(2,'1','worker',4000000,4000000),
                                  (2,'1','worker',6000000,6000000),(2,'4','queue',8000000,0),
                                  (3,'4','queue',9000000,0),(2,'8','omitted',1,0)]]
        class Once:
            consumed=False
            def __iter__(self):
                if self.consumed:raise AssertionError('Timings must be streamed once')
                self.consumed=True
                yield from rows
        result=summarize_ranges(frames,Once(),[('a',0,2),('b',1,3)])
        self.assertEqual(11,result['a']['intervalMs']['mean'])
        self.assertEqual(11.5,result['b']['intervalMs']['mean'])
        self.assertAlmostEqual(.0000075,result['a']['stagesMs']['0/overlay']['mean'])
        self.assertAlmostEqual(.000011,result['b']['stagesMs']['0/overlay']['mean'])
        self.assertEqual(5,result['b']['stagesMs']['java/root']['mean'])
        self.assertEqual(8.5,result['b']['stagesMs']['4/queue']['mean'])
        self.assertEqual(2,result['a']['workerInvocationsMs']['1/worker']['samples'])
        self.assertEqual(10,result['a']['workerInvocationsMs']['1/worker']['accumulatedMs'])
        self.assertNotIn('8/omitted',result['a']['stagesMs'])

    def test_native_runtime_links_share_only_byte_identical_resources(self):
        core = b'expected-core'
        auxiliary = b'expected-sdk'
        index = (f'{hashlib.sha256(core).hexdigest()}  core.dll\n'
                 f'{hashlib.sha256(auxiliary).hexdigest()}  sdk.dll\n').encode()
        with tempfile.TemporaryDirectory() as directory, zipfile.ZipFile(io.BytesIO(), 'w') as bundle:
            root = Path(directory).resolve()
            (root/'core.dll').write_bytes(core)
            (root/'sdk.dll').write_bytes(b'different-sdk')
            bundle.writestr('META-INF/radiance/runtime.index', index)
            bundle.writestr('core.dll', core)
            bundle.writestr('sdk.dll', auxiliary)
            identity, links = native_runtime_links(bundle, root)
            self.assertEqual(hashlib.sha256(index).hexdigest(), identity)
            self.assertEqual({'core.dll'}, set(links))
            self.assertEqual(len(core), links['core.dll']['bytes'])

    def test_batch_gpu_peak_remains_a_maximum_across_intervals(self):
        observations = [
            dict(phase='loading', elapsed_ns=1_000_000_000, disk_loads=2, new_server_chunks=0,
                 client_columns=2, state={'chunk.native':
                     'batch_gpu_samples=3; batch_gpu_peak_ns=3000000; batch_gpu_over_2ms=1'}),
            dict(phase='loading', elapsed_ns=2_000_000_000, disk_loads=2, new_server_chunks=0,
                 client_columns=2, state={'chunk.native':
                     'batch_gpu_samples=2; batch_gpu_peak_ns=2200000; batch_gpu_over_2ms=1'}),
        ]
        totals = loading_progress(observations)['nativeIntervalTotals']
        self.assertEqual(5, totals['batch_gpu_samples'])
        self.assertEqual(2, totals['batch_gpu_over_2ms'])
        self.assertEqual(3_000_000, totals['batch_gpu_peak_ns'])

    def test_resident_blas_samples_do_not_count_as_loading_activity(self):
        observations = [
            dict(phase='loading', elapsed_ns=second * 1_000_000_000,
                 disk_loads=2, new_server_chunks=0, client_columns=2,
                 state={'chunk.native':
                        f'static_blas_count={resident}; build_input_count={arrivals}'})
            for second, resident, arrivals in [(1, 40, 5), (2, 42, 2), (3, 42, 0)]
        ]
        result = loading_progress(observations)
        self.assertEqual({'build_input_count': 7}, result['nativeIntervalTotals'])
        self.assertEqual(dict(first=40, peak=42, latest=42, lastChangedSeconds=2.0),
                         result['nativeResourceSamples']['static_blas_count'])
        self.assertNotIn('static_blas_count', result['lastObservedActivitySeconds'])
        self.assertEqual(2.0, result['lastObservedActivitySeconds']['build_input_count'])

    def test_interaction_camera_window_does_not_erase_initial_quiet(self):
        events=[dict(phase=p,frame=f) for p,f in [('open-world',1),('camera-fixed',2),
            ('quiet-confirmed',10),('interactions-start',20),('quiet-confirmed',30),('normal-stop',80)]]
        ranges,quiet=phase_ranges(events)
        self.assertEqual(10,quiet['frame'])
        self.assertEqual([('entry-and-teleport',1,2),('loading-and-settling',2,10),
                         ('queue-quiet',10,20),('interactions',20,80)],ranges)
    def test_functional_missing_is_explicit_but_performance_and_incompatibility_still_fail(self):
        source = dict(coverage={key:dict(compatible=True,evidence=[]) for key in ('PARTS','STATIC_STATE')})
        self.assertEqual(['BAKED'],validate_sources(source,allow_unobserved=True))
        with self.assertRaises(RuntimeError): validate_sources(source)
        source['coverage']['BAKED'] = dict(compatible=False,evidence=['radiance_probe'])
        with self.assertRaises(RuntimeError): validate_sources(source,allow_unobserved=True)

    def test_only_final_uninterrupted_quiet_window_is_steady(self):
        events=[dict(phase=p,frame=f) for p,f in [('open-world',1),('camera-fixed',2),
            ('quiet-confirmed',10),('quiet-interrupted',20),('quiet-confirmed',30),('normal-stop',40)]]
        ranges,quiet=phase_ranges(events)
        self.assertEqual(30,quiet['frame'])
        self.assertEqual(('queue-quiet',30,40),ranges[-1])
        events.pop(-2)
        ranges,quiet=phase_ranges(events)
        self.assertIsNone(quiet)
        self.assertEqual(2,len(ranges))

    def test_phase_keeps_long_frames_and_gpu_missing_is_not_zero(self):
        frames=[dict(frame=str(f),start_interval_ns=str(ns),wall_ns=str(ns),render_thread_cpu_ns='1000000')
                for f,ns in [(1,1000000),(2,9000000000),(3,1000000)]]
        timing=[dict(frame='2',domain='2',stage='pt',inclusive_ns='4000000',self_ns='4000000')]
        data=summarize(frames,timing,1,3)
        self.assertEqual(9000,data['intervalMs']['max'])
        self.assertEqual(1,data['stagesMs']['2/pt']['samples'])
        self.assertEqual(4,data['stagesMs']['2/pt']['mean'])
        self.assertEqual(2,data['frameCount'])

    def test_route_does_not_mix_initial_quiet_and_returned_quiet(self):
        events=[dict(phase=p,frame=f) for p,f in [('open-world',1),('camera-fixed',2),
            ('quiet-confirmed',10),('route-start',20),('route-finished',40),
            ('quiet-confirmed',50),('quiet-interrupted',60),('quiet-confirmed',70),('normal-stop',80)]]
        ranges,quiet=phase_ranges(events)
        self.assertEqual(70,quiet['frame'])
        self.assertEqual([('entry-and-teleport',1,2),('loading-and-settling',2,10),
            ('queue-quiet',10,20),('streaming-route',20,40),('route-settling',40,70),
            ('post-route-quiet',70,80)],ranges)

    def test_streaming_and_recovery_do_not_overlap_initial_loading_on_timeout(self):
        events=[dict(phase=p,frame=f) for p,f in [('open-world',1),('camera-fixed',2),
            ('route-start',20),('route-finished',40),('normal-stop',80)]]
        ranges,quiet=phase_ranges(events)
        self.assertIsNone(quiet)
        self.assertEqual([('entry-and-teleport',1,2),('loading-and-settling',2,20),
            ('streaming-route',20,40),('route-settling',40,80)],ranges)

    def test_base_gpu_uses_only_complete_buckets_and_weights_completed_frames(self):
        start = datetime.datetime(2026,10,24,14,0,0).astimezone().timestamp()*1000
        log = '\n'.join([
            '[2410月2026 14:00:00.500] window-s=1 metric10-ms=999/999/20',
            '[2410月2026 14:00:02.000] window-s=1 metric10-ms=10/12/4',
            '[2410月2026 14:00:03.000] window-s=1 metric10-ms=20/21/2',
            '[2410月2026 14:00:04.100] window-s=1 metric10-ms=999/999/20'])
        result = base_gpu_window(log,start,start+4000)
        self.assertEqual(6,result['completedFrames'])
        self.assertAlmostEqual(80/6,result['meanMs'])
        self.assertEqual(21,result['maximumMs'])


if __name__=='__main__':
    unittest.main()
