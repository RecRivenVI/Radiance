"""Measure the SPBR glass bay and the separate Newport City optical route."""
import csv
import json
import struct
import zipfile

import numpy as np


STATIC = ('static-156', 'static-172', 'static-188', 'static-204')
FILMS = ('alpha', 'alpha-zoom', 'alpha-stack')
FILM_MOTION = ('alpha-turn', 'alpha-return')
SWEEPS = ('turn', 'strafe', 'far')
FORMATS = {'input-color': (97, 4), 'output-color': (97, 4), 'motion': (83, 2),
           'first-hit-depth': (76, 1), 'specular-distance': (76, 1), 'color-before-transparency': (97, 4)}
OUTPUT_SIZE = (2560, 1440)
# The pinned SPBR smooth glass has F0 = 11/255, a one-block thickness and air on both sides.
F0_SQRT = np.sqrt(11 / 255)
IOR = (1 + F0_SQRT) / (1 - F0_SQRT)


def inside_width(slope):
    """Lateral travel per unit incident slope for one block of glass (Snell's law)."""
    return 1 / np.sqrt(IOR**2 + (IOR**2 - 1) * (slope**2).sum(axis=-1, keepdims=True))


def slab_motion(slope, translation, focal):
    # Both exterior segments have the same slope. Solve for the previous pixel
    # viewing the same point on z=63, without using the renderer's virtual depth.
    outside = 63 - .5 - 1
    target = slope * (outside + inside_width(slope)) + translation
    previous = slope
    for _ in range(4):
        previous = target / (outside + inside_width(previous))
    return -(previous - slope) * focal


def strafe_error(frame):
    position, previous = frame['camera'], frame['previous']
    delta = position - previous
    if not np.allclose(delta, (.125, 0, 0)) or not np.isclose(position[2], .5):
        raise ValueError('The test camera must move 1/8 block parallel to the near face')
    w, h, x, y = frame['region']
    rows, cols = np.indices(frame['motion'].shape[:2])
    center = np.stack((cols + x + .5, rows + y + .5), axis=-1) + frame['jitter']
    slope = -((center - (w / 2, h / 2)) / frame['focal'])
    entry = position[:2] + slope * 47.5
    exit_point = entry + slope * inside_width(slope)
    back = exit_point + slope * 14
    # Ignore the SPBR bevels, the protruding quartz rows and the recessed white columns.
    mask = (np.abs(slope) < (.135, .083)).all(axis=-1)
    for point in (entry, exit_point):
        mask &= (np.abs(point % 1 - .5) < .4).all(axis=-1)
    mask &= (np.abs(back % 1 - .5) < .33).all(axis=-1)
    mask &= (np.floor(back[..., 1]) % 5 != 3) & (np.floor(back[..., 0]) % 4 != 3)
    mask &= np.abs(frame['first-hit-depth'][..., 0] - 47.5) < .1
    if mask.sum() < 1000:
        raise ValueError('Insufficient unobstructed glass samples')
    expected = slab_motion(slope[mask], delta[:2], frame['focal'])
    return np.linalg.norm(frame['motion'][mask] - expected, axis=-1)


def read_frame(archive, prefix, *, depth=False):
    def read(name):
        return archive.read(prefix + '/' + name)

    def rows(name):
        return [line.split() for line in read(name).decode().splitlines() if line.strip()]

    if read('status.txt').strip() != b'COMPLETE' or read('backend.txt').strip() != b'DLSS-RR':
        raise ValueError(f'Incomplete or unexpected reconstruction backend at {prefix}')
    regions = {key: tuple(map(int, values)) for key, *values in rows('image-regions.tsv')}
    images = {key: tuple(map(int, values)) for key, *values in rows('images.tsv')}
    frame = {}
    formats = dict(FORMATS, depth=(76, 1)) if depth else FORMATS
    for key, (fmt, channels) in formats.items():
        width, height, actual, size = images[key]
        output = key == 'output-color'
        w, h, x, y = regions[key]
        if ((w, h) != (OUTPUT_SIZE if output else (1485, 835)) or
                (not output and (regions[key] != regions['motion'] or images[key][:2] != images['motion'][:2])) or
                abs(w - width - x * 2) > 1 or abs(h - height - y * 2) > 1 or
                actual != fmt or size != width * height * channels * 2):
            raise ValueError(f'Unexpected {key} extent or format at {prefix}')
        data = np.frombuffer(read(key + '.bin'), '<f2').reshape(height, width, channels)
        if not np.isfinite(data).all():
            raise ValueError(f'Non-finite {key} at {prefix}')
        frame[key] = data.astype('f4')
    camera = rows('current-camera.txt')
    previous = rows('previous-camera.txt')
    w, h = regions['motion'][:2]
    frame.update(region=regions['motion'], serial=int(rows('sampling.txt')[0][1]),
                 camera=np.array(camera[3][1:], float), previous=np.array(previous[3][1:], float),
                 jitter=np.array(camera[0][1:], float),
                 viewAxes=np.array([row[:3] for row in camera[5:8]], float),
                 focal=np.array([float(camera[13][0]) * w, -float(camera[14][1]) * h]) / 2)
    return frame


def luminance(color):
    # A bounded, fixed scale for HDR readbacks. This is not display RGB8 or an exposure adjustment.
    y = np.maximum(0., color[..., :3] @ np.array([.2126, .7152, .0722], 'f4'))
    return 255 * np.sqrt(y / (1 + y))


def water_sky_statistics(rgb):
    # The lower part of this view sees sky through the side of the pool.
    # Horizontal differences reject its vertical gradient. The row median
    # tolerates isolated particles without hiding a noisy field of pixels.
    if rgb.shape != (OUTPUT_SIZE[1], OUTPUT_SIZE[0], 3) or rgb.dtype != np.uint8:
        raise ValueError('The water sky reference requires a 2560x1440 RGB8 screenshot')
    patch = rgb[1000:1188, 580:1980].mean(axis=2)
    mean = float(patch.mean())
    noise = float(np.median(np.std(np.diff(patch, axis=1), axis=1)))
    return dict(meanRGB8=mean, rowNoiseRGB8=noise, passed=10 < mean < 220 and noise < 2.)


def pane_first_surface(frame):
    """Independent geometric depth from inside the isolated 2/16-block post."""
    position = frame['camera']
    if not np.allclose(position, (20.5, 66.6825, .5), rtol=0., atol=1e-5):
        raise ValueError('The camera must be centered inside the lime pane')
    w, h, left, top = frame['region']
    first = frame['first-hit-depth'][..., 0]
    u = (np.arange(first.shape[1]) + left + .5 + frame['jitter'][0] - w / 2) / frame['focal'][0]
    v = (h / 2 - np.arange(first.shape[0])[:, None] - top - .5 - frame['jitter'][1]) / frame['focal'][1]
    right, up, back = frame['viewAxes']
    # View depth uses an unnormalised direction with forward component 1.
    dx, dy, dz = (u * right[i] + v * up[i] - back[i] for i in range(3))
    inv_side = np.maximum(np.abs(dx), np.abs(dz)) * 16
    inv_cap = np.maximum(dy / (67 - position[1]), -dy / (position[1] - 66))
    error = np.abs(first - 1 / np.maximum(inv_side, inv_cap))
    # Only a real corner can immediately intercept the reflected ray.
    # In this view z points along the horizontal screen axis.
    if not np.allclose(right, (0., 0., 1.), atol=1e-6):
        raise ValueError('The pane must be viewed along the positive X axis')
    distance = frame['specular-distance'][..., 0]
    close = (distance > 0) & (distance < 1e-4)
    edge_pixels = np.abs(np.abs(dx) - np.abs(dz)) * frame['focal'][0]
    stray = int(np.count_nonzero(close & (edge_pixels > 1.)))
    # One R16F interval at depths [1/16, 1/8) is 1/16384 of a block.
    return dict(pixels=first.size, maxError=float(error.max()), strayMicroHits=stray,
                passed=stray == 0 and bool(np.all(error < 1e-4)))


def pane_streak_rows(rgb):
    """Measure the 75 px diagonal and compare it with its two adjacent strips."""
    if rgb.shape != (OUTPUT_SIZE[1], OUTPUT_SIZE[0], 3) or rgb.dtype != np.uint8:
        raise ValueError('The pane reference requires a 2560x1440 RGB8 screenshot')
    y = np.arange(340, 1260)[:, None]
    x = 1975 + np.rint((y - 340) * .368).astype(int) + np.arange(-112, 113)
    red, green, blue = np.moveaxis(rgb[y, x].astype(np.int16), -1, 0)
    yellow = (np.minimum(green, red) - blue > 12) & (red > 16) & (green > 18)
    left, band, right = np.split(yellow, 3, axis=1)
    found = band.any(axis=1)
    # The spectator overlaps the upper part of the post. Its broad reflection
    # covers the neighbouring strips too. Only the upper half needs that check.
    isolated = found & (left.mean(axis=1) < .5) & (right.mean(axis=1) < .5)
    # A detached thin streak can coexist with a reflection in the adjacent strip.
    # Re-centre a strip of the same width on each hit and check its two ends.
    middle = np.arange(band.shape[1], 2 * band.shape[1])
    radius = band.shape[1] // 2
    detached = (band & ~yellow[:, middle - radius] & ~yellow[:, middle + radius]).any(axis=1)
    suspect = found.copy()
    upper = slice(0, len(found) // 2)
    suspect[upper] = isolated[upper] | detached[upper]
    return dict(yellowRows=int(found.sum()), isolatedRows=int(isolated.sum()), streakRows=int(suspect.sum()))


def pane_statistics(frame, rgb):
    # Upper-left strip inside the thin pane, away from all real corners.
    window = reflection_window(frame, (430, 108, 605, 184))
    rows = pane_streak_rows(rgb)
    return dict(window, **rows, passed=(.08 < window['firstMedian'] < .09 and window['nearest'] > .01
                and window['nearGuides'] == 0 and rows['streakRows'] < 10))


def verify_water(case):
    from PIL import Image

    report = json.loads((case / 'world-materials.json').read_text(encoding='utf8'))
    camera = report['water-exit-tir-camera']
    views = {k.removesuffix('-camera') for k in report if k.endswith('-camera')}
    shots = {p.stem for p in (case / 'screenshots').glob('*.png')}
    if (report['mode'] != 'media' or not report['passed'] or len(views) != 20 or shots != views
            or camera['fluid'] != 'WATER' or not np.allclose(camera['position'], (.5, 66.82, .5))):
        raise ValueError('Missing submerged view or incomplete media sweep')
    log = (case / 'console.log').read_text(encoding='utf8', errors='replace')
    if 'RR viewport=1 input=1485x835 output=2560x1440' not in log:
        raise ValueError('Unexpected water reconstruction preset')
    with Image.open(case / 'screenshots/water-exit-tir.png') as image:
        sky = water_sky_statistics(np.asarray(image.convert('RGB')))
    with zipfile.ZipFile(case / 'client-evidence.zip') as archive:
        frame = optical_capture(archive, 'pane-camera-inside')
    with Image.open(case / 'screenshots/pane-camera-inside.png') as image:
        pane = pane_statistics(frame, np.asarray(image.convert('RGB')))
    surface = pane_first_surface(frame)
    return dict(sky, screenshots=len(shots), pane=pane, post=surface,
                passed=sky['passed'] and pane['passed'] and surface['passed'])


def film_statistics(frames):
    depth = np.stack([f['depth'] for f in frames])
    front = np.abs(depth - 8.) < .05
    rear = np.abs(depth - 10.) < .05
    output = np.stack([f['luma'] for f in frames])
    alternates = np.all(front[1:] != front[:-1], axis=0)
    # High spatial frequencies include image detail as well as grain.
    mean = output.mean(axis=0)
    neighbors = (mean[1:-1, :-2] + mean[1:-1, 2:] + mean[:-2, 1:-1] + mean[2:, 1:-1]) / 4
    return dict(frontFraction=float(front.mean()), rearFraction=float(rear.mean()),
                alternatingFraction=float(alternates.mean()),
                changedFraction=float(np.mean([f['changed'] for f in frames])),
                contrast=float(mean.std()),
                outputLumaStd=float(output.std(axis=0).mean()),
                highFrequency=float(np.abs(mean[1:-1, 1:-1] - neighbors).mean()))


def film_motion(upright, sweep, restored):
    """The 30-degree bay rotates through two degrees and returns to the exact initial pose."""
    before = np.mean([f['luma'] for f in upright], axis=0)
    after = np.mean([f['luma'] for f in restored], axis=0)
    differences = []
    for frame in sweep:
        image = frame['luma']
        neighbors = (image[1:-1, :-2] + image[1:-1, 2:] + image[:-2, 1:-1] + image[2:, 1:-1]) / 4
        differences.append(float(np.abs(image[1:-1, 1:-1] - neighbors).mean()))
    return dict(turnMinMotion=min(f['dx'] for f in sweep), turnHighFrequency=float(np.mean(differences)),
                returnMaxMotion=max(abs(f['dx']) for f in restored),
                returnMeanError=float(np.abs(after - before).mean()),
                returnContrastRatio=float(after.std() / max(.001, float(before.std()))))


def play_coverage_ok(films, motion):
    # Check the output as well as the stochastic input. An averaged flat image
    # passes the grain checks alone but loses the bookcase behind both sheets.
    return (stochastic_coverage_ok(films)
            and all(v['outputLumaStd'] < .55 and v['highFrequency'] < 1.6
                    and v['contrast'] > (1.9 if k == 'alpha-stack' else 3.5) for k, v in films.items())
            and motion['turnMinMotion'] > 2.5 and motion['returnMaxMotion'] < .1
            and motion['turnHighFrequency'] < 2.5 and motion['returnMeanError'] < 2.
            and .75 < motion['returnContrastRatio'] < 1.25)


def optical_capture(archive, label):
    captures = [n.rsplit('/', 1)[0] for n in archive.namelist()
                if n.startswith('radiance-world-captures/') and n.endswith('/request.accepted')
                and archive.read(n).strip() == label.encode()]
    if len(captures) != 1:
        raise ValueError(f'Expected one {label} optical readback')
    return read_frame(archive, captures[0] + '/frame-1', depth=True)


def reflection_window(frame, bounds):
    # Read the *input* of reconstruction. A zero denotes a missing measurement.
    # Tiny positive distances on this unobstructed part of a pane are self hits.
    x0, y0, x1, y1 = bounds
    _, _, left, top = frame['region']
    a = frame['specular-distance'][..., 0]
    if not (left <= x0 < x1 <= left + a.shape[1] and top <= y0 < y1 <= top + a.shape[0]):
        raise ValueError('Optical aperture lies outside the captured region')
    crop = np.s_[y0-top:y1-top, x0-left:x1-left, 0]
    hits, first = (frame[key][crop] for key in ('specular-distance', 'first-hit-depth'))
    return dict(pixels=hits.size, missing=int(np.sum(hits == 0)),
                microHits=int(np.sum((hits > 0) & (hits < 1e-4))), firstMedian=float(np.median(first)),
                nearest=float(hits.min()), median=float(np.median(hits)),
                nearGuides=int(np.sum(frame['depth'][crop] < .1)))


def tilted_statistics(frame):
    # The near exit surface is ~0.065 blocks away. Its reflected ray must
    # reach the opposite face or beyond, even on transmitted samples.
    window = reflection_window(frame, (219, 192, 413, 598))
    _, _, left, top = frame['region']
    motion = frame['motion'][192-top:598-top, 219-left:413-left]
    residual = float(np.percentile(np.linalg.norm(motion, axis=-1), 95))
    return dict(window, motionP95=residual, passed=(.06 < window['firstMedian'] < .07
                and window['nearest'] > .1 and window['nearGuides'] == 0 and residual < .01))


def temporal_stats(frames):
    """Measure drift of the time-varying part, excluding the fixed glass pattern."""
    residual = frames.astype(np.float32) - frames.mean(axis=0, dtype=np.float32)
    sigma = float(np.sqrt(np.mean(residual**2)))
    offsets = {}
    for lag in (1, 4, 8, 16):
        a = residual[:-lag, :, 1:-1]
        b = residual[lag:]
        energy = np.mean(a * a)
        offsets[str(lag)] = float(np.mean(a * (b[:, :, 2:] - b[:, :, :-2])) / max(energy, 1e-4))
    return dict(sigma=sigma, rightMinusLeft=offsets)


def canvas_frames(archive, count):
    # Display audits expose the linear 16-bit canvas before output encoding.
    # Convert exactly like a Radiance SDR screenshot, without serializing the game.
    accepted = [n for n in archive.namelist()
                if n.startswith('radiance-display-captures/') and n.endswith('/request.accepted')]
    if count != 48 or len(accepted) != 1 or archive.read(accepted[0]).split() != [
            b'canvas-series', b'48', b'504', b'0', b'560', b'1440']:
        raise ValueError('Unexpected stationary canvas request')
    root = accepted[0].rsplit('/', 1)[0]
    for i in range(1, count + 1):
        def read(name):
            return archive.read(f'{root}/frame-{i}/{name}')

        size = 560 * 1440 * 8
        if (read('status.txt').strip() != b'COMPLETE' or read('backend.txt').strip() != b'DISPLAY'
                or read('image-regions.tsv').split() != [b'display-canvas', b'2560', b'1440', b'504', b'0']
                or read('images.tsv').split() != [b'display-canvas', b'560', b'1440', b'97', str(size).encode()]):
            raise ValueError(f'Unexpected stationary capture at frame {i}')
        serial = int(read('sampling.txt').split()[1])
        camera = read('current-camera.txt').splitlines()[3:]
        stamp = int(read('record-ns.txt'))
        linear = np.frombuffer(read('display-canvas.bin'), dtype='<f2').reshape(1440, 560, 4)
        if not np.isfinite(linear[..., :3]).all():
            raise ValueError(f'Non-finite stationary capture at frame {i}')
        yield serial, camera, stamp, (linear[..., :3].astype(np.float32).clip(0, 1) * 255 + .5).astype(np.uint8)


def stationary_glass(frames):
    from PIL import Image

    rois = {'wall': (798, 178, 920, 500), 'edge': (755, 500, 835, 1004), 'shadow': (849, 1162, 965, 1268)}
    pieces = {k: [] for k in rois}
    times, indices = [], []
    locked = None
    for serial, camera, stamp, rgb in frames:
        if not camera or (locked is not None and camera != locked):
            raise ValueError('Camera changed in stationary sequence')
        locked = camera
        times.append(stamp)
        indices.append(serial)
        luma = np.asarray(Image.fromarray(rgb).convert('L'))
        for key, (x, y, right, bottom) in rois.items():
            pieces[key].append(luma[y:bottom, x-504:right-504].copy())
    if len(times) != 48 or not np.all(np.diff(indices) == 1) or not np.all(np.diff(times) > 0):
        raise ValueError('Incomplete or reordered stationary sequence')
    stats = {name: temporal_stats(np.stack(series)) for name, series in pieces.items()}
    return dict(first=indices[0], last=indices[-1], regions=stats,
                recordIntervalMedianMs=float(np.median(np.diff(times)) / 1e6),
                recordIntervalMaxMs=float(np.max(np.diff(times)) / 1e6))


def sight_profile(folder, sight):
    with (folder / 'frames.csv').open(encoding='utf8') as frames:
        data = list(csv.DictReader(frames))
    if len(data) < 2:
        raise ValueError('Empty optical profile')
    # Spectator flight increases the configured vertical FOV by 10%.
    camera = [sight['x'], sight['y'] + 1.62, sight['z'], (sight['yaw'] + 180.) % 360. - 180.,
              sight['pitch'], sight['fov'] * 1.1]
    for row in data:
        sample = [float(row[k]) for k in ('camera_x', 'camera_y', 'camera_z', 'camera_yaw',
                                           'camera_pitch', 'submitted_fov_y')]
        if (row['world'] != 'true' or row['failed'] != 'false' or row['render_distance'] != '32'
                or (row['width'], row['height']) != ('2560', '1440') or float(row['sdk_generated_fps']) != 0
                or not np.allclose(sample, camera, rtol=0, atol=.001)):
            raise ValueError(f'Unexpected view, render size or frame state in {folder}')
    intervals = np.array([int(row['start_interval_ns']) for row in data[1:]]) / 1e6
    if np.any(intervals <= 0):
        raise ValueError('Invalid optical frame interval')
    return dict(frames=len(data), fps=float(1000 / intervals.mean()), p99Ms=float(np.percentile(intervals, 99)))


def secondary_identity(rows):
    # All four counters are published together when the GPU has completed a frame.
    keys = ('returns', 'glass-reflections', 'glass-mismatches', 'pixel-mismatches')
    frames = {}
    for row in rows:
        stage = row['stage']
        if not stage.startswith('transport.secondary.first-'):
            continue
        name = stage.removeprefix('transport.secondary.first-')
        if name not in keys:
            continue
        entry = frames.setdefault(int(row['frame']), {})
        if name in entry:
            raise ValueError('Duplicate optical return counter')
        entry[name] = int(row['count'])
    if not frames or any(len(entry) != len(keys) for entry in frames.values()):
        raise ValueError('Missing optical return counters')
    for entry in frames.values():
        if (any(count < 0 for count in entry.values())
                or entry['glass-reflections'] > entry['returns']):
            raise ValueError('Invalid optical return counts')
    totals = {name: sum(e[name] for e in frames.values()) for name in keys}
    passed = (0 < totals['glass-reflections'] < totals['returns']
              and totals['glass-mismatches'] == totals['pixel-mismatches'] == 0)
    return dict(totals, frames=len(frames), passed=passed)


def measure(case, *, audit=False, play_optics=False):
    report = json.loads((case / 'world-materials.json').read_text(encoding='utf8'))
    stochastic = report['mode'] == 'optical-coverage'
    city = report['mode'] == 'optical-city'
    balance = report['mode'] == 'optical-balance'
    shots = set(report['opticalShots'])
    cost = report['mode'] == 'optical-cost'
    if cost:
        scenes = ('open1', 'clear', 'window', 'tint', 'open2')
        required = {s + '-190.png' for s in scenes}
    elif balance:
        scenes = ('interior', 'street', 'facade')
        required = {'interior-190.png', 'interior-248.png', 'interior-268.png', 'interior-340.png',
                    'street-190.png', 'facade-190.png'}
    elif city:
        required = {f'city-{i}.png' for i in (160, 330, *range(350, 399, 6), 404, 510)}
    else:
        required = {name + '-150.png' for name in FILMS}
        if play_optics:
            required.update(('alpha-zoom-181.png', 'alpha-zoom-212.png'))
        if not stochastic:
            required.update(f'tint-{i}.png' for i in (224, 230, 246, 254, 262, 270, 275, 286, 350))
            required.update(f'strafe-{i}.png' for i in (115, 138, 150, 163, 220))
            required.update(('clear-150.png', 'open-150.png', 'far-150.png', 'zoom-150.png'))
    if shots != required:
        raise ValueError('Incomplete glass, motion or coverage views')
    groups, seen = {}, set()
    static, residual, distances, coverage = [], [], [], {}
    with zipfile.ZipFile(case / 'client-evidence.zip') as archive:
        for shot in shots:
            with archive.open('screenshots/' + shot) as image:
                header = image.read(24)
                if (len(header) != 24 or header[:8] != b'\x89PNG\r\n\x1a\n'
                        or struct.unpack('>II', header[16:24]) != OUTPUT_SIZE):
                    raise ValueError(f'Unexpected screenshot size in {shot}')
        if city:
            return dict(screenshots=len(shots), cityReady=bool(report.get('cityReady')))
        if balance or cost:
            profiles, checks = {}, {}
            expected = {f'optics-{s}-{m}': (s, m) for s in scenes for m in ('FRAME_ONLY', 'TIMED')}
            for meta in (case / 'profiles').glob('*/METADATA.txt'):
                fields = dict(row.split('=', 1) for row in meta.read_text(encoding='utf8').splitlines() if '=' in row)
                scene = fields['scene']
                if scene in profiles or scene not in expected or fields['profile-mode'] != expected[scene][1]:
                    raise ValueError('Unexpected or repeated optical profile')
                view = report['opticalShots'][expected[scene][0] + '-190.png']
                profiles[scene] = sight_profile(meta.parent, view)
                if audit and balance and fields['profile-mode'] == 'TIMED':
                    with (meta.parent / 'counters.csv').open(encoding='utf8') as stream:
                        checks[scene] = secondary_identity(csv.DictReader(stream))
            if profiles.keys() != expected.keys():
                raise ValueError('Incomplete optical profiles')
            measurements = dict(screenshots=len(shots), profiles=len(profiles), timing=profiles,
                                cityReady=all(report.get(s + 'Ready') for s in scenes))
            if cost:
                return measurements
            if audit:
                if len(checks) != len(scenes):
                    raise ValueError('Incomplete secondary audit')
                measurements['secondaryIdentity'] = checks
            frame = optical_capture(archive, 'interior')
            if json.loads((case / 'city-input.json').read_text(encoding='utf8'))['tilted']:
                measurements['tiltedReflection'] = tilted_statistics(frame)
                measurements['stationary'] = stationary_glass(canvas_frames(archive, report['stationarySamples']))
            return dict(measurements, serial=frame['serial'])
        for name in archive.namelist():
            if name.startswith('radiance-world-captures/') and name.endswith('/request.accepted'):
                key = archive.read(name).decode().strip()
                if key in groups:
                    raise ValueError(f'Duplicate capture {key}')
                groups[key] = name.rsplit('/', 1)[0]
        expected = set(FILMS if stochastic else STATIC + SWEEPS + FILMS)
        if play_optics:
            expected.update(FILM_MOTION)
        if groups.keys() != expected:
            raise ValueError(f'Unexpected optical capture set {groups.keys()}')
        for label, directory in groups.items():
            last = None
            for i in range(1, 9):
                f = read_frame(archive, f'{directory}/frame-{i}')
                serial = f['serial']
                if serial in seen or (last is not None and serial != last + 1):
                    raise ValueError(f'Duplicate or missing frame in {label}')
                last = serial
                seen.add(serial)
                depth = f['first-hit-depth'][..., 0]
                if label in STATIC:
                    mask = np.abs(depth - 47.5) < .1
                    if mask.mean() < .8 or not np.allclose(f['camera'], (.5, 96.62, .5)):
                        raise ValueError('Stationary window missed the glass')
                    hit = f['specular-distance'][..., 0][mask]
                    distances.append(float(np.mean((hit > 0) & (hit < 60000))))
                    static.append(luminance(f['output-color'])[27:-27, 66:-67])
                elif label == 'strafe':
                    residual.append(strafe_error(f))
                elif label in FILMS + FILM_MOTION:
                    area = np.s_[30:-30, 50:-50]
                    changed = np.any(f['input-color'][area][..., :3] != f['color-before-transparency'][area][..., :3], axis=-1)
                    coverage.setdefault(label, []).append(dict(depth=depth[area], changed=changed.mean(),
                        dx=float(np.median(f['motion'][area][..., 0])),
                        luma=luminance(f['output-color'])[52:-52, 86:-86]))
                elif label == 'far' and np.mean(np.abs(depth - 103.5) < .15) < .25:
                    raise ValueError('Far glass missing')
                elif label == 'turn' and np.median(np.abs(f['motion'][..., 0])) < .5:
                    raise ValueError('Missing camera rotation')
    result = dict(frames=len(seen), screenshots=len(shots), stochastic=stochastic,
                  coverage={name: film_statistics(coverage[name]) for name in FILMS})
    if play_optics:
        result['filmMotion'] = film_motion(coverage['alpha-zoom'], coverage['alpha-turn'], coverage['alpha-return'])
    if not stochastic:
        errors = np.concatenate(residual)
        result.update(staticLumaStd=float(np.std(static, axis=0).mean()),
                      finiteReflectionHitFraction=float(np.mean(distances)), strafeSamples=len(errors),
                      strafeErrorP50=float(np.median(errors)), strafeErrorP95=float(np.percentile(errors, 95)))
    return result


def stochastic_coverage_ok(films):
    # At half coverage, a fixed even/odd pattern can pass the mean test.
    # Four independently ordered pairs strictly alternate with probability 1/8.
    return (all(.48 < row['frontFraction'] < .52 and row['changedFraction'] < .01
                and row['alternatingFraction'] < .25 for row in films.values())
            and .22 < films['alpha-stack']['rearFraction'] < .28)


def verify(case, *, audit=False, play_optics=False):
    result = measure(case, audit=audit, play_optics=play_optics)
    if play_optics:
        # Stochastic glass only writes a finite reflected hit on the Fresnel branch.
        # The normal-incidence bay uses F0 = 11/255. A dual trace must fail here.
        result['stochastic'] = True
        result['passed'] = (abs(result['finiteReflectionHitFraction'] - 11 / 255) < .005
                            and result['strafeErrorP95'] < .02
                            and play_coverage_ok(result['coverage'], result['filmMotion']))
        return result
    if 'cityReady' in result:
        passed = result['cityReady']
        if 'secondaryIdentity' in result:
            passed = passed and all(check['passed'] for check in result['secondaryIdentity'].values())
        if 'tiltedReflection' in result:
            passed = passed and result['tiltedReflection']['passed']
        return dict(result, passed=passed)
    films = result['coverage']
    if result['stochastic']:
        # 128/255 foreground, a second 128/255 sheet visible on uncovered samples.
        result['passed'] = stochastic_coverage_ok(films)
        return result
    # The reflection wall fills the test aperture. Exclude sky misses and
    # require both real coverage composition and a subpixel motion match.
    result['passed'] = (result['finiteReflectionHitFraction'] >= .9
                        and result['strafeErrorP95'] < .02
                        and all(row['frontFraction'] > .95 and row['changedFraction'] > .95
                                for row in films.values()))
    return result
