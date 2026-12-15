"""No-height surfaces must inherit shared material/light/medium behavior."""
from pathlib import Path
import unittest
from unittest.mock import Mock

from compile_world_materials import requests, shader_attribute_values

ROOT = Path(__file__).resolve().parents[3]
PACKS = ROOT / 'components/native_renderer/src/shader/world/ray_tracing/internal'


class MaterialShaderVariantsTest(unittest.TestCase):
    def test_shader_sidecar_overrides_preset_and_pack_defaults(self):
        properties=Mock()
        properties.read_text.return_value='# own settings\nmoon=0.64,0.8,1.6\nexpression=x=y\n'
        values={'moon':'0.000016,0.00002,0.00004','preset':'retained'}
        values.update(shader_attribute_values(properties))
        self.assertEqual('0.64,0.8,1.6',values['moon'])
        self.assertEqual('x=y',values['expression'])
        self.assertEqual('retained',values['preset'])

    def test_no_height_groups_use_shared_shading_and_explicit_capability(self):
        native = (ROOT/'components/native_renderer/src/core/world_pipeline/primary_hit_stage.cpp').read_text()
        self.assertRegex(native, r'"entity_solid_z_offset_forward",\s*defRchit,\s*defRahit,\s*std::nullopt,\s*priorityMap\(\{\{"RADIANCE_NO_HEIGHT_SURFACE", "1"\}\}\)')
        primary = (PACKS / 'default/world/default.rchit').read_text()
        self.assertRegex(primary, r'#ifdef RADIANCE_NO_HEIGHT_SURFACE\s+bool parallaxEnabled = false;')
        self.assertIn('sampleSurfaceState(', primary)

    def test_builtin_preflight_has_real_registered_requests_without_json_graph(self):
        selected = list(requests(PACKS/'default'))
        self.assertEqual(20, len(selected))
        self.assertTrue(any(shader == 'world/world_secondary.rgen' and defines.get('RADIANCE_SER_MODE') == '2' for shader, defines in selected))
        self.assertTrue(all((PACKS/'default'/shader).is_file() for shader, _ in selected))


if __name__ == '__main__':
    unittest.main()
