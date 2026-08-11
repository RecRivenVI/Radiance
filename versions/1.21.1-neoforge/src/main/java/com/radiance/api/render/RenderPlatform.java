package com.radiance.api.render;

import com.radiance.client.pipeline.Pipeline;
import java.util.ArrayList;
import java.util.List;
import java.util.Objects;

/**
 * Common registration and source lifetime boundary. It stores participants, not a second copy of
 * the native scene. Optional integrations are installed once, without linking absent mod classes.
 */
public final class RenderPlatform {
    public static final int API_VERSION =
            com.radiance.render.contract.RenderAbi.PLATFORM_API_VERSION;
    private static volatile List<SourceIntegration> sources = List.of();
    private static long resourceEpoch = 1;
    private static final java.util.Map<String, String> AVAILABILITY =
            new java.util.LinkedHashMap<>();
    private static final java.util.Map<
                    String, com.radiance.render.contract.SourceAdmission.FamilyVerdict>
            ADMISSIONS = new java.util.LinkedHashMap<>();

    public record WorldCapabilities(
            boolean fullPathTracing,
            boolean compactGeometry,
            boolean distantLodMaterials,
            boolean nearFieldMaskGeneration,
            boolean waterVolumes,
            boolean sparseOptics) {
        public boolean supportsDistantLodScene() {
            return compactGeometry && distantLodMaterials && nearFieldMaskGeneration;
        }
    }

    /** Capabilities of the active world route, including any algorithm pack restrictions. */
    public static WorldCapabilities worldCapabilities() {
        return Pipeline.activeWorldCapabilities();
    }

    public static boolean supportsWaterVolumes() {
        return worldCapabilities().waterVolumes();
    }

    public static synchronized void sourceAvailability(String id, String reason) {
        AVAILABILITY.put(id, reason);
    }

    public static synchronized java.util.Map<String, String> availability() {
        return java.util.Map.copyOf(AVAILABILITY);
    }

    public static synchronized void recordAdmission(
            com.radiance.render.contract.SourceAdmission.FamilyVerdict verdict) {
        Objects.requireNonNull(verdict, "verdict");
        ADMISSIONS.put(verdict.family(), verdict);
        AVAILABILITY.put(
                verdict.family(),
                verdict.stage() + "/" + verdict.status() + ": " + verdict.reason());
    }

    public static synchronized java.util.Map<
                    String, com.radiance.render.contract.SourceAdmission.FamilyVerdict>
            admissions() {
        return java.util.Map.copyOf(ADMISSIONS);
    }

    private RenderPlatform() {}

    public static void initializeNative(int version) {
        if (version != API_VERSION)
            throw new IllegalStateException(
                    "Radiance Java/native render API mismatch: Java="
                            + API_VERSION
                            + ", native="
                            + version);
    }

    public static synchronized void register(int version, SourceIntegration source) {
        if (version != API_VERSION)
            throw new IllegalArgumentException("Radiance render API version mismatch: " + version);
        Objects.requireNonNull(source);
        if (source.id().isBlank() || sources.stream().anyMatch(s -> s.id().equals(source.id())))
            throw new IllegalArgumentException(
                    "Duplicate or empty rendering source: " + source.id());
        var next = new ArrayList<>(sources);
        next.add(source);
        sources = List.copyOf(next);
        AVAILABILITY.put(source.id(), "已登记；实际绘制见下方运行记录");
    }

    public static List<SourceIntegration> sources() {
        return sources;
    }

    public static synchronized long resourceEpoch() {
        return resourceEpoch;
    }

    public static synchronized void resourcesInvalidated() {
        ++resourceEpoch;
        clearSources(SourceIntegration::resourcesInvalidated);
    }

    public static void worldClosed() {
        clearSources(SourceIntegration::worldClosed);
    }

    public static List<String> integrations() {
        return sources.stream().map(SourceIntegration::id).toList();
    }

    private static void clearSources(java.util.function.Consumer<SourceIntegration> notify) {
        var cleanup = new com.radiance.client.render.LifecycleCleanup();
        for (var source : sources) cleanup.run(() -> notify.accept(source));
        cleanup.run(BlockEntityPublications::clear);
        cleanup.rethrow();
    }
}
