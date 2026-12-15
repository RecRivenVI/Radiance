package com.radiance.client.proxy.world;

import java.nio.ByteBuffer;
import java.util.HashMap;
import java.util.Map;
import java.util.function.Consumer;
import java.util.function.Function;
import org.lwjgl.system.MemoryUtil;

/** JNI copies labels synchronously. Only immutable UTF-8 bytes survive a submission. */
public final class SubmissionStrings implements AutoCloseable {
    private static final ThreadLocal<Slab> COMMON = ThreadLocal.withInitial(Slab::new);

    private static final class Slab {
        final ByteBuffer bytes = ByteBuffer.allocateDirect(65536);
        final it.unimi.dsi.fastutil.objects.Object2LongOpenHashMap<String> addresses =
                new it.unimi.dsi.fastutil.objects.Object2LongOpenHashMap<>();
        int used;
        boolean full;
        boolean borrowed;

        long address(String value) {
            long present = addresses.getLong(value);
            if (present != 0L) return present;
            if (value.length() > 2048) return 0L;
            int size = MemoryUtil.memLengthUTF8(value, true);
            if (used + size > bytes.capacity() || addresses.size() >= 512) {
                full = true;
                return 0L;
            }
            long pointer = MemoryUtil.memAddress(bytes, used);
            used += MemoryUtil.memUTF8(value, true, bytes, used);
            addresses.put(value, pointer);
            return pointer;
        }
    }

    private Slab slab;
    private Map<String, ByteBuffer> strings;
    private final Function<String, ByteBuffer> allocate;
    private final Consumer<ByteBuffer> release;
    private boolean closed;

    public SubmissionStrings() {
        this(value -> MemoryUtil.memUTF8(value, true), MemoryUtil::memFree);
        var candidate = COMMON.get();
        if (candidate.borrowed) return;
        // A saturated slab can be cleared only between calls. Long, excess and
        // reentrant labels use memory owned by the individual submission.
        if (candidate.full) {
            candidate.addresses.clear();
            candidate.used = 0;
            candidate.full = false;
        }
        candidate.borrowed = true;
        slab = candidate;
    }

    SubmissionStrings(Function<String, ByteBuffer> allocate, Consumer<ByteBuffer> release) {
        this.allocate = allocate;
        this.release = release;
    }

    public long address(String value) {
        if (closed) throw new IllegalStateException("Geometry submission strings are closed");
        if (slab != null) {
            long pointer = slab.address(value);
            if (pointer != 0L) return pointer;
        }
        if (strings == null) strings = new HashMap<>();
        ByteBuffer buffer = strings.get(value);
        if (buffer == null) {
            buffer = allocate.apply(value);
            // HashMap growth can fail after native allocation has succeeded.
            try {
                strings.put(value, buffer);
            } catch (RuntimeException | Error failure) {
                release.accept(buffer);
                throw failure;
            }
        }
        return MemoryUtil.memAddress(buffer);
    }

    @Override
    public void close() {
        if (closed) return;
        closed = true;
        if (slab != null) slab.borrowed = false;
        if (strings == null) return;
        for (ByteBuffer buffer : strings.values()) release.accept(buffer);
        strings.clear();
    }
}
