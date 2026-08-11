package com.radiance.client.texture;

import com.mojang.blaze3d.platform.NativeImage;
import com.radiance.client.constant.VulkanConstants;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicLong;
import net.minecraft.resources.ResourceLocation;

public class TextureTracker {

    public static Map<ResourceLocation, Integer> textureID2GLID = new ConcurrentHashMap<>();
    public static Map<Integer, Texture> GLID2Texture = new ConcurrentHashMap<>();
    private static final Map<Integer, Integer> SPECULAR = new ConcurrentHashMap<>();
    private static final Map<Integer, Integer> NORMAL = new ConcurrentHashMap<>();
    private static final Map<Integer, Integer> FLAG = new ConcurrentHashMap<>();
    private static final AtomicLong MAPPING_REVISION = new AtomicLong();

    public static final Map<Integer, Integer> GLID2SpecularGLID =
            java.util.Collections.unmodifiableMap(SPECULAR);
    public static final Map<Integer, Integer> GLID2NormalGLID =
            java.util.Collections.unmodifiableMap(NORMAL);
    public static final Map<Integer, Integer> GLID2FlagGLID =
            java.util.Collections.unmodifiableMap(FLAG);

    public static long mappingRevision() {
        return MAPPING_REVISION.get();
    }

    static void mapAuxiliary(Map<Integer, Integer> view, int textureId, int auxiliaryId) {
        Map<Integer, Integer> mapping;
        if (view == GLID2SpecularGLID) mapping = SPECULAR;
        else if (view == GLID2NormalGLID) mapping = NORMAL;
        else if (view == GLID2FlagGLID) mapping = FLAG;
        else throw new IllegalArgumentException("Unknown auxiliary texture mapping");
        if (!Objects.equals(mapping.put(textureId, auxiliaryId), auxiliaryId)) {
            MAPPING_REVISION.incrementAndGet();
        }
    }

    public static void release(int textureId) {
        textureID2GLID.entrySet().removeIf(entry -> entry.getValue() == textureId);
        GLID2Texture.remove(textureId);
        boolean changed = removeAuxiliaryReference(SPECULAR, textureId);
        changed |= removeAuxiliaryReference(NORMAL, textureId);
        changed |= removeAuxiliaryReference(FLAG, textureId);
        if (changed) MAPPING_REVISION.incrementAndGet();
    }

    private static boolean removeAuxiliaryReference(Map<Integer, Integer> mapping, int textureId) {
        return mapping.entrySet()
                .removeIf(entry -> entry.getKey() == textureId || entry.getValue() == textureId);
    }

    public record Texture(
            int width, int height, int channel, VulkanConstants.VkFormat format, int maxLayer) {

        public Texture {
            if (width <= 0 || height <= 0 || channel <= 0 || maxLayer < 0) {
                throw new IllegalArgumentException(
                        "Invalid texture width, height, channel, or maxLayer: "
                                + width
                                + ", "
                                + height
                                + ", "
                                + channel
                                + ", "
                                + maxLayer);
            }
        }

        public Texture(int width, int height, NativeImage.InternalGlFormat format, int maxLayer) {
            this(width, height, getChannel(format), getFormat(format), maxLayer);
        }

        private static int getChannel(NativeImage.InternalGlFormat internalFormat) {
            return switch (internalFormat) {
                case RGBA -> 4;
                case RGB -> 3;
                case RG -> 2;
                case RED -> 1;
                default ->
                        throw new IllegalArgumentException(
                                "Unknown internal format: " + internalFormat);
            };
        }

        private static VulkanConstants.VkFormat getFormat(
                NativeImage.InternalGlFormat internalFormat) {
            return switch (internalFormat) {
                case RGBA -> VulkanConstants.VkFormat.VK_FORMAT_R8G8B8A8_UNORM;
                case RGB -> VulkanConstants.VkFormat.VK_FORMAT_R8G8B8_UNORM;
                case RG -> VulkanConstants.VkFormat.VK_FORMAT_R8G8_UNORM;
                case RED -> VulkanConstants.VkFormat.VK_FORMAT_R8_UNORM;
            };
        }
    }
}
