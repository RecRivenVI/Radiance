package com.radiance.audit;

import com.radiance.client.RadianceClient;
import com.radiance.client.gui.TranslucencySettingsScreen;
import com.radiance.client.option.Options;
import com.radiance.client.pipeline.Pipeline;
import java.nio.file.Files;
import java.util.Base64;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.components.Button;
import net.minecraft.network.chat.Component;

/** Exercises real option callbacks and Apply in an owned packaged client, without desktop input. */
final class SettingsPersistenceProbe {
    private static final String ATTRIBUTE = "render_pipeline.module.ray_tracing.attribute.";
    private static final String SPLIT = "transparent_split_mode.stochastic";
    private static TranslucencySettingsScreen screen;
    private static int visibleFrames;
    private static boolean submitted;
    private static long settled;
    private static String mode;
    private static boolean guides, vsync, writing;

    static boolean poll(Minecraft client, long now, Map<String, Object> result) throws Exception {
        if (screen == null) {
            String[] request = System.getProperty("radiance.audit.worldMaterials134").split("-");
            writing = request[2].equals("write");
            mode = request[3];
            guides = Boolean.parseBoolean(request[4]);
            vsync = Boolean.parseBoolean(request[5]);
            if (writing) {
                client.options.enableVsync().set(vsync);
                client.options.save();
            }
            require(client.options.enableVsync().get() == vsync, "Vanilla VSync did not persist");
            require(Options.vsync == vsync, "Vulkan VSync mirror differs from Vanilla");
            screen = new TranslucencySettingsScreen(null);
            client.setScreen(screen);
            if (writing) {
                require(!applyButton(screen).active, "Fresh editor is dirty");
                choose(screen, "coverage_mode.blend");
                choose(screen, "transparent_split_mode.deterministic");
                choose(screen, "optical_guides.false");
                button(screen, Component.translatable("gui.back").getString()).onPress();
                require(client.screen == null, "Back did not close the editor");
                screen = new TranslucencySettingsScreen(null);
                client.setScreen(screen);
                checkActiveChoices();
                choose(screen, "transparent_split_mode.balanced");
                choose(screen, "coverage_mode.layered");
                choose(screen, "coverage_mode." + mode);
                choose(screen, "optical_guides." + guides);
                choose(screen, SPLIT);
                require(
                        applyButton(screen).active,
                        "Write case did not change an editable setting");
            } else {
                require(!applyButton(screen).active, "Cold restart left a pending edit");
            }
            expectSelected(screen, "coverage_mode." + mode);
            expectSelected(screen, "optical_guides." + guides);
            expectSelected(screen, SPLIT);
        }
        if (!submitted) {
            if (++visibleFrames < 8) return false;
            if ("1".equals(ExperimentAccess.getenv("RADIANCE_REGRESSION_SCREENSHOTS"))) {
                net.minecraft.client.Screenshot.grab(
                        client.gameDirectory,
                        "translucency.png",
                        client.getMainRenderTarget(),
                        message ->
                                com.mojang.logging.LogUtils.getLogger()
                                        .info("Settings screenshot: {}", message.getString()));
            }
            submitted = true;
            if (writing) apply(screen);
            else {
                screen.onClose();
                settled = now;
            }
            return false;
        }
        if (writing && settled == 0) {
            if (!finished(client, screen)) return false;
            settled = now;
        }
        if (now - settled < 5_000_000_000L) return false;
        require(
                Options.vsync == vsync && client.options.enableVsync().get() == vsync,
                "VSync changed after rebuild");
        Map<String, String> persisted = new LinkedHashMap<>();
        for (String name :
                List.of(
                        "options.txt",
                        "radiance/options.properties",
                        "radiance/pipeline.yaml",
                        "radiance/shaders/world/ray_tracing/default.zip.txt")) {
            var file = client.gameDirectory.toPath().resolve(name);
            persisted.put(name, Base64.getEncoder().encodeToString(Files.readAllBytes(file)));
        }
        require(
                Files.readAllLines(client.gameDirectory.toPath().resolve("options.txt"))
                        .contains("enableVsync:" + vsync),
                "Vanilla option was not saved");
        require(
                Files.readAllLines(RadianceClient.radianceDir.resolve("options.properties"))
                        .stream()
                        .noneMatch(line -> line.startsWith("vsync=")),
                "Duplicate VSync persistence remains");
        require(
                value("coverage_mode").equals(ATTRIBUTE + "coverage_mode." + mode),
                "Coverage mismatch");
        require(value("optical_guides").equals("render_pipeline." + guides), "Guides mismatch");
        require(
                value("transparent_split_mode").equals(ATTRIBUTE + SPLIT),
                "Glass setting mismatch");
        result.put(
                "settingsPersistence",
                Map.of(
                        "writing",
                        writing,
                        "coverage",
                        mode,
                        "glass",
                        value("transparent_split_mode"),
                        "guides",
                        guides,
                        "vsync",
                        vsync,
                        "nativeVsyncMirror",
                        Options.vsync));
        result.put("persistedFilesBase64", persisted);
        return true;
    }

    private static String value(String name) {
        return Pipeline.getRayTracingShaderPackAttributes().stream()
                .filter(a -> a.name.equals(ATTRIBUTE + name))
                .findFirst()
                .orElseThrow()
                .value;
    }

    private static void checkActiveChoices() {
        for (String name : List.of("coverage_mode", "transparent_split_mode", "optical_guides")) {
            String live = value(name);
            expectSelected(screen, name + live.substring(live.lastIndexOf('.')));
        }
        require(!applyButton(screen).active, "Back kept uncommitted edits");
    }

    private static Button button(TranslucencySettingsScreen page, String... labels) {
        var matches =
                page.children().stream()
                        .filter(Button.class::isInstance)
                        .map(Button.class::cast)
                        .filter(b -> List.of(labels).contains(b.getMessage().getString()))
                        .toList();
        require(matches.size() == 1, "Expected a unique button for " + List.of(labels));
        return matches.getFirst();
    }

    private static String selected(String choice) {
        return Component.translatable(
                        "options.video.translucency.selected",
                        Component.translatable(ATTRIBUTE + choice))
                .getString();
    }

    static void expectSelected(TranslucencySettingsScreen page, String choice) {
        require(button(page, selected(choice)).active, "Unexpected selection: " + choice);
    }

    static void choose(TranslucencySettingsScreen page, String choice) {
        String text = Component.translatable(ATTRIBUTE + choice).getString();
        require(!text.equals(ATTRIBUTE + choice), "Missing label for " + choice);
        var widget = button(page, text, selected(choice));
        require(widget.active, "Setting is not editable: " + choice);
        widget.onPress();
        expectSelected(page, choice);
    }

    private static Button applyButton(TranslucencySettingsScreen page) {
        return button(page, Component.translatable("options.video.features.apply").getString());
    }

    static void apply(TranslucencySettingsScreen page) {
        var button = applyButton(page);
        require(button.active, "Apply did not become active");
        button.onPress();
    }

    static boolean finished(Minecraft client, TranslucencySettingsScreen page) {
        if (client.screen != page) return !Pipeline.isNativeRebuildActive();
        require(page.children().isEmpty(), "Apply failed and returned to editor");
        return false;
    }

    private static void require(boolean condition, String message) {
        if (!condition) throw new IllegalStateException(message);
    }
}
