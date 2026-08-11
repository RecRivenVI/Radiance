package com.radiance.client.render;

import java.util.function.BooleanSupplier;
import java.util.function.LongSupplier;

/** Shares the render thread with FIFO arrivals without changing managed blocking. */
public final class ClientTaskBudget {
    private static final long BUDGET_NS = 3_000_000;

    private ClientTaskBudget() {}

    public static void drain(BooleanSupplier poll) {
        drain(poll, System::nanoTime);
    }

    static void drain(BooleanSupplier poll, LongSupplier clock) {
        long started = clock.getAsLong();
        // Always allow one eligible task; an individual packet remains indivisible.
        while (poll.getAsBoolean()) {
            if (clock.getAsLong() - started >= BUDGET_NS) return;
        }
    }
}
