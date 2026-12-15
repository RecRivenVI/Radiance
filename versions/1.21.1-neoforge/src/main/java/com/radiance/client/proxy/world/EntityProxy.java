package com.radiance.client.proxy.world;

import static com.mojang.blaze3d.vertex.VertexFormat.Mode.DEBUG_LINES;
import static com.mojang.blaze3d.vertex.VertexFormat.Mode.DEBUG_LINE_STRIP;
import static com.mojang.blaze3d.vertex.VertexFormat.Mode.LINES;
import static com.mojang.blaze3d.vertex.VertexFormat.Mode.LINE_STRIP;
import static com.mojang.blaze3d.vertex.VertexFormat.Mode.QUADS;
import static com.mojang.blaze3d.vertex.VertexFormat.Mode.TRIANGLES;
import static com.mojang.blaze3d.vertex.VertexFormat.Mode.TRIANGLE_STRIP;
import static com.radiance.client.world.EntitySubmissionBuffers.filledAddress;
import static org.lwjgl.system.MemoryUtil.memAddress;

import com.mojang.blaze3d.vertex.BufferBuilder;
import com.mojang.blaze3d.vertex.ByteBufferBuilder;
import com.mojang.blaze3d.vertex.MeshData;
import com.mojang.blaze3d.vertex.PoseStack;
import com.mojang.blaze3d.vertex.SheetedDecalTextureGenerator;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.mojang.blaze3d.vertex.VertexMultiConsumer;
import com.radiance.adapter.vanilla.VanillaBlockReplacement;
import com.radiance.adapter.vanilla.VanillaParticleMaterials;
import com.radiance.api.audit.RenderAuditBridge;
import com.radiance.api.render.BlockEntityPublications;
import com.radiance.api.render.EntityResidentTracker;
import com.radiance.api.render.SourceHooks;
import com.radiance.client.constant.Constants;
import com.radiance.client.constant.Constants.RayTracingFlags;
import com.radiance.client.proxy.vulkan.BufferProxy;
import com.radiance.client.util.ARGB;
import com.radiance.client.vertex.PBRMaterialContext;
import com.radiance.client.vertex.PBRVertexConsumer;
import com.radiance.client.vertex.StorageOutlineVertexConsumerProvider;
import com.radiance.client.vertex.StorageRoutingBufferSource;
import com.radiance.client.vertex.StorageVertexConsumerProvider;
import com.radiance.client.world.EntitySubmissionBuffers;
import com.radiance.mixin_related.extensions.vulkan_render_integration.IHeldItemRendererExt;
import com.radiance.mixin_related.extensions.vulkan_render_integration.IParticleExt;
import com.radiance.mixin_related.extensions.vulkan_render_integration.IParticleManagerExt;
import com.radiance.mixins.vulkan_render_integration.accessor.LevelGeometryInvoker;
import com.radiance.render.contract.DrawStateSnapshot;
import com.radiance.render.contract.SurfaceMaterial;
import it.unimi.dsi.fastutil.longs.Long2ObjectMap;
import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Deque;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Queue;
import java.util.SortedSet;
import java.util.function.Function;
import java.util.stream.Stream;
import net.minecraft.CrashReport;
import net.minecraft.CrashReportCategory;
import net.minecraft.ReportedException;
import net.minecraft.Util;
import net.minecraft.client.Camera;
import net.minecraft.client.DeltaTracker;
import net.minecraft.client.Minecraft;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.particle.Particle;
import net.minecraft.client.particle.ParticleEngine;
import net.minecraft.client.particle.ParticleRenderType;
import net.minecraft.client.renderer.ItemInHandRenderer;
import net.minecraft.client.renderer.LevelRenderer;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.RenderBuffers;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.ViewArea;
import net.minecraft.client.renderer.block.BlockRenderDispatcher;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderDispatcher;
import net.minecraft.client.renderer.debug.DebugRenderer;
import net.minecraft.client.renderer.entity.EntityRenderDispatcher;
import net.minecraft.client.renderer.texture.TextureAtlas;
import net.minecraft.client.resources.model.ModelBakery;
import net.minecraft.core.BlockPos;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.server.level.BlockDestructionProgress;
import net.minecraft.util.CommonColors;
import net.minecraft.util.Mth;
import net.minecraft.util.RandomSource;
import net.minecraft.util.Tuple;
import net.minecraft.world.TickRateManager;
import net.minecraft.world.entity.Display;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.LivingEntity;
import net.minecraft.world.entity.projectile.FishingHook;
import net.minecraft.world.level.GameType;
import net.minecraft.world.level.biome.Biome;
import net.minecraft.world.level.block.entity.BlockEntity;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.border.WorldBorder;
import net.minecraft.world.level.levelgen.Heightmap;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.HitResult;
import net.minecraft.world.phys.Vec3;
import net.minecraft.world.phys.shapes.CollisionContext;
import net.neoforged.neoforge.client.ClientHooks;
import org.joml.Matrix4f;
import org.joml.Quaternionf;
import org.joml.Vector3dc;
import org.joml.Vector3f;
import org.lwjgl.system.MemoryUtil;

public class EntityProxy {
    private static final boolean DIRECT_ENTITY_INPUT_ENABLED =
            Boolean.parseBoolean(System.getProperty("radiance.directEntityInput", "true"));
    // Large sheets cost less when their quads share the existing dynamic material batches.
    private static final int PARTICLE_INSTANCE_SHEET_LIMIT =
            Integer.getInteger("radiance.particleInstanceSheetLimit", 512);

    private static final ThreadLocal<Integer> transformedBlockEntityRenderDepth =
            ThreadLocal.withInitial(() -> 0);
    private static final ThreadLocal<Integer> SUPPRESS_HOST_DISPATCHER_ROTATION =
            ThreadLocal.withInitial(() -> 0);
    private static final java.util.concurrent.atomic.AtomicLong SPATIAL_BER_CRUMBLING_SUBMITTED =
            new java.util.concurrent.atomic.AtomicLong();
    private static final java.util.concurrent.atomic.AtomicLong SPATIAL_BLOCK_CRUMBLING_SUBMITTED =
            new java.util.concurrent.atomic.AtomicLong();
    private static final ThreadLocal<StorageVertexConsumerProvider> debugLineCapture =
            new ThreadLocal<>();

    public static boolean isSuppressingHostDispatcherRotation() {
        return SUPPRESS_HOST_DISPATCHER_ROTATION.get() > 0;
    }

    public static int suspendHostDispatcherRotation() {
        int saved = SUPPRESS_HOST_DISPATCHER_ROTATION.get();
        if (saved != 0) SUPPRESS_HOST_DISPATCHER_ROTATION.set(0);
        return saved;
    }

    public static void restoreHostDispatcherRotation(int saved) {
        if (saved <= 0) SUPPRESS_HOST_DISPATCHER_ROTATION.remove();
        else SUPPRESS_HOST_DISPATCHER_ROTATION.set(saved);
    }

    public static long spatialBerCrumblingSubmitted() {
        return SPATIAL_BER_CRUMBLING_SUBMITTED.get();
    }

    public static long spatialBlockCrumblingSubmitted() {
        return SPATIAL_BLOCK_CRUMBLING_SUBMITTED.get();
    }

    public static boolean shouldEmitEntityOutline(
            boolean canDrawEntityOutlines,
            boolean glowing,
            boolean customOutline,
            RayTracingFlags priorityVisibility) {
        return canDrawEntityOutlines
                && (glowing || customOutline)
                && priorityVisibility != RayTracingFlags.PLAYER;
    }

    static float[] lineFrameFromBasis(Matrix4f basis) {
        if (basis == null) return null;
        float[] out = new float[9];
        float[] cols = {
            basis.m00(), basis.m01(), basis.m02(),
            basis.m10(), basis.m11(), basis.m12(),
            basis.m20(), basis.m21(), basis.m22()
        };
        for (int i = 0; i < 3; i++) {
            float x = cols[i * 3];
            float y = cols[i * 3 + 1];
            float z = cols[i * 3 + 2];
            if (!Float.isFinite(x) || !Float.isFinite(y) || !Float.isFinite(z)) return null;
            double len = Math.sqrt((double) x * x + (double) y * y + (double) z * z);
            if (!Double.isFinite(len) || len <= 1.0e-6D) return null;
            out[i * 3] = (float) (x / len);
            out[i * 3 + 1] = (float) (y / len);
            out[i * 3 + 2] = (float) (z / len);
        }
        return out;
    }

    private static int enterHostDispatcherRotationSuppression(boolean suppress) {
        if (!suppress) return -1;
        int saved = SUPPRESS_HOST_DISPATCHER_ROTATION.get();
        SUPPRESS_HOST_DISPATCHER_ROTATION.set(saved + 1);
        return saved;
    }

    /**
     * Line-extrusion frame for the entity currently being processed. Ordinary geometry leaves it
     * unset; rotated owners (Sable sub-levels) set their own orthonormal axes here.
     */
    private static final ThreadLocal<float[]> lineFrameCapture = new ThreadLocal<>();

    /** World-space thickness per unit of the vanilla {@code debugLineStrip(width)} value. */
    private static final float DEBUG_LINE_WORLD_SCALE = 0.0075F;

    /**
     * Fixed world-space equivalent of vanilla's ordinary {@code lines()/lineStrip()} width. Vanilla
     * treats an empty line width as 2.5 pixels at the reference window size. Radiance deliberately
     * keeps a physical world-space width instead of compensating for distance or window size, while
     * preserving that nominal 2.5-to-1 relationship.
     */
    private static final double DEFAULT_LINE_WIDTH_UNITS = 2.5D;

    private static final float DEFAULT_WORLD_LINE_WIDTH =
            (float) (DEFAULT_LINE_WIDTH_UNITS * DEBUG_LINE_WORLD_SCALE);

    /** Identity line-extrusion frame (axisX, axisY, axisZ) used when no rotated owner is set. */
    private static final float[] IDENTITY_LINE_FRAME = {
        1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F
    };

    /*
     * CUSTOM particles are allowed to render nested entities and to call endBatch() on the
     * source they obtain from RenderBuffers.  A stack keeps the outer capture alive across
     * such nested renders; a single ThreadLocal value used to lose the outer destination.
     */
    private static final ThreadLocal<Deque<StorageVertexConsumerProvider>> customParticleCapture =
            ThreadLocal.withInitial(ArrayDeque::new);

    public static MultiBufferSource postTextVertexConsumerProvider;
    private static final ResourceLocation SUN_TEXTURE =
            ResourceLocation.withDefaultNamespace("textures/environment/sun.png");
    private static final ResourceLocation MOON_PHASES_TEXTURE =
            ResourceLocation.withDefaultNamespace("textures/environment/moon_phases.png");
    private static final ResourceLocation WEATHER_RAIN_TEXTURE =
            ResourceLocation.withDefaultNamespace("textures/environment/rain.png");
    private static final ResourceLocation WEATHER_SNOW_TEXTURE =
            ResourceLocation.withDefaultNamespace("textures/environment/snow.png");
    private static final ResourceLocation WORLD_BORDER_TEXTURE =
            ResourceLocation.withDefaultNamespace("textures/misc/forcefield.png");
    private static final String WEATHER_DEFAULT_CONTENT = "/weather/default";
    private static final String WEATHER_RAIN_CONTENT = "/weather/rain";
    private static final String WEATHER_SNOW_CONTENT = "/weather/snow";
    private static final String PARTICLE_DEFAULT_CONTENT = "/particle/default";

    /**
     * Single content namespace for every ray-traced world debug/overlay line. All lines share one
     * capture, submission, native extrusion and TLAS path; the concrete source (entity hitbox,
     * block outline, chunk border, ...) is appended purely as a diagnostic tag.
     */
    private static final String WORLD_DEBUG_LINE_CONTENT = "radiance:debug/line";

    private static final String TEXT_DEFAULT_CONTENT = "/text/default";
    private static final String NAME_TAG_DEFAULT_CONTENT = "/name_tag/default";
    private static final String PRIORITY_OUTLINE_CONTENT = "radiance:priority/outline";
    private static final OutlinePaletteColor[] OUTLINE_PALETTE = {
        new OutlinePaletteColor(0x000000, "black"),
        new OutlinePaletteColor(0x0000AA, "dark_blue"),
        new OutlinePaletteColor(0x00AA00, "dark_green"),
        new OutlinePaletteColor(0x00AAAA, "dark_aqua"),
        new OutlinePaletteColor(0xAA0000, "dark_red"),
        new OutlinePaletteColor(0xAA00AA, "dark_purple"),
        new OutlinePaletteColor(0xFFAA00, "gold"),
        new OutlinePaletteColor(0xAAAAAA, "gray"),
        new OutlinePaletteColor(0x555555, "dark_gray"),
        new OutlinePaletteColor(0x5555FF, "blue"),
        new OutlinePaletteColor(0x55FF55, "green"),
        new OutlinePaletteColor(0x55FFFF, "aqua"),
        new OutlinePaletteColor(0xFF5555, "red"),
        new OutlinePaletteColor(0xFF55FF, "light_purple"),
        new OutlinePaletteColor(0xFFFF55, "yellow"),
        new OutlinePaletteColor(0xFFFFFF, "")
    };
    private static final int IDENTITY_TEXT_WORLD = 0x1f57a101;
    private static final int IDENTITY_TEXT_PRIORITY = 0x1f57a102;
    private static final int IDENTITY_NAME_TAG_PRIORITY = 0x1f57a203;
    private static final int IDENTITY_OUTLINE = 0x1f57a301;
    private static final float[] WEATHER_SIZE_X = new float[1024];
    private static final float[] WEATHER_SIZE_Z = new float[1024];

    static {
        for (int z = 0; z < 32; z++) {
            for (int x = 0; x < 32; x++) {
                float offsetX = x - 16;
                float offsetZ = z - 16;
                float length = Mth.sqrt(offsetX * offsetX + offsetZ * offsetZ);
                int index = z << 5 | x;
                if (length == 0.0F) {
                    WEATHER_SIZE_X[index] = 0.0F;
                    WEATHER_SIZE_Z[index] = 0.0F;
                } else {
                    WEATHER_SIZE_X[index] = -offsetZ / length;
                    WEATHER_SIZE_Z[index] = offsetX / length;
                }
            }
        }
    }

    public static void processWorldEntityRenderData(
            StorageVertexConsumerProvider storageVertexConsumerProvider,
            int hashCode,
            double entityPosX,
            double entityPosY,
            double entityPosZ,
            Constants.RayTracingFlags rayTracingFlag,
            boolean reflect,
            EntityRenderDataList entityRenderDataList) {
        processEntityRenderData(
                storageVertexConsumerProvider,
                hashCode,
                entityPosX,
                entityPosY,
                entityPosZ,
                rayTracingFlag.getValue(),
                0,
                -1,
                reflect,
                null,
                false,
                entityRenderDataList);
    }

    public static void processWorldEntityRenderData(
            StorageVertexConsumerProvider storageVertexConsumerProvider,
            int hashCode,
            double entityPosX,
            double entityPosY,
            double entityPosZ,
            Constants.RayTracingFlags rayTracingFlag,
            boolean reflect,
            String contentName,
            EntityRenderDataList entityRenderDataList) {
        processEntityRenderData(
                storageVertexConsumerProvider,
                hashCode,
                entityPosX,
                entityPosY,
                entityPosZ,
                rayTracingFlag.getValue(),
                0,
                -1,
                reflect,
                renderLayer -> contentName,
                false,
                entityRenderDataList);
    }

    private static void processEntityRenderData(
            StorageVertexConsumerProvider storageVertexConsumerProvider,
            int hashCode,
            double entityPosX,
            double entityPosY,
            double entityPosZ,
            int rayTracingFlag,
            int postRenderFlag,
            int prebuiltBLAS,
            boolean reflect,
            Function<RenderType, String> contentNameResolver,
            boolean post,
            EntityRenderDataList entityRenderDataList) {
        storageVertexConsumerProvider.endBatch();
        var layerBuffers = storageVertexConsumerProvider.getLayerBatches();
        if (layerBuffers.isEmpty()
                && !storageVertexConsumerProvider.hasCapturedRigidModels()
                && !(storageVertexConsumerProvider.sourceOwner instanceof BlockEntity)) return;
        var rigidDraws = storageVertexConsumerProvider.takeRigidModels();
        for (var draw : rigidDraws) {
            draw.seal(storageVertexConsumerProvider);
            draw.ownedBy(storageVertexConsumerProvider.sourceOwner);
            // A content identifier does not imply an offscreen consumer: particles carry one.
            // Retain the rigid path only when that resolver leaves its executable hit group intact.
            if (post
                    || prebuiltBLAS >= 0
                    || (contentNameResolver != null
                            && !draw.acceptsGroup(
                                    geometryGroupName(
                                            contentNameResolver.apply(draw.layer()),
                                            PBRVertexConsumer.normalizeTextLayerName(
                                                    draw.layer().name)))))
                throw new IllegalStateException("Rigid model reached a non-world consumer");
            draw.locate(
                    entityPosX, entityPosY, entityPosZ, rayTracingFlag, reflect, rigidDraws.size());
            if (storageVertexConsumerProvider.modelPlacement != null)
                draw.placed(storageVertexConsumerProvider.modelPlacement);
        }
        BlockEntity publicationSource =
                !post
                                && prebuiltBLAS < 0
                                && storageVertexConsumerProvider.sourceOwner
                                        instanceof BlockEntity source
                                && storageVertexConsumerProvider.surfaceRole()
                                        == com.radiance.render.contract.SourceEmission.Role.ORDINARY
                        ? source
                        : null;
        if (layerBuffers.isEmpty()) {
            if (publicationSource == null
                    || !BlockEntityPublications.capture(
                            publicationSource, storageVertexConsumerProvider, rigidDraws))
                entityRenderDataList.addRigidDraws(rigidDraws);
            return;
        }
        EntityRenderData body = null, waterMask = null;
        for (Map.Entry<RenderType, VertexConsumer> layerBuffer : layerBuffers) {
            RenderType layer = layerBuffer.getKey();
            // Vanilla's blob shadow and the dragon-ray depth prepass compensate for raster
            // limitations. Ray-traced visibility supplies the former, and the colored ray mesh
            // itself supplies depth/occlusion without a duplicate depth-only surface.
            if (layer.name.equals("entity_shadow") || layer.name.equals("dragon_rays_depth")) {
                continue;
            }
            if (layer.mode() != QUADS
                    && layer.mode() != TRIANGLES
                    && layer.mode() != TRIANGLE_STRIP
                    && layer.mode() != LINE_STRIP
                    && layer.mode() != LINES
                    && layer.mode() != DEBUG_LINE_STRIP
                    && layer.mode() != DEBUG_LINES) {
                continue;
            }
            MeshData buffer = null;

            VertexConsumer vertexConsumer = layerBuffer.getValue();
            var capturedState = storageVertexConsumerProvider.drawState(vertexConsumer);
            if (capturedState != null && !capturedState.finiteColour()) {
                com.radiance.client.render.RenderCaptureContract.reportDiscard(
                        "captured draw", "non-finite colour");
                continue;
            }
            if (vertexConsumer
                    instanceof com.radiance.client.vertex.CapturedLineVertexConsumer lines) {
                buffer = lines.build();
            } else if (vertexConsumer instanceof BufferBuilder bufferBuilder) {
                buffer = bufferBuilder.build();
            } else if (vertexConsumer instanceof PBRVertexConsumer pbrVertexConsumer) {
                buffer = pbrVertexConsumer.endNullable();
            }

            if (buffer == null) {
                continue;
            }

            String contentName =
                    contentNameResolver == null
                            ? ""
                            : Objects.requireNonNullElse(contentNameResolver.apply(layer), "");
            var captured =
                    new EntityRenderLayer(
                            layer,
                            buffer,
                            Constants.GeometryTypes.getGeometryType(
                                    layer,
                                    reflect
                                            || rayTracingFlag
                                                    == RayTracingFlags.PRIORITY_ONLY.getValue()),
                            contentName,
                            vertexConsumer
                                            instanceof
                                            com.radiance.client.vertex.CapturedLineVertexConsumer
                                                    line
                                    ? line.origin()
                                    : null,
                            capturedState,
                            storageVertexConsumerProvider.surfaceRole());
            if (captured.geometryType() == Constants.GeometryTypes.BOAT_WATER_MASK) {
                if (waterMask == null)
                    waterMask =
                            new EntityRenderData(
                                    hashCode,
                                    entityPosX,
                                    entityPosY,
                                    entityPosZ,
                                    RayTracingFlags.BOAT_WATER_MASK.getValue(),
                                    0,
                                    prebuiltBLAS,
                                    post);
                waterMask.add(captured);
            } else {
                if (body == null) {
                    body =
                            new EntityRenderData(
                                    hashCode,
                                    entityPosX,
                                    entityPosY,
                                    entityPosZ,
                                    rayTracingFlag,
                                    postRenderFlag,
                                    prebuiltBLAS,
                                    post);
                    body.procedural = storageVertexConsumerProvider.proceduralSource();
                    body.setLineFrame(lineFrameCapture.get());
                }
                body.add(captured);
            }
        }
        if (publicationSource != null
                && BlockEntityPublications.capture(
                        publicationSource,
                        storageVertexConsumerProvider,
                        rigidDraws,
                        body,
                        waterMask)) return;
        entityRenderDataList.addRigidDraws(rigidDraws);
        if (body != null) entityRenderDataList.add(body);
        if (waterMask != null) entityRenderDataList.add(waterMask);
    }

    private static final class EntityAuxiliaryLayers
            implements com.radiance.adapter.vanilla.VanillaEntityReplacement.NameOutput {
        private static final int IDENTITY_NAME_EVENT = 0x1f57a204;
        private final Entity owner;
        private final StorageVertexConsumerProvider body;
        private final boolean separateNames;
        private StorageVertexConsumerProvider cameraRelative,
                visibleName,
                discardedName,
                eventGeometry;

        EntityAuxiliaryLayers(
                Entity owner, StorageVertexConsumerProvider body, boolean separateNames) {
            this.owner = owner;
            this.body = body;
            this.separateNames = separateNames;
        }

        @Override
        public VertexConsumer getBuffer(RenderType layer) {
            if (SourceHooks.cameraRelative(layer)) return cameraRelative().getBuffer(layer);
            return body == null ? eventBuffer(layer) : body.getBuffer(layer);
        }

        @Override
        public MultiBufferSource eventBuffers() {
            // A listener can submit arbitrary live geometry in addition to changing the glyphs.
            return separateNames && body != null ? this::eventBuffer : this;
        }

        private VertexConsumer eventBuffer(RenderType layer) {
            if (SourceHooks.cameraRelative(layer)) return cameraRelative().getBuffer(layer);
            if (eventGeometry == null) eventGeometry = new StorageVertexConsumerProvider(16384);
            return eventGeometry.getBuffer(layer);
        }

        void failed() {
            if (visibleName != null) visibleName.close();
            if (cameraRelative != null) cameraRelative.close();
            if (eventGeometry != null) eventGeometry.close();
        }

        private StorageVertexConsumerProvider cameraRelative() {
            if (cameraRelative == null) cameraRelative = new StorageVertexConsumerProvider(16384);
            return cameraRelative;
        }

        private StorageVertexConsumerProvider visibleName() {
            if (visibleName == null) {
                visibleName =
                        new StorageVertexConsumerProvider(16384)
                                .procedural("WORLD_TEXT", net.minecraft.client.gui.Font.class)
                                .surfaceRole(
                                        com.radiance.render.contract.SourceEmission.Role.NAME_TAG);
                if (com.radiance.client.vertex.PartModelCapture.ENABLED) {
                    visibleName.sourceOwner = owner;
                    visibleName.declaredParts(
                            semanticIdentity(owner, IDENTITY_NAME_TAG_PRIORITY),
                            "vanilla-world-text");
                }
            }
            return visibleName;
        }

        private StorageVertexConsumerProvider discardedName() {
            if (discardedName == null) discardedName = new StorageVertexConsumerProvider(16384);
            return discardedName;
        }

        private VertexConsumer nameBuffer(RenderType layer) {
            // The priority compositor owns the final glyph ordering. The faint
            // see-through pass is discarded, while the normal glyph and background remain.
            if (!isTextBackgroundLayer(layer) && isTextSeeThroughLayer(layer))
                return discardedName().getBuffer(layer);
            return visibleName().getBuffer(layer);
        }

        int submit(
                Camera camera,
                double x,
                double y,
                double z,
                RayTracingFlags world,
                RayTracingFlags priority,
                List<StorageVertexConsumerProvider> storage,
                EntityRenderDataList data) {
            if (cameraRelative != null) {
                if (cameraRelative.hasBatches()) {
                    storage.add(cameraRelative);
                    var position = camera.getPosition();
                    processWorldEntityRenderData(
                            cameraRelative,
                            SourceHooks.cameraRelativeIdentity(owner),
                            position.x,
                            position.y,
                            position.z,
                            world,
                            true,
                            data);
                } else cameraRelative.close();
            }
            if (visibleName != null) {
                if (visibleName.hasBatches() || visibleName.hasCapturedRigidModels()) {
                    storage.add(visibleName);
                    processWorldEntityRenderData(
                            visibleName,
                            semanticIdentity(owner, IDENTITY_NAME_TAG_PRIORITY),
                            x,
                            y,
                            z,
                            priority,
                            true,
                            NAME_TAG_DEFAULT_CONTENT,
                            data);
                } else visibleName.close();
            }
            if (eventGeometry != null) {
                if (eventGeometry.hasBatches()) {
                    storage.add(eventGeometry);
                    processWorldEntityRenderData(
                            eventGeometry,
                            semanticIdentity(owner, IDENTITY_NAME_EVENT),
                            x,
                            y,
                            z,
                            world,
                            true,
                            data);
                } else eventGeometry.close();
            }
            return (cameraRelative == null ? 1 : 0)
                    + (visibleName == null ? 1 : 0)
                    + (discardedName == null ? 1 : 0);
        }

        void renderResidentName(EntityRenderDispatcher dispatcher, float partial, PoseStack pose) {
            var previous = postTextVertexConsumerProvider;
            try (var names = StorageRoutingBufferSource.ofConsumers(this::nameBuffer)) {
                postTextVertexConsumerProvider = names;
                com.radiance.adapter.vanilla.VanillaEntityReplacement.residentName(
                        dispatcher, owner, partial, pose, this);
            } catch (RuntimeException | Error failure) {
                failed();
                throw failure;
            } finally {
                postTextVertexConsumerProvider = previous;
                if (discardedName != null) discardedName.close();
            }
        }
    }

    public static void queueEntitiesBuild(
            Camera camera,
            List<Entity> renderedEntities,
            EntityRenderDispatcher entityRenderDispatcher,
            DeltaTracker tickCounter,
            boolean canDrawEntityOutlines) {
        Minecraft client = Minecraft.getInstance();
        TickRateManager tickManager = Objects.requireNonNull(client.level).tickRateManager();
        PoseStack reusablePose = new PoseStack();
        int reusedPoses = 0, skippedCaptureBuffers = 0;
        var hitboxes =
                entityRenderDispatcher.shouldRenderHitBoxes()
                        ? new WorldHitboxes(camera.getPosition())
                        : null;
        var residents =
                hitboxes == null && !com.radiance.api.render.RasterPreviewScope.active()
                        ? new EntityResidentTracker()
                        : null;

        List<StorageVertexConsumerProvider> entityStorageVertexConsumerProviders =
                new ArrayList<>();
        com.radiance.client.vertex.RigidModelCapture.beginFrame(client.level);
        EntityRenderDataList entityRenderDataList = new EntityRenderDataList();
        List<StorageVertexConsumerProvider> debugLineStorageVertexConsumerProviders =
                new ArrayList<>();
        EntityRenderDataList debugLineRenderDataList = new EntityRenderDataList();
        for (Entity entity : renderedEntities) {

            if (entity.tickCount == 0) {
                entity.xOld = entity.getX();
                entity.yOld = entity.getY();
                entity.zOld = entity.getZ();
            }

            net.minecraft.client.renderer.entity.EntityRenderer<?> renderer =
                    entityRenderDispatcher.getRenderer(entity);
            float tickDelta =
                    tickCounter.getGameTimeDeltaPartialTick(!tickManager.isEntityFrozen(entity));
            double entityPosX = Mth.lerp(tickDelta, entity.xOld, entity.getX());
            double entityPosY = Mth.lerp(tickDelta, entity.yOld, entity.getY());
            double entityPosZ = Mth.lerp(tickDelta, entity.zOld, entity.getZ());
            com.radiance.api.render.SourceIntegration.EntityTransform subLevelTransform =
                    SourceHooks.entityTransform(
                            entity, tickDelta, entityPosX, entityPosY, entityPosZ);
            var sourceDescription =
                    com.radiance.adapter.vanilla.VanillaLayerAdapter.describeSource(
                            entity, renderer);
            var residentInputs =
                    residents != null
                                    && subLevelTransform == null
                                    && entity != camera.getEntity()
                                    && !(client.hitResult
                                                    instanceof
                                                    net.minecraft.world.phys.EntityHitResult hit
                                            && hit.getEntity() == entity)
                                    && (!canDrawEntityOutlines
                                            || client.player == null
                                            || !client.shouldEntityAppearGlowing(entity)
                                                    && !entity.hasCustomOutlineRendering(
                                                            client.player))
                            ? residents.describe(
                                    client, entity, renderer, sourceDescription, tickDelta)
                            : null;
            boolean liveNames = residentInputs != null && residents.liveNames();
            if (residentInputs != null && residents.select(entity, residentInputs)) {
                if (liveNames) {
                    var auxiliary = new EntityAuxiliaryLayers(entity, null, true);
                    PoseStack pose;
                    if (reusablePose.clear()) {
                        reusablePose.setIdentity();
                        pose = reusablePose;
                        reusedPoses++;
                    } else pose = new PoseStack();
                    auxiliary.renderResidentName(entityRenderDispatcher, tickDelta, pose);
                    skippedCaptureBuffers +=
                            auxiliary.submit(
                                    camera,
                                    entityPosX,
                                    entityPosY,
                                    entityPosZ,
                                    RayTracingFlags.WORLD,
                                    RayTracingFlags.PRIORITY_ONLY,
                                    entityStorageVertexConsumerProviders,
                                    entityRenderDataList);
                }
                continue;
            }
            int rigidStart = entityRenderDataList.rigidDraws.size();
            int geometryStart = entityRenderDataList.size();

            StorageVertexConsumerProvider entityStorageVertexConsumerProvider =
                    new StorageVertexConsumerProvider(786432);
            entityStorageVertexConsumerProviders.add(entityStorageVertexConsumerProvider);
            entityStorageVertexConsumerProvider.sourceOwner = entity;
            // Same-surface coatings need the complete owner, including partial model layers.
            if (renderer instanceof net.minecraft.client.renderer.entity.LightningBoltRenderer)
                entityStorageVertexConsumerProvider.procedural("LIGHTNING", renderer.getClass());
            var sourceLayers = sourceDescription.layers();
            boolean surfaceLayers = sourceLayers.surfaceOwner();
            boolean eyeComposition = sourceLayers.eyeOwner();
            if (surfaceLayers)
                entityStorageVertexConsumerProvider.surfaceRole(
                        com.radiance.render.contract.SourceEmission.Role.SURFACE_LAYER_OWNER);
            if (!surfaceLayers && !eyeComposition)
                entityStorageVertexConsumerProvider.enableRigidModels(entity.getId());
            boolean sourceLayersEligible = sourceDescription.compatible();
            boolean unlitWorldInput =
                    !com.radiance.api.render.RasterPreviewScope.active()
                            && sourceLayersEligible
                            && !sourceDescription.hasIndependentLayers()
                            && com.radiance.mixin_related.SourceCompatibility.producer(
                                    renderer.getClass());
            if (sourceLayersEligible)
                entityStorageVertexConsumerProvider.enablePartModels(entity, renderer, false);
            entityStorageVertexConsumerProvider.takeoverItemFrame(
                    entity instanceof net.minecraft.world.entity.decoration.ItemFrame);

            var auxiliary =
                    new EntityAuxiliaryLayers(
                            entity, entityStorageVertexConsumerProvider, liveNames);
            MultiBufferSource baseVertexConsumerProvider = auxiliary;
            boolean cameraEntity = entity == camera.getEntity();
            boolean sleepingCameraEntity =
                    cameraEntity
                            && entity instanceof LivingEntity livingEntity
                            && livingEntity.isSleeping();
            RayTracingFlags entityWorldVisibility =
                    worldVisibilityFor(cameraEntity, camera.isDetached(), sleepingCameraEntity);
            RayTracingFlags entityPriorityOnlyVisibility =
                    priorityOnlyVisibilityFor(
                            cameraEntity, camera.isDetached(), sleepingCameraEntity);
            StorageVertexConsumerProvider outlineStorageVertexConsumerProvider = null;
            MultiBufferSource vertexConsumerProvider = baseVertexConsumerProvider;
            boolean customEntityOutline =
                    canDrawEntityOutlines
                            && client.player != null
                            && entity.hasCustomOutlineRendering(client.player);
            if (shouldEmitEntityOutline(
                    canDrawEntityOutlines,
                    client.shouldEntityAppearGlowing(entity),
                    customEntityOutline,
                    entityPriorityOnlyVisibility)) {
                outlineStorageVertexConsumerProvider =
                        new StorageVertexConsumerProvider(16384, 1.0F)
                                .surfaceRole(
                                        com.radiance.render.contract.SourceEmission.Role
                                                .PRIORITY_OUTLINE)
                                .lineSource(
                                        com.radiance.api.render.LineSources.DEBUG,
                                        com.radiance.render.contract.LineContract.WidthPolicy
                                                .DEBUG);
                StorageOutlineVertexConsumerProvider outlineVertexConsumerProvider =
                        new StorageOutlineVertexConsumerProvider(
                                baseVertexConsumerProvider, outlineStorageVertexConsumerProvider);
                int outlineColor = entity.getTeamColor();
                outlineVertexConsumerProvider.setColor(
                        ARGB.red(outlineColor),
                        ARGB.green(outlineColor),
                        ARGB.blue(outlineColor),
                        255);
                vertexConsumerProvider = outlineVertexConsumerProvider;
            }

            PoseStack matrixStack;
            if (unlitWorldInput && reusablePose.clear()) {
                // Qualified captures own their submitted matrices. A renderer
                // that leaves the stack unbalanced cannot pass it to the next source.
                reusablePose.setIdentity();
                matrixStack = reusablePose;
                reusedPoses++;
            } else matrixStack = new PoseStack();
            if (subLevelTransform != null) {
                entityStorageVertexConsumerProvider.modelPlacement = subLevelTransform.placement();
                entityStorageVertexConsumerProvider.lineSource(
                        subLevelTransform.lineSource(),
                        com.radiance.render.contract.LineContract.WidthPolicy.ORDINARY);
                entityPosX = subLevelTransform.position().x;
                entityPosY = subLevelTransform.position().y;
                entityPosZ = subLevelTransform.position().z;
                if (subLevelTransform.rotatesModel()) {
                    matrixStack.mulPose(subLevelTransform.orientation());
                }
            }
            // Lines captured from this entity follow the host's rendered frame so a Sable
            // sub-level does not make their square section roll about the line's own axis.
            // Contained entities rotate their model through {@code orientation}; tracking
            // entities are only repositioned by the host, so they keep the world-origin frame.
            float[] lineFrame =
                    subLevelTransform != null && subLevelTransform.rotatesModel()
                            ? lineFrameFromOrientation(subLevelTransform.orientation())
                            : null;
            int light =
                    unlitWorldInput && !liveNames
                            ? 0
                            : entityRenderDispatcher.getPackedLightCoords(entity, tickDelta);
            HitboxCapture debugLineStorage =
                    hitboxes == null
                            ? null
                            : subLevelTransform == null
                                            && entityWorldVisibility == RayTracingFlags.WORLD
                                    ? hitboxes.at(entity, entityPosX, entityPosY, entityPosZ)
                                    : new HitboxCapture(4096);
            if (debugLineStorage != null) {
                debugLineStorage.setOrigin(
                        camera.getPosition(), entityPosX, entityPosY, entityPosZ);
            }

            if (entity instanceof Display.TextDisplay) {
                // Text displays use two vanilla RenderType families. Normal glyphs remain
                // primary-visible world surfaces. See-through glyphs use a priority-only TLAS
                // instance: secondary/shadow rays still see the physical surface, while the
                // dedicated post-world pass supplies their deliberate global visibility.
                StorageVertexConsumerProvider worldTextStorageVertexConsumerProvider =
                        new StorageVertexConsumerProvider(786432)
                                .procedural("WORLD_TEXT", net.minecraft.client.gui.Font.class);
                StorageVertexConsumerProvider priorityTextStorageVertexConsumerProvider =
                        new StorageVertexConsumerProvider(786432)
                                .procedural("WORLD_TEXT", net.minecraft.client.gui.Font.class);
                if (com.radiance.client.vertex.PartModelCapture.ENABLED) {
                    for (var text :
                            java.util.List.of(
                                    worldTextStorageVertexConsumerProvider,
                                    priorityTextStorageVertexConsumerProvider)) {
                        text.sourceOwner = entity;
                        text.modelPlacement = entityStorageVertexConsumerProvider.modelPlacement;
                        text.declaredParts(entity.getId(), "vanilla-text-display");
                    }
                }
                StorageRoutingBufferSource textRoutingBufferSource =
                        StorageRoutingBufferSource.ofConsumers(
                                renderLayer ->
                                        isTextSeeThroughLayer(renderLayer)
                                                ? priorityTextStorageVertexConsumerProvider
                                                        .getBuffer(renderLayer)
                                                : worldTextStorageVertexConsumerProvider.getBuffer(
                                                        renderLayer));
                MultiBufferSource textVertexConsumerProvider = textRoutingBufferSource;
                if (outlineStorageVertexConsumerProvider != null) {
                    StorageOutlineVertexConsumerProvider textOutlineVertexConsumerProvider =
                            new StorageOutlineVertexConsumerProvider(
                                    textRoutingBufferSource, outlineStorageVertexConsumerProvider);
                    int outlineColor = entity.getTeamColor();
                    textOutlineVertexConsumerProvider.setColor(
                            ARGB.red(outlineColor),
                            ARGB.green(outlineColor),
                            ARGB.blue(outlineColor),
                            255);
                    textVertexConsumerProvider = textOutlineVertexConsumerProvider;
                }
                if (debugLineStorage != null) {
                    debugLineCapture.set(debugLineStorage);
                }
                try {
                    if (!customEntityOutline
                            && com.radiance.adapter.vanilla.VanillaEntityReplacement.eligible(
                                    entityRenderDispatcher,
                                    entity,
                                    entityStorageVertexConsumerProvider,
                                    entityStorageVertexConsumerProvider)) {
                        com.radiance.adapter.vanilla.VanillaEntityReplacement.render(
                                entityRenderDispatcher,
                                entity,
                                tickDelta,
                                matrixStack,
                                entityStorageVertexConsumerProvider,
                                textVertexConsumerProvider,
                                light);
                        com.radiance.adapter.vanilla.VanillaEntityAttachments.collect(
                                entityRenderDispatcher,
                                entity,
                                tickDelta,
                                matrixStack,
                                textVertexConsumerProvider);
                    } else {
                        int savedRotationSuppression =
                                enterHostDispatcherRotationSuppression(
                                        subLevelTransform != null
                                                && subLevelTransform.rotatesModel());
                        try {
                            renderEntityAtOrigin(
                                    entityRenderDispatcher,
                                    entity,
                                    tickDelta,
                                    matrixStack,
                                    textVertexConsumerProvider,
                                    light);
                        } finally {
                            if (savedRotationSuppression >= 0) {
                                restoreHostDispatcherRotation(savedRotationSuppression);
                            }
                        }
                    }
                } finally {
                    debugLineCapture.remove();
                }
                textRoutingBufferSource.close();
                if (worldTextStorageVertexConsumerProvider.hasBatches()) {
                    entityStorageVertexConsumerProviders.add(
                            worldTextStorageVertexConsumerProvider);
                    processWorldEntityRenderData(
                            worldTextStorageVertexConsumerProvider,
                            semanticIdentity(entity, IDENTITY_TEXT_WORLD),
                            entityPosX,
                            entityPosY,
                            entityPosZ,
                            entityWorldVisibility,
                            false,
                            TEXT_DEFAULT_CONTENT,
                            entityRenderDataList);
                } else {
                    worldTextStorageVertexConsumerProvider.close();
                }
                if (priorityTextStorageVertexConsumerProvider.hasBatches()) {
                    entityStorageVertexConsumerProviders.add(
                            priorityTextStorageVertexConsumerProvider);
                    processWorldEntityRenderData(
                            priorityTextStorageVertexConsumerProvider,
                            semanticIdentity(entity, IDENTITY_TEXT_PRIORITY),
                            entityPosX,
                            entityPosY,
                            entityPosZ,
                            entityPriorityOnlyVisibility,
                            true,
                            TEXT_DEFAULT_CONTENT + "/see_through",
                            entityRenderDataList);
                } else {
                    priorityTextStorageVertexConsumerProvider.close();
                }
                if (outlineStorageVertexConsumerProvider != null) {
                    addWorldLines(
                            outlineStorageVertexConsumerProvider,
                            semanticIdentity(entity, IDENTITY_OUTLINE),
                            entityPosX,
                            entityPosY,
                            entityPosZ,
                            entityPriorityOnlyVisibility,
                            true,
                            priorityOutlineContent(entity.getTeamColor()),
                            lineFrame,
                            entityStorageVertexConsumerProviders,
                            entityRenderDataList);
                }
                finishDebugLineCapture(
                        debugLineStorage,
                        entity,
                        entityPosX,
                        entityPosY,
                        entityPosZ,
                        debugLineStorageVertexConsumerProviders,
                        debugLineRenderDataList,
                        entityWorldVisibility,
                        lineFrame);
                if (auxiliary.cameraRelative == null) skippedCaptureBuffers++;
                else auxiliary.cameraRelative.close();
                if (residents != null)
                    residents.observe(
                            entity,
                            geometryStart == entityRenderDataList.size() ? residentInputs : null,
                            rigidStart,
                            entityRenderDataList.rigidDraws.size());
                continue;
            }

            StorageRoutingBufferSource postTextRoutingBufferSource =
                    StorageRoutingBufferSource.ofConsumers(auxiliary::nameBuffer);
            var previousPostText = postTextVertexConsumerProvider;
            postTextVertexConsumerProvider = postTextRoutingBufferSource;
            if (debugLineStorage != null) {
                debugLineCapture.set(debugLineStorage);
            }
            try {
                if (!customEntityOutline
                        && com.radiance.adapter.vanilla.VanillaLivingReplacement.eligible(
                                entity, renderer, sourceDescription)) {

                    entityStorageVertexConsumerProvider.declaredParts(
                            entity.getId(), renderer.getClass().getName());
                    com.radiance.adapter.vanilla.VanillaLivingReplacement.render(
                            entityRenderDispatcher,
                            (LivingEntity) entity,
                            tickDelta,
                            matrixStack,
                            entityStorageVertexConsumerProvider,
                            vertexConsumerProvider,
                            light);
                    com.radiance.adapter.vanilla.VanillaEntityAttachments.collect(
                            entityRenderDispatcher,
                            entity,
                            tickDelta,
                            matrixStack,
                            vertexConsumerProvider);
                } else if (!customEntityOutline
                        && com.radiance.adapter.vanilla.VanillaEntityReplacement.eligible(
                                entityRenderDispatcher,
                                entity,
                                entityStorageVertexConsumerProvider,
                                entityStorageVertexConsumerProvider)) {

                    entityStorageVertexConsumerProvider.declaredParts(
                            entity.getId(), renderer.getClass().getName());
                    com.radiance.adapter.vanilla.VanillaEntityReplacement.render(
                            entityRenderDispatcher,
                            entity,
                            tickDelta,
                            matrixStack,
                            entityStorageVertexConsumerProvider,
                            vertexConsumerProvider,
                            light);
                    com.radiance.adapter.vanilla.VanillaEntityAttachments.collect(
                            entityRenderDispatcher,
                            entity,
                            tickDelta,
                            matrixStack,
                            vertexConsumerProvider);
                } else {
                    // An opaque renderer callback may own other frame-dependent output.
                    residentInputs = null;
                    int savedRotationSuppression =
                            enterHostDispatcherRotationSuppression(
                                    subLevelTransform != null && subLevelTransform.rotatesModel());
                    try {
                        renderEntityAtOrigin(
                                entityRenderDispatcher,
                                entity,
                                tickDelta,
                                matrixStack,
                                vertexConsumerProvider,
                                light);
                    } finally {
                        if (savedRotationSuppression >= 0) {
                            restoreHostDispatcherRotation(savedRotationSuppression);
                        }
                    }
                }
            } catch (RuntimeException | Error failure) {
                auxiliary.failed();
                throw failure;
            } finally {
                debugLineCapture.remove();
                postTextVertexConsumerProvider = previousPostText;
                postTextRoutingBufferSource.close();
                if (auxiliary.discardedName != null) auxiliary.discardedName.close();
            }

            finishDebugLineCapture(
                    debugLineStorage,
                    entity,
                    entityPosX,
                    entityPosY,
                    entityPosZ,
                    debugLineStorageVertexConsumerProviders,
                    debugLineRenderDataList,
                    entityWorldVisibility,
                    lineFrame);

            skippedCaptureBuffers +=
                    auxiliary.submit(
                            camera,
                            entityPosX,
                            entityPosY,
                            entityPosZ,
                            entityWorldVisibility,
                            entityPriorityOnlyVisibility,
                            entityStorageVertexConsumerProviders,
                            entityRenderDataList);

            if (outlineStorageVertexConsumerProvider != null) {
                addWorldLines(
                        outlineStorageVertexConsumerProvider,
                        semanticIdentity(entity, IDENTITY_OUTLINE),
                        entityPosX,
                        entityPosY,
                        entityPosZ,
                        entityPriorityOnlyVisibility,
                        true,
                        priorityOutlineContent(entity.getTeamColor()),
                        lineFrame,
                        entityStorageVertexConsumerProviders,
                        entityRenderDataList);
            }

            // Only the body belongs to the stable publication. Names, listener output and
            // camera-relative geometry have already been submitted for this frame.
            rigidStart = entityRenderDataList.rigidDraws.size();
            geometryStart = entityRenderDataList.size();
            if (cameraEntity) {
                processWorldEntityRenderData(
                        entityStorageVertexConsumerProvider,
                        System.identityHashCode(entity),
                        entityPosX,
                        entityPosY,
                        entityPosZ,
                        entityWorldVisibility,
                        true,
                        entityRenderDataList);
            } else if (entity instanceof FishingHook) {
                processWorldEntityRenderData(
                        entityStorageVertexConsumerProvider,
                        System.identityHashCode(entity),
                        entityPosX,
                        entityPosY,
                        entityPosZ,
                        Constants.RayTracingFlags.WORLD,
                        true,
                        entityRenderDataList);
            } else {
                processWorldEntityRenderData(
                        entityStorageVertexConsumerProvider,
                        System.identityHashCode(entity),
                        entityPosX,
                        entityPosY,
                        entityPosZ,
                        Constants.RayTracingFlags.WORLD,
                        true,
                        entityRenderDataList);
            }
            if (residents != null)
                residents.observe(
                        entity,
                        geometryStart == entityRenderDataList.size() ? residentInputs : null,
                        rigidStart,
                        entityRenderDataList.rigidDraws.size());
        }

        RenderAuditBridge.counter("SOURCE", "ENTITY_POSES_REUSED", reusedPoses, "");
        RenderAuditBridge.counter(
                "SOURCE", "ENTITY_CAPTURE_BUFFERS_SKIPPED", skippedCaptureBuffers, "");

        queueBuild(entityStorageVertexConsumerProviders, entityRenderDataList);
        if (residents != null) {
            residents.confirm(entityRenderDataList.rigidDraws);
            residents.submitSelections();
        }
        if (hitboxes != null)
            addWorldLines(
                    hitboxes,
                    hitboxes.layout,
                    hitboxes.origin.x,
                    hitboxes.origin.y,
                    hitboxes.origin.z,
                    RayTracingFlags.WORLD,
                    true,
                    worldDebugLineContent("entity_hitbox"),
                    null,
                    debugLineStorageVertexConsumerProviders,
                    debugLineRenderDataList);
        queueBuild(
                debugLineStorageVertexConsumerProviders,
                debugLineRenderDataList,
                DEFAULT_WORLD_LINE_WIDTH,
                Constants.Coordinates.WORLD,
                false);
    }

    static void renderEntityAtOrigin(
            EntityRenderDispatcher dispatcher,
            Entity entity,
            float partialTick,
            PoseStack pose,
            MultiBufferSource buffers,
            int light) {
        // LevelRenderer interpolates this input before dispatch. Boat and minecart renderers
        // consume it directly; supplying tick yaw makes their roots step even at high FPS.
        float yaw = Mth.lerp(partialTick, entity.yRotO, entity.getYRot());
        dispatcher.render(entity, 0, 0, 0, yaw, partialTick, pose, buffers, light);
    }

    /**
     * Mirrors LevelRenderer's camera-entity visibility gate without suppressing capture. The
     * renderer keeps an attached, awake camera entity out of the primary image, but renders the
     * complete entity when the camera is detached or the living camera entity is sleeping.
     */
    static RayTracingFlags worldVisibilityFor(
            boolean cameraEntity, boolean cameraDetached, boolean sleeping) {
        return cameraEntity && !cameraDetached && !sleeping
                ? RayTracingFlags.PLAYER
                : RayTracingFlags.WORLD;
    }

    static RayTracingFlags priorityOnlyVisibilityFor(
            boolean cameraEntity, boolean cameraDetached, boolean sleeping) {
        // A priority representation must not reintroduce its camera-hidden owner.
        // SELF still participates in transport; SELF | PRIORITY would be visible
        // because Vulkan tests mask intersection, not all requested bits.
        return worldVisibilityFor(cameraEntity, cameraDetached, sleeping) == RayTracingFlags.PLAYER
                ? RayTracingFlags.PLAYER
                : RayTracingFlags.PRIORITY_ONLY;
    }

    public static VertexConsumer captureDebugLineConsumer(
            MultiBufferSource original, RenderType renderType) {
        StorageVertexConsumerProvider capture = debugLineCapture.get();
        return capture == null
                        || capture instanceof WorldHitboxes && renderType != RenderType.lines()
                ? original.getBuffer(renderType)
                : capture.getBuffer(renderType);
    }

    public static PoseStack captureHitboxPose(PoseStack entityPose) {
        return debugLineCapture.get() instanceof HitboxCapture capture
                ? capture.poseFor(entityPose)
                : entityPose;
    }

    /** Builds the line-extrusion frame (axisX, axisY, axisZ) for a rotated owner. */
    public static float[] lineFrameFromOrientation(Quaternionf orientation) {
        if (orientation == null) {
            return null;
        }
        Vector3f x = orientation.transform(new Vector3f(1.0F, 0.0F, 0.0F));
        Vector3f y = orientation.transform(new Vector3f(0.0F, 1.0F, 0.0F));
        Vector3f z = orientation.transform(new Vector3f(0.0F, 0.0F, 1.0F));
        return new float[] {x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z};
    }

    static DebugLineCaptureScope beginDebugLineCapture(StorageVertexConsumerProvider capture) {
        StorageVertexConsumerProvider previous = debugLineCapture.get();
        debugLineCapture.set(capture);
        return new DebugLineCaptureScope(previous);
    }

    static StorageVertexConsumerProvider activeDebugLineCapture() {
        return debugLineCapture.get();
    }

    static final class DebugLineCaptureScope implements AutoCloseable {
        private final StorageVertexConsumerProvider previous;
        private boolean closed;

        private DebugLineCaptureScope(StorageVertexConsumerProvider previous) {
            this.previous = previous;
        }

        @Override
        public void close() {
            if (closed) {
                return;
            }
            closed = true;
            if (previous == null) {
                debugLineCapture.remove();
            } else {
                debugLineCapture.set(previous);
            }
        }
    }

    public static MultiBufferSource.BufferSource captureCustomParticleBufferSource(
            MultiBufferSource.BufferSource original) {
        StorageVertexConsumerProvider capture = customParticleCapture.get().peek();
        return capture == null ? original : capture;
    }

    static class HitboxCapture extends StorageVertexConsumerProvider {
        private final PoseStack poses = new PoseStack();
        private final PoseStack.Pose cameraPose = poses.last();

        HitboxCapture(int size) {
            super(size, 1.0F);
            lineSource(
                    com.radiance.api.render.LineSources.DEBUG,
                    com.radiance.render.contract.LineContract.WidthPolicy.DEBUG);
            poses.pushPose();
        }

        // A renderer may pop back to camera space to emit world-aligned debug boxes.
        // The capture adds the entity origin later, even for a rotated host.
        void setOrigin(Vec3 camera, double x, double y, double z) {
            cameraPose
                    .pose()
                    .translation(
                            (float) (camera.x - x), (float) (camera.y - y), (float) (camera.z - z));
        }

        private PoseStack poseFor(PoseStack entityPose) {
            // Never let a debug renderer replace the caller's model pose on pop/push.
            poses.setIdentity();
            poses.mulPose(entityPose.last().pose());
            return poses;
        }
    }

    // The dispatcher emits local hitboxes. Share only world-visible lists in the same
    // space. The player mask and host-transformed frames remain independent.
    private static final class WorldHitboxes extends HitboxCapture {
        // Native turns every two endpoints into a prism. Bound the expanded working set
        // between emitters, without splitting an owner's line list.
        private static final int ENDPOINT_BUDGET = 400;
        private final Vec3 origin;
        private int source, layout = 0x524c494e;
        private double dx, dy, dz;

        WorldHitboxes(Vec3 origin) {
            super(32 * 1024);
            this.origin =
                    new Vec3(Math.floor(origin.x), Math.floor(origin.y), Math.floor(origin.z));
        }

        WorldHitboxes at(Entity entity, double x, double y, double z) {
            source = System.identityHashCode(entity);
            dx = x - origin.x;
            dy = y - origin.y;
            dz = z - origin.z;
            return this;
        }

        @Override
        public VertexConsumer getBuffer(RenderType layer) {
            var lines =
                    (com.radiance.client.vertex.CapturedLineVertexConsumer) super.getBuffer(layer);
            int first = lines.beginSource(dx, dy, dz);
            // An incomplete line may not acquire its second endpoint from another owner.
            if ((first & 1) != 0 || first >= ENDPOINT_BUDGET) {
                endBatch(layer);
                lines =
                        (com.radiance.client.vertex.CapturedLineVertexConsumer)
                                super.getBuffer(layer);
                first = lines.beginSource(dx, dy, dz);
            }
            // Previous-frame vertices are usable only for the same ordered emitters.
            layout = (layout * 31 + source) * 31 + first;
            return lines;
        }
    }

    private static void finishDebugLineCapture(
            StorageVertexConsumerProvider storage,
            Entity entity,
            double x,
            double y,
            double z,
            List<StorageVertexConsumerProvider> storages,
            EntityRenderDataList renderData,
            RayTracingFlags visibility,
            float[] lineFrame) {
        if (storage == null || storage instanceof WorldHitboxes) {
            return;
        }
        if (!storage.hasBatches()) {
            storage.close();
            return;
        }
        storages.add(storage);
        float[] previousFrame = lineFrameCapture.get();
        if (lineFrame != null) {
            lineFrameCapture.set(lineFrame);
        }
        try {
            // The local camera entity's own hitbox uses the same visibility as its body (PLAYER in
            // first person), so it hides together with the hidden player model.
            processWorldEntityRenderData(
                    storage,
                    System.identityHashCode(entity),
                    x,
                    y,
                    z,
                    visibility,
                    true,
                    worldDebugLineContent("entity_hitbox"),
                    renderData);
        } finally {
            if (previousFrame == null) {
                lineFrameCapture.remove();
            } else {
                lineFrameCapture.set(previousFrame);
            }
        }
    }

    /**
     * Submits one entity render data set while a rotated owner's line-extrusion frame is active.
     * Only line geometry consumes the frame; all other geometry is unaffected.
     */
    private static void processWorldEntityRenderDataWithFrame(
            StorageVertexConsumerProvider storage,
            int hashCode,
            double x,
            double y,
            double z,
            RayTracingFlags rayTracingFlag,
            boolean reflect,
            String contentName,
            EntityRenderDataList renderData,
            float[] lineFrame) {
        float[] previousFrame = lineFrameCapture.get();
        if (lineFrame != null) {
            lineFrameCapture.set(lineFrame);
        }
        try {
            processWorldEntityRenderData(
                    storage, hashCode, x, y, z, rayTracingFlag, reflect, contentName, renderData);
        } finally {
            if (previousFrame == null) {
                lineFrameCapture.remove();
            } else {
                lineFrameCapture.set(previousFrame);
            }
        }
    }

    /** Content tag for one source of the unified world debug-line system. */
    static String worldDebugLineContent(String source) {
        return WORLD_DEBUG_LINE_CONTENT + "/" + source;
    }

    /**
     * Shared semantics for every ray-traced world line/outline family. Adds one render data set
     * with an explicit visibility mask, reflection participation, content/hit-group name and an
     * optional rotated-owner line frame, and records the storage so the caller can either build it
     * standalone or together with its own batch.
     *
     * <p>{@link #queueWorldDebugLines} is the {@link RayTracingFlags#WORLD}/emissive debug-line
     * specialisation. The entity and block-entity glow outlines use {@link
     * RayTracingFlags#PRIORITY_ONLY}: they are excluded from the primary camera, still take part in
     * reflections, GI and shadows, and a dedicated depth-ignoring priority pass draws the parts
     * hidden behind world geometry.
     */
    static void addWorldLines(
            StorageVertexConsumerProvider storage,
            int hashCode,
            double x,
            double y,
            double z,
            RayTracingFlags visibility,
            boolean reflect,
            String contentName,
            float[] lineFrame,
            List<StorageVertexConsumerProvider> storages,
            EntityRenderDataList renderData) {
        if (storage == null) {
            return;
        }
        if (!storage.hasBatches()) {
            storage.close();
            return;
        }
        processWorldEntityRenderDataWithFrame(
                storage,
                hashCode,
                x,
                y,
                z,
                visibility,
                reflect,
                contentName,
                renderData,
                lineFrame);
        storages.add(storage);
    }

    /**
     * The standalone submission entry point for every ray-traced world debug/overlay line family
     * (entity hitboxes, block outline, vanilla debug lines, chunk borders, Sable boxes, ...).
     *
     * <p>Callers supply only explicit parameters: the captured line storage, the origin used by the
     * native extrusion, the line width, a diagnostic source tag, the coordinate mode and an
     * optional rotated-owner frame. Capture, layout, extrusion and TLAS semantics are shared: every
     * call is real world geometry ({@link RayTracingFlags#WORLD}, emission 1.0, full reflection
     * participation, first-person visible).
     */
    public static void queueWorldDebugLines(
            StorageVertexConsumerProvider storage,
            double x,
            double y,
            double z,
            float lineWidth,
            String source,
            Constants.Coordinates coordinate,
            float[] lineFrame) {
        storage.debugLines(com.radiance.api.render.LineSources.DEBUG);
        EntityRenderDataList renderData = new EntityRenderDataList();
        List<StorageVertexConsumerProvider> storages = new ArrayList<>(1);
        addWorldLines(
                storage,
                System.identityHashCode(WORLD_DEBUG_LINE_CONTENT + "/" + source),
                x,
                y,
                z,
                RayTracingFlags.WORLD,
                true,
                worldDebugLineContent(source),
                lineFrame,
                storages,
                renderData);
        if (!storages.isEmpty()) {
            queueBuild(storages, renderData, lineWidth, coordinate, false);
        }
    }

    /** Submits an ordinary vanilla {@code lines()/lineStrip()} family at its fixed PT width. */
    public static void queueCameraDebugLines(
            StorageVertexConsumerProvider storage, String source, Quaternionf orientation) {
        queueWorldDebugLines(
                storage,
                0,
                0,
                0,
                DEFAULT_WORLD_LINE_WIDTH,
                source,
                Constants.Coordinates.CAMERA_SHIFT,
                lineFrameFromOrientation(orientation));
    }

    public static synchronized Tuple<List<StorageVertexConsumerProvider>, EntityRenderDataList>
            queueBlockEntitiesRebuild(
                    ViewArea chunks,
                    List<BlockEntity> noCullingBlockEntities,
                    Long2ObjectMap<SortedSet<BlockDestructionProgress>> blockBreakingProgressions,
                    BlockEntityRenderDispatcher blockEntityRenderDispatcher,
                    float tickDelta) {
        PoseStack matrixStack = new PoseStack();
        Minecraft client = Minecraft.getInstance();
        List<StorageVertexConsumerProvider> entityStorageVertexConsumerProviders =
                new ArrayList<>();
        EntityRenderDataList entityRenderDataList = new EntityRenderDataList();

        List<StorageVertexConsumerProvider> crumblingStorageVertexConsumerProviders =
                new ArrayList<>();
        EntityRenderDataList crumblingRenderDataList = new EntityRenderDataList();
        var activeSections = ChunkProxy.blockEntitySections(chunks);
        if (RenderAuditBridge.accepts("CHUNK_PERF")) {
            RenderAuditBridge.counter(
                    "CHUNK_PERF", "BLOCK_ENTITY_SECTION_VISITS", activeSections.size(), "");
        }
        BlockEntityPublications.beginSections(blockBreakingProgressions);
        for (var active : activeSections) {
            // Recompilation may replace the compiled list while this frame still owns its
            // immutable snapshot. Only a reset/reposition/world change invalidates that owner.
            if (!ChunkProxy.currentBlockEntitySection(active)) continue;
            List<BlockEntity> list = active.compiled().getRenderableBlockEntities();
            if (!list.isEmpty()) {
                list = BlockEntityPublications.enterSection(list);
                for (BlockEntity blockEntity : list) {
                    if (!VanillaBlockReplacement.valid(blockEntity)) continue;
                    if (SourceHooks.ownsBlockEntity(client.level, blockEntity)) {
                        RenderAuditBridge.counter(
                                "FLYWHEEL",
                                "BLOCK_ENTITY_REPLACED",
                                1,
                                blockEntity.getType().toString());
                        continue;
                    }
                    var renderer = blockEntityRenderDispatcher.getRenderer(blockEntity);
                    if (renderer == null) continue;
                    BlockPos blockPos = blockEntity.getBlockPos();
                    SortedSet<BlockDestructionProgress> sortedSet =
                            blockBreakingProgressions.get(blockPos.asLong());
                    boolean outline =
                            client.player != null
                                    && client.levelRenderer.shouldShowEntityOutlines()
                                    && blockEntity.hasCustomOutlineRendering(client.player);
                    Object stableInputs =
                            outline || sortedSet != null && !sortedSet.isEmpty()
                                    ? null
                                    : VanillaBlockReplacement.stableInputs(
                                            renderer, blockEntity, tickDelta, null);
                    if (BlockEntityPublications.selectStable(blockEntity, stableInputs)) continue;
                    StorageVertexConsumerProvider entityStorageVertexConsumerProvider =
                            new StorageVertexConsumerProvider(16384)
                                    .lineSource(
                                            com.radiance.api.render.LineSources.BLOCK_ENTITY,
                                            com.radiance.render.contract.LineContract.WidthPolicy
                                                    .ORDINARY);
                    entityStorageVertexConsumerProviders.add(entityStorageVertexConsumerProvider);
                    entityStorageVertexConsumerProvider.enablePartModels(
                            blockEntity, renderer, true);
                    entityStorageVertexConsumerProvider.blockEntityStableInputs = stableInputs;
                    StorageVertexConsumerProvider crumblingStorageVertexConsumerProvider = null;

                    StorageVertexConsumerProvider outlineStorageVertexConsumerProvider = null;
                    MultiBufferSource worldVertexConsumerProvider =
                            entityStorageVertexConsumerProvider;
                    if (outline) {
                        outlineStorageVertexConsumerProvider =
                                new StorageVertexConsumerProvider(16384, 1.0F)
                                        .surfaceRole(
                                                com.radiance.render.contract.SourceEmission.Role
                                                        .PRIORITY_OUTLINE)
                                        .lineSource(
                                                com.radiance.api.render.LineSources.DEBUG,
                                                com.radiance.render.contract.LineContract
                                                        .WidthPolicy.DEBUG);
                        StorageOutlineVertexConsumerProvider outlineVertexConsumerProvider =
                                new StorageOutlineVertexConsumerProvider(
                                        entityStorageVertexConsumerProvider,
                                        outlineStorageVertexConsumerProvider);
                        outlineVertexConsumerProvider.setColor(
                                ARGB.red(CommonColors.WHITE),
                                ARGB.green(CommonColors.WHITE),
                                ARGB.blue(CommonColors.WHITE),
                                255);
                        worldVertexConsumerProvider = outlineVertexConsumerProvider;
                    }
                    final MultiBufferSource baseWorldVertexConsumerProvider =
                            worldVertexConsumerProvider;

                    double entityPosX = blockPos.getX();
                    double entityPosY = blockPos.getY();
                    double entityPosZ = blockPos.getZ();

                    matrixStack.pushPose();
                    if (sortedSet != null && !sortedSet.isEmpty()) {
                        int stage = sortedSet.last().getProgress();
                        if (stage >= 0) {
                            crumblingStorageVertexConsumerProvider =
                                    new StorageVertexConsumerProvider(0);
                            crumblingStorageVertexConsumerProviders.add(
                                    crumblingStorageVertexConsumerProvider);
                            PoseStack.Pose entry = matrixStack.last();
                            VertexConsumer vertexConsumer =
                                    new SheetedDecalTextureGenerator(
                                            offsetCrumblingConsumer(
                                                    crumblingStorageVertexConsumerProvider
                                                            .getBuffer(
                                                                    ModelBakery.DESTROY_TYPES.get(
                                                                            stage))),
                                            entry,
                                            1.0F);
                            worldVertexConsumerProvider =
                                    renderLayer -> {
                                        VertexConsumer vertexConsumer2 =
                                                baseWorldVertexConsumerProvider.getBuffer(
                                                        renderLayer);
                                        return renderLayer.affectsCrumbling()
                                                ? VertexMultiConsumer.create(
                                                        vertexConsumer, vertexConsumer2)
                                                : vertexConsumer2;
                                    };
                        }
                    }

                    if (worldVertexConsumerProvider == entityStorageVertexConsumerProvider
                            && VanillaBlockReplacement.eligible(renderer))
                        VanillaBlockReplacement.render(
                                blockEntity,
                                tickDelta,
                                matrixStack,
                                entityStorageVertexConsumerProvider);
                    else
                        VanillaBlockReplacement.renderWorldFallback(
                                blockEntityRenderDispatcher,
                                blockEntity,
                                tickDelta,
                                matrixStack,
                                worldVertexConsumerProvider);
                    matrixStack.popPose();

                    processWorldEntityRenderData(
                            entityStorageVertexConsumerProvider,
                            System.identityHashCode(blockEntity),
                            entityPosX,
                            entityPosY,
                            entityPosZ,
                            Constants.RayTracingFlags.WORLD,
                            true,
                            entityRenderDataList);
                    if (crumblingStorageVertexConsumerProvider != null) {
                        processWorldEntityRenderData(
                                crumblingStorageVertexConsumerProvider,
                                System.identityHashCode(blockEntity) + 1,
                                entityPosX,
                                entityPosY,
                                entityPosZ,
                                Constants.RayTracingFlags.WORLD,
                                true,
                                crumblingRenderDataList);
                    }
                    if (outlineStorageVertexConsumerProvider != null) {
                        addWorldLines(
                                outlineStorageVertexConsumerProvider,
                                System.identityHashCode(blockEntity),
                                entityPosX,
                                entityPosY,
                                entityPosZ,
                                Constants.RayTracingFlags.PRIORITY_ONLY,
                                false,
                                PRIORITY_OUTLINE_CONTENT,
                                null,
                                entityStorageVertexConsumerProviders,
                                entityRenderDataList);
                    }
                }
                BlockEntityPublications.leaveSection();
            }
        }
        for (BlockEntity blockEntity :
                BlockEntityPublications.enterGlobalSection(noCullingBlockEntities)) {
            if (!VanillaBlockReplacement.valid(blockEntity)) continue;
            if (SourceHooks.ownsBlockEntity(client.level, blockEntity)) {
                RenderAuditBridge.counter(
                        "FLYWHEEL", "BLOCK_ENTITY_REPLACED", 1, blockEntity.getType().toString());
                continue;
            }
            var renderer = blockEntityRenderDispatcher.getRenderer(blockEntity);
            if (renderer == null) continue;
            boolean outline =
                    client.player != null
                            && client.levelRenderer.shouldShowEntityOutlines()
                            && blockEntity.hasCustomOutlineRendering(client.player);
            Object stableInputs =
                    outline
                            ? null
                            : VanillaBlockReplacement.stableInputs(
                                    renderer, blockEntity, tickDelta, null);
            if (BlockEntityPublications.selectStable(blockEntity, stableInputs)) continue;
            StorageVertexConsumerProvider entityStorageVertexConsumerProvider =
                    new StorageVertexConsumerProvider(16384)
                            .lineSource(
                                    com.radiance.api.render.LineSources.BLOCK_ENTITY,
                                    com.radiance.render.contract.LineContract.WidthPolicy.ORDINARY);
            entityStorageVertexConsumerProviders.add(entityStorageVertexConsumerProvider);
            entityStorageVertexConsumerProvider.enablePartModels(blockEntity, renderer, true);
            entityStorageVertexConsumerProvider.blockEntityStableInputs = stableInputs;
            StorageVertexConsumerProvider outlineStorageVertexConsumerProvider = null;
            MultiBufferSource worldVertexConsumerProvider = entityStorageVertexConsumerProvider;
            if (outline) {
                outlineStorageVertexConsumerProvider =
                        new StorageVertexConsumerProvider(16384, 1.0F)
                                .surfaceRole(
                                        com.radiance.render.contract.SourceEmission.Role
                                                .PRIORITY_OUTLINE)
                                .lineSource(
                                        com.radiance.api.render.LineSources.DEBUG,
                                        com.radiance.render.contract.LineContract.WidthPolicy
                                                .DEBUG);
                StorageOutlineVertexConsumerProvider outlineVertexConsumerProvider =
                        new StorageOutlineVertexConsumerProvider(
                                entityStorageVertexConsumerProvider,
                                outlineStorageVertexConsumerProvider);
                outlineVertexConsumerProvider.setColor(
                        ARGB.red(CommonColors.WHITE),
                        ARGB.green(CommonColors.WHITE),
                        ARGB.blue(CommonColors.WHITE),
                        255);
                worldVertexConsumerProvider = outlineVertexConsumerProvider;
            }
            BlockPos blockPos = blockEntity.getBlockPos();
            double entityPosX = blockPos.getX();
            double entityPosY = blockPos.getY();
            double entityPosZ = blockPos.getZ();

            matrixStack.pushPose();
            if (worldVertexConsumerProvider == entityStorageVertexConsumerProvider
                    && VanillaBlockReplacement.eligible(renderer))
                VanillaBlockReplacement.render(
                        blockEntity, tickDelta, matrixStack, entityStorageVertexConsumerProvider);
            else
                VanillaBlockReplacement.renderWorldFallback(
                        blockEntityRenderDispatcher,
                        blockEntity,
                        tickDelta,
                        matrixStack,
                        worldVertexConsumerProvider);
            matrixStack.popPose();

            processWorldEntityRenderData(
                    entityStorageVertexConsumerProvider,
                    System.identityHashCode(blockEntity),
                    entityPosX,
                    entityPosY,
                    entityPosZ,
                    Constants.RayTracingFlags.WORLD,
                    true,
                    entityRenderDataList);
            if (outlineStorageVertexConsumerProvider != null) {
                addWorldLines(
                        outlineStorageVertexConsumerProvider,
                        System.identityHashCode(blockEntity),
                        entityPosX,
                        entityPosY,
                        entityPosZ,
                        Constants.RayTracingFlags.PRIORITY_ONLY,
                        false,
                        PRIORITY_OUTLINE_CONTENT,
                        null,
                        entityStorageVertexConsumerProviders,
                        entityRenderDataList);
            }
        }

        BlockEntityPublications.leaveSection();
        queueBuild(entityStorageVertexConsumerProviders, entityRenderDataList);

        return new Tuple<>(crumblingStorageVertexConsumerProviders, crumblingRenderDataList);
    }

    public static synchronized void queueTransformedBlockEntities(
            Collection<BlockEntity> blockEntities,
            BlockEntityRenderDispatcher blockEntityRenderDispatcher,
            float tickDelta,
            Matrix4f localTransform,
            Vector3dc rotationPoint,
            Vector3dc worldPosition,
            int identitySalt,
            com.radiance.render.contract.LineContract.SourceKey lineSource) {
        queueTransformedBlockEntities(
                blockEntities,
                blockEntityRenderDispatcher,
                tickDelta,
                localTransform,
                rotationPoint,
                worldPosition,
                identitySalt,
                lineSource,
                null);
    }

    public static synchronized void queueSpatialBlockEntities(
            Collection<BlockEntity> members,
            BlockEntityRenderDispatcher dispatcher,
            float partialTick,
            com.radiance.api.render.RenderSpace space,
            Vector3dc anchor,
            int identitySalt,
            com.radiance.render.contract.LineContract.SourceKey lineSource,
            Long2ObjectMap<SortedSet<BlockDestructionProgress>> blockBreakingProgressions) {
        var active = BlockEntityPublications.enterSpatialSection(members, space, anchor);
        try {
            if (active.isEmpty()) return;
            var pose = space.transform(new org.joml.Matrix4d());
            var linear = new org.joml.Matrix3f(new Matrix4f(pose));
            var basis = new Matrix4f(linear);
            queueTransformedBlockEntities(
                    active,
                    dispatcher,
                    partialTick,
                    basis,
                    anchor,
                    pose.getTranslation(new org.joml.Vector3d()),
                    identitySalt,
                    lineSource,
                    space.placement(new org.joml.Vector3d(), linear),
                    blockBreakingProgressions);
        } finally {
            BlockEntityPublications.leaveSection();
        }
    }

    private static void queueTransformedBlockEntities(
            Collection<BlockEntity> blockEntities,
            BlockEntityRenderDispatcher blockEntityRenderDispatcher,
            float tickDelta,
            Matrix4f localTransform,
            Vector3dc rotationPoint,
            Vector3dc worldPosition,
            int identitySalt,
            com.radiance.render.contract.LineContract.SourceKey lineSource,
            com.radiance.api.render.RenderSpace.Placement placement) {
        queueTransformedBlockEntities(
                blockEntities,
                blockEntityRenderDispatcher,
                tickDelta,
                localTransform,
                rotationPoint,
                worldPosition,
                identitySalt,
                lineSource,
                placement,
                null);
    }

    private static void queueTransformedBlockEntities(
            Collection<BlockEntity> blockEntities,
            BlockEntityRenderDispatcher blockEntityRenderDispatcher,
            float tickDelta,
            Matrix4f localTransform,
            Vector3dc rotationPoint,
            Vector3dc worldPosition,
            int identitySalt,
            com.radiance.render.contract.LineContract.SourceKey lineSource,
            com.radiance.api.render.RenderSpace.Placement placement,
            Long2ObjectMap<SortedSet<BlockDestructionProgress>> blockBreakingProgressions) {
        if (blockEntities.isEmpty()) {
            return;
        }

        Minecraft client = Minecraft.getInstance();
        var worldCamera = client.gameRenderer.getMainCamera().getPosition();
        var localCamera =
                new org.joml.Matrix4d(localTransform)
                        .invert()
                        .transformPosition(
                                new org.joml.Vector3d(
                                        worldCamera.x - worldPosition.x(),
                                        worldCamera.y - worldPosition.y(),
                                        worldCamera.z - worldPosition.z()));
        localCamera.add(rotationPoint);
        var sourceCamera = new Vec3(localCamera.x, localCamera.y, localCamera.z);
        List<StorageVertexConsumerProvider> storageVertexConsumerProviders = new ArrayList<>();
        EntityRenderDataList renderDataList = new EntityRenderDataList();
        List<StorageVertexConsumerProvider> crumblingStorageVertexConsumerProviders =
                new ArrayList<>();
        EntityRenderDataList crumblingRenderDataList = new EntityRenderDataList();
        for (BlockEntity blockEntity : blockEntities) {
            if (!VanillaBlockReplacement.valid(blockEntity)) continue;
            if (SourceHooks.ownsBlockEntity(client.level, blockEntity)) {
                RenderAuditBridge.counter(
                        "FLYWHEEL",
                        "TRANSFORMED_BLOCK_ENTITY_REPLACED",
                        1,
                        blockEntity.getType().toString());
                continue;
            }
            var renderer = blockEntityRenderDispatcher.getRenderer(blockEntity);
            if (renderer == null) continue;
            BlockPos blockPos = blockEntity.getBlockPos();
            SortedSet<BlockDestructionProgress> sortedSet =
                    blockBreakingProgressions == null
                            ? null
                            : blockBreakingProgressions.get(blockPos.asLong());
            boolean outline =
                    client.player != null
                            && client.levelRenderer.shouldShowEntityOutlines()
                            && blockEntity.hasCustomOutlineRendering(client.player);
            Object stableInputs =
                    placement == null || outline || sortedSet != null && !sortedSet.isEmpty()
                            ? null
                            : VanillaBlockReplacement.stableInputs(
                                    renderer, blockEntity, tickDelta, placement);
            if (BlockEntityPublications.selectStable(blockEntity, stableInputs)) continue;
            StorageVertexConsumerProvider storage =
                    new StorageVertexConsumerProvider(16384)
                            .lineSource(
                                    lineSource,
                                    com.radiance.render.contract.LineContract.WidthPolicy.ORDINARY);
            storage.modelPlacement = placement;
            storage.enablePartModels(blockEntity, renderer, true);
            storage.blockEntityStableInputs = stableInputs;
            storageVertexConsumerProviders.add(storage);

            StorageVertexConsumerProvider outlineStorageVertexConsumerProvider = null;
            MultiBufferSource baseWorldVertexConsumerProvider = storage;
            if (outline) {
                outlineStorageVertexConsumerProvider =
                        new StorageVertexConsumerProvider(16384, 1.0F)
                                .surfaceRole(
                                        com.radiance.render.contract.SourceEmission.Role
                                                .PRIORITY_OUTLINE)
                                .lineSource(
                                        com.radiance.api.render.LineSources.DEBUG,
                                        com.radiance.render.contract.LineContract.WidthPolicy
                                                .DEBUG);
                StorageOutlineVertexConsumerProvider outlineVertexConsumerProvider =
                        new StorageOutlineVertexConsumerProvider(
                                storage, outlineStorageVertexConsumerProvider);
                outlineVertexConsumerProvider.setColor(
                        ARGB.red(CommonColors.WHITE),
                        ARGB.green(CommonColors.WHITE),
                        ARGB.blue(CommonColors.WHITE),
                        255);
                baseWorldVertexConsumerProvider = outlineVertexConsumerProvider;
            }
            MultiBufferSource worldVertexConsumerProvider = baseWorldVertexConsumerProvider;

            PoseStack poseStack = new PoseStack();
            poseStack.mulPose(localTransform);
            poseStack.translate(
                    blockPos.getX() - rotationPoint.x(),
                    blockPos.getY() - rotationPoint.y(),
                    blockPos.getZ() - rotationPoint.z());

            StorageVertexConsumerProvider crumblingStorageVertexConsumerProvider = null;
            if (sortedSet != null && !sortedSet.isEmpty()) {
                int stage = sortedSet.last().getProgress();
                if (stage >= 0) {
                    crumblingStorageVertexConsumerProvider = new StorageVertexConsumerProvider(0);
                    PoseStack.Pose entry = poseStack.last();
                    VertexConsumer vertexConsumer =
                            new SheetedDecalTextureGenerator(
                                    offsetCrumblingConsumer(
                                            crumblingStorageVertexConsumerProvider.getBuffer(
                                                    ModelBakery.DESTROY_TYPES.get(stage))),
                                    entry,
                                    1.0F);
                    MultiBufferSource currentBase = baseWorldVertexConsumerProvider;
                    worldVertexConsumerProvider =
                            renderLayer -> {
                                VertexConsumer baseConsumer = currentBase.getBuffer(renderLayer);
                                return renderLayer.affectsCrumbling()
                                        ? VertexMultiConsumer.create(vertexConsumer, baseConsumer)
                                        : baseConsumer;
                            };
                }
            }

            transformedBlockEntityRenderDepth.set(transformedBlockEntityRenderDepth.get() + 1);
            try {
                if (worldVertexConsumerProvider == storage
                        && VanillaBlockReplacement.eligible(renderer)) {
                    VanillaBlockReplacement.render(
                            blockEntity, tickDelta, poseStack, storage, sourceCamera);
                } else {
                    VanillaBlockReplacement.renderWorldFallback(
                            blockEntityRenderDispatcher,
                            blockEntity,
                            tickDelta,
                            poseStack,
                            worldVertexConsumerProvider);
                }
            } finally {
                int depth = transformedBlockEntityRenderDepth.get() - 1;
                if (depth == 0) {
                    transformedBlockEntityRenderDepth.remove();
                } else {
                    transformedBlockEntityRenderDepth.set(depth);
                }
            }
            int hashCode = 31 * System.identityHashCode(blockEntity) + identitySalt;
            processWorldEntityRenderData(
                    storage,
                    hashCode,
                    worldPosition.x(),
                    worldPosition.y(),
                    worldPosition.z(),
                    Constants.RayTracingFlags.WORLD,
                    true,
                    renderDataList);
            if (crumblingStorageVertexConsumerProvider != null) {
                if (crumblingStorageVertexConsumerProvider.hasBatches()) {
                    crumblingStorageVertexConsumerProviders.add(
                            crumblingStorageVertexConsumerProvider);
                    int beforeLayers = crumblingRenderDataList.getTotalLayersCount();
                    processWorldEntityRenderData(
                            crumblingStorageVertexConsumerProvider,
                            hashCode + 1,
                            worldPosition.x(),
                            worldPosition.y(),
                            worldPosition.z(),
                            Constants.RayTracingFlags.WORLD,
                            true,
                            crumblingRenderDataList);
                    int submittedLayers =
                            crumblingRenderDataList.getTotalLayersCount() - beforeLayers;
                    if (submittedLayers > 0) {
                        SPATIAL_BER_CRUMBLING_SUBMITTED.incrementAndGet();
                    }
                    if (RenderAuditBridge.accepts("SOURCE")) {
                        RenderAuditBridge.counter(
                                "SOURCE",
                                "SPATIAL_BER_CRUMBLING_LAYERS",
                                submittedLayers,
                                "position="
                                        + blockPos
                                        + ", progress="
                                        + sortedSet.last().getProgress());
                    }
                } else {
                    crumblingStorageVertexConsumerProvider.close();
                }
            }
            if (outlineStorageVertexConsumerProvider != null) {
                addWorldLines(
                        outlineStorageVertexConsumerProvider,
                        hashCode + 2,
                        worldPosition.x(),
                        worldPosition.y(),
                        worldPosition.z(),
                        Constants.RayTracingFlags.PRIORITY_ONLY,
                        false,
                        PRIORITY_OUTLINE_CONTENT,
                        lineFrameFromBasis(localTransform),
                        storageVertexConsumerProviders,
                        renderDataList);
            }
        }

        queueBuild(storageVertexConsumerProviders, renderDataList);
        if (!crumblingRenderDataList.isEmpty()) {
            queueBuild(
                    crumblingStorageVertexConsumerProviders,
                    crumblingRenderDataList,
                    0.0f,
                    Constants.Coordinates.WORLD,
                    true);
        }
    }

    public static boolean isRenderingTransformedBlockEntity() {
        return transformedBlockEntityRenderDepth.get() > 0;
    }

    public static void queueCrumblingRebuild(
            Camera camera,
            Long2ObjectMap<SortedSet<BlockDestructionProgress>> blockBreakingProgressions,
            BlockRenderDispatcher blockRenderManager,
            ClientLevel world,
            List<StorageVertexConsumerProvider> crumblingStorageVertexConsumerProviders,
            EntityRenderDataList crumblingRenderDataList) {
        queueCrumblingRebuild(
                camera,
                blockBreakingProgressions,
                blockRenderManager,
                world,
                crumblingStorageVertexConsumerProviders,
                crumblingRenderDataList,
                Minecraft.getInstance().getTimer().getGameTimeDeltaPartialTick(false));
    }

    public static void queueCrumblingRebuild(
            Camera camera,
            Long2ObjectMap<SortedSet<BlockDestructionProgress>> blockBreakingProgressions,
            BlockRenderDispatcher blockRenderManager,
            ClientLevel world,
            List<StorageVertexConsumerProvider> crumblingStorageVertexConsumerProviders,
            EntityRenderDataList crumblingRenderDataList,
            float tickDelta) {
        PoseStack matrixStack = new PoseStack();
        List<StorageVertexConsumerProvider> blockCrumblingStorageVertexConsumerProviders =
                new ArrayList<>();
        EntityRenderDataList blockCrumblingRenderDataList = new EntityRenderDataList();

        Vec3 vec3d = camera.getPosition();
        double d = vec3d.x();
        double e = vec3d.y();
        double f = vec3d.z();
        double renderDistance = Minecraft.getInstance().options.getEffectiveRenderDistance() * 16.0;

        for (Long2ObjectMap.Entry<SortedSet<BlockDestructionProgress>> blockBreakingProgression :
                blockBreakingProgressions.long2ObjectEntrySet()) {
            BlockPos blockPos = BlockPos.of(blockBreakingProgression.getLongKey());
            var spatial = SourceHooks.blockTransform(world, blockPos, tickDelta);
            double distSqr =
                    spatial != null
                            ? spatial.worldBlockCenter().distanceSquared(d, e, f)
                            : blockPos.distToCenterSqr(d, e, f);
            double entityPosX = spatial != null ? spatial.worldPosition().x : blockPos.getX();
            double entityPosY = spatial != null ? spatial.worldPosition().y : blockPos.getY();
            double entityPosZ = spatial != null ? spatial.worldPosition().z : blockPos.getZ();

            if (distSqr <= renderDistance * renderDistance) {
                SortedSet<BlockDestructionProgress> sortedSet = blockBreakingProgression.getValue();
                if (sortedSet != null && !sortedSet.isEmpty()) {
                    int stage = sortedSet.last().getProgress();

                    StorageVertexConsumerProvider blockCrumblingStorageVertexConsumerProvider =
                            new StorageVertexConsumerProvider(786432);

                    matrixStack.pushPose();
                    if (spatial != null) {
                        matrixStack.mulPose(spatial.localTransform());
                        matrixStack.translate(
                                blockPos.getX() - spatial.rotationPoint().x,
                                blockPos.getY() - spatial.rotationPoint().y,
                                blockPos.getZ() - spatial.rotationPoint().z);
                    }
                    PoseStack.Pose entry = matrixStack.last();
                    if (spatial != null
                            || !com.radiance.adapter.vanilla.VanillaWorldBlockRequests.destruction(
                                    sortedSet.last(),
                                    blockPos,
                                    world.getBlockState(blockPos),
                                    matrixStack,
                                    blockCrumblingStorageVertexConsumerProvider,
                                    world,
                                    blockRenderManager)) {
                        VertexConsumer vertexConsumer =
                                new SheetedDecalTextureGenerator(
                                        offsetCrumblingConsumer(
                                                blockCrumblingStorageVertexConsumerProvider
                                                        .getBuffer(
                                                                ModelBakery.DESTROY_TYPES.get(
                                                                        stage))),
                                        entry,
                                        1);
                        blockRenderManager.renderBreakingTexture(
                                world.getBlockState(blockPos),
                                blockPos,
                                world,
                                matrixStack,
                                vertexConsumer,
                                world.getModelData(blockPos));
                    }
                    matrixStack.popPose();

                    if (blockCrumblingStorageVertexConsumerProvider.hasBatches()) {
                        blockCrumblingStorageVertexConsumerProviders.add(
                                blockCrumblingStorageVertexConsumerProvider);
                        processWorldEntityRenderData(
                                blockCrumblingStorageVertexConsumerProvider,
                                0,
                                entityPosX,
                                entityPosY,
                                entityPosZ,
                                Constants.RayTracingFlags.WORLD,
                                true,
                                blockCrumblingRenderDataList);
                        if (spatial != null) {
                            SPATIAL_BLOCK_CRUMBLING_SUBMITTED.incrementAndGet();
                        }
                    } else {
                        blockCrumblingStorageVertexConsumerProvider.close();
                    }
                }
            }
        }

        List<StorageVertexConsumerProvider> storageVertexConsumerProviders =
                Stream.concat(
                                crumblingStorageVertexConsumerProviders.stream(),
                                blockCrumblingStorageVertexConsumerProviders.stream())
                        .toList();

        EntityRenderDataList renderDataList =
                Stream.concat(
                                crumblingRenderDataList.stream(),
                                blockCrumblingRenderDataList.stream())
                        .collect(
                                EntityRenderDataList::new,
                                EntityRenderDataList::add,
                                EntityRenderDataList::addAll);

        queueBuild(
                storageVertexConsumerProviders,
                renderDataList,
                0.0f,
                Constants.Coordinates.WORLD,
                true);
    }

    public static void queueHandRebuild(
            RenderBuffers buffers,
            float tickDelta,
            ItemInHandRenderer firstPersonRenderer,
            float handProjectionScale) {
        Minecraft client = Minecraft.getInstance();
        PoseStack matrixStack = new PoseStack();
        List<StorageVertexConsumerProvider> storageVertexConsumerProviders = new ArrayList<>();
        EntityRenderDataList renderDataList = new EntityRenderDataList();

        StorageVertexConsumerProvider storageVertexConsumerProvider =
                new StorageVertexConsumerProvider(8192);
        if (client.player != null
                && com.radiance.client.vertex.PartModelCapture.ENABLED
                && com.radiance.mixin_related.SourceCompatibility.producer(
                        ItemInHandRenderer.class))
            storageVertexConsumerProvider.firstPerson(client.player);
        storageVertexConsumerProviders.add(storageVertexConsumerProvider);

        matrixStack.pushPose();

        boolean bl =
                client.getCameraEntity() instanceof LivingEntity
                        && ((LivingEntity) client.getCameraEntity()).isSleeping();
        if (client.options.getCameraType().isFirstPerson()
                && !bl
                && !client.options.hideGui
                && client.gameMode.getPlayerMode() != GameType.SPECTATOR) {
            matrixStack.scale(handProjectionScale, handProjectionScale, 1.0F);
            ((IHeldItemRendererExt) firstPersonRenderer)
                    .radiance$renderItem(
                            tickDelta,
                            matrixStack,
                            storageVertexConsumerProvider,
                            client.player,
                            client.getEntityRenderDispatcher()
                                    .getPackedLightCoords(client.player, tickDelta));
        }

        matrixStack.popPose();

        if (client.options.getCameraType().isFirstPerson()
                && !bl
                && !client.options.hideGui
                && client.gameMode.getPlayerMode() != GameType.SPECTATOR) {
            processWorldEntityRenderData(
                    storageVertexConsumerProvider,
                    System.identityHashCode(Constants.RayTracingFlags.HAND),
                    0,
                    0,
                    0,
                    Constants.RayTracingFlags.HAND,
                    true,
                    renderDataList);
            queueBuild(
                    storageVertexConsumerProviders,
                    renderDataList,
                    0.0f,
                    Constants.Coordinates.CAMERA,
                    false);
        }
    }

    public static void queueParticleRebuild(Camera camera, float tickDelta) {
        List<StorageVertexConsumerProvider> storageVertexConsumerProviders = new ArrayList<>();
        EntityRenderDataList renderDataList = new EntityRenderDataList().family("PARTICLE");
        List<StorageVertexConsumerProvider> debugLineStorageVertexConsumerProviders =
                new ArrayList<>();
        EntityRenderDataList debugLineRenderDataList = new EntityRenderDataList();

        Map<ParticleMaterialKey, StorageVertexConsumerProvider>
                worldStorageVertexConsumerProviders = new LinkedHashMap<>();

        ParticleEngine particleManager = Minecraft.getInstance().particleEngine;
        IParticleManagerExt particleManagerExt = (IParticleManagerExt) particleManager;
        Map<ParticleRenderType, Queue<Particle>> particles =
                particleManagerExt.radiance$getParticles();

        for (Map.Entry<ParticleRenderType, Queue<Particle>> particleEntry : particles.entrySet()) {
            ParticleRenderType particleTextureSheet = particleEntry.getKey();
            Queue<Particle> particleQueue = particleEntry.getValue();
            if (particleTextureSheet == ParticleRenderType.NO_RENDER) {
                continue;
            }
            if (!radiance$isBufferedParticleRenderType(particleTextureSheet)) {
                radiance$captureCustomParticleType(
                        particleTextureSheet,
                        particleQueue,
                        camera,
                        tickDelta,
                        storageVertexConsumerProviders,
                        renderDataList,
                        debugLineStorageVertexConsumerProviders,
                        debugLineRenderDataList);
                continue;
            }
            if (particleQueue == null || particleQueue.isEmpty()) continue;
            boolean instanceQuads =
                    PARTICLE_INSTANCE_SHEET_LIMIT == Integer.MAX_VALUE
                            || particleQueue.size() <= PARTICLE_INSTANCE_SHEET_LIMIT;
            int sheetStart = storageVertexConsumerProviders.size();
            var layer = radiance$particleRenderType(particleTextureSheet);
            ParticleMaterialKey current = null;
            StorageVertexConsumerProvider storage = null;
            for (Particle particle : particleQueue) {
                String content =
                        normalizeParticleContentName(
                                ((IParticleExt) particle).radiance$getContentName());
                int emission = radiance$particleEmissionStep(particle, tickDelta);
                if (current == null
                        || emission != current.emissionStep()
                        || !current.contentName().equals(content)) {
                    current = new ParticleMaterialKey(content, particleTextureSheet, emission);
                    storage = worldStorageVertexConsumerProviders.get(current);
                    if (storage == null) {
                        storage = particleStorage(current);
                        if (instanceQuads) storage.particleModels(camera.getPosition());
                        storage.procedural("PARTICLE", particle.getClass());
                        storageVertexConsumerProviders.add(storage);
                        worldStorageVertexConsumerProviders.put(current, storage);
                    }
                }
                VertexConsumer vertexConsumer = storage.getBuffer(layer);
                try {
                    if (com.radiance.client.vertex.ParticleQuadTakeover.replacementEligible(
                            particle, vertexConsumer))
                        com.radiance.client.vertex.ParticleQuadTakeover.request(
                                particle, vertexConsumer, camera, tickDelta);
                    else particle.render(vertexConsumer, camera, tickDelta);
                } catch (Throwable var11) {
                    CrashReport crashReport = CrashReport.forThrowable(var11, "Rendering Particle");
                    CrashReportCategory crashReportSection =
                            crashReport.addCategory("Particle being rendered");
                    crashReportSection.setDetail("Particle", particle);
                    crashReportSection.setDetail("Particle Type", particleTextureSheet);
                    throw new ReportedException(crashReport);
                }
            }
            // Each registered sheet occurs once in the engine map and is part of its material key.
            for (int i = sheetStart; i < storageVertexConsumerProviders.size(); ++i)
                storageVertexConsumerProviders.get(i).endBatch();
        }

        for (Map.Entry<ParticleMaterialKey, StorageVertexConsumerProvider> entry :
                worldStorageVertexConsumerProviders.entrySet()) {
            processWorldEntityRenderData(
                    entry.getValue(),
                    entry.getKey().hashCode(),
                    0,
                    0,
                    0,
                    Constants.RayTracingFlags.PARTICLE,
                    true,
                    entry.getKey().contentName(),
                    renderDataList);
        }

        queueBuild(
                storageVertexConsumerProviders,
                renderDataList,
                0.0f,
                Constants.Coordinates.CAMERA_SHIFT,
                false);
        queueBuild(
                debugLineStorageVertexConsumerProviders,
                debugLineRenderDataList,
                DEFAULT_WORLD_LINE_WIDTH,
                Constants.Coordinates.CAMERA_SHIFT,
                false);
    }

    private static boolean radiance$isBufferedParticleRenderType(ParticleRenderType renderType) {
        return renderType == ParticleRenderType.TERRAIN_SHEET
                || renderType == ParticleRenderType.PARTICLE_SHEET_OPAQUE
                || renderType == ParticleRenderType.PARTICLE_SHEET_LIT
                || renderType == ParticleRenderType.PARTICLE_SHEET_TRANSLUCENT;
    }

    private static void radiance$captureCustomParticleType(
            ParticleRenderType renderType,
            Queue<Particle> particles,
            Camera camera,
            float tickDelta,
            List<StorageVertexConsumerProvider> storages,
            EntityRenderDataList renderDataList,
            List<StorageVertexConsumerProvider> debugLineStorages,
            EntityRenderDataList debugLineRenderDataList) {
        if (particles == null || particles.isEmpty()) {
            return;
        }

        try (com.radiance.client.render.ParticleTypeCapture capture =
                com.radiance.client.render.ParticleTypeCapture.begin(renderType)) {
            if (capture.layer() == null) return;
            for (Particle particle : particles) {
                String contentName =
                        normalizeParticleContentName(
                                ((IParticleExt) particle).radiance$getContentName());
                float emission = radiance$particleEmissionStep(particle, tickDelta) / 15.0F;
                StorageVertexConsumerProvider storage =
                        new StorageVertexConsumerProvider(0, emission)
                                .particleModels(camera.getPosition())
                                .procedural("PARTICLE_CUSTOM", particle.getClass());
                StorageVertexConsumerProvider debugLineStorage =
                        new StorageVertexConsumerProvider(4096, 1.0F)
                                .lineSource(
                                        com.radiance.api.render.LineSources.DEBUG,
                                        com.radiance.render.contract.LineContract.WidthPolicy
                                                .DEBUG);
                Deque<StorageVertexConsumerProvider> captureStack = customParticleCapture.get();
                captureStack.push(storage);
                try (DebugLineCaptureScope ignored = beginDebugLineCapture(debugLineStorage)) {
                    if (!(particle
                                    instanceof
                                    com.radiance.adapter.vanilla.VanillaNestedParticleRequests
                                                    .Source
                                            source)
                            || !source.radiance$nested(storage, camera, tickDelta))
                        particle.render(storage.getBuffer(capture.layer()), camera, tickDelta);
                    // Match ParticleEngine's CUSTOM lifecycle.  Storage providers intentionally
                    // make this a no-op, but invoking it lets custom renderers finish their batch
                    // without prematurely drawing or invalidating captured buffers.
                    storage.endBatch();
                } catch (Throwable throwable) {
                    CrashReport crashReport =
                            CrashReport.forThrowable(throwable, "Rendering Particle");
                    CrashReportCategory crashReportSection =
                            crashReport.addCategory("Particle being rendered");
                    crashReportSection.setDetail("Particle", particle);
                    crashReportSection.setDetail("Particle Type", renderType);
                    throw new ReportedException(crashReport);
                } finally {
                    captureStack.pop();
                    if (captureStack.isEmpty()) {
                        customParticleCapture.remove();
                    }
                }
                if (!debugLineStorage.hasBatches()) {
                    debugLineStorage.close();
                } else {
                    debugLineStorages.add(debugLineStorage);
                    String particleHitboxContent = worldDebugLineContent("particle_hitbox");
                    processWorldEntityRenderData(
                            debugLineStorage,
                            31 * System.identityHashCode(particle)
                                    + particleHitboxContent.hashCode(),
                            0,
                            0,
                            0,
                            Constants.RayTracingFlags.WORLD,
                            true,
                            particleHitboxContent,
                            debugLineRenderDataList);
                }
                if (!storage.hasBatches() && !storage.hasCapturedRigidModels()) {
                    storage.close();
                    continue;
                }
                storages.add(storage);
                processWorldEntityRenderData(
                        storage,
                        System.identityHashCode(particle),
                        0,
                        0,
                        0,
                        Constants.RayTracingFlags.PARTICLE,
                        true,
                        contentName,
                        renderDataList);
            }
        }
    }

    private static int radiance$particleEmissionStep(Particle particle, float tickDelta) {
        return com.radiance.adapter.vanilla.VanillaParticleEmission.emissionStep(
                particle, () -> ((IParticleExt) particle).radiance$getLightColor(tickDelta));
    }

    public static void queueDebugGeometry(DebugRenderer debugRenderer, Camera camera) {
        Map<Double, StorageVertexConsumerProvider> worldByWidth = new LinkedHashMap<>();
        Map<Double, StorageVertexConsumerProvider> chunkByWidth = new LinkedHashMap<>();
        try (StorageRoutingBufferSource routing =
                new StorageRoutingBufferSource(
                        renderType -> {
                            double width = lineWidthOf(renderType);
                            boolean chunk =
                                    com.radiance.client.render.DebugEmissionScope.isChunkBorder();
                            Map<Double, StorageVertexConsumerProvider> byWidth =
                                    chunk ? chunkByWidth : worldByWidth;
                            return byWidth.computeIfAbsent(
                                    width,
                                    key ->
                                            new StorageVertexConsumerProvider(0, 1.0F)
                                                    .lineSource(
                                                            com.radiance.api.render.LineSources
                                                                    .DEBUG,
                                                            com.radiance.render.contract
                                                                    .LineContract.WidthPolicy
                                                                    .DEBUG));
                        })) {
            Vec3 cameraPosition = camera.getPosition();
            debugRenderer.render(
                    new PoseStack(), routing, cameraPosition.x, cameraPosition.y, cameraPosition.z);
        } catch (RuntimeException | Error failure) {
            for (StorageVertexConsumerProvider storage : worldByWidth.values()) {
                try {
                    storage.close();
                } catch (RuntimeException | Error cleanup) {
                    failure.addSuppressed(cleanup);
                }
            }
            for (StorageVertexConsumerProvider storage : chunkByWidth.values()) {
                try {
                    storage.close();
                } catch (RuntimeException | Error cleanup) {
                    failure.addSuppressed(cleanup);
                }
            }
            throw failure;
        }
        for (Map.Entry<Double, StorageVertexConsumerProvider> entry : worldByWidth.entrySet()) {
            queueDebugStorage(entry.getValue(), debugLineWorldWidth(entry.getKey()), "world");
        }
        for (Map.Entry<Double, StorageVertexConsumerProvider> entry : chunkByWidth.entrySet()) {
            queueDebugStorage(
                    entry.getValue(), debugLineWorldWidth(entry.getKey()), "chunk_border");
        }
    }

    /**
     * Reads the explicit GL line width declared by the render type's line state. An empty width is
     * vanilla's ordinary 2.5-unit line class; Radiance keeps that value fixed rather than applying
     * vanilla's window-size scaling because the native geometry already has a physical world width.
     */
    private static double lineWidthOf(RenderType renderType) {
        return com.radiance.client.render.LineDrawAdapter.declaredWidth(renderType);
    }

    private static float debugLineWorldWidth(double width) {
        return (float) (width * DEBUG_LINE_WORLD_SCALE);
    }

    public static void queueLevelDebugGeometry(StorageVertexConsumerProvider storage) {
        queueDebugStorage(storage, DEFAULT_WORLD_LINE_WIDTH, "level_renderer");
    }

    private static void queueDebugStorage(
            StorageVertexConsumerProvider storage, float lineWidth, String source) {
        queueWorldDebugLines(
                storage,
                0.0,
                0.0,
                0.0,
                lineWidth,
                source,
                Constants.Coordinates.CAMERA_SHIFT,
                null);
    }

    public static void queueTargetBlockOutlineRebuild(
            LevelRenderer levelRenderer,
            Camera camera,
            ClientLevel world,
            DeltaTracker tickCounter) {
        Minecraft client = Minecraft.getInstance();
        if (client.hitResult == null) {
            return;
        }

        StorageVertexConsumerProvider eventStorage =
                new StorageVertexConsumerProvider(0, 1.0F)
                        .lineSource(
                                com.radiance.api.render.LineSources.NEOFORGE_EVENT,
                                com.radiance.render.contract.LineContract.WidthPolicy.DEBUG);
        PoseStack eventPoseStack = new PoseStack();
        Vec3 cameraPosition = camera.getPosition();
        com.radiance.api.render.SourceIntegration.Outline outlineContext = null;
        if (client.hitResult instanceof BlockHitResult blockHitResult
                && blockHitResult.getType() != HitResult.Type.MISS) {
            outlineContext =
                    SourceHooks.outline(
                            world,
                            camera,
                            blockHitResult.getBlockPos(),
                            tickCounter.getGameTimeDeltaPartialTick(false));
        }

        Camera eventCamera = camera;
        if (outlineContext == null) {
            eventPoseStack.translate(-cameraPosition.x, -cameraPosition.y, -cameraPosition.z);
        } else {
            outlineContext.applyEventTransform(eventPoseStack, cameraPosition);
            eventCamera = outlineContext.camera();
        }

        boolean handled;
        try {
            handled =
                    ClientHooks.onDrawHighlight(
                            levelRenderer,
                            eventCamera,
                            client.hitResult,
                            tickCounter,
                            eventPoseStack,
                            eventStorage);
        } finally {
            if (outlineContext != null) outlineContext.close();
        }
        queueWorldDebugLines(
                eventStorage,
                0.0,
                0.0,
                0.0,
                DEFAULT_WORLD_LINE_WIDTH,
                "block_outline",
                Constants.Coordinates.CAMERA_SHIFT,
                outlineContext == null
                        ? null
                        : lineFrameFromOrientation(outlineContext.orientation()));

        if (handled) {
            return;
        }

        StorageVertexConsumerProvider storageVertexConsumerProvider =
                new StorageVertexConsumerProvider(0, 1.0F)
                        .lineSource(
                                com.radiance.api.render.LineSources.DEBUG,
                                com.radiance.render.contract.LineContract.WidthPolicy.DEBUG);
        PoseStack matrixStack = new PoseStack();

        if (client.hitResult instanceof BlockHitResult blockHitResult
                && blockHitResult.getType() != HitResult.Type.MISS) {
            BlockPos blockPos = blockHitResult.getBlockPos();
            BlockState blockState = world.getBlockState(blockPos);
            if (!blockState.isAir() && world.getWorldBorder().isWithinBounds(blockPos)) {
                double outlinePosX = blockPos.getX();
                double outlinePosY = blockPos.getY();
                double outlinePosZ = blockPos.getZ();
                if (outlineContext != null) {
                    outlineContext.applyLocalTransform(matrixStack, blockPos);
                    outlinePosX = outlineContext.worldPosition().x;
                    outlinePosY = outlineContext.worldPosition().y;
                    outlinePosZ = outlineContext.worldPosition().z;
                }

                VertexConsumer vertexConsumer =
                        storageVertexConsumerProvider.getBuffer(RenderType.lines());
                LevelGeometryInvoker.radiance$renderShape(
                        matrixStack,
                        vertexConsumer,
                        blockState.getShape(
                                world, blockPos, CollisionContext.of(camera.getEntity())),
                        0.0,
                        0.0,
                        0.0,
                        0.0F,
                        0.0F,
                        0.0F,
                        0.4F);

                queueWorldDebugLines(
                        storageVertexConsumerProvider,
                        outlinePosX,
                        outlinePosY,
                        outlinePosZ,
                        DEFAULT_WORLD_LINE_WIDTH,
                        "block_outline",
                        Constants.Coordinates.WORLD,
                        outlineContext == null
                                ? null
                                : lineFrameFromOrientation(outlineContext.orientation()));
                return;
            }
        }
        storageVertexConsumerProvider.close();
    }

    public static void queueWeatherBuild(
            ClientLevel world,
            Camera camera,
            int ticks,
            float tickDelta,
            boolean renderVanillaPrecipitation) {
        StorageVertexConsumerProvider storage =
                new StorageVertexConsumerProvider(262144) {
                    private boolean border(RenderType layer) {
                        return layer == RenderType.entityTranslucent(WORLD_BORDER_TEXTURE);
                    }

                    @Override
                    protected VertexConsumer createQuadConsumer(
                            com.mojang.blaze3d.vertex.ByteBufferBuilder allocator,
                            RenderType layer) {
                        int mode =
                                border(layer)
                                        ? 10
                                        : com.radiance.render.contract.SourceAlpha.encode(
                                                10,
                                                com.radiance.render.contract.RenderAbi
                                                        .SOURCE_ALPHA_POST_LOW);
                        return PBRVertexConsumer.dynamicMaterial(
                                allocator,
                                layer,
                                false,
                                com.radiance.render.contract.SurfaceMaterial.ordinaryPolicy(mode));
                    }

                    @Override
                    protected com.radiance.render.contract.DrawStateSnapshot captureDrawState(
                            RenderType layer) {
                        var state = super.captureDrawState(layer);
                        // Border source overrides ColorModulator; the producer has already baked it
                        // into vertices.
                        return border(layer)
                                ? new com.radiance.render.contract.DrawStateSnapshot(
                                        state.faces(), state.lineWidth(), 1, 1, 1, 1)
                                : state;
                    }
                };
        if (renderVanillaPrecipitation) {
            storage.procedural("WEATHER_BORDER", net.minecraft.client.renderer.LevelRenderer.class);
            buildPrecipitation(storage, world, camera, ticks, tickDelta);
        }
        try (var material = PBRMaterialContext.pushAlbedoEmission(1)) {
            buildWorldBorder(storage, world, camera);
        }

        if (!storage.hasBatches()) {
            storage.close();
            return;
        }

        EntityRenderDataList renderDataList = new EntityRenderDataList();
        processEntityRenderData(
                storage,
                0,
                0,
                0,
                0,
                RayTracingFlags.WEATHER.getValue(),
                0,
                -1,
                true,
                EntityProxy::resolveWeatherContentName,
                false,
                renderDataList);
        queueBuild(
                List.of(storage), renderDataList, 0.0F, Constants.Coordinates.CAMERA_SHIFT, false);
    }

    private static void buildPrecipitation(
            StorageVertexConsumerProvider storage,
            ClientLevel world,
            Camera camera,
            int ticks,
            float tickDelta) {
        float rainLevel = world.getRainLevel(tickDelta);
        if (rainLevel <= 0.0F) {
            return;
        }

        Vec3 cameraPosition = camera.getPosition();
        int cameraX = Mth.floor(cameraPosition.x);
        int cameraY = Mth.floor(cameraPosition.y);
        int cameraZ = Mth.floor(cameraPosition.z);
        int radius = Minecraft.useFancyGraphics() ? 10 : 5;
        float animationTime = ticks + tickDelta;
        BlockPos.MutableBlockPos mutablePos = new BlockPos.MutableBlockPos();

        for (int z = cameraZ - radius; z <= cameraZ + radius; z++) {
            for (int x = cameraX - radius; x <= cameraX + radius; x++) {
                int index = (z - cameraZ + 16) * 32 + x - cameraX + 16;
                double sizeX = WEATHER_SIZE_X[index] * 0.5;
                double sizeZ = WEATHER_SIZE_Z[index] * 0.5;
                mutablePos.set((double) x, cameraPosition.y, (double) z);
                Biome biome = world.getBiome(mutablePos).value();
                if (!biome.hasPrecipitation()) {
                    continue;
                }

                int surfaceY = world.getHeight(Heightmap.Types.MOTION_BLOCKING, x, z);
                int minY = Math.max(cameraY - radius, surfaceY);
                int maxY = Math.max(cameraY + radius, surfaceY);
                int lightY = Math.max(surfaceY, cameraY);
                if (minY == maxY) {
                    continue;
                }

                RandomSource random =
                        RandomSource.create(
                                x * x * 3121 + x * 45238971 ^ z * z * 418711 + z * 13761);
                mutablePos.set(x, minY, z);
                Biome.Precipitation precipitation = biome.getPrecipitationAt(mutablePos);
                if (precipitation == Biome.Precipitation.RAIN) {
                    VertexConsumer builder =
                            storage.getBuffer(RenderType.entityTranslucent(WEATHER_RAIN_TEXTURE));
                    int animationTick = ticks & 0x1FFFF;
                    int randomOffset =
                            x * x * 3121 + x * 45238971 + z * z * 418711 + z * 13761 & 0xFF;
                    float speed = 3.0F + random.nextFloat();
                    float verticalOffset =
                            -((animationTick + randomOffset) + tickDelta) / 32.0F * speed % 32.0F;
                    double distanceX = x + 0.5 - cameraPosition.x;
                    double distanceZ = z + 0.5 - cameraPosition.z;
                    float normalizedDistance =
                            (float) Math.sqrt(distanceX * distanceX + distanceZ * distanceZ)
                                    / radius;
                    float alpha =
                            ((1.0F - normalizedDistance * normalizedDistance) * 0.5F + 0.5F)
                                    * rainLevel;
                    mutablePos.set(x, lightY, z);
                    int light = LevelRenderer.getLightColor(world, mutablePos);
                    weatherQuad(
                            builder,
                            cameraPosition,
                            x,
                            z,
                            minY,
                            maxY,
                            sizeX,
                            sizeZ,
                            0.0F,
                            minY * 0.25F + verticalOffset,
                            1.0F,
                            maxY * 0.25F + verticalOffset,
                            alpha,
                            light);
                } else if (precipitation == Biome.Precipitation.SNOW) {
                    VertexConsumer builder =
                            storage.getBuffer(RenderType.entityTranslucent(WEATHER_SNOW_TEXTURE));
                    float verticalOffset = -((ticks & 0x1FF) + tickDelta) / 512.0F;
                    float horizontalOffset =
                            (float)
                                    (random.nextDouble()
                                            + animationTime * 0.01 * random.nextGaussian());
                    float drift =
                            (float)
                                    (random.nextDouble()
                                            + animationTime * random.nextGaussian() * 0.001);
                    double distanceX = x + 0.5 - cameraPosition.x;
                    double distanceZ = z + 0.5 - cameraPosition.z;
                    float normalizedDistance =
                            (float) Math.sqrt(distanceX * distanceX + distanceZ * distanceZ)
                                    / radius;
                    float alpha =
                            ((1.0F - normalizedDistance * normalizedDistance) * 0.3F + 0.5F)
                                    * rainLevel;
                    mutablePos.set(x, lightY, z);
                    int packedLight = LevelRenderer.getLightColor(world, mutablePos);
                    int sky = packedLight >> 16 & 0xFFFF;
                    int block = packedLight & 0xFFFF;
                    int boostedSky = (sky * 3 + 240) / 4;
                    int boostedBlock = (block * 3 + 240) / 4;
                    weatherQuad(
                            builder,
                            cameraPosition,
                            x,
                            z,
                            minY,
                            maxY,
                            sizeX,
                            sizeZ,
                            horizontalOffset,
                            minY * 0.25F + verticalOffset + drift,
                            1.0F + horizontalOffset,
                            maxY * 0.25F + verticalOffset + drift,
                            alpha,
                            boostedBlock,
                            boostedSky);
                }
            }
        }
    }

    private static void weatherQuad(
            VertexConsumer builder,
            Vec3 cameraPosition,
            int x,
            int z,
            int minY,
            int maxY,
            double sizeX,
            double sizeZ,
            float minU,
            float minV,
            float maxU,
            float maxV,
            float alpha,
            int packedLight) {
        weatherVertex(
                builder,
                x - cameraPosition.x - sizeX + 0.5,
                maxY - cameraPosition.y,
                z - cameraPosition.z - sizeZ + 0.5,
                minU,
                minV,
                alpha,
                packedLight);
        weatherVertex(
                builder,
                x - cameraPosition.x + sizeX + 0.5,
                maxY - cameraPosition.y,
                z - cameraPosition.z + sizeZ + 0.5,
                maxU,
                minV,
                alpha,
                packedLight);
        weatherVertex(
                builder,
                x - cameraPosition.x + sizeX + 0.5,
                minY - cameraPosition.y,
                z - cameraPosition.z + sizeZ + 0.5,
                maxU,
                maxV,
                alpha,
                packedLight);
        weatherVertex(
                builder,
                x - cameraPosition.x - sizeX + 0.5,
                minY - cameraPosition.y,
                z - cameraPosition.z - sizeZ + 0.5,
                minU,
                maxV,
                alpha,
                packedLight);
    }

    private static void weatherQuad(
            VertexConsumer builder,
            Vec3 cameraPosition,
            int x,
            int z,
            int minY,
            int maxY,
            double sizeX,
            double sizeZ,
            float minU,
            float minV,
            float maxU,
            float maxV,
            float alpha,
            int lightU,
            int lightV) {
        weatherVertex(
                builder,
                x - cameraPosition.x - sizeX + 0.5,
                maxY - cameraPosition.y,
                z - cameraPosition.z - sizeZ + 0.5,
                minU,
                minV,
                alpha,
                lightU,
                lightV);
        weatherVertex(
                builder,
                x - cameraPosition.x + sizeX + 0.5,
                maxY - cameraPosition.y,
                z - cameraPosition.z + sizeZ + 0.5,
                maxU,
                minV,
                alpha,
                lightU,
                lightV);
        weatherVertex(
                builder,
                x - cameraPosition.x + sizeX + 0.5,
                minY - cameraPosition.y,
                z - cameraPosition.z + sizeZ + 0.5,
                maxU,
                maxV,
                alpha,
                lightU,
                lightV);
        weatherVertex(
                builder,
                x - cameraPosition.x - sizeX + 0.5,
                minY - cameraPosition.y,
                z - cameraPosition.z - sizeZ + 0.5,
                minU,
                maxV,
                alpha,
                lightU,
                lightV);
    }

    private static void weatherVertex(
            VertexConsumer builder,
            double x,
            double y,
            double z,
            float u,
            float v,
            float alpha,
            int packedLight) {
        builder.addVertex((float) x, (float) y, (float) z)
                .setUv(u, v)
                .setColor(1.0F, 1.0F, 1.0F, alpha)
                .setLight(packedLight);
    }

    private static void weatherVertex(
            VertexConsumer builder,
            double x,
            double y,
            double z,
            float u,
            float v,
            float alpha,
            int lightU,
            int lightV) {
        builder.addVertex((float) x, (float) y, (float) z)
                .setUv(u, v)
                .setColor(1.0F, 1.0F, 1.0F, alpha)
                .setUv2(lightU, lightV);
    }

    private static void buildWorldBorder(
            StorageVertexConsumerProvider storage, ClientLevel world, Camera camera) {
        Minecraft minecraft = Minecraft.getInstance();
        WorldBorder border = world.getWorldBorder();
        Vec3 cameraPosition = camera.getPosition();
        double renderDistance = minecraft.options.getEffectiveRenderDistance() * 16.0;
        if (cameraPosition.x < border.getMaxX() - renderDistance
                && cameraPosition.x > border.getMinX() + renderDistance
                && cameraPosition.z < border.getMaxZ() - renderDistance
                && cameraPosition.z > border.getMinZ() + renderDistance) {
            return;
        }

        double alpha =
                1.0
                        - border.getDistanceToBorder(cameraPosition.x, cameraPosition.z)
                                / renderDistance;
        alpha = Mth.clamp(Math.pow(alpha, 4.0), 0.0, 1.0);
        double farPlane = minecraft.gameRenderer.getDepthFar();
        int color = border.getStatus().getColor();
        float red = (color >> 16 & 0xFF) / 255.0F;
        float green = (color >> 8 & 0xFF) / 255.0F;
        float blue = (color & 0xFF) / 255.0F;
        float animation = (float) (Util.getMillis() % 3000L) / 3000.0F;
        float minV = (float) -Mth.frac(cameraPosition.y * 0.5);
        float maxV = minV + (float) farPlane;
        VertexConsumer builder =
                storage.getBuffer(RenderType.entityTranslucent(WORLD_BORDER_TEXTURE));

        double start = Math.max(Mth.floor(cameraPosition.z - renderDistance), border.getMinZ());
        double end = Math.min(Mth.ceil(cameraPosition.z + renderDistance), border.getMaxZ());
        float initialU = (Mth.floor(start) & 1) * 0.5F;
        if (cameraPosition.x > border.getMaxX() - renderDistance) {
            borderXQuad(
                    builder,
                    border.getMaxX() - cameraPosition.x,
                    start,
                    end,
                    cameraPosition.z,
                    farPlane,
                    animation,
                    initialU,
                    minV,
                    maxV,
                    red,
                    green,
                    blue,
                    (float) alpha,
                    false);
        }
        if (cameraPosition.x < border.getMinX() + renderDistance) {
            borderXQuad(
                    builder,
                    border.getMinX() - cameraPosition.x,
                    start,
                    end,
                    cameraPosition.z,
                    farPlane,
                    animation,
                    initialU,
                    minV,
                    maxV,
                    red,
                    green,
                    blue,
                    (float) alpha,
                    true);
        }

        start = Math.max(Mth.floor(cameraPosition.x - renderDistance), border.getMinX());
        end = Math.min(Mth.ceil(cameraPosition.x + renderDistance), border.getMaxX());
        initialU = (Mth.floor(start) & 1) * 0.5F;
        if (cameraPosition.z > border.getMaxZ() - renderDistance) {
            borderZQuad(
                    builder,
                    border.getMaxZ() - cameraPosition.z,
                    start,
                    end,
                    cameraPosition.x,
                    farPlane,
                    animation,
                    initialU,
                    minV,
                    maxV,
                    red,
                    green,
                    blue,
                    (float) alpha,
                    true);
        }
        if (cameraPosition.z < border.getMinZ() + renderDistance) {
            borderZQuad(
                    builder,
                    border.getMinZ() - cameraPosition.z,
                    start,
                    end,
                    cameraPosition.x,
                    farPlane,
                    animation,
                    initialU,
                    minV,
                    maxV,
                    red,
                    green,
                    blue,
                    (float) alpha,
                    false);
        }
    }

    private static void borderXQuad(
            VertexConsumer builder,
            double x,
            double start,
            double end,
            double cameraZ,
            double farPlane,
            float animation,
            float initialU,
            float minV,
            float maxV,
            float red,
            float green,
            float blue,
            float alpha,
            boolean positiveU) {
        float u = initialU;
        for (double z = start; z < end; z += 1.0) {
            double width = Math.min(1.0, end - z);
            float uWidth = (float) width * 0.5F;
            float u0 = positiveU ? animation + u : animation - u;
            float u1 = positiveU ? animation + u + uWidth : animation - (u + uWidth);
            borderVertex(
                    builder,
                    x,
                    -farPlane,
                    z - cameraZ,
                    u0,
                    animation + maxV,
                    red,
                    green,
                    blue,
                    alpha);
            borderVertex(
                    builder,
                    x,
                    -farPlane,
                    z + width - cameraZ,
                    u1,
                    animation + maxV,
                    red,
                    green,
                    blue,
                    alpha);
            borderVertex(
                    builder,
                    x,
                    farPlane,
                    z + width - cameraZ,
                    u1,
                    animation + minV,
                    red,
                    green,
                    blue,
                    alpha);
            borderVertex(
                    builder,
                    x,
                    farPlane,
                    z - cameraZ,
                    u0,
                    animation + minV,
                    red,
                    green,
                    blue,
                    alpha);
            u += 0.5F;
        }
    }

    private static void borderZQuad(
            VertexConsumer builder,
            double z,
            double start,
            double end,
            double cameraX,
            double farPlane,
            float animation,
            float initialU,
            float minV,
            float maxV,
            float red,
            float green,
            float blue,
            float alpha,
            boolean positiveU) {
        float u = initialU;
        for (double x = start; x < end; x += 1.0) {
            double width = Math.min(1.0, end - x);
            float uWidth = (float) width * 0.5F;
            float u0 = positiveU ? animation + u : animation - u;
            float u1 = positiveU ? animation + u + uWidth : animation - (u + uWidth);
            borderVertex(
                    builder,
                    x - cameraX,
                    -farPlane,
                    z,
                    u0,
                    animation + maxV,
                    red,
                    green,
                    blue,
                    alpha);
            borderVertex(
                    builder,
                    x + width - cameraX,
                    -farPlane,
                    z,
                    u1,
                    animation + maxV,
                    red,
                    green,
                    blue,
                    alpha);
            borderVertex(
                    builder,
                    x + width - cameraX,
                    farPlane,
                    z,
                    u1,
                    animation + minV,
                    red,
                    green,
                    blue,
                    alpha);
            borderVertex(
                    builder,
                    x - cameraX,
                    farPlane,
                    z,
                    u0,
                    animation + minV,
                    red,
                    green,
                    blue,
                    alpha);
            u += 0.5F;
        }
    }

    private static void borderVertex(
            VertexConsumer builder,
            double x,
            double y,
            double z,
            float u,
            float v,
            float red,
            float green,
            float blue,
            float alpha) {
        builder.addVertex((float) x, (float) y, (float) z)
                .setUv(u, v)
                .setColor(red, green, blue, alpha);
    }

    public static void queueBuild(
            List<StorageVertexConsumerProvider> storageVertexConsumerProviders,
            EntityRenderDataList entityRenderDataList) {
        queueBuild(
                storageVertexConsumerProviders,
                entityRenderDataList,
                0.0125f,
                Constants.Coordinates.WORLD,
                false);
    }

    public static void queueBuild(
            List<StorageVertexConsumerProvider> storageVertexConsumerProviders,
            EntityRenderDataList entityRenderDataList,
            float lineWidth,
            Constants.Coordinates coordinate,
            boolean normalOffset) {
        queueBuildInternal(
                storageVertexConsumerProviders,
                entityRenderDataList,
                lineWidth,
                coordinate,
                normalOffset,
                true);
    }

    /** Submits Radiance Outliner line geometry (camera-relative) as path-traced lines. */
    public static void queueOutlinerLines(
            StorageVertexConsumerProvider storage, float lineWidth, String contentName) {
        EntityRenderDataList renderData = new EntityRenderDataList();
        processWorldEntityRenderData(
                storage,
                0,
                0.0,
                0.0,
                0.0,
                Constants.RayTracingFlags.WORLD,
                true,
                contentName,
                renderData);
        queueBuild(
                List.of(storage), renderData, lineWidth, Constants.Coordinates.CAMERA_SHIFT, false);
    }

    public static void queueBuildWithoutClose(EntityRenderDataList entityRenderDataList) {
        queueBuildWithoutClose(entityRenderDataList, 0.0125f, Constants.Coordinates.WORLD, false);
    }

    static native boolean beginCachedCloud(long revision, double x, double y, double z);

    static native void endCachedCloud(boolean success);

    public static void queueBuildWithoutClose(
            EntityRenderDataList entityRenderDataList,
            float lineWidth,
            Constants.Coordinates coordinate,
            boolean normalOffset) {
        queueBuildInternal(null, entityRenderDataList, lineWidth, coordinate, normalOffset, false);
    }

    private static void queueBuildInternal(
            List<StorageVertexConsumerProvider> storageVertexConsumerProviders,
            EntityRenderDataList entityRenderDataList,
            float lineWidth,
            Constants.Coordinates coordinate,
            boolean normalOffset,
            boolean closeAfterBuild) {
        try (var requests = new com.radiance.api.audit.DrawingAudit.Tickets()) {
            // One real setup/clear callback pair per RenderType and submission, as the original
            // batched BufferSource does per flush; results are never reused by another submission.
            com.radiance.client.vertex.RigidModelCapture.submitAll(entityRenderDataList.rigidDraws);
            if (entityRenderDataList.isEmpty()) return;
            var textureManager = Minecraft.getInstance().getTextureManager();
            final boolean directEntityInput = closeAfterBuild && DIRECT_ENTITY_INPUT_ENABLED;
            int entities = entityRenderDataList.getTotalEntityCount();
            int layers = entityRenderDataList.getTotalLayersCount();

            int entityBytes = 6 * Integer.BYTES + 3 * Double.BYTES;
            int layerBytes =
                    5 * Integer.BYTES
                            + 4 * Long.BYTES
                            + 4 * Float.BYTES
                            + com.radiance.render.contract.LineContract.STYLE_BYTES;
            // Each metadata column may need up to seven alignment bytes.
            int bytes =
                    java.lang.Math.toIntExact(
                            (long) entityBytes * entities + (long) layerBytes * layers + 160);
            try (var scratch = new EntitySubmissionBuffers(bytes);
                    var submissionStrings = new SubmissionStrings()) {
                var entityHashCodeBB = scratch.allocate(entities * Integer.BYTES);
                var entityPosXBB = scratch.allocate(entities * Double.BYTES);
                var entityPosYBB = scratch.allocate(entities * Double.BYTES);
                var entityPosZBB = scratch.allocate(entities * Double.BYTES);
                var entityRayTracingFlagBB = scratch.allocate(entities * Integer.BYTES);
                var entityPostRenderFlagBB = scratch.allocate(entities * Integer.BYTES);
                var entityPrebuiltBLASBB = scratch.allocate(entities * Integer.BYTES);
                var entityPostBB = scratch.allocate(entities * Integer.BYTES);
                var entityLayerCountBB = scratch.allocate(entities * Integer.BYTES);
                var geometryTypeBB = scratch.allocate(layers * Integer.BYTES);
                var geometryGroupNameBB = scratch.allocate(layers * Long.BYTES);
                var geometryContentNameBB = scratch.allocate(layers * Long.BYTES);
                var geometryTextureBB = scratch.allocate(layers * Integer.BYTES);
                var vertexFormatBB = scratch.allocate(layers * Integer.BYTES);
                var indexFormatBB = scratch.allocate(layers * Integer.BYTES);
                var vertexCountBB = scratch.allocate(layers * Integer.BYTES);
                var verticesBB = scratch.allocate(layers * Long.BYTES);
                var vertexByteCountsBB = scratch.allocate(layers * Long.BYTES);
                var drawColoursBB = scratch.allocate(layers * 16);
                ByteBuffer lineStylesBB = null;
                int drawColourOffset = 0;
                int lineStyleOffset = 0;
                for (EntityRenderData entityRenderData : entityRenderDataList) {
                    entityHashCodeBB.putInt(entityRenderData.hashCode);
                    entityPosXBB.putDouble(entityRenderData.x);
                    entityPosYBB.putDouble(entityRenderData.y);
                    entityPosZBB.putDouble(entityRenderData.z);
                    entityRayTracingFlagBB.putInt(entityRenderData.rayTracingFlag);
                    entityPostRenderFlagBB.putInt(entityRenderData.postRenderFlag);
                    entityPrebuiltBLASBB.putInt(entityRenderData.prebuiltBLAS);
                    entityPostBB.putInt(entityRenderData.post ? 1 : 0);
                    entityLayerCountBB.putInt(entityRenderData.size());

                    for (EntityRenderLayer entityRenderLayer : entityRenderData) {
                        var source = entityRenderData.procedural;
                        boolean line = entityRenderLayer.lineOrigin() != null;
                        requests.add(
                                line
                                        ? "LINE"
                                        : source == null
                                                ? entityRenderDataList.family
                                                : source.family(),
                                line
                                        ? entityRenderLayer.lineOrigin().source().label()
                                        : source == null
                                                ? "EntityProxy.queueBuildSourcesV3"
                                                : source.producer(),
                                (line || (source != null && source.direct()))
                                        ? "DIRECT"
                                        : "CAPTURE",
                                "WORLD");
                        RenderType renderLayer = entityRenderLayer.renderLayer;
                        var captured = entityRenderLayer.drawState();
                        if (captured == null)
                            captured =
                                    com.radiance.client.render.MaterialFaces.drawState(renderLayer);
                        captured =
                                com.radiance.adapter.vanilla.VanillaMaterialAdapter.sourceColour(
                                        renderLayer, captured);
                        com.radiance.client.vertex.CapturedTextureUv.apply(
                                entityRenderLayer.builtBuffer, captured);
                        captured = captured.withoutUvTransform();
                        captured.writeColour(drawColoursBB, drawColourOffset);
                        drawColourOffset += 16;
                        MeshData vertexBuffer = entityRenderLayer.builtBuffer;

                        if (com.radiance.client.render.LineDrawAdapter.isLine(
                                vertexBuffer.drawState().mode())) {
                            if (lineStylesBB == null) {
                                int styleBytes =
                                        Math.multiplyExact(
                                                entityRenderDataList.getTotalLayersCount(),
                                                com.radiance.render.contract.LineContract
                                                        .STYLE_BYTES);
                                lineStylesBB = scratch.allocate(styleBytes);
                                MemoryUtil.memSet(memAddress(lineStylesBB), 0, styleBytes);
                            }
                            var origin = entityRenderLayer.lineOrigin();
                            if (origin == null) {
                                com.radiance.client.render.RenderCaptureContract.reportDiscard(
                                        "line request", "missing explicit provenance");
                            } else
                                com.radiance.client.render.LineDrawAdapter.write(
                                        lineStylesBB,
                                        lineStyleOffset,
                                        renderLayer,
                                        origin.source(),
                                        origin.widthPolicy(),
                                        origin.emission(),
                                        entityRenderData.rayTracingFlag,
                                        entityRenderData.getLineFrame(),
                                        lineWidth,
                                        captured);
                            if (origin != null
                                    && vertexBuffer.drawState().format()
                                            == com.radiance.client.vertex.CapturedLineVertexConsumer
                                                    .FORMAT)
                                com.radiance.client.render.LineAudit.vertices(
                                        origin.source(),
                                        vertexBuffer.vertexBuffer(),
                                        vertexBuffer.drawState().vertexCount());
                        }
                        lineStyleOffset += com.radiance.render.contract.LineContract.STYLE_BYTES;

                        ResourceLocation identifier =
                                com.radiance.adapter.vanilla.VanillaMaterialAdapter.textureId(
                                        renderLayer);
                        int geometryTypeID = entityRenderLayer.geometryType().getValue();
                        int geometryTextureID = textureManager.getTexture(identifier).getId();
                        int vertexFormatID =
                                Constants.VertexFormats.getValue(vertexBuffer.drawState().format());
                        int indexFormatID =
                                Constants.DrawModes.getValue(vertexBuffer.drawState().mode());

                        BufferProxy.BufferInfo vertexBufferInfo =
                                BufferProxy.getBufferInfo(vertexBuffer.vertexBuffer());
                        int faces = captured.faces();
                        int sourceGeometry =
                                com.radiance.render.contract.SourceEmission.encode(
                                        com.radiance.client.render.MaterialFaces.encode(
                                                geometryTypeID, faces),
                                        com.radiance.adapter.vanilla.VanillaEmissionAdapter.policy(
                                                        renderLayer,
                                                        entityRenderLayer.sourceRole(),
                                                        false)
                                                .bits());
                        if (entityRenderLayer.sourceRole()
                                        == com.radiance.render.contract.SourceEmission.Role
                                                .SURFACE_LAYER_OWNER
                                && com.radiance.adapter.vanilla.VanillaMaterialAdapter
                                        .supportsSurfaceLayers(renderLayer))
                            sourceGeometry |=
                                    com.radiance.render.contract.RenderAbi.SOURCE_SURFACE_LAYER_BIT;
                        int vertexCount = vertexBuffer.drawState().vertexCount();
                        int vertexStride = vertexBuffer.drawState().format().getVertexSize();
                        if (vertexCount < 0
                                || vertexStride <= 0
                                || vertexBufferInfo.size() < (long) vertexStride * vertexCount
                                || (vertexCount > 0 && vertexBufferInfo.addr() == 0))
                            throw new IllegalArgumentException(
                                    "Mesh input does not cover its declared vertices");
                        geometryTypeBB.putInt(sourceGeometry);

                        String normalizedLayerName =
                                PBRVertexConsumer.normalizeTextLayerName(renderLayer.name);
                        String geometryGroupName =
                                geometryGroupName(
                                        entityRenderLayer.contentName(), normalizedLayerName);
                        geometryGroupNameBB.putLong(submissionStrings.address(geometryGroupName));
                        geometryContentNameBB.putLong(
                                submissionStrings.address(entityRenderLayer.contentName()));
                        geometryTextureBB.putInt(geometryTextureID);
                        vertexFormatBB.putInt(vertexFormatID);
                        indexFormatBB.putInt(indexFormatID);
                        vertexCountBB.putInt(vertexCount);
                        verticesBB.putLong(vertexBufferInfo.addr());
                        vertexByteCountsBB.putLong(vertexBufferInfo.size());
                    }
                }

                queueBuildSourcesV3(
                        com.radiance.render.contract.RenderAbi.ENTITY_INPUT_VERSION,
                        directEntityInput,
                        coordinate.getValue(),
                        normalOffset,
                        entities,
                        filledAddress(entityHashCodeBB),
                        filledAddress(entityPosXBB),
                        filledAddress(entityPosYBB),
                        filledAddress(entityPosZBB),
                        filledAddress(entityRayTracingFlagBB),
                        filledAddress(entityPostRenderFlagBB),
                        filledAddress(entityPrebuiltBLASBB),
                        filledAddress(entityPostBB),
                        filledAddress(entityLayerCountBB),
                        filledAddress(geometryTypeBB),
                        filledAddress(geometryGroupNameBB),
                        filledAddress(geometryContentNameBB),
                        filledAddress(geometryTextureBB),
                        filledAddress(vertexFormatBB),
                        filledAddress(indexFormatBB),
                        filledAddress(vertexCountBB),
                        filledAddress(verticesBB),
                        layers == 0 ? 0L : filledAddress(vertexByteCountsBB),
                        MemoryUtil.memAddressSafe(lineStylesBB),
                        memAddress(drawColoursBB));
                requests.consumed("native.entity.sources.v3");
            }
        } finally {
            if (closeAfterBuild) {
                closeBuiltBuffers(entityRenderDataList);
                closeStorageVertexConsumerProviders(storageVertexConsumerProviders);
            }
        }
    }

    private static void closeBuiltBuffers(EntityRenderDataList entityRenderDataList) {
        for (EntityRenderData entityRenderData : entityRenderDataList) {
            for (EntityRenderLayer entityRenderLayer : entityRenderData) {
                MeshData vertexBuffer = entityRenderLayer.builtBuffer;
                if (!com.radiance.api.render.BlockEntityPublications.owns(vertexBuffer))
                    vertexBuffer.close();
            }
        }
    }

    private static void closeStorageVertexConsumerProviders(
            List<StorageVertexConsumerProvider> storageVertexConsumerProviders) {
        if (storageVertexConsumerProviders == null) {
            return;
        }

        for (StorageVertexConsumerProvider storageVertexConsumerProvider :
                storageVertexConsumerProviders) {
            if (!com.radiance.api.render.BlockEntityPublications.owns(
                    storageVertexConsumerProvider)) storageVertexConsumerProvider.close();
        }
    }

    public static native double[] inspectLineContract(
            java.nio.ByteBuffer style, java.nio.ByteBuffer vertices, int mode, int vertexCount);

    /** Reads the native wire registry and actual struct sizes without initializing a renderer. */
    public static native int[] inspectRenderAbi();

    public static native float[] inspectDrawColour(java.nio.ByteBuffer bytes, int offset);

    private static native void queueBuildSourcesV3(
            int formatAbiVersion,
            boolean directEntityInput,
            int coordinate,
            boolean normalOffset,
            int size,
            long entityHashCodes,
            long entityPosXs,
            long entityPosYs,
            long entityPosZs,
            long entityRayTracingFlags,
            long entityPostRenderFlags,
            long entityPrebuiltBLASs,
            long entityPosts,
            long entityLayerCounts,
            long geometryTypes,
            long geometryGroupNames,
            long geometryContentNames,
            long geometryTextures,
            long vertexFormats,
            long indexFormats,
            long vertexCounts,
            long vertices,
            long vertexByteCounts,
            long lineStyles,
            long drawColours);

    public static native int beginWorldMeshFrame(
            long worldToken, long frameToken, long resourceGeneration);

    public static native int beginWorldMeshStage(
            long worldToken, long frameToken, long resourceGeneration, long stageToken, int stage);

    public static native int queueWorldMeshV3(
            long worldToken,
            long frameToken,
            long resourceGeneration,
            long stageToken,
            int stage,
            int coordinate,
            double originX,
            double originY,
            double originZ,
            int sourceId,
            int rayTracingFlag,
            int geometryType,
            int textureId,
            int vertexFormat,
            int drawMode,
            int indexType,
            int vertexCount,
            int indexCount,
            long vertices,
            int vertexBytes,
            long indices,
            int indexBytes,
            int alphaMode,
            float emission,
            long shaderKey,
            long materialKey,
            long auditId,
            long lineStyle,
            float red,
            float green,
            float blue,
            float alpha);

    public static native int pollWorldMeshAudit(long auditId, boolean consumeTerminal);

    public static native void endWorldMeshStage(
            long worldToken,
            long frameToken,
            long resourceGeneration,
            long stageToken,
            boolean commit);

    public static native void endWorldMeshFrame(
            long worldToken, long frameToken, long resourceGeneration, boolean commit);

    public static native void invalidateWorldMeshGeneration(long resourceGeneration);

    public static native void build();

    /**
     * Minecraft's Font renderer selects the see-through glyph sheet by RenderType, not by the
     * caller. Keep this predicate in the capture boundary so TextDisplay can preserve that semantic
     * and name tags can deliberately discard the redundant faint glyph pass.
     */
    private static boolean isTextSeeThroughLayer(RenderType renderLayer) {
        String name = renderLayer.name;
        return name.contains("text_see_through")
                || name.contains("text_background_see_through")
                || name.contains("text_intensity_see_through");
    }

    private static boolean isTextBackgroundLayer(RenderType renderLayer) {
        return PBRVertexConsumer.normalizeTextLayerName(renderLayer.name)
                .startsWith("text_background");
    }

    /**
     * Offsets crumbling decal vertices outward along the submitted vertex normal before writing to
     * the underlying consumer, preserving visibility over rotated sublevels without disturbing
     * {@code finalPosition}'s 1e-5 native contract.
     */
    static VertexConsumer offsetCrumblingConsumer(VertexConsumer delegate) {
        return new CrumblingOffsetVertexConsumer(Objects.requireNonNull(delegate, "delegate"));
    }

    private static final class CrumblingOffsetVertexConsumer implements VertexConsumer {
        private static final float CRUMBLING_NORMAL_OFFSET = 0.002f;
        private final VertexConsumer delegate;
        private boolean pending;
        private float px;
        private float py;
        private float pz;
        private boolean hasColor;
        private int cr;
        private int cg;
        private int cb;
        private int ca;
        private boolean hasUv;
        private float tu;
        private float tv;
        private boolean hasUv1;
        private int ovU;
        private int ovV;
        private boolean hasUv2;
        private int liU;
        private int liV;

        private CrumblingOffsetVertexConsumer(VertexConsumer delegate) {
            this.delegate = delegate;
        }

        private void flushWithoutNormal() {
            delegate.addVertex(px, py, pz);
            if (hasColor) delegate.setColor(cr, cg, cb, ca);
            if (hasUv) delegate.setUv(tu, tv);
            if (hasUv1) delegate.setUv1(ovU, ovV);
            if (hasUv2) delegate.setUv2(liU, liV);
            pending = false;
        }

        @Override
        public VertexConsumer addVertex(float x, float y, float z) {
            if (pending) {
                flushWithoutNormal();
            }
            px = x;
            py = y;
            pz = z;
            pending = true;
            hasColor = false;
            hasUv = false;
            hasUv1 = false;
            hasUv2 = false;
            return this;
        }

        @Override
        public VertexConsumer setColor(int red, int green, int blue, int alpha) {
            if (!pending) {
                delegate.setColor(red, green, blue, alpha);
                return this;
            }
            cr = red;
            cg = green;
            cb = blue;
            ca = alpha;
            hasColor = true;
            return this;
        }

        @Override
        public VertexConsumer setUv(float u, float v) {
            if (!pending) {
                delegate.setUv(u, v);
                return this;
            }
            tu = u;
            tv = v;
            hasUv = true;
            return this;
        }

        @Override
        public VertexConsumer setUv1(int u, int v) {
            if (!pending) {
                delegate.setUv1(u, v);
                return this;
            }
            ovU = u;
            ovV = v;
            hasUv1 = true;
            return this;
        }

        @Override
        public VertexConsumer setUv2(int u, int v) {
            if (!pending) {
                delegate.setUv2(u, v);
                return this;
            }
            liU = u;
            liV = v;
            hasUv2 = true;
            return this;
        }

        @Override
        public VertexConsumer setNormal(float x, float y, float z) {
            if (!pending) {
                delegate.setNormal(x, y, z);
                return this;
            }
            float ox = px;
            float oy = py;
            float oz = pz;
            float len2 = x * x + y * y + z * z;
            if (Float.isFinite(len2) && len2 > 1.0e-12f) {
                float invLen = (float) (1.0 / Math.sqrt(len2));
                ox += x * invLen * CRUMBLING_NORMAL_OFFSET;
                oy += y * invLen * CRUMBLING_NORMAL_OFFSET;
                oz += z * invLen * CRUMBLING_NORMAL_OFFSET;
            }
            delegate.addVertex(ox, oy, oz);
            if (hasColor) delegate.setColor(cr, cg, cb, ca);
            if (hasUv) delegate.setUv(tu, tv);
            if (hasUv1) delegate.setUv1(ovU, ovV);
            if (hasUv2) delegate.setUv2(liU, liV);
            delegate.setNormal(x, y, z);
            pending = false;
            return this;
        }
    }

    private static String geometryGroupName(String contentName, String normalizedLayerName) {
        if (contentName.startsWith(PRIORITY_OUTLINE_CONTENT)) {
            String suffix = contentName.substring(PRIORITY_OUTLINE_CONTENT.length());
            return suffix.startsWith("/") && suffix.length() > 1
                    ? "priority_outline_" + suffix.substring(1)
                    : "priority_outline";
        }
        return normalizedLayerName;
    }

    static String priorityOutlineContent(int color) {
        int rgb = color & 0xFFFFFF;
        OutlinePaletteColor nearest = OUTLINE_PALETTE[OUTLINE_PALETTE.length - 1];
        int nearestDistance = Integer.MAX_VALUE;
        for (OutlinePaletteColor candidate : OUTLINE_PALETTE) {
            int candidateRgb = candidate.rgb();
            int dr = ARGB.red(rgb) - ARGB.red(candidateRgb);
            int dg = ARGB.green(rgb) - ARGB.green(candidateRgb);
            int db = ARGB.blue(rgb) - ARGB.blue(candidateRgb);
            int distance = dr * dr + dg * dg + db * db;
            if (distance < nearestDistance) {
                nearest = candidate;
                nearestDistance = distance;
            }
        }
        return nearest.suffix().isEmpty()
                ? PRIORITY_OUTLINE_CONTENT
                : PRIORITY_OUTLINE_CONTENT + "/" + nearest.suffix();
    }

    private static int semanticIdentity(Object owner, int semanticSalt) {
        return 31 * System.identityHashCode(owner) + semanticSalt;
    }

    private static String normalizeParticleContentName(String particleContentName) {
        if (particleContentName == null || particleContentName.isBlank()) {
            return PARTICLE_DEFAULT_CONTENT;
        }
        return particleContentName;
    }

    private record ParticleMaterialKey(
            String contentName, ParticleRenderType renderType, int emissionStep) {}

    private record OutlinePaletteColor(int rgb, String suffix) {}

    private static StorageVertexConsumerProvider particleStorage(ParticleMaterialKey key) {
        return new StorageVertexConsumerProvider(0, key.emissionStep() / 15.0F) {
            @Override
            protected DrawStateSnapshot captureDrawState(RenderType layer) {
                return VanillaParticleMaterials.captureState(layer);
            }

            @Override
            protected VertexConsumer createQuadConsumer(
                    ByteBufferBuilder allocator, RenderType layer) {
                return PBRVertexConsumer.dynamicMaterial(
                        allocator,
                        layer,
                        false,
                        SurfaceMaterial.ordinaryPolicy(
                                VanillaParticleMaterials.alphaMode(key.renderType())));
            }
        };
    }

    private static RenderType radiance$particleRenderType(ParticleRenderType particleRenderType) {
        if (particleRenderType == ParticleRenderType.TERRAIN_SHEET) {
            return RenderType.entityCutout(TextureAtlas.LOCATION_BLOCKS);
        }
        if (particleRenderType == ParticleRenderType.PARTICLE_SHEET_OPAQUE
                || particleRenderType == ParticleRenderType.PARTICLE_SHEET_LIT) {
            return RenderType.entityCutout(TextureAtlas.LOCATION_PARTICLES);
        }
        return RenderType.entityTranslucent(TextureAtlas.LOCATION_PARTICLES);
    }

    private static String resolveWeatherContentName(RenderType renderLayer) {
        ResourceLocation identifier =
                com.radiance.adapter.vanilla.VanillaMaterialAdapter.textureId(renderLayer);
        if (WEATHER_RAIN_TEXTURE.equals(identifier)) {
            return WEATHER_RAIN_CONTENT;
        }
        if (WEATHER_SNOW_TEXTURE.equals(identifier)) {
            return WEATHER_SNOW_CONTENT;
        }
        return WEATHER_DEFAULT_CONTENT;
    }

    public record EntityRenderLayer(
            RenderType renderLayer,
            MeshData builtBuffer,
            Constants.GeometryTypes geometryType,
            String contentName,
            com.radiance.render.contract.LineContract.LineOrigin lineOrigin,
            com.radiance.render.contract.DrawStateSnapshot drawState,
            com.radiance.render.contract.SourceEmission.Role sourceRole) {
        public EntityRenderLayer {
            com.radiance.client.vertex.CapturedTextureUv.apply(builtBuffer, drawState);
            if (drawState != null) drawState = drawState.withoutUvTransform();
        }

        public EntityRenderLayer(
                RenderType layer,
                MeshData buffer,
                boolean reflect,
                String content,
                com.radiance.render.contract.LineContract.LineOrigin origin,
                com.radiance.render.contract.DrawStateSnapshot state) {
            this(
                    layer,
                    buffer,
                    Constants.GeometryTypes.getGeometryType(layer, reflect),
                    content,
                    origin,
                    state,
                    com.radiance.render.contract.SourceEmission.Role.ORDINARY);
        }

        public EntityRenderLayer(
                RenderType layer,
                MeshData buffer,
                boolean reflect,
                String content,
                com.radiance.render.contract.LineContract.LineOrigin origin) {
            this(layer, buffer, reflect, content, origin, null);
        }

        public EntityRenderLayer(
                RenderType layer, MeshData buffer, boolean reflect, String content) {
            this(layer, buffer, reflect, content, null, null);
        }
    }

    public static class EntityRenderData extends ArrayList<EntityRenderLayer> {
        private StorageVertexConsumerProvider.ProceduralSource procedural;

        private final int hashCode;
        private final int rayTracingFlag;
        private final int postRenderFlag;
        private final int prebuiltBLAS;
        private final boolean post;

        /**
         * Optional orthonormal line-extrusion frame (axisX, axisY, axisZ as 9 floats). {@code null}
         * means the world axes, which keeps ordinary geometry unchanged.
         */
        private float[] lineFrame;

        private double x;
        private double y;
        private double z;

        public EntityRenderData(
                int hashCode,
                double x,
                double y,
                double z,
                int rayTracingFlag,
                int postRenderFlag,
                int prebuiltBLAS,
                boolean post) {
            this.hashCode = hashCode;
            this.x = x;
            this.y = y;
            this.z = z;
            this.rayTracingFlag = rayTracingFlag;
            this.postRenderFlag = postRenderFlag;
            this.prebuiltBLAS = prebuiltBLAS;
            this.post = post;
        }

        public double getX() {
            return x;
        }

        public void setX(double x) {
            this.x = x;
        }

        public double getY() {
            return y;
        }

        public void setY(double y) {
            this.y = y;
        }

        public double getZ() {
            return z;
        }

        public void setZ(double z) {
            this.z = z;
        }

        public int getRayTracingFlag() {
            return rayTracingFlag;
        }

        public int getPostRenderFlag() {
            return postRenderFlag;
        }

        public int getPrebuiltBLAS() {
            return prebuiltBLAS;
        }

        public int getHashCode() {
            return hashCode;
        }

        public boolean isPost() {
            return post;
        }

        public float[] getLineFrame() {
            return lineFrame;
        }

        public void setLineFrame(float[] lineFrame) {
            this.lineFrame = lineFrame;
        }
    }

    public static class EntityRenderDataList extends ArrayList<EntityRenderData> {
        private String family = "ENTITY";

        public EntityRenderDataList family(String value) {
            family = value;
            return this;
        }

        final java.util.List<com.radiance.client.vertex.RigidModelCapture.Draw> rigidDraws =
                new ArrayList<>();

        public void addRigidDraws(
                java.util.Collection<com.radiance.client.vertex.RigidModelCapture.Draw> draws) {
            for (var draw : draws) rigidDraws.add(draw);
        }

        private int totalLayersCount;

        @Override
        public boolean add(EntityRenderData entityRenderData) {
            totalLayersCount += entityRenderData.size();
            return super.add(entityRenderData);
        }

        public int getTotalLayersCount() {
            return totalLayersCount;
        }

        public int getTotalEntityCount() {
            return this.size();
        }
    }

    /**
     * {@code records}: {@code count} native {@code mcvr::rigid::SubmissionRecord}s; {@code groups}:
     * UTF-8 name pointers.
     */
}
