"""Expected effective settings for the owned built-in shader comparison fixtures."""
import io
import json
from pathlib import Path
import re
import zipfile

import yaml

RETIRED_PACKS = ('vanilla-pt.zip', 'advanced.zip', 'wavefront.zip', 'wavefront-media.zip',
                 'wavefront-nrd.zip', 'restir-di.zip')


def recorded_shader_pack(pipeline, log):
    selected = re.search(r'attribute.shader_pack_path\n\s+type: string\n\s+value: ([^\n]+)', pipeline)
    actual = selected[1].strip().strip("\"'") if selected else None
    if (actual == '' and 'entryName: render_pipeline.module.ray_tracing.name' in pipeline
            and 'Default world pipeline initialized (pack_expression_evals=0' in log):
        return 'shaders/world/ray_tracing/default.zip'
    return actual


def reconstruction_result(log, *, ray_reconstruction):
    provider_patterns = {
        'RT_NRD_FSR': r'FSR3 first dispatch accepted: render=(\d+)x(\d+) display=(\d+)x(\d+)',
        'RT_NRD_DLSS': r'\[Streamline\] SR viewport=\d+ input=(\d+)x(\d+) output=(\d+)x(\d+)',
        'RT_DLSSRR': r'\[Streamline\] RR viewport=\d+ input=(\d+)x(\d+) output=(\d+)x(\d+)',
    }
    providers = []
    xess_rows = []
    sections = re.split(r'RECONSTRUCTION_ACCEPTANCE switch=(\d+) preset=(RT_[A-Z_]+)\b', log)
    routes = list(zip(sections[1::3], sections[2::3], sections[3::3], strict=True))
    expected = ('RT_NRD_FSR', 'RT_NRD_DLSS', 'RT_NRD_XESS') if not ray_reconstruction else ('RT_DLSSRR',)
    sequence_passed = [(int(index), preset) for index, preset, _ in routes] == list(enumerate(expected))
    for index, preset, window in routes:
        if pattern := provider_patterns.get(preset):
            extent = re.search(pattern, window)
            fallback = re.search(r'DLSS evaluation failed|FSR3.*(?:dispatch failed|falling back)|fallback to blit', window)
            providers.append(dict(switch=int(index), preset=preset,
                                  extent=extent.groups() if extent else None, accepted=bool(extent and not fallback)))
        if preset != 'RT_NRD_XESS':
            continue
        extent = re.search(r'\[XeSS\] Extent negotiated: render=(\d+)x(\d+) display=(\d+)x(\d+) '
                           r'range=(\d+)x(\d+) to (\d+)x(\d+)', window)
        dispatch = re.search(r'\[XeSS\] First dispatch accepted: view=\d+ render=(\d+)x(\d+) '
                             r'display=(\d+)x(\d+)', window)
        version = re.search(r'\[XeSS\] Runtime API version ([\d.]+)', window)
        accepted = bool(extent and dispatch and version and extent.groups()[:4] == dispatch.groups()
                        and 'xessVKExecute failed' not in window and 'fallback to blit' not in window)
        xess_rows.append(dict(switch=int(index), extent=extent.groups() if extent else None,
                              runtimeVersion=version[1] if version else None, accepted=accepted))
    xess_passed = ([row['switch'] for row in xess_rows] == ([2] if not ray_reconstruction else [])
                   and all(row['accepted'] for row in xess_rows))
    return dict(passed=sequence_passed and xess_passed and all(row['accepted'] for row in providers),
                steps=[preset for _, preset, _ in routes], providers=providers, xess=xess_rows)


def properties(path):
    return dict(line.strip().split('=',1) for line in Path(path).read_text(encoding='utf8').splitlines()
                if line.strip() and not line.lstrip().startswith('#') and '=' in line)


def runtime_options(values):
    # A file migration marker has no matching runtime Options field. Keep all other
    # names strict so unknown or removed rendering settings still fail verification.
    return {key:value for key,value in values.items() if key not in ('displayDefaultsRevision', 'architectureMode')}


def preset_modules(core, client):
    text = (client/'radiance/pipeline.yaml').read_text(encoding='utf8')
    if text.startswith('!!com.radiance.client.pipeline.Pipeline$PipelineConfigStorage'):
        text = text.split('\n',1)[1]
    pipeline = yaml.safe_load(text)
    if pipeline['mode'] != 'PRESET' or pipeline['presetName'] not in (
        'render_pipeline.preset.rt_dlss', 'render_pipeline.preset.rt_nrd_dlss', 'render_pipeline.preset.rt_nrd_fsr',
        'render_pipeline.preset.rt_nrd_xess',
    ):
        raise ValueError('Expected a built-in DLSS RR, NRD+DLSS SR, NRD+FSR or NRD+XeSS preset')
    modules = {m['entryName']:{a['name']:str(a['value']) for a in m.get('attributes',[])}
               for m in pipeline['presetModules']}
    if pipeline['presetName'] == 'render_pipeline.preset.rt_nrd_dlss':
        required = {'render_pipeline.module.nrd.name', 'render_pipeline.module.dlss_sr.name'}
        if not required <= modules.keys() or 'render_pipeline.module.dlss.name' in modules:
            raise ValueError('The NRD fixture must record NRD and DLSS SR settings explicitly')
    elif pipeline['presetName'] == 'render_pipeline.preset.rt_nrd_fsr':
        required = {'render_pipeline.module.nrd.name', 'render_pipeline.module.fsr_upscaler.name'}
        if not required <= modules.keys() or 'render_pipeline.module.dlss.name' in modules:
            raise ValueError('The NRD fixture must record NRD and FSR settings explicitly')
    elif pipeline['presetName'] == 'render_pipeline.preset.rt_nrd_xess':
        required = {'render_pipeline.module.nrd.name', 'render_pipeline.module.xess_sr.name'}
        if not required <= modules.keys() or 'render_pipeline.module.dlss.name' in modules:
            raise ValueError('The NRD fixture must record NRD and XeSS settings explicitly')
    ray_key = 'render_pipeline.module.ray_tracing.name'
    if ray_key not in modules:
        prefix = 'render_pipeline.module.ray_tracing.attribute.'
        ray_key, = (name for name, attributes in modules.items() if any(k.startswith(prefix) for k in attributes))
        modules['render_pipeline.module.ray_tracing.name'] = modules.pop(ray_key)
        ray_key = 'render_pipeline.module.ray_tracing.name'
    ray = modules[ray_key]
    pack = ray['render_pipeline.module.ray_tracing.attribute.shader_pack_path'] or 'shaders/world/ray_tracing/default.zip'
    if pack.startswith('shaders/world/ray_tracing/') and pack.rsplit('/', 1)[-1] in RETIRED_PACKS:
        pack = 'shaders/world/ray_tracing/default.zip'
    if not re.fullmatch(r'shaders/world/ray_tracing/[a-z0-9][a-z0-9_-]*\.zip', pack):
        raise ValueError('This baseline does not interpret custom shader packs')
    with zipfile.ZipFile(core) as outer:
        if pack not in outer.namelist():
            raise ValueError(f'Built-in shader pack is absent from the product: {pack}')
        with zipfile.ZipFile(io.BytesIO(outer.read(pack))) as inner:
            attributes = json.loads(inner.read('configs.json'))['attributes']
    names = {attribute['name'] for attribute in attributes}
    settings_file = client/'radiance'/f'{pack}.txt'
    if settings_file.name == 'default.zip.txt' and not settings_file.is_file():
        # A launch fixture still has the retired files when we compute the
        # expectation. Pipeline migrates the first present file at startup.
        settings_file = next((candidate for name in RETIRED_PACKS
                              if (candidate := settings_file.with_name(f'{name}.txt')).is_file()),
                             settings_file)
    stored = properties(settings_file) if settings_file.is_file() else {
        attribute['name']: str(attribute['default_value']) for attribute in attributes
    }
    # Pipeline's stored module attributes apply after its per-pack file.
    modules[ray_key]={**{k:v for k,v in stored.items() if k in names},**ray}
    return modules


def expectations(core, client):
    client = Path(client)
    modules = preset_modules(core, client)
    note = 'Shader-pack attributes govern the effective PT configuration.'
    options=properties(client/'radiance/options.properties')
    rendered_options=runtime_options(options)
    packs=next(line.split(':',1)[1] for line in (client/'options.txt').read_text(encoding='utf8').splitlines()
               if line.startswith('resourcePacks:'))
    return dict(modules=modules,options=rendered_options,resourcePacks=json.loads(packs),
                storageMetadata={key:value for key,value in options.items() if key not in rendered_options},
                note=note)
