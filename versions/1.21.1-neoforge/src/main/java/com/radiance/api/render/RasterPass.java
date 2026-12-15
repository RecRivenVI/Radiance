package com.radiance.api.render;

import com.mojang.blaze3d.shaders.FogShape;
import com.mojang.blaze3d.systems.RenderSystem;
import com.mojang.blaze3d.vertex.VertexSorting;
import com.radiance.client.proxy.vulkan.FramebufferProxy;
import com.radiance.client.render.AfterWorldRender;
import com.radiance.client.render.AttachmentOperations;
import com.radiance.client.render.LifecycleCleanup;
import com.radiance.client.render.RenderCaptureContract;
import com.radiance.client.render.SectionRasterStorage;
import com.radiance.render.contract.DrawTargetContract;
import java.nio.ByteBuffer;
import java.util.Objects;
import net.neoforged.neoforge.client.GlStateBackup;
import org.joml.Matrix4f;
import org.joml.Matrix4fStack;
import org.lwjgl.system.MemoryUtil;

/** Scoped GUI draws, offscreen previews and permissioned effects on the resolved world. */
public final class RasterPass {
    private RasterPass() {}

    public interface Scope extends AutoCloseable {
        @Override
        void close();
    }

    public static Scope gui(String label) {
        return RenderCaptureContract.enter(DrawTargetContract.ScopeKind.GUI, label);
    }

    /** Restore both bindings and the viewport, even if a preview or a restore operation fails. */
    public static Scope preserveTarget() {
        return new TargetScope();
    }

    private static final class TargetScope implements Scope {
        private final Thread owner = Thread.currentThread();
        private final int[] routing = FramebufferProxy.captureMaterialRouting();
        private boolean closed;

        @Override
        public void close() {
            if (closed) return;
            if (Thread.currentThread() != owner)
                throw new IllegalStateException("Target restore on another thread");
            closed = true;
            var cleanup = new LifecycleCleanup();
            cleanup.run(
                    () ->
                            FramebufferProxy.bindFramebuffer(
                                    FramebufferProxy.READ_FRAMEBUFFER, routing[0]));
            cleanup.run(
                    () ->
                            FramebufferProxy.bindFramebuffer(
                                    FramebufferProxy.DRAW_FRAMEBUFFER, routing[1]));
            cleanup.run(
                    () -> RenderSystem.viewport(routing[2], routing[3], routing[4], routing[5]));
            cleanup.rethrow();
        }
    }

    /**
     * Read from (0,0) into a direct buffer starting at its current position, without advancing it.
     */
    public static void readRgba8(int width, int height, ByteBuffer destination) {
        if (width <= 0
                || height <= 0
                || !destination.isDirect()
                || destination.isReadOnly()
                || (long) width * height > destination.remaining() / 4)
            throw new IllegalArgumentException("Expected a writable direct RGBA8 region");
        try {
            AttachmentOperations.readPixels(
                    0, 0, width, height, 0x1908, 0x1401, MemoryUtil.memAddress(destination));
        } finally {
            java.lang.ref.Reference.reachabilityFence(destination);
        }
    }

    /** Never divert an offscreen consumer into the main world or replay it twice. */
    public static boolean deferPost(
            com.radiance.render.contract.StagePermissions.RasterPermit permit,
            int order,
            String label,
            Runnable draw) {
        Objects.requireNonNull(permit, "Explicit WORLD_RASTER permission required");
        Objects.requireNonNull(draw);
        if (!AfterWorldRender.isActive()
                || FramebufferProxy.boundFramebuffer(FramebufferProxy.DRAW_FRAMEBUFFER) != 0)
            return false;
        Matrix4f savedView = new Matrix4f(RenderSystem.getModelViewMatrix());
        Matrix4f savedProjection = new Matrix4f(RenderSystem.getProjectionMatrix());
        float fogStart = RenderSystem.getShaderFogStart();
        float fogEnd = RenderSystem.getShaderFogEnd();
        float[] fogColor = RenderSystem.getShaderFogColor().clone();
        FogShape fogShape = RenderSystem.getShaderFogShape();
        if (!AfterWorldRender.defer(
                order,
                () ->
                        render(
                                label,
                                savedView,
                                savedProjection,
                                fogStart,
                                fogEnd,
                                fogColor,
                                fogShape,
                                draw))) {
            throw new IllegalStateException(
                    "World raster effect requires an active world frame: "
                            + label
                            + " ("
                            + permit.reason()
                            + ")");
        }
        return true;
    }

    private static void render(
            String label,
            Matrix4f view,
            Matrix4f projection,
            float fogStart,
            float fogEnd,
            float[] fogColor,
            FogShape fogShape,
            Runnable draw) {
        GlStateBackup state = new GlStateBackup();
        RenderSystem.backupGlState(state);
        try (var target = preserveTarget()) {
            float previousStart = RenderSystem.getShaderFogStart();
            float previousEnd = RenderSystem.getShaderFogEnd();
            float[] previousColor = RenderSystem.getShaderFogColor().clone();
            FogShape previousShape = RenderSystem.getShaderFogShape();
            float[] previousShaderColor = RenderSystem.getShaderColor().clone();
            RenderSystem.backupProjectionMatrix();
            Matrix4fStack modelView = RenderSystem.getModelViewStack();
            modelView.pushMatrix();
            try (RenderCaptureContract.ScopeToken ignored =
                    RenderCaptureContract.enter(DrawTargetContract.ScopeKind.WORLD_RASTER, label)) {
                SectionRasterStorage.drain();
                FramebufferProxy.bindFramebuffer(FramebufferProxy.FRAMEBUFFER, 0);
                int[] size = FramebufferProxy.dimensions(FramebufferProxy.DRAW_FRAMEBUFFER);
                RenderSystem.viewport(0, 0, size[0], size[1]);
                RenderSystem.setProjectionMatrix(projection, VertexSorting.DISTANCE_TO_ORIGIN);
                modelView.set(view);
                RenderSystem.applyModelViewMatrix();
                RenderSystem.setShaderFogStart(fogStart);
                RenderSystem.setShaderFogEnd(fogEnd);
                RenderSystem.setShaderFogColor(fogColor[0], fogColor[1], fogColor[2], fogColor[3]);
                RenderSystem.setShaderFogShape(fogShape);
                RenderSystem.setShaderColor(1, 1, 1, 1);
                draw.run();
            } finally {
                modelView.popMatrix();
                RenderSystem.applyModelViewMatrix();
                RenderSystem.restoreProjectionMatrix();
                RenderSystem.setShaderFogStart(previousStart);
                RenderSystem.setShaderFogEnd(previousEnd);
                RenderSystem.setShaderFogColor(
                        previousColor[0], previousColor[1], previousColor[2], previousColor[3]);
                RenderSystem.setShaderFogShape(previousShape);
                RenderSystem.setShaderColor(
                        previousShaderColor[0],
                        previousShaderColor[1],
                        previousShaderColor[2],
                        previousShaderColor[3]);
            }
        } finally {
            RenderSystem.restoreGlState(state);
        }
    }
}
