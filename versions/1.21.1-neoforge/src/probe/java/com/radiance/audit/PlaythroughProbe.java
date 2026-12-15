package com.radiance.audit;

import com.google.gson.Gson;
import com.radiance.client.gui.TranslucencySettingsScreen;
import com.radiance.client.option.Options;
import com.radiance.client.pipeline.Pipeline;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.List;
import java.util.Map;
import java.util.Properties;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.Screenshot;
import net.minecraft.util.Mth;

/** Plays bounded inputs on an owned copy. Each clip has its own warmup and raw frame profile. */
final class PlaythroughProbe {
    enum Action {
        HOLD,
        TURN,
        RUN,
        FLIGHT,
        BUILD,
        BRAWL,
        WIND,
        RELIEF,
        SWITCH_PACK,
        RESTORE_PACK
    }

    record Clip(
            String name,
            Action action,
            int seconds,
            double[] start,
            float[] look,
            boolean hover,
            Boolean parallax,
            Integer settleFrames) {
        Clip {
            if (!name.matches("[a-z0-9-]{1,40}")
                    || action == null
                    || seconds < 3
                    || seconds > 90
                    || start.length != 6
                    || !java.util.Arrays.stream(start).allMatch(Double::isFinite)
                    || Math.abs(start[4]) > 90
                    || start[5] < 30
                    || start[5] > 110)
                throw new IllegalArgumentException("Invalid playthrough clip " + name);
            if (look != null
                    && (look.length != 3
                            || !Float.isFinite(look[0])
                            || !Float.isFinite(look[1])
                            || !Float.isFinite(look[2])
                            || Math.abs(look[1]) > 90
                            || look[2] < 30
                            || look[2] > 110))
                throw new IllegalArgumentException("Invalid camera target " + name);
            if (action == Action.TURN && look == null
                    || hover && action != Action.HOLD && action != Action.TURN)
                throw new IllegalArgumentException(
                        "Missing target or incompatible camera mode: " + name);
            if (settleFrames != null
                    && (action != Action.TURN || settleFrames < 1 || settleFrames > 180))
                throw new IllegalArgumentException("Invalid post-turn capture");
        }
    }

    private enum Stage {
        SETUP,
        POSITION,
        RELOAD,
        REBUILD,
        WARMUP,
        PLAY,
        CAPTURE,
        FINISH
    }

    private static final String PARALLAX =
            "render_pipeline.module.ray_tracing.attribute.enable_parallax";
    private static final Gson JSON = new Gson();
    private static Stage stage = Stage.SETUP;
    private static Clip[] clips;
    private static Clip clip;
    private static int index, warmFrames, settling;
    private static long changed, quietSince, nextSample, started;
    private static CompletableFuture<Void> pending;
    private static List<String> initialPacks, targetPacks;
    private static volatile boolean saved;
    private static Path result;
    private static PlaythroughScene scene;

    private PlaythroughProbe() {}

    static boolean poll(Minecraft mc, long now) throws Exception {
        if (clips == null) {
            Path home = mc.gameDirectory.toPath();
            if (!ExperimentAccess.permitted()
                    || !Files.isRegularFile(home.resolve(".radiance-takeover-stages"))
                    || !mc.isLocalServer()
                    || mc.getSingleplayerServer() == null)
                throw new IllegalStateException("Isolated integrated server required");
            result = Path.of(System.getProperty("validation.result"));
            clips =
                    JSON.fromJson(
                            Files.readString(result.resolve("playthrough.json")), Clip[].class);
            if (clips.length == 0 || clips.length > 12)
                throw new IllegalArgumentException("Unbounded playthrough");
            initialPacks = List.copyOf(mc.getResourcePackRepository().getSelectedIds());
            scene = new PlaythroughScene(mc.getSingleplayerServer(), mc.player.getUUID());
        }
        if (Options.dlssFrameGeneration) throw new IllegalStateException("FG must stay off");
        switch (stage) {
            case SETUP -> {
                if (mc.screen != null || mc.getOverlay() != null) return false;
                clip = clips[index];
                mc.options.hideGui = true;
                mc.options.fov().set((int) clip.start[5]);
                pending = scene.position(clip);
                changed = now;
                stage = Stage.POSITION;
            }
            case POSITION -> {
                if (!pending.isDone()) return false;
                pending.join();
                if (now - changed > 20_000_000_000L)
                    throw new IllegalStateException("Camera failed to arrive: " + clip.name);
                if (mc.player.position().distanceToSqr(clip.start[0], clip.start[1], clip.start[2])
                        > .04) return false;
                if (clip.hover && (!mc.player.isCreative() || !mc.player.getAbilities().flying))
                    return false;
                if (clip.action == Action.SWITCH_PACK || clip.action == Action.RESTORE_PACK) {
                    var repo = mc.getResourcePackRepository();
                    targetPacks =
                            clip.action == Action.RESTORE_PACK ? initialPacks : alternatePacks(mc);
                    repo.setSelected(targetPacks);
                    changed = now;
                    pending = mc.reloadResourcePacks();
                    stage = Stage.RELOAD;
                } else if (clip.parallax != null && clip.parallax != parallax()) {
                    if (index == 0)
                        throw new IllegalStateException(
                                "Set the initial parallax mode in the fixture");
                    mc.setScreen(new TranslucencySettingsScreen(null));
                    var editor = Pipeline.edit();
                    editor.packAttributes().stream()
                                    .filter(x -> x.name.equals(PARALLAX))
                                    .findFirst()
                                    .orElseThrow()
                                    .value =
                            "render_pipeline." + clip.parallax;
                    changed = now;
                    pending = CompletableFuture.runAsync(editor::apply);
                    stage = Stage.REBUILD;
                } else warmup(now);
            }
            case REBUILD -> {
                if (!pending.isDone() || Pipeline.isNativeRebuildActive()) return false;
                pending.join();
                mc.setScreen(null);
                warmup(now);
            }
            case RELOAD -> {
                if (!pending.isDone() || mc.getOverlay() != null) return false;
                pending.join();
                if (!targetPacks.equals(
                        List.copyOf(mc.getResourcePackRepository().getSelectedIds())))
                    throw new IllegalStateException("Pack switch failed: " + clip.name);
                record(mc, "reloaded", Map.of("ms", (now - changed) / 1e6, "packs", targetPacks));
                warmup(now);
            }
            case WARMUP -> {
                warmFrames++;
                if (now < nextSample) return false;
                nextSample = now + 500_000_000L;
                var state = new Properties();
                BenchmarkChunkState.capture(state);
                boolean quiet =
                        CityFrameComparisonProbe.quiet(state)
                                && BenchmarkChunkState.noNativeWork(state);
                if (!quiet) quietSince = 0;
                else if (quietSince == 0) quietSince = now;
                if (warmFrames < 120
                        || now - changed < (index == 0 ? 15_000_000_000L : 3_000_000_000L)
                        || quietSince == 0
                        || now - quietSince < 2_000_000_000L) {
                    if (now - changed > 100_000_000_000L)
                        throw new IllegalStateException("Unsettled: " + state);
                    return false;
                }
                if (index == 0) EffectiveRenderSettings.checkpoint(mc, "play-start");
                boolean relief = parallax();
                if (clip.parallax != null && clip.parallax != relief)
                    throw new IllegalStateException("Parallax mode did not change");
                record(
                        mc,
                        "ready",
                        Map.of(
                                "queues",
                                state,
                                "warmFrames",
                                warmFrames,
                                "ms",
                                (now - changed) / 1e6,
                                "parallax",
                                relief));
                if (FrameProfiler.request(clip.seconds, clip.name) != 1)
                    throw new IllegalStateException("Profile already active");
                started = 0;
                stage = Stage.PLAY;
            }
            case PLAY -> {
                if (FrameProfiler.requested()) {
                    if (started == 0) {
                        started = now;
                        scene.begin(clip.action);
                    }
                    play(mc, (now - started) / 1e9);
                    return false;
                }
                if (started == 0) throw new IllegalStateException("Empty clip");
                if (clip.look != null) aim(mc, clip.action == Action.TURN ? 0 : 1);
                if (clip.action == Action.RUN || clip.action == Action.FLIGHT) {
                    mc.options.keyUp.setDown(false);
                    mc.options.keySprint.setDown(false);
                    mc.options.keyJump.setDown(false);
                }
                pending = scene.finish(clip.action);
                settling = 0;
                changed = now;
                stage = Stage.CAPTURE;
            }
            case CAPTURE -> {
                ++settling;
                if (clip.settleFrames != null) {
                    if (settling < clip.settleFrames) return false;
                    if (settling > clip.settleFrames)
                        throw new IllegalStateException("Missed history sample");
                } else if (now - changed < 300_000_000L) return false;
                if (!pending.isDone()) return false;
                pending.join();
                record(mc, "complete", scene.observation());
                saved = false;
                Screenshot.grab(
                        result.toFile(),
                        clip.name + ".png",
                        mc.getMainRenderTarget(),
                        message -> saved = true);
                stage = Stage.FINISH;
            }
            case FINISH -> {
                if (!saved) return false;
                if (++index < clips.length) stage = Stage.SETUP;
                else {
                    EffectiveRenderSettings.checkpoint(mc, "play-finish");
                    return true;
                }
            }
        }
        return false;
    }

    private static boolean parallax() {
        String mode =
                Pipeline.getRayTracingShaderPackAttributes().stream()
                        .filter(x -> x.name.equals(PARALLAX))
                        .findFirst()
                        .orElseThrow()
                        .value;
        return switch (mode) {
            case "render_pipeline.true" -> true;
            case "render_pipeline.false" -> false;
            default -> throw new IllegalStateException("Unknown parallax mode: " + mode);
        };
    }

    private static void warmup(long now) {
        warmFrames = 0;
        changed = now;
        quietSince = nextSample = 0;
        stage = Stage.WARMUP;
    }

    private static List<String> alternatePacks(Minecraft mc) {
        var replacement = new java.util.ArrayList<>(initialPacks);
        replacement.removeIf(pack -> pack.startsWith("file/"));
        var selected =
                mc.getResourcePackRepository().getAvailableIds().stream()
                        .filter(
                                id ->
                                        id.startsWith("file/RTX-Remix-Materials-")
                                                && id.endsWith(".zip"))
                        .toList();
        if (selected.size() != 1 || initialPacks.contains(selected.getFirst()))
            throw new IllegalStateException("Expected exactly one inactive RTX Remix pack");
        replacement.add(selected.getFirst());
        return List.copyOf(replacement);
    }

    private static void play(Minecraft mc, double seconds) {
        if (clip.action == Action.RUN || clip.action == Action.FLIGHT) {
            mc.options.keyUp.setDown(true);
            mc.options.keySprint.setDown(true);
            if (clip.action == Action.RUN) mc.options.keyJump.setDown(seconds % 2.0 < .18);
        }
        double phase = Math.min(1, seconds / clip.seconds);
        if (clip.look != null) {
            // A turn-and-return recreates the history that a static camera never exercises.
            double t = clip.action == Action.TURN ? .5 - .5 * Math.cos(2 * Math.PI * phase) : phase;
            aim(mc, t);
        }
        if (clip.action == Action.BUILD) scene.build((int) (phase * PlaythroughScene.ROWS));
    }

    private static void aim(Minecraft mc, double t) {
        double[] from = clip.start;
        float[] to = clip.look;
        mc.player.setYRot((float) (from[3] + Mth.wrapDegrees(to[0] - from[3]) * t));
        mc.player.setXRot((float) (from[4] + (to[1] - from[4]) * t));
        mc.player.yRotO = mc.player.getYRot();
        mc.player.xRotO = mc.player.getXRot();
        int fov = (int) Math.round(from[5] + (to[2] - from[5]) * t);
        if (fov != mc.options.fov().get()) mc.options.fov().set(fov);
    }

    private static void record(Minecraft mc, String event, Map<?, ?> details) throws Exception {
        var camera = mc.gameRenderer.getMainCamera();
        var eye = camera.getPosition();
        var row =
                Map.of(
                        "event",
                        event,
                        "name",
                        clip.name,
                        "frame",
                        FrameProfiler.frameToken(),
                        "spectator",
                        mc.player.isSpectator(),
                        "hover",
                        mc.player.isCreative() && mc.player.getAbilities().flying,
                        "epochMs",
                        System.currentTimeMillis(),
                        "details",
                        details,
                        "camera",
                        List.of(
                                eye.x,
                                eye.y,
                                eye.z,
                                camera.getYRot(),
                                camera.getXRot(),
                                mc.options.fov().get()));
        Files.writeString(
                result.resolve("playthrough.jsonl"),
                JSON.toJson(row) + "\n",
                StandardOpenOption.CREATE,
                StandardOpenOption.APPEND);
    }
}
