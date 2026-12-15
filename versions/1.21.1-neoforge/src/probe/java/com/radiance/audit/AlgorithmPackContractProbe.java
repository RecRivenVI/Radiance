package com.radiance.audit;

import com.radiance.api.render.RenderPlatform;
import com.radiance.client.RadianceClient;
import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.Presets;
import com.radiance.client.pipeline.ShaderPackRepository;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;

/** Bounded Wave 2 live verification probe for reconstructions, pack contract, and migration. */
final class AlgorithmPackContractProbe {
    private static final Presets[] NRD_PRESETS = {
        Presets.RT_NRD_FSR, Presets.RT_NRD_DLSS, Presets.RT_NRD_XESS
    };
    private static final String DEFAULT_PACK_SUFFIX = "shaders/world/ray_tracing/default.zip";
    private static final String VALID_EXT_PACK = "wave2-valid-v1.zip";
    private static final String BAD_CONTRACT_PACK = "wave2-bad-contract.zip";
    private static final String BAD_SHADER_PACK = "wave2-bad-shader.zip";
    private static final boolean VERIFY_FAILED_REBUILD =
            Boolean.getBoolean("radiance.audit.verifyFailedExternalRebuild");
    private static final String NUM_REFLECTIONS_KEY =
            "render_pipeline.module.ray_tracing.attribute.num_reflections";
    private static final String OBSOLETE_LEGACY_KEY =
            "render_pipeline.module.ray_tracing.attribute.obsolete_legacy_knob";

    private static int step;
    private static int frames;
    private static int presetIndex;
    private static long stepStarted;
    private static CompletableFuture<Void> reloadFuture;
    private static Path rebuildingExternal;
    private static byte[] rebuildingExternalBackup;

    private AlgorithmPackContractProbe() {}

    static boolean poll(String mode, Minecraft mc, long now, Map<String, Object> result)
            throws Exception {
        try {
            return switch (mode) {
                case "reconstruction-nrd" -> pollPresetSwitch(mc, now, result, NRD_PRESETS, "nrd");
                case "reconstruction-rr" ->
                        pollPresetSwitch(mc, now, result, new Presets[] {Presets.RT_DLSSRR}, "rr");
                case "wave2-case-b" -> pollCaseB(mc, now, result);
                case "wave2-case-b-restart" -> pollCaseBRestart(mc, now, result);
                case "wave2-case-c" -> pollCaseC(mc, result);
                default -> throw new AssertionError("Unknown Wave 2 probe mode: " + mode);
            };
        } catch (Exception | AssertionError failure) {
            try {
                restoreExternalPack();
            } catch (java.io.IOException restoreFailure) {
                failure.addSuppressed(restoreFailure);
            }
            throw failure;
        }
    }

    private static void restoreExternalPack() throws java.io.IOException {
        if (rebuildingExternalBackup != null) {
            Files.write(rebuildingExternal, rebuildingExternalBackup);
            rebuildingExternalBackup = null;
        }
    }

    private static boolean pollPresetSwitch(
            Minecraft mc, long now, Map<String, Object> result, Presets[] routes, String label) {
        if (presetIndex == routes.length) {
            return true;
        }
        Presets route = routes[presetIndex];
        boolean verifyXess = route == Presets.RT_NRD_XESS;
        if (step == 0) {
            var caps = RenderPlatform.worldCapabilities();
            assertTrue(
                    caps.fullPathTracing() && caps.supportsDistantLodScene(),
                    "Case A initial Default capabilities invalid: " + caps);
            stepStarted = now;
            frames = 0;
            {
                assertTrue(
                        Pipeline.isPresetAvailable(route.key), "Preset unavailable: " + route.name);
                com.mojang.logging.LogUtils.getLogger()
                        .info(
                                "RECONSTRUCTION_ACCEPTANCE switch={} preset={}",
                                presetIndex,
                                route.name);
            }
            Pipeline.switchToPresetMode(route.key);
            step = 1;
            return false;
        }
        checkTimeout(now, "Case A preset switch: " + route.name);
        if (Pipeline.isNativeRebuildActive() || mc.getOverlay() != null || ++frames < 45) {
            return false;
        }
        assertTrue(
                route.key.equals(Pipeline.getActivePreset()),
                "Case A preset mismatch: expected="
                        + route.key
                        + " actual="
                        + Pipeline.getActivePreset());
        assertTrue(
                RenderPlatform.worldCapabilities().supportsDistantLodScene(),
                "Case A lost distant LOD capability on " + route.name);
        String tag = route.name.toLowerCase(Locale.ROOT).replace('_', '-');
        if (verifyXess) tag = presetIndex + "-" + tag;
        EntityTakeoverProbe.screenshot(mc, label + "-" + tag + ".png");
        result.put(
                (verifyXess ? "xess_" : "caseA_") + tag,
                Map.of(
                        "preset",
                        Pipeline.getActivePreset(),
                        "frames",
                        frames,
                        "millis",
                        (now - stepStarted) / 1_000_000.0));
        presetIndex++;
        step = 0;
        frames = 0;
        return presetIndex == routes.length;
    }

    private static boolean pollCaseB(Minecraft mc, long now, Map<String, Object> result)
            throws Exception {
        if (step == 0) {
            if (Pipeline.isNativeRebuildActive() || ++frames < 45) {
                return false;
            }
            List<Pipeline.ShaderPackChoice> packs = Pipeline.getAvailableShaderPacks();
            Pipeline.ShaderPackChoice validExt = findPack(packs, VALID_EXT_PACK);
            Pipeline.ShaderPackChoice badContract = findPack(packs, BAD_CONTRACT_PACK);
            Pipeline.ShaderPackChoice badShader = findPack(packs, BAD_SHADER_PACK);

            assertTrue(
                    !ShaderPackRepository.isShaderPackSelectable(badContract),
                    "Malformed contract pack must not be selectable");
            assertTrue(
                    "shader_pack_screen.invalid_contract"
                            .equals(
                                    ShaderPackRepository
                                            .getShaderPackUnavailabilityReasonTranslationKey(
                                                    badContract)),
                    "Unexpected unavailability key for bad contract pack");
            String detail =
                    ShaderPackRepository.getShaderPackUnavailabilityReasonDetail(badContract);
            assertTrue(detail != null && !detail.isBlank(), "Expected contract rejection detail");

            assertTrue(
                    Pipeline.setShaderPack(validExt),
                    "Failed to activate valid v1 external pack: "
                            + ShaderPackRepository.getLastShaderPackValidationError());
            assertTrue(
                    Pipeline.isShaderPackActive(validExt),
                    "Valid v1 external pack not active after selection");
            result.put("caseB_validExtSwitched", true);
            result.put("caseB_badContractDetail", detail);
            step = 1;
            frames = 0;
            stepStarted = now;
            return false;
        }
        if (step == 1) {
            checkTimeout(now, "Case B valid external pack settle");
            if (Pipeline.isNativeRebuildActive() || ++frames < 45) {
                return false;
            }
            List<Pipeline.ShaderPackChoice> packs = Pipeline.getAvailableShaderPacks();
            Pipeline.ShaderPackChoice validExt = findPack(packs, VALID_EXT_PACK);
            Pipeline.ShaderPackChoice badContract = findPack(packs, BAD_CONTRACT_PACK);
            Pipeline.ShaderPackChoice badShader = findPack(packs, BAD_SHADER_PACK);

            assertTrue(
                    Pipeline.isShaderPackActive(validExt), "Valid ext pack lost before rejections");
            assertTrue(
                    RenderPlatform.worldCapabilities().supportsDistantLodScene(),
                    "Valid ext pack should expose distant LOD capabilities");
            EntityTakeoverProbe.screenshot(mc, "case-b-valid-ext.png");

            assertTrue(
                    !Pipeline.setShaderPack(badContract),
                    "Bad contract pack must be rejected by setShaderPack");
            assertTrue(
                    Pipeline.isShaderPackActive(validExt),
                    "Active pack changed after bad contract rejection");

            assertTrue(
                    !Pipeline.setShaderPack(badShader),
                    "Bad shader pack must fail native preflight");
            String err = ShaderPackRepository.getLastShaderPackValidationError();
            assertTrue(err != null && !err.isBlank(), "Expected native preflight shader error");
            assertTrue(
                    Pipeline.isShaderPackActive(validExt),
                    "Active pack changed after native preflight rejection");
            result.put("caseB_badContractRejected", true);
            result.put("caseB_badShaderRejected", true);
            result.put("caseB_badShaderError", err);

            if (VERIFY_FAILED_REBUILD) {
                Path client = mc.gameDirectory.toPath();
                assertTrue(
                        Files.isRegularFile(client.resolve(".radiance-takeover-stages")),
                        "External rebuild fault injection requires the owned probe fixture");
                Path packsDirectory = client.resolve("shaderpacks");
                rebuildingExternal = packsDirectory.resolve(VALID_EXT_PACK);
                rebuildingExternalBackup = Files.readAllBytes(rebuildingExternal);
                Files.write(
                        Path.of(
                                System.getProperty("validation.result"),
                                "case-b-active-before-rebuild.zip"),
                        rebuildingExternalBackup,
                        java.nio.file.StandardOpenOption.CREATE_NEW);
                Files.write(
                        rebuildingExternal,
                        Files.readAllBytes(packsDirectory.resolve(BAD_SHADER_PACK)));
                Pipeline.build();
                step = 5;
                frames = 0;
                stepStarted = now;
                return false;
            }
            beginDefaultReload(packs, now);
            return false;
        }
        if (step == 5) {
            checkTimeout(now, "Case B rejected rebuild of active pack");
            if (Pipeline.isNativeRebuildActive() || ++frames < 30) {
                return false;
            }
            restoreExternalPack();
            List<Pipeline.ShaderPackChoice> packs = Pipeline.getAvailableShaderPacks();
            assertTrue(
                    Pipeline.isShaderPackActive(findPack(packs, VALID_EXT_PACK)),
                    "A failed rebuild changed the active external pack");
            EntityTakeoverProbe.screenshot(mc, "case-b-after-failed-rebuild.png");
            result.put("caseB_resumedAfterFailedExternalRebuild", true);
            beginDefaultReload(packs, now);
            return false;
        }
        if (step == 2) {
            checkTimeout(now, "Case B default pack settle before reload");
            if (Pipeline.isNativeRebuildActive() || ++frames < 30) {
                return false;
            }
            Pipeline.ShaderPackChoice defaultPack =
                    findPack(Pipeline.getAvailableShaderPacks(), DEFAULT_PACK_SUFFIX);
            assertTrue(Pipeline.isShaderPackActive(defaultPack), "Default pack lost before reload");
            reloadFuture = mc.reloadResourcePacks();
            step = 3;
            frames = 0;
            stepStarted = now;
            return false;
        }
        if (step == 3) {
            checkTimeout(now, "Case B F3+T resource reload");
            if (!reloadFuture.isDone() || Pipeline.isNativeRebuildActive() || ++frames < 30) {
                return false;
            }
            reloadFuture.join();
            List<Pipeline.ShaderPackChoice> packs = Pipeline.getAvailableShaderPacks();
            Pipeline.ShaderPackChoice defaultPack = findPack(packs, DEFAULT_PACK_SUFFIX);
            Pipeline.ShaderPackChoice validExt = findPack(packs, VALID_EXT_PACK);
            assertTrue(
                    Pipeline.isShaderPackActive(defaultPack),
                    "Default pack lost after F3+T resource reload");
            EntityTakeoverProbe.screenshot(mc, "case-b-default-reloaded.png");

            assertTrue(
                    Pipeline.setShaderPack(validExt),
                    "Failed to re-select valid external pack for restart check");
            assertTrue(
                    Pipeline.isShaderPackActive(validExt),
                    "Valid external pack not active before restart");
            step = 4;
            frames = 0;
            stepStarted = now;
            return false;
        }
        checkTimeout(now, "Case B before-restart settle");
        if (Pipeline.isNativeRebuildActive() || ++frames < 30) {
            return false;
        }
        Pipeline.ShaderPackChoice validExt =
                findPack(Pipeline.getAvailableShaderPacks(), VALID_EXT_PACK);
        assertTrue(Pipeline.isShaderPackActive(validExt), "Valid ext pack lost before restart");
        EntityTakeoverProbe.screenshot(mc, "case-b-before-restart.png");
        result.put("caseB_persistedPackTarget", validExt.relativePath());
        return true;
    }

    private static void beginDefaultReload(List<Pipeline.ShaderPackChoice> packs, long now) {
        Pipeline.ShaderPackChoice defaultPack = findPack(packs, DEFAULT_PACK_SUFFIX);
        assertTrue(
                Pipeline.setShaderPack(defaultPack),
                "Failed to switch back to built-in Default pack");
        assertTrue(
                Pipeline.isShaderPackActive(defaultPack),
                "Default pack not active after switch back");
        step = 2;
        frames = 0;
        stepStarted = now;
    }

    private static boolean pollCaseBRestart(Minecraft mc, long now, Map<String, Object> result) {
        if (step == 0) {
            if (Pipeline.isNativeRebuildActive() || ++frames < 45) {
                return false;
            }
            List<Pipeline.ShaderPackChoice> packs = Pipeline.getAvailableShaderPacks();
            Pipeline.ShaderPackChoice validExt = findPack(packs, VALID_EXT_PACK);
            Pipeline.ShaderPackChoice defaultPack = findPack(packs, DEFAULT_PACK_SUFFIX);
            assertTrue(
                    Pipeline.isShaderPackActive(validExt),
                    "Valid external pack did not persist across client restart");
            EntityTakeoverProbe.screenshot(mc, "case-b-restarted.png");
            result.put("caseB_persistedAcrossRestart", true);

            assertTrue(
                    Pipeline.setShaderPack(defaultPack),
                    "Failed to restore built-in Default pack after restart check");
            step = 1;
            frames = 0;
            stepStarted = now;
            return false;
        }
        checkTimeout(now, "Case B restore default after restart");
        if (Pipeline.isNativeRebuildActive() || ++frames < 30) {
            return false;
        }
        Pipeline.ShaderPackChoice defaultPack =
                findPack(Pipeline.getAvailableShaderPacks(), DEFAULT_PACK_SUFFIX);
        assertTrue(Pipeline.isShaderPackActive(defaultPack), "Default pack restore failed");
        result.put("caseB_restoredDefault", true);
        return true;
    }

    private static boolean pollCaseC(Minecraft mc, Map<String, Object> result)
            throws java.io.IOException {
        if (Pipeline.isNativeRebuildActive() || ++frames < 45) {
            return false;
        }
        assertTrue(
                Files.readString(RadianceClient.radianceDir.resolve("pipeline.yaml"))
                        .lines()
                        .anyMatch(line -> line.equals("mode: PRESET")),
                "Legacy PIPELINE mode did not migrate to PRESET");
        assertTrue(
                Presets.RT_NRD_DLSS.key.equals(Pipeline.getActivePreset()),
                "Legacy dlss_sr pipeline expected RT_NRD_DLSS preset, got: "
                        + Pipeline.getActivePreset());
        Pipeline.ShaderPackChoice defaultPack =
                findPack(Pipeline.getAvailableShaderPacks(), DEFAULT_PACK_SUFFIX);
        assertTrue(
                Pipeline.isShaderPackActive(defaultPack),
                "Retired advanced.zip did not migrate to default.zip");

        var rtModule = Pipeline.getRayTracingModule();
        assertTrue(
                rtModule != null && rtModule.attributeConfigs != null,
                "Missing ray tracing module");
        String migratedReflections = null;
        boolean sawObsolete = false;
        for (AttributeConfig attr : rtModule.attributeConfigs) {
            if (attr == null) continue;
            if (NUM_REFLECTIONS_KEY.equals(attr.name)) {
                migratedReflections = attr.value;
            } else if (OBSOLETE_LEGACY_KEY.equals(attr.name)) {
                sawObsolete = true;
            }
        }
        assertTrue(
                "6".equals(migratedReflections),
                "Expected migrated num_reflections=6 from advanced.zip.txt, got: "
                        + migratedReflections);
        assertTrue(!sawObsolete, "Unmigratable key leaked into active attribute configs");

        Path migratedTxt =
                RadianceClient.radianceDir.resolve("shaders/world/ray_tracing/default.zip.txt");
        assertTrue(
                Files.isRegularFile(migratedTxt),
                "Missing migrated default.zip.txt: " + migratedTxt);

        EntityTakeoverProbe.screenshot(mc, "case-c-migrated.png");
        result.put("caseC_preset", Pipeline.getActivePreset());
        result.put("caseC_migratedNumReflections", migratedReflections);
        result.put("caseC_migratedSettingsFile", migratedTxt.toString());
        return true;
    }

    private static Pipeline.ShaderPackChoice findPack(
            List<Pipeline.ShaderPackChoice> packs, String suffix) {
        String normalizedSuffix = suffix.toLowerCase(Locale.ROOT);
        for (Pipeline.ShaderPackChoice choice : packs) {
            if (choice.relativePath() == null) continue;
            String norm = choice.relativePath().replace('\\', '/').toLowerCase(Locale.ROOT);
            if (norm.endsWith(normalizedSuffix)) {
                return choice;
            }
        }
        throw new AssertionError("Missing shader pack ending with " + suffix + " in " + packs);
    }

    private static void checkTimeout(long now, String stage) {
        if (now - stepStarted > 120_000_000_000L) {
            throw new AssertionError("Timed out waiting on " + stage);
        }
    }

    private static void assertTrue(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }
}
