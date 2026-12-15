package com.radiance.client.gui;

import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.RenderFeaturePlan;
import com.radiance.client.pipeline.RenderFeaturePlan.Denoising;
import com.radiance.client.pipeline.RenderFeaturePlan.Reconstruction;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.gui.GuiGraphics;
import net.minecraft.client.gui.components.Button;
import net.minecraft.client.gui.screens.Screen;
import net.minecraft.network.chat.Component;

public final class RenderFeaturesScreen extends Screen {
    private final Screen parent;
    private Denoising denoising;
    private Reconstruction reconstruction;
    private CompletableFuture<Void> rebuild;
    private String error;

    public RenderFeaturesScreen(Screen parent) {
        super(Component.translatable("options.video.features"));
        this.parent = parent;
        var plan = RenderFeaturePlan.active();
        denoising = plan.denoising();
        reconstruction = plan.reconstruction();
    }

    @Override
    protected void init() {
        clearWidgets();
        if (rebuild != null) return;
        int x = width / 2 - 150, y = height / 2 - 55;
        addRenderableWidget(
                Button.builder(
                                Component.translatable(
                                        "options.video.features.denoising", denoising.name()),
                                b -> {
                                    denoising =
                                            denoising == Denoising.NRD
                                                    ? Denoising.RR
                                                    : Denoising.NRD;
                                    init();
                                })
                        .bounds(x, y, 300, 20)
                        .build());
        addRenderableWidget(
                Button.builder(
                                Component.translatable(
                                        "options.video.features.reconstruction",
                                        Component.translatable(
                                                "options.video.features."
                                                        + reconstruction
                                                                .name()
                                                                .toLowerCase(
                                                                        java.util.Locale.ROOT))),
                                b -> {
                                    reconstruction =
                                            Reconstruction.values()[
                                                    (reconstruction.ordinal() + 1)
                                                            % Reconstruction.values().length];
                                    init();
                                })
                        .bounds(x, y + 25, 300, 20)
                        .build());
        var plan = new RenderFeaturePlan(denoising, reconstruction);
        var apply =
                addRenderableWidget(
                        Button.builder(
                                        Component.translatable("options.video.features.apply"),
                                        b -> {
                                            var editor = Pipeline.edit();
                                            plan.apply(editor);
                                            if (!editor.changed()) {
                                                onClose();
                                                return;
                                            }
                                            rebuild = CompletableFuture.runAsync(editor::apply);
                                            init();
                                        })
                                .bounds(x, y + 60, 145, 20)
                                .build());
        apply.active = plan.available();
        error = apply.active ? null : "options.video.features.unavailable";
        addRenderableWidget(
                Button.builder(Component.translatable("gui.back"), b -> onClose())
                        .bounds(x + 155, y + 60, 145, 20)
                        .build());
        addRenderableWidget(
                Button.builder(
                                Component.translatable("radiance.routes.title"),
                                b -> minecraft.setScreen(new RenderStatusScreen(this)))
                        .bounds(x, y + 85, 300, 20)
                        .build());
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
            init();
            error = "options.video.features.failed";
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

    @Override
    public void render(GuiGraphics graphics, int mouseX, int mouseY, float partialTick) {
        super.render(graphics, mouseX, mouseY, partialTick);
        graphics.drawCenteredString(font, title, width / 2, 35, 0xffffffff);
        if (rebuild != null)
            graphics.drawCenteredString(
                    font,
                    Component.translatable("render_pipeline_screen.rebuilding"),
                    width / 2,
                    height / 2,
                    0xffffffff);
        else if (error != null)
            graphics.drawCenteredString(
                    font, Component.translatable(error), width / 2, height / 2 + 55, 0xffffbb66);
    }
}
