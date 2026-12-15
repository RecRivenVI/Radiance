package com.radiance.client.option;

import static org.junit.jupiter.api.Assertions.*;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Properties;
import java.util.Set;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

final class SettingsFileTest {
    @Test
    void onlyGlobalPreferencesArePublished() {
        var global = Options.snapshot();
        for (String key :
                Set.of(
                        "maxFps",
                        "reflexMode",
                        "dlssRrModel",
                        "dlssSrModel",
                        "dlssFrameGeneration",
                        "boundaryFog",
                        "collectChunkEmission",
                        "displayWhiteNits")) assertTrue(global.containsKey(key), key);
        for (String key :
                Set.of(
                        "vsync",
                        "rayBounces",
                        "dlssMode",
                        "upscalerType",
                        "upscalerQuality",
                        "denoiserMode")) assertFalse(global.containsKey(key), key);
    }

    @Test
    void compareValuesInsteadOfRewritingTheDateOnEveryOpenAndClose(@TempDir Path directory)
            throws IOException {
        var file = directory.resolve("options.properties");
        String contents = "# Original date\nb=80\na=17\n";
        Files.writeString(file, contents);
        var options = new Properties();
        options.setProperty("a", "17");
        options.setProperty("b", "80");
        SettingsFile.writeOptions(file, options);
        assertEquals(contents, Files.readString(file));
        options.setProperty("b", "81");
        SettingsFile.writeOptions(file, options);
        assertEquals(options, SettingsFile.readOptions(file));
        try (var files = Files.list(directory)) {
            assertEquals(java.util.List.of(file), files.toList());
        }
    }
}
