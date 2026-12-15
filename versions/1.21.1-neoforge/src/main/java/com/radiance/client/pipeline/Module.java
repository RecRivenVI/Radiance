package com.radiance.client.pipeline;

import com.radiance.client.pipeline.config.AttributeConfig;
import com.radiance.client.pipeline.config.ImageConfig;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import net.minecraft.network.chat.Component;

public class Module {

    public String name;
    public List<ImageConfig> inputImageConfigs;
    public List<ImageConfig> outputImageConfigs;
    public List<AttributeConfig> attributeConfigs;
    public List<AttributeConfig> staticAttributeConfigs;
    public Map<String, String> dynamicTranslations = new HashMap<>();
    public String dynamicAttributeStoragePath;

    AttributeConfig getAttribute(String key) {
        if (attributeConfigs != null)
            for (var attr : attributeConfigs) if (key.equals(attr.name)) return attr;
        return null;
    }

    Module forEditing() {
        Module copy = new Module();
        copy.name = name;
        // Ports and the module schema are read-only. Each editor owns its values and translations.
        copy.inputImageConfigs = inputImageConfigs;
        copy.outputImageConfigs = outputImageConfigs;
        copy.staticAttributeConfigs = staticAttributeConfigs;
        copy.attributeConfigs = copyAttributeConfigs(attributeConfigs);
        copy.dynamicTranslations.putAll(dynamicTranslations);
        copy.dynamicAttributeStoragePath = dynamicAttributeStoragePath;
        return copy;
    }

    void restoreEdits(Module previous) {
        for (var value : attributeConfigs)
            for (var old : previous.attributeConfigs)
                if (value.name.equals(old.name) && Objects.equals(value.type, old.type)) {
                    value.value = old.value;
                    break;
                }
    }

    boolean sameSettings(Module other) {
        if (!Objects.equals(name, other.name)
                || attributeConfigs.size() != other.attributeConfigs.size()) return false;
        for (int i = 0; i < attributeConfigs.size(); i++) {
            var value = attributeConfigs.get(i);
            var prior = other.attributeConfigs.get(i);
            if (!Objects.equals(value.name, prior.name)
                    || !Objects.equals(value.type, prior.type)
                    || !Objects.equals(value.value, prior.value)) return false;
        }
        return true;
    }

    @Override
    public String toString() {
        return "name: "
                + name
                + ", inputImageConfigs: "
                + inputImageConfigs
                + ", outputImageConfigs: "
                + outputImageConfigs
                + ", attributeConfigs: "
                + attributeConfigs;
    }

    public static List<AttributeConfig> copyAttributeConfigs(List<AttributeConfig> source) {
        List<AttributeConfig> copy = new ArrayList<>();
        if (source == null) {
            return copy;
        }
        for (AttributeConfig attributeConfig : source) {
            if (attributeConfig == null) {
                continue;
            }
            AttributeConfig cloned = new AttributeConfig();
            cloned.type = attributeConfig.type;
            cloned.name = attributeConfig.name;
            cloned.value = attributeConfig.value;
            copy.add(cloned);
        }
        return copy;
    }

    void refreshAttributeConfigs(List<AttributeConfig> refreshed, boolean preserveReferences) {
        if (!preserveReferences || attributeConfigs == null) {
            attributeConfigs = refreshed;
            return;
        }
        Map<String, AttributeConfig> current = new HashMap<>();
        for (var attribute : attributeConfigs) current.put(attribute.name, attribute);
        List<AttributeConfig> active = new ArrayList<>(refreshed.size());
        for (var attribute : refreshed) {
            var previous = current.get(attribute.name);
            if (previous != null && Objects.equals(previous.type, attribute.type)) {
                previous.value = attribute.value;
                active.add(previous);
            } else {
                active.add(attribute);
            }
        }
        attributeConfigs = active;
    }

    public Component translateText(String key) {
        if (key == null || key.isEmpty()) {
            return Component.empty();
        }
        String translated = dynamicTranslations.get(key);
        return translated != null ? Component.literal(translated) : Component.translatable(key);
    }

    public ImageConfig getInputImageConfig(String name) {
        for (ImageConfig imageConfig : inputImageConfigs) {
            if (imageConfig.name.equals(name)) {
                return imageConfig;
            }
        }
        throw new RuntimeException("No such image config: " + name);
    }

    public ImageConfig getOutputImageConfig(String name) {
        for (ImageConfig imageConfig : outputImageConfigs) {
            if (imageConfig.name.equals(name)) {
                return imageConfig;
            }
        }
        throw new RuntimeException("No such image config: " + name);
    }
}
