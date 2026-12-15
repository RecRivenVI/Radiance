package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import org.junit.jupiter.api.Test;

class SourceBindingsTest {
    @Test
    void localModelHistoryPreservesBothHalvesAndSeparatesParts() {
        var bindings = new SourceBindings();
        long first = bindings.localHistory(7, 0);
        long distant = bindings.localHistory(7L + (1L << 32), 0);
        org.junit.jupiter.api.Assertions.assertNotEquals(first, distant);
        org.junit.jupiter.api.Assertions.assertNotEquals(first, bindings.localHistory(7, 1));
        org.junit.jupiter.api.Assertions.assertEquals(first, bindings.localHistory(7, 0));
        org.junit.jupiter.api.Assertions.assertEquals(
                distant, bindings.localHistory(7L + (1L << 32), 0));
        bindings.clear();
        org.junit.jupiter.api.Assertions.assertNotEquals(first, bindings.localHistory(7, 0));
    }

    @Test
    void uniformAppearanceMemoDoesNotRetainStaleLightOverlayColourOrUv() {
        var bindings = new SourceBindings();
        var slot = bindings.slot(7, 1);
        var uv = com.radiance.render.contract.DrawStateSnapshot.UvTransform.IDENTITY;
        var original = slot.uniformSurface(12, 34, 0xffabcdef, uv);
        assertSame(original, slot.uniformSurface(12, 34, 0xffabcdef, uv));
        for (int[] values :
                new int[][] {{56, 34, 0xffabcdef}, {56, 78, 0xffabcdef}, {56, 78, 0x70123456}}) {
            assertEquals(
                    com.radiance.api.render.LocalSurface.uniform(
                            values[0], values[1], values[2], uv),
                    slot.uniformSurface(values[0], values[1], values[2], uv));
        }
        var shifted =
                new com.radiance.render.contract.DrawStateSnapshot.UvTransform(1, 0, .25f, 0, 1, 0);
        assertEquals(
                com.radiance.api.render.LocalSurface.uniform(56, 78, 0x70123456, shifted),
                slot.uniformSurface(56, 78, 0x70123456, shifted));
        assertNotSame(slot, bindings.slot(8, 2));
        SourceBindings.invalidateResources();
        assertNotSame(slot, bindings.slot(7, 3));
    }

    @Test
    void primitiveHistoryKeepsDomainEqualityAndAllSlotBitsAcrossInvalidation() {
        var source = new SourceBindings();
        long low = source.history(new String("world"), 7);
        long high = source.history("world", (1L << 48) | 7);
        long other = source.history("gui", 7);
        assertNotEquals(low, high);
        assertNotEquals(low, other);
        assertEquals(low, source.history(new String("world"), 7));
        long noDomain = source.history(null, Long.MIN_VALUE);
        assertEquals(noDomain, source.history(null, Long.MIN_VALUE));
        source.clear();
        assertNotEquals(low, source.history("world", 7));
        long beforeReload = source.history("world", 7);
        SourceBindings.invalidateResources();
        assertNotEquals(beforeReload, source.history("world", 7));
    }

    @Test
    void definitionsAndDrawIdentityFollowTheirActualOwnerAndDomain() {
        var source = new SourceBindings();
        var first = source.definition("stable", Object::new);
        assertSame(first, source.definition("stable", Object::new));
        long body = source.history("world", 7), hand = source.history("hand", 7);
        assertNotEquals(body, hand);
        assertEquals(body, source.history("world", 7));
        assertNotEquals(body, new SourceBindings().history("world", 7));
        source.retire();
        assertEquals(body, source.history("world", 7));
        source.resume();
        assertNotEquals(body, source.history("world", 7));
        SourceBindings.invalidateResources();
        assertNotSame(first, source.definition("stable", Object::new));
    }
}
