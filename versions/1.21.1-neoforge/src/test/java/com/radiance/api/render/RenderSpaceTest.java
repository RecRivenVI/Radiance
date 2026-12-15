package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.*;

import org.joml.*;
import org.junit.jupiter.api.Test;

class RenderSpaceTest {
    @Test
    void parentMotionPreservesLocalMembersAndExactRevisions() {
        var parent = new RenderSpace();
        var child = new RenderSpace(parent);
        var pose = new Matrix4d().translation(30000000.125, 10, -30000000.375);
        parent.pose(pose, new Matrix3f());
        child.pose(new Matrix4d().translation(.0625, 2, .125), new Matrix3f());
        var first = child.transform(new Matrix4d());
        assertEquals(30000000.1875, first.m30());
        long version = child.version();
        parent.pose(pose, new Matrix3f());
        assertEquals(version, child.version());
        parent.pose(pose.rotateY(.6), new Matrix3f().rotationY(.6f));
        assertNotEquals(version, child.version());
        assertNotEquals(first, child.transform(new Matrix4d()));
        assertThrows(IllegalStateException.class, parent::close);
        child.close();
        parent.close();
    }

    @Test
    void worldCloseInvalidatesSpacesWithoutNativeCalls() {
        var parent = new RenderSpace();
        var child = new RenderSpace(parent);
        RenderSpace.worldClosed();
        assertThrows(IllegalStateException.class, () -> child.transform(new Matrix4d()));
        assertThrows(IllegalStateException.class, () -> parent.normal(new Matrix3f()));
    }
}
