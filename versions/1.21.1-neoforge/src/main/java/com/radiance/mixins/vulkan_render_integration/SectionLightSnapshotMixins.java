package com.radiance.mixins.vulkan_render_integration;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.client.proxy.world.SectionLightPages;
import com.radiance.client.proxy.world.SectionLightSnapshot;
import it.unimi.dsi.fastutil.longs.Long2ObjectOpenHashMap;
import net.minecraft.client.multiplayer.ClientChunkCache;
import net.minecraft.world.level.chunk.DataLayer;
import net.minecraft.world.level.chunk.LightChunkGetter;
import net.minecraft.world.level.lighting.DataLayerStorageMap;
import net.minecraft.world.level.lighting.LayerLightSectionStorage;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.Unique;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.Redirect;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

public final class SectionLightSnapshotMixins {
    private SectionLightSnapshotMixins() {}

    @Mixin(LayerLightSectionStorage.class)
    public abstract static class Publication {
        @Shadow @Final protected LightChunkGetter chunkSource;

        @WrapOperation(
                method = "<init>",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lnet/minecraft/world/level/lighting/DataLayerStorageMap;copy()Lnet/minecraft/world/level/lighting/DataLayerStorageMap;"))
        private DataLayerStorageMap<?> radiance$ownClientIndex(
                DataLayerStorageMap<?> source, Operation<DataLayerStorageMap<?>> original) {
            if (chunkSource instanceof ClientChunkCache)
                ((SectionLightSnapshot) source).radiance$enableLightPages();
            return original.call(source);
        }
    }

    @Mixin(DataLayerStorageMap.class)
    public abstract static class Sections implements SectionLightSnapshot {
        @Shadow @Final protected Long2ObjectOpenHashMap<DataLayer> map;
        @Unique private SectionLightPages<DataLayer> radiance$pages;

        @Override
        public SectionLightPages<DataLayer> radiance$lightPages() {
            return radiance$pages;
        }

        @Override
        public void radiance$lightPages(SectionLightPages<DataLayer> pages) {
            radiance$pages = pages;
        }

        @Override
        public void radiance$enableLightPages() {
            radiance$pages = new SectionLightPages<>(map);
        }

        // Retain vanilla's writer-local two-entry cache and copyDataLayer's value COW.
        @Redirect(
                method = {"getLayer", "copyDataLayer"},
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;get(J)Ljava/lang/Object;"))
        private Object radiance$get(Long2ObjectOpenHashMap<DataLayer> original, long key) {
            return radiance$pages == null ? original.get(key) : radiance$pages.get(key);
        }

        @Redirect(
                method = {"setLayer", "copyDataLayer"},
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;put(JLjava/lang/Object;)Ljava/lang/Object;"))
        private Object radiance$put(
                Long2ObjectOpenHashMap<DataLayer> original, long key, Object value) {
            return radiance$pages == null
                    ? original.put(key, (DataLayer) value)
                    : radiance$pages.put(key, (DataLayer) value);
        }

        @Redirect(
                method = "hasLayer",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;containsKey(J)Z"))
        private boolean radiance$contains(Long2ObjectOpenHashMap<DataLayer> original, long key) {
            return radiance$pages == null
                    ? original.containsKey(key)
                    : radiance$pages.containsKey(key);
        }

        @Redirect(
                method = "removeLayer",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;remove(J)Ljava/lang/Object;"))
        private Object radiance$remove(Long2ObjectOpenHashMap<DataLayer> original, long key) {
            return radiance$pages == null ? original.remove(key) : radiance$pages.remove(key);
        }
    }

    @Mixin(
            targets =
                    "net.minecraft.world.level.lighting.BlockLightSectionStorage$BlockDataLayerStorageMap")
    public abstract static class Block {
        @WrapOperation(
                method =
                        "copy()Lnet/minecraft/world/level/lighting/BlockLightSectionStorage$BlockDataLayerStorageMap;",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;clone()Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;"))
        private Long2ObjectOpenHashMap<DataLayer> radiance$copyIndex(
                Long2ObjectOpenHashMap<DataLayer> source,
                Operation<Long2ObjectOpenHashMap<DataLayer>> original) {
            return ((SectionLightSnapshot) this).radiance$lightPages() == null
                    ? original.call(source)
                    : new Long2ObjectOpenHashMap<>(0);
        }

        @Inject(
                method =
                        "copy()Lnet/minecraft/world/level/lighting/BlockLightSectionStorage$BlockDataLayerStorageMap;",
                at = @At("RETURN"))
        private void radiance$publishPages(CallbackInfoReturnable<DataLayerStorageMap<?>> result) {
            var pages = ((SectionLightSnapshot) this).radiance$lightPages();
            if (pages == null) return;
            ((SectionLightSnapshot) result.getReturnValue()).radiance$lightPages(pages.fork());
        }
    }

    @Mixin(
            targets =
                    "net.minecraft.world.level.lighting.SkyLightSectionStorage$SkyDataLayerStorageMap")
    public abstract static class Sky {
        @WrapOperation(
                method =
                        "copy()Lnet/minecraft/world/level/lighting/SkyLightSectionStorage$SkyDataLayerStorageMap;",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;clone()Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;"))
        private Long2ObjectOpenHashMap<DataLayer> radiance$copyIndex(
                Long2ObjectOpenHashMap<DataLayer> source,
                Operation<Long2ObjectOpenHashMap<DataLayer>> original) {
            return ((SectionLightSnapshot) this).radiance$lightPages() == null
                    ? original.call(source)
                    : new Long2ObjectOpenHashMap<>(0);
        }

        @Inject(
                method =
                        "copy()Lnet/minecraft/world/level/lighting/SkyLightSectionStorage$SkyDataLayerStorageMap;",
                at = @At("RETURN"))
        private void radiance$publishPages(CallbackInfoReturnable<DataLayerStorageMap<?>> result) {
            var pages = ((SectionLightSnapshot) this).radiance$lightPages();
            if (pages == null) return;
            // Column heights remain value-copied; only the much larger section index is shared.
            ((SectionLightSnapshot) result.getReturnValue()).radiance$lightPages(pages.fork());
        }
    }
}
