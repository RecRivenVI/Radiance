package com.radiance.api.render;

import java.lang.reflect.Field;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Installs real registrations for a test and restores both views of the registry. */
public final class RegisteredSources implements AutoCloseable {
    private final Field field;
    private final Object previous;
    private final Map<String, String> availability;
    private final Map<String, String> saved;

    @SuppressWarnings("unchecked")
    public RegisteredSources(SourceIntegration... sources) throws ReflectiveOperationException {
        field = RenderPlatform.class.getDeclaredField("sources");
        field.setAccessible(true);
        previous = field.get(null);
        var status = RenderPlatform.class.getDeclaredField("AVAILABILITY");
        status.setAccessible(true);
        availability = (Map<String, String>) status.get(null);
        saved = new LinkedHashMap<>(availability);
        field.set(null, new SourceHooks.Dispatch(List.of()));
        try {
            for (var source : sources) RenderPlatform.register(RenderPlatform.API_VERSION, source);
        } catch (RuntimeException | Error failure) {
            close();
            throw failure;
        }
    }

    @Override
    public void close() throws IllegalAccessException {
        field.set(null, previous);
        availability.clear();
        availability.putAll(saved);
    }
}
