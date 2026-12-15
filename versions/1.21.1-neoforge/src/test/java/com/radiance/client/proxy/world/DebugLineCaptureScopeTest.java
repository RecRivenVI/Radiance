package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.PoseStack;
import com.radiance.client.vertex.StorageVertexConsumerProvider;
import net.minecraft.world.phys.Vec3;
import org.joml.Quaternionf;
import org.joml.Vector3f;
import org.junit.jupiter.api.Test;

class DebugLineCaptureScopeTest {

    @Test
    void debugRendererCanReturnToCameraSpaceWithoutChangingTheRotatedModel() {
        var model = new PoseStack();
        model.mulPose(new Quaternionf().rotateY(0.7f));
        var original = model.last().copy();
        var capture = new EntityProxy.HitboxCapture(0);
        try (var ignored = EntityProxy.beginDebugLineCapture(capture)) {
            Vec3 camera = new Vec3(29_000_000.25, 116.375, -29_000_000.75);
            capture.setOrigin(camera, 29_000_001.125, 112.75, -28_999_997.5);
            PoseStack boxes = EntityProxy.captureHitboxPose(model);
            assertEquals(original.pose(), boxes.last().pose());
            assertEquals(original.normal(), boxes.last().normal());
            boxes.popPose();
            // A box at (1, -2, 3) relative to the camera is captured relative to the entity.
            assertEquals(
                    new Vector3f(0.125f, 1.625f, -0.25f),
                    boxes.last().pose().transformPosition(new Vector3f(1, -2, 3)));
            assertEquals(
                    new Vector3f(0, 0, 1), boxes.last().normal().transform(new Vector3f(0, 0, 1)));
            boxes.pushPose();
            assertTrue(model.clear());
            assertEquals(original.pose(), model.last().pose());
            assertEquals(original.normal(), model.last().normal());

            capture.setOrigin(camera, camera.x, camera.y + 1, camera.z);
            var next = new PoseStack();
            next.pushPose();
            var subsequent = EntityProxy.captureHitboxPose(next);
            assertEquals(next.last().pose(), subsequent.last().pose());
            subsequent.popPose();
            assertEquals(
                    new Vector3f(0, -1, 0),
                    subsequent.last().pose().getTranslation(new Vector3f()));
            subsequent.pushPose();
        } finally {
            capture.close();
        }
        assertSame(model, EntityProxy.captureHitboxPose(model));
    }

    @Test
    void nestedCaptureRestoresThePreviousDebugDestination() {
        StorageVertexConsumerProvider outer = new StorageVertexConsumerProvider(0);
        StorageVertexConsumerProvider inner = new StorageVertexConsumerProvider(0);

        assertNull(EntityProxy.activeDebugLineCapture());

        try (EntityProxy.DebugLineCaptureScope ignored = EntityProxy.beginDebugLineCapture(outer)) {
            assertSame(outer, EntityProxy.activeDebugLineCapture());
            var pose = new PoseStack();
            assertSame(pose, EntityProxy.captureHitboxPose(pose));

            try (EntityProxy.DebugLineCaptureScope nested =
                    EntityProxy.beginDebugLineCapture(inner)) {
                assertSame(inner, EntityProxy.activeDebugLineCapture());
            }

            assertSame(outer, EntityProxy.activeDebugLineCapture());
        }

        assertNull(EntityProxy.activeDebugLineCapture());
        inner.close();
        outer.close();
    }
}
