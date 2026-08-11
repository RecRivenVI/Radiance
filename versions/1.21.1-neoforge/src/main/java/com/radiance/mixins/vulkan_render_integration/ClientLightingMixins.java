package com.radiance.mixins.vulkan_render_integration;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.client.proxy.world.ClientLightUpdates;
import com.radiance.client.render.ClientWorldBoundary;
import java.util.Deque;
import net.minecraft.client.multiplayer.ClientChunkCache;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.multiplayer.ClientPacketListener;
import net.minecraft.client.renderer.LevelRenderer;
import net.minecraft.network.protocol.game.ClientboundLevelChunkWithLightPacket;
import net.minecraft.world.level.chunk.LevelChunk;
import net.minecraft.world.level.lighting.LevelLightEngine;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;

public final class ClientLightingMixins {
    private ClientLightingMixins() {}

    @Mixin(ClientLevel.class)
    public abstract static class Level {
        @Shadow @Final private Deque<Runnable> lightUpdateQueue;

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
