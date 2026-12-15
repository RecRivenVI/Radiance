#pragma once

#include "common/shared.hpp"
#include "core/render/scene_table.hpp"
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace mcvr {

// A geometry has one row in each column. Keep names across CPU storage, immutable
// page directories and GPU destinations: five of these columns have identical types.
template <class Addresses, class Appearances = Addresses>
struct GeometryColumns {
    Addresses indices, positions, materials, lastIndices, lastPositions;
    Appearances appearances;
};

template <class Visit, class... Columns>
void forEachGeometryColumn(Visit visit, Columns &...columns) {
    visit(columns.indices...);
    visit(columns.positions...);
    visit(columns.materials...);
    visit(columns.lastIndices...);
    visit(columns.lastPositions...);
    visit(columns.appearances...);
}

using GeometryDirectories = GeometryColumns<std::shared_ptr<const SceneTable::Directory>>;
using GeometryView = GeometryColumns<std::span<const uint64_t>, std::span<const vk::VertexFormat::InstanceAppearance>>;

// Borrowed only for assembly/upload. A replay aliases its frozen current geometry
// for motion history, whereas live frames can have different history buffers.
struct SceneMetadata {
    std::span<const uint32_t> offsets;
    GeometryView geometry;
    std::span<const glm::mat4> transforms;
    std::span<const glm::vec4> water;
    std::span<const glm::uvec2> sampleKeys;

    void validate() const {
        if (offsets.size() != transforms.size() || (!sampleKeys.empty() && sampleKeys.size() != offsets.size()))
            throw std::invalid_argument("Inconsistent scene instance columns");
        forEachGeometryColumn(
            [&](const auto &column) {
                if (column.size() != geometry.indices.size())
                    throw std::invalid_argument("Inconsistent scene geometry columns");
            },
            geometry);
    }
};

struct SceneMetadataScratch {
    std::vector<uint32_t> offsets;
    GeometryColumns<std::vector<uint64_t>, std::vector<vk::VertexFormat::InstanceAppearance>> geometry;
    std::vector<glm::mat4> transforms;
    std::vector<glm::vec4> water;
    std::vector<glm::uvec2> sampleKeys;

    void clear() {
        offsets.clear();
        transforms.clear();
        water.assign(1, glm::vec4(0));
        sampleKeys.clear();
        forEachGeometryColumn([](auto &column) { column.clear(); }, geometry);
    }

    void reserve(size_t instances, size_t geometries) {
        offsets.reserve(instances);
        transforms.reserve(instances);
        forEachGeometryColumn([&](auto &column) { column.reserve(geometries); }, geometry);
    }

    size_t capacityBytes() const {
        size_t bytes = offsets.capacity() * sizeof(uint32_t) + transforms.capacity() * sizeof(glm::mat4) +
                       water.capacity() * sizeof(glm::vec4) + sampleKeys.capacity() * sizeof(glm::uvec2);
        forEachGeometryColumn([&](const auto &column) { bytes += column.capacity() * sizeof(column[0]); }, geometry);
        return bytes;
    }

    SceneMetadata view() const {
        GeometryView rows;
        forEachGeometryColumn([](auto &view, const auto &data) { view = data; }, rows, geometry);
        return {
            .offsets = offsets, .geometry = rows, .transforms = transforms, .water = water, .sampleKeys = sampleKeys};
    }
};

} // namespace mcvr
