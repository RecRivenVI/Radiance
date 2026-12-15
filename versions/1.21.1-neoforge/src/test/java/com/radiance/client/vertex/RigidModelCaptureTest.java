package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.*;
import com.radiance.render.contract.TextureHandle;
import it.unimi.dsi.fastutil.objects.Object2ObjectLinkedOpenCustomHashMap;
import java.util.*;
import net.minecraft.client.model.geom.ModelPart;
import net.minecraft.client.renderer.block.model.BakedQuad;
import net.minecraft.core.Direction;
import org.joml.Matrix4f;
import org.junit.jupiter.api.Test;

class RigidModelCaptureTest {
    @Test
    void layersShareOnlyTheSamePartAndPoseInFirstAppearanceOrder() {
        var groups =
                new Object2ObjectLinkedOpenCustomHashMap<BoundPartCapture.Part, List<Integer>>(
                        1, BoundPartCapture.PART_POSES);
        var head = new ModelPart(List.of(), Map.of());
        var body = new ModelPart(List.of(), Map.of());
        var pose = new PoseStack();
        var scratch = BoundPartCapture.Scratch.borrow();
        var original = scratch.snapshot(head, pose.last(), -1);
        var tint = scratch.snapshot(head, pose.last(), 0xff00ff00);
        var other = scratch.snapshot(body, pose.last(), -1);
        pose.translate(.01f, 0, 0);
        var moved = scratch.snapshot(head, pose.last(), -1);
        int i = 0;
        for (var part : List.of(original, other, tint, moved, tint))
            groups.merge(part, List.of(i++), BoundPartCapture::appendLayer);
        assertEquals(
                List.of(List.of(0, 2, 4), List.of(1), List.of(3)),
                new ArrayList<>(groups.values()));
        groups.clear();
        groups.merge(tint, List.of(5), BoundPartCapture::appendLayer);
        assertEquals(List.of(5), groups.get(original));
        assertEquals(0f, original.pose().pose().m30());
        assertEquals(.01f, moved.pose().pose().m30());
        scratch.release();
    }

    @Test
    void publicationKeepsDrawBeyondFrameAndThroughDeferredRelease() {
        var pose = new Matrix4f();
        RigidModelCapture.beginDrawFrame();
        RigidModelCapture.Draw published;
        try {
            published = RigidModelCapture.draw(null, pose, 1);
            published.retainForPublication();
        } finally {
            RigidModelCapture.endDrawFrame();
        }

        RigidModelCapture.beginDrawFrame();
        try {
            assertNotSame(published, RigidModelCapture.draw(null, pose, 2));
            published.releaseFromPublication();
            assertNotSame(published, RigidModelCapture.draw(null, pose, 3));
        } finally {
            RigidModelCapture.endDrawFrame();
        }

        RigidModelCapture.beginDrawFrame();
        try {
            RigidModelCapture.draw(null, pose, 4);
            assertSame(published, RigidModelCapture.draw(null, pose, 5));
        } finally {
            RigidModelCapture.endDrawFrame();
        }
    }

    static BakedQuad quad() {
        return new BakedQuad(new int[32], -1, Direction.UP, null, true);
    }

    static void emit(VertexConsumer c, PoseStack.Pose p, BakedQuad q) {
        c.putBulkData(
                p,
                q,
                new float[] {1, 1, 1, 1},
                .5f,
                .6f,
                .7f,
                .8f,
                new int[] {1, 2, 3, 4},
                7,
                true);
    }

    static class Sink implements VertexConsumer {
        final List<String> calls = new ArrayList<>();
        final int[][] lightSequence;
        int quads;
        int captured;

        Sink(int[]... lightSequence) {
            this.lightSequence = lightSequence;
        }

        @Override
        public void putBulkData(
                PoseStack.Pose p,
                BakedQuad q,
                float[] b,
                float r,
                float g,
                float blue,
                float a,
                int[] l,
                int o,
                boolean existing) {
            captured = q.getVertices()[0];
            calls.add("quad");
            assertEquals(.8f, a);
            assertEquals(7, o);
            assertArrayEquals(lightSequence.length == 0 ? new int[4] : lightSequence[quads++], l);
            assertTrue(existing);
        }

        public VertexConsumer addVertex(float x, float y, float z) {
            calls.add("vertex");
            return this;
        }

        public VertexConsumer setColor(int r, int g, int b, int a) {
            return this;
        }

        public VertexConsumer setUv(float u, float v) {
            return this;
        }

        public VertexConsumer setUv1(int u, int v) {
            return this;
        }

        public VertexConsumer setUv2(int u, int v) {
            return this;
        }

        public VertexConsumer setNormal(float x, float y, float z) {
            return this;
        }
    }

    @Test
    void localRecipeSkipsExpansionAndOwnsMutableSource() {
        Sink sink = new Sink();
        var pose = new PoseStack().last();
        var recorder = new RigidModelCapture.Recorder(sink, pose);
        BakedQuad q = quad();
        q.getVertices()[0] = 42;
        emit(recorder, pose, q);
        assertTrue(sink.calls.isEmpty());
        q.getVertices()[0] = 99;
        recorder.flush();
        assertEquals(42, sink.captured);
        recorder.flush();
        assertEquals(List.of("quad"), sink.calls);
    }

    @Test
    void warmRecipeUsesIssuedInputsWithoutCloningOrExpanding() {
        var pose = new PoseStack().last();
        var source = quad();
        source.getVertices()[0] = 42;
        var cold = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(cold, pose, source);
        var recipe = List.copyOf(cold.recipe());
        Sink sink = new Sink();
        var warm = new RigidModelCapture.Recorder(sink, pose, recipe);
        emit(warm, pose, source);
        assertSame(recipe, warm.recipe());
        assertTrue(warm.quads.isEmpty());
        assertTrue(sink.calls.isEmpty());
        source.getVertices()[0] = 99;
        warm.flush();
        assertEquals(42, sink.captured);
        assertEquals(List.of("quad"), sink.calls);
    }

    @Test
    void changedRecipeRetainsAlreadyIssuedPrefixAndOwnsTheDivergence() {
        var pose = new PoseStack().last();
        var source = quad();
        var cold = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(cold, pose, source);
        emit(cold, pose, source);
        var recipe = List.copyOf(cold.recipe());
        var warm = new RigidModelCapture.Recorder(new Sink(), pose, recipe);
        emit(warm, pose, source);
        source.getVertices()[0] = 7;
        emit(warm, pose, source);
        source.getVertices()[0] = 8;
        var changed = warm.recipe();
        assertEquals(2, changed.size());
        assertSame(recipe.getFirst(), changed.getFirst());
        assertEquals(7, changed.get(1).vertices[0]);
        assertFalse(RigidModelCapture.same(recipe, changed));
    }

    @Test
    void warmRecipeFallbackReplaysMatchedFacesBeforeUnsupportedDraws() {
        var pose = new PoseStack().last();
        var cold = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(cold, pose, quad());
        Sink sink = new Sink(new int[4], new int[] {1, 2, 3, 4});
        var warm = new RigidModelCapture.Recorder(sink, pose, List.copyOf(cold.recipe()));
        emit(warm, pose, quad());
        warm.addVertex(1, 2, 3);
        emit(warm, pose, quad());
        assertEquals(List.of("quad", "vertex", "quad"), sink.calls);
        assertTrue(warm.fallback);
    }

    @Test
    void addedAndRemovedFacesCannotReuseAWholeCachedRecipe() {
        var pose = new PoseStack().last();
        var cold = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(cold, pose, quad());
        emit(cold, pose, quad());
        var recipe = List.copyOf(cold.recipe());
        var shortened = new RigidModelCapture.Recorder(new Sink(), pose, recipe);
        emit(shortened, pose, quad());
        assertEquals(1, shortened.recipe().size());
        assertNotSame(recipe, shortened.recipe());
        var extended = new RigidModelCapture.Recorder(new Sink(), pose, recipe);
        for (int i = 0; i < 3; i++) emit(extended, pose, quad());
        assertEquals(3, extended.recipe().size());
        assertNotSame(recipe, extended.recipe());
        var empty = new RigidModelCapture.Recorder(new Sink(), pose, recipe);
        assertTrue(empty.recipe().isEmpty());
    }

    @Test
    void warmRecipeKeepsMaterialEffectsAndIgnoresRasterLight() {
        var pose = new PoseStack().last();
        BakedQuad source = quad();
        var cold = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(cold, pose, source);
        var recipe = List.copyOf(cold.recipe());
        for (int changed = 0; changed < 5; changed++) {
            var warm = new RigidModelCapture.Recorder(new Sink(), pose, recipe);
            warm.putBulkData(
                    pose,
                    source,
                    new float[] {changed == 0 ? -0.0f : 1, 1, 1, 1},
                    changed == 1 ? .25f : .5f,
                    .6f,
                    .7f,
                    .8f,
                    new int[] {changed == 2 ? 5 : 1, 2, 3, 4},
                    changed == 3 ? 8 : 7,
                    changed != 4);
            assertEquals(changed == 2, RigidModelCapture.same(recipe, warm.recipe()));
        }
        var zero = new RigidModelCapture.Recorder(new Sink(), pose);
        zero.putBulkData(
                pose,
                source,
                new float[] {0, 1, 1, 1},
                .5f,
                .6f,
                .7f,
                .8f,
                new int[] {1, 2, 3, 4},
                7,
                true);
        var negative = new RigidModelCapture.Recorder(new Sink(), pose, List.copyOf(zero.recipe()));
        negative.putBulkData(
                pose,
                source,
                new float[] {-0.0f, 1, 1, 1},
                .5f,
                .6f,
                .7f,
                .8f,
                new int[] {1, 2, 3, 4},
                7,
                true);
        assertFalse(RigidModelCapture.same(zero.recipe(), negative.recipe()));
    }

    @Test
    void unsupportedOperationsReplayBeforeForwardingInOriginalOrder() {
        Sink sink = new Sink(new int[4], new int[] {1, 2, 3, 4});
        var pose = new PoseStack().last();
        var recorder = new RigidModelCapture.Recorder(sink, pose);
        emit(recorder, pose, quad());
        recorder.addVertex(1, 2, 3);
        emit(recorder, pose, quad());
        assertEquals(List.of("quad", "vertex", "quad"), sink.calls);
        assertTrue(recorder.fallback);
    }

    @Test
    void changedPoseAndCustomQuadRetainFallback() {
        Sink sink = new Sink(new int[4], new int[] {1, 2, 3, 4}, new int[] {1, 2, 3, 4});
        PoseStack pose = new PoseStack();
        var recorder = new RigidModelCapture.Recorder(sink, pose.last());
        emit(recorder, pose.last(), quad());
        pose.translate(1, 0, 0);
        emit(recorder, pose.last(), quad());
        assertTrue(recorder.fallback);
        assertEquals(2, sink.calls.size());
        recorder = new RigidModelCapture.Recorder(sink, pose.last());
        emit(recorder, pose.last(), new BakedQuad(new int[32], -1, Direction.UP, null, true) {});
        assertTrue(recorder.fallback);
    }

    @Test
    void emittedGeometryKeepsItsPoseWhenCallerChangesStackAfterLastQuad() {
        PoseStack source = new PoseStack();
        source.translate(2, 3, 4);
        var recorder = new RigidModelCapture.Recorder(new Sink(), source.last());
        emit(recorder, source.last(), quad());
        source.translate(5, 6, 7);
        assertEquals(2, recorder.pose.pose().m30());
        assertEquals(3, recorder.pose.pose().m31());
        assertEquals(4, recorder.pose.pose().m32());
        assertFalse(recorder.fallback);
    }

    @Test
    void appearanceAndSourceMutationInvalidateLocalRecipe() {
        var pose = new PoseStack().last();
        BakedQuad q = quad();
        var a = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(a, pose, q);
        var b = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(b, pose, q);
        assertTrue(RigidModelCapture.same(a.quads, b.quads));
        q.getVertices()[3] = 0x80ff8080;
        var c = new RigidModelCapture.Recorder(new Sink(), pose);
        emit(c, pose, q);
        assertFalse(RigidModelCapture.same(a.quads, c.quads));
        c.quads.getFirst().lights[0] = 0xFFFF;
        assertFalse(RigidModelCapture.same(b.quads, c.quads));

        var healthy = new RigidModelCapture.Recorder(new Sink(), pose);
        healthy.putBulkData(
                pose,
                q,
                new float[] {1, 1, 1, 1},
                1,
                1,
                1,
                1,
                new int[] {1, 2, 3, 4},
                10 << 16,
                true);
        var hurt = new RigidModelCapture.Recorder(new Sink(), pose);
        hurt.putBulkData(
                pose,
                q,
                new float[] {1, 1, 1, 1},
                1,
                1,
                1,
                1,
                new int[] {1, 2, 3, 4},
                3 << 16,
                true);
        assertFalse(RigidModelCapture.same(healthy.quads, hurt.quads));
        var changedTint = new RigidModelCapture.Recorder(new Sink(), pose);
        changedTint.putBulkData(
                pose,
                q,
                new float[] {1, 1, 1, 1},
                .5f,
                1,
                1,
                1,
                new int[] {1, 2, 3, 4},
                3 << 16,
                true);
        assertFalse(RigidModelCapture.same(hurt.quads, changedTint.quads));
    }

    @Test
    void affineNormalsAcceptedWhileStaleNormalAndSingularPosesAreRejected() {
        PoseStack p = new PoseStack();
        assertTrue(RigidModelCapture.compatiblePose(p.last()));
        p.translate(3, 4, 5);
        p.scale(-.5f, .5f, .5f);
        assertTrue(RigidModelCapture.compatiblePose(p.last()));
        p.scale(2, 1, 1);
        assertTrue(RigidModelCapture.compatiblePose(p.last()));
        p = new PoseStack();
        p.last().pose().m10(.1f);
        assertFalse(RigidModelCapture.compatiblePose(p.last()));
        p = new PoseStack();
        p.scale(0, 0, 0);
        assertFalse(RigidModelCapture.compatiblePose(p.last()));
    }

    @Test
    void batchRecordsMatchTheNativeLayoutAndShareGroupNames() {
        var owner = new TextureHandle(9, 4);
        var input = java.nio.ByteBuffer.allocateDirect(1024);
        var other = java.nio.ByteBuffer.allocateDirect(512);
        try (var batch = new RigidModelCapture.Batch(2)) {
            long model = (0x1122L << 32) | 5, history = Long.MIN_VALUE | 7;
            batch.add(
                    model,
                    history,
                    5,
                    owner,
                    input,
                    8,
                    1.5,
                    -2.5,
                    3.25,
                    0x40,
                    new org.joml.Matrix4f().translation(1, 2, 3),
                    "entity_cutout");
            batch.add(
                    2L << 32,
                    Long.MIN_VALUE | 8,
                    6,
                    owner,
                    other,
                    4,
                    0,
                    0,
                    0,
                    1,
                    new org.joml.Matrix4f(),
                    "entity_cutout");
            var r = batch.records();
            assertEquals(model, r.getLong(0));
            assertEquals(history, r.getLong(8));
            assertEquals(org.lwjgl.system.MemoryUtil.memAddress(input), r.getLong(16));
            assertEquals(1.5, r.getDouble(24));
            assertEquals(-2.5, r.getDouble(32));
            assertEquals(3.25, r.getDouble(40));
            assertEquals(1f, r.getFloat(48)); // column-major m00
            assertEquals(1f, r.getFloat(48 + 12 * 4));
            assertEquals(2f, r.getFloat(48 + 13 * 4));
            assertEquals(3f, r.getFloat(48 + 14 * 4));
            assertEquals(5, r.getInt(112));
            assertEquals(9, r.getInt(116));
            assertEquals(8, r.getInt(120));
            assertEquals(0x40, r.getInt(124));
            assertEquals(0, r.getInt(128));
            assertEquals(0, r.getInt(132));
            assertEquals(
                    org.lwjgl.system.MemoryUtil.memAddress(other),
                    r.getLong(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES + 16));
            assertEquals(
                    0, r.getInt(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES + 128));
            for (int channel = 0; channel < 4; channel++) {
                assertEquals(1f, r.getFloat(136 + 4 * channel));
                assertEquals(
                        1f,
                        r.getFloat(
                                com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES
                                        + 136
                                        + 4 * channel));
            }
            assertEquals(List.of("entity_cutout"), batch.groups());
            assertEquals(2, batch.count());
            assertThrows(
                    IllegalStateException.class,
                    () ->
                            batch.add(
                                    model,
                                    history,
                                    5,
                                    owner,
                                    input,
                                    4,
                                    0,
                                    0,
                                    0,
                                    1,
                                    new org.joml.Matrix4f(),
                                    "other"));
        }
    }

    @Test
    void visibilityChangesCannotReuseShiftedPartHistory() {
        long first = RigidModelCapture.historyIdentity(23, 2, 0);
        long second = RigidModelCapture.historyIdentity(23, 2, 1);
        long remaining = RigidModelCapture.historyIdentity(23, 1, 0);
        assertNotEquals(first, second);
        assertNotEquals(first, remaining);
        assertNotEquals(second, remaining);
        assertEquals(first, RigidModelCapture.historyIdentity(23, 2, 0));
        assertNotEquals(first, RigidModelCapture.historyIdentity(24, 2, 0));
        assertNotEquals(
                RigidModelCapture.historyIdentity(0xffff_ffffL, 1024, 1023),
                RigidModelCapture.historyIdentity(0x7fff_ffffL, 1024, 1023));
        assertTrue(first < 0);
        assertThrows(
                IllegalArgumentException.class, () -> RigidModelCapture.historyIdentity(23, 1, 1));
    }
}
