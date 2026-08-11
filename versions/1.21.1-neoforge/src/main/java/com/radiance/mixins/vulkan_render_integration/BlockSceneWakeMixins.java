package com.radiance.mixins.vulkan_render_integration;

import com.radiance.api.render.BlockEntityPublications;
import com.radiance.client.render.ClientWorldBoundary;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.multiplayer.ClientPacketListener;
import net.minecraft.core.BlockPos;
import net.minecraft.network.protocol.game.ClientboundBlockEntityDataPacket;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.entity.CampfireBlockEntity;
import net.minecraft.world.level.block.state.BlockState;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/** Block events and data packets address a position; the receiving source may be a pair. */
public final class BlockSceneWakeMixins {
    private BlockSceneWakeMixins() {}

    @Mixin(ClientLevel.class)
    public abstract static class Neighbors {
        @Inject(method = "sendBlockUpdated", at = @At("HEAD"))
        private void radiance$neighborChanged(
                BlockPos pos, BlockState previous, BlockState current, int flags, CallbackInfo ci) {
            if (previous != current
                    && ClientWorldBoundary.isParticipatingClientLevel(
                            (ClientLevel) (Object) this)) {
                BlockEntityPublications.wake(pos);
            }
        }
    }

    @Mixin(Level.class)
    public abstract static class Events {
        @Inject(method = "blockEvent", at = @At("HEAD"))
        private void radiance$blockEvent(
                BlockPos pos, Block block, int type, int data, CallbackInfo ci) {
            if (ClientWorldBoundary.isParticipatingClientLevel((Level) (Object) this))
                BlockEntityPublications.wake(pos);
        }
    }

    @Mixin(ClientPacketListener.class)
    public abstract static class Packets {
        @Shadow private ClientLevel level;

        @Inject(method = "handleBlockEntityData", at = @At("RETURN"))
        private void radiance$blockEntityData(
                ClientboundBlockEntityDataPacket packet, CallbackInfo ci) {
            if (ClientWorldBoundary.isActiveClientLevel(level))
                BlockEntityPublications.wake(packet.getPos());
        }
    }

    @Mixin(CampfireBlockEntity.class)
    public abstract static class CampfireItems {
        @Inject(method = "clearContent", at = @At("RETURN"))
        private void radiance$clearCampfireContents(CallbackInfo ci) {
            var campfire = (CampfireBlockEntity) (Object) this;
            if (ClientWorldBoundary.isParticipatingClientLevel(campfire.getLevel()))
                BlockEntityPublications.wake(campfire.getBlockPos());
        }
    }
}
