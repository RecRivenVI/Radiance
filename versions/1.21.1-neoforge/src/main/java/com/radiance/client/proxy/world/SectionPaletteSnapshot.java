package com.radiance.client.proxy.world;

import java.util.concurrent.atomic.AtomicLong;
import java.util.function.Supplier;

/** Client section snapshots are immutable for the workers that already hold them. */
public final class SectionPaletteSnapshot<T> {
    public interface Source<T> {
        T radiance$renderCopy(Supplier<T> capture);

        void radiance$shareCurrentPaletteData();
    }

    private static final boolean AUDIT = Boolean.getBoolean("radiance.audit.paletteSnapshots");

    private record Published<T>(long revision, T value) {}

    private volatile Published<T> cached;
    private final AtomicLong revision = new AtomicLong();

    public T copy(Supplier<T> copy) {
        long version = revision.get();
        Published<T> existing = cached;
        if (existing != null && existing.revision() == version) {
            if (AUDIT)
                com.radiance.api.audit.RenderAuditBridge.counter(
                        "SOURCE", "SECTION_PALETTE_REUSED", 1, "");
            return existing.value();
        }
        T snapshot = copy.get();
        if (AUDIT)
            com.radiance.api.audit.RenderAuditBridge.counter(
                    "SOURCE", "SECTION_PALETTE_COPIED", 1, "");
        if (revision.get() == version) {
            cached = new Published<>(version, snapshot);
        }
        return snapshot;
    }

    public void changed() {
        revision.incrementAndGet();
        cached = null;
    }

    public static boolean supported() {
        return Compatibility.SUPPORTED;
    }

    private static final class Compatibility {
        static final boolean SUPPORTED =
                com.radiance.mixin_related.SourceCompatibility.producer(
                        net.minecraft.world.level.chunk.PalettedContainer.class);
    }
}
