package com.radiance.api.render;

import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.*;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.ClassWriter;
import org.objectweb.asm.tree.ClassNode;

/** Explicitly reviewed behavior, keyed by activity and by class structure without debug data. */
public final class ReviewedTransformations {
    private record Evidence(String resource, String digest) {}

    private static final Map<String, Evidence> ENTRIES = new HashMap<>();
    private static final Map<String, Boolean> VERIFIED = new HashMap<>();

    private ReviewedTransformations() {}

    public static synchronized void register(String activity, String resource, String sha256) {
        if (activity.isBlank() || resource.isBlank() || !sha256.matches("[0-9a-f]{64}"))
            throw new IllegalArgumentException("Incomplete reviewed transformation");
        Evidence evidence = new Evidence(resource, sha256);
        Evidence previous = ENTRIES.putIfAbsent(activity, evidence);
        if (previous != null && !previous.equals(evidence))
            throw new IllegalStateException("Conflicting transformation: " + activity);
    }

    public static synchronized boolean matches(String activity, String digest) {
        Evidence evidence = ENTRIES.get(activity);
        return evidence != null && evidence.digest.equals(digest);
    }

    static String fingerprint(byte[] bytes) throws NoSuchAlgorithmException {
        var node = new ClassNode();
        new ClassReader(bytes).accept(node, ClassReader.SKIP_DEBUG | ClassReader.SKIP_FRAMES);
        // Build a fresh constant pool so discarded attributes leave no debug-only entries.
        var writer = new ClassWriter(0);
        node.accept(writer);
        return HexFormat.of()
                .formatHex(MessageDigest.getInstance("SHA-256").digest(writer.toByteArray()));
    }

    public static synchronized boolean accepts(String activity) {
        Evidence evidence = ENTRIES.get(activity);
        if (evidence == null) return false;
        return VERIFIED.computeIfAbsent(
                activity,
                key -> {
                    try (var input =
                            ReviewedTransformations.class
                                    .getClassLoader()
                                    .getResourceAsStream(evidence.resource)) {
                        String digest =
                                input == null ? "missing" : fingerprint(input.readAllBytes());
                        boolean accepted = matches(key, digest);
                        com.mojang.logging.LogUtils.getLogger()
                                .info(
                                        "TAKEOVER_SOURCE reviewed-mixin={} structuralSha256={} verified={}",
                                        key,
                                        digest,
                                        accepted);
                        return accepted;
                    } catch (java.io.IOException
                            | NoSuchAlgorithmException
                            | IllegalArgumentException failure) {
                        return false;
                    }
                });
    }
}
