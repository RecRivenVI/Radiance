#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <optional>
#include <unordered_map>
#include <vector>

namespace mcvr::scene {
struct SpacePose {
    glm::dmat4 matrix{1.0};
    glm::mat3 normal{1.0f};
    struct SectionColour {
        glm::vec4 plane{0}, target{0};
        bool operator==(const SectionColour &) const = default;
    } sectionColour;
};

// Render-thread-owned spatial identities. Geometry and appearance do not live in this table.
// Composition is cached once per mutation, rather than separately for every member.
class SpacesState {
  public:
    struct WaterVolume {
        uint64_t space;
        glm::dvec3 origin;
        glm::uvec3 dimensions;
        std::vector<uint32_t> occupancy;
    };

  private:
    friend class Spaces;
    bool frozen_ = false;
    struct Node {
        uint64_t parent;
        SpacePose local;
        SpacePose::SectionColour sectionColour;
        mutable SpacePose composed;
        uint64_t localRevision = 0;
        mutable uint64_t composedAt = 0, parentAt = 0, composedRevision = 0;
    };
    std::unordered_map<uint64_t, Node> nodes_;
    std::unordered_map<uint64_t, SpacePose> retired_;
    std::unordered_map<uint64_t, std::shared_ptr<const WaterVolume>> waterVolumes_;
    uint64_t revision_ = 1;
    mutable uint64_t composition_ = 0;
    const SpacePose root_{};

    const SpacePose &resolve(uint64_t id, size_t depth) const {
        if (!id) return root_;
        if (frozen_) return nodes_.at(id).composed;
        if (depth > nodes_.size()) throw std::logic_error("Cyclic scene space hierarchy");
        auto &node = nodes_.at(id);
        const auto &parent = resolve(node.parent, depth + 1);
        const auto parentVersion = node.parent ? nodes_.at(node.parent).composedRevision : 0;
        if (node.composedAt != node.localRevision || node.parentAt != parentVersion) {
            node.composed = {parent.matrix * node.local.matrix, parent.normal * node.local.normal};
            node.composed.sectionColour = node.sectionColour.target.w != 0 ? node.sectionColour : parent.sectionColour;
            node.composedAt = node.localRevision;
            node.parentAt = parentVersion;
            node.composedRevision = ++composition_;
        }
        return node.composed;
    }

  public:
    bool contains(uint64_t id) const {
        return !id || nodes_.contains(id);
    }

    void put(uint64_t id, uint64_t parent, const SpacePose &pose) {
        if (!id || id == parent || !contains(parent)) throw std::invalid_argument("Invalid scene space parent");
        for (uint64_t ancestor = parent; ancestor; ancestor = nodes_.at(ancestor).parent)
            if (ancestor == id) throw std::invalid_argument("Scene space cannot parent itself indirectly");
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(pose.matrix[c][r])) throw std::invalid_argument("Non-finite scene space pose");
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r)
                if (!std::isfinite(pose.normal[c][r])) throw std::invalid_argument("Non-finite scene space normal");
        if (pose.matrix[0][3] != 0 || pose.matrix[1][3] != 0 || pose.matrix[2][3] != 0 || pose.matrix[3][3] != 1)
            throw std::invalid_argument("Scene space must be affine");
        auto found = nodes_.find(id);
        if (found != nodes_.end() && found->second.parent == parent && found->second.local.matrix == pose.matrix &&
            found->second.local.normal == pose.normal)
            return;
        if (found == nodes_.end())
            nodes_.emplace(id, Node{parent, pose, {}});
        else {
            found->second.parent = parent;
            found->second.local = pose;
        }
        nodes_.at(id).localRevision = ++revision_;
    }

    const SpacePose &at(uint64_t id) const {
        if (id && !nodes_.contains(id)) return retired_.at(id);
        return resolve(id, 0);
    }

    void sectionColour(uint64_t id, const SpacePose::SectionColour &colour) {
        if (!id || !contains(id)) throw std::invalid_argument("Invalid section colour space");
        for (int i = 0; i < 4; ++i)
            if (!std::isfinite(colour.plane[i]) || !std::isfinite(colour.target[i]) || colour.target[i] < 0)
                throw std::invalid_argument("Invalid section colour gradient");
        auto &node = nodes_.at(id);
        if (node.sectionColour == colour) return;
        node.sectionColour = colour;
        node.localRevision = ++revision_;
    }

    uint64_t version(uint64_t id) const {
        resolve(id, 0);
        return id ? nodes_.at(id).composedRevision : 0;
    }

    void putWaterVolume(uint64_t id, WaterVolume volume) {
        const auto x = volume.dimensions.x, y = volume.dimensions.y, z = volume.dimensions.z;
        const uint64_t plane = uint64_t(x) * y;
        if (!id || !contains(volume.space) || !x || !y || !z || plane > UINT32_MAX / z ||
            volume.occupancy.size() != (plane * z + 31) / 32)
            throw std::invalid_argument("Invalid water occupancy volume");
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(volume.origin[axis])) throw std::invalid_argument("Invalid water volume origin");
        waterVolumes_.insert_or_assign(id, std::make_shared<const WaterVolume>(std::move(volume)));
    }

    void removeWaterVolume(uint64_t id) {
        waterVolumes_.erase(id);
    }

    void forEachWaterVolume(const auto &submit) const {
        for (const auto &[id, volume] : waterVolumes_)
            if (contains(volume->space)) submit(*volume, at(volume->space).matrix);
    }

    void remove(uint64_t id) {
        // Source scopes remove their members and descendants before removing a parent.
        for (const auto &[child, node] : nodes_)
            if (node.parent == id) throw std::logic_error("Scene space still owns child spaces");
        if (nodes_.contains(id)) {
            // A source can disappear after this frame sampled its member requests. Keep only
            // the composed value, not a live parent dependency or permission for new submissions.
            retired_.insert_or_assign(id, resolve(id, 0));
            nodes_.erase(id);
            std::erase_if(waterVolumes_, [&](const auto &entry) { return entry.second->space == id; });
            ++revision_;
        }
    }

    void beginFrame() {
        retired_.clear();
    }

    void clear() {
        nodes_.clear();
        retired_.clear();
        waterVolumes_.clear();
        ++revision_;
    }
    size_t size() const {
        return nodes_.size();
    }
    uint64_t revision() const {
        return revision_;
    }
};

// Only the render-thread facade mutates. Published states have fully resolved caches
// and are shared read-only; the next actual mutation detaches once for the whole batch.
class Spaces {
    std::shared_ptr<SpacesState> state_ = std::make_shared<SpacesState>();
    SpacesState &write() {
        if (state_.use_count() != 1) state_ = std::make_shared<SpacesState>(*state_);
        state_->frozen_ = false;
        return *state_;
    }

  public:
    using WaterVolume = SpacesState::WaterVolume;
    std::shared_ptr<const SpacesState> snapshot() {
        if (!state_->frozen_) {
            for (const auto &[id, node] : state_->nodes_) state_->resolve(id, 0);
            state_->frozen_ = true;
        }
        return state_;
    }
    const SpacesState &state() const {
        return *state_;
    }
    bool contains(uint64_t id) const {
        return state_->contains(id);
    }
    const SpacePose &at(uint64_t id) const {
        return state_->at(id);
    }
    uint64_t version(uint64_t id) const {
        return state_->version(id);
    }
    uint64_t revision() const {
        return state_->revision();
    }
    size_t size() const {
        return state_->size();
    }
    void forEachWaterVolume(const auto &submit) const {
        state_->forEachWaterVolume(submit);
    }
    void put(uint64_t id, uint64_t parent, const SpacePose &pose) {
        const auto found = state_->nodes_.find(id);
        if (found != state_->nodes_.end() && found->second.parent == parent &&
            found->second.local.matrix == pose.matrix && found->second.local.normal == pose.normal)
            return;
        write().put(id, parent, pose);
    }
    void sectionColour(uint64_t id, const SpacePose::SectionColour &colour) {
        const auto found = state_->nodes_.find(id);
        if (found != state_->nodes_.end() && found->second.sectionColour == colour) return;
        write().sectionColour(id, colour);
    }
    void putWaterVolume(uint64_t id, WaterVolume volume) {
        const auto found = state_->waterVolumes_.find(id);
        if (found != state_->waterVolumes_.end()) {
            const auto &old = *found->second;
            if (old.space == volume.space && old.origin == volume.origin && old.dimensions == volume.dimensions &&
                old.occupancy == volume.occupancy)
                return;
        }
        write().putWaterVolume(id, std::move(volume));
    }
    void removeWaterVolume(uint64_t id) {
        if (state_->waterVolumes_.contains(id)) write().removeWaterVolume(id);
    }
    void remove(uint64_t id) {
        // Preserve invalid parent-removal checks even when the requested identity is absent.
        if (!state_->nodes_.contains(id)) {
            for (const auto &[child, node] : state_->nodes_)
                if (node.parent == id) throw std::logic_error("Scene space still owns child spaces");
            return;
        }
        write().remove(id);
    }
    void beginFrame() {
        if (!state_->retired_.empty()) write().beginFrame();
    }
    void clear() {
        write().clear();
    }
};
} // namespace mcvr::scene
