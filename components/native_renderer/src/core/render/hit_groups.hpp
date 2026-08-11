#pragma once

#include <cstddef>
#include <cstdint>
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
    // Table indexed by Id: shadow -> shadowIndex, a name present in the pass -> its index,
    // anything else -> fallbackIndex. Exactly the per-name rule of the former string lookup.
    template <class NameToIndex>
    std::vector<uint32_t> resolve(const NameToIndex &nameToIndex, uint32_t fallbackIndex, uint32_t shadowIndex) const {
        std::lock_guard lock(mutex_);
        std::vector<uint32_t> table(names_.size(), fallbackIndex);
        for (size_t id = 0; id < names_.size(); ++id) {
            if (id == shadow) {
                table[id] = shadowIndex;
                continue;
            }
            auto found = nameToIndex.find(names_[id]);
            if (found != nameToIndex.end()) table[id] = found->second;
        }
        return table;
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
        return id;
    }
    mutable std::mutex mutex_;
    std::vector<std::string> names_;
    std::unordered_map<std::string, Id, Hash, std::equal_to<>> ids_;
};

inline Id intern(std::string_view name) {
    return Registry::global().intern(name);
}

using Layout = std::shared_ptr<const std::vector<Id>>;
using ResolvedIndices = std::shared_ptr<const std::vector<uint32_t>>;

// Matching immutable pass mappings share resolution across passes and recording slots.
// Each recording keeps its accepted indices and palette together. Another
// slot/pass resolving or resetting the shared cache cannot rewrite that view.
class ResolvedLayout {
    struct Resolution {
        Layout source;
        ResolvedIndices indices;
        std::vector<uint32_t> palette;
    };
    struct State {
        std::mutex mutex;
        std::shared_ptr<const Resolution> current;
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();
    std::shared_ptr<const Resolution> accepted_;

  public:
    static ResolvedLayout
    shared(const std::unordered_map<std::string, uint32_t> &mapping, uint32_t fallback, uint32_t shadowIndex) {
        using Key = std::tuple<std::map<std::string, uint32_t>, uint32_t, uint32_t>;
        static std::mutex mutex;
        static std::map<Key, std::weak_ptr<State>> states;
        std::lock_guard lock(mutex);
        std::erase_if(states, [](const auto &entry) { return entry.second.expired(); });
        auto &entry = states[Key{{mapping.begin(), mapping.end()}, fallback, shadowIndex}];
        ResolvedLayout result;
        if (auto existing = entry.lock())
            result.state_ = std::move(existing);
        else
            entry = result.state_;
        return result;
    }
    template <class Palette>
    ResolvedIndices resolve(const Layout &source, Palette &&palette) {
        if (!source || source->empty()) throw std::invalid_argument("Empty hit-group layout");
        auto &state = *state_;
        std::lock_guard lock(state.mutex);
        const auto &previous = state.current;
        if (previous && (previous->source == source || *previous->source == *source)) {
            accepted_ = previous;
            return accepted_->indices;
        }
        auto table = palette();
        std::vector<uint32_t> indices;
        indices.reserve(source->size());
        for (auto group : *source) {
            if (group >= table.size()) throw std::logic_error("Hit-group id was interned after SBT resolution");
            indices.push_back(table[group]);
        }
        auto accepted = previous && *previous->indices == indices ?
                            previous->indices :
                            std::make_shared<const std::vector<uint32_t>>(std::move(indices));
        auto next = std::make_shared<const Resolution>(Resolution{source, std::move(accepted), std::move(table)});
        state.current = next;
        accepted_ = std::move(next);
        return accepted_->indices;
    }
    const std::vector<uint32_t> &palette() const {
        static const std::vector<uint32_t> empty;
        return accepted_ ? accepted_->palette : empty;
    }
    void reset() noexcept {
        accepted_.reset();
        std::lock_guard lock(state_->mutex);
        state_->current.reset();
    }
};

} // namespace mcvr::hitgroups
