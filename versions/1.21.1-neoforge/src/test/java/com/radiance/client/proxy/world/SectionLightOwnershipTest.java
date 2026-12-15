package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.*;

import java.io.IOException;
import java.util.List;
import java.util.Set;
import org.junit.jupiter.api.Test;
import org.objectweb.asm.Opcodes;
import org.objectweb.asm.tree.ClassNode;
import org.objectweb.asm.tree.FieldInsnNode;
import org.objectweb.asm.tree.MethodInsnNode;

class SectionLightOwnershipTest {
    private static final String LIGHTING = "net/minecraft/world/level/lighting/";

    private static ClassNode type(String name) throws IOException {
        try (var input =
                SectionLightOwnershipTest.class
                        .getClassLoader()
                        .getResourceAsStream(name + ".class")) {
            assertNotNull(input);
            var result = new ClassNode();
            new org.objectweb.asm.ClassReader(input).accept(result, 0);
            return result;
        }
    }

    @Test
    void upstreamSectionIndexAccessStaysInsideTheInterceptedOperations() throws IOException {
        for (String suffix :
                List.of(
                        "DataLayerStorageMap",
                        "LayerLightSectionStorage",
                        "SkyLightSectionStorage",
                        "BlockLightSectionStorage",
                        "SkyLightSectionStorage$SkyDataLayerStorageMap",
                        "BlockLightSectionStorage$BlockDataLayerStorageMap")) {
            var type = type(LIGHTING + suffix);
            for (var method : type.methods)
                for (var instruction : method.instructions)
                    if (instruction instanceof FieldInsnNode field
                            && field.name.equals("map")
                            && field.desc.equals(
                                    "Lit/unimi/dsi/fastutil/longs/Long2ObjectOpenHashMap;")) {
                        if (suffix.equals("DataLayerStorageMap"))
                            assertTrue(
                                    Set.of(
                                                    "<init>",
                                                    "getLayer",
                                                    "setLayer",
                                                    "hasLayer",
                                                    "removeLayer",
                                                    "copyDataLayer")
                                            .contains(method.name),
                                    method.name);
                        else {
                            assertTrue(
                                    suffix.contains("$"),
                                    suffix + ": unhandled direct index access");
                            assertEquals("copy", method.name);
                        }
                    }
        }
        var index = type(LIGHTING + "DataLayerStorageMap");
        var copy =
                index.methods.stream()
                        .filter(m -> m.name.equals("copyDataLayer"))
                        .findFirst()
                        .orElseThrow();
        assertTrue(
                java.util.stream.StreamSupport.stream(copy.instructions.spliterator(), false)
                        .anyMatch(
                                i ->
                                        i instanceof MethodInsnNode call
                                                && call.owner.equals(
                                                        "net/minecraft/world/level/chunk/DataLayer")
                                                && call.name.equals("copy")));
    }

    @Test
    void upstreamPublicationStillDisablesTheReaderCacheBeforeVolatileHandoff() throws IOException {
        var storage = type(LIGHTING + "LayerLightSectionStorage");
        var visible =
                storage.fields.stream()
                        .filter(f -> f.name.equals("visibleSectionData"))
                        .findFirst()
                        .orElseThrow();
        assertNotEquals(0, visible.access & Opcodes.ACC_VOLATILE);
        var swap =
                storage.methods.stream()
                        .filter(m -> m.name.equals("swapSectionMap"))
                        .findFirst()
                        .orElseThrow();
        boolean disabled = false;
        for (var instruction : swap.instructions) {
            if (instruction instanceof MethodInsnNode call && call.name.equals("disableCache"))
                disabled = true;
            if (instruction instanceof FieldInsnNode field
                    && field.getOpcode() == Opcodes.PUTFIELD
                    && field.name.equals("visibleSectionData")) assertTrue(disabled);
        }
        assertTrue(disabled);
    }
}
