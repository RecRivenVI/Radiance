package com.radiance.audit;

import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.core.BlockPos;
import net.minecraft.core.SectionPos;
import net.minecraft.world.level.LightLayer;
import net.minecraft.world.level.block.Blocks;

/** Compare the client-only index with the unchanged integrated-server light engine. */
final class LightSnapshotProbe {
    private static final List<BlockPos> POINTS = points();
    private static final List<Map<String, Object>> observations = new ArrayList<>();
    private static CompletableFuture<Integer> edit;

    private record Reference(int tick, boolean busy, int[] values) {}

    private static CompletableFuture<Reference> reference;
    private static final Map<String, Object> progress = new LinkedHashMap<>();
    private static long started, nextSample;
    private static int cycle, matches;
    private static final boolean INDEX_ORACLE =
            Boolean.getBoolean("radiance.audit.lightIndexOracle");
    private static final java.util.Deque<Object> history = new java.util.ArrayDeque<>();
    private static long verifiedRows;
    private static CompletableFuture<int[]> initialReference;
    private static long initialStarted, initialStable;
    private static boolean initialReady;

    static boolean poll(Minecraft client, long now, Map<String, Object> result) throws Exception {
        var server = client.getSingleplayerServer();
        if (server == null) throw new IllegalStateException("Owned integrated server required");
        result.put("lightSnapshotProgress", progress);
        progress.put("cycle", cycle);
        progress.put("dimension", client.level.dimension().location().toString());
        progress.put("player", client.player.position().toString());
        progress.put(
                "clientLightQueue",
                ((java.util.Collection<?>)
                                field(client.level.getClass(), "lightUpdateQueue")
                                        .get(client.level))
                        .size());
        progress.put(
                "viewAreaReady",
                field(client.levelRenderer.getClass(), "viewArea").get(client.levelRenderer)
                        != null);
        progress.put(
                "frustumReady",
                field(client.levelRenderer.getClass(), "cullingFrustum").get(client.levelRenderer)
                        != null);
        if (!initialReady) {
            if (initialStarted == 0) initialStarted = now;
            if (now - initialStarted > 30_000_000_000L)
                throw new IllegalStateException(
                        "Initial client/server light publication did not settle");
            if (initialReference == null) {
                initialReference =
                        server.submit(
                                () ->
                                        server.overworld().getLightEngine().hasLightWork()
                                                ? null
                                                : sample(server.overworld()));
                return false;
            }
            if (!initialReference.isDone()) return false;
            int[] initial = initialReference.join();
            initialReference = null;
            boolean ready =
                    initial != null
                            && Arrays.equals(initial, sample(client.level))
                            && !client.level.getLightEngine().hasLightWork()
                            && ((java.util.Collection<?>)
                                            field(client.level.getClass(), "lightUpdateQueue")
                                                    .get(client.level))
                                    .isEmpty()
                            && POINTS.stream().allMatch(client.level::hasChunkAt);
            progress.put("initialPublicationMatches", ready);
            if (!ready) initialStable = 0;
            else if (initialStable == 0) initialStable = now;
            if (initialStable == 0 || now - initialStable < 2_000_000_000L) return false;
            initialReady = true;
        }
        if (cycle == 4) {
            result.put(
                    "lightSnapshot",
                    Map.of("cycles", observations, "samplesPerCycle", POINTS.size() * 2));
            result.put(
                    "lightIndexOracle",
                    Map.of(
                            "enabled",
                            INDEX_ORACLE,
                            "verifiedRows",
                            verifiedRows,
                            "serverComparisonInformational",
                            INDEX_ORACLE));
            return true;
        }
        if (edit == null) {
            boolean roof = (cycle & 1) != 0;
            edit =
                    server.submit(
                            () -> {
                                var level = server.overworld();
                                server.getCommands()
                                        .performPrefixedCommand(
                                                server.createCommandSourceStack().withPermission(4),
                                                "fill -24 66 -24 24 75 24 air");
                                if (roof)
                                    server.getCommands()
                                            .performPrefixedCommand(
                                                    server.createCommandSourceStack()
                                                            .withPermission(4),
                                                    "fill -24 72 -24 24 72 24 stone");
                                for (int x = -16; x <= 16; x += 16)
                                    for (int z = -16; z <= 16; z += 16)
                                        level.setBlockAndUpdate(
                                                new BlockPos(x, 68, z),
                                                (roof ? Blocks.AIR : Blocks.SEA_LANTERN)
                                                        .defaultBlockState());
                                for (LightLayer layer : LightLayer.values())
                                    requireOwnership(
                                            level.getLightEngine().getLayerListener(layer), false);
                                return server.getTickCount();
                            });
            started = now;
            return false;
        }
        if (INDEX_ORACLE) {
            for (LightLayer layer : LightLayer.values()) {
                Object engine = client.level.getLightEngine().getLayerListener(layer);
                Object storage = field(engine.getClass(), "storage").get(engine);
                Object visible = field(storage.getClass(), "visibleSectionData").get(storage);
                verifiedRows +=
                        LightIndexOracle.verify(
                                field(storage.getClass(), "updatingSectionData").get(storage));
                if (!history.contains(visible)) history.addLast(visible);
            }
            while (history.size() > 6) history.removeFirst();
            for (Object visible : history) verifiedRows += LightIndexOracle.verify(visible);
        }
        if (now - started > 20_000_000_000L)
            throw new IllegalStateException(
                    "Client light did not converge to the vanilla server in cycle " + cycle);
        if (!edit.isDone() || now - started < 1_000_000_000L || now < nextSample) return false;
        int editedTick = edit.join();
        boolean roof = (cycle & 1) != 0;
        progress.put("clientRoof", client.level.getBlockState(new BlockPos(0, 72, 0)).toString());
        progress.put("clientLamp", client.level.getBlockState(new BlockPos(0, 68, 0)).toString());
        progress.put("clientLightWork", client.level.getLightEngine().hasLightWork());
        if (client.level.getBlockState(new BlockPos(0, 72, 0)).is(Blocks.STONE) != roof
                || client.level.getBlockState(new BlockPos(0, 68, 0)).is(Blocks.SEA_LANTERN)
                        == roof) return false;
        for (LightLayer layer : LightLayer.values())
            requireOwnership(client.level.getLightEngine().getLayerListener(layer), true);
        if (reference == null) {
            reference =
                    server.submit(
                            () ->
                                    server.getTickCount() - editedTick < 10
                                            ? null
                                            : new Reference(
                                                    server.getTickCount(),
                                                    server.overworld()
                                                            .getLightEngine()
                                                            .hasLightWork(),
                                                    sample(server.overworld())));
            return false;
        }
        if (!reference.isDone()) return false;
        Reference sampled = reference.join();
        reference = null;
        nextSample = now + 100_000_000L;
        if (sampled == null) return false;
        int[] expected = sampled.values();
        progress.put("serverTick", sampled.tick());
        progress.put("serverLightWork", sampled.busy());
        int[] actual = sample(client.level);
        progress.put("clientBlockMax", Arrays.stream(actual, 0, POINTS.size()).max().orElseThrow());
        progress.put(
                "serverBlockMax", Arrays.stream(expected, 0, POINTS.size()).max().orElseThrow());
        progress.put(
                "missingClientChunks",
                POINTS.stream().filter(p -> !client.level.hasChunkAt(p)).count());
        int mismatch = Arrays.mismatch(expected, actual);
        int matchingValues = 0;
        for (int i = 0; i < actual.length; i++) if (actual[i] == expected[i]) matchingValues++;
        progress.put("firstMismatch", mismatch);
        if (mismatch >= 0) {
            if (!INDEX_ORACLE) matches = 0;
            progress.put("mismatchPoint", POINTS.get(mismatch % POINTS.size()).toString());
            progress.put("mismatchLayer", mismatch < POINTS.size() ? "BLOCK" : "SKY");
            progress.put("expected", expected[mismatch]);
            progress.put("actual", actual[mismatch]);
            progress.put(
                    "missingClientDataLayer",
                    client.level
                                    .getLightEngine()
                                    .getLayerListener(
                                            mismatch < POINTS.size()
                                                    ? LightLayer.BLOCK
                                                    : LightLayer.SKY)
                                    .getDataLayerData(
                                            SectionPos.of(POINTS.get(mismatch % POINTS.size())))
                            == null);
            Object engine =
                    client.level
                            .getLightEngine()
                            .getLayerListener(
                                    mismatch < POINTS.size() ? LightLayer.BLOCK : LightLayer.SKY);
            Object storage = field(engine.getClass(), "storage").get(engine);
            Object updating = field(storage.getClass(), "updatingSectionData").get(storage);
            BlockPos point = POINTS.get(mismatch % POINTS.size());
            var data =
                    (net.minecraft.world.level.chunk.DataLayer)
                            updating.getClass()
                                    .getMethod("getLayer", long.class)
                                    .invoke(updating, SectionPos.asLong(point));
            progress.put(
                    "updatingValue",
                    data == null
                            ? -1
                            : data.get(point.getX() & 15, point.getY() & 15, point.getZ() & 15));
            if (!INDEX_ORACLE) return false;
        }
        int blockMax = Arrays.stream(actual, 0, POINTS.size()).max().orElseThrow();
        int skyMin = Arrays.stream(actual, POINTS.size(), actual.length).min().orElseThrow();
        if ((!roof && blockMax == 0) || (roof && skyMin == 15))
            throw new IllegalStateException("Light fixture did not exercise the edited layer");
        // Unrelated streamed chunks may keep the global queue busy; require stable exact
        // agreement at every edited-section sample rather than global queue emptiness.
        if (++matches < 3) return false;
        observations.add(
                Map.of(
                        "cycle",
                        cycle,
                        "roof",
                        roof,
                        "matchingValues",
                        matchingValues,
                        "sampledValues",
                        actual.length,
                        "clientValues",
                        actual,
                        "serverValues",
                        expected,
                        "blockMax",
                        blockMax,
                        "skyMin",
                        skyMin,
                        "clientServerEquivalent",
                        mismatch < 0));
        cycle++;
        matches = 0;
        edit = null;
        return false;
    }

    private static int[] sample(net.minecraft.world.level.Level level) {
        int[] values = new int[POINTS.size() * 2];
        int index = 0;
        for (LightLayer layer : new LightLayer[] {LightLayer.BLOCK, LightLayer.SKY})
            for (BlockPos point : POINTS) values[index++] = level.getBrightness(layer, point);
        return values;
    }

    private static void requireOwnership(Object engine, boolean client) {
        try {
            Object storage = field(engine.getClass(), "storage").get(engine);
            Object visible = field(storage.getClass(), "visibleSectionData").get(storage);
            boolean paged = false;
            try {
                paged = visible.getClass().getMethod("radiance$lightPages").invoke(visible) != null;
            } catch (NoSuchMethodException vanilla) {
                // The frozen baseline predates the client page-index bridge.
            }
            if (paged
                    != (client
                            && Boolean.parseBoolean(
                                    System.getProperty("radiance.audit.expectPagedLight", "true"))))
                throw new IllegalStateException(
                        "Unexpected client/server light publication ownership");
        } catch (ReflectiveOperationException error) {
            throw new IllegalStateException(
                    "Could not inspect the pinned light publication", error);
        }
    }

    private static Field field(Class<?> type, String name) throws NoSuchFieldException {
        for (Class<?> current = type; current != null; current = current.getSuperclass()) {
            try {
                Field field = current.getDeclaredField(name);
                field.setAccessible(true);
                return field;
            } catch (NoSuchFieldException missing) {
                // LightEngine and LayerLightSectionStorage own these inherited fields.
            }
        }
        throw new NoSuchFieldException(name);
    }

    private static List<BlockPos> points() {
        var result = new ArrayList<BlockPos>();
        for (int x = -20; x <= 20; x += 4)
            for (int z = -20; z <= 20; z += 4)
                for (int y : new int[] {67, 68, 71, 73}) result.add(new BlockPos(x, y, z));
        return List.copyOf(result);
    }
}
