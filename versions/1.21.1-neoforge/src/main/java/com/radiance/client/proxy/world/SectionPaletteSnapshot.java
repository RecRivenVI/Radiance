package com.radiance.client.proxy.world;

import java.lang.ref.WeakReference;
import java.util.concurrent.atomic.AtomicLong;
import java.util.function.Supplier;

/** Client section snapshots are immutable for the workers that already hold them. */
public final class SectionPaletteSnapshot<T> {
    public interface Source<T> {
        T radiance$renderCopy(Supplier<T> capture);
    }

    private static final boolean AUDIT = Boolean.getBoolean("radiance.audit.paletteSnapshots");
    private WeakReference<T> cached;
    private long capturedRevision;
    private final AtomicLong revision = new AtomicLong();

    public T copy(Supplier<T> copy) {
        long version = revision.get();
        if (capturedRevision == version && cached != null) {
            T existing = cached.get();
            if (existing != null) {
                if (AUDIT)
                    com.radiance.api.audit.RenderAuditBridge.counter(
                            "SOURCE", "SECTION_PALETTE_REUSED", 1, "");
                return existing;
            }
        }
        T snapshot = copy.get();
        if (AUDIT)
            com.radiance.api.audit.RenderAuditBridge.counter(
                    "SOURCE", "SECTION_PALETTE_COPIED", 1, "");
        if (revision.get() == version) {
            cached = new WeakReference<>(snapshot);
            capturedRevision = version;
        }
        return snapshot;
    }

    public void changed() {
        revision.incrementAndGet();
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
