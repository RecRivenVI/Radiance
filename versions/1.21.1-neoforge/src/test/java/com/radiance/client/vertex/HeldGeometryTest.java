package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.*;
import com.radiance.api.render.BlockEntityPublications;
import com.radiance.render.contract.TextureHandle;
import java.util.List;
import java.util.Map;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.entity.SignBlockEntity;
import org.joml.Matrix4f;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;

class HeldGeometryTest {
    @BeforeAll
    static void bootstrap() {
        net.minecraft.SharedConstants.tryDetectVersion();
        net.neoforged.fml.loading.LoadingModList.of(
                List.of(), List.of(), List.of(), List.of(), Map.of());
        net.minecraft.server.Bootstrap.bootStrap();
    }

    private record Mesh(MeshData mesh) implements RigidModelCapture.Geometry {
        public long id() {
            return 12;
        }

        public RenderType layer() {
            return null;
        }

        public TextureHandle texture() {
            return null;
        }
    }

    @Test
    void transferPinsEachUnsubmittedMeshOnceBeforeCacheEviction()
            throws ReflectiveOperationException {
        var field = RigidModelCapture.Draw.class.getDeclaredField("entry");
        field.setAccessible(true);
        var owner = new SignBlockEntity(BlockPos.ZERO, Blocks.OAK_SIGN.defaultBlockState());
        var provider = new StorageVertexConsumerProvider(128);
        RigidModelCapture.beginDrawFrame();
        BlockEntityPublications.beginFrame();
        try {
            RigidModelCapture.Draw first;
            try (var cpu = new ByteBufferBuilder(128)) {
                var builder =
                        new BufferBuilder(
                                cpu, VertexFormat.Mode.QUADS, DefaultVertexFormat.POSITION);
                for (int i = 0; i < 4; i++) builder.addVertex(3.25f, i, 0);
                try (var data = builder.buildOrThrow()) {
                    var entry = new Mesh(data);
                    first = RigidModelCapture.draw(entry, new Matrix4f(), 1);
                    var second = RigidModelCapture.draw(entry, new Matrix4f(), 2);
                    assertFalse(
                            BlockEntityPublications.capture(
                                    owner, provider, List.of(first, second)));
                    assertSame(entry, field.get(first));
                    var hold =
                            com.radiance.api.render.SectionHandoff.retainBlockEntities(
                                    null, null, () -> false);
                    BlockEntityPublications.endFrame();
                    assertFalse(hold.ready());
                    assertNotSame(entry, field.get(first));
                    assertSame(field.get(first), field.get(second));
                }
            }
            RigidModelCapture.endDrawFrame();
            var held = (RigidModelCapture.Geometry) field.get(first);
            assertEquals(3.25f, held.mesh().vertexBuffer().getFloat(0));
        } finally {
            BlockEntityPublications.clear();
            RigidModelCapture.endDrawFrame();
            provider.close();
        }
    }
}
