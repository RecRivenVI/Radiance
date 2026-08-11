#pragma once

#include "core/diagnostics/frame_profile.hpp"
#include "core/render/external_chunk_handle.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mcvr::chunkInput {
// All accesses use the existing scene input mutex, including the paired data vector.
class Queue {
  public:
    using Iterator = std::map<int64_t, uint64_t>::const_iterator;

    void put(int64_t slot, uint64_t bytes) {
        auto [entry, inserted] = rows_.try_emplace(slot, bytes);
        if (!inserted) {
            bytes_ -= entry->second;
            entry->second = bytes;
        }
        bytes_ += bytes;
    }

    Iterator erase(Iterator entry) {
        bytes_ -= entry->second;
        return rows_.erase(entry);
    }

    void erase(int64_t slot) {
        auto entry = rows_.find(slot);
        if (entry != rows_.end()) erase(entry);
    }

    void clear() {
        rows_.clear();
        bytes_ = 0;
    }

    bool empty() const {
        return rows_.empty();
    }
    size_t size() const {
        return rows_.size();
    }
    uint64_t bytes() const {
        return bytes_;
    }
    auto slots() const {
        return std::views::keys(rows_);
    }
    auto slotsFrom(int64_t first) const {
        return std::ranges::subrange(rows_.lower_bound(first), rows_.end()) | std::views::keys;
    }
    Iterator begin() const {
        return rows_.begin();
    }
    Iterator end() const {
        return rows_.end();
    }

  private:
    std::map<int64_t, uint64_t> rows_;
    uint64_t bytes_ = 0;
};

template <typename Owner>
struct Admission {
    uint32_t slot, generation;
    int64_t version;
    // A weak identity rejects reset/reuse even when the handle table starts at generation zero again.
    // It does not keep the old owner's GPU resources alive during CPU preparation or shutdown.
    std::weak_ptr<Owner> owner;
};

template <typename Owner, typename Prepare, typename Publish>
bool submit(std::recursive_mutex &mutex,
            const ExternalChunkHandleTable &handles,
            std::vector<std::shared_ptr<Owner>> &owners,
            int64_t handle,
            int64_t requestedVersion,
            Prepare &&prepare,
            Publish &&publish) {
    std::optional<Admission<Owner>> admission;
    {
        std::unique_lock lock(mutex, std::defer_lock);
        {
            profile::Scope wait("chunk-input-resolve-lock-wait");
            lock.lock();
        }
        auto slot = handles.resolve(handle);
        if (!slot || *slot >= owners.size() || !owners[*slot]) return false;
        auto &owner = *owners[*slot];
        if (requestedVersion >= 0 && requestedVersion < owner.desiredVersion) return false;
        if (requestedVersion < 0 && owner.latestVersion == std::numeric_limits<int64_t>::max())
            throw std::overflow_error("Chunk mesh revision exhausted");
        const int64_t version = requestedVersion >= 0 ? requestedVersion : owner.latestVersion++;
        owner.desiredVersion = std::max(owner.desiredVersion, version);
        admission.emplace(Admission<Owner>{*slot, handles.generation(*slot), version, owners[*slot]});
    }

    // This owns its copied input. It must not create GPU resources or access mutable scene state.
    auto prepared = std::forward<Prepare>(prepare)(*admission);

    std::unique_lock lock(mutex, std::defer_lock);
    {
        profile::Scope wait("chunk-input-publish-lock-wait");
        lock.lock();
    }
    profile::Scope held("chunk-input-publish-lock-held");
    const auto slot = admission->slot;
    if (!handles.isCurrent(slot, admission->generation) || slot >= owners.size() || !owners[slot] ||
        admission->owner.lock() != owners[slot] || admission->version != owners[slot]->desiredVersion)
        return false;
    std::forward<Publish>(publish)(*admission, std::move(prepared));
    return true;
}
} // namespace mcvr::chunkInput
