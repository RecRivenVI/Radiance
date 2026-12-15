package com.radiance.client.world;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import org.lwjgl.system.MemoryUtil;

/** Aligned metadata spans borrowed by JNI until the submission returns. */
public final class EntitySubmissionBuffers implements AutoCloseable {
    private static final int MAX_RETAINED_BYTES = 2 * 1024 * 1024;
    private static final ThreadLocal<Slot> SLOT = ThreadLocal.withInitial(Slot::new);

    private static final class Slot {
        private ByteBuffer storage;
        private boolean borrowed;
    }

    private final Slot slot;
    private final ByteBuffer storage;
    private int offset;

    public EntitySubmissionBuffers(int bytes) {
        var candidate = SLOT.get();
        if (candidate.borrowed || bytes > MAX_RETAINED_BYTES) {
            slot = null;
            storage = MemoryUtil.memAlloc(bytes);
        } else {
            slot = candidate;
            if (slot.storage == null || slot.storage.capacity() < bytes) {
                int capacity = java.lang.Math.max(4096, Integer.highestOneBit(bytes - 1) << 1);
                slot.storage = ByteBuffer.allocateDirect(capacity).order(ByteOrder.nativeOrder());
            }
            storage = slot.storage;
            slot.borrowed = true;
        }
    }

    public ByteBuffer allocate(int bytes) {
        int start = (offset + 7) & ~7;
        var view = storage.slice(start, bytes).order(storage.order());
        offset = start + bytes;
        return view;
    }

    /** Columns are written sequentially. JNI always consumes their first element. */
    public static long filledAddress(ByteBuffer column) {
        if (column.position() != column.capacity())
            throw new IllegalStateException("Incomplete entity submission column");
        return MemoryUtil.memAddress(column, 0);
    }

    @Override
    public void close() {
        if (slot == null) MemoryUtil.memFree(storage);
        else slot.borrowed = false;
    }
}
