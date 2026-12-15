package com.radiance.client.pipeline;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.api.render.RenderPlatform;
import com.radiance.client.RadianceClient;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

class PipelineMigrationAndCapabilityTest {
    private static Pipeline newTestPipeline() throws Exception {
        var ctor = Pipeline.class.getDeclaredConstructor();
        ctor.setAccessible(true);
        return ctor.newInstance();
    }

    private static Module worldModule(String moduleName, String shaderPackPath) {
        Module m = new Module();
        m.name = moduleName;
        AttributeConfig path = new AttributeConfig();
        path.name = "render_pipeline.module.ray_tracing.attribute.shader_pack_path";
        path.type = "string";
        path.value = shaderPackPath;
        m.attributeConfigs = List.of(path);
        return m;
    }

    private static String validExternalConfigsJson(
            boolean compactGeometry,
            boolean supportsCompact,
            boolean distantLodMaterials,
            boolean nearFieldMask) {
        return """
                {
                  "radiance": {
                    "shader_pack": true,
                    "display_name": "External Test",
                    "contract_version": 1,
                    "stage": "world_path_tracing",
                    "capabilities": {
                      "compact_geometry": %s,
                      "distant_lod_materials": %s,
                      "near_field_mask_generation": %s,
                      "requires_emission": false,
                      "optical_guides": true,
                      "sharc": false
                    },
                    "contract": {
                      "coordinate_space": "world_camera_relative",
                      "color_space": "linear_hdr_rec709",
                      "motion_vector_space": "uv_previous_minus_current",
                      "extent_policy": "reference_render_extent",
                      "sync_policy": "explicit_stage_barriers",
                      "fallback_policy": "preserve_active_or_default"
                    }
                  },
                  "supports_compact_geometry": %s,
                  "passes": [
                    {
                      "type": "ray_tracing",
                      "name": "world",
                      "rgen": "world/world.rgen",
                      "default_hit_group": "default",
                      "hit_groups": { "default": { "type": "triangle", "shaders": { "rchit": "world/default.rchit" } } },
                      "miss": [ { "name": "world", "shader": "world/world.rmiss" } ]
                    }
                  ]
                }
                """
                .formatted(compactGeometry, distantLodMaterials, nearFieldMask, supportsCompact);
    }

    @Test
    void retiredBuiltInPackPathsNormalizeToDefaultAndPreserveCustomPacks() {
        for (String retired :
                List.of(
                        "",
                        "shaders/world/ray_tracing/default.zip",
                        "shaders/world/ray_tracing/vanilla-pt.zip",
                        "shaders\\world\\ray_tracing\\advanced.zip",
                        "shaders/world/ray_tracing/wavefront.zip",
                        "shaders/world/ray_tracing/wavefront-media.zip",
                        "shaders/world/ray_tracing/wavefront-nrd.zip",
                        "shaders/world/ray_tracing/restir-di.zip")) {
            assertEquals(
                    "shaders/world/ray_tracing/default.zip",
                    ShaderPackRepository.normalizeRetiredBuiltInPackPath(retired),
                    retired);
            assertTrue(ShaderPackRepository.isBuiltInDefaultPackPath(retired), retired);
        }

        for (String custom :
                List.of(
                        "shaderpacks/vanilla-pt.zip",
                        "shaderpacks/default.zip",
                        "shaders/world/ray_tracing/custom.zip")) {
            assertEquals(
                    custom, ShaderPackRepository.normalizeRetiredBuiltInPackPath(custom), custom);
            assertFalse(ShaderPackRepository.isBuiltInDefaultPackPath(custom), custom);
        }
    }

    @Test
    void packSidecarMigrationCopiesLegacySettingsAndDropsUnknownKeys(@TempDir Path tempDir)
            throws Exception {
        Path packDir = tempDir.resolve("radiance/shaders/world/ray_tracing");
        Files.createDirectories(packDir);
        Path advancedSidecar = packDir.resolve("advanced.zip.txt");
        Files.writeString(
                advancedSidecar,
                "render_pipeline.module.ray_tracing.attribute.num_reflections=6\n"
                        + "render_pipeline.module.ray_tracing.attribute.retired_wavefront_only=42\n",
                StandardCharsets.UTF_8);
        Path defaultSidecar = packDir.resolve("default.zip.txt");

        PipelineConfigStore.migrateRetiredPackSettingsFileIfNeeded(defaultSidecar);
        assertTrue(Files.isRegularFile(defaultSidecar));

        AttributeConfig reflections = new AttributeConfig();
        reflections.name = "render_pipeline.module.ray_tracing.attribute.num_reflections";
        reflections.type = "int_range:2-128";
        reflections.value = "4";

        List<String> dropped =
                PipelineConfigStore.applyPackSettingsFile(defaultSidecar, List.of(reflections));
        assertEquals("6", reflections.value);
        assertEquals(
                List.of("render_pipeline.module.ray_tracing.attribute.retired_wavefront_only"),
                dropped);
    }

    @Test
    void legacyPipelineAndPresetsMigrateToClosestSupportedPreset() {
        assertEquals(
                Presets.RT_NRD_FSR.key,
                PipelineConfigStore.migratePresetName("render_pipeline.preset.rt_nrd"));
        assertEquals(
                Presets.RT_NRD_XESS.key,
                PipelineConfigStore.migratePresetName(Presets.RT_NRD_XESS.key));
        assertEquals(
                Presets.RT_DLSSRR.key,
                PipelineConfigStore.migratePresetName(Presets.RT_DLSSRR.key));
        assertEquals(
                Presets.RT_NRD_DLSS.key,
                PipelineConfigStore.migratePresetName(Presets.RT_NRD_DLSS.key));

        Pipeline.PipelineStorage rrPipeline = new Pipeline.PipelineStorage();
        Pipeline.StoredModule dlss = new Pipeline.StoredModule();
        dlss.entryName = "render_pipeline.module.dlss.name";
        rrPipeline.modules = List.of(dlss);
        assertEquals(
                Presets.RT_DLSSRR.key, PipelineConfigStore.inferPresetFromPipeline(rrPipeline));

        Pipeline.PipelineStorage dlssSrPipeline = new Pipeline.PipelineStorage();
        Pipeline.StoredModule sr = new Pipeline.StoredModule();
        sr.entryName = "render_pipeline.module.dlss_sr.name";
        dlssSrPipeline.modules = List.of(sr);
        assertEquals(
                Presets.RT_NRD_DLSS.key,
                PipelineConfigStore.inferPresetFromPipeline(dlssSrPipeline));

        Pipeline.PipelineStorage fsrPipeline = new Pipeline.PipelineStorage();
        Pipeline.StoredModule fsr = new Pipeline.StoredModule();
        fsr.entryName = "render_pipeline.module.fsr_upscaler.name";
        fsrPipeline.modules = List.of(fsr);
        assertEquals(
                Presets.RT_NRD_FSR.key, PipelineConfigStore.inferPresetFromPipeline(fsrPipeline));

        Pipeline.PipelineStorage xessPipeline = new Pipeline.PipelineStorage();
        Pipeline.StoredModule xess = new Pipeline.StoredModule();
        xess.entryName = "render_pipeline.module.xess_sr.name";
        xessPipeline.modules = List.of(xess);
        assertEquals(
                Presets.RT_NRD_XESS.key, PipelineConfigStore.inferPresetFromPipeline(xessPipeline));
    }

    @Test
    void everyReconstructionRouteConsumesItsWorldAndGuidePorts() {
        for (var preset : Presets.values()) {
            var modules =
                    PipelineAssembler.moduleNames(preset).stream()
                            .map(PipelineMigrationAndCapabilityTest::load)
                            .toList();
            var graph = new PipelineAssembler(preset, modules);
            var world = modules.getFirst();
            var post = modules.getLast();
            var tone = modules.get(modules.size() - 2);
            var up = modules.get(modules.size() - 3);
            boolean dlss = preset == Presets.RT_DLSSRR || preset == Presets.RT_NRD_DLSS;
            if (preset != Presets.RT_DLSSRR) {
                var nrd = modules.get(1);
                assertEquals(
                        graph.imageId(nrd.getOutputImageConfig("denoised_radiance")),
                        graph.imageId(up.getInputImageConfig(dlss ? "radiance" : "color")),
                        preset.name);
                for (var guide :
                        List.of(
                                "reflection_guide",
                                "reflection_motion_depth",
                                "transmission_guide",
                                "transmission_motion_depth",
                                "reflection_material_factor",
                                "transmission_material_factor"))
                    assertEquals(
                            graph.imageId(world.getOutputImageConfig(guide)),
                            graph.imageId(nrd.getInputImageConfig(guide)),
                            preset.name);
            }
            assertEquals(
                    graph.imageId(world.getOutputImageConfig("first_hit_refraction")),
                    graph.imageId(modules.get(1).getInputImageConfig("first_hit_refraction")),
                    preset.name);
            assertEquals(
                    graph.imageId(up.getOutputImageConfig("upscaled_motion_vector")),
                    graph.imageId(post.getInputImageConfig("motion_vector")),
                    preset.name);
            assertEquals(
                    graph.imageId(
                            up.getOutputImageConfig(dlss ? "processed" : "upscaled_radiance")),
                    graph.imageId(tone.getInputImageConfig("denoised_radiance")),
                    preset.name);
            if (dlss)
                for (var name :
                        List.of("diffuse_albedo_metallic", "specular_albedo", "specular_hit_depth"))
                    assertEquals(
                            graph.imageId(world.getOutputImageConfig(name)),
                            graph.imageId(up.getInputImageConfig(name)),
                            preset.name);
            assertEquals(0, graph.imageId(post.getOutputImageConfig("post_rendered")), preset.name);
            for (var m : modules)
                for (var input : m.inputImageConfigs) assertTrue(graph.imageId(input) > 0);
        }
    }

    @Test
    void malformedGraphIsRejectedBeforeCallingNative() {
        var preset = Presets.RT_NRD_FSR;
        var modules =
                PipelineAssembler.moduleNames(preset).stream()
                        .map(PipelineMigrationAndCapabilityTest::load)
                        .toList();
        var nrd = modules.get(1);
        var port = nrd.getInputImageConfig("transmission_guide");
        var format = port.format;
        port.format = "R8_UNORM";
        assertThrows(IllegalArgumentException.class, () -> new PipelineAssembler(preset, modules));
        port.format = format;
        var unknown = new com.radiance.client.pipeline.config.ImageConfig();
        unknown.name = "new_unlinked_port";
        nrd.inputImageConfigs.add(unknown);
        assertThrows(IllegalArgumentException.class, () -> new PipelineAssembler(preset, modules));
        assertThrows(
                IllegalArgumentException.class,
                () -> new PipelineAssembler(preset, modules.reversed()));
    }

    private static Module load(String id) {
        return new ModuleEntry(id, "modules/" + id.split("\\.")[2] + ".yaml").loadModule();
    }

    @Test
    void worldCapabilitiesTrackBuiltInDefaultAndExternalV1Contract(@TempDir Path tempDir)
            throws Exception {
        Pipeline prevPipeline = Pipeline.INSTANCE;
        Path prevRadianceDir = RadianceClient.radianceDir;

        try {
            RadianceClient.radianceDir = tempDir.resolve("radiance");
            Files.createDirectories(RadianceClient.radianceDir);
            Pipeline.INSTANCE = newTestPipeline();

            RenderPlatform.WorldCapabilities noModule = RenderPlatform.worldCapabilities();
            assertFalse(noModule.fullPathTracing());
            assertFalse(noModule.supportsDistantLodScene());

            Pipeline.INSTANCE
                    .getModules()
                    .add(
                            worldModule(
                                    "render_pipeline.module.ray_tracing.name",
                                    "shaders/world/ray_tracing/default.zip"));
            RenderPlatform.WorldCapabilities builtInDefault = RenderPlatform.worldCapabilities();
            assertTrue(builtInDefault.fullPathTracing());
            assertTrue(builtInDefault.compactGeometry());
            assertTrue(builtInDefault.distantLodMaterials());
            assertTrue(builtInDefault.nearFieldMaskGeneration());
            assertTrue(builtInDefault.supportsDistantLodScene());
            assertFalse(builtInDefault.waterVolumes());

            Path externalFull = tempDir.resolve("shaderpacks/ext-full");
            Files.createDirectories(externalFull);
            Files.writeString(
                    externalFull.resolve("configs.json"),
                    validExternalConfigsJson(true, true, true, true),
                    StandardCharsets.UTF_8);
            Pipeline.INSTANCE.getModules().clear();
            Pipeline.INSTANCE
                    .getModules()
                    .add(
                            worldModule(
                                    "render_pipeline.module.ray_tracing.name",
                                    externalFull.toAbsolutePath().toString()));
            assertTrue(RenderPlatform.worldCapabilities().supportsDistantLodScene());
            assertTrue(
                    ShaderPackRepository.isShaderPackSelectable(
                            new Pipeline.ShaderPackChoice(
                                    externalFull.toString(),
                                    "External Full",
                                    externalFull.toString())));

            Path mismatchCompact = tempDir.resolve("shaderpacks/ext-mismatch");
            Files.createDirectories(mismatchCompact);
            Files.writeString(
                    mismatchCompact.resolve("configs.json"),
                    validExternalConfigsJson(true, false, true, true),
                    StandardCharsets.UTF_8);
            Pipeline.INSTANCE.getModules().clear();
            Pipeline.INSTANCE
                    .getModules()
                    .add(
                            worldModule(
                                    "render_pipeline.module.ray_tracing.name",
                                    mismatchCompact.toAbsolutePath().toString()));
            assertFalse(RenderPlatform.worldCapabilities().supportsDistantLodScene());
            var badChoice =
                    new Pipeline.ShaderPackChoice(
                            mismatchCompact.toString(), "Mismatch", mismatchCompact.toString());
            assertFalse(ShaderPackRepository.isShaderPackSelectable(badChoice));
            assertEquals(
                    "shader_pack_screen.invalid_contract",
                    ShaderPackRepository.getShaderPackUnavailabilityReasonTranslationKey(
                            badChoice));
        } finally {
            Pipeline.INSTANCE = prevPipeline;
            RadianceClient.radianceDir = prevRadianceDir;
        }
    }
}
