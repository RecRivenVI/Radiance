#pragma once
#include "common/shared.hpp"
#include "core/render/material_faces.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace mcvr::surface {
struct LayerSourceTriangle {
    std::array<vk::VertexFormat::PBRVertex, 3> vertices;
    uint32_t faces, primitivePolicy, sourceGeometry, sourcePrimitive, additiveTexture;
};
struct SurfaceLayers {
    std::vector<std::vector<std::vector<LayerSourceTriangle>>> primitives;
    std::vector<size_t> removedGeometries;
    uint64_t topologyKey = 0;
    size_t attachedTriangles = 0;
};
inline bool ordinaryLayerVertex(const vk::VertexFormat::PBRVertex &v) {
    const auto mode = v.alphaMode & abi::PACKED_ALPHA_MASK;
    return (mode == abi::ALPHA_OPAQUE || mode == abi::ALPHA_CUTOUT || mode == abi::ALPHA_CUTOUT_LOW ||
            mode == abi::ALPHA_CUTOUT_EPSILON || mode == abi::ALPHA_COVERAGE) &&
           ((v.alphaMode >> abi::SOURCE_ALPHA_RULE_SHIFT) & abi::SOURCE_ALPHA_RULE_MASK) !=
               abi::SOURCE_ALPHA_PRE_GLOBAL_LOW &&
           v.useColorLayer <= 1 && v.useNorm <= 1 && v.useTexture && v.textureID > 0 &&
           v.textureID <= abi::EYE_TEXTURE_MASK;
}
inline vk::VertexFormat::PBRVertex layerVertex(vk::VertexFormat::PBRVertex v, glm::vec4 draw) {
    const auto colour = v.useColorLayer ? v.colorLayer : glm::vec4(1);
    v.colorLayer = colour * draw;
    v.useColorLayer = 1;
    return v;
}

// The same physical, same-oriented triangle can carry several independently UV-mapped
// source draws. Reverse twins remain separate interfaces owned by the topology contract.
inline SurfaceLayers composeSurfaceLayers(std::vector<uint32_t> &flags,
                                          std::vector<std::vector<vk::VertexFormat::PBRVertex>> &vertices,
                                          std::vector<std::vector<uint32_t>> &indices,
                                          std::vector<glm::vec4> &drawColours,
                                          const std::vector<std::vector<uint32_t>> &vertexPolicies,
                                          std::span<const uint8_t> qualified = {},
                                          std::span<const uint32_t> eyes = {},
                                          std::span<const glm::vec4> eyeColours = {}) {
    const size_t count = vertices.size();
    if (flags.size() != count || indices.size() != count || drawColours.size() != count ||
        vertexPolicies.size() != count || (!qualified.empty() && qualified.size() != count))
        throw std::invalid_argument("Surface layer column mismatch");
    if ((!eyes.empty() && eyes.size() != count) || (!eyeColours.empty() && eyeColours.size() != count))
        throw std::invalid_argument("Surface emission column mismatch");

    SurfaceLayers result;
    size_t capacity = 0;
    for (const auto &mesh : indices) {
        if (mesh.size() % 3) throw std::invalid_argument("Layered surface requires complete triangles");
        capacity += mesh.size() / 3;
    }
    if (capacity == 0) return result;
    if (capacity > UINT32_MAX) throw std::length_error("Surface layer primitive limit");
    if (count < 2 ||
        (!qualified.empty() && std::count_if(qualified.begin(), qualified.end(), [](auto x) { return x != 0; }) < 2))
        return result;
    if (std::none_of(eyes.begin(), eyes.end(), [](auto v) { return v != 0; })) eyes = {};
    using Point = std::array<uint32_t, 3>;
    using Key = std::array<Point, 3>;
    using Order = std::array<uint32_t, 3>;
    struct Owner {
        Key key;
        uint64_t signature;
        uint32_t geometry, primitive;
        uint8_t first;
        bool blocked;
    };
    struct Match {
        uint32_t owner, geometry, primitive, shift;
    };
    std::vector<Owner> owners;
    std::vector<Match> matches;
    owners.reserve(capacity);
    const size_t slots = std::bit_ceil(2 * capacity);
    std::vector<uint32_t> table(slots, UINT32_MAX);
    const auto order = [&](size_t g, size_t p, size_t shift = 0) -> Order {
        const auto *corners = indices[g].data() + p * 3;
        return {corners[shift], corners[(shift + 1) % 3], corners[(shift + 2) % 3]};
    };
    const auto point = [](const auto &v) -> Point {
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z))
            throw std::invalid_argument("Nonfinite layered surface");
        return {std::bit_cast<uint32_t>(v.pos.x), std::bit_cast<uint32_t>(v.pos.y), std::bit_cast<uint32_t>(v.pos.z)};
    };
    const auto texture = [&](size_t g) { return eyes.empty() ? 0u : eyes[g]; };
    // Record candidates before emitting any stack. A later incompatible pass blocks only its own interface.
    for (uint32_t g = 0; g < count; ++g) {
        const bool eligible =
            (qualified.empty() || qualified[g]) &&
            std::all_of(vertices[g].begin(), vertices[g].end(), ordinaryLayerVertex) &&
            !(glm::vec3(drawColours[g]) != glm::vec3(1) &&
              std::any_of(vertices[g].begin(), vertices[g].end(), [](const auto &v) { return v.useOverlay != 0; }));
        const auto &policies = vertexPolicies[g];
        for (uint32_t p = 0; p < indices[g].size() / 3; ++p) {
            auto ix = order(g, p);
            const auto &v = vertices[g];
            Key key{point(v.at(ix[0])), point(v.at(ix[1])), point(v.at(ix[2]))};
            if (key[0] == key[1] || key[0] == key[2] || key[1] == key[2]) continue;
            // The smallest corner determines the rotation. Sorting all corners would merge reverse twins.
            auto first = static_cast<uint8_t>(std::min_element(key.begin(), key.end()) - key.begin());
            std::rotate(key.begin(), key.begin() + first, key.end());
            uint64_t h = 1469598103934665603ull;
            for (const auto &pt : key)
                for (uint32_t k : pt) h = (h ^ k) * 1099511628211ull;
            size_t slot = (h ^ (h >> 32)) & (slots - 1);
            while (table[slot] != UINT32_MAX && owners[table[slot]].key != key) slot = (slot + 1) & (slots - 1);
            constexpr uint32_t backend = abi::FACE_PAIRED_BIT | abi::FACE_SURFACE_LAYERS_BIT;
            const uint64_t signature =
                (uint64_t(flags[g] & ~backend) << 1u) | (policies.empty() ? 0u : policies.at(ix[0]) & 1u);
            if (table[slot] == UINT32_MAX) {
                table[slot] = static_cast<uint32_t>(owners.size());
                owners.push_back({key, signature, g, p, first, !eligible});
                continue;
            }
            auto &base = owners[table[slot]];
            // The eye colour belongs to the instance, while the texture and face policy belong to each selected layer.
            if (!eligible || signature != base.signature ||
                (texture(g) && !eyeColours.empty() && eyeColours[base.geometry] != eyeColours[g]))
                base.blocked = true;
            if (base.blocked || base.geometry == g) continue;
            matches.push_back({table[slot], g, p, (first + 3u - base.first) % 3u});
        }
    }
    if (matches.empty()) return result;
    const auto sourceTriangle = [&](size_t g, size_t p, Order ix) {
        LayerSourceTriangle record{};
        for (size_t j = 0; j < 3; ++j) record.vertices[j] = layerVertex(vertices[g][ix[j]], drawColours[g]);
        record.faces = flags[g];
        record.primitivePolicy = vertexPolicies[g].empty() ? 0u : vertexPolicies[g].at(indices[g][p * 3]);
        record.sourceGeometry = static_cast<uint32_t>(g);
        record.sourcePrimitive = static_cast<uint32_t>(p);
        record.additiveTexture = texture(g);
        return record;
    };
    std::vector<std::vector<bool>> removed(count);
    result.primitives.resize(count);
    for (const auto &m : matches) {
        const auto &base = owners[m.owner];
        if (base.blocked) continue;
        auto &geometry = result.primitives[base.geometry];
        if (geometry.empty()) geometry.resize(indices[base.geometry].size() / 3);
        auto &stack = geometry[base.primitive];
        if (stack.empty())
            stack.push_back(sourceTriangle(base.geometry, base.primitive, order(base.geometry, base.primitive)));
        stack.push_back(sourceTriangle(m.geometry, m.primitive, order(m.geometry, m.primitive, m.shift)));
        if (removed[m.geometry].empty()) removed[m.geometry].resize(indices[m.geometry].size() / 3);
        removed[m.geometry][m.primitive] = true;
        ++result.attachedTriangles;
    }
    if (!result.attachedTriangles) return result;
    uint64_t key = 1469598103934665603ull;
    const auto hash = [&](uint64_t value) { key = (key ^ value) * 1099511628211ull; };
    for (size_t g = 0; g < count; ++g) {
        auto &stacks = result.primitives[g];
        auto &mesh = indices[g];
        size_t kept = 0;
        bool layered = !stacks.empty();
        for (size_t p = 0; p < mesh.size() / 3; ++p) {
            bool attached = !removed[g].empty() && removed[g][p];
            hash(g);
            hash(p);
            hash(attached);
            if (attached) continue;
            if (kept != p) {
                std::copy_n(mesh.begin() + 3 * p, 3, mesh.begin() + 3 * kept);
                if (layered) stacks[kept] = std::move(stacks[p]);
            }
            if (layered) {
                auto &stack = stacks[kept];
                for (const auto &record : stack) {
                    hash(record.sourceGeometry);
                    hash(record.sourcePrimitive);
                }
                // A later additive draw remains visible through a coverage hole in its own base.
                // It may use an earlier material's UV only if all three corresponding corners agree.
                if (!eyes.empty()) {
                    const LayerSourceTriangle *eye = nullptr;
                    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                        if (it->additiveTexture)
                            eye = &*it;
                        else if (eye &&
                                 std::equal(it->vertices.begin(), it->vertices.end(), eye->vertices.begin(),
                                            [](const auto &a, const auto &b) { return a.textureUV == b.textureUV; }))
                            it->additiveTexture = eye->additiveTexture;
                    }
                }
            }
            ++kept;
        }
        mesh.resize(kept * 3);
        stacks.resize(kept);
        if (!kept) result.removedGeometries.push_back(g);
        if (layered) {
            for (auto &vertex : vertices[g]) vertex = layerVertex(vertex, drawColours[g]);
            drawColours[g] = glm::vec4(1);
            flags[g] |= abi::FACE_SURFACE_LAYERS_BIT;
        }
    }
    result.topologyKey = key;
    return result;
}

template <class... Columns>
void eraseLayerGeometries(const SurfaceLayers &result, Columns &...columns) {
    for (auto it = result.removedGeometries.rbegin(); it != result.removedGeometries.rend(); ++it) {
        const auto index = static_cast<std::ptrdiff_t>(*it);
        if (!((size_t(index) < columns.size()) && ...)) throw std::out_of_range("Surface layer removal column");
        (columns.erase(columns.begin() + index), ...);
    }
}
} // namespace mcvr::surface
