package com.radiance.audit;

import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.core.BlockPos;
import net.minecraft.server.MinecraftServer;
import net.minecraft.world.entity.Display;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.phys.AABB;

/** Known voxel and rigid geometry, seen from the same fractional camera poses at three origins. */
final class FarCoordinatesProbe {
    private static final int[] ORIGINS = {0, 20_000_000, -20_000_000};
    private static final int[] BOUNDARIES = {64, 96};
    private static final int ELEVATION = 166;
    private static final double TOLERANCE = 1.0 / 4096.0;
    private static final String DISPLAY_TAG = "radiance_far_probe";

    private static int originIndex;
    private static int boundaryIndex;
    private static boolean after;
    private static int frames;
    private static long started;
    private static CompletableFuture<Void> placement;

    private FarCoordinatesProbe() {}

    static boolean poll(Minecraft mc, long now, Map<String, Object> result) {
        if (originIndex == ORIGINS.length) return true;

        int boundary = BOUNDARIES[boundaryIndex];
        int center = ORIGINS[originIndex] + boundary;
        double cameraX = center + (after ? 0.125 : -0.125);
        double displayX = center + (after ? 2.75 : 2.25);
        if (placement == null) {
            var server = Objects.requireNonNull(mc.getSingleplayerServer());
            placement =
                    CompletableFuture.runAsync(
                            () -> {
                                if (!after) arrange(server, center, displayX);
                                else
                                    command(
                                            server,
                                            "tp @e[tag="
                                                    + DISPLAY_TAG
                                                    + "] "
                                                    + coordinate(displayX)
                                                    + " "
                                                    + (ELEVATION + 1)
                                                    + " 10");
                                command(
                                        server,
                                        "tp @a "
                                                + coordinate(cameraX)
                                                + " "
                                                + ELEVATION
                                                + " 0 0 0");
                            },
                            server);
            started = now;
            frames = 0;
            return false;
        }
        if (now - started > 45_000_000_000L) {
            throw new IllegalStateException(
                    "Timed out waiting for far-coordinate pose at " + center);
        }
        if (!placement.isDone()) return false;
        placement.join();

        var camera = mc.gameRenderer.getMainCamera().getPosition();
        var marker = new BlockPos(center, ELEVATION + 1, 10);
        var displays =
                mc.level.getEntitiesOfClass(
                        Display.BlockDisplay.class,
                        new AABB(center + 2, ELEVATION, 9, center + 4, ELEVATION + 3, 12));
        if (Math.abs(camera.x - cameraX) > TOLERANCE
                || !mc.level.getBlockState(marker).is(Blocks.LAPIS_BLOCK)
                || displays.size() != 1
                || Math.abs(displays.getFirst().getX() - displayX) > TOLERANCE) {
            frames = 0;
            return false;
        }
        if (++frames < 64) return false;

        String label = "far-" + originIndex + "-" + boundary + (after ? "-after" : "-before");
        EntityTakeoverProbe.screenshot(mc, label + ".png");
        result.put(
                label,
                Map.of(
                        "camera", List.of(camera.x, camera.y, camera.z),
                        "marker", List.of(marker.getX(), marker.getY(), marker.getZ()),
                        "rigidSource", displays.getFirst().getX(),
                        "settledFrames", frames));
        placement = null;
        if (after && ++boundaryIndex == BOUNDARIES.length) {
            boundaryIndex = 0;
            originIndex++;
        }
        after = !after;
        return originIndex == ORIGINS.length;
    }

    private static void arrange(MinecraftServer server, int center, double displayX) {
        var level = server.overworld();
        level.getChunk(Math.floorDiv(center - 4, 16), 0);
        level.getChunk(Math.floorDiv(center + 5, 16), 0);
        command(server, "kill @e[tag=" + DISPLAY_TAG + "]");
        command(server, "weather clear");
        command(server, "gamerule doDaylightCycle false");
        command(server, "time set noon");
        command(server, "gamemode spectator @a");
        command(
                server,
                "fill " + (center - 4) + " 164 11 " + (center + 5) + " 171 11 gray_concrete");
        command(server, "fill " + center + " 166 10 " + center + " 168 10 lapis_block");
        command(
                server,
                "summon minecraft:block_display "
                        + coordinate(displayX)
                        + " "
                        + (ELEVATION + 1)
                        + " 10 {block_state:{Name:\"minecraft:gold_block\"},Tags:[\""
                        + DISPLAY_TAG
                        + "\"]}");
    }

    private static void command(MinecraftServer server, String command) {
        server.getCommands()
                .performPrefixedCommand(
                        server.createCommandSourceStack().withSuppressedOutput().withPermission(4),
                        command);
    }

    private static String coordinate(double value) {
        return String.format(Locale.ROOT, "%.3f", value);
    }
}
