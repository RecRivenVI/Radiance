package com.radiance.client.proxy.world;

/** The half-open block intervals used by ViewArea's two floorMod operations. */
public record SectionWindow(int minX, int minZ, int endX, int endZ) {
    public static SectionWindow at(double cameraX, double cameraZ, int columnsX, int columnsZ) {
        int minX = (int) Math.ceil(cameraX) - 8 - columnsX * 8;
        int minZ = (int) Math.ceil(cameraZ) - 8 - columnsZ * 8;
        return new SectionWindow(minX, minZ, minX + columnsX * 16, minZ + columnsZ * 16);
    }

    public boolean contains(int blockX, int blockZ) {
        return blockX >= minX && blockX < endX && blockZ >= minZ && blockZ < endZ;
    }
}
