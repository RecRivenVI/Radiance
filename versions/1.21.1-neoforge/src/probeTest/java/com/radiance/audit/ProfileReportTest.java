package com.radiance.audit;

import static org.junit.jupiter.api.Assertions.*;

import java.nio.file.*;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

class ProfileReportTest {
    @TempDir Path output;

    @Test
    void compressedTimingsPreserveEveryOverlayCallAndThePlainCsvBytes() throws Exception {
        String key = "radiance.audit.profileCompressedTimings";
        String previous = System.getProperty(key);
        try {
            String events =
                    "1,java,FRAME_OTHER,100,100\n"
                            + "1,0,frame-worker.overlay-acquire,7,3\n".repeat(10000)
                            + "1,5,owner,19,23\n";
            String frame = "1,100,0,-1,true,false,none,1920,1080,32,0,0,false\n";
            System.clearProperty(key);
            var plain = new ProfileReport(output.resolve("plain"), "test fixture");
            plain.offer(frame, events);
            plain.finish(1);
            plain.run();
            System.setProperty(key, "true");
            var compressed = new ProfileReport(output.resolve("compressed"), "test fixture");
            compressed.offer(frame, events);
            compressed.finish(1);
            compressed.run();
            try (var stream =
                    new java.util.zip.GZIPInputStream(
                            Files.newInputStream(output.resolve("compressed/timings.csv.gz")))) {
                assertArrayEquals(
                        Files.readAllBytes(output.resolve("plain/timings.csv")),
                        stream.readAllBytes());
            }
            for (String name : new String[] {"frames.csv", "counters.csv", "summary.csv"})
                assertArrayEquals(
                        Files.readAllBytes(output.resolve("plain/" + name)),
                        Files.readAllBytes(output.resolve("compressed/" + name)));
            assertTrue(
                    Files.readString(output.resolve("compressed/STATUS.txt"))
                            .contains("valid-cpu-sample=true"));
        } finally {
            if (previous == null) System.clearProperty(key);
            else System.setProperty(key, previous);
        }
    }

    @Test
    void compressedOutputStillEnforcesAnIndependentStoredByteLimit() throws Exception {
        String enabled = "radiance.audit.profileCompressedTimings";
        String limit = "radiance.audit.profileMaxStoredBytes";
        String oldEnabled = System.getProperty(enabled), oldLimit = System.getProperty(limit);
        try {
            System.setProperty(enabled, "true");
            System.setProperty(limit, "32");
            var writer = new ProfileReport(output.resolve("stored-bounded"), "test fixture");
            writer.offer(
                    "1,100,0,-1,true,false,none,1920,1080,32,0,0,false\n",
                    "1,java,FRAME_OTHER,100,100\n");
            writer.finish(1);
            writer.run();
            assertTrue(
                    Files.readString(output.resolve("stored-bounded/STATUS.txt"))
                            .contains("valid-cpu-sample=false"));
            try (var files = Files.list(output.resolve("stored-bounded"))) {
                assertTrue(
                        files.filter(
                                                p ->
                                                        p.getFileName()
                                                                        .toString()
                                                                        .startsWith("frames.csv")
                                                                || p.getFileName()
                                                                        .toString()
                                                                        .startsWith("timings.csv")
                                                                || p.getFileName()
                                                                        .toString()
                                                                        .startsWith("counters.csv"))
                                        .mapToLong(p -> p.toFile().length())
                                        .sum()
                                <= 32);
            }
        } finally {
            if (oldEnabled == null) System.clearProperty(enabled);
            else System.setProperty(enabled, oldEnabled);
            if (oldLimit == null) System.clearProperty(limit);
            else System.setProperty(limit, oldLimit);
        }
    }

    @Test
    void configuredExportLimitRetainsRowsBeyondSmallCapAndRecordsItsValue() throws Exception {
        String key = "radiance.audit.profileMaxRawBytes";
        String previous = System.getProperty(key);
        try {
            System.setProperty(key, "32");
            var bounded = new ProfileReport(output.resolve("bounded"), "test fixture");
            bounded.offer(
                    "1,100,0,-1,true,false,none,1920,1080,32,0,0,false\n",
                    "1,java,FRAME_OTHER,100,100\n");
            bounded.finish(1);
            bounded.run();
            assertTrue(
                    Files.readString(output.resolve("bounded/STATUS.txt"))
                            .contains("valid-cpu-sample=false"));
            System.setProperty(key, "805306368");
            var extended = new ProfileReport(output.resolve("extended"), "test fixture");
            extended.offer(
                    "1,100,0,-1,true,false,none,1920,1080,32,0,0,false\n",
                    "1,java,FRAME_OTHER,100,100\n");
            extended.finish(1);
            extended.run();
            assertTrue(
                    Files.readString(output.resolve("extended/STATUS.txt"))
                            .contains("valid-cpu-sample=true"));
            assertTrue(
                    Files.readString(output.resolve("extended/METADATA.txt"))
                            .contains("raw-output-limit-bytes=805306368"));
            assertTrue(
                    Files.readString(output.resolve("extended/STATUS.txt"))
                            .contains("raw-output-limit-bytes=805306368"));
        } finally {
            if (previous == null) System.clearProperty(key);
            else System.setProperty(key, previous);
        }
    }

    @Test
    void retainsLongFramesAndChecksPartitionContinuityAndCpuQuantum() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        writer.offer(
                "10,400000000,31250000,-1,true,false,none,1920,1080,32,0,0,false\n",
                "10,java,FRAME_OTHER,400000000,400000000\n");
        writer.offer(
                "11,20000000,15625000,450000000,true,false,none,1920,1080,32,0,0,false\n",
                "11,java,FRAME_OTHER,20000000,5000000\n11,java,ENTITIES,15000000,15000000\n");
        writer.finish();
        writer.run();
        var status = Files.readString(output.resolve("STATUS.txt"));
        assertTrue(status.contains("valid-cpu-sample=true"));
        assertTrue(status.contains("thread-cpu-positive-quantum-gcd-ns=15625000"));
        assertTrue(Files.readString(output.resolve("frames.csv")).contains("450000000"));
    }

    @Test
    void incompletePartitionAndDroppedNativeRecordsInvalidateSample() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        writer.offer(
                "10,100,0,-1,true,false,none,1920,1080,32,0,0,false\n",
                "10,java,FRAME_OTHER,100,60\n0,9,dropped,1,0\n");
        writer.offer(
                "12,100,0,100,true,false,none,1920,1080,32,0,0,false\n",
                "12,java,FRAME_OTHER,100,100\n");
        writer.finish();
        writer.run();
        var status = Files.readString(output.resolve("STATUS.txt"));
        assertTrue(status.contains("valid-cpu-sample=false"));
        assertTrue(status.contains("frame-token-gaps=1"));
        assertTrue(status.contains("java-partition-errors=1"));
        assertTrue(status.contains("dropped-native-events=1"));
    }

    @Test
    void malformedNativeRecordFailsInsteadOfSilentlyOmittingIt() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        writer.offer("", "broken,event\n");
        writer.finish();
        writer.run();
        assertTrue(Files.readString(output.resolve("STATUS.txt")).contains("finished=false"));
    }

    @Test
    void missingEntireLastBatchIsNotACompleteCapture() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        writer.offer(
                "1,100,0,-1,true,false,none,1920,1080,32,0,0,false\n",
                "1,java,FRAME_OTHER,100,100\n");
        writer.finish(2);
        writer.run();
        assertTrue(
                Files.readString(output.resolve("STATUS.txt")).contains("valid-cpu-sample=false"));
    }

    @Test
    void workCountersAreNotReportedAsDurations() throws Exception {
        var writer = new ProfileReport(output, "test fixture", 100);
        writer.offer(
                "", "99,5,old,3,108\n100,5,entity.format.entity,400,14400\n100,0,pack,100,80\n");
        writer.finish();
        writer.run();
        assertEquals(
                "frame,stage,count,bytes\n100,entity.format.entity,400,14400\n",
                Files.readString(output.resolve("counters.csv")).replace("\r\n", "\n"));
        assertFalse(
                Files.readString(output.resolve("timings.csv")).contains("entity.format.entity"));
        assertFalse(
                Files.readString(output.resolve("summary.csv")).contains("entity.format.entity"));
    }

    @Test
    void multipleNativeCallsUseRecordedFrameDenominatorWithoutCountingWorkers() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        writer.offer(
                "",
                "1,java,FRAME_OTHER,10000000,10000000\n2,java,FRAME_OTHER,10000000,10000000\n"
                        + "1,0,pack,1000000,1000000\n1,0,pack,1000000,1000000\n"
                        + "1,0,pack,1000000,1000000\n0,1,worker,9000000,9000000\n");
        writer.finish();
        writer.run();
        var report = Files.readString(output.resolve("REPORT.md"));
        assertTrue(report.contains("| pack | 3.000 | 1.000 | 1.500 | n/a |"));
        assertTrue(report.contains("| worker | 9.000 | 9.000 | n/a | n/a |"));
    }

    @Test
    void writesRealPartitionAndKeepsWorkerAndGpuSeparate() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        writer.offer(
                "",
                "1,java,FRAME_OTHER,100,30\n1,java,ENTITIES,70,70\n0,1,chunk,500,500\n1,4,gpu,800,0\n");
        writer.finish();
        writer.run();
        String summary = Files.readString(output.resolve("summary.csv"));
        assertTrue(
                summary.contains(
                        "java,FRAME_OTHER,self,1,0.000030,0.000030,0.000030,0.000030,0.000030,30.000"));
        assertTrue(
                summary.contains(
                        "java,ENTITIES,self,1,0.000070,0.000070,0.000070,0.000070,0.000070,70.000"));
        assertTrue(
                summary.contains("1,chunk,self,1,0.000500,0.000500,0.000500,0.000500,0.000500,"));
    }

    @Test
    void fullWriterQueueDropsInsteadOfBlockingProducer() throws Exception {
        var writer = new ProfileReport(output, "test fixture");
        for (int i = 0; i < 300; i++) writer.offer("", "");
        writer.finish();
        writer.run();
        assertTrue(
                Files.readString(output.resolve("STATUS.txt"))
                        .contains("dropped-writer-batches=44"));
    }

    @Test
    void lateGpuCompletionFromPreviousCaptureIsOmitted() throws Exception {
        var writer = new ProfileReport(output, "test fixture", 100);
        writer.offer("", "99,4,old-gpu,800,0\n100,4,new-gpu,900,0\n");
        writer.finish();
        writer.run();
        var csv = Files.readString(output.resolve("timings.csv"));
        assertFalse(csv.contains("old-gpu"));
        assertTrue(csv.contains("new-gpu"));
    }
}
