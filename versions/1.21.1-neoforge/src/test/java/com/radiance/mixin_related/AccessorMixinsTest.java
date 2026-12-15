package com.radiance.mixin_related;

import static org.junit.jupiter.api.Assertions.*;
import static org.objectweb.asm.Opcodes.*;

import org.junit.jupiter.api.Test;
import org.objectweb.asm.Type;
import org.objectweb.asm.tree.*;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Mutable;
import org.spongepowered.asm.mixin.gen.Accessor;
import org.spongepowered.asm.mixin.gen.Invoker;

class AccessorMixinsTest {
    private static ClassNode access() {
        var type = new ClassNode();
        type.visit(
                V21,
                ACC_PUBLIC | ACC_INTERFACE | ACC_ABSTRACT,
                "example/Queries",
                null,
                "java/lang/Object",
                null);
        type.visitAnnotation(Type.getDescriptor(Mixin.class), false).visitEnd();
        type.visitMethod(ACC_PUBLIC | ACC_ABSTRACT, "getFlag", "()Z", null, null)
                .visitAnnotation(Type.getDescriptor(Accessor.class), true)
                .visitEnd();
        return type;
    }

    @Test
    void memberExposureNeedsNoListOfKnownNames() {
        var type = access();
        type.visitMethod(ACC_PUBLIC | ACC_ABSTRACT, "run", "(I)V", null, null)
                .visitAnnotation(Type.getDescriptor(Invoker.class), true)
                .visitEnd();
        assertTrue(AccessorMixins.pure(type));
        type.methods
                .getFirst()
                .visitAnnotation(Type.getDescriptor(Mutable.class), false)
                .visitEnd();
        assertFalse(AccessorMixins.pure(type));
    }

    @Test
    void staticBridgeCannotHideArbitraryInstructions() {
        var type = access();
        var stub = new MethodNode(ACC_PUBLIC | ACC_STATIC, "getValue", "()I", null, null);
        type.methods.add(stub);
        stub.visitAnnotation(Type.getDescriptor(Invoker.class), true).visitEnd();
        stub.visitTypeInsn(NEW, "java/lang/AssertionError");
        stub.visitInsn(DUP);
        stub.visitLdcInsn("untransformed");
        stub.visitMethodInsn(
                INVOKESPECIAL,
                "java/lang/AssertionError",
                "<init>",
                "(Ljava/lang/Object;)V",
                false);
        stub.visitInsn(ATHROW);
        assertTrue(AccessorMixins.pure(type));
        stub.instructions.insert(new MethodInsnNode(INVOKESTATIC, "example/Other", "draw", "()V"));
        assertFalse(AccessorMixins.pure(type));
    }

    @Test
    void mixedTargetsWithAddedBehaviorOrStateAreNotStructuralAccess() {
        var type = access();
        type.visitMethod(ACC_PUBLIC, "draw", "()V", null, null).visitInsn(RETURN);
        assertFalse(AccessorMixins.pure(type));
        type = access();
        type.visitField(ACC_STATIC | ACC_FINAL, "state", "I", null, 1);
        assertFalse(AccessorMixins.pure(type));
        type = access();
        type.interfaces.add("example/ForeignContract");
        assertFalse(AccessorMixins.pure(type));
        type = access();
        type.visitMethod(ACC_STATIC, "<clinit>", "()V", null, null).visitInsn(RETURN);
        assertFalse(AccessorMixins.pure(type));
        type = access();
        type.methods.getFirst().visibleAnnotations.clear();
        assertFalse(AccessorMixins.pure(type));
    }
}
