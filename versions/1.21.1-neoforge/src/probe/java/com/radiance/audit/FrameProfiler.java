package com.radiance.audit;

import com.mojang.brigadier.arguments.IntegerArgumentType;
import com.radiance.client.proxy.vulkan.RendererProxy;
import java.lang.management.ManagementFactory;
import java.nio.file.Path;
import java.time.Instant;
import java.util.Locale;
import net.minecraft.client.Minecraft;
import net.minecraft.commands.Commands;
import net.minecraft.network.chat.Component;
import net.neoforged.neoforge.client.event.RegisterClientCommandsEvent;
import net.neoforged.neoforge.common.NeoForge;

/** Observer only: never changes graphics, focus, frame limit, worlds, or server state. */
public final class FrameProfiler {
    private static Path sourceWorkOutput;
    private static java.util.Map<String, Long> sourceWorkBefore = java.util.Map.of();
    private static final org.slf4j.Logger LOG = com.mojang.logging.LogUtils.getLogger();
    private static final java.lang.management.ThreadMXBean CPU =
            ManagementFactory.getThreadMXBean();
    private static volatile int pendingSeconds;
    private static volatile boolean stop;
    private static volatile boolean active;
    private static double worldProjectionY = Double.NaN;
    private static boolean nativeReady, autoStarted;
    private static long worldSince, deadline, frame, previousStart, captureFrames;
    private static int captureFrameLimit;
    private static long nextControlPoll;
    private static String previousControlId = "", pendingLabel = "client-command";
    private static boolean controlFailed;
    private static Thread owner;
    private static FrameTimings current;
    private static volatile ProfileReport report;
    private static ProfileMode mode = ProfileMode.TIMED, pendingMode = ProfileMode.TIMED;
    private static jdk.jfr.Recording recording;
    private static Path recordingOutput;
    private static long beginCost;
    private static FrameAttributionEvent frameEvent;

    private FrameProfiler() {}

    public static boolean requested() {
        return pendingSeconds > 0 || active;
    }

    public static boolean flowAuditEnabled() {
        return active && mode == ProfileMode.FLOW_AUDIT;
    }

    public static void worldProjection(float scaleY) {
        if (active) worldProjectionY = scaleY;
    }

    static long frameToken() {
        return frame;
    }

    public static boolean collecting() {
        return active && current != null && Thread.currentThread() == owner;
    }

    public static boolean timed() {
        return mode == ProfileMode.TIMED && collecting();
    }

    public static void blockEntityVisits(int count) {
        if (mode == ProfileMode.TIMED && collecting()) current.blockEntityVisits += count;
    }

    public static void rigidMatches(long count) {
        if (collecting()) current.rigidMatches = Math.max(0, current.rigidMatches) + count;
    }

    public static void blockEntityRest(long[] counters) {
        if (mode == ProfileMode.TIMED && collecting()) current.blockEntityRest = counters;
    }

    public static void blockEntitySelection(boolean reused) {
        if (mode != ProfileMode.TIMED || !collecting()) return;
        if (reused) current.blockEntityStable++;
        else current.blockEntityCapture++;
    }

    public static void entities(int count) {
        if (mode == ProfileMode.TIMED && collecting()) current.entities += count;
    }

    public static void persistentEntityMatch(Object source, boolean matches) {
        if (mode == ProfileMode.TIMED
                && collecting()
                && source instanceof net.minecraft.world.entity.Entity entity)
            current.persistentEntityMatches.merge(entity, matches, (a, b) -> a && b);
    }

    static boolean sourceWorkEnabled() {
        return !active || mode != ProfileMode.FRAME_ONLY;
    }

    public static void requestStop() {
        stop = true;
    }

    public static void register() {
        NeoForge.EVENT_BUS.addListener(FrameProfiler::commands);
    }

    private static void commands(RegisterClientCommandsEvent event) {
        event.getDispatcher()
                .register(
                        Commands.literal("radianceaudit")
                                .then(
                                        Commands.literal("profile")
                                                .then(
                                                        Commands.literal("start")
                                                                .executes(c -> request(30))
                                                                .then(
                                                                        Commands.argument(
                                                                                        "seconds",
                                                                                        IntegerArgumentType
                                                                                                .integer(
                                                                                                        1,
                                                                                                        120))
                                                                                .executes(
                                                                                        c ->
                                                                                                request(
                                                                                                        IntegerArgumentType
                                                                                                                .getInteger(
                                                                                                                        c,
                                                                                                                        "seconds")))))
                                                .then(
                                                        Commands.literal("stop")
                                                                .executes(
                                                                        c -> {
                                                                            stop = true;
                                                                            return 1;
                                                                        }))));
    }

    private static int request(int seconds) {
        return request(seconds, "client-command");
    }

    public static int request(int seconds, String label) {
        return request(
                seconds,
                label,
                ProfileMode.valueOf(
                        System.getProperty("radiance.audit.defaultProfileMode", "TIMED")));
    }

    static int request(int seconds, String label, ProfileMode selected) {
        if (active || pendingSeconds != 0) return 0;
        pendingLabel = label;
        pendingMode = selected;
        pendingSeconds = seconds;
        Minecraft.getInstance()
                .gui
                .getChat()
                .addMessage(
                        Component.literal(
                                "Radiance Audit: profiling " + seconds + " s; scene=" + label));
        return 1;
    }

    public static boolean beginFrame() {
        long observerStart = System.nanoTime();
        Minecraft mc = Minecraft.getInstance();
        pollControl(mc);
        int auto = Integer.getInteger("radiance.audit.profileSeconds", 0);
        if (auto > 0 && !autoStarted && mc.level != null) {
            if (worldSince == 0) worldSince = System.nanoTime();
            if (System.nanoTime() - worldSince
                    > Long.getLong("radiance.audit.profileDelaySeconds", 10L) * 1_000_000_000L) {
                autoStarted = true;
                pendingSeconds = Math.clamp(auto, 1, 120);
            }
        }
        if (!active && pendingSeconds > 0) {
            captureFrameLimit = Integer.getInteger("radiance.audit.profileMaxFrames", 20000);
            if (captureFrameLimit < 1 || captureFrameLimit > 100000)
                throw new IllegalArgumentException(
                        "Profile raw frame limit must be within 1..100000");
            mode = pendingMode;
            FlowProfileCounters.reset();
            worldProjectionY = Double.NaN;
            nativeReady = NativeDiagnostics.attachProfiler();
            if (!nativeReady && mode.nativeFlags != 0)
                throw new IllegalStateException("Matching native profile ABI 2 is required");
            if (nativeReady)
                NativeDiagnostics
                        .drainProfile(); // Previous capture tail cannot contaminate this one.
            Path output =
                    profileDirectory(mc)
                            .resolve(
                                    Instant.now().toString().replace(':', '-')
                                            + "-pid"
                                            + ProcessHandle.current().pid());
            report =
                    new ProfileReport(
                            output,
                            "time="
                                    + Instant.now()
                                    + "\npid="
                                    + ProcessHandle.current().pid()
                                    + "\nnative-profile="
                                    + nativeReady
                                    + "\njava="
                                    + System.getProperty("java.version")
                                    + "\nscene="
                                    + pendingLabel
                                    + "\nprofile-mode="
                                    + mode
                                    + "\ntimed-breakdown-launch="
                                    + !"FRAME_ONLY"
                                            .equals(
                                                    System.getProperty(
                                                            "radiance.audit.defaultProfileMode",
                                                            "TIMED"))
                                    + "\nnative-profile-abi=2\nnative-profile-flags="
                                    + mode.nativeFlags
                                    + "\nresource-census="
                                    + (mode == ProfileMode.CONTENT_AUDIT)
                                    + "\ncontent-audit="
                                    + (mode == ProfileMode.CONTENT_AUDIT)
                                    + "\nflow-audit="
                                    + (mode == ProfileMode.FLOW_AUDIT)
                                    + "\nFLOW_AUDIT compares actual per-context table records; diagnostic.table-delta is its CPU cost. No residency census. Domain 6 is lifecycle latency, not CPU execution time. Chunk counts are interval observations; exclude the first frame when comparing rates.\n"
                                    + "\nproducer-census="
                                    + (mode.producers
                                            || Boolean.getBoolean("radiance.audit.producerCensus"))
                                    + "\nallocation-tag-audit="
                                    + Boolean.getBoolean("radiance.audit.nativeAllocations")
                                    + "\nexplicit-native-census-env="
                                    + System.getenv("RADIANCE_CHUNK_CENSUS")
                                    + "\nthread-cpu-clock=ThreadMXBean; nanosecond units do not imply nanosecond resolution. Inspect observed positive quantum in STATUS.txt; never infer per-frame CPU waits from quantized individual samples.\n"
                                    + "FRAME_ONLY retains the same probe, basic telemetry, fault capture and frame writer, but disables nested profile timers, native profile samples and additional profile GPU ranges. Product/base queries remain unchanged. It is an overhead control, not a probe-free product baseline.\n"
                                    + "\nframe-scene-columns="
                                    + SceneProfileState.HEADER
                                    + "\nscene-at-request="
                                    + sceneState(mc).csv()
                                    + "\nScene fields observe Java camera/world state; not GPU uniform readback.\n"
                                    + "\nCPU=self time partitions runTick wall time, including waits; not CPU utilization.\n"
                                    + "Native domain 0=render-owner, 1=worker/no-owner; nested self durations. GPU 2=command buffers, 3=world modules, 4=whole frame; these overlap, NEVER add them to CPU or each other.\n"
                                    + "GPU timestamps are completion intervals on the main queue, exclude separate chunk queues and SDK internal FG work. Command-buffer, module and pt-pass ranges overlap; never sum them. No new idle/wait. Missing/unavailable/partial-readback GPU frames are omitted, not zero.\n"
                                    + "Java per-frame distributions include zeros. Native/GPU quantiles are per invocation, capped at first 20000 samples; raw rows retained.\n"
                                    + "Frame token correlates Java/native submission; clocks are not subtracted across JNI. SDK rates are not display measurements.\n"
                                    + "No per-vertex probes. Entity capture includes model dispatch, CPU vertex generation and material work; marshal is separately nested. Background work overlaps rendering.\n",
                            frame + 1);
            sourceWorkOutput = output.resolve("source-work.json");
            sourceWorkBefore = RadianceAuditAdapter.sourceWork();
            ProducerCensus.start(output, mode.producers);
            InstanceInputCensus.start(output);
            if (mode == ProfileMode.CPU_SAMPLES || mode == ProfileMode.JFR_ONLY) {
                try {
                    recording =
                            new jdk.jfr.Recording(
                                    jdk.jfr.Configuration.getConfiguration("profile"));
                    recording.setName("Radiance CPU attribution");
                    recording.setMaxSize(32L * 1024 * 1024);
                    recording
                            .enable("jdk.ExecutionSample")
                            .withPeriod(java.time.Duration.ofMillis(5));
                    recording
                            .enable("jdk.NativeMethodSample")
                            .withPeriod(java.time.Duration.ofMillis(5));
                    recording
                            .enable(FrameAttributionEvent.class)
                            .withThreshold(java.time.Duration.ZERO);
                    for (var name :
                            java.util.List.of(
                                    "jdk.ClassLoad",
                                    "jdk.ClassDefine",
                                    "jdk.Compilation",
                                    "jdk.SafepointBegin",
                                    "jdk.SafepointStateSynchronization",
                                    "jdk.ExecuteVMOperation",
                                    "jdk.JavaMonitorEnter",
                                    "jdk.ThreadPark"))
                        recording.enable(name).withThreshold(java.time.Duration.ofMillis(2));
                    recording
                            .enable("jdk.ThreadCPULoad")
                            .withPeriod(java.time.Duration.ofSeconds(1));
                    recordingOutput = output.resolve("cpu-samples.jfr");
                    recording.start();
                } catch (java.io.IOException | java.text.ParseException error) {
                    throw new IllegalStateException(
                            "Cannot start explicitly requested CPU samples", error);
                }
            }
            Thread writer = new Thread(report, "Radiance Audit profile writer");
            writer.setDaemon(true);
            writer.start();
            deadline = System.nanoTime() + pendingSeconds * 1_000_000_000L;
            pendingSeconds = 0;
            stop = false;
            captureFrames = 0;
            previousStart = 0;
            active = true;
            owner = Thread.currentThread();
            LOG.info("[Radiance Audit/profile] Started: native={} output={}", nativeReady, output);
        }
        if (!active) return false;
        if (stop || System.nanoTime() >= deadline || captureFrames >= captureFrameLimit) {
            finish();
            return false;
        }
        ++frame;
        if (recording != null) {
            frameEvent = new FrameAttributionEvent();
            frameEvent.frameToken = frame;
            frameEvent.mode = mode.name();
            frameEvent.begin();
        }
        worldProjectionY = Double.NaN;
        ++captureFrames;
        ProducerCensus.frame();
        if (nativeReady) NativeDiagnostics.profileFrame(frame, mode.nativeFlags);
        current = new FrameTimings(System::nanoTime, mode.stages);
        beginCost = System.nanoTime() - observerStart;
        return true;
    }

    private static Path profileDirectory(Minecraft mc) {
        String result = System.getProperty("validation.result", "");
        if (Boolean.getBoolean("radiance.audit.profileControl") && !result.isBlank())
            return Path.of(result).toAbsolutePath().resolve("profiles");
        return mc.gameDirectory.toPath().toAbsolutePath().resolve("radiance-audit/profiles");
    }

    private static SceneProfileState sceneState(Minecraft mc) {
        if (mc.level == null) return SceneProfileState.absent();
        var camera = mc.gameRenderer.getMainCamera();
        var position = camera.getPosition();
        float partial = mc.getTimer().getGameTimeDeltaPartialTick(true);
        return new SceneProfileState(
                mc.level.dimension().location().toString(),
                position.x,
                position.y,
                position.z,
                camera.getYRot(),
                camera.getXRot(),
                mc.player == null ? Double.NaN : mc.player.getEyePosition(partial).y,
                mc.level.getLevelData().getHorizonHeight(mc.level),
                mc.level.getMinBuildHeight(),
                mc.level.getMaxBuildHeight(),
                mc.level.getGameTime(),
                mc.level.getDayTime(),
                mc.level.getRainLevel(partial),
                mc.level.getThunderLevel(partial),
                Math.toDegrees(2 * Math.atan(1 / Math.abs(worldProjectionY))));
    }

    private static void pollControl(Minecraft mc) {
        if (!Boolean.getBoolean("radiance.audit.profileControl")
                || active
                || pendingSeconds != 0
                || mc.level == null) return;
        String result = System.getProperty("validation.result", "");
        if (result.isBlank()) return;
        long now = System.nanoTime();
        if (now < nextControlPoll) return;
        nextControlPoll = now + 1_000_000_000L;
        try {
            var capture =
                    ProfileCaptureControl.read(
                            Path.of(result).resolve("profile-request.properties"),
                            previousControlId,
                            ManagementFactory.getRuntimeMXBean().getStartTime());
            if (capture != null) {
                previousControlId = capture.id();
                request(capture.seconds(), capture.label());
                LOG.info("[Radiance Audit/profile] Local request {}", capture);
            }
            controlFailed = false;
        } catch (java.io.IOException invalid) {
            if (!controlFailed)
                LOG.warn("Invalid local profile request; rendering unchanged", invalid);
            controlFailed = true;
        }
    }

    public static FrameTimings.Span span(FrameTimings.Stage stage) {
        return active && mode.captures(stage) && Thread.currentThread() == owner && current != null
                ? current.enter(stage)
                : null;
    }

    public static void generatedPbr(com.mojang.blaze3d.vertex.MeshData mesh) {
        if (!active
                || mode != ProfileMode.TIMED
                || current == null
                || Thread.currentThread() != owner
                || mesh == null) return;
        var draw = mesh.drawState();
        current.generatedPbrVertices += draw.vertexCount();
        current.generatedPbrBytes += (long) draw.vertexCount() * draw.format().getVertexSize();
    }

    public static void optionalSourceLookup() {
        if (active
                && mode == ProfileMode.TIMED
                && current != null
                && Thread.currentThread() == owner) current.optionalSourceLookups++;
    }

    public static WorkerSample workerStart() {
        return active ? new WorkerSample(report, System.nanoTime()) : null;
    }

    public static final class WorkerSample implements AutoCloseable {
        private final ProfileReport sink;
        private final long start;

        private WorkerSample(ProfileReport sink, long start) {
            this.sink = sink;
            this.start = start;
        }

        @Override
        public void close() {
            if (active && sink != null && sink == report) {
                long elapsed = System.nanoTime() - start;
                sink.offer("", "0,java-worker,CHUNK_COMPILE," + elapsed + "," + elapsed + "\n");
            }
        }
    }

    public static long cpuTime() {
        return CPU.isCurrentThreadCpuTimeSupported() && CPU.isThreadCpuTimeEnabled()
                ? CPU.getCurrentThreadCpuTime()
                : -1;
    }

    public static void lightQueue(int before, int after) {
        if (!collecting() || !mode.stages) return;
        current.lightQueueBefore = Math.max(current.lightQueueBefore, before);
        current.lightQueueAfter = after;
        current.lightQueueDrained += Math.max(0, before - after);
    }

    public static void lightWork(FrameTimings.Stage stage, long count) {
        if (!collecting() || !mode.stages) return;
        switch (stage) {
            case LIGHT_PACKET_APPLY -> current.lightPackets += count;
            case LIGHT_CHUNK_ENABLE -> current.lightChunks += count;
            case LIGHT_SECTION_NOTIFY -> current.lightNotifies += count;
            case LIGHT_PROPAGATION -> current.lightPropagationNodes += count;
            default -> throw new IllegalArgumentException("Not a light work stage");
        }
    }

    public static void endFrame(long start, long cpuStart, boolean failed) {
        long end = System.nanoTime(), cpuEnd = cpuTime();
        if (frameEvent != null) {
            frameEvent.end();
            frameEvent.measuredWallNs = end - start;
            frameEvent.renderThreadCpuNs = cpuStart < 0 || cpuEnd < 0 ? -1 : cpuEnd - cpuStart;
            frameEvent.commit();
            frameEvent = null;
        }
        long startEpochMillis = System.currentTimeMillis() - (end - start) / 1_000_000L;
        var timings = current;
        current = null;
        if (timings == null || report == null) return;
        if (nativeReady) NativeDiagnostics.profileFrame(0, mode.nativeFlags);
        StringBuilder rows = new StringBuilder();
        for (var stage : FrameTimings.Stage.values()) {
            if (!mode.captures(stage)) continue;
            rows.append(frame)
                    .append(",java,")
                    .append(stage)
                    .append(',')
                    .append(timings.inclusive[stage.ordinal()])
                    .append(',')
                    .append(timings.self[stage.ordinal()])
                    .append('\n');
        }
        if (nativeReady) {
            String values = NativeDiagnostics.drainProfile();
            if (values != null) rows.append(values);
        }
        if (flowAuditEnabled()) FlowProfileCounters.drain(rows, frame);
        if (timings.rigidMatches >= 0)
            rows.append(frame)
                    .append(",5,java.rigid.match-evaluations,")
                    .append(timings.rigidMatches)
                    .append(",0\n");
        if (mode.stages) {
            String[] labels = {
                "queue-before",
                "queue-after",
                "queue-drained",
                "packets",
                "chunks-enabled",
                "section-notifications",
                "propagation-nodes"
            };
            long[] counts = {
                timings.lightQueueBefore,
                timings.lightQueueAfter,
                timings.lightQueueDrained,
                timings.lightPackets,
                timings.lightChunks,
                timings.lightNotifies,
                timings.lightPropagationNodes
            };
            for (int i = 0; i < labels.length; i++)
                rows.append(frame)
                        .append(",5,java.light.")
                        .append(labels[i])
                        .append(',')
                        .append(counts[i])
                        .append(",0\n");
        }
        if (mode == ProfileMode.TIMED)
            rows.append(frame)
                    .append(",5,java.pbr.generated,")
                    .append(timings.generatedPbrVertices)
                    .append(',')
                    .append(timings.generatedPbrBytes)
                    .append('\n');
        if (mode == ProfileMode.TIMED)
            rows.append(frame)
                    .append(",5,java.optional-source.class-lookups,")
                    .append(timings.optionalSourceLookups)
                    .append(",0\n");
        if (mode == ProfileMode.TIMED) {
            TimedFrameDiagnostics.append(rows, frame);
            rows.append(frame)
                    .append(",5,java.block-entity.visits,")
                    .append(timings.blockEntityVisits)
                    .append(",0\n");
            if (timings.blockEntityRest != null) {
                String[] rest = {
                    "sections",
                    "resting-sections",
                    "resting-instances",
                    "skipped-members",
                    "polls-passed-total",
                    "polls-failed-total",
                    "event-wakes-total",
                    "retains-total",
                    "releases-total"
                };
                for (int i = 0; i < rest.length; i++)
                    rows.append(frame)
                            .append(",5,java.block-entity.rest.")
                            .append(rest[i])
                            .append(',')
                            .append(timings.blockEntityRest[i])
                            .append(",0\n");
            }
            rows.append(frame)
                    .append(",5,java.block-entity.stable,")
                    .append(timings.blockEntityStable)
                    .append(",0\n");
            rows.append(frame)
                    .append(",5,java.block-entity.capture,")
                    .append(timings.blockEntityCapture)
                    .append(",0\n");
            rows.append(frame)
                    .append(",5,java.entity.visits,")
                    .append(timings.entities)
                    .append(",0\n");
            int unchanged = 0;
            for (boolean matches : timings.persistentEntityMatches.values())
                if (matches) unchanged++;
            rows.append(frame)
                    .append(",5,java.entity.persistent-matches,")
                    .append(unchanged)
                    .append(',')
                    .append(timings.persistentEntityMatches.size())
                    .append('\n');
        }
        var mc = Minecraft.getInstance();
        long rates = failed ? 0 : RendererProxy.presentationRates();
        String frameRow =
                String.format(
                        Locale.ROOT,
                        "%d,%d,%d,%d,%s,%s,%s,%d,%d,%d,%d,%d,%s,%s,%d%n",
                        frame,
                        end - start,
                        cpuStart < 0 || cpuEnd < 0 ? -1 : cpuEnd - cpuStart,
                        previousStart == 0 ? -1 : start - previousStart,
                        mc.level != null,
                        mc.isWindowActive(),
                        mc.screen == null ? "none" : mc.screen.getClass().getSimpleName(),
                        mc.getWindow().getWidth(),
                        mc.getWindow().getHeight(),
                        mc.options.renderDistance().get(),
                        rates >>> 32,
                        rates & 0xffffffffL,
                        failed,
                        sceneState(mc).csv(),
                        startEpochMillis);
        previousStart = start;
        rows.append(frame)
                .append(",observer,begin-frame,")
                .append(beginCost)
                .append(',')
                .append(beginCost)
                .append('\n');
        long endCost = System.nanoTime() - end;
        rows.append(frame)
                .append(",observer,end-frame-before-offer,")
                .append(endCost)
                .append(',')
                .append(endCost)
                .append('\n');
        report.offer(frameRow, rows.toString());
        if (failed) finish();
    }

    public static void finish() {
        InstanceInputCensus.finish();
        if (!active) return;
        active = false;
        current = null;
        try {
            var counts = new java.util.TreeMap<>(RadianceAuditAdapter.sourceWork());
            sourceWorkBefore.forEach(
                    (key, value) -> counts.computeIfPresent(key, (k, total) -> total - value));
            java.nio.file.Files.writeString(
                    sourceWorkOutput,
                    new com.google.gson.Gson()
                                    .toJson(
                                            java.util.Map.of(
                                                    "enabled",
                                                    mode != ProfileMode.FRAME_ONLY,
                                                    "counts",
                                                    counts,
                                                    "frames",
                                                    captureFrames,
                                                    "scope",
                                                    "Profile window, all source consumers on the render thread"))
                            + "\n");
        } catch (java.io.IOException failure) {
            LOG.error("Cannot retain source work counters", failure);
        }
        ProducerCensus.finish();
        if (nativeReady) {
            NativeDiagnostics.profileFrame(0, 0);
            String tail = NativeDiagnostics.drainProfile();
            if (tail != null) report.offer("", tail);
        }
        report.finish(captureFrames);
        report = null;
        if (recording != null) {
            try (var completed = recording) {
                completed.stop();
                java.nio.file.Files.createDirectories(recordingOutput.getParent());
                completed.dump(recordingOutput);
            } catch (java.io.IOException failure) {
                LOG.error("CPU sample recording failed; not a valid JFR capture", failure);
            } finally {
                recording = null;
            }
        }
        LOG.info(
                "[Radiance Audit/profile] Capture stopped after {} frames; in-flight GPU tail may be absent",
                captureFrames);
    }
}
