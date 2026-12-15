package com.radiance.client.render;

import com.radiance.client.RadianceClient;
import java.util.*;

/** Bounded diagnostics for isolated resource/optional SDK failures; device loss never degrades. */
public final class RenderFailures {
    private RenderFailures() {}

    public enum Boundary {
        BAD_RESOURCE_LABPBR_FALLBACK,
        OPTIONAL_SDK_DEGRADATION
    }

    public record Failure(Boundary boundary, String sourceId, String stage, String reason) {}

    private static final int LIMIT = 128;
    private static final Deque<Failure> RECENT = new ArrayDeque<>();
    private static final Set<String> LOGGED = new HashSet<>();

    public static synchronized void recordFailure(Failure failure) {
        Objects.requireNonNull(failure);
        if (RECENT.size() == LIMIT) RECENT.removeFirst();
        RECENT.addLast(failure);
        String key = failure.boundary() + "|" + failure.sourceId() + "|" + failure.stage();
        if (LOGGED.size() < LIMIT && LOGGED.add(key))
            RadianceClient.LOGGER.warn(
                    "Isolated failure [{}] source={} stage={}: {}",
                    failure.boundary(),
                    failure.sourceId(),
                    failure.stage(),
                    failure.reason());
    }

    static synchronized List<Failure> recentFailures() {
        return List.copyOf(RECENT);
    }

    static synchronized void clearFailuresForTest() {
        RECENT.clear();
        LOGGED.clear();
    }

    public static boolean isDeviceLostFailure(Throwable failure) {
        Throwable cursor = failure;
        for (int depth = 0; cursor != null && depth < 32; depth++, cursor = cursor.getCause())
            if (cursor.getMessage() != null && cursor.getMessage().contains("VK_ERROR_DEVICE_LOST"))
                return true;
        return false;
    }
}
