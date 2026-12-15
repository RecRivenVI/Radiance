package com.radiance.mixins.vulkan_render_integration;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.llamalad7.mixinextras.sugar.Local;
import com.radiance.client.proxy.world.SectionPaletteSnapshot;
import com.radiance.client.render.ClientWorldBoundary;
import java.util.function.Supplier;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.chunk.LevelChunk;
import net.minecraft.world.level.chunk.PalettedContainer;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.Unique;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

public final class SectionPaletteMixins {
    private SectionPaletteMixins() {}

    @Mixin(PalettedContainer.class)
    public abstract static class Palette<T>
            implements SectionPaletteSnapshot.Source<PalettedContainer<T>> {
        @Unique private volatile SectionPaletteSnapshot<PalettedContainer<T>> radiance$snapshot;
        @Shadow private volatile PalettedContainer.Data<T> data;
        @Unique private volatile PalettedContainer.Data<T> radiance$sharedData;
        @Unique private static final ThreadLocal<Object> radiance$sharing = new ThreadLocal<>();

        @Override
        public PalettedContainer<T> radiance$renderCopy(Supplier<PalettedContainer<T>> capture) {
            var snapshot = radiance$snapshot;
            if (snapshot == null) radiance$snapshot = snapshot = new SectionPaletteSnapshot<>();
            return snapshot.copy(
                    () -> {
                        Object previous = radiance$sharing.get();
                        radiance$sharing.set(this);
                        try {
                            return capture.get();
                        } finally {
                            if (previous == null) radiance$sharing.remove();
                            else radiance$sharing.set(previous);
                        }
                    });
        }

        @Override
        public void radiance$shareCurrentPaletteData() {
            radiance$sharedData = data;
        }

        @WrapOperation(
                method = "copy",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lnet/minecraft/world/level/chunk/PalettedContainer$Data;copy()Lnet/minecraft/world/level/chunk/PalettedContainer$Data;"))
        private PalettedContainer.Data<T> radiance$shareRenderData(
                PalettedContainer.Data<T> source, Operation<PalettedContainer.Data<T>> original) {
            if (radiance$sharing.get() != this) return original.call(source);
            radiance$sharedData = source;
            return source;
        }

        @Inject(method = "copy", at = @At("RETURN"))
        private void radiance$markPublishedCopy(
                CallbackInfoReturnable<PalettedContainer<T>> result) {
            if (radiance$sharing.get() == this)
                ((SectionPaletteSnapshot.Source<?>) result.getReturnValue())
                        .radiance$shareCurrentPaletteData();
        }

        @Unique
        private void radiance$detachSharedData() {
            PalettedContainer.Data<T> current = data;
            if (current == radiance$sharedData) {
                // Only the first subsequent mutation clones storage and palette. Published
                // readers keep the original Data; ordinary non-render copies remain deep.
                data = current.copy();
                radiance$sharedData = null;
            }
        }

        @Inject(
                method = {"set(ILjava/lang/Object;)V", "read"},
                at = @At("HEAD"))
        private void radiance$detachVoidWrite(CallbackInfo ci) {
            radiance$detachSharedData();
        }

        @Inject(
                method = {"getAndSet(ILjava/lang/Object;)Ljava/lang/Object;", "onResize"},
                at = @At("HEAD"))
        private void radiance$detachValueWrite(CallbackInfoReturnable<?> result) {
            radiance$detachSharedData();
        }

        @Inject(
                method = {"set(ILjava/lang/Object;)V", "read"},
                at = @At("RETURN"))
        private void radiance$invalidateVoidWrite(CallbackInfo ci) {
            radiance$invalidate();
        }

        @Inject(
                method = {"getAndSet(ILjava/lang/Object;)Ljava/lang/Object;", "onResize"},
                at = @At("RETURN"))
        private void radiance$invalidateValueWrite(CallbackInfoReturnable<?> cir) {
            radiance$invalidate();
        }

        @Unique
        private void radiance$invalidate() {
            var snapshot = radiance$snapshot;
            if (snapshot != null) snapshot.changed();
        }
    }

    @Mixin(targets = "net.minecraft.client.renderer.chunk.RenderChunk")
    public abstract static class Capture {
        @SuppressWarnings("unchecked")
        @WrapOperation(
                method = "<init>",
                at =
                        @At(
                                value = "INVOKE",
                                target =
                                        "Lnet/minecraft/world/level/chunk/PalettedContainer;copy()Lnet/minecraft/world/level/chunk/PalettedContainer;"))
        private PalettedContainer<BlockState> radiance$reuseBlockStateSnapshot(
                PalettedContainer<BlockState> states,
                Operation<PalettedContainer<BlockState>> original,
                @Local(argsOnly = true) LevelChunk chunk) {
            if (!ClientWorldBoundary.isActiveClientLevel(chunk.getLevel())
                    || states.getClass() != PalettedContainer.class
                    || !SectionPaletteSnapshot.supported()) return original.call(states);
            return ((SectionPaletteSnapshot.Source<PalettedContainer<BlockState>>) states)
                    .radiance$renderCopy(() -> original.call(states));
        }
    }
}
