"""Bounded packaged material/startup checks in an owned, disposable client."""
from pathlib import Path
import argparse
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import threading
import time
import tomllib
import zipfile

import fixture
import memory_diagnostics
from memory_guard import check_global_stop, device_lost, guarded_process, physical_reserve
from entity_takeover import extract
from renderer_settings import recorded_shader_pack
from takeover_experiment import ROOT, TARGET, EXTRA_ROOT, WORKSPACE_HARD_LIMIT_GIB, digest, recycle, storage_preflight, write, EXTERNAL_LIMIT_GIB

VALIDATION = ROOT / 'validations/conformance-takeover'
RESULT = VALIDATION / 'result/world-materials-134'
CLIENT = VALIDATION / 'instance' / TARGET / 'm134'


def world_probe_jar():
    # This session enables only WorldMaterialsProbe, not the full takeover census.
    # javac may retain identical old class files after formatting-only source changes;
    # the active probe and its changed poll seam must both have been compiled.
    base = ROOT / f'versions/{TARGET}'
    classes = base / 'build/classes/java/probe'
    for relative in ('com/radiance/audit/WorldMaterialsProbe', 'com/radiance/audit/AlgorithmPackContractProbe', 'com/radiance/audit/FarCoordinatesProbe', 'com/radiance/audit/SceneStoreProbe', 'com/radiance/audit/FluidBoundaryProbe', 'com/radiance/audit/EndSeaWorldMaterialProbe', 'com/radiance/audit/DisplayOutputProbe', 'com/radiance/audit/OpticalMotionProbe',
                     'com/radiance/audit/OpticalQualityProbe', 'com/radiance/audit/OpticalBalanceProbe',
                     'com/radiance/audit/BlockPublicationProbe',
                     'com/radiance/audit/EntityPublicationProbe',
                     'com/radiance/audit/MovingModelsProbe',
                     'com/radiance/audit/RendererReplacementProbe',
                     'com/radiance/audit/PipelineSettingsProbe',
                     'com/radiance/audit/SettingsPersistenceProbe',
                     'com/radiance/audit/GeometryBudgetProbe',
                     'com/radiance/audit/UnregisteredSourceProbe',
                     'com/radiance/audit/mixin/ModelFacesAccessor',
                     'com/radiance/audit/MediumContactFixture',
                     'com/radiance/audit/NativeSceneReplayProbe',
                     'com/radiance/audit/mixin/MinecraftAuditMixin'):
        source = base / ('src/probe/java/' + relative + '.java')
        compiled = classes / (relative + '.class')
        if not compiled.is_file() or source.stat().st_mtime_ns > compiled.stat().st_mtime_ns:
            raise RuntimeError('Compile the active world material probe first: ' + relative)
    output = ROOT / 'components/render_diagnostics/build/world-materials-probe.jar'
    with zipfile.ZipFile(output, 'w', zipfile.ZIP_DEFLATED) as archive:
        for directory in (classes, base / 'build/resources/probe'):
            for file in directory.rglob('*'):
                if file.is_file(): archive.write(file, file.relative_to(directory).as_posix())
    return output


def display_fixture_pack(client, case):
    from PIL import Image
    destination=client/'resourcepacks/display-fixture.zip'
    destination.parent.mkdir(parents=True,exist_ok=True)
    with zipfile.ZipFile(destination,'w',zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('pack.mcmeta',json.dumps(dict(pack=dict(pack_format=34,description='Owned emissive surface and mirror fixture'))))
        for name,colour in (('sea_lantern',(0,10,0,254)),('iron_block',(255,230,0,255))):
            image=Image.new('RGBA',(16,16),colour)
            data=io.BytesIO();image.save(data,format='PNG')
            archive.writestr('assets/minecraft/textures/block/'+name+'_s.png',data.getvalue())
    options=client/'options.txt'
    lines=options.read_text().splitlines()
    for i,line in enumerate(lines):
        if line.startswith('resourcePacks:'):
            packs=json.loads(line.partition(':')[2]);packs.append('file/display-fixture.zip')
            lines[i]='resourcePacks:'+json.dumps(packs)
            break
    else:lines.append('resourcePacks:'+json.dumps(['vanilla','file/display-fixture.zip']))
    options.write_text('\n'.join(lines)+'\n',encoding='utf8')
    write(case/'display-fixture.json',dict(path=str(destination),sha256=digest(destination),
        seaLanternSpecularAlpha=254,mirrorSpecularGreen=230,albedo='Existing source textures unchanged'))


def normal_fixture_pack(client, case, relief=False):
    from PIL import Image

    destination = client / 'resourcepacks/labpbr-normal-fixture.zip'
    destination.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(destination, 'w', zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('pack.mcmeta', json.dumps(dict(pack=dict(
            pack_format=34, description='Radiance owned normal and height fixture'))))
        for material, specular in (('yellow', (96, 10, 0, 255)), ('orange', (230, 255, 0, 255))):
            for suffix, colour in (('', (160, 160, 160, 255)), ('_s', specular), ('_n', None)):
                image = Image.new('RGBA', (16, 16), colour or (128, 128, 255, 255))
                if suffix == '_n':
                    for x in range(16):
                        for y in range(16):
                            height = 63 if relief and (x // 4 + y // 4) % 2 == 0 else 255
                            image.putpixel((x, y), ((37, 128, 218, 128)[x // 4], 128, 255, height))
                data = io.BytesIO()
                image.save(data, format='PNG')
                archive.writestr('assets/minecraft/textures/block/' + material + '_concrete' + suffix + '.png', data.getvalue())
        if relief:
            # A flat normal companion alone must never turn a medium into a solid relief surface.
            data = io.BytesIO()
            Image.new('RGBA', (16, 16), (128, 128, 255, 255)).save(data, format='PNG')
            archive.writestr('assets/minecraft/textures/block/lime_stained_glass_n.png', data.getvalue())
            for suffix, rgba in (('', (160, 160, 160, 255)), ('_s', (96, 10, 64, 255))):
                data = io.BytesIO()
                Image.new('RGBA', (16, 16), rgba).save(data, format='PNG')
                archive.writestr('assets/minecraft/textures/block/blue_concrete' + suffix + '.png', data.getvalue())
            for name, scattering in (('poppy', 255), ('dandelion', 0)):
                resource = 'minecraft:block/' + name
                faces = {side: dict(texture='#film', uv=[0, 0, 16, 16]) for side in ('east', 'west')}
                model = dict(textures=dict(film=resource, particle=resource), elements=[
                    {'from': [8, 0, 0], 'to': [8, 16, 16], 'faces': faces}])
                archive.writestr('assets/minecraft/models/block/' + name + '.json', json.dumps(model))
                for suffix, rgba in (('', (62, 138, 60, 255)), ('_s', (119, 10, scattering, 255))):
                    data = io.BytesIO()
                    Image.new('RGBA', (16, 16), rgba).save(data, format='PNG')
                    archive.writestr('assets/minecraft/textures/block/' + name + suffix + '.png', data.getvalue())
    options = client / 'options.txt'
    lines = options.read_text(encoding='utf8').splitlines()
    packs = next((json.loads(line.partition(':')[2]) for line in lines if line.startswith('resourcePacks:')), [])
    packs.append('file/' + destination.name)
    lines = [line for line in lines if not line.startswith('resourcePacks:')]
    options.write_text('\n'.join(lines) + '\nresourcePacks:' + json.dumps(packs) + '\n', encoding='utf8')
    write(case / 'normal-fixture.json', dict(sha256=digest(destination), source='Generated solid albedo and byte-normal stripes; no third-party assets',
                                          normalRedBytes=[37, 128, 218, 128], normalGreenByte=128,
                                          heightBytes=[63, 255] if relief else [255],
                                          flatTransmissionMap=relief,
                                          emissionByte=255, materials=['diffuse', 'metal']))


def medium_fixture_pack(client, case):
    from PIL import Image
    destination = client/'resourcepacks/medium-boundary-fixture.zip'
    destination.parent.mkdir(parents=True,exist_ok=True)
    with zipfile.ZipFile(destination,'w',zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('pack.mcmeta',json.dumps(dict(pack=dict(pack_format=34,description='Owned rough normal-mapped glass boundary fixture'))))
        for suffix,colour in (('_n',(94,128,255,255)),('_s',(128,10,0,255))):
            data=io.BytesIO();Image.new('RGBA',(16,16),colour).save(data,format='PNG')
            archive.writestr('assets/minecraft/textures/block/cyan_stained_glass'+suffix+'.png',data.getvalue())
    options=client/'options.txt';lines=options.read_text(encoding='utf8').splitlines()
    packs=next((json.loads(line.partition(':')[2]) for line in lines if line.startswith('resourcePacks:')),[])
    packs.append('file/'+destination.name)
    options.write_text('\n'.join(line for line in lines if not line.startswith('resourcePacks:'))+'\nresourcePacks:'+json.dumps(packs)+'\n',encoding='utf8')
    write(case/'medium-fixture.json',dict(sha256=digest(destination),normal=[94,128,255,255],specular=[128,10,0,255],albedo='Unmodified cyan stained glass texture'))


def far_coordinate_result(case):
    from PIL import Image
    import numpy as np

    def edges(profile, bands, label):
        # Measure the silhouette against its local background. Absolute pixel
        # color varies with exposure, clouds, and the block face's shading.
        gradient = np.diff(np.convolve(profile, np.ones(5) / 5, mode='same'))
        bounds = []
        for direction, (low, high) in zip((1, -1), bands):
            start, end = int(len(profile) * low), int(len(profile) * high)
            response = direction * gradient[start:end]
            peak = response.max()
            if peak < 2:
                raise ValueError(f'No discernible edge at {label}: {peak}')
            samples = np.flatnonzero(response >= 0.7 * peak)
            bounds.append(float(start + 0.5 + np.average(samples, weights=response[samples])))
        return bounds

    silhouettes = {}
    for origin in range(3):
        for boundary in (64, 96):
            for phase in ('before', 'after'):
                label = f'far-{origin}-{boundary}-{phase}'
                with Image.open(case/'screenshots'/f'{label}.png') as shot:
                    rows = shot.convert('RGB').crop((0, int(0.485 * shot.height),
                                                     shot.width, int(0.53 * shot.height)))
                    red, green, blue = np.moveaxis(np.asarray(rows, dtype=np.int16), -1, 0)
                terrain = np.median(blue - np.maximum(red, green), axis=0)
                rigid = np.median(np.minimum(red, green) - blue, axis=0)
                silhouettes[origin, boundary, phase] = {
                    'terrain': edges(terrain, ((0.445, 0.477), (0.487, 0.515)), label + '/terrain'),
                    'rigid': edges(rigid, ((0.365, 0.397), (0.403, 0.430)), label + '/rigid'),
                }

    checks = []
    for boundary in (64, 96):
        for name in ('terrain', 'rigid'):
            near = np.asarray([silhouettes[0, boundary, phase][name] for phase in ('before', 'after')])
            expected_delta = near[1] - near[0]
            for origin in (1, 2):
                far = np.asarray([silhouettes[origin, boundary, phase][name] for phase in ('before', 'after')])
                delta_error = float(np.max(np.abs(far[1] - far[0] - expected_delta)))
                edge_error = float(np.max(np.abs(far - near)))
                checks.append(dict(origin=origin, boundary=boundary, object=name, control=near.tolist(),
                                   measured=far.tolist(), deltaError=delta_error, edgeError=edge_error,
                                   passed=bool(np.all(np.abs(expected_delta) >= 2)
                                               and delta_error <= 2 and edge_error <= 2)))
    return dict(passed=all(check['passed'] for check in checks), checks=checks,
                screenshots={f'{k[0]}-{k[1]}-{k[2]}':v for k,v in silhouettes.items()})


def prepare_optical_city(case, archive, tilted=False):
    # Never load an in-place player save. The two cities share the terrain,
    # but only the second has the tilted, independently transformed tower.
    source = archive.resolve(strict=True)
    if not source.is_relative_to(ROOT / 'validations') or 'result' not in source.parts:
        raise ValueError('Optical city input must be a frozen validation result')
    expected = ('18289e0226ace5b77a98d5ee99cc6e8fb2c323f874ba0c2eb6902be833d6f5c8' if tilted else
                '598258dd12712d3039afc589f216e7868c61d91bf4f8407003a23dd4e296846e')
    if digest(source) != expected:
        raise ValueError('Expected a matching frozen Newport City snapshot and mod set')
    home = CLIENT / 'saves' / 'Audit Benchmark'
    home.mkdir(parents=True, exist_ok=False)
    with zipfile.ZipFile(source) as world:
        for member in world.infolist():
            if member.is_dir():
                continue
            entry = Path(member.filename)
            config = tilted and entry.parts[0] == 'config'
            root = CLIENT / 'config' if config else home
            target = root / entry.relative_to('config' if config else 'world')
            if not target.resolve().is_relative_to(root.resolve()):
                raise ValueError('City archive leaves owned instance')
            target.parent.mkdir(parents=True, exist_ok=True)
            with world.open(member) as input_file, target.open('xb') as output:
                shutil.copyfileobj(input_file, output)
    (CLIENT / '.radiance-audit-test-instance').touch()
    (CLIENT / '.radiance-optical-city').touch()
    write(case / 'city-input.json', dict(path=str(source), sha256=expected, tilted=tilted))


def play_optics_attributes(text):
    key = 'render_pipeline.module.ray_tracing.attribute.'
    for name, value in (('coverage_mode', key + 'coverage_mode.stochastic'),
                        ('transparent_split_mode', key + 'transparent_split_mode.stochastic'),
                        ('num_reflections', '12'), ('num_refractions', '8'),
                        ('enable_parallax', 'render_pipeline.true')):
        text, count = re.subn(r'(?m)^' + re.escape(key + name) + r'=[^\n]*$', key + name + '=' + value, text)
        if count != 1:
            raise ValueError('Missing or duplicate optical attribute ' + name)
    return text


def run(mode, label, core, extra=None, reuse_cache=None, shader_pack=None, shader_preflight=None, workspace_limit_gib=WORKSPACE_HARD_LIMIT_GIB, algorithm="default", external_limit_gib=EXTERNAL_LIMIT_GIB, settings_input=None, settings_archive=None,
        diagnostics=None, temporary_storage_waiver=False, profile_seconds=0, profile_delay_seconds=0,
        shared_native_runtime=False, city_world=None, optical_audit=None, contact_across_section=False, play_optics=False):
    check_global_stop(ROOT, RESULT)
    if play_optics and mode != 'optical-quality':
        raise ValueError('--play-optics requires the full optical-quality route')
    if contact_across_section and mode != 'contact-faces':
        raise ValueError('--contact-across-section requires contact-faces')
    if mode in ('source-pack', 'diagram-preview') and not extra:
        raise ValueError('The requested probe needs the matching Extra release')
    optical_water = mode == 'optical-water'
    cost = mode == 'optical-cost'
    balance = mode == 'optical-balance'
    if optical_audit is not None and (not balance or optical_audit not in ('auto', '0', '1')):
        raise ValueError('--optical-audit requires optical-balance and an explicit SER mode')
    tilted = balance and extra is not None
    city = mode == 'optical-city' or balance
    optics = optical_water or city or cost or mode in ('optical-quality', 'optical-coverage')
    if city != (city_world is not None):
        raise ValueError('The two optical city routes require --city-world')
    if optics:
        if (extra and not tilted) or settings_input or shader_pack or profile_seconds or os.environ.get('RADIANCE_SCENE_CAPTURE'):
            raise ValueError('The fixed optical fixture uses only the packaged renderer and its registered settings')
        name = 'prism_optics_20261212'
        registry = tomllib.loads((ROOT / 'inputs.toml').read_text(encoding='utf8'))
        local = tomllib.loads((ROOT / 'local.toml').read_text(encoding='utf8'))
        optical_input = Path(local['inputs'][name]).resolve()
        if (digest(optical_input) not in registry[name]['sha256'] or
                (settings_archive is not None and digest(settings_archive) != digest(optical_input))):
            raise RuntimeError('Optical preset or resource pack changed')
    if not 0 <= profile_seconds <= 120 or not 0 <= profile_delay_seconds <= 120:
        raise ValueError('Profile duration must be within the existing probe limit')
    if shader_pack is not None:
        report=json.loads(shader_preflight.read_text()) if shader_preflight else {}
        if not report.get('passed') or report.get('packSha256')!=digest(shader_pack):
            raise RuntimeError('Startup isolation requires a passing preflight for this exact pack')
    runtime_id, runtime_links = None, {}
    reserve = 500_000_000
    if shared_native_runtime:
        from vanilla_performance import native_runtime_links
        source = (ROOT / 'components/native_renderer/build/runtime').resolve()
        if os.name != 'nt' or not source.is_relative_to(ROOT / 'components/native_renderer/build'):
            raise ValueError('Shared Native runtime requires the owned Windows build output')
        with zipfile.ZipFile(core) as bundle:
            runtime_id, runtime_links = native_runtime_links(bundle, source)
        # The auxiliary-only fixture uses the small owned world and keeps no
        # capture images or frame profiles. Unlinked package data still counts.
        minimum = 225_000_000 if mode == 'scene-store-auxiliary' else 250_000_000
        reserve = max(minimum, reserve - sum(entry['bytes'] for entry in runtime_links.values()))
    if optics:
        # Up to 80 cropped GPU readbacks, 21 full screenshots and the evidence archive.
        # The display burst adds 48 RGBA16F strips and their archived copy.
        reserve = 2 * 1024**3 + (2 * 48 * 560 * 1440 * 8 if tilted else 0)
    occupancy = storage_preflight(workspace_limit_gib=workspace_limit_gib, external_limit_gib=external_limit_gib,
                                  temporary_waiver=temporary_storage_waiver, reserve_bytes=reserve)
    if temporary_storage_waiver:
        physical_reserve(VALIDATION, 2 * 1024**3)
    if CLIENT.exists() or (RESULT / 'DEVICE_LOST.json').exists():
        raise RuntimeError('Retained client or device-loss boundary; inspect before continuing')
    memory_diagnostics.client_headroom(large_scene=optics or settings_input is not None)
    case = RESULT / (label + '-' + mode + '-' + time.strftime('%Y%m%d-%H%M%S'))
    case.mkdir(parents=True, exist_ok=False)
    if optical_water:
        # Use the complete media sweep, with the pinned RR viewport and an
        # additional image check only for this explicit optical profile.
        mode = 'media'
    fixture.REPOSITORY_RUN = VALIDATION / 'instance'
    if city:
        prepare_optical_city(case, city_world, tilted)
    else:
        fixture.create(CLIENT, '1.21.1', modded=False, tier=1)
    if runtime_links:
        runtime = CLIENT / '.radiance/runtime' / runtime_id
        for name, entry in runtime_links.items():
            link = runtime / name
            link.parent.mkdir(parents=True, exist_ok=True)
            link.symlink_to(entry['path'])
        write(case / 'shared-runtime.json', dict(id=runtime_id, links=runtime_links, reserveBytes=reserve))
    settings_source = Path(settings_archive).resolve() if settings_archive is not None else VALIDATION/'result/settings-template.zip'
    if settings_archive is not None and not settings_source.is_relative_to(ROOT/'validations'):
        raise ValueError('A frozen settings archive must be owned validation data')
    if optics and settings_archive is None:
        settings_source = optical_input
    extract(settings_source, CLIENT)
    write(case/'frozen-settings-input.json',dict(path=str(settings_source),sha256=digest(settings_source)))
    if settings_input is not None:
        if mode != 'levitite-stress':
            raise ValueError('The registered gameplay settings override is limited to the effect benchmark')
        registry = tomllib.loads((ROOT/'inputs.toml').read_text(encoding='utf8'))
        local = tomllib.loads((ROOT/'local.toml').read_text(encoding='utf8'))
        source = Path(local['inputs'][settings_input])
        if digest(source) not in registry[settings_input]['sha256']:
            raise RuntimeError('Changed registered gameplay settings')
        extract(source, CLIENT)
        write(case/'gameplay-settings-input.json', dict(name=settings_input, sha256=digest(source)))
    (CLIENT / '.radiance-takeover-stages').write_text('Owned material/startup check\n', encoding='utf8')
    if reuse_cache is not None:
        extract(reuse_cache, CLIENT)
        write(case/'cache-input.json',dict(path=str(reuse_cache),sha256=digest(reuse_cache)))
    settings=CLIENT/'radiance/pipeline.yaml'
    if mode == 'far-coordinates':
        options = CLIENT/'options.txt'
        lines = options.read_text(encoding='utf8').splitlines()
        options.write_text('\n'.join('renderDistance:4' if row.startswith('renderDistance:') else row
                                     for row in lines) + '\n', encoding='utf8')
    if mode in ('reconstruction-nrd', 'reconstruction-rr'):
        preset = 'rt_dlss' if mode == 'reconstruction-rr' else 'rt_nrd_fsr'
        text, count = re.subn(r'^presetName: .+$', 'presetName: render_pipeline.preset.' + preset,
                              settings.read_text(encoding='utf8'), flags=re.MULTILINE)
        if count != 1:
            raise RuntimeError('Expected one startup preset for the reconstruction check')
        settings.write_text(text, encoding='utf8')
        options = CLIENT/'radiance/options.properties'
        lines = [line for line in options.read_text(encoding='utf8').splitlines()
                 if line.partition('=')[0].strip() != 'dlssFrameGeneration']
        options.write_text('\n'.join(lines + ['dlssFrameGeneration=false', '']), encoding='utf8')
    if mode == 'frame-execution':
        text = settings.read_text(encoding='utf8')
        for attribute in ('ray_tracing.attribute.use_sharc', 'tone_mapping.attribute.enable_auto_exposure'):
            expression = r'(name: render_pipeline.module.' + re.escape(attribute) + r'\n\s+type: bool\n\s+value: )[^\n]+'
            text, count = re.subn(expression, r'\g<1>render_pipeline.false', text)
            if count != 1:
                raise RuntimeError('Missing frame comparison control: ' + attribute)
        settings.write_text(text, encoding='utf8')
    if shader_pack is not None:
        if mode!='startup':raise RuntimeError('Compile isolation must not enter a world')
        selected=CLIENT/'radiance/shader-packs/startup-isolation.zip'
        selected.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(shader_pack,selected)
        text=settings.read_text(encoding='utf8')
        text,count=re.subn(r'(name: render_pipeline.module.ray_tracing.attribute.shader_pack_path\n\s+type: string\n\s+value: )[^\n]+',lambda m:m[1]+"'shader-packs/startup-isolation.zip'",text)
        if count!=1:raise RuntimeError('Shader selection missing')
        settings.write_text(text,encoding='utf8')
        write(case/'shader-isolation.json',dict(path=str(shader_pack),sha256=digest(shader_pack),worldEntered=False))
    resolved_algorithm = 'default' if algorithm in ('default', 'vanilla-pt', 'advanced') else algorithm
    contract_check = mode in ('wave2-case-b', 'wave2-case-b-restart')
    if contract_check:
        import external_fixture
        external_fixture.install(CLIENT)
        external = CLIENT / 'shaderpacks/wave2-valid-v1.zip'
        paths = [external, external.with_name('wave2-bad-contract.zip'), external.with_name('wave2-bad-shader.zip')]
        write(case / 'external-selection.json', dict(
            restart=mode.endswith('-restart'), hashes={p.name: digest(p) for p in paths}))
        if mode.endswith('-restart') and recorded_shader_pack(settings.read_text(encoding='utf8'), '') != str(external.resolve()):
            raise ValueError('Restart requires the exact saved selection of the owned external pack')
    if shader_pack is None and mode != 'wave2-case-b-restart':
        text,count=re.subn(r'(name: render_pipeline.module.ray_tracing.attribute.shader_pack_path\n\s+type: string\n\s+value: )[^\n]+',
                           lambda m:m[1]+"'shaders/world/ray_tracing/"+resolved_algorithm+".zip'",settings.read_text(encoding='utf8'))
        if count!=1:raise RuntimeError('Built-in shader selection missing')
        settings.write_text(text,encoding='utf8')
        with zipfile.ZipFile(core) as product:
            with zipfile.ZipFile(io.BytesIO(product.read('shaders/world/ray_tracing/'+resolved_algorithm+'.zip'))) as pack:
                attributes=json.loads(pack.read('configs.json'))['attributes']
        destination=CLIENT/('radiance/shaders/world/ray_tracing/'+resolved_algorithm+'.zip.txt')
        if not destination.is_file():
            destination.write_text(''.join(a['name']+'='+str(a['default_value'])+'\n' for a in attributes),encoding='utf8')
        if play_optics:
            destination.write_text(play_optics_attributes(destination.read_text(encoding='utf8')), encoding='utf8')
        if mode == 'optical-coverage':
            attributes = destination.read_text(encoding='utf8')
            if attributes.count('.coverage_mode.layered') != 1:
                raise RuntimeError('Expected the registered layered preset')
            destination.write_text(attributes.replace('.coverage_mode.layered', '.coverage_mode.stochastic'), encoding='utf8')

    if resolved_algorithm != 'default' or mode == 'light-toggle':
        collect_emission = mode != 'light-toggle'
        options_file = CLIENT/'radiance/options.properties'
        options_text = options_file.read_text(encoding='utf8') if options_file.is_file() else ''
        options = [line for line in options_text.splitlines() if not line.startswith('collectChunkEmission=')]
        options.append('collectChunkEmission=' + str(collect_emission).lower())
        options_file.write_text('\n'.join(options) + '\n', encoding='utf8')
        write(case/'emission-input.json', dict(collectChunkEmission=collect_emission))
    write(case/'algorithm.json',dict(builtIn=resolved_algorithm))
    write(case/'settings-input.json',dict(source=str(settings_source),sha256=digest(settings)))
    if mode in ('surfaces','normals','parallax','pbr-distance','media','endsea','endsea-end','endsea-far','display'):
        text=settings.read_text(encoding='utf8')
        controls=dict(exposure_up_speed='1.0',exposure_down_speed='3.0',
                      log2_luminance_min='-20.0',max_exposure='65536.0')
        shader_controls={}
        if mode in ('surfaces','normals','parallax','pbr-distance','media','endsea','endsea-end','endsea-far','display'):
            with zipfile.ZipFile(core) as product:
                with zipfile.ZipFile(io.BytesIO(product.read('shaders/world/ray_tracing/'+resolved_algorithm+'.zip'))) as pack:
                    attributes=json.loads(pack.read('configs.json'))['attributes']
            moon=next(a for a in attributes if a['name'].endswith('.attribute.moon_radiance'))
            budgets={a['name']:a['default_value'] for a in attributes
                     if a['name'].endswith(('.attribute.num_reflections', '.attribute.num_refractions'))}
            if not budgets:
                budgets={'render_pipeline.module.ray_tracing.attribute.num_ray_bounces':'8'}
            shader_controls={moon['name']:moon['default_value'], **budgets}
            if mode == 'parallax':
                enabled = os.environ.get('RADIANCE_TEST_PARALLAX', '1') == '1'
                shader_controls['render_pipeline.module.ray_tracing.attribute.enable_parallax'] = (
                    'render_pipeline.true' if enabled else 'render_pipeline.false')
            shader_settings=CLIENT/('radiance/shaders/world/ray_tracing/'+resolved_algorithm+'.zip.txt')
            properties=shader_settings.read_text(encoding='utf8')
            for key,value in shader_controls.items():
                properties,count=re.subn(r'(?m)^'+re.escape(key)+r'=[^\n]*$',
                                         lambda _:key+'='+value,properties)
                if count==0 and key in budgets:
                    properties=properties.rstrip()+'\n'+key+'='+value+'\n'
                elif count!=1:
                    raise RuntimeError('Controlled shader material configuration absent: '+key)
            shader_settings.write_text(properties,encoding='utf8')
        for name,value in controls.items():
            expression=r'(name: render_pipeline.module.tone_mapping.attribute.'+name+r'\n\s+type: [^\n]+\n\s+value: )[^\n]+'
            text,count=re.subn(expression,lambda match:match[1]+"'"+value+"'",text)
            if count!=1:raise RuntimeError('Controlled material configuration absent: '+name)
        settings.write_text(text,encoding='utf8')
        write(case/'controlled-settings.json',dict(values=controls,shaderValues=shader_controls,sha256=digest(settings),
                                                   scope='Owned functional fixture only; user configuration preserved'))
    shutil.copyfile(settings,case/'pipeline-input.yaml')
    shader_settings=CLIENT/('radiance/shaders/world/ray_tracing/'+resolved_algorithm+'.zip.txt')
    shutil.copyfile(shader_settings,case/'shader-attributes-input.txt')
    if settings_input is not None:
        from renderer_settings import expectations
        write(case/'expected-rendering.json', expectations(core, CLIENT))
    options = CLIENT / 'options.txt'
    lines = [line for line in options.read_text().splitlines()
             if not line.startswith(('soundCategory_master:', 'soundCategory_music:', 'pauseOnLostFocus:'))]
    if os.environ.get('RADIANCE_SCENE_CAPTURE') or mode == 'frame-execution':
        lines = ['renderDistance:8' if line.startswith('renderDistance:') else line for line in lines]
    options.write_text('\n'.join(lines) + '\nsoundCategory_master:0.0\nsoundCategory_music:0.0\npauseOnLostFocus:false\n', encoding='utf8')
    if mode in ('normals','parallax'):
        normal_fixture_pack(CLIENT, case, relief=mode == 'parallax')
    if mode == 'media':
        medium_fixture_pack(CLIENT, case)
    if mode in ('display', 'lights', 'light-toggle', 'optical-motion'):
        display_fixture_pack(CLIENT, case)
    mods = CLIENT / 'mods'
    mods.mkdir()
    products = [core.resolve(), world_probe_jar()]
    if extra is not None:
        products.append(extra.resolve())
        if mode in ('diagram-preview', 'handoff','levitite','levitite-ponder','levitite-stress'):
            base = EXTRA_ROOT / f'versions/{TARGET}/build'
            probe_name={'diagram-preview':'DiagramParityProbe','levitite-stress':'LevititeStressProbe','levitite':'LevititeWorldProbe','levitite-ponder':'LevititePonderProbe','handoff':'SableHandoffProbe'}[mode]
            source = base.parent / ('src/probe/java/com/radiance/extra/audit/'+probe_name+'.java')
            compiled = base / ('classes/java/probe/com/radiance/extra/audit/'+source.stem+'.class')
            if not compiled.is_file() or source.stat().st_mtime_ns > compiled.stat().st_mtime_ns:
                raise RuntimeError('Compile the active Extra probe first')
            probe = base / 'libs/radiance_extra-handoff-probe.jar'
            with zipfile.ZipFile(probe, 'w', zipfile.ZIP_DEFLATED) as archive:
                for directory in (base/'classes/java/probe', base/'resources/probe'):
                    for file in directory.rglob('*'):
                        if file.is_file(): archive.write(file, file.relative_to(directory).as_posix())
            products.append(probe)
        local = tomllib.loads((ROOT / 'local.toml').read_text(encoding='utf8'))
        registry = tomllib.loads((ROOT / 'inputs.toml').read_text(encoding='utf8'))
        inputs = ('create', 'sable', 'aeronautics_bundled')
        if not tilted and mode not in ('endsea-end','endsea-far', 'diagram-preview', 'handoff','levitite','levitite-ponder','levitite-stress','scene-store','scene-store-auxiliary','frame-execution','source-pack') and not os.environ.get('RADIANCE_SCENE_CAPTURE'):
            inputs += ('voxy',)
        for name in inputs:
            path = Path(local['inputs'][name])
            if digest(path) not in registry[name]['sha256']:
                raise RuntimeError('Local input identity changed: ' + name)
            products.append(path)
    for product in products:
        (mods / product.name).symlink_to(product)
    cp = json.loads((ROOT / 'build/takeover-stages/packaged-launch-classpath.json').read_text())['files']
    if any('/classes/java/main' in p.replace('\\', '/') for p in cp):
        raise RuntimeError('Development product classes shadow packaged JAR')
    argument = os.pathsep.join(cp).replace('\\', '\\\\').replace('"', '\\"')
    (case / 'classpath.args').write_text('-cp\n"' + argument + '"\n', encoding='utf8')
    java = next((Path.home() / '.gradle/jdks').glob('eclipse_adoptium-21*/bin/java.exe'))
    moddev = ROOT / f'versions/{TARGET}/build/moddev'
    width, height = (2560, 1440) if optics else (1920, 1080)
    program = moddev / 'packagedClientRunProgramArgs.txt'
    overrides = {'--username': 'RecRivenVI', '--width': str(width), '--height': str(height)}
    if optics:
        # ModDev already supplies all three. A duplicate flag can select the
        # development viewport instead of the one used for these measurements.
        lines = program.read_text(encoding='utf8').splitlines()
        for option, value in overrides.items():
            if lines.count(option) != 1:
                raise ValueError('Expected exactly one ModDev option ' + option)
            lines[lines.index(option) + 1] = value
        program = case / 'optics-program.args'
        program.write_text('\n'.join(lines) + '\n', encoding='utf8')
    args = [str(java),
            f'-javaagent:{ROOT / "components/render_diagnostics/build/benchmark-support/radiance-benchmark-agent.jar"}',
            f'-agentpath:{ROOT / "components/render_diagnostics/build/native/aftermath/RelWithDebInfo/radiance-aftermath-agent.dll"}=gpu-diagnostics',
            '-Dradiance.audit.experiments=true', '-Dradiance.audit.unattended=true',
            '-Dradiance.audit.benchmark=true', '-Dradiance.audit.benchmark.version=1.21.1-neoforge',
            '-Dradiance.audit.correctnessOnly=true',
            '-Dradiance.extra.sourceAudit=true',
            '-Dradiance.audit.worldMaterials134=' + mode, '-Dvalidation.result=' + str(case),
            f'-Dradiance.audit.cityWidth={width}', f'-Dradiance.audit.cityHeight={height}',
            '-Dradiance.audit.cityBorderless=true',
            f'-XX:StartFlightRecording=filename={case / "startup.jfr"},settings=profile,dumponexit=true,maxsize=32m',
            f'@{case / "classpath.args"}', f'@{moddev / "packagedClientRunVmArgs.txt"}',
            '-Xmx12G' if optics else '-Xmx4G', f'@{program}']
    if not optics:
        for option, value in overrides.items():
            args.extend((option, value))
    if contact_across_section:
        args.insert(1, '-Dradiance.audit.contactAcrossSection=true')
    if mode == 'wave2-case-b':
        args.insert(1, '-Dradiance.audit.verifyFailedExternalRebuild=true')
    if mode == 'source-admission':
        args.insert(1, '-Dradiance.audit.unregisteredSource=true')
    if mode != 'startup':
        args += ['--quickPlaySingleplayer', 'Audit Benchmark']
    if profile_seconds:
        args[1:1] = ['-Dradiance.audit.profileControl=true', '-Dradiance.audit.nativePerformance=true']
    if settings_input is not None:
        args.insert(1, '-Dradiance.audit.expectedRenderingConfig=' + str(case/'expected-rendering.json'))
        args.insert(1, '-Xms512M')
        args[next(i for i,value in enumerate(args) if value.startswith('-Xmx'))] = '-Xmx16G'
    env = dict(os.environ, MCVR_DEVICE_LOSS_TRACE='1', MCVR_LOCAL_AFTERMATH='1')
    if optics:
        args = [value for value in args if not value.startswith('-XX:StartFlightRecording=')]
        env.update(RADIANCE_SER_MODE=optical_audit or 'auto',
                   RADIANCE_SHARC_AUDIT='1' if optical_audit is not None else '0',
                   RADIANCE_NATIVE_FRAME_WORKER='1', RADIANCE_CAPTURE_CENTER_FRACTION='0.16')
        env.pop('RADIANCE_CAPTURE_SINGLE_FRAME', None)
        env.pop('RADIANCE_REPLAY_LIVE_SEED', None)
    if mode in ('reconstruction-nrd', 'reconstruction-rr'):
        env['RADIANCE_SER_MODE'] = '0'
        env.pop('RADIANCE_RECONSTRUCTION', None)
    if mode == 'light-toggle' or city or cost:
        env['RADIANCE_CHUNK_PERF'] = '1'
    if mode == 'frame-execution':
        write(case/'frame-execution-input.json', dict(worker=env.get('RADIANCE_NATIVE_FRAME_WORKER'),
                                                      seed=int(env['RADIANCE_REPLAY_LIVE_SEED']),
                                                      fixedExposure=True, sharc=False))
    if diagnostics is not None and not memory_diagnostics.diagnostic_environment(env, diagnostics):
        args = [value for value in args if not value.startswith('-agentpath:')]
    if mode == 'levitite-stress':
        env['RADIANCE_CHUNK_PERF'] = '1'
    if mode == 'levitite':
        env['RADIANCE_AUDIT_COMPUTED_SURFACES'] = '1'
    if optical_water:
        args[1:1] = ['-Dradiance.audit.paneCapture=true', '-Dradiance.audit.capture=true']
        env['RADIANCE_CAPTURE_CENTER_FRACTION'] = '0.94'
        env['RADIANCE_CAPTURE_SINGLE_FRAME'] = '1'
    if balance or cost:
        args[1:1] = ['-Dradiance.audit.nativePerformance=true', '-Dradiance.audit.profileControl=true']
    if balance:
        if tilted:
            args.insert(1, '-Dradiance.audit.tiltedCity=true')
        args.insert(1, '-Dradiance.audit.capture=true')
        env['RADIANCE_CAPTURE_CENTER_FRACTION'] = '0.78'
        env['RADIANCE_CAPTURE_SINGLE_FRAME'] = '1'
    if mode in ('optical-quality', 'optical-coverage', 'pbr-distance', 'optical-motion'):
        args.insert(1, '-Dradiance.audit.capture=true')
    if play_optics:
        args.insert(1, '-Dradiance.audit.coverageTurn=true')
    if mode == 'display':
        args = [value for value in args if not value.startswith('-XX:StartFlightRecording=')]
        env['RADIANCE_CAPTURE_SINGLE_FRAME'] = '1'
        if os.environ.get('RADIANCE_DISPLAY_CONTROLS_ONLY')=='1':args.insert(1,'-Dradiance.audit.displayControlsOnly=true')
        args.insert(1, '-Dradiance.audit.capture=true')
    env.pop('MOD_CLASSES', None)
    write(case / 'launch.json', dict(args=args, storage=occupancy,externalLimitGiB=external_limit_gib,workspaceLimitSuspended=workspace_limit_gib is None or temporary_storage_waiver,diagnostics=diagnostics,pipelineSha256=digest(settings),shaderAttributesSha256=digest(shader_settings),runnerSha256=digest(Path(__file__)),
                                   executionModes=memory_diagnostics.execution_modes(env),
                                   products=[dict(path=str(p), sha256=digest(p)) for p in products]))
    write(case / 'client-headroom.json', memory_diagnostics.client_headroom(large_scene=optics or settings_input is not None))
    with (case / 'console.log').open('x', encoding='utf8') as output, guarded_process(
            case, args, cwd=CLIENT, env=env, stdout=output, stderr=subprocess.STDOUT) as process:
        write(case / 'process.json', dict(pid=process.pid))
        stopped = threading.Event()
        observers = [threading.Thread(target=memory_diagnostics.observe, args=(case, stopped, process.pid), daemon=True)]
        if mode in ('levitite-stress', 'media', 'optical-balance', 'optical-cost') or os.environ.get('RADIANCE_SCENE_CAPTURE'):
            from vanilla_performance import monitor
            from renderer_campaign import observe_wddm
            observers.extend([threading.Thread(target=monitor, args=(case, stopped, process.pid), daemon=True),
                              threading.Thread(target=observe_wddm, args=(case, stopped), daemon=True)])
        for observer in observers:
            observer.start()
        try:
            deadline = time.monotonic() + (480 if cost or balance or mode.startswith('scene-store') else 300)
            profile_requested = False
            profile_ready_at = None
            while process.poll() is None and time.monotonic() < deadline:
                log = CLIENT / 'logs/latest.log'
                content = log.read_text(encoding='utf8', errors='replace') if log.is_file() else ''
                content += (case / 'console.log').read_text(encoding='utf8', errors='replace')
                if device_lost(content):
                    if not (case / 'DEVICE_LOST.json').exists():
                        write(case / 'DEVICE_LOST.json', dict(case=str(case), automaticRetry=False))
                    deadline = min(deadline, time.monotonic() + 30)
                elif profile_seconds and not profile_requested and 'Starting integrated minecraft server' in content:
                    if profile_ready_at is None:
                        profile_ready_at = time.monotonic() + profile_delay_seconds
                    if time.monotonic() >= profile_ready_at:
                        path = case / 'profile-request.properties'
                        path.write_text(f'id=world-materials\nlabel={mode}\nseconds={profile_seconds}\n'
                                        f'requestedAt={time.time_ns() // 1_000_000}\n', encoding='utf8')
                        profile_requested = True
                time.sleep(1)
            if process.poll() is None:
                raise RuntimeError('Owned bounded session timed out; retained for diagnosis')
        finally:
            stopped.set()
            for observer in observers:
                observer.join(timeout=16)
    retain_completed_run(case, process.returncode, optical_water=optical_water, optical_audit=optical_audit,
                         play_optics=play_optics)


def verify_display_output(case):
    """Read the real post-GUI and post-encoding GPU captures, not screenshot brightness."""
    import math
    import struct
    import numpy as np
    report=json.loads((case/'world-materials.json').read_text())
    scale=report['referencePatchScale']
    controls_only='-Dradiance.audit.displayControlsOnly=true' in json.loads((case/'launch.json').read_text())['args']
    expected={'hdr-luminance-update','system-ui-white'} if controls_only else {'sdr-no-bloom','sdr-bloom','auto-hdr-bloom','hdr-luminance-update','system-ui-white'}
    results=[]
    with zipfile.ZipFile(case/'client-evidence.zip') as archive:
        for name in archive.namelist():
            if not name.startswith('radiance-display-captures/') or not name.endswith('/status.txt'):continue
            prefix=name.rsplit('/',1)[0]+'/'
            label=archive.read(prefix+'../request.accepted').decode().strip() if prefix+'../request.accepted' in archive.namelist() else archive.read(prefix.rsplit('frame-',1)[0]+'request.accepted').decode().strip()
            if label not in expected:raise AssertionError('Unexpected or duplicate display capture '+label)
            if archive.read(name).decode().strip()!='COMPLETE':raise AssertionError('GPU capture did not complete')
            metadata=dict(line.split('=',1) for line in archive.read(prefix+'display.txt').decode().splitlines())
            rows={row.split('\t')[0]:row.split('\t')[1:] for row in archive.read(prefix+'images.tsv').decode().splitlines()}
            width,height,fmt,size=map(int,rows['display-canvas'])
            canvas=np.frombuffer(archive.read(prefix+'display-canvas.bin'),dtype='<f2').reshape(height,width,4)
            fmt=int(rows['display-encoded'][2]); raw=archive.read(prefix+'display-encoded.bin')
            encoding=int(metadata['encoding']);ui_white=float(metadata['uiWhite'])
            if label=='hdr-luminance-update':
                if ui_white!=120 or float(metadata['referenceWhite'])!=180 or (encoding and float(metadata['peakNits'])!=800):
                    raise AssertionError('Requested display brightness was not applied '+str(metadata))
            if label=='system-ui-white':
                system_white=float(metadata['systemWhite'])
                if metadata['uiWhiteAutomatic']!='1' or abs(ui_white-min(1000,max(80,system_white)))>.01 or float(metadata['referenceWhite'])!=200:
                    raise AssertionError('Automatic GUI white did not match the current display '+str(metadata))
                if not abs(float(report['displayScenes'][-1]['uiWhite']))<1e-6:raise AssertionError('Auto setting was not retained')
            def decode_srgb(v):return v/12.92 if v<=0.04045 else ((v+0.055)/1.055)**2.4
            def decode_pq(v):
                p=v**(32/2523)
                return 10000*(max(p-3424/4096,0)/(2413/128-2392/128*p))**(16384/2610)
            patches=[]
            for x,value in ((16,1.),(34,128/255)):
                ix,iy=int(x*scale),int(16*scale)
                before=canvas[iy,ix,:3].astype(float)
                if np.max(np.abs(before-value))>.003:raise AssertionError('GUI patch not preserved before output '+str(before))
                index=iy*width+ix
                if fmt in (37,43,44,50):
                    after=np.frombuffer(raw,dtype='u1').reshape(height,width,4)[iy,ix,:3]/255
                    if fmt in (44,50):after=after[::-1]
                    target=value;tolerance=2/255
                elif fmt in (58,64):
                    packed=struct.unpack_from('<I',raw,index*4)[0]
                    channels=[(packed>>shift)&1023 for shift in (0,10,20)]
                    if fmt==58:channels.reverse()
                    after=np.array([decode_pq(c/1023) for c in channels])
                    target=decode_srgb(value)*ui_white;tolerance=max(.6,target*.012)
                elif fmt==97:
                    after=np.frombuffer(raw,dtype='<f2').reshape(height,width,4)[iy,ix,:3].astype(float)*80
                    target=decode_srgb(value)*ui_white;tolerance=max(.05,target*.002)
                else:raise AssertionError('Unsupported display capture format '+str(fmt))
                if np.max(np.abs(after-target))>tolerance:raise AssertionError('Display encoding mismatch '+str((after,target)))
                patches.append(dict(source=before.tolist(),output=after.tolist(),target=target,unit='nit' if encoding else 'sRGB'))
            exposure,log_lum,valid,_=struct.unpack('<ffII',archive.read(prefix+'exposure.bin'))
            if not math.isfinite(exposure) or exposure<=0 or not math.isfinite(log_lum) or valid!=1:raise AssertionError('Invalid real exposure state')
            hdr=np.frombuffer(archive.read(prefix+'world-hdr.bin'),dtype='<f2')
            if not np.all(np.isfinite(hdr)) or not np.any(hdr>0):raise AssertionError('Invalid world HDR radiance')
            peak_nits=None
            if encoding:
                if fmt in (58,64):
                    words=np.frombuffer(raw,dtype='<u4')
                    code=max(int(((words>>shift)&1023).max()) for shift in (0,10,20))/1023
                    peak_nits=decode_pq(code)
                else:
                    peak_nits=float(np.frombuffer(raw,dtype='<f2').reshape(-1,4)[:,:3].max())*80
                if peak_nits>float(metadata['peakNits'])*1.015:raise AssertionError('HDR output exceeded selected peak')
                if label=='auto-hdr-bloom' and peak_nits<=float(metadata['referenceWhite']):raise AssertionError('World highlights lost HDR headroom')
            results.append(dict(scene=label,metadata=metadata,patches=patches,exposure=exposure,meanLogLuminance=log_lum,peakOutputComponentNits=peak_nits))
            expected.remove(label)
    if expected:raise AssertionError('Missing completed display captures '+str(expected))
    console=(case/'console.log').read_text(errors='replace')
    update=console.split('DISPLAY_LUMINANCE_UPDATE begin',1)[1].split('DISPLAY_LUMINANCE_UPDATE end',1)[0]
    if 'CPU pipeline-create begin' in update or '[radiance-recreate] rebuild images=' in update:
        raise AssertionError('Brightness-only controls rebuilt world resources')
    write(case/'display-encoding-result.json',dict(passed=True,captures=results,visualAcceptance='pending-real-display'))


def scene_store_counts(log, auxiliary_only=False):
    rows = {}
    required = {'static':0, 'move-turn':0, 'place-break':4, 'chest':2, 'section-reload':2,
                'packs':5, 'dimension':2, 'auxiliary':1, 'sable':1}
    if auxiliary_only:
        required = {'auxiliary':1}
    keys = ('frames', 'nonempty', 'spaces', 'geometry', 'appearance')
    sample = re.compile(r'\[MCVR/SceneStore\]: verify view=(\w+) ' +
                        ' '.join(key+r'=(\d+)' for key in keys) + r' at=(\d+)')
    native = [(match[1], int(match[7]), tuple(map(int, match.groups()[1:6]))) for match in sample.finditer(log)]
    starts = dict(re.findall(r'SCENE_STORE begin (\S+) at=(\d+)', log))
    for name, events, end in re.findall(r'SCENE_STORE end (\S+) events=(\d+) frames=\d+ at=(\d+)', log):
        view = 'auxiliary' if name == 'auxiliary' else 'main'
        observed = sorted((at, counts) for kind,at,counts in native if kind == view and int(starts[name]) < at < int(end))
        first, last = (observed[0][1], observed[-1][1]) if observed else ((0,)*5, (0,)*5)
        row = dict(zip(keys, (high-low for low,high in zip(first,last))))
        row['events'] = int(events)
        row['passed'] = (row['frames'] >= 600 and row['events'] >= required[name]
                         and (name == 'auxiliary' or row['nonempty'] >= 600)
                         and (name != 'sable' or row['spaces'] >= 600))
        if name == 'auxiliary':
            main = sorted((at, counts[1]) for kind,at,counts in native
                          if kind == 'main' and int(starts[name]) < at < int(end))
            row['mainNonempty'] = main[-1][1]-main[0][1] if main else 0
            row['passed'] = row['passed'] and row['mainNonempty'] >= 600
        rows[name] = row
    return dict(scenes=rows, passed=rows.keys()==required.keys() and all(r['passed'] for r in rows.values())
                and 'Rigid scene store mismatch' not in log)


def verify_optical_motion(case):
    report = json.loads((case / 'world-materials.json').read_text(encoding='utf8'))
    labels = ('static-outside-wide', 'static-outside-zoom', 'static-inside-wide', 'static-inside-zoom') if report.get('staticZoom') else (
        'mirror-object', 'mirror-camera', 'glass-object', 'glass-camera')
    expected = {('radiance-world-captures', label) for label in labels}
    if 'render_pipeline.module.nrd' in (case / 'pipeline-input.yaml').read_text(encoding='utf8'):
        expected.update(('radiance-nrd-captures', label) for label in labels)
    with zipfile.ZipFile(case / 'client-evidence.zip') as archive:
        names = set(archive.namelist())
        captures = {}
        for name in names:
            if not name.endswith('/request.accepted'):
                continue
            root = name.split('/', 1)[0]
            if root not in ('radiance-world-captures', 'radiance-nrd-captures'):
                continue
            label = archive.read(name).decode().strip()
            if (root, label) not in expected or (root, label) in captures:
                raise AssertionError(f'Unexpected optical capture {root}/{label}')
            prefix = name.rsplit('/', 1)[0]
            statuses = {f'{prefix}/frame-{i}/status.txt' for i in range(1, 9)}
            if not statuses <= names or any(archive.read(path).strip() != b'COMPLETE' for path in statuses):
                raise AssertionError(f'Incomplete optical capture {root}/{label}')
            captures[root, label] = len(statuses)
        if set(captures) != expected:
            raise AssertionError(f'Missing or mixed optical captures: {sorted(captures)}')
        if not {f'screenshots/{label}.png' for label in labels} <= names:
            raise AssertionError('Missing optical fixture screenshot')
    return {root: {label: captures[root, label] for label in labels} for root in sorted({root for root, _ in captures})}


def settings_visits(log, visits, tone):
    """Associate each screen return with the actual native update or rebuild."""
    expected = ['monochrome', 'restore'] if tone else [
        'view', 'inspect', 'revert', 'features', 'apply', 'reload', 'reopen']
    windows = re.findall(r'SETTINGS_VISIT begin (\w+)\s(.*?)SETTINGS_VISIT end ', log, re.DOTALL)
    if [action for action, _ in windows] != expected or [v['action'] for v in visits] != expected:
        raise ValueError('Missing or reordered render settings visits')
    cases = {}
    for (_, trace), visit in zip(windows, visits):
        name = visit['action']
        rebuild = name in ('apply', 'reload')
        count = len(re.findall(r'radiance-recreate[^\n]*rebuild images=[^\n]*worldChanged=1', trace))
        updates = trace.count('Applied runtime attributes to ')
        ok = (count == int(rebuild) and updates == int(tone)
              and visit['immediateReturn'] == (not rebuild)
              and visit['packWrite'] == (name == 'apply')
              and (visit['yamlWrite'] if tone else not visit['yamlWrite'] or name == 'apply'))
        cases[name] = dict(**visit, rebuilds=count, updates=updates, passed=ok)
    return dict(visits=cases, passed=all(item['passed'] for item in cases.values()))


def publication_pixels(case, mode):
    """Check what the fixed world fixture displayed, independent of Java callback counts."""
    from PIL import Image
    import numpy as np

    def frame(name):
        with Image.open(case / 'screenshots' / (name + '.png')) as shot:
            if shot.size != (1920, 1080):
                raise ValueError('Publication fixtures require the audited 1920x1080 viewport')
            return np.asarray(shot.convert('RGB'), dtype=np.int16)

    def warmth(pixels):
        return float((pixels[:, :, 0] - pixels[:, :, 2]).mean())

    if mode in ('wave2-case-b', 'wave2-case-b-restart'):
        labels = ('restarted',) if mode.endswith('restart') else (
            'valid-ext', 'after-failed-rebuild', 'default-reloaded', 'before-restart')
        samples = {}
        for tag in labels:
            rgb = frame('case-b-' + tag)
            left = warmth(rgb[270:810, 180:630])
            right = warmth(rgb[270:810, 1290:1740])
            marked = left > 45 and right < -45
            samples[tag] = dict(leftRedMinusBlue=left, rightRedMinusBlue=right,
                                passed=marked == (tag != 'default-reloaded'))
        return dict(passed=all(row['passed'] for row in samples.values()), samples=samples)

    if mode == 'particle-sheets':
        # Unobstructed rows of the flame grid above the equipment stands.
        r, g, b = np.moveaxis(frame('flame-256')[434:579, 811:1104], 2, 0)
        orange = (r > g + 12) & (r > b + 24) & (g > b + 6)
        rows = int((orange.sum(axis=1) > 12).sum())
        cols = int((orange.sum(axis=0) > 5).sum())
        return dict(flamePixels=int(orange.sum()), rows=rows, columns=cols,
                    passed=rows >= 95 and cols >= 205 and 5100 <= int(orange.sum()) <= 9500)

    if mode == 'pipeline-tone':
        # The probe changes the actual saturation slider, not the screenshot data.
        def chroma(name):
            rgb = frame('tone-' + name)[135:-135, 240:-240]
            return float(np.ptp(rgb, axis=2).mean())

        a, b, c = (chroma(k) for k in ('before', 'zero', 'after'))
        return dict(chromaBefore=a, chromaAtZero=b, chromaAfter=c,
                    passed=min(a, c) > 3 and b < 1 and c > a * .7)

    if mode == 'actor-layers':
        def signals(image):
            # Each mask samples one fixed subject, including after changing its equipment.
            def region(x, y, w, h):
                return np.moveaxis(image[y:y+h, x:x+w], 2, 0)

            def red(r, g, b):
                return int(((r > 43) & (r > g * 3) & (r > b * 2)).sum())

            def diamond(r, g, b):
                return int(((b > 40) & (g >= b * .9) & (r < g * .8)).sum())

            r, g, b = region(1525, 353, 72, 47)
            glow = int(((b > 40) & (r > 20) & (b > g * 1.2) & (r > g * 1.2)).sum())
            r, g, b = region(330, 476, 139, 207)
            shell = int(((b > 69) & (g > 70) & (b > r * 1.09)).sum())
            return dict(spider=red(*region(801, 587, 74, 40)), enderman=glow, charged=shell,
                        armor=diamond(*region(528, 484, 165, 104)), sword=diamond(*region(480, 530, 80, 60)),
                        wool=red(*region(1020, 537, 120, 105)))

        frames = {k: signals(frame('actors-' + k)) for k in ('armored', 'changed', 'night')}
        before = frames['armored']
        mixed = frame('actors-composite')
        coating = signals(mixed)

        def glow(image):
            r,g,b = np.moveaxis(image[590:651, 590:655], 2, 0)
            return int(((r > 74) & (r > 1.55 * g) & (r > 1.7 * b)).sum())

        legs = [glow(frame('actors-armored')), glow(mixed), glow(frame('actors-changed'))]
        ok = (before['armor'] > 4000 and before['wool'] > 4500
              and all(f['armor'] < before['armor'] * .4 and f['wool'] < 250
                      for f in (frames['changed'], frames['night']))
              and all(f['spider'] > 300 and f['enderman'] > 110
                      and f['charged'] > 5000 and f['sword'] > 500 for f in frames.values()))
        result = json.loads((case / 'world-materials.json').read_text(encoding='utf8'))
        day, night = (result[k] for k in ('lightmapNoon', 'lightmapNight'))
        # Keep the two checks off the crosshair and paddles. Both patches are inside
        # the oak hull and see the submerged lanterns again when the boat is gone.
        def interior(name):
            pixels = frame('actors-' + name)
            return [warmth(pixels[509:583, x:x+100]) for x in (830, 985)]

        boat, pool = interior('boat'), interior('pool')
        ok = (ok and result['boatInWaterAndRemoved'] and min(boat) > 6 and max(pool) < -3
              and (result['noon'], result['midnight']) == (6000, 18000)
            and len(day) == len(night) == 256 and day != night
            and (day[240] & 255) > (night[240] & 255)
              and result['declaredStateComparisons'] >= 360 and result['loadedLayerCalls'] >= 40
            and coating['armor'] > 4000 and coating['sword'] > 500
            and legs[1] > max(legs[0],legs[2]) + 300)
        return dict(frames=frames, boatWarmth=boat, poolWarmth=pool, mixed=coating,
                    legPixels=legs, passed=ok)

    if mode == 'geometry-budget':
        report = json.loads((case / 'world-materials.json').read_text(encoding='utf8'))
        wall = [frame(f'panels-{i}') for i in (84, 204, 236)]
        patch = [warmth(im[486:546, 974:1030]) for im in wall]
        adjacent = [warmth(im[490:530, 884:932]) for im in wall]
        ok = (report['requests'] == [2400, 4800, 1280, 1920]
              and report['definitions'] == [40, 0, 1, 40] and report['fallback'] == [0] * 4
              and patch[0] < -10 and min(patch[1:]) > 40 and max(adjacent) < -10)
        return dict(patch=patch, adjacent=adjacent, passed=ok)

    if mode == 'block-publication':
        # The gold tile moves one block up for four frames. The idle background is blue.
        lower, raised = frame('publication-96'), frame('publication-127')
        top = [warmth(f[382:459, 1029:1107]) for f in (lower, raised)]
        bottom = [warmth(f[520:572, 1030:1106]) for f in (lower, raised)]
        return dict(top=top, bottom=bottom, passed=top[0] < 0 and top[1] > 30
                    and bottom[0] > 30 and bottom[0] - bottom[1] > 25)

    live, hidden, canceled = (frame('listener-' + str(index)) for index in (72, 108, 150))
    # The listener can emit geometry, hide the labels, then cancel the framed stone.
    marker = [warmth(f[430:476, 724:790]) for f in (live, hidden, canceled)]
    labels = [[int((f[y:y+h, x:x+w, 0] > 77).sum()) for f in (live, hidden, canceled)]
              for x, y, w, h in ((925, 442, 72, 24), (1114, 416, 82, 28))]
    item = [warmth(f[504:525, 950:970]) for f in (live, hidden, canceled)]
    return dict(marker=marker, labels=labels, item=item, passed=marker[0] > 25
                and max(marker[1:]) < 8 and all(a > 100 and max(b, c) < 40 for a, b, c in labels)
                and max(abs(item[0]), abs(item[1])) < 12 and item[2] > 25)

def preview_pixels(directory):
    from PIL import Image
    import numpy as np
    stats = {}
    passed = True
    for target in ('fbo', 'finalFbo', 'screen'):
        stats[target] = {}
        for frame in ('initial', 'rotated', 'note', 'scale3', 'reloaded'):
            path = (directory/'screenshots'/('diagram-' + frame + '.png') if target == 'screen'
                    else directory/'diagram-parity'/(frame + '-' + target + '.png'))
            with Image.open(path) as image:
                rgb = np.asarray(image.convert('RGB'))
                sizes = list(image.size)
            variation = int(np.count_nonzero(np.any(rgb != rgb[0, 0], axis=2)))
            stats[target][frame] = dict(size=sizes, varied=variation, sha256=digest(path))
            passed &= variation >= 100
        samples = stats[target]
        passed &= (samples['initial']['sha256'] != samples['rotated']['sha256']
                   and samples['scale3']['size'] == samples['reloaded']['size'])
    return dict(passed=passed, targets=stats)


def _slab_pixels(strip, tinted):
    # A lime-filtered orange wall can also have G > R + 3. Require green
    # chromatic contrast (G - R) / (G + R) > 0.10 behind the tinted glass.
    return sum(green > red + 3 and (not tinted or 9 * green > 11 * red)
               for red, green, _ in strip.get_flattened_data())


def parallax_transmission_result(case):
    """Switch the only emitter behind an unchanged normal-mapped glass wall."""
    from PIL import Image, ImageStat

    results = {}
    for active in ('right', 'left'):
        with Image.open(case / 'screenshots' / ('relief-lamp-' + active + '.png')) as frame:
            pixels = frame.convert('RGB')
        w, h = pixels.size
        values = {}
        for side, direction in (('left', -1), ('right', 1)):
            x, y = w / 2 + direction * .13 * h, h / 2
            roi = pixels.crop((x - .03 * h, y - .05 * h, x + .03 * h, y + .05 * h))
            values[side] = ImageStat.Stat(roi).median
        lit = values[active][1]
        dark = values['right' if active == 'left' else 'left'][1]
        results[active] = dict(rgb=values, passed=lit >= 100 and lit - dark >= 50)
    return dict(cases=results, passed=all(v['passed'] for v in results.values()))


def contact_faces_result(case, *, across):
    from PIL import Image

    source = json.loads((case / 'world-materials.json').read_text(encoding='utf8'))
    if type(across) is not bool:
        raise ValueError('Specify the requested contact layout')
    air, glass, lime = ('Block{minecraft:' + name + '}' for name in ('air', 'glass', 'lime_stained_glass'))
    cases = {}
    pairs = {'slab-exposed': (air, air), 'slab-plain-touch': (glass, air), 'slab-tinted-gap': (air, lime),
             'slab-tinted-touch': (lime, air), 'slab-tinted-left': (lime, air), 'slab-tinted-right': (lime, air)}
    for name, pair in pairs.items():
        observed = source.get(name + '-source', {})
        sides = {}
        with Image.open(case / 'screenshots' / (name + '.png')) as screenshot:
            if screenshot.size != (1920, 1080):
                raise ValueError(f'Unexpected contact fixture extent: {screenshot.size}')
            pixels = screenshot.convert('RGB')
            # The warped slab is green and the rear wall is orange. Sample
            # inside its silhouette to exclude reconstruction at its edges.
            for side, (left, right) in (('left', (550, 950)), ('right', (1030, 1280))):
                # Moving the eye by 0.1 block shifts the projected top from
                # y=662 to y=660..664. Keep a 30-row interior sample on both
                # moving views and preserve the original four control strips.
                top = 668 if name in ('slab-tinted-left', 'slab-tinted-right') else 662
                strip = pixels.crop((left, top, right, top + 30))
                tinted = name.startswith('slab-tinted-')
                visible = _slab_pixels(strip, tinted)
                samples = strip.width * strip.height
                # The orange reference above the slab is behind the same tint.
                # Clear cutout glass has a painted border in this area.
                side_result = dict(visible=visible, samples=samples, passed=visible >= 0.95 * samples)
                if tinted:
                    wall = pixels.crop((max(left, 660), 610, right, 640))
                    wall_hits = _slab_pixels(wall, True)
                    side_result.update(wallHits=wall_hits, wallSamples=wall.width * wall.height)
                    side_result['passed'] &= wall_hits <= .05 * wall.width * wall.height
                sides[side] = side_result
        placed = (observed.get('contact'), observed.get('gapControl')) == pair and observed.get('acrossSection') is across
        cases[name] = dict(sides=sides, source=observed, placed=placed, passed=placed
                           and observed.get('northFaceVisible') is True and observed.get('northFaceQuads') == 1
                           and all(side['passed'] for side in sides.values()))
    return dict(passed=all(row['passed'] for row in cases.values()), acrossSection=across, cases=cases)


def retain_completed_run(case, exit_code, *, optical_water, optical_audit, play_optics=False):
    # Read evidence back before recycling its environment. Fault evidence is never discarded.
    evidence_hashes = {}
    def retain(archive, path):
        name = path.relative_to(CLIENT).as_posix()
        evidence_hashes[name] = digest(path)
        archive.write(path, name)
    with zipfile.ZipFile(case / 'client-evidence.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
        for relative in ('options.txt','radiance/options.properties','radiance/pipeline.yaml','radiance/shaders/world/ray_tracing/default.zip.txt','radiance/shaders/world/ray_tracing/vanilla-pt.zip.txt','radiance/shaders/world/ray_tracing/advanced.zip.txt'):
            path=CLIENT/relative
            if path.is_file():retain(archive,path)
        sidecar = CLIENT / 'shaderpacks/wave2-valid-v1.zip.txt'
        if sidecar.is_file():
            retain(archive, sidecar)
        for pattern in ('hs_err_pid*','*.nv-gpudmp','radiance-*.log','radiance-*.jsonl'):
            for path in CLIENT.glob(pattern):
                if path.is_file(): retain(archive, path)
        for directory in ('logs', 'crash-reports', 'gpu-diagnostics', 'radiance-gpu-shaders', 'radiance-audit', 'screenshots', 'diagram-parity', 'computed-surface-audit', 'radiance-display-captures', 'radiance-world-captures', 'radiance-nrd-captures'):
            for path in (CLIENT / directory).rglob('*'):
                if path.is_file():
                    retain(archive, path)
    with zipfile.ZipFile(case / 'client-evidence.zip') as archive:
        for name, expected in evidence_hashes.items():
            if hashlib.sha256(archive.read(name)).hexdigest() != expected:
                raise RuntimeError('Evidence readback failed; client retained: ' + name)
    write(case / 'evidence-index.json', evidence_hashes)
    from takeover_experiment import archive
    if (CLIENT/'radiance/cache').is_dir():
        archive([p for p in (CLIENT/'radiance/cache').rglob('*') if p.is_file()],CLIENT,case/'owned-cache.zip')
    # Keep this bounded case's captures directly viewable after retiring its copied client.
    for path in (CLIENT / 'screenshots').glob('*.png'):
        destination=case/'screenshots'/path.name
        destination.parent.mkdir(exist_ok=True)
        shutil.copyfile(path,destination)
        if digest(destination)!=digest(path):raise RuntimeError('Screenshot copy verification failed')
    report = case / 'world-materials.json'
    log = (case/'console.log').read_text(encoding='utf8', errors='replace')
    lost = device_lost(log) or (case/'DEVICE_LOST.json').exists()
    if lost:
        if not (case / 'DEVICE_LOST.json').exists():
            write(case/'DEVICE_LOST.json', dict(case=str(case), automaticRetry=False))
    requested='shader-packs/startup-isolation.zip' if (case/'shader-isolation.json').exists() else 'shaders/world/ray_tracing/'+json.loads((case/'algorithm.json').read_text())['builtIn']+'.zip'
    actual = recorded_shader_pack((CLIENT/'radiance/pipeline.yaml').read_text(encoding='utf8'), log)
    contract = case / 'external-selection.json'
    external_verified = True
    if contract.is_file():
        selection = json.loads(contract.read_text())
        if not selection['restart']:
            requested = str((CLIENT / 'shaderpacks/wave2-valid-v1.zip').resolve())
        external_verified = (
            'external algorithm pack initialized:' in log
            and all(digest(CLIENT / 'shaderpacks' / name) == sha for name, sha in selection['hashes'].items()))
    algorithm_matches=actual==requested and external_verified
    write(case/'algorithm-result.json',dict(requested=requested,actual=actual,matches=algorithm_matches))
    passed = report.is_file() and json.loads(report.read_text())['passed'] and not lost and algorithm_matches
    mode = json.loads(report.read_text()).get('mode') if report.is_file() else None
    if passed and mode in ('reconstruction-nrd', 'reconstruction-rr'):
        from renderer_settings import reconstruction_result
        result = reconstruction_result(log, ray_reconstruction=mode == 'reconstruction-rr')
        write(case/'reconstruction-result.json', result)
        passed = result['passed']
    if passed and mode == 'wave2-case-b':
        verdict = json.loads(report.read_text())
        passed = (all(verdict.get(k) for k in ('caseB_badContractRejected', 'caseB_badShaderRejected',
                                               'caseB_resumedAfterFailedExternalRebuild', 'caseB_validExtSwitched'))
                  and ('Keeping the running pipeline.' in log or 'Preserved active world pipeline' in log))
    if passed and mode in ('pipeline-settings', 'pipeline-tone'):
        result = settings_visits(log, json.loads(report.read_text())['settingsVisits'], mode == 'pipeline-tone')
        write(case / 'settings-visits.json', result)
        passed = result['passed']
    if passed and mode in ('block-publication', 'entity-publication', 'geometry-budget', 'actor-layers',
                           'particle-sheets', 'pipeline-tone', 'wave2-case-b', 'wave2-case-b-restart'):
        result = publication_pixels(case, mode)
        write(case / 'publication-pixels.json', result)
        passed = result['passed']
    if passed and mode == 'diagram-preview':
        result = preview_pixels(CLIENT)
        write(case/'diagram-pixels.json', result)
        passed = result['passed']
    if passed and mode == 'far-coordinates':
        result = far_coordinate_result(case)
        write(case/'far-coordinate-result.json', result)
        passed = result['passed']
    if passed and mode == 'parallax':
        result = parallax_transmission_result(case)
        write(case/'parallax-transmission-result.json', result)
        passed = result['passed']
    if passed and mode == 'contact-faces':
        launch = json.loads((case / 'launch.json').read_text(encoding='utf8'))
        result = contact_faces_result(case, across='-Dradiance.audit.contactAcrossSection=true' in launch['args'])
        write(case/'contact-faces-result.json', result)
        passed = result['passed']
    if mode in ('scene-store', 'scene-store-auxiliary'):
        counts = scene_store_counts(log, auxiliary_only=mode == 'scene-store-auxiliary')
        write(case/'scene-store-result.json', counts)
        passed = passed and counts['passed']
    if passed and 'displayScenes' in json.loads(report.read_text()):
        verify_display_output(case)
    if passed and mode == 'optical-motion':
        write(case / 'optical-motion-result.json', verify_optical_motion(case))
    if passed and optical_water:
        from optical_quality import verify_water
        result = verify_water(case)
        write(case / 'optical-water.json', result)
        passed = result['passed']
    if passed and mode in ('optical-quality', 'optical-coverage', 'optical-city', 'optical-balance', 'optical-cost'):
        from optical_quality import verify
        result = verify(case, audit=optical_audit is not None, play_optics=play_optics)
        if optical_audit is not None:
            modes = set(re.findall(r'SER requested=(\w+) enabled=(\d+)', log))
            result['diagnosticOnly'] = True
            result['serModes'] = sorted(modes)
            result['passed'] = (result['passed'] and len(modes) == 1
                                and all(m == optical_audit and (m == 'auto' or m == actual_mode)
                                        for m, actual_mode in modes))
        write(case / (mode + '.json'), result)
        passed = result['passed']
    if (case/'gameplay-settings-input.json').exists() and not (case/'effective-levitite-stress.json').is_file():
        passed = False
    if passed and not exit_code and (mode == 'wave2-case-b' or mode.startswith('settings-persistence-write-')):
        # Only carry over settings actually saved by the first process, never its caches or screenshots.
        paths = [CLIENT / name for name in (
            'options.txt', 'radiance/options.properties', 'radiance/pipeline.yaml',
            'radiance/shaders/world/ray_tracing/default.zip.txt')]
        if mode == 'wave2-case-b':
            paths.append(CLIENT / 'shaderpacks/wave2-valid-v1.zip.txt')
        archive(paths, CLIENT, case / 'restart-settings.zip')
    write(case / 'summary.json', dict(exitCode=exit_code, passed=passed,
                                    automaticRetry=False, visualAcceptance='pending'))
    if lost:
        raise RuntimeError('Device loss preserved; retain the client and stop the entire case group')
    recycle(CLIENT, VALIDATION)
    print(case, flush=True)
    if not passed or exit_code:
        raise RuntimeError('Check failed; evidence preserved, no automatic retry')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('mode', choices=('startup', 'end','surfaces','normals','parallax','pbr-distance','media','contact-faces','lights','light-toggle','handoff','levitite','levitite-ponder','levitite-stress','endsea','endsea-end','endsea-far','height','environment','display','scene-store','scene-store-auxiliary','frame-execution','diagram-preview','block-publication','entity-publication','source-admission','source-pack','geometry-budget','particle-sheets', 'moving-models','debug-lines','actor-layers','pipeline-settings','pipeline-tone','settings-persistence-write-stochastic-true-false','settings-persistence-read-stochastic-true-false','wave2-case-b','wave2-case-b-restart','optical-motion','optical-quality','optical-coverage','optical-city','optical-balance','optical-cost','optical-water','reconstruction-nrd','reconstruction-rr','far-coordinates'))
    parser.add_argument('label')
    parser.add_argument('core', type=Path)
    parser.add_argument('--extra', type=Path)
    parser.add_argument('--workspace-limit-suspended', action='store_true', help='Requires explicit per-task user authorization; the external cap remains active')
    parser.add_argument('--external-limit-gib', type=int, choices=range(1, EXTERNAL_LIMIT_GIB + 1), default=EXTERNAL_LIMIT_GIB)
    parser.add_argument('--algorithm', choices=('default',), default='default')
    parser.add_argument('--reuse-cache', type=Path)
    parser.add_argument('--shared-native-runtime', action='store_true',
                        help='Use byte-verified files from the owned Native build in the isolated instance')
    parser.add_argument('--settings-input')
    parser.add_argument('--settings-archive',type=Path,help='Frozen settings archive in project validation data')
    parser.add_argument('--city-world', type=Path, help='Phase 1 frozen Newport City archive for optical-city and optical-balance')
    parser.add_argument('--optical-audit', choices=('auto', '0', '1'),
                        help='Check optical-balance secondary ray identity. Diagnostic only, not a timing run.')
    parser.add_argument('--shader-pack', type=Path)
    parser.add_argument('--shader-preflight', type=Path)
    parser.add_argument('--contact-across-section', action='store_true',
                        help='Place the stained glass and slab in adjacent sections')
    parser.add_argument('--play-optics', action='store_true',
                        help='Use stochastic coverage and dielectric sampling with relief in optical-quality')
    parser.add_argument('--workspace-limit-gib', type=int, choices=range(1,WORKSPACE_HARD_LIMIT_GIB+1), default=WORKSPACE_HARD_LIMIT_GIB,
                        help='Combined workspace limit including the estimated runtime reserve')
    arguments = parser.parse_args()
    run(arguments.mode, arguments.label, arguments.core, arguments.extra, arguments.reuse_cache, arguments.shader_pack, arguments.shader_preflight, None if arguments.workspace_limit_suspended else arguments.workspace_limit_gib, arguments.algorithm, arguments.external_limit_gib, arguments.settings_input, arguments.settings_archive,
        shared_native_runtime=arguments.shared_native_runtime, city_world=arguments.city_world,
        optical_audit=arguments.optical_audit, contact_across_section=arguments.contact_across_section,
        play_optics=arguments.play_optics)
