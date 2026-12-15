package com.radiance.client.render;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertSame;
import static org.junit.jupiter.api.Assertions.assertThrows;

import com.radiance.api.render.RasterPass;
import com.radiance.render.contract.DrawTargetContract;
import com.radiance.render.contract.StagePermissions;
import java.nio.ByteBuffer;
import org.junit.jupiter.api.Test;

class RenderCaptureContractTest {

    @Test
    void guiPreviewRestoresStageAndCannotAuthorizeWorldWorkAfterFailure() {
        try (var world =
                RenderCaptureContract.enter(DrawTargetContract.ScopeKind.WORLD_STAGE, "outer")) {
            var expected = RenderCaptureContract.currentScope();
            assertThrows(
                    IllegalStateException.class,
                    () -> {
                        try (var gui = RasterPass.gui("diagram")) {
                            assertEquals(
                                    DrawTargetContract.ScopeKind.GUI,
                                    RenderCaptureContract.currentScope().kind());
                            throw new IllegalStateException("preview draw");
                        }
                    });
            assertSame(expected, RenderCaptureContract.currentScope());
        }
        var permit =
                StagePermissions.resolve(
                        StagePermissions.Producer.RESOLVED_WORLD_POST_PROCESS,
                        StagePermissions.Target.DEFAULT_WORLD);
        Runnable forbidden =
                () -> {
                    throw new AssertionError("Post ran without an active frame");
                };
        assertThrows(
                NullPointerException.class, () -> RasterPass.deferPost(null, 0, "pass", forbidden));
        org.junit.jupiter.api.Assertions.assertFalse(
                RasterPass.deferPost(permit, 0, "pass", forbidden));
    }

    @Test
    void rgbaReadRequiresAnAddressableWritableRegionBeforeNativeDispatch() {
        var direct = ByteBuffer.allocateDirect(64);
        for (var buffer :
                new ByteBuffer[] {
                    ByteBuffer.allocate(64),
                    direct.asReadOnlyBuffer(),
                    direct.duplicate().position(1),
                    direct.duplicate().limit(63)
                })
            assertThrows(IllegalArgumentException.class, () -> RasterPass.readRgba8(4, 4, buffer));
        for (int side : new int[] {-1, 0, Integer.MAX_VALUE})
            assertThrows(
                    IllegalArgumentException.class, () -> RasterPass.readRgba8(side, side, direct));
    }

    @Test
    void worldRasterEffectDoesNotAuthorizeSurroundingWorldDraws() {
        try (var world =
                RenderCaptureContract.enter(
                        DrawTargetContract.ScopeKind.WORLD_STAGE, "after_particles")) {
            assertThrows(
                    IllegalStateException.class,
                    () -> {
                        try (var effect =
                                RenderCaptureContract.enter(
                                        DrawTargetContract.ScopeKind.WORLD_RASTER,
                                        "simulated:end_sea")) {
                            assertEquals(
                                    DrawTargetContract.BufferDrawRoute.VULKAN_WORLD_RASTER,
                                    RenderCaptureContract.classifyBufferDraw().route());
                            throw new IllegalStateException("effect failed");
                        }
                    });
            assertEquals(
                    DrawTargetContract.BufferDrawRoute.REJECT_WORLD_MESH,
                    RenderCaptureContract.classifyBufferDraw().route());
        }
        assertEquals(
                DrawTargetContract.BufferDrawRoute.REJECT_UNSCOPED,
                RenderCaptureContract.classifyBufferDraw().route());
    }

    @Test
    void onlyExplicitUiScopesAcceptBufferUploaderDraws() {
        assertEquals(
                DrawTargetContract.BufferDrawRoute.REJECT_UNSCOPED,
                RenderCaptureContract.classifyBufferDraw().route());

        try (RenderCaptureContract.ScopeToken ignored =
                RenderCaptureContract.enter(
                        DrawTargetContract.ScopeKind.WORLD_STAGE, "after_entities")) {
            DrawTargetContract.BufferDrawDecision decision =
                    RenderCaptureContract.classifyBufferDraw();
            assertEquals(DrawTargetContract.BufferDrawRoute.REJECT_WORLD_MESH, decision.route());
        }

        try (RenderCaptureContract.ScopeToken ignored =
                RenderCaptureContract.enter(DrawTargetContract.ScopeKind.GUI, "gui")) {
            assertEquals(
                    DrawTargetContract.BufferDrawRoute.VULKAN_UI,
                    RenderCaptureContract.classifyBufferDraw().route());
        }

        try (RenderCaptureContract.ScopeToken ignored =
                RenderCaptureContract.enter(
                        DrawTargetContract.ScopeKind.CAMERA_OVERLAY, "camera_overlay")) {
            assertEquals(
                    DrawTargetContract.BufferDrawRoute.VULKAN_UI,
                    RenderCaptureContract.classifyBufferDraw().route());
        }
    }

    @Test
    void scopesAreNestedAndMustCloseInOrder() {
        var outside = RenderCaptureContract.currentScope();
        RenderCaptureContract.ScopeToken outer =
                RenderCaptureContract.enter(DrawTargetContract.ScopeKind.GUI, "outer");
        RenderCaptureContract.ScopeToken inner =
                RenderCaptureContract.enter(DrawTargetContract.ScopeKind.CAMERA_OVERLAY, "inner");

        assertEquals(
                DrawTargetContract.ScopeKind.CAMERA_OVERLAY,
                RenderCaptureContract.currentScope().kind());
        assertThrows(IllegalStateException.class, outer::close);
        inner.close();
        outer.close();
        assertEquals(
                DrawTargetContract.ScopeKind.OUTSIDE, RenderCaptureContract.currentScope().kind());
        assertSame(outside, RenderCaptureContract.currentScope());
    }

    @Test
    void directOpenGlRejectionIsExplicit() {
        UnsupportedOperationException error =
                assertThrows(
                        UnsupportedOperationException.class,
                        () -> {
                            throw RenderCaptureContract.rejectOpenGl("_glBindFramebuffer");
                        });
        assertEquals(true, error.getMessage().contains("GLFW_NO_API"));
    }

    @Test
    void tryWithResourcesClosesScopeAfterRendererException() {
        assertThrows(
                IllegalArgumentException.class,
                () -> {
                    try (RenderCaptureContract.ScopeToken ignored =
                            RenderCaptureContract.enter(
                                    DrawTargetContract.ScopeKind.WORLD_STAGE,
                                    "exceptional_stage")) {
                        throw new IllegalArgumentException("renderer failed");
                    }
                });
        assertEquals(
                DrawTargetContract.ScopeKind.OUTSIDE, RenderCaptureContract.currentScope().kind());
    }
}
