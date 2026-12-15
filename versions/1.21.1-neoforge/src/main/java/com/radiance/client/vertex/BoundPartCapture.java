package com.radiance.client.vertex;

import com.mojang.blaze3d.vertex.*;
import com.radiance.adapter.vanilla.VanillaEmissionAdapter;
import com.radiance.adapter.vanilla.VanillaMaterialAdapter;
import com.radiance.client.proxy.vulkan.TextureProxy;
import com.radiance.client.render.MaterialFaces;
import com.radiance.render.contract.*;
import com.radiance.render.contract.TextureHandle;
import it.unimi.dsi.fastutil.Hash;
import it.unimi.dsi.fastutil.objects.Object2ObjectLinkedOpenCustomHashMap;
import java.util.*;
import net.minecraft.client.model.geom.ModelPart;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.SpriteCoordinateExpander;
import net.minecraft.client.renderer.texture.TextureAtlasSprite;

/** Bind same-part layers before world-space vertices exist. Native composes each resource once. */
public final class BoundPartCapture {
    public record Part(ModelPart part, PoseStack.Pose pose, int color) {}

    public interface PoseCopy {
        void radiance$copyFrom(PoseStack.Pose source);
    }

    // A draw copies its transform before the capture closes. Never lend this storage to
    // a nested renderer or keep model, material or entity references between invocations.
    static final class Scratch {
        private static final ThreadLocal<Scratch> NEXT = new ThreadLocal<>();
        private static final int LIMIT = 128;
        private final Object2ObjectLinkedOpenCustomHashMap<Part, List<Input>> groups =
                new Object2ObjectLinkedOpenCustomHashMap<>(6, PART_POSES);
        private final ArrayList<PoseStack.Pose> poses = new ArrayList<>(8);
        private int used;

        static Scratch borrow() {
            var scratch = NEXT.get();
            if (scratch == null) return new Scratch();
            NEXT.set(null);
            return scratch;
        }

        Part snapshot(ModelPart part, PoseStack.Pose pose, int color) {
            PoseStack.Pose saved;
            if (used == poses.size()) {
                saved = pose.copy();
                poses.add(saved);
            } else {
                saved = poses.get(used);
                if ((Object) saved instanceof PoseCopy target) target.radiance$copyFrom(pose);
                else saved = pose.copy();
            }
            ++used;
            return new Part(part, saved, color);
        }

        void release() {
            if (poses.size() > LIMIT) return;
            groups.clear();
            used = 0;
            NEXT.set(this);
        }
    }

    // Layers can differ in tint and still share a draw. Geometry and pose must agree.
    static final Hash.Strategy<Part> PART_POSES =
            new Hash.Strategy<>() {
                @Override
                public int hashCode(Part key) {
                    // Most parts have only one pose. Compare matrices only on a shared part.
                    return key == null ? 0 : key.part().hashCode();
                }

                @Override
                public boolean equals(Part a, Part b) {
                    return a == b
                            || (a != null
                                    && b != null
                                    && a.part().equals(b.part())
                                    && a.pose().pose().equals(b.pose().pose()));
                }
            };

    private record Input(
            Part part,
            RenderType layer,
            VertexConsumer consumer,
            int light,
            int overlay,
            PBRMaterialContext.State context,
            DrawStateSnapshot state,
            LayerInput binding) {}

    private record LayerInput(
            RenderType layer,
            TextureHandle texture,
            TextureAtlasSprite sprite,
            SurfaceMaterial.MaterialPolicy policy,
            RenderType glint,
            TextureHandle glintTexture,
            PBRMaterialContext.State context,
            int type,
            DrawStateSnapshot ordinary,
            DrawStateSnapshot uniform) {}

    private record Key(List<RigidModelCapture.Binding> bindings) {}

    private static final LocalGeometryCache.Index<Key, Resource> RESOURCES =
            LocalGeometryCache.WORLD.index(resource -> {});
    private static long frame;

    static void invalidate() {
        SourceBindings.invalidateResources();
        RESOURCES.clear();
    }

    static void beginFrame(long value) {
        frame = value;
    }

    private static final class Resource implements RigidModelCapture.Geometry {
        final long id = RigidModelCapture.nextResourceId();
        final Key key;
        final RigidModelCapture.Geometry base;
        final long bytes;

        Resource(Key key) {
            this.key = key;
            base = key.bindings.getFirst().geometry();
            bytes = key.bindings.size() * 128L;
        }

        public long id() {
            return id;
        }

        public RenderType layer() {
            return base.layer();
        }

        public TextureHandle texture() {
            return base.texture();
        }

        public MeshData mesh() {
            return base.mesh();
        }

        public List<RigidModelCapture.Binding> bindings() {
            return key.bindings;
        }
    }

    private final StorageVertexConsumerProvider owner;
    final Scratch scratch = Scratch.borrow();
    private RenderType lastSampleLayer;
    private VertexConsumer lastSampleLeaf;
    private RenderType lastSampleGlint;
    private TextureHandle lastSampleGlintTexture;
    private PBRMaterialContext.State lastSampleContext;
    private DrawStateSnapshot lastSampleState;
    private LayerInput lastSampleBinding;

    private BoundPartCapture(StorageVertexConsumerProvider owner) {
        this.owner = owner;
    }

    private net.minecraft.client.renderer.entity.LivingEntityRenderer<?, ?> renderer;
    private Object currentModel;

    // A Pre listener may replace the checked model. Let its original consumer write vertices.
    boolean acceptsModel() {
        if (renderer == null) return true;
        var model = renderer.getModel();
        if (currentModel == model) return true;
        if (!com.radiance.mixin_related.SourceCompatibility.producer(model.getClass()))
            return false;
        currentModel = model;
        return true;
    }

    public static void collect(
            StorageVertexConsumerProvider owner,
            net.minecraft.client.renderer.entity.LivingEntityRenderer<?, ?> renderer,
            Runnable render) {
        var previous = owner.collecting;
        if (previous != null) previous.flush();
        var parts = new BoundPartCapture(owner);
        parts.renderer = renderer;
        owner.collecting = parts;
        try {
            render.run();
            parts.submit();
        } finally {
            owner.collecting = previous;
            parts.scratch.release();
        }
    }

    void add(Part part, RenderType layer, VertexConsumer consumer, int light, int overlay) {
        light = VanillaMaterialAdapter.lightmap(light);
        var context = PBRMaterialContext.snapshot();
        DrawStateSnapshot state;
        if (layer == lastSampleLayer
                && lastSampleState != null
                && context.equals(lastSampleContext)) {
            state = lastSampleState;
        } else {
            state = owner.captureDrawState(layer);
        }
        var binding = sample(layer, consumer, context, state);
        var input = new Input(part, layer, consumer, light, overlay, context, state, binding);
        scratch.groups.merge(part, List.of(input), BoundPartCapture::appendLayer);
    }

    static <T> List<T> appendLayer(List<T> layers, List<T> next) {
        if (layers.size() == 1) {
            var pair = new ArrayList<T>(2);
            pair.add(layers.getFirst());
            layers = pair;
        }
        layers.add(next.getFirst());
        return layers;
    }

    private record Descriptor(
            PartModelCapture.Snapshot snapshot,
            RenderType layer,
            TextureHandle texture,
            TextureAtlasSprite sprite,
            SurfaceMaterial.MaterialPolicy policy,
            int light,
            int overlay,
            int color,
            RenderType glint,
            TextureHandle glintTexture,
            PBRMaterialContext.State context,
            int type,
            DrawStateSnapshot colour) {
        RigidModelCapture.Binding build() {
            try (var material = context.open()) {
                var geometry =
                        PartModelCapture.localVersion(
                                snapshot,
                                layer,
                                texture,
                                sprite,
                                policy,
                                light,
                                overlay,
                                color,
                                glint,
                                glintTexture);
                return geometry == null
                        ? null
                        : new RigidModelCapture.Binding(geometry, type, colour);
            }
        }
    }

    private LayerInput sample(
            RenderType layer,
            VertexConsumer consumer,
            PBRMaterialContext.State context,
            DrawStateSnapshot state) {
        if (!owner.declaredPartsEnabled) return null;
        VertexConsumer leaf = consumer;
        TextureAtlasSprite sprite = null;
        if (leaf.getClass() == SpriteCoordinateExpander.class
                && leaf instanceof PartModelCapture.SpriteAccess expanded) {
            sprite = expanded.radiance$sprite();
            leaf = expanded.radiance$delegate();
        }
        RenderType glint = null;
        TextureHandle glintTexture = null;
        if (leaf instanceof PBRVertexConsumer.GLint decorated) {
            glint = decorated.sourceLayer();
            glintTexture = decorated.textureOwner();
            leaf = decorated.delegate();
        }
        if (glint != null && glintTexture == null || leaf.getClass() != PBRVertexConsumer.class)
            return null;
        if (layer == lastSampleLayer
                && leaf == lastSampleLeaf
                && glint == lastSampleGlint
                && glintTexture == lastSampleGlintTexture
                && lastSampleBinding != null
                && context.equals(lastSampleContext)) {
            if (sprite == lastSampleBinding.sprite) return lastSampleBinding;
            var reused =
                    new LayerInput(
                            lastSampleBinding.layer,
                            lastSampleBinding.texture,
                            sprite,
                            lastSampleBinding.policy,
                            glint,
                            glintTexture,
                            context,
                            lastSampleBinding.type,
                            lastSampleBinding.ordinary,
                            lastSampleBinding.uniform);
            lastSampleBinding = reused;
            return reused;
        }
        var pbr = (PBRVertexConsumer) leaf;
        var texture = TextureProxy.TASKS.owner(pbr.rigidTexture());
        if (texture == null || !state.uvTransform().finite()) return null;
        int type =
                MaterialFaces.encode(
                        com.radiance.client.constant.Constants.GeometryTypes.getGeometryType(
                                        layer, true)
                                .getValue(),
                        state.faces());
        type =
                SourceEmission.encode(
                        type,
                        VanillaEmissionAdapter.policy(layer, owner.surfaceRole(), false).bits());
        if (owner.surfaceRole() == SourceEmission.Role.SURFACE_LAYER_OWNER
                && VanillaMaterialAdapter.supportsSurfaceLayers(layer))
            type |= RenderAbi.SOURCE_SURFACE_LAYER_BIT;
        var created =
                new LayerInput(
                        VanillaMaterialAdapter.localGeometryLayer(layer),
                        texture,
                        sprite,
                        pbr.rigidPolicy(),
                        glint,
                        glintTexture,
                        context,
                        type,
                        VanillaMaterialAdapter.sourceColour(layer, state),
                        VanillaMaterialAdapter.sourceColour(layer, state.withoutUvTransform()));
        lastSampleLayer = layer;
        lastSampleLeaf = leaf;
        lastSampleGlint = glint;
        lastSampleGlintTexture = glintTexture;
        lastSampleContext = context;
        lastSampleState = state;
        lastSampleBinding = created;
        return created;
    }

    private Descriptor describe(Input input, boolean uniform, PartModelCapture.Snapshot snapshot) {
        if (input.binding == null || !RigidModelCapture.compatiblePose(input.part.pose()))
            return null;
        var b = input.binding;
        return new Descriptor(
                snapshot,
                b.layer,
                b.texture,
                b.sprite,
                b.policy,
                uniform ? 0 : input.light,
                uniform
                        ? net.minecraft.client.renderer.texture.OverlayTexture.NO_OVERLAY
                        : input.overlay,
                uniform ? -1 : input.part.color(),
                b.glint,
                b.glintTexture,
                b.context,
                b.type,
                uniform ? b.uniform : b.ordinary);
    }

    private static boolean unchanged(
            Descriptor d, Input input, boolean uniform, PartModelCapture.Snapshot snapshot) {
        var b = input.binding;
        return b != null
                && d.snapshot == snapshot
                && d.layer == b.layer
                && d.texture.equals(b.texture)
                && d.sprite == b.sprite
                && d.policy.equals(b.policy)
                && d.glint == b.glint
                && java.util.Objects.equals(d.glintTexture, b.glintTexture)
                && d.context.equals(b.context)
                && d.type == b.type
                && d.light == (uniform ? 0 : input.light)
                && d.overlay
                        == (uniform
                                ? net.minecraft.client.renderer.texture.OverlayTexture.NO_OVERLAY
                                : input.overlay)
                && d.color == (uniform ? -1 : input.part.color())
                && d.colour.equals(uniform ? b.uniform : b.ordinary)
                && RigidModelCapture.compatiblePose(input.part.pose());
    }

    public void submit() {
        groups:
        for (var group : scratch.groups.values()) {
            var first = group.getFirst();
            var access = (PartModelCapture.SourceAccess) (Object) first.part.part();
            if (!access.radiance$declaredPart()) {
                group.forEach(BoundPartCapture::emit);
                continue;
            }
            var source = PartModelCapture.localSource(first.part.part(), access.radiance$cubes());
            if (source == null) {
                group.forEach(BoundPartCapture::emit);
                continue;
            }
            var identity =
                    source.identity(VanillaMaterialAdapter.localGeometryLayer(first.layer), frame);
            var occurrences = owner.partState().occurrences;
            int occurrence = occurrences.getOrDefault(identity, 0);
            if (identity == null || occurrence >= 32) {
                group.forEach(BoundPartCapture::emit);
                continue;
            }
            occurrences.put(identity, occurrence + 1);
            long history =
                    PartModelCapture.historyIdentity(owner.rigidInstance, identity.id, occurrence)
                            | owner.partHistoryDomain;
            boolean uniform = true;
            for (int i = 1; i < group.size(); i++) {
                var input = group.get(i);
                if (input.light != first.light
                        || input.overlay != first.overlay
                        || input.part.color() != first.part.color()
                        || !input.state.uvTransform().equals(first.state.uvTransform())) {
                    uniform = false;
                    break;
                }
            }
            SourceBindings.Slot slot =
                    owner.sourceOwner instanceof SourceBindings.Owner sourceOwner
                            ? sourceOwner.radiance$bindings().slot(history, frame)
                            : null;
            Resource resource = null;
            if (slot != null
                    && slot.recipe instanceof Resource cached
                    && RESOURCES.peek(cached.key) == cached) resource = cached;
            if (resource != null) {
                if (!(slot.signature instanceof List<?> previous)
                        || previous.size() != group.size()) resource = null;
                else
                    for (int i = 0; i < group.size(); i++)
                        if (!(previous.get(i) instanceof Descriptor d)
                                || !unchanged(d, group.get(i), uniform, source.snapshot)) {
                            resource = null;
                            break;
                        }
            }
            if (resource != null) {
                // A cached binding can outlive one of its base meshes under budget pressure.
                for (int index = 0; index < resource.key.bindings.size(); index++) {
                    var binding = resource.key.bindings.get(index);
                    if (!PartModelCapture.touch(binding.geometry())) {
                        resource = null;
                        break;
                    }
                }
                if (resource != null) RESOURCES.get(resource.key);
            }
            if (resource == null) {
                var signature = new ArrayList<Descriptor>(group.size());
                for (var input : group) {
                    var descriptor = describe(input, uniform, source.snapshot);
                    if (descriptor == null) {
                        group.forEach(BoundPartCapture::emit);
                        continue groups;
                    }
                    signature.add(descriptor);
                }
                var bindings = new ArrayList<RigidModelCapture.Binding>(signature.size());
                for (var descriptor : signature) {
                    var binding = descriptor.build();
                    if (binding == null) {
                        group.forEach(BoundPartCapture::emit);
                        continue groups;
                    }
                    bindings.add(binding);
                }
                var key = new Key(List.copyOf(bindings));
                resource = RESOURCES.get(key);
                if (resource == null) {
                    var candidate = new Resource(key);
                    resource = RESOURCES.admit(key, candidate, candidate.bytes);
                    if (resource == null) {
                        group.forEach(BoundPartCapture::emit);
                        continue groups;
                    }
                }
                if (slot != null) {
                    slot.signature = List.copyOf(signature);
                    slot.recipe = resource;
                }
                com.radiance.api.audit.RenderAuditBridge.counter(
                        "SOURCE", "BINDING_PREPARED", 1, "");
            } else
                com.radiance.api.audit.RenderAuditBridge.counter("SOURCE", "BINDING_REUSED", 1, "");
            var active = resource.key.bindings;
            var draw =
                    RigidModelCapture.draw(resource, first.part.pose().pose(), history)
                            .withState(active.getFirst().state());
            if (uniform)
                draw.surface(
                        slot == null
                                ? com.radiance.api.render.LocalSurface.uniform(
                                        first.light,
                                        first.overlay,
                                        first.part.color(),
                                        first.state.uvTransform())
                                : slot.uniformSurface(
                                        first.light,
                                        first.overlay,
                                        first.part.color(),
                                        first.state.uvTransform()));
            owner.addRigidDraw(draw);
        }
    }

    public void flush() {
        submit();
        scratch.groups.clear();
        scratch.used = 0;
    }

    private static void emit(Input input) {
        try (var materialScope = input.context.open()) {
            var access = (PartModelCapture.SourceAccess) (Object) input.part.part();
            var source = PartModelCapture.localSource(input.part.part(), access.radiance$cubes());
            var snapshot =
                    source == null
                            ? PartModelCapture.Snapshot.read(access.radiance$cubes())
                            : source.snapshot;
            if (snapshot != null)
                snapshot.emit(
                        input.consumer,
                        input.part.pose(),
                        input.light,
                        input.overlay,
                        input.part.color());
            else
                for (var cube : access.radiance$cubes())
                    cube.compile(
                            input.part.pose(),
                            input.consumer,
                            input.light,
                            input.overlay,
                            input.part.color());
        }
    }
}
