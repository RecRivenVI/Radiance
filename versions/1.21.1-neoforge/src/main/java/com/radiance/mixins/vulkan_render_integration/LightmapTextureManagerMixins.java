package com.radiance.mixins.vulkan_render_integration;

import com.mojang.blaze3d.systems.RenderSystem;
import com.radiance.api.render.SourceHooks;
import com.radiance.mixin_related.extensions.vulkan_render_integration.ILightMapManagerExt;
import net.minecraft.client.renderer.LightTexture;
import net.minecraft.client.renderer.texture.DynamicTexture;
import net.minecraft.resources.ResourceLocation;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

@Mixin(LightTexture.class)
public abstract class LightmapTextureManagerMixins implements ILightMapManagerExt {
    @Final @Shadow private DynamicTexture lightTexture;
    @Final @Shadow private ResourceLocation lightTextureLocation;

    // Keep the game's light texture update and NeoForge colour callbacks. Vulkan owns
    // sampler state, so the raster preview must not run the subsequent GL setup.
    @Inject(method = "turnOnLightLayer()V", at = @At("HEAD"), cancellable = true)
    private void radiance$turnOnLightLayer(CallbackInfo ci) {
        int override = SourceHooks.lightmap();
        if (override >= 0) RenderSystem.setShaderTexture(2, override);
        else RenderSystem.setShaderTexture(2, this.lightTextureLocation);
        ci.cancel();
    }

    @Override
    public int radiance$getTextureId() {
        return this.lightTexture.getId();
    }
}
