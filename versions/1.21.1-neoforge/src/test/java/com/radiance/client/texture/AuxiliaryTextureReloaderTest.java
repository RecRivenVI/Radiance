package com.radiance.client.texture;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.platform.NativeImage;
import com.radiance.client.texture.AuxiliaryTextures.CacheKey;
import com.radiance.client.texture.AuxiliaryTextures.PreparedImages;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.lang.reflect.Proxy;
import java.util.Map;
import java.util.Optional;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.RejectedExecutionException;
import java.util.concurrent.atomic.AtomicInteger;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.server.packs.PackResources;
import net.minecraft.server.packs.resources.PreparableReloadListener.PreparationBarrier;
import net.minecraft.server.packs.resources.Resource;
import net.minecraft.server.packs.resources.ResourceManager;
import net.minecraft.server.packs.resources.ResourceMetadata;
import org.junit.jupiter.api.Test;

final class AuxiliaryTextureReloaderTest {
    private static ResourceLocation file(String name) {
        return ResourceLocation.fromNamespaceAndPath("test", "textures/block/" + name + ".png");
    }

    private static byte[] image() throws IOException {
        try (var source = new NativeImage(4, 4, true)) {
            source.setPixelRGBA(0, 0, 0xff010203);
            return source.asByteArray();
        }
    }

    private static NativeImage add(PreparedImages images, String name) throws IOException {
        var key = new CacheKey(AuxiliaryTextures.NORMAL, file(name));
        var layer =
                AuxiliaryTextures.decodeAuxiliaryStream(
                        key, new ByteArrayInputStream(image()), null, null);
        var pixel = layer.getImage(0);
        assertEquals(0xff010203, pixel.getPixelRGBA(0, 0));
        images.add(key, layer);
        return pixel;
    }

    @Test
    void lateReloadCannotRetireCurrentImagesAndAbortedWorkCannotLeak() throws IOException {
        try (var stale = new PreparedImages();
                var current = new PreparedImages()) {
            NativeImage old = add(stale, "late");
            NativeImage live = add(current, "live");
            current.publish();
            stale.publish();
            stale.close();
            current.close();
            assertThrows(IllegalStateException.class, () -> old.getPixelRGBA(0, 0));
            NativeImage late = add(stale, "after");
            assertThrows(IllegalStateException.class, () -> late.getPixelRGBA(0, 0));
            try (var next = new PreparedImages()) {
                assertEquals(0xff010203, live.getPixelRGBA(0, 0));
                next.publish();
                assertThrows(IllegalStateException.class, () -> live.getPixelRGBA(0, 0));
            }
        }
    }

    private static final class Barrier implements PreparationBarrier {
        final CompletableFuture<Void> release = new CompletableFuture<>();
        PreparedImages batch;

        @Override
        public <T> CompletableFuture<T> wait(T prepared) {
            batch = (PreparedImages) prepared;
            return release.thenApply(unused -> prepared);
        }
    }

    @Test
    void cancellingBeforeApplyDisposesEveryMipAndDoesNotReplacePreviousPack() throws IOException {
        var barrier = new Barrier();
        var reload =
                new AuxiliaryTextureReloader()
                        .reload(
                                barrier,
                                ResourceManager.Empty.INSTANCE,
                                null,
                                null,
                                Runnable::run,
                                Runnable::run);
        var key = new CacheKey(AuxiliaryTextures.NORMAL, file("cancel"));
        var layer =
                AuxiliaryTextures.decodeAuxiliaryStream(
                        key, new ByteArrayInputStream(image()), null, null);
        barrier.batch.add(key, layer);
        assertEquals(1, layer.getImage(2).getWidth());
        assertTrue(reload.cancel(false));
        barrier.release.complete(null);
        for (int level = 0; level <= 2; level++) {
            NativeImage mip = layer.getImage(level);
            assertThrows(IllegalStateException.class, () -> mip.getPixelRGBA(0, 0));
        }
    }

    @Test
    void rejectedApplyReleasesTheBatch() throws IOException {
        var barrier = new Barrier();
        var reload =
                new AuxiliaryTextureReloader()
                        .reload(
                                barrier,
                                ResourceManager.Empty.INSTANCE,
                                null,
                                null,
                                Runnable::run,
                                task -> {
                                    throw new RejectedExecutionException("closed");
                                });
        var img = add(barrier.batch, "rejected");
        barrier.release.complete(null);
        assertTrue(reload.isCompletedExceptionally());
        assertThrows(IllegalStateException.class, () -> img.getPixelRGBA(0, 0));
    }

    @Test
    void normalAndSpecularShareASingleBaseDecode() throws IOException {
        var base = new AtomicInteger();
        var layers = new AtomicInteger();
        byte[] pixels = image();
        var pack =
                (PackResources)
                        Proxy.newProxyInstance(
                                PackResources.class.getClassLoader(),
                                new Class<?>[] {PackResources.class},
                                (proxy, method, args) -> null);
        var albedo =
                new Resource(
                        pack,
                        () -> {
                            base.incrementAndGet();
                            return new ByteArrayInputStream(pixels);
                        },
                        ResourceMetadata.EMPTY_SUPPLIER);
        var layer =
                new Resource(
                        pack,
                        () -> {
                            layers.incrementAndGet();
                            return new ByteArrayInputStream(pixels);
                        },
                        ResourceMetadata.EMPTY_SUPPLIER);
        var manager =
                (ResourceManager)
                        Proxy.newProxyInstance(
                                ResourceManager.class.getClassLoader(),
                                new Class<?>[] {ResourceManager.class},
                                (proxy, method, args) ->
                                        switch (method.getName()) {
                                            case "listResources" ->
                                                    Map.of(
                                                            file("test_n"),
                                                            layer,
                                                            file("test_s"),
                                                            layer);
                                            case "getResource" -> {
                                                assertEquals(file("test"), args[0]);
                                                yield Optional.of(albedo);
                                            }
                                            default -> throw new AssertionError(method.getName());
                                        });
        Barrier barrier = new Barrier();
        var reload =
                new AuxiliaryTextureReloader()
                        .reload(barrier, manager, null, null, Runnable::run, Runnable::run);
        assertEquals(2, layers.get());
        assertEquals(1, base.get());
        barrier.release.complete(null);
        reload.join();
        try (var empty = new PreparedImages()) {
            empty.publish();
        }
    }
}
