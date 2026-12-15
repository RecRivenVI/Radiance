package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import java.util.List;
import net.minecraft.client.renderer.block.model.BakedQuad;
import net.minecraft.core.Direction;
import org.junit.jupiter.api.Test;

class BakedModelTakeoverTest {
    @Test
    void sameModelClassDoesNotDeclareAnImmutableResource() {
        var faces = new java.util.EnumMap<Direction, List<BakedQuad>>(Direction.class);
        for (var direction : Direction.values()) faces.put(direction, List.of());
        var model =
                new net.minecraft.client.resources.model.SimpleBakedModel(
                        List.of(),
                        faces,
                        true,
                        true,
                        true,
                        null,
                        null,
                        net.minecraft.client.renderer.block.model.ItemOverrides.EMPTY);
        BakedModelTakeover.publishModels(List.of(model));
        assertFalse(BakedModelTakeover.owns(model));
        BakedModelTakeover.declareBakedResource(model);
        BakedModelTakeover.publishModels(List.of(model));
        assertTrue(BakedModelTakeover.owns(model));
        BakedModelTakeover.publishModels(List.of());
        assertFalse(BakedModelTakeover.owns(model));
    }

    @Test
    void sourceRegistrationChecksTheWholeBudgetBeforeCopyingVertices() {
        var q = new BakedQuad(new int[32], -1, Direction.UP, null, true);
        var faces = new java.util.EnumMap<Direction, List<BakedQuad>>(Direction.class);
        for (var direction : Direction.values()) faces.put(direction, List.of());
        var model =
                new net.minecraft.client.resources.model.SimpleBakedModel(
                        List.of(q, q), faces, true, true, true, null, null, null);
        var before = BakedModelTakeover.counters();
        var resource = new BakedModelTakeover.Source(model, 512);
        assertEquals(2, resource.quads.size());
        assertEquals(512, resource.bytes);
        assertFalse(resource.hasTintedQuads);
        assertEquals(List.of(-1, -1), resource.untinted);
        assertArrayEquals(
                before,
                BakedModelTakeover.counters(),
                "Registering a source must not publish any mesh versions");
        var tintedQuad = new BakedQuad(new int[32], 0, Direction.UP, null, true);
        var tintedModel =
                new net.minecraft.client.resources.model.SimpleBakedModel(
                        List.of(q, tintedQuad), faces, true, true, true, null, null, null);
        var tintedResource = new BakedModelTakeover.Source(tintedModel, 512);
        assertTrue(tintedResource.hasTintedQuads);
        assertEquals(List.of(-1, -1), tintedResource.untinted);
        assertThrows(
                IllegalArgumentException.class, () -> new BakedModelTakeover.Source(model, 256));
        var oversized =
                new net.minecraft.client.resources.model.SimpleBakedModel(
                        java.util.Collections.nCopies(65537, q),
                        faces,
                        true,
                        true,
                        true,
                        null,
                        null,
                        null);
        assertThrows(
                IllegalArgumentException.class,
                () -> new BakedModelTakeover.Source(oversized, 32L * 1024 * 1024));
    }

    private static BakedModelTakeover.Source source(List<BakedQuad> quads) {
        var faces = new java.util.EnumMap<Direction, List<BakedQuad>>(Direction.class);
        for (var direction : Direction.values()) faces.put(direction, List.of());
        var model =
                new net.minecraft.client.resources.model.SimpleBakedModel(
                        quads, faces, true, true, true, null, null, null);
        return new BakedModelTakeover.Source(model, quads.size() * 256L);
    }

    private static List<RigidModelCapture.Quad> emitted(
            BakedModelTakeover.Source source, BakedModelTakeover.Appearance input) {
        var pose = new com.mojang.blaze3d.vertex.PoseStack().last();
        var recorder = new RigidModelCapture.Recorder(null, pose);
        source.emit(input, recorder, pose);
        assertFalse(recorder.fallback);
        return recorder.recipe();
    }

    @Test
    void itemAppearanceKeepsArgbAlphaAndExistingVertexColour() {
        var plain = new BakedQuad(new int[32], -1, Direction.UP, null, true);
        var tinted = new BakedQuad(new int[32], 2, Direction.DOWN, null, false);
        var input = new BakedModelTakeover.Appearance(456, true, 1, 1, 1, List.of(-1, 0x80402010));
        var recipe = emitted(source(List.of(plain, tinted)), input);
        assertArrayEquals(new float[] {1, 1, 1, 1}, recipe.getFirst().color);
        assertArrayEquals(
                new float[] {64 / 255f, 32 / 255f, 16 / 255f, 128 / 255f}, recipe.getLast().color);
        assertTrue(recipe.getLast().existing);
        assertArrayEquals(new int[4], recipe.getLast().lights);
        assertEquals(456, recipe.getLast().overlay);
    }

    @Test
    void frameModelColourOnlyTintsMarkedFacesAndDoesNotReadExistingColour() {
        var a = new BakedQuad(new int[32], -1, Direction.UP, null, true);
        var b = new BakedQuad(new int[32], 0, Direction.UP, null, true);
        var recipe =
                emitted(
                        source(List.of(a, b)),
                        new BakedModelTakeover.Appearance(
                                8, false, .2f, .4f, .6f, List.of(-1, -1)));
        assertArrayEquals(new float[] {1, 1, 1, 1}, recipe.getFirst().color);
        assertArrayEquals(new float[] {.2f, .4f, .6f, 1}, recipe.getLast().color);
        assertFalse(recipe.getLast().existing);
        assertArrayEquals(new float[] {1, 1, 1, 1}, recipe.getLast().brightness);
    }

    @Test
    void colourVersionsUseTheSamePublishedSnapshotWithoutCrossTalk() {
        var quad = new BakedQuad(new int[32], 0, Direction.NORTH, null, true);
        var source = source(List.of(quad));
        var red = new BakedModelTakeover.Appearance(21, true, 1, 1, 1, List.of(0xffff0000));
        var blue = new BakedModelTakeover.Appearance(22, true, 1, 1, 1, List.of(0xff0000ff));
        var first = emitted(source, red);
        var second = emitted(source, blue);
        assertFalse(RigidModelCapture.same(first, second));
        assertTrue(RigidModelCapture.same(first, emitted(source, red)));
        assertArrayEquals(new float[] {1, 0, 0, 1}, first.getFirst().color);
        assertArrayEquals(new float[] {0, 0, 1, 1}, second.getFirst().color);
        assertEquals(21, first.getFirst().overlay);
        assertEquals(22, second.getFirst().overlay);
    }

    @Test
    void publishedRecipeOwnsVerticesInsteadOfCachingTheLastWorldPose() {
        var vertices = new int[32];
        vertices[0] = Float.floatToIntBits(.125f);
        var quad = new BakedQuad(vertices, -1, Direction.NORTH, null, true);
        var source = source(List.of(quad));
        vertices[0] = 99;
        var recipe =
                emitted(source, new BakedModelTakeover.Appearance(0, true, 1, 1, 1, List.of(-1)));
        assertEquals(Float.floatToIntBits(.125f), recipe.getFirst().vertices[0]);
    }
}
