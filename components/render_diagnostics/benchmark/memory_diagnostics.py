"""Bounded attribution, independent from both the safety controller and GPU sampling."""
from contextlib import contextmanager
import ctypes as c
import datetime
from functools import cache
import json
import os

from memory_guard import COMMIT_FLOOR, GIB, LAUNCH_AVAILABLE_COMMIT, PHYSICAL_FLOOR, system_memory


def timestamp():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def client_headroom(*, large_scene, switching_packs=False):
    """Admission estimate only. Do not replace the independent running-process guard."""
    # Whole-system drops reached 16.1 GiB on the moving routes and 16.4 GiB
    # during optical captures, even with a smaller Java heap.
    required = LAUNCH_AVAILABLE_COMMIT
    if large_scene or switching_packs:
        # Retaining the world while reloading two resource packs cost up to 19 GiB.
        reserve = 22 if switching_packs else 17
        # With ZGC and a 16 GiB heap, the castle route needed 27 GiB of commit.
        if any('-XX:+UseZGC' in os.environ.get(key, '') for key in
               ('JAVA_TOOL_OPTIONS', '_JAVA_OPTIONS', 'JDK_JAVA_OPTIONS')):
            reserve = 30
        required = max(required, COMMIT_FLOOR + reserve * GIB)
    now = system_memory()
    if now['availableCommit'] < required or now['availablePhysical'] <= PHYSICAL_FLOOR:
        raise RuntimeError(f'Client not launched: commit {now["availableCommit"] / GIB:.2f} GiB '
                           f'(need {required / GIB:g}), physical {now["availablePhysical"] / GIB:.2f} GiB '
                           f'(need >{PHYSICAL_FLOOR / GIB:g}). No automatic retry.')
    return dict(time=timestamp(), requiredCommit=required, **now)


def cpu_times():
    """Cumulative Windows idle and total time, both in 100 ns units."""
    idle, kernel, user = c.c_uint64(), c.c_uint64(), c.c_uint64()
    if not c.windll.kernel32.GetSystemTimes(c.byref(idle), c.byref(kernel), c.byref(user)):
        raise c.WinError()
    return idle.value, kernel.value + user.value


def busy_percent(observed):
    # Keep only intervals with both ends inside the measured window.
    result = []
    for left, right in zip(observed, observed[1:]):
        if 'cpuTimes' in left and 'cpuTimes' in right:
            idle, total = (b - a for a, b in zip(left['cpuTimes'], right['cpuTimes']))
            if 0 <= idle <= total and total > 0:
                result.append(100 * (total - idle) / total)
    return result


@cache
def _memory_api():
    class Counters(c.Structure):
        _fields_ = [('cb', c.c_ulong), ('PageFaultCount', c.c_ulong)] + [
            (key, c.c_size_t) for key in ('PeakWorkingSetSize', 'WorkingSetSize', 'QuotaPeakPagedPoolUsage',
                'QuotaPagedPoolUsage', 'QuotaPeakNonPagedPoolUsage', 'QuotaNonPagedPoolUsage', 'PagefileUsage',
                'PeakPagefileUsage', 'PrivateUsage')]

    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [c.c_ulong, c.c_int, c.c_ulong]
    kernel.OpenProcess.restype = c.c_void_p
    kernel.CloseHandle.argtypes = [c.c_void_p]
    get = c.WinDLL('psapi', use_last_error=True).GetProcessMemoryInfo
    get.argtypes = [c.c_void_p, c.POINTER(Counters), c.c_ulong]
    return kernel, Counters, get


@contextmanager
def process_memory(pid):
    kernel, Counters, get = _memory_api()
    # PROCESS_QUERY_LIMITED_INFORMATION. Only aggregate sizes are collected.
    handle = kernel.OpenProcess(0x1000, False, pid)
    if not handle:
        raise c.WinError(c.get_last_error())

    def read():
        values = Counters()
        values.cb = c.sizeof(values)
        if get(handle, c.byref(values), values.cb):
            return dict(workingSet=values.WorkingSetSize, peakWorkingSet=values.PeakWorkingSetSize,
                        privateBytes=values.PrivateUsage, peakCommit=values.PeakPagefileUsage)
        return None

    try:
        yield read
    finally:
        kernel.CloseHandle(handle)


def process_list():
    """Toolhelp metadata only. Don't start PowerShell or query slow WMI providers under pressure."""
    class Entry(c.Structure):
        _fields_ = [('size', c.c_ulong), ('usage', c.c_ulong), ('pid', c.c_ulong), ('heap', c.c_size_t),
                    ('module', c.c_ulong), ('threads', c.c_ulong), ('parent', c.c_ulong),
                    ('priority', c.c_long), ('flags', c.c_ulong), ('name', c.c_wchar * 260)]

    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.CreateToolhelp32Snapshot.restype = c.c_void_p
    snapshot = kernel.CreateToolhelp32Snapshot(2, 0)  # TH32CS_SNAPPROCESS
    if snapshot == c.c_void_p(-1).value:
        raise c.WinError(c.get_last_error())
    handle = c.c_void_p(snapshot)
    try:
        entries = {}
        entry = Entry(size=c.sizeof(Entry))
        more = kernel.Process32FirstW(handle, c.byref(entry))
        while more:
            if entry.pid:
                entries[entry.pid] = (entry.parent, entry.name)
            more = kernel.Process32NextW(handle, c.byref(entry))
        if c.get_last_error() != 18:  # ERROR_NO_MORE_FILES
            raise c.WinError(c.get_last_error())
        return entries
    finally:
        kernel.CloseHandle(handle)


JAVA = ('java.exe', 'javaw.exe')


def observed_pid(pid, entries):
    # A validation launcher may own the JVM. Never guess between sibling JVMs
    # or change the handle used by the independent termination controller.
    if pid not in entries or entries[pid][1].lower() in JAVA:
        return pid
    children = [p for p, (parent, name) in entries.items() if parent == pid and name.lower() in JAVA]
    return children[0] if len(children) == 1 else pid


def largest_private_owners(excluded):
    rows = []
    for pid, (_, name) in process_list().items():
        if pid in excluded:
            continue
        try:
            with process_memory(pid) as sample:
                info = sample()
        except OSError:
            continue  # Protected or already exited.
        if info:
            rows.append(dict(Name=name, IDProcess=pid, PrivateBytes=info['privateBytes']))
    return sorted(rows, key=lambda row: row['PrivateBytes'], reverse=True)[:12]


def client_pid(pid, stop):
    for attempt in range(5):
        entries = process_list()
        target = observed_pid(pid, entries)
        if target != pid or pid not in entries or entries[pid][1].lower() in JAVA:
            return target
        if attempt < 4 and stop.wait(.25):
            break
    return pid


def observe(case, stop, pid):
    surveys = [(36, 'memory-owners-low.json'), (44, 'memory-owners.json')]
    try:
        target = client_pid(pid, stop)
        with process_memory(target) as read_process, (case / 'memory.jsonl').open('x', encoding='utf8') as stream:
            for _ in range(1200):
                if stop.is_set():
                    break
                system = system_memory()
                stream.write(json.dumps(dict(time=timestamp(), launcherPid=pid, observedPid=target,
                                             processMemory=read_process(), systemMemory=system)) + '\n')
                stream.flush()
                if surveys and min(system['availableCommit'], system['availablePhysical']) < surveys[-1][0] * GIB:
                    _, name = surveys.pop()
                    try:
                        owners = largest_private_owners({pid, target})
                        summary = dict(time=timestamp(), observedPid=target, otherProcesses=owners)
                    except (OSError, ValueError) as error:
                        summary = dict(time=timestamp(), error=str(error))
                    with (case / name).open('x', encoding='utf8') as report:
                        report.write(json.dumps(summary, indent=2) + '\n')
                stop.wait(1)
    except (OSError, ValueError) as error:
        (case / 'memory-observer-error.json').write_text(json.dumps(dict(error=str(error))) + '\n', encoding='utf8')


def diagnostic_environment(env, level):
    """Use explicit levels for paired runs, without inheriting heavyweight flags."""
    if level not in ('basic', 'resource', 'source'):
        raise ValueError('GPU diagnostics level must be basic, resource or source')
    env.update(MCVR_DEVICE_LOSS_TRACE='1', MCVR_LOCAL_AFTERMATH='0' if level == 'basic' else '1',
               MCVR_AFTERMATH_RESOURCE_ONLY='1' if level == 'resource' else '0',
               MCVR_SHADER_SOURCE_DEBUG='1' if level == 'source' else '0',
               MCVR_GPU_SHADER_EXPORT='0' if level == 'basic' else '1')
    return level != 'basic'


def execution_modes(env):
    return {name: env.get(name, '0') for name in (
        'RADIANCE_SER_MODE', 'RADIANCE_CPU_TOPOLOGY_WORKERS', 'RADIANCE_NATIVE_FRAME_WORKER')}
