package com.radiance.client.render;

import com.mojang.blaze3d.systems.RenderSystem;
import com.mojang.blaze3d.vertex.ByteBufferBuilder;
import com.mojang.blaze3d.vertex.DefaultVertexFormat;
import com.mojang.blaze3d.vertex.MeshData;
import com.mojang.blaze3d.vertex.VertexBuffer;
import com.radiance.api.audit.RenderAuditBridge;
import com.radiance.api.render.SectionMeshes;
import com.radiance.client.vertex.PBRVertexFormats;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.BooleanSupplier;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.chunk.SectionRenderDispatcher;
import net.minecraft.core.BlockPos;
import org.lwjgl.system.MemoryUtil;

/** Owns copies required by sublevel offscreen consumers after the PT compiler releases MeshData. */
public final class SectionRasterStorage {
    private static final Map<SectionRenderDispatcher.RenderSection, Pending> PENDING =
            new ConcurrentHashMap<>();
    private static final Object PUBLICATIONS = new Object();
    private static final Set<SectionRenderDispatcher.RenderSection> READY = new HashSet<>();
    private static final Map<SectionRenderDispatcher.RenderSection, SourcePublication>
            SOURCE_SECTIONS = new LinkedHashMap<>();
    private static volatile long sourceRevision;
    private static volatile List<SectionRenderDispatcher.RenderSection> worldView = List.of();
    private static volatile SourceView sourceView;

    private SectionRasterStorage() {}

    public static void publish(
            SectionRenderDispatcher.RenderSection section,
            Map<RenderType, MeshData> meshes,
            BooleanSupplier stillOwned) {
        // Ordinary sections without retained source layers need no extra publication. Keep an
        // empty replacement only when there is old source content to retire.
        if (meshes.isEmpty()) {
            synchronized (PUBLICATIONS) {
                if (!PENDING.containsKey(section) && !READY.contains(section)) return;
            }
        }
        BlockPos origin = section.getOrigin().immutable();
        var compiled = section.getCompiled();
        Map<RenderType, Snapshot> copies = new LinkedHashMap<>();
        meshes.forEach((layer, mesh) -> copies.put(layer, Snapshot.copy(mesh)));
        var pending = new Pending(origin, compiled, copies, stillOwned);
        synchronized (PUBLICATIONS) {
            if (valid(section, pending)) PENDING.put(section, pending);
        }
    }

    public static void discard(SectionRenderDispatcher.RenderSection section) {
        synchronized (PUBLICATIONS) {
            PENDING.remove(section);
            if (READY.remove(section) && section.index >= 0) worldView = null;
            if (SOURCE_SECTIONS.remove(section) != null) sourceRevision++;
        }
    }

    public static void clear() {
        synchronized (PUBLICATIONS) {
            PENDING.clear();
            READY.clear();
            SOURCE_SECTIONS.clear();
            worldView = List.of();
            sourceView = new SourceView(++sourceRevision, List.of());
        }
    }

    public static void drain() {
        RenderSystem.assertOnRenderThread();
        for (var entry : PENDING.entrySet()) {
            var section = entry.getKey();
            Pending pending = entry.getValue();
            if (!valid(section, pending)) {
                PENDING.remove(section, pending);
                continue;
            }
            pending.meshes.forEach((layer, snapshot) -> snapshot.upload(section.getBuffer(layer)));
            Map<RenderType, Snapshot> translated = new LinkedHashMap<>();
            pending.meshes.forEach(
                    (layer, snapshot) -> {
                        if (com.radiance.api.render.SourceHooks.retainOffscreenLayer(layer))
                            translated.put(layer, snapshot);
                    });
            synchronized (PUBLICATIONS) {
                // A reset or a newer compilation may have arrived while uploading.
                if (PENDING.get(section) == pending && valid(section, pending)) {
                    if (READY.add(section) && section.index >= 0) worldView = null;
                    var previous = SOURCE_SECTIONS.get(section);
                    if (translated.isEmpty()) {
                        if (SOURCE_SECTIONS.remove(section) != null) sourceRevision++;
                    } else if (previous == null || !previous.matches(pending.origin, translated)) {
                        SOURCE_SECTIONS.put(
                                section,
                                new SourcePublication(pending.origin, Map.copyOf(translated)));
                        sourceRevision++;
                    }
                }
                PENDING.remove(section, pending);
            }
        }
    }

    public static List<SectionRenderDispatcher.RenderSection> worldSections() {
        var cached = worldView;
        if (cached != null) return cached;
        synchronized (PUBLICATIONS) {
            if (worldView == null)
                worldView = READY.stream().filter(section -> section.index >= 0).toList();
            return worldView;
        }
    }

    private static boolean valid(SectionRenderDispatcher.RenderSection section, Pending pending) {
        return section.getOrigin().equals(pending.origin)
                && section.getCompiled() == pending.compiled
                && pending.compiled != SectionRenderDispatcher.CompiledSection.UNCOMPILED
                && pending.stillOwned.getAsBoolean();
    }

    private record SourcePublication(BlockPos origin, Map<RenderType, Snapshot> layers) {
        boolean matches(BlockPos nextOrigin, Map<RenderType, Snapshot> nextLayers) {
            if (!origin.equals(nextOrigin) || layers.size() != nextLayers.size()) return false;
            for (var entry : layers.entrySet()) {
                if (!entry.getValue().sameSourceMesh(nextLayers.get(entry.getKey()))) return false;
            }
            return true;
        }
    }

    private record SourceView(long revision, List<SectionMeshes.Mesh> meshes) {}

    public static List<SectionMeshes.Mesh> sourceMeshes() {
        RenderSystem.assertOnRenderThread();
        SourceView cached = sourceView;
        if (cached != null && cached.revision == sourceRevision) return cached.meshes;
        synchronized (PUBLICATIONS) {
            if (sourceView != null && sourceView.revision == sourceRevision)
                return sourceView.meshes;
            var result = new java.util.ArrayList<SectionMeshes.Mesh>();
            SOURCE_SECTIONS.forEach(
                    (section, publication) ->
                            publication.layers.forEach(
                                    (layer, mesh) ->
                                            result.add(
                                                    new SectionMeshes.Mesh(
                                                            section,
                                                            publication.origin,
                                                            publication,
                                                            layer,
                                                            ByteBuffer.wrap(mesh.vertices),
                                                            mesh.state.vertexCount()))));
            sourceView = new SourceView(sourceRevision, List.copyOf(result));
            RenderAuditBridge.counter("SOURCE", "RETAINED_SECTION_MESH_REBUILDS", 1, "");
            return sourceView.meshes;
        }
    }

    private record Pending(
            BlockPos origin,
            SectionRenderDispatcher.CompiledSection compiled,
            Map<RenderType, Snapshot> meshes,
            BooleanSupplier stillOwned) {}

    record Snapshot(MeshData.DrawState state, byte[] vertices, byte[] indices) {
        boolean sameSourceMesh(Snapshot other) {
            return other != null
                    && state.vertexCount() == other.state.vertexCount()
                    && Arrays.equals(vertices, other.vertices);
        }

        static Snapshot copy(MeshData mesh) {
            if (mesh.drawState().format() == PBRVertexFormats.PBR_TRIANGLE) {
                var state = mesh.drawState();
                byte[] block = blockVertices(mesh.vertexBuffer(), state.vertexCount());
                return new Snapshot(
                        new MeshData.DrawState(
                                DefaultVertexFormat.BLOCK,
                                state.vertexCount(),
                                state.indexCount(),
                                state.mode(),
                                state.indexType()),
                        block,
                        mesh.indexBuffer() == null ? null : copyBytes(mesh.indexBuffer()));
            }
            return new Snapshot(
                    mesh.drawState(),
                    copyBytes(mesh.vertexBuffer()),
                    mesh.indexBuffer() == null ? null : copyBytes(mesh.indexBuffer()));
        }

        private static byte[] blockVertices(ByteBuffer source, int count) {
            if (PBRVertexFormats.PBR_TRIANGLE.getVertexSize() != 128
                    || source.remaining() != count * 128)
                throw new IllegalArgumentException("Unexpected PBR section vertex ABI");
            ByteBuffer input = source.duplicate().order(ByteOrder.nativeOrder());
            ByteBuffer output = ByteBuffer.allocate(count * 32).order(ByteOrder.nativeOrder());
            int start = input.position();
            for (int i = 0; i < count; ++i) {
                int p = start + i * 128;
                output.putFloat(input.getFloat(p))
                        .putFloat(input.getFloat(p + 4))
                        .putFloat(input.getFloat(p + 8));
                for (int component = 0; component < 4; ++component)
                    output.put(
                            (byte)
                                    Math.round(
                                            Math.clamp(input.getFloat(p + 32 + component * 4), 0, 1)
                                                    * 255));
                output.putFloat(input.getFloat(p + 56)).putFloat(input.getFloat(p + 60));
                output.putShort((short) input.getInt(p + 96))
                        .putShort((short) input.getInt(p + 100));
                for (int component = 0; component < 3; ++component)
                    output.put(
                            (byte)
                                    (Math.clamp(input.getFloat(p + 16 + component * 4), -1, 1)
                                            * 127));
                output.put((byte) 0);
            }
            return output.array();
        }

        private static byte[] copyBytes(ByteBuffer input) {
            ByteBuffer source = input.duplicate();
            byte[] bytes = new byte[source.remaining()];
            source.get(bytes);
            return bytes;
        }

        void upload(VertexBuffer destination) {
            if (vertices.length == 0) return;
            try (ByteBufferBuilder vertexOwner = new ByteBufferBuilder(vertices.length)) {
                MemoryUtil.memByteBuffer(vertexOwner.reserve(vertices.length), vertices.length)
                        .put(vertices);
                // VertexBuffer.upload owns and closes this MeshData, including on failure.
                destination.upload(new MeshData(vertexOwner.build(), state));
            }
            if (indices != null && indices.length != 0) {
                try (ByteBufferBuilder indexOwner = new ByteBufferBuilder(indices.length)) {
                    MemoryUtil.memByteBuffer(indexOwner.reserve(indices.length), indices.length)
                            .put(indices);
                    destination.uploadIndexBuffer(indexOwner.build());
                }
            }
        }
    }
}
