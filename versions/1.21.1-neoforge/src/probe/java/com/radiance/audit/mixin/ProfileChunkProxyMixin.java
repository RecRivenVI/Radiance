package com.radiance.audit.mixin;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.audit.FlowProfileCounters;
import com.radiance.audit.FrameProfiler;
import com.radiance.audit.FrameTimings.Stage;
import com.radiance.client.proxy.world.ChunkProxy;
import java.util.Map;
import net.minecraft.client.Camera;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.chunk.SectionRenderDispatcher;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;

@Mixin(value = ChunkProxy.class, remap = false)
public abstract class ProfileChunkProxyMixin {
    @WrapMethod(method = "onChunkLoaded")
    private static void audit$received(
            net.minecraft.world.level.ChunkPos pos, Operation<Void> original) {
        boolean flow = FrameProfiler.flowAuditEnabled();
        if (flow) {
            FlowProfileCounters.event("LOADED_COLUMN", 1);
            FlowProfileCounters.neighbor(true);
        }
        try {
            original.call(pos);
        } finally {
            if (flow) FlowProfileCounters.neighbor(false);
        }
        com.radiance.audit.LoadingChainProbe.received();
    }

    @WrapMethod(method = "rebuild")
    private static void audit$rebuild(Camera camera, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.CHUNK_SCHEDULE)) {
            original.call(camera);
        }
    }

    @WrapMethod(method = "scanColumn")
    private static void audit$scanColumn(int x, int z, Operation<Void> original) {
        try (var ignored = FrameProfiler.span(Stage.CHUNK_COLUMN_SCAN)) {
            original.call(x, z);
        }
    }

    @WrapMethod(method = "snapshotChunkFaces")
    private static Map<RenderType, Integer> audit$faces(
            Operation<Map<RenderType, Integer>> original) {
        try (var ignored = FrameProfiler.span(Stage.CHUNK_FACE_SNAPSHOT)) {
            return original.call();
        }
    }

    @WrapOperation(
            method = "rebuild",
            at =
                    @At(
                            value = "INVOKE",
                            target =
                                    "Lcom/radiance/client/proxy/world/ChunkProxy;advanceBuildsNative()J"))
    private static long audit$nativeAdmission(Operation<Long> original) {
        try (var ignored = FrameProfiler.span(Stage.CHUNK_NATIVE_ADMISSION)) {
            return original.call();
        }
    }

    @WrapMethod(
            method =
                    "enqueueRebuild(Lnet/minecraft/client/renderer/chunk/SectionRenderDispatcher$RenderSection;ZZ)V")
    private static void audit$dirty(
            SectionRenderDispatcher.RenderSection section,
            boolean interactive,
            boolean direct,
            Operation<Void> original) {
        if (FrameProfiler.flowAuditEnabled()) FlowProfileCounters.dirty(interactive);
        original.call(section, interactive, direct);
    }
}
