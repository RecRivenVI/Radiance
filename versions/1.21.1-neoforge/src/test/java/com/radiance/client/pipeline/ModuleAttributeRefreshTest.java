package com.radiance.client.pipeline;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.client.pipeline.config.AttributeConfig;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

class ModuleAttributeRefreshTest {
    private static AttributeConfig attribute(String name, String type, String value) {
        AttributeConfig attribute = new AttributeConfig();
        attribute.name = name;
        attribute.type = type;
        attribute.value = value;
        return attribute;
    }

    @Test
    void refreshKeepsBothOpenEditorsAttachedToTheActivePack(@TempDir Path directory)
            throws Exception {
        String coverageKey = "render_pipeline.module.ray_tracing.attribute.coverage_mode";
        String guidesKey = "render_pipeline.module.ray_tracing.attribute.optical_guides";
        String type =
                "enum:"
                        + coverageKey
                        + ".stochastic-"
                        + coverageKey
                        + ".layered-"
                        + coverageKey
                        + ".blend";
        var coverage = attribute(coverageKey, type, coverageKey + ".stochastic");
        var guides = attribute(guidesKey, "bool", "render_pipeline.true");
        Module module = new Module();
        module.attributeConfigs = List.of(coverage, guides);
        module.refreshAttributeConfigs(Module.copyAttributeConfigs(module.attributeConfigs), true);
        coverage.value = coverageKey + ".layered";
        guides.value = "render_pipeline.false";
        module.refreshAttributeConfigs(Module.copyAttributeConfigs(module.attributeConfigs), true);
        assertSame(coverage, module.attributeConfigs.get(0));
        assertSame(guides, module.attributeConfigs.get(1));
        Path sidecar = directory.resolve("default.zip.txt");
        Files.writeString(
                sidecar,
                coverageKey
                        + "="
                        + module.attributeConfigs.get(0).value
                        + "\n"
                        + guidesKey
                        + "="
                        + module.attributeConfigs.get(1).value
                        + "\n");
        var restoredCoverage = attribute(coverageKey, type, coverageKey + ".stochastic");
        var restoredGuides = attribute(guidesKey, "bool", "render_pipeline.true");
        PipelineConfigStore.applyPackSettingsFile(
                sidecar, List.of(restoredCoverage, restoredGuides));
        assertEquals(coverageKey + ".layered", restoredCoverage.value);
        assertEquals("render_pipeline.false", restoredGuides.value);
    }

    @Test
    void switchingPackOrAttributeTypeDoesNotReuseStaleEditors() {
        var original = attribute("coverage", "bool", "render_pipeline.true");
        Module module = new Module();
        module.attributeConfigs = List.of(original);
        var switched = attribute("coverage", "bool", "render_pipeline.false");
        module.refreshAttributeConfigs(List.of(switched), false);
        assertSame(switched, module.attributeConfigs.getFirst());
        var changedType = attribute("coverage", "int_range:0-2", "2");
        module.refreshAttributeConfigs(List.of(changedType), true);
        assertSame(changedType, module.attributeConfigs.getFirst());
    }
}
