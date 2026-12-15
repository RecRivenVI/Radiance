package com.radiance.audit;

import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import net.minecraft.world.level.chunk.DataLayer;
import net.minecraft.world.level.lighting.DataLayerStorageMap;

/** Probe-only vanilla index beside the paged index; never enabled in performance windows. */
public interface LightIndexOracle {
    Long2ObjectOpenHashMap<DataLayer> audit$lightReference();

    void audit$lightReference(Long2ObjectOpenHashMap<DataLayer> reference);

    static long verify(Object value) {
        var source = (LightIndexOracle) value;
        var map = (DataLayerStorageMap<?>) value;
        for (var entry : source.audit$lightReference().long2ObjectEntrySet()) {
            long key = entry.getLongKey();
            if (!map.hasLayer(key) || map.getLayer(key) != entry.getValue())
                throw new IllegalStateException(
                        "Light index diverged from the vanilla map at section " + key);
        }
        return source.audit$lightReference().size();
    }
}
