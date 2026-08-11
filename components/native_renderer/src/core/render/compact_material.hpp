#pragma once

#include "common/shared.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <cmath>
#include <span>
#include <vector>

namespace mcvr::compactMaterial {
inline constexpr uint64_t addressTag = RADIANCE_COMPACT_MATERIAL_STREAM;
using Material = vk::VertexFormat::MaterialVertex;
using Row = std::array<uint32_t, 4>;

template <class T>
inline bool sameBits(const T &a, const T &b) {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}

inline int fixedPoint(float value, int scale) {
    if (!(value >= 0 && value <= 1) || std::signbit(value)) return -1;
    const float scaled = value * float(scale);
    const int integer = int(scaled);
    return float(integer) == scaled ? integer : -1;
}

inline int unorm8(float value) {
    if (!(value >= 0.0f && value <= 1.0f) || std::signbit(value)) return -1;
    const int integer = int(std::lround(value * 255.0f));
    return integer >= 0 && integer <= 255 && (float(integer) / 255.0f) == value ? integer : -1;
}

inline std::vector<std::byte> pack(std::span<const Material> source) {
    if (source.size() < 4) return {};
    const auto &base = source.front();
    std::vector<Row> rows;
    rows.reserve(source.size());
    constexpr std::array<uint32_t, 4> normalBits{0u, 0x80000000u, 0x3f800000u, 0xbf800000u};
    for (const auto &vertex : source) {
        if (vertex.textureID > UINT16_MAX || !sameBits(vertex.overlayUV, base.overlayUV) ||
            !sameBits(vertex.glintUV, base.glintUV) || vertex.glintTexture != base.glintTexture ||
            !sameBits(vertex.albedoEmission, base.albedoEmission) || !sameBits(vertex.lightUV, base.lightUV) ||
            vertex.emissiveOverlayTextureID != base.emissiveOverlayTextureID)
            return {};
        uint32_t normal = 0;
        for (int axis = 0; axis < 3; ++axis) {
            const auto value = std::bit_cast<uint32_t>(vertex.norm[axis]);
            size_t code = 0;
            while (code < normalBits.size() && normalBits[code] != value) ++code;
            if (code == normalBits.size()) return {};
            normal |= uint32_t(code) << (axis * 2);
        }
        const int u = fixedPoint(vertex.textureUV.x, 32768), v = fixedPoint(vertex.textureUV.y, 32768);
        if (u < 0 || v < 0) return {};
        uint32_t colour = 0;
        const bool sharedColour = sameBits(vertex.colorLayer, base.colorLayer);
        if (!sharedColour) {
            for (int channel = 0; channel < 4; ++channel) {
                const int code = unorm8(vertex.colorLayer[channel]);
                if (code < 0) return {};
                colour |= uint32_t(code) << (channel * 8);
            }
        }
        rows.push_back({vertex.textureID | (normal << 16) | (sharedColour ? 1u << 22 : 0), colour,
                        uint32_t(u) | (uint32_t(v) << 16), vertex.packedData});
    }
    std::vector<std::byte> bytes(sizeof(Material) + rows.size() * sizeof(Row));
    std::memcpy(bytes.data(), &base, sizeof(base));
    std::memcpy(bytes.data() + sizeof(Material), rows.data(), rows.size() * sizeof(Row));
    return bytes;
}

inline Material decode(Material base, Row row) {
    constexpr std::array<uint32_t, 4> normalBits{0u, 0x80000000u, 0x3f800000u, 0xbf800000u};
    base.textureID = row[0] & 65535u;
    for (int axis = 0; axis < 3; ++axis)
        base.norm[axis] = std::bit_cast<float>(normalBits[(row[0] >> (16 + axis * 2)) & 3u]);
    if ((row[0] & (1u << 22)) == 0)
        for (int channel = 0; channel < 4; ++channel)
            base.colorLayer[channel] = float((row[1] >> (channel * 8)) & 255u) / 255.0f;
    base.textureUV = glm::vec2(row[2] & 65535u, row[2] >> 16) * (1.0f / 32768.0f);
    base.packedData = row[3];
    return base;
}
} // namespace mcvr::compactMaterial
