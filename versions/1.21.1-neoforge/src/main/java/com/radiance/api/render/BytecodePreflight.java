package com.radiance.api.render;

import com.radiance.render.contract.SourceAdmission;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Objects;
import java.util.Set;
import java.util.function.Function;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.ClassVisitor;
import org.objectweb.asm.FieldVisitor;
import org.objectweb.asm.MethodVisitor;
import org.objectweb.asm.Opcodes;

/**
 * Zero-class-loading bytecode preflight scanner for Mixin plugin admission. Reads raw {@code
 * .class} stream bytes via ASM without calling {@code Class.forName} or {@code loadClass}.
 */
public final class BytecodePreflight {
    private BytecodePreflight() {}

    public static SourceAdmission.FamilyVerdict inspect(
            String family,
            SourceAdmission.FamilyKind kind,
            ClassLoader loader,
            List<SourceAdmission.ClassExpectation> expectations) {
        Objects.requireNonNull(family, "family");
        Objects.requireNonNull(kind, "kind");
        if (loader == null) {
            return new SourceAdmission.FamilyVerdict(
                    family,
                    kind,
                    SourceAdmission.Stage.PRELOAD_PREFLIGHT,
                    SourceAdmission.Status.REJECTED_PREFLIGHT,
                    "No classloader available for bytecode preflight",
                    List.of("loader:null"),
                    0L);
        }
        return inspect(
                family,
                kind,
                internalName -> loader.getResourceAsStream(internalName + ".class"),
                expectations);
    }

    public static SourceAdmission.FamilyVerdict inspect(
            String family,
            SourceAdmission.FamilyKind kind,
            Function<String, InputStream> bytecodeSource,
            List<SourceAdmission.ClassExpectation> expectations) {
        Objects.requireNonNull(family, "family");
        Objects.requireNonNull(kind, "kind");
        Objects.requireNonNull(bytecodeSource, "bytecodeSource");
        if (expectations == null || expectations.isEmpty()) {
            return new SourceAdmission.FamilyVerdict(
                    family,
                    kind,
                    SourceAdmission.Stage.PRELOAD_PREFLIGHT,
                    SourceAdmission.Status.REJECTED_PREFLIGHT,
                    "No class expectations declared for preflight",
                    List.of("expectations:empty"),
                    0L);
        }

        int presentCount = 0;
        List<String> missing = new ArrayList<>();
        List<String> mismatches = new ArrayList<>();

        for (SourceAdmission.ClassExpectation expectation : expectations) {
            byte[] bytes;
            try (InputStream stream = bytecodeSource.apply(expectation.internalName())) {
                if (stream == null) {
                    missing.add("missing:" + expectation.internalName());
                    continue;
                }
                bytes = stream.readAllBytes();
            } catch (IOException | RuntimeException failure) {
                presentCount++;
                mismatches.add(
                        "unreadable:"
                                + expectation.internalName()
                                + ":"
                                + failure.getClass().getSimpleName());
                continue;
            }
            presentCount++;
            inspectClassBytes(expectation, bytes, mismatches);
        }

        if (presentCount == 0) {
            SourceAdmission.Status absentStatus =
                    kind == SourceAdmission.FamilyKind.OPTIONAL_ADAPTER
                            ? SourceAdmission.Status.SKIPPED_ABSENT
                            : SourceAdmission.Status.REJECTED_PREFLIGHT;
            String reason =
                    kind == SourceAdmission.FamilyKind.OPTIONAL_ADAPTER
                            ? "Optional family absent (0/"
                                    + expectations.size()
                                    + " target classes)"
                            : "Required core family classes missing from classpath";
            return new SourceAdmission.FamilyVerdict(
                    family,
                    kind,
                    SourceAdmission.Stage.PRELOAD_PREFLIGHT,
                    absentStatus,
                    reason,
                    missing,
                    0L);
        }

        if (!missing.isEmpty() || !mismatches.isEmpty()) {
            List<String> evidence = new ArrayList<>(missing.size() + mismatches.size());
            evidence.addAll(missing);
            evidence.addAll(mismatches);
            return new SourceAdmission.FamilyVerdict(
                    family,
                    kind,
                    SourceAdmission.Stage.PRELOAD_PREFLIGHT,
                    SourceAdmission.Status.REJECTED_PREFLIGHT,
                    "Target bytecode preflight failed for family " + family,
                    evidence,
                    0L);
        }

        return new SourceAdmission.FamilyVerdict(
                family,
                kind,
                SourceAdmission.Stage.PRELOAD_PREFLIGHT,
                SourceAdmission.Status.ADMITTED,
                "All " + presentCount + " target classes verified without class loading",
                List.of("verified_classes:" + presentCount),
                0L);
    }

    private static void inspectClassBytes(
            SourceAdmission.ClassExpectation expectation, byte[] bytes, List<String> mismatches) {
        final int[] majorVersion = new int[1];
        final String[] actualSuper = {""};
        final Set<String> actualInterfaces = new HashSet<>();
        final Set<String> actualMethods = new HashSet<>();
        final Set<String> actualFields = new HashSet<>();
        try {
            ClassReader reader = new ClassReader(bytes);
            reader.accept(
                    new ClassVisitor(Opcodes.ASM9) {
                        @Override
                        public void visit(
                                int version,
                                int access,
                                String name,
                                String signature,
                                String superName,
                                String[] interfaces) {
                            majorVersion[0] = version & 0xFFFF;
                            actualSuper[0] = superName == null ? "" : superName;
                            if (interfaces != null) {
                                for (String iface : interfaces) {
                                    actualInterfaces.add(iface);
                                }
                            }
                        }

                        @Override
                        public FieldVisitor visitField(
                                int access,
                                String name,
                                String descriptor,
                                String signature,
                                Object value) {
                            actualFields.add(name + ':' + descriptor);
                            return null;
                        }

                        @Override
                        public MethodVisitor visitMethod(
                                int access,
                                String name,
                                String descriptor,
                                String signature,
                                String[] exceptions) {
                            actualMethods.add(name + descriptor);
                            return null;
                        }
                    },
                    ClassReader.SKIP_CODE | ClassReader.SKIP_DEBUG | ClassReader.SKIP_FRAMES);
        } catch (RuntimeException failure) {
            mismatches.add(
                    "corrupt:"
                            + expectation.internalName()
                            + ":"
                            + failure.getClass().getSimpleName());
            return;
        }

        if (majorVersion[0] > expectation.maxClassVersion()) {
            mismatches.add(
                    "version:"
                            + expectation.internalName()
                            + ":"
                            + majorVersion[0]
                            + ">"
                            + expectation.maxClassVersion());
        }
        if (!expectation.expectedSuperName().isEmpty()
                && !expectation.expectedSuperName().equals(actualSuper[0])) {
            mismatches.add(
                    "super:"
                            + expectation.internalName()
                            + ":"
                            + actualSuper[0]
                            + "!="
                            + expectation.expectedSuperName());
        }
        for (String requiredInterface : expectation.requiredInterfaces()) {
            String normalized = requiredInterface.replace('.', '/');
            if (!actualInterfaces.contains(normalized)) {
                mismatches.add("interface:" + expectation.internalName() + ":" + normalized);
            }
        }
        for (SourceAdmission.MemberExpectation method : expectation.requiredMethods()) {
            if (!actualMethods.contains(method.name() + method.descriptor())) {
                mismatches.add(
                        "method:"
                                + expectation.internalName()
                                + ":"
                                + method.name()
                                + method.descriptor());
            }
        }
        for (SourceAdmission.MemberExpectation field : expectation.requiredFields()) {
            if (!actualFields.contains(field.name() + ':' + field.descriptor())) {
                mismatches.add(
                        "field:"
                                + expectation.internalName()
                                + ":"
                                + field.name()
                                + ":"
                                + field.descriptor());
            }
        }
    }
}
