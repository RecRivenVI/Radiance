"""Play real inputs against a fresh integrated-server fixture. Never open an existing instance."""
import argparse
from copy import deepcopy
import csv
import hashlib
import json
import math
import re
import zipfile
from pathlib import Path

ROUTES = Path(__file__).resolve().parents[3] / 'validations/performance-vanilla/task/playthroughs.json'
ACTIONS = {'HOLD', 'TURN', 'FLIGHT', 'RUN', 'WIND', 'BRAWL', 'BUILD', 'RELIEF', 'SWITCH_PACK', 'RESTORE_PACK'}
RR_MODE = 'render_pipeline.module.dlss.attribute.mode'


def rr_pipeline(settings, mode):
    """Change just the explicit RR preset value in the isolated client, never the input archive."""
    with zipfile.ZipFile(settings) as archive:
        text = archive.read('radiance/pipeline.yaml').decode('utf8')
    key = re.escape(RR_MODE)
    if mode not in ('performance', 'balanced') or not re.search(
            r'(?m)^presetName: render_pipeline\.preset\.rt_dlss\r?$', text):
        raise ValueError('The selected RR mode requires a built-in DLSS-RR preset')
    updated, count = re.subn(rf'(?m)^([ \t]*value: {key}\.)\w+(?=\r?$)', rf'\g<1>{mode}', text)
    if count != 1:
        raise ValueError('Expected exactly one explicit RR mode')
    return updated.encode('utf8')


def render_path(log, modules, width, height):
    ser = set(re.findall(r'\bSER requested=(\w+) enabled=(\d+)\b', log))
    if len(ser) != 1:
        raise ValueError('Missing or inconsistent SER selection')
    requested, enabled = ser.pop()
    result = dict(serRequested=requested, serEnabled=int(enabled))
    if 'render_pipeline.module.dlss.name' not in modules:
        return result
    mode = modules['render_pipeline.module.dlss.name'][RR_MODE].removeprefix(RR_MODE + '.')
    # Windows may first size the title screen to the desktop work area. Require
    # the viewport active at world entry and every later viewport to agree.
    startup, ready, world = log.partition('CITY_COMPARISON world-ready')
    pattern = r'\[Streamline\] RR viewport=\d+ input=(\d+x\d+) output=(\d+x\d+)'
    before = re.findall(pattern, startup)
    extents = set(before[-1:] + re.findall(pattern, world) if ready else before)
    if len(extents) != 1 or 'DLSS evaluation failed' in log:
        raise ValueError('Missing, changed or failed RR viewport')
    source, output = extents.pop()
    expected = {'balanced': {1440: '1485x835', 2160: '2227x1253'},
                'performance': {1440: '1280x720', 2160: '1920x1080'}}
    if output != f'{width}x{height}' or (mode in expected and source != expected[mode][height]):
        raise ValueError(f'Wrong RR extent for {mode}: {source} -> {output}')
    return dict(**result, rrMode=mode, input=source, output=output)


def session_arguments(original, destination, width, height):
    """Replace ModDev's optional client defaults in a session-owned argument file."""
    lines = original.read_text(encoding='utf8').splitlines()
    for option, value in (('--width', str(width)), ('--height', str(height)), ('--username', 'RecRivenVI')):
        if option not in lines:
            lines.extend((option, value))
            continue
        index = lines.index(option) + 1
        if lines.count(option) != 1 or index >= len(lines) or lines[index].startswith('--'):
            raise ValueError('Ambiguous generated argument ' + option)
        lines[index] = value
    with destination.open('x', encoding='utf8', newline='\n') as stream:
        stream.write('\n'.join(lines) + '\n')


def validate_clips(clips):
    if not isinstance(clips, list) or not 1 <= len(clips) <= 12:
        raise ValueError('Expected 1..12 clips')
    names, switched = set(), False
    for clip in clips:
        if not isinstance(clip, dict) or not {'name', 'action', 'seconds', 'start'} <= clip.keys():
            raise ValueError('Missing clip fields')
        name, action = clip['name'], clip['action']
        if not isinstance(name, str) or not isinstance(action, str):
            raise ValueError('Non-string action or name')
        if not re.fullmatch('[a-z0-9-]{1,40}', name) or name in names or action not in ACTIONS:
            raise ValueError('Unknown action, duplicate or invalid clip name')
        names.add(name)
        if set(clip) - {'name', 'action', 'seconds', 'start', 'look', 'hover', 'parallax', 'settleFrames'}:
            raise ValueError('Unexpected clip attribute')
        if 'parallax' in clip and (type(clip['parallax']) is not bool or action not in ('HOLD', 'TURN', 'RELIEF')):
            raise ValueError('Parallax control requires an optical clip')
        if 'settleFrames' in clip and (action != 'TURN' or type(clip['settleFrames']) is not int
                                       or not 1 <= clip['settleFrames'] <= 180):
            raise ValueError('Post-turn screenshot must be within 1..180 frames')
        if 'hover' in clip and (type(clip['hover']) is not bool or action not in ('HOLD', 'TURN')):
            raise ValueError('Hover is a stationary creative camera')
        if 'look' in clip and action not in ('TURN', 'FLIGHT', 'BUILD'):
            raise ValueError('Unexpected moving camera')
        if type(clip['seconds']) is not int or not 3 <= clip['seconds'] <= 90:
            raise ValueError('Clip duration must be 3..90 seconds')
        for key, size in (('start', 6), ('look', 3)):
            if key == 'look' and key not in clip and action != 'TURN':
                continue
            values = clip.get(key)
            if (not isinstance(values, list) or len(values) != size
                    or not all(type(x) in (float, int) and math.isfinite(x) for x in values)
                    or abs(values[-2]) > 90 or not 30 <= values[-1] <= 110 or not float(values[-1]).is_integer()):
                raise ValueError('Invalid camera pose for ' + name)
        if action in ('SWITCH_PACK', 'RESTORE_PACK'):
            if switched != (action == 'RESTORE_PACK'):
                raise ValueError('Resource packs must switch and restore in order')
            switched = not switched
    if switched or sum(c['seconds'] for c in clips) > 300:
        raise ValueError('Unrestored pack or playthrough too long')
    if any('parallax' in c for c in clips):
        if not all('parallax' in c for c in clips) or clips[0]['parallax'] != clips[-1]['parallax']:
            raise ValueError('Parallax control must declare every state and restore the initial value')


def pacing(intervals_ns, median_ms):
    """Smallest number of delivered frames in any complete second, plus long-frame counts."""
    end = 0
    elapsed = 0
    worst = None
    for start, interval in enumerate(intervals_ns):
        while elapsed < 1_000_000_000 and end < len(intervals_ns):
            elapsed += intervals_ns[end]
            end += 1
        if elapsed < 1_000_000_000:
            break
        count = end - start - int(elapsed > 1_000_000_000)
        worst = count if worst is None else min(worst, count)
        elapsed -= interval
    return dict(worstSecondFrames=worst,
                aboveDoubleMedian=sum(t > 2 * median_ms * 1e6 for t in intervals_ns),
                below30FpsFrames=sum(t * 30 > 1_000_000_000 for t in intervals_ns),
                above50Ms=sum(t > 50_000_000 for t in intervals_ns))


def view_track(frames, seconds):
    """Sample actual submitted poses at matching times, independent of the number of frames rendered."""
    checks = []
    low, high = 180, 0
    elapsed = 0
    for index, frame in enumerate(frames):
        interval = int(frame['start_interval_ns'])
        if (index == 0 and interval != -1) or (index and interval < 0):
            raise ValueError('Discontinuous frame clock')
        elapsed += max(interval, 0)
        fov = float(frame['submitted_fov_y'])
        if not 0 < fov < 180:
            raise ValueError('Invalid submitted FOV')
        low, high = min(low, fov), max(high, fov)
        # The first frame at or after each half-second checkpoint. Keep its
        # actual delay so a stall cannot be mistaken for a different route.
        while len(checks) < seconds and elapsed >= (len(checks) + .5) * 1e9:
            xyz = [float(frame['camera_' + key]) for key in 'xyz']
            yaw, pitch = float(frame['camera_yaw']), float(frame['camera_pitch'])
            if not all(map(math.isfinite, [*xyz, yaw, pitch])):
                raise ValueError('Invalid recorded camera')
            checks.append(dict(ms=elapsed / 1e6, xyz=xyz, yaw=yaw, pitch=pitch, fovY=fov))
    if len(checks) != seconds:
        raise ValueError('Incomplete camera track')
    return dict(fovY=[low, high], checkpoints=checks)


def view_delta(a, b):
    pairs = list(zip(a['checkpoints'], b['checkpoints'], strict=True))
    return dict(maxTimeSkewMs=max(abs(x['ms'] - y['ms']) for x, y in pairs),
                maxBlocks=max(math.dist(x['xyz'], y['xyz']) for x, y in pairs),
                maxYawDegrees=max(abs(math.remainder(x['yaw'] - y['yaw'], 360)) for x, y in pairs),
                maxPitchDegrees=max(abs(x['pitch'] - y['pitch']) for x, y in pairs),
                maxFovDegrees=max(abs(x['fovY'] - y['fovY']) for x, y in pairs))


def verify_run(case, clips, mode, windows):
    from PIL import Image
    from profile_quality import distribution
    validate_clips(clips)
    frozen = json.loads((case / 'expected-rendering.json').read_text(encoding='utf8'))
    expected_settings = {k: frozen[k] for k in ('modules', 'resourcePacks', 'options')}
    for stage in ('start', 'finish'):
        effective = json.loads((case / f'effective-play-{stage}.json').read_text(encoding='utf8'))
        if effective != expected_settings:
            raise ValueError('Playthrough settings differ from the frozen input at ' + stage)
    rows = [json.loads(line) for line in (case / 'playthrough.jsonl').read_text(encoding='utf8').splitlines()]
    expected = [(c['name'], event) for c in clips for event in (
        ('reloaded', 'ready', 'complete') if c['action'] in ('SWITCH_PACK', 'RESTORE_PACK') else ('ready', 'complete'))]
    if (list(windows) != [c['name'] for c in clips] or [(r['name'], r['event']) for r in rows] != expected
            or any(a['epochMs'] > b['epochMs'] for a, b in zip(rows, rows[1:]))):
        raise ValueError('Incomplete or reordered playthrough')
    report = {}
    for clip in clips:
        name, action = clip['name'], clip['action']
        window = windows[name]
        folder = Path(window['directory'])
        metadata = dict(s.split('=', 1) for s in (folder/'METADATA.txt').read_text().splitlines() if '=' in s)
        events = {row['event']: row for row in rows if row['name'] == name}
        start = events['ready']
        end = events['complete']
        if 'reloaded' in events:
            reload = events['reloaded']['details']
            if (reload['ms'] <= 0 or not reload['packs']
                    or (reload['packs'] == frozen['resourcePacks']) != (action == 'RESTORE_PACK')):
                raise ValueError('Resource pack did not change or restore: ' + name)
        if 'parallax' in clip and start['details'].get('parallax') is not clip['parallax']:
            raise ValueError('Wrong parallax state: ' + name)
        if (metadata['profile-mode'] != mode or start['details']['warmFrames'] < 120
                or start['details']['ms'] < (15000 if clip is clips[0] else 3000)
                or window['seconds'] < clip['seconds'] - .25 or start['frame'] >= end['frame']
                or not (case / 'screenshots' / (name + '.png')).is_file()):
            raise ValueError('Missing measurement, warmup or screenshot: ' + name)
        x, y, z, yaw, pitch, fov = clip['start']
        pose = start['camera']
        if (len(pose) != 6 or not all(math.isfinite(n) for n in pose) or math.dist(pose[:3], [x, y + 1.62, z]) > .2
                or abs(math.remainder(pose[3] - yaw, 360)) > .1 or abs(pose[4] - pitch) > .1
                or pose[5] != fov or any(r.get('hover', False) != clip.get('hover', False) for r in (start, end))):
            raise ValueError('Wrong starting camera or hover mode: ' + name)
        final = end['camera']
        yaw, pitch, fov = clip['start'][3:] if action == 'TURN' else clip.get('look', clip['start'][3:])
        if (len(final) != 6 or not all(math.isfinite(n) for n in final)
                or abs(math.remainder(final[3] - yaw, 360)) > .1 or abs(final[4] - pitch) > .1 or final[5] != fov):
            raise ValueError('Wrong ending camera: ' + name)
        camera = window['cameraRange']
        extent = [camera[key][1] - camera[key][0] for key in ('camera_x', 'camera_y', 'camera_z', 'camera_yaw', 'camera_pitch')]
        travel = math.dist(start['camera'][:3], end['camera'][:3])
        if action in ('RUN', 'FLIGHT') and travel < (2 if action == 'RUN' else 5) * clip['seconds']:
            raise ValueError('Insufficient movement: ' + name)
        if action == 'RUN' and extent[1] < .8:
            raise ValueError('Missing jumps: ' + name)
        if action == 'TURN' and max(extent[3:]) < 10:
            raise ValueError('Missing turn: ' + name)
        if action in ('HOLD', 'RELIEF', 'SWITCH_PACK', 'RESTORE_PACK', 'BRAWL', 'WIND') and max(extent) > .01:
            raise ValueError('Unstable static camera: ' + name)
        scene = end['details']
        if (action == 'WIND' and scene.get('spawned') != 20
                or action == 'BRAWL' and (scene.get('spawned') != 48 or not scene.get('hurtOrDefeated'))
                or action == 'BUILD' and (scene.get('rows') != 36 or scene.get('changed', 0) < 720)):
            raise ValueError('Missing scene activity: ' + name)
        with Image.open(case / 'screenshots' / (name + '.png'), formats=['PNG']) as picture:
            # Live analysis yields tuples, the saved JSON contains lists.
            if len(window['dimensions']) != 1 or picture.size != tuple(window['dimensions'][0]):
                raise ValueError('Screenshot dimensions differ from the capture: ' + name)
            picture.verify()
        with (folder / 'frames.csv').open(newline='') as stream:
            frames = list(csv.DictReader(stream))
        if any(r['screen'] != 'none' for r in frames):
            raise ValueError('Open screen during gameplay: ' + name)
        times = [int(r['start_interval_ns']) for r in frames]
        stats = window['intervalMs']
        sample = [ns / 1e6 for ns in times if ns >= 0]
        if (len(times) != window['frameCount'] or not sample or stats != distribution(sample)
                or window['meanIntervalFps'] != 1000 / stats['mean']):
            raise ValueError('Frame table does not match the summary: ' + name)
        times = [ns for ns in times if ns >= 0]
        report[name] = dict(action=action, profile=mode, fps=window['meanIntervalFps'], intervalMs=stats,
                            unfocusedFrames=sum(r['focused'] != 'true' for r in frames),
                            view=view_track(frames, clip['seconds']),
                            **pacing(times, stats['p50']), host=window.get('noise'), mainQueue=window.get('baseGpu'),
                            slowIntervals=window.get('slowIntervals', []),
                            travelBlocks=travel, scene=end['details'], parallax=start['details'].get('parallax'),
                            reload=events.get('reloaded', {}).get('details'))
    return report


def observed_runtime(case):
    # The configured SER level belongs to the device. A pack option may
    # independently switch the world between one and two imaging passes.
    jvms, imaging = [], []
    with (case / 'console.log').open(encoding='utf8', errors='replace') as stream:
        for line in stream:
            if '/MODLAUNCHER]: JVM identified as ' in line:
                jvms.append(line.split('/MODLAUNCHER]: JVM identified as ', 1)[1].strip())
            if 'Default world pipeline:' in line and (match := re.search(r'\bimaging=(\S+)', line)):
                imaging.append(match[1])
            if 'CITY_COMPARISON world-ready' in line:
                imaging = imaging[-1:]
    if len(jvms) != 1 or not jvms[0]:
        raise ValueError('Expected a single JVM identity in ' + str(case))
    return jvms[0], sorted(set(imaging))


def pause_report(log, windows):
    """Match JVM stalls to the interval starting at each slow frame, including time after its CPU work."""
    collector = re.findall(r'\[gc *\] Using (.+)', log)
    if len(collector) != 1:
        raise ValueError('Expected one JVM collector in the pause log')
    pauses = []
    for line in log.splitlines():
        if 'Safepoint "' not in line:
            continue
        match = re.search(r'\[(\d+)ms\].*Safepoint "([^"]+)".*Total: (\d+) ns', line)
        if not match:
            raise ValueError('Missing timestamp or duration for a JVM safepoint')
        end, reason, duration = match.groups()
        end_ns = int(end) * 1_000_000
        pauses.append((end_ns - int(duration), end_ns, reason))

    def overlaps(frame):
        start = frame['startEpochMs'] * 1_000_000
        stop = start + round(frame['intervalMs'] * 1_000_000)
        points = []
        for left, right, reason in pauses:
            intersection = min(stop, right) - max(start, left)
            if intersection > 0:
                points.append(dict(reason=reason, overlapMs=intersection / 1e6))
        return dict(frame=frame['frame'], intervalMs=frame['intervalMs'], safepoints=points)

    return dict(collector=collector[0], clockResolutionMs=1,
                windows={name: [overlaps(frame) for frame in w.get('slowIntervals', [])]
                         for name, w in windows.items()})


def comparison_input(case):
    def read(name):
        return json.loads((case / (name + '.json')).read_text(encoding='utf8'))

    result, launch, core = read('result'), read('launch'), read('loaded-core')
    if (result['passed'] is not True or result['normalSave'] is not True or core['verified'] is not True
            or any((case/file).exists() for file in ('SYSTEM_MEMORY_STOP.json', 'DEVICE_LOST.json'))):
        raise ValueError('Incomplete run or unverified native core in ' + str(case))
    clips = read('playthrough')
    windows = read('analysis')['windows']
    controls = {key: launch[key] for key in (
        'fixtureSha256', 'probe', 'width', 'height', 'distance', 'profileMode', 'playFlags', 'vmOptions',
        'affinity', 'normalPriority', 'memoryMin', 'memoryMax', 'diagnostics', 'executionModes', 'allocationCensus')}
    java, imaging = observed_runtime(case)
    controls.update(java=java, renderPath=read('render-path'),
                    sourceInputs=[(entry['name'], entry['sha256']) for entry in launch['sourceInputs']],
                    clips=clips, settings=read('settings-input'), world={}, effective=read('effective-play-start'),
                    session=hashlib.sha256((case/'session.args').read_bytes()).hexdigest())
    for name, window in windows.items():
        folder = Path(window['directory']).resolve()
        if not folder.is_relative_to(case.resolve()):
            raise ValueError('Profile outside this run: ' + name)
        if (window['frameCount'] < 2 or window['intervalMs'] != result['windows'][name]
                or window['dimensions'] != [[launch['width'], launch['height']]]):
            raise ValueError('Frame table or resolution does not match the summary: ' + name)
        state = window['sceneState']
        controls['world'][name] = {key: state[key] for key in ('dimension', 'day_time', 'rain', 'thunder')}
    report = verify_run(case, clips, launch['profileMode'], windows)
    pauses = pause_report((case / 'pg-pauses.log').read_text(encoding='utf8'), windows)
    controls['reload'] = [r['reload']['packs'] for r in report.values() if r['reload']]
    started = read('process')['started']
    last = json.loads((case / 'playthrough.jsonl').read_text(encoding='utf8').splitlines()[-1])['epochMs'] / 1000
    return dict(case=case.name, product=launch['product'], core=core['sha256'], started=started, last=last,
                controls=controls, windows=report, pauses=pauses, imaging=imaging)


def split_attribute(controls, name):
    """Separate one effective Default pack value and its two containing digests."""
    if not re.fullmatch('[a-z][a-z0-9_]*', name):
        raise ValueError('Expected one ray-tracing attribute name')
    other = deepcopy(controls)
    module = 'render_pipeline.module.ray_tracing.'
    attrs = other['effective']['modules'][module + 'name']
    path = 'shaders/world/ray_tracing/default.zip'
    key = module + 'attribute.' + name
    if attrs.get(module + 'attribute.shader_pack_path') != path or key not in attrs:
        raise ValueError('No such active Default pack attribute: ' + name)
    settings = other['settings']
    entry = 'radiance/' + path + '.txt'
    if entry not in settings['files']:
        raise ValueError('Missing Default pack settings provenance')
    digests = (settings['files'].pop(entry), settings.pop('sha256'))
    if any(not re.fullmatch('[0-9a-f]{64}', digest or '') for digest in digests):
        raise ValueError('Invalid Default pack settings digest')
    return other, dict(value=attrs.pop(key), file=digests[0], archive=digests[1])


def compare(a1, b, a2, *, attribute=None):
    runs = (a1, b, a2)
    if not a1['started'] < a1['last'] < b['started'] < b['last'] < a2['started'] < a2['last']:
        raise ValueError('Runs must be independent and ordered A1, B, A2')
    if a1['product'] != a2['product'] or a1['core'] != a2['core']:
        raise ValueError('A1 and A2 require the same release and native core')
    if len({run['pauses']['collector'] for run in runs}) != 1:
        raise ValueError('Mismatched JVM collector')
    controls, candidate = a1['controls'], b['controls']
    if controls != a2['controls']:
        raise ValueError('A1 and A2 require identical comparison inputs')
    detail = {}
    if attribute is not None:
        if a1['product'] != b['product'] or a1['core'] != b['core']:
            raise ValueError('An attribute comparison requires one release and native core')
        if any(len(run['imaging']) != 1 for run in runs) or a1['imaging'] != a2['imaging']:
            raise ValueError('Expected one imaging path per run and matching A1/A2 paths')
        controls, left = split_attribute(controls, attribute)
        candidate, right = split_attribute(candidate, attribute)
        if any(left[k] == right[k] for k in left):
            raise ValueError('The requested attribute must change in both input and effective settings')
        detail['variation'] = dict(attribute=attribute, A=left, B=right)
    for key in sorted(controls.keys() | candidate.keys()):
        if key not in controls or key not in candidate or controls[key] != candidate[key]:
            raise ValueError('Mismatched comparison input: ' + key)
    deltas, views = {}, {}
    for name in a1['windows']:
        samples = [run['windows'][name] for run in runs]
        row = {}
        for key in ('mean', 'p50', 'p95', 'p99', 'max'):
            left, candidate, right = [sample['intervalMs'][key] for sample in samples]
            row[key] = dict(A1=left, B=candidate, A2=right, BMinusMidpoint=candidate - (left + right) / 2,
                            A2MinusA1=right - left, lowerThanBoth=candidate < min(left, right))
        deltas[name] = row
        left, candidate, right = [sample['view'] for sample in samples]
        views[name] = dict(BvsA1=view_delta(left, candidate), BvsA2=view_delta(right, candidate),
                           A2vsA1=view_delta(left, right))
    return dict(controls=controls, intervalsMs=deltas, viewDeltas=views, **detail,
                runs=[{k: v for k, v in run.items() if k != 'controls'} for run in runs])


def main():
    import sys
    if sys.argv[1:2] == ['compare']:
        parser = argparse.ArgumentParser(description='Check three completed playthroughs without launching a game.')
        parser.add_argument('cases', type=Path, nargs=3, metavar='CASE')
        parser.add_argument('--attribute', help='Vary one Default shader pack attribute on one frozen release')
        args = parser.parse_args(sys.argv[2:])
        try:
            out = compare(*(comparison_input(case) for case in args.cases), attribute=args.attribute)
            print(json.dumps(out, indent=2, allow_nan=False))
        except (OSError, KeyError, ValueError) as error:
            parser.error(str(error))
        return
    import vanilla_performance as launcher
    routes = json.loads(ROUTES.read_text(encoding='utf8'))
    parser = argparse.ArgumentParser(description=__doc__, epilog='Offline comparison: playthrough.py compare A1 B A2')
    parser.add_argument('route', choices=routes)
    parser.add_argument('--mode', choices=('TIMED', 'FRAME_ONLY'), default='FRAME_ONLY')
    parser.add_argument('--height', type=int, choices=(1440, 2160), default=1440)
    parser.add_argument('--java', choices=('project', 'system'), default='project',
                        help='Use the project JDK or the Java installation on PATH for this isolated run')
    parser.add_argument('--rr-mode', choices=('balanced', 'performance'), help='Override only the isolated RR preset')
    for key in ('product', 'fixture', 'settings'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--extra', type=Path)
    args = parser.parse_args()
    for name in ('fixture', 'settings'):
        source = getattr(args, name).resolve()
        if not source.is_relative_to(launcher.ROOT) or not source.is_file():
            parser.error(f'--{name} must be an existing archive inside the repository')
    if args.route == 'sunrise' and not args.extra:
        parser.error('The tilted sunrise fixture requires Extra and its registered inputs')
    override = rr_pipeline(args.settings, args.rr_mode) if args.rr_mode else None
    launcher.run(f'r32-{args.height}', plan='playthrough', group=args.route,
                 product=args.product, fixture=args.fixture, settings=args.settings,
                 pipeline_override=override, system_java=args.java == 'system',
                 extra_product=args.extra, input_names=('create', 'sable', 'aeronautics_bundled') if args.extra else (),
                 playthrough=routes[args.route], profile_mode=args.mode, diagnostics='basic', memory_max='16G',
                 memory_min='512M')


if __name__ == '__main__':
    main()
