package com.radiance.render.contract;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

class TakeoverSubmissionTest {
    @Test
    void sourceLayersKeepOrderAndOwnerCompositionWithoutGameObjects() {
        var input =
                new ArrayList<>(
                        List.of(
                                new TakeoverSubmission.Layer(
                                        0,
                                        TakeoverSubmission.LayerKind.SURFACE_COATING,
                                        TakeoverSubmission.Composition.SURFACE_OWNER),
                                new TakeoverSubmission.Layer(
                                        1,
                                        TakeoverSubmission.LayerKind.EYES,
                                        TakeoverSubmission.Composition.EYE_OWNER),
                                new TakeoverSubmission.Layer(
                                        2,
                                        TakeoverSubmission.LayerKind.DECORATION,
                                        TakeoverSubmission.Composition.SOURCE_ORDER)));
        var plan = new TakeoverSubmission.LayerPlan(input);
        input.clear();
        assertEquals(3, plan.layers().size());
        assertTrue(plan.eyeOwner());
        assertFalse(plan.surfaceOwner());
        assertThrows(
                IllegalArgumentException.class,
                () ->
                        new TakeoverSubmission.LayerPlan(
                                List.of(plan.layers().get(1), plan.layers().get(0))));
    }

    @Test
    void eachProducerIsClassifiedByItsLiveTargetAndRetainsItsScope() {
        for (var kind : DrawTargetContract.ScopeKind.values()) {
            var scope = new DrawTargetContract.Scope(kind, "source");
            for (int target : new int[] {0, 7}) {
                var decision = DrawTargetContract.classify(scope, target);
                assertSame(scope, decision.scope());
                assertFalse(decision.reason().isEmpty());
                assertEquals(
                        switch (kind) {
                            case GUI, CAMERA_OVERLAY ->
                                    DrawTargetContract.BufferDrawRoute.VULKAN_UI;
                            case WORLD_RASTER ->
                                    DrawTargetContract.BufferDrawRoute.VULKAN_WORLD_RASTER;
                            case WORLD_STAGE, DIMENSION_EFFECT ->
                                    target == 0
                                            ? DrawTargetContract.BufferDrawRoute.REJECT_WORLD_MESH
                                            : DrawTargetContract.BufferDrawRoute
                                                    .VULKAN_CUSTOM_TARGET;
                            case OUTSIDE -> DrawTargetContract.BufferDrawRoute.REJECT_UNSCOPED;
                        },
                        decision.route());
            }
        }
    }
}
