package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.*;

import java.nio.*;
import org.junit.jupiter.api.*;

class PersistentInstancesTest {
    @Test
    void retirementFromAnotherThreadWaitsForSubmissionBoundary() throws InterruptedException {
        var owner = new Object();
        var data =
                ByteBuffer.allocateDirect(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES)
                        .order(ByteOrder.nativeOrder());
        PersistentInstances.accepted(91, owner, data, 0, "base");
        Thread worker = new Thread(() -> PersistentInstances.removeOwner(owner));
        worker.start();
        worker.join();
        assertTrue(PersistentInstances.known(91));
        assertArrayEquals(new long[] {91}, PersistentInstances.removals());
        assertFalse(PersistentInstances.known(91));
    }

    @Test
    void wordComparisonKeepsEveryContentByteAndIgnoresOnlyTransportFields() {
        int stride = com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES;
        var data = ByteBuffer.allocateDirect(stride + 8).order(ByteOrder.nativeOrder());
        for (int i = 0; i < stride; ++i) data.put(8 + i, (byte) i);
        PersistentInstances.accepted(97, new Object(), data, 8, "base");
        for (int i = 0; i < stride; ++i) {
            byte original = data.get(8 + i);
            data.put(8 + i, (byte) (original ^ 0x80));
            boolean content = i < 16 || i >= 24 && i < 128 || i >= 132;
            assertEquals(content, PersistentInstances.changed(97, data, 8, "base"), "byte " + i);
            data.put(8 + i, original);
        }
        data.order(
                ByteOrder.nativeOrder() == ByteOrder.LITTLE_ENDIAN
                        ? ByteOrder.BIG_ENDIAN
                        : ByteOrder.LITTLE_ENDIAN);
        assertFalse(PersistentInstances.changed(97, data, 8, "base"));
    }

    @Test
    void acceptedSnapshotDoesNotAliasReusedStagingAndOwnerReplacementRetiresIndependently() {
        var data =
                ByteBuffer.allocateDirect(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES)
                        .order(ByteOrder.nativeOrder());
        Object first = new Object(), second = new Object();
        data.putDouble(24, 1);
        PersistentInstances.accepted(73, first, data, 0, "base");
        data.putDouble(24, 2);
        assertTrue(PersistentInstances.changed(73, data, 0, "base"));
        data.putDouble(24, 1);
        assertFalse(PersistentInstances.changed(73, data, 0, "base"));
        data.putDouble(24, 2);
        PersistentInstances.accepted(73, second, data, 0, "base");
        data.putDouble(24, 9);
        assertTrue(PersistentInstances.changed(73, data, 0, "base"));
        data.putDouble(24, 2);
        assertFalse(PersistentInstances.changed(73, data, 0, "base"));
        PersistentInstances.removeOwner(first);
        assertTrue(PersistentInstances.known(73));
        PersistentInstances.removeOwner(second);
        assertFalse(PersistentInstances.known(73));
    }

    @AfterEach
    void clear() {
        PersistentInstances.invalidate();
        RenderRoutes.stop();
    }

    @Test
    void acceptedDefaultAppearanceTracksChangesInEachFieldGroup() {
        long id = 17;
        var owner = new Object();
        var pose = new org.joml.Matrix4f();
        var colour = com.radiance.render.contract.DrawStateSnapshot.IDENTITY;
        int colourOffset = com.radiance.render.contract.RenderAbi.RIGID_COLOUR_OFFSET;
        int surfaceOffset = com.radiance.render.contract.RenderAbi.RIGID_SURFACE_OFFSET;
        var packet =
                ByteBuffer.allocateDirect(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES)
                        .order(ByteOrder.nativeOrder());
        pose.get(48, packet);
        java.util.function.BooleanSupplier matchesDefault =
                () ->
                        PersistentInstances.matches(
                                id,
                                owner,
                                0,
                                0,
                                0,
                                0,
                                0,
                                0,
                                0,
                                0,
                                pose,
                                "base",
                                colour,
                                0,
                                LocalSurface.NONE,
                                0);

        colour.writeColour(packet, colourOffset);
        LocalSurface.NONE.write(packet, surfaceOffset);
        PersistentInstances.accepted(id, owner, packet, 0, "base");
        assertTrue(matchesDefault.getAsBoolean());

        packet.putFloat(colourOffset, .5f);
        PersistentInstances.accepted(id, owner, packet, 0, "base");
        assertFalse(matchesDefault.getAsBoolean());

        colour.writeColour(packet, colourOffset);
        packet.putInt(surfaceOffset + 4, 1);
        PersistentInstances.accepted(id, owner, packet, 0, "base");
        assertFalse(matchesDefault.getAsBoolean());

        LocalSurface.NONE.write(packet, surfaceOffset);
        PersistentInstances.accepted(id, owner, packet, 0, "base");
        assertTrue(matchesDefault.getAsBoolean());
    }

    @Test
    void retiringAnAtlasDrawLeavesTheSameOwnersBodyAccepted() {
        Object owner = new Object();
        var packet = ByteBuffer.allocate(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES);
        long body = 61, glyph = 62;
        PersistentInstances.accepted(body, owner, packet, 0, "board");
        PersistentInstances.accepted(glyph, owner, packet, 0, "text");

        PersistentInstances.remove(glyph, new Object());
        assertTrue(PersistentInstances.known(glyph));
        PersistentInstances.remove(glyph, owner);
        assertArrayEquals(new long[] {glyph}, PersistentInstances.removals());
        assertFalse(PersistentInstances.known(glyph));
        assertFalse(PersistentInstances.changed(body, packet, 0, "board"));
    }

    @Test
    void unchangedParametersSurviveAnEmptyViewAndOnlyRealChangesResubmit() {
        Object owner = new Object();
        long id = Long.MIN_VALUE | 71;
        ByteBuffer packet =
                ByteBuffer.allocateDirect(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES)
                        .order(ByteOrder.nativeOrder());
        packet.putLong(0, 77).putLong(8, id).putLong(16, 1234).putDouble(24, 2).putFloat(136, 1);
        assertTrue(PersistentInstances.changed(id, packet, 0, "base"));
        PersistentInstances.accepted(id, owner, packet, 0, "base");
        assertFalse(PersistentInstances.changed(id, packet, 0, "base"));
        // JNI group-table offsets and a source buffer address are not instance state.
        packet.putLong(16, 8888).putInt(128, 9);
        assertFalse(PersistentInstances.changed(id, packet, 0, "base"));
        PersistentInstances.selected(0);
        assertEquals(1, PersistentInstances.counters()[0]);
        packet.putDouble(24, 3);
        assertTrue(PersistentInstances.changed(id, packet, 0, "base"));
        packet.putDouble(24, 2).putFloat(136, .5f);
        assertTrue(PersistentInstances.changed(id, packet, 0, "base"));
        packet.putFloat(136, 1);
        assertTrue(PersistentInstances.changed(id, packet, 0, "coating"));
        PersistentInstances.removeOwner(owner);
        assertEquals(0, PersistentInstances.counters()[0]);
        assertArrayEquals(new long[] {id}, PersistentInstances.removals());
    }

    @Test
    void acceptedSourceStateIsComparedBeforePackingAndSpacePoseIsNotInstanceContent() {
        Object owner = new Object();
        long id = Long.MIN_VALUE | 92;
        var pose = new org.joml.Matrix4f().translation(1, 2, 3).rotateY(.4f);
        var colour = com.radiance.render.contract.DrawStateSnapshot.IDENTITY;
        var packet =
                ByteBuffer.allocateDirect(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES)
                        .order(ByteOrder.nativeOrder());
        packet.putLong(0, 7).putLong(8, id).putDouble(24, 3).putDouble(32, 4).putDouble(40, 5);
        pose.get(48, packet);
        packet.putInt(112, 2).putInt(116, 3).putInt(120, 4).putInt(124, 8).putLong(152, 11);
        colour.writeColour(packet, 136);
        LocalSurface.NONE.write(
                packet, com.radiance.render.contract.RenderAbi.RIGID_SURFACE_OFFSET);
        PersistentInstances.accepted(id, owner, packet, 0, "surface");
        assertTrue(
                PersistentInstances.matches(
                        id,
                        owner,
                        7,
                        2,
                        3,
                        4,
                        3,
                        4,
                        5,
                        8,
                        pose,
                        "surface",
                        colour,
                        11,
                        LocalSurface.NONE,
                        0));
        assertFalse(
                PersistentInstances.matches(
                        id,
                        new Object(),
                        7,
                        2,
                        3,
                        4,
                        3,
                        4,
                        5,
                        8,
                        pose,
                        "surface",
                        colour,
                        11,
                        LocalSurface.NONE,
                        0));
        assertFalse(
                PersistentInstances.matches(
                        id,
                        owner,
                        7,
                        2,
                        3,
                        4,
                        3,
                        4,
                        5,
                        8,
                        pose,
                        "surface",
                        colour,
                        12,
                        LocalSurface.NONE,
                        0));
        pose.rotateY(.1f);
        assertFalse(
                PersistentInstances.matches(
                        id,
                        owner,
                        7,
                        2,
                        3,
                        4,
                        3,
                        4,
                        5,
                        8,
                        pose,
                        "surface",
                        colour,
                        11,
                        LocalSurface.NONE,
                        0));
        PersistentInstances.refused(id);
        assertFalse(
                PersistentInstances.matches(
                        id,
                        owner,
                        7,
                        2,
                        3,
                        4,
                        3,
                        4,
                        5,
                        8,
                        pose,
                        "surface",
                        colour,
                        11,
                        LocalSurface.NONE,
                        0));
    }

    @Test
    void aReplacementPacketInvalidatesPreviouslyMatchedSurfaceAndColour() {
        var owner = new Object();
        long id = Long.MIN_VALUE | 93;
        var pose = new org.joml.Matrix4f();
        var colour = new com.radiance.render.contract.DrawStateSnapshot(0, 1, .7f, .2f, .4f, 1);
        int surfaceOffset = com.radiance.render.contract.RenderAbi.RIGID_SURFACE_OFFSET;
        var packet =
                ByteBuffer.allocateDirect(com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES)
                        .order(ByteOrder.nativeOrder());
        packet.putLong(0, 9).putLong(8, id);
        pose.get(48, packet);
        colour.writeColour(packet, com.radiance.render.contract.RenderAbi.RIGID_COLOUR_OFFSET);
        LocalSurface.NONE.write(packet, surfaceOffset);
        java.util.function.BooleanSupplier matches =
                () ->
                        PersistentInstances.matches(
                                id,
                                owner,
                                9,
                                0,
                                0,
                                0,
                                0,
                                0,
                                0,
                                0,
                                pose,
                                "surface",
                                colour,
                                0,
                                LocalSurface.NONE,
                                0);
        PersistentInstances.accepted(id, owner, packet, 0, "surface");
        assertTrue(matches.getAsBoolean());
        assertTrue(matches.getAsBoolean());
        int original = packet.getInt(surfaceOffset);
        packet.putInt(surfaceOffset, original ^ 1);
        PersistentInstances.accepted(id, owner, packet, 0, "surface");
        assertFalse(matches.getAsBoolean());
        packet.putInt(surfaceOffset, original);
        PersistentInstances.accepted(id, owner, packet, 0, "surface");
        assertTrue(matches.getAsBoolean());
        packet.putFloat(com.radiance.render.contract.RenderAbi.RIGID_COLOUR_OFFSET, .8f);
        PersistentInstances.accepted(id, owner, packet, 0, "surface");
        assertFalse(matches.getAsBoolean());
    }

    @Test
    void aBudgetRefusalDoesNotPretendTheBackendRetainedTheInstance() {
        ByteBuffer packet =
                ByteBuffer.allocateDirect(
                        com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES);
        Object owner = new Object();
        PersistentInstances.accepted(1, owner, packet, 0, "base");
        PersistentInstances.refused(1);
        assertTrue(PersistentInstances.changed(1, packet, 0, "base"));
        assertEquals(0, PersistentInstances.removals().length);
    }

    @Test
    void nativeVersionMismatchIsRejectedBeforeAnyGpuUse() {
        assertThrows(
                IllegalStateException.class,
                () -> RenderPlatform.initializeNative(RenderPlatform.API_VERSION + 1));
    }

    @Test
    void onDemandCountersKeepRejectedAndUnseenDrawsDistinct() {
        assertNull(RenderRoutes.request("ENTITY", "source", "DIRECT", "WORLD"));
        RenderRoutes.start();
        try (var scope =
                com.radiance.api.audit.DrawingAudit.begin("ENTITY", "source", "DIRECT", "WORLD")) {
            com.radiance.api.audit.DrawingAudit.consumed("native.scene");
        }
        var refused = RenderRoutes.request("GUI", "unknown", "CAPTURE", "UI");
        refused.rejected("Unsupported program");
        refused.close();
        var rows = RenderRoutes.snapshot();
        assertEquals(2, rows.size());
        assertEquals(1, rows.getFirst().submitted());
        assertEquals(0, rows.getFirst().rejected());
        assertEquals(1, rows.getLast().rejected());
        assertEquals("Unsupported program", rows.getLast().reason());
    }

    @Test
    void delayedSectionCompletionCannotEnterANewStatusWindow() {
        RenderRoutes.start();
        var old = RenderRoutes.request("SECTION", "worker", "DIRECT", "WORLD");
        RenderRoutes.stop();
        RenderRoutes.start();
        old.submitted("native.section.enqueue");
        old.close();
        assertTrue(RenderRoutes.snapshot().isEmpty());
    }

    @Test
    void viewInputsCannotBeMutatedAfterSampling() {
        var matrix = new org.joml.Matrix4f().translation(1, 2, 3);
        float[] fog = {1, 2, 3, 4};
        var view =
                new WorldView(
                        matrix, matrix, matrix, matrix, 0, 1, true, 0, 1, fog, 0, 0, 1, 2, 3, 4);
        matrix.identity();
        fog[0] = 99;
        var packet =
                ByteBuffer.allocateDirect(
                                com.radiance.render.contract.RenderAbi.WORLD_UNIFORM_WIRE_BYTES)
                        .order(ByteOrder.nativeOrder());
        view.write(packet);
        assertEquals(1, packet.getFloat(48));
        assertEquals(1, packet.getFloat(480));
        packet.putFloat(48, 0);
        packet.putFloat(480, 0);
        view.write(packet);
        assertEquals(1, packet.getFloat(48));
        assertEquals(1, packet.getFloat(480));
    }

    @Test
    void viewWireMatchesTheFullUniformPrefixWithoutChangingBufferPosition() {
        var view =
                new WorldView(
                        new org.joml.Matrix4f().translation(1, 2, 3),
                        new org.joml.Matrix4f().translation(4, 5, 6),
                        new org.joml.Matrix4f().translation(7, 8, 9),
                        new org.joml.Matrix4f().translation(10, 11, 12),
                        .25f,
                        13,
                        true,
                        .4f,
                        .5f,
                        new float[] {.1f, .2f, .3f, 1f},
                        14,
                        15,
                        .7f,
                        16,
                        17,
                        18);
        var packet =
                ByteBuffer.allocateDirect(
                                com.radiance.render.contract.RenderAbi.WORLD_UNIFORM_WIRE_BYTES)
                        .order(ByteOrder.nativeOrder());
        view.write(packet);
        assertEquals(0, packet.position());
        var expected = ByteBuffer.allocate(packet.capacity()).order(ByteOrder.nativeOrder());
        // Sequential native field order is independent of the writer's absolute offsets.
        for (int i = 1; i <= 10; i += 3) {
            if (i == 10) {
                expected.position(expected.position() + 3 * 64 + 8);
                expected.putFloat(.25f).putInt(0);
            }
            for (float value : new float[] {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, i, i + 1, i + 2, 1})
                expected.putFloat(value);
        }
        expected.putInt(13).putInt(1).putFloat(.4f).putFloat(.5f);
        expected.putFloat(.1f).putFloat(.2f).putFloat(.3f).putFloat(1f);
        expected.putInt(14).putInt(15).putFloat(.7f).putInt(0);
        expected.position(expected.position() + 4 * Double.BYTES + 8 * Integer.BYTES);
        expected.putInt(16).putInt(17).putInt(18).putInt(0);
        for (int i = 0; i < 4; i++) expected.putInt(-1);
        assertEquals(6 * 4 * Float.BYTES, expected.remaining());
        assertEquals(expected.rewind(), packet);
    }
}
