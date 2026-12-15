package com.radiance.client.pipeline;

import static com.radiance.client.pipeline.PipelineAssembler.DLSS_MODULE_NAME;
import static com.radiance.client.pipeline.PipelineAssembler.DLSS_SR_MODULE_NAME;
import static com.radiance.client.pipeline.PipelineAssembler.XESS_MODULE_NAME;
import static com.radiance.client.pipeline.ShaderPackRepository.RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE;
import static com.radiance.client.pipeline.ShaderPackRepository.isWorldPathTracingModule;
import static com.radiance.client.pipeline.ShaderPackRepository.isWorldPathTracingModuleName;
import static com.radiance.client.pipeline.ShaderPackRepository.normalizeRetiredBuiltInPackPath;

import com.radiance.client.RadianceClient;
import com.radiance.client.option.SettingsFile;
import com.radiance.client.pipeline.Pipeline.PipelineConfigStorage;
import com.radiance.client.pipeline.Pipeline.PipelineStorage;
import com.radiance.client.pipeline.Pipeline.PresetStoredModule;
import com.radiance.client.pipeline.Pipeline.StoredAttribute;
import com.radiance.client.pipeline.Pipeline.StoredConnection;
import com.radiance.client.pipeline.Pipeline.StoredModule;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import org.yaml.snakeyaml.DumperOptions;
import org.yaml.snakeyaml.LoaderOptions;
import org.yaml.snakeyaml.Yaml;
import org.yaml.snakeyaml.constructor.Constructor;

/** Pipeline YAML stores module settings. Each algorithm pack owns its dynamic keys. */
final class PipelineConfigStore {
    private static final Set<String> STORAGE_TYPES =
            Set.of(
                    PipelineConfigStorage.class.getName(),
                    PresetStoredModule.class.getName(),
                    PipelineStorage.class.getName(),
                    StoredModule.class.getName(),
                    StoredAttribute.class.getName(),
                    StoredConnection.class.getName());
    private final Path config;

    private record Encoded(Path path, String contents) {}

    private Encoded lastPreset, lastPack;

    PipelineConfigStore(Path folder) {
        config = folder.resolve("pipeline.yaml");
    }

    static Path sidecar(String configured) {
        Path file =
                ShaderPackRepository.resolveShaderPackPath(
                        normalizeRetiredBuiltInPackPath(configured));
        return file.resolveSibling(file.getFileName() + ".txt");
    }

    record Selection(String preset, List<PresetStoredModule> overrides, boolean migrate) {}

    Selection load() {
        if (!Files.exists(config)) return new Selection(null, List.of(), true);
        try {
            LoaderOptions options = new LoaderOptions();
            options.setTagInspector(tag -> STORAGE_TYPES.contains(tag.getClassName()));
            var yaml = new Yaml(new Constructor(PipelineConfigStorage.class, options));
            PipelineConfigStorage storage = yaml.load(Files.readString(config));
            if (storage == null) return new Selection(null, List.of(), true);
            storage.migrateLegacyFields();
            if ("PIPELINE".equalsIgnoreCase(storage.mode)) {
                String preset = inferPresetFromPipeline(storage.pipeline);
                RadianceClient.LOGGER.info("Migrated legacy pipeline to preset {}", preset);
                return new Selection(
                        preset, convertPipelineModulesToPresetOverrides(storage.pipeline), true);
            }
            String preset = migratePresetName(storage.presetName);
            var overrides =
                    storage.presetModules == null
                            ? List.<PresetStoredModule>of()
                            : storage.presetModules;
            boolean migrate =
                    !Objects.equals(preset, storage.presetName)
                            || hadRetiredBuiltInPackOverride(overrides)
                            || overrides.stream()
                                    .anyMatch(
                                            m ->
                                                    m != null
                                                            && !isWorldPathTracingModuleName(
                                                                    m.entryName)
                                                            && storesWorldPathTracingAttributes(m));
            return new Selection(preset, overrides, migrate);
        } catch (Exception failure) {
            RadianceClient.LOGGER.error(
                    "Cannot load {}. Keeping it intact and using defaults.", config, failure);
            return new Selection(null, List.of(), false);
        }
    }

    static void restore(List<Module> modules, List<PresetStoredModule> overrides) {
        for (var item : overrides) {
            if (item == null || item.entryName == null || item.attributes == null) continue;
            for (var module : modules) {
                if (Objects.equals(module.name, item.entryName)
                        || isWorldPathTracingModule(module)
                                && storesWorldPathTracingAttributes(item))
                    restoreAttributes(module, item.attributes);
            }
        }
    }

    private static boolean storesWorldPathTracingAttributes(PresetStoredModule override) {
        if (isWorldPathTracingModuleName(override.entryName)) return true;
        return override.attributes != null
                && override.attributes.stream()
                        .anyMatch(
                                attribute ->
                                        attribute != null
                                                && attribute.name != null
                                                && attribute.name.startsWith(
                                                        "render_pipeline.module.ray_tracing.attribute."));
    }

    private static void restoreAttributes(Module module, List<StoredAttribute> attributes) {
        // Only declared static keys can come from YAML. Pack-local keys are loaded after selection.
        if (module.attributeConfigs == null) return;
        for (var stored : attributes) {
            if (stored == null || stored.name == null || stored.value == null) continue;
            for (var config : module.attributeConfigs) {
                if (!stored.name.equals(config.name)
                        || (stored.type != null && !stored.type.equals(config.type))) continue;
                config.value =
                        stored.name.equals(RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE)
                                ? normalizeRetiredBuiltInPackPath(stored.value)
                                : stored.value;
                break;
            }
        }
    }

    // Compare values as loaded, not the spelling or order in a user's files. In
    // particular a slider in the preset must not reformat a pack's settings.
    void published(String preset, List<Module> modules, boolean persist) {
        Encoded pack = null;
        var storage = new PipelineConfigStorage();
        storage.mode = "PRESET";
        storage.presetName = preset;
        storage.presetModules = new ArrayList<>();
        for (Module module : modules) {
            var entry = new PresetStoredModule();
            entry.entryName = module.name;
            entry.attributes = new ArrayList<>();
            boolean world = isWorldPathTracingModule(module);
            var fixed = ShaderPackRepository.staticNames(module);
            var dynamic = new java.util.TreeMap<String, String>();
            if (module.attributeConfigs != null)
                for (var attr : module.attributeConfigs) {
                    if (world && !fixed.contains(attr.name)) {
                        String value = Objects.requireNonNullElse(attr.value, "");
                        if (attr.name.indexOf('=') >= 0
                                || attr.name.isBlank()
                                || hasLineBreak(attr.name)
                                || hasLineBreak(value))
                            throw new IllegalArgumentException(
                                    "Invalid pack setting: " + attr.name);
                        dynamic.put(attr.name, value);
                        continue;
                    }
                    var stored = new StoredAttribute();
                    stored.name = attr.name;
                    stored.type = attr.type;
                    stored.value = attr.value;
                    entry.attributes.add(stored);
                }
            storage.presetModules.add(entry);
            if (world) {
                var text = new StringBuilder();
                dynamic.forEach((k, v) -> text.append(k).append('=').append(v).append('\n'));
                pack =
                        new Encoded(
                                sidecar(ShaderPackRepository.configured(module)), text.toString());
            }
        }
        storage.presetModules.sort(Comparator.comparing(m -> m.entryName));
        DumperOptions options = new DumperOptions();
        options.setDefaultFlowStyle(DumperOptions.FlowStyle.BLOCK);
        options.setPrettyFlow(true);
        options.setIndent(2);
        var layout = new Encoded(config, new Yaml(options).dump(storage));
        if (persist) {
            if (pack != null && !pack.equals(lastPack))
                SettingsFile.writeText(pack.path, pack.contents);
            if (!layout.equals(lastPreset)) SettingsFile.writeText(layout.path, layout.contents);
        }
        lastPreset = layout;
        lastPack = pack;
    }

    private static boolean hasLineBreak(String value) {
        return value.indexOf('\r') >= 0 || value.indexOf('\n') >= 0;
    }

    static List<String> applyPackSettingsFile(
            Path storagePath, List<AttributeConfig> targetAttributes) {
        if (storagePath == null || !Files.exists(storagePath) || targetAttributes == null) {
            return List.of();
        }
        Map<String, String> storedValues = new HashMap<>();
        try {
            for (String line : Files.readAllLines(storagePath, StandardCharsets.UTF_8)) {
                if (line == null || line.isBlank()) {
                    continue;
                }
                int separatorIndex = line.indexOf('=');
                if (separatorIndex <= 0) {
                    continue;
                }
                String key = line.substring(0, separatorIndex).trim();
                if (key.isEmpty()) {
                    continue;
                }
                storedValues.put(key, line.substring(separatorIndex + 1));
            }
        } catch (IOException e) {
            RadianceClient.LOGGER.error(
                    "Error while loading shader attribute storage: {}", storagePath, e);
            return List.of();
        }
        if (storedValues.isEmpty()) {
            return List.of();
        }
        Set<String> appliedKeys = new HashSet<>();
        for (AttributeConfig attributeConfig : targetAttributes) {
            if (attributeConfig == null || attributeConfig.name == null) {
                continue;
            }
            if (!storedValues.containsKey(attributeConfig.name)) {
                continue;
            }
            attributeConfig.value = storedValues.get(attributeConfig.name);
            appliedKeys.add(attributeConfig.name);
        }
        List<String> droppedKeys = new ArrayList<>();
        for (String key : storedValues.keySet()) {
            if (!appliedKeys.contains(key)) {
                droppedKeys.add(key);
            }
        }
        if (!droppedKeys.isEmpty()) {
            Collections.sort(droppedKeys);
            RadianceClient.LOGGER.warn(
                    "Dropped unmigratable shader pack attributes from {}: {}",
                    storagePath,
                    droppedKeys);
        }
        return droppedKeys;
    }

    static void migrateRetiredPackSettingsFileIfNeeded(Path defaultSettingsPath) {
        if (defaultSettingsPath == null
                || defaultSettingsPath.getFileName() == null
                || !"default.zip.txt".equals(defaultSettingsPath.getFileName().toString())
                || Files.exists(defaultSettingsPath)
                || defaultSettingsPath.getParent() == null) {
            return;
        }
        Path parent = defaultSettingsPath.getParent();
        for (String pack : ShaderPackRepository.RETIRED_BUILT_IN_PACK_NAMES) {
            Path legacyFile = parent.resolve(pack + ".txt");
            if (!Files.isRegularFile(legacyFile)) {
                continue;
            }
            try {
                Files.createDirectories(parent);
                Files.copy(legacyFile, defaultSettingsPath, StandardCopyOption.REPLACE_EXISTING);
                RadianceClient.LOGGER.info(
                        "Migrated retired shader pack settings {} -> {}",
                        legacyFile,
                        defaultSettingsPath);
            } catch (IOException e) {
                RadianceClient.LOGGER.warn(
                        "Failed to migrate retired shader pack settings {} -> {}",
                        legacyFile,
                        defaultSettingsPath,
                        e);
            }
            return;
        }
    }

    static String inferPresetFromPipeline(PipelineStorage pipelineStorage) {
        if (pipelineStorage != null && pipelineStorage.modules != null) {
            boolean hasDlssRr = false;
            boolean hasDlssSr = false;
            boolean hasXess = false;
            for (StoredModule module : pipelineStorage.modules) {
                if (module == null) {
                    continue;
                }
                if (DLSS_MODULE_NAME.equals(module.entryName)) {
                    hasDlssRr = true;
                } else if (DLSS_SR_MODULE_NAME.equals(module.entryName)) {
                    hasDlssSr = true;
                } else if (XESS_MODULE_NAME.equals(module.entryName)) {
                    hasXess = true;
                }
            }
            if (hasDlssRr) {
                return Presets.RT_DLSSRR.key;
            }
            if (hasDlssSr) {
                return Presets.RT_NRD_DLSS.key;
            }
            if (hasXess) {
                return Presets.RT_NRD_XESS.key;
            }
        }
        return Presets.RT_NRD_FSR.key;
    }

    static List<PresetStoredModule> convertPipelineModulesToPresetOverrides(
            PipelineStorage pipelineStorage) {
        if (pipelineStorage == null || pipelineStorage.modules == null) {
            return List.of();
        }
        List<PresetStoredModule> result = new ArrayList<>();
        for (StoredModule storedModule : pipelineStorage.modules) {
            if (storedModule == null || storedModule.entryName == null) {
                continue;
            }
            PresetStoredModule converted = new PresetStoredModule();
            converted.entryName = storedModule.entryName;
            converted.attributes = storedModule.attributes;
            result.add(converted);
        }
        return result;
    }

    static String migratePresetName(String storedPresetName) {
        if (storedPresetName == null || storedPresetName.isEmpty()) {
            return null;
        }
        if (Presets.find(storedPresetName) != null) {
            return storedPresetName;
        }
        return Presets.RT_NRD_FSR.key;
    }

    private static boolean hadRetiredBuiltInPackOverride(List<PresetStoredModule> overrides) {
        if (overrides == null) {
            return false;
        }
        for (PresetStoredModule storedModule : overrides) {
            if (storedModule == null || !storesWorldPathTracingAttributes(storedModule)) {
                continue;
            }
            if (storedModule.attributes == null) {
                continue;
            }
            for (StoredAttribute attr : storedModule.attributes) {
                if (attr == null
                        || !RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE.equals(attr.name)
                        || attr.value == null
                        || attr.value.trim().isEmpty()) {
                    continue;
                }
                String normalized = normalizeRetiredBuiltInPackPath(attr.value);
                if (!Objects.equals(normalized, attr.value.trim())) {
                    return true;
                }
            }
        }
        return false;
    }
}
