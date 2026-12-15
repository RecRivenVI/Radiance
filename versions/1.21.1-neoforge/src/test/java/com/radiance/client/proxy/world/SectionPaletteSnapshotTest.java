package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.lang.ref.Reference;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

class SectionPaletteSnapshotTest {
    @Test
    void unchangedSourceOwnsItsSnapshotAcrossCollection() throws InterruptedException {
        var publisher = new SectionPaletteSnapshot<Object>();
        var snapshot = new WeakReference<>(publisher.copy(Object::new));
        var control = new WeakReference<>(new Object());
        for (int attempt = 0; attempt < 10 && control.get() != null; attempt++) {
            System.gc();
            Thread.sleep(10);
        }
        assertNull(control.get(), "GC control was not processed");
        assertNotNull(snapshot.get(), "An unchanged source lost its reusable snapshot to GC");
        assertSame(
                snapshot.get(),
                publisher.copy(() -> fail("recopied an unchanged source after GC")));
        Reference.reachabilityFence(publisher);
    }

    @Test
    void editDuringCaptureCannotPublishAnOlderRevisionAsCurrent() {
        var publisher = new SectionPaletteSnapshot<List<Integer>>();
        assertEquals(
                List.of(1),
                publisher.copy(
                        () -> {
                            publisher.changed();
                            return List.of(1);
                        }));
        assertEquals(List.of(2), publisher.copy(() -> List.of(2)));
    }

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
