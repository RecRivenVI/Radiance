package com.radiance.audit.mixin;

import com.radiance.audit.LightIndexOracle;
import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import net.minecraft.world.level.chunk.DataLayer;
import net.minecraft.world.level.lighting.DataLayerStorageMap;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.Unique;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

public final class LightIndexOracleMixins {
    private LightIndexOracleMixins() {}

    @Mixin(DataLayerStorageMap.class)
    public abstract static class Index implements LightIndexOracle {
        @Shadow @Final protected Long2ObjectOpenHashMap<DataLayer> map;
        @Unique private Long2ObjectOpenHashMap<DataLayer> audit$reference;

        @Override
        public Long2ObjectOpenHashMap<DataLayer> audit$lightReference() {
            return audit$reference;
        }

        @Override
        public void audit$lightReference(Long2ObjectOpenHashMap<DataLayer> reference) {
            audit$reference = reference;
        }

        @Inject(method = "<init>", at = @At("RETURN"))
        private void audit$initial(CallbackInfo ci) {
            audit$reference = map.clone();
        }

        @Inject(method = "setLayer", at = @At("RETURN"))
        private void audit$set(long key, DataLayer layer, CallbackInfo ci) {
            audit$reference.put(key, layer);
        }

        @Inject(method = "removeLayer", at = @At("RETURN"))
        private void audit$remove(long key, CallbackInfoReturnable<DataLayer> result) {
            if (audit$reference.remove(key) != result.getReturnValue()
                    || ((DataLayerStorageMap<?>) (Object) this).hasLayer(key))
                throw new IllegalStateException("Light removal diverged from the vanilla map");
        }

        @Inject(method = "copyDataLayer", at = @At("RETURN"))
        private void audit$valueCopy(long key, CallbackInfoReturnable<DataLayer> result) {
            DataLayer previous = audit$reference.put(key, result.getReturnValue());
            if (previous == result.getReturnValue())
                throw new IllegalStateException("Light value write reused a published DataLayer");
        }
    }

    @Mixin(
            targets =
                    "net.minecraft.world.level.lighting.BlockLightSectionStorage$BlockDataLayerStorageMap")
    public abstract static class Block {
        @Inject(
                method =
                        "copy()Lnet/minecraft/world/level/lighting/BlockLightSectionStorage$BlockDataLayerStorageMap;",
                at = @At("RETURN"))
        private void audit$copy(CallbackInfoReturnable<DataLayerStorageMap<?>> result) {
            ((LightIndexOracle) result.getReturnValue())
                    .audit$lightReference(((LightIndexOracle) this).audit$lightReference().clone());
        }
    }

    @Mixin(
            targets =
                    "net.minecraft.world.level.lighting.SkyLightSectionStorage$SkyDataLayerStorageMap")
    public abstract static class Sky {
        @Inject(
                method =
                        "copy()Lnet/minecraft/world/level/lighting/SkyLightSectionStorage$SkyDataLayerStorageMap;",
                at = @At("RETURN"))
        private void audit$copy(CallbackInfoReturnable<DataLayerStorageMap<?>> result) {
            ((LightIndexOracle) result.getReturnValue())
                    .audit$lightReference(((LightIndexOracle) this).audit$lightReference().clone());
        }
    }
}
