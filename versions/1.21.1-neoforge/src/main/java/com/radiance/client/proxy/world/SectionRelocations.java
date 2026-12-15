package com.radiance.client.proxy.world;

import com.radiance.render.contract.RenderAbi;
import java.util.Arrays;
import java.util.function.Consumer;

/** A ViewArea mutation publishes its native slot changes in one JNI handoff. */
final class SectionRelocations {
    private long[] words = new long[256 * RenderAbi.SECTION_RELOCATION_WORDS];
    private int size;

    synchronized void add(long slot, int x, int y, int z, long generation) {
        int required = Math.addExact(size, RenderAbi.SECTION_RELOCATION_WORDS);
        if (required > words.length) {
            words = Arrays.copyOf(words, Math.max(required, Math.multiplyExact(words.length, 2)));
        }
        words[size++] = slot;
        words[size++] = x;
        words[size++] = y;
        words[size++] = z;
        words[size++] = generation;
    }

    synchronized void flush(Consumer<long[]> submit) {
        if (size == 0) return;
        submit.accept(Arrays.copyOf(words, size));
        // A failed JNI handoff retains its records; it cannot silently discard slot invalidations.
        size = 0;
    }

    synchronized void clear() {
        size = 0;
    }
}
