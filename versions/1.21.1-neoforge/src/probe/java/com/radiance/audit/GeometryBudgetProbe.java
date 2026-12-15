package com.radiance.audit;

import com.mojang.blaze3d.vertex.PoseStack;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.api.render.LocalGeometry;
import com.radiance.api.render.LocalSurface;
import java.util.Map;
import net.minecraft.client.Minecraft;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.texture.OverlayTexture;
import net.minecraft.resources.ResourceLocation;

/**
 * One procedural renderer, 40 distinct 512 KiB meshes, a one-panel replacement and an atlas reload.
 */
final class GeometryBudgetProbe {
    private static final int WARM = 60, SAMPLE = 120, CHANGE = WARM + SAMPLE, RELOAD = CHANGE + 32;
    private static final int SIDE = 32;
    private static final Panel[] panels = new Panel[40];
    private static final long[] requests = new long[SAMPLE];
    private static final int[] misses = new int[4], declines = new int[4], draws = new int[4];
    private static int frame, phase;
    private static long start;
    private static java.util.concurrent.CompletableFuture<Void> reload;
    private static boolean reloaded, finished;

    private GeometryBudgetProbe() {}

    private record Panel(int color) implements LocalGeometry.Definition {
        @Override
        public void emit(PoseStack.Pose pose, VertexConsumer out) {
            misses[phase]++;
            write(pose, out);
        }

        void write(PoseStack.Pose pose, VertexConsumer out) {
            for (int y = 0; y < SIDE; y++)
                for (int x = 0; x < SIDE; x++) {
                    for (int corner = 0; corner < 4; corner++) {
                        float u = (x + (corner == 1 || corner == 2 ? 1 : 0)) / (float) SIDE;
                        float v = (y + (corner >= 2 ? 1 : 0)) / (float) SIDE;
                        out.addVertex(pose, u, v, 0)
                                .setColor(color)
                                .setUv(u, 1 - v)
                                .setOverlay(OverlayTexture.NO_OVERLAY)
                                .setLight(0xf000f0)
                                .setNormal(pose, 0, 0, 1);
                    }
                }
        }
    }

    static void render(PoseStack pose, MultiBufferSource buffers) {
        if (start == 0 || finished || (frame >= RELOAD && !reloaded)) return;
        phase = frame < WARM ? 0 : frame < CHANGE ? 1 : frame < RELOAD ? 2 : 3;
        if (frame == CHANGE) {
            LocalGeometry.release(panels[20]);
            panels[20] = new Panel(0xfffe2030);
        }
        long begin = System.nanoTime();
        var layer =
                RenderType.entitySolid(
                        ResourceLocation.withDefaultNamespace("textures/block/white_concrete.png"));
        var output = buffers.getBuffer(layer);
        for (int index = 0; index < panels.length; index++) {
            var panel = panels[index];
            pose.pushPose();
            try {
                pose.translate((index % 8) - 3.5, 1 + index / 8, 1.025);
                if (!LocalGeometry.submit(panel, pose.last(), output, LocalSurface.NONE, panel)) {
                    declines[phase]++;
                    panel.write(pose.last(), output);
                }
                draws[phase]++;
            } finally {
                pose.popPose();
            }
        }
        if (phase == 1) requests[frame - WARM] = System.nanoTime() - begin;
        ++frame;
    }

    static boolean poll(Minecraft client, long now, Map<String, Object> result) {
        if (start == 0) {
            for (int i = 0; i < panels.length; i++)
                panels[i] = new Panel(0xff308080 + ((i % 8) * 16 << 16) + (i / 8 * 16));
            start = now;
            for (String command :
                    new String[] {
                        "gamerule doDaylightCycle false",
                        "time set noon",
                        "gamemode creative @a",
                        "fill 0 64 1 9 64 14 minecraft:smooth_stone",
                        "fill 0 65 1 9 72 14 minecraft:air",
                        "tp @a 4.5 65 12.5 180 -12",
                        "setblock 4 65 4 minecraft:barrel"
                    }) WorldMaterialsProbe.command(client, command);
            return false;
        }
        if (now - start > 125_000_000_000L)
            throw new IllegalStateException("Geometry budget fixture timeout");
        if (frame == WARM + 24 || frame == CHANGE + 24 || frame == RELOAD + 24)
            EntityTakeoverProbe.screenshot(client, "panels-" + frame + ".png");
        if (frame >= RELOAD && reload == null) {
            reload = client.reloadResourcePacks();
            return false;
        }
        // Poll resumes when the loading overlay is gone. Count only visible draws after reload.
        if (reload != null && reload.isDone() && !reloaded) {
            reload.join();
            reloaded = true;
        }
        if (frame < RELOAD + 48) return false;
        finished = true;
        result.put("localMeshBytes", panels.length * SIDE * SIDE * 4 * 128);
        result.put("requestNanos", requests);
        result.put("requests", draws);
        result.put("definitions", misses);
        result.put("fallback", declines);
        if (draws[1] != SAMPLE * panels.length
                || misses[0] < panels.length
                || misses[2] == 0
                || misses[3] < panels.length)
            result.put("failure", "Geometry construction or reload not observed");
        return true;
    }
}
