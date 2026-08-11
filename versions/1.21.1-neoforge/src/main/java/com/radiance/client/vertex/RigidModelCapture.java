package com.radiance.client.vertex;

import com.mojang.blaze3d.vertex.*;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.api.audit.DrawingAudit;
import com.radiance.api.audit.RenderAuditBridge;
import com.radiance.api.render.RenderRoutes;
import com.radiance.client.constant.Constants;
import com.radiance.client.proxy.vulkan.TextureProxy;
import com.radiance.client.render.MaterialFaces;
import com.radiance.client.render.RasterPreviewScope;
import com.radiance.client.texture.TextureTasks;
import java.util.*;
import java.util.function.Consumer;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.block.model.BakedQuad;
import org.joml.Matrix3f;
import org.joml.Matrix4f;
import org.joml.Matrix4fc;

/**
 * Bounded rigid baked-model capture. Renderer/model/tint callbacks still run every frame. Only
 * exact PBR consumers owned by the ordinary world entity capture can opt in.
 */
public final class RigidModelCapture {
    public static final boolean ENABLED =
            Boolean.parseBoolean(System.getProperty("radiance.rigidModels", "true"));
    private static final int CAPACITY = 512;
    private static final long BYTE_CAPACITY = 32L * 1024 * 1024;
    private static final List<Entry> CACHE = new ArrayList<>();
    private static final IdentityHashMap<Object, Entry> RECENT = new IdentityHashMap<>();
    private static final ThreadLocal<Matrix3f> EXPECTED_NORMAL =
            ThreadLocal.withInitial(Matrix3f::new);
    private static final ThreadLocal<DrawPool> DRAWS = new ThreadLocal<>();

    private static final class DrawPool {
        private static final int CAPACITY = 8192;
        final Thread thread = Thread.currentThread();
        final ArrayDeque<Draw> free = new ArrayDeque<>();
        final ArrayList<Draw> frame = new ArrayList<>();
        boolean open;

        void borrow(Draw draw) {
            frame.add(draw);
            draw.frameOwned = true;
        }

        void release(Draw draw) {
            if (open) borrow(draw);
            else recycle(draw);
        }

        void recycle(Draw draw) {
            draw.clear();
            if (free.size() < CAPACITY) free.addLast(draw);
        }
    }

    public static void beginDrawFrame() {
        DrawPool pool = DRAWS.get();
        if (pool == null) {
            pool = new DrawPool();
            DRAWS.set(pool);
        }
        pool.open = true;
    }

    public static void endDrawFrame() {
        DrawPool pool = DRAWS.get();
        if (pool == null || !pool.open) return;
        pool.open = false;
        for (int i = 0; i < pool.frame.size(); i++) {
            Draw draw = pool.frame.get(i);
            draw.frameOwned = false;
            if (draw.publications == 0) pool.recycle(draw);
        }
        pool.frame.clear();
    }

    static Draw draw(Geometry geometry, Matrix4fc transform, long owner, int ordinal) {
        DrawPool pool = DRAWS.get();
        if (pool == null || !pool.open || pool.frame.size() >= DrawPool.CAPACITY) {
            return new Draw(null).reset(geometry, transform, owner, ordinal);
        }
        Draw draw = pool.free.pollLast();
        if (draw == null) draw = new Draw(pool);
        pool.borrow(draw);
        return draw.reset(geometry, transform, owner, ordinal);
    }

    static Draw draw(Geometry geometry, Matrix4fc transform, long history) {
        Draw draw = draw(geometry, transform, 0, 0);
        draw.explicitHistory = history;
        return draw;
    }

    private record Definition(
            String group,
            List<com.radiance.api.render.LocalModelBatch.LayerBinding> layers,
            Set<TextureTasks.Owner> textures) {}

    // Values hold buffers and texture leases, never their weak geometry key.
    private static final Map<Geometry, Definition> DEFINITIONS = new WeakHashMap<>();

    private static Definition definition(Geometry geometry) {
        return DEFINITIONS.computeIfAbsent(
                geometry,
                entry -> {
                    var bindings = entry.bindings();
                    Set<TextureTasks.Owner> textures = new LinkedHashSet<>();
                    collectTextures(entry, bindings, textures);
                    var layers =
                            bindings.stream()
                                    .map(
                                            binding ->
                                                    new com.radiance.api.render.LocalModelBatch
                                                            .LayerBinding(
                                                            binding.geometry()
                                                                            .mesh()
                                                                            .vertexBuffer(),
                                                                    binding.geometry()
                                                                            .mesh()
                                                                            .drawState()
                                                                            .vertexCount(),
                                                            binding.type(),
                                                                    binding.geometry().texture(),
                                                            PBRVertexConsumer
                                                                            .normalizeTextLayerName(
                                                                                    binding.geometry()
                                                                                            .layer()
                                                                                            .name),
                                                                    binding.state()))
                                    .toList();
                    return new Definition(
                            PBRVertexConsumer.normalizeTextLayerName(entry.layer().name),
                            layers,
                            Set.copyOf(textures));
                });
    }

    private static long frame;
    private static Object level;
    private static volatile long reloadEpoch;
    private static long seenReload;

    public static void invalidateResources() {
        ++reloadEpoch;
    }

    private RigidModelCapture() {}

    static long nextResourceId() {
        return com.radiance.api.render.RenderResources.geometryIdentity();
    }

    public static void beginFrame(Object currentLevel) {
        if (!ENABLED) return;
        if (level != currentLevel || seenReload != reloadEpoch) {
            invalidate();
            level = currentLevel;
            seenReload = reloadEpoch;
        }
        ++frame;
        PartModelCapture.beginFrame(currentLevel, seenReload);
        PaintingModelCapture.beginFrame(frame);
        BakedModelTakeover.beginFrame(frame);
        ParticleQuadTakeover.beginFrame(frame);
        LocalMeshTakeover.beginFrame(frame);
        CACHE.removeIf(
                entry -> {
                    if (frame - entry.lastUsed <= 120) return false;
                    RECENT.remove(entry.model, entry);
                    entry.close();
                    return true;
                });
    }

    public static void invalidate() {
        com.radiance.api.render.PersistentInstances.invalidate();
        for (Entry entry : CACHE) entry.close();
        CACHE.clear();
        RECENT.clear();
        DEFINITIONS.clear();
        level = null;
        PartModelCapture.invalidate();
        PaintingModelCapture.invalidate();
        BakedModelTakeover.invalidate();
        ParticleQuadTakeover.invalidate();
        LocalMeshTakeover.invalidate();
        com.radiance.client.render.StaticDrawStates.invalidatePrograms();
    }

    public static void render(
            Object model,
            PoseStack.Pose pose,
            VertexConsumer original,
            Consumer<VertexConsumer> render) {
        // This concrete vanilla data-model supplies quads without arbitrary model callbacks.
        // Custom/overridden model implementations keep their original consumer and execution.
        if (!ENABLED
                || model.getClass() != net.minecraft.client.resources.model.SimpleBakedModel.class
                || original.getClass() != PBRVertexConsumer.class
                || RasterPreviewScope.active()) {
            render.accept(original);
            return;
        }
        PBRVertexConsumer pbr = (PBRVertexConsumer) original;
        if (pbr.rigidOwner == null
                || !pbr.rigidOwner.rigidBakedEnabled()
                || !pbr.rigidEligible()
                || !compatiblePose(pose)) {
            render.accept(original);
            return;
        }
        Entry recent = RECENT.get(model);
        if (recent != null && recent.layer != pbr.rigidLayer) recent = null;
        Recorder recorder = new Recorder(pbr, pose, recent == null ? null : recent.quads);
        render.accept(recorder);
        if (recorder.fallback) return;
        List<Quad> recipe = recorder.recipe();
        if (recipe.isEmpty()) return;
        TextureTasks.Owner texture = TextureProxy.TASKS.owner(pbr.rigidTexture());
        if (texture == null) {
            recorder.flush();
            return;
        }
        // Nested render callbacks may evict the candidate. Its Java recipe remains valid,
        // but only a still-resident entry may supply a native vertex pointer.
        Entry found =
                recent != null
                                && RECENT.get(model) == recent
                                && recipe == recent.quads
                                && recent.texture.equals(texture)
                        ? recent
                        : null;
        for (int i = 0; found == null && i < CACHE.size(); i++) {
            Entry entry = CACHE.get(i);
            if (entry.model == model
                    && entry.layer == pbr.rigidLayer
                    && entry.texture.equals(texture)
                    && same(entry.quads, recipe)) {
                found = entry;
                break;
            }
        }
        if (found == null) {
            long required = (long) recipe.size() * 4 * 128;
            if (required > BYTE_CAPACITY) {
                recorder.flush();
                return;
            }
            long bytes = CACHE.stream().mapToLong(e -> (long) e.quads.size() * 4 * 128).sum();
            while (CACHE.size() >= CAPACITY || bytes + required > BYTE_CAPACITY) {
                Entry oldest =
                        CACHE.stream()
                                .filter(e -> e.lastUsed != frame)
                                .min(Comparator.comparingLong(e -> e.lastUsed))
                                .orElse(null);
                if (oldest == null) {
                    recorder.flush();
                    return;
                }
                CACHE.remove(oldest);
                RECENT.remove(oldest.model, oldest);
                oldest.close();
                bytes -= (long) oldest.quads.size() * 4 * 128;
            }
            found = new Entry(nextResourceId(), model, pbr.rigidLayer, texture, recipe);
            CACHE.add(found);
        }
        found.lastUsed = frame;
        RECENT.put(model, found);
        if (pbr.rigidOwner.rigidOrdinal >= 1024) {
            recorder.flush();
            return;
        }
        pbr.rigidOwner.addRigidDraw(
                draw(
                                found,
                                recorder.pose.pose(),
                                pbr.rigidOwner.rigidInstance,
                                pbr.rigidOwner.rigidOrdinal++)
                        .capturedBy(pbr));
    }

    // The shader normalizes an inverse-transpose normal. Accept any nonsingular affine pose
    // whose source normal matrix is the same mapping up to a positive uniform factor.
    static boolean compatiblePose(PoseStack.Pose pose) {
        Matrix4f m = pose.pose();
        if (!m.isFinite() || !m.isAffine() || !pose.normal().isFinite()) return false;
        var expected = EXPECTED_NORMAL.get().set(m).invert().transpose();
        if (!expected.isFinite()) return false;
        double length = 0, product = 0;
        for (int c = 0; c < 3; c++)
            for (int r = 0; r < 3; r++) {
                double value = expected.get(c, r);
                length += value * value;
                product += value * pose.normal().get(c, r);
            }
        double factor = product / length;
        if (!Double.isFinite(factor) || factor <= 0) return false;
        for (int c = 0; c < 3; c++)
            for (int r = 0; r < 3; r++) {
                double value = expected.get(c, r) * factor;
                if (Math.abs(value - pose.normal().get(c, r)) > 3e-5 * Math.max(1, Math.abs(value)))
                    return false;
            }
        return true;
    }

    static boolean same(List<Quad> a, List<Quad> b) {
        if (a.size() != b.size()) return false;
        for (int i = 0; i < a.size(); i++) if (!a.get(i).same(b.get(i))) return false;
        return true;
    }

    // A removed draw shifts ordinals. Include the full rigid draw count so the remaining
    // identical models cannot inherit another part's transform/history after that change.
    static long historyIdentity(long owner, int count, int ordinal) {
        if (owner < 0
                || owner > 0xffff_ffffL
                || count < 1
                || count > 1024
                || ordinal < 0
                || ordinal >= count)
            throw new IllegalArgumentException("Invalid rigid draw history identity");
        return Long.MIN_VALUE | (owner << 21) | ((long) count << 10) | ordinal;
    }

    static final class Quad {
        final BakedQuad quad;
        final int[] vertices, lights;
        final float[] brightness, color;
        final int overlay;
        final boolean existing;

        Quad(
                BakedQuad quad,
                float[] brightness,
                float r,
                float g,
                float b,
                float alpha,
                int[] lights,
                int overlay,
                boolean existing,
                boolean copy) {
            this.vertices = quad.getVertices().clone();
            this.quad =
                    new BakedQuad(
                            vertices,
                            quad.getTintIndex(),
                            quad.getDirection(),
                            quad.getSprite(),
                            quad.isShade(),
                            quad.hasAmbientOcclusion());
            this.brightness = brightness.clone();
            this.color = new float[] {r, g, b, alpha};
            this.lights =
                    com.radiance.client.render.RasterPreviewScope.active()
                            ? lights.clone()
                            : new int[4];
            this.overlay = overlay;
            this.existing = existing;
        }

        Quad snapshot() {
            return this;
        }

        boolean same(Quad other) {
            return quad.getDirection() == other.quad.getDirection()
                    && overlay == other.overlay
                    && existing == other.existing
                    && Arrays.equals(vertices, other.vertices)
                    && Arrays.equals(brightness, other.brightness)
                    && Arrays.equals(color, other.color)
                    && Arrays.equals(lights, other.lights);
        }

        boolean matches(
                BakedQuad other,
                float[] brightness,
                float r,
                float g,
                float b,
                float a,
                int[] lights,
                int overlay,
                boolean existing) {
            if (!com.radiance.client.render.RasterPreviewScope.active()) lights = new int[4];
            return quad.getDirection() == other.getDirection()
                    && this.overlay == overlay
                    && this.existing == existing
                    && Arrays.equals(vertices, other.getVertices())
                    && Arrays.equals(this.brightness, brightness)
                    && Float.floatToIntBits(color[0]) == Float.floatToIntBits(r)
                    && Float.floatToIntBits(color[1]) == Float.floatToIntBits(g)
                    && Float.floatToIntBits(color[2]) == Float.floatToIntBits(b)
                    && Float.floatToIntBits(color[3]) == Float.floatToIntBits(a)
                    && Arrays.equals(this.lights, lights);
        }

        void emit(VertexConsumer target, PoseStack.Pose pose) {
            target.putBulkData(
                    pose,
                    quad,
                    brightness,
                    color[0],
                    color[1],
                    color[2],
                    color[3],
                    lights,
                    overlay,
                    existing);
        }
    }

    static final class Recorder implements VertexConsumer {
        final VertexConsumer target;
        final PoseStack.Pose pose;
        final List<Quad> quads = new ArrayList<>();
        private List<Quad> candidate;
        private int matched;
        boolean fallback;

        Recorder(VertexConsumer target, PoseStack.Pose pose) {
            this(target, pose, null);
        }

        Recorder(VertexConsumer target, PoseStack.Pose pose, List<Quad> candidate) {
            this.target = target;
            this.pose = pose.copy();
            this.candidate = candidate;
        }

        // Compare the original compact recipe as callbacks issue it. A cache hit never expands
        // transformed vertices or clones a recipe; a divergence owns the prefix before continuing.
        private void materialize() {
            if (candidate == null) return;
            quads.addAll(candidate.subList(0, matched));
            candidate = null;
        }

        List<Quad> recipe() {
            if (candidate != null && matched == candidate.size()) return candidate;
            materialize();
            return quads;
        }

        void flush() {
            if (fallback) return;
            fallback = true;
            materialize();
            for (Quad quad : quads) quad.emit(target, pose);
            quads.clear();
        }

        @Override
        public void putBulkData(
                PoseStack.Pose p,
                BakedQuad q,
                float[] brightness,
                float r,
                float g,
                float b,
                float a,
                int[] lights,
                int overlay,
                boolean existing) {
            if (!fallback
                    && (q.getClass() != BakedQuad.class
                            || !pose.pose().equals(p.pose())
                            || !pose.normal().equals(p.normal())
                            || q.getVertices().length != 32
                            || brightness.length != 4
                            || lights.length != 4)) flush();
            if (fallback)
                target.putBulkData(p, q, brightness, r, g, b, a, lights, overlay, existing);
            else if (candidate != null
                    && matched < candidate.size()
                    && candidate
                            .get(matched)
                            .matches(q, brightness, r, g, b, a, lights, overlay, existing)) {
                ++matched;
            } else {
                materialize();
                quads.add(new Quad(q, brightness, r, g, b, a, lights, overlay, existing, false));
            }
        }

        @Override
        public VertexConsumer addVertex(float x, float y, float z) {
            flush();
            target.addVertex(x, y, z);
            return this;
        }

        @Override
        public VertexConsumer setColor(int r, int g, int b, int a) {
            flush();
            target.setColor(r, g, b, a);
            return this;
        }

        @Override
        public VertexConsumer setUv(float u, float v) {
            flush();
            target.setUv(u, v);
            return this;
        }

        @Override
        public VertexConsumer setUv1(int u, int v) {
            flush();
            target.setUv1(u, v);
            return this;
        }

        @Override
        public VertexConsumer setUv2(int u, int v) {
            flush();
            target.setUv2(u, v);
            return this;
        }

        @Override
        public VertexConsumer setNormal(float x, float y, float z) {
            flush();
            target.setNormal(x, y, z);
            return this;
        }
    }

    interface Geometry {
        long id();

        RenderType layer();

        TextureTasks.Owner texture();

        MeshData mesh();

        default List<Binding> bindings() {
            return List.of();
        }

        default List<TextureTasks.Owner> textures() {
            return List.of(texture());
        }
    }

    /** Only transient fallbacks need CPU geometry pinned after their producer has disappeared. */
    public static final class PublicationLease implements AutoCloseable {
        private final List<FrozenGeometry> copies = new ArrayList<>();
        private final IdentityHashMap<Geometry, FrozenGeometry> copied = new IdentityHashMap<>();

        public void retain(List<Draw> draws) {
            for (var draw : draws)
                if (!draw.resident() && !(draw.entry instanceof FrozenGeometry))
                    draw.entry = freeze(draw.entry, copied, this);
        }

        public void close() {
            copies.forEach(FrozenGeometry::close);
            copies.clear();
        }
    }

    private static final class FrozenGeometry implements Geometry, AutoCloseable {
        final Geometry source;
        final ByteBufferBuilder allocator;
        final MeshData mesh;
        List<Binding> bindings = List.of();

        FrozenGeometry(Geometry source) {
            this.source = source;
            var bytes = source.mesh().vertexBuffer();
            allocator = new ByteBufferBuilder(bytes.remaining());
            try {
                org.lwjgl.system.MemoryUtil.memCopy(
                        org.lwjgl.system.MemoryUtil.memAddress(bytes),
                        allocator.reserve(bytes.remaining()),
                        bytes.remaining());
                mesh =
                        new MeshData(
                                Objects.requireNonNull(allocator.build()),
                                source.mesh().drawState());
            } catch (RuntimeException | Error failure) {
                allocator.close();
                throw failure;
            }
        }

        public long id() {
            return source.id();
        }

        public RenderType layer() {
            return source.layer();
        }

        public TextureTasks.Owner texture() {
            return source.texture();
        }

        public MeshData mesh() {
            return mesh;
        }

        public List<Binding> bindings() {
            return bindings;
        }

        public List<TextureTasks.Owner> textures() {
            return source.textures();
        }

        public void close() {
            mesh.close();
            allocator.close();
        }
    }

    public static PublicationLease retainPublication(List<Draw> draws) {
        var lease = new PublicationLease();
        try {
            lease.retain(draws);
            return lease;
        } catch (RuntimeException | Error failure) {
            lease.close();
            throw failure;
        }
    }

    private static FrozenGeometry freeze(
            Geometry geometry,
            IdentityHashMap<Geometry, FrozenGeometry> copied,
            PublicationLease lease) {
        var result = copied.get(geometry);
        if (result != null) return result;
        result = new FrozenGeometry(geometry);
        copied.put(geometry, result);
        lease.copies.add(result);
        var layers = new ArrayList<Binding>();
        for (var layer : geometry.bindings())
            layers.add(
                    new Binding(
                            freeze(layer.geometry(), copied, lease), layer.type(), layer.state()));
        result.bindings = List.copyOf(layers);
        return result;
    }

    record Binding(
            Geometry geometry, int type, com.radiance.render.contract.DrawStateSnapshot state) {}

    static void collectTextures(
            Geometry geometry, List<Binding> bindings, Set<TextureTasks.Owner> owners) {
        if (bindings.isEmpty()) owners.addAll(geometry.textures());
        else for (var binding : bindings) owners.addAll(binding.geometry.textures());
    }

    static final class Entry implements AutoCloseable, Geometry {
        final long id;
        final Object model;
        final RenderType layer;
        final TextureTasks.Owner texture;
        final TextureTasks.Owner glintTexture;
        final List<Quad> quads;
        final ByteBufferBuilder allocator;
        final MeshData mesh;
        long lastUsed;

        Entry(
                long id,
                Object model,
                RenderType layer,
                TextureTasks.Owner texture,
                List<Quad> quads) {
            this(id, model, layer, texture, quads, null, null);
        }

        Entry(
                long id,
                Object model,
                RenderType layer,
                TextureTasks.Owner texture,
                List<Quad> quads,
                RenderType glint,
                TextureTasks.Owner glintTexture) {
            this.id = id;
            this.model = model;
            this.layer = layer;
            this.texture = texture;
            this.glintTexture = glintTexture;
            this.quads = quads.stream().map(Quad::snapshot).toList();
            allocator = new ByteBufferBuilder(quads.size() * 4 * 128);
            try {
                PBRVertexConsumer consumer = new PBRVertexConsumer(allocator, layer);
                VertexConsumer target =
                        glint == null ? consumer : new PBRVertexConsumer.GLint(consumer, glint);
                PoseStack identity = new PoseStack();
                for (Quad quad : quads) quad.emit(target, identity.last());
                mesh = consumer.endNullable();
            } catch (Throwable failure) {
                allocator.close();
                throw failure;
            }
        }

        @Override
        public void close() {
            if (mesh != null) mesh.close();
            allocator.close();
        }

        public long id() {
            return id;
        }

        public RenderType layer() {
            return layer;
        }

        public TextureTasks.Owner texture() {
            return texture;
        }

        public List<TextureTasks.Owner> textures() {
            return glintTexture == null ? List.of(texture) : List.of(texture, glintTexture);
        }

        public MeshData mesh() {
            return mesh;
        }
    }

    public static final class Draw {
        private final DrawPool pool;
        private boolean frameOwned;
        private int publications;
        private Geometry entry;
        private final Matrix4f transform = new Matrix4f();
        private long owner;
        private int ordinal;
        private double x, y, z;
        private int mask;
        private int drawCount;
        private boolean reflect;
        private long explicitHistory;
        private VertexConsumer captureConsumer;
        private Object sourceOwner;
        private com.radiance.api.render.RenderSpace space;
        private long submittedHistory;
        private boolean unchanged;

        public boolean resident() {
            return submittedHistory != 0
                    && com.radiance.api.render.PersistentInstances.known(submittedHistory);
        }

        public long submittedIdentity() {
            return submittedHistory;
        }

        public boolean reusedResident() {
            return unchanged && resident();
        }

        private Object instanceDomain;
        private StorageVertexConsumerProvider.ProceduralSource proceduralSource;
        private int coordinates;
        private com.radiance.render.contract.SourceEmission.Role role =
                com.radiance.render.contract.SourceEmission.Role.ORDINARY;
        private com.radiance.api.render.LocalSurface surface =
                com.radiance.api.render.LocalSurface.NONE;

        public Draw surface(com.radiance.api.render.LocalSurface value) {
            surface = java.util.Objects.requireNonNull(value);
            return this;
        }

        public void ownedBy(Object owner) {
            if (owner != null) sourceOwner = owner;
        }

        Draw source(Object owner) {
            ownedBy(owner);
            return this;
        }

        public void space(com.radiance.api.render.RenderSpace space) {
            this.space = space;
        }

        public void placed(com.radiance.api.render.RenderSpace.Placement placement) {
            space = placement.space();
            transform.set(new Matrix4f(placement.captureToLocal()).mul(transform));
            var local = new org.joml.Vector3f((float) originX, (float) originY, (float) originZ);
            placement.captureToLocal().transformDirection(local);
            x = placement.origin().x() + local.x;
            y = placement.origin().y() + local.y;
            z = placement.origin().z() + local.z;
        }

        private com.radiance.render.contract.DrawStateSnapshot drawState;
        private float[] particleColour;
        private double originX, originY, originZ;

        Draw particleColour(float r, float g, float b, float a) {
            particleColour = new float[] {r, g, b, a};
            return this;
        }

        Draw origin(double x, double y, double z) {
            originX = x;
            originY = y;
            originZ = z;
            return this;
        }

        Draw capturedBy(VertexConsumer consumer) {
            captureConsumer = consumer;
            return this;
        }

        Draw withState(com.radiance.render.contract.DrawStateSnapshot state) {
            drawState = state;
            return this;
        }

        public void seal(StorageVertexConsumerProvider provider) {
            instanceDomain = provider.instanceDomain;
            proceduralSource = provider.proceduralSource();
            coordinates = provider.instanceCoordinates;
            role = provider.surfaceRole();
            if (captureConsumer != null) drawState = provider.drawState(captureConsumer);
            if (particleColour != null) {
                var s = drawState;
                drawState =
                        new com.radiance.render.contract.DrawStateSnapshot(
                                s.faces(),
                                s.lineWidth(),
                                s.red() * particleColour[0],
                                s.green() * particleColour[1],
                                s.blue() * particleColour[2],
                                s.alpha() * particleColour[3],
                                s.uvTransform());
            }
            captureConsumer = null;
        }

        public RenderType layer() {
            return entry.layer();
        }

        public boolean acceptsGroup(String group) {
            return PBRVertexConsumer.normalizeTextLayerName(entry.layer().name).equals(group);
        }

        private Draw(DrawPool pool) {
            this.pool = pool;
        }

        private Draw reset(Geometry entry, Matrix4fc transform, long owner, int ordinal) {
            this.entry = entry;
            this.transform.set(transform);
            this.owner = owner;
            this.ordinal = ordinal;
            return this;
        }

        private void clear() {
            entry = null;
            x = y = z = originX = originY = originZ = 0;
            mask = drawCount = coordinates = 0;
            reflect = unchanged = false;
            explicitHistory = submittedHistory = 0;
            captureConsumer = null;
            sourceOwner = instanceDomain = null;
            space = null;
            proceduralSource = null;
            role = com.radiance.render.contract.SourceEmission.Role.ORDINARY;
            surface = com.radiance.api.render.LocalSurface.NONE;
            drawState = null;
            particleColour = null;
        }

        public void retainForPublication() {
            if (pool != null) publications++;
        }

        public void releaseFromPublication() {
            if (pool == null || Thread.currentThread() != pool.thread) return;
            // A retired publication can still be read by this frame's handoff and rest checks.
            if (--publications == 0 && !frameOwned) pool.release(this);
        }

        public void locate(double x, double y, double z, int mask, boolean reflect, int drawCount) {
            this.x = x + originX;
            this.y = y + originY;
            this.z = z + originZ;
            this.mask = mask;
            this.reflect = reflect;
            this.drawCount = drawCount;
        }

        public void submit(com.radiance.api.render.LocalModelBatch batch) {
            var snapshot =
                    com.radiance.adapter.vanilla.VanillaMaterialAdapter.sourceColour(
                            entry.layer(),
                            drawState == null
                                    ? MaterialFaces.captureSnapshot(entry.layer())
                                    : drawState);
            int faces = snapshot.faces();
            int type =
                    MaterialFaces.encode(
                            Constants.GeometryTypes.getGeometryType(entry.layer(), reflect)
                                    .getValue(),
                            faces);
            type =
                    com.radiance.render.contract.SourceEmission.encode(
                            type,
                            com.radiance.adapter.vanilla.VanillaEmissionAdapter.policy(
                                            entry.layer(), role, false)
                                    .bits());
            long key = (entry.id() << 32) | Integer.toUnsignedLong(type);
            var definition = definition(entry);
            definition.textures().forEach(batch::texture);
            if (!definition.layers().isEmpty())
                snapshot = com.radiance.render.contract.DrawStateSnapshot.IDENTITY;
            long history =
                    explicitHistory != 0
                            ? explicitHistory
                            : historyIdentity(owner, drawCount, ordinal);
            if (sourceOwner instanceof SourceBindings.Owner source)
                history = source.radiance$bindings().history(instanceDomain, history);
            submittedHistory = history;
            unchanged =
                    batch.selectUnchanged(
                            history,
                            sourceOwner,
                            key,
                            type,
                            entry.texture(),
                            entry.mesh().drawState().vertexCount(),
                            x,
                            y,
                            z,
                            mask,
                            transform,
                            definition.group(),
                            snapshot,
                            space,
                            surface,
                            coordinates);
            if (unchanged) return;
            if (!definition.layers().isEmpty()) batch.layers(key, definition.layers());
            batch.source(sourceOwner);
            batch.add(
                    key,
                    history,
                    type,
                    entry.texture(),
                    entry.mesh().vertexBuffer(),
                    entry.mesh().drawState().vertexCount(),
                    x,
                    y,
                    z,
                    mask,
                    transform,
                    definition.group(),
                    snapshot,
                    space,
                    surface,
                    coordinates);
        }
    }

    /** Submits every persistent draw of one entity submission with a single native call. */
    public static void submitAll(List<Draw> draws) {
        if (draws.isEmpty()) return;
        boolean routes = RenderRoutes.active();
        try (var requests =
                        RenderAuditBridge.enabled() || routes ? new DrawingAudit.Tickets() : null;
                Batch batch = new Batch(draws.size())) {
            Set<StorageVertexConsumerProvider.ProceduralSource> seen = null;
            boolean particles = false;
            boolean persistent = false;
            for (Draw draw : draws) {
                draw.submit(batch);
                if (requests != null) {
                    var source = draw.proceduralSource;
                    if (source != null) {
                        if (seen == null) seen = new HashSet<>();
                        if (seen.add(source))
                            requests.add(
                                    source.family(),
                                    source.producer(),
                                    source.direct() ? "DIRECT" : "CAPTURE",
                                    "WORLD");
                    } else if (draw.particleColour != null) {
                        particles = true;
                    } else {
                        persistent = true;
                    }
                }
            }
            if (particles) requests.add("PARTICLE", "RigidModelCapture", "DIRECT", "WORLD");
            if (persistent) requests.add("PERSISTENT", "RigidModelCapture", "DIRECT", "WORLD");
            batch.submit(requests);
            if (routes)
                for (Draw draw : draws) {
                    String family =
                            draw.sourceOwner
                                            instanceof
                                            net.minecraft.world.level.block.entity.BlockEntity
                                    ? "BLOCK_ENTITY"
                                    : draw.particleColour != null
                                            ? "PARTICLE"
                                            : draw.sourceOwner
                                                            instanceof
                                                            net.minecraft.world.entity.item
                                                                    .ItemEntity
                                                    ? "ITEM"
                                                    : "ENTITY_OR_LOCAL_MODEL";
                    String source =
                            draw.sourceOwner == null
                                    ? "local-resource"
                                    : draw.sourceOwner.getClass().getName();
                    var ticket =
                            com.radiance.api.render.RenderRoutes.request(
                                    family, source, "DIRECT_LOCAL_RESOURCE", "WORLD");
                    if (ticket != null) {
                        ticket.submitted(
                                com.radiance.api.render.PersistentInstances.known(
                                                draw.submittedHistory)
                                        ? "native.scene.instances / resident"
                                        : "native.scene.instances / transient");
                        ticket.close();
                    }
                }
        }
    }

    /** Vanilla convenience name; all production work is in the public platform builder. */
    public static final class Batch extends com.radiance.api.render.LocalModelBatch {
        Batch(int capacity) {
            super(capacity);
        }

        @Override
        protected void submit(DrawingAudit.Tickets requests) {
            super.submit(requests);
        }
    }
}
