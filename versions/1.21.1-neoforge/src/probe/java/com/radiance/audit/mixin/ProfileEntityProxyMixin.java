package com.radiance.audit.mixin;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.api.render.RenderSpace;
import com.radiance.audit.FrameProfiler;
import com.radiance.audit.FrameTimings.Stage;
import com.radiance.audit.MovingModelsProbe;
import com.radiance.audit.ParticleSheetProbe;
import com.radiance.client.constant.Constants;
import com.radiance.client.proxy.world.EntityProxy;
import com.radiance.client.proxy.world.EntityProxy.EntityRenderDataList;
import com.radiance.client.vertex.StorageVertexConsumerProvider;
import it.unimi.dsi.fastutil.longs.Long2ObjectMap;
import java.util.List;
import java.util.SortedSet;
import net.minecraft.client.Camera;
import net.minecraft.client.DeltaTracker;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.renderer.ItemInHandRenderer;
import net.minecraft.client.renderer.RenderBuffers;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.ViewArea;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderDispatcher;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderer;
import net.minecraft.client.renderer.chunk.SectionRenderDispatcher;
import net.minecraft.client.renderer.debug.DebugRenderer;
import net.minecraft.client.renderer.entity.EntityRenderDispatcher;
import net.minecraft.server.level.BlockDestructionProgress;
import net.minecraft.util.Tuple;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.level.block.entity.BlockEntity;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;

@Mixin(value = EntityProxy.class, remap = false)
public abstract class ProfileEntityProxyMixin {
    @WrapMethod(method = "processEntityRenderData")
    private static void audit$produced(
            StorageVertexConsumerProvider provider,
            int hash,
            double x,
            double y,
            double z,
            int visibility,
            int postFlag,
            int prebuilt,
            boolean reflect,
            java.util.function.Function<RenderType, String> names,
            boolean post,
            EntityRenderDataList data,
            Operation<Void> original) {
        int first = data.size();
        try (var stage = FrameProfiler.span(Stage.ENTITY_OUTPUT)) {
            original.call(
                    provider,
                    hash,
                    x,
                    y,
                    z,
                    visibility,
                    postFlag,
                    prebuilt,
                    reflect,
                    names,
                    post,
                    data);
        }
        com.radiance.audit.ProducerCensus.produced(provider, data, first);
        com.radiance.audit.InstanceInputCensus.produced(provider, data, first);
        com.radiance.audit.PartModelProbe.captured(hash, data, first);
        if (MovingModelsProbe.LINES) MovingModelsProbe.lines(data, first);
        if (ParticleSheetProbe.ACTIVE) ParticleSheetProbe.produced(data, first);
    }

    @WrapOperation(
            method = "queueBuildInternal",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lcom/radiance/client/render/MaterialFaces;drawState(Lnet/minecraft/client/renderer/RenderType;)Lcom/radiance/render/contract/DrawStateSnapshot;"))
    private static com.radiance.render.contract.DrawStateSnapshot audit$faces(
            RenderType layer, Operation<com.radiance.render.contract.DrawStateSnapshot> original) {
        try (var census = com.radiance.audit.ProducerCensus.face(layer);
                var ignored = FrameProfiler.span(Stage.GEOMETRY_FACE_STATE)) {
            return original.call(layer);
        }
    }

    @WrapOperation(
            method = "queueBuildInternal",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lcom/radiance/client/world/EntitySubmissionBuffers;allocate(I)Ljava/nio/ByteBuffer;"))
    private static java.nio.ByteBuffer audit$allocate(
            com.radiance.client.world.EntitySubmissionBuffers allocator,
            int bytes,
            Operation<java.nio.ByteBuffer> original) {
        try (var ignored = FrameProfiler.span(Stage.GEOMETRY_ALLOCATE)) {
            return original.call(allocator, bytes);
        }
    }

    @WrapOperation(
            method = "queueBuildInternal",
            at =
                    @At(
                            value = "NEW",
                            target = "(I)Lcom/radiance/client/world/EntitySubmissionBuffers;"))
    private static com.radiance.client.world.EntitySubmissionBuffers audit$arena(
            int bytes, Operation<com.radiance.client.world.EntitySubmissionBuffers> original) {
        try (var ignored = FrameProfiler.span(Stage.GEOMETRY_ALLOCATE)) {
            return original.call(bytes);
        }
    }

    @WrapOperation(
            method = "queueBuildInternal",
            at =
                    @At(
                            value = "INVOKE",
                            target = "Lcom/radiance/client/world/EntitySubmissionBuffers;close()V"))
    private static void audit$releaseArena(
            com.radiance.client.world.EntitySubmissionBuffers arena, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.GEOMETRY_FREE)) {
            original.call(arena);
        }
    }

    @WrapMethod(method = "closeBuiltBuffers")
    private static void audit$closeBuffers(EntityRenderDataList data, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.GEOMETRY_CLOSE)) {
            original.call(data);
        }
    }

    @WrapMethod(method = "closeStorageVertexConsumerProviders")
    private static void audit$closeProviders(
            List<StorageVertexConsumerProvider> providers, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.GEOMETRY_CLOSE)) {
            original.call(providers);
        }
    }

    @WrapMethod(method = "queueEntitiesBuild")
    private static void audit$queueEntitiesBuild(
            Camera camera,
            List<Entity> renderedEntities,
            EntityRenderDispatcher entityRenderDispatcher,
            DeltaTracker tickCounter,
            boolean canDrawEntityOutlines,
            Operation<Void> original) {
        FrameProfiler.entities(renderedEntities.size());
        if (MovingModelsProbe.ACTIVE) MovingModelsProbe.before(renderedEntities);
        try (var ignored = FrameProfiler.span(Stage.ENTITIES)) {
            original.call(
                    camera,
                    renderedEntities,
                    entityRenderDispatcher,
                    tickCounter,
                    canDrawEntityOutlines);
        }
        if (MovingModelsProbe.ACTIVE) MovingModelsProbe.after();
    }

    @WrapMethod(method = "renderEntityAtOrigin")
    private static void audit$fallback(
            EntityRenderDispatcher dispatcher,
            Entity entity,
            float partialTick,
            com.mojang.blaze3d.vertex.PoseStack pose,
            net.minecraft.client.renderer.MultiBufferSource buffers,
            int light,
            Operation<Void> original) {
        try (var producer =
                com.radiance.audit.ProducerCensus.renderer(
                        "capture/entity", dispatcher.getRenderer(entity))) {
            original.call(dispatcher, entity, partialTick, pose, buffers, light);
        }
    }

    @WrapMethod(method = "queueBlockEntitiesRebuild")
    private static Tuple<List<StorageVertexConsumerProvider>, EntityRenderDataList>
            audit$queueBlockEntitiesRebuild(
                    ViewArea chunks,
                    List<BlockEntity> noCullingBlockEntities,
                    Long2ObjectMap<SortedSet<BlockDestructionProgress>> blockBreakingProgressions,
                    BlockEntityRenderDispatcher blockEntityRenderDispatcher,
                    float tickDelta,
                    Operation<Tuple<List<StorageVertexConsumerProvider>, EntityRenderDataList>>
                            original) {
        FrameProfiler.blockEntityVisits(noCullingBlockEntities.size());
        try (var ignored = FrameProfiler.span(Stage.BLOCK_ENTITIES)) {
            return original.call(
                    chunks,
                    noCullingBlockEntities,
                    blockBreakingProgressions,
                    blockEntityRenderDispatcher,
                    tickDelta);
        }
    }

    @WrapOperation(
            method = "queueBlockEntitiesRebuild",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lnet/minecraft/client/renderer/chunk/SectionRenderDispatcher$CompiledSection;getRenderableBlockEntities()Ljava/util/List;"))
    private static List<BlockEntity> audit$sectionVisits(
            SectionRenderDispatcher.CompiledSection section,
            Operation<List<BlockEntity>> original) {
        var result = original.call(section);
        FrameProfiler.blockEntityVisits(result.size());
        return result;
    }

    @WrapOperation(
            method = "queueBlockEntitiesRebuild",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lcom/radiance/adapter/vanilla/VanillaBlockReplacement;stableInputs(Lnet/minecraft/client/renderer/blockentity/BlockEntityRenderer;Lnet/minecraft/world/level/block/entity/BlockEntity;FLcom/radiance/api/render/RenderSpace$Placement;)Ljava/lang/Object;"))
    private static Object audit$stableInputs(
            BlockEntityRenderer<?> renderer,
            BlockEntity entity,
            float tickDelta,
            RenderSpace.Placement placement,
            Operation<Object> original) {
        try (var ignored = FrameProfiler.span(Stage.BLOCK_ENTITY_STABLE_INPUTS)) {
            return original.call(renderer, entity, tickDelta, placement);
        }
    }

    @WrapOperation(
            method = "queueBlockEntitiesRebuild",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lcom/radiance/api/render/BlockEntityPublications;selectStable(Lnet/minecraft/world/level/block/entity/BlockEntity;Ljava/lang/Object;)Z"))
    private static boolean audit$selectStable(
            BlockEntity entity, Object inputs, Operation<Boolean> original) {
        boolean reused;
        try (var ignored = FrameProfiler.span(Stage.BLOCK_ENTITY_SELECT)) {
            reused = original.call(entity, inputs);
        }
        FrameProfiler.blockEntitySelection(reused);
        return reused;
    }

    @WrapMethod(method = "queueParticleRebuild")
    private static void audit$queueParticleRebuild(
            Camera camera, float tickDelta, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.PARTICLES)) {
            if (ParticleSheetProbe.ACTIVE)
                ParticleSheetProbe.render(() -> original.call(camera, 1f));
            else original.call(camera, tickDelta);
        }
    }

    @WrapMethod(method = "queueHandRebuild")
    private static void audit$queueHandRebuild(
            RenderBuffers buffers,
            float tickDelta,
            ItemInHandRenderer firstPersonRenderer,
            float handProjectionScale,
            Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.HAND)) {
            original.call(buffers, tickDelta, firstPersonRenderer, handProjectionScale);
        }
    }

    @WrapMethod(method = "queueBuildInternal")
    private static void audit$queueBuildInternal(
            List<StorageVertexConsumerProvider> storageVertexConsumerProviders,
            EntityRenderDataList entityRenderDataList,
            float lineWidth,
            Constants.Coordinates coordinate,
            boolean normalOffset,
            boolean closeAfterBuild,
            Operation<Void> original) {
        try (var census = com.radiance.audit.ProducerCensus.submit(entityRenderDataList);
                var ignored = FrameProfiler.span(Stage.GEOMETRY_MARSHAL)) {
            com.radiance.audit.InstanceInputCensus.submitted(entityRenderDataList);
            original.call(
                    storageVertexConsumerProviders,
                    entityRenderDataList,
                    lineWidth,
                    coordinate,
                    normalOffset,
                    closeAfterBuild);
        }
    }

    @WrapMethod(method = "queueWeatherBuild")
    private static void audit$queueWeatherBuild(
            ClientLevel world,
            Camera camera,
            int ticks,
            float tickDelta,
            boolean renderVanillaPrecipitation,
            Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.WEATHER)) {
            original.call(world, camera, ticks, tickDelta, renderVanillaPrecipitation);
        }
    }

    @WrapMethod(method = "queueDebugGeometry")
    private static void audit$queueDebugGeometry(
            DebugRenderer debugRenderer, Camera camera, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.DEBUG_GEOMETRY)) {
            original.call(debugRenderer, camera);
        }
    }
}
