package com.radiance.adapter.vanilla;

import com.radiance.client.vertex.BakedModelTakeover;
import com.radiance.mixin_related.SourceCompatibility;
import net.minecraft.client.renderer.block.BlockRenderDispatcher;
import net.minecraft.client.resources.model.BakedModel;
import net.minecraft.client.resources.model.SimpleBakedModel;
import net.minecraft.client.resources.model.WeightedBakedModel;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.util.RandomSource;
import net.minecraft.world.level.BlockGetter;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.state.BlockState;
import net.neoforged.neoforge.client.model.data.ModelData;
import net.neoforged.neoforge.client.model.lighting.LightPipelineAwareModelBlockRenderer;

/** A section-local proof that tessellation with side checks cannot produce a single quad. */
public final class SectionOcclusion {
    private static final Direction[] SIDES = Direction.values();
    private static final ThreadLocal<FaceKeys> KEYS = ThreadLocal.withInitial(FaceKeys::new);

    // Only deduplicate the immutable key. The visibility decision, including any hooks
    // for this position, belongs to Block.shouldRenderFace on every invocation.
    private static final class FaceKeys {
        static final int PAIRS = 1024;
        private final BlockState[] first = new BlockState[PAIRS];
        private final BlockState[] second = new BlockState[PAIRS];
        private final Block.BlockStatePairKey[] keys =
                new Block.BlockStatePairKey[PAIRS * SIDES.length];
    }

    private static int slot(BlockState first, BlockState second) {
        int hash =
                System.identityHashCode(first)
                        ^ Integer.rotateLeft(System.identityHashCode(second), 16);
        return (hash * 0x9e3779b9) >>> (32 - Integer.numberOfTrailingZeros(FaceKeys.PAIRS));
    }

    public static Block.BlockStatePairKey faceKey(
            BlockState first, BlockState second, Direction side) {
        var cache = KEYS.get();
        int slot = slot(first, second);
        return cache.first[slot] == first && cache.second[slot] == second
                ? cache.keys[slot * SIDES.length + side.ordinal()]
                : null;
    }

    public static void rememberFaceKey(
            BlockState first, BlockState second, Direction side, Block.BlockStatePairKey key) {
        var cache = KEYS.get();
        int slot = slot(first, second);
        int base = slot * SIDES.length;
        if (cache.first[slot] != first || cache.second[slot] != second) {
            java.util.Arrays.fill(cache.keys, base, base + SIDES.length, null);
            cache.first[slot] = first;
            cache.second[slot] = second;
        }
        cache.keys[base + side.ordinal()] = key;
    }

    private final BlockPos.MutableBlockPos neighbor = new BlockPos.MutableBlockPos();
    private BakedModel last;
    private boolean culledOnly;

    public static boolean supported(BlockRenderDispatcher renderer) {
        return renderer.getClass() == BlockRenderDispatcher.class
                && renderer.getModelRenderer().getClass()
                        == LightPipelineAwareModelBlockRenderer.class
                && BakedModelTakeover.sourceCompatible()
                && SourceCompatibility.declaredProducer(BlockRenderDispatcher.class);
    }

    public boolean hidden(
            BlockGetter world,
            BlockPos pos,
            BlockState state,
            BakedModel model,
            ModelData data,
            RandomSource random) {
        if (data != ModelData.EMPTY
                || state.getClass() != BlockState.class
                || state.getBlock().hasDynamicShape()
                || !state.isSolidRender(world, pos)) return false;
        if (model != last) {
            culledOnly = directionalOnly(model, state, random);
            last = model;
        }
        if (!culledOnly) return false;
        // The actual renderer can expose a contact between two full cubes.
        for (Direction side : SIDES) {
            neighbor.setWithOffset(pos, side);
            if (Block.shouldRenderFace(state, world, pos, side, neighbor)) return false;
        }
        return true;
    }

    private static boolean directionalOnly(
            BakedModel model, BlockState state, RandomSource random) {
        if (model.getClass() == SimpleBakedModel.class)
            return model.getQuads(state, null, random).isEmpty();

        // Inspect every variant without advancing the random sequence used for layer selection.
        if (model.getClass() != WeightedBakedModel.class
                || !(model instanceof VanillaWorldBlockRequests.CompositeModel weighted))
            return false;
        var children = weighted.radiance$children();
        for (int i = 0; i < children.size(); ++i) {
            var child = children.get(i);
            if (child.getClass() != SimpleBakedModel.class
                    || !child.getQuads(state, null, random).isEmpty()) return false;
        }
        return !children.isEmpty();
    }
}
