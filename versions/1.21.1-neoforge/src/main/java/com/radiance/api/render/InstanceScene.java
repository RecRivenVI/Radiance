package com.radiance.api.render;

import com.radiance.client.proxy.world.NativeInstancingProxy;
import com.radiance.render.contract.RenderAbi;
import java.nio.*;
import org.joml.*;
import org.lwjgl.system.MemoryStack;
import org.lwjgl.system.MemoryUtil;

/**
 * Owned persistent rigid-instance scene. All methods run on the rendering thread. Buffers are
 * borrowed only until a call returns: native copies input and owns GPU versions until retirement.
 * Model IDs are local to this scene, not Vulkan addresses. Close after source/world invalidation.
 */
public final class InstanceScene implements AutoCloseable {
    private static final int VERTEX_BYTES = 56;
    private static final int BOUND_INSTANCE_BYTES =
            RenderAbi.BOUND_INSTANCE_HEADER_BYTES + RenderAbi.CANONICAL_INSTANCE_BYTES;

    public static boolean supported() {
        return NativeInstancingProxy.isSupported();
    }

    private final long handle = NativeInstancingProxy.createEngine();
    private boolean closed;
    private boolean collectBoundInstances;
    private ByteBuffer boundInstances;
    private int boundCount;

    public InstanceScene() {
        if (handle == 0) throw new IllegalStateException("Instance scene unavailable");
    }

    private long live() {
        if (closed) throw new IllegalStateException("Instance scene closed");
        return handle;
    }

    public int createModel(int meshes) {
        return NativeInstancingProxy.createModel(live(), meshes);
    }

    public void uploadMesh(
            int model,
            int mesh,
            ByteBuffer vertices,
            IntBuffer indices,
            int texture,
            int alpha,
            int material,
            String materialKey) {
        if (!vertices.isDirect()
                || !indices.isDirect()
                || vertices.remaining() % VERTEX_BYTES != 0
                || indices.remaining() % 3 != 0)
            throw new IllegalArgumentException("Incomplete canonical mesh span");
        NativeInstancingProxy.uploadModelMesh(
                live(),
                model,
                mesh,
                MemoryUtil.memAddress(vertices),
                vertices.remaining() / VERTEX_BYTES,
                MemoryUtil.memAddress(indices),
                indices.remaining(),
                texture,
                alpha,
                material,
                materialKey);
    }

    public void finishModel(int model) {
        NativeInstancingProxy.finishModel(live(), model);
    }

    public void deleteModel(int model) {
        flushBoundInstances();
        NativeInstancingProxy.deleteModel(live(), model);
    }

    public void update(
            long id,
            int model,
            int bias,
            boolean visible,
            InstanceParameters parameters,
            Matrix4fc embedding,
            Matrix3fc normal,
            boolean embedded) {
        flushBoundInstances();
        try (var stack = MemoryStack.stackPush()) {
            ByteBuffer matrices = stack.malloc(100);
            embedding.get(0, matrices);
            normal.get(64, matrices);
            ByteBuffer data = parameters.bytes();
            NativeInstancingProxy.updateInstance(
                    live(),
                    id,
                    model,
                    com.radiance.render.contract.RenderAbi.CANONICAL_INSTANCE_VERSION,
                    bias,
                    visible,
                    MemoryUtil.memAddress(data),
                    data.remaining(),
                    MemoryUtil.memAddress(matrices),
                    MemoryUtil.memAddress(matrices) + 64,
                    embedded);
        }
    }

    public void update(
            long id,
            int model,
            int bias,
            boolean visible,
            InstanceParameters parameters,
            boolean embedded,
            RenderSpace space) {
        if (collectBoundInstances) {
            long spaceHandle = space.handle();
            if (boundCount == RenderAbi.BOUND_INSTANCE_BATCH_LIMIT) flushBoundInstances();
            int offset = boundCount * BOUND_INSTANCE_BYTES;
            if (boundInstances == null || boundInstances.capacity() <= offset) {
                int rows = boundInstances == null ? 16 : boundCount * 2;
                var storage = MemoryUtil.memAlloc(rows * BOUND_INSTANCE_BYTES);
                if (boundInstances != null) {
                    MemoryUtil.memCopy(
                            MemoryUtil.memAddress(boundInstances),
                            MemoryUtil.memAddress(storage),
                            offset);
                    MemoryUtil.memFree(boundInstances);
                }
                boundInstances = storage;
            }
            int flags =
                    (visible ? RenderAbi.BOUND_INSTANCE_VISIBLE : 0)
                            | (embedded ? RenderAbi.BOUND_INSTANCE_EMBEDDED : 0);
            boundInstances
                    .putLong(offset, id)
                    .putLong(offset + 8, spaceHandle)
                    .putInt(offset + 16, model)
                    .putInt(offset + 20, bias)
                    .putInt(offset + 24, flags)
                    .putInt(offset + 28, 0);
            parameters.copyTo(boundInstances, offset + RenderAbi.BOUND_INSTANCE_HEADER_BYTES);
            boundCount++;
            return;
        }
        update(id, model, bias, visible, parameters, new Matrix4f(), new Matrix3f(), embedded);
        NativeInstancingProxy.bindSpace(live(), id, space.handle());
    }

    private void flushBoundInstances() {
        if (boundCount == 0) return;
        NativeInstancingProxy.updateBoundInstances(
                live(), MemoryUtil.memAddress(boundInstances), boundCount);
        boundCount = 0;
    }

    public void remove(long id) {
        flushBoundInstances();
        NativeInstancingProxy.deleteInstance(live(), id);
    }

    public void beginFrame(int x, int y, int z, double ticks) {
        flushBoundInstances();
        NativeInstancingProxy.beginFrame(live(), x, y, z, ticks);
        collectBoundInstances = true;
    }

    public void render() {
        live();
        RenderSpace.flushUpdates();
        flushBoundInstances();
        collectBoundInstances = false;
    }

    public void crumbling(
            LongBuffer instances, LongBuffer positions, IntBuffer progress, IntBuffer textures) {
        flushBoundInstances();
        int count = instances.remaining();
        if (!instances.isDirect()
                || !positions.isDirect()
                || !progress.isDirect()
                || !textures.isDirect()
                || positions.remaining() != count
                || progress.remaining() != count
                || textures.remaining() != count)
            throw new IllegalArgumentException("Mismatched crumbling input spans");
        NativeInstancingProxy.renderCrumbling(
                live(),
                MemoryUtil.memAddress(instances),
                MemoryUtil.memAddress(positions),
                MemoryUtil.memAddress(progress),
                MemoryUtil.memAddress(textures),
                count);
    }

    @Override
    public void close() {
        if (!closed) {
            NativeInstancingProxy.deleteEngine(handle);
            MemoryUtil.memFree(boundInstances);
            boundInstances = null;
            boundCount = 0;
            collectBoundInstances = false;
            closed = true;
        }
    }
}
