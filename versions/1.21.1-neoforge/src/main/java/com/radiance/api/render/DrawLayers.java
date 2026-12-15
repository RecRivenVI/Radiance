package com.radiance.api.render;

import com.mojang.blaze3d.vertex.ByteBufferBuilder;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.client.vertex.PBRVertexConsumer;
import com.radiance.render.contract.SurfaceMaterial.MaterialPolicy;
import java.util.Optional;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.resources.ResourceLocation;

/** Current-target inspection boundary; source interpretation stays with the registering adapter. */
public final class DrawLayers {
    private DrawLayers() {}

    public static Optional<ResourceLocation> texture(RenderType layer) {
        return layer instanceof RenderType.CompositeRenderType composite
                ? composite.state.textureState.cutoutTexture()
                : Optional.empty();
    }

    /** Apply a material's culling choice without discarding current winding or cull mode. */
    public static int faceFlags(boolean cull) {
        return com.radiance.client.render.MaterialFaces.withEnabled(cull);
    }

    public static boolean isPhysical(VertexConsumer output) {
        return output instanceof PBRVertexConsumer;
    }

    /** Explicit source fields need the full vertex format, including normal and emission. */
    public static VertexConsumer physicalQuads(
            ByteBufferBuilder allocator,
            RenderType layer,
            MaterialPolicy material,
            float emission) {
        var vertices = PBRVertexConsumer.dynamicMaterial(allocator, layer, false, material);
        vertices.setDefaultAlbedoEmission(emission);
        return vertices;
    }
}
