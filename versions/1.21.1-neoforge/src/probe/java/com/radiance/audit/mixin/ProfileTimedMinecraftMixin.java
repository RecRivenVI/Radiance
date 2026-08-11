package com.radiance.audit.mixin;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import com.radiance.audit.FrameProfiler;
import com.radiance.audit.FrameTimings.Stage;
import com.radiance.audit.TimedFrameDiagnostics;
import net.minecraft.client.Minecraft;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;

@Mixin(value = Minecraft.class, priority = 2000)
public abstract class ProfileTimedMinecraftMixin {
    @WrapMethod(method = "runTick")
    private void audit$gc(boolean render, Operation<Void> original) {
        if (!FrameProfiler.timed()) {
            original.call(render);
            return;
        }
        long[] before;
        try (var ignored = FrameProfiler.span(Stage.PROBE_POLL)) {
            before = TimedFrameDiagnostics.totals();
        }
        try {
            original.call(render);
        } finally {
            try (var ignored = FrameProfiler.span(Stage.PROBE_RECORD)) {
                TimedFrameDiagnostics.finish(before);
            }
        }
    }

    @WrapOperation(
            method = "runTick",
            at = @At(value = "INVOKE", target = "Lnet/minecraft/client/Minecraft;runAllTasks()V"))
    private void audit$tasks(Minecraft minecraft, Operation<Void> original) {
        if (!FrameProfiler.timed()) {
            original.call(minecraft);
            return;
        }
        try (var ignored = FrameProfiler.span(Stage.RUN_ALL_TASKS)) {
            original.call(minecraft);
        }
    }
}
