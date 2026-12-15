package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.*;
import com.radiance.render.contract.TextureHandle;
import java.util.*;
import net.minecraft.SharedConstants;
import net.minecraft.client.model.geom.ModelPart;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.core.Direction;
import net.minecraft.server.Bootstrap;
import net.neoforged.fml.loading.LoadingModList;
import org.joml.Quaternionf;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;

class PartModelCaptureTest {
    private static RenderType layer;

    @BeforeAll
    static void bootstrap() {
        SharedConstants.tryDetectVersion();
        LoadingModList.of(List.of(), List.of(), List.of(), List.of(), Map.of());
        Bootstrap.bootStrap();
        layer =
                new RenderType(
                        "resident_parts_test",
                        PBRVertexFormats.PBR_TRIANGLE,
                        VertexFormat.Mode.QUADS,
                        256,
                        false,
                        false,
                        () -> {},
                        () -> {}) {};
    }

    @AfterEach
    void clearResources() {
        PartModelCapture.invalidate();
    }

    @Test
    void smallLiveAppearanceVersionsAreNotRejectedAt512AndRemainImmutable() {
        PartModelCapture.beginFrame(this, 1);
        var snapshot = PartModelCapture.Snapshot.read(List.of(cube(false)));
        var texture = new TextureHandle(1, 1);
        var policy = com.radiance.render.contract.SurfaceMaterial.ordinaryPolicy(0);
        var entries = new ArrayList<PartModelCapture.Entry>();
        for (int i = 0; i < 700; i++) {
            var entry =
                    PartModelCapture.localVersion(
                            snapshot, layer, texture, null, policy, i, 0, 0xff000000 | i);
            assertNotNull(entry, "Live appearance version " + i);
            entries.add(entry);
        }
        assertEquals(700, PartModelCapture.counters()[4]);
        PartModelCapture.beginFrame(this, 1);
        for (int i = 0; i < entries.size(); i++) {
            assertSame(
                    entries.get(i),
                    PartModelCapture.localVersion(
                            snapshot, layer, texture, null, policy, i, 0, 0xff000000 | i));
            assertEquals(24 * 128, entries.get(i).mesh().vertexBuffer().remaining());
        }
        assertSame(
                entries.getFirst(),
                PartModelCapture.localVersion(
                        snapshot, layer, texture, null, policy, 15728880, 0, 0xff000000));
        var replacement =
                PartModelCapture.localVersion(
                        snapshot, layer, new TextureHandle(1, 2), null, policy, 0, 0, 0xff000000);
        assertNotSame(entries.getFirst(), replacement, "Reused texture ID has a new generation");
        assertEquals(24 * 128, entries.getFirst().mesh().vertexBuffer().remaining());
    }

    @Test
    void bytePressureRetainsQueuedVersionsThenEvictsOnlyInALaterFrame() {
        PartModelCapture.beginFrame(this, 1);
        var source = PartModelCapture.Snapshot.read(List.of(cube(false)));
        var texture = new TextureHandle(1, 1);
        var policy = com.radiance.render.contract.SurfaceMaterial.ordinaryPolicy(0);
        var original =
                PartModelCapture.localVersion(source, layer, texture, null, policy, 0, 0, -1);
        // Other geometry occupies the rest of the shared pool. The 16 MiB part still
        // cannot replace a live draw, but fits exactly once that draw is no longer pinned.
        LocalGeometryCache.Index<String, String> other = LocalGeometryCache.WORLD.index(v -> {});
        try {
            assertNotNull(
                    other.admit("model", "live", LocalGeometryCache.WORLD_BUDGET - (16L << 20)));
            var full = new PartModelCapture.Snapshot(new float[32768 * 23], null);
            assertNull(PartModelCapture.localVersion(full, layer, texture, null, policy, 0, 0, -1));
            assertSame(
                    original,
                    PartModelCapture.localVersion(source, layer, texture, null, policy, 0, 0, -1));
            assertEquals(24 * 128, original.mesh().vertexBuffer().remaining());
            LocalGeometryCache.WORLD.beginFrame();
            PartModelCapture.beginFrame(this, 1);
            assertEquals("live", other.get("model"));
            assertNotNull(
                    PartModelCapture.localVersion(full, layer, texture, null, policy, 0, 0, -1));
            assertEquals(16 * 1024 * 1024, PartModelCapture.counters()[6]);
            assertEquals(1, PartModelCapture.counters()[4]);
            PartModelCapture.invalidate();
            assertEquals(0, PartModelCapture.counters()[6]);
            assertEquals("live", other.get("model"));
        } finally {
            other.clear();
        }
    }

    @Test
    void declaredLocalStructureDetectsReplacementAndOrderWithoutExpandingVerticesAgain() {
        var first = cube(false);
        var second = cube(true);
        var source = new ArrayList<>(List.of(first, second));
        var snapshot = PartModelCapture.Snapshot.read(source);
        assertTrue(snapshot.matchesStructure(source));
        assertEquals(snapshot.data.length * 4L, PartModelCapture.Snapshot.requiredBytes(source));
        source.set(0, cube(false));
        assertFalse(snapshot.matchesStructure(source));
        source.set(0, first);
        Collections.swap(source, 0, 1);
        assertFalse(snapshot.matchesStructure(source));
        source.clear();
        assertFalse(snapshot.matchesStructure(source));
        assertNotEquals(
                PartModelCapture.historyIdentity(1, 2, 0),
                PartModelCapture.historyIdentity(1, 2, 0) | (1L << 62));
    }

    @Test
    void ordinaryProvidersAllocateNoPartMapsAndCloseDropsExperimentState() {
        var ordinary = new StorageVertexConsumerProvider(0);
        try {
            assertNull(ordinary.partState);
        } finally {
            ordinary.close();
        }
        assertNull(ordinary.partState);

        var experimental = new StorageVertexConsumerProvider(0);
        try {
            var state = experimental.partState();
            state.occurrences.put(new Object(), 1);
            assertSame(state, experimental.partState());
            assertEquals(1, experimental.partState().occurrences.size());
        } finally {
            experimental.close();
        }
        assertNull(experimental.partState);
    }

    @Test
    void liveLayerIdentitySurvivesOtherChangesAndExpiredLayersCannotGrowWithoutBound() {
        var source =
                new PartModelCapture.Source(PartModelCapture.Snapshot.read(List.of(cube(false))));
        Object first = new Object();
        var identity = source.identity(first, 1);
        for (int i = 0; i < 63; i++) assertNotNull(source.identity(new Object(), 1));
        assertNull(source.identity(new Object(), 2));
        assertSame(identity, source.identity(first, 100));
        var replacement =
                new PartModelCapture.Source(PartModelCapture.Snapshot.read(List.of(cube(true))));
        assertNotEquals(identity.id, replacement.identity(first, 101).id);
        assertSame(identity, source.identity(first, 101));
        assertNotNull(source.identity(new Object(), 122));
        assertEquals(2, source.layers.size());
        assertSame(identity, source.identity(first, 122));
        source.identity(new Object(), 300);
        assertNotEquals(identity.id, source.identity(first, 300).id);
    }

    static ModelPart.Cube cube(boolean mirror) {
        return new ModelPart.Cube(
                8,
                16,
                -2,
                -3,
                -4,
                4,
                6,
                8,
                .1f,
                .2f,
                .3f,
                mirror,
                64,
                64,
                EnumSet.allOf(Direction.class));
    }

    static class Sink implements VertexConsumer {
        final List<float[]> vertices = new ArrayList<>();
        final List<int[]> appearance = new ArrayList<>();

        public void addVertex(
                float x,
                float y,
                float z,
                int color,
                float u,
                float v,
                int overlay,
                int light,
                float nx,
                float ny,
                float nz) {
            vertices.add(new float[] {x, y, z, u, v, nx, ny, nz});
            appearance.add(new int[] {color, overlay, light});
        }

        public VertexConsumer addVertex(float x, float y, float z) {
            throw new AssertionError("Unexpected separate vertex");
        }

        public VertexConsumer setColor(int r, int g, int b, int a) {
            throw new AssertionError();
        }

        public VertexConsumer setUv(float u, float v) {
            throw new AssertionError();
        }

        public VertexConsumer setUv1(int u, int v) {
            throw new AssertionError();
        }

        public VertexConsumer setUv2(int u, int v) {
            throw new AssertionError();
        }

        public VertexConsumer setNormal(float x, float y, float z) {
            throw new AssertionError();
        }
    }

    @Test
    void localSnapshotMatchesActualVanillaCubeForMovingAndMirroredParts() {
        for (boolean mirror : List.of(false, true))
            for (int tick = 0; tick < 25; tick++) {
                var source = List.of(cube(mirror), cube(!mirror));
                var snapshot = PartModelCapture.Snapshot.read(source);
                PoseStack pose = new PoseStack();
                pose.translate(3.2, -5.7, 1.1);
                pose.mulPose(new Quaternionf().rotationXYZ(tick * .035f, tick * -.067f, .5f));
                pose.scale(mirror ? -.7f : .7f, .7f, .7f);
                Sink original = new Sink(), cached = new Sink();
                int overlay =
                        switch (tick % 3) {
                            case 0 -> 10 << 16; // ordinary, no recoloring
                            case 1 -> 3 << 16; // living hurt red
                            default -> (10 << 16) | 15; // white flash at full intensity
                        };
                for (var cube : source)
                    cube.compile(pose.last(), original, 0x12ff34, overlay, 0x80aabbcc);
                snapshot.emit(cached, pose.last(), 0x12ff34, overlay, 0x80aabbcc);
                assertEquals(original.vertices.size(), cached.vertices.size());
                for (int i = 0; i < original.vertices.size(); i++) {
                    assertArrayEquals(original.vertices.get(i), cached.vertices.get(i), 1e-6f);
                    assertArrayEquals(original.appearance.get(i), cached.appearance.get(i));
                }
            }
    }

    @Test
    void laterSourceMutationCannotChangeAnAlreadyQueuedImmutableSnapshot() {
        var cube = cube(false);
        var list = new ArrayList<>(List.of(cube));
        var snapshot = PartModelCapture.Snapshot.read(list);
        Sink before = new Sink();
        snapshot.emit(before, new PoseStack().last(), 1, 2, 3);
        cube.polygons[0].vertices[0].pos.x += .25f;
        Sink after = new Sink();
        snapshot.emit(after, new PoseStack().last(), 1, 2, 3);
        for (int i = 0; i < before.vertices.size(); i++)
            assertArrayEquals(before.vertices.get(i), after.vertices.get(i));
        var changed = PartModelCapture.Snapshot.read(list);
        assertFalse(Arrays.equals(snapshot.data, changed.data));
        list.add(cube(true));
        assertFalse(changed.matchesStructure(list));
        list.clear();
        assertFalse(changed.matchesStructure(list));
    }

    @Test
    void newSnapshotsCaptureSourceNormalsAndUvAndRejectNonfiniteData() {
        var cube = cube(false);
        var source = List.of(cube);
        var snapshot = PartModelCapture.Snapshot.read(source);
        cube.polygons[0].normal.x += .5f;
        assertFalse(Arrays.equals(snapshot.data, PartModelCapture.Snapshot.read(source).data));
        snapshot = PartModelCapture.Snapshot.read(source);
        var v = cube.polygons[0].vertices[0];
        cube.polygons[0].vertices[0] = v.remap(.7f, .3f);
        assertFalse(Arrays.equals(snapshot.data, PartModelCapture.Snapshot.read(source).data));
        cube.polygons[0].normal.x = Float.NaN;
        assertNull(PartModelCapture.Snapshot.read(source));
    }

    @Test
    void historyDoesNotDependOnOtherPartsVisibilityOrAppearance() {
        long a = PartModelCapture.historyIdentity(24, 7, 0);
        assertEquals(a, PartModelCapture.historyIdentity(24, 7, 0));
        assertNotEquals(a, PartModelCapture.historyIdentity(24, 8, 0));
        assertNotEquals(a, PartModelCapture.historyIdentity(24, 7, 1));
        assertNotEquals(a, PartModelCapture.historyIdentity(25, 7, 0));
        assertNotEquals(a, RigidModelCapture.historyIdentity(24, 7, 0));
        assertNotEquals(
                PartModelCapture.historyIdentity(0xffff_ffffL, 0xff_ffff, 31),
                PartModelCapture.historyIdentity(0x7fff_ffffL, 0xff_ffff, 31));
        assertThrows(
                IllegalArgumentException.class, () -> PartModelCapture.historyIdentity(1, 2, 32));
    }
}
