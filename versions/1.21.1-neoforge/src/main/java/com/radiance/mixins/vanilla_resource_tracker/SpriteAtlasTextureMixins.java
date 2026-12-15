package com.radiance.mixins.vanilla_resource_tracker;

import com.llamalad7.mixinextras.sugar.Local;
import com.radiance.client.texture.AuxiliaryTextures;
import com.radiance.mixin_related.extensions.vanilla_resource_tracker.ISpriteExt;
import net.minecraft.client.renderer.texture.SpriteLoader;
import net.minecraft.client.renderer.texture.TextureAtlas;
import net.minecraft.client.renderer.texture.TextureAtlasSprite;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

@Mixin(TextureAtlas.class)
public abstract class SpriteAtlasTextureMixins extends AbstractTextureMixins {

    @Inject(method = "upload", at = @At("RETURN"))
    private void radiance$trackAtlasMaterials(
            SpriteLoader.Preparations preparations, CallbackInfo ci) {
        AuxiliaryTextures.atlasReady(getId(), preparations);
    }

    @Inject(method = "upload", at = @At("HEAD"))
    private void radiance$captureVoxyAtlas(
            SpriteLoader.Preparations preparations, CallbackInfo ci) {
        TextureAtlas atlas = (TextureAtlas) (Object) this;
        if (atlas.location().equals(TextureAtlas.LOCATION_BLOCKS))
            com.radiance.api.render.SourceHooks.atlas(
                    com.radiance.client.proxy.vulkan.TextureProxy.TASKS.owner(getId()),
                    preparations.width(),
                    preparations.height());
    }

    @Inject(
            method = "upload(Lnet/minecraft/client/renderer/texture/SpriteLoader$Preparations;)V",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lnet/minecraft/client/renderer/texture/TextureAtlasSprite;uploadFirstFrame()V"))
    public void setImageTargetIDBeforeUpload(
            SpriteLoader.Preparations stitchResult,
            CallbackInfo ci,
            @Local TextureAtlasSprite sprite) {
        int id = getId();
        ((ISpriteExt) sprite).radiance$setTargetID(id);
    }
}
