#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <vulkan/vulkan_core.h>

namespace mcvr {
struct TextureUploadRegion {
    size_t sourceOffset, sourceStride, rowBytes, rows, packedBytes;

    static TextureUploadRegion checked(
        size_t sourceBytes, uint32_t rowPixels, int x, int y, uint32_t width, uint32_t height, uint32_t bytesPerPixel) {
        if (x < 0 || y < 0 || !width || !height || !bytesPerPixel || uint64_t(x) + width > rowPixels)
            throw std::invalid_argument("Invalid texture upload rectangle");
        const uint64_t stride = uint64_t(rowPixels) * bytesPerPixel;
        const uint64_t row = uint64_t(width) * bytesPerPixel;
        // Bounds expressed as division/subtraction so hostile dimensions cannot wrap.
        if (uint64_t(y) > sourceBytes / stride) throw std::out_of_range("Texture upload exceeds source allocation");
        const uint64_t offset = uint64_t(y) * stride + uint64_t(x) * bytesPerPixel;
        if (offset > sourceBytes || row > sourceBytes - offset ||
            uint64_t(height - 1) > (sourceBytes - offset - row) / stride)
            throw std::out_of_range("Texture upload exceeds source allocation");
        return {size_t(offset), size_t(stride), size_t(row), height, size_t(row * height)};
    }

    void copy(void *destination, const void *source) const {
        if (!destination || !source) throw std::invalid_argument("Null texture upload memory");
        auto *dst = static_cast<uint8_t *>(destination);
        auto *src = static_cast<const uint8_t *>(source) + sourceOffset;
        if (rowBytes == sourceStride) {
            std::memcpy(dst, src, packedBytes);
        } else {
            for (size_t y = 0; y < rows; ++y) std::memcpy(dst + y * rowBytes, src + y * sourceStride, rowBytes);
        }
    }
};

// Queued textures use uncompressed 2D color regions of one array layer.
inline bool textureUploadDestinationsOverlap(const VkBufferImageCopy &a, const VkBufferImageCopy &b) {
    return a.imageSubresource.mipLevel == b.imageSubresource.mipLevel &&
           a.imageOffset.x < int64_t(b.imageOffset.x) + b.imageExtent.width &&
           b.imageOffset.x < int64_t(a.imageOffset.x) + a.imageExtent.width &&
           a.imageOffset.y < int64_t(b.imageOffset.y) + b.imageExtent.height &&
           b.imageOffset.y < int64_t(a.imageOffset.y) + a.imageExtent.height;
}

template <class Record>
void forEachTextureUploadBatch(std::span<const VkBufferImageCopy> regions, Record record) {
    // Bound comparisons per region for long streams of disjoint subimage updates.
    constexpr size_t maxBatchRegions = 64;
    while (!regions.empty()) {
        size_t count = 1;
        for (; count < regions.size() && count < maxBatchRegions; ++count) {
            if (std::ranges::any_of(regions.first(count), [&](const auto &previous) {
                    return textureUploadDestinationsOverlap(previous, regions[count]);
                }))
                break;
        }
        record(regions.first(count));
        regions = regions.subspan(count);
    }
}
} // namespace mcvr
