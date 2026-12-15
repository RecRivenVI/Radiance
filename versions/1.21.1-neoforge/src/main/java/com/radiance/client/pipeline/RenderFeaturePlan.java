package com.radiance.client.pipeline;

/** User choices are independent; RR fuses denoising and reconstruction in one pass. */
public record RenderFeaturePlan(Denoising denoising, Reconstruction reconstruction) {
    public enum Denoising {
        NRD,
        RR
    }

    public enum Reconstruction {
        NATIVE,
        DLSS,
        FSR,
        XESS
    }

    public Presets preset() {
        if (denoising == Denoising.RR) {
            if (reconstruction == Reconstruction.FSR || reconstruction == Reconstruction.XESS)
                throw new IllegalArgumentException(
                        "RR followed by an external temporal upscaler is not supported");
            return Presets.RT_DLSSRR;
        }
        return switch (reconstruction) {
            case NATIVE ->
                    throw new IllegalArgumentException("NRD requires a reconstruction module");
            case DLSS -> Presets.RT_NRD_DLSS;
            case FSR -> Presets.RT_NRD_FSR;
            case XESS -> Presets.RT_NRD_XESS;
        };
    }

    public boolean available() {
        try {
            return Pipeline.isPresetAvailable(preset().key);
        } catch (IllegalArgumentException unsupported) {
            return false;
        }
    }

    public static RenderFeaturePlan active() {
        Presets preset = Presets.find(Pipeline.getActivePreset());
        if (preset == Presets.RT_DLSSRR) {
            for (var module : Pipeline.INSTANCE.getModules()) {
                if (!PipelineAssembler.DLSS_MODULE_NAME.equals(module.name)) continue;
                var mode = module.getAttribute("render_pipeline.module.dlss.attribute.mode");
                if (mode != null && mode.value != null && mode.value.endsWith(".dlaa"))
                    return new RenderFeaturePlan(Denoising.RR, Reconstruction.NATIVE);
            }
            return new RenderFeaturePlan(Denoising.RR, Reconstruction.DLSS);
        }
        return new RenderFeaturePlan(
                Denoising.NRD,
                preset == Presets.RT_NRD_FSR
                        ? Reconstruction.FSR
                        : preset == Presets.RT_NRD_XESS
                                ? Reconstruction.XESS
                                : Reconstruction.DLSS);
    }

    public void apply(Pipeline.Editor editor) {
        if (!available())
            throw new IllegalStateException("Requested reconstruction combination is unavailable");
        editor.selectPreset(preset().key);
        if (denoising == Denoising.RR) {
            for (var module : editor.modules()) {
                if (!PipelineAssembler.DLSS_MODULE_NAME.equals(module.name)) continue;
                var mode = module.getAttribute("render_pipeline.module.dlss.attribute.mode");
                if (mode == null) throw new IllegalStateException("Missing DLSS mode");
                if (reconstruction == Reconstruction.NATIVE)
                    mode.value = "render_pipeline.module.dlss.attribute.mode.dlaa";
                else if (mode.value.endsWith(".dlaa"))
                    mode.value = "render_pipeline.module.dlss.attribute.mode.quality";
            }
        }
    }
}
