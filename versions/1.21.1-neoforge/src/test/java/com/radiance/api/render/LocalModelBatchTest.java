package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.render.contract.TextureHandle;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import org.joml.Matrix4f;
import org.junit.jupiter.api.Test;

class LocalModelBatchTest {
    @org.junit.jupiter.api.Test
    void changedRecordsAppendAtTheirCurrentPositionWithoutOverwritingTheTail() {
        int stride = com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES;
        var source = java.nio.ByteBuffer.allocateDirect(stride * 4);
        var packed = java.nio.ByteBuffer.allocateDirect(stride * 8);
        for (int i = 0; i < source.capacity(); i++) source.put(i, (byte) (i * 31 + i / stride));
        for (int i = 0; i < packed.capacity(); i++) packed.put(i, (byte) 0x5a);
        packed.limit(stride * 4);
        for (int i = 0; i < 4; i++) LocalModelBatch.appendRecord(source, i * stride, packed);
        assertEquals(stride * 4, packed.position());
        for (int i = 0; i < source.capacity(); i++) assertEquals(source.get(i), packed.get(i));
        assertThrows(
                IndexOutOfBoundsException.class,
                () -> LocalModelBatch.appendRecord(source, 0, packed));
        assertEquals(stride * 4, packed.position());
        packed.clear();
        for (int i = source.capacity(); i < packed.capacity(); i++)
            assertEquals((byte) 0x5a, packed.get(i));
    }

    private static void add(LocalModelBatch batch, long id, double x) {
        batch.add(
                7,
                id,
                0,
                new TextureHandle(3, 1),
                ByteBuffer.allocateDirect(4 * 128),
                4,
                x,
                2,
                3,
                1,
                new Matrix4f(),
                "default");
    }

    @Test
    void mixedStreamDoesNotConsumeAnotherPlacementsOwnerOrOverwriteItsRestPose() {
        Object idle = new Object(), arriving = new Object();
        try (var batch = new LocalModelBatch(4)) {
            add(batch, 501, 4);
            batch.source(idle);
            add(batch, 502, 1);
            assertEquals(2, batch.prepareChanges());
            assertFalse(PersistentInstances.known(502));
            batch.acceptChanges(null);
            assertFalse(PersistentInstances.known(501));
            assertTrue(PersistentInstances.owns(502, idle));

            batch.reset();
            batch.source(idle);
            batch.select(502, idle);
            add(batch, 503, 8);
            batch.source(arriving);
            add(batch, 504, 2);
            add(batch, 505, 9);
            assertEquals(4, batch.count());
            assertEquals(3, batch.prepareChanges());
            batch.acceptChanges(null);
            assertFalse(PersistentInstances.known(503));
            assertTrue(PersistentInstances.owns(504, arriving));
            assertFalse(PersistentInstances.known(505));

            batch.reset();
            add(batch, 502, 7);
            assertEquals(502, batch.records().getLong(8));
            assertEquals(1, batch.prepareChanges());
            batch.acceptChanges(null);

            batch.reset();
            add(batch, 508, 6);
            batch.source(idle);
            add(batch, 502, 1);
            add(batch, 509, 2);
            assertEquals(2, batch.prepareChanges());
            batch.acceptChanges(null);
            assertTrue(PersistentInstances.owns(502, idle));
        } finally {
            PersistentInstances.invalidate();
        }
    }

    @Test
    void lateRefusalAndRetirementDoNotCommitOrTransferUnacceptedParameters() {
        class Owner implements PersistentInstances.OwnerState {
            boolean retired;

            public boolean radiance$isRetired() {
                return retired;
            }
        }
        var first = new Owner();
        var replacement = new Owner();
        try (var batch = new LocalModelBatch(2)) {
            batch.source(first);
            add(batch, 601, 1);
            batch.source(first);
            add(batch, 602, 2);
            assertEquals(2, batch.prepareChanges());
            batch.acceptChanges(new long[] {602});
            assertTrue(PersistentInstances.owns(601, first));
            assertFalse(PersistentInstances.known(602));
            batch.reset();
            batch.source(replacement);
            add(batch, 601, 1);
            assertEquals(1, batch.prepareChanges());
            batch.acceptChanges(null);
            assertTrue(PersistentInstances.owns(601, replacement));
            batch.reset();
            batch.source(first);
            add(batch, 601, 3);
            first.retired = true;
            assertEquals(1, batch.prepareChanges());
            batch.acceptChanges(null);
            assertTrue(PersistentInstances.owns(601, replacement));
        } finally {
            PersistentInstances.invalidate();
        }
    }

    @Test
    void concurrentOpenBatchesOwnTheirStagingAndResetRewritesEveryRecord() {
        try (var first = new LocalModelBatch(2);
                var second = new LocalModelBatch(1)) {
            add(first, 10, 1);
            add(second, 20, 9);
            assertEquals(10, first.records().getLong(8));
            assertEquals(20, second.records().getLong(8));
            assertEquals(java.util.List.of("default"), second.groups);
            first.reset();
            assertTrue(first.groups.isEmpty());
            assertEquals(java.util.List.of("default"), second.groups);
            add(first, 30, 4);
            assertEquals(30, first.records().getLong(8));
            assertEquals(4, first.records().getDouble(24));
            assertEquals(20, second.records().getLong(8));
            assertEquals(2 * LocalModelBatch.RECORD_BYTES, first.records().remaining());
            assertEquals(ByteOrder.nativeOrder(), first.records().order());
        }
    }

    @Test
    void closedLeaseCannotMutateReusedStorageAndEmptyBatchHasAnEmptyView() {
        var closed = new LocalModelBatch(1);
        add(closed, 4, 8);
        closed.close();
        closed.close();
        try (var next = new LocalModelBatch(0)) {
            assertEquals(0, next.records().remaining());
            assertTrue(next.groups.isEmpty());
            assertThrows(IllegalStateException.class, closed::reset);
            assertThrows(IllegalStateException.class, closed::records);
            assertThrows(IllegalStateException.class, () -> add(closed, 5, 9));
        }
    }
}
