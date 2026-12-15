package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.jupiter.api.Test;
import org.lwjgl.system.MemoryUtil;

class SubmissionStringsTest {
    @Test
    void stableLabelsReuseBoundedStorageBetweenSubmissions() {
        String key = "minecraft:金属/🎨";
        long first;
        try (var initial = new SubmissionStrings()) {
            first = initial.address(key);
            assertEquals(key, MemoryUtil.memUTF8(first));
            assertEquals("", MemoryUtil.memUTF8(initial.address("")));
        }
        try (var next = new SubmissionStrings()) {
            assertEquals(first, next.address(new String(key)));
            try (var nested = new SubmissionStrings()) {
                assertNotEquals(first, nested.address(key));
                assertEquals(key, MemoryUtil.memUTF8(first));
            }
        }
    }

    @Test
    void crossingCapacityCannotRelocateLiveLabels() {
        String large = "超过常用区".repeat(2500);
        try (var current = new SubmissionStrings()) {
            long first = current.address("begin");
            long overflow = current.address(large);
            assertEquals(overflow, current.address(large));
            String label = "世界".repeat(300);
            for (int i = 0; i < 700; i++) {
                assertEquals(label + i, MemoryUtil.memUTF8(current.address(label + i)));
            }
            assertEquals("begin", MemoryUtil.memUTF8(first));
            assertEquals(large, MemoryUtil.memUTF8(overflow));
            assertEquals(first, current.address("begin"));
        }
        try (var fresh = new SubmissionStrings()) {
            for (int i = 0; i < 600; i++)
                assertEquals("new" + i, MemoryUtil.memUTF8(fresh.address("new" + i)));
        }
    }

    @Test
    void repeatedLayersShareBytesUntilSynchronousConsumerReturns() {
        AtomicInteger allocations = new AtomicInteger();
        List<ByteBuffer> freed = new ArrayList<>();
        SubmissionStrings strings =
                new SubmissionStrings(
                        s -> {
                            allocations.incrementAndGet();
                            return MemoryUtil.memUTF8(s, true);
                        },
                        b -> {
                            freed.add(b);
                            MemoryUtil.memFree(b);
                        });
        List<String> copiedByConsumer = new ArrayList<>();
        try (strings) {
            for (int i = 0; i < 1000; ++i) {
                String value = i % 2 == 0 ? "entity_cutout/地衣" : "";
                long pointer = strings.address(value);
                assertEquals(pointer, strings.address(new String(value)));
                copiedByConsumer.add(MemoryUtil.memUTF8(pointer));
            }
            assertEquals(2, allocations.get());
            assertTrue(freed.isEmpty());
        }
        strings.close();
        assertEquals(2, freed.size());
        assertEquals("entity_cutout/地衣", copiedByConsumer.getFirst());
        assertEquals("", copiedByConsumer.getLast());
        assertThrows(IllegalStateException.class, () -> strings.address("late"));
    }

    @Test
    void failureAndNestedSubmissionsHaveIndependentOwnership() {
        AtomicInteger allocations = new AtomicInteger(), releases = new AtomicInteger();
        try (var outer = new SubmissionStrings()) {
            long live = outer.address("owner");
            assertThrows(
                    OutOfMemoryError.class,
                    () -> {
                        try (var inner =
                                new SubmissionStrings(
                                        s -> {
                                            if (allocations.incrementAndGet() == 2)
                                                throw new OutOfMemoryError("injected");
                                            return MemoryUtil.memUTF8(s, true);
                                        },
                                        b -> {
                                            releases.incrementAndGet();
                                            MemoryUtil.memFree(b);
                                        })) {
                            assertNotEquals(live, inner.address("owner"));
                            inner.address("second");
                        }
                    });
            assertEquals(1, releases.get());
            assertEquals("owner", MemoryUtil.memUTF8(live));
        }
        try (var next = new SubmissionStrings()) {
            assertEquals("new frame", MemoryUtil.memUTF8(next.address("new frame")));
        }
    }
}
