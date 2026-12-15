package com.radiance.audit.mixin;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.audit.RendererReplacementProbe;
import net.minecraft.client.renderer.RenderType;
import org.spongepowered.asm.mixin.Mixin;

@Mixin(targets = "com.radiance.client.vertex.BoundPartCapture", remap = false)
public abstract class ReplacementInputComparisonMixin {
    @WrapMethod(method = "add")
    private void audit$input(
            com.radiance.client.vertex.BoundPartCapture.Part part,
            RenderType layer,
            VertexConsumer consumer,
            int light,
            int overlay,
            Operation<Void> original) {
        RendererReplacementProbe.candidateParts(part, consumer, light, overlay);
        original.call(part, layer, consumer, light, overlay);
    }
}
