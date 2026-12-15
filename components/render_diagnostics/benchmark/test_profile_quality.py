import gzip
import json
import tempfile
import unittest
import zipfile
from pathlib import Path
from profile_quality import analyze, distribution
from playthrough import (ROUTES, RR_MODE, compare, comparison_input, pacing, pause_report, render_path, rr_pipeline,
                         session_arguments, validate_clips, verify_run, view_delta, view_track)


class PlaythroughTest(unittest.TestCase):
    def test_frame_stalls_clip_both_edges_and_keep_non_gc_safepoints(self):
        frames = [dict(frame=i, startEpochMs=1000 + 20 * i, intervalMs=20, wallMs=12) for i in range(3)]
        windows = dict(turn=dict(slowIntervals=frames))
        log = ('[0.01s][10ms][info][gc] Using G1\n'
               '[1.02s][1024ms][info][safepoint] Safepoint "G1Pause", Total: 7500000 ns\n'
               '[1.04s][1040ms][info][safepoint] Safepoint "ICBufferFull", Total: 1000000 ns\n')
        first, second, last = pause_report(log, windows)['windows']['turn']
        self.assertEqual(first['safepoints'], [dict(reason='G1Pause', overlapMs=3.5)])
        self.assertEqual(second['safepoints'], [dict(reason='G1Pause', overlapMs=4),
                                                dict(reason='ICBufferFull', overlapMs=1)])
        self.assertEqual(last['safepoints'], [])
        for malformed in ('', log * 2, log.replace('Total:', 'Unknown:')):
            with self.assertRaises(ValueError):
                pause_report(malformed, windows)

    def test_compare_actual_camera_independent_of_frame_count_and_yaw_wrap(self):
        def track(x, yaw, delay, count):
            return view_track([dict(camera_x=x, camera_y=4, camera_z=7, camera_yaw=yaw,
                                    camera_pitch=-27, submitted_fov_y=77 if i else 70,
                                    start_interval_ns=(delay if i == 1 else 10**9 // count) if i else -1)
                               for i in range(count + 1)], 1)

        a, b = track(30, 179, 100_000_000, 10), track(34, -179, 52_000_000, 20)
        self.assertEqual(a['fovY'], [70, 77])
        self.assertEqual(view_delta(a, b), dict(maxTimeSkewMs=2, maxBlocks=4, maxYawDegrees=2,
                                                maxPitchDegrees=0, maxFovDegrees=0))
        with self.assertRaisesRegex(ValueError, 'clock'):
            track(20, 0, -1, 20)
        with self.assertRaisesRegex(ValueError, 'Incomplete'):
            view_track([], 1)

    def test_rr_override_preserves_archive_and_other_values(self):
        value = f'    value: {RR_MODE}.balanced\r\n'
        text = f'presetName: render_pipeline.preset.rt_dlss\r\n    type: enum:{RR_MODE}.balanced\r\n{value}'
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp)/'settings.zip'
            for data in (text, text + value, text.replace('rt_dlss', 'rt_nrd_dlss'), text.removesuffix(value)):
                with zipfile.ZipFile(file, 'w') as output:
                    output.writestr('radiance/pipeline.yaml', data)
                original = file.read_bytes()
                if data == text:
                    expected = text.replace(value, f'    value: {RR_MODE}.performance\r\n')
                    self.assertEqual(rr_pipeline(file, 'performance'), expected.encode())
                    self.assertEqual(rr_pipeline(file, 'balanced'), text.encode())
                else:
                    with self.assertRaises(ValueError):
                        rr_pipeline(file, 'performance')
                self.assertEqual(file.read_bytes(), original)

    def test_rr_observation_requires_a_consistent_successful_viewport(self):
        ser = 'SER requested=auto enabled=2\n'
        for source, width, height, mode in [('1485x835', 2560, 1440, 'balanced'),
                                            ('2227x1253', 3840, 2160, 'balanced'),
                                            ('1920x1080', 3840, 2160, 'performance')]:
            modules = {'render_pipeline.module.dlss.name': {RR_MODE: f'{RR_MODE}.{mode}'}}
            view = f'[Streamline] RR viewport=1 input={source} output={width}x{height}\n'
            observed = render_path(ser + view * 2, modules, width, height)
            self.assertEqual((observed['serEnabled'], observed['input']), (2, source))
            desktop = '[Streamline] RR viewport=0 input=1920x1065 output=3840x2130\n'
            ready = 'CITY_COMPARISON world-ready\n'
            self.assertEqual(render_path(ser + desktop + view + ready + view, modules, width, height), observed)
            for log in (ser, view, ser + view + 'DLSS evaluation failed', ser + view + 'SER requested=0 enabled=0',
                        ser + desktop + ready + view, ser + view + ready + desktop + view, ser + desktop + view,
                        ser + desktop + 'DLSS evaluation failed\n' + view + ready + view,
                        ser + view.replace(source, '512x512'), ser + view + view.replace(source, '256x256')):
                with self.assertRaises(ValueError):
                    render_path(log, modules, width, height)

    def test_complete_sliding_seconds_and_exact_cutoffs(self):
        self.assertEqual(pacing([10_000_000] * 120, 10)['worstSecondFrames'], 100)
        self.assertEqual(pacing([10_000_000] * 95 + [200_000_000] + [10_000_000] * 85,
                                10)['worstSecondFrames'], 81)
        self.assertEqual(pacing([1_000_000_001], 10)['worstSecondFrames'], 0)
        self.assertEqual(pacing([20_000_000, 50_000_000, 50_000_001], 10),
                         dict(worstSecondFrames=None, aboveDoubleMedian=2, below30FpsFrames=2, above50Ms=1))

    def test_host_cpu_only_counts_matching_observations(self):
        from memory_diagnostics import busy_percent
        self.assertEqual(busy_percent([{}, {'cpuTimes': [5, 10]}, {'cpuTimes': [7, 20]},
                                       {'cpuTimes': [7, 20]}, {}]), [80.0])

    def test_routes_are_bounded_and_have_no_arbitrary_commands(self):
        groups = json.loads(ROUTES.read_text(encoding='utf8'))
        for clips in groups.values():
            validate_clips(clips)
        hold, turn = groups['city'][:2]
        for invalid in ([], [hold, hold], [turn | {'seconds': 0}], [hold | {'name': '../escape'}],
                        [hold | {'command': 'anything'}], [turn | {'look': [0, 2, float('nan')]}],
                        [turn | {'look': [0, 92, 70]}], [hold | {'start': [0, 12, 4, 56, 1, 29]}],
                        [hold | {'action': 'TURN'}], groups['packs'][1:2], groups['packs'][2:],
                        [hold | {'settleFrames': 1}], [turn | {'settleFrames': 0}],
                        [hold | {'parallax': 1}], [hold, turn | {'parallax': True}],
                        [hold | {'parallax': False}, turn | {'parallax': True}],
                        [hold | {'name': str(i), 'seconds': 90} for i in range(4)]):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                validate_clips(invalid)

    def test_argument_replacement_keeps_original_and_does_not_duplicate_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, output = Path(tmp)/'source', Path(tmp)/'session'
            original = '--width\n1920\n--assetIndex\n17\n--username\nDevPlayer\n'
            source.write_text(original)
            session_arguments(source, output, 3840, 2160)
            self.assertEqual(source.read_text(), original)
            self.assertEqual(output.read_text().splitlines(),
                             ['--width', '3840', '--assetIndex', '17', '--username', 'RecRivenVI', '--height', '2160'])
            source.write_text('--height\n720\n--height\n1080\n')
            with self.assertRaises(ValueError):
                session_arguments(source, output, 3840, 2160)

    def test_report_refuses_missing_action_or_wrong_recording_mode(self):
        from PIL import Image
        clip = json.loads(ROUTES.read_text(encoding='utf8'))['arena'][3]
        pose = clip['start'].copy()
        pose[1] += 1.62
        ready = dict(name=clip['name'], event='ready', camera=pose, epochMs=10000, frame=0,
                     details=dict(warmFrames=120, ms=15000))
        complete = ready | dict(event='complete', frame=100, epochMs=30000, details=dict(spawned=48, hurtOrDefeated=5))
        with tempfile.TemporaryDirectory() as tmp:
            case = Path(tmp)
            (case/'screenshots').mkdir()
            frozen = dict(modules={'world': {}}, options={'dlssFrameGeneration': 'false'}, resourcePacks=['vanilla'])
            for name in ('expected-rendering', 'effective-play-start', 'effective-play-finish'):
                (case / (name + '.json')).write_text(json.dumps(frozen))
            screenshot = case/'screenshots'/(clip['name'] + '.png')
            Image.new('1', (1280, 720)).save(screenshot)
            (case/'METADATA.txt').write_text('profile-mode=TIMED\n')
            intervals = [10, 90] + [50] * 398
            header = 'start_interval_ns,camera_x,camera_y,camera_z,camera_yaw,camera_pitch,submitted_fov_y,screen,focused\n'
            table = header + ''.join(
                f'{ns},0,0,0,0,0,77,none,true\n' for ns in [-1] + [ms * 1_000_000 for ms in intervals])
            (case/'frames.csv').write_text(table)
            window = dict(dimensions=[(2560, 1440)], cameraRange={key: [0, 0] for key in
                          ('camera_x', 'camera_y', 'camera_z', 'camera_yaw', 'camera_pitch')},
                          intervalMs=distribution(intervals), frameCount=401, seconds=20, meanIntervalFps=20, directory=tmp)

            def report(mode='TIMED'):
                (case/'playthrough.jsonl').write_text(json.dumps(ready) + '\n' + json.dumps(complete))
                return verify_run(case, [clip], mode, {clip['name']: window})[clip['name']]

            with self.assertRaisesRegex(ValueError, 'Screenshot dimensions'):
                report()
            Image.new('1', (2560, 1440)).save(screenshot)
            (case/'frames.csv').write_text(table.replace('none,true', 'pause,true', 1))
            with self.assertRaisesRegex(ValueError, 'Open screen'):
                report()
            (case/'frames.csv').write_text(table.replace('none,true', 'none,false', 1))
            self.assertEqual(report()['unfocusedFrames'], 1)
            self.assertEqual(report()['above50Ms'], 1)
            launch = dict(fixtureSha256='world', probe='probe', product='product1', width=2560, height=1440, distance=32,
                          profileMode='TIMED', playFlags={}, vmOptions={}, affinity='unchanged', normalPriority=True,
                          memoryMin='512M', memoryMax='16G', diagnostics='basic', executionModes={}, allocationCensus=False,
                          sourceInputs=[])
            window.update(sceneState=dict(dimension='overworld', day_time=100, rain=0, thunder=0))
            data = {'launch': launch, 'loaded-core': dict(verified=True, sha256='core1'), 'playthrough': [clip],
                    'render-path': dict(serRequested='auto', serEnabled=2),
                    'analysis': dict(windows={clip['name']: window}), 'process': dict(started=1),
                    'settings-input': dict(sha256='settings'),
                    'result': dict(passed=True, normalSave=True, windows={clip['name']: window['intervalMs']})}
            for name, value in data.items():
                (case / (name + '.json')).write_text(json.dumps(value))
            (case / 'session.args').write_text('--width\n2560\n')
            (case / 'pg-pauses.log').write_text('[0.01s][10ms][info][gc] Using G1\n')
            console = case / 'console.log'
            signature = '[main/INFO] [cp.mo.mo.Launcher/MODLAUNCHER]: JVM identified as Example VM 25\n'
            for logs in ('', signature * 2):
                console.write_text(logs)
                with self.assertRaisesRegex(ValueError, 'single JVM'):
                    comparison_input(case)
            pipeline = 'Default world pipeline: 1280x720, 10/21 full-size output images, imaging='
            console.write_text(signature + pipeline + 'unified\n' + pipeline + 'primary-secondary\n'
                               + 'CITY_COMPARISON world-ready\n' + pipeline + 'primary-secondary\n')
            observed = comparison_input(case)
            self.assertEqual(observed['imaging'], ['primary-secondary'])
            controls = observed['controls']
            self.assertEqual(controls['fixtureSha256'], 'world')
            self.assertEqual(controls['java'], 'Example VM 25')
            (case / 'DEVICE_LOST.json').write_text('{}')
            with self.assertRaisesRegex(ValueError, 'Incomplete'):
                comparison_input(case)
            complete['camera'] = pose[:3] + [123, 0, 70]
            with self.assertRaisesRegex(ValueError, 'ending camera'):
                report()
            complete['camera'] = pose
            with self.assertRaises(ValueError):
                report('FRAME_ONLY')
            finish = case / 'effective-play-finish.json'
            finish.write_text(json.dumps(frozen | dict(resourcePacks=['vanilla', 'stale'])))
            with self.assertRaisesRegex(ValueError, 'input at finish'):
                report()
            finish.write_text(json.dumps(frozen))
            complete['details']['hurtOrDefeated'] = 0
            with self.assertRaises(ValueError):
                report()

    def test_comparison_preserves_side_drift_and_rejects_mixed_runs(self):
        def run(t, ms, product='A'):
            view = dict(checkpoints=[dict(ms=500, xyz=[t, 4, 0], yaw=0, pitch=0, fovY=77)])
            return dict(started=t, last=t + 5, product=product, core=product, pauses=dict(collector='G1'), windows={
                'run': dict(intervalMs=distribution([ms, ms]), view=view)}, controls={
                'probe': 'p', 'fixtureSha256': 'a', 'settings': {}, 'clips': [], 'profileMode': 'TIMED', 'java': '21',
                'executionModes': {}, 'renderPath': {'serEnabled': 2}, 'reload': ['initial', 'second'], 'width': 2560})

        a, b, c = run(10, 15), run(20, 12, 'B'), run(30, 11)
        self.assertEqual(compare(a, b, c)['viewDeltas']['run']['A2vsA1']['maxBlocks'], 20)
        data = compare(a, b, c)['intervalsMs']['run']
        self.assertEqual(data['mean']['BMinusMidpoint'], -1)
        self.assertEqual(data['p99']['A2MinusA1'], -4)
        self.assertFalse(data['mean']['lowerThanBoth'])
        with self.assertRaisesRegex(ValueError, 'collector'):
            compare(a, b | dict(pauses=dict(collector='ZGC')), c)
        for key in b['controls']:
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, key):
                compare(a, b | dict(controls=b['controls'] | {key: 'different'}), c)
        for bad in (a, b, c | dict(core='wrong'), c | dict(product='wrong')):
            with self.assertRaises(ValueError):
                compare(a, b, bad)

    def test_attribute_comparison_requires_one_real_change_on_the_same_build(self):
        prefix = 'render_pipeline.module.ray_tracing.attribute.'
        path = 'shaders/world/ray_tracing/default.zip'

        def run(t, value='stochastic', sha='a', depth='8', other='fixed'):
            attrs = {prefix + 'shader_pack_path': path, prefix + 'coverage_mode': prefix + 'coverage_mode.' + value,
                     prefix + 'num_refractions': depth}
            files = {'radiance/' + path + '.txt': sha * 64, 'options.txt': other}
            settings = dict(sha256=sha * 64, files=files)
            effective = dict(modules={'render_pipeline.module.ray_tracing.name': attrs})
            return dict(started=t, last=t + 2, product='jar', core='dll', pauses=dict(collector='G1'), windows={},
                        controls=dict(settings=settings, effective=effective, distance=32), imaging=['primary-secondary'])

        a, b, c = run(10), run(20, 'layered', 'b'), run(30)
        before = json.dumps([a, b, c])
        result = compare(a, b, c, attribute='coverage_mode')
        self.assertEqual(result['variation']['B']['value'], prefix + 'coverage_mode.layered')
        self.assertEqual(result['variation']['A']['file'], 'a' * 64)
        blend = run(20, 'blend', 'b') | dict(imaging=['unified'])
        compared = compare(a, blend, c, attribute='coverage_mode')
        self.assertEqual(compared['runs'][1]['imaging'], ['unified'])
        for modes in ([], ['unified'], ['primary-secondary', 'unified']):
            with self.assertRaisesRegex(ValueError, 'imaging'):
                compare(a, blend, c | dict(imaging=modes), attribute='coverage_mode')
        self.assertEqual(json.dumps([a, b, c]), before)
        with self.assertRaises(ValueError):
            compare(a, b, c)
        for sample in (run(20, sha='b'), run(20, 'layered'), run(20, 'layered', 'b', '4'),
                       run(20, 'layered', 'b', other='different'), b | dict(core='other'), b | dict(product='other')):
            with self.subTest(sample=sample), self.assertRaises(ValueError):
                compare(a, sample, c, attribute='coverage_mode')
        with self.assertRaises(ValueError):
            compare(a, b, run(30, 'layered', 'b'), attribute='coverage_mode')
        with self.assertRaises(ValueError):
            compare(a, b, c, attribute='other')


class ProfileQualityTest(unittest.TestCase):
    def test_slow_tick_uses_successor_interval_and_recorded_worker_owner(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / 'STATUS.txt').write_text('finished=true\nvalid-cpu-sample=true\nrecorded-frames=4\n')
            (root / 'frames.csv').write_text(
                'frame,wall_ns,start_interval_ns,failed,world,width,height,focused,start_epoch_ms,'
                'camera_x,camera_y,camera_z,camera_yaw,camera_pitch\n' + ''.join(
                    f'{i},{wall},{ns},false,true,10,10,true,100{i},{i},1,2,3,4\n'
                    for i, wall, ns in [(4, 1000, -1), (5, 1000, 2000), (6, 70_000_000, 2000), (7, 1000, 71_000_000)]))
            timing = root / 'timings.csv'
            timing.write_text('frame,domain,stage,inclusive_ns,self_ns\n'
                              '4,0,frame-worker.worker-wake,50000000,50000000\n'
                              '4,0,pt.prepare.metadata-upload,8000000,3000000\n'
                              '4,0,pt.world-prepare,10900000,380000\n'
                              '4,0,pt.pass-raytrace,6000000,6000000\n'
                              '4,0,render_pipeline.module.ray_tracing.name,17000000,900000\n'
                              '4,0,render_pipeline.module.dlss.name,13000000,12000000\n'
                              '4,3,render_pipeline.module.dlss.name,2200000,999999\n'
                              '4,0,frame-worker.producer-wake,120000,120000\n'
                              '5,0,frame-worker.worker-wake,1000,1000\n'
                              '5,0,render_pipeline.module.dlss.name,33000000,33000000\n'
                              '6,3,render_pipeline.module.dlss.name,19000000,19000000\n'
                              '6,java,WORLD_RENDER_OTHER,60000000,54000000\n'
                              '6,0,world.fuse,53000000,53000000\n')
            op = 'Prepare overlay descriptor table for world composition'
            interval = ('frame-worker.wait-interval/' + op)[:79]
            counters = root / 'counters.csv'
            pair = f'frame,stage,count,bytes\n6,{interval},100,52000100\n6,frame-worker.wait-owner/{op},4,0\n'
            counters.write_text(pair)
            result = analyze(root, slow_count=1)
            slow, = result['slowIntervals']
            self.assertEqual((6, 71, 70, 6), (slow['frame'], slow['intervalMs'], slow['wallMs'], slow['camera'][0]))
            self.assertEqual(slow['java'], dict(stage='WORLD_RENDER_OTHER', selfMs=54))
            self.assertEqual(slow['waits'], [dict(operation=op, owner=4, blockedMs=52, wakeMs=50, executeMs=None,
                                                  producerWakeMs=0.12, worldPrepareMs=10.9,
                                                  prepare=dict(stage='prepare.metadata-upload', selfMs=3),
                                                  module=dict(stage='render_pipeline.module.dlss.name',
                                                              selfMs=12, gpuMs=2.2))])
            self.assertFalse(result['workPerFrame'])
            counters.write_text(pair.replace('composition,4,0', 'composition,5,0'))
            other, = analyze(root, slow_count=1)['slowIntervals']
            owner, = other['waits']
            self.assertIsNone(owner['module']['gpuMs'])
            self.assertIsNone(owner['worldPrepareMs'])
            self.assertIsNone(owner['prepare'])
            for bad in (pair.replace('/Prepare overlay descriptor table for world composition,', '/wrong,'),
                        pair.replace('100,52000100', '200,100'), pair.rsplit('\n', 2)[0]):
                counters.write_text(bad)
                with self.assertRaises(ValueError):
                    analyze(root, slow_count=1)
            counters.write_text('frame,stage,count,bytes\n')
            timing.write_text('frame,domain,stage,inclusive_ns,self_ns\n6,java,FRAME_OTHER,70000000,70000000\n')
            slow, = analyze(root, slow_count=1)['slowIntervals']
            self.assertNotIn('java', slow)
            self.assertNotIn('waits', slow)

    def test_long_intervals_are_not_trimmed(self):
        self.assertEqual(distribution([20, 21, 900])['max'], 900)
        self.assertEqual(distribution([20, 21, 900])['mean'], 941 / 3)

    def test_invalid_status_is_rejected_before_any_aggregation(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / 'STATUS.txt').write_text('finished=true\nvalid-cpu-sample=false\n')
            with self.assertRaisesRegex(ValueError, 'invalid CPU capture'):
                analyze(root)

    def test_multiple_calls_are_per_frame_and_missing_gpu_is_not_zero(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / 'STATUS.txt').write_text('finished=true\nvalid-cpu-sample=true\nrecorded-frames=2\n')
            (root / 'frames.csv').write_text('frame,wall_ns,start_interval_ns,failed,world,width,height,focused\n1,20000000,-1,false,true,1920,1080,false\n2,30000000,900000000,false,true,1920,1080,false\n')
            (root / 'timings.csv').write_text('frame,domain,stage,inclusive_ns,self_ns\n1,0,pack,1000000,1000000\n1,0,pack,2000000,2000000\n1,4,gpu,6000000,0\n')
            (root / 'counters.csv').write_text('frame,stage,count,bytes\n1,upload,2,400\n')
            result = analyze(root)
            self.assertEqual(result['intervalMs']['max'], 900)
            self.assertEqual(result['stagesMs']['0/pack']['mean'], 1.5)
            self.assertEqual(result['stagesMs']['4/gpu']['mean'], 6)
            self.assertEqual(result['stagesMs']['4/gpu']['samples'], 1)
            self.assertEqual(result['workPerFrame']['upload']['logicalBytes'], 200)
            for table in ('timings.csv', 'counters.csv'):
                with gzip.open(root/(table + '.gz'), 'wb') as out:
                    out.write((root/table).read_bytes())
                with self.assertRaisesRegex(ValueError, 'ambiguous'):
                    analyze(root)
                (root/table).rename(root/(table + '.original'))
                self.assertEqual(analyze(root), result)
            path = root / 'frames.csv'
            path.write_text(path.read_text().replace('false,true', 'false,false'))
            with self.assertRaisesRegex(ValueError, 'missing world'):
                analyze(root)
            self.assertEqual(2, analyze(root, allow_absent_world=True)['frameCount'])
            path.write_text(path.read_text().replace('false,false', 'true,false'))
            with self.assertRaisesRegex(ValueError, 'Failed frame'):
                analyze(root, allow_absent_world=True)


if __name__ == '__main__':
    unittest.main()
