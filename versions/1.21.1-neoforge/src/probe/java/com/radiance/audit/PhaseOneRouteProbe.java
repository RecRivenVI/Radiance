package com.radiance.audit;

import com.google.gson.Gson;
import com.google.gson.JsonObject;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Properties;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.ChatScreen;
import net.minecraft.client.gui.screens.TitleScreen;
import net.neoforged.neoforge.common.NeoForge;
import net.neoforged.neoforge.event.tick.ServerTickEvent;

/** Owned continuous 20 Hz camera routes; never sends host input or changes loading-chain stages. */
final class PhaseOneRouteProbe {
    private static final String ROUTE = System.getProperty("radiance.audit.phaseOneRoute", "");
    private static final String DEBUG_LINES =
            System.getProperty("radiance.audit.phaseOneDebugLines", "off");
    private static final org.slf4j.Logger LOG = com.mojang.logging.LogUtils.getLogger();
    private static final Gson JSON = new Gson();
    private static int stage;
    private static long entered, warmupStarted, quietSince, nextSample, settleUntil, captureStart;
    private static double[][] points;
    private static double[] distances;
    private static double length;
    private static int seconds;
    private static String kind;
    private static ProfileMode mode;
    private static CompletableFuture<Void> positioning;
    private static volatile boolean flying;
    private static volatile int flightTick;
    private static UUID playerId;
    private static long captureRequested;
    private static boolean captureIssued;
    private static volatile boolean screenshotSaved;
    private static int motionScreenshots;
    private static final java.util.concurrent.atomic.AtomicInteger motionScreenshotsSaved =
            new java.util.concurrent.atomic.AtomicInteger();

    private PhaseOneRouteProbe() {}

    static boolean enabled() {
        return !ROUTE.isEmpty() && ExperimentAccess.permitted();
    }

    static void register() {
        if (enabled()) NeoForge.EVENT_BUS.addListener(PhaseOneRouteProbe::serverTick);
    }

    private static void serverTick(ServerTickEvent.Post event) {
        if (!flying) return;
        var player = event.getServer().getPlayerList().getPlayer(playerId);
        if (player == null) throw new IllegalStateException("Phase1 route player disconnected");
        int tick = ++flightTick;
        double distance = length * Math.min(tick, seconds * 20) / (seconds * 20.0);
        int segment = 0;
        while (segment + 2 < points.length && distance > distances[segment + 1]) segment++;
        double fraction =
                (distance - distances[segment]) / (distances[segment + 1] - distances[segment]);
        double[] a = points[segment], b = points[segment + 1];
        float yaw = (float) (a[3] + net.minecraft.util.Mth.wrapDegrees(b[3] - a[3]) * fraction);
        player.connection.teleport(
                a[0] + (b[0] - a[0]) * fraction,
                a[1] + (b[1] - a[1]) * fraction,
                a[2] + (b[2] - a[2]) * fraction,
                yaw,
                (float) (a[4] + (b[4] - a[4]) * fraction));
        if (tick >= seconds * 20) flying = false;
    }

    static void poll(Minecraft mc) {
        if (!enabled() || stage == 6) return;
        long now = System.nanoTime();
        try {
            if (entered == 0) entered = now;
            if (now - entered > 540_000_000_000L)
                throw new IllegalStateException("Phase1 route exceeded bounded540s");
            if (stage == 0 && mc.screen instanceof TitleScreen && mc.getOverlay() == null) {
                if (!Files.isRegularFile(
                        mc.gameDirectory.toPath().resolve(".radiance-takeover-stages")))
                    throw new IllegalStateException("Owned phase1 fixture required");
                if (!CityFrameComparisonProbe.viewportReady(mc, now)) return;
                var routes =
                        JSON.fromJson(
                                Files.readString(
                                        mc.gameDirectory.toPath().resolve("phase1-routes.json")),
                                JsonObject.class);
                var config = routes.getAsJsonObject(ROUTE);
                kind = config.get("kind").getAsString();
                seconds = config.get("seconds").getAsInt();
                mode = ProfileMode.valueOf(System.getProperty("radiance.audit.defaultProfileMode"));
                points = JSON.fromJson(config.get("points"), double[][].class);
                distances = new double[points.length];
                for (int i = 1; i < points.length; i++) {
                    double sum = 0;
                    for (int c = 0; c < 3; c++) sum += Math.pow(points[i][c] - points[i - 1][c], 2);
                    distances[i] = distances[i - 1] + Math.sqrt(sum);
                }
                length = distances[distances.length - 1];
                mc.options.fov().set(config.get("fov").getAsInt());
                stage = 1;
                mc.createWorldOpenFlows()
                        .openWorld("Newport City", () -> mc.setScreen(new TitleScreen()));
                return;
            }
            if (mc.level == null || mc.player == null) return;
            if (stage == 1) {
                var server = mc.getSingleplayerServer();
                if (server == null) throw new IllegalStateException("Integrated server required");
                switch (DEBUG_LINES) {
                    case "off" -> {}
                    case "hitboxes" -> mc.getEntityRenderDispatcher().setRenderHitBoxes(true);
                    case "borders" -> mc.debugRenderer.switchRenderChunkborder();
                    default ->
                            throw new IllegalArgumentException(
                                    "Unknown debug lines: " + DEBUG_LINES);
                }
                playerId = mc.player.getUUID();
                positioning =
                        server.submit(
                                () -> {
                                    var p = server.getPlayerList().getPlayer(playerId);
                                    server.getCommands()
                                            .performPrefixedCommand(
                                                    p.createCommandSourceStack().withPermission(4),
                                                    "gamemode spectator @s");
                                    p.connection.teleport(
                                            points[0][0],
                                            points[0][1],
                                            points[0][2],
                                            (float) points[0][3],
                                            (float) points[0][4]);
                                });
                mc.setScreen(new ChatScreen(""));
                stage = 2;
                LOG.info(
                        "P1_CLOSE world-ready route={} length={} speed={} mode={}",
                        ROUTE,
                        length,
                        length / seconds,
                        mode);
            }
            if (stage == 2) {
                if (!positioning.isDone()) return;
                positioning.join();
                if (mc.player.position().distanceToSqr(points[0][0], points[0][1], points[0][2])
                        > .01) return;
                // Title-screen pipeline creation and world opening are outside route warmup.
                if (warmupStarted == 0) warmupStarted = now;
                if (now < nextSample) return;
                nextSample = now + 1_000_000_000L;
                var state = new Properties();
                BenchmarkChunkState.capture(state);
                boolean quiet =
                        CityFrameComparisonProbe.quiet(state)
                                && BenchmarkChunkState.noNativeWork(state);
                if (!quiet) quietSince = 0;
                else if (quietSince == 0) quietSince = now;
                record(mc, now, quiet ? "warmup-quiet" : "warmup-loading", state);
                boolean stable = quietSince != 0 && now - quietSince >= 10_000_000_000L;
                if (!stable && now - warmupStarted < 120_000_000_000L) return;
                if (kind.equals("glass") && !stable)
                    throw new IllegalStateException(
                            "Glass closeup did not become quiet before120s");
                record(mc, now, stable ? "warmup-stable" : "warmup-bounded", state);
                if (Boolean.getBoolean("radiance.audit.phaseOneMotionScreenshots")) {
                    mc.gui.getChat().clearMessages(false);
                    mc.setScreen(null);
                }
                EffectiveRenderSettings.checkpoint(mc, "phase1-before-profile");
                if (FrameProfiler.request(kind.equals("flight") ? 120 : seconds, ROUTE, mode) != 1)
                    throw new IllegalStateException("Another profile active");
                stage = 3;
                return;
            }
            if (stage == 3 && FrameProfiler.collecting()) {
                captureStart = now;
                if (kind.equals("flight")) flying = true;
                record(mc, now, "route-start", null);
                stage = 4;
            }
            if (stage == 4) {
                if (Boolean.getBoolean("radiance.audit.phaseOneMotionScreenshots")
                        && motionScreenshots < 8
                        && flightTick >= 160 + motionScreenshots * 2) {
                    String name = "phase1-motion-" + (++motionScreenshots) + ".png";
                    record(mc, now, name, null);
                    net.minecraft.client.Screenshot.grab(
                            mc.gameDirectory,
                            name,
                            mc.getMainRenderTarget(),
                            message -> {
                                LOG.info("P1_CLOSE motion screenshot {}", message.getString());
                                motionScreenshotsSaved.incrementAndGet();
                            });
                }
                if (kind.equals("flight")
                        && flightTick >= seconds * 20
                        && FrameProfiler.requested()) FrameProfiler.requestStop();
                if (mode == ProfileMode.TIMED && now >= nextSample) {
                    nextSample = now + 1_000_000_000L;
                    var state = new Properties();
                    BenchmarkChunkState.capture(state);
                    record(mc, now, "sampling", state);
                }
                if (FrameProfiler.requested()) return;
                flying = false;
                if (kind.equals("flight") && flightTick < seconds * 20)
                    throw new IllegalStateException("Flight did not complete before profile limit");
                record(mc, now, "route-end", null);
                CityFrameComparisonProbe.writeSourceObservations();
                EffectiveRenderSettings.checkpoint(mc, "phase1-after-profile");
                settleUntil = now + 5_000_000_000L;
                stage = 5;
            }
            if (stage == 5 && now >= settleUntil) {
                if (Boolean.getBoolean("radiance.audit.phaseOneMotionScreenshots")
                        && (motionScreenshots != 8 || motionScreenshotsSaved.get() != 8))
                    throw new IllegalStateException("RR motion screenshot burst did not finish");
                if (Boolean.getBoolean("radiance.audit.phaseOneScreenshot")) {
                    if (captureRequested == 0) {
                        mc.gui.getChat().clearMessages(false);
                        mc.setScreen(null);
                        captureRequested = now;
                        return;
                    }
                    if (now - captureRequested < 2_000_000_000L) return;
                    String name = "phase1-" + ROUTE + ".png";
                    if (!captureIssued) {
                        net.minecraft.client.Screenshot.grab(
                                mc.gameDirectory,
                                name,
                                mc.getMainRenderTarget(),
                                message -> {
                                    LOG.info("P1_CLOSE screenshot {}", message.getString());
                                    screenshotSaved = true;
                                });
                        captureIssued = true;
                        return;
                    }
                    if (!screenshotSaved
                            || !Files.isRegularFile(
                                    mc.gameDirectory
                                            .toPath()
                                            .resolve("screenshots")
                                            .resolve(name))) {
                        if (now - captureRequested > 60_000_000_000L)
                            throw new IllegalStateException(
                                    "Post-profile RGB8 screenshot did not finish");
                        return;
                    }
                } else if (Boolean.getBoolean("radiance.audit.capture")) {
                    if (captureRequested == 0) {
                        mc.gui.getChat().clearMessages(false);
                        mc.setScreen(null);
                        captureRequested = now;
                        return;
                    }
                    if (now - captureRequested < 2_000_000_000L) return;
                    if (!captureIssued) {
                        Files.writeString(
                                mc.gameDirectory
                                        .toPath()
                                        .resolve("radiance-display-capture.request"),
                                ROUTE + "\n");
                        captureIssued = true;
                        return;
                    }
                    Path captures = mc.gameDirectory.toPath().resolve("radiance-display-captures");
                    boolean complete = false;
                    if (Files.isDirectory(captures)) {
                        try (var files = Files.walk(captures)) {
                            for (var p :
                                    files.filter(
                                                    p ->
                                                            p.getFileName()
                                                                    .toString()
                                                                    .equals("status.txt"))
                                            .toList())
                                complete |= Files.readString(p).strip().equals("COMPLETE");
                        }
                    }
                    if (!complete) {
                        if (now - captureRequested > 60_000_000_000L)
                            throw new IllegalStateException(
                                    "Post-profile display capture did not retire");
                        return;
                    }
                }
                try (var dirs =
                        Files.list(Path.of(System.getProperty("validation.result"), "profiles"))) {
                    if (!dirs.filter(Files::isDirectory)
                            .allMatch(p -> Files.isRegularFile(p.resolve("STATUS.txt")))) return;
                }
                stage = 6;
                LOG.info(
                        "P1_CLOSE normal-stop route={} ticks={} elapsed={}",
                        ROUTE,
                        flightTick,
                        (now - captureStart) / 1e9);
                mc.stop();
            }
        } catch (Exception | LinkageError failure) {
            flying = false;
            stage = 6;
            LOG.error("P1_CLOSE FAIL; stop without retry", failure);
            FrameProfiler.finish();
            mc.stop();
        }
    }

    private static void record(Minecraft mc, long now, String event, Properties state)
            throws java.io.IOException {
        var row = new java.util.LinkedHashMap<String, Object>();
        row.put("event", event);
        row.put("route", ROUTE);
        row.put("debug_lines", DEBUG_LINES);
        row.put("java_ns", now);
        row.put("epoch_ms", System.currentTimeMillis());
        row.put("frame", FrameProfiler.frameToken());
        row.put("flight_tick", flightTick);
        row.put(
                "position",
                java.util.List.of(mc.player.getX(), mc.player.getY(), mc.player.getZ()));
        if (state != null) row.put("state", state);
        Files.writeString(
                Path.of(System.getProperty("validation.result"), "phase1-route.jsonl"),
                JSON.toJson(row) + "\n",
                java.nio.file.StandardOpenOption.CREATE,
                java.nio.file.StandardOpenOption.APPEND);
    }
}
