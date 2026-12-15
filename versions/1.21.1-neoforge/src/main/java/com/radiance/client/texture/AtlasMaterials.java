package com.radiance.client.texture;

import com.mojang.blaze3d.platform.NativeImage;
import it.unimi.dsi.fastutil.longs.Long2LongOpenHashMap;
import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import java.util.ArrayList;
import java.util.List;

/** Tracks only complete, disjoint sprite writes after stitching. Owned by the atlas image. */
final class AtlasMaterials {
    private final Long2LongOpenHashMap sizes;
    private final List<Long2ObjectOpenHashMap<Tile>> levels = new ArrayList<>();

    AtlasMaterials(int sprites, int lastLevel) {
        sizes = new Long2LongOpenHashMap(sprites);
        for (int i = 0; i <= lastLevel; i++) levels.add(new Long2ObjectOpenHashMap<>());
    }

    void add(int x, int y, int width, int height) {
        sizes.put(pair(x, y), pair(width, height));
    }

    private static long pair(int x, int y) {
        return (long) x << 32 | (y & 0xffffffffL);
    }

    Tile tile(int level, int x, int y, int width, int height) {
        if (level < 0 || level >= levels.size()) return null;
        long key = pair(x << level, y << level);
        long size = sizes.get(key);
        var tiles = levels.get(level);
        if (size == 0 || (int) (size >>> 32) >> level != width || (int) size >> level != height) {
            // A partial or foreign write can overlap several cached sprites.
            tiles.clear();
            return null;
        }
        return tiles.computeIfAbsent(key, (long unused) -> new Tile());
    }

    static final class Tile {
        private final Region[] residents = new Region[AuxiliaryTextures.values().length];

        boolean changed(AuxiliaryTextures layer, Region region) {
            int index = layer.ordinal();
            if (region.samePixels(residents[index])) return false;
            residents[index] = null;
            return true;
        }

        void uploaded(AuxiliaryTextures layer, Region region) {
            residents[layer.ordinal()] = region;
        }
    }

    // Image allocations can reuse both GL names and dimensions. Identity distinguishes them.
    record Region(
            TextureTracker.Texture target,
            NativeImage image,
            NativeImage.Format format,
            int x,
            int y,
            int presence) {
        Region {
            x = image == null ? 0 : x % image.getWidth();
            y = image == null ? 0 : y % image.getHeight();
        }

        private boolean samePixels(Region other) {
            return other != null
                    && target == other.target
                    && image == other.image
                    && format == other.format
                    && x == other.x
                    && y == other.y
                    && presence == other.presence;
        }
    }
}
