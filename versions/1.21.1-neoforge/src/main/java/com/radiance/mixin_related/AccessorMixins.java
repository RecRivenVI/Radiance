package com.radiance.mixin_related;

import java.util.List;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.Opcodes;
import org.objectweb.asm.Type;
import org.objectweb.asm.tree.*;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Mixins;
import org.spongepowered.asm.mixin.gen.Accessor;
import org.spongepowered.asm.mixin.gen.Invoker;

/** Classify the actual Mixin applied to this target, without loading the adapter as a class. */
final class AccessorMixins {
    private static final String ACCESSOR = Type.getDescriptor(Accessor.class);
    private static final String INVOKER = Type.getDescriptor(Invoker.class);

    private AccessorMixins() {}

    static boolean applied(Class<?> target, String activity) {
        if (target == null) return false;
        // The loader indexes a post-applied accessor under its interface. The target's
        // implemented interfaces also establish that the adapter actually reached this class.
        for (var adapter : target.getInterfaces()) {
            for (var mixin : Mixins.getMixinsForClass(adapter.getName())) {
                if (!activity.equals(mixin.toString())
                        || !adapter.getName().equals(mixin.getClassName())) continue;
                var node = mixin.getClassNode(ClassReader.SKIP_DEBUG | ClassReader.SKIP_FRAMES);
                return node.name.equals(mixin.getClassRef()) && pure(node);
            }
        }
        return false;
    }

    static boolean pure(ClassNode node) {
        if ((node.access & Opcodes.ACC_INTERFACE) == 0
                || !node.interfaces.isEmpty()
                || !node.fields.isEmpty()
                || node.methods.isEmpty()
                || !empty(node.visibleAnnotations)
                || node.invisibleAnnotations == null
                || node.invisibleAnnotations.size() != 1
                || !Type.getDescriptor(Mixin.class)
                        .equals(node.invisibleAnnotations.getFirst().desc)) return false;

        for (var method : node.methods) {
            if (method.name.startsWith("<")
                    || !empty(method.invisibleAnnotations)
                    || method.visibleAnnotations == null
                    || method.visibleAnnotations.size() != 1
                    || !empty(method.tryCatchBlocks)) return false;
            var annotation = method.visibleAnnotations.getFirst().desc;
            if (!ACCESSOR.equals(annotation) && !INVOKER.equals(annotation)) return false;
            if (method.access == (Opcodes.ACC_PUBLIC | Opcodes.ACC_ABSTRACT)) {
                if (method.instructions.size() != 0) return false;
            } else if (method.access != (Opcodes.ACC_PUBLIC | Opcodes.ACC_STATIC)
                    || !throwingStub(method)) return false;
        }
        return true;
    }

    private static boolean empty(List<?> list) {
        return list == null || list.isEmpty();
    }

    // Java requires a body for a static interface method. Accept just the inert throwing
    // placeholder Mixin replaces, including the optional literal message.
    private static boolean throwingStub(MethodNode method) {
        var code = new java.util.ArrayList<AbstractInsnNode>();
        for (var op : method.instructions) if (op.getOpcode() >= 0) code.add(op);
        if (code.size() != 4 && code.size() != 5) return false;
        if (!(code.getFirst() instanceof TypeInsnNode type)
                || type.getOpcode() != Opcodes.NEW
                || !(type.desc.equals("java/lang/AssertionError")
                        || type.desc.equals("java/lang/RuntimeException"))
                || code.get(1).getOpcode() != Opcodes.DUP
                || code.getLast().getOpcode() != Opcodes.ATHROW) return false;
        boolean message = code.size() == 5;
        if (message && !(code.get(2) instanceof LdcInsnNode ldc && ldc.cst instanceof String))
            return false;
        return code.get(code.size() - 2) instanceof MethodInsnNode init
                && init.getOpcode() == Opcodes.INVOKESPECIAL
                && type.desc.equals(init.owner)
                && init.name.equals("<init>")
                && (message
                        ? init.desc.equals("(Ljava/lang/String;)V")
                                || init.desc.equals("(Ljava/lang/Object;)V")
                        : init.desc.equals("()V"));
    }
}
