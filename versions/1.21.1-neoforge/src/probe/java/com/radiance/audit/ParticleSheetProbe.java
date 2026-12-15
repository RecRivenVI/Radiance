package com.radiance.audit;

import com.radiance.client.proxy.world.EntityProxy;
import com.radiance.client.vertex.ParticleQuadTakeover;
import com.radiance.mixin_related.extensions.vulkan_render_integration.IParticleExt;
import com.radiance.mixin_related.extensions.vulkan_render_integration.IParticleManagerExt;
import java.lang.management.ManagementFactory;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Queue;
import net.minecraft.client.Minecraft;
import net.minecraft.client.particle.Particle;
import net.minecraft.client.particle.ParticleEngine;
import net.minecraft.client.particle.ParticleRenderType;
import net.minecraft.client.particle.SingleQuadParticle;
import net.minecraft.core.particles.ParticleOptions;
import net.minecraft.core.particles.ParticleTypes;

/**
 * Reuse actual vanilla particles so spawning and random lifetimes do not affect the draw sample.
 */
public final class ParticleSheetProbe {
    public static final boolean ACTIVE =
            "particle-sheets".equals(System.getProperty("radiance.audit.worldMaterials134"));
    private static final int[] SIZES = {64, 256, 512, 1024};
    private static final int WARM = 84, N = 180, PERIOD = WARM + N;
    private static final Queue<Particle> sheet = new ArrayDeque<>();
    private static final List<Map<String, Object>> samples = new ArrayList<>();
    private static ParticleRenderType type;
    private static com.sun.management.ThreadMXBean meter;
    private static long start, previous;
    private static int frame, vertices;
    private static long[] cpu, heap, intervals;
    private static long instances, batches;
    private static final String A = "/particle/red", B = "/particle/blue";
    private static final Map<String, Integer> split = new java.util.LinkedHashMap<>();
    private static boolean drawing, mixed;

    private ParticleSheetProbe() {}

    static boolean poll(Minecraft mc, long now, Map<String, Object> result) throws Exception {
        if (start == 0) {
            meter = ManagementFactory.getPlatformMXBean(com.sun.management.ThreadMXBean.class);
            if (meter == null || !meter.isThreadAllocatedMemoryEnabled())
                throw new AssertionError("Missing heap meter");
            for (String command :
                    List.of(
                            "gamerule doMobSpawning false",
                            "gamerule doDaylightCycle false",
                            "time set noon",
                            "weather clear",
                            "gamemode creative @a",
                            "fill -10 64 -10 19 64 21 minecraft:smooth_stone",
                            "fill -10 65 -10 19 79 21 minecraft:air",
                            "tp @a 4.5 65 20.5 180 -6")) WorldMaterialsProbe.command(mc, command);
            start = now;
            return false;
        }
        if (now - start > 120_000_000_000L)
            throw new AssertionError("Particle draw sample stalled at " + frame);
        if (frame == SIZES.length * PERIOD) {
            result.put("samples", samples);
            result.put("mixedVertices", split);
            result.put("sizeLimit", Integer.getInteger("radiance.particleInstanceSheetLimit", 512));
            return true;
        }
        int count = SIZES[frame / PERIOD];
        if (count == 256 && frame % PERIOD == WARM / 2)
            EntityTakeoverProbe.screenshot(mc, "flame-256.png");
        if (now - start < 2_500_000_000L || sheet.size() == count) return false;
        if (!sheet.isEmpty()) throw new AssertionError("Particle sheet not retired");
        var make =
                ParticleEngine.class.getDeclaredMethod(
                        "makeParticle",
                        ParticleOptions.class,
                        double.class,
                        double.class,
                        double.class,
                        double.class,
                        double.class,
                        double.class);
        make.setAccessible(true);
        for (int i = 0; i < count; i++) {
            var particle =
                    (SingleQuadParticle)
                            make.invoke(
                                    mc.particleEngine,
                                    ParticleTypes.FLAME,
                                    4.5,
                                    66.0,
                                    12.0,
                                    0.0,
                                    0.0,
                                    0.0);
            particle.scale(0.072f / particle.getQuadSize(1));
            particle.setColor(1, 0.45f + (i % 5) * 0.09f, 0.18f);
            if (i == 0) type = particle.getRenderType();
            if (type != particle.getRenderType()) throw new AssertionError("Mixed particle sheet");
            sheet.add(particle);
        }
        cpu = new long[N];
        heap = new long[N];
        intervals = new long[N];
        instances = batches = 0;
        return false;
    }

    public static void produced(EntityProxy.EntityRenderDataList data, int first) {
        if (!drawing) return;
        for (int i = first; i < data.size(); i++) {
            var row = data.get(i);
            if (row.getRayTracingFlag()
                    != com.radiance.client.constant.Constants.RayTracingFlags.PARTICLE.getValue())
                continue;
            for (int k = 0; k < row.size(); k++) {
                var layer = row.get(k);
                int added = layer.builtBuffer().drawState().vertexCount();
                vertices += added;
                if (mixed) split.merge(layer.contentName(), added, Integer::sum);
            }
        }
    }

    public static void render(Runnable submit) {
        if (sheet.isEmpty()) {
            submit.run();
            return;
        }
        int count = sheet.size(), sample = frame % PERIOD - WARM;
        int side = (int) Math.ceil(Math.sqrt(count));
        // A,B,B,A runs exercise both continued submission and returning to an earlier material.
        mixed = count == 1024 && frame % PERIOD == 0;
        String originalContent = ((IParticleExt) sheet.element()).radiance$getContentName();
        int i = 0;
        for (var p : sheet) {
            if (mixed)
                ((IParticleExt) p).radiance$setContentName((i % 4 == 1 || i % 4 == 2) ? B : A);
            p.setPos(
                    4.5
                            + (i % side - (side - 1) * 0.5) * 0.193
                            + 0.11 * Math.sin((frame % PERIOD) * 0.053 + i * 0.1),
                    67.3 + (i / side - (side - 1) * 0.5) * 0.169,
                    12.25 - 0.1 * (i % 3));
            i++;
        }
        var mc = Minecraft.getInstance();
        var particles = ((IParticleManagerExt) mc.particleEngine).radiance$getParticles();
        var saved = new java.util.LinkedHashMap<>(particles);
        particles.clear();
        particles.put(type, sheet);
        vertices = 0;
        long before = ParticleQuadTakeover.counters()[0];
        drawing = true;
        long bytes = meter.getCurrentThreadAllocatedBytes();
        long t = System.nanoTime();
        try {
            submit.run();
        } finally {
            long duration = System.nanoTime() - t;
            long allocated = meter.getCurrentThreadAllocatedBytes() - bytes;
            drawing = false;
            if (mixed)
                for (var p : sheet) ((IParticleExt) p).radiance$setContentName(originalContent);
            particles.clear();
            particles.putAll(saved);
            if (sample >= 0) {
                cpu[sample] = duration;
                heap[sample] = allocated;
                intervals[sample] = t - previous;
            }
            previous = t;
        }
        long draws = ParticleQuadTakeover.counters()[0] - before;
        if (mixed
                && Integer.getInteger("radiance.particleInstanceSheetLimit", 512) < count
                && !split.equals(Map.of(A, 2048, B, 2048)))
            throw new AssertionError("Particle material ranges " + split);
        if (vertices + 4 * draws != 4L * count)
            throw new AssertionError(
                    "Particle geometry: "
                            + count
                            + " expected, "
                            + draws
                            + " instances and "
                            + vertices
                            + " vertices");
        if (sample >= 0) {
            instances += draws;
            batches += vertices / 4;
        }
        ++frame;
        if (sample == N - 1) {
            samples.add(
                    Map.of(
                            "size",
                            count,
                            "nanos",
                            cpu,
                            "heapBytes",
                            heap,
                            "intervalNanos",
                            intervals,
                            "instances",
                            instances,
                            "dynamicQuads",
                            batches));
            for (var p : sheet) p.remove();
            sheet.clear();
        }
    }
}
