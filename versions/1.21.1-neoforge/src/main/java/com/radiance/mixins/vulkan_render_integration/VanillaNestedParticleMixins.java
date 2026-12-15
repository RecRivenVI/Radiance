package com.radiance.mixins.vulkan_render_integration;

import com.radiance.adapter.vanilla.*;
import com.radiance.client.vertex.*;
import com.radiance.mixin_related.SourceCompatibility;
import net.minecraft.client.Camera;
import net.minecraft.client.model.Model;
import net.minecraft.client.particle.*;
import net.minecraft.client.renderer.entity.EntityRenderDispatcher;
import net.minecraft.world.entity.Entity;
import org.spongepowered.asm.mixin.*;

public final class VanillaNestedParticleMixins {
    private VanillaNestedParticleMixins() {}

    @Mixin(MobAppearanceParticle.class)
    public abstract static class Apparitions implements VanillaNestedParticleRequests.Source {
        @Shadow @Final private Model model;

        public boolean radiance$nested(
                StorageVertexConsumerProvider output, Camera camera, float partial) {
            if (!PartModelCapture.ENABLED
                    || !SourceCompatibility.producer(getClass())
                    || !SourceCompatibility.producer(model.getClass())
                    || !PartModelCapture.sourceCompatible()) return false;
            output.nestedParticle(this, System.identityHashCode(this));
            // The apparition supplies an explicit fullbright lightmap to its model.
            try (var emission = PBRMaterialContext.pushAlbedoEmission(1)) {
                BoundPartCapture.collect(
                        output,
                        null,
                        () ->
                                ((MobAppearanceParticle) (Object) this)
                                        .render(null, camera, partial));
            }
            return true;
        }
    }

    @Mixin(ItemPickupParticle.class)
    public abstract static class Pickups implements VanillaNestedParticleRequests.Source {
        @Shadow @Final private Entity itemEntity;
        @Shadow @Final private EntityRenderDispatcher entityRenderDispatcher;

        public boolean radiance$nested(
                StorageVertexConsumerProvider output, Camera camera, float partial) {
            if (!PartModelCapture.ENABLED || !SourceCompatibility.producer(getClass()))
                return false;
            var renderer = entityRenderDispatcher.getRenderer(itemEntity);
            boolean living =
                    itemEntity instanceof net.minecraft.world.entity.LivingEntity
                            && VanillaLivingReplacement.eligible(
                                    itemEntity,
                                    renderer,
                                    VanillaLayerAdapter.describeSource(itemEntity, renderer));
            if (!living
                    && !VanillaEntityReplacement.eligible(
                            entityRenderDispatcher, itemEntity, output, output)) return false;
            output.nestedParticle(this, System.identityHashCode(this));
            BoundPartCapture.collect(
                    output,
                    renderer
                                    instanceof
                                    net.minecraft.client.renderer.entity.LivingEntityRenderer<?, ?>
                                            actor
                            ? actor
                            : null,
                    () -> ((ItemPickupParticle) (Object) this).render(null, camera, partial));
            return true;
        }
    }
}
