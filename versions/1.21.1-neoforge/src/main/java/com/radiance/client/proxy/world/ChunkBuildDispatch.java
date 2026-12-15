package com.radiance.client.proxy.world;

import java.util.*;
import java.util.concurrent.Executor;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.Supplier;

/** Shared preparation/admission boundary for primary and source-owned sections. */
final class ChunkBuildDispatch {
    private static final Runnable SOURCE_DEPENDENCY =
            () -> {
                throw new IllegalStateException("A source dependency is not executable work");
            };

    static Runnable awaitSource() {
        return SOURCE_DEPENDENCY;
    }

    static Runnable currentWork(java.util.function.BooleanSupplier current, Runnable work) {
        return () -> {
            if (current.getAsBoolean()) work.run();
        };
    }

    enum Result {
        SATURATED,
        DEFERRED,
        WAITING_FOR_SOURCE,
        SUBMITTED
    }

    static Result submit(
            AtomicBoolean running,
            AtomicInteger capacity,
            int limit,
            Supplier<Runnable> prepare,
            Executor executor,
            Runnable completed) {
        if (!running.compareAndSet(false, true)) return Result.SATURATED;
        ChunkBuildPermit permit = ChunkBuildPermit.tryAcquire(capacity, limit);
        if (permit == null) {
            running.set(false);
            return Result.SATURATED;
        }
        boolean submitted = false;
        try {
            Runnable work = prepare.get();
            if (work == null) return Result.DEFERRED;
            if (work == SOURCE_DEPENDENCY) return Result.WAITING_FOR_SOURCE;
            executor.execute(
                    () -> {
                        try {
                            work.run();
                        } finally {
                            permit.close();
                            running.set(false);
                            completed.run();
                        }
                    });
            submitted = true;
            return Result.SUBMITTED;
        } finally {
            if (!submitted) {
                permit.close();
                running.set(false);
            }
        }
    }

    /** Capacity-blocked items are returned only after the round; they cannot monopolize it. */
    static final class Round<T> implements AutoCloseable {
        private final SectionBuildQueue<T> queue;
        private final List<T> deferred = new ArrayList<>();
        private int remaining;

        Round(SectionBuildQueue<T> queue, int maximum) {
            this.queue = queue;
            remaining = Math.min(queue.size(), maximum);
        }

        T poll() {
            return remaining-- > 0 ? queue.poll() : null;
        }

        T pollBackground() {
            if (remaining <= 0) return null;
            remaining--;
            return queue.poll(true);
        }

        T pollAdmissible(int outstanding, long nativeState, boolean preferBackground) {
            // The backlog is frozen for this round and outstanding only increases.
            // Leave both heaps intact once only the player reserve is available.
            if (SectionUpdatePolicy.canPrepare(outstanding, nativeState, false))
                return preferBackground ? pollBackground() : poll();
            if (remaining <= 0 || !SectionUpdatePolicy.canPrepare(outstanding, nativeState, true))
                return null;
            var next = queue.pollInteractive();
            if (next != null) remaining--;
            return next;
        }

        void defer(T item) {
            deferred.add(item);
        }

        @Override
        public void close() {
            queue.addAll(deferred);
            deferred.clear();
        }
    }
}
