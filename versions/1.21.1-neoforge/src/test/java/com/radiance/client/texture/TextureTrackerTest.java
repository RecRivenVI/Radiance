package com.radiance.client.texture;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;

import org.junit.jupiter.api.Test;

final class TextureTrackerTest {
    @Test
    void auxiliaryLayoutRevisionFollowsBindingsAndTheirRemoval() {
        int texture = 3901;
        int normal = 3902;
        int specular = 3903;
        try {
            long original = TextureTracker.mappingRevision();
            TextureTracker.mapAuxiliary(TextureTracker.GLID2NormalGLID, texture, normal);
            assertEquals(original + 1, TextureTracker.mappingRevision());
            TextureTracker.mapAuxiliary(TextureTracker.GLID2NormalGLID, texture, normal);
            assertEquals(original + 1, TextureTracker.mappingRevision());
            TextureTracker.mapAuxiliary(TextureTracker.GLID2SpecularGLID, texture, specular);
            assertEquals(original + 2, TextureTracker.mappingRevision());

            TextureTracker.release(normal);
            assertFalse(TextureTracker.GLID2NormalGLID.containsKey(texture));
            assertEquals(specular, TextureTracker.GLID2SpecularGLID.get(texture));
            assertEquals(original + 3, TextureTracker.mappingRevision());
            TextureTracker.release(normal);
            assertEquals(original + 3, TextureTracker.mappingRevision());
            TextureTracker.release(texture);
            assertFalse(TextureTracker.GLID2SpecularGLID.containsKey(texture));
            assertEquals(original + 4, TextureTracker.mappingRevision());
        } finally {
            TextureTracker.release(texture);
            TextureTracker.release(normal);
            TextureTracker.release(specular);
        }
    }
}
