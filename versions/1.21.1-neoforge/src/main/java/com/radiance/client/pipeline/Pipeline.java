package com.radiance.client.pipeline;

import com.radiance.api.render.RenderPlatform;
import com.radiance.client.RadianceClient;
import com.radiance.client.constant.VulkanConstants;
import com.radiance.client.option.Options;
import com.radiance.client.pipeline.config.AttributeConfig;
import com.radiance.client.pipeline.config.ImageConfig;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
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
import java.util.Locale;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import net.minecraft.client.Minecraft;
import net.minecraft.locale.Language;
import org.lwjgl.system.MemoryUtil;
import org.yaml.snakeyaml.DumperOptions;
import org.yaml.snakeyaml.LoaderOptions;
import org.yaml.snakeyaml.Yaml;
import org.yaml.snakeyaml.constructor.Constructor;
import org.yaml.snakeyaml.inspector.TagInspector;

public class Pipeline {

    public static Pipeline INSTANCE = new Pipeline();
    private static final String RAY_TRACING_MODULE_NAME = "render_pipeline.module.ray_tracing.name";
    private static final String RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE =
            "render_pipeline.module.ray_tracing.attribute.shader_pack_path";
    private static final String DEFAULT_RAY_TRACING_SHADER_PACK_PATH =
            "shaders/world/ray_tracing/default.zip";
    private static final String INTERNAL_RAY_TRACING_SHADER_PACK_PATH =
            DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
    private static final String INTERNAL_SHADER_PACK_DIRECTORY = "shaders/world/ray_tracing";
    private static final Set<String> RETIRED_BUILT_IN_PACK_NAMES =
            Set.of(
                    "vanilla-pt.zip",
                    "advanced.zip",
                    "wavefront.zip",
                    "wavefront-media.zip",
                    "wavefront-nrd.zip",
                    "restir-di.zip");
    private static final String MINECRAFT_SHADER_PACK_DIRECTORY = "shaderpacks";
    private static final String SHADER_PACK_CONFIG_FILE = "configs.json";
    private static final String SHADER_PACK_MANIFEST_KEY = "radiance";
    private static final String SHADER_PACK_MANIFEST_TYPE_KEY = "shader_pack";
    private static final String SHADER_PACK_MANIFEST_DISPLAY_NAME_KEY = "display_name";
    private static final String SHADER_PACK_MANIFEST_DISPLAY_NAME_KEY_KEY = "display_name_key";
    private static final String DLSS_SR_MODULE_NAME = "render_pipeline.module.dlss_sr.name";
    private static final String DLSS_MODULE_NAME = "render_pipeline.module.dlss.name";
    private static final String NRD_MODULE_NAME = "render_pipeline.module.nrd.name";
    private static final String TEMPORAL_ACCUMULATION_MODULE_NAME =
            "render_pipeline.module.temporal_accumulation.name";
    private static final String FSR3_MODULE_NAME = "render_pipeline.module.fsr_upscaler.name";
    private static final String XESS_MODULE_NAME = "render_pipeline.module.xess_sr.name";
    private static final String TONE_MAPPING_MODULE_NAME =
            "render_pipeline.module.tone_mapping.name";
    private static final String POST_RENDER_MODULE_NAME = "render_pipeline.module.post_render.name";
    private static Path PIPELINE_CONFIG_PATH = null;
    private static volatile String lastShaderPackValidationError = null;
    private final List<Module> modules = new ArrayList<>();
    private final Map<ImageConfig, List<ImageConfig>> moduleConnections = new HashMap<>();
    private Map<String, ModuleEntry> moduleEntries;

    private String activePresetName = null;

    private Pipeline() {}

    public record ShaderPackChoice(String id, String displayName, String relativePath) {}

    public static void initFolderPath(Path folderPath) {
        PIPELINE_CONFIG_PATH = folderPath.resolve("pipeline.yaml");
    }

    public static void reloadAllModuleEntries() {
        try {
            INSTANCE.moduleEntries = ModuleEntry.loadAllModuleEntries();
        } catch (Exception e) {
            throw new RuntimeException(e);
        }
    }

    public static void clear() {
        INSTANCE.modules.clear();
        INSTANCE.moduleConnections.clear();
    }

    public static Module addModule(String name) {
        if (!isModuleAvailable(name)) {
            throw new RuntimeException("Module with name " + name + " is not available.");
        }

        ModuleEntry moduleEntry = INSTANCE.moduleEntries.get(name);
        if (moduleEntry == null) {
            throw new RuntimeException("Module with name " + name + " not found.");
        }

        Module module = moduleEntry.loadModule();
        if (module == null) {
            throw new RuntimeException("Module with name " + name + " not found.");
        }
        getModuleAttributes(module);
        INSTANCE.modules.add(module);

        return module;
    }

    public static boolean isModuleAvailable(String moduleName) {
        if (moduleName == null || moduleName.isEmpty()) {
            return false;
        }
        if (INSTANCE.moduleEntries == null || !INSTANCE.moduleEntries.containsKey(moduleName)) {
            return false;
        }
        return isNativeModuleAvailable(moduleName);
    }

    private static boolean areModulesAvailable(String... moduleNames) {
        if (moduleNames == null || moduleNames.length == 0) {
            return false;
        }
        for (String moduleName : moduleNames) {
            if (!isModuleAvailable(moduleName)) {
                return false;
            }
        }
        return true;
    }

    public static boolean isPresetAvailable(String presetName) {
        String worldModule = RAY_TRACING_MODULE_NAME;
        if (Objects.equals(presetName, Presets.RT_DLSSRR.key)) {
            return areModulesAvailable(
                    worldModule,
                    DLSS_MODULE_NAME,
                    TONE_MAPPING_MODULE_NAME,
                    POST_RENDER_MODULE_NAME);
        }

        if (Objects.equals(presetName, Presets.RT_NRD_DLSS.key)) {
            return areModulesAvailable(
                    worldModule,
                    NRD_MODULE_NAME,
                    DLSS_SR_MODULE_NAME,
                    TONE_MAPPING_MODULE_NAME,
                    POST_RENDER_MODULE_NAME);
        }
        if (Objects.equals(presetName, Presets.RT_NRD_FSR.key)) {
            return areModulesAvailable(
                    worldModule,
                    NRD_MODULE_NAME,
                    FSR3_MODULE_NAME,
                    TONE_MAPPING_MODULE_NAME,
                    POST_RENDER_MODULE_NAME);
        }

        if (Objects.equals(presetName, Presets.RT_NRD_XESS.key)) {
            return areModulesAvailable(
                    worldModule,
                    NRD_MODULE_NAME,
                    XESS_MODULE_NAME,
                    TONE_MAPPING_MODULE_NAME,
                    POST_RENDER_MODULE_NAME);
        }

        return false;
    }

    private static String getBestAvailablePresetName() {
        if (isPresetAvailable(Presets.RT_NRD_FSR.key)) {
            return Presets.RT_NRD_FSR.key;
        }
        if (isPresetAvailable(Presets.RT_NRD_DLSS.key)) {
            return Presets.RT_NRD_DLSS.key;
        }
        if (isPresetAvailable(Presets.RT_NRD_XESS.key)) {
            return Presets.RT_NRD_XESS.key;
        }
        if (isPresetAvailable(Presets.RT_DLSSRR.key)) {
            return Presets.RT_DLSSRR.key;
        }
        return null;
    }

    private static void assembleBestAvailablePreset(String reason) {
        String fallbackPresetName = getBestAvailablePresetName();
        if (fallbackPresetName == null) {
            throw new RuntimeException("No compatible preset is available.");
        }

        if (reason != null && !reason.isEmpty()) {
            RadianceClient.LOGGER.warn("{} Fallback preset: {}", reason, fallbackPresetName);
        }
        assemblePresetByKeyInternal(fallbackPresetName);
    }

    public static Module addModule(Module module) {
        INSTANCE.modules.add(module);

        return module;
    }

    public static void connect(ImageConfig src, ImageConfig dst) {
        if (!Objects.equals(src.format, dst.format)) {
            throw new RuntimeException(
                    "Connected format does not match: " + src.format + " != " + dst.format);
        }
        if (!INSTANCE.moduleConnections.containsKey(src)) {
            INSTANCE.moduleConnections.put(src, new ArrayList<>());
        }
        INSTANCE.moduleConnections.get(src).add(dst);
    }

    public static void connectOutput(ImageConfig src) {
        if (!Objects.equals(src.format, "R8G8B8A8_UNORM")) {
            throw new RuntimeException("Invalid output format.");
        }
        src.finalOutput = true;
    }

    private static boolean isWorldPathTracingModuleName(String moduleName) {
        return Objects.equals(moduleName, RAY_TRACING_MODULE_NAME);
    }

    private static boolean isWorldPathTracingModule(Module module) {
        return module != null && isWorldPathTracingModuleName(module.name);
    }

    static String normalizeRetiredBuiltInPackPath(String configuredPath) {
        String trimmed = configuredPath == null ? "" : configuredPath.trim();
        if (trimmed.isEmpty()) {
            return DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
        }
        String slash = trimmed.replace('\\', '/');
        String lower = slash.toLowerCase(Locale.ROOT);
        String prefix = INTERNAL_SHADER_PACK_DIRECTORY + "/";
        if (lower.startsWith(prefix)) {
            String fileName = lower.substring(prefix.length());
            if ("default.zip".equals(fileName) || RETIRED_BUILT_IN_PACK_NAMES.contains(fileName)) {
                return DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
            }
        }
        if (RadianceClient.radianceDir != null) {
            try {
                Path internalDir = getInternalShaderPackDirectory();
                Path resolved = Path.of(trimmed);
                if (!resolved.isAbsolute()) {
                    resolved = RadianceClient.radianceDir.resolve(resolved);
                }
                resolved = resolved.toAbsolutePath().normalize();
                if (internalDir != null
                        && resolved.getParent() != null
                        && resolved.getParent().equals(internalDir)
                        && resolved.getFileName() != null) {
                    String name = resolved.getFileName().toString().toLowerCase(Locale.ROOT);
                    if ("default.zip".equals(name) || RETIRED_BUILT_IN_PACK_NAMES.contains(name)) {
                        return DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
                    }
                }
            } catch (Exception ignored) {
            }
        }
        return trimmed;
    }

    static boolean isBuiltInDefaultPackPath(String configuredPath) {
        String raw = configuredPath == null ? "" : configuredPath.trim();
        if (raw.isEmpty()) {
            return true;
        }
        String normalized = normalizeRetiredBuiltInPackPath(raw);
        if (DEFAULT_RAY_TRACING_SHADER_PACK_PATH.equalsIgnoreCase(normalized.replace('\\', '/'))) {
            return true;
        }
        try {
            return resolveShaderPackPath(normalized)
                    .equals(resolveShaderPackPath(DEFAULT_RAY_TRACING_SHADER_PACK_PATH));
        } catch (Exception ignored) {
            return false;
        }
    }

    public static List<ShaderPackChoice> getAvailableShaderPacks() {
        Map<String, ShaderPackChoice> discovered = new HashMap<>();
        scanShaderPackDirectory(discovered, getInternalShaderPackDirectory(), false);
        scanShaderPackDirectory(discovered, getMinecraftShaderPackDirectory(), true);

        List<ShaderPackChoice> shaderPacks = new ArrayList<>(discovered.values());
        shaderPacks.sort(
                Comparator.<ShaderPackChoice, Boolean>comparing(
                                choice -> !isInternalShaderPackChoice(choice))
                        .thenComparingInt(Pipeline::builtInShaderPackRank)
                        .thenComparing(choice -> choice.displayName().toLowerCase(Locale.ROOT))
                        .thenComparing(ShaderPackChoice::id));
        return Collections.unmodifiableList(shaderPacks);
    }

    private static AttributeConfig findAttribute(Module module, String name) {
        if (module == null || module.attributeConfigs == null) {
            return null;
        }
        for (AttributeConfig attributeConfig : module.attributeConfigs) {
            if (attributeConfig != null && Objects.equals(attributeConfig.name, name)) {
                return attributeConfig;
            }
        }
        return null;
    }

    public static Module getRayTracingModule() {
        for (Module module : INSTANCE.modules) {
            if (isWorldPathTracingModule(module)) return module;
        }
        return null;
    }

    /** Compact proxy records and distant LODs follow the active algorithm pack capabilities. */
    public static boolean supportsVoxyGeometry() {
        return activeWorldCapabilities().supportsDistantLodScene();
    }

    public static RenderPlatform.WorldCapabilities activeWorldCapabilities() {
        Module module = getRayTracingModule();
        if (module == null) {
            return new RenderPlatform.WorldCapabilities(false, false, false, false, false, false);
        }
        AttributeConfig path = findAttribute(module, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
        String rawValue = path == null || path.value == null ? "" : path.value.trim();
        if (isBuiltInDefaultPackPath(rawValue)) {
            return new RenderPlatform.WorldCapabilities(true, true, true, true, false, false);
        }
        return readExternalWorldCapabilities(rawValue);
    }

    private static RenderPlatform.WorldCapabilities readExternalWorldCapabilities(String rawPath) {
        Path resolved;
        try {
            resolved = resolveShaderPackPath(rawPath);
        } catch (Exception e) {
            return new RenderPlatform.WorldCapabilities(true, false, false, false, false, false);
        }
        if (validateAlgorithmManifestJava(resolved) != null) {
            return new RenderPlatform.WorldCapabilities(true, false, false, false, false, false);
        }
        Object config = loadShaderPackDocument(resolved, SHADER_PACK_CONFIG_FILE);
        if (!(config instanceof Map<?, ?> root)) {
            return new RenderPlatform.WorldCapabilities(true, false, false, false, false, false);
        }
        Boolean topSupportsCompact = optionalBooleanOrNull(root.get("supports_compact_geometry"));
        Object radianceObj = root.get(SHADER_PACK_MANIFEST_KEY);
        Map<?, ?> caps =
                radianceObj instanceof Map<?, ?> radianceMap
                                && radianceMap.get("capabilities") instanceof Map<?, ?> capMap
                        ? capMap
                        : null;
        if (caps == null) {
            return new RenderPlatform.WorldCapabilities(true, false, false, false, false, false);
        }
        Boolean capCompact = optionalBooleanOrNull(caps.get("compact_geometry"));
        boolean compact;
        if (capCompact != null) {
            if (Boolean.TRUE.equals(capCompact) && Boolean.FALSE.equals(topSupportsCompact)) {
                compact = false;
            } else {
                compact = capCompact;
            }
        } else {
            compact = Boolean.TRUE.equals(topSupportsCompact);
        }
        boolean distantLod =
                Boolean.TRUE.equals(optionalBooleanOrNull(caps.get("distant_lod_materials")));
        boolean nearFieldMask =
                Boolean.TRUE.equals(optionalBooleanOrNull(caps.get("near_field_mask_generation")));
        return new RenderPlatform.WorldCapabilities(
                true, compact, distantLod, nearFieldMask, false, false);
    }

    private static Boolean optionalBooleanOrNull(Object value) {
        if (value instanceof Boolean b) {
            return b;
        }
        if (value instanceof String s) {
            String trimmed = s.trim();
            if ("true".equalsIgnoreCase(trimmed)) {
                return Boolean.TRUE;
            }
            if ("false".equalsIgnoreCase(trimmed)) {
                return Boolean.FALSE;
            }
        }
        return null;
    }

    public static boolean isRayTracingShaderPackPathAttribute(
            Module module, AttributeConfig attributeConfig) {
        return isWorldPathTracingModule(module)
                && attributeConfig != null
                && Objects.equals(attributeConfig.name, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
    }

    public static boolean isRayTracingShaderPackAttribute(
            Module module, AttributeConfig attributeConfig) {
        if (isRayTracingShaderPackPathAttribute(module, attributeConfig)) {
            return true;
        }
        return isRayTracingShaderPackDynamicAttribute(module, attributeConfig);
    }

    public static boolean isRayTracingShaderPackDynamicAttribute(
            Module module, AttributeConfig attributeConfig) {
        if (module == null
                || attributeConfig == null
                || attributeConfig.name == null
                || (!Objects.equals(module.name, RAY_TRACING_MODULE_NAME))) {
            return false;
        }
        return !collectStaticAttributeNames(module).contains(attributeConfig.name);
    }

    public static List<AttributeConfig> getRayTracingShaderPackAttributes() {
        Module module = getRayTracingModule();
        if (module == null) {
            return List.of();
        }

        getModuleAttributes(module);
        List<AttributeConfig> attributes = new ArrayList<>();
        if (module.attributeConfigs == null) {
            return attributes;
        }
        for (AttributeConfig attributeConfig : module.attributeConfigs) {
            if (isRayTracingShaderPackDynamicAttribute(module, attributeConfig)) {
                attributes.add(attributeConfig);
            }
        }
        return attributes;
    }

    private static Path resolveShaderPackPath(String configuredPath) {
        String value = configuredPath == null ? "" : configuredPath.trim();
        Path shaderPackPath =
                value.isEmpty() ? Path.of(DEFAULT_RAY_TRACING_SHADER_PACK_PATH) : Path.of(value);
        if (!shaderPackPath.isAbsolute() && RadianceClient.radianceDir != null) {
            shaderPackPath = RadianceClient.radianceDir.resolve(shaderPackPath);
        }
        return shaderPackPath.toAbsolutePath().normalize();
    }

    private static Path getInternalShaderPackDirectory() {
        if (RadianceClient.radianceDir == null) {
            return null;
        }
        return RadianceClient.radianceDir
                .resolve(INTERNAL_SHADER_PACK_DIRECTORY)
                .toAbsolutePath()
                .normalize();
    }

    private static Path getMinecraftShaderPackDirectory() {
        Minecraft client = Minecraft.getInstance();
        if (client == null || client.gameDirectory == null) {
            return null;
        }

        Path shaderPackDirectory =
                client.gameDirectory.toPath().resolve(MINECRAFT_SHADER_PACK_DIRECTORY);
        try {
            Files.createDirectories(shaderPackDirectory);
        } catch (IOException e) {
            RadianceClient.LOGGER.warn(
                    "Failed to create shader pack directory: {}", shaderPackDirectory, e);
            return null;
        }
        return shaderPackDirectory.toAbsolutePath().normalize();
    }

    private static void scanShaderPackDirectory(
            Map<String, ShaderPackChoice> discovered, Path directory, boolean skipInternalPacks) {
        if (discovered == null || directory == null || !Files.isDirectory(directory)) {
            return;
        }

        try (var stream = Files.list(directory)) {
            stream.filter(Pipeline::isShaderPackCandidate)
                    .sorted(
                            Comparator.comparing(
                                    path -> path.getFileName().toString().toLowerCase(Locale.ROOT)))
                    .forEach(
                            path -> {
                                if (skipInternalPacks && isUnderInternalShaderPackDirectory(path)) {
                                    return;
                                }
                                if (!skipInternalPacks
                                        && path.getFileName() != null
                                        && RETIRED_BUILT_IN_PACK_NAMES.contains(
                                                path.getFileName()
                                                        .toString()
                                                        .toLowerCase(Locale.ROOT))) {
                                    return;
                                }
                                ShaderPackChoice choice = readShaderPackChoice(path);
                                if (choice != null) {
                                    discovered.putIfAbsent(choice.id(), choice);
                                }
                            });
        } catch (IOException e) {
            RadianceClient.LOGGER.warn("Failed to scan shader pack directory: {}", directory, e);
        }
    }

    private static boolean isShaderPackCandidate(Path path) {
        if (path == null) {
            return false;
        }
        if (Files.isDirectory(path)) {
            return true;
        }
        String fileName =
                path.getFileName() == null
                        ? ""
                        : path.getFileName().toString().toLowerCase(Locale.ROOT);
        return fileName.endsWith(".zip");
    }

    private static boolean isUnderInternalShaderPackDirectory(Path path) {
        Path internalDirectory = getInternalShaderPackDirectory();
        if (internalDirectory == null || path == null) {
            return false;
        }
        try {
            return path.toAbsolutePath().normalize().startsWith(internalDirectory);
        } catch (Exception e) {
            return false;
        }
    }

    private static boolean isInternalShaderPackChoice(ShaderPackChoice choice) {
        if (choice == null || choice.relativePath() == null || choice.relativePath().isBlank()) {
            return false;
        }
        try {
            if (Path.of(choice.relativePath()).isAbsolute()) {
                return false;
            }
        } catch (Exception e) {
            return false;
        }
        String relativePath = choice.relativePath().replace('\\', '/');
        return relativePath.startsWith(INTERNAL_SHADER_PACK_DIRECTORY + "/");
    }

    private static int builtInShaderPackRank(ShaderPackChoice choice) {
        if (choice == null || choice.relativePath() == null) {
            return Integer.MAX_VALUE;
        }
        String relativePath = choice.relativePath().replace('\\', '/');
        if (Objects.equals(relativePath, DEFAULT_RAY_TRACING_SHADER_PACK_PATH)) {
            return 0;
        }
        return Integer.MAX_VALUE;
    }

    private static ShaderPackChoice readShaderPackChoice(Path shaderPackPath) {
        Path normalizedPath = shaderPackPath.toAbsolutePath().normalize();
        Object config = loadShaderPackDocument(normalizedPath, SHADER_PACK_CONFIG_FILE);
        if (!(config instanceof Map<?, ?>) || !isRadianceShaderPackManifest(config)) {
            return null;
        }

        String configuredPath = toConfiguredShaderPackPath(normalizedPath);
        String displayName = readShaderPackDisplayName(normalizedPath, config);
        return new ShaderPackChoice(normalizedPath.toString(), displayName, configuredPath);
    }

    private static String toConfiguredShaderPackPath(Path shaderPackPath) {
        if (shaderPackPath == null) {
            return "";
        }

        Path normalizedPath = shaderPackPath.toAbsolutePath().normalize();
        if (RadianceClient.radianceDir != null) {
            Path radianceRoot = RadianceClient.radianceDir.toAbsolutePath().normalize();
            if (normalizedPath.startsWith(radianceRoot)) {
                return radianceRoot.relativize(normalizedPath).toString().replace('\\', '/');
            }
        }
        return normalizedPath.toString();
    }

    private static Object loadShaderPackDocument(Path shaderPackPath, String fileName) {
        if (shaderPackPath == null || fileName == null || fileName.isBlank()) {
            return null;
        }

        try {
            if (Files.isDirectory(shaderPackPath)) {
                Path configPath = shaderPackPath.resolve(fileName);
                if (!Files.exists(configPath)) {
                    return null;
                }
                return new Yaml().load(Files.readString(configPath, StandardCharsets.UTF_8));
            }

            if (!Files.exists(shaderPackPath)) {
                return null;
            }

            try (ZipFile zipFile = new ZipFile(shaderPackPath.toFile())) {
                ZipEntry entry = zipFile.getEntry(fileName);
                if (entry == null) {
                    return null;
                }
                try (InputStream in = zipFile.getInputStream(entry)) {
                    return new Yaml().load(new String(in.readAllBytes(), StandardCharsets.UTF_8));
                }
            }
        } catch (Exception e) {
            RadianceClient.LOGGER.warn(
                    "Failed to read shader pack document: {} from {}", fileName, shaderPackPath, e);
            return null;
        }
    }

    private static boolean isRadianceShaderPackManifest(Object manifest) {
        if (!(manifest instanceof Map<?, ?> root)) {
            return false;
        }

        Object radiance = root.get(SHADER_PACK_MANIFEST_KEY);
        if (radiance instanceof Boolean bool) {
            return bool;
        }
        if (!(radiance instanceof Map<?, ?> radianceConfig)) {
            return false;
        }

        Object shaderPack = radianceConfig.get(SHADER_PACK_MANIFEST_TYPE_KEY);
        if (shaderPack == null) {
            shaderPack = radianceConfig.get("shaderPack");
        }
        if (shaderPack == null) {
            return true;
        }
        if (shaderPack instanceof Boolean bool) {
            return bool;
        }
        if (shaderPack instanceof String string) {
            return Boolean.parseBoolean(string);
        }
        return false;
    }

    private static String readShaderPackDisplayName(Path shaderPackPath, Object manifest) {
        String fallback =
                shaderPackPath.getFileName() == null
                        ? "Shader Pack"
                        : stripShaderPackExtension(shaderPackPath.getFileName().toString());

        if (!(manifest instanceof Map<?, ?> root)) {
            return fallback;
        }

        Object radiance = root.get(SHADER_PACK_MANIFEST_KEY);
        if (!(radiance instanceof Map<?, ?> radianceConfig)) {
            return fallback;
        }

        Object displayNameKey = radianceConfig.get(SHADER_PACK_MANIFEST_DISPLAY_NAME_KEY_KEY);
        if (displayNameKey instanceof String key && !key.isBlank()) {
            try {
                Language language = Language.getInstance();
                if (language != null && language.has(key)) {
                    String localized = language.getOrDefault(key);
                    if (localized != null && !localized.isBlank()) {
                        return localized;
                    }
                }
            } catch (Throwable ignored) {
                // Headless unit tests do not initialize client translation tables.
            }
        }

        Object displayName = radianceConfig.get(SHADER_PACK_MANIFEST_DISPLAY_NAME_KEY);
        if (displayName == null) {
            displayName = radianceConfig.get("displayName");
        }
        if (displayName == null) {
            displayName = radianceConfig.get("name");
        }
        if (displayName instanceof String string && !string.isBlank()) {
            return string;
        }

        return fallback;
    }

    private static String stripShaderPackExtension(String fileName) {
        if (fileName == null || fileName.isBlank()) {
            return "Shader Pack";
        }
        String lower = fileName.toLowerCase(Locale.ROOT);
        if (lower.endsWith(".zip")) {
            return fileName.substring(0, fileName.length() - 4);
        }
        return fileName;
    }

    private static boolean readRequiresEmissionFromConfig(Path shaderPackPath) {
        try {
            Object loaded = loadShaderPackDocument(shaderPackPath, SHADER_PACK_CONFIG_FILE);
            if (loaded instanceof Map<?, ?> root) {
                Object value = root.get("requires_emission");
                if (value == null) {
                    value = root.get("requiresEmission");
                }
                if (value == null
                        && root.get(SHADER_PACK_MANIFEST_KEY) instanceof Map<?, ?> radianceMap
                        && radianceMap.get("capabilities") instanceof Map<?, ?> caps) {
                    value = caps.get("requires_emission");
                }
                if (value instanceof Boolean bool) {
                    return bool;
                }
                if (value instanceof String string) {
                    return Boolean.parseBoolean(string);
                }
            }
        } catch (Exception e) {
            RadianceClient.LOGGER.warn("Failed to read shader pack config: {}", shaderPackPath, e);
        }

        return false;
    }

    static String validateAlgorithmManifestJava(Path shaderPackPath) {
        if (shaderPackPath == null) {
            return "shader pack path is empty";
        }
        try {
            if (shaderPackPath
                    .toAbsolutePath()
                    .normalize()
                    .equals(resolveShaderPackPath(DEFAULT_RAY_TRACING_SHADER_PACK_PATH))) {
                return null;
            }
        } catch (Exception ignored) {
        }
        Object loaded = loadShaderPackDocument(shaderPackPath, SHADER_PACK_CONFIG_FILE);
        if (!(loaded instanceof Map<?, ?> root)) {
            return "missing or unreadable configs.json";
        }
        if (!(root.get(SHADER_PACK_MANIFEST_KEY) instanceof Map<?, ?> radiance)) {
            return "missing radiance manifest block";
        }
        Object versionObj = radiance.get("contract_version");
        if (!(versionObj instanceof Number version) || version.intValue() != 1) {
            return "requires radiance.contract_version == 1";
        }
        if (!Objects.equals("world_path_tracing", radiance.get("stage"))) {
            return "requires radiance.stage == \"world_path_tracing\"";
        }
        if (!(radiance.get("contract") instanceof Map<?, ?> contract)) {
            return "missing radiance.contract block";
        }
        Map<String, String> requiredPolicies =
                Map.of(
                        "coordinate_space", "world_camera_relative",
                        "color_space", "linear_hdr_rec709",
                        "motion_vector_space", "uv_previous_minus_current",
                        "extent_policy", "reference_render_extent",
                        "sync_policy", "explicit_stage_barriers",
                        "fallback_policy", "preserve_active_or_default");
        for (Map.Entry<String, String> entry : requiredPolicies.entrySet()) {
            if (!Objects.equals(entry.getValue(), contract.get(entry.getKey()))) {
                return "contract." + entry.getKey() + " must be \"" + entry.getValue() + "\"";
            }
        }
        if (radiance.get("capabilities") instanceof Map<?, ?> caps) {
            if (Boolean.TRUE.equals(optionalBooleanOrNull(caps.get("sharc")))
                    && !(root.get("sharc") instanceof Map<?, ?>)) {
                return "capabilities.sharc == true without sharc block";
            }
            Boolean capCompact = optionalBooleanOrNull(caps.get("compact_geometry"));
            Boolean topCompact = optionalBooleanOrNull(root.get("supports_compact_geometry"));
            if (capCompact != null && topCompact != null && !capCompact.equals(topCompact)) {
                return "capabilities.compact_geometry conflicts with supports_compact_geometry";
            }
        }
        if (!(root.get("passes") instanceof List<?> passes)) {
            return "missing passes array";
        }
        boolean hasWorldRtPass = false;
        for (Object passObj : passes) {
            if (!(passObj instanceof Map<?, ?> passMap)) {
                continue;
            }
            Object stage = passMap.get("stage");
            boolean isRayTracingStage = stage == null || Objects.equals("ray_tracing", stage);
            if (isRayTracingStage && Objects.equals("ray_tracing", passMap.get("type"))) {
                hasWorldRtPass = true;
                break;
            }
        }
        if (!hasWorldRtPass) {
            return "requires at least one ray_tracing pass at ray_tracing stage";
        }
        return null;
    }

    private static String validateAlgorithmManifestForChoice(ShaderPackChoice choice) {
        if (choice == null) {
            return "shader pack choice is null";
        }
        if (isBuiltInDefaultPackPath(choice.relativePath())) {
            return null;
        }
        return validateAlgorithmManifestJava(resolveShaderPackPath(choice.relativePath()));
    }

    private static String validateShaderPackNativeSafe(Path resolvedPath) {
        if (resolvedPath == null) {
            return "shader pack path is null";
        }
        try {
            String err =
                    validateShaderPackNative(resolvedPath.toString(), getCurrentLanguageCode());
            return err == null ? "" : err.trim();
        } catch (UnsatisfiedLinkError ignored) {
            return "";
        }
    }

    public static String getLastShaderPackValidationError() {
        return lastShaderPackValidationError;
    }

    public static boolean shaderPackRequiresEmission(String configuredPath) {
        return readRequiresEmissionFromConfig(resolveShaderPackPath(configuredPath));
    }

    public static boolean isShaderPackSelectable(ShaderPackChoice choice) {
        if (choice == null) {
            return false;
        }
        if (validateAlgorithmManifestForChoice(choice) != null) {
            return false;
        }
        return !shaderPackRequiresEmission(choice.relativePath()) || Options.collectChunkEmission;
    }

    public static String getShaderPackUnavailabilityReasonTranslationKey(ShaderPackChoice choice) {
        if (choice == null) {
            return null;
        }
        if (validateAlgorithmManifestForChoice(choice) != null) {
            return "shader_pack_screen.invalid_contract";
        }
        if (shaderPackRequiresEmission(choice.relativePath()) && !Options.collectChunkEmission) {
            return "shader_pack_screen.unavailable_emission";
        }
        return null;
    }

    public static String getShaderPackUnavailabilityReasonDetail(ShaderPackChoice choice) {
        if (choice == null) {
            return null;
        }
        return validateAlgorithmManifestForChoice(choice);
    }

    private static boolean isShaderPackValueSelectable(String configuredPath) {
        return !shaderPackRequiresEmission(configuredPath) || Options.collectChunkEmission;
    }

    private static boolean fallbackUnavailableShaderPacks() {
        boolean changed = false;
        for (Module module : INSTANCE.modules) {
            if (!isWorldPathTracingModule(module)) {
                continue;
            }
            AttributeConfig shaderPackPath =
                    findAttribute(module, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
            if (shaderPackPath == null || isShaderPackValueSelectable(shaderPackPath.value)) {
                continue;
            }
            shaderPackPath.value = DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
            changed = true;
            RadianceClient.LOGGER.warn(
                    "Selected shader pack requires chunk emission collection. Falling back to Default.");
        }
        return changed;
    }

    public static void emissionSamplingChanged() {
        if (fallbackUnavailableShaderPacks()) savePipeline();
        build();
    }

    public static boolean setShaderPack(ShaderPackChoice choice) {
        return setShaderPack(choice, true);
    }

    public static boolean setShaderPack(ShaderPackChoice choice, boolean rebuildNow) {
        if (!isShaderPackSelectable(choice)) {
            return false;
        }

        String targetValue =
                isBuiltInDefaultPackPath(choice.relativePath())
                        ? DEFAULT_RAY_TRACING_SHADER_PACK_PATH
                        : choice.relativePath();
        if (!isBuiltInDefaultPackPath(targetValue)) {
            Path resolved = resolveShaderPackPath(targetValue);
            String manifestError = validateAlgorithmManifestJava(resolved);
            if (manifestError != null) {
                lastShaderPackValidationError = manifestError;
                RadianceClient.LOGGER.error(
                        "Rejected algorithm pack {}: {}", targetValue, manifestError);
                return false;
            }
            String nativeError = validateShaderPackNativeSafe(resolved);
            if (!nativeError.isEmpty()) {
                lastShaderPackValidationError = nativeError;
                RadianceClient.LOGGER.error(
                        "Rejected algorithm pack {} during native preflight: {}",
                        targetValue,
                        nativeError);
                return false;
            }
        }
        lastShaderPackValidationError = null;

        boolean changed = false;
        for (Module module : INSTANCE.modules) {
            if (!isWorldPathTracingModule(module)) {
                continue;
            }
            AttributeConfig shaderPackPath =
                    findAttribute(module, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
            if (shaderPackPath == null || Objects.equals(shaderPackPath.value, targetValue)) {
                continue;
            }
            shaderPackPath.value = targetValue;
            getModuleAttributes(module);
            changed = true;
        }

        if (changed && rebuildNow) {
            savePipeline();
            build();
        }
        return changed;
    }

    public static boolean isShaderPackActive(ShaderPackChoice choice) {
        if (choice == null) {
            return false;
        }
        for (Module module : INSTANCE.modules) {
            if (!isWorldPathTracingModule(module)) {
                continue;
            }
            AttributeConfig shaderPackPath =
                    findAttribute(module, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
            String value =
                    shaderPackPath == null || shaderPackPath.value == null
                            ? ""
                            : shaderPackPath.value.trim();
            Path current = resolveShaderPackPath(normalizeRetiredBuiltInPackPath(value));
            Path candidate =
                    resolveShaderPackPath(normalizeRetiredBuiltInPackPath(choice.relativePath()));
            return Objects.equals(current, candidate);
        }
        return false;
    }

    public static void build() {
        build(true);
    }

    private static void build(boolean saveOnSuccess) {
        if (!isPresetAvailable(INSTANCE.activePresetName) || getRayTracingModule() == null) {
            assembleDefault();
        }
        buildInternal();
        if (saveOnSuccess) savePipeline();
    }

    private static void buildInternal() {
        fallbackUnavailableShaderPacks();
        getModuleAttributes();

        connectMissingReconstructionInputs();

        Map<ImageConfig, ImageConfig> dstTosrcMap = new HashMap<>();
        for (Map.Entry<ImageConfig, List<ImageConfig>> entry :
                INSTANCE.moduleConnections.entrySet()) {
            ImageConfig source = entry.getKey();
            for (ImageConfig dest : entry.getValue()) {
                if (dstTosrcMap.containsKey(dest)) {
                    throw new RuntimeException(
                            "Input config '" + dest.name + "' has multiple sources connected!");
                }
                dstTosrcMap.put(dest, source);
            }
        }

        ImageConfig finalOutputConfig = null;
        Module finalModule = null;

        for (Module module : INSTANCE.modules) {
            for (ImageConfig conf : module.outputImageConfigs) {
                if (conf.finalOutput) {
                    if (finalOutputConfig != null) {
                        throw new RuntimeException(
                                "Multiple final outputs detected! Only one allows.");
                    }
                    finalOutputConfig = conf;
                    finalModule = module;
                }
            }
        }

        if (finalOutputConfig == null) {
            throw new RuntimeException("No final output configured.");
        }

        List<Module> sortedModules = new ArrayList<>();
        Set<Module> visited = new HashSet<>();
        Set<Module> visiting = new HashSet<>();

        topologicalSort(finalModule, dstTosrcMap, visited, visiting, sortedModules);

        for (Module m : sortedModules) {
            for (ImageConfig inputConf : m.inputImageConfigs) {
                if (!dstTosrcMap.containsKey(inputConf)) {
                    throw new RuntimeException(
                            "Module '" + m.name + "' has unconnected input: " + inputConf.name);
                }
            }
        }

        List<Integer> imageFormatList = new ArrayList<>();
        Map<ImageConfig, Integer> configToImageIdMap = new HashMap<>();

        int finalFmtId = VulkanConstants.VkFormat.getVkFormatByName(finalOutputConfig.format);
        imageFormatList.add(finalFmtId);
        configToImageIdMap.put(finalOutputConfig, 0);

        for (Module module : sortedModules) {
            for (ImageConfig outConfig : module.outputImageConfigs) {
                int imgId;
                if (configToImageIdMap.containsKey(outConfig)) {
                    imgId = configToImageIdMap.get(outConfig);

                    if (imgId != 0) {
                        throw new RuntimeException();
                    }
                } else {
                    imgId = imageFormatList.size();
                    imageFormatList.add(
                            VulkanConstants.VkFormat.getVkFormatByName(outConfig.format));
                    configToImageIdMap.put(outConfig, imgId);
                }

                List<ImageConfig> connectedInputs = INSTANCE.moduleConnections.get(outConfig);
                if (connectedInputs != null && !connectedInputs.isEmpty()) {
                    for (ImageConfig inputConf : connectedInputs) {
                        configToImageIdMap.put(inputConf, imgId);
                    }
                }
            }
        }

        List<List<AttributeConfig>> moduleAttributes = new ArrayList<>();
        for (Module m : sortedModules) {
            moduleAttributes.add(
                    m.attributeConfigs != null ? m.attributeConfigs : new ArrayList<>());
        }

        buildNative(sortedModules, imageFormatList, configToImageIdMap, moduleAttributes);
    }

    public static boolean isDeviceLostFailure(Throwable failure) {
        return com.radiance.api.render.OutputTransaction.isDeviceLostFailure(failure);
    }

    public static String resolveHealthyDeviceSdkFallback(
            String requestedPreset,
            java.util.function.Predicate<String> presetAvailable,
            boolean deviceLost) {
        if (deviceLost) {
            throw new IllegalStateException(
                    "Cannot degrade optional SDK after VK_ERROR_DEVICE_LOST");
        }
        Objects.requireNonNull(presetAvailable, "presetAvailable");
        if (requestedPreset != null
                && !requestedPreset.isBlank()
                && presetAvailable.test(requestedPreset)) {
            return requestedPreset;
        }
        List<String> order = reconstructionPresets();
        for (String candidate : order) {
            if (presetAvailable.test(candidate)) {
                com.radiance.api.render.OutputTransaction.recordFailure(
                        new com.radiance.render.contract.SceneOwnership.TransactionFailure(
                                com.radiance.render.contract.SceneOwnership.FailureBoundary
                                        .OPTIONAL_SDK_DEGRADATION,
                                "pipeline:sdk_selector",
                                com.radiance.render.contract.SceneOwnership.ViewDomain.MAIN_WORLD,
                                com.radiance.render.contract.SceneOwnership.OutputRole.WORLD,
                                "sdk_preset_fallback",
                                "Requested preset '"
                                        + requestedPreset
                                        + "' unavailable on healthy device; degraded to '"
                                        + candidate
                                        + "'",
                                false,
                                Math.max(
                                        1L,
                                        com.radiance.api.render.RenderPlatform.resourceEpoch())));
                return candidate;
            }
        }
        return null;
    }

    private static void topologicalSort(
            Module current,
            Map<ImageConfig, ImageConfig> inputToSourceMap,
            Set<Module> visited,
            Set<Module> visiting,
            List<Module> result) {
        if (visiting.contains(current)) {
            throw new RuntimeException("Cycle detected involving module: " + current.name);
        }
        if (visited.contains(current)) {
            return;
        }

        visiting.add(current);

        for (ImageConfig inputConf : current.inputImageConfigs) {
            ImageConfig sourceOutput = inputToSourceMap.get(inputConf);
            if (sourceOutput != null) {
                Module dependencyModule = sourceOutput.owner;
                topologicalSort(dependencyModule, inputToSourceMap, visited, visiting, result);
            }
        }

        visiting.remove(current);
        visited.add(current);

        result.add(current);
    }

    private static void buildNative(
            List<Module> modules,
            List<Integer> formats,
            Map<ImageConfig, Integer> imgMap,
            List<List<AttributeConfig>> moduleAttributes) {
        List<ByteBuffer> allocatedBuffers = new ArrayList<>();

        try {
            int moduleCount = modules.size();

            ByteBuffer formatBuffer = allocAndTrack(allocatedBuffers, formats.size() * 4);
            for (Integer fmt : formats) {
                formatBuffer.putInt(fmt);
            }
            formatBuffer.flip();

            ByteBuffer namesPtrBuffer = allocAndTrack(allocatedBuffers, moduleCount * 8);
            ByteBuffer inputsPtrBuffer = allocAndTrack(allocatedBuffers, moduleCount * 8);
            ByteBuffer outputsPtrBuffer = allocAndTrack(allocatedBuffers, moduleCount * 8);
            ByteBuffer attributeCountsBuffer = allocAndTrack(allocatedBuffers, moduleCount * 4);
            ByteBuffer attributesPtrBuffer = allocAndTrack(allocatedBuffers, moduleCount * 8);

            for (int i = 0; i < moduleCount; i++) {
                Module module = modules.get(i);

                byte[] nameBytes = module.name.getBytes(java.nio.charset.StandardCharsets.UTF_8);
                ByteBuffer nameBuffer = allocAndTrack(allocatedBuffers, nameBytes.length + 1);
                nameBuffer.put(nameBytes);
                nameBuffer.put((byte) 0);
                nameBuffer.flip();
                namesPtrBuffer.putLong(MemoryUtil.memAddress(nameBuffer));

                List<ImageConfig> inputs = module.inputImageConfigs;
                ByteBuffer inputIndices = allocAndTrack(allocatedBuffers, inputs.size() * 4);
                for (ImageConfig inConfig : inputs) {
                    inputIndices.putInt(imgMap.get(inConfig));
                }
                inputIndices.flip();
                inputsPtrBuffer.putLong(MemoryUtil.memAddress(inputIndices));

                List<ImageConfig> outputs = module.outputImageConfigs;
                ByteBuffer outputIndices = allocAndTrack(allocatedBuffers, outputs.size() * 4);
                for (ImageConfig outConfig : outputs) {
                    outputIndices.putInt(imgMap.getOrDefault(outConfig, -1));
                }
                outputIndices.flip();
                outputsPtrBuffer.putLong(MemoryUtil.memAddress(outputIndices));

                List<AttributeConfig> attrs = moduleAttributes.get(i);
                attributeCountsBuffer.putInt(attrs.size());

                if (!attrs.isEmpty()) {
                    ByteBuffer attrKVPointers =
                            allocAndTrack(allocatedBuffers, attrs.size() * 2 * 8);
                    for (AttributeConfig attr : attrs) {
                        byte[] kBytes = attr.name.getBytes(StandardCharsets.UTF_8);
                        byte[] vBytes =
                                (attr.value != null ? attr.value : "")
                                        .getBytes(StandardCharsets.UTF_8);

                        ByteBuffer kBuf = allocAndTrack(allocatedBuffers, kBytes.length + 1);
                        kBuf.put(kBytes).put((byte) 0).flip();

                        ByteBuffer vBuf = allocAndTrack(allocatedBuffers, vBytes.length + 1);
                        vBuf.put(vBytes).put((byte) 0).flip();

                        attrKVPointers.putLong(MemoryUtil.memAddress(kBuf));
                        attrKVPointers.putLong(MemoryUtil.memAddress(vBuf));
                    }
                    attrKVPointers.flip();
                    attributesPtrBuffer.putLong(MemoryUtil.memAddress(attrKVPointers));
                } else {
                    attributesPtrBuffer.putLong(0);
                }
            }

            namesPtrBuffer.flip();
            inputsPtrBuffer.flip();
            outputsPtrBuffer.flip();
            attributeCountsBuffer.flip();
            attributesPtrBuffer.flip();

            ByteBuffer params = allocAndTrack(allocatedBuffers, 56);

            params.putInt(moduleCount);
            params.putInt(0); // Padding

            params.putLong(MemoryUtil.memAddress(namesPtrBuffer));
            params.putLong(MemoryUtil.memAddress(formatBuffer));
            params.putLong(MemoryUtil.memAddress(inputsPtrBuffer));
            params.putLong(MemoryUtil.memAddress(outputsPtrBuffer));
            params.putLong(MemoryUtil.memAddress(attributeCountsBuffer));
            params.putLong(MemoryUtil.memAddress(attributesPtrBuffer));

            params.flip();

            buildNative(MemoryUtil.memAddress(params));
        } finally {
            for (ByteBuffer buffer : allocatedBuffers) {
                MemoryUtil.memFree(buffer);
            }
        }
    }

    private static ByteBuffer allocAndTrack(List<ByteBuffer> allocatedBuffers, int size) {
        ByteBuffer buffer = MemoryUtil.memAlloc(size);
        allocatedBuffers.add(buffer);
        return buffer;
    }

    public static void assembleDefault() {
        String selection = System.getenv("RADIANCE_RECONSTRUCTION");
        String selected = INSTANCE.activePresetName;
        if (selected == null && selection != null) {
            selected =
                    switch (selection) {
                        case "NRD-FSR" -> Presets.RT_NRD_FSR.key;
                        case "NRD-DLSS" -> Presets.RT_NRD_DLSS.key;
                        case "NRD-XESS" -> Presets.RT_NRD_XESS.key;
                        case "DLSS-RR" -> Presets.RT_DLSSRR.key;
                        default ->
                                throw new IllegalArgumentException(
                                        "Unknown reconstruction: " + selection);
                    };
            if (!isPresetAvailable(selected)) {
                throw new IllegalStateException(
                        "Requested reconstruction unavailable: " + selection);
            }
        }
        if (!isPresetAvailable(selected)) selected = getBestAvailablePresetName();
        if (selected == null) throw new IllegalStateException("No reconstruction is available");
        INSTANCE.activePresetName = selected;
        assemblePresetByKeyInternal(selected);
    }

    private static List<String> reconstructionPresets() {
        return List.of(
                Presets.RT_NRD_FSR.key,
                Presets.RT_NRD_DLSS.key,
                Presets.RT_NRD_XESS.key,
                Presets.RT_DLSSRR.key);
    }

    private static boolean isReconstructionPreset(String preset) {
        return preset != null && reconstructionPresets().contains(preset);
    }

    public static void assembleDLSSRR() {
        if (!isPresetAvailable(Presets.RT_DLSSRR.key)) {
            assembleBestAvailablePreset("DLSS preset is unavailable.");
            return;
        }
        assembleDLSSRRInternal();
    }

    private static void assembleDLSSRRInternal() {
        clear();

        Module rayTracingModule = addModule(RAY_TRACING_MODULE_NAME);

        Module dlssModule = addModule(DLSS_MODULE_NAME);

        Module toneMappingModule = addModule(TONE_MAPPING_MODULE_NAME);

        Module postRenderModule = addModule(POST_RENDER_MODULE_NAME);

        rayTracingModule.x = 100;
        rayTracingModule.y = 220;
        dlssModule.x = 380;
        dlssModule.y = 220;
        toneMappingModule.x = 660;
        toneMappingModule.y = 140;
        postRenderModule.x = 660;
        postRenderModule.y = 300;

        INSTANCE.activePresetName = Presets.RT_DLSSRR.key;

        connect(
                rayTracingModule.getOutputImageConfig("radiance"),
                dlssModule.getInputImageConfig("radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("diffuse_albedo_metallic"),
                dlssModule.getInputImageConfig("diffuse_albedo_metallic"));

        connect(
                rayTracingModule.getOutputImageConfig("specular_albedo"),
                dlssModule.getInputImageConfig("specular_albedo"));

        connect(
                rayTracingModule.getOutputImageConfig("normal_roughness"),
                dlssModule.getInputImageConfig("normal_roughness"));

        connect(
                rayTracingModule.getOutputImageConfig("motion_vector"),
                dlssModule.getInputImageConfig("motion_vector"));

        connect(
                rayTracingModule.getOutputImageConfig("linear_depth"),
                dlssModule.getInputImageConfig("linear_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("specular_hit_depth"),
                dlssModule.getInputImageConfig("specular_hit_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_depth"),
                dlssModule.getInputImageConfig("first_hit_depth"));
        connect(
                rayTracingModule.getOutputImageConfig("first_hit_refraction"),
                dlssModule.getInputImageConfig("first_hit_refraction"));

        connect(
                dlssModule.getOutputImageConfig("processed"),
                toneMappingModule.getInputImageConfig("denoised_radiance"));
        connect(
                dlssModule.getOutputImageConfig("processed"),
                postRenderModule.getInputImageConfig("hdr_input"));

        connect(
                dlssModule.getOutputImageConfig("upscaled_first_hit_depth"),
                postRenderModule.getInputImageConfig("first_hit_depth"));
        connect(
                dlssModule.getOutputImageConfig("upscaled_motion_vector"),
                postRenderModule.getInputImageConfig("motion_vector"));
        connect(
                dlssModule.getOutputImageConfig("upscaled_normal_roughness"),
                postRenderModule.getInputImageConfig("normal_roughness"));

        connect(
                toneMappingModule.getOutputImageConfig("mapped_output"),
                postRenderModule.getInputImageConfig("ldr_input"));

        connectOutput(postRenderModule.getOutputImageConfig("post_rendered"));
    }

    public static void assembleNRDFSR() {
        if (!isPresetAvailable(Presets.RT_NRD_FSR.key)) {
            assembleBestAvailablePreset("NRD+FSR preset is unavailable.");
            return;
        }
        assembleNRDFSRInternal();
    }

    public static void assembleNRDXESS() {
        if (!isPresetAvailable(Presets.RT_NRD_XESS.key)) {
            assembleBestAvailablePreset("NRD+XeSS preset is unavailable.");
            return;
        }
        assembleNRDXESSInternal();
    }

    private static final List<String> RECONSTRUCTION_GUIDE_PORTS =
            List.of(
                    "reflection_guide",
                    "reflection_motion_depth",
                    "transmission_guide",
                    "transmission_motion_depth",
                    "reflection_material_factor",
                    "transmission_material_factor");

    private static void connectMissingReconstructionInputs() {
        var producers =
                INSTANCE.modules.stream()
                        .filter(module -> module.name.equals(RAY_TRACING_MODULE_NAME))
                        .toList();
        if (producers.size() != 1) return;
        var connected = new HashSet<ImageConfig>();
        INSTANCE.moduleConnections.values().forEach(connected::addAll);
        // An added optional signal must not discard a user's existing node graph.
        for (Module module : INSTANCE.modules) {
            List<String> ports =
                    module.name.equals(NRD_MODULE_NAME)
                            ? RECONSTRUCTION_GUIDE_PORTS
                            : module.name.equals(DLSS_MODULE_NAME)
                                    ? List.of("first_hit_refraction")
                                    : List.of();
            for (String name : ports) {
                ImageConfig input = module.getInputImageConfig(name);
                if (!connected.contains(input))
                    connect(producers.getFirst().getOutputImageConfig(name), input);
            }
        }
    }

    private static void connectReconstructionGuides(Module source, Module destination) {
        for (String name : RECONSTRUCTION_GUIDE_PORTS) {
            connect(source.getOutputImageConfig(name), destination.getInputImageConfig(name));
        }
    }

    private static void assembleNRDFSRInternal() {
        assembleNRDWithColorUpscaler(Presets.RT_NRD_FSR, FSR3_MODULE_NAME);
    }

    private static void assembleNRDWithColorUpscaler(Presets preset, String moduleName) {
        clear();

        Module rayTracingModule = addModule(RAY_TRACING_MODULE_NAME);

        Module denoiserModule = addModule(NRD_MODULE_NAME);

        Module upscalerModule = addModule(moduleName);

        Module toneMappingModule = addModule(TONE_MAPPING_MODULE_NAME);

        Module postRenderModule = addModule(POST_RENDER_MODULE_NAME);

        rayTracingModule.x = 100;
        rayTracingModule.y = 220;
        denoiserModule.x = 380;
        denoiserModule.y = 120;
        upscalerModule.x = 660;
        upscalerModule.y = 220;
        toneMappingModule.x = 940;
        toneMappingModule.y = 120;
        postRenderModule.x = 940;
        postRenderModule.y = 300;

        INSTANCE.activePresetName = preset.key;

        connectNRDWithColorUpscaler(
                rayTracingModule,
                denoiserModule,
                upscalerModule,
                toneMappingModule,
                postRenderModule);
    }

    static void connectNRDWithColorUpscaler(
            Module rayTracingModule,
            Module denoiserModule,
            Module upscalerModule,
            Module toneMappingModule,
            Module postRenderModule) {
        connect(
                rayTracingModule.getOutputImageConfig("first_hit_diffuse_indirect_light"),
                denoiserModule.getInputImageConfig("diffuse_radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_specular"),
                denoiserModule.getInputImageConfig("specular_radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_diffuse_direct_light"),
                denoiserModule.getInputImageConfig("direct_radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("diffuse_albedo_metallic"),
                denoiserModule.getInputImageConfig("diffuse_albedo"));

        connect(
                rayTracingModule.getOutputImageConfig("specular_albedo"),
                denoiserModule.getInputImageConfig("specular_albedo"));

        connect(
                rayTracingModule.getOutputImageConfig("normal_roughness"),
                denoiserModule.getInputImageConfig("normal_roughness"));

        connect(
                rayTracingModule.getOutputImageConfig("motion_vector"),
                denoiserModule.getInputImageConfig("motion_vector"));

        connect(
                rayTracingModule.getOutputImageConfig("linear_depth"),
                denoiserModule.getInputImageConfig("linear_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("specular_hit_depth"),
                denoiserModule.getInputImageConfig("specularHitDepthImage"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_clear"),
                denoiserModule.getInputImageConfig("first_hit_clear"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_base_emission"),
                denoiserModule.getInputImageConfig("first_hit_base_emission"));

        connect(
                rayTracingModule.getOutputImageConfig("fog_image"),
                denoiserModule.getInputImageConfig("fog_image"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_refraction"),
                denoiserModule.getInputImageConfig("first_hit_refraction"));
        connectReconstructionGuides(rayTracingModule, denoiserModule);

        connect(
                denoiserModule.getOutputImageConfig("denoised_radiance"),
                upscalerModule.getInputImageConfig("color"));

        connect(
                rayTracingModule.getOutputImageConfig("linear_depth"),
                upscalerModule.getInputImageConfig("depth"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_depth"),
                upscalerModule.getInputImageConfig("first_hit_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("motion_vector"),
                upscalerModule.getInputImageConfig("motion_vector"));
        connect(
                rayTracingModule.getOutputImageConfig("normal_roughness"),
                upscalerModule.getInputImageConfig("normal_roughness"));

        connect(
                upscalerModule.getOutputImageConfig("upscaled_radiance"),
                toneMappingModule.getInputImageConfig("denoised_radiance"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_radiance"),
                postRenderModule.getInputImageConfig("hdr_input"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_first_hit_depth"),
                postRenderModule.getInputImageConfig("first_hit_depth"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_motion_vector"),
                postRenderModule.getInputImageConfig("motion_vector"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_normal_roughness"),
                postRenderModule.getInputImageConfig("normal_roughness"));

        connect(
                toneMappingModule.getOutputImageConfig("mapped_output"),
                postRenderModule.getInputImageConfig("ldr_input"));

        connectOutput(postRenderModule.getOutputImageConfig("post_rendered"));
    }

    private static void assembleNRDDLSSInternal() {
        clear();

        Module rayTracingModule = addModule(RAY_TRACING_MODULE_NAME);

        Module denoiserModule = addModule(NRD_MODULE_NAME);

        Module upscalerModule = addModule(DLSS_SR_MODULE_NAME);

        Module toneMappingModule = addModule(TONE_MAPPING_MODULE_NAME);

        Module postRenderModule = addModule(POST_RENDER_MODULE_NAME);

        rayTracingModule.x = 100;
        rayTracingModule.y = 220;
        denoiserModule.x = 380;
        denoiserModule.y = 120;
        upscalerModule.x = 660;
        upscalerModule.y = 220;
        toneMappingModule.x = 940;
        toneMappingModule.y = 120;
        postRenderModule.x = 940;
        postRenderModule.y = 300;

        INSTANCE.activePresetName = Presets.RT_NRD_DLSS.key;

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_diffuse_indirect_light"),
                denoiserModule.getInputImageConfig("diffuse_radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_specular"),
                denoiserModule.getInputImageConfig("specular_radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_diffuse_direct_light"),
                denoiserModule.getInputImageConfig("direct_radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("diffuse_albedo_metallic"),
                denoiserModule.getInputImageConfig("diffuse_albedo"));

        connect(
                rayTracingModule.getOutputImageConfig("specular_albedo"),
                denoiserModule.getInputImageConfig("specular_albedo"));

        connect(
                rayTracingModule.getOutputImageConfig("normal_roughness"),
                denoiserModule.getInputImageConfig("normal_roughness"));

        connect(
                rayTracingModule.getOutputImageConfig("motion_vector"),
                denoiserModule.getInputImageConfig("motion_vector"));

        connect(
                rayTracingModule.getOutputImageConfig("linear_depth"),
                denoiserModule.getInputImageConfig("linear_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("specular_hit_depth"),
                denoiserModule.getInputImageConfig("specularHitDepthImage"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_clear"),
                denoiserModule.getInputImageConfig("first_hit_clear"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_base_emission"),
                denoiserModule.getInputImageConfig("first_hit_base_emission"));

        connect(
                rayTracingModule.getOutputImageConfig("fog_image"),
                denoiserModule.getInputImageConfig("fog_image"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_refraction"),
                denoiserModule.getInputImageConfig("first_hit_refraction"));
        connectReconstructionGuides(rayTracingModule, denoiserModule);

        for (String guide :
                java.util.List.of(
                        "diffuse_albedo_metallic", "specular_albedo", "specular_hit_depth")) {
            connect(
                    rayTracingModule.getOutputImageConfig(guide),
                    upscalerModule.getInputImageConfig(guide));
        }

        connect(
                denoiserModule.getOutputImageConfig("denoised_radiance"),
                upscalerModule.getInputImageConfig("radiance"));

        connect(
                rayTracingModule.getOutputImageConfig("linear_depth"),
                upscalerModule.getInputImageConfig("linear_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("first_hit_depth"),
                upscalerModule.getInputImageConfig("first_hit_depth"));

        connect(
                rayTracingModule.getOutputImageConfig("motion_vector"),
                upscalerModule.getInputImageConfig("motion_vector"));
        connect(
                rayTracingModule.getOutputImageConfig("normal_roughness"),
                upscalerModule.getInputImageConfig("normal_roughness"));

        connect(
                upscalerModule.getOutputImageConfig("processed"),
                toneMappingModule.getInputImageConfig("denoised_radiance"));
        connect(
                upscalerModule.getOutputImageConfig("processed"),
                postRenderModule.getInputImageConfig("hdr_input"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_first_hit_depth"),
                postRenderModule.getInputImageConfig("first_hit_depth"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_motion_vector"),
                postRenderModule.getInputImageConfig("motion_vector"));
        connect(
                upscalerModule.getOutputImageConfig("upscaled_normal_roughness"),
                postRenderModule.getInputImageConfig("normal_roughness"));

        connect(
                toneMappingModule.getOutputImageConfig("mapped_output"),
                postRenderModule.getInputImageConfig("ldr_input"));

        connectOutput(postRenderModule.getOutputImageConfig("post_rendered"));
    }

    private static void assembleNRDXESSInternal() {
        assembleNRDWithColorUpscaler(Presets.RT_NRD_XESS, XESS_MODULE_NAME);
    }

    private static void assemblePresetByKeyInternal(String presetName) {
        if (Objects.equals(presetName, Presets.RT_DLSSRR.key)) {
            assembleDLSSRRInternal();
            return;
        }

        if (Objects.equals(presetName, Presets.RT_NRD_DLSS.key)) {
            assembleNRDDLSSInternal();
            return;
        }
        if (Objects.equals(presetName, Presets.RT_NRD_FSR.key)) {
            assembleNRDFSRInternal();
            return;
        }

        if (Objects.equals(presetName, Presets.RT_NRD_XESS.key)) {
            assembleNRDXESSInternal();
            return;
        }

        throw new RuntimeException("Unsupported preset: " + presetName);
    }

    public static native void buildNative(long params);

    public static native void collectNativeModules();

    public static native boolean isNativeModuleAvailable(String name);

    public static native String getAttributes(String name, String[] attributes, String language);

    public static native String validateShaderPackNative(String path, String language);

    public static native boolean isNativeRebuildActive();

    private static String getCurrentLanguageCode() {
        Minecraft client = Minecraft.getInstance();
        if (client != null) {
            var languageManager = client.getLanguageManager();
            if (languageManager != null) {
                String language = languageManager.getSelected();
                if (language != null && !language.isBlank()) {
                    return language.toLowerCase(Locale.ROOT);
                }
            }
            if (client.options != null
                    && client.options.languageCode != null
                    && !client.options.languageCode.isBlank()) {
                return client.options.languageCode.toLowerCase(Locale.ROOT);
            }
        }

        String fallback = Locale.getDefault().toString();
        return fallback == null || fallback.isBlank() ? "en_us" : fallback.toLowerCase(Locale.ROOT);
    }

    public static void getModuleAttributes() {
        for (Module module : INSTANCE.modules) {
            getModuleAttributes(module);
        }
    }

    public static void getModuleAttributes(Module module) {
        if (module == null) {
            return;
        }

        if (module.staticAttributeConfigs == null) {
            module.staticAttributeConfigs = Module.copyAttributeConfigs(module.attributeConfigs);
        }

        Map<String, String> currentValues = new HashMap<>();
        if (module.attributeConfigs != null) {
            for (AttributeConfig attributeConfig : module.attributeConfigs) {
                if (attributeConfig == null || attributeConfig.name == null) {
                    continue;
                }
                currentValues.put(attributeConfig.name, attributeConfig.value);
            }
        }

        List<AttributeConfig> mergedAttributeConfigs =
                Module.copyAttributeConfigs(module.staticAttributeConfigs);
        Map<String, String> translations = new HashMap<>();
        Path shaderPackAttributeStoragePath = null;
        boolean preserveCurrentDynamicValues = true;

        if (isWorldPathTracingModule(module)) {
            List<AttributeConfig> sourceAttributes =
                    module.attributeConfigs != null
                            ? module.attributeConfigs
                            : module.staticAttributeConfigs;
            String configuredPath = "";
            if (sourceAttributes != null) {
                for (AttributeConfig attributeConfig : sourceAttributes) {
                    if (attributeConfig == null
                            || !Objects.equals(
                                    attributeConfig.name, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE)) {
                        continue;
                    }
                    configuredPath =
                            attributeConfig.value == null ? "" : attributeConfig.value.trim();
                    break;
                }
            }
            String effectivePath =
                    configuredPath.isEmpty() ? "" : normalizeRetiredBuiltInPackPath(configuredPath);

            try {
                Path shaderPackPath = null;
                if (effectivePath.isEmpty()) {
                    if (RadianceClient.radianceDir != null) {
                        shaderPackPath =
                                RadianceClient.radianceDir
                                        .resolve(INTERNAL_RAY_TRACING_SHADER_PACK_PATH)
                                        .toAbsolutePath()
                                        .normalize();
                    }
                } else {
                    shaderPackPath = Path.of(effectivePath);
                    if (!shaderPackPath.isAbsolute() && RadianceClient.radianceDir != null) {
                        shaderPackPath = RadianceClient.radianceDir.resolve(shaderPackPath);
                    }
                    shaderPackPath = shaderPackPath.toAbsolutePath().normalize();
                }

                if (shaderPackPath != null && shaderPackPath.getFileName() != null) {
                    shaderPackAttributeStoragePath =
                            shaderPackPath.resolveSibling(
                                    shaderPackPath.getFileName().toString() + ".txt");
                }
            } catch (Exception e) {
                RadianceClient.LOGGER.error(
                        "Error while resolving shader pack path: {}", configuredPath, e);
            }

            String normalizedStoragePath =
                    shaderPackAttributeStoragePath == null
                            ? null
                            : shaderPackAttributeStoragePath
                                    .toAbsolutePath()
                                    .normalize()
                                    .toString();
            preserveCurrentDynamicValues =
                    Objects.equals(module.dynamicAttributeStoragePath, normalizedStoragePath);

            List<String> attributeList = new ArrayList<>();
            if (sourceAttributes != null) {
                for (AttributeConfig attributeConfig : sourceAttributes) {
                    if (attributeConfig == null || attributeConfig.name == null) {
                        continue;
                    }
                    String value = attributeConfig.value != null ? attributeConfig.value : "";
                    if (RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE.equals(attributeConfig.name)
                            && !effectivePath.isEmpty()) {
                        value = effectivePath;
                    }
                    attributeList.add(attributeConfig.name);
                    attributeList.add(value);
                }
            }

            String language = getCurrentLanguageCode();

            String metadata =
                    getAttributes(module.name, attributeList.toArray(String[]::new), language);
            if (metadata != null && !metadata.isBlank()) {
                Object loaded = new Yaml().load(metadata);
                if (loaded instanceof Map<?, ?> root) {
                    Object attributesNode = root.get("attributes");
                    if (attributesNode instanceof List<?> attributeNodes) {
                        for (Object attributeNode : attributeNodes) {
                            if (!(attributeNode instanceof Map<?, ?> attributeMap)) {
                                continue;
                            }

                            Object name = attributeMap.get("name");
                            Object type = attributeMap.get("type");
                            if (name == null || type == null) {
                                continue;
                            }

                            AttributeConfig attributeConfig = new AttributeConfig();
                            attributeConfig.name = Objects.toString(name);
                            attributeConfig.type = Objects.toString(type);
                            Object defaultValue =
                                    attributeMap.containsKey("default_value")
                                            ? attributeMap.get("default_value")
                                            : attributeMap.get("value");
                            attributeConfig.value = Objects.toString(defaultValue, "");
                            mergedAttributeConfigs.add(attributeConfig);
                        }
                    }

                    Object translationsNode = root.get("translations");
                    if (translationsNode instanceof Map<?, ?> translationMap) {
                        for (Map.Entry<?, ?> entry : translationMap.entrySet()) {
                            if (entry.getKey() == null || entry.getValue() == null) {
                                continue;
                            }
                            translations.put(
                                    Objects.toString(entry.getKey()),
                                    Objects.toString(entry.getValue()));
                        }
                    }
                }
            }

            if (shaderPackAttributeStoragePath != null) {
                migrateRetiredPackSettingsFileIfNeeded(shaderPackAttributeStoragePath);
                applyPackSettingsFile(shaderPackAttributeStoragePath, mergedAttributeConfigs);
            }
        }

        Set<String> staticAttributeNames =
                preserveCurrentDynamicValues ? Set.of() : collectStaticAttributeNames(module);
        for (AttributeConfig attributeConfig : mergedAttributeConfigs) {
            if (attributeConfig == null || attributeConfig.name == null) {
                continue;
            }
            if (currentValues.containsKey(attributeConfig.name)) {
                if (!preserveCurrentDynamicValues
                        && !staticAttributeNames.contains(attributeConfig.name)) {
                    continue;
                }
                attributeConfig.value = currentValues.get(attributeConfig.name);
            }
        }

        module.attributeConfigs = mergedAttributeConfigs;
        module.dynamicTranslations.clear();
        module.dynamicTranslations.putAll(translations);
        module.dynamicAttributeStoragePath =
                shaderPackAttributeStoragePath == null
                        ? null
                        : shaderPackAttributeStoragePath.toAbsolutePath().normalize().toString();
    }

    private static Set<String> collectStaticAttributeNames(Module module) {
        Set<String> names = new HashSet<>();
        if (module == null || module.staticAttributeConfigs == null) {
            return names;
        }
        for (AttributeConfig attributeConfig : module.staticAttributeConfigs) {
            if (attributeConfig == null || attributeConfig.name == null) {
                continue;
            }
            names.add(attributeConfig.name);
        }
        return names;
    }

    public String getActivePresetName() {
        return activePresetName;
    }

    public static String getActivePreset() {
        return INSTANCE.activePresetName;
    }

    private static final List<String> RETIRED_PACK_FILE_ORDER =
            List.of(
                    "vanilla-pt.zip.txt",
                    "advanced.zip.txt",
                    "wavefront.zip.txt",
                    "wavefront-media.zip.txt",
                    "wavefront-nrd.zip.txt",
                    "restir-di.zip.txt");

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
        for (String legacyFileName : RETIRED_PACK_FILE_ORDER) {
            Path legacyFile = parent.resolve(legacyFileName);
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

    public static void switchToPresetMode(String presetName) {
        switchToPresetMode(presetName, true);
    }

    public static void switchToPresetMode(String presetName, boolean commitChanges) {
        List<PresetStoredModule> carryOverModules = capturePresetModules();

        String processedPresetName = processPresetName(presetName);

        // should set preset name properly
        assemblePreset(processedPresetName);

        PipelineConfigStorage storage = loadConfigStorage();
        if (storage != null
                && Objects.equals(storage.mode, PipelineMode.PRESET.name())
                && Objects.equals(storage.presetName, INSTANCE.activePresetName)) {
            applyPresetModuleOverrides(storage.presetModules);
        }

        applyPresetModuleOverrides(carryOverModules);

        if (commitChanges) {
            savePipeline();
            build();
        }
    }

    public static void assemblePreset(String presetName) {
        String processedPresetName = processPresetName(presetName);
        if (processedPresetName == null) {
            assembleBestAvailablePreset("Requested preset is unavailable.");
            return;
        }

        assemblePresetByKeyInternal(processedPresetName);
    }

    public static String processPresetName(String presetName) {
        String requested = migratePresetName(presetName);
        return isPresetAvailable(requested) ? requested : getBestAvailablePresetName();
    }

    private static void applyPresetModuleOverrides(List<PresetStoredModule> storedModules) {
        if (storedModules == null || storedModules.isEmpty()) {
            return;
        }

        for (PresetStoredModule storedModule : storedModules) {
            if (storedModule == null || storedModule.entryName == null) {
                continue;
            }

            for (Module module : INSTANCE.modules) {
                boolean builtInWorld =
                        isWorldPathTracingModule(module)
                                && storesWorldPathTracingAttributes(storedModule);
                if (!builtInWorld && !Objects.equals(module.name, storedModule.entryName)) {
                    continue;
                }

                applyStoredAttributes(module, storedModule.attributes);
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

    private static void applyStoredAttributes(
            Module module, List<StoredAttribute> storedAttributes) {
        if (module == null) {
            return;
        }

        applyStoredAttributeValues(module, module.attributeConfigs, storedAttributes);
        getModuleAttributes(module);
        applyStoredAttributeValues(module, module.attributeConfigs, storedAttributes);
    }

    private static void applyStoredAttributeValues(
            Module module,
            List<AttributeConfig> attributeConfigs,
            List<StoredAttribute> storedAttributes) {
        if (attributeConfigs == null || storedAttributes == null) {
            return;
        }
        Set<String> staticAttributeNames =
                isWorldPathTracingModule(module) ? collectStaticAttributeNames(module) : null;
        List<String> droppedStaticKeys = new ArrayList<>();

        for (StoredAttribute storedAttribute : storedAttributes) {
            if (storedAttribute == null || storedAttribute.name == null) {
                continue;
            }
            if (staticAttributeNames != null
                    && !staticAttributeNames.contains(storedAttribute.name)) {
                droppedStaticKeys.add(storedAttribute.name);
                continue;
            }

            String effectiveValue = storedAttribute.value;
            if (RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE.equals(storedAttribute.name)
                    && effectiveValue != null
                    && !effectiveValue.trim().isEmpty()) {
                effectiveValue = normalizeRetiredBuiltInPackPath(effectiveValue);
            }

            boolean matched = false;
            for (int i = 0; i < attributeConfigs.size(); i++) {
                var attributeConfig = attributeConfigs.get(i);

                if (!Objects.equals(attributeConfig.name, storedAttribute.name)) {
                    continue;
                }
                if (storedAttribute.type != null
                        && !Objects.equals(attributeConfig.type, storedAttribute.type)) {
                    continue;
                }

                attributeConfig.value = effectiveValue;
                matched = true;
                break;
            }
            if (!matched && staticAttributeNames != null) {
                droppedStaticKeys.add(storedAttribute.name);
            }
        }
        if (!droppedStaticKeys.isEmpty()) {
            RadianceClient.LOGGER.warn(
                    "Dropped unmigratable stored attributes on {}: {}",
                    module.name,
                    droppedStaticKeys);
        }
    }

    public static void savePipeline() {
        if (PIPELINE_CONFIG_PATH == null) {
            return;
        }

        PipelineConfigStorage storage = new PipelineConfigStorage();
        storage.mode = PipelineMode.PRESET.name();
        storage.presetName = INSTANCE.activePresetName;
        storage.presetModules = capturePresetModules();

        for (Module module : INSTANCE.modules) {
            if (!isWorldPathTracingModule(module) || module.attributeConfigs == null) {
                continue;
            }

            String configuredPath = "";
            for (AttributeConfig attributeConfig : module.attributeConfigs) {
                if (attributeConfig == null
                        || !Objects.equals(
                                attributeConfig.name, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE)) {
                    continue;
                }
                configuredPath = attributeConfig.value == null ? "" : attributeConfig.value.trim();
                break;
            }
            String effectivePath =
                    configuredPath.isEmpty() ? "" : normalizeRetiredBuiltInPackPath(configuredPath);

            Path storagePath = null;
            try {
                Path shaderPackPath = null;
                if (effectivePath.isEmpty()) {
                    if (RadianceClient.radianceDir != null) {
                        shaderPackPath =
                                RadianceClient.radianceDir
                                        .resolve(INTERNAL_RAY_TRACING_SHADER_PACK_PATH)
                                        .toAbsolutePath()
                                        .normalize();
                    }
                } else {
                    shaderPackPath = Path.of(effectivePath);
                    if (!shaderPackPath.isAbsolute() && RadianceClient.radianceDir != null) {
                        shaderPackPath = RadianceClient.radianceDir.resolve(shaderPackPath);
                    }
                    shaderPackPath = shaderPackPath.toAbsolutePath().normalize();
                }

                if (shaderPackPath != null && shaderPackPath.getFileName() != null) {
                    storagePath =
                            shaderPackPath.resolveSibling(
                                    shaderPackPath.getFileName().toString() + ".txt");
                }
            } catch (Exception e) {
                RadianceClient.LOGGER.error(
                        "Error while resolving shader pack path: {}", configuredPath, e);
            }

            if (storagePath == null) {
                continue;
            }

            Set<String> staticAttributeNames = collectStaticAttributeNames(module);
            List<StoredAttribute> storedAttributes = new ArrayList<>();
            for (AttributeConfig attributeConfig : module.attributeConfigs) {
                if (attributeConfig == null || attributeConfig.name == null) {
                    continue;
                }
                if (staticAttributeNames.contains(attributeConfig.name)) {
                    continue;
                }

                StoredAttribute storedAttribute = new StoredAttribute();
                storedAttribute.name = attributeConfig.name;
                storedAttribute.value = attributeConfig.value;
                storedAttributes.add(storedAttribute);
            }

            storedAttributes.sort(
                    Comparator.comparing(
                            attribute -> attribute.name == null ? "" : attribute.name));

            StringBuilder builder = new StringBuilder();
            for (StoredAttribute storedAttribute : storedAttributes) {
                builder.append(storedAttribute.name)
                        .append('=')
                        .append(storedAttribute.value == null ? "" : storedAttribute.value)
                        .append('\n');
            }

            try {
                if (storagePath.getParent() != null) {
                    Files.createDirectories(storagePath.getParent());
                }
                Files.writeString(storagePath, builder.toString(), StandardCharsets.UTF_8);
                module.dynamicAttributeStoragePath =
                        storagePath.toAbsolutePath().normalize().toString();
            } catch (IOException e) {
                throw new RuntimeException(e);
            }
        }

        writeConfigStorage(storage);
    }

    private static List<StoredAttribute> captureAttributes(Module module) {
        List<StoredAttribute> out = new ArrayList<>();
        if (module == null || module.attributeConfigs == null) {
            return out;
        }
        Set<String> staticAttributeNames =
                isWorldPathTracingModule(module) ? collectStaticAttributeNames(module) : null;

        for (AttributeConfig attributeConfig : module.attributeConfigs) {
            if (attributeConfig == null || attributeConfig.name == null) {
                continue;
            }
            if (staticAttributeNames != null
                    && !staticAttributeNames.contains(attributeConfig.name)) {
                continue;
            }
            StoredAttribute storedAttribute = new StoredAttribute();
            storedAttribute.type = attributeConfig.type;
            storedAttribute.name = attributeConfig.name;
            storedAttribute.value = attributeConfig.value;
            out.add(storedAttribute);
        }
        return out;
    }

    private static List<PresetStoredModule> capturePresetModules() {
        List<PresetStoredModule> list = new ArrayList<>();

        for (Module module : INSTANCE.modules) {
            PresetStoredModule storedModule = new PresetStoredModule();
            storedModule.entryName = module.name;
            storedModule.attributes = captureAttributes(module);
            list.add(storedModule);
        }

        list.sort(Comparator.comparing(m -> m.entryName == null ? "" : m.entryName));
        return list;
    }

    private static void writeConfigStorage(PipelineConfigStorage storage) {
        DumperOptions dumperOptions = new DumperOptions();
        dumperOptions.setDefaultFlowStyle(DumperOptions.FlowStyle.BLOCK);
        dumperOptions.setPrettyFlow(true);
        dumperOptions.setIndent(2);

        Yaml yaml = new Yaml(dumperOptions);
        String yamlText = yaml.dump(storage);

        try {
            Files.createDirectories(PIPELINE_CONFIG_PATH.getParent());
            Files.writeString(PIPELINE_CONFIG_PATH, yamlText, StandardCharsets.UTF_8);
        } catch (IOException e) {
            throw new RuntimeException(e);
        }
    }

    private static PipelineConfigStorage loadConfigStorage() {
        if (PIPELINE_CONFIG_PATH == null || !Files.exists(PIPELINE_CONFIG_PATH)) {
            return null;
        }

        try {
            String yamlText = Files.readString(PIPELINE_CONFIG_PATH, StandardCharsets.UTF_8);

            LoaderOptions loaderOptions = new LoaderOptions();
            TagInspector tagInspector =
                    tag -> tag.getClassName().startsWith("com.radiance.client.pipeline");
            loaderOptions.setTagInspector(tagInspector);

            Constructor constructor = new Constructor(PipelineConfigStorage.class, loaderOptions);
            Yaml yaml = new Yaml(constructor);

            PipelineConfigStorage storage = yaml.load(yamlText);
            if (storage != null) {
                storage.migrateLegacyFields();
            }
            return storage;
        } catch (Exception e) {
            RadianceClient.LOGGER.error("Error while loading pipeline config.", e);
            return null;
        }
    }

    private static boolean hasUnavailableStoredModules(PipelineStorage pipelineStorage) {
        if (pipelineStorage == null || pipelineStorage.modules == null) {
            return true;
        }

        for (StoredModule storedModule : pipelineStorage.modules) {
            if (storedModule == null || storedModule.entryName == null) {
                continue;
            }
            if (!isModuleAvailable(storedModule.entryName)) {
                return true;
            }
        }

        return false;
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
        if (isReconstructionPreset(storedPresetName)) {
            return storedPresetName;
        }
        return Presets.RT_NRD_FSR.key;
    }

    public static void loadPipeline() {
        if (INSTANCE.activePresetName != null) {
            build(false);
            return;
        }
        PipelineConfigStorage storage = loadConfigStorage();
        boolean migrated = storage == null;
        List<PresetStoredModule> overrides = null;
        if (storage != null) {
            PipelineMode loadedMode = PipelineMode.fromString(storage.mode);
            String targetPreset = null;
            if (loadedMode == PipelineMode.PIPELINE) {
                targetPreset = inferPresetFromPipeline(storage.pipeline);
                overrides = convertPipelineModulesToPresetOverrides(storage.pipeline);
                migrated = true;
                RadianceClient.LOGGER.info(
                        "Migrated legacy PIPELINE config to preset {}", targetPreset);
            } else {
                targetPreset = migratePresetName(storage.presetName);
                if (targetPreset != null && !Objects.equals(targetPreset, storage.presetName)) {
                    migrated = true;
                    RadianceClient.LOGGER.info(
                            "Migrated preset {} -> {}", storage.presetName, targetPreset);
                }
                overrides = storage.presetModules;
            }
            if (System.getenv("RADIANCE_RECONSTRUCTION") == null
                    && targetPreset != null
                    && isReconstructionPreset(targetPreset)) {
                if (isPresetAvailable(targetPreset)) {
                    INSTANCE.activePresetName = targetPreset;
                } else {
                    RadianceClient.LOGGER.warn(
                            "Stored preset {} is unavailable; selecting a supported preset",
                            targetPreset);
                }
            }
        }
        assembleDefault();
        if (overrides != null && !overrides.isEmpty()) {
            if (hadRetiredBuiltInPackOverride(overrides)
                    || overrides.stream()
                            .anyMatch(
                                    module ->
                                            module != null
                                                    && !isWorldPathTracingModuleName(
                                                            module.entryName)
                                                    && storesWorldPathTracingAttributes(module))) {
                migrated = true;
            }
            applyPresetModuleOverrides(overrides);
        }
        if (fallbackInvalidExternalPack()) {
            migrated = true;
        }
        build(migrated);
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

    private static boolean fallbackInvalidExternalPack() {
        boolean changed = false;
        for (Module module : INSTANCE.modules) {
            if (!isWorldPathTracingModule(module)) {
                continue;
            }
            AttributeConfig shaderPackPath =
                    findAttribute(module, RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
            if (shaderPackPath == null || shaderPackPath.value == null) {
                continue;
            }
            String value = shaderPackPath.value.trim();
            if (value.isEmpty() || isBuiltInDefaultPackPath(value)) {
                continue;
            }
            Path resolved = resolveShaderPackPath(value);
            String err = validateAlgorithmManifestJava(resolved);
            if (err == null) {
                err = validateShaderPackNativeSafe(resolved);
                if (err.isEmpty()) {
                    err = null;
                }
            }
            if (err != null) {
                RadianceClient.LOGGER.error(
                        "Persisted external algorithm pack {} rejected ({}); falling back to Default",
                        value,
                        err);
                shaderPackPath.value = DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
                getModuleAttributes(module);
                changed = true;
            }
        }
        return changed;
    }

    public Map<String, ModuleEntry> getModuleEntries() {
        return moduleEntries;
    }

    public List<Module> getModules() {
        return modules;
    }

    public Map<ImageConfig, List<ImageConfig>> getModuleConnections() {
        return moduleConnections;
    }

    private enum PipelineMode {
        PIPELINE,
        PRESET;

        static PipelineMode fromString(String s) {
            if (s == null) {
                return PRESET;
            }
            try {
                return PipelineMode.valueOf(s.toUpperCase(Locale.ROOT));
            } catch (Exception ignored) {
                return PRESET;
            }
        }
    }

    public static class PipelineConfigStorage {
        // new format
        public String mode;
        public String presetName;
        public PipelineStorage pipeline;
        public List<PresetStoredModule> presetModules;

        public List<StoredModule> modules;
        public List<StoredConnection> moduleConnections;
        public String finalOutputModuleId;
        public String finalOutputImageName;

        void migrateLegacyFields() {
            if (pipeline != null) {
                return;
            }
            if (modules == null || modules.isEmpty()) {
                return;
            }

            PipelineStorage ps = new PipelineStorage();
            ps.modules = modules;
            ps.moduleConnections =
                    moduleConnections != null ? moduleConnections : new ArrayList<>();
            ps.finalOutputModuleId = finalOutputModuleId;
            ps.finalOutputImageName = finalOutputImageName;

            pipeline = ps;

            // default mode for legacy, pipeline
            if (mode == null) {
                mode = "PIPELINE";
            }
        }
    }

    public static class PresetStoredModule {
        public String entryName;
        public List<StoredAttribute> attributes;
    }

    public static class PipelineStorage {
        public List<StoredModule> modules;
        public List<StoredConnection> moduleConnections;
        public String finalOutputModuleId;
        public String finalOutputImageName;
    }

    public static class StoredModule {
        public String id;
        public String entryName;
        public double x;
        public double y;
        public List<StoredAttribute> attributes;
    }

    public static class StoredAttribute {
        public String type;
        public String name;
        public String value;
    }

    public static class StoredConnection {
        public String srcModuleId;
        public String srcImageName;
        public String dstModuleId;
        public String dstImageName;
    }
}
