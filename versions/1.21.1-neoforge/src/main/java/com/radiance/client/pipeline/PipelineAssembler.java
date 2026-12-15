package com.radiance.client.pipeline;

import com.radiance.client.constant.VulkanConstants;
import com.radiance.client.pipeline.config.AttributeConfig;
import com.radiance.client.pipeline.config.ImageConfig;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import org.lwjgl.system.MemoryUtil;

/** Each preset is already in producer order. A port may only read an earlier output. */
final class PipelineAssembler {
    static final String RAY_TRACING_MODULE_NAME = "render_pipeline.module.ray_tracing.name";
    static final String DLSS_SR_MODULE_NAME = "render_pipeline.module.dlss_sr.name";
    static final String DLSS_MODULE_NAME = "render_pipeline.module.dlss.name";
    static final String NRD_MODULE_NAME = "render_pipeline.module.nrd.name";
    static final String FSR3_MODULE_NAME = "render_pipeline.module.fsr_upscaler.name";
    static final String XESS_MODULE_NAME = "render_pipeline.module.xess_sr.name";
    static final String TONE_MAPPING_MODULE_NAME = "render_pipeline.module.tone_mapping.name";
    static final String POST_RENDER_MODULE_NAME = "render_pipeline.module.post_render.name";

    private final List<String> formats = new ArrayList<>();
    private final Map<ImageConfig, Integer> images = new IdentityHashMap<>();
    private final List<Module> modules;

    static List<String> moduleNames(Presets preset) {
        String reconstruction =
                switch (preset) {
                    case RT_DLSSRR -> DLSS_MODULE_NAME;
                    case RT_NRD_DLSS -> DLSS_SR_MODULE_NAME;
                    case RT_NRD_FSR -> FSR3_MODULE_NAME;
                    case RT_NRD_XESS -> XESS_MODULE_NAME;
                };
        return preset == Presets.RT_DLSSRR
                ? List.of(
                        RAY_TRACING_MODULE_NAME,
                        reconstruction,
                        TONE_MAPPING_MODULE_NAME,
                        POST_RENDER_MODULE_NAME)
                : List.of(
                        RAY_TRACING_MODULE_NAME,
                        NRD_MODULE_NAME,
                        reconstruction,
                        TONE_MAPPING_MODULE_NAME,
                        POST_RENDER_MODULE_NAME);
    }

    PipelineAssembler(Presets preset, List<Module> modules) {
        this.modules = List.copyOf(modules);
        if (!modules.stream().map(m -> m.name).toList().equals(moduleNames(preset)))
            throw new IllegalArgumentException("Unexpected module list for " + preset);
        var world = modules.getFirst();
        var output = modules.getLast();
        var tone = modules.get(modules.size() - 2);
        var upscale = modules.get(modules.size() - 3);
        var finalImage = output.getOutputImageConfig("post_rendered");
        if (!"R8G8B8A8_UNORM".equals(finalImage.format))
            throw new IllegalArgumentException("Invalid final image format: " + finalImage.format);
        formats.add(finalImage.format);
        images.put(finalImage, 0);

        assignOutputs(world);
        if (preset == Presets.RT_DLSSRR) {
            connect(world, upscale, "radiance", "first_hit_refraction");
        } else {
            var nrd = modules.get(1);
            link(world, "first_hit_diffuse_indirect_light", nrd, "diffuse_radiance");
            link(world, "first_hit_specular", nrd, "specular_radiance");
            link(world, "first_hit_diffuse_direct_light", nrd, "direct_radiance");
            link(world, "diffuse_albedo_metallic", nrd, "diffuse_albedo");
            link(world, "specular_hit_depth", nrd, "specularHitDepthImage");
            connect(
                    world,
                    nrd,
                    "specular_albedo",
                    "normal_roughness",
                    "motion_vector",
                    "linear_depth",
                    "first_hit_clear",
                    "first_hit_base_emission",
                    "priority_composite",
                    "first_hit_refraction",
                    "reflection_guide",
                    "reflection_motion_depth",
                    "transmission_guide",
                    "transmission_motion_depth",
                    "reflection_material_factor",
                    "transmission_material_factor");
            assignOutputs(nrd);
            link(
                    nrd,
                    "denoised_radiance",
                    upscale,
                    preset == Presets.RT_NRD_DLSS ? "radiance" : "color");
        }

        boolean dlss = preset == Presets.RT_DLSSRR || preset == Presets.RT_NRD_DLSS;
        if (dlss)
            connect(
                    world,
                    upscale,
                    "diffuse_albedo_metallic",
                    "specular_albedo",
                    "specular_hit_depth");
        link(world, "linear_depth", upscale, dlss ? "linear_depth" : "depth");
        connect(world, upscale, "first_hit_depth", "motion_vector", "normal_roughness");
        assignOutputs(upscale);

        String hdr = dlss ? "processed" : "upscaled_radiance";
        link(upscale, hdr, tone, "denoised_radiance");
        assignOutputs(tone);
        link(upscale, hdr, output, "hdr_input");
        for (String name : List.of("first_hit_depth", "motion_vector", "normal_roughness"))
            link(upscale, "upscaled_" + name, output, name);
        link(tone, "mapped_output", output, "ldr_input");
        assignOutputs(output);
    }

    int imageId(ImageConfig image) {
        Integer id = images.get(image);
        if (id == null) throw new IllegalStateException("No producer for " + image.name);
        return id;
    }

    private void assignOutputs(Module module) {
        for (var input : module.inputImageConfigs)
            if (!images.containsKey(input))
                throw new IllegalArgumentException(
                        "Unconnected input " + module.name + "." + input.name);
        for (var out : module.outputImageConfigs) {
            if (images.containsKey(out)) continue;
            images.put(out, formats.size());
            formats.add(out.format);
        }
    }

    private void connect(Module source, Module destination, String... names) {
        for (var name : names) link(source, name, destination, name);
    }

    private void link(Module source, String output, Module destination, String input) {
        var from = source.getOutputImageConfig(output);
        var to = destination.getInputImageConfig(input);
        if (!Objects.equals(from.format, to.format))
            throw new IllegalArgumentException(
                    "Format mismatch at "
                            + source.name
                            + "."
                            + output
                            + " -> "
                            + destination.name
                            + "."
                            + input);
        if (images.putIfAbsent(to, imageId(from)) != null)
            throw new IllegalArgumentException(
                    "Multiple sources for " + destination.name + "." + input);
    }

    boolean install(boolean runtimeOnly) {
        List<ByteBuffer> blocks = new ArrayList<>();
        try {
            int count = modules.size();
            ByteBuffer ids = allocAndTrack(blocks, formats.size() * 4);
            for (var format : formats)
                ids.putInt(VulkanConstants.VkFormat.getVkFormatByName(format));
            ByteBuffer names = allocAndTrack(blocks, count * 8);
            ByteBuffer inputs = allocAndTrack(blocks, count * 8);
            ByteBuffer outputs = allocAndTrack(blocks, count * 8);
            ByteBuffer counts = allocAndTrack(blocks, count * 4);
            ByteBuffer values = allocAndTrack(blocks, count * 8);
            for (var module : modules) {
                names.putLong(utf8(blocks, module.name));
                inputs.putLong(imageList(blocks, module.inputImageConfigs));
                outputs.putLong(imageList(blocks, module.outputImageConfigs));
                List<AttributeConfig> attrs = module.attributeConfigs;
                int size = attrs == null ? 0 : attrs.size();
                counts.putInt(size);
                if (size == 0) {
                    values.putLong(0);
                    continue;
                }
                var pairs = allocAndTrack(blocks, Math.multiplyExact(size, 16));
                for (var attr : attrs)
                    pairs.putLong(utf8(blocks, attr.name))
                            .putLong(utf8(blocks, Objects.requireNonNullElse(attr.value, "")));
                values.putLong(MemoryUtil.memAddress(pairs.flip()));
            }
            // WorldPipelineBuildParams contains a 32-bit count, alignment padding and six pointers.
            var params = allocAndTrack(blocks, 56).putInt(count).putInt(0);
            for (var array : List.of(names, ids, inputs, outputs, counts, values))
                params.putLong(MemoryUtil.memAddress(array.flip()));
            return Pipeline.buildNative(MemoryUtil.memAddress(params.flip()), runtimeOnly);
        } finally {
            for (ByteBuffer buffer : blocks) MemoryUtil.memFree(buffer);
        }
    }

    private long imageList(List<ByteBuffer> blocks, List<ImageConfig> ports) {
        if (ports.isEmpty()) return 0;
        var buffer = allocAndTrack(blocks, ports.size() * 4);
        for (var port : ports) buffer.putInt(imageId(port));
        return MemoryUtil.memAddress(buffer.flip());
    }

    private static long utf8(List<ByteBuffer> blocks, String value) {
        ByteBuffer buffer = MemoryUtil.memUTF8(value);
        blocks.add(buffer);
        return MemoryUtil.memAddress(buffer);
    }

    private static ByteBuffer allocAndTrack(List<ByteBuffer> allocatedBuffers, int size) {
        ByteBuffer buffer = MemoryUtil.memAlloc(size);
        allocatedBuffers.add(buffer);
        return buffer;
    }
}
