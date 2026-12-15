package com.radiance.audit;

import com.mojang.logging.LogUtils;
import com.radiance.client.RadianceClient;
import com.radiance.client.gui.RenderFeaturesScreen;
import com.radiance.client.gui.RenderPipelineScreen;
import com.radiance.client.gui.ShaderPackScreen;
import com.radiance.client.gui.ShaderPackSettingsScreen;
import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.attribute.FileTime;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.components.AbstractSliderButton;
import net.minecraft.client.gui.components.Button;
import net.minecraft.client.gui.screens.Screen;

/** Exercises actual screen callbacks after world entry, including a visit without edits. */
final class PipelineSettingsProbe {
    private static final List<String> CASES =
            List.of("view", "inspect", "revert", "features", "apply", "reload", "reopen");
    private static final String SATURATION =
            "render_pipeline.module.tone_mapping.attribute.saturation";
    private static final List<String> TONE = List.of("monochrome", "restore");
    private static final String OPTION =
            "render_pipeline.module.ray_tracing.attribute.optical_guides";
    private static final String PACK = "shaders/world/ray_tracing/default.zip.txt";
    private static final List<Map<String, Object>> visits = new ArrayList<>();
    private static int step, frames;
    private static String original;
    private static FilesState entry;
    private static long opening, close;
    private static boolean immediate, captured;
    private static Screen root;

    private record FilesState(FileTime yaml, FileTime pack) {
        static FilesState read() throws IOException {
            var dir = RadianceClient.radianceDir;
            return new FilesState(
                    Files.getLastModifiedTime(dir.resolve("pipeline.yaml")),
                    Files.getLastModifiedTime(dir.resolve(PACK)));
        }
    }

    static boolean poll(Minecraft mc, Map<String, Object> result, boolean tone) throws IOException {
        var cases = tone ? TONE : CASES;
        if (++frames < (visits.isEmpty() ? 100 : 36)) return false;
        if (visits.size() == cases.size()) {
            if (tone && !captured) {
                captured = true;
                EntityTakeoverProbe.screenshot(mc, "tone-after.png");
                frames = 0;
                return false;
            }
            result.put("settingsVisits", visits);
            return true;
        }
        String action = cases.get(visits.size());
        switch (step) {
            case 0 -> {
                if (mc.screen != null || Pipeline.isNativeRebuildActive()) return false;
                if (original == null) original = option().value;
                if (tone) {
                    float expected = visits.isEmpty() ? 1 : 0;
                    require(saturation() == expected, "Incorrect initial saturation");
                    EntityTakeoverProbe.screenshot(
                            mc, visits.isEmpty() ? "tone-before.png" : "tone-zero.png");
                }
                entry = FilesState.read();
                LogUtils.getLogger().info("SETTINGS_VISIT begin {}", action);
                long enter = System.nanoTime();
                root =
                        action.equals("features")
                                ? new RenderFeaturesScreen(null)
                                : new RenderPipelineScreen(null);
                mc.setScreen(root);
                opening = System.nanoTime() - enter;
                step++;
            }
            case 1 -> {
                require(mc.screen == root, "Screen was replaced");
                switch (action) {
                    case "view", "reopen" -> leave(mc, root::onClose);
                    case "monochrome", "restore" -> {
                        float target = action.equals("monochrome") ? 0 : 1;
                        slider(root, target);
                        require(
                                saturation() != target,
                                "Slider edited the live module before apply");
                        root.resize(mc, root.width, root.height);
                        leave(mc, root::onClose);
                    }
                    case "features" -> {
                        Button apply = buttons(root).get(2);
                        leave(mc, apply.active ? apply::onPress : root::onClose);
                    }
                    case "reload" -> {
                        buttons(root).get(3).onPress();
                        leave(mc, root::onClose);
                    }
                    default -> {
                        root.resize(mc, root.width, root.height);
                        buttons(root).get(1).onPress();
                        require(mc.screen instanceof ShaderPackScreen, "Missing shader pack list");
                        step++;
                    }
                }
            }
            case 2 -> {
                buttons(mc.screen).get(1).onPress();
                require(mc.screen instanceof ShaderPackSettingsScreen, "Missing pack settings");
                step++;
            }
            case 3 -> {
                require(option().value.equals(original), "Unexpected initial setting");
                if (!action.equals("inspect")) {
                    var toggle = buttons(mc.screen).get(1);
                    String first = toggle.getMessage().getString();
                    toggle.onPress();
                    String edited = toggle.getMessage().getString();
                    require(!edited.equals(first), "Editor did not change the option");
                    require(
                            option().value.equals(original),
                            "Draft escaped into the running pipeline");
                    mc.screen.resize(mc, mc.screen.width, mc.screen.height);
                    var reloaded = buttons(mc.screen).get(1);
                    require(
                            reloaded.getMessage().getString().equals(edited),
                            "Resize discarded edit");
                    if (action.equals("revert")) {
                        reloaded.onPress();
                        require(
                                reloaded.getMessage().getString().equals(first),
                                "Edit did not revert");
                    }
                }
                mc.screen.onClose();
                step++;
            }
            case 4 -> {
                require(mc.screen instanceof ShaderPackScreen, "Lost parent");
                mc.screen.onClose();
                require(mc.screen == root, "Lost pipeline screen");
                step++;
            }
            case 5 -> leave(mc, root::onClose);
            case 6 -> {
                if (mc.screen != null || Pipeline.isNativeRebuildActive()) return false;
                long now = System.nanoTime();
                var exit = FilesState.read();
                var current = option().value;
                if (tone) {
                    require(original.equals(current), "Unexpected change to the shader pack");
                    require(
                            !entry.yaml.equals(exit.yaml) && entry.pack.equals(exit.pack),
                            "Runtime setting wrote the wrong file");
                    current = String.valueOf(saturation());
                    require(
                            saturation() == (action.equals("monochrome") ? 0 : 1),
                            "Wrong applied saturation");
                } else {
                    boolean changed = visits.size() >= CASES.indexOf("apply");
                    require(changed != original.equals(current), "Wrong setting after " + action);
                    require(
                            Files.readAllLines(RadianceClient.radianceDir.resolve(PACK))
                                    .contains(OPTION + "=" + current),
                            "The selected value is not on disk");
                }
                var metrics =
                        Map.<String, Object>of(
                                "action",
                                action,
                                "immediateReturn",
                                immediate,
                                "openMs",
                                opening / 1e6,
                                "observedReturnMs",
                                (now - close) / 1e6,
                                "yamlWrite",
                                !entry.yaml.equals(exit.yaml),
                                "packWrite",
                                !entry.pack.equals(exit.pack),
                                "value",
                                current);
                if (!tone) {
                    boolean applies = action.equals("apply");
                    require(
                            immediate == (!applies && !action.equals("reload")),
                            "Unexpected pipeline rebuild: " + metrics);
                    if (!applies)
                        require(entry.equals(exit), "Unchanged files were rewritten: " + metrics);
                    else
                        require(
                                !entry.pack.equals(exit.pack),
                                "Attribute update was not persisted");
                }
                visits.add(metrics);
                LogUtils.getLogger().info("SETTINGS_VISIT end {}", metrics);
                root = null;
                step = frames = 0;
            }
            default -> throw new AssertionError(step);
        }
        return false;
    }

    private static float saturation() {
        return Float.parseFloat(
                Pipeline.edit().modules().stream()
                        .flatMap(m -> m.attributeConfigs.stream())
                        .filter(c -> SATURATION.equals(c.name))
                        .findFirst()
                        .orElseThrow()
                        .value);
    }

    private static void slider(Screen screen, float target) {
        for (var child : screen.children()) {
            if (!(child instanceof AbstractSliderButton slider)) continue;
            try {
                var field = slider.getClass().getDeclaredField("cfg");
                field.setAccessible(true);
                if (!(field.get(slider) instanceof AttributeConfig cfg)
                        || !SATURATION.equals(cfg.name)) continue;
                slider.onClick(
                        slider.getX() + 4 + (slider.getWidth() - 8) * (target / 3.0),
                        slider.getY() + 10);
                require(
                        Float.parseFloat(cfg.value) == target,
                        "Saturation slider did not reach its target");
                return;
            } catch (ReflectiveOperationException error) {
                throw new AssertionError(error);
            }
        }
        throw new AssertionError("Missing saturation control");
    }

    private static AttributeConfig option() {
        return Pipeline.getRayTracingModule().attributeConfigs.stream()
                .filter(c -> OPTION.equals(c.name))
                .findFirst()
                .orElseThrow();
    }

    private static void leave(Minecraft mc, Runnable closeScreen) {
        close = System.nanoTime();
        closeScreen.run();
        immediate = mc.screen == null && !Pipeline.isNativeRebuildActive();
        step = 6;
    }

    private static List<Button> buttons(Screen screen) {
        return screen.children().stream()
                .filter(Button.class::isInstance)
                .map(Button.class::cast)
                .toList();
    }

    private static void require(boolean ok, String error) {
        if (!ok) throw new IllegalStateException(error);
    }
}
