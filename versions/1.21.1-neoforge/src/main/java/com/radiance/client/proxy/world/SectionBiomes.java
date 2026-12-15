package com.radiance.client.proxy.world;

import java.util.Arrays;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Holder;
import net.minecraft.world.level.biome.Biome;

/** Share overlapping biome lookups only while building one primary section. */
public final class SectionBiomes implements AutoCloseable {
    private static final ThreadLocal<SectionBiomes> LOCAL =
            ThreadLocal.withInitial(SectionBiomes::new);
    private final long[] positions = new long[4096];

    @SuppressWarnings("unchecked")
    private final Holder<Biome>[] values = (Holder<Biome>[]) new Holder<?>[positions.length];

    private ClientLevel owner;
    private int revision;
    private boolean used;

    static SectionBiomes open(ClientLevel level) {
        if (level == null || level.getClass() != ClientLevel.class) return null;
        var samples = LOCAL.get();
        if (samples.owner != null) return null;
        samples.owner = level;
        return samples;
    }

    public static SectionBiomes current(ClientLevel level) {
        var samples = LOCAL.get();
        return samples.owner == level ? samples : null;
    }

    public Holder<Biome> find(BlockPos pos, int currentRevision) {
        if (revision != currentRevision) {
            clear();
            revision = currentRevision;
        }
        int i = index(pos);
        return positions[i] == pos.asLong() ? values[i] : null;
    }

    public Holder<Biome> remember(BlockPos pos, Holder<Biome> value) {
        int i = index(pos);
        positions[i] = pos.asLong();
        values[i] = value;
        used = true;
        return value;
    }

    // X is traversed first, then Y. Retain the last eight Z rows and check the full key.
    private static int index(BlockPos pos) {
        return (pos.getX() & 31) | ((pos.getY() & 15) << 5) | ((pos.getZ() & 7) << 9);
    }

    private void clear() {
        if (used) Arrays.fill(values, null);
        used = false;
    }

    @Override
    public void close() {
        owner = null;
        clear();
    }
}
