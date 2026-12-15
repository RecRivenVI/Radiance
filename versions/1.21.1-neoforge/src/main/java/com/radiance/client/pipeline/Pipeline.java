package com.radiance.client.pipeline;

import com.radiance.api.render.RenderPlatform;
import com.radiance.client.RadianceClient;
import com.radiance.client.pipeline.config.AttributeConfig;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/** The active reconstruction and its JNI boundary. A menu edits a private draft. */
public final class Pipeline {
    public static volatile Pipeline INSTANCE = new Pipeline();
    private static PipelineConfigStore store;
    private static Map<String, ModuleEntry> moduleEntries = Map.of();
    private final List<Module> modules;
    private final Presets preset;

    private Pipeline() {
        this(null, new ArrayList<>());
    }

    Pipeline(Presets preset, List<Module> modules) {
        this.preset = preset;
        this.modules = modules;
    }

    public record ShaderPackChoice(String id, String displayName, String relativePath) {}

    public static void initFolderPath(Path folderPath) {
        store = new PipelineConfigStore(folderPath);
    }

    public static void reloadAllModuleEntries() {
        try {
            moduleEntries = Map.copyOf(ModuleEntry.loadAllModuleEntries());
        } catch (Exception e) {
            throw new RuntimeException(e);
        }
    }

    public static boolean isPresetAvailable(String name) {
        var preset = Presets.find(name);
        if (preset == null) return false;
        for (var entry : PipelineAssembler.moduleNames(preset))
            if (!moduleEntries.containsKey(entry) || !isNativeModuleAvailable(entry)) return false;
        return true;
    }

    private static Module createModule(String name) {
        return Objects.requireNonNull(moduleEntries.get(name), name).loadModule();
    }

    public List<Module> getModules() {
        return modules;
    }

    public static String getActivePreset() {
        var current = INSTANCE.preset;
        return current == null ? null : current.key;
    }

    private Module world() {
        for (var m : modules) if (ShaderPackRepository.isWorldPathTracingModule(m)) return m;
        return null;
    }

    public static Module getRayTracingModule() {
        return INSTANCE.world();
    }

    public static List<AttributeConfig> getRayTracingShaderPackAttributes() {
        return ShaderPackRepository.editableAttributes(getRayTracingModule());
    }

    /** Compact proxy records and distant LODs follow the active algorithm pack capabilities. */
    public static boolean supportsVoxyGeometry() {
        return activeWorldCapabilities().supportsDistantLodScene();
    }

    public static RenderPlatform.WorldCapabilities activeWorldCapabilities() {

        return ShaderPackRepository.capabilities(getRayTracingModule());
    }

    public static boolean isShaderPackActive(ShaderPackChoice choice) {
        return ShaderPackRepository.isActive(getRayTracingModule(), choice);
    }

    public static List<ShaderPackChoice> getAvailableShaderPacks() {
        return ShaderPackRepository.getAvailableShaderPacks();
    }

    public static boolean setShaderPack(ShaderPackChoice choice) {
        var edit = edit();
        if (!edit.selectPack(choice)) return false;
        edit.apply();
        return true;
    }

    public static void switchToPresetMode(String name) {
        var edit = edit();
        edit.selectPreset(name);
        edit.apply();
    }

    public static Editor edit() {
        return new Editor(INSTANCE);
    }

    public static final class Editor {
        private final Pipeline source;
        private final Map<String, Module> choices = new HashMap<>();
        private final Map<String, Module> packs = new HashMap<>();
        private Pipeline draft;
        private boolean reload;

        Editor(Pipeline source) {
            this.source = source;
            var modules = new ArrayList<Module>();
            for (var module : source.modules) {
                var copy = module.forEditing();
                choices.put(module.name, copy);
                modules.add(copy);
            }
            draft = new Pipeline(source.preset, modules);
        }

        public List<Module> modules() {
            return draft.modules;
        }

        public Module world() {
            return draft.world();
        }

        public List<AttributeConfig> packAttributes() {
            return ShaderPackRepository.editableAttributes(world());
        }

        public boolean selected(ShaderPackChoice choice) {
            return ShaderPackRepository.isActive(world(), choice);
        }

        public void selectPreset(String name) {
            var next = Presets.find(name);
            if (next == draft.preset && next != null) return;
            if (!isPresetAvailable(name))
                throw new IllegalArgumentException("Unavailable reconstruction: " + name);
            var modules =
                    PipelineAssembler.moduleNames(next).stream()
                            .map(id -> choices.computeIfAbsent(id, Pipeline::createModule))
                            .toList();
            draft = new Pipeline(next, modules);
        }

        public boolean selectPack(ShaderPackChoice choice) {
            var before = world();
            if (before == null || choice == null || selected(choice)) return false;
            var next = before.forEditing();
            if (!ShaderPackRepository.select(next, choice)) return false;
            packs.put(ShaderPackRepository.configured(before), before);
            var prior = packs.get(ShaderPackRepository.configured(next));
            if (prior != null) next.restoreEdits(prior);
            choices.put(next.name, next);
            draft =
                    new Pipeline(
                            draft.preset,
                            draft.modules.stream().map(m -> choices.get(m.name)).toList());
            return true;
        }

        public void reload() {
            ShaderPackRepository.refresh(world());
            reload = true;
        }

        public boolean changed() {
            if (reload
                    || draft.preset != source.preset
                    || draft.modules.size() != source.modules.size()) return true;
            for (int i = 0; i < draft.modules.size(); i++)
                if (!draft.modules.get(i).sameSettings(source.modules.get(i))) return true;
            return false;
        }

        private void requireCurrent() {
            if (INSTANCE != source)
                throw new IllegalStateException("Active pipeline changed while editing");
        }

        /** Called on the render thread. A rejected patch leaves all native modules untouched. */
        public boolean applyWithoutRebuild() {
            requireCurrent();
            if (!changed()) return true;
            if (reload || source.preset != draft.preset) return false;
            if (!new PipelineAssembler(draft.preset, draft.modules).install(true)) return false;
            draft.activate(true);
            return true;
        }

        public void apply() {
            if (!changed()) return;
            requireCurrent();
            if (!draft.install(true))
                throw new IllegalStateException(
                        ShaderPackRepository.getLastShaderPackValidationError());
        }
    }

    /** An explicit request, e.g. resource reload, must also rebuild with unchanged values. */
    public static void build() {
        if (INSTANCE.preset == null) {
            loadPipeline();
            return;
        }
        new Editor(INSTANCE).draft.install(true);
    }

    public static void emissionSamplingChanged() {
        build();
    }

    private boolean install(boolean save) {
        var world = world();
        var availability = ShaderPackRepository.prepare(world, INSTANCE.preset == null);
        if (availability == ShaderPackRepository.Availability.KEEP_RUNNING) return false;
        ShaderPackRepository.refresh(world);
        new PipelineAssembler(preset, modules).install(false);
        activate(save || availability == ShaderPackRepository.Availability.RESET_DEFAULT);
        return true;
    }

    private void activate(boolean save) {
        INSTANCE = this;
        if (store != null) store.published(preset.key, modules, save);
    }

    private static void loadPipeline() {
        var selection = store.load();
        var requested = System.getenv("RADIANCE_RECONSTRUCTION");
        String selected = selection.preset();
        if (requested != null) {
            selected =
                    switch (requested) {
                        case "NRD-FSR" -> Presets.RT_NRD_FSR.key;
                        case "NRD-DLSS" -> Presets.RT_NRD_DLSS.key;
                        case "NRD-XESS" -> Presets.RT_NRD_XESS.key;
                        case "DLSS-RR" -> Presets.RT_DLSSRR.key;
                        default ->
                                throw new IllegalArgumentException(
                                        "Unknown reconstruction: " + requested);
                    };
            if (!isPresetAvailable(selected))
                throw new IllegalStateException(
                        "Requested reconstruction unavailable: " + requested);
        } else if (!isPresetAvailable(selected)) {
            if (selected != null)
                RadianceClient.LOGGER.warn("Stored reconstruction {} is unavailable", selected);
            selected =
                    reconstructionPresets().stream()
                            .filter(Pipeline::isPresetAvailable)
                            .findFirst()
                            .orElseThrow(
                                    () ->
                                            new IllegalStateException(
                                                    "No reconstruction is available"));
        }
        var preset = Presets.find(selected);
        var modules =
                PipelineAssembler.moduleNames(preset).stream().map(Pipeline::createModule).toList();
        PipelineConfigStore.restore(modules, selection.overrides());
        new Pipeline(preset, modules).install(selection.migrate());
    }

    private static List<String> reconstructionPresets() {
        return List.of(
                Presets.RT_NRD_FSR.key,
                Presets.RT_NRD_DLSS.key,
                Presets.RT_NRD_XESS.key,
                Presets.RT_DLSSRR.key);
    }

    public static boolean isDeviceLostFailure(Throwable failure) {
        return com.radiance.client.render.RenderFailures.isDeviceLostFailure(failure);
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
                com.radiance.client.render.RenderFailures.recordFailure(
                        new com.radiance.client.render.RenderFailures.Failure(
                                com.radiance.client.render.RenderFailures.Boundary
                                        .OPTIONAL_SDK_DEGRADATION,
                                "pipeline:sdk_selector",
                                "sdk_preset_fallback",
                                "Requested preset '"
                                        + requestedPreset
                                        + "' unavailable on healthy device; degraded to '"
                                        + candidate
                                        + "'"));
                return candidate;
            }
        }
        return null;
    }

    static native boolean buildNative(long params, boolean runtimeOnly);

    public static native void collectNativeModules();

    public static native boolean isNativeModuleAvailable(String name);

    public static native String getAttributes(String name, String[] attributes, String language);

    public static native String validateShaderPackNative(String path, String language);

    public static native boolean isNativeRebuildActive();

    // Class names below are part of the YAML tags used by existing installations.
    public static class PipelineConfigStorage {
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
