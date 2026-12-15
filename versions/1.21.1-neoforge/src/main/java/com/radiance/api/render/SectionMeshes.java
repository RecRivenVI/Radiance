package com.radiance.api.render;

import com.radiance.client.render.SectionRasterStorage;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.List;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.chunk.SectionRenderDispatcher;
import net.minecraft.core.BlockPos;

/** Published source layers explicitly retained by their adapter, not a second world mesh cache. */
public final class SectionMeshes {
    private SectionMeshes() {}

    public record Mesh(
            SectionRenderDispatcher.RenderSection section,
            BlockPos origin,
            Object revision,
            RenderType layer,
            ByteBuffer vertices,
            int count) {
        public Mesh {
            vertices = vertices.asReadOnlyBuffer().order(ByteOrder.nativeOrder());
        }

        public ByteBuffer vertices() {
            return vertices.duplicate().order(vertices.order());
        }
    }

    /**
     * Borrow the uploaded main-world sections for this render step. Do not retain sections across
     * views.
     */
    public static List<SectionRenderDispatcher.RenderSection> uploadedWorldSections() {
        SectionRasterStorage.drain();
        return SectionRasterStorage.worldSections();
    }

    /** Prefer the sorting captured at section compilation over a different preview camera. */
    public static com.mojang.blaze3d.vertex.VertexSorting sorting(
            SectionRenderDispatcher.CompiledSection section,
            java.util.function.Supplier<com.mojang.blaze3d.vertex.VertexSorting> fallback) {
        return section instanceof com.radiance.client.render.RasterCompiledSection published
                ? published.rasterSorting()
                : fallback.get();
    }

    /**
     * Render thread only. Read-only BLOCK-format local quads, without received raster light. The
     * list is reused until a source publication changes. Each access checks that the retained
     * sections still own their publications.
     */
    public static List<Mesh> retained() {
        SectionRasterStorage.drain();
        return SectionRasterStorage.sourceMeshes();
    }
}
