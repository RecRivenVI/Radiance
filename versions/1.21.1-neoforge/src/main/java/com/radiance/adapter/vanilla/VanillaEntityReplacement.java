package com.radiance.adapter.vanilla;

import com.mojang.blaze3d.vertex.PoseStack;
import com.radiance.client.vertex.*;
import com.radiance.mixin_related.SourceCompatibility;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.entity.*;
import net.minecraft.world.entity.*;
import net.neoforged.neoforge.client.event.RenderNameTagEvent;
import net.neoforged.neoforge.common.NeoForge;

/** Render the original non-living body or only the live attachment of a retained entity. */
public final class VanillaEntityReplacement {
    private VanillaEntityReplacement() {}

    public static boolean eligible(
            EntityRenderDispatcher dispatcher,
            Entity entity,
            MultiBufferSource buffers,
            StorageVertexConsumerProvider owner) {
        var renderer = dispatcher.getRenderer(entity);
        return PartModelCapture.ENABLED
                && (buffers == owner || buffers instanceof StorageOutlineVertexConsumerProvider)
                && !com.radiance.api.render.RasterPreviewScope.active()
                && !(renderer instanceof LivingEntityRenderer<?, ?>)
                && SourceCompatibility.producer(renderer.getClass())
                && PartModelCapture.sourceCompatible()
                && SourceCompatibility.compatible(SourceCompatibility.Source.STATIC_STATE);
    }

    public static void render(
            EntityRenderDispatcher dispatcher,
            Entity entity,
            float partial,
            PoseStack pose,
            StorageVertexConsumerProvider owner,
            MultiBufferSource buffers,
            int light) {
        render(
                dispatcher,
                entity,
                net.minecraft.util.Mth.lerp(partial, entity.yRotO, entity.getYRot()),
                partial,
                pose,
                owner,
                buffers,
                light);
    }

    public static void render(
            EntityRenderDispatcher dispatcher,
            Entity entity,
            float yaw,
            float partial,
            PoseStack pose,
            StorageVertexConsumerProvider owner,
            MultiBufferSource buffers,
            int light) {
        var renderer = dispatcher.getRenderer(entity);
        var offset = renderer.getRenderOffset(entity, partial);
        pose.pushPose();
        try {
            pose.translate(offset.x, offset.y, offset.z);
            BoundPartCapture.collect(
                    owner, null, () -> renderer.render(entity, yaw, partial, pose, buffers, light));
        } finally {
            pose.popPose();
        }
    }

    public interface NameOutput extends MultiBufferSource {
        MultiBufferSource eventBuffers();
    }

    public static <T extends Entity> void residentName(
            EntityRenderDispatcher dispatcher,
            T entity,
            float partial,
            PoseStack pose,
            NameOutput output) {
        EntityRenderer<? super T> renderer = dispatcher.getRenderer(entity);
        var offset = renderer.getRenderOffset(entity, partial);
        pose.pushPose();
        try {
            pose.translate(offset.x, offset.y, offset.z);
            int light = dispatcher.getPackedLightCoords(entity, partial);
            if (entity instanceof net.minecraft.world.entity.Display display
                    && display.renderState() != null
                    && display.renderState().brightnessOverride() != -1)
                light = display.renderState().brightnessOverride();
            name(renderer, entity, partial, pose, output, light);
        } finally {
            pose.popPose();
        }
    }

    public static void name(
            EntityRenderer<?> renderer,
            Entity entity,
            float partial,
            PoseStack pose,
            MultiBufferSource buffers,
            int light) {
        VanillaEntityAttachments.leash(renderer, entity, partial, pose, buffers);
        var event =
                new RenderNameTagEvent(
                        entity,
                        entity.getDisplayName(),
                        renderer,
                        pose,
                        buffers instanceof NameOutput target ? target.eventBuffers() : buffers,
                        light,
                        partial);
        NeoForge.EVENT_BUS.post(event);
        var names = (VanillaLivingReplacement.NameAccess) renderer;
        if (event.canRender().isTrue()
                || event.canRender().isDefault() && names.radiance$showName(entity))
            VanillaNameRequests.collect(
                    renderer,
                    entity,
                    event.getContent(),
                    pose,
                    com.radiance.client.proxy.world.EntityProxy.postTextVertexConsumerProvider
                                    != null
                            ? com.radiance.client.proxy.world.EntityProxy
                                    .postTextVertexConsumerProvider
                            : buffers,
                    light,
                    partial);
    }
}
