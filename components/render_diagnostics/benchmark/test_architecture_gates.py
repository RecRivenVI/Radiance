"""Negative fixtures for all four Phase 0 gates and both directions of the ratchet."""
from collections import Counter
import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import uuid

from architecture_gate_support import ROOT, previous_manifest, ratchet_errors
import verify_config_and_doc_sync as config
import verify_core_purity as purity
import verify_no_dead_public_api as api

sys.path.insert(0, str(ROOT/'components/native_renderer/tools'))
import verify_vulkan_spec_hygiene as vulkan
import verify_persistent_buffer_ownership as ownership


class GateTest(unittest.TestCase):
    def setUp(self):
        # Task-owned tiny negative fixtures are retained until the workspace recycle pass.
        self.root = ROOT/'components/render_diagnostics/build/foundation-fixtures'/uuid.uuid4().hex
        self.root.mkdir(parents=True)

    def write(self, name, text):
        path = self.root/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf8')
        return path

    def test_ratchet_rejects_new_stale_growth_and_bad_phase(self):
        item = {'count': 1, 'phase': 1, 'reason': 'Known Phase 1 migration'}
        self.assertFalse(ratchet_errors(Counter(x=1), {'x': item}, {'x': item}))
        self.assertTrue(ratchet_errors(Counter(y=1), {'x': item}))
        self.assertTrue(ratchet_errors(Counter(x=2), {'x': dict(item, count=2)}, {'x': item}))
        self.assertTrue(ratchet_errors(Counter(x=1), {'x': dict(item, phase=0)}))
        self.assertTrue(ratchet_errors(Counter(x=1), {'x': dict(item, phase=2)}, {'x': item}))
        self.assertFalse(ratchet_errors(Counter(), {}, {'x': item}))

    def test_ci_compares_committed_manifest_with_parent(self):
        current, parent = {'new': 1}, {'old': 1}
        with patch('subprocess.run', side_effect=[SimpleNamespace(returncode=0, stdout=json.dumps(current)),
                                                 SimpleNamespace(returncode=0, stdout=json.dumps(parent))]):
            self.assertEqual(previous_manifest(self.root, 'ratchet.json', current), parent)
        with patch('subprocess.run', return_value=SimpleNamespace(returncode=0, stdout=json.dumps(parent))) as git:
            self.assertEqual(previous_manifest(self.root, 'ratchet.json', current), parent)
            self.assertEqual(git.call_count, 1)

    def test_public_api_needs_real_main_reference_and_jni_definition(self):
        source = self.write('versions/t/src/main/java/com/radiance/api/render/Fixture.java',
                            'public class Fixture { public int unused() { return 0; } }')
        owner = 'com/radiance/api/render/Fixture'
        cls = dict(owner=owner, access=1, bases=[], source=source,
                   methods=[(1, 'unused', '()I'), (0x109, 'nativeRead', '()I')],
                   fields=[], refs=set(), field_refs=set())
        consumer = dict(cls, owner='Consumer', methods=[], refs=set())
        with patch.object(api, 'production_classes', side_effect=[({owner: cls}, {}), ({'Consumer': consumer}, {})]):
            dead = api.scan(self.root, self.root/'Extra')
        self.assertIn(owner+'#unused()I', dead)
        self.assertTrue(any(k.startswith('missing-jni:') for k in dead))
        self.write('components/native_renderer/src/fixture.cpp',
                   'int Java_com_radiance_api_render_Fixture_nativeRead() { return 0; }')
        consumer['refs'] = {(owner, 'unused', '()I'), (owner, 'nativeRead', '()I')}
        with patch.object(api, 'production_classes', side_effect=[({owner: cls}, {}), ({'Consumer': consumer}, {})]):
            self.assertFalse(api.scan(self.root, self.root/'Extra'))

    def test_diagnostic_list_requires_exact_compiled_consumer_and_no_orphans(self):
        owner, method = 'com/radiance/api/render/Fixture', 'observe'
        key = owner+'#observe()I'
        consumer = 'versions/t/src/probe/java/com/radiance/audit/FixtureProbe.java'
        self.write(consumer, 'class FixtureProbe { int read() { return Fixture.observe(); } }')
        self.write('versions/t/build/classes/java/probe/com/radiance/audit/FixtureProbe.class', 'fixture')
        self.write('components/render_diagnostics/benchmark/diagnostic_only_api.json', json.dumps({
            key: {'read_only_reason': 'Reads existing counters', 'consumers': [consumer]}}))
        compiled = dict(owner='com/radiance/audit/FixtureProbe', refs={(owner, method, '()I')})
        absent_head = SimpleNamespace(returncode=1)
        with patch.object(api, 'production_classes', return_value=({}, {})), \
                patch.object(api, 'read_class', return_value=compiled), \
                patch('subprocess.run', return_value=absent_head):
            self.assertFalse(api.diagnostic_errors(self.root, {key: 1})[0])
            self.assertTrue(api.diagnostic_errors(self.root, {})[0])
            compiled['refs'] = {(owner, method, '(I)I')}
            self.assertTrue(api.diagnostic_errors(self.root, {key: 1})[0])

    def test_core_purity_covers_uppercase_shaders_and_extra_internals(self):
        self.write('components/native_renderer/src/shader/fixture.frag',
                   '// Veil ignored\nconst int VEIL_FEATURE = 1;')
        self.write('Extra/versions/t/src/main/java/com/radiance/extra/Fixture.java',
                   'import com.radiance.client.Hidden; import com.radiance.api.render.WorldView;')
        found = purity.scan(self.root, self.root/'Extra')
        self.assertEqual(len(found), 2)
        self.assertTrue(any('VEIL_FEATURE' in k for k in found))
        self.assertFalse(any('WorldView' in k for k in found))

    def test_contract_exports_follow_real_component_sources_and_are_scanned(self):
        source = self.write('components/render_api/src/main/java/com/radiance/render/contract/Colour.java',
                            'public class Colour { public int VeilEdge() { return 0; } }')
        self.write('Extra/versions/t/src/main/java/com/radiance/extra/Use.java',
                   'import com.radiance.render.contract.Colour; import com.radiance.render.contract.Hidden;\n'
                   'import com.radiance.render.contracts.Colour; import com.radiance.render.contract.RenderAbi;\n'
                   'int i = com.radiance.render.contract.Colour.RED;')
        found = purity.scan(self.root, self.root/'Extra')
        self.assertEqual(3, len(found))
        self.assertTrue(any(k.endswith('contract.Hidden') for k in found))
        self.assertTrue(any(k.endswith('contracts.Colour') for k in found))
        self.assertTrue(any(k.endswith(':VeilEdge') for k in found))

        owner = 'com/radiance/render/contract/Colour'
        cls = dict(owner=owner, access=1, bases=[], source=source, fields=[], field_refs=set(),
                   methods=[(1, 'VeilEdge', '()I')], refs=set())
        consumer = dict(cls, owner='Consumer', methods=[])
        with patch.object(api, 'production_classes', side_effect=[({owner: cls}, {}), ({'Consumer': consumer}, {})]):
            self.assertEqual({owner+'#VeilEdge()I': 1}, api.scan(self.root, self.root/'Extra'))

    def test_core_purity_uses_ecosystem_tokens_not_ordinary_word_substrings(self):
        ordinary = ('disable', 'disabled', 'reusable', 'usableCount', 'unusable',
                    'setResponder', 'CULL_DISABLE', 'DISABLED', 'reusableBuffer')
        ecosystem = ('SableRenderer', 'isSable', 'SABLE_FEATURE', 'sable',
                     'PonderScene', 'isPonder', 'm_ponderDiagnosticFrames',
                     'ponder', 'FLYWHEEL', 'applyFlywheelFragmentLighting',
                     'levitite', 'Aeronautics', 'VEIL_FEATURE', 'Catnip',
                     'simulated:lock', 'ComputedSurface', 'quadColourField')
        for token in ordinary:
            with self.subTest(ordinary=token):
                self.assertIsNone(purity.PROPRIETARY.search(token))
        for token in ecosystem:
            with self.subTest(ecosystem=token):
                self.assertIsNotNone(purity.PROPRIETARY.search(token))

    def test_extra_internal_package_boundary_includes_prefix_lookalikes(self):
        for package in ('com.radiance.api', 'com.radiance.api.render.WorldView',
                        'com.radiance.extra', 'com.radiance.extra.Fixture'):
            with self.subTest(public=package):
                self.assertIsNone(purity.INTERNAL.search(package))
        for package in ('com.radiance.client.Hidden', 'com.radiance.apix.Hidden',
                        'com.radiance.extraInternal.Hidden'):
            with self.subTest(internal=package):
                self.assertIsNotNone(purity.INTERNAL.search(package))

    def hygiene_fixture(self):
        native = 'components/native_renderer/'
        for name in ('src/core/render/modules/world/dlss/dlss_frame_generation.cpp',
                     'src/core/render/modules/world/dlss/dlss_frame_generation.hpp',
                     'src/core/render/medium_contact_publication.hpp',
                     'src/core/render/modules/world/ray_tracing/submodules/world_prepare.cpp',
                     'src/core/vulkan/buffer_arena.hpp', 'src/core/render/chunks.cpp',
                     'src/core/vulkan/buffer.cpp', 'src/core/vulkan/staged_copies.hpp'):
            self.write(native+name, (ROOT/native/name).read_text(encoding='utf8'))
        return native

    def test_vulkan_guard_rejects_layout_vendor_slot_and_fake_telemetry(self):
        native = self.hygiene_fixture()
        bad = self.write(native+'src/core/render/modules/fixture.cpp',
                         '#ifdef USE_AMD\nint layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;\n'
                         'uploadedBytes = directoryRows * 32;\n#endif')
        errors, _, _ = vulkan.scan(self.root, set())
        self.assertGreaterEqual(len(errors), 3)
        bad.write_text('', encoding='utf8')
        fg = self.root/native/'src/core/render/modules/world/dlss/dlss_frame_generation.cpp'
        fg.write_text(fg.read_text(encoding='utf8').replace('depth_.at(frame.frameIndex)', 'depth_.front()'), encoding='utf8')
        errors, _, _ = vulkan.scan(self.root, set())
        self.assertTrue(any('current recording slot' in e for e in errors))

    def test_swapchain_transition_and_acquire_wait_share_dependency(self):
        text = """void FrameworkContext::recordPresentCopy() {
            swapchainImage->noteAccess(vk::acquiredSwapchainAccess(swapchainImage->imageLayout()));
            vk::imageBarrierFrom(swapchainImage, before, next);
        }
        const VkPipelineStageFlags acquireStage = vk::swapchainTransferWaitStage;
        """
        path = self.write('components/native_renderer/src/core/render/render_framework.cpp', text)
        self.assertFalse(vulkan.acquired_swapchain_errors(self.root))
        path.write_text(text.replace('vk::acquiredSwapchainAccess', 'vk::layoutAccess'), encoding='utf8')
        self.assertTrue(vulkan.acquired_swapchain_errors(self.root))
        path.write_text(text.replace('vk::swapchainTransferWaitStage', 'VK_PIPELINE_STAGE_TRANSFER_BIT'), encoding='utf8')
        self.assertTrue(vulkan.acquired_swapchain_errors(self.root))

    def test_external_evaluator_publishes_image_access_before_fallback(self):
        text = """NVSDK_NGX_Result DlssRR::denoise() {
            sl.slEvaluateFeature(feature);
            image.noteAccess(vk::externalComputeAccess(image.imageLayout()));
            if (!mcvr::streamlineEvaluationCompleted(evaluateResult)) return failed;
        }"""
        path = self.write('components/native_renderer/src/core/render/modules/world/dlss/dlss_wrapper.cpp', text)
        self.assertFalse(vulkan.external_compute_errors(self.root))
        path.write_text(text.replace('image.noteAccess(vk::externalComputeAccess(image.imageLayout()));', ''), encoding='utf8')
        self.assertTrue(vulkan.external_compute_errors(self.root))

    def test_directory_telemetry_requires_submitted_copy_descriptors(self):
        native = self.hygiene_fixture()
        switches = set(json.loads((ROOT/native/'tools/runtime_switches.json').read_text(encoding='utf8')))
        errors, _, _ = vulkan.scan(self.root, switches)
        self.assertFalse(errors)
        path = self.root/native/'src/core/vulkan/staged_copies.hpp'
        original = path.read_text(encoding='utf8')
        path.write_text(original.replace('result.bytes += copy.size', 'result.bytes += directory.size_bytes()'), encoding='utf8')
        errors, _, _ = vulkan.scan(self.root, switches)
        self.assertTrue(any('real submitted VkBufferCopy' in error for error in errors))
        path.write_text(original.replace(
            'buffer.uploadToBuffer(command, copies)', 'directory.size_bytes()'), encoding='utf8')
        errors, _, _ = vulkan.scan(self.root, switches)
        self.assertTrue(any('real submitted VkBufferCopy' in error for error in errors))
        path.write_text(original.replace('buffer.releaseStaging();', '').replace(
            'const uint64_t submitted', 'buffer.releaseStaging(); const uint64_t submitted'), encoding='utf8')
        errors, _, _ = vulkan.scan(self.root, switches)
        self.assertTrue(any('real submitted VkBufferCopy' in error for error in errors))
        path.write_text(original, encoding='utf8')
        buffer = self.root/native/'src/core/vulkan/buffer.cpp'
        original_buffer = buffer.read_text(encoding='utf8')
        for before, after in (
                ('static_cast<uint32_t>(batch.regions.size())', '1'),
                ('return batch.bytes;', 'return size_;'),
                ('stagingLease_->record(commands);', ''),
                ('stagingLease_->offset(), stagingLease_->size(), size_', '0, 0, 0')):
            with self.subTest(mutation=before):
                self.assertIn(before, original_buffer)
                buffer.write_text(original_buffer.replace(before, after), encoding='utf8')
                errors, _, _ = vulkan.scan(self.root, switches)
                self.assertTrue(any('real submitted VkBufferCopy' in error for error in errors))

    def test_switch_registry_is_bidirectional_and_staged_disabled(self):
        entry = dict(kind='staged', phase=1, default='0', owners=['switch.cpp'], purpose='Phase 1 retirement')
        self.write('switch.cpp', 'getenv("RADIANCE_SWITCH")')
        self.assertFalse(vulkan.registry_errors(self.root, {'RADIANCE_SWITCH': entry}, {'RADIANCE_SWITCH'}))
        self.assertTrue(vulkan.registry_errors(self.root, {'RADIANCE_SWITCH': entry}, set()))
        self.assertTrue(vulkan.registry_errors(self.root, {'RADIANCE_SWITCH': dict(entry, default='1')}, {'RADIANCE_SWITCH'}))

    def test_overlay_boundaries_require_owned_slot_without_worker_wait(self):
        native = 'components/native_renderer'
        for name in ('src/core/middleware/com_radiance_client_proxy_vulkan_RendererProxy.cpp',
                     'src/core/middleware/com_radiance_api_render_internal_ScreenEffectsNative.cpp',
                     'src/core/render/screen_effects.cpp'):
            self.write(native+'/'+name, (ROOT/native/name).read_text(encoding='utf8'))
        ownership.verify_overlay_boundaries(self.root/native)
        path = self.root/native/'src/core/middleware/com_radiance_api_render_internal_ScreenEffectsNative.cpp'
        path.write_text(path.read_text(encoding='utf8').replace('BoundaryPolicy::producerOverlay', 'BoundaryPolicy::normal'), encoding='utf8')
        with self.assertRaises(AssertionError):
            ownership.verify_overlay_boundaries(self.root/native)

    def test_non_fg_native_has_no_sdk_coupling(self):
        name = 'components/native_renderer/src/core/world_pipeline/new_stage.cpp'
        self.write(name, 'vk::Device device; // sl::Example is not a dependency')
        self.assertFalse(purity.native_sdk_errors(self.root))
        for source in ('sl::Resource resource;', 'StreamlineRuntime::get();', '#include "core/render/streamline_runtime.hpp"'):
            self.write(name, source)
            self.assertTrue(purity.native_sdk_errors(self.root))

    def test_config_and_doc_sync_rejects_drift_and_unused_graph(self):
        for name in ('components/native_renderer/src/shader/world/ray_tracing/internal/default/configs.json',
                     'components/native_renderer/src/common/render_abi.def',
                     'components/native_renderer/src/core/world_pipeline/world_options.cpp',
                     'documents/design/architecture-native_renderer.md',
                     'documents/design/architecture-rendering_semantics.md'):
            self.write(name, (ROOT/name).read_text(encoding='utf8'))
        self.assertFalse(config.verify(self.root))
        native = self.root/'documents/design/architecture-native_renderer.md'
        native.write_text(native.read_text(encoding='utf8').replace('| `736` |', '|   `736`   |'), encoding='utf8')
        self.assertFalse(config.verify(self.root))
        path = self.root/'components/native_renderer/src/shader/world/ray_tracing/internal/default/configs.json'
        value = json.loads(path.read_text(encoding='utf8'))
        value['execution'] = []
        value['attributes'][0]['default_value'] = 'changed'
        path.write_text(json.dumps(value), encoding='utf8')
        errors = config.verify(self.root)
        self.assertTrue(any('unused graph' in e for e in errors))
        self.assertTrue(any('drift' in e for e in errors))


if __name__ == '__main__':
    unittest.main()
