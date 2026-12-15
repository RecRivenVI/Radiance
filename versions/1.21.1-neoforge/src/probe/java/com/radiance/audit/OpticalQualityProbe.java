package com.radiance.audit;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Properties;
import net.minecraft.client.Minecraft;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.phys.Vec3;

/** Identical textured bays behind an opening, clear and tinted glass, plus a coverage control. */
final class OpticalQualityProbe {
    private record View(String name, double x, double z, int fov) {}

    private record Pose(double x, double z, float yaw) {}

    private static final View[] VIEWS = {
        new View("tint", 0.5, 0.5, 70),
        new View("strafe", 0.5, 0.5, 70),
        new View("clear", -19.5, 0.5, 70),
        new View("open", 20.5, 0.5, 70),
        new View("far", 0.5, -55.5, 70),
        new View("zoom", 0.5, 0.5, 30),
        new View("alpha", 20.5, 0.5, 70),
        new View("alpha-zoom", 20.5, 0.5, 30),
        new View("alpha-stack", 20.5, 0.5, 30)
    };
    private static final Map<String, Pose> SHOTS = new LinkedHashMap<>();
    private static long start;
    private static int view;
    private static int frames;
    private static boolean positioned;
    private static long warmupStart;
    private static long nextSample;

    private OpticalQualityProbe() {}

    static boolean city(Minecraft mc, Map<String, Object> result, long now)
            throws IOException, ReflectiveOperationException {
        if (start == 0) {
            if (!Files.isRegularFile(mc.gameDirectory.toPath().resolve(".radiance-optical-city"))) {
                throw new IOException("Missing isolated optical city");
            }
            start = now;
            mc.options.hideGui = true;
            mc.options.fov().set(70);
            DrawingCensusProbe.command(mc, "gamemode spectator @a");
            DrawingCensusProbe.command(mc, "gamerule doDaylightCycle false");
            DrawingCensusProbe.command(mc, "time set noon");
            DrawingCensusProbe.command(mc, "weather clear");
            DrawingCensusProbe.command(mc, "tp @a -38.5 115 235.5 180 0");
            return false;
        }
        if (now - start > 150_000_000_000L) throw new IOException("Glass wall did not stabilize");
        if (frames == 0) {
            if (mc.player.position().distanceToSqr(-38.5, 115, 235.5) > .01 || now < nextSample)
                return false;
            nextSample = now + 500_000_000L;
            var state = new Properties();
            BenchmarkChunkState.capture(state);
            result.put("cityLastSample", state);
            if (!state.getProperty("chunk.native", "").contains("build_input_count=")) {
                throw new IOException("Missing native chunk counters for the glass wall");
            }
            if (!CityFrameComparisonProbe.quiet(state)
                    || !BenchmarkChunkState.noNativeWork(state)) {
                warmupStart = 0;
                return false;
            }
            if (warmupStart == 0) warmupStart = now;
            if (now - warmupStart < 2_000_000_000L || now - start < 15_000_000_000L) return false;
            result.put("cityReady", result.remove("cityLastSample"));
        }
        if (frames == 180) mc.options.fov().set(30);
        float yaw = 180 + Math.clamp(frames - 350, 0, 48) * .125f;
        mc.player.setYRot(yaw);
        mc.player.setXRot(0);
        mc.player.setOldPosAndRot();
        if (frames == 160
                || frames == 330
                || frames == 404
                || frames == 510
                || (frames >= 350 && frames <= 398 && (frames - 350) % 6 == 0)) {
            String name = "city-" + frames + ".png";
            EntityTakeoverProbe.screenshot(mc, name);
            SHOTS.put(name, new Pose(mc.player.getX(), mc.player.getZ(), yaw));
        }
        if (++frames < 530) return false;
        result.put("opticalShots", SHOTS);
        return true;
    }

    static void setup(Minecraft mc) {
        DrawingCensusProbe.command(mc, "gamerule doDaylightCycle false");
        DrawingCensusProbe.command(mc, "gamerule doMobSpawning false");
        DrawingCensusProbe.command(mc, "time set noon");
        DrawingCensusProbe.command(mc, "weather clear");
        DrawingCensusProbe.command(mc, "gamemode spectator @a");
        DrawingCensusProbe.command(mc, "forceload add -48 -80 47 79");
        DrawingCensusProbe.command(mc, "fill -48 77 43 47 77 68 smooth_stone");
        DrawingCensusProbe.command(mc, "fill -48 78 64 47 118 64 white_concrete");
        DrawingCensusProbe.command(mc, "fill -48 78 -75 47 118 -75 light_gray_concrete");
        for (int x = -48; x <= 44; x += 4) {
            DrawingCensusProbe.command(mc, "fill " + x + " 78 63 " + x + " 118 63 black_concrete");
            DrawingCensusProbe.command(
                    mc, "fill " + (x + 1) + " 78 63 " + (x + 2) + " 118 63 bookshelf");
            DrawingCensusProbe.command(
                    mc, "fill " + x + " 78 -74 " + (x + 1) + " 118 -74 black_concrete");
        }
        for (int y = 78; y <= 118; y += 5) {
            DrawingCensusProbe.command(mc, "fill -48 " + y + " 62 47 " + y + " 64 quartz_bricks");
            DrawingCensusProbe.command(mc, "fill -48 " + y + " -74 47 " + y + " -74 sea_lantern");
        }
        DrawingCensusProbe.command(mc, "fill -30 78 48 -11 118 48 glass");
        DrawingCensusProbe.command(mc, "fill -10 78 48 9 118 48 light_blue_stained_glass");
        DrawingCensusProbe.command(mc, "fill 30 78 48 47 118 48 blue_stained_glass");
        DrawingCensusProbe.command(mc, "fill 30 78 51 47 118 51 orange_stained_glass");
        for (int x = -30; x <= 30; x += 20) {
            DrawingCensusProbe.command(mc, "fill " + x + " 78 47 " + x + " 118 47 deepslate_tiles");
        }
    }

    private static void capture(Path dir, String label) throws IOException {
        Path request = dir.resolve("radiance-world-capture.request");
        if (Files.exists(request)) throw new IOException("World capture request was not consumed");
        Files.writeString(request, label);
    }

    static boolean poll(Minecraft mc, Map<String, Object> result, boolean coverageOnly)
            throws IOException {
        Path dir = mc.gameDirectory.toPath();
        if (start == 0) {
            if (!Files.isRegularFile(dir.resolve(".radiance-takeover-stages"))) {
                throw new IllegalStateException("Optical fixture requires an owned test instance");
            }
            start = System.nanoTime();
            if (coverageOnly) view = VIEWS.length - 3;
            setup(mc);
            mc.options.hideGui = true;
            return false;
        }
        if (System.nanoTime() - start > 240_000_000_000L) {
            throw new IllegalStateException(
                    "Optical fixture timed out at view " + view + ", frame " + frames);
        }
        if (!mc.level.getBlockState(new BlockPos(0, 96, 48)).is(Blocks.LIGHT_BLUE_STAINED_GLASS)
                || !mc.level.getBlockState(new BlockPos(-20, 96, 48)).is(Blocks.GLASS)
                || !mc.level.getBlockState(new BlockPos(1, 96, 63)).is(Blocks.BOOKSHELF)
                || !mc.level.getBlockState(new BlockPos(0, 98, -74)).is(Blocks.SEA_LANTERN)
                || !mc.level
                        .getBlockState(new BlockPos(30, 96, 51))
                        .is(Blocks.ORANGE_STAINED_GLASS)) {
            return false;
        }
        View v = VIEWS[view];
        if (!positioned) {
            if (v.name.equals("alpha")) MediumContactFixture.select("coverage");
            if (v.name.equals("alpha-stack")) MediumContactFixture.select("coverage-stack");
            mc.options.fov().set(v.fov);
            DrawingCensusProbe.command(mc, "tp @a " + v.x + " 95 " + v.z + " 0 0");
            positioned = true;
            return false;
        }
        if (frames == 0 && mc.player.position().distanceToSqr(v.x, 95, v.z) > 1e-5) return false;
        boolean sweep = view == 0;
        if ((sweep || (coverageOnly && v.name.equals("alpha"))) && frames == 0) {
            if (warmupStart == 0) warmupStart = System.nanoTime();
            if (System.nanoTime() - warmupStart < 12_000_000_000L) return false;
        }
        boolean strafe = v.name.equals("strafe");
        boolean turn =
                v.name.equals("alpha-zoom") && Boolean.getBoolean("radiance.audit.coverageTurn");
        double x = v.x + (strafe ? Math.clamp(frames - 120, 0, 40) * 0.125 : 0);
        float yaw = sweep ? Math.clamp(frames - 240, 0, 32) * 0.125f : 0;
        if (turn) yaw = Math.max(0, 16 - Math.abs(frames - 184)) * .125f;
        mc.player.setDeltaMovement(Vec3.ZERO);
        if (strafe) mc.player.setPos(x, 95, v.z);
        mc.player.setYRot(yaw);
        mc.player.setXRot(0);
        mc.player.setOldPosAndRot();
        if (Boolean.getBoolean("radiance.audit.capture")) {
            if (sweep
                    && (frames == 156
                            || frames == 172
                            || frames == 188
                            || frames == 204
                            || frames == 251)) {
                capture(dir, frames == 251 ? "turn" : "static-" + frames);
            } else if (frames == 128
                    && (strafe || v.name.equals("far") || v.name.startsWith("alpha"))) {
                capture(dir, v.name);
            } else if (turn && (frames == 173 || frames == 204)) {
                capture(dir, frames == 173 ? "alpha-turn" : "alpha-return");
            }
        }
        if (frames == (sweep ? 230 : 150)
                || (turn && (frames == 181 || frames == 212))
                || (strafe && (frames == 115 || frames == 138 || frames == 163 || frames == 220))
                || (sweep
                        && (frames == 224
                                || frames == 246
                                || frames == 254
                                || frames == 262
                                || frames == 270
                                || frames == 275
                                || frames == 286
                                || frames == 350))) {
            String name = v.name + "-" + frames + ".png";
            EntityTakeoverProbe.screenshot(mc, name);
            SHOTS.put(name, new Pose(x, v.z, yaw));
        }
        if (++frames < (sweep ? 370 : strafe || turn ? 236 : 172)) return false;
        frames = 0;
        positioned = false;
        if (++view != VIEWS.length) return false;
        MediumContactFixture.close();
        result.put("opticalShots", SHOTS);
        result.put(
                "opticalViews",
                coverageOnly
                        ? java.util.Arrays.copyOfRange(VIEWS, VIEWS.length - 3, VIEWS.length)
                        : VIEWS);
        return true;
    }
}
