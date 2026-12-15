package com.radiance.api.render;

import com.radiance.client.render.RenderCaptureContract;

/** Raster previews retain their producer's baked light/shade; the PT world is unchanged. */
public final class RasterPreviewScope implements AutoCloseable {
    private static final ThreadLocal<RasterPreviewScope> CURRENT = new ThreadLocal<>();
    private final RasterPreviewScope previous = CURRENT.get();
    private final Thread owner = Thread.currentThread();
    private boolean closed;

    private RasterPreviewScope() {
        CURRENT.set(this);
    }

    public static RasterPreviewScope enter() {
        return new RasterPreviewScope();
    }

    public static boolean active() {
        // Decide while vertices are produced, not when their buffers eventually draw.
        // Screen/Gui capture also covers previews outside Catnip (inventory, tooltips,
        // third-party screens). An explicit nested world capture remains a PT producer.
        return com.radiance.render.contract.DrawTargetContract.rasterPreview(
                RenderCaptureContract.currentScope().kind(), CURRENT.get() != null);
    }

    public static boolean useAmbientOcclusion(java.util.function.BooleanSupplier original) {
        // PT derives occlusion from ray visibility. Raster previews still need the user's
        // original smooth-lighting choice; removing it changes translucent/cutout vertex colors.
        return active() && original.getAsBoolean();
    }

    @Override
    public void close() {
        if (closed) return;
        if (Thread.currentThread() != owner)
            throw new IllegalStateException("Preview scope thread changed");
        if (CURRENT.get() != this)
            throw new IllegalStateException("Preview scopes must close in LIFO order");
        if (previous == null) CURRENT.remove();
        else CURRENT.set(previous);
        closed = true;
    }
}
