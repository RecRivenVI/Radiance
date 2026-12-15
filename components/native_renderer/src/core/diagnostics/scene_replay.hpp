#pragma once

#include "core/vulkan/as.hpp"
#include "common/shared.hpp"
#include <filesystem>
#include <span>

struct WorldPrepareContext;
struct ChunkPackedData;
namespace mcvr {
struct NamedSceneInput;
struct SceneMetadata;
struct ScenePartitions;
} // namespace mcvr
namespace vk {
class DeviceLocalImage;
class HostVisibleBuffer;
} // namespace vk
namespace mcvr::replay {
// Local diagnostic only. Set before device/geometry creation; a capture.request file
// inside this directory requests exactly one frame. No capture occurs by default.
#ifdef MCVR_BUILD_SCENE_REPLAY
bool captureEnabled() noexcept;
bool captureRequested();
bool active() noexcept;
float exposureFrameSeconds(float liveSeconds) noexcept;
std::shared_ptr<vk::DeviceLocalBuffer> replayChunkLights();
std::shared_ptr<vk::HostVisibleBuffer> replayTextureMapping();
void registerBuffer(uint64_t address, const std::shared_ptr<vk::DeviceLocalBuffer> &buffer);
struct CaptureScene {
    const NamedSceneInput &instances;
    const SceneMetadata &frame;
    const ScenePartitions &parts;
    size_t staticPrefix;
    std::span<const std::byte> contacts;
    std::span<const ChunkPackedData> lights;
};
void capture(const std::shared_ptr<vk::CommandBuffer> &cmd, const CaptureScene &scene);
bool render(WorldPrepareContext &context, bool namedTraversal = false);
void captureOutput(const std::shared_ptr<vk::CommandBuffer> &commands,
                   const std::shared_ptr<vk::DeviceLocalImage> &image);
struct PtInput {
    const char *name;
    std::shared_ptr<vk::DeviceLocalImage> image;
};
bool wantsPtInputs() noexcept;
void capturePtInputs(const std::shared_ptr<vk::CommandBuffer> &commands, std::span<const PtInput> inputs);
int run(const std::filesystem::path &snapshot, const std::filesystem::path &plan, const std::filesystem::path &output);
#else
inline bool captureEnabled() noexcept {
    return false;
}
inline bool captureRequested() {
    return false;
}
inline bool active() noexcept {
    return false;
}
inline float exposureFrameSeconds(float liveSeconds) noexcept {
    return liveSeconds;
}
inline std::shared_ptr<vk::DeviceLocalBuffer> replayChunkLights() {
    return {};
}
inline std::shared_ptr<vk::HostVisibleBuffer> replayTextureMapping() {
    return {};
}
inline void registerBuffer(uint64_t, const std::shared_ptr<vk::DeviceLocalBuffer> &) {}
inline bool render(WorldPrepareContext &, bool = false) {
    return false;
}
inline void captureOutput(const std::shared_ptr<vk::CommandBuffer> &, const std::shared_ptr<vk::DeviceLocalImage> &) {}
#endif
} // namespace mcvr::replay
