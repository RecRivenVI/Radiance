package com.radiance.mixin_related.extensions.vulkan_render_integration;

public interface INativeImageExt {

    void radiance$loadFromTextureImageWithoutUI(int level, boolean removeAlpha);

    long radiance$getPointer();
}
