package com.radiance.audit;

import com.mojang.blaze3d.vertex.VertexFormat;
import com.radiance.api.render.PersistentInstances;
import com.radiance.client.proxy.world.EntityProxy;
import com.radiance.client.vertex.CapturedLineVertexConsumer;
import java.lang.management.ManagementFactory;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import net.minecraft.client.Minecraft;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.animal.Cow;

/** The same 96 models at rest and in deterministic motion, independent of client FPS. */
public final class MovingModelsProbe {
    private static final String MODE = System.getProperty("radiance.audit.worldMaterials134", "");
    public static final boolean LINES = MODE.equals("debug-lines");
    public static final boolean ACTIVE = LINES || MODE.equals("moving-models");
    private static final int COLUMNS = 12, ROWS = 8, N = COLUMNS * ROWS;
    private static final int WARM = 80, SAMPLE = 180, PERIOD = WARM + SAMPLE;
    private static final Sample still = new Sample(), moving = new Sample();
    private static final Cow[] cows = new Cow[N];
    private static int frame, current;
    private static long start, before, allocation;
    private static Sample recording;
    private static com.sun.management.ThreadMXBean meter;

    private MovingModelsProbe() {}

    private static final class Sample {
        final long[] nanos = new long[SAMPLE], heap = new long[SAMPLE];
        long submitted, reused, bindings, changes, all, firstChanges, firstAll;
        int count, maxResidents;
        long lineGroups, logicalVertices, lineBytes, debugVertices;

        boolean completeHitboxes() {
            // Bounding box, eye-height box and direction line per visible cow.
            long expected = 50L * N * SAMPLE;
            return logicalVertices == expected
                    && debugVertices == expected
                    && lineGroups == 12L * SAMPLE
                    && lineBytes == expected * CapturedLineVertexConsumer.STRIDE;
        }

        Map<String, Long> lines() {
            return Map.of(
                    "groups",
                    lineGroups,
                    "endpoints",
                    logicalVertices,
                    "bytes",
                    lineBytes,
                    "debugEndpoints",
                    debugVertices);
        }

        Map<String, Object> report() {
            return Map.of(
                    "nanos",
                    nanos,
                    "heapBytes",
                    heap,
                    "submitted",
                    submitted,
                    "reused",
                    reused,
                    "bindings",
                    bindings,
                    "changes",
                    changes,
                    "total",
                    all,
                    "peakResidentRecords",
                    maxResidents,
                    "frames",
                    count);
        }
    }

    private static double x(int i) {
        return 4.5 + (i % COLUMNS - 5.5) * 1.8;
    }

    private static double y(int i) {
        return 65.0 + (i / COLUMNS) * 1.27;
    }

    private static double z(int i) {
        return 7.5 - (i / COLUMNS) * 1.9;
    }

    static boolean poll(Minecraft mc, long now, Map<String, Object> result) {
        if (start == 0) {
            meter = ManagementFactory.getPlatformMXBean(com.sun.management.ThreadMXBean.class);
            if (meter == null || !meter.isThreadAllocatedMemoryEnabled())
                throw new IllegalStateException("Missing JVM allocation metric");
            for (String command :
                    new String[] {
                        "kill @e[type=!minecraft:player]",
                        "gamerule doMobSpawning false",
                        "gamerule doDaylightCycle false",
                        "time set noon",
                        "gamemode creative @a",
                        "fill -10 64 -10 19 64 21 minecraft:smooth_stone",
                        "fill -10 65 -10 19 79 21 minecraft:air",
                        "tp @a 4.5 65 20.5 180 -6"
                    }) WorldMaterialsProbe.command(mc, command);
            for (int i = 0; i < N; i++)
                WorldMaterialsProbe.command(
                        mc,
                        String.format(
                                Locale.ROOT,
                                "summon cow %.3f %.3f %.3f {NoAI:1b,Silent:1b,NoGravity:1b,Invulnerable:1b,PersistenceRequired:1b}",
                                x(i),
                                y(i),
                                z(i)));
            if (LINES) {
                mc.getEntityRenderDispatcher().setRenderHitBoxes(true);
                mc.debugRenderer.switchRenderChunkborder();
            }
            start = now;
            return false;
        }
        if (now - start > 90_000_000_000L)
            throw new IllegalStateException("Moving model fixture stuck at " + frame);
        if (frame == WARM + SAMPLE / 2
                || frame == PERIOD + WARM + SAMPLE / 2
                || frame == PERIOD + WARM + SAMPLE / 2 + 28)
            EntityTakeoverProbe.screenshot(mc, "crowd-" + frame + ".png");
        if (frame < 2 * PERIOD) return false;
        result.put("entities", N);
        result.put("rest", still.report());
        result.put("moving", moving.report());
        if (LINES) {
            result.put("restLines", still.lines());
            result.put("movingLines", moving.lines());
            result.put("restPositionDigest", Long.toHexString(restPositions));
            result.put("restStyleDigest", Long.toHexString(restStyle));
            result.put("borderSamples", borderSamples);
            if (!still.completeHitboxes()
                    || !moving.completeHitboxes()
                    || restPositions != 0x1373ca41498db1e5L
                    || restStyle != 0xdf115b92a0eab64L
                    || borderSamples == 0)
                result.put("failure", "Hitbox or chunk border coverage is incomplete");
        }
        if (still.count != SAMPLE
                || moving.count != SAMPLE
                || still.reused < N * SAMPLE
                || moving.submitted < N * SAMPLE
                || moving.all < moving.submitted
                || still.all < still.reused)
            result.put("failure", "Failed to exercise retained and moving versions in one world");
        return true;
    }

    private static long restPositions, restStyle, borderSamples;
    private static boolean inspect;

    // Include all overlay emitters, including the loader's own dispatcher callbacks.
    public static void lines(EntityProxy.EntityRenderDataList data, int first) {
        if (start == 0) return;
        for (int i = first; i < data.size(); i++) {
            var row = data.get(i);
            if (row.getRayTracingFlag()
                    != com.radiance.client.constant.Constants.RayTracingFlags.WORLD.getValue())
                continue;
            for (int j = 0; j < row.size(); j++) {
                var layer = row.get(j);
                var line = layer.lineOrigin();
                if (line == null) continue;
                if (layer.contentName().endsWith("/chunk_border")) {
                    borderSamples++;
                    continue;
                }
                if (recording == null && !inspect) continue;
                var mesh = layer.builtBuffer();
                var draw = mesh.drawState();
                if (draw.format() != CapturedLineVertexConsumer.FORMAT) continue;
                int step =
                        draw.mode() == VertexFormat.Mode.LINES
                                        || draw.mode() == VertexFormat.Mode.LINE_STRIP
                                ? 2
                                : 1;
                int count = draw.vertexCount() / step;
                if (recording != null) {
                    recording.lineGroups++;
                    recording.logicalVertices += count;
                    recording.lineBytes +=
                            (long) draw.vertexCount() * CapturedLineVertexConsumer.STRIDE;
                    if (line.widthPolicy()
                            == com.radiance.render.contract.LineContract.WidthPolicy.DEBUG)
                        recording.debugVertices += count;
                }
                if (!inspect) continue;
                var bytes = mesh.vertexBuffer().order(java.nio.ByteOrder.nativeOrder());
                for (int k = 0; k < count; k++) {
                    int at = k * CapturedLineVertexConsumer.STRIDE * step;
                    long x = Math.round((row.getX() + bytes.getFloat(at)) * 4096);
                    long y = Math.round((row.getY() + bytes.getFloat(at + 4)) * 4096);
                    long z = Math.round((row.getZ() + bytes.getFloat(at + 8)) * 4096);
                    long position = (x * 65537 + y) * 65537 + z;
                    long style = 1;
                    for (int m = 12; m < CapturedLineVertexConsumer.STRIDE; m += 4)
                        style = style * 1000003 + bytes.getInt(at + m);
                    // Commutative over emitters, but preserve endpoint order within every pair.
                    restPositions +=
                            Long.rotateLeft(
                                    (position ^ (position >>> 19)) * 0x9e3779b97f4a7c15L,
                                    (k & 1) * 17);
                    restStyle +=
                            Long.rotateLeft((style ^ position) * 0x9e3779b97f4a7c15L, (k & 1) * 17);
                }
            }
        }
    }

    public static void before(List<Entity> rendered) {
        if (start == 0 || frame >= 2 * PERIOD) return;
        int count = 0;
        for (Entity entity : rendered) {
            if (!(entity instanceof Cow cow)) continue;
            if (frame == 0) {
                int col = (int) Math.round((cow.getX() - 4.5) / 1.8 + 5.5);
                int row = (int) Math.round((7.5 - cow.getZ()) / 1.9);
                if (col < 0 || col >= COLUMNS || row < 0 || row >= ROWS) continue;
                cows[row * COLUMNS + col] = cow;
            }
            count++;
        }
        if (count != N) {
            if (frame != 0)
                throw new IllegalStateException("Missing visible model " + count + "/" + N);
            return;
        }
        // Change the same published transforms, without a network simulation inside the timer.
        for (int i = 0; i < N; i++) {
            Cow cow = cows[i];
            if (cow == null) throw new IllegalStateException("Missing fixture cow " + i);
            double offset = frame < PERIOD ? 0 : Math.sin(frame * .09 + i * .31);
            cow.xOld = cow.xo = cow.getX();
            cow.yOld = cow.yo = cow.getY();
            cow.zOld = cow.zo = cow.getZ();
            cow.setPos(x(i) + .52 * offset, y(i), z(i));
            cow.yRotO = cow.getYRot();
            cow.yHeadRotO = cow.yHeadRot;
            cow.yBodyRotO = cow.yBodyRot;
            cow.yHeadRot = (float) (offset * 45);
            cow.yBodyRot = (float) (offset * 24);
            cow.setYRot(cow.yBodyRot);
        }
        inspect = LINES && frame == WARM - 1;
        current = frame % PERIOD - WARM;
        if (current < 0) {
            frame++;
            return;
        }
        recording = frame < PERIOD ? still : moving;
        long[] status = PersistentInstances.counters();
        recording.firstChanges = status[1];
        recording.firstAll = status[2];
        allocation = meter.getCurrentThreadAllocatedBytes();
        before = System.nanoTime();
    }

    public static void after() {
        inspect = false;
        if (recording == null) return;
        recording.nanos[current] = System.nanoTime() - before;
        recording.heap[current] = meter.getCurrentThreadAllocatedBytes() - allocation;
        long[] status = PersistentInstances.counters();
        recording.maxResidents = Math.max(recording.maxResidents, (int) status[0]);
        recording.changes += status[1] - recording.firstChanges;
        recording.all += status[2] - recording.firstAll;
        recording.count++;
        recording = null;
        frame++;
    }

    static void work(String event, long amount) {
        if (recording == null) return;
        switch (event) {
            case "PACKED_RECORDS" -> recording.submitted += amount;
            case "EARLY_REUSED" -> recording.reused += amount;
            case "PACKED_BINDINGS" -> recording.bindings += amount;
        }
    }
}
