package com.radiance.client.option;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.UncheckedIOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Properties;

public final class SettingsFile {
    private SettingsFile() {}

    static Properties readOptions(Path path) throws IOException {
        var options = new Properties();
        try (var input = Files.newInputStream(path)) {
            options.load(input);
        }
        return options;
    }

    static void writeOptions(Path path, Properties options) {
        try {
            // Properties.store adds the current date. Compare values before encoding.
            if (Files.isRegularFile(path) && options.equals(readOptions(path))) return;
            var encoded = new ByteArrayOutputStream();
            options.store(encoded, "Options");
            replace(path, encoded.toByteArray());
        } catch (IOException failure) {
            throw new UncheckedIOException("Cannot write " + path, failure);
        }
    }

    public static void writeText(Path path, String text) {
        try {
            if (Files.exists(path) && text.equals(Files.readString(path))) return;
            replace(path, text.getBytes(StandardCharsets.UTF_8));
        } catch (IOException failure) {
            throw new UncheckedIOException("Cannot write " + path, failure);
        }
    }

    private static void replace(Path path, byte[] contents) throws IOException {
        var parent = path.toAbsolutePath().getParent();
        Files.createDirectories(parent);
        var tmp = Files.createTempFile(parent, ".radiance-settings-", ".tmp");
        try {
            Files.write(tmp, contents);
            try {
                Files.move(
                        tmp,
                        path,
                        StandardCopyOption.ATOMIC_MOVE,
                        StandardCopyOption.REPLACE_EXISTING);
            } catch (AtomicMoveNotSupportedException unsupported) {
                Files.move(tmp, path, StandardCopyOption.REPLACE_EXISTING);
            }
        } finally {
            Files.deleteIfExists(tmp);
        }
    }
}
