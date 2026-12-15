#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <atomic>
#include <memory>
#include <map>
#include <tuple>
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mcvr::hitgroups {

using Id = uint32_t;
inline constexpr std::array<std::string_view, 12> builtinNames{"shadow",
                                                               "default",
                                                               "entity_solid_z_offset_forward",
                                                               "clouds",
                                                               "end_gateway",
                                                               "end_portal",
                                                               "world_no_reflect",
                                                               "text",
                                                               "text_background",
                                                               "transparent_only",
                                                               "priority_outline",
                                                               "world_layers"};
static_assert(builtinNames.size() <= 16);

// Only program-identical built-in aliases collapse. Unknown external names stay
// intact, and an external pass's exact name binding takes precedence at resolution.
inline std::string_view canonicalize(std::string_view name) {
    constexpr std::array outline{
        "priority_outline_black",     "priority_outline_dark_blue",    "priority_outline_dark_green",
        "priority_outline_dark_aqua", "priority_outline_dark_red",     "priority_outline_dark_purple",
        "priority_outline_gold",      "priority_outline_gray",         "priority_outline_dark_gray",
        "priority_outline_blue",      "priority_outline_green",        "priority_outline_aqua",
        "priority_outline_red",       "priority_outline_light_purple", "priority_outline_yellow"};
    constexpr std::array text{"text_intensity", "text_see_through", "text_intensity_see_through", "text_polygon_offset",
                              "text_intensity_polygon_offset"};
    constexpr std::array transparent{"lightning",    "beacon_beam", "entity_translucent_emissive",
                                     "energy_swirl", "dragon_rays", "crumbling"};
    if (std::ranges::find(outline, name) != outline.end()) return "priority_outline";
    if (std::ranges::find(text, name) != text.end()) return "text";
    if (name == "text_background_see_through") return "text_background";
    if (std::ranges::find(transparent, name) != transparent.end()) return "transparent_only";
    return name;
}

inline std::string_view builtinRole(std::string_view name) {
    const auto canonical = canonicalize(name);
    const auto found = std::ranges::find(builtinNames, canonical);
    return found != builtinNames.end() ? *found : "default";
}
inline uint32_t builtinIndex(std::string_view name) {
    const auto role = builtinRole(name);
    return uint32_t(std::ranges::find(builtinNames, role) - builtinNames.begin());
}

// Instance records start with this group; the SBT maps it to the pass's shadow hit group.
inline constexpr Id shadow = 0;

// Process-wide, append-only interning of hit-group names. Producers with persistent geometry
// resolve their names once; per-frame scene assembly then appends integers instead of strings,
// and SBT setup resolves each distinct name once per pass instead of once per geometry.
class Registry {
  public:
    // Names come from RenderType/layer names and a fixed outline palette; exceeding this bound
    // indicates an unbounded producer, which must be fixed rather than silently interned.
    static constexpr size_t limit = 65536;

    Registry() {
        for (auto &pair : builtinPairs_) pair.store(unpublishedPair, std::memory_order_relaxed);
        internLocked("shadow");
    }

    Id intern(std::string_view name) {
        std::lock_guard lock(mutex_);
        return internLocked(name);
    }
    size_t size() const {
        std::lock_guard lock(mutex_);
        return names_.size();
    }
    std::string name(Id id) const {
        std::lock_guard lock(mutex_);
        if (id >= names_.size()) throw std::out_of_range("Unknown hit-group id");
        return names_[id];
    }
    uint32_t builtinPairOffset(Id id) const {
        if (id >= limit) throw std::out_of_range("Unknown hit-group id");
        const auto pair = builtinPairs_[id].load(std::memory_order_acquire);
        if (pair == unpublishedPair) throw std::out_of_range("Unknown hit-group id");
        return pair;
    }
    static Registry &global() {
        static Registry registry;
        return registry;
    }

  private:
    struct Hash {
        using is_transparent = void;
        size_t operator()(std::string_view value) const noexcept {
            return std::hash<std::string_view>{}(value);
        }
    };
    Id internLocked(std::string_view name) {
        if (auto found = ids_.find(name); found != ids_.end()) return found->second;
        if (names_.size() >= limit) throw std::length_error("Hit-group name registry exceeded its bound");
        const auto id = static_cast<Id>(names_.size());
        names_.emplace_back(name);
        ids_.emplace(names_.back(), id);
        builtinPairs_[id].store(uint8_t(2 * builtinIndex(name)), std::memory_order_release);
        return id;
    }
    static constexpr uint8_t unpublishedPair = UINT8_MAX;
    static_assert(std::atomic<uint8_t>::is_always_lock_free);
    std::array<std::atomic<uint8_t>, limit> builtinPairs_{};
    mutable std::mutex mutex_;
    std::vector<std::string> names_;
    std::unordered_map<std::string, Id, Hash, std::equal_to<>> ids_;
};

inline Id intern(std::string_view name) {
    return Registry::global().intern(name);
}
inline uint32_t builtinPairOffset(Id id) {
    return Registry::global().builtinPairOffset(id);
}

using Layout = std::shared_ptr<const std::vector<Id>>;
// One class table is shared by every pass of an external pack. Exact names
// precede built-in aliases; absent names select default. Built-in tables contain
// only the twelve program classes, independent of scene size and raw registry growth.
class Palette {
    std::vector<std::string> names_;
    std::unordered_map<std::string, uint32_t> indices_;

  public:
    Palette() {
        for (auto name : builtinNames) add(name);
    }
    void add(std::string_view name) {
        if (indices_.contains(std::string(name))) return;
        if (names_.size() >= (1u << 23u)) throw std::length_error("Paired SBT exceeds TLAS offset width");
        indices_.emplace(name, uint32_t(names_.size()));
        names_.emplace_back(name);
    }
    uint32_t index(std::string_view name) const {
        auto found = indices_.find(std::string(name));
        if (found == indices_.end()) found = indices_.find(std::string(canonicalize(name)));
        return found == indices_.end() ? indices_.at("default") : found->second;
    }
    const auto &names() const {
        return names_;
    }
    template <class Mapping>
    std::vector<uint32_t> records(const Mapping &mapping, uint32_t fallback, uint32_t shadowIndex) const {
        std::vector<uint32_t> result;
        result.reserve(names_.size() * 2);
        for (const auto &name : names_) {
            auto found = mapping.find(name);
            if (found == mapping.end()) found = mapping.find(std::string(canonicalize(name)));
            result.push_back(shadowIndex);
            result.push_back(found == mapping.end() ? fallback : found->second);
        }
        return result;
    }
};

} // namespace mcvr::hitgroups
