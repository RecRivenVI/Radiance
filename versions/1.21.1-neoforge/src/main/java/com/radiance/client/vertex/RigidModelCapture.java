package com.radiance.client.vertex;

import com.mojang.blaze3d.vertex.*;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.api.audit.DrawingAudit;
import com.radiance.api.audit.RenderAuditBridge;
import com.radiance.api.render.RasterPreviewScope;
import com.radiance.api.render.RenderRoutes;
import com.radiance.client.constant.Constants;
import com.radiance.client.proxy.vulkan.TextureProxy;
import com.radiance.client.render.MaterialFaces;
import com.radiance.render.contract.TextureHandle;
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
    private static final LocalGeometryCache.Index<RecipeKey, Entry<RecipeKey>> CACHE =
            LocalGeometryCache.WORLD.index(RigidModelCapture::retire);
    private static final IdentityHashMap<Object, Entry<RecipeKey>> RECENT = new IdentityHashMap<>();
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
            java.nio.ByteBuffer vertices,
            List<com.radiance.api.render.LocalModelBatch.LayerBinding> layers,
            Set<TextureHandle> textures) {}

    // Values hold buffers and texture leases, never their weak geometry key.
    private static final Map<Geometry, Definition> DEFINITIONS = new WeakHashMap<>();

    private static Definition definition(Geometry geometry) {
        return DEFINITIONS.computeIfAbsent(
                geometry,
                entry -> {
                    var bindings = entry.bindings();
                    Set<TextureHandle> textures = new LinkedHashSet<>();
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
                            entry.mesh().vertexBuffer(),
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
        LocalGeometryCache.WORLD.beginFrame();
        PartModelCapture.beginFrame(currentLevel, seenReload);
        BakedModelTakeover.beginFrame(frame);
        ParticleQuadTakeover.beginFrame(frame);
        LocalMeshTakeover.beginFrame();
    }

    private static void retire(Entry<RecipeKey> entry) {
        RECENT.remove(entry.recipe.model, entry);
        entry.close();
    }

    public static void invalidate() {
        com.radiance.api.render.PersistentInstances.invalidate();
        CACHE.clear();
        RECENT.clear();
        DEFINITIONS.clear();
        level = null;
        PartModelCapture.invalidate();
        PaintingModelCapture.invalidate();
        BakedModelTakeover.invalidate();
        ParticleQuadTakeover.invalidate();
        LocalMeshTakeover.invalidate();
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
        var recent = RECENT.get(model);
        if (recent != null && recent.layer != pbr.rigidLayer) recent = null;
        Recorder recorder = new Recorder(pbr, pose, recent == null ? null : recent.recipe.quads);
        render.accept(recorder);
        if (recorder.fallback) return;
        List<Quad> recipe = recorder.recipe();
        if (recipe.isEmpty()) return;
        TextureHandle texture = TextureProxy.TASKS.owner(pbr.rigidTexture());
        if (texture == null) {
            recorder.flush();
            return;
        }
        // A nested callback can evict the recent version. The recipe stays valid, but
        // resolve its key again before using any native vertex memory.
        var key =
                recent != null && recipe == recent.recipe.quads && recent.texture.equals(texture)
                        ? recent.recipe
                        : new RecipeKey(model, pbr.rigidLayer, texture, recipe);
        var found = CACHE.get(key);
        if (found == null) {
            long required = (long) recipe.size() * 4 * 128;
            if (LocalGeometryCache.WORLD.fits(required)) {
                found = CACHE.admit(key, new Entry<>(key, null, null), required);
            }
            if (found == null) {
                recorder.flush();
                return;
            }
        }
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

    interface Recipe {
        RenderType layer();

        TextureHandle texture();

        int quadCount();

        void emit(VertexConsumer output, PoseStack.Pose pose);
    }

    private record RecipeKey(
            Object model, RenderType layer, TextureHandle texture, List<Quad> quads, int hash)
            implements Recipe {
        @Override
        public int quadCount() {
            return quads.size();
        }

        @Override
        public void emit(VertexConsumer output, PoseStack.Pose pose) {
            for (Quad quad : quads) quad.emit(output, pose);
        }

        RecipeKey(Object model, RenderType layer, TextureHandle texture, List<Quad> quads) {
            this(model, layer, texture, List.copyOf(quads), hash(model, layer, texture, quads));
        }

        private static int hash(
                Object model, RenderType layer, TextureHandle texture, List<Quad> quads) {
            int code = 31 * System.identityHashCode(model) + System.identityHashCode(layer);
            code = 31 * code + texture.hashCode();
            for (var q : quads) {
                code = 31 * code + Arrays.hashCode(q.vertices);
                code = 31 * code + Arrays.hashCode(q.color);
                code = 31 * code + q.overlay;
            }
            return code;
        }

        @Override
        public int hashCode() {
            return hash;
        }

        @Override
        public boolean equals(Object other) {
            return other == this
                    || other instanceof RecipeKey key
                            && key.model == model
                            && key.layer == layer
                            && texture.equals(key.texture)
                            && same(quads, key.quads);
        }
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
        private static final int[] UNUSED_LIGHT = new int[4];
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
                boolean existing) {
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
                    com.radiance.api.render.RasterPreviewScope.active()
                            ? lights.clone()
                            : new int[4];
            this.overlay = overlay;
            this.existing = existing;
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
            if (!com.radiance.api.render.RasterPreviewScope.active()) lights = UNUSED_LIGHT;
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
                quads.add(new Quad(q, brightness, r, g, b, a, lights, overlay, existing));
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

        TextureHandle texture();

        MeshData mesh();

        default List<Binding> bindings() {
            return List.of();
        }

        default List<TextureHandle> textures() {
            return List.of(texture());
        }
    }

    /** A held publication with incomplete residency must replay all of its bindings together. */
    public static final class PublicationLease implements AutoCloseable {
        private final List<FrozenGeometry> copies = new ArrayList<>();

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

        public TextureHandle texture() {
            return source.texture();
        }

        public MeshData mesh() {
            return mesh;
        }

        public List<Binding> bindings() {
            return bindings;
        }

        public List<TextureHandle> textures() {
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
            var copied = new IdentityHashMap<Geometry, FrozenGeometry>();
            for (var draw : draws) draw.entry = freeze(draw.entry, copied, lease);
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
            Geometry geometry, List<Binding> bindings, Set<TextureHandle> owners) {
        if (bindings.isEmpty()) owners.addAll(geometry.textures());
        else for (var binding : bindings) owners.addAll(binding.geometry.textures());
    }

    static final class Entry<R extends Recipe> implements AutoCloseable, Geometry {
        final long id = nextResourceId();
        final R recipe;
        final RenderType layer;
        final TextureHandle texture;
        final TextureHandle glintTexture;
        final ByteBufferBuilder allocator;
        final MeshData mesh;

        Entry(R recipe, RenderType glint, TextureHandle glintTexture) {
            this.recipe = recipe;
            layer = recipe.layer();
            texture = recipe.texture();
            this.glintTexture = glintTexture;
            allocator = new ByteBufferBuilder(Math.multiplyExact(recipe.quadCount(), 4 * 128));
            try {
                PBRVertexConsumer consumer = new PBRVertexConsumer(allocator, layer);
                VertexConsumer target =
                        glint == null ? consumer : new PBRVertexConsumer.GLint(consumer, glint);
                recipe.emit(target, new PoseStack().last());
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

        public TextureHandle texture() {
            return texture;
        }

        public List<TextureHandle> textures() {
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
                            drawState == null ? MaterialFaces.drawState(entry.layer()) : drawState);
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
            // Keep the GPU history identity even when no retained placement can pay for itself.
            boolean stream =
                    particleColour != null
                            || sourceOwner instanceof net.minecraft.world.entity.Entity entity
                                    && com.radiance.api.render.EntityResidentTracker.moving(entity);
            submittedHistory = stream ? 0 : history;
            unchanged =
                    !stream
                            && batch.selectUnchanged(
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
            if (!stream) batch.source(sourceOwner);
            batch.add(
                    key,
                    history,
                    type,
                    entry.texture(),
                    definition.vertices(),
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
                                draw.resident()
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
