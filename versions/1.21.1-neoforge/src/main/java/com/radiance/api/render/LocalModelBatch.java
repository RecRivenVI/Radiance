package com.radiance.api.render;

import com.radiance.api.render.internal.RigidSceneNative;
import com.radiance.client.proxy.vulkan.TextureProxy;
import com.radiance.render.contract.TextureHandle;
import it.unimi.dsi.fastutil.ints.IntArrayList;
import it.unimi.dsi.fastutil.longs.Long2ObjectLinkedOpenHashMap;
import it.unimi.dsi.fastutil.longs.LongOpenHashSet;
import java.nio.*;
import java.util.*;
import org.joml.Matrix4f;
import org.lwjgl.PointerBuffer;
import org.lwjgl.system.MemoryUtil;

public class LocalModelBatch implements AutoCloseable {
    static final int RECORD_BYTES = com.radiance.render.contract.RenderAbi.RIGID_RECORD_BYTES;
    private static final ByteBuffer EMPTY =
            ByteBuffer.allocateDirect(0).order(ByteOrder.nativeOrder());
    private static final java.util.concurrent.ConcurrentLinkedQueue<Storage> FREE =
            new java.util.concurrent.ConcurrentLinkedQueue<>();
    private static final java.util.concurrent.atomic.AtomicInteger FREE_COUNT =
            new java.util.concurrent.atomic.AtomicInteger();
    private final Storage storage;
    private final ByteBuffer records;
    private boolean closed;
    private final Map<String, Integer> groupIndices;
    final List<String> groups;
    private final Set<TextureHandle> textures;
    private final Long2ObjectLinkedOpenHashMap<List<LayerBinding>> bindings;
    private final int capacity;
    private final List<Object> owners;
    private Object pendingOwner;

    void select(long identity, Object owner) {
        requireOpen();
        pendingOwner = null;
        storage.appendSelection(identity);
        storage.selectedOwners.add(owner);
    }

    /** Select an accepted version before creating bindings, group tables or a packed record. */
    public boolean selectUnchanged(
            long id,
            Object owner,
            long model,
            int type,
            TextureHandle texture,
            int vertices,
            double x,
            double y,
            double z,
            int mask,
            org.joml.Matrix4fc transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot colour,
            RenderSpace space) {
        return selectUnchanged(
                id,
                owner,
                model,
                type,
                texture,
                vertices,
                x,
                y,
                z,
                mask,
                transform,
                group,
                colour,
                space,
                LocalSurface.NONE);
    }

    public boolean selectUnchanged(
            long id,
            Object owner,
            long model,
            int type,
            TextureHandle texture,
            int vertices,
            double x,
            double y,
            double z,
            int mask,
            org.joml.Matrix4fc transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot colour,
            RenderSpace space,
            LocalSurface surface) {
        return selectUnchanged(
                id, owner, model, type, texture, vertices, x, y, z, mask, transform, group, colour,
                space, surface, 0);
    }

    public boolean selectUnchanged(
            long id,
            Object owner,
            long model,
            int type,
            TextureHandle texture,
            int vertices,
            double x,
            double y,
            double z,
            int mask,
            org.joml.Matrix4fc transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot colour,
            RenderSpace space,
            LocalSurface surface,
            int coordinates) {
        requireOpen();
        if (owner == null
                || !PersistentInstances.matches(
                        id,
                        owner,
                        model,
                        type,
                        texture.id(),
                        vertices,
                        x,
                        y,
                        z,
                        mask,
                        transform,
                        group,
                        colour,
                        space == null ? 0 : space.handle(),
                        surface,
                        coordinates)) return false;
        select(id, owner);
        return true;
    }

    public record LayerBinding(
            ByteBuffer vertices,
            int vertexCount,
            int type,
            TextureHandle texture,
            String group,
            com.radiance.render.contract.DrawStateSnapshot state) {
        public LayerBinding {
            if (!vertices.isDirect()
                    || vertexCount <= 0
                    || vertexCount % 4 != 0
                    || vertices.remaining() < Math.multiplyExact(vertexCount, 128))
                throw new IllegalArgumentException("Incomplete canonical layer geometry");
            Objects.requireNonNull(texture);
            Objects.requireNonNull(group);
            Objects.requireNonNull(state);
        }
    }

    public void layers(long key, List<LayerBinding> layers) {
        requireOpen();
        if (!bindings.containsKey(key)) bindings.put(key, List.copyOf(layers));
    }

    public void texture(TextureHandle owner) {
        requireOpen();
        textures.add(owner);
    }

    /** Applies to the next placement only. An unowned placement still carries motion history. */
    public void source(Object owner) {
        requireOpen();
        pendingOwner = owner;
    }

    int count;

    public LocalModelBatch(int capacity) {
        if (capacity < 0) throw new IllegalArgumentException("Negative instance capacity");
        this.capacity = capacity;
        Storage reused = FREE.poll();
        if (reused != null) FREE_COUNT.decrementAndGet();
        storage = reused == null ? new Storage() : reused;
        groupIndices = storage.groupIndices;
        groups = storage.groups;
        textures = storage.textures;
        bindings = storage.layerBindings;
        owners = storage.owners;
        try {
            storage.records = reserve(storage.records, Math.multiplyExact(capacity, RECORD_BYTES));
            records = storage.records == null ? EMPTY : storage.records;
        } catch (RuntimeException | Error failure) {
            storage.close();
            throw failure;
        }
    }

    /** Reuse CPU staging after synchronous submission; accepted snapshots own their bytes. */
    public void reset() {
        requireOpen();
        storage.reusable &=
                storage.selectionCount <= 16384
                        && bindings.size() <= 16384
                        && owners.size() <= 16384
                        && textures.size() <= 16384
                        && groups.size() <= 16384;
        count = 0;
        groupIndices.clear();
        groups.clear();
        textures.clear();
        bindings.clear();
        owners.clear();
        pendingOwner = null;
        storage.ownerRows.clear();
        storage.selectionCount = 0;
        storage.recordSelections.clear();
        storage.selectedOwners.clear();
    }

    public void add(
            long model,
            long history,
            int type,
            TextureHandle texture,
            ByteBuffer vertices,
            int vertexCount,
            double x,
            double y,
            double z,
            int mask,
            Matrix4f transform,
            String group) {
        add(
                model,
                history,
                type,
                texture,
                vertices,
                vertexCount,
                x,
                y,
                z,
                mask,
                transform,
                group,
                com.radiance.render.contract.DrawStateSnapshot.IDENTITY);
    }

    public void add(
            long model,
            long history,
            int type,
            TextureHandle texture,
            ByteBuffer vertices,
            int vertexCount,
            double x,
            double y,
            double z,
            int mask,
            Matrix4f transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot snapshot) {
        add(
                model,
                history,
                type,
                texture,
                vertices,
                vertexCount,
                x,
                y,
                z,
                mask,
                transform,
                group,
                snapshot,
                null);
    }

    public void add(
            long model,
            long history,
            int type,
            TextureHandle texture,
            ByteBuffer vertices,
            int vertexCount,
            double x,
            double y,
            double z,
            int mask,
            Matrix4f transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot snapshot,
            RenderSpace space) {
        add(
                model,
                history,
                type,
                texture,
                vertices,
                vertexCount,
                x,
                y,
                z,
                mask,
                transform,
                group,
                snapshot,
                space,
                LocalSurface.NONE);
    }

    public void add(
            long model,
            long history,
            int type,
            TextureHandle texture,
            ByteBuffer vertices,
            int vertexCount,
            double x,
            double y,
            double z,
            int mask,
            Matrix4f transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot snapshot,
            RenderSpace space,
            LocalSurface surface) {
        add(
                model,
                history,
                type,
                texture,
                vertices,
                vertexCount,
                x,
                y,
                z,
                mask,
                transform,
                group,
                snapshot,
                space,
                surface,
                0);
    }

    public void add(
            long model,
            long history,
            int type,
            TextureHandle texture,
            ByteBuffer vertices,
            int vertexCount,
            double x,
            double y,
            double z,
            int mask,
            Matrix4f transform,
            String group,
            com.radiance.render.contract.DrawStateSnapshot snapshot,
            RenderSpace space,
            LocalSurface surface,
            int coordinates) {
        requireOpen();
        if (coordinates < 0 || coordinates > 2 || coordinates != 0 && space != null)
            throw new IllegalArgumentException("Invalid local instance coordinates");
        if (count == capacity)
            throw new IllegalStateException("Rigid model batch capacity exceeded");
        if (!vertices.isDirect() || vertices.remaining() < Math.multiplyExact(vertexCount, 128))
            throw new IllegalArgumentException("Incomplete local model input");
        int base = count * RECORD_BYTES;
        records.putLong(base, model)
                .putLong(base + 8, history)
                .putLong(base + 16, MemoryUtil.memAddress(vertices))
                .putDouble(base + 24, x)
                .putDouble(base + 32, y)
                .putDouble(base + 40, z);
        transform.get(base + 48, records);
        records.putInt(base + 112, type)
                .putInt(base + 116, texture.id())
                .putInt(base + 120, vertexCount)
                .putInt(base + 124, mask)
                .putInt(
                        base + 128,
                        groupIndices.computeIfAbsent(
                                group,
                                name -> {
                                    groups.add(name);
                                    return groups.size() - 1;
                                }))
                .putInt(base + 132, coordinates);
        snapshot.writeColour(
                records, base + com.radiance.render.contract.RenderAbi.RIGID_COLOUR_OFFSET);
        records.putLong(base + 152, space == null ? 0 : space.handle());
        surface.write(records, base + com.radiance.render.contract.RenderAbi.RIGID_SURFACE_OFFSET);
        textures.add(texture);
        int selection = storage.appendSelection(0);
        if (pendingOwner != null) {
            owners.add(pendingOwner);
            storage.ownerRows.add(count);
            storage.recordSelections.add(selection);
            pendingOwner = null;
        }
        count++;
    }

    public int count() {
        return storage.selectionCount;
    }

    public List<String> groups() {
        requireOpen();
        return List.copyOf(groups);
    }

    public ByteBuffer records() {
        requireOpen();
        return records.slice(0, capacity * RECORD_BYTES)
                .asReadOnlyBuffer()
                .order(ByteOrder.nativeOrder());
    }

    public void submit() {
        submit(null);
    }

    protected void submit(com.radiance.api.audit.DrawingAudit.Tickets requests) {
        requireOpen();
        com.radiance.api.audit.RenderAuditBridge.counter("RIGID", "PACKED_RECORDS", count, "");
        com.radiance.api.audit.RenderAuditBridge.counter(
                "RIGID", "EARLY_REUSED", storage.selectionCount - count, "");
        int totalBindings = 0;
        for (var layers : bindings.values())
            totalBindings = Math.addExact(totalBindings, layers.size());
        final int bindingCount = totalBindings;
        com.radiance.api.audit.RenderAuditBridge.counter(
                "RIGID", "PACKED_BINDINGS", bindingCount, "");
        int bindingStride = com.radiance.render.contract.RenderAbi.RIGID_BINDING_BYTES;
        storage.bindings =
                reserve(storage.bindings, Math.multiplyExact(bindingCount, bindingStride));
        ByteBuffer bindingData = storage.bindings;
        {
            int at = 0;
            for (var resource : bindings.long2ObjectEntrySet()) {
                int ordinal = 0;
                for (var binding : resource.getValue()) {
                    String group = binding.group();
                    int groupIndex =
                            groupIndices.computeIfAbsent(
                                    group,
                                    name -> {
                                        groups.add(name);
                                        return groups.size() - 1;
                                    });
                    bindingData
                            .putLong(at, resource.getLongKey())
                            .putLong(at + 8, MemoryUtil.memAddress(binding.vertices()))
                            .putInt(at + 16, binding.vertexCount())
                            .putInt(at + 20, binding.type())
                            .putInt(at + 24, binding.texture().id())
                            .putInt(at + 28, groupIndex);
                    binding.state().writeColour(bindingData, at + 32);
                    bindingData
                            .putInt(at + 48, ordinal++)
                            .putInt(at + 52, resource.getValue().size());
                    binding.state().writeUv(bindingData, at + 56);
                    at += bindingStride;
                }
            }
            storage.names(groups);
            {
                if (!TextureProxy.TASKS.useAll(
                        textures,
                        () -> {
                            submitChanges(storage.names, bindingData, bindingCount);
                        }))
                    throw new IllegalStateException(
                            "Rigid model texture was retired before submission");
                if (requests == null)
                    com.radiance.api.audit.DrawingAudit.consumed("native.scene.instances");
                else requests.consumed("native.scene.instances");
            }
        }
    }

    // Selection order also includes early hits. Only potentially resident rows need
    // a journal entry. A zero selection consumes the next streamed native placement.
    int prepareChanges() {
        requireOpen();
        storage.admitted.clear();
        storage.accepting.clear();
        storage.unchanged.clear();
        if (owners.isEmpty()) return count;
        int available = PersistentInstances.available();
        for (int slot = 0; slot < owners.size(); slot++) {
            int row = storage.ownerRows.getInt(slot);
            int at = row * RECORD_BYTES;
            long id = records.getLong(at + 8);
            Object owner = owners.get(slot);
            boolean live =
                    !(owner instanceof PersistentInstances.OwnerState state
                            && state.radiance$isRetired());
            boolean known = live && PersistentInstances.known(id);
            boolean persistent =
                    known
                            || live
                                    && (storage.admitted.contains(id)
                                            || storage.admitted.size() < available);
            storage.selected.put(storage.recordSelections.getInt(slot), persistent ? id : 0);
            if (!persistent) continue;
            if (!known) storage.admitted.add(id);
            if (known
                    && PersistentInstances.owns(id, owner)
                    && !PersistentInstances.changed(
                            id, records, at, groups.get(records.getInt(at + 128)))) {
                storage.unchanged.add(row);
            } else {
                storage.accepting.add(slot);
            }
        }
        return count - storage.unchanged.size();
    }

    void acceptChanges(long[] refused) {
        requireOpen();
        var rejected = storage.rejected;
        rejected.clear();
        if (refused != null)
            for (long id : refused) {
                rejected.add(id);
                PersistentInstances.refused(id);
            }
        for (int i = 0; i < storage.accepting.size(); i++) {
            int slot = storage.accepting.getInt(i);
            int at = storage.ownerRows.getInt(slot) * RECORD_BYTES;
            long id = records.getLong(at + 8);
            if (!rejected.contains(id))
                PersistentInstances.accepted(
                        id, owners.get(slot), records, at, groups.get(records.getInt(at + 128)));
        }
    }

    private void submitChanges(PointerBuffer names, ByteBuffer bindingData, int bindingCount) {
        long[] removed = PersistentInstances.removals();
        int selectionCount = storage.selectionCount;
        storage.retired = reserve(storage.retired, removed.length);
        LongBuffer selected = storage.selected, retired = storage.retired;
        try {
            int changes = prepareChanges();
            if (retired != null) retired.put(removed).flip();
            long changedAddress = changes == 0 ? 0 : MemoryUtil.memAddress(records);
            int changedBytes = changes == 0 ? 0 : Math.multiplyExact(count, RECORD_BYTES);
            long changeRows = 0;
            // Early matches never enter records. Only a late duplicate needs an index.
            if (changes > 0 && changes != count) {
                int indexBytes = Math.multiplyExact(changes, Integer.BYTES);
                storage.changeRows = reserve(storage.changeRows, indexBytes);
                int omitted = 0;
                for (int row = 0; row < count; row++) {
                    if (omitted < storage.unchanged.size()
                            && row == storage.unchanged.getInt(omitted)) omitted++;
                    else storage.changeRows.putInt((row - omitted) * Integer.BYTES, row);
                }
                changeRows = MemoryUtil.memAddress(storage.changeRows);
            }
            long[] refused =
                    RigidSceneNative.submit(
                            com.radiance.render.contract.RenderAbi.RIGID_INPUT_VERSION,
                            RECORD_BYTES,
                            changedBytes,
                            changedAddress,
                            changes,
                            changeRows,
                            MemoryUtil.memAddressSafe(names),
                            groups.size(),
                            com.radiance.render.contract.RenderAbi.RIGID_BINDING_VERSION,
                            bindingCount
                                    * com.radiance.render.contract.RenderAbi.RIGID_BINDING_BYTES,
                            MemoryUtil.memAddressSafe(bindingData),
                            bindingCount,
                            MemoryUtil.memAddressSafe(selected),
                            selectionCount,
                            MemoryUtil.memAddressSafe(retired),
                            removed.length);
            acceptChanges(refused);
            PersistentInstances.removed(removed);
            PersistentInstances.selected(selectionCount);
        } finally {
            // Weak lifetime tracking must not retire a sampled source before JNI finishes.
            java.lang.ref.Reference.reachabilityFence(storage.selectedOwners);
            java.lang.ref.Reference.reachabilityFence(owners);
        }
    }

    static void appendRecord(ByteBuffer source, int at, ByteBuffer destination) {
        int position = destination.position();
        // memAddress(buffer) already includes its position. Use the bounded bulk
        // operation so a packed offset can neither be applied twice nor overrun storage.
        destination.put(position, source, at, RECORD_BYTES);
        destination.position(position + RECORD_BYTES);
    }

    @Override
    public void close() {
        if (closed) return;
        reset();
        closed = true;
        if (storage.reusable && storage.bytes() <= 4 * 1024 * 1024) {
            int cached;
            do {
                cached = FREE_COUNT.get();
                if (cached >= 2) {
                    storage.close();
                    return;
                }
            } while (!FREE_COUNT.compareAndSet(cached, cached + 1));
            FREE.offer(storage);
        } else storage.close();
    }

    private void requireOpen() {
        if (closed) throw new IllegalStateException("Instance batch is closed");
    }

    private static int grownCapacity(int required) {
        if (required <= 0) return 0;
        int power = Integer.highestOneBit(required - 1);
        return power > 0 && power < 1 << 30 ? power << 1 : required;
    }

    private static ByteBuffer reserve(ByteBuffer buffer, int bytes) {
        if (bytes < 0) throw new IllegalArgumentException("Negative staging size");
        if (buffer == null && bytes == 0) return null;
        if (buffer == null || buffer.capacity() < bytes) {
            ByteBuffer replacement = MemoryUtil.memAlloc(grownCapacity(bytes));
            MemoryUtil.memFree(buffer);
            buffer = replacement;
        }
        return buffer.clear().limit(bytes);
    }

    private static LongBuffer reserve(LongBuffer buffer, int count) {
        if (buffer == null && count == 0) return null;
        if (buffer == null || buffer.capacity() < count) {
            LongBuffer replacement = MemoryUtil.memAllocLong(grownCapacity(count));
            MemoryUtil.memFree(buffer);
            buffer = replacement;
        }
        return buffer.clear().limit(count);
    }

    /** Exclusive during submission; all source owners are cleared before returning to the pool. */
    private static final class Storage implements AutoCloseable {
        boolean reusable = true;
        int selectionCount;
        ByteBuffer records, bindings, changeRows, utf8;
        LongBuffer selected, retired;
        PointerBuffer names;
        final List<String> encodedNames = new ArrayList<>();
        final IntArrayList ownerRows = new IntArrayList(), recordSelections = new IntArrayList();
        final IntArrayList unchanged = new IntArrayList(), accepting = new IntArrayList();
        final LongOpenHashSet admitted = new LongOpenHashSet(), rejected = new LongOpenHashSet();
        final Map<String, Integer> groupIndices = new HashMap<>();
        final List<String> groups = new ArrayList<>();
        final Set<TextureHandle> textures = new LinkedHashSet<>();
        final Long2ObjectLinkedOpenHashMap<List<LayerBinding>> layerBindings =
                new Long2ObjectLinkedOpenHashMap<>();
        final List<Object> owners = new ArrayList<>();
        // Keep weak-journal owners reachable through the corresponding submission.
        final List<Object> selectedOwners = new ArrayList<>();

        int appendSelection(long id) {
            int row = selectionCount;
            if (selected == null || row == selected.capacity()) {
                LongBuffer replacement = MemoryUtil.memAllocLong(grownCapacity(row + 1));
                if (selected != null) {
                    replacement.put(0, selected, 0, row);
                    MemoryUtil.memFree(selected);
                }
                selected = replacement;
            }
            selected.put(row, id);
            selectionCount++;
            return row;
        }

        void names(List<String> groups) {
            if (names == null || names.capacity() < groups.size()) {
                PointerBuffer replacement =
                        groups.isEmpty()
                                ? null
                                : MemoryUtil.memAllocPointer(grownCapacity(groups.size()));
                MemoryUtil.memFree(names);
                names = replacement;
            }
            if (names != null) names.clear().limit(groups.size());
            if (encodedNames.equals(groups)) return;
            int bytes = 0;
            for (String group : groups)
                bytes = Math.addExact(bytes, MemoryUtil.memLengthUTF8(group, true));
            utf8 = reserve(utf8, bytes);
            int at = 0;
            for (int i = 0; i < groups.size(); i++) {
                names.put(i, MemoryUtil.memAddress(utf8) + at);
                at += MemoryUtil.memUTF8(groups.get(i), true, utf8, at);
            }
            encodedNames.clear();
            encodedNames.addAll(groups);
        }

        long bytes() {
            return capacity(records)
                    + capacity(bindings)
                    + capacity(changeRows)
                    + capacity(utf8)
                    + (selected == null ? 0 : selected.capacity() * 8L)
                    + (retired == null ? 0 : retired.capacity() * 8L)
                    + (names == null ? 0 : names.capacity() * (long) PointerBuffer.POINTER_SIZE);
        }

        private static long capacity(ByteBuffer buffer) {
            return buffer == null ? 0 : buffer.capacity();
        }

        public void close() {
            MemoryUtil.memFree(records);
            MemoryUtil.memFree(bindings);
            MemoryUtil.memFree(changeRows);
            MemoryUtil.memFree(utf8);
            MemoryUtil.memFree(selected);
            MemoryUtil.memFree(retired);
            MemoryUtil.memFree(names);
        }
    }
}
