package com.radiance.client.render;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

class LifecycleCleanupTest {
    @Test
    void attemptsEveryCleanupAndKeepsOriginalFailure() {
        var cleanup = new LifecycleCleanup();
        var calls = new ArrayList<Integer>();
        var first = new IllegalStateException("publish failed");
        var later = new AssertionError("cancel failed");
        cleanup.run(
                () -> {
                    calls.add(1);
                    throw first;
                });
        cleanup.run(
                () -> {
                    calls.add(2);
                    throw later;
                });
        cleanup.run(
                () -> {
                    calls.add(3);
                    throw first;
                });
        cleanup.run(() -> calls.add(4));
        assertSame(first, assertThrows(IllegalStateException.class, cleanup::rethrow));
        assertEquals(List.of(1, 2, 3, 4), calls);
        assertArrayEquals(new Throwable[] {later}, first.getSuppressed());
    }
}
