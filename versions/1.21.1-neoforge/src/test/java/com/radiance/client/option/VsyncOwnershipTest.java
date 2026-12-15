package com.radiance.client.option;

import static org.junit.jupiter.api.Assertions.*;

import java.io.IOException;
import java.util.List;
import org.junit.jupiter.api.Test;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.tree.ClassNode;
import org.objectweb.asm.tree.LdcInsnNode;
import org.objectweb.asm.tree.MethodInsnNode;
import org.objectweb.asm.tree.MethodNode;

class VsyncOwnershipTest {
    private static MethodNode method(String owner, String name) throws IOException {
        try (var input =
                VsyncOwnershipTest.class.getClassLoader().getResourceAsStream(owner + ".class")) {
            assertNotNull(input);
            ClassNode type = new ClassNode();
            new ClassReader(input).accept(type, 0);
            return type.methods.stream().filter(m -> m.name.equals(name)).findFirst().orElseThrow();
        }
    }

    @Test
    void videoScreenUsesTheVanillaPersistedOptionAndWindowOnlyMirrorsIt() throws IOException {
        var screen =
                method(
                        "com/radiance/mixins/vulkan_options/VideoOptionsScreenMixins",
                        "redirectAddOptions");
        int vanillaOptions = 0;
        for (var instruction : screen.instructions) {
            if (instruction instanceof MethodInsnNode call) {
                if (call.owner.equals("net/minecraft/client/Options")
                        && call.name.equals("enableVsync")) vanillaOptions++;
                assertFalse(
                        call.owner.equals("com/radiance/client/option/Options")
                                && call.name.equals("setVsync"));
            }
        }
        assertEquals(1, vanillaOptions);
        var window =
                method(
                        "com/radiance/mixins/vulkan_render_integration/WindowMixins",
                        "updateVulkanPresentMode");
        boolean forwards = false;
        for (var instruction : window.instructions) {
            if (instruction instanceof MethodInsnNode call
                    && call.owner.equals("com/radiance/client/option/Options")
                    && call.name.equals("setVsync")) {
                assertEquals("(Z)V", call.desc);
                forwards = true;
            }
        }
        assertTrue(forwards);
    }

    @Test
    void radianceConfigCannotOverwriteTheVanillaVsyncChoiceOnColdStart() throws IOException {
        for (String name : List.of("readOptions", "overwriteConfig")) {
            for (var instruction :
                    method("com/radiance/client/option/Options", name).instructions) {
                if (instruction instanceof LdcInsnNode constant)
                    assertNotEquals("vsync", constant.cst);
                if (instruction instanceof MethodInsnNode call)
                    assertNotEquals("setVsync", call.name);
            }
        }
    }
}
