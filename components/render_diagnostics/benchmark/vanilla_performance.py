"""Frozen vanilla city diagnosis. Owns one disposable client; never retries a failure."""
from pathlib import Path
import argparse
import csv
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import threading
import tomllib
import time
import zipfile
import gpu_monitor
import memory_diagnostics
from memory_guard import check_global_stop, device_lost, guarded_process, physical_reserve
import profile_quality
from takeover_experiment import ROOT, TARGET, WORKSPACE_HARD_LIMIT_GIB, digest, probe_jar, recycle, storage_preflight, write
from takeover_city import assert_stopped, loaded_core

VALIDATION = ROOT / 'validations/performance-vanilla'
RESULT = VALIDATION / 'result'
CLIENT = VALIDATION / 'instance' / TARGET / 'client'
FIXTURE = ROOT / 'validations/migration-city_world/result/vanilla-city-fixture.zip'
PRODUCT = ROOT / 'components/render_diagnostics/build/takeover-instancing/radiance.jar'


def other_games(pid):
    # Record project identities, never access tokens or complete launch command lines.
    query = r"""@(Get-CimInstance Win32_Process | Where-Object {
      $_.Name -in @('java.exe','javaw.exe') -and $_.ProcessId -ne OWN_PID -and
      $_.CommandLine -match 'BootstrapLauncher|devlaunch.Main|net.minecraft|KnotClient|net.neoforged.fml.startup.Client|--quickPlaySingleplayer|--graphicsBackend'
    } | ForEach-Object {
      $project = if ($_.CommandLine -match 'D:[\\/]+Workspaces[\\/]+Repositories[\\/]+GitHub[\\/]+[^\\/ ]+[\\/]+([^\\/ ]+)') {$Matches[1]} else {'unattributed-game'}
      [pscustomobject]@{pid=$_.ProcessId;project=$project;started=$_.CreationDate.ToString('o')}
    }) | ConvertTo-Json -Compress""".replace('OWN_PID', str(pid))
    value = subprocess.check_output(['pwsh', '-NoProfile', '-Command', query], text=True, timeout=15).strip()
    data = json.loads(value) if value else []
    return data if isinstance(data, list) else [data]


def monitor(case, stop, own_pid, jcmd=None):
    reader = None
    try:
        own_pid = memory_diagnostics.client_pid(own_pid, stop)
        reader = gpu_monitor.Reader()
        last_phase = None
        phase_visits = {}
        with memory_diagnostics.process_memory(own_pid) as process_memory, (case / 'noise.jsonl').open('x', encoding='utf8') as stream:
            games, next_games = [], 0
            for _ in range(1200):
                if stop.is_set():
                    break
                if time.monotonic() >= next_games:
                    games = other_games(own_pid)
                    next_games = time.monotonic() + 5
                stream.write(json.dumps(dict(time=memory_diagnostics.timestamp(), gpu=reader.sample(), observedPid=own_pid,
                                            cpuTimes=memory_diagnostics.cpu_times(),
                                            otherGames=games, processMemory=process_memory(),
                                            systemMemory=memory_diagnostics.system_memory())) + '\n')
                stream.flush()
                lifecycle_file = case / 'lifecycle.jsonl'
                if jcmd and lifecycle_file.is_file():
                    lines = lifecycle_file.read_text(encoding='utf8').splitlines()
                    phase = json.loads(lines[-1])['phase'] if lines else None
                    if phase != last_phase and phase in ('title-before','steady','after-remove','title-after','reenter-steady'):
                        visit = phase_visits.get(phase,0)+1
                        phase_visits[phase] = visit
                        with (case/f'nmt-{phase}-{visit}.txt').open('x',encoding='utf8') as output:
                            subprocess.run([str(jcmd),str(own_pid),'VM.native_memory','summary','scale=MB'],
                                           stdout=output,stderr=subprocess.STDOUT,timeout=15,check=True)
                    last_phase = phase
                stop.wait(1)
    except Exception as error:
        write(case / 'noise-error.json', dict(error=str(error)))
    finally:
        if reader:
            reader.close()


def validate_sources(source, allow_unobserved=False):
    missing = []
    for family in ('PARTS', 'BAKED', 'STATIC_STATE'):
        value = source['coverage'].get(family)
        if value is None and allow_unobserved:
            missing.append(family)
        elif not value or not value.get('compatible'):
            raise RuntimeError('Performance probe changed or failed to observe source contract: ' + family)
    if any(not value['compatible'] and any('radiance_probe' in evidence for evidence in value['evidence'])
           for value in source['coverage'].values()):
        raise RuntimeError('Probe changed a producer source; do not interpret its performance')
    return missing


def analyze(case, width, height, distance, allow_empty=False, movement=False, by_scene=False):
    windows = {}
    noise = [json.loads(line) for line in (case / 'noise.jsonl').read_text().splitlines()]
    base_gpu, allocations = [], []
    for line in (case / 'logs/latest.log').read_text(encoding='utf8', errors='replace').splitlines():
        stamp = re.match(r'\[(\d+月\d+ \d+:\d+:\d+\.\d+)\]', line)
        metric = re.search(r'window-s=([\d.]+).*metric10-ms=([\d.]+)/([\d.]+)/(\d+)', line)
        if stamp and metric:
            base_gpu.append((datetime.datetime.strptime(stamp[1], '%d%m月%Y %H:%M:%S.%f').astimezone(),
                             *map(float, metric.groups()[:3]), int(metric[4])))
            memory = re.search(r'vma-bytes=(\d+) vma-count=(\d+)', line)
            if memory:
                allocations.append((base_gpu[-1][0], int(memory[1]), int(memory[2])))
    directories = sorted((case / 'profiles').iterdir()) if (case / 'profiles').is_dir() else []
    if not directories and not allow_empty:
        raise RuntimeError('No requested profiling windows were produced')
    for directory in directories:
        data = profile_quality.analyze(directory, slow_count=10 if by_scene else 0)
        meta = dict(line.split('=', 1) for line in (directory / 'METADATA.txt').read_text().splitlines() if '=' in line)
        with (directory / 'frames.csv').open() as stream:
            frames = list(csv.DictReader(stream))
        if any((r['width'], r['height'], r['render_distance'], r['sdk_generated_fps']) !=
               (str(width), str(height), str(distance), '0') for r in frames):
            raise RuntimeError('Frame configuration differs from requested case')
        signature = ('dimension', 'camera_x', 'camera_y', 'camera_z', 'camera_yaw', 'camera_pitch',
                     'day_time', 'rain', 'thunder')
        states = {tuple(r[k] for k in signature) for r in frames}
        if not movement and len(states) != 1:
            raise RuntimeError('Camera/weather/time changed during sampling')
        if movement and len({(r['dimension'], r['day_time'], r['rain'], r['thunder']) for r in frames}) != 1:
            raise RuntimeError('World/weather/time changed during moving sample')
        start = datetime.datetime.fromisoformat(meta['time'].replace('Z', '+00:00'))
        seconds = sum(int(r['wall_ns']) for r in frames) / 1e9
        end = start + datetime.timedelta(seconds=seconds)
        if 'start_epoch_ms' in frames[0]:
            start = datetime.datetime.fromtimestamp(int(frames[0]['start_epoch_ms'])/1000, datetime.timezone.utc)
            end = datetime.datetime.fromtimestamp(int(frames[-1]['start_epoch_ms'])/1000 + int(frames[-1]['wall_ns'])/1e9, datetime.timezone.utc)
            seconds = (end-start).total_seconds()
        observed = [r for r in noise if start <= datetime.datetime.fromisoformat(r['time']) <= end]
        if not observed:
            raise RuntimeError('No concurrent process/GPU observations for window')
        buckets = [r for r in base_gpu if r[0] - datetime.timedelta(seconds=r[1]) >= start and r[0] <= end]
        completed = sum(r[4] for r in buckets)
        memory = [r for r in allocations if start <= r[0] <= end]
        data.update(sceneState=dict(zip(signature, next(iter(states)))), movement=movement,
                    cameraRange={k:[min(float(r[k]) for r in frames),max(float(r[k]) for r in frames)]
                                 for k in ('camera_x','camera_y','camera_z','camera_yaw','camera_pitch')},
                    nativeAllocationBytes=profile_quality.distribution([r[1] for r in memory]),
                    nativeAllocationCount=profile_quality.distribution([r[2] for r in memory]),
                    baseGpu=dict(completedFrames=completed, buckets=len(buckets),
                        meanMs=sum(r[2] * r[4] for r in buckets) / completed if completed else None,
                        reportedMaximumMs=max((r[3] for r in buckets), default=None),
                        scope='Existing main-queue timestamp pair, also active in FRAME_ONLY; completion-time buckets wholly inside wall window. Not per-frame token pairing or busy hardware counters.'),
                    cpuActiveMs=profile_quality.distribution([int(r['render_thread_cpu_ns']) / 1e6 for r in frames]),
                    seconds=seconds, noise=dict(samples=len(observed),
                        wholeCpuPercent=profile_quality.distribution(memory_diagnostics.busy_percent(observed)),
                        minAvailableCommitGiB=min((r['systemMemory']['availableCommit'] / 2**30
                                                  for r in observed if r.get('systemMemory')), default=None),
                        minAvailablePhysicalGiB=min((r['systemMemory']['availablePhysical'] / 2**30
                                                    for r in observed if r.get('systemMemory')), default=None),
                        wholeGpuPercent=profile_quality.distribution([r['gpu'][2] for r in observed]),
                        wholeGpuMemoryMiB=profile_quality.distribution([r['gpu'][0] for r in observed]),
                        otherGames=list({(g['pid'], g['project']): g for r in observed for g in r['otherGames']}.values()),
                        scope='Whole-card NVML; process list does not prove each process GPU share'))
        key = meta['scene'] if by_scene else meta['profile-mode']
        if by_scene and key in windows:
            raise RuntimeError('Duplicate playthrough scene: ' + key)
        if key in windows:
            key += '#' + str(1 + sum(k.split('#')[0] == key for k in windows))
        windows[key] = data
    source = json.loads((case / 'source-observations.json').read_text())
    # An untimed reload case can legitimately close before one source is drawn again.
    # Record that coverage gap; measured windows still require every family observed.
    missing = validate_sources(source, allow_unobserved=allow_empty and not directories)
    write(case / 'analysis.json', dict(windows=windows, source=source, unobservedFamilies=missing))
    return windows


def native_runtime_links(bundle, source):
    index = bundle.read('META-INF/radiance/runtime.index')
    runtime_id = hashlib.sha256(index).hexdigest()
    entries = {}
    names = set()
    for line in index.decode('utf8').splitlines():
        expected, separator, name = line.partition('  ')
        relative = Path(name)
        if (separator != '  ' or not re.fullmatch('[0-9a-f]{64}', expected) or not name
                or relative.is_absolute() or '..' in relative.parts or ':' in name or '\\' in name
                or relative.as_posix() != name or name.casefold() in names):
            raise ValueError('Invalid packaged Native resource index')
        names.add(name.casefold())
        path = (source / relative).resolve()
        member = bundle.getinfo(name)
        if (not path.is_relative_to(source) or not path.is_file() or member.file_size != path.stat().st_size
                or digest(path) != expected):
            continue
        entries[name] = dict(path=str(path), sha256=expected, bytes=member.file_size)
    return runtime_id, entries


def run(label, plan='vanilla', product=None, group=None, seconds=30, frozen_probe=None, fixture=None, settings=None,
        memory_max='8G', memory_min=None, baseline=None, loading_detail=False, loading_movement=False,
        loading_interactions=False, workspace_limit_gib=WORKSPACE_HARD_LIMIT_GIB, extra_product=None, input_names=(), movement=False,
        lifecycle=False, allocation_census=False, controller_only=False, aftermath=True,
        diagnostics=None, temporary_storage_waiver=False, shared_native_runtime=False,
        pipeline_override=None, playthrough=None, profile_mode='TIMED', system_java=False):
    global PRODUCT
    if (plan == 'playthrough') != (playthrough is not None):
        raise ValueError('A playthrough requires its own plan and clip list')
    if system_java and playthrough is None:
        raise ValueError('System Java is only supported for playthroughs')
    if playthrough is not None:
        from playthrough import validate_clips
        validate_clips(playthrough)
        if settings is None or profile_mode not in ('TIMED', 'FRAME_ONLY') or lifecycle or controller_only or movement:
            raise ValueError('Playthrough controls the camera and requires frozen settings and a supported mode')
    if pipeline_override is not None and (settings is None or not isinstance(pipeline_override, bytes)):
        raise ValueError('The pipeline override must be bytes for a frozen settings archive')
    if product is not None:
        PRODUCT=Path(product).resolve()
        if not PRODUCT.is_relative_to(ROOT) or not PRODUCT.is_file(): raise ValueError('Use a built/frozen repository artifact')
    distance, resolution = map(int, label.removeprefix('r').split('-'))
    width, height = {720:(1280,720),1080:(1920,1080),1440:(2560,1440),2160:(3840,2160)}[resolution]
    fixture = Path(fixture).resolve() if fixture is not None else FIXTURE
    check_global_stop(ROOT, RESULT)
    assert_stopped()
    if (RESULT / 'STOP.json').exists() or CLIENT.exists():
        raise RuntimeError('Previous retained failure/client requires analysis; no automatic retry')
    if playthrough is not None:
        switching_packs = any(clip['action'] == 'SWITCH_PACK' for clip in playthrough)
        memory_diagnostics.client_headroom(large_scene=True, switching_packs=switching_packs)
    if system_java:
        java = shutil.which('java.exe')
        if not java:
            raise RuntimeError('System Java not found on PATH')
    else:
        java = next((Path.home() / '.gradle/jdks').glob('eclipse_adoptium-21*/bin/java.exe'))
    # Account the actual packaged payload and fixed fixture, not a second full
    # client distribution: libraries/classpath are already shared read-only.
    runtime_id, runtime_links = None, {}
    with zipfile.ZipFile(PRODUCT) as bundle, zipfile.ZipFile(fixture) as world:
        if os.name == 'nt':
            runtime = CLIENT.resolve() / '.radiance/runtime' / ('0' * 64)
            longest = max((len(str(runtime / item.filename)) for item in bundle.infolist()
                           if item.filename.endswith(('.spv','.dll'))), default=0)
            if longest >= 260:
                raise RuntimeError(f'Owned Native runtime path reaches {longest} characters; use a shorter validation directory')
        reserve = sum(v.file_size for v in bundle.infolist()) + sum(v.file_size for v in world.infolist()) + 100_000_000
        if shared_native_runtime:
            source = (ROOT / 'components/native_renderer/build/runtime').resolve()
            if os.name != 'nt' or not source.is_relative_to(ROOT / 'components/native_renderer/build'):
                raise ValueError('Shared Native runtime requires the owned Windows build output')
            runtime_id, runtime_links = native_runtime_links(bundle, source)
            reserve -= sum(entry['bytes'] for entry in runtime_links.values())
            # GAME copies these payloads into its writable instance directory.
            reserve += sum(entry.file_size for entry in bundle.infolist()
                           if entry.filename.startswith(('shaders/', 'dlss/')))
    if settings is not None:
        with zipfile.ZipFile(settings) as configuration:
            reserve += sum(v.file_size for v in configuration.infolist())
            if pipeline_override is not None:
                reserve += len(pipeline_override) - configuration.getinfo('radiance/pipeline.yaml').file_size
    occupancy = storage_preflight(workspace_limit_gib=workspace_limit_gib, temporary_waiver=temporary_storage_waiver,
                                  reserve_bytes=reserve)
    if temporary_storage_waiver:
        physical_reserve(VALIDATION, reserve)
    probe = Path(frozen_probe).resolve() if frozen_probe is not None else probe_jar()
    if not probe.is_relative_to(ROOT) or not probe.is_file(): raise ValueError('Frozen probe is not a repository artifact')
    case = RESULT / ((group+'-' if group else '')+label + '-' + time.strftime('%Y%m%d-%H%M%S'))
    case.mkdir(parents=True, exist_ok=False)
    if baseline is not None:
        write(case/'frozen-inputs.json',baseline)
    CLIENT.mkdir(parents=True)
    for marker in ('.radiance-takeover-stages', '.radiance-audit-test-instance'):
        (CLIENT / marker).write_text('Owned vanilla performance diagnosis\n')
    if runtime_links:
        runtime = CLIENT / '.radiance/runtime' / runtime_id
        for name, entry in runtime_links.items():
            link = runtime / name
            link.parent.mkdir(parents=True, exist_ok=True)
            link.symlink_to(entry['path'])
        write(case/'shared-native-runtime.json', dict(runtimeId=runtime_id, files=runtime_links))
    with zipfile.ZipFile(fixture) as source:
        for name in source.namelist():
            if name.endswith('/'):
                continue
            category, relative = name.split('/', 1)
            target = CLIENT / 'saves/Newport City' / relative if category == 'world' else CLIENT / relative
            if not target.resolve().is_relative_to(CLIENT.resolve()):
                raise ValueError('Fixture path leaves owned client')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(source.read(name))
    if settings is not None:
        with zipfile.ZipFile(settings) as source:
            for item in source.infolist():
                target = CLIENT / item.filename
                if not target.resolve().is_relative_to(CLIENT.resolve()) or item.is_dir():
                    raise ValueError('Settings entry leaves owned client or is a directory')
                target.parent.mkdir(parents=True, exist_ok=True)
                if item.filename == 'radiance/pipeline.yaml' and pipeline_override is not None:
                    target.write_bytes(pipeline_override)
                else:
                    target.write_bytes(source.read(item))
    options = CLIENT / 'options.txt'
    values = options.read_text(encoding='utf8').splitlines()
    values = [f'renderDistance:{distance}' if line.startswith('renderDistance:')
              else 'pauseOnLostFocus:false' if line.startswith('pauseOnLostFocus:')
              else 'soundCategory_master:0.0' if settings is not None and line.startswith('soundCategory_master:')
              else 'fullscreen:false' if settings is not None and line.startswith('fullscreen:') else line for line in values]
    if 'soundCategory_master:0.0' not in values:
        raise RuntimeError('Frozen automatic fixture must be muted')
    options.write_text('\n'.join(values) + '\n', encoding='utf8')
    if settings is not None:
        from renderer_settings import expectations
        write(case/'expected-rendering.json',expectations(PRODUCT,CLIENT))
    mods = CLIENT / 'mods'
    mods.mkdir()
    product_sha = digest(PRODUCT)
    (mods / 'radiance.jar').symlink_to(PRODUCT)
    shutil.copy2(probe, mods / 'radiance-probe.jar')
    source_inputs = []
    if extra_product is not None:
        extra_product = Path(extra_product).resolve()
        if not extra_product.is_relative_to(ROOT) or not extra_product.is_file():
            raise ValueError('Use a frozen Extra repository artifact')
        (mods / 'radiance-extra.jar').symlink_to(extra_product)
        source_inputs.append(dict(name='radiance_extra',path=str(extra_product),sha256=digest(extra_product)))
    registry = tomllib.loads((ROOT / 'inputs.toml').read_text(encoding='utf8'))
    local = tomllib.loads((ROOT / 'local.toml').read_text(encoding='utf8'))
    for name in input_names:
        path = Path(local['inputs'][name])
        sha = digest(path)
        if sha not in registry[name]['sha256']: raise RuntimeError('Changed registered input: ' + name)
        (mods / (name + '.jar')).symlink_to(path)
        source_inputs.append(dict(name=name,path=str(path),sha256=sha))
    cp = json.loads((ROOT / 'build/takeover-stages/packaged-launch-classpath.json').read_text())['files']
    native_component = (ROOT / 'components/native_renderer/build/libs/native_renderer.jar').resolve()
    cp = [p for p in cp if Path(p).resolve() != native_component]
    if any('/classes/java/main' in p.replace('\\', '/') or '/classes/java/probe' in p.replace('\\', '/') for p in cp):
        raise RuntimeError('Development classes would replace frozen products')
    (case / 'classpath.args').write_text('-cp\n"' + os.pathsep.join(cp).replace('\\', '\\\\').replace('"', '\\"') + '"\n')
    moddev = ROOT / f'versions/{TARGET}/build/moddev'
    agent = ROOT / 'components/render_diagnostics/build/benchmark-support/radiance-benchmark-agent.jar'
    aftermath_library = ROOT / 'components/render_diagnostics/build/native/aftermath/RelWithDebInfo/radiance-aftermath-agent.dll'
    env = dict(os.environ, MCVR_DEVICE_LOSS_TRACE='1', MCVR_LOCAL_AFTERMATH='1' if aftermath else '0',
               RADIANCE_CHUNK_TRACE='1' if loading_interactions else '0', RADIANCE_CHUNK_PERF='1',
               RADIANCE_CHUNK_CENSUS='1' if allocation_census else os.environ.get('RADIANCE_CHUNK_CENSUS','0'))
    aftermath_agent = aftermath if diagnostics is None else memory_diagnostics.diagnostic_environment(env, diagnostics)
    args = [str(java), f'-javaagent:{agent}']
    if aftermath_agent:
        args.append(f'-agentpath:{aftermath_library}=gpu-diagnostics')
    if lifecycle:
        args.append('-XX:NativeMemoryTracking=summary')
    if plan == 'loading' and loading_detail:
        args += [f'-XX:StartFlightRecording=name=loading_chain,settings=profile,dumponexit=true,maxsize=32m,filename={case / "loading-chain.jfr"}',
                 '-XX:FlightRecorderOptions=stackdepth=128']
    flags = dict(experiments='true', cityComparison='true', correctnessOnly='true', benchmark='true',
                 unattended='true', nativePerformance='true', vanillaPerformance='true', profileControl='true',
                 cityProfilePlan=plan, cityProfileSeconds=str(seconds), cityLabel=label,
                 cityWidth=str(width), cityHeight=str(height), cityBorderless='true')
    if plan == 'loading':
        flags['loadingChain'] = 'true'
        flags['loadingDetail'] = str(loading_detail).lower()
        flags['loadingMovement'] = str(loading_movement).lower()
        flags['loadingInteractions'] = str(loading_interactions).lower()
    if extra_product is not None:
        flags['sourceEfficiency'] = 'true'
        flags['sourceEfficiencyVoxy'] = str('voxy' in input_names).lower()
    flags['sourceEfficiencyMove'] = str(movement).lower()
    flags['cityLifecycle'] = str(lifecycle).lower()
    if lifecycle:
        flags['profileMaxFrames'] = '60000'
    flags['nativeAllocations'] = str(allocation_census).lower()
    flags['controllerOnly'] = str(controller_only).lower()
    if playthrough is not None:
        from playthrough import session_arguments
        args.insert(1, '-Xlog:gc,safepoint=info:file=pg-pauses.log:timemillis,uptime,level,tags:filecount=0')
        session_arguments(moddev / 'packagedClientRunProgramArgs.txt', case / 'session.args', width, height)
        env['RADIANCE_VALIDATION_BALANCED_EXTENT'] = '1'
        env.setdefault('RADIANCE_SER_MODE', 'auto')
        env.setdefault('RADIANCE_NATIVE_FRAME_WORKER', '1')
        write(case / 'playthrough.json', playthrough)
        flags.update(defaultProfileMode=profile_mode, capture='false', profileCompressedTimings='true',
                     profileCompressedCounters='true')
    if settings is not None:
        flags['expectedRenderingConfig'] = str(case/'expected-rendering.json')
        flags['cityScreenshot'] = 'true'
    args += [f'-Dradiance.audit.{key}={value}' for key, value in flags.items()]
    args += ['-Dradiance.audit.benchmark.version=1.21.1-neoforge', f'-Dvalidation.result={case}',
             f'@{case / "classpath.args"}', f'@{moddev / "packagedClientRunVmArgs.txt"}', f'-Xmx{memory_max}',
             *([f'-Xms{memory_min}'] if memory_min else [])]
    args += ([f'@{case / "session.args"}'] if playthrough is not None else
             [f'@{moddev / "packagedClientRunProgramArgs.txt"}', '--username', 'RecRivenVI',
              '--width', str(width), '--height', str(height)])
    env.pop('MOD_CLASSES', None)
    play = {}
    if playthrough is not None:
        play = dict(fixtureSha256=digest(fixture), profileMode=profile_mode,
                    vmOptions={k: hashlib.sha256(env.get(k, '').encode()).hexdigest() for k in
                               ('JAVA_TOOL_OPTIONS', '_JAVA_OPTIONS', 'JDK_JAVA_OPTIONS')},
                    playFlags={k: env.get(k) for k in ('RADIANCE_FRAME_RECORDING_SLOTS', 'RADIANCE_SHARC_AUDIT',
                               'MCVR_SHARC_AUDIT', 'RADIANCE_A_GPU_TIMELINE', 'RADIANCE_FRAME_SLOT_DIAGNOSTICS',
                               'RADIANCE_CHUNK_CENSUS', 'VK_INSTANCE_LAYERS', 'VK_LOADER_LAYERS_ENABLE')})
    write(case / 'launch.json', dict(**play, args=args, frozenProduct=str(PRODUCT.relative_to(ROOT)),product=product_sha,group=group,
          probe=digest(probe), fixture=str(fixture.relative_to(ROOT)), distance=distance,
          width=width, height=height, storage=occupancy, normalPriority=True, affinity='unchanged',
          memoryMax=memory_max,memoryMin=memory_min, sourceInputs=source_inputs, movement=movement,
          lifecycle=lifecycle, allocationCensus=allocation_census,controllerOnly=controller_only,
          aftermath=bool(aftermath_agent), diagnostics=diagnostics, executionModes=memory_diagnostics.execution_modes(env)))
    if settings is not None:
        write(case / 'settings-input.json', dict(sha256=digest(settings),
              pipelineOverrideSha256=hashlib.sha256(pipeline_override).hexdigest() if pipeline_override is not None else None,
              overrides=[f'{width}x{height} framebuffer', f'renderDistance={distance}', 'master volume=0', 'pauseOnLostFocus=false', 'fullscreen=false'],
              files={p.relative_to(CLIENT).as_posix():digest(p) for p in CLIENT.rglob('*')
                     if p.is_file() and (p.name=='options.txt' or p.is_relative_to(CLIENT/'radiance'))}))
    stop = threading.Event()
    observers = []
    process = None
    try:
        if playthrough is not None:
            write(case / 'client-headroom.json',
                  memory_diagnostics.client_headroom(large_scene=True, switching_packs=switching_packs))
        with (case / 'console.log').open('x', encoding='utf8') as console, guarded_process(
                case, args, cwd=CLIENT, env=env, stdout=console, stderr=subprocess.STDOUT) as process:
            write(case / 'process.json', dict(pid=process.pid, started=time.time()))
            observers = [threading.Thread(target=monitor, args=(case, stop, process.pid, java.with_name('jcmd.exe') if lifecycle else None), daemon=True),
                         threading.Thread(target=memory_diagnostics.observe, args=(case, stop, process.pid), daemon=True)]
            for observer in observers:
                observer.start()
            until, verified = time.monotonic() + (1160 if lifecycle else 660), False
            while process.poll() is None and time.monotonic() < until:
                latest = CLIENT / 'logs/latest.log'
                log = latest.read_text(encoding='utf8', errors='replace') if latest.is_file() else ''
                log += (case / 'console.log').read_text(encoding='utf8', errors='replace')
                if device_lost(log):
                    if not (case / 'DEVICE_LOST.json').exists():
                        write(case / 'DEVICE_LOST.json', dict(case=str(case), deviceLost=True, automaticRetry=False))
                    until = min(until, time.monotonic() + 30)
                if not verified and ('CITY_COMPARISON world-ready' in log or 'LOADING_CHAIN world-ready' in log):
                    linked = runtime_links.get('core.dll')
                    linked_core = Path(linked['path']) if linked else None
                    loaded_core(process.pid, CLIENT, PRODUCT, case / 'loaded-core.json', linked_core=linked_core)
                    verified = True
                stop.wait(1)
            if process.poll() is None:
                raise RuntimeError('Bounded run timed out; retain client, no retry')
        log = (case / 'console.log').read_text(encoding='utf8', errors='replace')
        lost = device_lost(log) or (case / 'DEVICE_LOST.json').exists()
        if lost and not (case / 'DEVICE_LOST.json').exists():
            write(case / 'DEVICE_LOST.json', dict(case=str(case), deviceLost=True, automaticRetry=False))
        completed = ('MINIMAL_CITY normal-stop' if controller_only else 'CITY_LIFECYCLE normal-stop' if lifecycle else
                     'LOADING_CHAIN normal-stop' if plan == 'loading' else
                     'PLAYTHROUGH normal-stop' if playthrough is not None else 'CITY_COMPARISON reload-complete normal-stop')
        if process.returncode or lost or not verified or completed not in log or 'All dimensions are saved' not in log or any(
                token in log for token in ('CITY_COMPARISON FAIL', 'LOADING_CHAIN FAIL', 'CITY_LIFECYCLE FAIL', 'MINIMAL_CITY FAIL', 'MCVR fatal')):
            raise RuntimeError('Client failed; preserve evidence and stop group')
        if digest(PRODUCT) != product_sha:
            raise RuntimeError('The linked product changed during validation; do not use this evidence')
        if any(digest(Path(entry['path'])) != entry['sha256'] for entry in runtime_links.values()):
            raise RuntimeError('The shared Native runtime changed during validation')
        # Retain only raw data used by this diagnosis; generated clients and shader copies retire.
        shutil.copytree(CLIENT / 'logs', case / 'logs')
        if plan == 'loading' and (CLIENT/'radiance-audit/benchmark').is_dir():
            shutil.copytree(CLIENT/'radiance-audit/benchmark', case/'benchmark-observations')
        if controller_only:
            from renderer_campaign import analyze_minimal
            windows = analyze_minimal(case,width,height,distance)
        elif lifecycle:
            from renderer_campaign import analyze_lifecycle
            windows = analyze_lifecycle(case, width, height, distance)
        elif plan == 'loading':
            from loading_chain import analyze_case
            windows = analyze_case(case, width, height, distance)
            if loading_interactions:
                import chunk_interactions
                chunk_interactions.report(case)
        elif playthrough is not None:
            from playthrough import pause_report, render_path, verify_run
            modules = json.loads((case / 'effective-play-start.json').read_text(encoding='utf8'))['modules']
            write(case / 'render-path.json', render_path(log, modules, width, height))
            windows = analyze(case, width, height, distance, movement=True, by_scene=True)
            write(case / 'playthrough-report.json', verify_run(case, playthrough, profile_mode, windows))
            pause_log = case / 'pg-pauses.log'
            shutil.copy2(CLIENT / pause_log.name, pause_log)
            write(case / 'playthrough-pauses.json', pause_report(pause_log.read_text(encoding='utf8'), windows))
        else:
            windows = analyze(case, width, height, distance, allow_empty=plan=='functional', movement=movement)
        # Functional-only reloads have no profiling window/checkpoint and are
        # never accepted as a performance baseline. Keep timed runs strict.
        effective_settings = list(case.glob('effective-*.json'))
        if settings is not None and plan != 'functional' and not effective_settings:
            raise RuntimeError('No effective rendering settings checkpoint; cannot accept this baseline')
        for name in ('radiance-device-loss-trace.log', 'radiance-gpu-capabilities.log', 'radiance-as-lifetime-close.log'):
            if (CLIENT / name).is_file():
                shutil.copy2(CLIENT / name, case / name)
        for path in CLIENT.glob('vma-scene-release-*.json'):
            shutil.copy2(path,case/path.name)
        screenshot=CLIENT/'screenshots/city-diagnostic.png'
        if screenshot.is_file():
            shutil.copy2(screenshot,case/'city-diagnostic.png')
        write(case / 'result.json', dict(passed=True, normalSave=True, automaticRetry=False,
              windows={key: value['intervalMs'] for key, value in windows.items()}))
        recycle(CLIENT, VALIDATION)
        print(json.dumps(dict(case=str(case), windows={key: value['intervalMs'] for key, value in windows.items()})), flush=True)
        return case
    except BaseException as error:
        write(RESULT / 'STOP.json', dict(case=str(case), error=str(error), automaticRetry=False,
                                       pid=process.pid if process else None))
        raise
    finally:
        stop.set()
        for observer in observers:
            observer.join(timeout=16)


def report_stage6():
    """Keep ABBA process windows separate; pair means, never pool their unequal frame counts."""
    report = {'resolutions': {}, 'limitations': [
        'Two paired differences per resolution; concurrent process/GPU observations are not process-specific GPU counters.',
        'FRAME_ONLY and TIMED remain separate. Native/Java ranges nest and cannot be added.',
        'The baseline and candidate use the same frozen probe. This is not a long-term stability result.']}
    identities = {'A': set(), 'B': set()}
    probes = set()
    for resolution in (1080, 1440):
        rows = {}
        for label in ('A1', 'B1', 'B2', 'A2'):
            case, = RESULT.glob(f'stage6-final-{label}-r32-{resolution}-*')
            launch = json.loads((case / 'launch.json').read_text())
            result = json.loads((case / 'result.json').read_text())
            if not result['passed']:
                raise RuntimeError('Unsuccessful comparison process: ' + case.name)
            data = json.loads((case / 'analysis.json').read_text())
            if set(data['windows']) != {'FRAME_ONLY', 'TIMED'}:
                raise RuntimeError('Comparison plan differs: ' + case.name)
            probes.add(launch['probe'])
            identities[label[0]].add(launch['product'])
            rows[label] = dict(case=case.name, windows=data['windows'])
        pairs = []
        for a, b in (('A1', 'B1'), ('A2', 'B2')):
            modes = {}
            for mode in ('FRAME_ONLY', 'TIMED'):
                aw, bw = rows[a]['windows'][mode], rows[b]['windows'][mode]
                if aw['sceneState'] != bw['sceneState']:
                    raise RuntimeError('Paired camera/time/weather differs')
                values = {}
                metrics = {'frameMeanMs': (aw['intervalMs']['mean'], bw['intervalMs']['mean']),
                           'cpuMeanMs': (aw['cpuActiveMs']['mean'], bw['cpuActiveMs']['mean']),
                           'gpuMeanMs': (aw['baseGpu']['meanMs'], bw['baseGpu']['meanMs'])}
                if mode == 'TIMED':
                    for key in sorted(set(aw['stagesMs']) | set(bw['stagesMs'])):
                        metrics[key] = (aw['stagesMs'].get(key, {}).get('mean'),
                                        bw['stagesMs'].get(key, {}).get('mean'))
                for key, (av, bv) in metrics.items():
                    values[key] = dict(baseline=av, candidate=bv,
                        candidateMinusBaseline=None if av is None or bv is None else bv-av)
                modes[mode] = values
            pairs.append(dict(baseline=a, candidate=b, modes=modes))
        report['resolutions'][str(resolution)] = dict(order=['A1','B1','B2','A2'], rows=rows, pairs=pairs)
    if len(probes) != 1 or any(len(v) != 1 for v in identities.values()):
        raise RuntimeError('Mixed product or probe identities in final comparison')
    report.update(probe=probes.pop(), products={k: v.pop() for k,v in identities.items()})
    write(RESULT / 'stage6-comparison.json', report)
    print('Final ABBA evidence:', RESULT / 'stage6-comparison.json', flush=True)


def report():
    supplement = json.loads((RESULT / 'gpu-process-supplement.json').read_text())
    own_analysis = json.loads((RESULT / 'analysis-interference.json').read_text())
    cases, probes = [], set()
    for path in sorted(RESULT.glob('*/analysis.json')):
        case = path.parent
        if (case / 'preflight-invalid.json').exists():
            continue
        launch = json.loads((case / 'launch.json').read_text())
        pid = json.loads((case / 'process.json').read_text())['pid']
        probes.add(launch['probe'])
        data = json.loads(path.read_text())
        windows = {}
        for mode, window in data['windows'].items():
            directory = Path(window['directory'])
            meta = dict(line.split('=', 1) for line in (directory / 'METADATA.txt').read_text().splitlines() if '=' in line)
            start = datetime.datetime.fromisoformat(meta['time'].replace('Z', '+00:00'))
            end = start + datetime.timedelta(seconds=window['seconds'])
            concurrent = [p for p in supplement if p['pid'] != pid
                          and datetime.datetime.fromisoformat(p['started']) <= start
                          and datetime.datetime.fromisoformat(p['snapshot']) >= end]
            overlapping = (datetime.datetime.fromisoformat(own_analysis['started']) < end
                           and datetime.datetime.fromisoformat(own_analysis['ended']) > start)
            windows[mode] = dict(intervalMs=window['intervalMs'], wallMs=window['wallMs'],
                cpuActiveMs=window['cpuActiveMs'], baseGpu=window['baseGpu'], noise=window['noise'],
                supplementalConcurrentProcesses=concurrent, ownAnalysisOverlap=overlapping,
                scope='Supplemental process overlap comes from creation time and still-live snapshot; not reconstructed GPU utilization.')
        cases.append(dict(case=case.name, width=launch['width'], height=launch['height'], distance=launch['distance'], windows=windows))
    if len(probes) != 1:
        raise RuntimeError('Valid cases used different probe builds')
    write(RESULT / 'diagnosis-summary.json', dict(cases=cases, probe=probes.pop(),
        productIdentity='documents/project/status-current.md; frozen stage67 delivery',
        invalidPilot='r32-1080-20261020-135054/preflight-invalid.json',
        limitations=['Sequential noisy processes, not a repeated quiet benchmark or an optimization comparison.',
                     'Native/GPU ranges nest; stage wall times are not additional CPU-active durations.']))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('case', choices=('r32-1080', 'r32-1440', 'r24-1080', 'r16-1080', 'report', 'stage6-report'))
    parser.add_argument('--plan', choices=('vanilla', 'throughput', 'takeover'), default='vanilla')
    parser.add_argument('--product',type=Path)
    parser.add_argument('--group')
    parser.add_argument('--seconds',type=int,default=30)
    parser.add_argument('--probe',type=Path)
    args = parser.parse_args()
    if args.case == 'stage6-report':
        report_stage6()
    elif args.case == 'report':
        report()
    else:
        run(args.case,args.plan,args.product,args.group,args.seconds,args.probe)
