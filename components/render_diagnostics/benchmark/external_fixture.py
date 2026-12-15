"""A deterministic world v1 contract fixture. The two colours identify the live pipeline."""
import json
import zipfile

# Pin the external ABI here, independently of the built-in executor.
OUTPUTS = [
    ('radiance', 'rgba16f'), ('diffuse_albedo_metallic', 'rgba8'), ('specular_albedo', 'rgba8'),
    ('normal_roughness', 'rgba16f'), ('motion_vector', 'rg16f'), ('linear_depth', 'r16f'),
    ('specular_hit_depth', 'r16f'), ('first_hit_depth', 'r16f'),
    ('first_hit_diffuse_direct_light', 'rgba16f'), ('first_hit_diffuse_indirect_light', 'rgba16f'),
    ('first_hit_specular', 'rgba16f'), ('first_hit_clear', 'rgba16f'), ('first_hit_base_emission', 'rgba16f'),
    ('priority_composite', 'rgba16f'), ('first_hit_refraction', 'rgba16f'), ('reflection_guide', 'rgba16f'),
    ('reflection_motion_depth', 'rgba16f'), ('transmission_guide', 'rgba16f'), ('transmission_motion_depth', 'rgba16f'),
    ('reflection_material_factor', 'rgba8'), ('transmission_material_factor', 'rgba8'),
]
HEADER = '#version 460\n#extension GL_EXT_ray_tracing : require\n'


def shaders():
    bindings = ''.join(f'layout(set=3, binding={i}, {fmt}) writeonly uniform image2D img{i};\n'
                       for i, (_, fmt) in enumerate(OUTPUTS))
    values = {'radiance': 'signal', 'first_hit_clear': 'signal', 'priority_composite': 'vec4(0,0,0,1)',
              'normal_roughness': 'vec4(0,0,1,1)', 'linear_depth': 'vec4(5)', 'first_hit_depth': 'vec4(5)'}
    stores = ''.join(f'imageStore(img{i}, pixel, {values.get(name, "vec4(0)")});\n'
                     for i, (name, _) in enumerate(OUTPUTS))
    raygen = HEADER + bindings + """
layout(set=1, binding=0) uniform accelerationStructureEXT scene;
layout(location=0) rayPayloadEXT float light;
void main() {
    ivec2 pixel = ivec2(gl_LaunchIDEXT.xy);
    vec2 uv = (vec2(pixel) + 0.5) / vec2(gl_LaunchSizeEXT.xy);
    light = 0.0;
    traceRayEXT(scene, gl_RayFlagsOpaqueEXT, 255, 1, 0, 0, vec3(0), 0.02, vec3(2*uv-1, -1), 32.0, 0);
    vec3 tint = uv.x < 0.5 ? vec3(0.8,0.12,0.01) : vec3(0.01,0.24,0.95);
    vec4 signal = vec4(tint * light * float(DIAGNOSTIC_GAIN), 1.0);
""" + stores + '}\n'
    payload = HEADER + 'layout(location=0) rayPayloadInEXT float light;\n'
    return {'world.rgen': raygen, 'world.rchit': payload + 'void main() { light = 1.0; }\n',
            'world.rmiss': payload + 'void main() { light = 0.75; }\n'}


def pack_config(name, version):
    return {
        'radiance': {
            'shader_pack': True, 'display_name': name, 'contract_version': version, 'stage': 'world_path_tracing',
            'capabilities': {'compact_geometry': True, 'requires_emission': False, 'distant_lod_materials': True,
                             'near_field_mask_generation': True, 'optical_guides': False, 'sharc': False},
            'contract': {'coordinate_space': 'world_camera_relative', 'color_space': 'linear_hdr_rec709',
                         'motion_vector_space': 'uv_previous_minus_current', 'extent_policy': 'reference_render_extent',
                         'sync_policy': 'explicit_stage_barriers', 'fallback_policy': 'preserve_active_or_default'}},
        'requires_emission': False, 'supports_compact_geometry': True,
        'attributes': [{'name': 'render_pipeline.module.ray_tracing.attribute.diagnostic_gain',
                        'type': 'int_range:1-4', 'default_value': '1', 'define': 'DIAGNOSTIC_GAIN'}],
        'passes': [{'type': 'ray_tracing', 'name': 'world', 'rgen': 'world.rgen',
                    'default_hit_group': 'default', 'query_sharc': False, 'use_invocation_reorder': False,
                    'inputs': {'images': []}, 'outputs': {'images': ['out:' + n for n, _ in OUTPUTS]},
                    'hit_groups': {'default': {'type': 'triangle', 'shaders': {'rchit': 'world.rchit'}}},
                    'miss': [{'name': 'world', 'shader': 'world.rmiss'}]}],
        'execution': {'global_variables': [], 'commands': [{'pass': 'world'}]},
    }


def install(client):
    if not (client / '.radiance-takeover-stages').is_file():
        raise ValueError('Algorithm fixtures require an isolated validation client')
    directory = client / 'shaderpacks'
    directory.mkdir(exist_ok=True)
    for name in ('valid-v1', 'bad-contract', 'bad-shader'):
        config = pack_config(name, 99 if name == 'bad-contract' else 1)
        parts = shaders()
        if name == 'bad-shader':
            parts['world.rgen'] += '#error EXTERNAL_PROBE_BAD_SHADER\n'
        parts['configs.json'] = json.dumps(config)
        with zipfile.ZipFile(directory / f'wave2-{name}.zip', 'x') as output:
            for key, source in parts.items():
                output.writestr(zipfile.ZipInfo(key), source.encode('utf-8'))
