#pragma once

#include "core/render/chunk_scene_metadata.hpp"
#include "core/render/medium_contacts.hpp"
#include "core/render/partitioned_scene_layout.hpp"
#include "core/render/scene_space.hpp"
#include "core/render/scene_table.hpp"
#include <map>
#include <set>
#include <array>
#include <algorithm>
#include <cstring>
#include <span>
#include <type_traits>

namespace vk {
class BLAS;
}

namespace mcvr {
// All access is under Chunks::mutex. Each world owns a different publication set,
// so an old slot/worker cannot invalidate a new world's snapshot (including ABA).
class ChunkScenePublications {
    uint64_t revision_ = 0;
    uint32_t sizeX_ = 0, sizeY_ = 0;
    uint32_t activeCount_ = 0;

  public:
    static constexpr uint32_t pageSize = 64;
    static constexpr uint32_t tileSide = 4;
    ChunkScenePublications(uint32_t sizeX = 0, uint32_t sizeY = 0) : sizeX_(sizeX), sizeY_(sizeY) {}
    uint32_t pageOf(uint32_t slot) const {
        if (!sizeX_ || !sizeY_) return slot / pageSize;
        const uint32_t x = slot % sizeX_, y = (slot / sizeX_) % sizeY_, z = slot / sizeX_ / sizeY_;
        const uint64_t width = (uint64_t(sizeX_) + tileSide - 1) / tileSide;
        const uint64_t height = (uint64_t(sizeY_) + tileSide - 1) / tileSide;
        const uint64_t page = (uint64_t(z / tileSide) * height + y / tileSide) * width + x / tileSide;
        if (page > UINT32_MAX) throw std::overflow_error("Static scene page identity exhausted");
        return uint32_t(page);
    }
    struct Page {
        uint64_t revision = 0;
        std::set<uint32_t> active;
    };

  private:
    std::map<uint32_t, Page> pages_;

  public:
    void changed(uint32_t slot, bool present) {
        const auto id = pageOf(slot);
        // An empty completion still settles its section generation/handoff, but it
        // cannot invalidate render data when this slot had no published geometry.
        if (!present) {
            auto found = pages_.find(id);
            if (found == pages_.end() || !found->second.active.erase(slot)) return;
            --activeCount_;
            ++found->second.revision;
            ++revision_;
            return;
        }
        auto &page = pages_[id];
        if (page.active.insert(slot).second) ++activeCount_;
        ++page.revision;
        ++revision_;
    }
    uint64_t revision() const {
        return revision_;
    }
    uint32_t activeCount() const {
        return activeCount_;
    }
    const auto &pages() const {
        return pages_;
    }
};

// A reusable field owns CPU bytes only. Keeping an unchanged appearance block
// must not pin the old page's BLAS, material buffers or publication owners.
template <class T>
class StaticPageField {
    std::shared_ptr<std::vector<T>> value_;
    const std::vector<T> &read() const {
        static const std::vector<T> empty;
        return value_ ? *value_ : empty;
    }
    std::vector<T> &write() {
        if (!value_)
            value_ = std::make_shared<std::vector<T>>();
        else if (value_.use_count() != 1)
            value_ = std::make_shared<std::vector<T>>(*value_);
        return *value_;
    }

  public:
    operator std::vector<T> &() {
        return write();
    }
    size_t size() const {
        return read().size();
    }
    size_t capacity() const {
        return read().capacity();
    }
    const T *data() const {
        return read().data();
    }
    const T &operator[](size_t index) const {
        return read()[index];
    }
    auto begin() const {
        return read().begin();
    }
    auto end() const {
        return read().end();
    }
    void reserve(size_t count) {
        write().reserve(count);
    }
    std::shared_ptr<const std::vector<T>> share() const {
        return value_;
    }
    void reuse(const StaticPageField &previous) {
        if (size() == previous.size() && (size() == 0 || !std::memcmp(data(), previous.data(), size() * sizeof(T))))
            value_ = previous.value_;
    }
};

// Camera-independent, immutable, ordered primary-chunk suffix. Offsets are local
// to this suffix, not to the changing entity/rigid/Flywheel prefix of a frame.
struct StaticChunkPage {
  private:
    std::shared_ptr<std::vector<std::shared_ptr<vk::BLAS>>> modelOwners_ =
        std::make_shared<std::vector<std::shared_ptr<vk::BLAS>>>();

  public:
    StaticChunkPage() = default;
    StaticChunkPage(const StaticChunkPage &) = delete;
    StaticChunkPage &operator=(const StaticChunkPage &) = delete;
    struct Instance {
        uint32_t slot, geometryOffset, groupOffset;
        glm::ivec3 origin;
        VkGeometryInstanceFlagsKHR flags;
        std::shared_ptr<vk::BLAS> blas;
    };
    std::vector<Instance> instances;
    std::vector<VkAccelerationStructureInstanceKHR> packedInstances;
    std::vector<vk::BLAS *> instanceModels;
    std::vector<std::shared_ptr<const ChunkSceneMetadata>> owners;
    std::vector<uint32_t> mediumInstances;
    std::vector<uint32_t> offsets;
    StaticPageField<hitgroups::Id> groups;
    StaticPageField<uint64_t> indices, positions, materials, lastIndices, lastPositions;
    StaticPageField<vk::VertexFormat::InstanceAppearance> appearances;

    void reuseFields(const StaticChunkPage &previous) {
        groups.reuse(previous.groups);
        indices.reuse(previous.indices);
        positions.reuse(previous.positions);
        materials.reuse(previous.materials);
        lastIndices.reuse(previous.lastIndices);
        lastPositions.reuse(previous.lastPositions);
        appearances.reuse(previous.appearances);
    }

    void reserve(size_t instanceCount, size_t geometryCount) {
        instances.reserve(instanceCount);
        packedInstances.reserve(instanceCount);
        instanceModels.reserve(instanceCount);
        modelOwners_->reserve(instanceCount);
        owners.reserve(instanceCount);
        offsets.reserve(instanceCount);
        groups.reserve(instanceCount + geometryCount);
        indices.reserve(geometryCount);
        positions.reserve(geometryCount);
        materials.reserve(geometryCount);
        lastIndices.reserve(geometryCount);
        lastPositions.reserve(geometryCount);
        appearances.reserve(geometryCount);
    }

    size_t storageBytes() const {
        return instances.capacity() * sizeof(Instance) + modelOwners_->capacity() * sizeof((*modelOwners_)[0]) +
               packedInstances.capacity() * sizeof(packedInstances[0]) +
               instanceModels.capacity() * sizeof(instanceModels[0]) + owners.capacity() * sizeof(owners[0]) +
               (offsets.capacity() + mediumInstances.capacity()) * sizeof(uint32_t) +
               groups.capacity() * sizeof(hitgroups::Id) +
               (indices.capacity() + positions.capacity() + materials.capacity() + lastIndices.capacity() +
                lastPositions.capacity()) *
                   sizeof(uint64_t) +
               appearances.capacity() * sizeof(appearances[0]);
    }

    void add(uint32_t slot,
             glm::ivec3 origin,
             std::shared_ptr<vk::BLAS> blas,
             const std::shared_ptr<const ChunkSceneMetadata> &metadata,
             VkDeviceAddress address) {
        if (!metadata || (!blas && metadata->partitions.empty()))
            throw std::invalid_argument("Unpublished static chunk");
        if (indices.size() > UINT32_MAX - metadata->indices.size() ||
            groups.size() > UINT32_MAX - metadata->groups.size())
            throw std::overflow_error("Static chunk scene offsets exhausted");
        const VkTransformMatrixKHR identity{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        const uint32_t chunkGeometryBase = uint32_t(indices.size());
        const uint32_t chunkGroupBase = uint32_t(groups.size());
        const auto &medium = metadata->mediumMesh;
        if (medium && (!medium->complete || !medium->triangles.empty()))
            mediumInstances.push_back(uint32_t(instances.size()));

        if (!metadata->partitions.empty() && metadata->partitions.front().blas) {
            for (const auto &part : metadata->partitions) {
                const VkGeometryInstanceFlagsKHR flags =
                    part.faces.instanceFlags(identity) |
                    (part.forceOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : 0u);
                VkAccelerationStructureInstanceKHR packed{};
                packed.transform = identity;
                static_assert(sizeof(origin.x) == sizeof(packed.transform.matrix[0][3]));
                for (int axis = 0; axis < 3; ++axis)
                    std::memcpy(&packed.transform.matrix[axis][3], &origin[axis], sizeof(origin.x));
                packed.mask = 0x01;
                packed.instanceShaderBindingTableRecordOffset =
                    hitgroups::builtinPairOffset(metadata->groups.at(part.groupOffset + 1));
                packed.flags = flags;
                packed.accelerationStructureReference = part.blasAddress;
                packedInstances.push_back(packed);
                instanceModels.push_back(part.blas.get());
                modelOwners_->push_back(part.blas);
                instances.push_back({slot, chunkGeometryBase + part.firstGeometry, chunkGroupBase + part.groupOffset,
                                     origin, flags, part.blas});
                owners.push_back(metadata);
                offsets.push_back(chunkGeometryBase + part.firstGeometry);
            }
        } else {
            VkAccelerationStructureInstanceKHR packed{};
            packed.transform = identity;
            static_assert(sizeof(origin.x) == sizeof(packed.transform.matrix[0][3]));
            for (int axis = 0; axis < 3; ++axis)
                std::memcpy(&packed.transform.matrix[axis][3], &origin[axis], sizeof(origin.x));
            packed.mask = 0x01;
            packed.instanceShaderBindingTableRecordOffset = hitgroups::builtinPairOffset(metadata->groups.at(1));
            packed.flags = metadata->faces.instanceFlags(identity);
            packed.accelerationStructureReference = address;
            packedInstances.push_back(packed);
            instanceModels.push_back(blas.get());
            modelOwners_->push_back(blas);
            instances.push_back({slot, chunkGeometryBase, chunkGroupBase, origin,
                                 metadata->faces.instanceFlags(identity), std::move(blas)});
            owners.push_back(metadata);
            offsets.push_back(chunkGeometryBase);
        }
        metadata->append(false, groups, indices, positions, materials, lastIndices, lastPositions, appearances);
    }

    std::shared_ptr<const void> instanceOwner() const {
        // A reusable TLAS needs the BLAS, not the material/address page. The
        // same BLAS can outlive several material publications; retaining the
        // whole page here would pin retired versions until the next AS build.
        return modelOwners_;
    }

    void appendHeader(uint32_t geometryBase,
                      std::vector<uint32_t> &frameOffsets,
                      std::vector<hitgroups::Id> &frameGroups,
                      bool includeGroups = true) const {
        if (geometryBase > UINT32_MAX - indices.size()) throw std::overflow_error("Scene geometry offsets exhausted");
        for (auto offset : offsets) frameOffsets.push_back(geometryBase + offset);
        if (includeGroups) frameGroups.insert(frameGroups.end(), groups.begin(), groups.end());
    }

    void append(uint32_t geometryBase,
                std::vector<uint32_t> &frameOffsets,
                std::vector<hitgroups::Id> &frameGroups,
                std::vector<uint64_t> &frameIndices,
                std::vector<uint64_t> &framePositions,
                std::vector<uint64_t> &frameMaterials,
                std::vector<uint64_t> &frameLastIndices,
                std::vector<uint64_t> &frameLastPositions,
                std::vector<vk::VertexFormat::InstanceAppearance> &frameAppearances) const {
        appendHeader(geometryBase, frameOffsets, frameGroups);
        frameIndices.insert(frameIndices.end(), indices.begin(), indices.end());
        framePositions.insert(framePositions.end(), positions.begin(), positions.end());
        frameMaterials.insert(frameMaterials.end(), materials.begin(), materials.end());
        frameLastIndices.insert(frameLastIndices.end(), lastIndices.begin(), lastIndices.end());
        frameLastPositions.insert(frameLastPositions.end(), lastPositions.begin(), lastPositions.end());
        frameAppearances.insert(frameAppearances.end(), appearances.begin(), appearances.end());
    }

    void appendPackedInstances(std::vector<glm::mat4> &history,
                               std::vector<VkAccelerationStructureInstanceKHR> &output,
                               std::vector<vk::BLAS *> &models,
                               bool includeHistory = true) const {
        output.insert(output.end(), packedInstances.begin(), packedInstances.end());
        models.insert(models.end(), instanceModels.begin(), instanceModels.end());
        if (includeHistory) history.resize(history.size() + instances.size(), glm::mat4(1));
    }
};

// A publication replaces only dirty pages. Each page owns immutable geometry and
// resources, so old frames can share unchanged pages without pinning replaced ones.
struct StaticChunkScene {
  private:
    std::array<std::shared_ptr<SceneTable::Directory>, 6> tables_ = [] {
        std::array<std::shared_ptr<SceneTable::Directory>, 6> result;
        for (auto &table : result) table = std::make_shared<SceneTable::Directory>();
        return result;
    }();

  public:
    StaticChunkScene() = default;
    StaticChunkScene(const StaticChunkScene &) = delete;
    StaticChunkScene &operator=(const StaticChunkScene &) = delete;
    std::vector<std::shared_ptr<const StaticChunkPage>> pages;
    // Capture and stochastic sequence keys use the dense order. Only the six
    // resident geometry columns and the medium directory share the padded address.
    struct Placement {
        uint32_t logical, resident;
    };
    std::vector<Placement> placements;
    size_t instanceCount = 0, geometryCount = 0, groupCount = 0, bytes = 0;
    uint32_t residentCount = 0;

    // The TLAS retains its original draw order even though static rows are not
    // materialized in the host's per-frame instance/model vectors.
    std::array<VkBufferCopy, 2> dynamicRanges(size_t first, size_t dynamicCount) const {
        if (first > dynamicCount) throw std::out_of_range("Invalid static TLAS insertion point");
        constexpr auto stride = sizeof(VkAccelerationStructureInstanceKHR);
        return {{{0, 0, first * stride},
                 {first * stride, (first + instanceCount) * stride, (dynamicCount - first) * stride}}};
    }

    void stageInstances(std::span<std::byte> output,
                        std::span<const VkAccelerationStructureInstanceKHR> dynamic,
                        size_t first) const {
        if (output.size() != dynamic.size_bytes() + instanceCount * sizeof(dynamic[0]))
            throw std::length_error("Incorrect TLAS staging extent");
        const auto ranges = dynamicRanges(first, dynamic.size());
        auto append = [&](auto values) {
            const auto bytes = std::as_bytes(values);
            if (bytes.size() > output.size()) throw std::length_error("Static TLAS page overflow");
            if (!bytes.empty()) std::memcpy(output.data(), bytes.data(), bytes.size());
            output = output.subspan(bytes.size());
        };
        append(dynamic.first(first));
        for (const auto &page : pages) append(std::span(page->packedInstances));
        if (output.size() != ranges[1].size) throw std::length_error("Incomplete static TLAS pages");
        append(dynamic.subspan(first));
    }

    void reserve(size_t pageCount) {
        pages.reserve(pageCount);
        placements.reserve(pageCount);
        for (auto &table : tables_) table->segments.reserve(pageCount);
    }

    uint32_t residentGeometry(uint32_t logical) const {
        if (logical >= geometryCount) throw std::out_of_range("Unpublished static geometry");
        if (geometryCount == residentCount) return logical;
        auto page = std::upper_bound(placements.begin(), placements.end(), logical,
                                     [](uint32_t row, const Placement &p) { return row < p.logical; });
        --page;
        return page->resident + logical - page->logical;
    }

    void add(std::shared_ptr<const StaticChunkPage> page, uint32_t gap = 0) {
        if (!page || page->instances.empty()) throw std::invalid_argument("Empty static chunk page");
        if (uint64_t(residentCount) + gap + page->indices.size() > UINT32_MAX ||
            groupCount > UINT32_MAX - page->groups.size())
            throw std::overflow_error("Static scene offsets exhausted");
        const uint32_t first = residentCount + gap;
        placements.push_back({uint32_t(geometryCount), first});
        residentCount = first + uint32_t(page->indices.size());
        instanceCount += page->instances.size();
        geometryCount += page->indices.size();
        groupCount += page->groups.size();
        bytes += page->storageBytes();
        auto append = [&](size_t table, const auto &records) {
            tables_[table]->add(
                {std::as_bytes(std::span(records)), records.share(), size_t(first) * sizeof(records[0])});
        };
        append(0, page->indices);
        append(1, page->positions);
        append(2, page->materials);
        append(3, page->lastIndices);
        append(4, page->lastPositions);
        append(5, page->appearances);
        pages.push_back(std::move(page));
    }
    size_t storageBytes() const {
        size_t result = bytes + pages.capacity() * sizeof(pages[0]) + placements.capacity() * sizeof(Placement);
        for (const auto &table : tables_) result += table->storageBytes();
        return result;
    }
    template <class T>
    std::shared_ptr<const SceneTable::Directory> residentDirectory(StaticPageField<T> StaticChunkPage::*member) const {
        size_t field = 5;
        if constexpr (std::is_same_v<T, uint64_t>) {
            const std::array fields{&StaticChunkPage::indices, &StaticChunkPage::positions, &StaticChunkPage::materials,
                                    &StaticChunkPage::lastIndices, &StaticChunkPage::lastPositions};
            auto found = std::find(fields.begin(), fields.end(), member);
            if (found == fields.end()) throw std::invalid_argument("Unknown static scene field");
            field = size_t(found - fields.begin());
        } else
            static_assert(std::is_same_v<T, vk::VertexFormat::InstanceAppearance>);
        return tables_[field];
    }
    template <class T>
    SceneTable
    table(std::span<const T> changing, size_t prefixCount, StaticPageField<T> StaticChunkPage::*member) const {
        auto result = sceneTable<T>(changing, prefixCount);
        result.directory = residentDirectory(member);
        if (residentCount != geometryCount) {
            auto dense = std::make_shared<SceneTable::Directory>();
            dense->segments.reserve(pages.size());
            for (const auto &segment : result.directory->segments) dense->add({segment.bytes, segment.owner});
            result.directory = std::move(dense);
        }
        return result;
    }
    void reuseDirectories(const StaticChunkScene &previous) {
        for (size_t field = 0; field < tables_.size(); ++field) {
            const auto &a = tables_[field]->segments, &b = previous.tables_[field]->segments;
            if (a.size() != b.size()) continue;
            if (std::equal(a.begin(), a.end(), b.begin(), [](const auto &x, const auto &y) {
                    return x.offset == y.offset && x.owner == y.owner && x.bytes.data() == y.bytes.data() &&
                           x.bytes.size() == y.bytes.size();
                }))
                tables_[field] = previous.tables_[field];
        }
    }
    template <class Visit>
    void eachInstance(Visit &&visit) const {
        for (const auto &page : pages)
            for (size_t i = 0; i < page->instances.size(); ++i) visit(*page, i);
    }
    void appendHeader(uint32_t geometryBase,
                      std::vector<uint32_t> &offsets,
                      std::vector<hitgroups::Id> &groups,
                      bool includeGroups = true) const {
        if (geometryBase > UINT32_MAX - geometryCount) throw std::overflow_error("Scene geometry offsets exhausted");
        for (const auto &page : pages) {
            page->appendHeader(geometryBase, offsets, groups, includeGroups);
            geometryBase += uint32_t(page->indices.size());
        }
    }
    void append(uint32_t geometryBase,
                std::vector<uint32_t> &offsets,
                std::vector<hitgroups::Id> &groups,
                std::vector<uint64_t> &indices,
                std::vector<uint64_t> &positions,
                std::vector<uint64_t> &materials,
                std::vector<uint64_t> &lastIndices,
                std::vector<uint64_t> &lastPositions,
                std::vector<vk::VertexFormat::InstanceAppearance> &appearances) const {
        if (geometryBase > UINT32_MAX - geometryCount) throw std::overflow_error("Scene geometry offsets exhausted");
        for (const auto &page : pages) {
            page->append(geometryBase, offsets, groups, indices, positions, materials, lastIndices, lastPositions,
                         appearances);
            geometryBase += uint32_t(page->indices.size());
        }
    }
    void appendPackedInstances(std::vector<glm::mat4> &history,
                               std::vector<VkAccelerationStructureInstanceKHR> &output,
                               std::vector<vk::BLAS *> &models,
                               std::vector<std::shared_ptr<const void>> &retainedModels,
                               bool includeHistory = true) const {
        for (const auto &page : pages) {
            page->appendPackedInstances(history, output, models, includeHistory);
            retainedModels.push_back(page->instanceOwner());
        }
    }
};

class StaticChunkSceneCache {
    std::shared_ptr<const ChunkScenePublications> publications_;
    uint64_t revision_ = 0, builds_ = 0;
    std::shared_ptr<const StaticChunkScene> value_;
    struct PageVersion {
        uint32_t id;
        uint64_t revision;
        uint32_t preferred;
        std::shared_ptr<const StaticChunkPage> page;
    };
    std::vector<PageVersion> pages_;
    uint32_t capacity_ = 0;
    uint64_t pageBuilds_ = 0;

  public:
    template <class Factory>
    const std::shared_ptr<const StaticChunkScene> &get(const std::shared_ptr<ChunkScenePublications> &publications,
                                                       Factory &&factory) {
        if (!value_ || publications_ != publications || revision_ != publications->revision()) {
            auto next = std::make_shared<StaticChunkScene>();
            std::vector<PageVersion> versions;
            uint64_t rebuilt = 0, total = 0;
            const bool sameWorld = publications_ == publications;
            // Both lists are in page-id order. Merge them without allocating
            // a new tree node for every unchanged tile on every revision.
            versions.reserve(publications->pages().size());
            auto cursor = sameWorld ? pages_.begin() : pages_.end();
            for (const auto &[id, state] : publications->pages()) {
                if (state.active.empty()) continue;
                while (cursor != pages_.end() && cursor->id < id) ++cursor;
                const auto *old = cursor != pages_.end() && cursor->id == id ? &*cursor : nullptr;
                std::shared_ptr<const StaticChunkPage> page;
                if (old && old->revision == state.revision) {
                    page = old->page;
                } else {
                    auto prepared = factory(state.active);
                    if (!prepared) throw std::invalid_argument("Missing static chunk page");
                    if (old) prepared->reuseFields(*old->page);
                    page = std::move(prepared);
                    ++rebuilt;
                }
                total += page->indices.size();
                versions.push_back({id, state.revision, old ? old->preferred : UINT32_MAX, std::move(page)});
            }
            if (total > UINT32_MAX) throw std::overflow_error("Static scene geometry count");
            const auto capacity =
                std::max(sameWorld ? capacity_ : 0u, PartitionedSceneLayout::capacity(uint32_t(total)));
            next->reserve(versions.size());
            // Spend only slack in the already reserved prefix. A slot removal
            // opens a local gap; a new tile can fill it without shifting the
            // entire suffix. Clamp each gap so all remaining tiles will fit.
            uint32_t slack = std::min(capacity, (1u << 23u) - 1u) - uint32_t(total);
            const uint32_t spread = std::min(slack, uint32_t(total) / 8u);
            for (auto &entry : versions) {
                const auto logical = uint32_t(next->geometryCount);
                uint32_t target = entry.preferred;
                if (target == UINT32_MAX)
                    target = logical + uint32_t((uint64_t(logical) * spread / std::max(total, uint64_t(1))) & ~31ull);
                const auto gap = target > next->residentCount ? std::min(target - next->residentCount, slack) : 0;
                entry.preferred = next->residentCount + gap;
                next->add(entry.page, gap);
                slack -= gap;
            }
            if (sameWorld && value_) next->reuseDirectories(*value_);
            value_ = std::move(next);
            capacity_ = capacity;
            pages_.swap(versions);
            publications_ = publications;
            revision_ = publications->revision();
            pageBuilds_ += rebuilt;
            ++builds_;
        }
        return value_;
    }
    uint64_t builds() const {
        return builds_;
    }
    uint64_t pageBuilds() const {
        return pageBuilds_;
    }
    void reset() {
        value_.reset();
        publications_.reset();
        pages_.clear();
        capacity_ = 0;
    }
};
} // namespace mcvr
