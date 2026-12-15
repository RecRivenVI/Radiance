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

/** Exercises real option callbacks and Apply in an owned packaged client, without desktop input. */
final class SettingsPersistenceProbe {
    private static TranslucencySettingsScreen screen;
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
                for (int i = 0; i < 3 && !selected("selected").endsWith("." + mode); i++) press(0);
                if (selected("selectedGuides").endsWith(".true") != guides) press(1);
                require(
                        selected("selected").endsWith("." + mode),
                        "Requested coverage is unavailable");
                var buttons = buttons();
                Button apply = buttons.get(buttons.size() - 2);
                require(apply.active, "Write case did not change an editable setting");
                apply.onPress();
            } else {
                require(
                        selected("selected").endsWith("." + mode),
                        "Coverage did not survive cold restart");
                require(
                        selected("selectedGuides").endsWith(".true") == guides,
                        "Guides did not survive cold restart");
                client.setScreen(null);
                settled = now;
            }
            return false;
        }
        if (writing && settled == 0) {
            require(!field("failed").getBoolean(screen), "Apply rebuild failed");
            if (client.screen == screen || Pipeline.isNativeRebuildActive()) return false;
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
        var active = Pipeline.getRayTracingShaderPackAttributes();
        for (var attribute : active) {
            if (attribute.name.endsWith(".coverage_mode"))
                require(
                        attribute.value.endsWith("." + mode),
                        "Apply detached coverage from active table");
            if (attribute.name.endsWith(".optical_guides"))
                require(
                        attribute.value.endsWith(".true") == guides,
                        "Apply detached guides from active table");
        }
        result.put(
                "settingsPersistence",
                Map.of(
                        "writing",
                        writing,
                        "coverage",
                        mode,
                        "guides",
                        guides,
                        "vsync",
                        vsync,
                        "nativeVsyncMirror",
                        Options.vsync));
        result.put("persistedFilesBase64", persisted);
        return true;
    }

    private static java.lang.reflect.Field field(String name) throws Exception {
        var field = TranslucencySettingsScreen.class.getDeclaredField(name);
        field.setAccessible(true);
        return field;
    }

    private static String selected(String name) throws Exception {
        return (String) field(name).get(screen);
    }

    private static List<Button> buttons() {
        return screen.children().stream()
                .filter(Button.class::isInstance)
                .map(Button.class::cast)
                .toList();
    }

    private static void press(int index) {
        var button = buttons().get(index);
        require(button.active, "Setting is not editable");
        button.onPress();
    }

    private static void require(boolean condition, String message) {
        if (!condition) throw new IllegalStateException(message);
    }
}
