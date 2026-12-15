package com.radiance.api.render.internal;

public final class SpaceSceneNative {
    private SpaceSceneNative() {}

    public static native void put(long id, long parent, double[] pose, float[] normal);

    public static native void putBatch(long address, int count);

    public static native void remove(long id);

    public static native void sectionColour(long id, float[] plane, float[] target);

    public static native void waterVolume(
            long id,
            long parent,
            double x,
            double y,
            double z,
            int width,
            int height,
            int depth,
            int[] occupancy);
}
