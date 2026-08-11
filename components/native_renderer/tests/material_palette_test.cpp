#include "core/render/material_palette.hpp"
#include "core/render/compact_material.hpp"
#include <iostream>

using Material = std::array<uint32_t, 20>;
void check(bool value) {
    if (!value) throw std::runtime_error("Lossless material dictionary");
}
void roundtrip(const std::vector<Material> &source, bool encoded) {
    const auto packed = mcvr::materialPalette::pack<Material>(source);
    check(packed.dictionary == encoded);
    for (size_t i = 0; i < source.size(); ++i) {
        size_t offset = i * sizeof(Material);
        if (packed.dictionary) {
            uint32_t paletteOffset, index;
            std::memcpy(&paletteOffset, packed.bytes.data(), 4);
            std::memcpy(&index, packed.bytes.data() + 16 + i * 4, 4);
            offset = paletteOffset * 4 + index * sizeof(Material);
        }
        check(std::memcmp(&source[i], packed.bytes.data() + offset, sizeof(Material)) == 0);
    }
}
int main() {
    roundtrip({}, false);
    roundtrip(std::vector<Material>(4), false);
    std::vector<Material> repeated(1024);
    for (size_t i = 0; i < repeated.size(); ++i) {
        for (size_t j = 0; j < 20; ++j) repeated[i][j] = uint32_t((i % 13) * 97 + j);
        repeated[i][0] = (i % 13) == 0 ? 0x80000000U : (i % 13) == 1 ? 0U : 0x7fc00000U + uint32_t(i % 13);
    }
    roundtrip(repeated, true); // signed zero and distinct NaN payloads are not merged.
    auto changed = repeated;
    changed[500][18] ^= 1;
    roundtrip(changed, true);
    std::vector<Material> unique(1024);
    for (size_t i = 0; i < unique.size(); ++i) unique[i][0] = uint32_t(i);
    roundtrip(unique, false);
    auto old = mcvr::materialPalette::pack<Material>(repeated);
    auto next = mcvr::materialPalette::pack<Material>(changed);
    check(old.bytes != next.bytes); // independent immutable publication payloads.
    using Compact = mcvr::compactMaterial::Material;
    std::vector<Compact> standard(8, Compact{});
    for (size_t i = 0; i < standard.size(); ++i) {
        auto &vertex = standard[i];
        vertex.textureID = uint32_t(i + 1);
        vertex.norm = {-0.0f, -1.0f, 0.0f};
        vertex.textureUV = {float(i) / 4096.0f, 1.0f};
        vertex.packedData = uint32_t(i * 2 + 1);
        vertex.colorLayer =
            i % 2 ? glm::vec4(3.0f / 255.0f, 127.0f / 255.0f, 183.0f / 255.0f, 0.0f) : glm::vec4(0.1f, 0.3f, 1, 1);
        vertex.lightUV = {240, 112};
    }
    const auto compact = mcvr::compactMaterial::pack(standard);
    check(compact.size() == sizeof(Compact) + standard.size() * 16);
    for (size_t i = 0; i < standard.size(); ++i) {
        mcvr::compactMaterial::Row row;
        std::memcpy(row.data(), compact.data() + sizeof(Compact) + i * sizeof(row), sizeof(row));
        auto result = mcvr::compactMaterial::decode(standard.front(), row);
        check(mcvr::compactMaterial::sameBits(result.norm, standard[i].norm));
        check(mcvr::compactMaterial::sameBits(result.colorLayer, standard[i].colorLayer));
        check(result.textureID == standard[i].textureID && result.textureUV == standard[i].textureUV &&
              result.packedData == standard[i].packedData && result.lightUV == standard[i].lightUV);
    }
    std::vector<Compact> allBytes(256, Compact{});
    for (uint32_t b = 0; b < allBytes.size(); ++b) {
        allBytes[b].textureID = 7;
        allBytes[b].norm = {0.0f, 1.0f, 0.0f};
        allBytes[b].textureUV = {0.5f, 0.5f};
        allBytes[b].colorLayer = {float(b) / 255.0f, float(255u - b) / 255.0f, float((b * 7u) & 255u) / 255.0f,
                                  float((b * 13u) & 255u) / 255.0f};
    }
    const auto packedAllBytes = mcvr::compactMaterial::pack(allBytes);
    check(packedAllBytes.size() == sizeof(Compact) + allBytes.size() * 16);
    for (size_t b = 0; b < allBytes.size(); ++b) {
        mcvr::compactMaterial::Row row;
        std::memcpy(row.data(), packedAllBytes.data() + sizeof(Compact) + b * sizeof(row), sizeof(row));
        auto result = mcvr::compactMaterial::decode(allBytes.front(), row);
        check(mcvr::compactMaterial::sameBits(result.colorLayer, allBytes[b].colorLayer));
    }
    {
        auto invalidHalf = standard;
        invalidHalf[1].colorLayer.x = 0.5f;
        check(mcvr::compactMaterial::pack(invalidHalf).empty());
        auto invalidNegZero = standard;
        invalidNegZero[1].colorLayer.x = -0.0f;
        check(mcvr::compactMaterial::pack(invalidNegZero).empty());
    }
    standard.back().textureUV.y = 0.1f;
    check(mcvr::compactMaterial::pack(standard).empty());
    std::cout << "Material exact-bit dictionary/direct fallback, replacement and 16-byte layout PASS\n";
}
