package com.radiance.client.vertex;

import com.mojang.blaze3d.vertex.PoseStack;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.api.render.RasterPreviewScope;
import com.radiance.client.proxy.vulkan.TextureProxy;
import com.radiance.render.contract.TextureHandle;
import it.unimi.dsi.fastutil.objects.Reference2ObjectLinkedOpenHashMap;
import java.util.*;
import net.minecraft.client.Minecraft;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.block.model.BakedQuad;
import net.minecraft.client.resources.model.BakedModel;
import net.minecraft.client.resources.model.SimpleBakedModel;
import net.minecraft.core.Direction;
import net.minecraft.util.Mth;
import net.minecraft.util.RandomSource;
import net.minecraft.world.item.ItemStack;

/** Source adapter for the fixed quad lists owned by a vanilla baked-model resource epoch. */
public final class BakedModelTakeover {
    public interface OverrideSource {
        BakedModel radiance$overrideModel();
    }

    private static final Reference2ObjectLinkedOpenHashMap<BakedModel, Source> SOURCES =
            new Reference2ObjectLinkedOpenHashMap<>();
    private static volatile Set<BakedModel> publishedModels =
            Collections.newSetFromMap(new IdentityHashMap<>());
    private static volatile boolean resourcesChanged;
    private static final Map<BakedModel, Boolean> DECLARED =
            Collections.synchronizedMap(new WeakHashMap<>());
    private static final LocalGeometryCache.Index<VersionKey, RigidModelCapture.Entry<VersionKey>>
            VERSIONS = LocalGeometryCache.WORLD.index(RigidModelCapture.Entry::close);
    private static final int CAPACITY = 512;
    private static final long BYTE_CAPACITY = 32L * 1024 * 1024;
    private static final Tint UNTINTED_REQUEST = quad -> -1;
    private static long frame, sourceBytes, registrations, builds, draws, declines;

    private BakedModelTakeover() {}

    static void beginFrame(long value) {
        if (resourcesChanged) {
            invalidate();
            resourcesChanged = false;
        }
        frame = value;
        while (!SOURCES.isEmpty()
                && frame - SOURCES.get(SOURCES.firstKey()).used > LocalGeometryCache.MAX_IDLE)
            sourceBytes -= SOURCES.removeFirst().bytes;
    }

    static void invalidate() {
        VERSIONS.clear();
        SOURCES.clear();
        sourceBytes = 0;
    }

    public static boolean sourceCompatible() {
        return com.radiance.mixin_related.SourceCompatibility.compatible(
                com.radiance.mixin_related.SourceCompatibility.Source.BAKED);
    }

    public static long[] counters() {
        return new long[] {registrations, builds, draws, declines, VERSIONS.bytes(), sourceBytes};
    }

    /** ModelManager calls this after the actual NeoForge bake-result callbacks have completed. */
    public static void publishModels(Collection<BakedModel> models) {
        var next = Collections.newSetFromMap(new IdentityHashMap<BakedModel, Boolean>());
        var pending = new ArrayDeque<>(models);
        while (!pending.isEmpty()) {
            var model = pending.removeFirst();
            if (!DECLARED.containsKey(model) || !next.add(model)) continue;
            for (var override : model.getOverrides().getOverrides()) {
                var child = ((OverrideSource) override).radiance$overrideModel();
                if (child != null) pending.addLast(child);
            }
        }
        publishedModels = next;
        // Pending draws may still own Java vertex pointers. Retire local storage only at
        // the next frame boundary, after their synchronous JNI copy has finished.
        resourcesChanged = true;
    }

    /** Producer contract: the standard JSON baker owns this model until the next publication. */
    public static void declareBakedResource(BakedModel model) {
        if (model != null && model.getClass() == SimpleBakedModel.class)
            DECLARED.put(model, Boolean.TRUE);
    }

    static boolean owns(BakedModel model) {
        return publishedModels.contains(model);
    }

    public static boolean declared(BakedModel model) {
        return owns(model) && sourceCompatible();
    }

    public static boolean item(
            BakedModel model,
            ItemStack item,
            int overlay,
            PoseStack.Pose pose,
            VertexConsumer consumer) {
        Tint tint =
                item.isEmpty()
                        ? UNTINTED_REQUEST
                        : quad ->
                                quad.isTinted()
                                        ? Minecraft.getInstance()
                                                .getItemColors()
                                                .getColor(item, quad.getTintIndex())
                                        : -1;
        return submit(model, pose, consumer, overlay, true, tint, 1, 1, 1);
    }

    public static boolean block(
            BakedModel model,
            float red,
            float green,
            float blue,
            int overlay,
            PoseStack.Pose pose,
            VertexConsumer consumer) {
        return submit(
                model,
                pose,
                consumer,
                overlay,
                false,
                UNTINTED_REQUEST,
                Mth.clamp(red, 0, 1),
                Mth.clamp(green, 0, 1),
                Mth.clamp(blue, 0, 1));
    }

    @FunctionalInterface
    interface Tint {
        int colour(BakedQuad quad);
    }

    static final class Source {
        final List<BakedQuad> quads;
        final List<Integer> untinted;
        final boolean hasTintedQuads;
        final long bytes;
        long used;

        Source(BakedModel model, long remainingBytes) {
            var result = new ArrayList<BakedQuad>();
            var random = RandomSource.create(42);
            for (Direction direction : Direction.values()) {
                random.setSeed(42);
                append(result, model.getQuads(null, direction, random), remainingBytes);
            }
            random.setSeed(42);
            append(result, model.getQuads(null, null, random), remainingBytes);
            if (result.stream()
                    .anyMatch(q -> q.getClass() != BakedQuad.class || q.getVertices().length != 32))
                throw new UnsupportedSource();
            // A model resource is published as an immutable snapshot. This source has no
            // per-frame geometry callback; model reload publishes a new epoch instead.
            quads =
                    result.stream()
                            .map(
                                    q ->
                                            new BakedQuad(
                                                    q.getVertices().clone(),
                                                    q.getTintIndex(),
                                                    q.getDirection(),
                                                    q.getSprite(),
                                                    q.isShade(),
                                                    q.hasAmbientOcclusion()))
                            .toList();
            boolean tinted = false;
            for (var q : quads) {
                if (q.isTinted()) {
                    tinted = true;
                    break;
                }
            }
            hasTintedQuads = tinted;
            untinted = Collections.nCopies(quads.size(), -1);
            bytes = (long) quads.size() * 256;
        }

        // Only the concrete world and glint consumers run here. Published vertices already
        // belong to this source. Colour versions differ in material, never in geometry.
        void emit(Appearance a, VertexConsumer target, PoseStack.Pose pose) {
            float[] brightness = {1, 1, 1, 1};
            int[] lights = new int[4];
            int i = 0;
            for (var q : quads) {
                int colour = a.tints.get(i++);
                float r = a.existing ? ((colour >> 16) & 255) / 255f : q.isTinted() ? a.red : 1;
                float g = a.existing ? ((colour >> 8) & 255) / 255f : q.isTinted() ? a.green : 1;
                float b = a.existing ? (colour & 255) / 255f : q.isTinted() ? a.blue : 1;
                float alpha = a.existing ? (colour >>> 24) / 255f : 1;
                target.putBulkData(
                        pose, q, brightness, r, g, b, alpha, lights, a.overlay, a.existing);
            }
        }

        private static void append(List<BakedQuad> target, List<BakedQuad> quads, long remaining) {
            long count = (long) target.size() + quads.size();
            if (count > BYTE_CAPACITY / 512 || count * 256 > remaining)
                throw new UnsupportedSource();
            target.addAll(quads);
        }
    }

    record Appearance(
            int overlay,
            boolean existing,
            float red,
            float green,
            float blue,
            List<Integer> tints) {}

    private record VersionKey(
            Source source,
            Appearance appearance,
            RenderType layer,
            TextureHandle texture,
            RenderType glint,
            TextureHandle glintTexture,
            PBRMaterialContext.State material)
            implements RigidModelCapture.Recipe {
        @Override
        public int quadCount() {
            return source.quads.size();
        }

        @Override
        public void emit(VertexConsumer output, PoseStack.Pose pose) {
            source.emit(appearance, output, pose);
        }
    }

    private static boolean submit(
            BakedModel model,
            PoseStack.Pose pose,
            VertexConsumer consumer,
            int overlay,
            boolean existing,
            Tint tint,
            float red,
            float green,
            float blue) {
        VertexConsumer output = consumer;
        RenderType glint = null;
        TextureHandle glintTexture = null;
        if (consumer instanceof PBRVertexConsumer.GLint decorated) {
            if (decorated.getClass() != PBRVertexConsumer.GLint.class) return false;
            glint = decorated.sourceLayer();
            glintTexture = decorated.textureOwner();
            consumer = decorated.delegate();
        }
        if (glint != null && glintTexture == null) return false;
        if (!RigidModelCapture.ENABLED
                || !declared(model)
                || consumer.getClass() != PBRVertexConsumer.class
                || RasterPreviewScope.active()
                || !RigidModelCapture.compatiblePose(pose)) return false;
        var pbr = (PBRVertexConsumer) consumer;
        var owner = pbr.rigidOwner;
        if (owner == null
                || !(owner.takeoverItemFrame
                        || owner.declaredPartsEnabled
                        || existing && owner.rigidBakedEnabled())
                || !(existing ? pbr.declaredModelEligible() : pbr.rigidEligible())
                || owner.rigidOrdinal >= 1024) return false;
        var texture = TextureProxy.TASKS.owner(pbr.rigidTexture());
        if (texture == null) return false;
        Source source = SOURCES.getAndMoveToLast(model);
        if (source == null) {
            if (SOURCES.size() >= CAPACITY) {
                ++declines;
                return false;
            }
            try {
                source = new Source(model, BYTE_CAPACITY - sourceBytes);
            } catch (UnsupportedSource unsupported) {
                ++declines;
                return false;
            }
            SOURCES.put(model, source);
            sourceBytes += source.bytes;
            ++registrations;
        }
        source.used = frame;
        if (source.quads.isEmpty()) return true;
        List<Integer> tints;
        if (tint == UNTINTED_REQUEST || !source.hasTintedQuads) {
            tints = source.untinted;
        } else {
            // Preserve the count and order of callbacks supplied by item sources.
            var colours = new ArrayList<Integer>(source.quads.size());
            for (var quad : source.quads) colours.add(tint.colour(quad));
            tints = List.copyOf(colours);
        }
        var appearance = new Appearance(overlay, existing, red, green, blue, tints);
        var key =
                new VersionKey(
                        source,
                        appearance,
                        pbr.rigidLayer,
                        texture,
                        glint,
                        glintTexture,
                        PBRMaterialContext.snapshot());
        var found = VERSIONS.get(key);
        if (found == null) {
            long required = (long) source.quads.size() * 4 * 128;
            if (!LocalGeometryCache.WORLD.fits(required)) {
                key.emit(output, pose);
                ++declines;
                return true;
            }
            var geometry = new RigidModelCapture.Entry<>(key, glint, glintTexture);
            found = VERSIONS.admit(key, geometry, required);
            if (found == null) {
                key.emit(output, pose);
                ++declines;
                return true;
            }
            ++builds;
        }
        owner.addRigidDraw(
                RigidModelCapture.draw(
                                found, pose.pose(), owner.rigidInstance, owner.rigidOrdinal++)
                        .capturedBy(pbr));
        ++draws;
        return true;
    }

    private static final class UnsupportedSource extends IllegalArgumentException {}
}
