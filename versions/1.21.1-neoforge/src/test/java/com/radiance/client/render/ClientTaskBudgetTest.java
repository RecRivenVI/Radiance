package com.radiance.client.render;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.concurrent.atomic.AtomicLong;
import org.junit.jupiter.api.Test;

class ClientTaskBudgetTest {
    @Test
    void saturatedArrivalsAdvanceInOrderAcrossFramesAndDrainAfterArrivalsStop() {
        var pending = new ArrayDeque<Integer>();
        var completed = new ArrayList<Integer>();
        var clock = new AtomicLong();
        for (int i = 0; i < 9; i++) pending.add(i);
        java.util.function.BooleanSupplier poll =
                () -> {
                    var value = pending.poll();
                    if (value == null) return false;
                    completed.add(value);
                    clock.addAndGet(2_000_000);
                    return true;
                };
        ClientTaskBudget.drain(poll, clock::get);
        assertEquals(java.util.List.of(0, 1), completed);
        assertEquals(7, pending.size());
        while (!pending.isEmpty()) ClientTaskBudget.drain(poll, clock::get);
        assertEquals(java.util.stream.IntStream.range(0, 9).boxed().toList(), completed);
    }

    @Test
    void oneSlowPacketMakesProgressButNoFollowingPacketStartsInItsFrame() {
        var calls = new java.util.concurrent.atomic.AtomicInteger();
        var clock = new AtomicLong();
        ClientTaskBudget.drain(
                () -> {
                    calls.incrementAndGet();
                    clock.addAndGet(50_000_000);
                    return true;
                },
                clock::get);
        assertEquals(1, calls.get());
    }
}
