package com.radiance.client.vertex;

import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.function.Consumer;
import java.util.function.Predicate;

/** Render-thread cache of immutable local meshes. Only successful uses pin data for this frame. */
final class LocalGeometryCache {
    static final long WORLD_BUDGET = 128L << 20;
    static final LocalGeometryCache WORLD = new LocalGeometryCache(WORLD_BUDGET, 65_536);
    static final int MAX_IDLE = 120;
    private final long limit;
    private final int maxEntries;
    private final LinkedHashSet<Slot<?, ?>> lru = new LinkedHashSet<>();
    private long frame, bytes, pinnedBytes;
    private int pinned;

    LocalGeometryCache(long limit, int maxEntries) {
        if (limit <= 0 || maxEntries <= 0) throw new IllegalArgumentException("Geometry budget");
        this.limit = limit;
        this.maxEntries = maxEntries;
    }

    void beginFrame() {
        ++frame;
        pinned = 0;
        pinnedBytes = 0;
        while (!lru.isEmpty() && frame - lru.getFirst().used > MAX_IDLE) {
            lru.getFirst().evict();
        }
    }

    boolean fits(long weight) {
        return weight >= 0 && weight <= limit - pinnedBytes && pinned < maxEntries;
    }

    <K, V> Index<K, V> index(Consumer<V> dispose) {
        return new Index<>(dispose);
    }

    private final class Slot<K, V> {
        final Index<K, V> index;
        final K key;
        final V value;
        final long weight;
        long used = -1;

        Slot(Index<K, V> index, K key, V value, long weight) {
            this.index = index;
            this.key = key;
            this.value = value;
            this.weight = weight;
        }

        V touch() {
            if (used != frame) {
                used = frame;
                ++pinned;
                pinnedBytes += weight;
                lru.addLast(this);
            }
            return value;
        }

        void unlink() {
            lru.remove(this);
            bytes -= weight;
            index.bytes -= weight;
            if (used == frame) {
                --pinned;
                pinnedBytes -= weight;
            }
        }

        void evict() {
            if (!index.map.remove(key, this))
                throw new IllegalStateException("Changed geometry key");
            unlink();
            index.dispose.accept(value);
        }
    }

    /** Separate typed lookup domains share a budget and a single order, never untyped keys. */
    final class Index<K, V> {
        private final HashMap<K, Slot<K, V>> map = new HashMap<>();
        private final Consumer<V> dispose;
        private long bytes;

        private Index(Consumer<V> dispose) {
            this.dispose = dispose;
        }

        int size() {
            return map.size();
        }

        long bytes() {
            return bytes;
        }

        V peek(K key) {
            var slot = map.get(key);
            return slot == null ? null : slot.value;
        }

        V get(K key) {
            var slot = map.get(key);
            return slot == null ? null : slot.touch();
        }

        // A nested renderer may have published the same key or consumed the remaining budget
        // while the candidate was built. Never displace a draw already issued in this frame.
        V admit(K key, V value, long weight) {
            var existing = map.get(key);
            if (existing != null) {
                if (value != existing.value) dispose.accept(value);
                return existing.touch();
            }
            if (!fits(weight)) {
                dispose.accept(value);
                return null;
            }
            while (LocalGeometryCache.this.bytes > limit - weight || lru.size() >= maxEntries) {
                lru.getFirst().evict();
            }
            var slot = new Slot<>(this, key, value, weight);
            map.put(key, slot);
            bytes += weight;
            LocalGeometryCache.this.bytes += weight;
            return slot.touch();
        }

        void removeIf(Predicate<K> matches, Consumer<V> retire) {
            var it = map.values().iterator();
            while (it.hasNext()) {
                var slot = it.next();
                if (!matches.test(slot.key)) continue;
                it.remove();
                slot.unlink();
                retire.accept(slot.value);
            }
        }

        void clear() {
            removeIf(ignored -> true, dispose);
        }
    }
}
