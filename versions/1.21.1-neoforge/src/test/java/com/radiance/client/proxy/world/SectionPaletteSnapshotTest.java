package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

class SectionPaletteSnapshotTest {
    @Test
    void publishingAfterAnEditDoesNotChangeTheWorkerSnapshot() {
        var publisher = new SectionPaletteSnapshot<List<Integer>>();
        var blocks = new ArrayList<>(List.of(1, 2, 3));
        var before = publisher.copy(() -> List.copyOf(blocks));
        assertSame(before, publisher.copy(() -> fail("recopied an unchanged palette")));
        blocks.set(1, 4);
        publisher.changed();
        assertEquals(List.of(1, 4, 3), publisher.copy(() -> List.copyOf(blocks)));
        assertEquals(List.of(1, 2, 3), before);
    }
}
