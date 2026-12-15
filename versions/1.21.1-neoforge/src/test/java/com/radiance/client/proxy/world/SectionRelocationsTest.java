package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

class SectionRelocationsTest {
    @Test
    void batchesSignedOriginsAndExactGenerationsWithoutEmptyHandoffs() {
        SectionRelocations queue = new SectionRelocations();
        List<long[]> submissions = new ArrayList<>();
        queue.flush(submissions::add);
        assertTrue(submissions.isEmpty());
        queue.add(17, -30_000_000, -64, 30_000_000, Long.MAX_VALUE);
        queue.add(9, 0, 16, -32, 7);
        queue.flush(submissions::add);
        assertEquals(1, submissions.size());
        assertArrayEquals(
                new long[] {17, -30_000_000, -64, 30_000_000, Long.MAX_VALUE, 9, 0, 16, -32, 7},
                submissions.getFirst());
        queue.flush(submissions::add);
        assertEquals(1, submissions.size());
    }

    @Test
    void movingAwayAndBackStillInvalidatesPriorSlotOwnershipInOrder() {
        var queue = new SectionRelocations();
        var submissions = new ArrayList<long[]>();
        queue.add(6, 16, 128, 0, 42);
        queue.add(6, 0, 128, 0, 43);
        queue.flush(submissions::add);
        queue.flush(submissions::add);
        assertEquals(1, submissions.size());
        assertArrayEquals(new long[] {6, 16, 128, 0, 42, 6, 0, 128, 0, 43}, submissions.getFirst());
    }

    @Test
    void failedHandoffRetainsAllRecordsAndResetDiscardsOnlyUnpublishedInput() {
        SectionRelocations queue = new SectionRelocations();
        queue.add(3, 1, 2, 3, 4);
        assertThrows(
                IllegalStateException.class,
                () ->
                        queue.flush(
                                ignored -> {
                                    throw new IllegalStateException("JNI failed");
                                }));
        List<long[]> submissions = new ArrayList<>();
        queue.flush(submissions::add);
        assertArrayEquals(new long[] {3, 1, 2, 3, 4}, submissions.getFirst());
        queue.add(8, 4, 5, 6, 7);
        queue.clear();
        queue.flush(submissions::add);
        assertEquals(1, submissions.size());
    }
}
