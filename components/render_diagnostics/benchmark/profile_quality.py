"""Validate a complete frame capture before interpreting its CPU/GPU distributions.

No tail trimming, cross-clock subtraction or summation of overlapping domains.
"""
import argparse
import csv
import gzip
import json
import math
from collections import defaultdict
from pathlib import Path


def distribution(values):
    ordered = sorted(values)
    if not ordered:
        return {"samples": 0}
    return dict(samples=len(ordered), mean=sum(ordered) / len(ordered),
                p50=ordered[math.ceil(len(ordered) * .5) - 1],
                p95=ordered[math.ceil(len(ordered) * .95) - 1],
                p99=ordered[math.ceil(len(ordered) * .99) - 1], max=ordered[-1])


def profile_table(directory, name):
    plain = directory / name
    compressed = directory / (name + '.gz')
    if plain.is_file() == compressed.is_file():
        raise ValueError('Missing or ambiguous profile table: ' + str(plain))
    if plain.is_file():
        return plain.open(encoding='utf8', newline='')
    return gzip.open(compressed, 'rt', encoding='utf8', newline='')


def _slow_intervals(frames, stages, inclusive, waits, limit):
    """Join a start-to-start interval to the tick it contains, then follow the recorded worker owner."""
    def ms(name, token, table=stages):
        ns = table.get(name, {}).get(token)
        return ns / 1e6 if ns is not None else None

    def largest(token, prefix, *, subset=None):
        samples = ((values[token], key[len(prefix):]) for key, values in stages.items()
                   if key.startswith(subset or prefix) and token in values)
        ns, name = max(samples, default=(0, None))
        return dict(stage=name, selfMs=ns / 1e6) if name else None

    result = []
    # The writer puts start[n+1] - start[n] on row n+1. The final tick has no successor.
    ordered = sorted(zip(frames, frames[1:]), key=lambda pair: -int(pair[1]['start_interval_ns']))
    for tick, successor in ordered[:limit]:
        token = int(tick['frame'])
        row = dict(frame=token, intervalMs=int(successor['start_interval_ns']) / 1e6,
                   wallMs=int(tick['wall_ns']) / 1e6, startEpochMs=int(tick['start_epoch_ms']),
                   camera=[float(tick[k]) for k in ('camera_x', 'camera_y', 'camera_z', 'camera_yaw', 'camera_pitch')])
        # FRAME_ONLY has no nested timers. Its FRAME_OTHER is the entire tick.
        if 'java/WORLD_RENDER_OTHER' in stages:
            row.update(java=largest(token, 'java/'), runAllTasksMs=ms('java/RUN_ALL_TASKS', token),
                       fuseMs=ms('0/world.fuse', token), waits=[])
            for operation, owner, duration in waits.get(token, ()):
                # CPU time inside a module can include a wait. Compare its matching GPU sample separately.
                module = largest(owner, '0/', subset='0/render_pipeline.module.')
                if module:
                    module['gpuMs'] = ms('3/' + module['stage'], owner)
                row['waits'].append(dict(operation=operation, owner=owner, blockedMs=duration / 1e6,
                                         wakeMs=ms('0/frame-worker.worker-wake', owner),
                                         executeMs=ms('0/frame-worker.execute', owner),
                                         producerWakeMs=ms('0/frame-worker.producer-wake', owner),
                                         worldPrepareMs=ms('0/pt.world-prepare', owner, inclusive),
                                         prepare=largest(owner, '0/pt.', subset=('0/pt.prepare.', '0/pt.metadata.',
                                                                                '0/pt.medium.')),
                                         module=module))
        result.append(row)
    return result


def analyze(directory, allow_absent_world=False, *, slow_count=0):
    directory = Path(directory)
    status = dict(line.split('=', 1) for line in (directory / 'STATUS.txt').read_text().splitlines() if '=' in line)
    if status.get('finished') != 'true' or status.get('valid-cpu-sample') != 'true':
        raise ValueError('Incomplete or invalid CPU capture: ' + str(directory))
    with (directory / 'frames.csv').open(newline='') as source:
        frames = list(csv.DictReader(source))
    tokens = [int(row['frame']) for row in frames]
    if not tokens or tokens != list(range(tokens[0], tokens[0] + len(tokens))):
        raise ValueError('Missing/duplicate/out-of-order frame token')
    if int(status['recorded-frames']) != len(tokens):
        raise ValueError('Frame count differs from completed writer status')
    if any(row['failed'] != 'false' or (not allow_absent_world and row['world'] != 'true') for row in frames):
        raise ValueError('Failed frame or missing world')
    per_frame = defaultdict(lambda: defaultdict(int))
    inclusive = defaultdict(lambda: defaultdict(int))
    work = defaultdict(lambda: [0, 0])
    invocations = defaultdict(int)
    with profile_table(directory, 'timings.csv') as source:
        for row in csv.DictReader(source):
            token, domain, label = int(row['frame']), row['domain'], row['stage']
            if domain in ('8', '9'):
                continue
            key = domain + '/' + label
            invocations[key] += 1
            if token in range(tokens[0], tokens[-1] + 1):
                per_frame[key][token] += int(row['self_ns'] if domain in ('java', '0', 'observer') else row['inclusive_ns'])
                inclusive[key][token] += int(row['inclusive_ns'])
    waits = defaultdict(list)
    pending = {}
    with profile_table(directory, 'counters.csv') as source:
        for row in csv.DictReader(source):
            token, label = int(row['frame']), row['stage']
            if token in range(tokens[0], tokens[-1] + 1):
                # These paired counters are timestamps and a token, not byte counts.
                # Both names use the same native 80-byte field but different prefixes.
                if label.startswith('frame-worker.wait-interval/'):
                    if not slow_count:
                        continue
                    duration = int(row['bytes']) - int(row['count'])
                    if duration < 0 or token in pending:
                        raise ValueError(f'Invalid worker wait at frame {token}')
                    pending[token] = label, duration
                    continue
                if label.startswith('frame-worker.wait-owner/'):
                    if not slow_count:
                        continue
                    operation = label.split('/', 1)[1]
                    if token not in pending or pending[token][0] != ('frame-worker.wait-interval/' + operation)[:79]:
                        raise ValueError(f'Unmatched worker owner at frame {token}')
                    waits[token].append((operation, int(row['count']), pending.pop(token)[1]))
                    continue
                work[row['stage']][0] += int(row['count'])
                work[row['stage']][1] += int(row['bytes'])
    if pending:
        raise ValueError(f'Missing worker owner at frame {min(pending)}')
    stages = {}
    for key, values in per_frame.items():
        # Only CPU partitions use all rendered frames as the denominator.
        data = [values.get(token, 0) / 1e6 for token in tokens] if key.startswith(('java/', '0/', 'observer/')) else [value / 1e6 for value in values.values()]
        stages[key] = dict(distribution(data), invocations=invocations[key], returnedFrames=len(values))
    interval_stats = distribution(int(row['start_interval_ns']) / 1e6 for row in frames
                                  if int(row['start_interval_ns']) >= 0)
    detail = dict(slowIntervals=_slow_intervals(frames, per_frame, inclusive, waits, slow_count)) if slow_count else {}
    return dict(**detail, directory=str(directory), status=status, frameCount=len(tokens),
                intervalMs=interval_stats, wallMs=distribution([int(row['wall_ns']) / 1e6 for row in frames]),
                meanIntervalFps=1000 / interval_stats['mean'] if interval_stats['samples'] else None,
                dimensions=sorted(set((int(r['width']), int(r['height'])) for r in frames)),
                focus=sorted(set(r['focused'] for r in frames)),
                stagesMs=stages,
                cpuInclusiveMs={key: distribution([values.get(token, 0) / 1e6 for token in tokens]) for key, values in inclusive.items() if key.startswith(('java/', '0/', 'observer/'))},
                workPerFrame={key: dict(count=v[0] / len(tokens), logicalBytes=v[1] / len(tokens)) for key, v in work.items()},
                limitations=['CPU stages measure elapsed wall duration including waits.',
                             'Java and native drill-down overlap; GPU domains overlap each other and CPU.',
                             'No frames were trimmed. GPU missing frames are absent, not zero.',
                             'Logical payload bytes are not measured PCIe traffic.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(analyze(args.directory), indent=2) + '\n', encoding='utf-8')
