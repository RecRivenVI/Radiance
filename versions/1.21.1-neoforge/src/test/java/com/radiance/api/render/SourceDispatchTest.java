package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertSame;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

import it.unimi.dsi.fastutil.longs.Long2ObjectMap;
import java.util.ArrayList;
import java.util.List;
import java.util.SortedSet;
import net.minecraft.client.Camera;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderDispatcher;
import net.minecraft.server.level.BlockDestructionProgress;
import org.junit.jupiter.api.Test;

class SourceDispatchTest {
    @Test
    void overlappingCapabilitiesKeepRegistrationOrderAndConsumeBreakingOnce() throws Exception {
        var seen = new ArrayList<String>();
        record Both(String id, List<String> seen)
                implements SourceIntegration.World, SourceIntegration.Spatial {
            public void blockEntities(
                    ClientLevel l, Camera c, BlockEntityRenderDispatcher d, float t) {
                throw new AssertionError("Duplicate four-argument callback");
            }

            public void blockEntities(
                    ClientLevel l,
                    Camera c,
                    BlockEntityRenderDispatcher d,
                    Long2ObjectMap<SortedSet<BlockDestructionProgress>> b,
                    float t) {
                seen.add(id + "+breaking");
            }
        }
        record Plain(String id, List<String> seen) implements SourceIntegration.World {
            public void blockEntities(
                    ClientLevel l, Camera c, BlockEntityRenderDispatcher d, float t) {
                seen.add(id);
            }
        }
        try (var group =
                new RegisteredSources(
                        new Plain("one", seen), new Both("two", seen), new Plain("three", seen))) {
            var frozen = RenderPlatform.sources();
            SourceHooks.blockEntitiesWithCrumbling(null, null, null, null, 0);
            assertEquals(List.of("one", "two+breaking", "three"), seen);
            assertThrows(
                    IllegalArgumentException.class,
                    () ->
                            RenderPlatform.register(
                                    RenderPlatform.API_VERSION, new Plain("two", seen)));
            assertSame(frozen, RenderPlatform.sources());
            RenderPlatform.register(RenderPlatform.API_VERSION, new Plain("four", seen));
            assertEquals(3, frozen.size());
            assertEquals(List.of("one", "two", "three", "four"), RenderPlatform.integrations());
            assertThrows(UnsupportedOperationException.class, frozen::clear);
        }
    }

    @Test
    void dispatchDoesNotMixCapabilityListsEvenWhenACallbackRegistersANewParticipant()
            throws Exception {
        var calls = new ArrayList<String>();
        record Layer(String id, int light, List<String> calls)
                implements SourceIntegration.Raster, SourceIntegration.Geometry {
            public int lightmap() {
                calls.add(id);
                return light;
            }

            public Overlay orderedOverlay(RenderType layer) {
                calls.add(id + " overlay");
                return Overlay.SOURCE_OVER;
            }

            public boolean supportsStaticState(RenderType layer) {
                return false;
            }
        }
        var late = new Layer("late", 7, calls);
        var first =
                new SourceIntegration.Raster() {
                    public String id() {
                        return "early";
                    }

                    boolean registered;

                    public int lightmap() {
                        if (!registered) {
                            registered = true;
                            RenderPlatform.register(RenderPlatform.API_VERSION, late);
                        }
                        calls.add(id());
                        return -1;
                    }
                };
        try (var group = new RegisteredSources(first)) {
            assertSame(SourceIntegration.Frame.EMPTY, SourceHooks.begin(null));
            assertTrue(SourceHooks.supportsStaticState(null));
            assertEquals(-1, SourceHooks.lightmap());
            assertEquals(7, SourceHooks.lightmap());
            assertFalse(SourceHooks.supportsStaticState(null));
            assertEquals(
                    SourceIntegration.Geometry.Overlay.SOURCE_OVER,
                    SourceHooks.orderedOverlay(null));
            assertEquals(List.of("early", "early", "late", "late overlay"), calls);
        }
    }
}
