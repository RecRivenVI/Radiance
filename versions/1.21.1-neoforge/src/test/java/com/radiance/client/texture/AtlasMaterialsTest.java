package com.radiance.client.texture;

import static com.radiance.client.texture.AuxiliaryTextures.FLAG;
import static com.radiance.client.texture.AuxiliaryTextures.NORMAL;
import static com.radiance.client.texture.AuxiliaryTextures.SPECULAR;
import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.platform.NativeImage;
import org.junit.jupiter.api.Test;

class AtlasMaterialsTest {
    private final TextureTracker.Texture storage = allocation();
    private final NativeImage.Format format = NativeImage.Format.RGBA;
    private final AtlasMaterials atlas = new AtlasMaterials(2, 2);

    private static TextureTracker.Texture allocation() {
        return new TextureTracker.Texture(64, 32, NativeImage.InternalGlFormat.RGBA, 2);
    }

    @Test
    void staticMaterialsRepeatButAnimatedRowsAndNewStorageDoNot() {
        atlas.add(16, 0, 16, 16);
        var tile = atlas.tile(0, 16, 0, 16, 16);
        try (var image = new NativeImage(16, 32, true);
                var reloaded = new NativeImage(16, 32, true)) {
            var first = new AtlasMaterials.Region(storage, image, format, 0, 0, 0);
            assertTrue(tile.changed(SPECULAR, first));
            tile.uploaded(SPECULAR, first);
            assertFalse(
                    tile.changed(
                            SPECULAR,
                            new AtlasMaterials.Region(storage, image, format, 16, 32, 0)));
            assertTrue(tile.changed(NORMAL, first));
            assertTrue(
                    tile.changed(
                            SPECULAR, new AtlasMaterials.Region(storage, image, format, 0, 16, 0)));
            // A failed or interrupted upload must not leave a valid entry.
            assertTrue(tile.changed(SPECULAR, first));
            tile.uploaded(SPECULAR, first);
            assertTrue(
                    tile.changed(
                            SPECULAR,
                            new AtlasMaterials.Region(storage, reloaded, format, 0, 0, 0)));
            tile.uploaded(SPECULAR, first);
            assertTrue(
                    tile.changed(
                            SPECULAR,
                            new AtlasMaterials.Region(allocation(), image, format, 0, 0, 0)));
        }
    }

    @Test
    void defaultMaterialDependsOnFormatAndFlagsButNotDiffuseFrame() {
        var tile = new AtlasMaterials.Tile();
        var empty = new AtlasMaterials.Region(storage, null, format, 0, 0, 0);
        tile.uploaded(FLAG, empty);
        assertFalse(
                tile.changed(FLAG, new AtlasMaterials.Region(storage, null, format, 16, 32, 0)));
        assertTrue(tile.changed(FLAG, new AtlasMaterials.Region(storage, null, format, 0, 0, 2)));
        tile.uploaded(NORMAL, empty);
        assertTrue(
                tile.changed(
                        NORMAL,
                        new AtlasMaterials.Region(storage, null, NativeImage.Format.RGB, 0, 0, 0)));
    }

    @Test
    void partialWriteInvalidatesIntersectingSpritesWithoutAffectingOtherMips() {
        atlas.add(0, 0, 16, 16);
        atlas.add(16, 0, 16, 16);
        var left = atlas.tile(0, 0, 0, 16, 16);
        var right = atlas.tile(0, 16, 0, 16, 16);
        var mip = atlas.tile(1, 8, 0, 8, 8);
        assertNotSame(left, right);
        assertNotSame(right, mip);
        assertNull(atlas.tile(0, 12, 4, 8, 8));
        assertNotSame(left, atlas.tile(0, 0, 0, 16, 16));
        assertNotSame(right, atlas.tile(0, 16, 0, 16, 16));
        assertSame(mip, atlas.tile(1, 8, 0, 8, 8));
        assertNull(atlas.tile(1, 8, 0, 8, 4));
        assertNotSame(mip, atlas.tile(1, 8, 0, 8, 8));
        assertNull(atlas.tile(3, 2, 0, 2, 2));
    }

    @Test
    void atlasHistoryCannotSurviveReloadStorageReplacementOrIdReuse() {
        var tasks = new TextureTasks(new Object());
        var owner = tasks.register(15);
        tasks.setAtlas(15, atlas);
        assertSame(atlas, tasks.atlas(15));
        tasks.replaceImage(15);
        assertNull(tasks.atlas(15));
        tasks.setAtlas(15, atlas);
        tasks.invalidateUploads();
        assertNull(tasks.atlas(15));
        tasks.setAtlas(15, atlas);
        assertTrue(tasks.release(owner, () -> {}));
        tasks.register(15);
        assertNull(tasks.atlas(15));
    }
}
