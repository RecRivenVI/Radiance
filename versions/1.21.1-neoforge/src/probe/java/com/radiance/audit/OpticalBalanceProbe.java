package com.radiance.audit;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Properties;
import net.minecraft.client.Minecraft;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.Blocks;

/** Separate still, motion and timed samples in an isolated frozen world. */
final class OpticalBalanceProbe {
    private record Sight(
            String name, double x, double y, double z, float yaw, float pitch, int fov, int time) {}

    private static final Sight[] TILTED = {
        new Sight(
                "interior",
                -80.910825215,
                145.128487053,
                229.227707171,
                -34.215042f,
                -38.006172f,
                70,
                0),
        new Sight("street", -75.3855124, 145.29858419, 226.01375495, 61, 2, 70, 0),
        new Sight("facade", -75.3855124, 145.29858419, 226.01375495, 61, 2, 30, 0)
    };
    private static final Sight[] CITY = {
        new Sight("interior", -37.85, 144.18, 224.52, 67, -7, 70, 0),
        new Sight("street", -38.5, 115, 235.5, 180, 0, 70, 6000),
        new Sight("facade", -38.5, 115, 235.5, 180, 0, 30, 6000)
    };

    private static Sight aperture(String name) {
        return new Sight(name, .5, 95, 41.5, 0, 0, 70, 6000);
    }

    private static final Sight[] APERTURE = {
        aperture("open1"),
        aperture("clear"),
        aperture("window"),
        aperture("tint"),
        aperture("open2")
    };

    private static Block pane(Sight sight) {
        return switch (sight.name) {
            case "clear" -> Blocks.GLASS;
            case "window", "tint" -> Blocks.LIGHT_BLUE_STAINED_GLASS;
            default -> Blocks.AIR;
        };
    }

    private static final Map<String, Sight> SHOTS = new LinkedHashMap<>();
    private static int index;
    private static int frames;
    private static final int STILL_FRAMES = 48;
    private static int stationarySamples;
    private static long start;
    private static long next;
    private static long stable;

    private record Rect(int left, int bottom, int right, int top) {
        String fill(String material) {
            return "fill " + left + " " + bottom + " 48 " + right + " " + top + " 48 " + material;
        }

        boolean contains(int x, int y) {
            return x >= left && x <= right && y >= bottom && y <= top;
        }
    }

    private static final Rect OPENING = new Rect(-10, 78, 9, 118);
    private static final Rect WINDOW = new Rect(-3, 94, 3, 98);

    private OpticalBalanceProbe() {}

    private static boolean apertureReady(Minecraft mc, Sight scene) {
        // Validate both the glass and the air around the smaller window before profiling.
        boolean window = scene.name.equals("window");
        Block material = pane(scene);
        BlockPos.MutableBlockPos pos = new BlockPos.MutableBlockPos();
        for (int x = OPENING.left; x <= OPENING.right; ++x) {
            for (int y = OPENING.bottom; y <= OPENING.top; ++y) {
                boolean inside = WINDOW.contains(x, y);
                Block expected = window && !inside ? Blocks.AIR : material;
                if (!mc.level.getBlockState(pos.set(x, y, 48)).is(expected)) return false;
            }
        }
        return mc.level.getBlockState(pos.set(1, 96, 63)).is(Blocks.BOOKSHELF);
    }

    static boolean poll(Minecraft mc, Map<String, Object> result, long now, boolean cost)
            throws IOException, ReflectiveOperationException {
        var dir = mc.gameDirectory.toPath();
        Sight[] scenes =
                cost ? APERTURE : Boolean.getBoolean("radiance.audit.tiltedCity") ? TILTED : CITY;
        Sight scene = scenes[index];
        if (start == 0) {
            if (!Files.isRegularFile(
                    dir.resolve(cost ? ".radiance-takeover-stages" : ".radiance-optical-city"))) {
                throw new IOException("Missing isolated optical fixture");
            }
            if (cost) {
                if (index == 0) OpticalQualityProbe.setup(mc);
                String material =
                        net.minecraft.core.registries.BuiltInRegistries.BLOCK
                                .getKey(pane(scene))
                                .toString();
                if (scene.name.equals("window")) {
                    DrawingCensusProbe.command(mc, OPENING.fill("air"));
                    DrawingCensusProbe.command(mc, WINDOW.fill(material));
                } else {
                    DrawingCensusProbe.command(mc, OPENING.fill(material));
                }
            }
            start = now;
            mc.options.hideGui = true;
            mc.options.fov().set(scene.fov);
            DrawingCensusProbe.command(mc, "gamemode spectator @a");
            DrawingCensusProbe.command(mc, "gamerule doDaylightCycle false");
            DrawingCensusProbe.command(mc, "weather clear");
            DrawingCensusProbe.command(mc, "time set " + scene.time);
            DrawingCensusProbe.command(
                    mc,
                    "tp @a "
                            + scene.x
                            + " "
                            + scene.y
                            + " "
                            + scene.z
                            + " "
                            + scene.yaw
                            + " "
                            + scene.pitch);
            return false;
        }
        if (now - start > 150_000_000_000L)
            throw new IOException("Optical route stalled at " + scene.name + " " + frames);
        if (frames == 0) {
            if (mc.player.position().distanceToSqr(scene.x, scene.y, scene.z) > .0001 || now < next)
                return false;
            next = now + 500_000_000L;
            if (cost && !apertureReady(mc, scene)) {
                stable = 0;
                return false;
            }
            var state = new Properties();
            BenchmarkChunkState.capture(state);
            if (!CityFrameComparisonProbe.quiet(state)
                    || !BenchmarkChunkState.noNativeWork(state)) {
                stable = 0;
                return false;
            }
            if (stable == 0) stable = now;
            if (now - stable < 2_000_000_000L
                    || now - start < (index == 0 ? 15 : 4) * 1_000_000_000L) return false;
            result.put(scene.name + "Ready", state);
            var cam = mc.gameRenderer.getMainCamera();
            result.put(
                    scene.name + "Camera",
                    Map.of(
                            "position",
                            cam.getPosition().toString(),
                            "block",
                            mc.level.getBlockState(cam.getBlockPosition()).toString(),
                            "yaw",
                            cam.getYRot(),
                            "pitch",
                            cam.getXRot()));
        }
        if (FrameProfiler.requested()) return false;
        boolean motion = !cost && index == 0;
        // Consecutive stills must not include profile samples, teleports or the turn.
        if (frames == 214 && scenes == TILTED && motion && stationarySamples < STILL_FRAMES) {
            var camera = mc.gameRenderer.getMainCamera();
            if (camera.getPosition().distanceToSqr(scene.x, scene.y + 1.62, scene.z) > .000001
                    || Math.abs(camera.getYRot() - scene.yaw) > .001
                    || Math.abs(camera.getXRot() - scene.pitch) > .001) {
                throw new IOException("Camera moved during the optical still sequence");
            }
            if (mc.getWindow().getScreenWidth() != 2560
                    || mc.getWindow().getScreenHeight() != 1440) {
                throw new IOException("Unexpected optical capture size");
            }
            if (stationarySamples == 0) {
                // Enqueue once. A synchronous screenshot on every tick changes the temporal filter.
                var request = dir.resolve("radiance-display-capture.tmp");
                Files.writeString(
                        request,
                        "canvas-series " + STILL_FRAMES + " 504 0 560 1440",
                        StandardOpenOption.CREATE_NEW);
                Files.move(
                        request,
                        dir.resolve("radiance-display-capture.request"),
                        StandardCopyOption.ATOMIC_MOVE);
                result.put("stationarySamples", STILL_FRAMES);
            }
            ++stationarySamples;
            return false;
        }
        ++frames;
        if (frames == 120 || frames == 151) {
            ProfileMode mode = frames == 120 ? ProfileMode.FRAME_ONLY : ProfileMode.TIMED;
            if (FrameProfiler.request(4, "optics-" + scene.name + "-" + mode, mode) != 1) {
                throw new IOException("Overlapping optical profile");
            }
        }
        if (frames == 190 || (motion && (frames == 248 || frames == 268 || frames == 340))) {
            String name = scene.name + "-" + frames + ".png";
            EntityTakeoverProbe.screenshot(mc, name);
            SHOTS.put(name, scene);
        }
        if (frames == 205 && motion) {
            Files.writeString(
                    dir.resolve("radiance-world-capture.request"),
                    scene.name,
                    StandardOpenOption.CREATE_NEW);
        }
        if (motion && frames >= 225 && frames <= 265) {
            mc.player.setYRot(scene.yaw + (frames - 225) * .125f);
            mc.player.setOldPosAndRot();
        }
        if (frames < (motion ? 360 : 214)) return false;
        frames = 0;
        start = 0;
        stable = 0;
        if (++index < scenes.length) return false;
        result.put("opticalShots", SHOTS);
        return true;
    }
}
