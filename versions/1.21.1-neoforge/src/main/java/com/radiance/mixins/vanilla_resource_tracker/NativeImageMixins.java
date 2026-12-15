package com.radiance.mixins.vanilla_resource_tracker;

import com.mojang.blaze3d.platform.NativeImage;
import com.radiance.client.texture.IdentifierInputStream;
import com.radiance.mixin_related.extensions.vanilla_resource_tracker.INativeImageExt;
import com.radiance.render.contract.TextureHandle;
import java.io.InputStream;
import net.minecraft.resources.ResourceLocation;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Unique;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

@Mixin(NativeImage.class)
public abstract class NativeImageMixins implements INativeImageExt {

    @Unique private int targetID = -1;

    @Unique private TextureHandle targetOwner;

    @Unique private ResourceLocation identifier = null;

    @Inject(
            method =
                    "read(Lcom/mojang/blaze3d/platform/NativeImage$Format;Ljava/io/InputStream;)"
                            + "Lcom/mojang/blaze3d/platform/NativeImage;",
            at = @At(value = "RETURN"),
            cancellable = true)
    private static void readIdentifier(
            NativeImage.Format format,
            InputStream stream,
            CallbackInfoReturnable<NativeImage> cir) {
        NativeImage nativeImage = cir.getReturnValue();

        if (stream instanceof IdentifierInputStream) {
            ResourceLocation identifier = ((IdentifierInputStream) stream).getResourceId();
            ((INativeImageExt) (Object) nativeImage).radiance$setIdentifier(identifier);
            cir.setReturnValue(nativeImage);
        } else {
            cir.setReturnValue(nativeImage);
        }
    }

    @Override
    public int radiance$getTargetID() {
        return targetID;
    }

    @Override
    public void radiance$setTargetID(int id) {
        this.targetID = id;
        targetOwner = com.radiance.client.proxy.vulkan.TextureProxy.TASKS.owner(id);
    }

    @Override
    public TextureHandle radiance$getTargetOwner() {
        return targetOwner;
    }

    @Override
    public void radiance$setTargetOwner(TextureHandle owner) {
        targetOwner = owner;
        targetID = owner == null ? -1 : owner.id();
    }

    @Override
    public ResourceLocation radiance$getIdentifier() {
        return identifier;
    }

    @Override
    public void radiance$setIdentifier(ResourceLocation id) {
        this.identifier = id;
    }
}
