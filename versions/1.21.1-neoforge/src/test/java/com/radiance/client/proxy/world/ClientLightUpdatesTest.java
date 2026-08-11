package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;
import org.junit.jupiter.api.Test;

class ClientLightUpdatesTest {
    @Test
    void neighbouringArrivalsShareNotificationsOnlyUntilThePublicationPassEnds() {
        var pending = new ArrayDeque<Runnable>();
        pending.add(
                () ->
                        ClientLightUpdates.enableChunk(
                                () ->
                                        assertTrue(
                                                ClientLightUpdates.firstNotification(
                                                        100, 5, 200))));
        pending.add(
                () ->
                        ClientLightUpdates.enableChunk(
                                () -> {
                                    assertFalse(ClientLightUpdates.firstNotification(100, 5, 200));
                                    assertTrue(ClientLightUpdates.firstNotification(101, 5, 200));
                                }));
        ClientLightUpdates.drain(pending, () -> 0);
        pending.add(
                () ->
                        ClientLightUpdates.enableChunk(
                                () ->
                                        assertTrue(
                                                ClientLightUpdates.firstNotification(
                                                        100, 5, 200))));
        ClientLightUpdates.drain(pending, () -> 0);
        pending.add(
                () ->
                        ClientLightUpdates.enableChunk(
                                () -> {
                                    assertTrue(ClientLightUpdates.firstNotification(100, 5, 200));
                                    throw new IllegalStateException("interrupted publication");
                                }));
        assertThrows(IllegalStateException.class, () -> ClientLightUpdates.drain(pending, () -> 0));
        ClientLightUpdates.enableChunk(
                () -> assertTrue(ClientLightUpdates.firstNotification(100, 5, 200)));
    }

    @Test
    void deduplicatesOnlyTheCurrentChunkEnablingPass() {
        assertTrue(ClientLightUpdates.firstNotification(-200, 5, 300));
        assertThrows(
                IllegalStateException.class,
                () ->
                        ClientLightUpdates.enableChunk(
                                () -> {
                                    assertTrue(ClientLightUpdates.firstNotification(-200, 5, 300));
                                    assertFalse(ClientLightUpdates.firstNotification(-200, 5, 300));
                                    assertTrue(ClientLightUpdates.firstNotification(-200, 6, 300));
                                    throw new IllegalStateException("interrupted packet");
                                }));
        ClientLightUpdates.enableChunk(
                () -> assertTrue(ClientLightUpdates.firstNotification(-200, 5, 300)));
    }

    @Test
    void leavesTheRestOfABurstInFifoOrder() {
        var pending = new ArrayDeque<Runnable>();
        var completed = new ArrayList<Integer>();
        var time = new AtomicLong();
        for (int i = 0; i < 1000; i++) {
            int column = i;
            pending.add(
                    () -> {
                        completed.add(column);
                        time.addAndGet(800_000);
                    });
        }

        ClientLightUpdates.drain(pending, time::get);
        assertEquals(List.of(0, 1, 2), completed);
        assertEquals(997, pending.size());
        ClientLightUpdates.drain(pending, time::get);
        assertEquals(List.of(0, 1, 2, 3, 4, 5), completed);
    }

    @Test
    void workQueuedDuringAPollStaysForTheNextPoll() {
        var pending = new ArrayDeque<Runnable>();
        var completed = new ArrayList<Integer>();
        pending.add(
                () -> {
                    completed.add(1);
                    pending.add(() -> completed.add(2));
                });
        ClientLightUpdates.drain(pending, () -> 0L);
        assertEquals(List.of(1), completed);
        ClientLightUpdates.drain(pending, () -> 0L);
        assertEquals(List.of(1, 2), completed);
    }
}
