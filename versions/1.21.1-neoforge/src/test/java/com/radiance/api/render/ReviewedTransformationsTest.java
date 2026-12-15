package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.*;
import static org.objectweb.asm.Opcodes.*;

import org.junit.jupiter.api.Test;
import org.objectweb.asm.ClassWriter;
import org.objectweb.asm.Label;

class ReviewedTransformationsTest {
    private static byte[] build(int line, int value, String target) {
        var type = new ClassWriter(0);
        type.visit(V21, ACC_PUBLIC, "example/Hook", null, "java/lang/Object", null);
        if (line != 0) type.visitSource("Renamed" + line + ".java", null);
        var f = type.visitMethod(ACC_STATIC, "hook", "(I)I", null, null);
        f.visitAnnotation("Lexample/Inject;", true).visit("method", target);
        var start = new Label();
        var end = new Label();
        f.visitCode();
        f.visitLabel(start);
        if (line != 0) f.visitLineNumber(line, start);
        f.visitLdcInsn(value);
        f.visitInsn(IRETURN);
        f.visitLabel(end);
        if (line != 0) f.visitLocalVariable("input" + line, "I", null, start, end, 0);
        f.visitMaxs(1, 1);
        f.visitEnd();
        type.visitEnd();
        return type.toByteArray();
    }

    @Test
    void debugChurnDoesNotAuthorizeAChangedInstructionOrInjectionTarget() throws Exception {
        var original = ReviewedTransformations.fingerprint(build(105, 5, "draw"));
        assertEquals(original, ReviewedTransformations.fingerprint(build(0, 5, "draw")));
        assertEquals(original, ReviewedTransformations.fingerprint(build(210, 5, "draw")));
        assertNotEquals(original, ReviewedTransformations.fingerprint(build(105, 6, "draw")));
        assertNotEquals(original, ReviewedTransformations.fingerprint(build(105, 5, "update")));
    }
}
