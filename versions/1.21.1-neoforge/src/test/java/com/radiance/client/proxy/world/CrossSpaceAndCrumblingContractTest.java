package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertSame;
import static org.junit.jupiter.api.Assertions.assertTrue;

import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.api.render.RenderPlatform;
import com.radiance.api.render.RenderSpace;
import com.radiance.api.render.SourceHooks;
import com.radiance.api.render.SourceIntegration;
import com.radiance.client.constant.Constants.RayTracingFlags;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;
import net.minecraft.client.Camera;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderDispatcher;
import net.minecraft.core.BlockPos;
import org.joml.Matrix3f;
import org.joml.Matrix4f;
import org.joml.Vector3d;
import org.junit.jupiter.api.Test;

class CrossSpaceAndCrumblingContractTest {

    @Test
    void lineFrameFromBasisNormalizesTiltedNonUniformBasisAndRejectsDegenerateInput() {
        Matrix4f tilted =
                new Matrix4f()
                        .rotateY((float) Math.toRadians(36.0))
                        .rotateX((float) Math.toRadians(22.0))
                        .rotateZ((float) Math.toRadians(18.0))
                        .scale(2.0f, 0.5f, 3.0f);

        float[] frame = EntityProxy.lineFrameFromBasis(tilted);
        assertNotNull(frame);
        assertEquals(9, frame.length);

        for (int i = 0; i < 3; i++) {
            float x = frame[i * 3];
            float y = frame[i * 3 + 1];
            float z = frame[i * 3 + 2];
            double len = Math.sqrt(x * x + y * y + z * z);
            assertEquals(1.0, len, 1.0e-5);
        }
        // Columns remain pairwise orthogonal because scale was purely diagonal in local frame.
        double dotXY = frame[0] * frame[3] + frame[1] * frame[4] + frame[2] * frame[5];
        double dotYZ = frame[3] * frame[6] + frame[4] * frame[7] + frame[5] * frame[8];
        assertEquals(0.0, dotXY, 1.0e-5);
        assertEquals(0.0, dotYZ, 1.0e-5);

        assertNull(EntityProxy.lineFrameFromBasis(null));
        assertNull(EntityProxy.lineFrameFromBasis(new Matrix4f().zero()));
        assertNull(EntityProxy.lineFrameFromBasis(new Matrix4f().scale(1.0f, 0.0f, 1.0f)));
    }

    @Test
    void firstPersonOutlineEmissionRejectsSelfPlayerEvenWhenGlowingOrCustom() {
        assertFalse(EntityProxy.shouldEmitEntityOutline(true, true, false, RayTracingFlags.PLAYER));
        assertFalse(EntityProxy.shouldEmitEntityOutline(true, false, true, RayTracingFlags.PLAYER));
        assertFalse(
                EntityProxy.shouldEmitEntityOutline(
                        false, true, true, RayTracingFlags.PRIORITY_ONLY));
        assertFalse(
                EntityProxy.shouldEmitEntityOutline(
                        true, false, false, RayTracingFlags.PRIORITY_ONLY));

        assertTrue(
                EntityProxy.shouldEmitEntityOutline(
                        true, true, false, RayTracingFlags.PRIORITY_ONLY));
        assertTrue(
                EntityProxy.shouldEmitEntityOutline(
                        true, false, true, RayTracingFlags.PRIORITY_ONLY));
    }

    @Test
    void hostDispatcherRotationSuppressionSupportsSuspendAndRestoreForNameTags() {
        assertFalse(EntityProxy.isSuppressingHostDispatcherRotation());
        EntityProxy.restoreHostDispatcherRotation(1);
        assertTrue(EntityProxy.isSuppressingHostDispatcherRotation());

        int saved = EntityProxy.suspendHostDispatcherRotation();
        assertEquals(1, saved);
        assertFalse(EntityProxy.isSuppressingHostDispatcherRotation());

        EntityProxy.restoreHostDispatcherRotation(saved);
        assertTrue(EntityProxy.isSuppressingHostDispatcherRotation());

        EntityProxy.restoreHostDispatcherRotation(0);
        assertFalse(EntityProxy.isSuppressingHostDispatcherRotation());
    }

    @Test
    void blockTransformRecordAndSpatialDefaultDelegationPreserveOverloads() throws Exception {
        Matrix4f local = new Matrix4f().rotateY(0.5f);
        Vector3d rot = new Vector3d(16.0, 64.0, 0.0);
        Vector3d worldPos = new Vector3d(20.0, 70.0, 5.0);
        Vector3d center = new Vector3d(22.5, 71.5, 5.5);
        RenderSpace space = new RenderSpace();
        RenderSpace.Placement placement = space.placement(new Vector3d(), new Matrix3f());
        var expected =
                new SourceIntegration.BlockTransform(local, rot, worldPos, center, placement);

        AtomicInteger worldBlockEntitiesCalls = new AtomicInteger();
        interface StubWorldSpatial extends SourceIntegration.World, SourceIntegration.Spatial {}
        StubWorldSpatial stub =
                new StubWorldSpatial() {
                    @Override
                    public String id() {
                        return "test:spatial_stub";
                    }

                    @Override
                    public void blockEntities(
                            ClientLevel level,
                            Camera camera,
                            BlockEntityRenderDispatcher dispatcher,
                            float partialTick) {
                        worldBlockEntitiesCalls.incrementAndGet();
                    }

                    @Override
                    public SourceIntegration.BlockTransform blockTransform(
                            ClientLevel level, BlockPos pos, float partialTick) {
                        return pos.getY() == 69 ? expected : null;
                    }
                };

        Field sourcesField = RenderPlatform.class.getDeclaredField("sources");
        sourcesField.setAccessible(true);
        @SuppressWarnings("unchecked")
        List<SourceIntegration> previous = (List<SourceIntegration>) sourcesField.get(null);
        sourcesField.set(null, List.of(stub));
        try {
            assertSame(expected, SourceHooks.blockTransform(null, new BlockPos(0, 69, 0), 0.5f));
            assertNull(SourceHooks.blockTransform(null, new BlockPos(0, 65, 0), 0.5f));
            SourceHooks.blockEntities(null, null, null, 0.5f);
            assertEquals(1, worldBlockEntitiesCalls.get());
        } finally {
            sourcesField.set(null, previous);
        }
        space.close();
    }

    @Test
    void crumblingOffsetConsumerOffsetsNormalWithoutCorruptingUvsOrZeroNormals() {
        record Recorded(
                float x,
                float y,
                float z,
                int r,
                int g,
                int b,
                int a,
                float u,
                float v,
                int uv1u,
                int uv1v,
                int uv2u,
                int uv2v,
                float nx,
                float ny,
                float nz) {}
        class RecordingConsumer implements VertexConsumer {
            final List<Recorded> vertices = new ArrayList<>();
            float x, y, z, u, v, nx, ny, nz;
            int r, g, b, a, uv1u, uv1v, uv2u, uv2v;
            int open = -1;

            @Override
            public VertexConsumer addVertex(float x, float y, float z) {
                this.x = x;
                this.y = y;
                this.z = z;
                open = vertices.size();
                vertices.add(null);
                sync();
                return this;
            }

            @Override
            public VertexConsumer setColor(int red, int green, int blue, int alpha) {
                r = red;
                g = green;
                b = blue;
                a = alpha;
                sync();
                return this;
            }

            @Override
            public VertexConsumer setUv(float u, float v) {
                this.u = u;
                this.v = v;
                sync();
                return this;
            }

            @Override
            public VertexConsumer setUv1(int u, int v) {
                uv1u = u;
                uv1v = v;
                sync();
                return this;
            }

            @Override
            public VertexConsumer setUv2(int u, int v) {
                uv2u = u;
                uv2v = v;
                sync();
                return this;
            }

            @Override
            public VertexConsumer setNormal(float x, float y, float z) {
                nx = x;
                ny = y;
                nz = z;
                sync();
                return this;
            }

            private void sync() {
                if (open >= 0) {
                    vertices.set(
                            open,
                            new Recorded(
                                    x, y, z, r, g, b, a, u, v, uv1u, uv1v, uv2u, uv2v, nx, ny, nz));
                }
            }
        }

        RecordingConsumer recorder = new RecordingConsumer();
        VertexConsumer consumer = EntityProxy.offsetCrumblingConsumer(recorder);

        // Standard order: uv before normal
        consumer.addVertex(3.0f, -4.0f, 5.0f)
                .setColor(200, 210, 220, 255)
                .setUv(0.1f, 0.2f)
                .setUv1(1, 2)
                .setUv2(16, 240)
                .setNormal(0.0f, 3.0f, 4.0f);

        // SheetedDecalTextureGenerator order: color(-1), uv1, uv2, setNormal, then setUv
        consumer.addVertex(1.0f, 2.0f, 3.0f)
                .setColor(-1)
                .setUv1(10, 11)
                .setUv2(32, 48)
                .setNormal(2.0f, 0.0f, 0.0f)
                .setUv(0.25f, 0.75f);

        // Zero / non-finite normal stays finite and unshifted
        consumer.addVertex(-1.0f, 0.5f, 2.0f).setNormal(0.0f, 0.0f, 0.0f);
        consumer.addVertex(4.0f, 5.0f, 6.0f).setNormal(Float.NaN, 0.0f, 1.0f);

        assertEquals(4, recorder.vertices.size());

        Recorded v0 = recorder.vertices.get(0);
        assertEquals(3.0f, v0.x(), 1.0e-6f);
        assertEquals(-4.0f + 0.0012f, v0.y(), 1.0e-6f);
        assertEquals(5.0f + 0.0016f, v0.z(), 1.0e-6f);
        assertEquals(200, v0.r());
        assertEquals(0.1f, v0.u(), 1.0e-6f);
        assertEquals(0.2f, v0.v(), 1.0e-6f);
        assertEquals(16, v0.uv2u());

        Recorded v1 = recorder.vertices.get(1);
        assertEquals(1.002f, v1.x(), 1.0e-6f);
        assertEquals(2.0f, v1.y(), 1.0e-6f);
        assertEquals(3.0f, v1.z(), 1.0e-6f);
        assertEquals(255, v1.r());
        assertEquals(255, v1.a());
        assertEquals(0.25f, v1.u(), 1.0e-6f);
        assertEquals(0.75f, v1.v(), 1.0e-6f);
        assertEquals(10, v1.uv1u());

        Recorded v2 = recorder.vertices.get(2);
        assertEquals(-1.0f, v2.x(), 1.0e-6f);
        assertEquals(0.5f, v2.y(), 1.0e-6f);
        assertEquals(2.0f, v2.z(), 1.0e-6f);

        Recorded v3 = recorder.vertices.get(3);
        assertEquals(4.0f, v3.x(), 1.0e-6f);
        assertEquals(5.0f, v3.y(), 1.0e-6f);
        assertEquals(6.0f, v3.z(), 1.0e-6f);
    }
}
