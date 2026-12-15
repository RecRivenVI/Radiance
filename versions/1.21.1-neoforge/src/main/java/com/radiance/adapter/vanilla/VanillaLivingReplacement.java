package com.radiance.adapter.vanilla;

import com.mojang.blaze3d.vertex.PoseStack;
import com.radiance.client.vertex.PartModelCapture;
import com.radiance.client.vertex.StorageVertexConsumerProvider;
import com.radiance.mixin_related.SourceCompatibility;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.entity.*;
import net.minecraft.util.Mth;
import net.minecraft.world.entity.*;

/** The renderer owns pose, layer order, events and model switches. Capture only baked parts. */
public final class VanillaLivingReplacement {
    private VanillaLivingReplacement() {}

    public interface NameAccess {
        void radiance$shadowRadius(float value);

        void radiance$shadowStrength(float value);

        boolean radiance$showName(Entity entity);

        void radiance$name(
                Entity entity,
                net.minecraft.network.chat.Component content,
                PoseStack pose,
                MultiBufferSource buffers,
                int light,
                float partialTick);
    }

    public static boolean eligible(
            Entity entity, EntityRenderer<?> renderer, VanillaLayerAdapter.Description plan) {
        return PartModelCapture.ENABLED
                && entity instanceof LivingEntity
                && renderer instanceof LivingEntityRenderer<?, ?> living
                && !com.radiance.api.render.RasterPreviewScope.active()
                && plan.compatible()
                && SourceCompatibility.producer(renderer.getClass())
                && SourceCompatibility.producer(living.getModel().getClass())
                && PartModelCapture.sourceCompatible()
                && SourceCompatibility.compatible(SourceCompatibility.Source.STATIC_STATE);
    }

    public static void render(
            EntityRenderDispatcher dispatcher,
            LivingEntity entity,
            float partialTick,
            PoseStack pose,
            StorageVertexConsumerProvider storage,
            int light) {
        render(dispatcher, entity, partialTick, pose, storage, storage, light);
    }

    public static void render(
            EntityRenderDispatcher dispatcher,
            LivingEntity entity,
            float partialTick,
            PoseStack pose,
            StorageVertexConsumerProvider storage,
            MultiBufferSource output,
            int light) {
        var renderer = dispatcher.getRenderer(entity);
        var offset = renderer.getRenderOffset(entity, partialTick);
        float yaw = Mth.lerp(partialTick, entity.yRotO, entity.getYRot());
        pose.pushPose();
        try {
            pose.translate(offset.x, offset.y, offset.z);
            com.radiance.client.vertex.BoundPartCapture.collect(
                    storage,
                    (LivingEntityRenderer<?, ?>) renderer,
                    () -> renderer.render(entity, yaw, partialTick, pose, output, light));
        } finally {
            pose.popPose();
        }
    }
}
