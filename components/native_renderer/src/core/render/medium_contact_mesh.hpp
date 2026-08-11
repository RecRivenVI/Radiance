#pragma once
#include "core/render/medium_contacts.hpp"
#include "common/shared.hpp"
#include "common/render_abi.hpp"
#include "common/primitive_policy.hpp"
#include <span>

namespace mcvr::medium {
// Read the final per-vertex optical role, not the Minecraft render-layer bucket.
// CPU preparation retains only potential dielectric triangles, not opaque terrain.
inline std::shared_ptr<Mesh> makeMesh(const std::vector<std::vector<vk::VertexFormat::PBRVertex>> &vertices,
                                      const std::vector<std::vector<uint32_t>> &indices,
                                      const std::vector<std::vector<uint32_t>> &policies,
                                      std::span<const uint32_t> flags = {},
                                      const std::vector<std::vector<uint32_t>> &sheetPairs = {}) {
    if (!flags.empty() && std::none_of(flags.begin(), flags.end(), [](uint32_t f) {
            return (f & (abi::FACE_MEDIUM_BOUNDARY_BIT | abi::FACE_SURFACE_LAYERS_BIT)) != 0;
        }))
        return {};
    auto mesh = std::make_shared<Mesh>();
    mesh->primitiveCounts.resize(indices.size());
    for (uint32_t g = 0; g < indices.size(); ++g) {
        mesh->primitiveCounts[g] = uint32_t(indices[g].size() / 3);
        if (g < flags.size() && !(flags[g] & (abi::FACE_MEDIUM_BOUNDARY_BIT | abi::FACE_SURFACE_LAYERS_BIT))) continue;
        for (uint32_t p = 0; p < mesh->primitiveCounts[g]; ++p) {
            const auto first = indices[g][p * 3];
            const auto &v = vertices[g].at(first);
            if ((v.alphaMode & abi::PACKED_ALPHA_MASK) != abi::ALPHA_TRANSMISSION &&
                !(g < flags.size() && (flags[g] & abi::FACE_SURFACE_LAYERS_BIT)))
                continue;
            Triangle t;
            t.geometry = g;
            t.primitive = p;
            t.sameMaterialSheet = g < policies.size() && !policies[g].empty() &&
                                  (policies[g].at(first) & topology::sameMaterialSheet) != 0;
            if (g < sheetPairs.size() && !sheetPairs[g].empty()) t.sheetPair = sheetPairs[g].at(p);
            for (uint32_t i = 0; i < 3; ++i) t.points[i] = glm::dvec3(vertices[g].at(indices[g][p * 3 + i]).pos);
            mesh->triangles.push_back(t);
        }
    }
    mesh->build();
    mesh->internal = contacts(*mesh, *mesh, glm::dmat4(1), true);
    return mesh;
}

inline bool hasOpaqueReceiverHint(const Mesh &mesh, const Triangle &surface) {
    if (mesh.opaqueReceiverHints.empty()) return false;
    const auto &words = mesh.opaqueReceiverHints[surface.geometry];
    return !words.empty() && (words[surface.primitive / 32] & (1u << (surface.primitive % 32))) != 0;
}

inline void addOpaqueReceiverHint(Mesh &mesh, const Triangle &surface) {
    if (mesh.opaqueReceiverHints.empty()) mesh.opaqueReceiverHints.resize(mesh.primitiveCounts.size());
    auto &words = mesh.opaqueReceiverHints[surface.geometry];
    if (words.empty()) words.resize((mesh.primitiveCounts[surface.geometry] + 31) / 32);
    words[surface.primitive / 32] |= 1u << (surface.primitive % 32);
}

// The stable local mesh can identify possible opaque receivers when the
// geometry is built. Pose, ray ownership, and hit selection are checked at use.
template <class GeometryType>
void markOpaqueReceivers(Mesh &mesh,
                         const std::vector<std::vector<vk::VertexFormat::PBRVertex>> &vertices,
                         const std::vector<std::vector<uint32_t>> &indices,
                         std::span<const GeometryType> types,
                         std::span<const uint32_t> flags,
                         bool primarySection = false) {
    if (mesh.triangles.empty()) return;
    if (primarySection) {
        // Neighboring sections publish independently. A local boundary face
        // may overlap an opaque face from that neighbor without a local match.
        for (const auto &surface : mesh.triangles) {
            const auto bounds = surface.bounds();
            for (int axis = 0; axis < 3; ++axis) {
                if (bounds.lo[axis] == bounds.hi[axis] && (bounds.lo[axis] == 0 || bounds.lo[axis] == 16)) {
                    addOpaqueReceiverHint(mesh, surface);
                    break;
                }
            }
        }
    }
    for (size_t g = 0; g < indices.size(); ++g) {
        if (uint32_t(types[g]) != abi::GEOMETRY_WORLD_SOLID ||
            (flags[g] & (abi::FACE_MEDIUM_BOUNDARY_BIT | abi::FACE_SURFACE_LAYERS_BIT)) != 0)
            continue;
        const auto &geometry = vertices[g];
        const auto &triangles = indices[g];
        for (size_t i = 0; i + 2 < triangles.size(); i += 3) {
            const Triangle receiver{{glm::dvec3(geometry.at(triangles[i]).pos),
                                     glm::dvec3(geometry.at(triangles[i + 1]).pos),
                                     glm::dvec3(geometry.at(triangles[i + 2]).pos)}};
            const auto bounds = receiver.bounds();
            mesh.query(bounds.padded(numericalPadding(bounds)), [&](uint32_t index) {
                const auto &surface = mesh.triangles[index];
                if (!hasOpaqueReceiverHint(mesh, surface) && surfaceOverlap(surface, receiver))
                    addOpaqueReceiverHint(mesh, surface);
            });
        }
    }
}
} // namespace mcvr::medium
