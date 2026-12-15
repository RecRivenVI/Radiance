package com.radiance.audit;

import static org.junit.jupiter.api.Assertions.*;

import java.util.ArrayDeque;
import java.util.Properties;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.jupiter.api.Test;

class BenchmarkChunkStateTest {
    static final class State {
        private static final ArrayDeque<Integer> sectionColumnQueue = new ArrayDeque<>();
        private static final ArrayDeque<Integer> rebuildQueue = new ArrayDeque<>();
        private static final AtomicInteger importantBuildsInFlight = new AtomicInteger();
        private static final AtomicInteger normalBuildsInFlight = new AtomicInteger();
        private static int storageSizeX = 65, storageSizeY = 24, storageSizeZ = 65;
        private static boolean initialSeedPending;
    }

    @Test
    void boundaryReadsLiveQueuesAndDistinguishesSettledStateWithoutConsumingWork()
            throws Exception {
        State.sectionColumnQueue.clear();
        State.rebuildQueue.clear();
        State.sectionColumnQueue.add(7);
        State.rebuildQueue.add(9);
        State.normalBuildsInFlight.set(3);
        Properties before = new Properties();
        BenchmarkChunkState.captureJava(State.class, before);
        assertEquals("1", before.getProperty("chunk.java.columnQueue"));
        assertEquals("1", before.getProperty("chunk.java.rebuildQueue"));
        assertEquals("3", before.getProperty("chunk.java.normalBuildsInFlight"));
        assertEquals("101400", before.getProperty("chunk.java.slots"));
        assertEquals(7, State.sectionColumnQueue.peek());
        assertEquals(9, State.rebuildQueue.peek());
        State.sectionColumnQueue.clear();
        State.rebuildQueue.clear();
        State.normalBuildsInFlight.set(0);
        Properties after = new Properties();
        BenchmarkChunkState.captureJava(State.class, after);
        assertEquals("0", after.getProperty("chunk.java.columnQueue"));
        assertEquals("0", after.getProperty("chunk.java.normalBuildsInFlight"));
        assertEquals("3", before.getProperty("chunk.java.normalBuildsInFlight"));
    }

    @Test
    void missingContractIsReportedRatherThanInventingZeroWork() {
        assertThrows(
                ReflectiveOperationException.class,
                () -> BenchmarkChunkState.captureJava(Object.class, new Properties()));
    }

    @Test
    void emptyQueueSnapshotsDoNotHideShortCompletedBatches() {
        Properties state = new Properties();
        String idle =
                "build_input_count=0; batch_build_count=0; batch_submit_count=0; batch_complete_count=0";
        assertFalse(BenchmarkChunkState.noNativeWork(state));
        state.setProperty("chunk.native", idle);
        assertTrue(BenchmarkChunkState.noNativeWork(state));
        for (String key :
                new String[] {
                    "build_input_count",
                    "batch_build_count",
                    "batch_submit_count",
                    "batch_complete_count"
                }) {
            state.setProperty("chunk.native", idle.replace(key + "=0", key + "=1"));
            assertFalse(BenchmarkChunkState.noNativeWork(state), key);
        }
    }
}
