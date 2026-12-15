#pragma once
namespace vk {
// Pending retained builds may be recorded again after an abandoned frame. Their
// existing lease is held only until successful submission, never for residency.
class StagingPayloadLifetime {
    bool buildPending_ = false;

  public:
    void holdForBuild() noexcept {
        buildPending_ = true;
    }
    void release() noexcept {
        buildPending_ = false;
    }
    bool buildPending() const noexcept {
        return buildPending_;
    }
    bool consumeAfterRecord(bool persistent) const noexcept {
        return !persistent && !buildPending_;
    }
};
} // namespace vk
