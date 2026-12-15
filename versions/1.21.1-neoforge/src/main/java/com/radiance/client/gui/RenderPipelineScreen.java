package com.radiance.client.gui;

import com.radiance.client.pipeline.Module;
import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.Presets;
import com.radiance.client.pipeline.ShaderPackRepository;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.GuiGraphics;
import net.minecraft.client.gui.components.AbstractWidget;
import net.minecraft.client.gui.components.Button;
import net.minecraft.client.gui.components.EditBox;
import net.minecraft.client.gui.components.Renderable;
import net.minecraft.client.gui.screens.Screen;
import net.minecraft.network.chat.Component;

public class RenderPipelineScreen extends Screen {

    private int headerHeight = 32;
    private static final String RENDER_PIPELINE_SCREEN_BACK = "render_pipeline_screen.back";
    private static final String RENDER_PIPELINE_SCREEN_RELOAD = "render_pipeline_screen.reload";
    private static final String RENDER_PIPELINE_SCREEN_SHADER_PACK =
            "render_pipeline_screen.shader_pack";
    private static final String RENDER_PIPELINE_SCREEN_BACK_HINT =
            "render_pipeline_screen.back_hint";
    private static final String RENDER_PIPELINE_SCREEN_REBUILDING =
            "render_pipeline_screen.rebuilding";
    private final Screen parent;
    private final List<PresetEntry> presets = new ArrayList<>();
    private PresetEntry activePreset = null;
    private PresetSelector activePresetSelector = null;
    private final List<PresetModuleBlock> presetBlocks = new ArrayList<>();
    private final List<AbstractWidget> presetWidgets = new ArrayList<>();
    private int presetScrollY = 0;

    private Button secondaryBtn;
    private CompletableFuture<Void> rebuildFuture = null;
    private boolean rebuildQueued = false;
    private final Pipeline.Editor editor = Pipeline.edit();
    private boolean failed;

    private static final String RENDER_PIPELINE_PRESET_NAME = "render_pipeline.preset.name";

    public RenderPipelineScreen(Screen parent) {
        super(Component.literal("Render Pipeline"));

        this.parent = parent;

        registerDefaultPresets();

        String presetName = Pipeline.getActivePreset();
        if (presetName != null) {
            for (PresetEntry e : presets) {
                if (e != null && e.name() != null && e.name().equals(presetName)) {
                    this.activePreset = e;
                    break;
                }
            }
        }

        if (activePreset == null && !presets.isEmpty()) {
            activePreset = presets.getFirst();
        }
    }

    @Override
    protected void init() {
        rebuildUI();
    }

    private void rebuildUI() {
        clearWidgets();
        activePresetSelector = null;
        presetWidgets.clear();

        if (activePreset == null && !presets.isEmpty()) {
            activePreset = presets.getFirst();
        }

        int backX = 10;
        int backW = 60;
        int shaderPackX = backX + backW + 5;
        int shaderPackW = 110;
        int secondaryX = shaderPackX + shaderPackW + 5;
        int secondaryW = 150;

        addRenderableWidget(
                Button.builder(
                                Component.translatable(RENDER_PIPELINE_SCREEN_BACK),
                                button -> onClose())
                        .bounds(backX, 6, backW, 20)
                        .build());

        addRenderableWidget(
                Button.builder(
                                Component.translatable(RENDER_PIPELINE_SCREEN_SHADER_PACK),
                                button ->
                                        Minecraft.getInstance()
                                                .setScreen(new ShaderPackScreen(this, editor)))
                        .bounds(shaderPackX, 6, shaderPackW, 20)
                        .build());

        Component activePresetText =
                activePreset != null
                        ? Component.translatable(activePreset.name())
                        : Component.literal("N/A"); // to make sure
        secondaryBtn =
                addRenderableWidget(
                        Button.builder(
                                        Component.translatable(RENDER_PIPELINE_PRESET_NAME)
                                                .append(Component.literal(": "))
                                                .append(activePresetText),
                                        button -> {
                                            if (!presets.isEmpty()) {
                                                activePresetSelector =
                                                        new PresetSelector(
                                                                Math.max(
                                                                        10,
                                                                        Math.min(
                                                                                secondaryBtn.getX(),
                                                                                width - 150)),
                                                                headerHeight + 4,
                                                                presets);
                                            }
                                        })
                                .bounds(secondaryX, 6, secondaryW, 20)
                                .build());

        Button reloadBtn =
                addRenderableWidget(
                        Button.builder(
                                        Component.translatable(RENDER_PIPELINE_SCREEN_RELOAD),
                                        button -> {
                                            editor.reload();
                                            applyActivePreset();
                                        })
                                .bounds(secondaryX + secondaryW + 5, 6, 100, 20)
                                .build());

        // Use Minecraft GUI coordinates; wrap controls at larger GUI scales.
        int toolbarX = 10;
        int toolbarY = 6;
        for (Renderable renderable : renderables) {
            if (!(renderable instanceof AbstractWidget widget)) continue;
            int widgetWidth = Math.min(widget.getWidth(), Math.max(1, width - 20));
            if (toolbarX > 10 && toolbarX + widgetWidth > width - 10) {
                toolbarX = 10;
                toolbarY += 24;
            }
            widget.setWidth(widgetWidth);
            widget.setX(toolbarX);
            widget.setY(toolbarY);
            toolbarX += widgetWidth + 5;
        }
        headerHeight = toolbarY + 26;

        reloadBtn.active = true;
        secondaryBtn.visible = true;
        secondaryBtn.active = true;

        presetScrollY = 0;
        if (activePreset == null && !presets.isEmpty()) {
            activePreset = presets.get(0);
        }
        applyActivePreset();
    }

    @Override
    public void onClose() {
        if (isRebuilding()) {
            return;
        }

        try {
            if (editor.applyWithoutRebuild()) {
                minecraft.setScreen(parent);
                return;
            }
            failed = false;
            rebuildQueued = true;
        } catch (RuntimeException error) {
            reportFailure(error);
        }
    }

    @Override
    public void tick() {
        super.tick();

        if (rebuildQueued || rebuildFuture == null || !rebuildFuture.isDone()) {
            return;
        }

        if (Pipeline.isNativeRebuildActive()) {
            return;
        }

        try {
            rebuildFuture.join();
            minecraft.setScreen(parent);
        } catch (java.util.concurrent.CompletionException error) {
            reportFailure(error);
        } finally {
            rebuildFuture = null;
        }
    }

    @Override
    public void render(GuiGraphics context, int mouseX, int mouseY, float delta) {
        if (isRebuilding()) {
            this.renderBackground(context, mouseX, mouseY, delta);
            renderRebuildOverlay(context);
            if (rebuildQueued) {
                rebuildQueued = false;
                rebuildFuture = CompletableFuture.runAsync(editor::apply);
            }
            return;
        }

        this.renderBackground(context, mouseX, mouseY, delta);

        renderPresetMode(context);

        for (Renderable drawable : this.renderables) {
            drawable.render(context, mouseX, mouseY, delta);
        }

        context.drawString(
                font,
                Component.translatable(
                        failed
                                ? "options.video.features.failed"
                                : RENDER_PIPELINE_SCREEN_BACK_HINT),
                10,
                headerHeight + 8,
                0xFFEAEAEA);

        if (activePresetSelector != null) {
            context.pose().pushPose();
            context.pose().translate(0, 0, 200);
            activePresetSelector.render(context, mouseX, mouseY);
            context.pose().popPose();
        }
    }

    private void renderPresetMode(GuiGraphics ctx) {
        int sw = width;
        int sh = height;
        int x0 = 10;
        int y0 = headerHeight + 28;
        int contentW = sw - 20;

        int y = y0 + presetScrollY;
        int titleGap = 12;
        int afterTitle = 8;
        int rowH = 22;

        for (PresetModuleBlock block : presetBlocks) {
            if (block.rows.isEmpty()) {
                continue;
            }
            int titleY = y;
            int tw = font.width(block.module.translateText(block.module.name));
            int tx = x0 + (contentW - tw) / 2;

            boolean titleVisible = titleY >= (headerHeight + 18) && titleY <= (sh - 24);
            if (titleVisible) {
                ctx.drawString(
                        font,
                        block.module.translateText(block.module.name),
                        tx,
                        titleY,
                        0xFFEAEAEA);
            }

            y += titleGap + afterTitle;

            for (int i = 0; i < block.rows.size(); i++) {
                PresetRow row = block.rows.get(i);
                int ry = y + i * rowH;
                boolean visible = ry >= (headerHeight + 18) && ry <= (sh - 24);

                layoutPresetRowWidgets(row, x0 + contentW - 10, ry);
                if (visible) {
                    String label = block.module.translateText(row.cfg.name).getString();
                    int labelWidth =
                            row.widgets.stream()
                                            .mapToInt(AbstractWidget::getX)
                                            .min()
                                            .orElse(x0 + contentW)
                                    - (x0 + 10)
                                    - 8;
                    if (font.width(label) > labelWidth) {
                        label =
                                font.plainSubstrByWidth(
                                                label, Math.max(0, labelWidth - font.width("…")))
                                        + "…";
                    }
                    ctx.drawString(font, label, x0 + 10, ry + 6, 0xFFD0D0D0);
                }

                String type = row.cfg.type == null ? "" : row.cfg.type.toLowerCase(Locale.ROOT);
                boolean doBorder = AttributeWidgetUtil.shouldValidateBorder(type);

                for (AbstractWidget w : row.widgets) {
                    w.visible = visible;
                    w.active = visible;

                    if (!doBorder) {
                        continue;
                    }

                    boolean ok = true;
                    if (type.equals("vec3")) {
                        if (w instanceof EditBox tf) {
                            ok = AttributeWidgetUtil.isStrictFloat(tf.getValue());
                        }
                    } else if (type.equals("int")) {
                        if (w instanceof EditBox tf) {
                            ok = AttributeWidgetUtil.isStrictInt(tf.getValue());
                        }
                    } else if (type.equals("float")) {
                        if (w instanceof EditBox tf) {
                            ok = AttributeWidgetUtil.isStrictFloat(tf.getValue());
                        }
                    }

                    int bx = w.getX() - 1;
                    int by = w.getY() - 1;
                    int bw = w.getWidth() + 2;
                    int bh = w.getHeight() + 2;
                    AttributeWidgetUtil.drawBorder(
                            ctx, bx, by, bw, bh, ok ? 0xFF34D058 : 0xFFE5534B);
                }
            }

            y += block.rows.size() * rowH + 18;
        }
    }

    private void renderRebuildOverlay(GuiGraphics context) {
        context.fill(0, 0, this.width, this.height, 0xE0000000);

        int popupWidth = 160;
        int popupHeight = 30;
        int x0 = (this.width - popupWidth) / 2;
        int y0 = (this.height - popupHeight) / 2;

        context.fill(x0, y0, x0 + popupWidth, y0 + popupHeight, 0xFF000000);
        context.fill(x0, y0, x0 + popupWidth, y0 + 1, 0xFFFFFFFF);
        context.fill(x0, y0 + popupHeight - 1, x0 + popupWidth, y0 + popupHeight, 0xFFFFFFFF);
        context.fill(x0, y0, x0 + 1, y0 + popupHeight, 0xFFFFFFFF);
        context.fill(x0 + popupWidth - 1, y0, x0 + popupWidth, y0 + popupHeight, 0xFFFFFFFF);

        context.drawCenteredString(
                font,
                Component.translatable(RENDER_PIPELINE_SCREEN_REBUILDING),
                this.width / 2,
                y0 + 9,
                0xFFEAEAEA);
    }

    private void reportFailure(RuntimeException error) {
        if (Pipeline.isDeviceLostFailure(error)) throw error;
        com.radiance.client.RadianceClient.LOGGER.error("Cannot apply render settings", error);
        failed = true;
    }

    private boolean isRebuilding() {
        return rebuildQueued || rebuildFuture != null;
    }

    private void layoutPresetRowWidgets(PresetRow row, int rightEdge, int y) {
        int singleWidth = Math.min(200, Math.max(1, (width - 40) / 2));
        int tripleWidth = Math.max(1, (singleWidth - 8) / 3);
        int gap = 4;
        int widgetWidth =
                AttributeWidgetUtil.totalWidgetWidth(row.widgets, singleWidth, tripleWidth, gap);
        int x = rightEdge - widgetWidth;
        AttributeWidgetUtil.layoutWidgets(row.widgets, x, y, singleWidth, tripleWidth, gap);
    }

    @Override
    public boolean mouseClicked(double mouseX, double mouseY, int button) {
        if (isRebuilding()) return true;
        if (mouseY >= headerHeight && activePresetSelector != null) {
            boolean handled = activePresetSelector.onClick(mouseX, mouseY);
            activePresetSelector = null;
            if (handled) return true;
        }
        return super.mouseClicked(mouseX, mouseY, button);
    }

    @Override
    public boolean mouseScrolled(
            double mouseX, double mouseY, double horizontalAmount, double verticalAmount) {
        if (isRebuilding()) {
            return true;
        }

        int sh = height;
        int y0 = headerHeight + 28;
        int rowH = 22;
        int contentH =
                y0
                        + presetBlocks.stream()
                                .filter(b -> !b.rows.isEmpty())
                                .mapToInt(b -> 12 + 8 + (b.rows.size() * rowH) + 18)
                                .sum();
        int minScroll = Math.min(0, sh - contentH - 10);

        presetScrollY += (int) (verticalAmount * 12);
        if (presetScrollY > 0) {
            presetScrollY = 0;
        }
        if (presetScrollY < minScroll) {
            presetScrollY = minScroll;
        }
        return true;
    }

    @Override
    public boolean mouseDragged(
            double mouseX, double mouseY, int button, double deltaX, double deltaY) {
        return isRebuilding() || super.mouseDragged(mouseX, mouseY, button, deltaX, deltaY);
    }

    @Override
    public boolean mouseReleased(double mouseX, double mouseY, int button) {
        return isRebuilding() || super.mouseReleased(mouseX, mouseY, button);
    }

    @Override
    public boolean keyPressed(int keyCode, int scanCode, int modifiers) {
        if (isRebuilding()) {
            return true;
        }
        if (failed && keyCode == org.lwjgl.glfw.GLFW.GLFW_KEY_ESCAPE) {
            minecraft.setScreen(parent);
            return true;
        }
        return super.keyPressed(keyCode, scanCode, modifiers);
    }

    @Override
    public boolean charTyped(char chr, int modifiers) {
        if (isRebuilding()) {
            return true;
        }
        return super.charTyped(chr, modifiers);
    }

    private record PresetEntry(String name) {}

    private void registerDefaultPresets() {
        for (Presets preset : Presets.values())
            if (Pipeline.isPresetAvailable(preset.key)) presets.add(new PresetEntry(preset.key));
    }

    private void applyActivePreset() {
        presetBlocks.clear();
        for (AbstractWidget w : presetWidgets) {
            this.children().remove(w);
            this.renderables.remove(w);
        }
        presetWidgets.clear();

        if (activePreset == null) {
            return;
        }

        editor.selectPreset(activePreset.name());
        for (Module m : editor.modules()) {
            PresetModuleBlock block = new PresetModuleBlock(m);
            presetBlocks.add(block);
            if (m.attributeConfigs == null || m.attributeConfigs.isEmpty()) {
                continue;
            }
            for (AttributeConfig cfg : m.attributeConfigs) {
                if (ShaderPackRepository.isRayTracingShaderPackAttribute(m, cfg)) {
                    continue;
                }
                List<AbstractWidget> ws = buildPresetWidgets(m, cfg);
                for (AbstractWidget w : ws) {
                    presetWidgets.add(addRenderableWidget(w));
                }
                block.rows.add(new PresetRow(cfg, ws));
            }
        }

        if (secondaryBtn != null) {
            Component activePresetText =
                    activePreset != null
                            ? Component.translatable(activePreset.name())
                            : Component.literal("N/A");
            secondaryBtn.setMessage(
                    Component.translatable(RENDER_PIPELINE_PRESET_NAME)
                            .append(Component.literal(": "))
                            .append(activePresetText));
        }
    }

    private List<AbstractWidget> buildPresetWidgets(Module module, AttributeConfig cfg) {
        return AttributeWidgetUtil.buildWidgets(module, cfg, font, 200, 64);
    }

    private class PresetSelector {

        private final int x, y, width;
        private final List<PresetEntry> options;
        private final int itemHeight = 18;

        public PresetSelector(int x, int y, List<PresetEntry> presets) {
            this.x = x;
            this.y = y;
            this.options = new ArrayList<>(presets);
            this.width = 140;
        }

        public void render(GuiGraphics ctx, int mouseX, int mouseY) {
            int currentY = y;
            ctx.fill(
                    x - 1, y - 1, x + width + 1, y + (options.size() * itemHeight) + 1, 0xFFFFFFFF);

            for (PresetEntry entry : options) {
                boolean hovered =
                        mouseX >= x
                                && mouseX <= x + width
                                && mouseY >= currentY
                                && mouseY <= currentY + itemHeight;
                ctx.fill(
                        x,
                        currentY,
                        x + width,
                        currentY + itemHeight,
                        hovered ? 0xFF444444 : 0xFF222222);
                ctx.drawString(
                        font,
                        Component.translatable(entry.name()),
                        x + 5,
                        currentY + 5,
                        0xFFE0E0E0);
                currentY += itemHeight;
            }
        }

        public boolean onClick(double mouseX, double mouseY) {
            if (mouseX < x
                    || mouseX > x + width
                    || mouseY < y
                    || mouseY > y + (options.size() * itemHeight)) {
                return false;
            }
            int index = (int) ((mouseY - y) / itemHeight);
            if (index >= 0 && index < options.size()) {
                activePreset = options.get(index);
                presetScrollY = 0;
                applyActivePreset();
                return true;
            }
            return false;
        }
    }

    private static class PresetModuleBlock {

        private final Module module;
        private final List<PresetRow> rows = new ArrayList<>();

        private PresetModuleBlock(Module module) {
            this.module = module;
        }
    }

    private record PresetRow(AttributeConfig cfg, List<AbstractWidget> widgets) {}
}
