package com.radiance.audit;

import com.radiance.client.gui.TranslucencySettingsScreen;
import com.radiance.client.option.Options;
import com.radiance.client.pipeline.Pipeline;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Properties;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.components.Button;
import net.minecraft.core.BlockPos;

/** Owned FSR3 rebuild stress; real GUI callbacks overlap a changing multi-section fixture. */
final class RebuildStressProbe {
    private static final int CYCLES = 9;
    private static final String[] MODES = {"blend", "layered", "stochastic"};
    private static final List<Map<String, Object>> observations = new ArrayList<>();
    private static CompletableFuture<?> edit;
    private static TranslucencySettingsScreen screen;
    private static int cycle;
    private static long settle, nextSample, submitted, busyApplies;
    private static boolean applied;

    static boolean poll(Minecraft client, long now, Map<String, Object> result) throws Exception {
        if (now >= nextSample) {
            var state = nativeState();
            submitted += Long.parseLong(state.getProperty("batch_submit_count", "0"));
            nextSample = now + 200_000_000L;
        }
        if (cycle == CYCLES) {
            require(submitted > 0 && busyApplies > 0, "No active chunk work overlapped Apply");
            result.put(
                    "rebuildStress",
                    Map.of(
                            "cycles",
                            observations,
                            "submittedBatches",
                            submitted,
                            "busyApplies",
                            busyApplies));
            return true;
        }
        if (edit == null) {
            require(!Options.dlssFrameGeneration, "Frame generation must remain disabled");
            var server = client.getSingleplayerServer();
            require(server != null, "Owned integrated server required");
            boolean filled = (cycle & 1) == 0;
            edit =
                    server.submit(
                            () ->
                                    server.getCommands()
                                            .performPrefixedCommand(
                                                    server.createCommandSourceStack()
                                                            .withPermission(4),
                                                    "fill -48 70 -80 48 70 -16 "
                                                            + (filled ? "stone" : "air")));
            settle = now;
            return false;
        }
        if (!edit.isDone()) return false;
        edit.join();
        boolean expectedBlock = (cycle & 1) == 0;
        if (client.level.getBlockState(new BlockPos(0, 70, -32)).isAir() == expectedBlock)
            return false;
        if (!applied) {
            var state = nativeState();
            submitted += Long.parseLong(state.getProperty("batch_submit_count", "0"));
            boolean busy = false;
            for (String key :
                    List.of(
                            "queued_builds",
                            "pending_batch_builds",
                            "active_gpu_batches",
                            "build_input_count"))
                busy |= Long.parseLong(state.getProperty(key, "0")) > 0;
            if (!busy && now - settle < 2_000_000_000L) return false;
            if (busy) busyApplies++;
            boolean vsync = (cycle & 1) == 0;
            client.options.enableVsync().set(vsync);
            client.options.save();
            screen = new TranslucencySettingsScreen(null);
            client.setScreen(screen);
            String mode = MODES[cycle % MODES.length];
            for (int i = 0; i < 3 && !selected("selected").endsWith("." + mode); i++)
                buttons().getFirst().onPress();
            require(selected("selected").endsWith("." + mode), "Coverage selection mismatch");
            require(selected("selectedGuides").endsWith(".true"), "Stress requires optical guides");
            var buttons = buttons();
            require(buttons.get(buttons.size() - 2).active, "Apply did not become active");
            buttons.get(buttons.size() - 2).onPress();
            applied = true;
            observations.add(
                    Map.of(
                            "cycle",
                            cycle,
                            "coverage",
                            mode,
                            "vsync",
                            vsync,
                            "busyBeforeApply",
                            busy,
                            "nativeBeforeApply",
                            state));
            return false;
        }
        require(!field("failed").getBoolean(screen), "GUI Apply failed");
        if (client.screen == screen || Pipeline.isNativeRebuildActive()) {
            settle = now;
            return false;
        }
        if (now - settle < 500_000_000L) return false;
        require(client.options.enableVsync().get() == Options.vsync, "VSync mirror mismatch");
        cycle++;
        edit = null;
        applied = false;
        return false;
    }

    private static Properties nativeState() throws ReflectiveOperationException {
        var snapshot = new Properties();
        BenchmarkChunkState.capture(snapshot);
        var result = new Properties();
        for (String entry : snapshot.getProperty("chunk.native").split(";")) {
            var fields = entry.trim().split("=", 2);
            if (fields.length == 2) result.setProperty(fields[0], fields[1]);
        }
        return result;
    }

    private static List<Button> buttons() {
        return screen.children().stream()
                .filter(Button.class::isInstance)
                .map(Button.class::cast)
                .toList();
    }

    private static java.lang.reflect.Field field(String name) throws NoSuchFieldException {
        var field = TranslucencySettingsScreen.class.getDeclaredField(name);
        field.setAccessible(true);
        return field;
    }

    private static String selected(String name) throws ReflectiveOperationException {
        return (String) field(name).get(screen);
    }

    private static void require(boolean condition, String message) {
        if (!condition) throw new IllegalStateException(message);
    }
}
