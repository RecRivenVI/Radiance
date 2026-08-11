import io
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

from renderer_settings import expectations, recorded_shader_pack, reconstruction_result, runtime_options


class EffectiveSettingsTest(unittest.TestCase):
    def test_fixed_executor_records_default_only_after_builtin_initialization(self):
        configuration = (
            '- attributes:\n'
            '  - name: render_pipeline.module.ray_tracing.attribute.shader_pack_path\n'
            '    type: string\n'
            "    value: ''\n"
            '  entryName: render_pipeline.module.ray_tracing.name\n'
        )
        initialized = 'Default world pipeline initialized (pack_expression_evals=0 total=0)'
        self.assertEqual('shaders/world/ray_tracing/default.zip', recorded_shader_pack(configuration, initialized))
        self.assertEqual('', recorded_shader_pack(configuration, ''))
        self.assertEqual('', recorded_shader_pack(configuration.replace('ray_tracing.name', 'unknown.name'), initialized))
        self.assertEqual('shaderpacks/custom.zip', recorded_shader_pack(
            configuration.replace("value: ''", "value: 'shaderpacks/custom.zip'"), initialized))

    def test_only_storage_migration_marker_is_excluded_from_runtime_comparison(self):
        values={'displayDefaultsRevision':'7','dlssFrameGeneration':'false','unknownRenderingOption':'keep-strict'}
        self.assertEqual({'dlssFrameGeneration':'false','unknownRenderingOption':'keep-strict'},runtime_options(values))
        self.assertEqual('7',values['displayDefaultsRevision'])

    def test_reconstruction_order_and_xess_sdk_result(self):
        fsr = ('RECONSTRUCTION_ACCEPTANCE switch=0 preset=RT_NRD_FSR\n'
               'FSR3 first dispatch accepted: render=1485x835 display=2560x1440')
        dlss = ('RECONSTRUCTION_ACCEPTANCE switch=1 preset=RT_NRD_DLSS\n'
                '[Streamline] SR viewport=1 input=1485x835 output=2560x1440')
        xess = 'RECONSTRUCTION_ACCEPTANCE switch=2 preset=RT_NRD_XESS'
        sdk = ('[XeSS] Runtime API version 2.0.2',
               '[XeSS] Extent negotiated: render=1280x720 display=2560x1440 range=960x540 to 2560x1440',
               '[XeSS] First dispatch accepted: view=0 render=1280x720 display=2560x1440')
        def accept(*lines):
            return reconstruction_result('\n'.join(lines), ray_reconstruction=False)['passed']
        self.assertTrue(accept(fsr, dlss, xess, *sdk))
        self.assertFalse(accept(fsr, xess, *sdk, dlss))
        self.assertFalse(accept(fsr.splitlines()[0], dlss, xess, *sdk))
        self.assertFalse(accept(fsr, dlss, 'DLSS evaluation failed', xess, *sdk))
        self.assertFalse(accept(fsr, dlss, xess, *sdk[:2]))
        self.assertFalse(accept(fsr, dlss, xess, *sdk, 'fallback to blit'))
        self.assertFalse(accept(fsr, dlss, xess, *sdk[:2], sdk[-1].replace('1280x720', '1485x835')))
        rr = ('RECONSTRUCTION_ACCEPTANCE switch=0 preset=RT_DLSSRR\n'
              '[Streamline] RR viewport=1 input=1485x835 output=2560x1440')
        self.assertTrue(reconstruction_result(rr, ray_reconstruction=True)['passed'])
        self.assertFalse(reconstruction_result(rr.replace('RR viewport', 'SR viewport'),
                                               ray_reconstruction=True)['passed'])
        self.assertFalse(accept(rr))

    def test_pack_settings_override_legacy_bounces_and_preset_can_override_pack(self):
        prefix='render_pipeline.module.ray_tracing.attribute.'
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp);(p/'radiance/shaders/world/ray_tracing').mkdir(parents=True)
            with zipfile.ZipFile(p/'pack.zip','w') as z:
                z.writestr('configs.json',json.dumps({'attributes':[{'name':prefix+k} for k in ('num_ray_bounces','coverage_mode')]}))
            with zipfile.ZipFile(p/'core.jar','w') as z:
                z.write(p/'pack.zip','shaders/world/ray_tracing/default.zip')
            (p/'options.txt').write_text('resourcePacks:["vanilla","mod_resources"]\n')
            (p/'radiance/options.properties').write_text('rayBounces=4\ndisplayDefaultsRevision=7\n')
            settings = p/'radiance/shaders/world/ray_tracing/default.zip.txt'
            settings.write_text(
                prefix+'num_ray_bounces=128\n'+prefix+'coverage_mode=blend\nobsolete=ignored\n')
            header='!!com.radiance.client.pipeline.Pipeline$PipelineConfigStorage\nmode: PRESET\npresetName: render_pipeline.preset.rt_dlss\npresetModules:\n- entryName: render_pipeline.module.ray_tracing.name\n  attributes:\n  - name: '+prefix+'shader_pack_path\n    value: \'\'\n'
            config=p/'radiance/pipeline.yaml';config.write_text(header)
            a=expectations(p/'core.jar',p)
            ray=a['modules']['render_pipeline.module.ray_tracing.name']
            self.assertEqual('128',ray[prefix+'num_ray_bounces'])
            self.assertEqual('4',a['options']['rayBounces'])
            self.assertNotIn('displayDefaultsRevision',a['options'])
            self.assertEqual({'displayDefaultsRevision':'7'},a['storageMetadata'])
            self.assertEqual('blend',ray[prefix+'coverage_mode'])
            self.assertNotIn('obsolete',ray)
            settings.rename(settings.with_name('vanilla-pt.zip.txt'))
            settings.with_name('advanced.zip.txt').write_text(prefix+'num_ray_bounces=32\n')
            self.assertEqual(ray,expectations(p/'core.jar',p)['modules']['render_pipeline.module.ray_tracing.name'])
            config.write_text(header+'  - name: '+prefix+'num_ray_bounces\n    value: \'6\'\n')
            self.assertEqual('6',expectations(p/'core.jar',p)['modules']['render_pipeline.module.ray_tracing.name'][prefix+'num_ray_bounces'])
            nrd = header.replace('preset.rt_dlss', 'preset.rt_nrd_dlss') + (
                '- entryName: render_pipeline.module.nrd.name\n'
                '  attributes:\n'
                '  - name: render_pipeline.module.nrd.attribute.checkerboard_mode\n'
                '    value: white\n'
                '- entryName: render_pipeline.module.dlss_sr.name\n'
            )
            config.write_text(nrd)
            nrd_modules = expectations(p/'core.jar',p)['modules']
            self.assertEqual('white',nrd_modules['render_pipeline.module.nrd.name']['render_pipeline.module.nrd.attribute.checkerboard_mode'])
            self.assertIn('render_pipeline.module.dlss_sr.name',nrd_modules)
            config.write_text(nrd.replace('module.dlss_sr.name','module.dlss.name'))
            with self.assertRaisesRegex(ValueError,'NRD and DLSS SR'):
                expectations(p/'core.jar',p)

            adaptive = 'shaders/world/ray_tracing/custom-media.zip'
            with zipfile.ZipFile(p/'pack.zip','w') as z:
                z.writestr('configs.json',json.dumps({
                    'attributes':[{'name':prefix+'num_ray_bounces','default_value':'12'}],
                }))
            with zipfile.ZipFile(p/'core.jar','a') as z:
                z.write(p/'pack.zip',adaptive)
            config.write_text(header.replace("value: ''",f"value: '{adaptive}'"))
            selected = expectations(p/'core.jar',p)['modules']['render_pipeline.module.ray_tracing.name']
            self.assertEqual('12',selected[prefix+'num_ray_bounces'])
            self.assertNotIn(prefix+'coverage_mode',selected)
            config.write_text(header.replace("value: ''","value: 'shader-packs/custom.zip'"))
            with self.assertRaisesRegex(ValueError,'custom shader packs'):
                expectations(p/'core.jar',p)


if __name__ == '__main__':
    unittest.main()
