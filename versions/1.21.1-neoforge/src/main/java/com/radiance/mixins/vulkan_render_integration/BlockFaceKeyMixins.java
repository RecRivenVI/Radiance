package com.radiance.mixins.vulkan_render_integration;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.adapter.vanilla.SectionOcclusion;
import net.minecraft.core.Direction;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.state.BlockState;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;

@Mixin(Block.class)
public abstract class BlockFaceKeyMixins {
    @WrapOperation(
            method = "shouldRenderFace",
            at =
                    @At(
                            value = "NEW",
                            target =
                                    "(Lnet/minecraft/world/level/block/state/BlockState;Lnet/minecraft/world/level/block/state/BlockState;Lnet/minecraft/core/Direction;)Lnet/minecraft/world/level/block/Block$BlockStatePairKey;"))
    private static Block.BlockStatePairKey radiance$reuseFaceKey(
            BlockState first,
            BlockState second,
            Direction side,
            Operation<Block.BlockStatePairKey> original) {
        var key = SectionOcclusion.faceKey(first, second, side);
        if (key != null) return key;
        key = original.call(first, second, side);
        SectionOcclusion.rememberFaceKey(first, second, side, key);
        return key;
    }
}
