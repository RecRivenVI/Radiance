package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import it.unimi.dsi.fastutil.HashCommon;
import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Map;
import java.util.Random;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;
import net.minecraft.core.SectionPos;
import net.minecraft.world.level.chunk.DataLayer;
import org.junit.jupiter.api.Test;

class SectionLightPagesTest {
    @Test
    void aVerticalBatchCopiesOnePageAndPreservesDistantAliases() throws Exception {
        var pages = new SectionLightPages<Integer>(new Long2ObjectOpenHashMap<>());
        long distant = SectionPos.asLong(62, 0, 64);
        long next = SectionPos.asLong(0, 0, 0);
        pages.put(distant, 99);
        pages.put(next, 77);
        for (int x = -2; x <= -1; x++)
            for (int z = 0; z < 2; z++)
                for (int y = -4; y < 20; y++) pages.put(SectionPos.asLong(x, y, z), 1);
        var published = pages.fork();
        for (int x = -2; x <= -1; x++)
            for (int z = 0; z < 2; z++)
                for (int y = -4; y < 20; y++) {
                    long key = SectionPos.asLong(x, y, z);
                    pages.put(key, 2);
                    assertEquals(1, published.get(key));
                    assertEquals(2, pages.get(key));
                }
        var field = SectionLightPages.class.getDeclaredField("pages");
        field.setAccessible(true);
        var before = (Object[]) field.get(published);
        var after = (Object[]) field.get(pages);
        int copies = 0;
        for (int i = 0; i < before.length; i++) if (before[i] != after[i]) copies++;
        assertEquals(1, copies);
        assertEquals(99, pages.remove(distant));
        assertEquals(99, published.get(distant));
        assertEquals(77, pages.get(next));
    }

    @Test
    @SuppressWarnings("unchecked")
    void sectionGridKeepsPageBucketEntropy() throws ReflectiveOperationException {
        var pages = new SectionLightPages<Object>(new Long2ObjectOpenHashMap<>());
        Object value = new Object();
        for (int x = -32; x <= 32; x++)
            for (int z = -32; z <= 32; z++)
                for (int y = -4; y < 20; y++) pages.put(SectionPos.asLong(x, y, z), value);
        var field = SectionLightPages.class.getDeclaredField("pages");
        field.setAccessible(true);
        var tables = (Long2ObjectOpenHashMap<Object>[]) field.get(pages);
        long collisions = 0, keys = 0;
        for (var table : tables) {
            if (table == null) continue;
            int[] homes = new int[HashCommon.arraySize(table.size(), .75f)];
            for (long key : table.keySet()) {
                if (key == 0) continue;
                homes[(int) HashCommon.mix(key) & (homes.length - 1)]++;
                keys++;
            }
            for (long count : homes) collisions += count * (count - 1) / 2;
        }
        double probeLowerBound = 1.0 + (double) collisions / keys;
        System.out.println("light-page-grid mean-probe-lower-bound=" + probeLowerBound);
        assertTrue(
                probeLowerBound < 4.0,
                "Page partition exhausted bucket entropy: " + probeLowerBound);
    }

    @Test
    void randomInsertReplaceRemoveAndForkMatchIndependentHashMapSnapshots() {
        var reference = new HashMap<Long, Integer>();
        var pages = new SectionLightPages<Integer>(new Long2ObjectOpenHashMap<>());
        var snapshots = new ArrayList<Version>();
        var random = new Random(0x51ec710L);
        long[] keys = new long[4096];
        keys[0] = 0;
        keys[1] = Long.MIN_VALUE;
        keys[2] = Long.MAX_VALUE;
        for (int i = 3; i < keys.length; i++) keys[i] = random.nextLong();
        for (int i = 0; i < 80_000; i++) {
            long key = keys[random.nextInt(keys.length)];
            if (random.nextInt(3) == 0) assertEquals(reference.remove(key), pages.remove(key));
            else {
                Integer value = random.nextInt();
                assertEquals(reference.put(key, value), pages.put(key, value));
            }
            assertEquals(reference.containsKey(key), pages.containsKey(key));
            assertEquals(reference.get(key), pages.get(key));
            if (i % 2000 == 0) snapshots.add(new Version(pages.fork(), Map.copyOf(reference)));
        }
        snapshots.add(new Version(pages, reference));
        for (var version : snapshots)
            for (long key : keys) {
                assertEquals(version.reference.get(key), version.pages.get(key));
                assertEquals(version.reference.containsKey(key), version.pages.containsKey(key));
            }
    }

    @Test
    void publishedVersionsStayStableDuringConcurrentPublicationAndUnload() throws Exception {
        var pages = new SectionLightPages<Integer>(new Long2ObjectOpenHashMap<>());
        var reference = new HashMap<Long, Integer>();
        for (long i = 0; i < 2048; i++) {
            pages.put(i, (int) i);
            reference.put(i, (int) i);
        }
        var published = new AtomicReference<>(new Version(pages.fork(), Map.copyOf(reference)));
        var finished = new AtomicBoolean();
        try (var pool = Executors.newFixedThreadPool(4)) {
            var readers = new ArrayList<java.util.concurrent.Future<?>>();
            for (int i = 0; i < 4; i++)
                readers.add(
                        pool.submit(
                                () -> {
                                    do {
                                        var version = published.get();
                                        for (long key = 0; key < 2048; key++)
                                            assertEquals(
                                                    version.reference.get(key),
                                                    version.pages.get(key));
                                    } while (!finished.get());
                                }));
            try {
                var random = new Random(0xc0ffee);
                for (int version = 0; version < 400; version++) {
                    for (int change = 0; change < 64; change++) {
                        long key = random.nextInt(2048);
                        if ((change & 1) == 0) {
                            pages.remove(key);
                            reference.remove(key);
                        } else {
                            pages.put(key, version);
                            reference.put(key, version);
                        }
                    }
                    published.set(new Version(pages.fork(), Map.copyOf(reference)));
                }
            } finally {
                finished.set(true);
            }
            for (var reader : readers) reader.get();
        }
    }

    @Test
    void vanillaDataLayerCopyOnFirstWriteProtectsOldPublishedLightValues() {
        var initial = new Long2ObjectOpenHashMap<DataLayer>();
        var layer = new DataLayer(7);
        initial.put(0, layer);
        var writer = new SectionLightPages<>(initial);
        var published = writer.fork();
        var changed = writer.get(0).copy();
        writer.put(0, changed);
        for (int x = 0; x < 16; x++)
            for (int y = 0; y < 16; y++)
                for (int z = 0; z < 16; z++) {
                    changed.set(x, y, z, (x + y + z) & 15);
                    assertEquals(7, published.get(0).get(x, y, z));
                }
        writer.remove(0);
        assertSame(layer, published.get(0));
        assertNull(writer.get(0));
    }

    private record Version(SectionLightPages<Integer> pages, Map<Long, Integer> reference) {}
}
