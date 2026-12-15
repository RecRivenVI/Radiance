package com.radiance.client.proxy.world;

import net.minecraft.world.level.chunk.DataLayer;

/** Ownership bridge for the client light storage's vanilla map and copy operations. */
public interface SectionLightSnapshot {
    SectionLightPages<DataLayer> radiance$lightPages();

    void radiance$lightPages(SectionLightPages<DataLayer> pages);

    void radiance$enableLightPages();
}
