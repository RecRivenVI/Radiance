#pragma once

#include "core/render/rigid_instances.hpp"
#include "core/render/scene_metadata.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

struct RigidModelResource;

namespace mcvr {

// A published page cannot be edited while a recording context still holds it.
template <class T, size_t PageSize>
class RigidSceneColumn {
    using Page = std::array<T, PageSize>;
    std::vector<std::shared_ptr<Page>> pages_;
    std::shared_ptr<const SceneTable::Directory> directory_;
    size_t rows_ = 0;

  public:
    void resize(size_t rows) {
        if (rows == rows_) return;
        static auto empty = std::make_shared<Page>();
        pages_.resize((rows + PageSize - 1) / PageSize, empty);
        // An unload followed by zero-valued rows can skip every set().
        directory_.reset();
        rows_ = rows;
    }

    void set(size_t row, const T &value) {
        auto &page = pages_[row / PageSize];
        auto index = row % PageSize;
        if (std::memcmp(&(*page)[index], &value, sizeof(T)) == 0) return;
        directory_.reset();
        if (page.use_count() != 1) page = std::make_shared<Page>(*page);
        (*page)[index] = value;
    }

    const T &at(size_t row) const {
        return (*pages_.at(row / PageSize))[row % PageSize];
    }

    std::shared_ptr<const SceneTable::Directory> publish() {
        if (!rows_ || directory_) return directory_;
        size_t rows = rows_;
        auto next = std::make_shared<SceneTable::Directory>();
        next->segments.reserve(pages_.size());
        for (const auto &page : pages_) {
            const auto count = std::min(rows, PageSize);
            next->add({std::as_bytes(std::span(*page).first(count)), page});
            rows -= count;
        }
        directory_ = std::move(next);
        return directory_;
    }
};

struct RigidSceneColumns {
    struct Source {
        const RigidModelResource *model = nullptr;
        uint32_t record = 0;
        rigid::SurfaceParameters surface;
        glm::vec4 colour{1};
        bool indexHistory = false, positionHistory = false;
    };

    struct Pose {
        rigid::HistoryEntry entry;
        uint64_t frame = 0;
    };

    static constexpr uint32_t zeroHistorySlot = UINT32_MAX;

    std::vector<Source> sources;
    GeometryColumns<RigidSceneColumn<uint64_t, 64>, RigidSceneColumn<vk::VertexFormat::InstanceAppearance, 16>>
        geometry;

    void beginPoses(size_t slots) {
        ++poseFrame_;
        poses_[poseFrame_ % 2].resize(slots);
    }

    const rigid::HistoryEntry *previousPose(uint32_t slot) const {
        const auto previous = (poseFrame_ - 1) % 2;
        const auto &poses = poses_[previous];
        const Pose *pose = slot == zeroHistorySlot ? &zeroPose_[previous] :
                           slot < poses.size()     ? &poses[slot] :
                                                     nullptr;
        return pose && pose->frame && pose->frame + 1 == poseFrame_ ? &pose->entry : nullptr;
    }

    void recordPose(uint32_t slot, const rigid::HistoryEntry &entry) {
        const auto frame = poseFrame_ % 2;
        auto &pose = slot == zeroHistorySlot ? zeroPose_[frame] : poses_[frame][slot];
        pose = {entry, poseFrame_};
    }

    void resize(size_t slots, size_t records) {
        sources.resize(slots);
        forEachGeometryColumn([&](auto &column) { column.resize(records); }, geometry);
    }

    void clear(size_t first, size_t count) {
        for (size_t i = first; i < first + count; ++i) {
            forEachGeometryColumn([&](auto &column) { column.set(i, {}); }, geometry);
        }
    }

    GeometryDirectories publish() {
        GeometryDirectories tables;
        forEachGeometryColumn([](auto &table, auto &column) { table = column.publish(); }, tables, geometry);
        return tables;
    }

  private:
    uint64_t poseFrame_ = 0;
    std::array<std::vector<Pose>, 2> poses_;
    std::array<Pose, 2> zeroPose_;
};

} // namespace mcvr
