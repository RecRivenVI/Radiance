package com.radiance.client.world;

import static org.junit.jupiter.api.Assertions.assertEquals;

import org.junit.jupiter.api.Test;
import org.lwjgl.system.MemoryUtil;

final class EntitySubmissionBuffersTest {
    @Test
    void submissionReadsTheEntireColumnStartingAtElementZero() {
        try (var scratch = new EntitySubmissionBuffers(64)) {
            var column = scratch.allocate(12);
            long first = MemoryUtil.memAddress(column);
            column.putInt(17).putInt(-7);
            org.junit.jupiter.api.Assertions.assertThrows(
                    IllegalStateException.class,
                    () -> EntitySubmissionBuffers.filledAddress(column));
            column.putInt(28);
            long pointer = EntitySubmissionBuffers.filledAddress(column);
            assertEquals(first, pointer);
            assertEquals(17, MemoryUtil.memGetInt(pointer));
            assertEquals(-7, MemoryUtil.memGetInt(pointer + 4));
            assertEquals(28, MemoryUtil.memGetInt(pointer + 8));
            assertEquals(0, EntitySubmissionBuffers.filledAddress(scratch.allocate(0)) % 8);
        }
    }

    @Test
    void alignedColumnsSurviveNestedSubmissionAndStorageCanBeReused() {
        long commonAddress;
        try (var outer = new EntitySubmissionBuffers(128)) {
            var byteColumn = outer.allocate(3);
            var longColumn = outer.allocate(Long.BYTES);
            commonAddress = MemoryUtil.memAddress(byteColumn);
            assertEquals(0, MemoryUtil.memAddress(longColumn) % Long.BYTES);
            byteColumn.put(0, (byte) 19);
            longColumn.putLong(0, 123L);
            try (var nested = new EntitySubmissionBuffers(128)) {
                nested.allocate(17).putLong(8, 456L);
            }
            assertEquals(19, byteColumn.get(0));
            assertEquals(123L, longColumn.getLong(0));
        }
        try (var reused = new EntitySubmissionBuffers(128)) {
            assertEquals(commonAddress, MemoryUtil.memAddress(reused.allocate(3)));
        }
    }
}
