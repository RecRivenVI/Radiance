package com.radiance.client.render;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.api.render.RasterPreviewScope;
import com.radiance.render.contract.DrawTargetContract;
import org.junit.jupiter.api.Test;

class RasterPreviewScopeTest {
    @Test
    void rasterKeepsOriginalAmbientOcclusionChoiceWithoutChangingWorldPolicy() {
        java.util.concurrent.atomic.AtomicInteger calls =
                new java.util.concurrent.atomic.AtomicInteger();
        java.util.function.BooleanSupplier enabled =
                () -> {
                    calls.incrementAndGet();
                    return true;
                };
        assertFalse(RasterPreviewScope.useAmbientOcclusion(enabled));
        assertEquals(0, calls.get());
        try (var gui = RenderCaptureContract.enter(DrawTargetContract.ScopeKind.GUI, "diagram")) {
            assertTrue(RasterPreviewScope.useAmbientOcclusion(enabled));
            assertFalse(RasterPreviewScope.useAmbientOcclusion(() -> false));
            try (var world =
                    RenderCaptureContract.enter(DrawTargetContract.ScopeKind.WORLD_STAGE, "PT")) {
                assertFalse(RasterPreviewScope.useAmbientOcclusion(enabled));
            }
        }
        assertEquals(1, calls.get());
        assertFalse(RasterPreviewScope.useAmbientOcclusion(enabled));
    }

    @Test
    void allExplicitRasterEntrypointsRetainLightingAndShadows() {
        for (var kind :
                new DrawTargetContract.ScopeKind[] {
                    DrawTargetContract.ScopeKind.GUI,
                    DrawTargetContract.ScopeKind.CAMERA_OVERLAY,
                    DrawTargetContract.ScopeKind.WORLD_RASTER
                }) {
            try (var scope = RenderCaptureContract.enter(kind, "preview")) {
                assertTrue(RasterPreviewScope.active(), kind.name());
            }
            assertFalse(RasterPreviewScope.active());
        }
    }

    @Test
    void nestedWorldCaptureDoesNotInheritRasterLighting() {
        try (var preview = RasterPreviewScope.enter();
                var gui = RenderCaptureContract.enter(DrawTargetContract.ScopeKind.GUI, "screen")) {
            assertTrue(RasterPreviewScope.active());
            try (var world =
                    RenderCaptureContract.enter(
                            DrawTargetContract.ScopeKind.WORLD_STAGE, "world producer")) {
                assertFalse(RasterPreviewScope.active());
            }
            assertTrue(RasterPreviewScope.active());
        }
        assertFalse(RasterPreviewScope.active());
    }

    @Test
    void nestedPreviewFailureRestoresWorldLightingPolicy() {
        assertFalse(RasterPreviewScope.active());
        try (var outer = RasterPreviewScope.enter()) {
            assertTrue(RasterPreviewScope.active());
            assertThrows(
                    IllegalStateException.class,
                    () -> {
                        try (var inner = RasterPreviewScope.enter()) {
                            assertTrue(RasterPreviewScope.active());
                            throw new IllegalStateException("renderer failed");
                        }
                    });
            assertTrue(RasterPreviewScope.active());
        }
        assertFalse(RasterPreviewScope.active());
    }

    @Test
    void anOutOfOrderCloseCannotCancelAnInnerPreview() {
        var outer = RasterPreviewScope.enter();
        try {
            try (var inner = RasterPreviewScope.enter()) {
                assertThrows(IllegalStateException.class, outer::close);
                assertTrue(RasterPreviewScope.active());
            }
            assertTrue(RasterPreviewScope.active());
        } finally {
            outer.close();
        }
        assertFalse(RasterPreviewScope.active());
    }
}
