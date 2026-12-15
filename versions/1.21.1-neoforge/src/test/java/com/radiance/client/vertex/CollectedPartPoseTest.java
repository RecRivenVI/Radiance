package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.PoseStack;
import java.util.List;
import java.util.Map;
import net.minecraft.client.model.geom.ModelPart;
import org.junit.jupiter.api.Test;

class CollectedPartPoseTest {
    @Test
    void sharedModelsKeepTheActualParentTransformNormalAndTintFromEachInvocation() {
        var child = new ModelPart(List.of(), Map.of());
        var parent = new ModelPart(List.of(), Map.of("child", child));
        var stack = new PoseStack();
        stack.translate(.125, .5, -2);
        stack.scale(-.5F, .75F, 1.25F);
        parent.yRot = .3F;
        child.x = 4;
        parent.translateAndRotate(stack);
        var scratch = BoundPartCapture.Scratch.borrow();
        var first = scratch.snapshot(parent, stack.last(), -1);
        var expected = stack.last().copy();
        stack.pushPose();
        child.translateAndRotate(stack);
        var attachment = scratch.snapshot(child, stack.last(), 0xff002244);
        stack.popPose();

        parent.zRot = -.4F;
        child.xRot = .7F;
        parent.translateAndRotate(stack);
        child.translateAndRotate(stack);
        var changed = scratch.snapshot(child, stack.last(), 0xffa04020);
        assertEquals(expected.pose(), first.pose().pose());
        assertEquals(expected.normal(), first.pose().normal());
        assertNotEquals(attachment.pose().pose(), changed.pose().pose());
        assertNotEquals(attachment.pose().normal(), changed.pose().normal());
        assertEquals(0xff002244, attachment.color());
        assertEquals(0xffa04020, changed.color());
        assertSame(attachment.part(), changed.part());
        assertFalse(BoundPartCapture.PART_POSES.equals(attachment, changed));
        scratch.release();
    }

    @Test
    void nestedPassDoesNotBorrowTheOuterStorageAndOversizedBurstsAreNotPinned() {
        var outer = BoundPartCapture.Scratch.borrow();
        var inner = BoundPartCapture.Scratch.borrow();
        assertNotSame(outer, inner);
        inner.release();
        assertSame(inner, BoundPartCapture.Scratch.borrow());
        outer.release();
        var next = BoundPartCapture.Scratch.borrow();
        assertSame(outer, next);
        var pose = new PoseStack();
        var part = new ModelPart(List.of(), Map.of());
        for (int i = 0; i < 500; i++) next.snapshot(part, pose.last(), i);
        next.release();
        assertNotSame(next, BoundPartCapture.Scratch.borrow());
    }
}
