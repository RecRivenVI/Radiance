package com.radiance.render.contract;

/** A texture name belongs to one generation. Reusing the name never revives an old handle. */
public record TextureHandle(int id, long generation) {}
