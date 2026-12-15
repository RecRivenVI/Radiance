package com.radiance.audit.mixin;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.mojang.blaze3d.vertex.PoseStack;
import com.radiance.adapter.vanilla.VanillaEntityReplacement;
import com.radiance.adapter.vanilla.VanillaLivingReplacement;
import com.radiance.audit.FrameProfiler;
import com.radiance.audit.FrameTimings.Stage;
import com.radiance.audit.ProducerCensus;
import com.radiance.client.vertex.BoundPartCapture;
import com.radiance.client.vertex.RigidModelCapture;
import com.radiance.client.vertex.StorageVertexConsumerProvider;
import java.util.List;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.entity.EntityRenderDispatcher;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.LivingEntity;
import org.spongepowered.asm.mixin.Mixin;

/** Observe owned extraction boundaries without modifying the vanilla source qualification. */
public final class ProfileTakeoverWorkMixins {
    private ProfileTakeoverWorkMixins() {}

    @Mixin(value = VanillaEntityReplacement.class, remap = false)
    public abstract static class Entities {
        @WrapMethod(
                method =
                        "render(Lnet/minecraft/client/renderer/entity/EntityRenderDispatcher;Lnet/minecraft/world/entity/Entity;FFLcom/mojang/blaze3d/vertex/PoseStack;Lcom/radiance/client/vertex/StorageVertexConsumerProvider;Lnet/minecraft/client/renderer/MultiBufferSource;I)V")
        private static void audit$state(
                EntityRenderDispatcher dispatcher,
                Entity entity,
                float yaw,
                float partial,
                PoseStack pose,
                StorageVertexConsumerProvider owner,
                MultiBufferSource buffers,
                int light,
                Operation<Void> original) {
            try (var stage = FrameProfiler.span(Stage.ENTITY_SOURCE_STATE);
                    var producer =
                            ProducerCensus.renderer(
                                    "takeover/entity", dispatcher.getRenderer(entity))) {
                original.call(dispatcher, entity, yaw, partial, pose, owner, buffers, light);
            }
        }
    }

    @Mixin(value = VanillaLivingReplacement.class, remap = false)
    public abstract static class Living {
        @WrapMethod(
                method =
                        "render(Lnet/minecraft/client/renderer/entity/EntityRenderDispatcher;Lnet/minecraft/world/entity/LivingEntity;FLcom/mojang/blaze3d/vertex/PoseStack;Lcom/radiance/client/vertex/StorageVertexConsumerProvider;Lnet/minecraft/client/renderer/MultiBufferSource;I)V")
        private static void audit$state(
                EntityRenderDispatcher dispatcher,
                LivingEntity entity,
                float partial,
                PoseStack pose,
                StorageVertexConsumerProvider owner,
                MultiBufferSource buffers,
                int light,
                Operation<Void> original) {
            try (var stage = FrameProfiler.span(Stage.ENTITY_SOURCE_STATE);
                    var producer =
                            ProducerCensus.renderer(
                                    "takeover/living", dispatcher.getRenderer(entity))) {
                original.call(dispatcher, entity, partial, pose, owner, buffers, light);
            }
        }
    }

    @Mixin(value = BoundPartCapture.class, remap = false)
    public abstract static class Poses {
        @WrapMethod(method = "add")
        private void audit$pose(
                BoundPartCapture.Part part,
                net.minecraft.client.renderer.RenderType layer,
                com.mojang.blaze3d.vertex.VertexConsumer consumer,
                int light,
                int overlay,
                Operation<Void> original) {
            try (var stage = FrameProfiler.span(Stage.ENTITY_POSE_EXTRACT)) {
                original.call(part, layer, consumer, light, overlay);
            }
        }
    }

    @Mixin(value = BoundPartCapture.class, remap = false)
    public abstract static class Bindings {
        @WrapMethod(method = "submit")
        private void audit$bindings(Operation<Void> original) {
            try (var stage = FrameProfiler.span(Stage.ENTITY_PART_BINDINGS)) {
                original.call();
            }
        }
    }

    @Mixin(value = RigidModelCapture.class, remap = false)
    public abstract static class Packing {
        @WrapMethod(method = "submitAll")
        private static void audit$packing(
                List<RigidModelCapture.Draw> draws, Operation<Void> original) {
            try (var stage = FrameProfiler.span(Stage.ENTITY_BATCH_PACK)) {
                original.call(draws);
            }
        }
    }
}
