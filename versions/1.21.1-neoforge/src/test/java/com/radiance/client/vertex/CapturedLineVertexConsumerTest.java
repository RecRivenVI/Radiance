package com.radiance.client.vertex;

import static org.junit.jupiter.api.Assertions.*;

import com.mojang.blaze3d.vertex.ByteBufferBuilder;
import com.mojang.blaze3d.vertex.DefaultVertexFormat;
import com.mojang.blaze3d.vertex.PoseStack;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.mojang.blaze3d.vertex.VertexFormat;
import com.radiance.client.constant.Constants;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import net.minecraft.SharedConstants;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.server.Bootstrap;
import net.neoforged.fml.loading.LoadingModList;
import org.joml.Matrix4f;
import org.joml.Vector3f;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;

class CapturedLineVertexConsumerTest {
    @BeforeAll
    static void bootstrap() {
        SharedConstants.tryDetectVersion();
        LoadingModList.of(List.of(), List.of(), List.of(), List.of(), Map.of());
        Bootstrap.bootStrap();
    }

    private static void emit(VertexConsumer out, Matrix4f pose, float x, float y, float z) {
        out.addVertex(pose, x, y, z).setColor(10, 20, 30, 102).setNormal(0, 127 / 127.0F, 0);
    }

    @Test
    void actualStorageCaptureSnapshotsFullLocalPoseAndExportsNativeFixture() throws Exception {
        try (var owner = new ProviderLease()) {
            var storage = owner.storage;
            var out = storage.getBuffer(RenderType.lines());
            assertInstanceOf(CapturedLineVertexConsumer.class, out);
            PoseStack pose = new PoseStack();
            // Owner rotation followed by animated part rotation, including a mirror.
            pose.mulPose(new Matrix4f().rotateZ(.35F).rotateX(.7F).scale(-1, 1, 1));
            Matrix4f expected = new Matrix4f(pose.last().pose());
            out.addVertex(pose.last(), .2F, .3F, .4F)
                    .setColor(10, 20, 30, 102)
                    .setNormal(pose.last(), 0, 1, 0);
            out.addVertex(pose.last(), .4F, 1.2F, .7F)
                    .setColor(10, 20, 30, 102)
                    .setNormal(pose.last(), 0, 1, 0);
            pose.setIdentity();
            try (var mesh = ((CapturedLineVertexConsumer) out).build()) {
                assertEquals(2, mesh.drawState().vertexCount());
                assertEquals(
                        2 * CapturedLineVertexConsumer.STRIDE, mesh.vertexBuffer().remaining());
                assertEquals(VertexFormat.Mode.DEBUG_LINES, mesh.drawState().mode());
                assertEquals(14, Constants.VertexFormats.getValue(mesh.drawState().format()));
                assertEquals(72, mesh.drawState().format().getVertexSize());
                ByteBuffer data = mesh.vertexBuffer().order(ByteOrder.nativeOrder());
                Vector3f p = expected.transformPosition(.2F, .3F, .4F, new Vector3f());
                assertEquals(p.x, data.getFloat(0));
                assertEquals(p.y, data.getFloat(4));
                assertEquals(p.z, data.getFloat(8));
                assertEquals(102, Byte.toUnsignedInt(data.get(15)));
                float[] frame = {
                    expected.m00(),
                    expected.m01(),
                    expected.m02(),
                    expected.m10(),
                    expected.m11(),
                    expected.m12(),
                    expected.m20(),
                    expected.m21(),
                    expected.m22()
                };
                for (int vertex = 0; vertex < 2; ++vertex) {
                    for (int i = 0; i < 9; ++i)
                        assertEquals(frame[i], data.getFloat(vertex * 72 + 20 + i * 4));
                }
                byte[] vertices = new byte[data.remaining()];
                data.get(vertices);
                ByteBuffer fixture =
                        ByteBuffer.allocate(16 + vertices.length).order(ByteOrder.LITTLE_ENDIAN);
                fixture.putInt(0x31454E4C)
                        .putInt(14)
                        .putInt(72)
                        .putInt(mesh.drawState().vertexCount())
                        .put(vertices);
                Path file = Path.of("build/test-fixtures/captured-lines-java.bin");
                Files.createDirectories(file.getParent());
                Files.write(file, fixture.array());
            }
        }
    }

    @Test
    void multipleTransformsAndScalarFallbackDoNotLeakThePreviousPose() {
        try (ByteBufferBuilder bytes = new ByteBufferBuilder(1)) {
            var out =
                    new CapturedLineVertexConsumer(
                            bytes,
                            VertexFormat.Mode.DEBUG_LINE_STRIP,
                            DefaultVertexFormat.POSITION_COLOR_NORMAL);
            emit(out, new Matrix4f().rotateY(.2F), 0, 0, 0);
            emit(out, new Matrix4f().rotateX(.7F), 1, 1, 1);
            out.addVertex(2, 2, 2).setColor(1, 2, 3, 4).setNormal(0, 1, 0);
            try (var mesh = out.build()) {
                var data = mesh.vertexBuffer().order(ByteOrder.nativeOrder());
                assertEquals(3, mesh.drawState().vertexCount());
                assertNotEquals(data.getFloat(28), data.getFloat(72 + 28));
                for (int i = 0; i < 9; ++i) assertEquals(0, data.getFloat(144 + 20 + i * 4));
            }
            assertThrows(IllegalStateException.class, () -> out.addVertex(0, 0, 0));
        }
    }

    @Test
    void rawPositionWithAnExplicitNormalPoseStillRetainsItsDrawingFrame() {
        try (ByteBufferBuilder bytes = new ByteBufferBuilder(1)) {
            var out =
                    new CapturedLineVertexConsumer(
                            bytes,
                            VertexFormat.Mode.DEBUG_LINES,
                            DefaultVertexFormat.POSITION_COLOR_NORMAL);
            PoseStack pose = new PoseStack();
            pose.mulPose(new Matrix4f().rotateY(.6F));
            out.addVertex(0, 0, 0).setColor(1, 2, 3, 4).setNormal(pose.last(), 0, 1, 0);
            out.addVertex(0, 1, 0).setColor(1, 2, 3, 4).setNormal(pose.last(), 0, 1, 0);
            try (var mesh = out.build()) {
                assertEquals(
                        pose.last().pose().m02(),
                        mesh.vertexBuffer().order(ByteOrder.nativeOrder()).getFloat(28));
            }
        }
    }

    @Test
    void allFourSourceModesPreserveTopologyAndEncodeEachLogicalVertexOnce() {
        for (var mode :
                List.of(
                        VertexFormat.Mode.LINES,
                        VertexFormat.Mode.LINE_STRIP,
                        VertexFormat.Mode.DEBUG_LINES,
                        VertexFormat.Mode.DEBUG_LINE_STRIP)) {
            try (ByteBufferBuilder bytes = new ByteBufferBuilder(1)) {
                var out =
                        new CapturedLineVertexConsumer(
                                bytes, mode, DefaultVertexFormat.POSITION_COLOR);
                out.addVertex(0, 0, 0).setColor(1, 2, 3, 4);
                out.addVertex(1, 0, 0).setColor(5, 6, 7, 8);
                try (var mesh = out.build()) {
                    assertEquals(2, mesh.drawState().vertexCount());
                    assertEquals(2, mesh.drawState().indexCount());
                    var expected =
                            mode == VertexFormat.Mode.LINES || mode == VertexFormat.Mode.DEBUG_LINES
                                    ? VertexFormat.Mode.DEBUG_LINES
                                    : VertexFormat.Mode.DEBUG_LINE_STRIP;
                    assertEquals(expected, mesh.drawState().mode());
                    var raw = mesh.vertexBuffer().order(ByteOrder.nativeOrder());
                    assertEquals(144, raw.remaining());
                    assertEquals(0.0f, raw.getFloat(0));
                    assertEquals(1.0f, raw.getFloat(72));
                    assertEquals(4, raw.get(15));
                    assertEquals(8, raw.get(72 + 15));
                }
                assertThrows(IllegalStateException.class, out::build);
            }
        }
        try (ByteBufferBuilder bytes = new ByteBufferBuilder(1)) {
            var incomplete =
                    new CapturedLineVertexConsumer(
                            bytes,
                            VertexFormat.Mode.LINES,
                            DefaultVertexFormat.POSITION_COLOR_NORMAL);
            incomplete.addVertex(0, 0, 0).setColor(1, 2, 3, 4);
            assertThrows(IllegalStateException.class, incomplete::build);
        }
        assertFalse(
                CapturedLineVertexConsumer.supports(
                        VertexFormat.Mode.QUADS, DefaultVertexFormat.POSITION_COLOR));
    }

    @Test
    void sharedListCombinesOffsetsWithLocalPoseWithoutMovingTheSectionFrame() {
        try (var allocator = new ByteBufferBuilder(1)) {
            var output =
                    new CapturedLineVertexConsumer(
                            allocator,
                            VertexFormat.Mode.LINES,
                            DefaultVertexFormat.POSITION_COLOR_NORMAL);
            var pose = new Matrix4f().rotateZ(.75f).scale(-1, 1, 1);
            double anchor = 29999990;
            assertEquals(0, output.beginSource((anchor + .0625) - anchor, 2, -3));
            emit(output, pose, 0, 0, 0);
            emit(output, pose, 0, 1, 0);
            assertEquals(2, output.beginSource((anchor - .1875) - anchor, 3, 4));
            emit(output, pose, 0, 0, 0);
            emit(output, pose, 0, 1, 0);
            try (var mesh = output.build()) {
                assertEquals(4, mesh.drawState().vertexCount());
                var data = mesh.vertexBuffer().order(ByteOrder.nativeOrder());
                int stride = CapturedLineVertexConsumer.STRIDE;
                assertEquals(.0625f, data.getFloat(0));
                assertEquals(.0625f + pose.m10(), data.getFloat(stride));
                assertEquals(-.1875f, data.getFloat(2 * stride));
                assertEquals(3f, data.getFloat(2 * stride + 4));
                assertEquals(4f, data.getFloat(2 * stride + 8));
                for (int i = 0; i < 4; i++)
                    assertEquals(pose.m00(), data.getFloat(i * stride + 20));
            }
            assertThrows(IllegalStateException.class, () -> output.beginSource(0, 0, 0));
        }
        try (var allocator = new ByteBufferBuilder(1)) {
            var strip =
                    new CapturedLineVertexConsumer(
                            allocator,
                            VertexFormat.Mode.LINE_STRIP,
                            DefaultVertexFormat.POSITION_COLOR);
            assertThrows(IllegalStateException.class, () -> strip.beginSource(0, 0, 0));
        }
    }

    @Test
    void tangentAndExplicitReferenceRemainDistinctAtBothLogicalEndpoints() {
        try (var allocation = new ByteBufferBuilder(1)) {
            var out =
                    new CapturedLineVertexConsumer(
                            allocation,
                            VertexFormat.Mode.LINES,
                            DefaultVertexFormat.POSITION_COLOR_NORMAL);
            PoseStack pose = new PoseStack();
            pose.mulPose(new Matrix4f().rotateY(.5f).scale(-1, 2, .5f));
            out.addVertex(pose.last(), 0, 0, 0).setColor(1, 2, 3, 102).setNormal(0, 1, 0);
            out.sectionReference(pose.last(), 1, 0, 0);
            out.addVertex(pose.last(), 0, 1, 0).setColor(4, 5, 6, 153).setNormal(0, 1, 0);
            out.sectionReference(pose.last(), 1, 0, 0);
            var reference = pose.last().pose().transformDirection(1, 0, 0, new Vector3f());
            pose.setIdentity();
            try (var mesh = out.build()) {
                var data = mesh.vertexBuffer().order(ByteOrder.LITTLE_ENDIAN);
                for (int vertex = 0; vertex < 2; vertex++) {
                    int at = vertex * CapturedLineVertexConsumer.STRIDE;
                    assertEquals(127, Byte.toUnsignedInt(data.get(at + 17)));
                    assertEquals(reference.x, data.getFloat(at + 56));
                    assertEquals(reference.z, data.getFloat(at + 64));
                    assertEquals(1, data.getInt(at + 68));
                    assertEquals(vertex == 0 ? 102 : 153, Byte.toUnsignedInt(data.get(at + 15)));
                }
            }
        }
    }

    private static final class ProviderLease implements AutoCloseable {
        final StorageVertexConsumerProvider storage = new StorageVertexConsumerProvider(1);

        @Override
        public void close() {
            storage.close();
        }
    }
}
