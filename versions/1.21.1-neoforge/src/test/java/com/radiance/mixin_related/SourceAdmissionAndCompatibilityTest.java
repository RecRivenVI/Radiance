package com.radiance.mixin_related;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.api.render.BytecodePreflight;
import com.radiance.render.contract.SourceAdmission;
import java.io.ByteArrayInputStream;
import java.io.InputStream;
import java.util.List;
import java.util.Map;
import org.junit.jupiter.api.Test;
import org.objectweb.asm.ClassWriter;
import org.objectweb.asm.Opcodes;

class SourceAdmissionAndCompatibilityTest {
    private static byte[] buildSampleTargetClass(
            int version, String methodName, String methodDesc, String fieldName, String fieldDesc) {
        ClassWriter cw = new ClassWriter(0);
        cw.visit(
                version,
                Opcodes.ACC_PUBLIC,
                "com/example/synthetic/SampleTarget",
                null,
                "java/lang/Object",
                new String[] {"java/lang/AutoCloseable"});
        cw.visitField(Opcodes.ACC_PRIVATE, fieldName, fieldDesc, null, null).visitEnd();
        var mv = cw.visitMethod(Opcodes.ACC_PUBLIC, methodName, methodDesc, null, null);
        mv.visitCode();
        mv.visitInsn(Opcodes.RETURN);
        mv.visitMaxs(0, 2);
        mv.visitEnd();
        cw.visitEnd();
        return cw.toByteArray();
    }

    private static ClassLoader noLoadClassLoader(Map<String, byte[]> resources) {
        return new ClassLoader(null) {
            @Override
            protected Class<?> loadClass(String name, boolean resolve) {
                throw new AssertionError("Preflight must NEVER load class: " + name);
            }

            @Override
            protected Class<?> findClass(String name) {
                throw new AssertionError("Preflight must NEVER find/load class: " + name);
            }

            @Override
            public InputStream getResourceAsStream(String name) {
                byte[] bytes = resources.get(name);
                return bytes == null ? null : new ByteArrayInputStream(bytes);
            }
        };
    }

    @Test
    void preflightVerifiesDescriptorsWithoutLoadingTargetClasses() {
        byte[] validBytes = buildSampleTargetClass(Opcodes.V21, "tick", "(I)V", "state", "I");
        ClassLoader loader =
                noLoadClassLoader(Map.of("com/example/synthetic/SampleTarget.class", validBytes));

        var matching =
                List.of(
                        new SourceAdmission.ClassExpectation(
                                "com/example/synthetic/SampleTarget",
                                Opcodes.V21,
                                "java/lang/Object",
                                List.of("java/lang/AutoCloseable"),
                                List.of(new SourceAdmission.MemberExpectation("tick", "(I)V")),
                                List.of(new SourceAdmission.MemberExpectation("state", "I"))));

        var ok =
                BytecodePreflight.inspect(
                        "synthetic", SourceAdmission.FamilyKind.OPTIONAL_ADAPTER, loader, matching);
        assertEquals(SourceAdmission.Stage.PRELOAD_PREFLIGHT, ok.stage());
        assertEquals(SourceAdmission.Status.ADMITTED, ok.status());

        // Incompatible method descriptor must fail preflight cleanly without loading the class.
        var badDescriptor =
                List.of(
                        new SourceAdmission.ClassExpectation(
                                "com/example/synthetic/SampleTarget",
                                Opcodes.V21,
                                "java/lang/Object",
                                List.of("java/lang/AutoCloseable"),
                                List.of(new SourceAdmission.MemberExpectation("tick", "(F)V")),
                                List.of(new SourceAdmission.MemberExpectation("state", "I"))));
        var rejectedMethod =
                BytecodePreflight.inspect(
                        "synthetic",
                        SourceAdmission.FamilyKind.OPTIONAL_ADAPTER,
                        loader,
                        badDescriptor);
        assertEquals(SourceAdmission.Status.REJECTED_PREFLIGHT, rejectedMethod.status());
        assertTrue(
                rejectedMethod
                        .evidence()
                        .contains("method:com/example/synthetic/SampleTarget:tick(F)V"));

        // Unsupported newer bytecode major version must also be rejected without class loading.
        var strictVersion =
                List.of(
                        new SourceAdmission.ClassExpectation(
                                "com/example/synthetic/SampleTarget",
                                Opcodes.V17,
                                "java/lang/Object",
                                List.of(),
                                List.of(new SourceAdmission.MemberExpectation("tick", "(I)V")),
                                List.of()));
        var rejectedVersion =
                BytecodePreflight.inspect(
                        "synthetic",
                        SourceAdmission.FamilyKind.OPTIONAL_ADAPTER,
                        loader,
                        strictVersion);
        assertEquals(SourceAdmission.Status.REJECTED_PREFLIGHT, rejectedVersion.status());
        assertTrue(
                rejectedVersion
                        .evidence()
                        .contains("version:com/example/synthetic/SampleTarget:65>61"));

        // Absent optional adapter is skipped cleanly; absent required core adapter is rejected.
        ClassLoader emptyLoader = noLoadClassLoader(Map.of());
        assertEquals(
                SourceAdmission.Status.SKIPPED_ABSENT,
                BytecodePreflight.inspect(
                                "absent_optional",
                                SourceAdmission.FamilyKind.OPTIONAL_ADAPTER,
                                emptyLoader,
                                matching)
                        .status());
        assertEquals(
                SourceAdmission.Status.REJECTED_PREFLIGHT,
                BytecodePreflight.inspect(
                                "missing_core",
                                SourceAdmission.FamilyKind.CORE_REQUIRED,
                                emptyLoader,
                                matching)
                        .status());
    }

    @Test
    void stage3StateAndEpochDivergenceDegradesCleanlyToCapture() {
        var clean =
                SourceCompatibility.evaluateStateContract(
                        "vanilla_chest",
                        "net.minecraft.client.renderer.blockentity.ChestRenderer",
                        true,
                        3L,
                        3L,
                        true,
                        cls -> List.of());
        assertEquals(SourceAdmission.Stage.STATE_EPOCH_VALIDATION, clean.stage());
        assertEquals(SourceAdmission.Status.ADMITTED, clean.status());

        // Same class, same base bytecode, but unreviewed third-party mixin hook injected -> 2A.
        var foreignHook =
                SourceCompatibility.evaluateStateContract(
                        "vanilla_chest",
                        "net.minecraft.client.renderer.blockentity.ChestRenderer",
                        true,
                        3L,
                        3L,
                        true,
                        cls ->
                                List.of(
                                        new SourceCompatibility.ActivityRecord(
                                                "PLUGIN",
                                                new String[] {
                                                    "mixin",
                                                    "APP",
                                                    "thirdparty.mixins.json:ChestMutate"
                                                },
                                                "thirdparty.mixins.json:ChestMutate")));
        assertEquals(SourceAdmission.Status.DEGRADED_TO_CAPTURE, foreignHook.status());
        assertTrue(foreignHook.reason().contains("Unreviewed bytecode mutation"));

        // Resource reload epoch drift -> degrades to 2A.
        var driftedEpoch =
                SourceCompatibility.evaluateStateContract(
                        "vanilla_chest",
                        "net.minecraft.client.renderer.blockentity.ChestRenderer",
                        true,
                        3L,
                        4L,
                        true,
                        cls -> List.of());
        assertEquals(SourceAdmission.Status.DEGRADED_TO_CAPTURE, driftedEpoch.status());
        assertEquals(4L, driftedEpoch.resourceEpoch());

        // Runtime custom state/random/seed divergence -> degrades to 2A.
        var divergedState =
                SourceCompatibility.evaluateStateContract(
                        "vanilla_chest",
                        "net.minecraft.client.renderer.blockentity.ChestRenderer",
                        true,
                        4L,
                        4L,
                        false,
                        cls -> List.of());
        assertEquals(SourceAdmission.Status.DEGRADED_TO_CAPTURE, divergedState.status());
    }
}
