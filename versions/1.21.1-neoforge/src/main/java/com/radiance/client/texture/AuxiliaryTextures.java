package com.radiance.client.texture;

import com.mojang.blaze3d.platform.NativeImage;
import com.mojang.blaze3d.platform.TextureUtil;
import com.radiance.client.option.Options;
import com.radiance.client.proxy.vulkan.TextureProxy;
import com.radiance.mixin_related.extensions.vanilla_resource_tracker.INativeImageExt;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.util.HashMap;
import java.util.Map;
import java.util.Objects;
import net.minecraft.client.renderer.texture.SpriteLoader;
import net.minecraft.client.renderer.texture.atlas.SpriteSource;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.server.packs.resources.Resource;
import net.minecraft.server.packs.resources.ResourceManager;
import org.lwjgl.system.MemoryUtil;

public enum AuxiliaryTextures {
    SPECULAR("specular", "_s", TextureTracker.GLID2SpecularGLID),
    NORMAL("normal", "_n", TextureTracker.GLID2NormalGLID),
    FLAG("flag", "_f", TextureTracker.GLID2FlagGLID);

    private static final AuxiliaryTextures[] ALL_TEXTURES = values();
    private static final Object DECODED_IMAGE_CACHE_LOCK = new Object();
    private static Map<CacheKey, CacheEntry> decoded = Map.of();
    private static long requestedEpoch;
    private static final boolean FILTER_METAL_ROUGHNESS =
            Boolean.getBoolean("radiance.filterMetalRoughness");
    private final String suffix;
    private final String name;
    private final Map<Integer, Integer> GLIDMapping;

    AuxiliaryTextures(String name, String suffix, Map<Integer, Integer> GLIDMapping) {
        this.suffix = suffix;
        this.name = name;
        this.GLIDMapping = GLIDMapping;
    }

    public static void atlasReady(int id, SpriteLoader.Preparations atlas) {
        var history = new AtlasMaterials(atlas.regions().size(), atlas.mipLevel());
        for (var sprite : atlas.regions().values()) {
            history.add(
                    sprite.getX(),
                    sprite.getY(),
                    sprite.contents().width(),
                    sprite.contents().height());
        }
        TextureProxy.TASKS.setAtlas(id, history);
    }

    public static boolean isAuxiliaryTexture(ResourceLocation identifier) {
        if (identifier == null) {
            return false;
        }

        String path = identifier.getPath();
        int dotIndex = path.lastIndexOf('.');
        String baseName = (dotIndex != -1) ? path.substring(0, dotIndex) : path;

        for (var texture : ALL_TEXTURES) if (texture.matchesSuffix(baseName)) return true;
        return false;
    }

    public static boolean shouldSkipAtlasSprite(
            ResourceManager resourceManager, ResourceLocation spriteId) {
        String spritePath = spriteId.getPath();
        for (AuxiliaryTextures auxiliaryTexture : ALL_TEXTURES) {
            if (!auxiliaryTexture.matchesSuffix(spritePath)) {
                continue;
            }

            ResourceLocation baseSpriteId = auxiliaryTexture.toBaseSpriteId(spriteId);
            if (resourceManager
                    .getResource(SpriteSource.TEXTURE_ID_CONVERTER.idToFile(baseSpriteId))
                    .isPresent()) {
                return true;
            }
        }

        return false;
    }

    public static void loadAndUpload(
            NativeImage source,
            INativeImageExt sourceExt,
            int level,
            int offsetX,
            int offsetY,
            int unpackSkipPixels,
            int unpackSkipRows,
            int regionWidth,
            int regionHeight,
            boolean blur) {
        int targetId = sourceExt.radiance$getTargetID();
        ResourceLocation identifier = sourceExt.radiance$getIdentifier();
        if (regionWidth == 0 || regionHeight == 0) return;
        if (regionWidth < 0
                || regionHeight < 0
                || unpackSkipPixels < 0
                || unpackSkipRows < 0
                || (long) unpackSkipPixels + regionWidth > source.getWidth()
                || (long) unpackSkipRows + regionHeight > source.getHeight())
            throw new IllegalArgumentException("Auxiliary upload exceeds source image");

        if (identifier == null || isAuxiliaryTexture(identifier)) return;
        var texture = TextureTracker.GLID2Texture.get(targetId);
        var atlas = TextureProxy.TASKS.atlas(targetId);
        var tile =
                atlas == null
                        ? null
                        : atlas.tile(level, offsetX, offsetY, regionWidth, regionHeight);
        var format = source.format();
        String path = identifier.getPath();
        boolean lookupMaterial =
                path.contains("textures/block")
                        || path.contains("textures/item")
                        || path.contains("textures/entity")
                        || path.contains("textures/models")
                        || path.contains("textures/particle")
                        || path.contains("textures/font");
        for (AuxiliaryTextures layer : ALL_TEXTURES) {
            int id = layer.ensureTarget(targetId, texture);
            boolean emission = level == 0 && layer == SPECULAR && Options.collectChunkEmission;
            AtlasMaterials.Region region;
            NativeImage pixels = null;
            EmissionRecorder.TileUpdate lighting = null;
            boolean upload;
            try {
                synchronized (DECODED_IMAGE_CACHE_LOCK) {
                    var image =
                            lookupMaterial
                                    ? layer.getPreparedEntry(identifier).getImage(level)
                                    : null;
                    int presence = layer == FLAG && format.hasGreen() ? presence(identifier) : 0;
                    region =
                            new AtlasMaterials.Region(
                                    TextureTracker.GLID2Texture.get(id),
                                    image,
                                    format,
                                    unpackSkipPixels,
                                    unpackSkipRows,
                                    presence);
                    upload = tile == null || tile.changed(layer, region);
                    if (!upload && !emission) continue;

                    // Albedo can animate under a fixed emission map. Always publish that light
                    // update. Borrow a decoded region only while the reload lock protects it.
                    boolean direct =
                            emission
                                    && image != null
                                    && image.format() == format
                                    && region.x() + regionWidth <= image.getWidth()
                                    && region.y() + regionHeight <= image.getHeight();
                    if (upload || (emission && image != null && !direct))
                        pixels = layer.prepare(region, regionWidth, regionHeight);
                    if (emission) {
                        lighting =
                                EmissionRecorder.buildTileUpdate(
                                        targetId,
                                        source,
                                        direct ? image : image == null ? null : pixels,
                                        offsetX,
                                        offsetY,
                                        unpackSkipPixels,
                                        unpackSkipRows,
                                        regionWidth,
                                        regionHeight,
                                        direct ? region.x() : 0,
                                        direct ? region.y() : 0);
                    }
                }
                if (lighting != null) TextureProxy.uploadEmissionTile(lighting);
                if (pixels != null
                        && com.radiance.api.audit.RenderAuditBridge.accepts("CHUNK_PERF")) {
                    com.radiance.api.audit.RenderAuditBridge.counter(
                            "CHUNK_PERF",
                            "AUXILIARY_SOURCE_BYTES",
                            (long) source.getWidth() * source.getHeight() * format.components(),
                            "");
                    com.radiance.api.audit.RenderAuditBridge.counter(
                            "CHUNK_PERF",
                            "AUXILIARY_PREPARED_BYTES",
                            (long) regionWidth * regionHeight * format.components(),
                            "");
                }
                if (upload) {
                    ((INativeImageExt) (Object) pixels).radiance$setTargetID(id);
                    pixels.upload(
                            level, offsetX, offsetY, 0, 0, regionWidth, regionHeight, false, false);
                    if (tile != null) tile.uploaded(layer, region);
                }
            } finally {
                if (pixels != null) pixels.close();
            }
        }
    }

    private int ensureTarget(int base, TextureTracker.Texture texture) {
        Integer id = GLIDMapping.get(base);
        if (id == null) {
            id = TextureProxy.generateTextureId();
            prepareTarget(id, texture);
            TextureTracker.mapAuxiliary(GLIDMapping, base, id);
            ResourceReloadCoordinator.markAuxiliaryTexturePrepared(id);
        } else {
            var target = TextureTracker.GLID2Texture.get(id);
            if (ResourceReloadCoordinator.claimAuxiliaryTexture(id)
                    || texture.width() != target.width()
                    || texture.height() != target.height()
                    || texture.maxLayer() != target.maxLayer()
                    || texture.format() != target.format()) prepareTarget(id, texture);
        }
        return id;
    }

    private static void prepareTarget(int id, TextureTracker.Texture texture) {
        TextureUtil.prepareImage(
                texture.format().getNativeImageInternalFormat(),
                id,
                texture.maxLayer(),
                texture.width(),
                texture.height());
    }

    private static int presence(ResourceLocation identifier) {
        return (SPECULAR.getPreparedEntry(identifier).isMissing() ? 0 : 1)
                | (NORMAL.getPreparedEntry(identifier).isMissing() ? 0 : 2);
    }

    /**
     * Dynamic glyph writers bypass NativeImage.upload. Clear every auxiliary atlas region they
     * reuse so no material data from a previous glyph can leak into the new one.
     */
    public static void clearDynamicRegion(
            int targetId, int offsetX, int offsetY, int width, int height) {
        TextureProxy.TASKS.setAtlas(targetId, null);
        clearMappedRegion(
                TextureTracker.GLID2SpecularGLID, targetId, offsetX, offsetY, width, height);
        clearMappedRegion(
                TextureTracker.GLID2NormalGLID, targetId, offsetX, offsetY, width, height);
        clearMappedRegion(TextureTracker.GLID2FlagGLID, targetId, offsetX, offsetY, width, height);
    }

    private static void clearMappedRegion(
            Map<Integer, Integer> mapping,
            int targetId,
            int offsetX,
            int offsetY,
            int width,
            int height) {
        Integer auxiliaryTargetId = mapping.get(targetId);
        if (auxiliaryTargetId == null) {
            return;
        }
        TextureTracker.Texture texture = TextureTracker.GLID2Texture.get(auxiliaryTargetId);
        if (texture == null) {
            return;
        }
        uploadConstantRegion(
                auxiliaryTargetId, 0, offsetX, offsetY, width, height, texture.channel(), 0);
    }

    private boolean matchesSuffix(String path) {
        return path.endsWith(suffix);
    }

    private ResourceLocation toBaseSpriteId(ResourceLocation spriteId) {
        String spritePath = spriteId.getPath();
        return spriteId.withPath(spritePath.substring(0, spritePath.length() - suffix.length()));
    }

    ResourceLocation baseResource(ResourceLocation auxiliaryIdentifier) {
        String path = auxiliaryIdentifier.getPath();
        if (this == FLAG) {
            path = path.replaceFirst("^textures/flag/", "textures/");
        }

        int dotIndex = path.lastIndexOf('.');
        if (dotIndex <= 0) {
            throw new IllegalArgumentException("Unexpected auxiliary path: " + auxiliaryIdentifier);
        }
        String baseName = path.substring(0, dotIndex);
        if (!baseName.endsWith(suffix)) {
            throw new IllegalArgumentException("Unexpected auxiliary path: " + auxiliaryIdentifier);
        }
        baseName = baseName.substring(0, baseName.length() - suffix.length());
        return auxiliaryIdentifier.withPath(baseName + path.substring(dotIndex));
    }

    private CacheEntry getPreparedEntry(ResourceLocation identifier) {
        return decoded.getOrDefault(new CacheKey(this, identifier), CacheEntry.MISSING);
    }

    private static void uploadConstantRegion(
            int targetId,
            int level,
            int offsetX,
            int offsetY,
            int width,
            int height,
            int channels,
            int value) {
        if (width <= 0 || height <= 0 || channels <= 0) {
            return;
        }
        int byteCount = Math.multiplyExact(Math.multiplyExact(width, height), channels);
        ByteBuffer pixels = MemoryUtil.memAlloc(byteCount);
        try {
            MemoryUtil.memSet(MemoryUtil.memAddress(pixels), value & 0xFF, byteCount);
            TextureProxy.queueUpload(
                    MemoryUtil.memAddress(pixels),
                    byteCount,
                    width,
                    targetId,
                    0,
                    0,
                    offsetX,
                    offsetY,
                    width,
                    height,
                    level);
        } finally {
            MemoryUtil.memFree(pixels);
        }
    }

    private static long pointer(NativeImage image) {
        return ((com.radiance.mixin_related.extensions.vulkan_render_integration.INativeImageExt)
                        (Object) image)
                .radiance$getPointer();
    }

    private NativeImage prepare(AtlasMaterials.Region region, int width, int height) {
        NativeImage image = region.image();
        NativeImage.Format format = region.format();
        NativeImage result = new NativeImage(format, width, height, false);
        try {
            long data = pointer(result);
            int stride = format.components();
            AuxiliaryPixelRegion.copy(
                    data,
                    width,
                    height,
                    stride,
                    image == null ? 0 : pointer(image),
                    image == null ? 0 : image.getWidth(),
                    image == null ? 0 : image.getHeight(),
                    image == null ? 0 : image.format().components(),
                    region.x(),
                    region.y(),
                    this == NORMAL && format.hasAlpha() ? 255 << format.alphaOffset() : 0);
            if (this == FLAG && format.hasGreen()) {
                long channel = data + format.greenOffset() / 8;
                for (int pixel = 0; pixel < width * height; pixel++, channel += stride) {
                    MemoryUtil.memPutByte(
                            channel,
                            (byte) ((MemoryUtil.memGetByte(channel) & ~3) | region.presence()));
                }
            }
            return result;
        } catch (Throwable failure) {
            result.close();
            throw failure;
        }
    }

    static AuxiliaryTextures classifyAuxiliaryResource(ResourceLocation id) {
        String path = id.getPath();
        if (!path.endsWith(".png")) {
            return null;
        }
        if (isTrackedFlagPath(path) && path.endsWith(FLAG.suffix + ".png")) {
            return FLAG;
        }
        if (isTrackedTexturePath(path) && path.endsWith(SPECULAR.suffix + ".png")) {
            return SPECULAR;
        }
        if (isTrackedTexturePath(path) && path.endsWith(NORMAL.suffix + ".png")) {
            return NORMAL;
        }
        return null;
    }

    static CacheEntry readLayer(
            CacheKey key, Resource resource, NativeImage base, NativeImage normal) {
        if (resource == null) return CacheEntry.MISSING;
        CacheEntry result = null;
        try (InputStream input = resource.open()) {
            result = decodeAuxiliaryStream(key, input, base, normal);
            return result;
        } catch (IOException | RuntimeException failure) {
            if (result != null) result.close();
            return missingFallback(key, failure);
        }
    }

    public static CacheEntry decodeAuxiliaryStream(
            CacheKey cacheKey, InputStream inputStream, NativeImage base, NativeImage normal) {
        Objects.requireNonNull(cacheKey, "cacheKey");
        Objects.requireNonNull(inputStream, "inputStream");
        NativeImage image = null;
        NativeImage[] levels = null;
        boolean ready = false;
        try {
            image = NativeImage.read(inputStream);
            if (image == null) {
                throw new IOException("Decoded null auxiliary image for " + cacheKey.identifier());
            }

            levels = MipmapUtil.buildMipmapChain(image, cacheKey.texture(), base);
            if (FILTER_METAL_ROUGHNESS
                    && cacheKey.texture() == SPECULAR
                    && base != null
                    && base.format() == NativeImage.Format.RGBA
                    && image.format() == NativeImage.Format.RGBA) {
                MipmapUtil.filterMetalRoughness(levels, normal, base);
            }
            var result = new CacheEntry(levels);
            ready = true;
            return result;
        } catch (IOException | RuntimeException failure) {
            return missingFallback(cacheKey, failure);
        } finally {
            if (!ready) {
                if (levels != null) for (var level : levels) level.close();
                else if (image != null) image.close();
            }
        }
    }

    private static CacheEntry missingFallback(CacheKey cacheKey, Throwable failure) {
        String reason =
                "Corrupt or unreadable auxiliary LabPBR texture ("
                        + cacheKey.texture().name
                        + "): "
                        + cacheKey.identifier()
                        + " ("
                        + failure.getMessage()
                        + ")";
        com.radiance.client.RadianceClient.LOGGER.warn(reason);
        com.radiance.client.render.RenderFailures.recordFailure(
                new com.radiance.client.render.RenderFailures.Failure(
                        com.radiance.client.render.RenderFailures.Boundary
                                .BAD_RESOURCE_LABPBR_FALLBACK,
                        cacheKey.identifier().toString(),
                        "auxiliary_texture_decode",
                        reason));
        return CacheEntry.MISSING;
    }

    private static boolean isTrackedTexturePath(String path) {
        return path.startsWith("textures/block/")
                || path.startsWith("textures/item/")
                || path.startsWith("textures/entity/")
                || path.startsWith("textures/models/")
                || path.startsWith("textures/particle/")
                || path.startsWith("textures/font/");
    }

    private static boolean isTrackedFlagPath(String path) {
        return path.startsWith("textures/flag/block/")
                || path.startsWith("textures/flag/item/")
                || path.startsWith("textures/flag/entity/")
                || path.startsWith("textures/flag/models/")
                || path.startsWith("textures/flag/particle/")
                || path.startsWith("textures/flag/font/");
    }

    public record CacheKey(AuxiliaryTextures texture, ResourceLocation identifier) {}

    public static final class CacheEntry implements AutoCloseable {

        public static final CacheEntry MISSING = new CacheEntry(null);

        private final NativeImage[] levels;

        private CacheEntry(NativeImage[] levels) {
            this.levels = levels;
        }

        public boolean isMissing() {
            return this == MISSING || levels == null || levels.length == 0;
        }

        public NativeImage getImage(int level) {
            if (levels == null || levels.length == 0) {
                return null;
            }
            return levels[Math.min(level, levels.length - 1)];
        }

        @Override
        public void close() {
            if (levels != null) for (var level : levels) level.close();
        }
    }

    // Until publication the batch owns every decoded image, including tasks
    // finishing after a rejected or cancelled reload.
    static final class PreparedImages implements AutoCloseable {
        private final long epoch;
        private Map<CacheKey, CacheEntry> entries = new HashMap<>();

        PreparedImages() {
            synchronized (DECODED_IMAGE_CACHE_LOCK) {
                epoch = ++requestedEpoch;
            }
        }

        synchronized void add(CacheKey key, CacheEntry entry) {
            if (entry.isMissing()) return;
            if (entries == null) entry.close();
            else entries.put(key, entry);
        }

        synchronized void publish() {
            synchronized (DECODED_IMAGE_CACHE_LOCK) {
                if (entries == null || epoch != requestedEpoch) return;
                var previous = decoded;
                decoded = entries;
                entries = previous;
            }
            close();
        }

        @Override
        public synchronized void close() {
            if (entries != null) {
                entries.values().forEach(CacheEntry::close);
                entries = null;
            }
        }
    }
}
