package com.radiance.api.render;

import com.mojang.blaze3d.vertex.ByteBufferBuilder;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.mojang.blaze3d.vertex.VertexFormat;
import com.radiance.render.contract.TextureHandle;
import it.unimi.dsi.fastutil.longs.Long2ObjectMap;
import java.util.ArrayList;
import java.util.List;
import java.util.SortedSet;
import java.util.function.IntFunction;
import net.minecraft.client.Camera;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.ShaderInstance;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderDispatcher;
import net.minecraft.client.renderer.chunk.SectionRenderDispatcher;
import net.minecraft.client.renderer.culling.Frustum;
import net.minecraft.core.BlockPos;
import net.minecraft.server.level.BlockDestructionProgress;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.level.block.entity.BlockEntity;

/** Typed dispatch at the actual producer seams; no source names or optional class probes. */
public final class SourceHooks {
    private static final java.util.Set<String> OWNERSHIP_CONFLICTS =
            java.util.Collections.synchronizedSet(new java.util.HashSet<>());

    private SourceHooks() {}

    @FunctionalInterface
    private interface BlockEntities {
        void draw(
                ClientLevel level,
                Camera camera,
                BlockEntityRenderDispatcher dispatcher,
                Long2ObjectMap<SortedSet<BlockDestructionProgress>> breaking,
                float tick);
    }

    /** One publication covers every capability of a participant, in registration order. */
    static final class Dispatch {
        final List<SourceIntegration> all;
        private final SourceIntegration.World[] worlds;
        private final SourceIntegration.Spatial[] spatial;
        private final SourceIntegration.Geometry[] geometry;
        private final SourceIntegration.Raster[] raster;
        private final SourceIntegration.Textures[] textures;
        private final BlockEntities[] blockEntities;

        Dispatch(List<SourceIntegration> sources) {
            all = List.copyOf(sources);
            worlds = select(SourceIntegration.World.class, SourceIntegration.World[]::new);
            spatial = select(SourceIntegration.Spatial.class, SourceIntegration.Spatial[]::new);
            geometry = select(SourceIntegration.Geometry.class, SourceIntegration.Geometry[]::new);
            raster = select(SourceIntegration.Raster.class, SourceIntegration.Raster[]::new);
            textures = select(SourceIntegration.Textures.class, SourceIntegration.Textures[]::new);
            var blocks = new ArrayList<BlockEntities>();
            for (var source : all) {
                if (source instanceof SourceIntegration.Spatial space)
                    blocks.add(space::blockEntities);
                else if (source instanceof SourceIntegration.World world)
                    blocks.add((l, c, d, breaking, t) -> world.blockEntities(l, c, d, t));
            }
            blockEntities = blocks.toArray(BlockEntities[]::new);
        }

        private <T extends SourceIntegration> T[] select(Class<T> type, IntFunction<T[]> allocate) {
            return all.stream().filter(type::isInstance).map(type::cast).toArray(allocate);
        }
    }

    public static boolean independentLivingLayer(Class<?> layer) {
        for (var geometry : RenderPlatform.dispatch().geometry)
            if (geometry.independentLivingLayer(layer)) return true;
        return false;
    }

    public static boolean sectionLayer(
            net.minecraft.world.level.block.state.BlockState state, RenderType layer) {
        for (var geometry : RenderPlatform.dispatch().geometry)
            if (!geometry.sectionLayer(state, layer)) return false;
        return true;
    }

    public static void blockEntityChanged(BlockEntity entity) {
        for (var world : RenderPlatform.dispatch().worlds) world.blockEntityChanged(entity);
    }

    public static SourceIntegration.Geometry.Overlay orderedOverlay(RenderType layer) {
        for (var geometry : RenderPlatform.dispatch().geometry) {
            var mode = geometry.orderedOverlay(layer);
            if (mode != SourceIntegration.Geometry.Overlay.NONE) return mode;
        }
        return SourceIntegration.Geometry.Overlay.NONE;
    }

    public static boolean supportsWorldProgram(String program) {
        for (var geometry : RenderPlatform.dispatch().geometry)
            if (geometry.supportsWorldProgram(program)) return true;
        return false;
    }

    public static boolean retainOffscreenLayer(RenderType layer) {
        for (var geometry : RenderPlatform.dispatch().geometry)
            if (geometry.retainOffscreenLayer(layer)) return true;
        return false;
    }

    public static void frameStarted() {
        BlockEntityPublications.beginFrame();
        for (var w : RenderPlatform.dispatch().worlds) w.frameStarted();
    }

    public static void update(ClientLevel l, Camera c, float t) {
        for (var w : RenderPlatform.dispatch().worlds) w.update(l, c, t);
        BlockEntityPublications.reconcileRemovals();
    }

    public static SourceIntegration.Frame begin(SourceIntegration.FrameInput input) {
        var worlds = RenderPlatform.dispatch().worlds;
        if (worlds.length == 0) return SourceIntegration.Frame.EMPTY;
        SourceIntegration.Frame single = null;
        ArrayList<SourceIntegration.Frame> multiple = null;
        for (var w : worlds) {
            var frame = w.begin(input);
            if (!frame.active()) continue;
            if (single == null) single = frame;
            else {
                if (multiple == null) {
                    multiple = new ArrayList<>(worlds.length);
                    multiple.add(single);
                }
                multiple.add(frame);
            }
        }
        if (single == null) return SourceIntegration.Frame.EMPTY;
        if (multiple == null) return single;
        var frames = multiple;
        return new SourceIntegration.Frame() {
            public boolean active() {
                return true;
            }

            public void afterEntities() {
                for (var f : frames) f.afterEntities();
            }

            public void beforeCrumbling(Long2ObjectMap<SortedSet<BlockDestructionProgress>> p) {
                for (var f : frames) f.beforeCrumbling(p);
            }
        };
    }

    public static float imagingDistance(float distance) {
        for (var world : RenderPlatform.dispatch().worlds) {
            float requested = world.imagingDistance(distance);
            if (Float.isFinite(requested)) distance = Math.max(distance, requested);
        }
        return distance;
    }

    public static void blocks(ClientLevel l, float t) {
        for (var w : RenderPlatform.dispatch().worlds) w.blocks(l, t);
    }

    public static void blockEntitiesWithCrumbling(
            ClientLevel l,
            Camera c,
            BlockEntityRenderDispatcher d,
            Long2ObjectMap<SortedSet<BlockDestructionProgress>> breakingProgressions,
            float t) {
        for (var emit : RenderPlatform.dispatch().blockEntities)
            emit.draw(l, c, d, breakingProgressions, t);
        BlockEntityPublications.endSections();
        BlockEntityPublications.endFrame();
    }

    public static Object blockSource(BlockEntity entity) {
        for (var spatial : RenderPlatform.dispatch().spatial) {
            Object identity = spatial.blockSource(entity);
            if (identity != null) return identity;
        }
        return null;
    }

    public static void worldEffects(
            Camera c,
            net.minecraft.client.renderer.GameRenderer r,
            org.joml.Matrix4f m,
            org.joml.Matrix4f p) {
        for (var w : RenderPlatform.dispatch().worlds) w.worldEffects(c, r, m, p);
    }

    public static void debug(ClientLevel l, Camera c, float t) {
        for (var w : RenderPlatform.dispatch().worlds) w.debug(l, c, t);
    }

    public static void prepare(ClientLevel l, Camera c, Frustum f, boolean p) {
        for (var w : RenderPlatform.dispatch().worlds) w.prepare(l, c, f, p);
    }

    public static String entityOwner(ClientLevel l, Entity e) {
        if (e == null) return null;
        String owner = null;
        for (var w : RenderPlatform.dispatch().worlds) {
            if (w.ownsEntity(l, e)) {
                if (owner == null) owner = w.id();
                else reportOwnershipConflict("entity", e.getClass().getName(), owner, w.id());
            }
        }
        return owner;
    }

    public static boolean ownsEntity(ClientLevel l, Entity e) {
        return entityOwner(l, e) != null;
    }

    public static String blockEntityOwner(ClientLevel l, BlockEntity e) {
        if (e == null) return null;
        String owner = null;
        for (var w : RenderPlatform.dispatch().worlds) {
            if (w.ownsBlockEntity(l, e)) {
                if (owner == null) owner = w.id();
                else reportOwnershipConflict("block_entity", e.getClass().getName(), owner, w.id());
            }
        }
        return owner;
    }

    public static boolean ownsBlockEntity(ClientLevel l, BlockEntity e) {
        return blockEntityOwner(l, e) != null;
    }

    private static void reportOwnershipConflict(
            String kind, String subjectClass, String primaryOwner, String rivalOwner) {
        String key = kind + '|' + subjectClass + '|' + primaryOwner + '|' + rivalOwner;
        if (OWNERSHIP_CONFLICTS.size() < 128 && OWNERSHIP_CONFLICTS.add(key)) {
            com.radiance.client.RadianceClient.LOGGER.warn(
                    "Ownership conflict on {} [{}]: keeping sole publisher {} and rejecting duplicate claim from {}",
                    kind,
                    subjectClass,
                    primaryOwner,
                    rivalOwner);
        }
    }

    public static SourceIntegration.EntityTransform entityTransform(
            Entity e, float t, double x, double y, double z) {
        for (var w : RenderPlatform.dispatch().spatial) {
            var p = w.entityTransform(e, t, x, y, z);
            if (p != null) return p;
        }
        return null;
    }

    public static SourceIntegration.BlockTransform blockTransform(
            ClientLevel l, BlockPos p, float t) {
        for (var w : RenderPlatform.dispatch().spatial) {
            var transform = w.blockTransform(l, p, t);
            if (transform != null) return transform;
        }
        return null;
    }

    public static SourceIntegration.Outline outline(ClientLevel l, Camera c, BlockPos p, float t) {
        for (var w : RenderPlatform.dispatch().spatial) {
            var result = w.outline(l, c, p, t);
            if (result != null) return result;
        }
        return null;
    }

    public static boolean sectionChanged(SectionRenderDispatcher.RenderSection section) {
        invalidateSectionShape(section.getOrigin());
        for (var w : RenderPlatform.dispatch().spatial) if (w.sectionChanged(section)) return true;
        return false;
    }

    /** Shape dependencies also change where no RenderSection currently owns geometry. */
    public static void invalidateSectionShape(BlockPos position) {
        var worlds = RenderPlatform.dispatch().worlds;
        if (worlds.length == 0) return;
        BlockPos origin =
                new BlockPos(
                        (position.getX() >> 4) << 4,
                        (position.getY() >> 4) << 4,
                        (position.getZ() >> 4) << 4);
        for (var w : worlds) w.sectionInvalidated(origin);
    }

    public static boolean isExternal(SectionRenderDispatcher.RenderSection section) {
        for (var w : RenderPlatform.dispatch().spatial) if (w.isExternal(section)) return true;
        return false;
    }

    public static boolean isActiveSubLevel(
            ClientLevel primary, net.minecraft.world.level.Level candidate) {
        if (primary == null || candidate == null || candidate == primary) return false;
        for (var w : RenderPlatform.dispatch().spatial)
            if (w.isActiveSubLevel(primary, candidate)) return true;
        return false;
    }

    public static void nearSectionEmpty(int slot, int x, int y, int z) {
        for (var w : RenderPlatform.dispatch().spatial) w.nearSectionEmpty(slot, x, y, z);
    }

    public static VertexConsumer bulkConsumer(VertexConsumer c, boolean pathTraced) {
        for (var g : RenderPlatform.dispatch().geometry) c = g.bulkConsumer(c, pathTraced);
        return c;
    }

    public static VertexConsumer quadConsumer(ByteBufferBuilder allocator, RenderType layer) {
        for (var g : RenderPlatform.dispatch().geometry) {
            var c = g.quadConsumer(allocator, layer);
            if (c != null) return c;
        }
        return null;
    }

    public static boolean cameraRelative(RenderType layer) {
        for (var g : RenderPlatform.dispatch().geometry) if (g.cameraRelative(layer)) return true;
        return false;
    }

    public static int cameraRelativeIdentity(Object owner) {
        for (var g : RenderPlatform.dispatch().geometry) {
            var value = g.cameraRelativeIdentity(owner);
            if (value != null) return value;
        }
        return System.identityHashCode(owner);
    }

    public static boolean prioritySurface(RenderType layer) {
        for (var g : RenderPlatform.dispatch().geometry) if (g.prioritySurface(layer)) return true;
        return false;
    }

    public static boolean supportsColourState(RenderType layer) {
        for (var g : RenderPlatform.dispatch().geometry)
            if (g.supportsColourState(layer)) return true;
        return false;
    }

    public static boolean skipState(Object state) {
        for (var r : RenderPlatform.dispatch().raster) if (r.skipState(state)) return true;
        return false;
    }

    public static boolean supportsStaticState(RenderType layer) {
        for (var raster : RenderPlatform.dispatch().raster)
            if (!raster.supportsStaticState(layer)) return false;
        return true;
    }

    public static org.joml.Quaternionf nameOrientation(
            Entity entity, float partial, org.joml.Quaternionf camera) {
        var result = camera;
        for (var spatial : RenderPlatform.dispatch().spatial)
            result = spatial.nameOrientation(entity, partial, result);
        return result;
    }

    public static boolean validateDraw(
            ShaderInstance shader,
            VertexFormat format,
            VertexFormat.Mode mode,
            int vertices,
            int indices) {
        try {
            for (var raster : RenderPlatform.dispatch().raster)
                raster.validateDraw(shader, format, mode, vertices, indices);
            return true;
        } catch (UnsupportedDraw refusal) {
            com.radiance.client.render.RenderCaptureContract.reportDiscard(
                    "source raster", refusal.getMessage());
            return false;
        }
    }

    public static int lightmap() {
        for (var r : RenderPlatform.dispatch().raster) {
            int result = r.lightmap();
            if (result >= 0) return result;
        }
        return -1;
    }

    public static boolean compilingOffscreenSection() {
        for (var r : RenderPlatform.dispatch().raster)
            if (r.compilingOffscreenSection()) return true;
        return false;
    }

    public static void atlas(TextureHandle o, int w, int h) {
        for (var t : RenderPlatform.dispatch().textures) t.atlas(o, w, h);
    }

    public static void textureUpload(
            TextureHandle o,
            int level,
            long address,
            int sourceWidth,
            int sourceHeight,
            int channels,
            int skipX,
            int skipY,
            int x,
            int y,
            int w,
            int h) {
        for (var t : RenderPlatform.dispatch().textures)
            t.upload(
                    o,
                    level,
                    address,
                    sourceWidth,
                    sourceHeight,
                    channels,
                    skipX,
                    skipY,
                    x,
                    y,
                    w,
                    h);
    }
}
