package com.radiance.mixins.vulkan_render_integration;

import com.mojang.blaze3d.vertex.PoseStack;
import com.radiance.adapter.vanilla.*;
import com.radiance.client.vertex.*;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.blockentity.*;
import net.minecraft.world.level.block.*;
import net.minecraft.world.level.block.entity.*;
import org.spongepowered.asm.mixin.*;

@Mixin(SignRenderer.class)
public abstract class VanillaSignDefinitionMixins implements VanillaBlockReplacement.SignOutline {
    @Shadow
    static boolean isOutlineVisible(net.minecraft.core.BlockPos pos, int color) {
        throw new AssertionError();
    }

    @Override
    public boolean radiance$outlined(SignBlockEntity sign, SignText text) {
        return text.hasGlowingText()
                && isOutlineVisible(sign.getBlockPos(), text.getColor().getTextColor());
    }

    @com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod(method = "renderSignText")
    private void radiance$textMaterial(
            net.minecraft.core.BlockPos pos,
            SignText text,
            PoseStack pose,
            MultiBufferSource buffers,
            int light,
            int lineHeight,
            int width,
            boolean front,
            com.llamalad7.mixinextras.injector.wrapoperation.Operation<Void> original) {
        try (var material =
                com.radiance.client.vertex.PBRMaterialContext.pushAlbedoEmission(
                        text.hasGlowingText()
                                        && !com.radiance.api.render.RasterPreviewScope.active()
                                ? 1
                                : 0)) {
            original.call(pos, text, pose, buffers, light, lineHeight, width, front);
        }
    }
}
