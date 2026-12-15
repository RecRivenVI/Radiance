package com.radiance.adapter.vanilla;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.DefaultVertexFormat;
import com.mojang.blaze3d.vertex.VertexFormat;
import com.radiance.client.constant.Constants.GeometryTypes;
import net.minecraft.client.renderer.RenderType;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;

class VanillaMaterialFallbackTest {
    @BeforeAll
    static void bootstrap() {
        net.minecraft.SharedConstants.tryDetectVersion();
        net.neoforged.fml.loading.LoadingModList.of(
                java.util.List.of(),
                java.util.List.of(),
                java.util.List.of(),
                java.util.List.of(),
                java.util.Map.of());
        net.minecraft.server.Bootstrap.bootStrap();
    }

    private static final class PlainLayer extends RenderType {
        PlainLayer(String name) {
            super(
                    name,
                    DefaultVertexFormat.POSITION,
                    VertexFormat.Mode.TRIANGLES,
                    256,
                    false,
                    false,
                    () -> {},
                    () -> {});
        }
    }

    @Test
    void nonCompositeSourceRetainsConservativeAnyHitAndNoReflectPolicy() {
        RenderType custom = new PlainLayer("custom_plain_source");
        assertEquals(
                net.minecraft.client.renderer.texture.MissingTextureAtlasSprite.getLocation(),
                VanillaMaterialAdapter.textureId(custom));
        assertEquals(
                GeometryTypes.WORLD_TRANSPARENT,
                assertDoesNotThrow(() -> VanillaMaterialAdapter.getGeometryType(custom, true)));
        assertEquals(
                GeometryTypes.WORLD_NO_REFLECT,
                VanillaMaterialAdapter.getGeometryType(custom, false));
    }

    @Test
    void nonCompositeSpecialSourceClassificationRemainsIntact() {
        assertEquals(
                GeometryTypes.END_PORTAL,
                VanillaMaterialAdapter.getGeometryType(new PlainLayer("custom_end_portal"), true));
    }
}
