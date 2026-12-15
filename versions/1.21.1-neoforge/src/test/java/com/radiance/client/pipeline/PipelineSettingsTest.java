package com.radiance.client.pipeline;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.client.pipeline.config.AttributeConfig;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.FileTime;
import java.util.List;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

class PipelineSettingsTest {
    @Test
    void aDraftCanRevertWithoutMutatingThePublishedGraph() {
        Module module = load("ray_tracing");
        var value =
                attribute(
                        "render_pipeline.module.ray_tracing.attribute.diagnostic",
                        "render_pipeline.true");
        module.attributeConfigs.add(value);
        var live = new Pipeline(Presets.RT_NRD_FSR, List.of(module));
        var edit = new Pipeline.Editor(live);
        assertFalse(edit.changed());
        var attr = edit.packAttributes().getFirst();
        assertNotSame(value, attr);
        attr.value = "render_pipeline.false";
        assertEquals("render_pipeline.true", value.value);
        assertTrue(edit.changed());
        edit.selectPreset(Presets.RT_NRD_FSR.key);
        assertSame(attr, edit.packAttributes().getFirst());
        attr.value = value.value;
        assertFalse(edit.changed());
        assertDoesNotThrow(edit::apply);
    }

    @Test
    void storageSeparatesStaticKeysFromPackOptionsAndAvoidsIdenticalWrites(@TempDir Path root)
            throws Exception {
        Module module = load("ray_tracing");
        Path external = root.resolve("my custom pack");
        var path = module.getAttribute(ShaderPackRepository.RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
        path.value = external.toString();
        var setting = attribute("test.option", "render_pipeline.false");
        module.attributeConfigs.add(setting);
        var storage = new PipelineConfigStore(root);
        String preset = Presets.RT_DLSSRR.key;
        storage.published(preset, List.of(module), true);
        Path yaml = root.resolve("pipeline.yaml"), pack = root.resolve("my custom pack.txt");
        assertTrue(
                Files.readString(yaml)
                        .startsWith(
                                "!!com.radiance.client.pipeline.Pipeline$PipelineConfigStorage"));
        assertFalse(Files.readString(yaml).contains(setting.name));
        assertEquals("test.option=render_pipeline.false\n", Files.readString(pack));
        var read = storage.load();
        assertEquals(preset, read.preset());
        assertFalse(read.migrate());
        var world = load("ray_tracing");
        PipelineConfigStore.restore(List.of(world), read.overrides());
        assertEquals(external.toString(), world.getAttribute(path.name).value);
        assertNull(world.getAttribute(setting.name));
        FileTime stamp = FileTime.fromMillis(1000000000000L);
        Files.setLastModifiedTime(yaml, stamp);
        Files.setLastModifiedTime(pack, stamp);
        storage.published(preset, List.of(module), true);
        assertEquals(stamp, Files.getLastModifiedTime(pack));
        setting.value = "render_pipeline.true";
        storage.published(preset, List.of(module), true);
        assertEquals("test.option=render_pipeline.true\n", Files.readString(pack));
        assertEquals(stamp, Files.getLastModifiedTime(yaml));
        setting.value = "bad\nother=true";
        assertThrows(
                IllegalArgumentException.class,
                () -> storage.published(preset, List.of(module), true));
        assertEquals("test.option=render_pipeline.true\n", Files.readString(pack));
    }

    @Test
    void legacyTaggedPipelineMigratesWithoutLosingPack(@TempDir Path dir) throws Exception {
        Files.writeString(
                dir.resolve("pipeline.yaml"),
                """
                !!com.radiance.client.pipeline.Pipeline$PipelineConfigStorage
                modules:
                  - entryName: render_pipeline.module.dlss.name
                  - entryName: render_pipeline.module.ray_tracing.name
                    attributes:
                      - name: render_pipeline.module.ray_tracing.attribute.shader_pack_path
                        value: shaderpacks/custom.zip
                """);
        var selected = new PipelineConfigStore(dir).load();
        assertEquals(Presets.RT_DLSSRR.key, selected.preset());
        assertTrue(selected.migrate());
        Module world = load("ray_tracing");
        PipelineConfigStore.restore(List.of(world), selected.overrides());
        assertEquals("shaderpacks/custom.zip", ShaderPackRepository.configured(world));
    }

    @Test
    void aMissingPackDoesNotChangeTheRunningSelectionButColdStartupCanRecover(@TempDir Path root) {
        var world = load("ray_tracing");
        var selected =
                world.getAttribute(ShaderPackRepository.RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
        String missing = root.resolve("missing.zip").toString();
        selected.value = missing;
        assertEquals(
                ShaderPackRepository.Availability.KEEP_RUNNING,
                ShaderPackRepository.prepare(world, false));
        assertEquals(missing, selected.value);
        assertEquals(
                ShaderPackRepository.Availability.RESET_DEFAULT,
                ShaderPackRepository.prepare(world, true));
        assertTrue(ShaderPackRepository.isBuiltInDefaultPackPath(selected.value));
        assertEquals(
                ShaderPackRepository.Availability.READY,
                ShaderPackRepository.prepare(world, false));
    }

    @Test
    void invalidYamlDoesNotRequestARewrite(@TempDir Path dir) throws Exception {
        Path yaml = dir.resolve("pipeline.yaml");
        Files.writeString(yaml, "mode: [invalid");
        var selection = new PipelineConfigStore(dir).load();
        assertFalse(selection.migrate());
        assertNull(selection.preset());
        assertEquals("mode: [invalid", Files.readString(yaml));
    }

    @Test
    void editingOneFileKeepsTheOtherFilesOriginalFormatting(@TempDir Path dir) throws Exception {
        var world = load("ray_tracing");
        var tone = load("tone_mapping");
        var pack = dir.resolve("demo.zip");
        world.getAttribute(ShaderPackRepository.RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE).value =
                pack.toString();
        var dynamic = attribute("demo.a", "1");
        world.attributeConfigs.add(dynamic);
        world.attributeConfigs.add(attribute("demo.z", "2"));
        var file = PipelineConfigStore.sidecar(pack.toString());
        Files.writeString(file, "demo.z=2\ndemo.a=1\n");
        var yaml = dir.resolve("pipeline.yaml");
        var store = new PipelineConfigStore(dir);
        var graph = List.of(world, tone);
        String name = Presets.RT_NRD_FSR.key;
        store.published(name, graph, false);
        assertFalse(Files.exists(yaml));
        tone.getAttribute("render_pipeline.module.tone_mapping.attribute.saturation").value =
                "0.00";
        store.published(name, graph, true);
        assertEquals("demo.z=2\ndemo.a=1\n", Files.readString(file));
        var withComment = "# User settings\n" + Files.readString(yaml);
        Files.writeString(yaml, withComment);
        dynamic.value = "3";
        store.published(name, graph, true);
        assertEquals(withComment, Files.readString(yaml));
        assertEquals("demo.a=3\ndemo.z=2\n", Files.readString(file));
    }

    private static Module load(String name) {
        return new ModuleEntry(
                        "render_pipeline.module." + name + ".name", "modules/" + name + ".yaml")
                .loadModule();
    }

    private static AttributeConfig attribute(String name, String value) {
        var attribute = new AttributeConfig();
        attribute.name = name;
        attribute.type = "bool";
        attribute.value = value;
        return attribute;
    }
}
