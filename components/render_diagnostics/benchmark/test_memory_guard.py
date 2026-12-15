import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

import memory_diagnostics
import memory_guard
import windows_gpu_events
from memory_guard import GIB, Pressure, check_global_stop, guarded_process


def memory(commit, physical=70):
    return dict(availableCommit=commit * GIB, availablePhysical=physical * GIB)


class MemoryGuardTest(unittest.TestCase):
    def setUp(self):
        events = patch('windows_gpu_events.recent_events', return_value=dict(
            available=True, systemEvents=[], liveKernelEvents=[]))
        self.events = events.start()
        self.addCleanup(events.stop)

    def test_pressure_distinguishes_independent_floors_and_sustained_loss(self):
        self.assertEqual(Pressure().observe(0, memory(32)), 'availableCommit absolute floor')
        self.assertIsNone(Pressure().observe(0, memory(49.984)))
        self.assertIsNone(Pressure().observe(0, memory(32.001)))
        self.assertEqual(Pressure().observe(0, memory(31.999)), 'availableCommit absolute floor')
        self.assertEqual(Pressure().observe(0, memory(80, 20)), 'availablePhysical absolute floor')
        pressure = Pressure()
        for i, value in enumerate((55, 42, 43, 42, 40, 44, 41, 41)):
            self.assertIsNone(pressure.observe(i / 4, memory(value)))
        pressure = Pressure()
        for i, value in enumerate((48, 46, 44, 42)):
            self.assertIsNone(pressure.observe(i / 4, memory(value)))
        self.assertEqual(pressure.observe(1, memory(40)), 'availableCommit sustained decline')

    def test_measure_the_single_owned_jvm_without_changing_the_guard_target(self):
        rows = {4: (1, 'launcher.exe'), 5: (4, 'Java.EXE'), 7: (5, 'javaw.exe'),
                8: (1, 'java.exe')}
        self.assertEqual(memory_diagnostics.observed_pid(4, rows), 5)
        self.assertEqual(memory_diagnostics.observed_pid(5, rows), 5)
        self.assertEqual(memory_diagnostics.observed_pid(4, rows | {6: (4, 'java.exe')}), 4)
        self.assertEqual(memory_diagnostics.observed_pid(4, {5: (4, 'java.exe')}), 4)

    def test_memory_observer_captures_two_pressure_levels_without_starting_an_external_process(self):
        class Stop:
            samples = 0

            def is_set(self):
                return self.samples == 4

            def wait(self, duration):
                self.samples += int(duration == 1)

        first = {4: (1, 'launcher.exe')}
        rows = first | {5: (4, 'java.exe')}
        levels = [memory(n) for n in (45, 42, 35, 34)]
        with tempfile.TemporaryDirectory() as path, patch('memory_diagnostics.process_list', side_effect=[first, rows]), \
                patch('memory_diagnostics.process_memory') as counters, \
                patch('memory_diagnostics.system_memory', side_effect=levels), \
                patch('memory_diagnostics.largest_private_owners', return_value=[]) as owners:
            case = Path(path)
            counters.return_value.__enter__.return_value.return_value = {'privateBytes': 123}
            memory_diagnostics.observe(case, Stop(), 4)
            counters.assert_called_once_with(5)
            self.assertEqual(owners.call_count, 2)
            owners.assert_called_with({4, 5})
            for name in ('memory-owners.json', 'memory-owners-low.json'):
                self.assertEqual(json.loads((case / name).read_bytes())['observedPid'], 5)
            samples = [json.loads(r) for r in (case / 'memory.jsonl').read_text().splitlines()]
            self.assertEqual([r['systemMemory'] for r in samples], levels)
            self.assertTrue(all(r['launcherPid'] == 4 and r['observedPid'] == 5 for r in samples))

    @patch.dict(os.environ, JAVA_TOOL_OPTIONS='', _JAVA_OPTIONS='', JDK_JAVA_OPTIONS='')
    def test_launch_headroom_is_separate_from_the_running_memory_floor(self):
        with patch('memory_diagnostics.system_memory', side_effect=[
                memory(42), memory(41.99), memory(47.96), memory(49), memory(60, 20)]) as read:
            self.assertEqual(memory_diagnostics.client_headroom(large_scene=False)['requiredCommit'], 42 * GIB)
            for heavy in (False, True):
                with self.assertRaisesRegex(RuntimeError, 'Client not launched'):
                    memory_diagnostics.client_headroom(large_scene=heavy)
            self.assertEqual(memory_diagnostics.client_headroom(large_scene=True)['requiredCommit'], 49 * GIB)
            with self.assertRaisesRegex(RuntimeError, 'physical'):
                memory_diagnostics.client_headroom(large_scene=True)
            self.assertEqual(read.call_count, 5)
        self.assertIsNone(Pressure().observe(0, memory(40)))

    def test_large_zgc_launch_accounts_for_additional_commit(self):
        for key in ('JDK_JAVA_OPTIONS', 'JAVA_TOOL_OPTIONS', '_JAVA_OPTIONS'):
            with self.subTest(key=key), patch.dict(os.environ, {key: '-XX:+UseZGC -XX:SoftMaxHeapSize=5G'}), \
                    patch('memory_diagnostics.system_memory', side_effect=[memory(61.99), memory(62), memory(42)]):
                with self.assertRaisesRegex(RuntimeError, 'need 62'):
                    memory_diagnostics.client_headroom(large_scene=True)
                self.assertEqual(memory_diagnostics.client_headroom(large_scene=True)['requiredCommit'], 62 * GIB)
                self.assertEqual(memory_diagnostics.client_headroom(large_scene=False)['requiredCommit'], 42 * GIB)

    @patch.dict(os.environ, JAVA_TOOL_OPTIONS='', _JAVA_OPTIONS='', JDK_JAVA_OPTIONS='')
    def test_resource_pack_reload_reserve_is_independent_of_runtime_floor(self):
        with patch('memory_diagnostics.system_memory', side_effect=[memory(53), memory(54), memory(55)]):
            with self.assertRaisesRegex(RuntimeError, 'need 54'):
                memory_diagnostics.client_headroom(large_scene=True, switching_packs=True)
            self.assertEqual(memory_diagnostics.client_headroom(large_scene=True, switching_packs=True)['requiredCommit'],
                             54 * GIB)
            with patch.dict(os.environ, JAVA_TOOL_OPTIONS='-XX:+UseZGC'), self.assertRaisesRegex(RuntimeError, 'need 62'):
                memory_diagnostics.client_headroom(large_scene=True, switching_packs=True)

    @unittest.skipUnless(os.name == 'nt', 'Windows observer')
    def test_windows_query_only_observer_reads_current_process(self):
        self.assertEqual(memory_diagnostics.process_list()[os.getpid()][0], os.getppid())
        with memory_diagnostics.process_memory(os.getpid()) as sample:
            self.assertGreater(sample()['privateBytes'], 0)

    def test_blocked_gpu_collector_does_not_delay_owned_stop(self):
        release_gpu = threading.Event()
        spawned = threading.Event()
        block = threading.Thread(target=release_gpu.wait, daemon=True)
        block.start()
        unrelated = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])

        def read():
            return memory(20 if spawned.is_set() else 74)

        try:
            with tempfile.TemporaryDirectory() as folder:
                case = Path(folder)
                with self.assertRaisesRegex(RuntimeError, 'absolute floor'):
                    with guarded_process(case, [sys.executable, '-c', 'import time; time.sleep(30)'], read=read) as child:
                        spawned.set()
                        child.wait(timeout=4)
                self.assertTrue(block.is_alive())
                self.assertIsNone(unrelated.poll())
                self.assertEqual(json.loads((case / 'SYSTEM_MEMORY_STOP.json').read_text())['pid'], child.pid)
        finally:
            release_gpu.set()
            block.join(timeout=1)
            unrelated.kill()
            unrelated.wait(timeout=2)

    def test_monitor_failure_after_launch_is_fail_closed(self):
        launched = threading.Event()
        resume_read = threading.Event()

        def read():
            if launched.is_set():
                resume_read.wait(8)
            return memory(74)

        try:
            with tempfile.TemporaryDirectory() as folder:
                case = Path(folder)
                with self.assertRaisesRegex(RuntimeError, 'heartbeat expired'):
                    with guarded_process(case, [sys.executable, '-c', 'import time; time.sleep(30)'], read=read) as child:
                        launched.set()
                        self.assertNotEqual(child.wait(timeout=4), 0)
                self.assertTrue((case / 'SYSTEM_MEMORY_STOP.json').is_file())
        finally:
            resume_read.set()

    def test_preflight_rejects_unsafe_launch_and_normal_child_exit_has_no_stop(self):
        with tempfile.TemporaryDirectory() as folder:
            case = Path(folder)
            with self.assertRaisesRegex(RuntimeError, 'availablePhysical absolute floor'):
                with guarded_process(case, ['this-process-must-never-start'], read=lambda: memory(74, 12)):
                    self.fail('unsafe launch')
            self.assertIsNone(json.loads((case / 'SYSTEM_MEMORY_STOP.json').read_text())['pid'])
            normal = case / 'normal'
            normal.mkdir()
            with guarded_process(normal, [sys.executable, '-c', 'pass'], read=lambda: memory(74)) as child:
                self.assertEqual(child.wait(timeout=2), 0)
            self.assertFalse((normal / 'SYSTEM_MEMORY_STOP.json').exists())

    def test_new_output_still_observes_sibling_stops(self):
        with tempfile.TemporaryDirectory() as folder, patch.dict(os.environ, RADIANCE_MEMORY_RECOVERY=''):
            root = Path(folder)
            result = root / 'validations/performance-scene_replay/result'
            new = result / 'new'
            old = result / 'failed'
            old.mkdir(parents=True)
            (old / 'STOP.json').write_text('{}')
            self.assertEqual(check_global_stop(root, new), set())
            (old / 'SYSTEM_MEMORY_STOP.json').write_text('{}')
            with self.assertRaisesRegex(RuntimeError, 'Global stop retained'):
                check_global_stop(root, new)

    def test_conformance_stop_blocks_replay(self):
        with tempfile.TemporaryDirectory() as folder, patch.dict(os.environ, RADIANCE_MEMORY_RECOVERY=''):
            root = Path(folder)
            failed = root / 'validations/conformance-renderer/result/replacement'
            failed.mkdir(parents=True)
            (failed / 'SYSTEM_MEMORY_STOP.json').write_text('{}')
            replay = root / 'validations/performance-scene_replay/result/next'
            with self.assertRaisesRegex(RuntimeError, 'Global stop retained'):
                check_global_stop(root, replay)

    def test_resolved_device_loss_requires_the_original_path_and_bytes(self):
        with tempfile.TemporaryDirectory() as folder, patch.dict(os.environ, RADIANCE_MEMORY_RECOVERY=''):
            root = Path(folder)
            retained = root / 'validations/conformance-takeover/result/resolved/DEVICE_LOST.json'
            retained.parent.mkdir(parents=True)
            retained.write_bytes(b'{"resolved":true}')
            expected = hashlib.sha256(retained.read_bytes()).hexdigest()
            replay = root / 'validations/performance-scene_replay/result/new'
            with patch.dict(memory_guard.RESOLVED_DEVICE_LOSSES, {retained.relative_to(root).as_posix(): expected}):
                self.assertEqual(check_global_stop(root, replay), {retained.resolve()})
                retained.write_bytes(b'{"anotherEvent":true}')
                with self.assertRaisesRegex(RuntimeError, 'Global stop retained'):
                    check_global_stop(root, replay)

    def test_recovery_preserves_exact_markers_and_does_not_acknowledge_a_new_stop(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            campaign = root / 'validations/performance-scene_replay/result'
            relative = '../../conformance-vanilla/result/census/SYSTEM_MEMORY_STOP.json'
            retained = (campaign / relative).resolve()
            retained.parent.mkdir(parents=True)
            retained.write_bytes(b'{"old":true}')
            original = hashlib.sha256(retained.read_bytes()).hexdigest()
            markers = {relative: original}
            recovery = root / 'recovery.json'
            recovery.write_text(json.dumps(dict(event=memory_guard.RECOVERED_EVENT, markers=markers)))
            with patch.dict(memory_guard.RECOVERIES, {memory_guard.RECOVERED_EVENT: markers}), patch.dict(
                    os.environ, RADIANCE_MEMORY_RECOVERY=str(recovery)):
                self.assertEqual(check_global_stop(root, campaign / 'new'), {retained.resolve()})
                (retained.parent / 'DEVICE_LOST.json').write_text('{}')
                with self.assertRaisesRegex(RuntimeError, 'Global stop retained'):
                    check_global_stop(root, campaign / 'new')
                retained.write_bytes(b'{"old":false}')
                with self.assertRaisesRegex(RuntimeError, 'differs from the recovery registration'):
                    check_global_stop(root, campaign / 'new')

    def test_diagnostic_profiles_are_exclusive(self):
        env = {'MCVR_SHADER_SOURCE_DEBUG': '1'}
        self.assertFalse(memory_diagnostics.diagnostic_environment(env, 'basic'))
        self.assertEqual(env['MCVR_GPU_SHADER_EXPORT'], '0')
        self.assertTrue(memory_diagnostics.diagnostic_environment(env, 'resource'))
        self.assertEqual((env['MCVR_AFTERMATH_RESOURCE_ONLY'], env['MCVR_SHADER_SOURCE_DEBUG']), ('1', '0'))
        self.assertTrue(memory_diagnostics.diagnostic_environment(env, 'source'))
        self.assertEqual((env['MCVR_AFTERMATH_RESOURCE_ONLY'], env['MCVR_SHADER_SOURCE_DEBUG']), ('0', '1'))

    def test_stop_preserves_tdr_evidence_only_after_terminating_owned_process(self):
        spawned = threading.Event()
        with tempfile.TemporaryDirectory() as folder:
            case = Path(folder)
            children = []

            def events(incident):
                self.assertIsNotNone(children[0].poll())
                return dict(available=True, systemEvents=[dict(id=13, recordId=7)], liveKernelEvents=[])

            self.events.side_effect = events
            with self.assertRaisesRegex(RuntimeError, 'absolute floor'):
                with guarded_process(case, [sys.executable, '-c', 'import time; time.sleep(30)'],
                                     read=lambda: memory(20 if spawned.is_set() else 74)) as child:
                    children.append(child)
                    spawned.set()
                    child.wait(timeout=4)
            marker = json.loads((case / 'SYSTEM_MEMORY_STOP.json').read_bytes())
            self.assertEqual(marker['windowsEventsSummary'], 'windows-gpu-events.json')
            evidence = json.loads((case / marker['windowsEventsSummary']).read_bytes())
            self.assertEqual(evidence['systemEvents'][0]['id'], 13)

    def test_event_log_timeout_is_recorded_without_replacing_original_stop(self):
        with tempfile.TemporaryDirectory() as folder:
            self.events.side_effect = subprocess.TimeoutExpired('event query', 5)
            output = windows_gpu_events.capture(Path(folder), '2026-12-07T05:09:59+00:00')
            report = json.loads(output.read_bytes())
            self.assertFalse(report['available'])
            self.assertIn('timed out', report['error'])
            self.assertEqual(report['incidentUtc'], '2026-12-07T05:09:59+00:00')
