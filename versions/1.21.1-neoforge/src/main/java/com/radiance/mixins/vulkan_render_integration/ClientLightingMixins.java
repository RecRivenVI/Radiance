package com.radiance.mixins.vulkan_render_integration;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.client.proxy.world.ClientLightUpdates;
import com.radiance.client.proxy.world.SectionBiomes;
import com.radiance.client.render.ClientWorldBoundary;
import java.util.Deque;
import net.minecraft.client.multiplayer.ClientChunkCache;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.multiplayer.ClientPacketListener;
import net.minecraft.client.renderer.LevelRenderer;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Holder;
import net.minecraft.network.protocol.game.ClientboundLevelChunkWithLightPacket;
import net.minecraft.world.level.biome.Biome;
import net.minecraft.world.level.chunk.LevelChunk;
import net.minecraft.world.level.lighting.LevelLightEngine;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.Unique;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

public final class ClientLightingMixins {
    private ClientLightingMixins() {}

    @Mixin(ClientLevel.class)
    public abstract static class Level {
        @Shadow @Final private Deque<Runnable> lightUpdateQueue;

        @Unique private volatile int radiance$biomeRevision;

        @Inject(
                method = {"onChunkLoaded", "unload", "clearTintCaches"},
                at = @At("HEAD"))
        private void radiance$invalidateBiomes(CallbackInfo ci) {
            ++radiance$biomeRevision;
        }

        // Only the radius > 0 loop. Preserve each resolver invocation, coordinate and RGB sum.
        @WrapOperation(
                method = "calculateBlockTint",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lnet/minecraft/client/multiplayer/ClientLevel;getBiome(Lnet/minecraft/core/BlockPos;)Lnet/minecraft/core/Holder;",
                                ordinal = 1))
        private Holder<Biome> radiance$sampleBiome(
                ClientLevel level, BlockPos pos, Operation<Holder<Biome>> original) {
            var samples = SectionBiomes.current(level);
            if (samples == null) return original.call(level, pos);
            var cached = samples.find(pos, radiance$biomeRevision);
            return cached != null ? cached : samples.remember(pos, original.call(level, pos));
        }

        @WrapMethod(method = "pollLightUpdates")
        private void radiance$limitBulkLightPublication(Operation<Void> original) {
            if (ClientWorldBoundary.isActiveClientLevel((ClientLevel) (Object) this))
                ClientLightUpdates.drain(lightUpdateQueue);
            else original.call();
        }
    }

    @Mixin(ClientPacketListener.class)
    public abstract static class Packets {
        @Shadow private ClientLevel level;

        @WrapMethod(method = "enableChunkLight")
        private void radiance$coalesceDirtySections(
                LevelChunk chunk, int x, int z, Operation<Void> original) {
            if (ClientWorldBoundary.isActiveClientLevel(level))
                ClientLightUpdates.enableChunk(() -> original.call(chunk, x, z));
            else original.call(chunk, x, z);
        }

        @WrapMethod(method = "handleLevelChunkWithLight")
        private void radiance$batchLightPasses(
                ClientboundLevelChunkWithLightPacket packet, Operation<Void> original) {
            if (ClientWorldBoundary.isActiveClientLevel(level))
                ClientLightUpdates.receive(() -> original.call(packet));
            else original.call(packet);
        }
    }

    @Mixin(LevelRenderer.class)
    public abstract static class ChunkLightNotifications {
        @WrapOperation(
                method = "setSectionDirtyWithNeighbors",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lnet/minecraft/client/renderer/LevelRenderer;setSectionDirty(III)V"))
        private void radiance$notifySectionOnce(
                LevelRenderer renderer, int x, int y, int z, Operation<Void> original) {
            if (!ClientWorldBoundary.isActiveClientRenderer(renderer)
                    || ClientLightUpdates.firstNotification(x, y, z))
                original.call(renderer, x, y, z);
        }
    }

    @Mixin(LevelLightEngine.class)
    public abstract static class Engine {
        @WrapMethod(method = "runLightUpdates")
        private int radiance$publishBeforeRendering(Operation<Integer> original) {
            // Packet data and section enabling still happen immediately. Only repeated storage
            // publication is deferred to WorldRenderer's existing light pass in this frame.
            return ClientLightUpdates.defer((LevelLightEngine) (Object) this) ? 0 : original.call();
        }
    }

    @Mixin(ClientChunkCache.class)
    public abstract static class Notifications {
        @WrapOperation(
                method = "onLightUpdate",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lnet/minecraft/client/renderer/LevelRenderer;setSectionDirty(III)V"))
        private void radiance$keepLightSeparateFromGeometry(
                LevelRenderer renderer, int x, int y, int z, Operation<Void> original) {
            if (!ClientWorldBoundary.isActiveClientChunkSource(this))
                original.call(renderer, x, y, z);
            // Keep other light listeners and the published data. Only this raster-light-only
            // geometry invalidation is absent; enableChunkLight's content notifications remain.
        }
    }
}
