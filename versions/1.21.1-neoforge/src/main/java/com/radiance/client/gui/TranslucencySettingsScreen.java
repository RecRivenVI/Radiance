package com.radiance.client.gui;

import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import net.minecraft.ChatFormatting;
import net.minecraft.client.gui.components.Button;
import net.minecraft.client.gui.components.MultiLineTextWidget;
import net.minecraft.client.gui.components.StringWidget;
import net.minecraft.client.gui.screens.Screen;
import net.minecraft.network.chat.CommonComponents;
import net.minecraft.network.chat.Component;

/** Quick choices share the pack editor's draft. Only Apply may change the running pipeline. */
public final class TranslucencySettingsScreen extends Screen {
    private static final String ATTRIBUTE = "render_pipeline.module.ray_tracing.attribute.";
    private static final String SCREEN = "options.video.translucency";
    private final Screen parent;
    private final Pipeline.Editor editor = Pipeline.edit();
    private final List<AttributeConfig> attributes = editor.packAttributes();
    private CompletableFuture<Void> rebuild;
    private boolean failed;
    private Button apply;

    public TranslucencySettingsScreen(Screen parent) {
        super(Component.translatable(SCREEN));
        this.parent = parent;
    }

    @Override
    protected void init() {
        if (rebuild != null) {
            addRenderableOnly(
                    new StringWidget(
                            0,
                            height / 2 - 5,
                            width,
                            10,
                            Component.translatable("render_pipeline_screen.rebuilding"),
                            font));
            return;
        }
        int span = Math.min(width - 20, 360);
        int left = (width - span) / 2;
        int step = Math.min(72, (height - 48) / 3);
        int top = (height - 3 * step) / 2;
        addRenderableOnly(
                new StringWidget(
                                0,
                                top - 18,
                                width,
                                10,
                                failed
                                        ? Component.translatable("options.video.features.failed")
                                        : title,
                                font)
                        .setColor(failed ? 0xffff8888 : 0xffffffff));
        int bottom = top + 3 * step;
        int half = (span - 8) / 2;
        apply =
                Button.builder(
                                Component.translatable("options.video.features.apply"),
                                button -> {
                                    failed = false;
                                    rebuild = CompletableFuture.runAsync(editor::apply);
                                    rebuildWidgets();
                                })
                        .bounds(left, bottom, half, 20)
                        .build();
        apply.active = editor.changed();
        row("coverage_mode", List.of("stochastic", "blend", "layered"), left, top, span);
        row(
                "transparent_split_mode",
                List.of("stochastic", "balanced", "deterministic"),
                left,
                top + step,
                span);
        row("optical_guides", List.of("false", "true"), left, top + 2 * step, span);
        addRenderableWidget(apply);
        addRenderableWidget(
                Button.builder(Component.translatable("gui.back"), button -> onClose())
                        .bounds(left + span - half, bottom, half, 20)
                        .build());
    }

    private void row(String key, List<String> modes, int x, int y, int span) {
        String name = ATTRIBUTE + key;
        Component heading = Component.translatable(name);
        addRenderableOnly(new StringWidget(x, y, span, 10, heading, font).alignLeft());
        var attribute =
                attributes.stream().filter(a -> name.equals(a.name)).findFirst().orElse(null);
        boolean toggle = key.equals("optical_guides");
        String prefix = toggle ? "render_pipeline." : name + ".";
        var values = valuesOf(attribute, toggle);
        var choices = modes.stream().filter(mode -> values.contains(prefix + mode)).toList();
        var hint =
                addRenderableOnly(
                        new MultiLineTextWidget(
                                        x,
                                        y + 36,
                                        Component.translatable(SCREEN + ".unsupported"),
                                        font)
                                .setColor(0xffcccccc)
                                .setMaxWidth(span));
        if (choices.isEmpty()
                || choices.size() != values.size()
                || !values.contains(attribute.value)) {
            hint.setY(y + 15);
            return;
        }

        Button[] buttons = new Button[choices.size()];
        Runnable refresh =
                () -> {
                    for (int i = 0; i < choices.size(); i++) {
                        String mode = choices.get(i);
                        Component text = editor.world().translateText(name + "." + mode);
                        if (attribute.value.equals(prefix + mode)) {
                            text =
                                    Component.translatable(SCREEN + ".selected", text)
                                            .withStyle(ChatFormatting.GREEN);
                            hint.setMessage(Component.translatable(name + "." + mode + ".hint"));
                        }
                        buttons[i].setMessage(text);
                    }
                };
        for (int i = 0; i < choices.size(); i++) {
            String mode = choices.get(i);
            int start = (span + 4) * i / choices.size();
            int end = (span + 4) * (i + 1) / choices.size() - 4;
            buttons[i] =
                    addRenderableWidget(
                            Button.builder(
                                            Component.empty(),
                                            button -> {
                                                attribute.value = prefix + mode;
                                                refresh.run();
                                                apply.active = editor.changed();
                                            })
                                    .createNarration(
                                            label ->
                                                    CommonComponents.optionNameValue(
                                                                    heading, label.get())
                                                            .append(" ")
                                                            .append(
                                                                    Component.translatable(
                                                                            name + "." + mode
                                                                                    + ".hint")))
                                    .bounds(x + start, y + 12, end - start, 20)
                                    .build());
        }
        refresh.run();
    }

    private static List<String> valuesOf(AttributeConfig attribute, boolean toggle) {
        if (attribute == null || attribute.type == null) return List.of();
        if (toggle && attribute.type.equals("bool"))
            return List.of("render_pipeline.false", "render_pipeline.true");
        if (!toggle && attribute.type.startsWith("enum:"))
            return List.of(attribute.type.substring("enum:".length()).split("-"));
        return List.of();
    }

    @Override
    public void tick() {
        if (rebuild == null || !rebuild.isDone() || Pipeline.isNativeRebuildActive()) return;
        try {
            rebuild.join();
            minecraft.setScreen(parent);
        } catch (RuntimeException failure) {
            if (Pipeline.isDeviceLostFailure(failure)) throw failure;
            rebuild = null;
            failed = true;
            rebuildWidgets();
        }
    }

    @Override
    public void onClose() {
        if (rebuild == null) minecraft.setScreen(parent);
    }

    @Override
    public boolean shouldCloseOnEsc() {
        return rebuild == null;
    }
}
