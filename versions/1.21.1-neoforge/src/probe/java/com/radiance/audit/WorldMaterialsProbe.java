package com.radiance.audit;

import com.google.gson.GsonBuilder;
import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.Presets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Properties;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.TitleScreen;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.util.RandomSource;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.LightLayer;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.Blocks;
import net.neoforged.neoforge.client.model.data.ModelData;

/** Bounded packaged startup/dimension checks; no desktop input and no product-only dependencies. */
public final class WorldMaterialsProbe {
    private static final String MODE = System.getProperty("radiance.audit.worldMaterials134", "");
    private static final boolean DEEP_BASELINE = Boolean.getBoolean("radiance.audit.deepBaseline");
    private static final String LOOPBACK_VISIT =
            System.getProperty("radiance.audit.loopbackVisit", "");
    private static final BlockPos LOOPBACK_LAMP = new BlockPos(0, 66, 4);
    private static final BlockPos LOOPBACK_GLASS = new BlockPos(1, 66, 4);
    private static final boolean CAPTURE_PBR_TURN =
            Boolean.getBoolean("radiance.audit.capturePbrTurn");
    private static final boolean CHECK_RECONSTRUCTION_SWITCH =
            Boolean.getBoolean("radiance.audit.reconstructionSwitch");
    private static final Presets[] RECONSTRUCTION_SEQUENCE = {
        Presets.RT_NRD_DLSS, Presets.RT_DLSSRR, Presets.RT_NRD_FSR
    };
    private static final BlockPos SWITCH_FIXTURE_BLOCK = new BlockPos(40, 67, 15);
    private static final Map<String, Object> RESULT = new LinkedHashMap<>();
    private static long previous, maximumGap, ready, transition;
    private static long nextLoopbackSample, nextLoopbackReport;
    private static int frames, step;
    private static int menuFrames;
    private static boolean done;
    private static boolean snapshotPending;
    private static boolean deepProfileStarted;
    private static long nextDeepQueueCheck;
    private static long quiesceStarted, nextQuiesceCheck, nextDrainReport;
    private static int idleServerTick = -1;
    private static boolean effectiveSettingsChecked;
    private static java.util.concurrent.CompletableFuture<Void> setup;
    private static int lightToggleStep;
    private static boolean lightToggleCaptured;
    private static boolean lightToggleReturning;
    private static int scene;
    private static long inkSpawn;
    private static int switchRoute, switchStep, switchFrames;
    private static long switchStarted;
    private static java.util.concurrent.CompletableFuture<Void> switchReload;
    private static float pbrTurnYaw;
    private static final Map<String, String> savedTone = new LinkedHashMap<>();
    private static final String[][] CELESTIAL = {
        {"lower-background", "weather clear", "time set noon", "tp @a 0 -96 0 facing 0 -160 0"},
        {
            "dual-shadows",
            "time set 153000",
            "fill -16 75 40 16 75 68 white_concrete",
            "fill 0 76 54 0 79 54 white_concrete",
            "tp @a 0.5 89 65 facing 0.5 76 54.5"
        },
        {"night-shadows", "time set midnight"}
    };
    private static final String[][] SURFACES = {
        {"continuous-media", "time set noon", "tp @a 0 66 7 facing 0 66 0"},
        {"glowstone", "tp @a 5 66 1 facing 5 66 -4"},
        {"portal-through-glass", "tp @a 10 66 8 facing 10 64 0"},
        {"fixed-pbr", "tp @a 5 66 1 facing 5 66 -4"},
        {"fixed-aces", "tp @a 5 66 1 facing 5 66 -4"},
        {"dark-room", "time set midnight", "tp @a -4 66 1 facing -5 66 -4"},
        {"ink", "tp @a -4 66 1 facing -5 66 -4"},
        {
            "hand",
            "gamemode creative @a",
            "item replace entity @a weapon.mainhand with minecraft:torch",
            "tp @a 0 66 7 facing 0 65 0"
        },
        {"day-sky", "gamemode spectator @a", "time set noon", "tp @a 0 92 16 facing 0 130 0"},
        {"full-moon", "time set 18000", "tp @a 0 92 16 facing 0 130 0"},
        {"new-moon", "time set 114000", "tp @a 0 92 16 facing 0 130 0"},
        {"rain-sky", "time set noon", "weather rain", "tp @a 0 92 16 facing 0 130 0"},
        {"lower-sun", "weather clear", "time set midnight", "tp @a 0 -96 0 facing 0 -160 0"},
        {"lower-moon", "time set noon", "tp @a 0 -96 0 facing 0 -160 0"}
    };
    private static final String[][] NORMALS = {
        {"diffuse-front", "time set noon", "tp @a 14 74 -9 facing 14 65 -9"},
        {"diffuse-grazing-right", "tp @a 24 65.14 -9 facing 14 65 -9"},
        {"diffuse-grazing-left", "tp @a 10 65.14 -9 facing 20 65 -9"},
        {"metal-front", "tp @a 14 74 -2 facing 14 65 -2"},
        {"metal-grazing-right", "tp @a 24 65.14 -2 facing 14 65 -2"},
        {"metal-grazing-left", "tp @a 10 65.14 -2 facing 20 65 -2"},
        {"continuous-media", "tp @a 0 66 7 facing 0 66 0"}
    };
    private static final String[][] DISTANT_PBR = {
        {"iron-near", "time set noon", "tp @a -14 68 21 facing 0 69 21"},
        {"iron-far", "tp @a -150 70 21 facing 0 69 21"},
        {"iron-far-turn", "tp @a -150 70 21 facing 0 69 30"},
        {"bars-near", "tp @a -14 68 38 facing 0 69 38"},
        {"bars-far", "tp @a -150 70 38 facing 0 69 38"},
        {"bars-far-turn", "tp @a -150 70 38 facing 0 69 44"}
    };
    private static final String[][] PARALLAX = {
        {"placed", "time set noon", "tp @a 20.1 65.15 -10.5 facing 15.5 65 -9.5"},
        {
            "held",
            "gamemode creative @a",
            "item replace entity @a weapon.mainhand with minecraft:yellow_concrete",
            "tp @a 20.1 65.15 -10.5 facing 15.5 65 -9.5"
        },
        {
            "item-display",
            "gamemode spectator @a",
            "summon minecraft:item_display 19.5 67 -9.5 {item:{id:\"minecraft:yellow_concrete\",count:1}}",
            "tp @a 22.5 65.6 -8 facing 19.5 67 -9.5"
        },
        {
            "foil-morning",
            "setblock 27 64 -11 grass_block",
            "setblock 27 64 -10 grass_block",
            "setblock 27 65 -11 poppy",
            "setblock 27 65 -10 dandelion",
            "time set 1500",
            "tp @a 31 64.1 -10 facing 27.5 65.5 -10"
        },
        {"foil-evening", "time set 10500"},
        {
            "weather-dry",
            "weather clear",
            "time set noon",
            "fill 12 64 -20 17 64 -15 yellow_concrete",
            "fill 18 64 -20 23 64 -15 blue_concrete",
            "fill 12 69 -20 23 69 -18 white_concrete",
            "tp @a 18 67 -12 facing 18 64 -18"
        },
        {"weather-rain", "weather rain"},
        {
            "relief-lamp-right",
            "weather clear",
            "time set noon",
            "fill -24 62 -7 -14 73 5 black_concrete hollow",
            "fill -23 63 0 -15 72 0 lime_stained_glass",
            "fill -21 66 5 -20 68 5 sea_lantern",
            "tp @a -18.5 65.88 -3 0 0"
        },
        {
            "relief-lamp-left",
            "fill -21 66 5 -20 68 5 black_concrete",
            "fill -18 66 5 -17 68 5 sea_lantern"
        }
    };
    private static final String[][] LIGHTS = {
        {
            "light-origin",
            "time set midnight",
            "fill -4 63 -7 4 70 -7 white_concrete",
            "setblock 5 66 -4 air",
            "setblock 0 67 -6 sea_lantern",
            "tp @a 0 67 0 facing 0.5 67.5 -5.5"
        },
        {"light-moved", "setblock 0 67 -6 air", "setblock 2 67 -6 sea_lantern"}
    };

    private static final String[][] MEDIA = {
        {"water-entry", "time set noon", "tp @a 0 71 2 facing 0 64 0"},
        {"water-exit-normal", "tp @a 0 65.2 0 0 -90"},
        {"water-exit-tir", "tp @a 0 65.2 0 0 -25"},
        {"water-camera-bottom", "tp @a 0 65.2 0 0 85"},
        {"water-camera-entity", "tp @a -3 65.2 -3 facing 0 66 0"},
        {"water-glass", "tp @a 5 65.2 0 facing 12 67 0"},
        {"water-glass-grazing", "tp @a 5 65.2 -4 facing 7 66.82 5"},
        {"glass-camera-opaque", "tp @a 13.5 65 11.5 facing 13.5 66.62 13"},
        {"pane-camera-air", "tp @a 20.1375 65.0625 0.3 facing 24 66.6825 0.3"},
        {"pane-camera-inside", "tp @a 20.5 65.0625 0.5 facing 24 66.6825 0.5"},
        {"red-blue-contact", "tp @a 10 65 -2 facing 18 66.62 -2"},
        {"blue-red-contact", "tp @a 15.5 65 -2 facing 9 66.62 -2"},
        {"grazing-glass", "tp @a 8.2 65 -5 facing 7 66.62 4"},
        {"dynamic-isolated", "tp @a 25 66 10.5 facing 29 67.62 10.5"},
        {"dynamic-internal-contact", "tp @a 25 64 10.5 facing 30 65.62 10.5"},
        {"dynamic-approach", "tp @a 27 64 10.5 facing 33 65.62 10.5"},
        {"dynamic-separate", "tp @a 27 64 10.5 facing 33 65.62 10.5"},
        {"dynamic-real-gap", "tp @a 27 64 10.5 facing 33 65.62 10.5"},
        {"cross-section-contact", "tp @a 28 65.1 18 facing 35 66.72 18"},
        {"partial-pane-water", "tp @a 37 64.9 18.5 facing 42 66.52 18.5"}
    };
    private static final int CONTACT_ORIGIN_Z =
            Boolean.getBoolean("radiance.audit.contactAcrossSection") ? 13 : 0;
    private static final BlockPos CONTACT_SLAB = new BlockPos(0, 66, CONTACT_ORIGIN_Z + 3);
    private static final String[][] CONTACT_FACES = {
        {"slab-exposed", contactCommand("tp @a 0.5 64.63 ~-4.5 facing 0.5 66.25 ~3")},
        {"slab-plain-touch", contactCommand("fill -4 65 ~2 4 68 ~2 glass")},
        {
            "slab-tinted-gap",
            contactCommand("fill -4 65 ~2 4 68 ~2 air"),
            contactCommand("fill -4 65 ~1 4 68 ~1 lime_stained_glass")
        },
        {
            "slab-tinted-touch",
            contactCommand("fill -4 65 ~1 4 68 ~1 air"),
            contactCommand("fill -4 65 ~2 4 68 ~2 lime_stained_glass")
        },
        // The two planes must stay coincident when the eye moves off the half-block grid.
        {"slab-tinted-left", contactCommand("tp @a 0.3125 64.63 ~-4.6 facing 0.3125 66.25 ~3")},
        {"slab-tinted-right", contactCommand("tp @a 0.6875 64.63 ~-4.4 facing 0.6875 66.25 ~3")}
    };

    private WorldMaterialsProbe() {}

    private static String contactCommand(String command) {
        return "execute positioned 0.0 0 " + CONTACT_ORIGIN_Z + ".0 run " + command;
    }

    public static void poll(Minecraft mc) {
        if (MODE.isEmpty() || done) return;
        long now = System.nanoTime();
        if (previous != 0) maximumGap = Math.max(maximumGap, now - previous);
        previous = now;
        try {
            if (lightToggleReturning && mc.level == null) {
                if (mc.screen instanceof TitleScreen && mc.getOverlay() == null && step == 3) {
                    step = 4;
                    mc.createWorldOpenFlows()
                            .openWorld("Audit Benchmark", () -> mc.setScreen(new TitleScreen()));
                }
                return;
            }
            if (snapshotPending) {
                finish(mc);
                return;
            }
            if (MODE.equals("startup")) {
                if (!(mc.screen instanceof TitleScreen) || mc.getOverlay() != null) return;
                if (!CityFrameComparisonProbe.viewportReady(mc, now)) return;
                if (ready == 0) {
                    ready = now;
                    System.setProperty("radiance.audit.menuInteractive", "true");
                    RESULT.put("interactiveMenuEpochMillis", System.currentTimeMillis());
                    RESULT.put(
                            "processStartedEpochMillis",
                            ProcessHandle.current()
                                    .info()
                                    .startInstant()
                                    .orElseThrow()
                                    .toEpochMilli());
                    com.mojang.logging.LogUtils.getLogger()
                            .info("WORLD_MATERIALS menu-interactive");
                }
                menuFrames++;
                if (now - ready > 8_000_000_000L) {
                    double elapsed = (now - ready) / 1_000_000_000.0;
                    double fps = (menuFrames - 1) / elapsed;
                    RESULT.put("interactiveMenuFrames", menuFrames);
                    RESULT.put("interactiveMenuSeconds", elapsed);
                    RESULT.put("interactiveMenuFps", fps);
                    if (fps > 62.0)
                        throw new IllegalStateException(
                                "Menu exceeded the source 60 FPS limit: " + fps);
                    finish(mc);
                }
                return;
            }
            if (MODE.equals("frame-execution")) {
                if (FrameExecutionProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (mc.level == null || mc.player == null || mc.getOverlay() != null) return;
            if (MODE.equals("media") && CHECK_RECONSTRUCTION_SWITCH && scene == MEDIA.length) {
                if (reconstructionSwitch(mc, now)) finish(mc);
                return;
            }
            if (!CityFrameComparisonProbe.viewportReady(mc, now)) return;
            if (MODE.equals("diagram-preview")) {
                var readyFile =
                        mc.gameDirectory.toPath().resolve("diagram-parity/preview-ready.txt");
                if (Files.isRegularFile(readyFile)) {
                    RESULT.put("fixture", Files.readString(readyFile));
                    finish(mc);
                }
                return;
            }
            if (MODE.equals("actor-layers")) {
                if (RendererReplacementProbe.pollActors(mc, RESULT)) finish(mc);
                return;
            }
            if (ParticleSheetProbe.ACTIVE) {
                if (ParticleSheetProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MovingModelsProbe.ACTIVE) {
                if (MovingModelsProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("geometry-budget")) {
                if (GeometryBudgetProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("block-publication")) {
                if (BlockPublicationProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("entity-publication")) {
                if (EntityPublicationProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("source-admission") || MODE.equals("source-pack")) {
                if (++frames < 80) return;
                if (MODE.equals("source-pack")) UnregisteredSourceProbe.verifyPack(RESULT);
                else UnregisteredSourceProbe.verifyAdmission(RESULT);
                finish(mc);
                return;
            }
            if (MODE.equals("rebuild-stress")) {
                if (RebuildStressProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("light-snapshot") || MODE.equals("light-index-oracle")) {
                if (LightSnapshotProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("palette-snapshot")) {
                if (!LightSnapshotProbe.poll(mc, now, RESULT)) return;
                RESULT.put("paletteSnapshot", PaletteSnapshotProbe.verify());
                finish(mc);
                return;
            }
            if (MODE.equals("pipeline-settings") || MODE.equals("pipeline-tone")) {
                if (PipelineSettingsProbe.poll(mc, RESULT, MODE.equals("pipeline-tone")))
                    finish(mc);
                return;
            }
            if (MODE.startsWith("settings-persistence-")) {
                if (SettingsPersistenceProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("far-coordinates")) {
                if (FarCoordinatesProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if ((MODE.startsWith("wave2-") || MODE.startsWith("reconstruction-"))) {
                if (AlgorithmPackContractProbe.poll(MODE, mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("optical-quality") || MODE.equals("optical-coverage")) {
                if (OpticalQualityProbe.poll(mc, RESULT, MODE.equals("optical-coverage")))
                    finish(mc);
                return;
            }
            if (MODE.equals("optical-balance") || MODE.equals("optical-cost")) {
                if (OpticalBalanceProbe.poll(mc, RESULT, now, MODE.equals("optical-cost")))
                    finish(mc);
                return;
            }
            if (MODE.equals("optical-city")) {
                if (OpticalQualityProbe.city(mc, RESULT, now)) finish(mc);
                return;
            }
            if (MODE.equals("optical-motion")) {
                if (OpticalMotionProbe.poll(mc, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("scene-store")) {
                if (SceneStoreProbe.poll(mc, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("loopback")) {
                if (mc.getSingleplayerServer() != null)
                    throw new IllegalStateException("Loopback check entered an integrated server");
                if (LOOPBACK_VISIT.isEmpty()) {
                    if (++frames >= 30) finish(mc);
                } else {
                    observeLoopback(mc, now);
                }
                return;
            }
            if (MODE.startsWith("deep-")) {
                depthFixture(mc, now);
                return;
            }
            if (MODE.equals("levitite-stress") && !effectiveSettingsChecked) {
                EffectiveRenderSettings.checkpoint(mc, "levitite-stress");
                effectiveSettingsChecked = true;
            }
            if (MODE.equals("handoff")
                    || MODE.equals("levitite")
                    || MODE.equals("levitite-ponder")
                    || MODE.equals("levitite-stress")) return;
            if (MODE.equals("surfaces")
                    || MODE.equals("normals")
                    || MODE.equals("parallax")
                    || MODE.equals("pbr-distance")
                    || MODE.equals("media")
                    || MODE.equals("contact-faces")
                    || MODE.equals("lights")
                    || MODE.equals("light-toggle")) {
                surfaces(mc, now);
                return;
            }
            if (MODE.equals("display")) {
                if (DisplayOutputProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.startsWith("endsea")) {
                if (EndSeaWorldMaterialProbe.poll(mc, now, RESULT)) finish(mc);
                return;
            }
            if (MODE.equals("environment")) {
                environment(mc, now);
                return;
            }
            if (MODE.equals("height")) {
                height(mc, now);
                return;
            }
            if (step == 0) {
                if (++frames < 90) return;
                RESULT.put("overworldBefore", mc.level.dimension().location().toString());
                command(mc, "execute in minecraft:the_end run tp @a 0 80 0 0 0");
                transition = now;
                frames = 0;
                step = 1;
            } else if (step == 1 && mc.level.dimension() == Level.END) {
                if (++frames < 90 || now - transition < 5_000_000_000L) return;
                RESULT.put("endFrames", frames);
                EntityTakeoverProbe.screenshot(mc, "end.png");
                command(mc, "execute in minecraft:overworld run tp @a 0 75 34 0 0");
                transition = now;
                frames = 0;
                step = 2;
            } else if (step == 2 && mc.level.dimension() == Level.OVERWORLD) {
                if (++frames < 90 || now - transition < 3_000_000_000L) return;
                RESULT.put("returnedOverworldFrames", frames);
                EntityTakeoverProbe.screenshot(mc, "returned.png");
                finish(mc);
            }
        } catch (Throwable failure) {
            RESULT.put("failure", failure.toString());
            finish(mc);
            throw new AssertionError("World material functional check failed", failure);
        }
    }

    private static void environment(Minecraft mc, long now) throws Exception {
        String[] names = {
            "clear",
            "blindness",
            "darkness",
            "water",
            "lava",
            "powder_snow",
            "rain",
            "thunder",
            "nether",
            "end",
            "end-below"
        };
        String dimension = scene == 8 ? "the_nether" : scene >= 9 ? "the_end" : "overworld";
        if (transition == 0) {
            command(mc, "gamemode spectator @a");
            command(mc, "effect clear @a");
            command(mc, "time set noon");
            command(mc, "weather clear");
            if (scene == 6 || scene == 7) {
                boolean thunder = scene == 7;
                var server = java.util.Objects.requireNonNull(mc.getSingleplayerServer());
                server.execute(
                        () -> {
                            var level = server.overworld();
                            level.setWeatherParameters(0, 12000, true, thunder);
                            level.setRainLevel(1);
                            level.setThunderLevel(thunder ? 1 : 0);
                        });
            }
            command(mc, "execute in minecraft:overworld run fill -2 100 -2 2 104 2 air");
            if (scene >= 3 && scene <= 5)
                command(
                        mc,
                        "execute in minecraft:overworld run fill -2 100 -2 2 104 2 "
                                + names[scene]);
            if (scene == 1 || scene == 2)
                command(mc, "effect give @a " + names[scene] + " 30 0 true");
            int y = scene == 8 ? 140 : scene == 10 ? -16 : 101;
            command(mc, "execute in minecraft:" + dimension + " run tp @a 0 " + y + " 0 0 -30");
            transition = now;
            frames = 0;
            return;
        }
        if (!mc.level.dimension().location().getPath().equals(dimension)) return;
        mc.level.setRainLevel(scene == 6 || scene == 7 ? 1 : 0);
        mc.level.setThunderLevel(scene == 7 ? 1 : 0);
        if (now - transition < 3_000_000_000L || ++frames < 60) return;
        float[] color =
                com.radiance.adapter.vanilla.VanillaEnvironment.atmosphere(
                        mc.level, mc.gameRenderer.getMainCamera().getPosition());
        for (float value : color)
            if (!Float.isFinite(value) || value < 0)
                throw new AssertionError("Invalid atmosphere color");
        if (scene == 0) RESULT.put("clearColor", color);
        if (scene > 0 && scene <= 7) {
            float[] clear = (float[]) RESULT.get("clearColor");
            for (int i = 0; i < 3; i++)
                if (Math.abs(clear[i] - color[i]) > 0.00001F)
                    throw new AssertionError(
                            "Camera status contaminated sky tint: " + names[scene]);
        }
        RESULT.put(
                names[scene],
                Map.of(
                        "atmosphere",
                        color,
                        "submersion",
                        mc.gameRenderer.getMainCamera().getFluidInCamera().name(),
                        "rain",
                        mc.level.getRainLevel(1),
                        "thunder",
                        mc.level.getThunderLevel(1)));
        EntityTakeoverProbe.screenshot(mc, "environment-" + names[scene] + ".png");
        transition = 0;
        if (++scene == names.length) finish(mc);
    }

    private static void height(Minecraft mc, long now) throws Exception {
        String[] dimensions = {
            "the_end", "the_end", "the_end", "overworld", "overworld", "the_nether", "the_nether"
        };
        int[] heights = {80, 1, -16, 80, -80, 80, -16};
        if (transition == 0) {
            command(mc, "gamemode spectator @a");
            command(mc, "effect clear @a");
            command(
                    mc,
                    "execute in minecraft:"
                            + dimensions[scene]
                            + " run tp @a 0 "
                            + heights[scene]
                            + " 0 0 -20");
            transition = now;
            frames = 0;
            return;
        }
        if (!mc.level.dimension().location().getPath().equals(dimensions[scene])
                || Math.abs(mc.player.getY() - heights[scene]) > 1
                || now - transition < 3_000_000_000L
                || ++frames < 60) return;
        float[] color =
                com.radiance.adapter.vanilla.VanillaEnvironment.atmosphere(
                        mc.level, mc.gameRenderer.getMainCamera().getPosition());
        RESULT.put(
                "height-" + scene,
                Map.of("dimension", dimensions[scene], "y", mc.player.getY(), "atmosphere", color));
        if (scene == 0) RESULT.put("endReferenceAtmosphere", color);
        else if (scene < 3) {
            float[] reference = (float[]) RESULT.get("endReferenceAtmosphere");
            for (int i = 0; i < 3; i++)
                if (Math.abs(reference[i] - color[i]) > 0.00001F)
                    throw new AssertionError("End atmosphere changed solely with camera height");
        }
        if (scene < 3 && color[0] + color[1] + color[2] <= 0)
            throw new AssertionError("End atmosphere became black");
        EntityTakeoverProbe.screenshot(mc, "height-" + scene + ".png");
        if (++scene == heights.length) finish(mc);
        else transition = 0;
    }

    private static void surfaces(Minecraft mc, long now) throws Exception {
        String[][] scenes =
                switch (MODE) {
                    case "media" -> MEDIA;
                    case "contact-faces" -> CONTACT_FACES;
                    case "normals" -> NORMALS;
                    case "parallax" -> PARALLAX;
                    case "pbr-distance" -> DISTANT_PBR;
                    case "lights", "light-toggle" -> LIGHTS;
                    default ->
                            Boolean.getBoolean("radiance.audit.celestialFixture")
                                    ? CELESTIAL
                                    : SURFACES;
                };
        if (setup == null) {
            if (MODE.equals("contact-faces")) {
                var server = java.util.Objects.requireNonNull(mc.getSingleplayerServer());
                setup =
                        server.submit(
                                () -> {
                                    var source =
                                            server.createCommandSourceStack()
                                                    .withPermission(4)
                                                    .withSuppressedOutput();
                                    for (String c :
                                            java.util.List.of(
                                                    "gamerule doMobSpawning false",
                                                    "gamerule doDaylightCycle false",
                                                    "gamemode spectator @a",
                                                    "weather clear",
                                                    "time set noon",
                                                    "gamerule doTileDrops false",
                                                    "gamerule doEntityDrops false",
                                                    "kill @e[type=!minecraft:player]",
                                                    contactCommand("fill -10 64 ~-8 10 73 ~10 air"),
                                                    contactCommand(
                                                            "fill -6 63 ~-7 6 63 ~9 white_concrete"),
                                                    contactCommand(
                                                            "fill -4 66 ~3 4 66 ~3 warped_slab[type=bottom]"),
                                                    contactCommand(
                                                            "fill -5 64 ~7 5 70 ~7 orange_concrete"))) {
                                        server.getCommands().performPrefixedCommand(source, c);
                                    }
                                });
                return;
            }
            if (MODE.equals("pbr-distance")) {
                for (String material : java.util.List.of("iron_block", "iron_bars")) {
                    var location =
                            net.minecraft.resources.ResourceLocation.withDefaultNamespace(
                                    "textures/block/" + material + "_s.png");
                    var resource = mc.getResourceManager().getResourceOrThrow(location);
                    if (!resource.sourcePackId().contains("SPBR"))
                        throw new AssertionError(
                                "SPBR material not active: " + resource.sourcePackId());
                    RESULT.put(material + "SpecularResource", resource.sourcePackId());
                }
                var server = java.util.Objects.requireNonNull(mc.getSingleplayerServer());
                setup =
                        java.util.concurrent.CompletableFuture.runAsync(
                                () -> {
                                    var source =
                                            server.createCommandSourceStack()
                                                    .withSuppressedOutput()
                                                    .withPermission(4);
                                    for (String c :
                                            java.util.List.of(
                                                    "gamerule doDaylightCycle false",
                                                    "gamerule doMobSpawning false",
                                                    "gamemode spectator @a",
                                                    "weather clear",
                                                    "fill 0 65 15 0 76 28 iron_block",
                                                    "fill 0 65 32 0 76 45 iron_bars[north=true,south=true]",
                                                    "fill -152 63 15 0 63 45 white_concrete"))
                                        server.getCommands().performPrefixedCommand(source, c);
                                },
                                server);
                return;
            }
            if (MODE.equals("normals") || MODE.equals("parallax")) {
                for (String material : java.util.List.of("yellow", "orange")) {
                    var location =
                            net.minecraft.resources.ResourceLocation.withDefaultNamespace(
                                    "textures/block/" + material + "_concrete_n.png");
                    var resource = mc.getResourceManager().getResourceOrThrow(location);
                    try (var stream = resource.open();
                            var image = com.mojang.blaze3d.platform.NativeImage.read(stream)) {
                        if ((image.getPixelRGBA(0, 0) & 255) != 37
                                || (image.getPixelRGBA(4, 0) & 255) != 128)
                            throw new AssertionError("Controlled labPBR normal map not active");
                        if (MODE.equals("parallax")
                                && ((image.getPixelRGBA(0, 0) >>> 24) != 63
                                        || (image.getPixelRGBA(4, 0) >>> 24) != 255))
                            throw new AssertionError("Controlled labPBR height map not active");
                    }
                    RESULT.put(material + "NormalResource", resource.sourcePackId());
                }
                if (MODE.equals("parallax")) {
                    var glass =
                            mc.getResourceManager()
                                    .getResourceOrThrow(
                                            net.minecraft.resources.ResourceLocation
                                                    .withDefaultNamespace(
                                                            "textures/block/lime_stained_glass_n.png"));
                    if (!glass.sourcePackId().equals(RESULT.get("yellowNormalResource")))
                        throw new AssertionError("Glass and relief maps came from different packs");
                    RESULT.put("glassNormalResource", glass.sourcePackId());
                }
            }
            var server = java.util.Objects.requireNonNull(mc.getSingleplayerServer());
            setup =
                    java.util.concurrent.CompletableFuture.runAsync(
                            () -> {
                                for (String c :
                                        java.util.List.of(
                                                "gamerule doMobSpawning false",
                                                "gamerule doDaylightCycle false",
                                                "gamemode spectator @a",
                                                "weather clear",
                                                "kill @e[type=!minecraft:player]",
                                                "fill -23 60 -23 23 73 23 air",
                                                "fill -8 60 -8 8 73 8 stone hollow",
                                                "fill -7 61 -7 7 72 7 air",
                                                "fill -5 64 4 5 69 4 glass",
                                                "fill -5 64 2 5 69 2 glass",
                                                "fill -5 64 -1 5 66 0 water",
                                                "fill -5 64 -5 -1 69 -5 red_concrete",
                                                "fill 1 64 -5 5 69 -5 blue_concrete",
                                                "setblock 5 66 -4 glowstone",
                                                "fill 9 63 -2 11 63 2 white_concrete",
                                                "fill 9 64 -2 11 64 2 end_portal",
                                                "fill 9 65 4 11 68 4 glass",
                                                "summon enderman -5 64 -3 {NoAI:1b,NoGravity:1b,PersistenceRequired:1b}",
                                                "summon spider -3 64 -3 {NoAI:1b,NoGravity:1b,PersistenceRequired:1b}"))
                                    server.getCommands()
                                            .performPrefixedCommand(
                                                    server.createCommandSourceStack()
                                                            .withSuppressedOutput()
                                                            .withPermission(4),
                                                    c);
                                if (MODE.equals("media"))
                                    for (String c :
                                            java.util.List.of(
                                                    "kill @e[type=!minecraft:player]",
                                                    "fill -7 63 -7 18 72 14 air",
                                                    "fill -6 63 -6 6 63 6 white_concrete",
                                                    "fill -6 64 -6 6 68 6 water",
                                                    "fill 7 64 -6 7 69 6 cyan_stained_glass",
                                                    "fill 8 63 -6 18 63 14 white_concrete",
                                                    "fill 12 64 10 14 68 12 red_stained_glass",
                                                    "setblock 13 66 12 white_concrete",
                                                    "setblock 20 66 0 lime_stained_glass_pane[east=true,north=true,south=true,west=false]",
                                                    "fill 12 64 -5 12 69 5 red_stained_glass",
                                                    "fill 13 64 -5 13 69 5 blue_stained_glass",
                                                    "fill 16 64 -5 16 69 5 yellow_concrete",
                                                    "setblock 11 68 0 sea_lantern",
                                                    "fill 25 64 8 42 64 20 white_concrete",
                                                    "fill 32 65 10 32 65 10 blue_stained_glass",
                                                    "fill 30 65 17 31 68 19 glass",
                                                    "fill 32 65 17 33 68 19 blue_stained_glass",
                                                    "setblock 39 66 18 glass_pane[east=true,west=true,north=false,south=false]",
                                                    "fill 40 65 18 41 66 18 water",
                                                    "summon spider 0 65.5 0 {NoAI:1b,NoGravity:1b,PersistenceRequired:1b}"))
                                        server.getCommands()
                                                .performPrefixedCommand(
                                                        server.createCommandSourceStack()
                                                                .withSuppressedOutput()
                                                                .withPermission(4),
                                                        c);
                                if (MODE.equals("normals") || MODE.equals("parallax"))
                                    for (String c :
                                            java.util.List.of(
                                                    "fill 9 64 -12 23 64 -7 yellow_concrete",
                                                    "fill 9 64 -5 23 64 0 orange_concrete"))
                                        server.getCommands()
                                                .performPrefixedCommand(
                                                        server.createCommandSourceStack()
                                                                .withSuppressedOutput()
                                                                .withPermission(4),
                                                        c);
                            },
                            server);
            transition = now;
            return;
        }
        if (!setup.isDone()) return;
        setup.join();
        if (MODE.equals("pbr-distance") && step == 2) {
            // Keep the readback separate from the presentation screenshot and let
            // the GPU finish the short burst before moving to the next fixture.
            if (CAPTURE_PBR_TURN) {
                mc.player.setYRot(pbrTurnYaw + frames * 0.25F);
                mc.player.yRotO = mc.player.getYRot();
                if (frames == 2) {
                    Files.writeString(
                            mc.gameDirectory.toPath().resolve("radiance-world-capture.request"),
                            scenes[scene][0] + "-motion");
                }
            }
            if (++frames < 24) return;
            if (++scene == scenes.length) finish(mc);
            else step = 0;
            return;
        }
        if (MODE.equals("light-toggle") && lightToggleStep <= 4) {
            lightToggle(mc, now);
            return;
        }
        if (MODE.equals("media")) MediumContactFixture.select(scenes[scene][0]);
        if (MODE.equals("media") && !RESULT.containsKey("productionFluid")) {
            if (!mc.level.getFluidState(new net.minecraft.core.BlockPos(2, 68, 2)).isSource())
                return;
            var plain = mc.level.getBlockState(new net.minecraft.core.BlockPos(31, 66, 18));
            var coloured = mc.level.getBlockState(new net.minecraft.core.BlockPos(32, 66, 18));
            if (!plain.is(net.minecraft.world.level.block.Blocks.GLASS)
                    || !coloured.is(net.minecraft.world.level.block.Blocks.BLUE_STAINED_GLASS))
                return;
            var fluidContact = new net.minecraft.core.BlockPos(6, 67, 0);
            if (!RESULT.containsKey("fluidContactClientFirstObserved"))
                RESULT.put(
                        "fluidContactClientFirstObserved",
                        FluidBoundaryProbe.contactFixtureState(mc, fluidContact));
            // The north neighbor is in the adjacent z=-1 chunk. Server setup
            // completion does not guarantee its block updates reached the client.
            if (!FluidBoundaryProbe.contactFixtureReady(mc, fluidContact)) return;
            RESULT.put(
                    "fluidContactClientReady",
                    FluidBoundaryProbe.contactFixtureState(mc, fluidContact));
            RESULT.put(
                    "productionFluid",
                    FluidBoundaryProbe.capture(mc, new net.minecraft.core.BlockPos(2, 68, 2)));
            RESULT.put(
                    "productionFluidContact", FluidBoundaryProbe.captureContact(mc, fluidContact));
            var plainLayer =
                    net.minecraft.client.renderer.ItemBlockRenderTypes.getChunkRenderType(plain);
            var colouredLayer =
                    net.minecraft.client.renderer.ItemBlockRenderTypes.getChunkRenderType(coloured);
            if (plainLayer == colouredLayer)
                throw new AssertionError("Contact fixture must cross actual source render layers");
            RESULT.put(
                    "productionCrossLayer",
                    Map.of(
                            "plain",
                            plain.toString(),
                            "coloured",
                            coloured.toString(),
                            "plainLayer",
                            plainLayer.toString(),
                            "colouredLayer",
                            colouredLayer.toString()));
        }
        if (step == 0) {
            String name = scenes[scene][0];
            if (name.startsWith("fixed-")) tone(name.equals("fixed-aces") ? "aces" : "pbr_neutral");
            else if (!savedTone.isEmpty()) restoreTone();
            for (int i = 1; i < scenes[scene].length; i++) command(mc, scenes[scene][i]);
            transition = now;
            frames = 0;
            step = 1;
            return;
        }
        if ((scenes[scene][0].equals("hand") || scenes[scene][0].equals("held"))
                && !mc.player.getAbilities().flying) {
            mc.player.getAbilities().flying = true;
            mc.player.onUpdateAbilities();
        }
        if (scenes[scene][0].equals("ink")
                && now - transition > 3_500_000_000L
                && now - inkSpawn > 500_000_000L) {
            inkSpawn = now;
            for (int i = 0; i < 12; i++)
                mc.level.addParticle(
                        net.minecraft.core.particles.ParticleTypes.GLOW_SQUID_INK,
                        -4.5 + i * .025,
                        66,
                        -1,
                        0,
                        0,
                        0);
        }
        if (now - transition < 4_000_000_000L) return;
        if (++frames == 22
                && MODE.equals("media")
                && scenes[scene][0].equals("pane-camera-inside")
                && Boolean.getBoolean("radiance.audit.paneCapture")) {
            Files.writeString(
                    mc.gameDirectory.toPath().resolve("radiance-world-capture.request"),
                    "pane-camera-inside",
                    java.nio.file.StandardOpenOption.CREATE_NEW);
        }
        if (frames < 45) return;
        if (MODE.equals("parallax")
                && scenes[scene][0].equals("weather-rain")
                && mc.level.getRainLevel(1.0F) < 0.95F) return;
        if (MODE.equals("parallax")
                && scenes[scene][0].equals("held")
                && !mc.player
                        .getMainHandItem()
                        .is(net.minecraft.world.item.Items.YELLOW_CONCRETE)) {
            throw new AssertionError("Parallax fixture did not equip the intended material");
        }
        if (MODE.equals("parallax") && scenes[scene][0].startsWith("relief-lamp-")) {
            boolean right = scenes[scene][0].endsWith("-right");
            var glass = net.minecraft.world.level.block.Blocks.LIME_STAINED_GLASS;
            var lamp = net.minecraft.world.level.block.Blocks.SEA_LANTERN;
            if (!mc.level.getBlockState(new BlockPos(-19, 67, 0)).is(glass)
                    || !mc.level.getBlockState(new BlockPos(right ? -20 : -17, 67, 5)).is(lamp)
                    || mc.level.getBlockState(new BlockPos(right ? -17 : -20, 67, 5)).is(lamp))
                throw new AssertionError("Unexpected glass or rear lamp placement");
        }
        if (MODE.equals("media")) {
            var camera = mc.gameRenderer.getMainCamera();
            var position = camera.getPosition();
            var cameraState =
                    mc.level.getBlockState(net.minecraft.core.BlockPos.containing(position));
            String name = scenes[scene][0];
            if ((name.startsWith("water-exit")
                            || name.startsWith("water-camera")
                            || name.startsWith("water-glass"))
                    && camera.getFluidInCamera()
                            != net.minecraft.world.level.material.FogType.WATER)
                throw new AssertionError("Medium camera not actually submerged: " + name);
            if (name.equals("glass-camera-opaque")
                    && !cameraState.is(net.minecraft.world.level.block.Blocks.RED_STAINED_GLASS))
                throw new AssertionError("Medium camera not actually inside coloured glass");
            boolean hint = com.radiance.adapter.vanilla.CameraMediumHint.needed(mc, position);
            if ((name.equals("pane-camera-air") && hint)
                    || ((name.equals("pane-camera-inside") || name.equals("glass-camera-opaque"))
                            && !hint))
                throw new AssertionError(
                        "Camera medium admission disagrees with baked geometry: " + name);
            RESULT.put(
                    name + "-camera",
                    Map.of(
                            "position",
                            java.util.List.of(position.x, position.y, position.z),
                            "block",
                            net.minecraft.core.registries.BuiltInRegistries.BLOCK
                                    .getKey(cameraState.getBlock())
                                    .toString(),
                            "fluid",
                            camera.getFluidInCamera().name(),
                            "mediumProbe",
                            hint));
        }
        if (MODE.equals("contact-faces")) {
            var slab = mc.level.getBlockState(CONTACT_SLAB);
            var neighbour = mc.level.getBlockState(CONTACT_SLAB.north());
            var gap = mc.level.getBlockState(CONTACT_SLAB.north(2));
            var expected =
                    switch (scene) {
                        case 1 -> Blocks.GLASS;
                        case 3, 4, 5 -> Blocks.LIME_STAINED_GLASS;
                        default -> Blocks.AIR;
                    };
            if (!slab.is(Blocks.WARPED_SLAB)
                    || !neighbour.is(expected)
                    || !gap.is(scene == 2 ? Blocks.LIME_STAINED_GLASS : Blocks.AIR)) return;
            var model = mc.getBlockRenderer().getBlockModel(slab);
            RESULT.put(
                    scenes[scene][0] + "-source",
                    Map.of(
                            "northFaceVisible",
                            Block.shouldRenderFace(
                                    slab,
                                    mc.level,
                                    CONTACT_SLAB,
                                    Direction.NORTH,
                                    CONTACT_SLAB.north()),
                            "northFaceQuads",
                            model.getQuads(
                                            slab,
                                            Direction.NORTH,
                                            RandomSource.create(0),
                                            ModelData.EMPTY,
                                            RenderType.solid())
                                    .size(),
                            "contact",
                            neighbour.toString(),
                            "acrossSection",
                            (CONTACT_SLAB.getZ() >> 4) != (CONTACT_SLAB.north().getZ() >> 4),
                            "gapControl",
                            gap.toString()));
        }
        EntityTakeoverProbe.screenshot(mc, scenes[scene][0] + ".png");
        RESULT.put(
                scenes[scene][0],
                Map.of("frames", frames, "dimension", mc.level.dimension().location().toString()));
        if (MODE.equals("pbr-distance")
                && (scenes[scene][0].equals("iron-far") || scenes[scene][0].equals("bars-far"))) {
            pbrTurnYaw = mc.player.getYRot();
            if (!CAPTURE_PBR_TURN) {
                Files.writeString(
                        mc.gameDirectory.toPath().resolve("radiance-world-capture.request"),
                        scenes[scene][0]);
            }
            step = 2;
            frames = 0;
            return;
        }
        if (++scene == scenes.length) {
            if (!MODE.equals("media") || !CHECK_RECONSTRUCTION_SWITCH) finish(mc);
        } else step = 0;
    }

    private static boolean reconstructionSwitch(Minecraft mc, long now) throws java.io.IOException {
        if (switchRoute == RECONSTRUCTION_SEQUENCE.length) return true;
        Presets route = RECONSTRUCTION_SEQUENCE[switchRoute];
        if (switchStep == 0) {
            if (!Pipeline.isPresetAvailable(route.key)) {
                throw new AssertionError("reconstruction unavailable: " + route.name);
            }
            switchStarted = now;
            Pipeline.switchToPresetMode(route.key);
            switchStep = 1;
            return false;
        }
        if (now - switchStarted > 60_000_000_000L)
            throw new AssertionError("reconstruction transition timed out: " + route.name);
        if (Pipeline.isNativeRebuildActive()
                || mc.getOverlay() != null
                || mc.level == null
                || mc.player == null
                || ++switchFrames < 30) return false;
        if (!route.key.equals(Pipeline.getActivePreset()))
            throw new AssertionError("reconstruction fell back from " + route.name);
        var window = mc.getWindow();
        int width = 1600 + switchRoute * 96;
        int height = 900 + switchRoute * 54;
        if (switchStep == 1) {
            RESULT.put(route.name + "-switchMillis", (now - switchStarted) / 1_000_000.0);
            EntityTakeoverProbe.screenshot(mc, route.name + "-switched.png");
            command(mc, "tp @a " + (36 + switchRoute) + ".5 65 15 facing 40.5 67.5 15.5");
            command(mc, "setblock 40 67 15 blue_stained_glass");
            org.lwjgl.glfw.GLFW.glfwSetWindowSize(window.getWindow(), width, height);
            switchStep = 2;
            switchFrames = 0;
            return false;
        }
        if (window.getWidth() != width || window.getHeight() != height) return false;
        Path capture = mc.gameDirectory.toPath().resolve("radiance-world-capture.request");
        if (switchStep == 2) {
            if (Math.abs(mc.player.getX() - (36.5 + switchRoute)) > 0.5
                    || !mc.level
                            .getBlockState(SWITCH_FIXTURE_BLOCK)
                            .is(Blocks.BLUE_STAINED_GLASS)) {
                return false;
            }
            EntityTakeoverProbe.screenshot(mc, route.name + "-resized-edited.png");
            if (Boolean.getBoolean("radiance.audit.capture")) {
                Files.writeString(capture, route.name);
            }
            switchStep = 3;
            return false;
        }
        if (switchStep == 3) {
            if (Files.exists(capture)) return false;
            command(mc, "setblock 40 67 15 air");
            switchReload = mc.reloadResourcePacks();
            switchStep = 4;
            switchFrames = 0;
            return false;
        }
        if (!switchReload.isDone() || !mc.level.isEmptyBlock(SWITCH_FIXTURE_BLOCK)) return false;
        switchReload.join();
        EntityTakeoverProbe.screenshot(mc, route.name + "-reloaded.png");
        RESULT.put(
                route.name + "-lifecycle",
                Map.of("width", mc.getWindow().getWidth(), "height", mc.getWindow().getHeight()));
        ++switchRoute;
        switchStep = 0;
        switchFrames = 0;
        return false;
    }

    private static void observeLoopback(Minecraft mc, long now)
            throws ReflectiveOperationException {
        boolean rejoined = LOOPBACK_VISIT.equals("rejoin");
        if (!rejoined && !LOOPBACK_VISIT.equals("first"))
            throw new IllegalArgumentException("Unknown loopback visit");
        if (step >= (rejoined ? 2 : 3) || now < nextLoopbackSample) return;
        if (ready == 0) ready = now;
        if (now - ready > 90_000_000_000L)
            throw new IllegalStateException("Loopback world did not acknowledge update " + step);
        nextLoopbackSample = now + 250_000_000L;
        BlockPos lampPos = rejoined ? LOOPBACK_LAMP.west() : LOOPBACK_LAMP;
        boolean loaded = mc.level.hasChunkAt(lampPos) && mc.level.hasChunkAt(LOOPBACK_GLASS);
        var lamp = mc.level.getBlockState(lampPos);
        var glass = mc.level.getBlockState(LOOPBACK_GLASS);
        boolean hasLamp = step == 1;
        boolean hasGlass = rejoined || step != 0;
        int light = mc.level.getBrightness(LightLayer.BLOCK, lampPos);
        Properties queues = new Properties();
        if (now >= nextLoopbackReport) {
            nextLoopbackReport = now + 5_000_000_000L;
            BenchmarkChunkState.capture(queues);
            com.mojang.logging.LogUtils.getLogger()
                    .info(
                            "R211_LOOPBACK_SAMPLE visit={} step={} loaded={} lamp={} glass={} blockLight={} queues={}",
                            LOOPBACK_VISIT,
                            step,
                            loaded,
                            lamp,
                            glass,
                            light,
                            queues);
        }
        if (!loaded) return;
        if (!(hasLamp ? lamp.is(Blocks.GLOWSTONE) : lamp.isAir())
                || !(hasGlass ? glass.is(Blocks.CYAN_STAINED_GLASS) : glass.isAir())) return;
        boolean lampCollision = !lamp.getCollisionShape(mc.level, lampPos).isEmpty();
        boolean glassCollision = !glass.getCollisionShape(mc.level, LOOPBACK_GLASS).isEmpty();
        if (light != (hasLamp ? 15 : 0) || lampCollision != hasLamp || glassCollision != hasGlass)
            return;
        if (queues.isEmpty()) BenchmarkChunkState.capture(queues);
        if (!CityFrameComparisonProbe.quiet(queues)) return;
        com.mojang.logging.LogUtils.getLogger()
                .info(
                        "R211_LOOPBACK visit={} step={} blockLight={} lampCollision={} glassCollision={} queues={}",
                        LOOPBACK_VISIT,
                        step++,
                        light,
                        lampCollision,
                        glassCollision,
                        queues);
    }

    private static void lightToggle(Minecraft mc, long now) throws Exception {
        if (lightToggleReturning) {
            if (step == 2 && mc.getOverlay() == null) {
                if (++frames < 45) return;
                step = 3;
                frames = 0;
                mc.level.disconnect();
                mc.disconnect(
                        new net.minecraft.client.gui.screens.GenericMessageScreen(
                                net.minecraft.network.chat.Component.translatable(
                                        "menu.savingLevel")));
                mc.setScreen(new TitleScreen());
                return;
            }
            if (step != 4 || mc.player == null || mc.getOverlay() != null) return;
            if (++frames < 45) return;
            String stats = com.radiance.client.proxy.world.ChunkProxy.performanceSnapshotNative();
            var lights = java.util.regex.Pattern.compile("sampleable_lights=(\\d+)").matcher(stats);
            if (!lights.find() || Long.parseLong(lights.group(1)) == 0) {
                if (frames < 400) return;
                throw new AssertionError(
                        "Chunk lights did not republish after reopening the world");
            }
            RESULT.put("light-toggle-reentered", Long.parseLong(lights.group(1)));
            EntityTakeoverProbe.screenshot(mc, "light-toggle-reentered.png");
            com.radiance.client.option.Options.setCollectChunkEmission(false, true);
            lightToggleReturning = false;
            step = 0;
            transition = now;
            frames = 0;
            lightToggleStep = 5;
            return;
        }
        if (ready == 0) {
            ready = now;
            transition = now;
            for (int i = 1; i < LIGHTS[0].length; i++) command(mc, LIGHTS[0][i]);
        }
        if (lightToggleCaptured) {
            lightToggleCaptured = false;
            boolean enabled = (lightToggleStep++ & 1) == 0;
            if (lightToggleStep == 5) {
                RESULT.put("lightToggleCycles", 2);
                lightToggleStep = 4;
                lightToggleReturning = true;
                frames = 0;
                com.radiance.client.option.Options.setCollectChunkEmission(true, true);
                step = 2;
                return;
            }
            transition = now;
            frames = 0;
            com.radiance.client.option.Options.setCollectChunkEmission(enabled, true);
            if (lightToggleStep == 3) {
                for (int i = 1; i < LIGHTS[1].length; i++) command(mc, LIGHTS[1][i]);
                command(mc, "tp @a 1 67 0 facing 2.5 67.5 -5.5");
            }
            return;
        }
        if (++frames < 45) return;
        if (now - transition < 4_000_000_000L) return;
        boolean currentlyEnabled = (lightToggleStep & 1) != 0;
        String stats = com.radiance.client.proxy.world.ChunkProxy.performanceSnapshotNative();
        var lights = java.util.regex.Pattern.compile("sampleable_lights=(\\d+)").matcher(stats);
        if (!lights.find()) throw new AssertionError("Chunk light counters unavailable");
        long sampleableLights = Long.parseLong(lights.group(1));
        if (currentlyEnabled != (sampleableLights > 0)) {
            if (now - transition < 20_000_000_000L) return;
            throw new AssertionError("Unexpected sampleable light count: " + sampleableLights);
        }
        var defaultPack =
                com.radiance.client.pipeline.Pipeline.getAvailableShaderPacks().stream()
                        .filter(pack -> pack.relativePath().endsWith("/default.zip"))
                        .findFirst()
                        .orElseThrow();
        if (!com.radiance.client.pipeline.Pipeline.isShaderPackActive(defaultPack))
            throw new AssertionError("Light toggle lost the Default algorithm selection");
        transition = now;
        RESULT.put(
                "light-toggle-" + lightToggleStep,
                Map.of("enabled", currentlyEnabled, "lights", sampleableLights));
        EntityTakeoverProbe.screenshot(mc, "light-toggle-" + lightToggleStep + ".png");
        lightToggleCaptured = true;
    }

    private static void depthFixture(Minecraft mc, long now) throws Exception {
        boolean refract = MODE.equals("deep-refraction");
        if (setup == null) {
            var server = java.util.Objects.requireNonNull(mc.getSingleplayerServer());
            setup =
                    java.util.concurrent.CompletableFuture.runAsync(
                            () -> {
                                var source =
                                        server.createCommandSourceStack()
                                                .withSuppressedOutput()
                                                .withPermission(4);
                                var commands = server.getCommands();
                                commands.performPrefixedCommand(source, "gamemode spectator @a");
                                commands.performPrefixedCommand(
                                        source, "gamerule doDaylightCycle false");
                                commands.performPrefixedCommand(source, "time set noon");
                                commands.performPrefixedCommand(source, "weather clear");
                                commands.performPrefixedCommand(source, "fill 0 -63 0 8 205 8 air");
                                if (refract) {
                                    for (int y = -60; y < 196; y++) {
                                        String block =
                                                (y & 1) == 0
                                                        ? "yellow_stained_glass"
                                                        : "lime_stained_glass";
                                        commands.performPrefixedCommand(
                                                source,
                                                "fill 2 " + y + " 2 5 " + y + " 5 " + block);
                                    }
                                    commands.performPrefixedCommand(
                                            source, "fill 2 196 2 5 196 5 sea_lantern");
                                    commands.performPrefixedCommand(
                                            source, "tp @a 4 -62.5 4 0 -90");
                                } else {
                                    commands.performPrefixedCommand(
                                            source, "fill 2 -60 2 2 160 5 iron_block");
                                    commands.performPrefixedCommand(
                                            source, "fill 4 -60 2 4 160 5 iron_block");
                                    commands.performPrefixedCommand(
                                            source, "fill 3 161 2 3 161 5 sea_lantern");
                                    commands.performPrefixedCommand(
                                            source, "tp @a 3.5 -61 4 -90 -45");
                                }
                            },
                            server);
            transition = now;
            return;
        }
        if (!setup.isDone()) return;
        setup.join();
        var terminal = new net.minecraft.core.BlockPos(refract ? 4 : 3, refract ? 196 : 161, 4);
        if (!mc.level.getBlockState(terminal).is(net.minecraft.world.level.block.Blocks.SEA_LANTERN)
                || now - transition < 6_000_000_000L
                || ++frames < 120) return;
        if (DEEP_BASELINE && !deepProfileReady(mc, now)) return;
        RESULT.put("terminal", terminal.toString());
        EntityTakeoverProbe.screenshot(mc, MODE + ".png");
        finish(mc);
    }

    private static boolean deepProfileReady(Minecraft mc, long now) throws Exception {
        if (!deepProfileStarted) {
            if (now < nextDeepQueueCheck) return false;
            nextDeepQueueCheck = now + 1_000_000_000L;
            Properties queues = new Properties();
            BenchmarkChunkState.capture(queues);
            if (!CityFrameComparisonProbe.quiet(queues)) return false;
            if (mc.options.renderDistance().get() != 32)
                throw new IllegalStateException("The deep baseline requires 32 chunks");
            EffectiveRenderSettings.checkpoint(mc, "deep-baseline");
            if (FrameProfiler.request(8, MODE, ProfileMode.TIMED) != 1)
                throw new IllegalStateException("Could not start the deep baseline profile");
            deepProfileStarted = true;
            return false;
        }
        if (FrameProfiler.requested()) return false;
        try (var profiles =
                Files.list(Path.of(System.getProperty("validation.result"), "profiles"))) {
            return profiles.anyMatch(path -> Files.isRegularFile(path.resolve("STATUS.txt")));
        }
    }

    private static void tone(String method) {
        for (var module : com.radiance.client.pipeline.Pipeline.INSTANCE.getModules()) {
            if (module.attributeConfigs == null) continue;
            for (var attribute : module.attributeConfigs) {
                String name = attribute.name;
                if (!name.startsWith("render_pipeline.module.tone_mapping.attribute.")) continue;
                savedTone.putIfAbsent(name, attribute.value);
                if (name.endsWith("enable_auto_exposure"))
                    attribute.value = "render_pipeline.false";
                else if (name.endsWith("manual_exposure")) attribute.value = "1.0";
                else if (name.endsWith("method")) attribute.value = name + "." + method;
            }
        }
        com.radiance.client.pipeline.Pipeline.build();
    }

    private static void restoreTone() {
        for (var module : com.radiance.client.pipeline.Pipeline.INSTANCE.getModules())
            if (module.attributeConfigs != null)
                for (var attribute : module.attributeConfigs)
                    if (savedTone.containsKey(attribute.name))
                        attribute.value = savedTone.get(attribute.name);
        savedTone.clear();
        com.radiance.client.pipeline.Pipeline.build();
    }

    static void command(Minecraft mc, String command) {
        var server = java.util.Objects.requireNonNull(mc.getSingleplayerServer());
        server.execute(
                () ->
                        server.getCommands()
                                .performPrefixedCommand(
                                        server.createCommandSourceStack()
                                                .withSuppressedOutput()
                                                .withPermission(4),
                                        command));
    }

    private static boolean serverQuiescent(Minecraft mc) {
        var server = mc.getSingleplayerServer();
        if (server == null) return true;
        long now = System.nanoTime();
        if (quiesceStarted == 0L) {
            quiesceStarted = now;
            nextDrainReport = now + 5_000_000_000L;
        }
        if (now < nextQuiesceCheck) return false;
        nextQuiesceCheck = now + 100_000_000L;
        boolean report = now >= nextDrainReport;
        if (report) nextDrainReport = now + 30_000_000_000L;
        // Keep ticking until generation releases its claims. Forcing ticket removal or
        // cancelling tasks here can make shutdown reschedule the same unload indefinitely.
        int tick =
                server.submit(
                                () -> {
                                    for (var level : server.getAllLevels()) {
                                        var source = level.getChunkSource();
                                        int pending = source.getPendingTasksCount();
                                        if (pending > 0 || !readyToSave(source.chunkMap, report)) {
                                            if (report)
                                                com.mojang.logging.LogUtils.getLogger()
                                                        .info(
                                                                "WORLD_MATERIALS waiting for save {} pendingTasks={} waitingForChunks={}",
                                                                level.dimension().location(),
                                                                pending,
                                                                pending == 0);
                                            return -1;
                                        }
                                    }
                                    return server.getTickCount();
                                })
                        .join();
        if (tick < 0 || idleServerTick < 0) {
            idleServerTick = tick;
            return false;
        }
        if (tick == idleServerTick && !server.isPaused()) return false;
        RESULT.put("serverDrainMillis", (now - quiesceStarted) / 1_000_000.0);
        return true;
    }

    private static boolean readyToSave(net.minecraft.server.level.ChunkMap chunks, boolean report) {
        // Both maps can hold chunks with pending generation. Only inspect them on the server
        // thread.
        try {
            for (String name : new String[] {"updatingChunkMap", "pendingUnloads"}) {
                var field = net.minecraft.server.level.ChunkMap.class.getDeclaredField(name);
                field.setAccessible(true);
                var holders = (Map<?, ?>) field.get(chunks);
                for (Object value : holders.values()) {
                    var holder = (net.minecraft.server.level.ChunkHolder) value;
                    if (!holder.isReadyForSaving()) {
                        if (report)
                            com.mojang.logging.LogUtils.getLogger()
                                    .info(
                                            "WORLD_MATERIALS waiting for {} {}",
                                            name,
                                            holder.getPos());
                        return false;
                    }
                }
            }
        } catch (ReflectiveOperationException failure) {
            throw new IllegalStateException("Cannot verify server chunk save readiness", failure);
        }
        return true;
    }

    static void finish(Minecraft mc) {
        if (!NativeSceneReplayProbe.ready() || !serverQuiescent(mc)) {
            snapshotPending = true;
            return;
        }
        if (MODE.equals("media")) MediumContactFixture.close();
        done = true;
        RESULT.put("mode", MODE);
        RESULT.put(
                "viewport",
                Map.of("width", mc.getWindow().getWidth(), "height", mc.getWindow().getHeight()));
        RESULT.put("maximumObservedFrameGapMillis", maximumGap / 1_000_000.0);
        RESULT.put("passed", !RESULT.containsKey("failure"));
        try {
            Path destination =
                    Path.of(System.getProperty("validation.result"), "world-materials.json");
            Files.createDirectories(destination.getParent());
            Files.writeString(
                    destination,
                    new GsonBuilder().setPrettyPrinting().create().toJson(RESULT) + "\n");
            // Also written at exit; a client that never finishes stopping still leaves this one.
            Files.writeString(
                    destination.resolveSibling("block-entity-rest.json"),
                    new GsonBuilder()
                                    .create()
                                    .toJson(
                                            java.util.Map.of(
                                                    "layout",
                                                    "sections,restingMembers,restingInstances,skippedMembersLastFrame,pollsPassed,pollsFailed,eventWakes,membersRested,sectionReleases",
                                                    "counters",
                                                    com.radiance.api.render.BlockEntityPublications
                                                            .restCounters(),
                                                    "blockers",
                                                    com.radiance.api.render.BlockEntityPublications
                                                            .restBlockers(),
                                                    "pollCaught",
                                                    com.radiance.api.render.BlockEntityPublications
                                                            .restMisses()))
                            + "\n");
        } catch (java.io.IOException failure) {
            throw new java.io.UncheckedIOException(failure);
        }
        com.mojang.logging.LogUtils.getLogger().info("WORLD_MATERIALS complete {}", MODE);
        mc.stop();
    }
}
