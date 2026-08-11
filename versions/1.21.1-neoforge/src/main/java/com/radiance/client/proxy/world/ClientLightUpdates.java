package com.radiance.client.proxy.world;

import com.radiance.client.render.ClientWorldBoundary;
import it.unimi.dsi.fastutil.longs.LongOpenHashSet;
import java.util.Deque;
import java.util.function.LongSupplier;
import net.minecraft.core.SectionPos;
import net.minecraft.world.level.lighting.LevelLightEngine;

/** Coalesces packet-local light passes into the existing pre-render light publication. */
public final class ClientLightUpdates {
    private static final long POLL_BUDGET_NS = 2_000_000;
    private static final int MAX_UPDATES_PER_POLL = 96;
    private static final LongOpenHashSet NOTIFIED_SECTIONS = new LongOpenHashSet(256);
    // Only the client thread enters this scope; the logical server keeps its own light passes.
    private static int packetDepth;
    private static int enablingDepth;
    private static Thread enablingThread;
    private static boolean draining;

    private ClientLightUpdates() {}

    public static void receive(Runnable packet) {
        packetDepth++;
        try {
            packet.run();
        } finally {
            packetDepth--;
        }
    }

    static boolean receiving() {
        return packetDepth != 0;
    }

    public static boolean defer(LevelLightEngine engine) {
        return ClientWorldBoundary.isActiveClientLightEngine(engine) && receiving();
    }

    public static void enableChunk(Runnable enable) {
        if (enablingDepth++ == 0) enablingThread = Thread.currentThread();
        try {
            enable.run();
        } finally {
            if (--enablingDepth == 0) {
                if (!draining) NOTIFIED_SECTIONS.clear();
                enablingThread = null;
            }
        }
    }

    public static boolean firstNotification(int x, int y, int z) {
        return enablingThread != Thread.currentThread()
                || enablingDepth != 1
                || NOTIFIED_SECTIONS.add(SectionPos.asLong(x, y, z));
    }

    public static void drain(Deque<Runnable> pending) {
        drain(pending, System::nanoTime);
    }

    static void drain(Deque<Runnable> pending, LongSupplier time) {
        int count = Math.min(pending.size(), MAX_UPDATES_PER_POLL);
        if (count == 0) return;
        long started = time.getAsLong();
        // Adjacent arrivals dirty overlapping neighbours. No new section preparation
        // starts inside this publication pass, so one notification covers its final state.
        draining = true;
        try {
            for (int i = 0; i < count; i++) {
                Runnable update = pending.pollFirst();
                if (update == null) return;
                update.run();
                if (time.getAsLong() - started >= POLL_BUDGET_NS) return;
            }
        } finally {
            draining = false;
            NOTIFIED_SECTIONS.clear();
        }
    }
}
