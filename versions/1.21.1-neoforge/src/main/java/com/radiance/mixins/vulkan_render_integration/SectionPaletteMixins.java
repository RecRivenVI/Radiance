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

        @Override
        public PalettedContainer<T> radiance$renderCopy(Supplier<PalettedContainer<T>> capture) {
            var snapshot = radiance$snapshot;
            if (snapshot == null) radiance$snapshot = snapshot = new SectionPaletteSnapshot<>();
            return snapshot.copy(capture);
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
