#pragma once

#include "core/render/rigid_scene_columns.hpp"
#include "core/render/static_chunk_scene.hpp"
#include <optional>

namespace mcvr {

// Empty for standalone replay. Only named traversal and diagnostics materialize
// the static instance rows on the host. The GPU always uses the reserved prefix.
struct ScenePartitions {
    std::shared_ptr<const StaticChunkScene> chunks;
    GeometryDirectories rigid;
    PartitionedSceneLayout reserved;
    glm::uvec2 hostStaticRows{};
    std::optional<glm::uvec2> staticSampleBase;
    bool packHistory = false;

    template <class T>
    SceneTable dynamicRows(std::span<const T> rows) const {
        SceneTable out;
        out.prefix = std::as_bytes(rows.first(hostStaticRows.x));
        out.suffix = std::as_bytes(rows.subspan(size_t(hostStaticRows.x) + hostStaticRows.y));
        return out;
    }
};

// A recording slot caches only immutable page directories. None of the borrowed
// per-frame spans may survive the recording that supplied them.
class SceneMetadataLayout {
    using Directory = SceneTable::Directory;
    using DirectoryPtr = std::shared_ptr<const Directory>;

    struct Prefix {
        DirectoryPtr fixed, rigid, combined;
        size_t capacity = 0;

        DirectoryPtr select(const DirectoryPtr &pages, size_t bytes, const DirectoryPtr &models = {}) {
            if (combined && fixed == pages && rigid == models && capacity == bytes) return combined;
            auto next = std::make_shared<Directory>();
            if (pages) next->addDirectory(pages);
            next->reserve(bytes);
            if (models) next->addDirectory(models);
            fixed = pages;
            rigid = models;
            capacity = bytes;
            combined = std::move(next);
            return combined;
        }
    };
    GeometryColumns<Prefix> geometry_;
    Prefix offsets_, keys_;
    std::shared_ptr<const StaticChunkScene> source_;
    RigidSceneColumn<uint32_t, 64> staticOffsets_;
    RigidSceneColumn<glm::uvec2, 64> staticKeys_;
    std::optional<glm::uvec2> sampleBase_;
    DirectoryPtr identity_;

    void updateInstances(const ScenePartitions &parts) {
        const auto &scene = parts.chunks;
        const auto count = scene ? scene->instanceCount : 0;
        const bool remap = source_ != scene;
        const bool resample = parts.staticSampleBase && (remap || sampleBase_ != parts.staticSampleBase);
        if (!remap && !resample) return;
        if (remap) {
            staticOffsets_.resize(count);
            staticKeys_.resize(count);
        }
        // Address lookups follow sparse page placement. The sampling sequence
        // follows dense geometry order, independent of holes in those pages.
        uint32_t row = 0;
        if (scene) {
            for (size_t i = 0; i < scene->pages.size(); ++i) {
                const auto &placement = scene->placements[i];
                for (auto offset : scene->pages[i]->offsets) {
                    if (remap) staticOffsets_.set(row, placement.resident + offset);
                    if (resample)
                        staticKeys_.set(row, *parts.staticSampleBase + glm::uvec2(row, placement.logical + offset));
                    ++row;
                }
            }
        }
        source_ = scene;
        sampleBase_ = parts.staticSampleBase;
    }

  public:
    struct Tables {
        SceneTable offsets;
        GeometryColumns<SceneTable> geometry;
        SceneTable sampleKeys;
    };

    Tables prepare(const SceneMetadata &frame, const ScenePartitions &parts) {
        frame.validate();
        const auto &scene = parts.chunks;
        const size_t count = scene ? scene->instanceCount : 0;
        const auto host = parts.hostStaticRows;
        if ((host.y && host.y != count) || size_t(host.x) + host.y > frame.offsets.size() ||
            count > parts.reserved.staticInstances)
            throw std::out_of_range("Static instance rows outside scene metadata");
        const auto reserved = parts.reserved.staticGeometries;
        const auto &appearance = parts.rigid.appearances;
        const size_t rigidCount = appearance ? appearance->bytes / sizeof(vk::VertexFormat::InstanceAppearance) : 0;
        if (frame.geometry.indices.size() + reserved + rigidCount >= (1u << 24u))
            throw std::overflow_error("Surface cache geometry tag capacity");

        Tables tables;
        const auto fixed = scene ? scene->residentDirectories() : GeometryDirectories{};
        forEachGeometryColumn(
            [&](auto &table, auto &prefix, auto rows, const auto &pages, const auto &models) {
                constexpr size_t stride = sizeof(rows[0]);
                if ((models ? models->bytes : 0) != rigidCount * stride)
                    throw std::invalid_argument("Inconsistent rigid scene directories");
                table = sceneTable(rows);
                table.leading = prefix.select(pages, size_t(reserved) * stride, models);
            },
            tables.geometry, geometry_, frame.geometry, fixed, parts.rigid);

        updateInstances(parts);
        const size_t capacity = parts.reserved.staticInstances;
        tables.offsets = parts.dynamicRows(frame.offsets);
        tables.offsets.leading = offsets_.select(staticOffsets_.publish(), capacity * sizeof(uint32_t));

        if (frame.sampleKeys.empty() && !(count && parts.staticSampleBase)) {
            static const std::array<glm::uvec2, 1> sentinel{glm::uvec2(UINT32_MAX)};
            tables.sampleKeys = sceneTable<glm::uvec2>(sentinel);
        } else {
            if (count && !parts.staticSampleBase) throw std::invalid_argument("Missing static sample keys");
            tables.sampleKeys = parts.dynamicRows(frame.sampleKeys);
            tables.sampleKeys.leading = keys_.select(staticKeys_.publish(), capacity * sizeof(glm::uvec2));
        }
        return tables;
    }

    // The GPU unpack path generates the identities itself. Only the uncompressed
    // fallback needs the immutable host prefix.
    SceneTable history(const SceneMetadata &frame, const ScenePartitions &parts) {
        auto table = parts.dynamicRows(frame.transforms);
        const size_t rows = parts.reserved.staticInstances;
        if (rows) {
            if (!identity_ || identity_->bytes != rows * sizeof(glm::mat4)) {
                auto values = std::make_shared<const std::vector<glm::mat4>>(rows, glm::mat4(1));
                auto directory = std::make_shared<Directory>();
                directory->add({std::as_bytes(std::span(*values)), values});
                identity_ = std::move(directory);
            }
            table.leading = identity_;
        }
        return table;
    }
};
} // namespace mcvr
