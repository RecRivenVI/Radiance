package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

class LocalGeometryCacheTest {
    @Test
    void pressureIsSharedAndNeverRetiresThisFramesDraws() {
        var cache = new LocalGeometryCache(100, 4);
        var freed = new ArrayList<String>();
        LocalGeometryCache.Index<Integer, String> parts = cache.index(freed::add);
        LocalGeometryCache.Index<String, String> blocks = cache.index(freed::add);
        cache.beginFrame();
        parts.admit(1, "part", 40);
        blocks.admit("shape", "block", 55);
        assertNull(parts.admit(2, "overflow", 6));
        assertEquals(List.of("overflow"), freed);
        cache.beginFrame();
        assertEquals("part", parts.get(1));
        assertEquals("block", blocks.peek("shape"));
        assertEquals("second", parts.admit(2, "second", 60));
        assertEquals(List.of("overflow", "block"), freed);
        assertEquals(100, parts.bytes());
        assertEquals(0, blocks.bytes());
        assertNull(blocks.get("shape"));
        assertEquals(2, parts.size());
        // A single too-large mesh must not flush a previously working scene.
        cache.beginFrame();
        assertNull(blocks.admit("bad", "oversize", Long.MAX_VALUE));
        assertEquals("second", parts.get(2));
        assertEquals(100, parts.bytes());
        assertEquals(3, freed.size());
    }

    @Test
    void emptyDefinitionsExpireAndAnUnsuccessfulMatchDoesNotPin() {
        var cache = new LocalGeometryCache(1, 2);
        var freed = new ArrayList<Integer>();
        LocalGeometryCache.Index<Integer, Integer> index = cache.index(freed::add);
        index.admit(1, 1, 0);
        index.admit(2, 2, 0);
        assertNull(index.admit(3, 3, 0));
        for (int i = 0; i < 120; ++i) cache.beginFrame();
        assertEquals(2, index.size());
        assertEquals(1, index.get(1));
        assertEquals(2, index.peek(2));
        cache.beginFrame();
        assertEquals(List.of(3, 2), freed);
        assertEquals(1, index.get(1));
        index.clear();
        assertEquals(0, index.size());
        assertTrue(cache.fits(1));
        assertEquals(List.of(3, 2, 1), freed);
    }

    @Test
    void explicitReleaseAndResourceReloadCannotCloseTheSameOwnerTwice() {
        var cache = new LocalGeometryCache(10, 2);
        var retired = new ArrayList<String>();
        var closed = new ArrayList<String>();
        LocalGeometryCache.Index<String, String> recipes = cache.index(closed::add);
        var nested = recipes.admit("x", "nested", 10);
        assertSame(nested, recipes.admit("x", "outer", 10));
        assertEquals(List.of("outer"), closed);
        recipes.removeIf("x"::equals, retired::add);
        assertEquals(List.of("nested"), retired);
        assertNull(recipes.peek("x"));
        assertTrue(cache.fits(10));
        assertEquals("fresh", recipes.admit("x", "fresh", 10));
        recipes.clear();
        recipes.clear();
        assertEquals(List.of("outer", "fresh"), closed);
        assertTrue(cache.fits(10));
    }
}
