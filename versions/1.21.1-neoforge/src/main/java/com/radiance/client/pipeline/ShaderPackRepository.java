package com.radiance.client.pipeline;

import static com.radiance.client.pipeline.PipelineAssembler.RAY_TRACING_MODULE_NAME;

import com.radiance.api.render.RenderPlatform;
import com.radiance.client.RadianceClient;
import com.radiance.client.option.Options;
import com.radiance.client.pipeline.Pipeline.ShaderPackChoice;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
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
import org.yaml.snakeyaml.Yaml;

/** The pack catalog, its declared capabilities and the selected pack's editable attributes. */
public final class ShaderPackRepository {
    private ShaderPackRepository() {}

    static final String RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE =
            "render_pipeline.module.ray_tracing.attribute.shader_pack_path";
    static final String DEFAULT_RAY_TRACING_SHADER_PACK_PATH =
            "shaders/world/ray_tracing/default.zip";
    private static final String INTERNAL_SHADER_PACK_DIRECTORY = "shaders/world/ray_tracing";
    static final List<String> RETIRED_BUILT_IN_PACK_NAMES =
            List.of(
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
    private static volatile String lastShaderPackValidationError = null;

    static boolean isWorldPathTracingModuleName(String moduleName) {
        return Objects.equals(moduleName, RAY_TRACING_MODULE_NAME);
    }

    static boolean isWorldPathTracingModule(Module module) {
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
                        .thenComparingInt(ShaderPackRepository::builtInShaderPackRank)
                        .thenComparing(choice -> choice.displayName().toLowerCase(Locale.ROOT))
                        .thenComparing(ShaderPackChoice::id));
        return Collections.unmodifiableList(shaderPacks);
    }

    static RenderPlatform.WorldCapabilities capabilities(Module module) {
        if (module == null) {
            return new RenderPlatform.WorldCapabilities(false, false, false, false, false, false);
        }
        AttributeConfig path = module.getAttribute(RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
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
        return !staticNames(module).contains(attributeConfig.name);
    }

    static List<AttributeConfig> editableAttributes(Module module) {
        if (module == null) {
            return List.of();
        }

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

    static Path resolveShaderPackPath(String configuredPath) {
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
            stream.filter(ShaderPackRepository::isShaderPackCandidate)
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
                    Pipeline.validateShaderPackNative(
                            resolvedPath.toString(), getCurrentLanguageCode());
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

    static String configured(Module module) {
        var path = module.getAttribute(RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
        return normalizeRetiredBuiltInPackPath(path == null ? null : path.value);
    }

    static boolean isActive(Module module, ShaderPackChoice choice) {
        return module != null
                && choice != null
                && resolveShaderPackPath(configured(module))
                        .equals(
                                resolveShaderPackPath(
                                        normalizeRetiredBuiltInPackPath(choice.relativePath())));
    }

    static boolean select(Module module, ShaderPackChoice choice) {
        if (module == null || !isShaderPackSelectable(choice)) return false;
        String next = normalizeRetiredBuiltInPackPath(choice.relativePath());
        var attr = module.getAttribute(RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE);
        if (attr == null || isActive(module, choice)) return false;
        lastShaderPackValidationError = null;
        if (!isBuiltInDefaultPackPath(next)) {
            String rejection = validateShaderPackNativeSafe(resolveShaderPackPath(next));
            if (!rejection.isEmpty()) {
                lastShaderPackValidationError = rejection;
                RadianceClient.LOGGER.error(
                        "Rejected algorithm pack {} during native preflight: {}", next, rejection);
                return false;
            }
        }
        attr.value = next;
        refresh(module);
        return true;
    }

    enum Availability {
        READY,
        RESET_DEFAULT,
        KEEP_RUNNING
    }

    static Availability prepare(Module world, boolean startup) {
        String path = configured(world);
        if (isBuiltInDefaultPackPath(path)) return Availability.READY;
        Path file = resolveShaderPackPath(path);
        String error = validateAlgorithmManifestJava(file);
        boolean disabled = error == null && !isShaderPackValueSelectable(path);
        if (disabled) error = "Chunk emission collection required";
        if (error == null) error = validateShaderPackNativeSafe(file);
        if (error.isEmpty()) return Availability.READY;
        lastShaderPackValidationError = error;
        // A running pack can outlive its source file. Never replace that graph or its
        // saved settings just because a resource reload observed a half-written archive.
        if (!startup && !disabled) {
            RadianceClient.LOGGER.error(
                    "Algorithm pack {} rejected ({}). Keeping the running pipeline.", path, error);
            return Availability.KEEP_RUNNING;
        }
        RadianceClient.LOGGER.error(
                "Algorithm pack {} rejected ({}). Falling back to Default.", path, error);
        world.getAttribute(RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE).value =
                DEFAULT_RAY_TRACING_SHADER_PACK_PATH;
        return Availability.RESET_DEFAULT;
    }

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

    static Set<String> staticNames(Module module) {
        var names = new HashSet<String>();
        if (module.staticAttributeConfigs != null)
            for (var attribute : module.staticAttributeConfigs) names.add(attribute.name);
        return names;
    }

    static void refresh(Module module) {
        if (!isWorldPathTracingModule(module)) return;
        String path = configured(module);
        Path sidecar = PipelineConfigStore.sidecar(path);
        boolean samePack = sidecar.toString().equals(module.dynamicAttributeStoragePath);
        var attributes = Module.copyAttributeConfigs(module.staticAttributeConfigs);
        var current = new HashMap<String, String>();
        var pairs = new ArrayList<String>();
        var fixed = staticNames(module);
        for (var a : module.attributeConfigs) {
            if (!samePack && !fixed.contains(a.name)) continue;
            String value =
                    a.name.equals(RAY_TRACING_SHADER_PACK_PATH_ATTRIBUTE)
                            ? path
                            : Objects.requireNonNullElse(a.value, "");
            current.put(a.name, value);
            pairs.add(a.name);
            pairs.add(value);
        }
        var metadata =
                Pipeline.getAttributes(
                        module.name, pairs.toArray(String[]::new), getCurrentLanguageCode());
        Map<String, String> translations = new HashMap<>();
        readMetadata(metadata, attributes, translations);
        PipelineConfigStore.migrateRetiredPackSettingsFileIfNeeded(sidecar);
        PipelineConfigStore.applyPackSettingsFile(sidecar, attributes);
        for (var config : attributes)
            if (current.containsKey(config.name)) config.value = current.get(config.name);
        module.refreshAttributeConfigs(attributes, samePack);
        module.dynamicTranslations = translations;
        module.dynamicAttributeStoragePath = sidecar.toString();
    }

    private static void readMetadata(
            String metadata, List<AttributeConfig> attributes, Map<String, String> translations) {
        if (metadata == null
                || metadata.isBlank()
                || !(new Yaml().load(metadata) instanceof Map<?, ?> root)) return;
        if (root.get("attributes") instanceof List<?> nodes) {
            for (var node : nodes) {
                if (!(node instanceof Map<?, ?> map)
                        || map.get("name") == null
                        || map.get("type") == null) continue;
                var config = new AttributeConfig();
                config.name = map.get("name").toString();
                config.type = map.get("type").toString();
                config.value =
                        Objects.toString(
                                map.containsKey("default_value")
                                        ? map.get("default_value")
                                        : map.get("value"),
                                "");
                attributes.add(config);
            }
        }
        if (root.get("translations") instanceof Map<?, ?> entries) {
            for (var entry : entries.entrySet())
                if (entry.getKey() != null && entry.getValue() != null)
                    translations.put(entry.getKey().toString(), entry.getValue().toString());
        }
    }
}
