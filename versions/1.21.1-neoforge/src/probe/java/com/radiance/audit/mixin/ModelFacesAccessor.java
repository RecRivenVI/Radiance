package com.radiance.audit.mixin;

import java.util.List;
import net.minecraft.client.renderer.block.model.BakedQuad;
import net.minecraft.client.resources.model.SimpleBakedModel;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.gen.Accessor;

@Mixin(SimpleBakedModel.class)
public interface ModelFacesAccessor {
    @Accessor("unculledFaces")
    List<BakedQuad> audit$faces();
}
