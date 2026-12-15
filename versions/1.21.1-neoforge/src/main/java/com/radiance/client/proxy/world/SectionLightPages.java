package com.radiance.client.proxy.world;

import it.unimi.dsi.fastutil.longs.Long2ObjectMap;
import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import java.util.Arrays;
import net.minecraft.core.SectionPos;

/** Single-writer section index; published forks share pages until their next write. */
public final class SectionLightPages<V> {
    private static final int AXIS_BITS = 5;
    private static final int AXIS_MASK = (1 << AXIS_BITS) - 1;
    private static final int PAGE_COUNT = 1 << (2 * AXIS_BITS);
    private final Long2ObjectOpenHashMap<V>[] pages;
    private final long[] owned = new long[PAGE_COUNT / Long.SIZE];

    @SuppressWarnings("unchecked")
    public SectionLightPages(Long2ObjectMap<V> initial) {
        pages = (Long2ObjectOpenHashMap<V>[]) new Long2ObjectOpenHashMap<?>[PAGE_COUNT];
        initial.long2ObjectEntrySet().forEach(entry -> put(entry.getLongKey(), entry.getValue()));
    }

    private SectionLightPages(Long2ObjectOpenHashMap<V>[] pages) {
        this.pages = pages;
    }

    /** Publish through the storage's existing volatile visibleSectionData reference. */
    public SectionLightPages<V> fork() {
        Arrays.fill(owned, 0L);
        return new SectionLightPages<>(pages.clone());
    }

    public V get(long section) {
        var page = pages[pageIndex(section)];
        return page == null ? null : page.get(section);
    }

    public boolean containsKey(long section) {
        var page = pages[pageIndex(section)];
        return page != null && page.containsKey(section);
    }

    public V put(long section, V value) {
        int index = pageIndex(section);
        var page = pages[index];
        if (page != null && page.get(section) == value && page.containsKey(section)) return value;
        return writablePage(index).put(section, value);
    }

    public V remove(long section) {
        int index = pageIndex(section);
        var page = pages[index];
        if (page == null || !page.containsKey(section)) return null;
        return writablePage(index).remove(section);
    }

    private Long2ObjectOpenHashMap<V> writablePage(int index) {
        int word = index / Long.SIZE;
        long bit = 1L << (index % Long.SIZE);
        if ((owned[word] & bit) == 0) {
            var page = pages[index];
            pages[index] = page == null ? new Long2ObjectOpenHashMap<>(4) : page.clone();
            owned[word] |= bit;
        }
        return pages[index];
    }

    private static int pageIndex(long section) {
        // Light updates arrive in columns. A 2x2 group shares one copy on first write,
        // even across the entire build height. The map still keys by the full section.
        int x = (SectionPos.x(section) >> 1) & AXIS_MASK;
        int z = (SectionPos.z(section) >> 1) & AXIS_MASK;
        return x | (z << AXIS_BITS);
    }
}
