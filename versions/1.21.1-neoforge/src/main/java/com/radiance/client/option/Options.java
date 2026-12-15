package com.radiance.client.option;

import com.radiance.client.RadianceClient;
import com.radiance.client.pipeline.Pipeline;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Properties;
import net.minecraft.client.Minecraft;

public class Options {

    public static final String OPTION_PROPERTIES = "options.properties";

    public static final String CATEGORY_GAMEPLAY = "options.video.category.gameplay";
    public static final String CATEGORY_WINDOW = "options.video.category.window";
    public static final String CATEGORY_DLSS = "options.video.category.dlss";
    public static final String CATEGORY_TERRAIN = "options.video.category.terrain";
    public static final String CATEGORY_PIPELINE = "options.video.category.pipeline";

    public static final String CHUNK_BUILDING_BATCH_SIZE_KEY =
            "options.video.chunk_building_batch_size";
    public static final String CHUNK_BUILDING_TOTAL_BATCHES_KEY =
            "options.video.chunk_building_total_batches";
    public static final String CHUNK_BUILDING_THREADS_KEY = "options.video.chunk_building_threads";
    public static final String COLLECT_CHUNK_EMISSION_KEY = "options.video.collect_chunk_emission";
    public static final String BOUNDARY_FOG_KEY = "options.video.boundary_fog";
    public static final String PIPELINE_SETUP_KEY = "options.video.pipeline_setup";

    public static int maxFps = 260;
    public static int inactivityFpsLimit = 260;
    public static boolean vsync = true;
    public static int dlssSrModel = 0;
    public static int dlssRrModel = 4;
    public static int dlssFgModel = 0;
    public static boolean dlssFrameGeneration = false;
    public static int reflexMode = 1;

    public static native void nativeSetReflexMode(int mode);

    public static void setReflexMode(int mode, boolean write) {
        if (mode < 0 || mode > 2) throw new IllegalArgumentException("Invalid Reflex mode");
        nativeSetReflexMode(mode);
        reflexMode = mode;
        if (write) overwriteConfig();
    }

    public static final java.util.List<Integer> DLSS_SR_MODELS =
            java.util.List.of(0, 5, 6, 10, 11, 12, 13);
    public static final java.util.List<Integer> DLSS_RR_MODELS = java.util.List.of(0, 4, 5, 6);
    public static final java.util.List<Integer> DLSS_FG_MODELS = java.util.List.of(0);

    private static int readDlssModel(
            Properties props, String key, int fallback, java.util.List<Integer> models) {
        try {
            int value = Integer.parseInt(props.getProperty(key, Integer.toString(fallback)));
            return models.contains(value) ? value : fallback;
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    public static void setDlssModels(
            int sr, int rr, int fg, boolean frameGeneration, boolean write) {
        if (!DLSS_SR_MODELS.contains(sr)
                || !DLSS_RR_MODELS.contains(rr)
                || !DLSS_FG_MODELS.contains(fg))
            throw new IllegalArgumentException("Unsupported DLSS model selection");
        nativeSetDlssModels(sr, rr, fg, frameGeneration, write);
        dlssSrModel = sr;
        dlssRrModel = rr;
        dlssFgModel = fg;
        dlssFrameGeneration = frameGeneration;
        if (write) overwriteConfig();
    }

    public static native boolean nativeIsDlssFrameGenerationAvailable();

    public static native void nativeSetDlssModels(
            int sr, int rr, int fg, boolean frameGeneration, boolean write);

    public static int chunkBuildingBatchSize = 12;
    public static int chunkBuildingTotalBatches = 12;
    public static int chunkBuildingThreads = getDefaultChunkBuildingThreads();
    public static boolean collectChunkEmission = false;
    public static boolean boundaryFog = true;

    public static boolean hdrEnabled = true;
    public static float displayWhiteNits = 200f;
    public static float uiWhiteNits = 0f;
    public static float displayPeakNits = 0f;
    public static boolean bloomEnabled = true;
    private static final float DEFAULT_BLOOM_STRENGTH = 0.03f;
    private static final int DISPLAY_DEFAULTS_REVISION = 1;
    public static float bloomStrength = DEFAULT_BLOOM_STRENGTH;

    public static native void nativeSetDisplaySettings(
            boolean hdr,
            float white,
            float uiWhite,
            float peak,
            boolean bloom,
            float strength,
            boolean write);

    public static native String nativeDisplayStatus();

    public static void setDisplaySettings(
            boolean hdr,
            float white,
            float uiWhite,
            float peak,
            boolean bloom,
            float strength,
            boolean write) {
        if (!Float.isFinite(white)
                || !Float.isFinite(uiWhite)
                || !Float.isFinite(peak)
                || !Float.isFinite(strength))
            throw new IllegalArgumentException("Display values must be finite");
        hdrEnabled = hdr;
        displayWhiteNits = Math.clamp(white, 80f, 400f);
        uiWhiteNits = uiWhite <= 0 ? 0 : Math.clamp(uiWhite, 80f, 1000f);
        displayPeakNits = peak <= 0 ? 0 : Math.clamp(peak, 80f, 10000f);
        bloomEnabled = bloom;
        bloomStrength = Math.clamp(strength, 0f, 1f);
        nativeSetDisplaySettings(
                hdrEnabled,
                displayWhiteNits,
                uiWhiteNits,
                displayPeakNits,
                bloomEnabled,
                bloomStrength,
                write);
        if (write) overwriteConfig();
    }

    public static int getMaxChunkBuildingThreads() {
        int availableProcessors = Runtime.getRuntime().availableProcessors();
        boolean is64Bits = System.getProperty("os.arch", "").contains("64");
        return Math.max(1, is64Bits ? availableProcessors : Math.min(availableProcessors, 4));
    }

    public static int clampChunkBuildingThreads(int chunkBuildingThreads) {
        return Math.max(1, Math.min(chunkBuildingThreads, getMaxChunkBuildingThreads()));
    }

    private static int getDefaultChunkBuildingThreads() {
        return clampChunkBuildingThreads(
                Math.max(1, (int) (Runtime.getRuntime().availableProcessors() * 0.6)));
    }

    static void migrateDisplayDefaults(Properties props) {
        if (Integer.parseInt(props.getProperty("displayDefaultsRevision", "0"))
                >= DISPLAY_DEFAULTS_REVISION) return;
        // Only the first HDR candidate's defaults migrate; custom choices and later edits survive.
        if (Float.parseFloat(props.getProperty("uiWhiteNits", "0")) == 200f)
            props.setProperty("uiWhiteNits", "0");
        if (Float.parseFloat(
                        props.getProperty("bloomStrength", Float.toString(DEFAULT_BLOOM_STRENGTH)))
                == 0.08f)
            props.setProperty("bloomStrength", Float.toString(DEFAULT_BLOOM_STRENGTH));
        props.setProperty("displayDefaultsRevision", Integer.toString(DISPLAY_DEFAULTS_REVISION));
    }

    public static void readOptions() {
        Path path = RadianceClient.radianceDir.resolve(OPTION_PROPERTIES);
        if (!Files.exists(path)) {
            setDisplaySettings(
                    hdrEnabled,
                    displayWhiteNits,
                    uiWhiteNits,
                    displayPeakNits,
                    bloomEnabled,
                    bloomStrength,
                    false);
            overwriteConfig();
            return;
        }

        try {
            Properties props = SettingsFile.readOptions(path);
            migrateDisplayDefaults(props);
            setReflexMode(readDlssModel(props, "reflexMode", 1, java.util.List.of(0, 1, 2)), false);
            setDlssModels(
                    readDlssModel(props, "dlssSrModel", 0, DLSS_SR_MODELS),
                    readDlssModel(props, "dlssRrModel", 4, DLSS_RR_MODELS),
                    readDlssModel(props, "dlssFgModel", 0, DLSS_FG_MODELS),
                    Boolean.parseBoolean(props.getProperty("dlssFrameGeneration", "false")),
                    false);

            setMaxFps(Integer.parseInt(props.getProperty("maxFps", String.valueOf(maxFps))), false);
            setInactivityFpsLimit(
                    Integer.parseInt(
                            props.getProperty(
                                    "inactivityFpsLimit", String.valueOf(inactivityFpsLimit))),
                    false);
            setChunkBuildingBatchSize(
                    Integer.parseInt(
                            props.getProperty(
                                    "chunkBuildingBatchSize",
                                    String.valueOf(chunkBuildingBatchSize))),
                    false);
            setChunkBuildingTotalBatches(
                    Integer.parseInt(
                            props.getProperty(
                                    "chunkBuildingTotalBatches",
                                    String.valueOf(chunkBuildingTotalBatches))),
                    false);
            setChunkBuildingThreads(
                    Integer.parseInt(
                            props.getProperty(
                                    "chunkBuildingThreads", String.valueOf(chunkBuildingThreads))),
                    false);
            setCollectChunkEmission(
                    Boolean.parseBoolean(
                            props.getProperty(
                                    "collectChunkEmission", String.valueOf(collectChunkEmission))),
                    false);
            setBoundaryFog(
                    Boolean.parseBoolean(
                            props.getProperty("boundaryFog", String.valueOf(boundaryFog))),
                    false);

            setDisplaySettings(
                    Boolean.parseBoolean(props.getProperty("hdrEnabled", "true")),
                    Float.parseFloat(props.getProperty("displayWhiteNits", "200")),
                    Float.parseFloat(props.getProperty("uiWhiteNits", "0")),
                    Float.parseFloat(props.getProperty("displayPeakNits", "0")),
                    Boolean.parseBoolean(props.getProperty("bloomEnabled", "true")),
                    Float.parseFloat(
                            props.getProperty(
                                    "bloomStrength", Float.toString(DEFAULT_BLOOM_STRENGTH))),
                    false);
        } catch (IOException e) {
            throw new java.io.UncheckedIOException("Cannot read " + path, e);
        }
        overwriteConfig();
    }

    public static void overwriteConfig() {
        SettingsFile.writeOptions(
                RadianceClient.radianceDir.resolve(OPTION_PROPERTIES), snapshot());
    }

    static Properties snapshot() {
        Properties props = new Properties();
        props.setProperty("maxFps", String.valueOf(maxFps));
        props.setProperty("inactivityFpsLimit", String.valueOf(inactivityFpsLimit));
        props.setProperty("reflexMode", String.valueOf(reflexMode));
        props.setProperty("dlssSrModel", String.valueOf(dlssSrModel));
        props.setProperty("dlssRrModel", String.valueOf(dlssRrModel));
        props.setProperty("dlssFgModel", String.valueOf(dlssFgModel));
        props.setProperty("dlssFrameGeneration", String.valueOf(dlssFrameGeneration));
        props.setProperty("chunkBuildingBatchSize", String.valueOf(chunkBuildingBatchSize));
        props.setProperty("chunkBuildingTotalBatches", String.valueOf(chunkBuildingTotalBatches));
        props.setProperty("chunkBuildingThreads", String.valueOf(chunkBuildingThreads));
        props.setProperty("collectChunkEmission", String.valueOf(collectChunkEmission));
        props.setProperty("boundaryFog", String.valueOf(boundaryFog));
        props.setProperty("hdrEnabled", String.valueOf(hdrEnabled));
        props.setProperty("displayWhiteNits", String.valueOf(displayWhiteNits));
        props.setProperty("uiWhiteNits", String.valueOf(uiWhiteNits));
        props.setProperty("displayPeakNits", String.valueOf(displayPeakNits));
        props.setProperty("bloomEnabled", String.valueOf(bloomEnabled));
        props.setProperty("bloomStrength", String.valueOf(bloomStrength));
        props.setProperty("displayDefaultsRevision", Integer.toString(DISPLAY_DEFAULTS_REVISION));
        return props;
    }

    public static native void nativeSetMaxFps(int maxFps, boolean write);

    public static void setMaxFps(int maxFps, boolean write) {
        Options.maxFps = maxFps;
        nativeSetMaxFps(maxFps, write);
        if (write) {
            overwriteConfig();
        }
    }

    public static native void nativeSetInactivityFpsLimit(int inactivityFpsLimit, boolean write);

    public static void setInactivityFpsLimit(int inactivityFpsLimit, boolean write) {
        Options.inactivityFpsLimit = inactivityFpsLimit;
        nativeSetInactivityFpsLimit(inactivityFpsLimit, write);
        if (write) {
            overwriteConfig();
        }
    }

    public static native void nativeSetVsync(boolean vsync, boolean write);

    // Vanilla's enableVsync/options.txt owns persistence; Window forwards its active value here.
    public static void setVsync(boolean vsync) {
        Options.vsync = vsync;
        nativeSetVsync(vsync, false);
    }

    public static native void nativeSetChunkBuildingBatchSize(
            int chunkBuildingBatchSize, boolean write);

    public static void setChunkBuildingBatchSize(int chunkBuildingBatchSize, boolean write) {
        Options.chunkBuildingBatchSize = chunkBuildingBatchSize;
        nativeSetChunkBuildingBatchSize(chunkBuildingBatchSize, write);
        if (write) {
            overwriteConfig();
        }
    }

    public static native void nativeSetChunkBuildingTotalBatches(
            int chunkBuildingTotalBatches, boolean write);

    public static void setChunkBuildingTotalBatches(int chunkBuildingTotalBatches, boolean write) {
        Options.chunkBuildingTotalBatches = chunkBuildingTotalBatches;
        nativeSetChunkBuildingTotalBatches(chunkBuildingTotalBatches, write);
        if (write) {
            overwriteConfig();
        }
    }

    public static void setChunkBuildingThreads(int chunkBuildingThreads, boolean write) {
        Options.chunkBuildingThreads = clampChunkBuildingThreads(chunkBuildingThreads);
        if (write) {
            overwriteConfig();
        }
    }

    public static native void nativeSetCollectChunkEmission(
            boolean collectChunkEmission, boolean write);

    public static void setCollectChunkEmission(boolean collectChunkEmission, boolean write) {
        boolean changed = Options.collectChunkEmission != collectChunkEmission;
        nativeSetCollectChunkEmission(collectChunkEmission, write);
        Options.collectChunkEmission = collectChunkEmission;

        if (changed && write) {
            Pipeline.emissionSamplingChanged();
            // Rebuild texture-derived emitters when sampling is enabled, not while it is off.
            if (collectChunkEmission) Minecraft.getInstance().reloadResourcePacks();
        }

        if (write) {
            overwriteConfig();
        }
    }

    public static void setBoundaryFog(boolean enabled, boolean write) {
        boundaryFog = enabled;
        if (write) overwriteConfig();
    }
}
