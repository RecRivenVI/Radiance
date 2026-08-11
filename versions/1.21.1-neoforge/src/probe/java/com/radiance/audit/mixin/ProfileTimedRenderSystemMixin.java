package com.radiance.audit.mixin;

import com.llamalad7.mixinextras.injector.wrapmethod.WrapMethod;
import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.mojang.blaze3d.systems.RenderSystem;
import com.radiance.audit.FrameProfiler;
import com.radiance.audit.FrameTimings.Stage;
import org.spongepowered.asm.mixin.Mixin;

@Mixin(RenderSystem.class)
public abstract class ProfileTimedRenderSystemMixin {
    @WrapMethod(method = "pollEvents")
    private static void audit$events(Operation<Void> original) {
        if (!FrameProfiler.timed()) {
            original.call();
            return;
        }
        try (var ignored = FrameProfiler.span(Stage.GLFW_EVENTS)) {
            original.call();
        }
    }
}
