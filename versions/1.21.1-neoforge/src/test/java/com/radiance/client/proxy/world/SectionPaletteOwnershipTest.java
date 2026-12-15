package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.io.IOException;
import java.util.Set;
import org.junit.jupiter.api.Test;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.Opcodes;
import org.objectweb.asm.tree.ClassNode;
import org.objectweb.asm.tree.MethodInsnNode;

final class SectionPaletteOwnershipTest {
    private static ClassNode type(String suffix) throws IOException {
        try (var input =
                SectionPaletteOwnershipTest.class
                        .getClassLoader()
                        .getResourceAsStream(
                                "net/minecraft/world/level/chunk/PalettedContainer"
                                        + suffix
                                        + ".class")) {
            assertNotNull(input);
            ClassNode node = new ClassNode();
            new ClassReader(input).accept(node, 0);
            return node;
        }
    }

    @Test
    void mutableStorageAndPaletteRemainInsideTheDetachedWriteBoundaries() throws IOException {
        ClassNode node = type("");
        assertNotEquals(
                0,
                node.fields.stream()
                                .filter(f -> f.name.equals("data"))
                                .findFirst()
                                .orElseThrow()
                                .access
                        & Opcodes.ACC_VOLATILE);
        Set<String> writes =
                Set.of(
                        "set(ILjava/lang/Object;)V",
                        "getAndSet(ILjava/lang/Object;)Ljava/lang/Object;",
                        "onResize(ILjava/lang/Object;)I",
                        "read(Lnet/minecraft/network/FriendlyByteBuf;)V");
        int intercepted = 0;
        for (var method : node.methods) {
            if ((method.access & Opcodes.ACC_STATIC) != 0 || method.name.equals("<init>")) continue;
            for (var instruction : method.instructions) {
                if (!(instruction instanceof MethodInsnNode call)) continue;
                boolean mutation =
                        call.owner.equals("net/minecraft/util/BitStorage")
                                && Set.of("set", "getAndSet").contains(call.name);
                mutation |=
                        call.owner.equals("net/minecraft/world/level/chunk/Palette")
                                && Set.of("idFor", "read").contains(call.name);
                mutation |=
                        call.owner.endsWith("PalettedContainer$Data")
                                && call.name.equals("copyFrom");
                mutation |=
                        call.owner.equals("net/minecraft/network/FriendlyByteBuf")
                                && call.name.equals("readLongArray");
                if (mutation) {
                    assertTrue(
                            writes.contains(method.name + method.desc), method.name + method.desc);
                    intercepted++;
                }
            }
        }
        assertTrue(intercepted >= 6, "No meaningful upstream mutation coverage");
    }

    @Test
    void ordinaryDataCopyStillClonesBothMutableComponents() throws IOException {
        var data = type("$Data");
        var copy =
                data.methods.stream().filter(m -> m.name.equals("copy")).findFirst().orElseThrow();
        Set<String> owners = new java.util.HashSet<>();
        for (var instruction : copy.instructions)
            if (instruction instanceof MethodInsnNode call && call.name.equals("copy"))
                owners.add(call.owner);
        assertEquals(
                Set.of("net/minecraft/util/BitStorage", "net/minecraft/world/level/chunk/Palette"),
                owners);
    }
}
