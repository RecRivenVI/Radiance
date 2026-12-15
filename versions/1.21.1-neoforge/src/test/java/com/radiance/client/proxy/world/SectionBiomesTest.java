package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import net.minecraft.core.BlockPos;
import net.minecraft.core.Holder;
import net.minecraft.core.HolderOwner;
import net.minecraft.world.level.biome.Biome;
import net.minecraft.world.level.biome.Biomes;
import org.junit.jupiter.api.Test;

class SectionBiomesTest {
    @Test
    void collisionsOnlyEvictAndThePositionIsCopiedByValue() {
        var samples = new SectionBiomes();
        var owner = new HolderOwner<Biome>() {};
        var forest = Holder.Reference.createStandAlone(owner, Biomes.FOREST);
        var desert = Holder.Reference.createStandAlone(owner, Biomes.DESERT);
        var pos = new BlockPos.MutableBlockPos(-17, -1, 63);
        var original = pos.immutable();
        assertNull(samples.find(pos, 1));
        samples.remember(pos, forest);
        pos.move(32, 16, -8);
        assertNull(samples.find(pos, 1));
        assertSame(forest, samples.find(original, 1));
        samples.remember(pos, desert);
        assertSame(desert, samples.find(pos, 1));
        assertNull(samples.find(original, 1));
    }

    @Test
    void invalidationAndSectionEndBothDropCachedBiomes() {
        var samples = new SectionBiomes();
        var value = Holder.Reference.createStandAlone(new HolderOwner<Biome>() {}, Biomes.PLAINS);
        assertNull(samples.find(BlockPos.ZERO, 13));
        samples.remember(BlockPos.ZERO, value);
        assertSame(value, samples.find(BlockPos.ZERO, 13));
        assertNull(samples.find(BlockPos.ZERO, 14));
        samples.remember(BlockPos.ZERO, value);
        samples.close();
        assertNull(samples.find(BlockPos.ZERO, 14));
    }
}
