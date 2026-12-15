package com.radiance.client.pipeline;

public enum Presets {
    RT_DLSSRR("RT_DLSSRR", "render_pipeline.preset.rt_dlss"),
    RT_NRD_DLSS("RT_NRD_DLSS", "render_pipeline.preset.rt_nrd_dlss"),
    RT_NRD_FSR("RT_NRD_FSR", "render_pipeline.preset.rt_nrd_fsr"),
    RT_NRD_XESS("RT_NRD_XESS", "render_pipeline.preset.rt_nrd_xess"),
    ;

    static Presets find(String key) {
        for (Presets preset : values()) if (preset.key.equals(key)) return preset;
        return null;
    }

    public final String name;
    public final String key;

    Presets(String name, String key) {
        this.name = name;
        this.key = key;
    }
}
