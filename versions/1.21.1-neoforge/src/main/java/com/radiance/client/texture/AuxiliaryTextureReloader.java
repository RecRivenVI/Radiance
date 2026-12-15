package com.radiance.client.texture;

import com.mojang.blaze3d.platform.NativeImage;
import com.radiance.client.texture.AuxiliaryTextures.CacheKey;
import com.radiance.client.texture.AuxiliaryTextures.PreparedImages;
import java.io.IOException;
import java.util.ArrayList;
import java.util.EnumMap;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.Executor;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.server.packs.resources.PreparableReloadListener;
import net.minecraft.server.packs.resources.Resource;
import net.minecraft.server.packs.resources.ResourceManager;
import net.minecraft.util.profiling.ProfilerFiller;

public class AuxiliaryTextureReloader implements PreparableReloadListener {

    @Override
    public CompletableFuture<Void> reload(
            PreparationBarrier synchronizer,
            ResourceManager manager,
            ProfilerFiller preparationProfiler,
            ProfilerFiller applyProfiler,
            Executor prepareExecutor,
            Executor applyExecutor) {
        var batch = new PreparedImages();
        try {
            var work = new ArrayList<CompletableFuture<Void>>();
            var materials = new HashMap<ResourceLocation, EnumMap<AuxiliaryTextures, Resource>>();
            manager.listResources(
                            "textures",
                            id -> AuxiliaryTextures.classifyAuxiliaryResource(id) != null)
                    .forEach(
                            (id, file) -> {
                                var type = AuxiliaryTextures.classifyAuxiliaryResource(id);
                                if (type != null)
                                    materials
                                            .computeIfAbsent(
                                                    type.baseResource(id),
                                                    unused ->
                                                            new EnumMap<>(AuxiliaryTextures.class))
                                            .put(type, file);
                            });
            materials.forEach(
                    (id, layers) ->
                            work.add(
                                    CompletableFuture.runAsync(
                                            () -> decode(batch, manager, id, layers),
                                            prepareExecutor)));
            var reload =
                    CompletableFuture.allOf(work.toArray(CompletableFuture[]::new))
                            .thenCompose(unused -> synchronizer.wait(batch))
                            .thenAcceptAsync(PreparedImages::publish, applyExecutor);
            // Attach cleanup to the future the caller actually cancels.
            reload.whenComplete((unused, failure) -> batch.close());
            return reload;
        } catch (RuntimeException | Error failure) {
            batch.close();
            throw failure;
        }
    }

    private static void decode(
            PreparedImages batch,
            ResourceManager manager,
            ResourceLocation id,
            Map<AuxiliaryTextures, Resource> layers) {
        var normal = new CacheKey(AuxiliaryTextures.NORMAL, id);
        var specular = new CacheKey(AuxiliaryTextures.SPECULAR, id);
        var flags = new CacheKey(AuxiliaryTextures.FLAG, id);
        if (layers.containsKey(flags.texture()))
            batch.add(
                    flags,
                    AuxiliaryTextures.readLayer(flags, layers.get(flags.texture()), null, null));
        if (!layers.containsKey(normal.texture()) && !layers.containsKey(specular.texture()))
            return;
        try (NativeImage base = readBase(manager, id)) {
            var normals =
                    AuxiliaryTextures.readLayer(normal, layers.get(normal.texture()), base, null);
            try {
                batch.add(
                        specular,
                        AuxiliaryTextures.readLayer(
                                specular,
                                layers.get(specular.texture()),
                                base,
                                normals.getImage(0)));
            } finally {
                // Keep the normal pixels local until roughness filtering is finished.
                batch.add(normal, normals);
            }
        }
    }

    private static NativeImage readBase(ResourceManager manager, ResourceLocation id) {
        if (!id.getPath().startsWith("textures/block/")) return null;
        var resource = manager.getResource(id);
        if (resource.isEmpty()) return null;
        try (var stream = resource.get().open()) {
            return NativeImage.read(stream);
        } catch (IOException ignored) {
            // The base texture loader owns handling invalid base images.
            return null;
        }
    }
}
