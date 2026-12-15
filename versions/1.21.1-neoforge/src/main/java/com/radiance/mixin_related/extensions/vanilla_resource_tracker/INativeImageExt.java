package com.radiance.mixin_related.extensions.vanilla_resource_tracker;

import com.radiance.render.contract.TextureHandle;
import net.minecraft.resources.ResourceLocation;

public interface INativeImageExt {

    int radiance$getTargetID();

    void radiance$setTargetID(int id);

    TextureHandle radiance$getTargetOwner();

    void radiance$setTargetOwner(TextureHandle owner);

    ResourceLocation radiance$getIdentifier();

    void radiance$setIdentifier(ResourceLocation id);
}
