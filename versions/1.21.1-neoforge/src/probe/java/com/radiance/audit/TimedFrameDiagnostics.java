package com.radiance.audit;

import java.lang.management.GarbageCollectorMXBean;
import java.lang.management.ManagementFactory;
import java.util.List;

/** TIMED-only observations; collection time is the MXBean metric, not a pause-time estimate. */
public final class TimedFrameDiagnostics {
    private static final class Collectors {
        static final List<GarbageCollectorMXBean> ALL =
                ManagementFactory.getGarbageCollectorMXBeans();
    }

    private static long collections, collectionMillis;
    private static long observedFrame;

    private TimedFrameDiagnostics() {}

    public static long[] totals() {
        long count = 0, millis = 0;
        for (var collector : Collectors.ALL) {
            count += Math.max(0, collector.getCollectionCount());
            millis += Math.max(0, collector.getCollectionTime());
        }
        return new long[] {count, millis};
    }

    public static void finish(long[] before) {
        long[] after = totals();
        collections = after[0] - before[0];
        collectionMillis = after[1] - before[1];
        observedFrame = FrameProfiler.frameToken();
    }

    static void append(StringBuilder rows, long token) {
        rows.append(token)
                .append(",5,java.gc.observed,")
                .append(observedFrame == token ? 1 : 0)
                .append(",0\n");
        rows.append(token).append(",5,java.gc.collections,").append(collections).append(",0\n");
        rows.append(token)
                .append(",5,java.gc.collection-ms,")
                .append(collectionMillis)
                .append(",0\n");
        collections = collectionMillis = 0;
    }
}
