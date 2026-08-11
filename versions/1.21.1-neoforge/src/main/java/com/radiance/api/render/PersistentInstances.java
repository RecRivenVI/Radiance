package com.radiance.api.render;

import com.radiance.render.contract.DrawStateSnapshot;
import com.radiance.render.contract.RenderAbi;
import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import java.lang.ref.*;
import java.nio.ByteBuffer;
import java.util.*;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Submission-side change journal, not a second scene database. It keeps only the last parameter
 * bytes and weak source ownership. Native owns persistent model/instance records. Visibility is a
 * per-view selection, never an object-removal signal. Mutations commit only after native accepts.
 * The scene submission thread owns both indexes. Other threads may request retirement or
 * invalidation, but never mutate accepted records.
 */
public final class PersistentInstances {
    public interface OwnerState {
        boolean radiance$isRetired();
    }

    private static final int MAX_RECORDS = 65536;
    private static final Long2ObjectOpenHashMap<State> STATES = new Long2ObjectOpenHashMap<>();
    private static final ReferenceQueue<Object> COLLECTED = new ReferenceQueue<>();
    private static final Map<Owner, Owner> OWNERS = new HashMap<>();
    private static final Set<Long> REMOVED = new LinkedHashSet<>();
    private static final long[] NO_REMOVALS = new long[0];
    private static final AtomicReference<Thread> SUBMITTER = new AtomicReference<>();
    private static final ConcurrentLinkedQueue<WeakReference<Object>> RETIREMENTS =
            new ConcurrentLinkedQueue<>();
    private static final AtomicBoolean INVALIDATED = new AtomicBoolean();
    private static long changes, selections, comparisons;
    private static final Map<Class<?>, MatchCount> MATCH_SOURCES =
            Boolean.getBoolean("radiance.audit.rigidMatchSources") ? new IdentityHashMap<>() : null;
    private static final MatchCount OTHER_MATCHES = new MatchCount("RIGID_MATCH_OTHER");

    private static final class MatchCount {
        final String metric;
        long count;

        MatchCount(String metric) {
            this.metric = metric;
        }

        void publish() {
            if (count == 0) return;
            com.radiance.api.audit.RenderAuditBridge.counter("SOURCE", metric, count, "");
            count = 0;
        }
    }

    private static final class Owner extends WeakReference<Object> {
        final int hash;
        final Set<Long> records = new HashSet<>();

        Owner(Object source, ReferenceQueue<Object> queue) {
            super(source, queue);
            hash = System.identityHashCode(source);
        }

        public int hashCode() {
            return hash;
        }

        public boolean equals(Object other) {
            return this == other || other instanceof Owner o && get() != null && get() == o.get();
        }
    }

    private static final class State {
        Owner owner;
        String group;
        boolean defaultSurface, whiteColour;
        final byte[] bytes = new byte[RenderAbi.RIGID_RECORD_BYTES];
        final ByteBuffer values = ByteBuffer.wrap(bytes).order(java.nio.ByteOrder.nativeOrder());

        State(Owner owner, String group) {
            this.owner = owner;
            this.group = group;
        }
    }

    private PersistentInstances() {}

    public static void removeOwner(Object source) {
        Thread submitter = SUBMITTER.get();
        if (submitter == null) return;
        if (submitter != Thread.currentThread()) {
            RETIREMENTS.offer(new WeakReference<>(source));
            return;
        }
        retireOwner(source);
    }

    private static void retireOwner(Object source) {
        Owner lookup = new Owner(source, null);
        Owner owner = OWNERS.remove(lookup);
        if (owner != null) {
            REMOVED.addAll(owner.records);
            owner.records.forEach(STATES::remove);
        }
    }

    static void remove(long identity, Object source) {
        State state = STATES.get(identity);
        if (state == null || state.owner.get() != source) return;
        STATES.remove(identity);
        state.owner.records.remove(identity);
        if (state.owner.records.isEmpty()) OWNERS.remove(state.owner);
        REMOVED.add(identity);
    }

    static void collect() {
        requireSubmitter();
        if (INVALIDATED.get() && INVALIDATED.getAndSet(false)) clear();
        WeakReference<Object> retirement;
        while ((retirement = RETIREMENTS.poll()) != null) {
            Object source = retirement.get();
            if (source != null) retireOwner(source);
        }
        Owner owner;
        while ((owner = (Owner) COLLECTED.poll()) != null) {
            OWNERS.remove(owner);
            for (long id : owner.records) {
                State state = STATES.get(id);
                if (state != null && state.owner == owner) {
                    STATES.remove(id);
                    REMOVED.add(id);
                }
            }
        }
    }

    private static void requireSubmitter() {
        Thread current = Thread.currentThread();
        if (SUBMITTER.get() == current) return;
        if (!SUBMITTER.compareAndSet(null, current))
            throw new IllegalStateException(
                    "Resident instances require the scene submission thread");
    }

    static boolean changed(long identity, ByteBuffer data, int offset, String group) {
        State old = STATES.get(identity);
        if (old == null || !old.group.equals(group)) return true;
        // A CPU source address and local group-table ordinal are not persistent content.
        boolean reverse = data.order() != java.nio.ByteOrder.nativeOrder();
        for (int i = 0; i < old.bytes.length; i += Long.BYTES) {
            if (i == 16) continue;
            if (i == 128) {
                int value = data.getInt(offset + 132);
                if (old.values.getInt(132) != (reverse ? Integer.reverseBytes(value) : value))
                    return true;
            } else {
                long value = data.getLong(offset + i);
                if (old.values.getLong(i) != (reverse ? Long.reverseBytes(value) : value))
                    return true;
            }
        }
        return false;
    }

    static boolean matches(
            long identity,
            Object source,
            long model,
            int type,
            int texture,
            int vertices,
            double x,
            double y,
            double z,
            int mask,
            org.joml.Matrix4fc transform,
            String group,
            DrawStateSnapshot colour,
            long space,
            LocalSurface surface,
            int coordinates) {
        comparisons++;
        if (MATCH_SOURCES != null) {
            Class<?> sourceClass = source.getClass();
            var counter = MATCH_SOURCES.get(sourceClass);
            if (counter == null) {
                counter = OTHER_MATCHES;
                if (MATCH_SOURCES.size() < 64) {
                    counter = new MatchCount("RIGID_MATCH:" + sourceClass.getName());
                    MATCH_SOURCES.put(sourceClass, counter);
                }
            }
            counter.count++;
        }
        State old = STATES.get(identity);
        if (old == null || old.owner.get() != source || !old.group.equals(group)) return false;
        ByteBuffer data = old.values;
        if (data.getLong(0) != model
                || data.getInt(112) != type
                || data.getInt(116) != texture
                || data.getInt(120) != vertices
                || data.getInt(124) != mask
                || data.getLong(152) != space
                || data.getInt(132) != coordinates
                || data.getLong(24) != Double.doubleToRawLongBits(x)
                || data.getLong(32) != Double.doubleToRawLongBits(y)
                || data.getLong(40) != Double.doubleToRawLongBits(z)) return false;
        if (Float.floatToRawIntBits(transform.m00()) != data.getInt(48)
                || Float.floatToRawIntBits(transform.m01()) != data.getInt(52)
                || Float.floatToRawIntBits(transform.m02()) != data.getInt(56)
                || Float.floatToRawIntBits(transform.m03()) != data.getInt(60)
                || Float.floatToRawIntBits(transform.m10()) != data.getInt(64)
                || Float.floatToRawIntBits(transform.m11()) != data.getInt(68)
                || Float.floatToRawIntBits(transform.m12()) != data.getInt(72)
                || Float.floatToRawIntBits(transform.m13()) != data.getInt(76)
                || Float.floatToRawIntBits(transform.m20()) != data.getInt(80)
                || Float.floatToRawIntBits(transform.m21()) != data.getInt(84)
                || Float.floatToRawIntBits(transform.m22()) != data.getInt(88)
                || Float.floatToRawIntBits(transform.m23()) != data.getInt(92)
                || Float.floatToRawIntBits(transform.m30()) != data.getInt(96)
                || Float.floatToRawIntBits(transform.m31()) != data.getInt(100)
                || Float.floatToRawIntBits(transform.m32()) != data.getInt(104)
                || Float.floatToRawIntBits(transform.m33()) != data.getInt(108)) return false;
        return (surface == LocalSurface.NONE
                        ? old.defaultSurface
                        : surface.matches(data, RenderAbi.RIGID_SURFACE_OFFSET))
                && (colour == DrawStateSnapshot.IDENTITY
                        ? old.whiteColour
                        : colourMatches(data, colour));
    }

    private static boolean colourMatches(ByteBuffer data, DrawStateSnapshot colour) {
        int offset = RenderAbi.RIGID_COLOUR_OFFSET;
        return Float.floatToRawIntBits(colour.red()) == data.getInt(offset)
                && Float.floatToRawIntBits(colour.green()) == data.getInt(offset + 4)
                && Float.floatToRawIntBits(colour.blue()) == data.getInt(offset + 8)
                && Float.floatToRawIntBits(colour.alpha()) == data.getInt(offset + 12);
    }

    static void accepted(long identity, Object source, ByteBuffer data, int offset, String group) {
        requireSubmitter();
        State old = STATES.get(identity);
        Owner owner =
                old != null && old.owner.get() == source
                        ? old.owner
                        : OWNERS.get(new Owner(source, null));
        if (owner == null) {
            owner = new Owner(source, COLLECTED);
            OWNERS.put(owner, owner);
        }
        if (old == null || old.owner != owner) {
            if (old != null) old.owner.records.remove(identity);
            owner.records.add(identity);
        }
        State state = old == null ? new State(owner, group) : old;
        data.get(offset, state.bytes);
        state.defaultSurface =
                LocalSurface.NONE.matches(state.values, RenderAbi.RIGID_SURFACE_OFFSET);
        state.whiteColour = colourMatches(state.values, DrawStateSnapshot.IDENTITY);
        state.owner = owner;
        state.group = group;
        if (old == null) STATES.put(identity, state);
        if (!REMOVED.isEmpty()) REMOVED.remove(identity);
        changes++;
    }

    public static void flushRemovals() {
        collect();
        if (REMOVED.isEmpty()) return;
        try (var batch = new LocalModelBatch(0)) {
            batch.submit();
        }
    }

    public static boolean known(long id) {
        requireSubmitter();
        return STATES.containsKey(id);
    }

    static boolean owns(long id, Object source) {
        State state = STATES.get(id);
        return state != null && state.owner.get() == source;
    }

    public static void selectOwner(Object source) {
        collect();
        var owner = OWNERS.get(new Owner(source, null));
        if (owner == null) return;
        try (var batch = new LocalModelBatch(0)) {
            for (long identity : owner.records) batch.select(identity, source);
            batch.submit();
        }
    }

    static int available() {
        return MAX_RECORDS - STATES.size();
    }

    static long[] removals() {
        collect();
        if (REMOVED.isEmpty()) return NO_REMOVALS;
        return REMOVED.stream().mapToLong(Long::longValue).toArray();
    }

    static void refused(long identity) {
        State old = STATES.remove(identity);
        if (old != null) old.owner.records.remove(identity);
    }

    static void removed(long[] ids) {
        for (long id : ids) REMOVED.remove(id);
    }

    static void selected(int count) {
        selections += count;
    }

    public static long[] counters() {
        requireSubmitter();
        return new long[] {STATES.size(), changes, selections};
    }

    static long takeComparisons() {
        if (MATCH_SOURCES != null) {
            MATCH_SOURCES.values().forEach(MatchCount::publish);
            OTHER_MATCHES.publish();
        }
        long count = comparisons;
        comparisons = 0;
        return count;
    }

    public static void invalidate() {
        Thread submitter = SUBMITTER.get();
        if (submitter != null && submitter != Thread.currentThread()) {
            INVALIDATED.set(true);
            return;
        }
        clear();
    }

    private static void clear() {
        BlockEntityPublications.restInvalidated();
        STATES.clear();
        OWNERS.clear();
        REMOVED.clear();
        while (COLLECTED.poll() != null) {}
    }
}
