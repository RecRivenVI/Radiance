#include "core/vulkan/image_sync.hpp"
#include "core/diagnostics/scene_replay.hpp"
#include "core/render/replay_hit_partitions.hpp"
#include "core/diagnostics/scene_replay_contract.hpp"
#include "core/diagnostics/scene_snapshot.hpp"
#include "core/diagnostics/scene_replay_camera.hpp"
#include "core/diagnostics/sharc_audit.hpp"
#include "core/render/buffers.hpp"
#include "core/render/chunks.hpp"
#include "core/render/entities.hpp"
#include "core/render/pipeline.hpp"
#include "core/render/render_framework.hpp"
#include "core/render/frame_execution.hpp"
#include "core/render/renderer.hpp"
#include "core/render/streamline_runtime.hpp"
#include "core/render/textures.hpp"
#include "core/render/world.hpp"
#include "core/render/scene_scope.hpp"
#include "core/render/static_chunk_scene.hpp"
#include "core/render/chunk_geometry_layout.hpp"
#include "core/render/quad_topology.hpp"
#include "core/render/material_palette.hpp"
#include "core/render/compact_material.hpp"
#include "common/render_abi.hpp"
#include "core/render/modules/world/ray_tracing/submodules/world_prepare.hpp"
#include "core/render/modules/world/shader_pack/shader_pack.hpp"
#include "core/logging.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <set>
#include <span>
#include <string_view>
#include <unordered_map>
#include <glm/gtc/packing.hpp>
#include "core/render/medium_contact_publication.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "mz.h"
#include "mz_strm.h"
#include "mz_zip.h"
#include "mz_zip_rw.h"
#ifdef _WIN32
#    define GLFW_EXPOSE_NATIVE_WIN32
#    include <GLFW/glfw3native.h>
#    include <psapi.h>
#endif

namespace mcvr::replay {
using Json = nlohmann::json;
namespace {
    std::mutex registryMutex;
    std::map<uint64_t, std::weak_ptr<vk::DeviceLocalBuffer>> registry;
    std::map<const vk::BLAS *, VkBuildAccelerationStructureFlagsKHR> blasFlags;
    std::atomic<bool> registrationFinished{false};
    std::vector<ChunkPackedData> capturedChunkLights;
    bool captureConfigured() noexcept {
        static const bool enabled = [] {
            const auto p = std::getenv("RADIANCE_SCENE_CAPTURE");
            return p && *p;
        }();
        return enabled;
    }
    const std::filesystem::path &captureRoot() {
        static const std::filesystem::path root = [] {
            const auto value = std::getenv("RADIANCE_SCENE_CAPTURE");
            return value ? std::filesystem::path(value) : std::filesystem::path{};
        }();
        return root;
    }
    void check(bool condition, const char *message) {
        if (!condition) throw std::runtime_error(message);
    }
    void write(const std::filesystem::path &file, const void *bytes, size_t count) {
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.write(static_cast<const char *>(bytes), count);
    }
    template <class T>
    Json raw(const T &value) {
        const auto p = reinterpret_cast<const uint8_t *>(&value);
        return std::vector<uint8_t>(p, p + sizeof(T));
    }
    template <class T>
    void decodeInto(const Json &value, T &result) {
        const auto bytes = value.get<std::vector<uint8_t>>();
        if constexpr (std::is_same_v<T, vk::Data::WorldUBO>) {
            check(bytes.size() == mcvr::abi::WORLD_UNIFORM_WIRE_BYTES || bytes.size() == sizeof(T),
                  "Snapshot WorldUBO ABI differs from this replay build");
            result = {};
        } else {
            check(bytes.size() == sizeof(T), "Snapshot ABI differs from this replay build");
        }
        std::memcpy(&result, bytes.data(), bytes.size());
    }
    template <class T>
    T unraw(const Json &value) {
        // The Java render thread has a 1 MiB stack. Large frozen tables are
        // decoded into heap-owned storage, never returned through this helper.
        static_assert(sizeof(T) <= 4096);
        T result{};
        decodeInto(value, result);
        return result;
    }
    template <class T>
    const T &uniform(const std::shared_ptr<vk::HostVisibleBuffer> &buffer) {
        check(buffer && buffer->size() == sizeof(T), "Missing snapshot uniform buffer");
        return *static_cast<const T *>(buffer->mappedPtr());
    }
    std::vector<VkBufferImageCopy> regions(const std::shared_ptr<vk::DeviceLocalImage> &image, uint64_t &bytes) {
        check(image->depth() == 1 && image->layer() == 1, "Replay v1 requires 2D single-layer textures");
        std::vector<VkBufferImageCopy> result;
        const auto texel = vk::formatToByte(image->vkFormat());
        check(texel > 0, "Unsupported texture format in scene snapshot");
        bytes = 0;
        for (uint32_t mip = 0; mip < image->mipLevels(); ++mip) {
            bytes = (bytes + 3) & ~uint64_t(3);
            VkBufferImageCopy r{};
            r.bufferOffset = bytes;
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
            r.imageExtent = {std::max(1u, image->width() >> mip), std::max(1u, image->height() >> mip), 1};
            bytes += uint64_t(r.imageExtent.width) * r.imageExtent.height * texel;
            result.push_back(r);
        }
        return result;
    }
    void transition(const std::shared_ptr<vk::CommandBuffer> &cmd,
                    const std::shared_ptr<vk::DeviceLocalImage> &image,
                    VkImageLayout from,
                    VkImageLayout to) {
        cmd->barriersBufferImage({}, {vk::imageBarrierFrom(image, from, to, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                                                           image->fullSubresourceRange())});
    }
    // Large readbacks must not borrow the upload-buffer policy: sequential-write
    // mapped allocations may reside in host-visible VRAM on resizable-BAR devices.
    // This local diagnostic requires non-device-local host memory and fails closed
    // if the device exposes no such memory type. Ordinary buffers are unchanged.
    struct SystemReadback {
        std::shared_ptr<vk::VMA> allocator;
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VmaAllocationInfo info{};
        uint64_t byteSize;
        SystemReadback(const std::shared_ptr<Framework> &fw, uint64_t bytes) : allocator(fw->vma()), byteSize(bytes) {
            VkPhysicalDeviceMemoryProperties properties{};
            vkGetPhysicalDeviceMemoryProperties(fw->physicalDevice()->vkPhysicalDevice(), &properties);
            uint32_t types = 0;
            for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
                const auto flags = properties.memoryTypes[i].propertyFlags;
                if ((flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && !(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                    types |= 1u << i;
            }
            check(types != 0, "Capture needs non-device-local host memory; no safe readback heap");
            VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            create.size = bytes;
            create.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            VmaAllocationCreateInfo alloc{};
            alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
            alloc.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
            alloc.memoryTypeBits = types;
            check(vmaCreateBuffer(allocator->allocator(), &create, &alloc, &buffer, &allocation, &info) == VK_SUCCESS,
                  "Cannot allocate system-memory scene readback");
        }
        ~SystemReadback() {
            if (buffer) vmaDestroyBuffer(allocator->allocator(), buffer, allocation);
        }
        VkBuffer vkBuffer() const {
            return buffer;
        }
        uint64_t size() const {
            return byteSize;
        }
        void *mappedPtr() const {
            return info.pMappedData;
        }
        void downloadFromBuffer() {
            check(vmaInvalidateAllocation(allocator->allocator(), allocation, 0, byteSize) == VK_SUCCESS,
                  "Cannot invalidate scene readback memory");
        }
    };
    struct Capture {
        std::filesystem::path root;
        Json manifest;
        std::shared_ptr<vk::Device> device;
        VkEvent done = VK_NULL_HANDLE;
        bool sealed = false;
        struct Readback {
            std::string name;
            std::shared_ptr<SystemReadback> buffer;
        };
        std::vector<Readback> readbacks;
        std::vector<std::shared_ptr<void>> owners;
        std::vector<std::shared_ptr<const void>> sceneOwners;
        uint64_t bytes = 0;
        uint64_t limit = captureByteLimit;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        ~Capture() noexcept {
            // Retained until the actual frame fence retires. The event also prevents a
            // failed/unsubmitted frame or lost device from publishing a valid snapshot.
            try {
                check(sealed && vkGetEventStatus(device->vkDevice(), done) == VK_EVENT_SET,
                      "Scene capture did not complete on the GPU");
                SnapshotZip zip(root / "blobs.zip.partial");
                for (const auto &item : readbacks) {
                    item.buffer->downloadFromBuffer();
                    zip.add(item.name,
                            {static_cast<const uint8_t *>(item.buffer->mappedPtr()), size_t(item.buffer->size())});
                }
                zip.close();
                std::filesystem::rename(root / "blobs.zip.partial", root / "blobs.zip");
                manifest["readback_bytes"] = bytes;
                const auto data = manifest.dump(2);
                write(root / "scene.json.partial", data.data(), data.size());
                std::filesystem::rename(root / "scene.json.partial", root / "scene.json");
                mcvr::log::info("SceneReplay")
                    << "GPU snapshot completed: " << root.string() << " bytes=" << bytes << std::endl;
            } catch (const std::exception &e) {
                try {
                    if (!std::filesystem::exists(root / "capture-error.txt"))
                        std::ofstream(root / "capture-error.txt") << e.what();
                } catch (...) {}
            }
            if (done) vkDestroyEvent(device->vkDevice(), done, nullptr);
        }
        std::shared_ptr<SystemReadback>
        readback(const std::string &name, uint64_t size, const std::shared_ptr<Framework> &fw) {
            addBytes(bytes, size, limit);
            auto result = std::make_shared<SystemReadback>(fw, size);
            readbacks.push_back({name, result});
            return result;
        }
    };
    std::weak_ptr<Capture> currentCapture;
    struct ReplayOpacity {
        struct Geometry {
            VkMicromapUsageEXT usage{};
            VkAccelerationStructureTrianglesOpacityMicromapEXT info{
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT};
        };
        std::shared_ptr<vk::Device> device;
        std::shared_ptr<vk::DeviceLocalBuffer> storage;
        VkMicromapEXT handle = VK_NULL_HANDLE;
        std::map<std::pair<size_t, size_t>, Geometry> geometries;

        ~ReplayOpacity() {
            if (handle) vkDestroyMicromapEXT(device->vkDevice(), handle, nullptr);
        }
    };
    struct Replay {
        Json manifest;
        std::filesystem::path root;
        std::unique_ptr<SnapshotReader> archive;
        std::unique_ptr<vk::Data::TextureMapping> mapping;
        std::shared_ptr<vk::HostVisibleBuffer> mappingBuffer;
        vk::Data::WorldUBO capturedWorld{};
        vk::Data::SkyUBO capturedSky{};
        std::vector<std::shared_ptr<vk::DeviceLocalBuffer>> buffers;
        std::vector<AddressRange> ranges;
        std::unique_ptr<ReplayOpacity> opacity;
        std::vector<std::shared_ptr<vk::BLAS>> blases;
        std::shared_ptr<vk::TLAS> frozenTlas;
        bool hasPriorityInstances = false;
        mcvr::hitgroups::Layout hitLayout;
        struct Instance {
            VkTransformMatrixKHR transform;
            uint32_t custom, mask, sbt, flags;
            size_t blas;
            bool isChunk = false;
        };
        std::vector<Instance> instances;
        std::vector<uint32_t> offsets;
        std::vector<glm::uvec2> sampleKeys;
        std::vector<uint64_t> indices, positions, materials;
        std::vector<glm::mat4> previous;
        std::vector<glm::mat4> capturedTransforms;
        std::unique_ptr<ReplayCamera> camera;
        glm::dvec3 previousCameraOffset{0.0};
        std::vector<vk::VertexFormat::InstanceAppearance> appearances;
        std::vector<std::string> hitGroups;
        std::vector<glm::vec4> water;
        std::shared_ptr<vk::DeviceLocalBuffer> contacts;
        std::shared_ptr<vk::DeviceLocalBuffer> chunkLights;
        uint64_t sampleFrame = 0;
        uint32_t seedOffset = 0;
        float exposureFrameSeconds = 0;
        vk::Data::WorldUBO previousUniform{};
        bool wantImage = false;
        bool wantPtInputs = false;
        struct PtReadback {
            Json info;
            std::shared_ptr<SystemReadback> data;
        };
        std::vector<PtReadback> ptReadbacks;
        std::shared_ptr<SystemReadback> imageReadback;
        VkFormat imageFormat = VK_FORMAT_UNDEFINED;
        bool initialized = false;
        // Setup ownership survives exceptions until run() synchronizes/handles device loss.
        std::shared_ptr<vk::CommandBuffer> setupCommand;
        std::shared_ptr<vk::Fence> setupFence;
        std::vector<std::shared_ptr<void>> setupOwners;
        std::vector<std::shared_ptr<void>> opacityBuildOwners;
    };
    std::unique_ptr<Replay> replay;
    uint64_t replayBudget() {
        const uint64_t limit = replay->manifest.value("readback_budget", captureByteLimit);
        check(limit > 0 && limit <= maximumCaptureBytes, "Invalid snapshot memory budget");
        return limit;
    }
    std::vector<uint8_t> readBlob(const Json &record) {
        auto name = record.at("file").get<std::string>();
        check(std::filesystem::path(name).filename() == std::filesystem::path(name), "Invalid snapshot blob path");
        const uint64_t size = record.at("bytes");
        check(size > 0 && size <= maximumCaptureBytes, "Invalid snapshot blob size");
        return replay->archive->read(name, size);
    }
} // namespace

bool captureEnabled() noexcept {
    // getenv does not allocate. Avoid registry/metadata work in ordinary clients.
    return captureConfigured() && !registrationFinished.load(std::memory_order_relaxed);
}
bool active() noexcept {
    return bool(replay);
}
float exposureFrameSeconds(float liveSeconds) noexcept {
    return replay && replay->exposureFrameSeconds > 0 ? replay->exposureFrameSeconds : liveSeconds;
}
void registerBlasFlags(const vk::BLAS *blas, VkBuildAccelerationStructureFlagsKHR flags) {
    std::lock_guard lock(registryMutex);
    blasFlags[blas] = flags;
}
void registerBuffer(uint64_t address, const std::shared_ptr<vk::DeviceLocalBuffer> &buffer) {
    if (registrationFinished.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(registryMutex);
    if (registrationFinished.load(std::memory_order_relaxed)) return;
    registry[address] = buffer;
    // A live large scene can permanently exceed 8192 entries. Do not walk the
    // whole map for every address lookup in that case.
    static RegistryPruneBudget prune;
    if (prune.due(registry.size())) std::erase_if(registry, [](const auto &p) { return p.second.expired(); });
}

void captureChunkLights(std::span<const ChunkPackedData> table) {
    if (captureEnabled() && !SceneRecordingScope::active() &&
        std::filesystem::exists(captureRoot() / "capture.request"))
        capturedChunkLights.assign(table.begin(), table.end());
}

std::shared_ptr<vk::DeviceLocalBuffer> replayChunkLights() {
    return replay ? replay->chunkLights : nullptr;
}

std::shared_ptr<vk::HostVisibleBuffer> replayTextureMapping() {
    return replay ? replay->mappingBuffer : nullptr;
}

void capture(WorldPrepareContext &context,
             const vk::TLASBuilder::TLASInstanceBuilder &instances,
             const std::vector<uint32_t> &offsets,
             const std::vector<uint64_t> &dynamicIndices,
             const std::vector<uint64_t> &dynamicPositions,
             const std::vector<uint64_t> &dynamicMaterials,
             const std::vector<vk::VertexFormat::InstanceAppearance> &dynamicAppearances,
             std::span<const std::byte> contacts,
             const std::vector<glm::vec4> &water,
             const std::shared_ptr<const mcvr::StaticChunkScene> &staticScene,
             size_t staticPrefix,
             std::span<const glm::uvec2> sampleKeys,
             const mcvr::RigidSceneColumns::Publication &rigid) {
    if (!captureEnabled()) return;
    if (SceneRecordingScope::active()) return;
    static bool consumed = false;
    if (consumed || !std::filesystem::exists(captureRoot() / "capture.request")) return;
    // A request arriving after resetFrame must wait for the matching uploaded light table.
    if (Renderer::options.collectChunkEmission && capturedChunkLights.empty()) return;
    consumed = true;
    registrationFinished.store(true, std::memory_order_relaxed);
    auto fw = Renderer::instance().framework();
    auto cmd = context.frameworkContext.lock()->worldCommandBuffer;
    auto cap = std::make_shared<Capture>();
    cap->root = captureRoot();
    cap->device = fw->device();
    cap->commands = cmd->vkCommandBuffer();
    currentCapture = cap;
    fw->frameResourceRetainer().retain(cap);
    try {
        cap->limit = captureBudget(std::getenv("RADIANCE_SCENE_CAPTURE_MAX_MIB"));
        std::filesystem::rename(cap->root / "capture.request", cap->root / "capture.accepted");
        check(!Renderer::options.dlssFrameGeneration, "Replay v1 comparison requires FG disabled in capture");
        const auto post = Renderer::instance().world()->entities()->entityPostBatch();
        check(!post || post->entities.empty(), "Replay v1 cannot omit post-raster world geometry");
        auto flatten = [&](const auto &values, auto member, size_t column) {
            using T = typename std::decay_t<decltype(values)>::value_type;
            auto table =
                staticScene ? staticScene->table<T>(values, staticPrefix, member) : mcvr::sceneTable<T>(values);
            table.leading = rigid[column];
            std::vector<T> result(table.size() / sizeof(T));
            table.write(std::as_writable_bytes(std::span(result)));
            return result;
        };
        const auto indices = flatten(dynamicIndices, &mcvr::StaticChunkPage::indices, 0);
        const auto positions = flatten(dynamicPositions, &mcvr::StaticChunkPage::positions, 1);
        const auto materials = flatten(dynamicMaterials, &mcvr::StaticChunkPage::materials, 2);
        const auto appearances = flatten(dynamicAppearances, &mcvr::StaticChunkPage::appearances, 5);
        auto &m = cap->manifest;
        m = {{"version", 2},
             {"scope", "static PT TLAS; fixed camera; independent temporal warmup; no GUI"},
             {"pipeline", Json::parse(fw->pipeline()->worldPipelineBlueprint()->replayDescription())},
             {"runtime_root", Renderer::folderPath.string()},
             {"options", raw(Renderer::options)},
             {"width", fw->swapchain()->vkExtent().width},
             {"height", fw->swapchain()->vkExtent().height},
             {"offsets", offsets},
             {"indices", indices},
             {"positions", positions},
             {"materials", materials},
             {"hit_groups", Json::array()}};
        for (auto id : context.hitGroups) m["hit_groups"].push_back(mcvr::hitgroups::Registry::global().name(id));
        if (!sampleKeys.empty()) {
            auto &keys = m["sample_keys"] = Json::array();
            for (const auto &key : sampleKeys) keys.push_back({key.x, key.y});
        }
        m["medium_contacts"] =
            std::vector<uint8_t>(reinterpret_cast<const uint8_t *>(contacts.data()),
                                 reinterpret_cast<const uint8_t *>(contacts.data()) + contacts.size());
        for (auto item : water) m["water_exclusions"].push_back(raw(item));
        cap->sceneOwners = instances.owners;
        const auto b = Renderer::instance().buffers();
        auto world = uniform<vk::Data::WorldUBO>(b->worldUniformBuffer());
        world.sceneCameraOffset = glm::vec4(0);
        world.sceneReserved = glm::vec4(0);
        check(world.lodGeometry == 0, "Snapshot v2 has no LoD coverage table; disable Voxy for this capture");
        m["world"] = raw(world);
        std::ifstream identity(cap->root / "capture-identity.json");
        check(bool(identity), "Capture needs capture-identity.json from the replay preparation command");
        identity >> m["source"];
        m["format"] = "radiance-native-scene-v2: local ABI, ZIP/Deflate blobs";
        m["sky"] = raw(uniform<vk::Data::SkyUBO>(b->skyUniformBuffer()));
        m["mapping"] = raw(uniform<vk::Data::TextureMapping>(b->textureMappingBuffer()));
        m["readback_budget"] = cap->limit;
        m["settings"] = {{"bounces", Renderer::options.rayBounces},
                         {"fg", Renderer::options.dlssFrameGeneration},
                         {"denoiser", Renderer::options.denoiserMode},
                         {"dlssMode", Renderer::options.dlssMode},
                         {"upscalerQuality", Renderer::options.upscalerQuality},
                         {"maxFps", Renderer::options.maxFps},
                         {"inactiveFps", Renderer::options.inactivityFpsLimit}};
        m["readback_heap"] = "host-visible non-device-local";
        // ToneMapping owns its exposure/history resources. The legacy Buffers
        // exposure slot is not an input to this graph and is normally absent.
        for (auto &a : appearances) m["appearances"].push_back(raw(a));
        std::map<const vk::BLAS *, size_t> blasIds;
        std::set<uint64_t> needed;
        for (uint64_t address : indices) needed.insert(address & ~uint64_t(RADIANCE_COMPACT_MESH_STREAM));
        for (uint64_t address : positions) needed.insert(address & ~uint64_t(RADIANCE_COMPACT_MESH_STREAM));
        constexpr uint64_t materialTagMask = mcvr::compactMaterial::addressTag | mcvr::materialPalette::addressTag;
        for (uint64_t address : materials) needed.insert(address & ~materialTagMask);
        if (Renderer::options.collectChunkEmission) {
            auto &table = m["chunk_lights"] = Json::array();
            for (const auto &chunk : capturedChunkLights) {
                table.push_back(
                    {chunk.x, chunk.y, chunk.z, chunk.geometryCount, chunk.lightCount, chunk.lightBufferAddress});
                if (chunk.lightBufferAddress) needed.insert(chunk.lightBufferAddress);
            }
            std::vector<ChunkPackedData>().swap(capturedChunkLights);
        }
        for (size_t instance = 0; instance < instances.instances.size(); ++instance) {
            const auto &item = instances.instances[instance];
            if (item.accelerationStructureReference == 0) continue;
            auto transform = item.transform;
            const auto staticRange = context.capturedStaticInstances;
            const bool packedStatic = instance >= staticRange.x && instance < size_t(staticRange.x) + staticRange.y;
            for (int axis = 0; axis < 3; ++axis) {
                if (packedStatic) {
                    int32_t origin;
                    std::memcpy(&origin, &transform.matrix[axis][3], sizeof(origin));
                    transform.matrix[axis][3] = float(double(origin) - context.recordingCamera[axis]);
                } else {
                    transform.matrix[axis][3] -= float(context.recordingCamera[axis] - context.referenceOrigin[axis]);
                }
            }
            const uint32_t custom = context.capturedCustomIndices.at(instance), mask = item.mask,
                           sbt = context.capturedGroupOffsets.at(instance), flags = item.flags;
            const auto *blas = instances.instanceModels.at(instance);
            auto [it, fresh] = blasIds.emplace(blas, blasIds.size());
            if (fresh) {
                check(!blas->captureGeometries.empty(), "BLAS predates capture enablement");
                Json geometries = Json::array();
                for (size_t i = 0; i < blas->captureGeometries.size(); ++i) {
                    const auto &g = blas->captureGeometries[i];
                    const auto &t = g.geometry.triangles;
                    check(g.geometryType == VK_GEOMETRY_TYPE_TRIANGLES_KHR && !g.pNext && !t.pNext &&
                              t.transformData.deviceAddress == 0,
                          "Unsupported BLAS geometry in snapshot");
                    needed.insert(t.vertexData.deviceAddress);
                    needed.insert(t.indexData.deviceAddress);
                    geometries.push_back({{"flags", g.flags},
                                          {"vertices", t.vertexData.deviceAddress},
                                          {"indices", t.indexData.deviceAddress},
                                          {"stride", t.vertexStride},
                                          {"max_vertex", t.maxVertex},
                                          {"format", t.vertexFormat},
                                          {"index_type", t.indexType},
                                          {"primitives", blas->capturePrimitiveCounts.at(i)}});
                }
                m["blases"].push_back(geometries);
                {
                    std::lock_guard lock(registryMutex);
                    m["blas_flags"].push_back(blasFlags.at(blas));
                }
            }
            m["instances"].push_back({{"transform", raw(transform)},
                                      {"custom", custom},
                                      {"mask", mask},
                                      {"sbt", sbt},
                                      {"flags", flags},
                                      {"blas", it->second}});
        }
        for (size_t offset = 0; offset + sizeof(medium::Filter) <= contacts.size(); offset += sizeof(medium::Filter)) {
            medium::Filter filter;
            std::memcpy(&filter, contacts.data() + offset, sizeof(filter));
            if (filter.primitives) needed.insert(filter.primitives);
            if (filter.neighbors) needed.insert(filter.neighbors);
        }
        for (const auto &a : appearances) {
            const uint64_t address = uint64_t(a.surfaceLayerAddressLo) | (uint64_t(a.surfaceLayerAddressHi) << 32);
            if (address) needed.insert(address);
        }
        // Resolve only live owners of addresses actually submitted in this frame.
        std::map<uint64_t, std::shared_ptr<vk::DeviceLocalBuffer>> sources;
        {
            std::lock_guard lock(registryMutex);
            for (auto address : needed) {
                if (!address) continue;
                auto [base, owner] = resolveOwner(registry, address);
                sources.emplace(base, std::move(owner));
            }
            registry.clear();
            blasFlags.clear();
        }
        auto textures = Renderer::instance().textures();
        std::lock_guard textureLock(textures->mtx_);
        uint64_t planned = 0;
        for (const auto &[address, source] : sources) addBytes(planned, source->size(), cap->limit);
        for (const auto &[id, source] : textures->textures_) {
            if (!source || textures->isFramebufferTexture(id) || source->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ||
                source->fullSubresourceRange().aspectMask != VK_IMAGE_ASPECT_COLOR_BIT)
                continue;
            uint64_t bytes;
            regions(source, bytes);
            addBytes(planned, bytes, cap->limit);
        }
        // Reserve at least RGBA32F-sized output before allocating any readback.
        addBytes(planned, uint64_t(fw->swapchain()->vkExtent().width) * fw->swapchain()->vkExtent().height * 16,
                 cap->limit);
        check(std::filesystem::space(cap->root).available >= planned, "Insufficient snapshot disk space");
#ifdef _WIN32
        MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
        check(GlobalMemoryStatusEx(&memory) && planned <= memory.ullAvailPhys / 4,
              "Capture exceeds one quarter of available physical system memory");
#endif
        m["preflight_bytes_reserved"] = planned;
        mcvr::log::info("SceneReplay") << "Readback preflight: system_memory=true reserved_bytes=" << planned
                                       << " buffers=" << sources.size() << " instances=" << instances.instances.size()
                                       << std::endl;
        cmd->barriersMemory(
            {{VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
              VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT}});
        for (auto &[address, source] : sources) {
            const auto name = "buffer-" + std::to_string(m["buffers"].size()) + ".bin";
            auto dest = cap->readback(name, source->size(), fw);
            VkBufferCopy region{0, 0, source->size()};
            vkCmdCopyBuffer(cmd->vkCommandBuffer(), source->vkBuffer(), dest->vkBuffer(), 1, &region);
            cap->owners.push_back(source);
            m["buffers"].push_back({{"address", address}, {"bytes", source->size()}, {"file", name}});
        }
        m["fallbacks"] = textures->releasedTextureFallbacks_;
        for (auto &[id, source] : textures->textures_) {
            if (!source || textures->isFramebufferTexture(id) || source->imageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ||
                source->fullSubresourceRange().aspectMask != VK_IMAGE_ASPECT_COLOR_BIT) {
                m["excluded_texture_ids"].push_back(id);
                continue;
            }
            uint64_t bytes;
            auto copies = regions(source, bytes);
            const auto name = "texture-" + std::to_string(id) + ".bin";
            auto dest = cap->readback(name, bytes, fw);
            const auto layout = source->imageLayout();
            transition(cmd, source, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            vkCmdCopyImageToBuffer(cmd->vkCommandBuffer(), source->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   dest->vkBuffer(), static_cast<uint32_t>(copies.size()), copies.data());
            transition(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
            auto sampler = textures->sampler(id);
            check(sampler != nullptr, "Snapshot texture has no sampler");
            cap->owners.push_back(source);
            cap->owners.push_back(sampler);
            m["textures"].push_back({{"id", id},
                                     {"width", source->width()},
                                     {"height", source->height()},
                                     {"format", source->vkFormat()},
                                     {"mips", source->mipLevels()},
                                     {"bytes", bytes},
                                     {"file", name},
                                     {"filter", sampler->vkSamplingMode()},
                                     {"mipmap", sampler->vkMipmapMode()},
                                     {"address", sampler->vkAddressMode()}});
        }
        VkEventCreateInfo event{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
        check(vkCreateEvent(cap->device->vkDevice(), &event, nullptr, &cap->done) == VK_SUCCESS,
              "Capture event creation failed");
        cmd->barriersMemory({{VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT}});
        vkCmdSetEvent(cmd->vkCommandBuffer(), cap->done, VK_PIPELINE_STAGE_TRANSFER_BIT);
        cap->sealed = true;
        mcvr::log::info("SceneReplay") << "Recorded snapshot readbacks; awaiting actual GPU completion. instances="
                                       << instances.instances.size() << " unique_blas=" << blasIds.size() << std::endl;
    } catch (const std::exception &e) {
        std::ofstream(cap->root / "capture-error.txt") << e.what();
        mcvr::log::error("SceneReplay") << "Snapshot rejected: " << e.what() << std::endl;
    }
}

void captureOutput(const std::shared_ptr<vk::CommandBuffer> &cmd, const std::shared_ptr<vk::DeviceLocalImage> &image) {
    if (SceneRecordingScope::active()) return;
    if (replay && replay->wantImage) {
        replay->wantImage = false;
        auto fw = Renderer::instance().framework();
        uint64_t bytes;
        auto copies = regions(image, bytes);
        if (!replay->imageReadback || replay->imageReadback->size() != bytes)
            replay->imageReadback = std::make_shared<SystemReadback>(fw, bytes);
        replay->imageFormat = image->vkFormat();
        const auto layout = image->imageLayout();
        transition(cmd, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(cmd->vkCommandBuffer(), image->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               replay->imageReadback->vkBuffer(), uint32_t(copies.size()), copies.data());
        transition(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
        cmd->barriersMemory({{VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT}});
        return;
    }
    if (!captureConfigured()) return;
    auto cap = currentCapture.lock();
    if (!cap || !cap->sealed || cap->commands != cmd->vkCommandBuffer() || cap->manifest.contains("reference_image"))
        return;
    try {
        auto fw = Renderer::instance().framework();
        uint64_t bytes;
        auto copies = regions(image, bytes);
        auto dest = cap->readback("reference-image.bin", bytes, fw);
        const auto layout = image->imageLayout();
        transition(cmd, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(cmd->vkCommandBuffer(), image->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               dest->vkBuffer(), static_cast<uint32_t>(copies.size()), copies.data());
        transition(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
        cmd->barriersMemory({{VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT}});
        cap->owners.push_back(image);
        cap->manifest["reference_image"] = {{"file", "reference-image.bin"},
                                            {"width", image->width()},
                                            {"height", image->height()},
                                            {"format", image->vkFormat()},
                                            {"bytes", bytes}};
    } catch (const std::exception &e) {
        cap->sealed = false;
        try {
            std::ofstream(cap->root / "capture-error.txt") << e.what();
        } catch (...) {}
        // Already recorded copies and their owners still retire with this frame.
    }
}

bool wantsPtInputs() noexcept {
    return replay && replay->wantPtInputs && !SceneRecordingScope::active();
}

void capturePtInputs(const std::shared_ptr<vk::CommandBuffer> &cmd, std::span<const PtInput> inputs) {
    auto fw = Renderer::instance().framework();
    uint64_t total = 0;
    for (const auto &[name, image] : inputs) {
        check(image && image->imageLayout() != VK_IMAGE_LAYOUT_UNDEFINED, "Missing replay PT output");
        uint64_t bytes;
        const auto copies = regions(image, bytes);
        total += bytes;
        check(total <= 512 * 1024 * 1024, "Replay PT output exceeds the bounded diagnostic readback");
        auto dest = std::make_shared<SystemReadback>(fw, bytes);
        replay->ptReadbacks.push_back({{{"name", name},
                                        {"width", image->width()},
                                        {"height", image->height()},
                                        {"format", image->vkFormat()},
                                        {"bytes", bytes}},
                                       dest});
        const auto layout = image->imageLayout();
        transition(cmd, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(cmd->vkCommandBuffer(), image->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               dest->vkBuffer(), uint32_t(copies.size()), copies.data());
        transition(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
    }
    cmd->barriersMemory({{VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT}});
    replay->wantPtInputs = false;
}

namespace {
    void prepareReplayOpacity(const std::shared_ptr<Framework> &fw, const std::shared_ptr<vk::CommandBuffer> &cmd) {
        const char *input = std::getenv("RADIANCE_REPLAY_OPACITY");
        if (!input) return;
        auto device = fw->device();
        check(device->opacityMicromapEnabled(), "Replay opacity micromap unsupported");
        if (std::string_view(input) == "plain") return;
        auto vma = fw->vma();
        const std::filesystem::path directory(input);
        Json manifest;
        std::ifstream(directory / "opacity.json") >> manifest;
        check(manifest.at("version") == 1 && manifest.at("sceneIdentity") == replay->manifest.at("source"),
              "Replay opacity micromap belongs to a different scene");
        const auto patterns = manifest.at("patterns").get<std::vector<uint32_t>>();
        check(manifest.at("level") == 2 && !patterns.empty() && patterns.size() <= UINT16_MAX,
              "Replay opacity micromap patterns are outside the supported range");
        std::ifstream indicesFile(directory / "references.bin", std::ios::binary | std::ios::ate);
        const std::streamoff bytes = indicesFile.tellg();
        check(bytes > 0 && bytes <= 64 * 1024 * 1024 && bytes % sizeof(int32_t) == 0,
              "Invalid replay opacity index stream size");
        std::vector<int32_t> indices(size_t(bytes) / sizeof(int32_t));
        indicesFile.seekg(0);
        indicesFile.read(reinterpret_cast<char *>(indices.data()), bytes);
        check(bool(indicesFile), "Incomplete replay opacity index stream");
        const auto &blases = replay->manifest.at("blases");
        const auto &bindings = manifest.at("geometries");
        check(bindings.is_array() && !bindings.empty(), "Missing replay opacity bindings");
        for (const auto &row : bindings) {
            auto [b, g, offset, count, regular, sourceAddress] = row.get<std::array<uint64_t, 6>>();
            const auto &geometry = blases.at(b).at(g);
            check(geometry.at("primitives") == count && geometry.at("indices") == sourceAddress &&
                      offset <= indices.size() && count <= indices.size() - offset,
                  "Replay opacity binding does not match its geometry");
            uint64_t matched = 0;
            for (int32_t index : std::span(indices).subspan(offset, count)) {
                check(index == VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_TRANSPARENT_EXT ||
                          index == VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_UNKNOWN_OPAQUE_EXT ||
                          (index >= 0 && size_t(index) < patterns.size()),
                      "Invalid replay opacity index");
                matched += index >= 0;
            }
            check(matched == regular, "Replay opacity usage count disagrees with indices");
        }

        auto &opacity = replay->opacity = std::make_unique<ReplayOpacity>();
        opacity->device = device;
        VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
        VkPhysicalDeviceOpacityMicromapPropertiesEXT properties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_PROPERTIES_EXT, &asProperties};
        VkPhysicalDeviceProperties2 physical{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &properties};
        vkGetPhysicalDeviceProperties2(fw->physicalDevice()->vkPhysicalDevice(), &physical);
        check(properties.maxOpacity4StateSubdivisionLevel >= 2, "Replay opacity subdivision unsupported");

        auto stage = [&](const void *data, size_t size, VkBufferUsageFlags usage, VkDeviceSize alignment) {
            auto buffer = vk::HostVisibleBuffer::create(vma, device, size,
                                                        usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, alignment);
            std::memcpy(buffer->mappedPtr(), data, size);
            buffer->flush();
            replay->opacityBuildOwners.push_back(buffer);
            return buffer->bufferAddress();
        };
        constexpr auto inputUsage = VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT;
        constexpr auto indexUsage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        constexpr auto format = VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT;
        const VkMicromapUsageEXT total{uint32_t(patterns.size()), 2, format};
        std::vector<VkMicromapTriangleEXT> triangles(patterns.size());
        for (uint32_t i = 0; i < triangles.size(); ++i) triangles[i] = {i * uint32_t(sizeof(uint32_t)), 2, format};
        VkMicromapBuildInfoEXT build{VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT};
        build.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
        build.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
        build.usageCountsCount = 1;
        build.pUsageCounts = &total;
        build.data.deviceAddress = stage(patterns.data(), patterns.size() * sizeof(uint32_t), inputUsage, 256);
        build.triangleArray.deviceAddress =
            stage(triangles.data(), triangles.size() * sizeof(VkMicromapTriangleEXT), inputUsage, 256);
        build.triangleArrayStride = sizeof(VkMicromapTriangleEXT);
        VkMicromapBuildSizesInfoEXT sizes{VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT};
        vkGetMicromapBuildSizesEXT(device->vkDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &sizes);
        check(sizes.micromapSize != 0, "Replay opacity micromap size is zero");
        opacity->storage =
            vk::DeviceLocalBuffer::create(vma, device, sizes.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT);
        VkMicromapCreateInfoEXT create{VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT};
        create.buffer = opacity->storage->vkBuffer();
        create.size = sizes.micromapSize;
        create.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
        if (auto result = vkCreateMicromapEXT(device->vkDevice(), &create, nullptr, &opacity->handle);
            result != VK_SUCCESS) {
            device->recordFailure(result, "vkCreateMicromapEXT(scene replay)");
            throw std::runtime_error("Replay opacity micromap creation failed");
        }
        build.dstMicromap = opacity->handle;
        if (sizes.buildScratchSize) {
            auto scratch = vk::DeviceLocalBuffer::create(
                vma, device, false, sizes.buildScratchSize,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0,
                VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, asProperties.minAccelerationStructureScratchOffsetAlignment);
            build.scratchData.deviceAddress = scratch->bufferAddress();
            replay->opacityBuildOwners.push_back(scratch);
        }
        vkCmdBuildMicromapsEXT(cmd->vkCommandBuffer(), 1, &build);
        cmd->barriersMemory(
            {{VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
              VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT}});
        auto address = stage(indices.data(), size_t(bytes), indexUsage, alignof(int32_t));
        for (const auto &row : bindings) {
            auto [b, g, offset, count, regular, sourceAddress] = row.get<std::array<uint64_t, 6>>();
            auto [it, inserted] = opacity->geometries.try_emplace({b, g});
            check(inserted, "Duplicate replay opacity binding");
            auto &binding = it->second;
            binding.usage = {uint32_t(regular), 2, format};
            binding.info.indexType = VK_INDEX_TYPE_UINT32;
            binding.info.indexBuffer.deviceAddress = address + offset * sizeof(int32_t);
            binding.info.indexStride = sizeof(int32_t);
            binding.info.usageCountsCount = regular ? 1u : 0u;
            binding.info.pUsageCounts = regular ? &binding.usage : nullptr;
            binding.info.micromap = opacity->handle;
        }
        mcvr::log::info("SceneReplay") << "Opacity micromap geometries=" << bindings.size()
                                       << " mapBytes=" << sizes.micromapSize << " indexBytes=" << bytes << std::endl;
    }

    struct StaticVertexPatch {
        uint64_t address;
        uint32_t vertexCount;
        float dx, dy, dz;
    };
    struct StaticChunkSource {
        size_t blasIndex;
        uint32_t custom;
        uint32_t sbt;
    };
    struct StaticRegionKey {
        int32_t rx, ry, rz;
        uint32_t mask, flags;
        bool operator<(const StaticRegionKey &other) const noexcept {
            return std::tie(rx, ry, rz, mask, flags) < std::tie(other.rx, other.ry, other.rz, other.mask, other.flags);
        }
    };
    struct StaticRegionBucket {
        StaticRegionKey key;
        float ox, oy, oz;
        std::vector<StaticChunkSource> sources;
    };
    struct StaticRegionMergePlan {
        int edge = 0;
        size_t mergedChunkInstances = 0;
        std::vector<bool> blasConsumed;
        std::vector<bool> instanceConsumed;
        std::vector<StaticVertexPatch> vertexPatches;
        std::vector<StaticRegionBucket> buckets;
    };

    int32_t floorDivGrid(int32_t value, int32_t divisor) noexcept {
        const int32_t q = value / divisor;
        const int32_t r = value % divisor;
        return (r != 0 && ((r < 0) != (divisor < 0))) ? q - 1 : q;
    }

    bool isIdentityRotation(const VkTransformMatrixKHR &m) noexcept {
        return m.matrix[0][0] == 1.0f && m.matrix[0][1] == 0.0f && m.matrix[0][2] == 0.0f && m.matrix[1][0] == 0.0f &&
               m.matrix[1][1] == 1.0f && m.matrix[1][2] == 0.0f && m.matrix[2][0] == 0.0f && m.matrix[2][1] == 0.0f &&
               m.matrix[2][2] == 1.0f;
    }

    bool isWorldChunkHitGroup(const std::string &name) noexcept {
        return name == "solid" || name == "cutout" || name == "cutout_mipped" || name == "translucent" ||
               name == "tripwire";
    }

    StaticRegionMergePlan buildStaticRegionMergePlan(const Json &manifest, int mergeEdge) {
        StaticRegionMergePlan plan;
        plan.edge = mergeEdge;
        if (mergeEdge <= 1) return plan;

        const auto &rawBlases = manifest.at("blases");
        const auto &rawInstances = manifest.at("instances");
        const auto &rawOffsets = manifest.at("offsets");
        const auto &rawIndices = manifest.at("indices");
        const auto &rawPositions = manifest.at("positions");
        const auto &rawHitGroups = manifest.at("hit_groups");

        plan.blasConsumed.assign(rawBlases.size(), false);
        plan.instanceConsumed.assign(rawInstances.size(), false);

        std::vector<uint32_t> blasRefCount(rawBlases.size(), 0);
        for (const auto &inst : rawInstances) {
            const size_t bi = inst.at("blas").get<size_t>();
            if (bi < blasRefCount.size()) ++blasRefCount[bi];
        }

        struct Candidate {
            size_t instIdx, blasIdx;
            uint32_t custom, mask, sbt, flags;
            float tx, ty, tz;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(rawInstances.size());

        for (size_t idx = 0; idx < rawInstances.size(); ++idx) {
            const auto &inst = rawInstances.at(idx);
            const size_t bi = inst.at("blas").get<size_t>();
            if (bi >= rawBlases.size() || blasRefCount[bi] != 1) continue;
            const auto transform = unraw<VkTransformMatrixKHR>(inst.at("transform"));
            if (!isIdentityRotation(transform)) continue;

            const auto &geometries = rawBlases.at(bi);
            if (geometries.empty()) continue;
            const uint32_t custom = inst.at("custom").get<uint32_t>();
            const uint32_t sbt = inst.at("sbt").get<uint32_t>();
            if (custom >= rawOffsets.size()) continue;
            const uint32_t slotBase = rawOffsets.at(custom).get<uint32_t>();
            if (size_t(slotBase) + geometries.size() > rawIndices.size() ||
                size_t(sbt) + 1 + geometries.size() > rawHitGroups.size())
                continue;
            if (rawHitGroups.at(sbt).get<std::string>() != "shadow") continue;

            bool chunkCompatible = true;
            for (size_t gj = 0; gj < geometries.size(); ++gj) {
                const auto &g = geometries.at(gj);
                const uint32_t count = g.at("primitives");
                const uint32_t stride = g.at("stride");
                const int fmt = g.at("format");
                const int itype = g.at("index_type");
                if (count == 0 || fmt != VK_FORMAT_R32G32B32_SFLOAT || itype != VK_INDEX_TYPE_UINT32 || stride != 16) {
                    chunkCompatible = false;
                    break;
                }
                if (g.at("vertices").get<uint64_t>() != rawPositions.at(slotBase + gj).get<uint64_t>() ||
                    g.at("indices").get<uint64_t>() != rawIndices.at(slotBase + gj).get<uint64_t>()) {
                    chunkCompatible = false;
                    break;
                }
                if (!isWorldChunkHitGroup(rawHitGroups.at(sbt + 1 + gj).get<std::string>())) {
                    chunkCompatible = false;
                    break;
                }
            }
            if (!chunkCompatible) continue;
            candidates.push_back({idx, bi, custom, inst.at("mask"), sbt, inst.at("flags"), transform.matrix[0][3],
                                  transform.matrix[1][3], transform.matrix[2][3]});
        }
        if (candidates.empty()) return plan;

        const float x0 = candidates.front().tx;
        const float y0 = candidates.front().ty;
        const float z0 = candidates.front().tz;
        std::map<StaticRegionKey, std::vector<Candidate>> grouped;
        for (const auto &c : candidates) {
            const double gx = double(c.tx - x0) / 16.0;
            const double gy = double(c.ty - y0) / 16.0;
            const double gz = double(c.tz - z0) / 16.0;
            const int32_t cx = static_cast<int32_t>(std::llround(gx));
            const int32_t cy = static_cast<int32_t>(std::llround(gy));
            const int32_t cz = static_cast<int32_t>(std::llround(gz));
            check(std::abs(gx - double(cx)) < 1e-3 && std::abs(gy - double(cy)) < 1e-3 &&
                      std::abs(gz - double(cz)) < 1e-3,
                  "Static chunk instance translation is not aligned to 16m grid");
            const StaticRegionKey key{floorDivGrid(cx, mergeEdge), floorDivGrid(cy, mergeEdge),
                                      floorDivGrid(cz, mergeEdge), c.mask, c.flags};
            grouped[key].push_back(c);
        }

        for (auto &[key, items] : grouped) {
            StaticRegionBucket bucket{key,
                                      x0 + float(key.rx * mergeEdge) * 16.0f,
                                      y0 + float(key.ry * mergeEdge) * 16.0f,
                                      z0 + float(key.rz * mergeEdge) * 16.0f,
                                      {}};
            bucket.sources.reserve(items.size());
            for (const auto &c : items) {
                plan.blasConsumed[c.blasIdx] = true;
                plan.instanceConsumed[c.instIdx] = true;
                ++plan.mergedChunkInstances;
                bucket.sources.push_back({c.blasIdx, c.custom, c.sbt});
                const float dx = c.tx - bucket.ox;
                const float dy = c.ty - bucket.oy;
                const float dz = c.tz - bucket.oz;
                if (dx != 0.0f || dy != 0.0f || dz != 0.0f) {
                    for (const auto &g : rawBlases.at(c.blasIdx)) {
                        plan.vertexPatches.push_back(
                            {g.at("vertices").get<uint64_t>(), g.at("max_vertex").get<uint32_t>() + 1u, dx, dy, dz});
                    }
                }
            }
            plan.buckets.push_back(std::move(bucket));
        }

        std::sort(plan.vertexPatches.begin(), plan.vertexPatches.end(),
                  [](const StaticVertexPatch &a, const StaticVertexPatch &b) { return a.address < b.address; });
        for (size_t i = 1; i < plan.vertexPatches.size(); ++i) {
            const uint64_t prevEnd =
                plan.vertexPatches[i - 1].address + uint64_t(plan.vertexPatches[i - 1].vertexCount) * 16ull;
            check(prevEnd <= plan.vertexPatches[i].address,
                  "Static region merge requires non-overlapping chunk vertex slices");
        }
        return plan;
    }

    void prepareReplayGeometry(const std::shared_ptr<Framework> &fw) {
        auto device = fw->device();
        auto vma = fw->vma();
        auto pool = vk::CommandPool::create(fw->physicalDevice(), device);
        auto cmd = replay->setupCommand = vk::CommandBuffer::create(device, pool);
        auto fence = replay->setupFence = vk::Fence::create(device, false);
        cmd->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        mcvr::partitionReplayHitGroups(replay->manifest);
        const auto &m = replay->manifest;
        const int mergeRegionEdge = [] {
            const char *value = std::getenv("RADIANCE_REPLAY_MERGE_STATIC_REGION");
            if (!value || !*value) return 0;
            const int n = std::atoi(value);
            check(n == 0 || (n >= 2 && n <= 16), "Invalid RADIANCE_REPLAY_MERGE_STATIC_REGION");
            return n;
        }();
        const auto mergePlan = buildStaticRegionMergePlan(m, mergeRegionEdge);
        const bool coalesceGeom = [] {
            const char *value = std::getenv("RADIANCE_REPLAY_COALESCE_GEOM");
            return value && std::atoi(value) != 0;
        }() && !mergePlan.buckets.empty();
        const bool splitOpaqueBlas = [] {
            const char *value = std::getenv("RADIANCE_REPLAY_SPLIT_OPAQUE_BLAS");
            return value && std::string_view(value) == "1";
        }() && mergePlan.buckets.empty();
        std::map<uint64_t, std::vector<uint8_t>> cpuBuffers;
        size_t appliedVertexPatches = 0;
        constexpr uint64_t uploadBatchLimit = 64ull * 1024 * 1024;
        constexpr uint32_t blasBatchLimit = 64;
        const bool compactChunks = [] {
            const char *value = std::getenv("RADIANCE_REPLAY_COMPACT_CHUNK_BLAS");
            return value && std::string_view(value) == "1";
        }();
        struct QueryPool {
            VkDevice device;
            VkQueryPool handle = VK_NULL_HANDLE;
            ~QueryPool() {
                if (handle) vkDestroyQueryPool(device, handle, nullptr);
            }
        } compactQuery{device->vkDevice()};
        if (compactChunks) {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
            info.queryCount = blasBatchLimit;
            check(vkCreateQueryPool(device->vkDevice(), &info, nullptr, &compactQuery.handle) == VK_SUCCESS,
                  "Replay compaction query creation failed");
        }
        std::vector<size_t> compactBatch;
        uint64_t originalBlasBytes = 0, activeBlasBytes = 0, compactedCount = 0;
        uint64_t batchBytes = 0;
        size_t batchBlases = 0, stagingBegin = 0;
        auto submitSetup = [&] {
            cmd->end();
            check(cmd->submitMainQueueIndividual(device, fence) == VK_SUCCESS, "Replay setup submission failed");
            const auto result = vkWaitForFences(device->vkDevice(), 1, &fence->vkFence(), VK_TRUE, 10'000'000'000ull);
            if (result != VK_SUCCESS) {
                device->recordFailure(result, "vkWaitForFences(scene replay setup)");
                throw std::runtime_error("Replay setup completion failed: " + std::to_string(result));
            }
            check(vkResetFences(device->vkDevice(), 1, &fence->vkFence()) == VK_SUCCESS,
                  "Replay setup fence reset failed");
            cmd->reset()->begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        };
        auto flush = [&] {
            if (!batchBytes && !batchBlases) return;
            cmd->barriersMemory(
                {{VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                      VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
            if (!compactBatch.empty()) {
                std::vector<VkAccelerationStructureKHR> handles;
                for (size_t index : compactBatch) handles.push_back(replay->blases[index]->blas());
                const auto count = static_cast<uint32_t>(handles.size());
                vkCmdResetQueryPool(cmd->vkCommandBuffer(), compactQuery.handle, 0, count);
                vkCmdWriteAccelerationStructuresPropertiesKHR(cmd->vkCommandBuffer(), count, handles.data(),
                                                              VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                                              compactQuery.handle, 0);
            }
            submitSetup();
            // Reuse only after this batch's real fence, not a frame-count guess.
            for (; stagingBegin < replay->buffers.size(); ++stagingBegin)
                replay->buffers[stagingBegin]->releaseStaging();
            replay->setupOwners.clear();
            if (!compactBatch.empty()) {
                std::vector<VkDeviceSize> sizes(compactBatch.size());
                check(vkGetQueryPoolResults(device->vkDevice(), compactQuery.handle, 0,
                                            static_cast<uint32_t>(sizes.size()), sizes.size() * sizeof(VkDeviceSize),
                                            sizes.data(), sizeof(VkDeviceSize),
                                            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS,
                      "Replay compaction size query failed");
                bool replaced = false;
                for (size_t i = 0; i < sizes.size(); ++i) {
                    auto &original = replay->blases[compactBatch[i]];
                    const auto previousSize = original->storageBytes();
                    if (sizes[i] == 0 || sizes[i] >= previousSize) continue;
                    auto compacted = original->recordCompaction(vma, cmd, sizes[i]);
                    replay->setupOwners.push_back(std::exchange(original, std::move(compacted)));
                    replaced = true;
                    activeBlasBytes -= previousSize - sizes[i];
                    ++compactedCount;
                }
                if (replaced) {
                    cmd->barriersMemory({{VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                          VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                          VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                          VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
                    submitSetup();
                    replay->setupOwners.clear();
                }
                compactBatch.clear();
            }
            batchBytes = 0;
            batchBlases = 0;
        };
        uint64_t total = 0;
        std::map<uint64_t, uint32_t> layerRanges;
        for (const auto &appearance : replay->appearances) {
            const uint64_t address =
                uint64_t(appearance.surfaceLayerAddressLo) | (uint64_t(appearance.surfaceLayerAddressHi) << 32);
            if (address) layerRanges[address] = std::max(layerRanges[address], appearance.surfaceLayerPrimitiveCount);
        }
        for (const auto &b : m.at("buffers")) {
            auto bytes = readBlob(b);
            addBytes(total, bytes.size(), replayBudget());
            if (batchBytes && bytes.size() > uploadBatchLimit - std::min(batchBytes, uploadBatchLimit)) flush();
            auto gpu = vk::DeviceLocalBuffer::create(
                vma, device, true, bytes.size(),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
            const uint64_t oldBase = b.at("address"), newBase = gpu->bufferAddress();
            std::set<size_t> patched;
            for (auto layer = layerRanges.lower_bound(oldBase);
                 layer != layerRanges.end() && layer->first - oldBase < bytes.size(); ++layer) {
                const auto [address, count] = *layer;
                for (uint32_t n = 0; n < count; ++n) {
                    size_t offset = size_t(address - oldBase) + size_t(n) * sizeof(vk::VertexFormat::SurfaceLayerRange);
                    check(offset + 16 <= bytes.size(), "Surface layer range outside snapshot buffer");
                    if (!patched.insert(offset).second) continue;
                    vk::VertexFormat::SurfaceLayerRange range;
                    std::memcpy(&range, bytes.data() + offset, sizeof(range));
                    if (!range.count) continue;
                    uint64_t target = uint64_t(range.addressLo) | (uint64_t(range.addressHi) << 32);
                    check(target >= oldBase && target - oldBase <= bytes.size() &&
                              uint64_t(range.count) * 256 <= bytes.size() - (target - oldBase),
                          "Surface layer records outside snapshot buffer");
                    target = newBase + (target - oldBase);
                    range.addressLo = uint32_t(target);
                    range.addressHi = uint32_t(target >> 32);
                    std::memcpy(bytes.data() + offset, &range, sizeof(range));
                }
            }
            if (!mergePlan.vertexPatches.empty()) {
                auto patchIt =
                    std::lower_bound(mergePlan.vertexPatches.begin(), mergePlan.vertexPatches.end(), oldBase,
                                     [](const StaticVertexPatch &p, uint64_t base) { return p.address < base; });
                for (; patchIt != mergePlan.vertexPatches.end() && patchIt->address - oldBase < bytes.size();
                     ++patchIt) {
                    const uint64_t localOff = patchIt->address - oldBase;
                    const uint64_t patchBytes = uint64_t(patchIt->vertexCount) * 16ull;
                    check(patchBytes <= bytes.size() - localOff,
                          "Static region vertex slice exceeds snapshot buffer bounds");
                    for (uint32_t v = 0; v < patchIt->vertexCount; ++v) {
                        const size_t posOff = size_t(localOff) + size_t(v) * 16u;
                        float xyz[3];
                        std::memcpy(xyz, bytes.data() + posOff, sizeof(xyz));
                        xyz[0] += patchIt->dx;
                        xyz[1] += patchIt->dy;
                        xyz[2] += patchIt->dz;
                        std::memcpy(bytes.data() + posOff, xyz, sizeof(xyz));
                    }
                    ++appliedVertexPatches;
                }
            }
            gpu->uploadToStagingBuffer(bytes.data());
            gpu->uploadToBuffer(cmd);
            replay->ranges.push_back({b.at("address"), bytes.size(), gpu->bufferAddress()});
            replay->buffers.push_back(gpu);
            if (coalesceGeom || splitOpaqueBlas) cpuBuffers.emplace(oldBase, std::move(bytes));
            batchBytes += b.at("bytes").get<uint64_t>();
            if (batchBytes >= uploadBatchLimit) flush();
        }
        std::ranges::sort(replay->ranges, {}, &AddressRange::oldBase);
        check(appliedVertexPatches == mergePlan.vertexPatches.size(),
              "Static region vertex patches did not match uploaded snapshot buffers");
        if (Renderer::options.collectChunkEmission) {
            std::vector<ChunkPackedData> table;
            const auto &rows = m.at("chunk_lights");
            check(rows.is_array() && !rows.empty() && rows.size() <= UINT32_MAX / sizeof(ChunkPackedData),
                  "Invalid captured chunk light table");
            table.reserve(rows.size());
            for (const auto &row : rows) {
                check(row.is_array() && row.size() == 6, "Invalid captured chunk light row");
                ChunkPackedData entry{row.at(0).get<int32_t>(),  row.at(1).get<int32_t>(),  row.at(2).get<int32_t>(),
                                      row.at(3).get<uint32_t>(), row.at(4).get<uint32_t>(), row.at(5).get<uint64_t>()};
                if (entry.lightCount) {
                    constexpr size_t lightStride = sizeof(glm::vec4) * 7;
                    entry.lightBufferAddress =
                        relocate(replay->ranges, entry.lightBufferAddress, uint64_t(entry.lightCount) * lightStride);
                }
                table.push_back(entry);
            }
            const auto bytes = table.size() * sizeof(ChunkPackedData);
            replay->chunkLights =
                vk::DeviceLocalBuffer::create(vma, device, true, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            replay->chunkLights->uploadToStagingBuffer(table.data());
            replay->chunkLights->uploadToBuffer(cmd);
            replay->buffers.push_back(replay->chunkLights);
            batchBytes += bytes;
        }
        cmd->barriersMemory(
            {{VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                  VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
              VK_ACCESS_2_MEMORY_READ_BIT}});
        flush();
        prepareReplayOpacity(fw, cmd);
        check(mergePlan.buckets.empty() || !replay->opacity,
              "Static region merge does not support replay opacity micromaps");

        auto appendBlasGeometry = [&](const auto &geo, const Json &g, size_t sourceBlasIndex) {
            uint32_t count = g.at("primitives");
            if (!count) {
                geo->definePlaceholderGeometry();
                return;
            }
            VkAccelerationStructureGeometryKHR result{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
            result.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            result.flags = g.at("flags");
            auto &t = result.geometry.triangles;
            t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            t.vertexFormat = static_cast<VkFormat>(g.at("format").get<int>());
            t.indexType = static_cast<VkIndexType>(g.at("index_type").get<int>());
            t.vertexStride = g.at("stride");
            t.maxVertex = g.at("max_vertex");
            check(t.vertexFormat == VK_FORMAT_R32G32B32_SFLOAT && (t.vertexStride == 12 || t.vertexStride == 16) &&
                      (t.indexType == VK_INDEX_TYPE_UINT32 || t.indexType == VK_INDEX_TYPE_UINT16),
                  "Unsupported replay vertex/index format");
            t.vertexData.deviceAddress =
                relocate(replay->ranges, g.at("vertices"), uint64_t(t.maxVertex) * t.vertexStride + 12);
            const uint64_t elements = uint64_t(count) * 3;
            const uint64_t indexBytes = t.indexType == VK_INDEX_TYPE_UINT16 ? (elements + 1) / 2 * 4 : elements * 4;
            t.indexData.deviceAddress = relocate(replay->ranges, g.at("indices"), indexBytes);
            if (replay->opacity) {
                const auto binding = replay->opacity->geometries.find({sourceBlasIndex, geo->geometries.size()});
                if (binding != replay->opacity->geometries.end()) t.pNext = &binding->second.info;
            }
            geo->geometries.push_back(result);
            geo->primitiveCounts.push_back(count);
        };

        auto finishBlas = [&](std::shared_ptr<vk::BLASBuilder> builder, auto geo, uint32_t buildFlags, bool compact) {
            if (compact) {
                buildFlags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
                compactBatch.push_back(replay->blases.size());
            }
            auto blas = geo->endGeometries()
                            ->defineBuildProperty(buildFlags)
                            ->querySizeInfo(device)
                            ->allocateBuffers(fw->physicalDevice(), device, vma)
                            ->buildAndSubmit(device, cmd);
            originalBlasBytes += blas->blasBuffer()->size();
            activeBlasBytes += blas->blasBuffer()->size();
            replay->blases.push_back(blas);
            replay->setupOwners.push_back(std::move(builder));
            if (++batchBlases >= blasBatchLimit) flush();
        };

        const auto &rawBlases = m.at("blases");
        const auto &rawInstances = m.at("instances");
        const auto &rawBlasFlags = m.at("blas_flags");
        const auto &rawHitGroupsPre = m.at("hit_groups");
        const auto &rawOffsetsPre = m.at("offsets");
        std::vector<uint32_t> preBlasRefCount(rawBlases.size(), 0);
        for (const auto &inst : rawInstances) {
            const size_t bi = inst.at("blas").get<size_t>();
            if (bi < preBlasRefCount.size()) ++preBlasRefCount[bi];
        }
        std::vector<size_t> splitChunkInstances;
        std::vector<bool> splitBlasConsumed(rawBlases.size(), false);
        std::vector<bool> splitInstanceConsumed(rawInstances.size(), false);
        uint64_t pureOpaqueForced = 0;
        if (splitOpaqueBlas && !replay->opacity) {
            for (size_t idx = 0; idx < rawInstances.size(); ++idx) {
                const auto &inst = rawInstances.at(idx);
                const size_t bi = inst.at("blas").get<size_t>();
                if (bi >= rawBlases.size() || preBlasRefCount[bi] != 1) continue;
                const uint32_t bf = rawBlasFlags.at(bi).get<uint32_t>();
                if ((bf & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR) == 0u) continue;
                const auto &geometries = rawBlases.at(bi);
                if (geometries.empty()) continue;
                const uint32_t custom = inst.at("custom").get<uint32_t>();
                const uint32_t sbt = inst.at("sbt").get<uint32_t>();
                if (custom >= rawOffsetsPre.size() || sbt >= rawHitGroupsPre.size() ||
                    rawHitGroupsPre.at(sbt).get<std::string>() != "shadow")
                    continue;
                bool hasPoisonedSolid = false;
                for (size_t gj = 0; gj < geometries.size(); ++gj) {
                    const uint32_t gf = geometries.at(gj).at("flags").get<uint32_t>();
                    if ((gf & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0u) continue;
                    if (sbt + 1u + gj >= rawHitGroupsPre.size()) continue;
                    const std::string hg = rawHitGroupsPre.at(sbt + 1u + gj).get<std::string>();
                    if (hg == "solid" || hg == "default") {
                        hasPoisonedSolid = true;
                        break;
                    }
                }
                if (!hasPoisonedSolid) continue;
                splitBlasConsumed[bi] = true;
                splitInstanceConsumed[idx] = true;
                splitChunkInstances.push_back(idx);
            }
        }

        std::vector<size_t> remappedBlases(rawBlases.size(), SIZE_MAX);
        for (size_t blasIndex = 0; blasIndex < rawBlases.size(); ++blasIndex) {
            if (blasIndex < mergePlan.blasConsumed.size() && mergePlan.blasConsumed[blasIndex]) continue;
            if (splitBlasConsumed[blasIndex]) continue;
            auto builder = vk::BLASBuilder::create();
            auto geo = builder->beginGeometries();
            for (const auto &g : rawBlases.at(blasIndex)) appendBlasGeometry(geo, g, blasIndex);
            // BLAS quality is fixed per process, so build-flag A/B runs compare separate replay processes.
            uint32_t buildFlags = m.at("blas_flags").at(blasIndex).get<uint32_t>();
            const bool chunk = (buildFlags & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR) != 0u;
            if (const char *forced = std::getenv("RADIANCE_REPLAY_FAST_BUILD_FLAGS"); forced && chunk)
                buildFlags = static_cast<uint32_t>(std::stoul(forced));
            remappedBlases[blasIndex] = replay->blases.size();
            finishBlas(std::move(builder), geo, buildFlags, compactChunks && chunk);
        }

        // Static file parsing/relocation is setup work, not renderer frame work.
        for (size_t idx = 0; idx < rawInstances.size(); ++idx) {
            if (idx < mergePlan.instanceConsumed.size() && mergePlan.instanceConsumed[idx]) continue;
            if (splitInstanceConsumed[idx]) continue;
            const auto &i = rawInstances.at(idx);
            const size_t origBlas = i.at("blas").get<size_t>();
            const size_t newBlas = remappedBlases.at(origBlas);
            check(newBlas != SIZE_MAX, "Unconsumed replay instance points to a consumed BLAS");
            const bool chunk = (rawBlasFlags.at(origBlas).get<uint32_t>() &
                                VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR) != 0u;
            const auto transform = unraw<VkTransformMatrixKHR>(i.at("transform"));
            uint32_t instFlags = i.at("flags").get<uint32_t>();
            if (splitOpaqueBlas && !replay->opacity && chunk && !rawBlases.at(origBlas).empty() &&
                std::all_of(rawBlases.at(origBlas).begin(), rawBlases.at(origBlas).end(), [](const Json &g) {
                    return (g.at("flags").get<uint32_t>() & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0u;
                })) {
                instFlags |= VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
                ++pureOpaqueForced;
            }
            replay->instances.push_back(
                {transform, i.at("custom"), i.at("mask"), i.at("sbt"), instFlags, newBlas, chunk});
            glm::mat4 matrix(1.0f);
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 4; ++col) matrix[col][row] = transform.matrix[row][col];
            // Shader history is indexed by instanceCustomIndex, not TLAS array order.
            if (replay->capturedTransforms.size() <= replay->instances.back().custom)
                replay->capturedTransforms.resize(size_t(replay->instances.back().custom) + 1, glm::mat4(1));
            replay->capturedTransforms[replay->instances.back().custom] = matrix;
        }
        auto remap = [&](const char *key, uint64_t tag = 0) {
            auto values = m.at(key).get<std::vector<uint64_t>>();
            for (auto &v : values)
                if (v) v = relocate(replay->ranges, v & ~tag) | (v & tag);
            return values;
        };
        replay->offsets = m.at("offsets").get<std::vector<uint32_t>>();
        if (auto keys = m.find("sample_keys"); keys != m.end()) {
            check(keys->size() == replay->offsets.size(), "Snapshot sample keys disagree with instance slots");
            for (const auto &key : *keys)
                replay->sampleKeys.emplace_back(key.at(0).get<uint32_t>(), key.at(1).get<uint32_t>());
        }
        replay->indices = remap("indices", RADIANCE_COMPACT_MESH_STREAM);
        replay->positions = remap("positions", RADIANCE_COMPACT_MESH_STREAM);
        replay->materials = remap("materials", mcvr::compactMaterial::addressTag | mcvr::materialPalette::addressTag);
        for (auto &a : replay->appearances) {
            uint64_t address = uint64_t(a.surfaceLayerAddressLo) | (uint64_t(a.surfaceLayerAddressHi) << 32);
            if (address) {
                address = relocate(replay->ranges, address, uint64_t(a.surfaceLayerPrimitiveCount) * 16);
                a.surfaceLayerAddressLo = uint32_t(address);
                a.surfaceLayerAddressHi = uint32_t(address >> 32);
            }
        }
        replay->hitGroups = m.at("hit_groups").get<std::vector<std::string>>();
        for (const auto &instance : rawInstances) {
            const auto base = replay->offsets.at(instance.at("custom").get<uint32_t>());
            const auto sbt = instance.at("sbt").get<uint32_t>();
            const auto &geometries = rawBlases.at(instance.at("blas").get<size_t>());
            for (size_t g = 0; g < geometries.size(); ++g) {
                if ((geometries[g].at("flags").get<uint32_t>() & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0 &&
                    g + size_t(sbt) + 1 < replay->hitGroups.size() && replay->hitGroups[sbt + 1 + g] == "default")
                    replay->appearances.at(base + g).primaryHitKind = RADIANCE_DEFAULT_PRIMARY_HIT;
            }
        }
        // The capture records this optional domain only when it contains a boat
        // exclusion. An ordinary empty world domain has no entries to restore.
        if (auto exclusions = m.find("water_exclusions"); exclusions != m.end())
            for (const auto &w : *exclusions) replay->water.push_back(unraw<glm::vec4>(w));
        auto contactBytes = m.at("medium_contacts").get<std::vector<uint8_t>>();

        if (!mergePlan.buckets.empty()) {
            const size_t baseIndicesCount = replay->indices.size();
            const size_t baseHitGroupCount = replay->hitGroups.size();
            const size_t baseOffsetCount = replay->offsets.size();
            const size_t baseBlasCount = replay->blases.size();
            check(contactBytes.size() >= baseIndicesCount * sizeof(medium::Filter),
                  "Missing per-geometry contact metadata before region merge");

            auto cpuSpanAt = [&](uint64_t address, uint64_t size) -> const uint8_t * {
                auto next = cpuBuffers.upper_bound(address);
                check(next != cpuBuffers.begin(), "Missing captured buffer for geometry coalescing");
                const auto &[base, data] = *std::prev(next);
                check(address - base <= data.size() && size <= data.size() - (address - base),
                      "Captured slice exceeds buffer bounds during geometry coalescing");
                return data.data() + (address - base);
            };
            const auto &rawPosAddrs = m.at("positions");
            const auto &rawIdxAddrs = m.at("indices");
            const auto &rawMatAddrs = m.at("materials");

            struct CoalescedItem {
                bool merged = false;
                size_t blasIndex = 0;
                size_t gj = 0;
                uint32_t oldSlot = 0;
                uint32_t geomFlags = 0;
                uint32_t maxVertex = 0;
                uint32_t primCount = 0;
                uint64_t posAddr = 0;
                uint64_t idxAddr = 0;
                uint64_t matAddr = 0;
                vk::VertexFormat::InstanceAppearance appearance{};
                std::string hitGroup;
                std::array<uint8_t, sizeof(medium::Filter)> contactSlice{};
            };
            struct CoalescedBucketPlan {
                StaticRegionKey key{};
                VkTransformMatrixKHR transform{};
                glm::mat4 matrix{1.0f};
                std::vector<CoalescedItem> items;
            };
            std::vector<CoalescedBucketPlan> bucketPlans;
            bucketPlans.reserve(mergePlan.buckets.size());

            for (const auto &bucket : mergePlan.buckets) {
                CoalescedBucketPlan plan;
                plan.key = bucket.key;
                plan.transform.matrix[0][0] = 1.0f;
                plan.transform.matrix[1][1] = 1.0f;
                plan.transform.matrix[2][2] = 1.0f;
                plan.transform.matrix[0][3] = bucket.ox;
                plan.transform.matrix[1][3] = bucket.oy;
                plan.transform.matrix[2][3] = bucket.oz;
                plan.matrix[3] = glm::vec4(bucket.ox, bucket.oy, bucket.oz, 1.0f);

                if (!coalesceGeom) {
                    for (const auto &src : bucket.sources) {
                        const auto &geometries = rawBlases.at(src.blasIndex);
                        const uint32_t oldSlotBase = replay->offsets.at(src.custom);
                        for (size_t gj = 0; gj < geometries.size(); ++gj) {
                            const size_t oldSlot = size_t(oldSlotBase) + gj;
                            check(oldSlot < baseIndicesCount, "Source chunk geometry slot out of bounds");
                            CoalescedItem item;
                            item.blasIndex = src.blasIndex;
                            item.gj = gj;
                            item.oldSlot = uint32_t(oldSlot);
                            item.posAddr = replay->positions[oldSlot];
                            item.idxAddr = replay->indices[oldSlot];
                            item.matAddr = replay->materials[oldSlot];
                            item.appearance = replay->appearances[oldSlot];
                            item.hitGroup = replay->hitGroups.at(size_t(src.sbt) + 1u + gj);
                            std::memcpy(item.contactSlice.data(),
                                        contactBytes.data() + oldSlot * sizeof(medium::Filter), sizeof(medium::Filter));
                            plan.items.push_back(std::move(item));
                        }
                    }
                    bucketPlans.push_back(std::move(plan));
                    continue;
                }

                struct SliceSrc {
                    size_t blasIndex;
                    size_t gj;
                    uint32_t oldSlot;
                    uint32_t geomFlags;
                    uint32_t vertCount;
                    uint32_t primCount;
                    std::string hitGroup;
                };
                std::vector<std::vector<SliceSrc>> groups;
                std::unordered_map<std::string, size_t> groupMap;
                for (const auto &src : bucket.sources) {
                    const auto &geometries = rawBlases.at(src.blasIndex);
                    const uint32_t oldSlotBase = replay->offsets.at(src.custom);
                    for (size_t gj = 0; gj < geometries.size(); ++gj) {
                        const auto &g = geometries.at(gj);
                        const size_t oldSlot = size_t(oldSlotBase) + gj;
                        check(oldSlot < baseIndicesCount, "Source chunk geometry slot out of bounds");
                        const auto &app = replay->appearances[oldSlot];
                        medium::Filter f{};
                        std::memcpy(&f, contactBytes.data() + oldSlot * sizeof(medium::Filter), sizeof(f));
                        std::string hg = replay->hitGroups.at(size_t(src.sbt) + 1u + gj);
                        const uint32_t gFlags = g.at("flags").get<uint32_t>();
                        const uint32_t vCount = g.at("max_vertex").get<uint32_t>() + 1u;
                        const uint32_t pCount = g.at("primitives").get<uint32_t>();
                        std::string gKey;
                        if (pCount == 0 || f.primitives != 0 || f.neighbors != 0 || app.surfaceLayerAddressLo != 0 ||
                            app.surfaceLayerAddressHi != 0) {
                            gKey = "S" + std::to_string(oldSlot);
                        } else {
                            gKey.reserve(hg.size() + 4 + sizeof(app) + sizeof(medium::Filter));
                            gKey.append(hg);
                            gKey.append(reinterpret_cast<const char *>(&gFlags), sizeof(gFlags));
                            gKey.append(reinterpret_cast<const char *>(&app), sizeof(app));
                            gKey.append(
                                reinterpret_cast<const char *>(contactBytes.data() + oldSlot * sizeof(medium::Filter)),
                                sizeof(medium::Filter));
                        }
                        auto [it, inserted] = groupMap.emplace(std::move(gKey), groups.size());
                        if (inserted) groups.emplace_back();
                        groups[it->second].push_back(
                            {src.blasIndex, gj, uint32_t(oldSlot), gFlags, vCount, pCount, hg});
                    }
                }

                for (const auto &grp : groups) {
                    if (grp.size() == 1) {
                        const auto &s = grp[0];
                        CoalescedItem item;
                        item.blasIndex = s.blasIndex;
                        item.gj = s.gj;
                        item.oldSlot = s.oldSlot;
                        item.posAddr = replay->positions[s.oldSlot];
                        item.idxAddr = replay->indices[s.oldSlot];
                        item.matAddr = replay->materials[s.oldSlot];
                        item.appearance = replay->appearances[s.oldSlot];
                        item.hitGroup = s.hitGroup;
                        std::memcpy(item.contactSlice.data(), contactBytes.data() + s.oldSlot * sizeof(medium::Filter),
                                    sizeof(medium::Filter));
                        plan.items.push_back(std::move(item));
                        continue;
                    }

                    uint64_t totalVerts = 0, totalPrims = 0;
                    for (const auto &s : grp) {
                        totalVerts += s.vertCount;
                        totalPrims += s.primCount;
                    }
                    check(totalVerts > 0 && totalVerts <= UINT32_MAX && totalPrims > 0 &&
                              totalPrims <= std::numeric_limits<uint32_t>::max() / 3u,
                          "Coalesced region geometry exceeds uint32 bounds");

                    std::vector<uint8_t> posOut(totalVerts * 16ull);
                    std::vector<uint32_t> idxOut(totalPrims * 3ull);
                    const uint32_t paddedVerts = uint32_t((totalVerts + 1ull) & ~1ull);
                    const uint32_t hdrWords = 4u + paddedVerts;
                    std::vector<uint32_t> dictIndices(paddedVerts, 0u);
                    std::vector<uint8_t> uniqueMats;
                    uniqueMats.reserve(size_t(totalVerts / 4u + 64u) * sizeof(vk::VertexFormat::MaterialVertex));
                    std::unordered_multimap<uint64_t, uint32_t> matDedup;
                    uint32_t uniqueMatCount = 0;

                    auto internMat = [&](const uint8_t *mvPtr) -> uint32_t {
                        uint64_t h = 14695981039346656037ull;
                        for (size_t k = 0; k < sizeof(vk::VertexFormat::MaterialVertex); ++k) {
                            h ^= mvPtr[k];
                            h *= 1099511628211ull;
                        }
                        auto range = matDedup.equal_range(h);
                        for (auto it = range.first; it != range.second; ++it) {
                            const uint8_t *cand =
                                uniqueMats.data() + size_t(it->second) * sizeof(vk::VertexFormat::MaterialVertex);
                            if (std::memcmp(cand, mvPtr, sizeof(vk::VertexFormat::MaterialVertex)) == 0)
                                return it->second;
                        }
                        const uint32_t newId = uniqueMatCount++;
                        uniqueMats.insert(uniqueMats.end(), mvPtr, mvPtr + sizeof(vk::VertexFormat::MaterialVertex));
                        matDedup.emplace(h, newId);
                        return newId;
                    };

                    uint32_t vCur = 0;
                    uint64_t pCur = 0;
                    for (const auto &s : grp) {
                        const uint64_t rawPos = rawPosAddrs.at(s.oldSlot).get<uint64_t>();
                        const uint64_t rawIdx = rawIdxAddrs.at(s.oldSlot).get<uint64_t>();
                        const uint64_t rawMat = rawMatAddrs.at(s.oldSlot).get<uint64_t>();
                        const uint8_t *srcPos = cpuSpanAt(rawPos, uint64_t(s.vertCount) * 16ull);
                        std::memcpy(posOut.data() + size_t(vCur) * 16u, srcPos, size_t(s.vertCount) * 16u);
                        const auto *srcIdx =
                            reinterpret_cast<const uint32_t *>(cpuSpanAt(rawIdx, uint64_t(s.primCount) * 12ull));
                        for (uint64_t k = 0; k < uint64_t(s.primCount) * 3ull; ++k) idxOut[pCur + k] = srcIdx[k] + vCur;
                        if ((rawMat & 1ull) == 0) {
                            const uint8_t *srcMat =
                                cpuSpanAt(rawMat, uint64_t(s.vertCount) * sizeof(vk::VertexFormat::MaterialVertex));
                            for (uint32_t vi = 0; vi < s.vertCount; ++vi)
                                dictIndices[vCur + vi] =
                                    internMat(srcMat + size_t(vi) * sizeof(vk::VertexFormat::MaterialVertex));
                        } else {
                            const uint64_t dictAddr = rawMat & ~1ull;
                            uint32_t hdr[4]{};
                            std::memcpy(hdr, cpuSpanAt(dictAddr, 16ull), 16ull);
                            const auto *dIdx = reinterpret_cast<const uint32_t *>(
                                cpuSpanAt(dictAddr + 16ull, uint64_t(s.vertCount) * 4ull));
                            const uint64_t palBase = dictAddr + uint64_t(hdr[0]) * 4ull;
                            for (uint32_t vi = 0; vi < s.vertCount; ++vi) {
                                const uint8_t *mvPtr =
                                    cpuSpanAt(palBase + uint64_t(dIdx[vi]) * sizeof(vk::VertexFormat::MaterialVertex),
                                              sizeof(vk::VertexFormat::MaterialVertex));
                                dictIndices[vCur + vi] = internMat(mvPtr);
                            }
                        }
                        vCur += s.vertCount;
                        pCur += uint64_t(s.primCount) * 3ull;
                    }

                    std::vector<uint8_t> matOut(uint64_t(hdrWords) * 4ull + uniqueMats.size());
                    const uint32_t outHdr[4] = {hdrWords, 0u, 0u, 0u};
                    std::memcpy(matOut.data(), outHdr, 16ull);
                    std::memcpy(matOut.data() + 16ull, dictIndices.data(), uint64_t(paddedVerts) * 4ull);
                    std::memcpy(matOut.data() + uint64_t(hdrWords) * 4ull, uniqueMats.data(), uniqueMats.size());

                    auto uploadMerged = [&](void *data, size_t byteSize) {
                        if (batchBytes && byteSize > uploadBatchLimit - std::min(batchBytes, uploadBatchLimit)) flush();
                        auto buf = vk::DeviceLocalBuffer::create(
                            vma, device, true, byteSize,
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
                        buf->uploadToStagingBuffer(data);
                        buf->uploadToBuffer(cmd);
                        replay->buffers.push_back(buf);
                        batchBytes += byteSize;
                        return buf->bufferAddress();
                    };

                    CoalescedItem item;
                    item.merged = true;
                    item.oldSlot = grp[0].oldSlot;
                    item.geomFlags = grp[0].geomFlags;
                    item.maxVertex = uint32_t(totalVerts - 1u);
                    item.primCount = uint32_t(totalPrims);
                    item.posAddr = uploadMerged(posOut.data(), posOut.size());
                    item.idxAddr = uploadMerged(idxOut.data(), idxOut.size() * sizeof(uint32_t));
                    item.matAddr = uploadMerged(matOut.data(), matOut.size()) | 1ull;
                    item.appearance = replay->appearances[grp[0].oldSlot];
                    item.hitGroup = grp[0].hitGroup;
                    std::memcpy(item.contactSlice.data(), contactBytes.data() + grp[0].oldSlot * sizeof(medium::Filter),
                                sizeof(medium::Filter));
                    plan.items.push_back(std::move(item));
                }
                bucketPlans.push_back(std::move(plan));
            }
            if (coalesceGeom) {
                flush();
                cpuBuffers.clear();
            }

            size_t totalPlanSlots = 0;
            for (const auto &p : bucketPlans) totalPlanSlots += p.items.size();
            replay->indices.reserve(baseIndicesCount + totalPlanSlots);
            replay->positions.reserve(baseIndicesCount + totalPlanSlots);
            replay->materials.reserve(baseIndicesCount + totalPlanSlots);
            replay->appearances.reserve(baseIndicesCount + totalPlanSlots);
            replay->hitGroups.reserve(baseHitGroupCount + bucketPlans.size() + totalPlanSlots);
            contactBytes.reserve(contactBytes.size() + totalPlanSlots * sizeof(medium::Filter));

            for (auto &plan : bucketPlans) {
                auto builder = vk::BLASBuilder::create();
                auto geo = builder->beginGeometries();
                const uint32_t mergedCustom = uint32_t(replay->offsets.size());
                const uint32_t mergedGeomBase = uint32_t(replay->indices.size());
                const uint32_t mergedSbt = uint32_t(replay->hitGroups.size());
                replay->offsets.push_back(mergedGeomBase);
                if (!replay->sampleKeys.empty()) replay->sampleKeys.emplace_back(0xFFFFFFFFu, 0xFFFFFFFFu);
                if (replay->capturedTransforms.size() <= mergedCustom)
                    replay->capturedTransforms.resize(size_t(mergedCustom) + 1, glm::mat4(1));
                replay->capturedTransforms[mergedCustom] = plan.matrix;
                replay->hitGroups.emplace_back("shadow");

                for (auto &item : plan.items) {
                    if (!item.merged) {
                        appendBlasGeometry(geo, rawBlases.at(item.blasIndex).at(item.gj), item.blasIndex);
                    } else {
                        VkAccelerationStructureGeometryKHR result{
                            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
                        result.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                        result.flags = item.geomFlags;
                        auto &t = result.geometry.triangles;
                        t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
                        t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
                        t.indexType = VK_INDEX_TYPE_UINT32;
                        t.vertexStride = 16;
                        t.maxVertex = item.maxVertex;
                        t.vertexData.deviceAddress = item.posAddr;
                        t.indexData.deviceAddress = item.idxAddr;
                        geo->geometries.push_back(result);
                        geo->primitiveCounts.push_back(item.primCount);
                    }
                    replay->indices.push_back(item.idxAddr);
                    replay->positions.push_back(item.posAddr);
                    replay->materials.push_back(item.matAddr);
                    replay->appearances.push_back(item.appearance);
                    replay->hitGroups.push_back(std::move(item.hitGroup));
                    contactBytes.insert(contactBytes.end(), item.contactSlice.begin(), item.contactSlice.end());
                }

                const size_t newBlasIdx = replay->blases.size();
                finishBlas(std::move(builder), geo, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                           compactChunks);
                replay->instances.push_back(
                    {plan.transform, mergedCustom, plan.key.mask, mergedSbt, plan.key.flags, newBlasIdx, true});
            }
            mcvr::log::info("SceneReplay")
                << "Static region merge R=" << mergePlan.edge << " coalesce=" << (coalesceGeom ? 1 : 0)
                << ": chunks=" << mergePlan.mergedChunkInstances << " -> regions=" << mergePlan.buckets.size()
                << ", totalInstances=" << rawInstances.size() << " -> " << replay->instances.size()
                << ", blases=" << baseBlasCount << " -> " << replay->blases.size() << ", slots=" << baseIndicesCount
                << " -> " << replay->indices.size() << ", hitGroups=" << baseHitGroupCount << " -> "
                << replay->hitGroups.size() << ", customMax=" << baseOffsetCount << " -> " << replay->offsets.size()
                << std::endl;
        }
        if (!splitChunkInstances.empty()) {
            auto cpuSpanAt = [&](uint64_t address, uint64_t size) -> const uint8_t * {
                auto next = cpuBuffers.upper_bound(address);
                check(next != cpuBuffers.begin(), "Missing captured buffer for BLAS split");
                const auto &[base, data] = *std::prev(next);
                check(address - base <= data.size() && size <= data.size() - (address - base),
                      "Captured slice exceeds buffer bounds during BLAS split");
                return data.data() + (address - base);
            };
            const auto &rawPosAddrs = m.at("positions");
            const auto &rawIdxAddrs = m.at("indices");
            const auto &rawMatAddrs = m.at("materials");
            const size_t baseSlots = replay->indices.size();
            const size_t baseBlasCount = replay->blases.size();
            uint64_t origOpGeoms = 0, origNonOpGeoms = 0, newOpGeoms = 0, newNonOpGeoms = 0, splitPairedGeoms = 0;

            struct SplitGeomItem {
                bool customSplit = false;
                uint32_t geomFlags = 0;
                VkFormat format = VK_FORMAT_R32G32B32_SFLOAT;
                VkIndexType indexType = VK_INDEX_TYPE_UINT32;
                uint32_t stride = 16;
                uint32_t maxVertex = 0;
                uint32_t primCount = 0;
                VkDeviceAddress posReloc = 0;
                VkDeviceAddress idxReloc = 0;
                uint64_t posTagged = 0;
                uint64_t idxTagged = 0;
                uint64_t matTagged = 0;
                uint32_t rawMaterialFlags = 0;
                vk::VertexFormat::InstanceAppearance appearance{};
                std::string hitGroup;
                std::array<uint8_t, sizeof(medium::Filter)> contactSlice{};
            };
            struct SplitBucketBuild {
                uint8_t bucket = 0;
                uint32_t buildFlags = 0;
                uint32_t mask = 0;
                VkTransformMatrixKHR transform{};
                glm::mat4 mat4{1.0f};
                uint32_t origCustom = 0;
                std::vector<SplitGeomItem> items;
            };
            std::vector<SplitBucketBuild> allBuilds;
            allBuilds.reserve(splitChunkInstances.size() * 2);

            auto uploadSplitIdx = [&](const void *data, size_t byteSize) -> VkDeviceAddress {
                const size_t padded = std::max<size_t>(16u, (byteSize + 3u) & ~size_t(3u));
                if (batchBytes && padded > uploadBatchLimit - std::min(batchBytes, uploadBatchLimit)) flush();
                auto buf = vk::DeviceLocalBuffer::create(
                    vma, device, true, padded,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
                std::vector<uint8_t> stagingData(padded, 0u);
                if (byteSize) std::memcpy(stagingData.data(), data, byteSize);
                buf->uploadToStagingBuffer(stagingData.data());
                buf->uploadToBuffer(cmd);
                replay->buffers.push_back(buf);
                batchBytes += padded;
                return buf->bufferAddress();
            };

            auto allVerticesAlphaOpaque = [&](uint64_t rawMat, uint32_t maxVertex) -> bool {
                constexpr size_t packedOffset = offsetof(vk::VertexFormat::MaterialVertex, packedData);
                auto packedIsOpaque = [](uint32_t packed) {
                    return ((packed >> mcvr::abi::PACKED_ALPHA_SHIFT) & mcvr::abi::PACKED_ALPHA_MASK) ==
                           mcvr::abi::ALPHA_OPAQUE;
                };
                if ((rawMat & mcvr::compactMaterial::addressTag) != 0) {
                    const uint64_t baseAddr = rawMat & ~3ull;
                    const uint64_t rowBase = baseAddr + sizeof(vk::VertexFormat::MaterialVertex);
                    const uint8_t *rows =
                        cpuSpanAt(rowBase, (uint64_t(maxVertex) + 1ull) * sizeof(mcvr::compactMaterial::Row));
                    for (uint32_t v = 0; v <= maxVertex; ++v) {
                        uint32_t packed = 0;
                        std::memcpy(&packed, rows + size_t(v) * sizeof(mcvr::compactMaterial::Row) + 12u,
                                    sizeof(packed));
                        if (!packedIsOpaque(packed)) return false;
                    }
                    return true;
                }
                if ((rawMat & mcvr::materialPalette::addressTag) != 0) {
                    const uint64_t dictAddr = rawMat & ~3ull;
                    std::array<uint32_t, 4> hdr{};
                    std::memcpy(hdr.data(), cpuSpanAt(dictAddr, sizeof(hdr)), sizeof(hdr));
                    if (hdr[2] == 0u) return false;
                    const uint8_t *palette = cpuSpanAt(dictAddr + uint64_t(hdr[0]) * 4ull,
                                                       uint64_t(hdr[2]) * sizeof(vk::VertexFormat::MaterialVertex));
                    for (uint32_t p = 0; p < hdr[2]; ++p) {
                        uint32_t packed = 0;
                        std::memcpy(&packed,
                                    palette + size_t(p) * sizeof(vk::VertexFormat::MaterialVertex) + packedOffset,
                                    sizeof(packed));
                        if (!packedIsOpaque(packed)) return false;
                    }
                    return true;
                }
                const uint64_t baseAddr = rawMat & ~3ull;
                const uint8_t *verts =
                    cpuSpanAt(baseAddr, (uint64_t(maxVertex) + 1ull) * sizeof(vk::VertexFormat::MaterialVertex));
                for (uint32_t v = 0; v <= maxVertex; ++v) {
                    uint32_t packed = 0;
                    std::memcpy(&packed, verts + size_t(v) * sizeof(vk::VertexFormat::MaterialVertex) + packedOffset,
                                sizeof(packed));
                    if (!packedIsOpaque(packed)) return false;
                }
                return true;
            };

            for (const size_t idx : splitChunkInstances) {
                const auto &inst = rawInstances.at(idx);
                const size_t origBlas = inst.at("blas").get<size_t>();
                uint32_t buildFlags = rawBlasFlags.at(origBlas).get<uint32_t>();
                if (const char *forced = std::getenv("RADIANCE_REPLAY_FAST_BUILD_FLAGS"))
                    buildFlags = static_cast<uint32_t>(std::stoul(forced));
                const uint32_t oldCustom = inst.at("custom").get<uint32_t>();
                const uint32_t sbt = inst.at("sbt").get<uint32_t>();
                const uint32_t oldSlotBase = replay->offsets.at(oldCustom);
                const auto &geometries = rawBlases.at(origBlas);
                const auto transform = unraw<VkTransformMatrixKHR>(inst.at("transform"));
                glm::mat4 mat4(1.0f);
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 4; ++c) mat4[c][r] = transform.matrix[r][c];

                std::array<std::vector<SplitGeomItem>, 4> bucketItems;
                for (size_t gj = 0; gj < geometries.size(); ++gj) {
                    const auto &g = geometries.at(gj);
                    const size_t oldSlot = size_t(oldSlotBase) + gj;
                    check(oldSlot < baseSlots, "Chunk geometry slot out of bounds during BLAS split");
                    const uint32_t origFlags = g.at("flags").get<uint32_t>();
                    const bool wasOpaque = (origFlags & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0u;
                    if (wasOpaque)
                        ++origOpGeoms;
                    else
                        ++origNonOpGeoms;

                    const uint32_t primCount = g.at("primitives").get<uint32_t>();
                    const auto format = static_cast<VkFormat>(g.at("format").get<int>());
                    const auto indexType = static_cast<VkIndexType>(g.at("index_type").get<int>());
                    const uint32_t stride = g.at("stride").get<uint32_t>();
                    const uint32_t maxVertex = g.at("max_vertex").get<uint32_t>();
                    const uint64_t posReloc =
                        primCount ? relocate(replay->ranges, g.at("vertices"), uint64_t(maxVertex) * stride + 12u) : 0;
                    const uint64_t elems = uint64_t(primCount) * 3ull;
                    const uint64_t idxBytes = indexType == VK_INDEX_TYPE_UINT16 ? (elems + 1u) / 2u * 4u : elems * 4u;
                    const uint64_t idxReloc = primCount ? relocate(replay->ranges, g.at("indices"), idxBytes) : 0;

                    const std::string hg = replay->hitGroups.at(size_t(sbt) + 1u + gj);
                    const auto baseApp = replay->appearances[oldSlot];
                    const uint32_t rawMf = baseApp.materialFlags & ~mcvr::faces::hardwareFrontFlip;
                    const bool allAlphaOpaque =
                        primCount ? allVerticesAlphaOpaque(rawMatAddrs.at(oldSlot).get<uint64_t>(), maxVertex) : false;
                    const bool isSolidCandidate =
                        wasOpaque ||
                        ((hg == "solid" || hg == "default") && allAlphaOpaque &&
                         (rawMf & (mcvr::faces::mediumBoundary | mcvr::abi::FACE_SURFACE_LAYERS_BIT)) == 0u);

                    std::array<uint8_t, sizeof(medium::Filter)> contactSlice{};
                    std::memcpy(contactSlice.data(), contactBytes.data() + oldSlot * sizeof(medium::Filter),
                                sizeof(medium::Filter));
                    medium::Filter contactFilter{};
                    std::memcpy(&contactFilter, contactSlice.data(), sizeof(contactFilter));

                    auto pushDirectItem = [&](uint8_t b, uint32_t gFlags, uint32_t gPrimCount,
                                              VkDeviceAddress gIdxReloc, uint64_t gIdxTagged, uint32_t itemRawMf) {
                        SplitGeomItem item;
                        item.geomFlags = gFlags;
                        item.format = format;
                        item.indexType = indexType;
                        item.stride = stride;
                        item.maxVertex = maxVertex;
                        item.primCount = gPrimCount;
                        item.posReloc = posReloc;
                        item.idxReloc = gIdxReloc;
                        item.posTagged = replay->positions[oldSlot];
                        item.idxTagged = gIdxTagged;
                        item.matTagged = replay->materials[oldSlot];
                        item.rawMaterialFlags = itemRawMf;
                        item.appearance = baseApp;
                        item.hitGroup = hg;
                        item.contactSlice = contactSlice;
                        bucketItems[b].push_back(std::move(item));
                    };

                    if (primCount == 0 || !isSolidCandidate) {
                        const uint8_t b = uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque);
                        pushDirectItem(b, origFlags, primCount, idxReloc, replay->indices[oldSlot], rawMf);
                        continue;
                    }

                    if (!wasOpaque && contactFilter.primitives == 0u && (rawMf & mcvr::faces::pairedGeometry) != 0u &&
                        stride == 16u) {
                        const uint64_t rawPos = rawPosAddrs.at(oldSlot).get<uint64_t>() & ~3ull;
                        const uint64_t rawIdx = rawIdxAddrs.at(oldSlot).get<uint64_t>() & ~3ull;
                        const uint8_t *srcPos = cpuSpanAt(rawPos, uint64_t(maxVertex + 1u) * 16ull);
                        const uint8_t *srcIdx = cpuSpanAt(rawIdx, idxBytes);
                        std::vector<uint32_t> unpaired32, paired32;
                        std::vector<uint16_t> unpaired16, paired16;
                        for (uint32_t t = 0; t < primCount; ++t) {
                            uint32_t i0 = 0, i1 = 0, i2 = 0;
                            if (indexType == VK_INDEX_TYPE_UINT16) {
                                uint16_t tmp[3];
                                std::memcpy(tmp, srcIdx + size_t(t) * 6u, 6u);
                                i0 = tmp[0];
                                i1 = tmp[1];
                                i2 = tmp[2];
                            } else {
                                uint32_t tmp[3];
                                std::memcpy(tmp, srcIdx + size_t(t) * 12u, 12u);
                                i0 = tmp[0];
                                i1 = tmp[1];
                                i2 = tmp[2];
                            }
                            uint32_t pad0 = 0;
                            std::memcpy(&pad0, srcPos + size_t(i0) * 16u + 12u, 4u);
                            const bool isPaired = (pad0 & mcvr::topology::paired) != 0u;
                            if (indexType == VK_INDEX_TYPE_UINT16) {
                                auto &dst = isPaired ? paired16 : unpaired16;
                                dst.push_back(uint16_t(i0));
                                dst.push_back(uint16_t(i1));
                                dst.push_back(uint16_t(i2));
                            } else {
                                auto &dst = isPaired ? paired32 : unpaired32;
                                dst.push_back(i0);
                                dst.push_back(i1);
                                dst.push_back(i2);
                            }
                        }
                        const size_t unpairedPrims =
                            indexType == VK_INDEX_TYPE_UINT16 ? unpaired16.size() / 3u : unpaired32.size() / 3u;
                        const size_t pairedPrims =
                            indexType == VK_INDEX_TYPE_UINT16 ? paired16.size() / 3u : paired32.size() / 3u;
                        if (unpairedPrims > 0 && pairedPrims > 0) {
                            ++splitPairedGeoms;
                            const uint32_t unpairedRawMf = rawMf & ~mcvr::faces::pairedGeometry;
                            const auto uBucket = static_cast<uint8_t>(mcvr::chunkGeometry::classifyChunkGeometry(
                                mcvr::abi::GEOMETRY_WORLD_SOLID, unpairedRawMf, mcvr::geometry::twoSided(),
                                mcvr::geometry::backfaceView()));
                            const VkDeviceAddress uAddr =
                                indexType == VK_INDEX_TYPE_UINT16 ?
                                    uploadSplitIdx(unpaired16.data(), unpaired16.size() * sizeof(uint16_t)) :
                                    uploadSplitIdx(unpaired32.data(), unpaired32.size() * sizeof(uint32_t));
                            const uint64_t uTag = indexType == VK_INDEX_TYPE_UINT16 ? RADIANCE_COMPACT_MESH_STREAM : 0;
                            pushDirectItem(uBucket, VK_GEOMETRY_OPAQUE_BIT_KHR, uint32_t(unpairedPrims), uAddr,
                                           uAddr | uTag, unpairedRawMf);

                            const uint8_t pBucket = uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque);
                            const VkDeviceAddress pAddr =
                                indexType == VK_INDEX_TYPE_UINT16 ?
                                    uploadSplitIdx(paired16.data(), paired16.size() * sizeof(uint16_t)) :
                                    uploadSplitIdx(paired32.data(), paired32.size() * sizeof(uint32_t));
                            const uint64_t pTag = indexType == VK_INDEX_TYPE_UINT16 ? RADIANCE_COMPACT_MESH_STREAM : 0;
                            pushDirectItem(pBucket, origFlags, uint32_t(pairedPrims), pAddr, pAddr | pTag, rawMf);
                            continue;
                        }
                        if (pairedPrims == 0) {
                            const uint32_t unpairedRawMf = rawMf & ~mcvr::faces::pairedGeometry;
                            const auto uBucket = static_cast<uint8_t>(mcvr::chunkGeometry::classifyChunkGeometry(
                                mcvr::abi::GEOMETRY_WORLD_SOLID, unpairedRawMf, mcvr::geometry::twoSided(),
                                mcvr::geometry::backfaceView()));
                            const uint32_t gFlags =
                                uBucket != uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque) ?
                                    VK_GEOMETRY_OPAQUE_BIT_KHR :
                                    origFlags;
                            pushDirectItem(uBucket, gFlags, primCount, idxReloc, replay->indices[oldSlot],
                                           unpairedRawMf);
                            continue;
                        }
                    }

                    const auto bucket = mcvr::chunkGeometry::classifyChunkGeometry(mcvr::abi::GEOMETRY_WORLD_SOLID,
                                                                                   rawMf, mcvr::geometry::twoSided(),
                                                                                   mcvr::geometry::backfaceView());
                    const uint8_t b = static_cast<uint8_t>(bucket);
                    const uint32_t gFlags =
                        mcvr::chunkGeometry::isOpaqueBucket(bucket) ? VK_GEOMETRY_OPAQUE_BIT_KHR : origFlags;
                    pushDirectItem(b, gFlags, primCount, idxReloc, replay->indices[oldSlot], rawMf);
                }

                for (uint8_t b = 0; b < 4; ++b) {
                    if (bucketItems[b].empty()) continue;
                    allBuilds.push_back({b, buildFlags, inst.at("mask").get<uint32_t>(), transform, mat4, oldCustom,
                                         std::move(bucketItems[b])});
                }
            }

            if (batchBytes > 0) {
                cmd->barriersMemory(
                    {{VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                          VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_MEMORY_READ_BIT}});
                flush();
            }
            cpuBuffers.clear();

            for (auto &b : allBuilds) {
                auto builder = vk::BLASBuilder::create();
                auto geo = builder->beginGeometries();
                std::vector<uint32_t> partFlags;
                partFlags.reserve(b.items.size());
                for (const auto &item : b.items) partFlags.push_back(item.rawMaterialFlags);
                const mcvr::faces::ModelRules partRules(partFlags);

                const uint32_t newCustom = uint32_t(replay->offsets.size());
                const uint32_t newGeomBase = uint32_t(replay->indices.size());
                const uint32_t newSbt = uint32_t(replay->hitGroups.size());
                replay->offsets.push_back(newGeomBase);
                if (!replay->sampleKeys.empty()) replay->sampleKeys.push_back(replay->sampleKeys.at(b.origCustom));
                if (replay->capturedTransforms.size() <= newCustom)
                    replay->capturedTransforms.resize(size_t(newCustom) + 1u, glm::mat4(1));
                replay->capturedTransforms[newCustom] = b.mat4;
                replay->hitGroups.emplace_back("shadow");

                for (auto &item : b.items) {
                    if (!item.primCount) {
                        geo->definePlaceholderGeometry();
                    } else {
                        VkAccelerationStructureGeometryKHR result{
                            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
                        result.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                        result.flags = item.geomFlags;
                        auto &t = result.geometry.triangles;
                        t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
                        t.vertexFormat = item.format;
                        t.indexType = item.indexType;
                        t.vertexStride = item.stride;
                        t.maxVertex = item.maxVertex;
                        t.vertexData.deviceAddress = item.posReloc;
                        t.indexData.deviceAddress = item.idxReloc;
                        geo->geometries.push_back(result);
                        geo->primitiveCounts.push_back(item.primCount);
                    }
                    if ((item.geomFlags & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0u)
                        ++newOpGeoms;
                    else
                        ++newNonOpGeoms;
                    item.appearance.materialFlags = partRules.shaderFlags(item.rawMaterialFlags);
                    if ((item.geomFlags & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0u && item.hitGroup == "default")
                        item.appearance.primaryHitKind = RADIANCE_DEFAULT_PRIMARY_HIT;
                    replay->indices.push_back(item.idxTagged);
                    replay->positions.push_back(item.posTagged);
                    replay->materials.push_back(item.matTagged);
                    replay->appearances.push_back(item.appearance);
                    replay->hitGroups.push_back(std::move(item.hitGroup));
                    contactBytes.insert(contactBytes.end(), item.contactSlice.begin(), item.contactSlice.end());
                }

                const size_t newBlasIdx = replay->blases.size();
                finishBlas(std::move(builder), geo, b.buildFlags, compactChunks);
                const bool isOpaque = mcvr::chunkGeometry::isOpaqueBucket(
                    static_cast<mcvr::chunkGeometry::ChunkTraversalBucket>(b.bucket));
                const uint32_t instFlags =
                    partRules.instanceFlags(b.transform) | (isOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : 0u);
                replay->instances.push_back({b.transform, newCustom, b.mask, newSbt, instFlags, newBlasIdx, true});
            }
            mcvr::log::info("SceneReplay")
                << "Split opaque BLAS: chunkInstances " << splitChunkInstances.size() << " -> " << allBuilds.size()
                << ", blases " << baseBlasCount << " -> " << replay->blases.size() << ", opaqueGeoms " << origOpGeoms
                << " -> " << newOpGeoms << ", nonOpaqueGeoms " << origNonOpGeoms << " -> " << newNonOpGeoms
                << ", splitPairedGeoms=" << splitPairedGeoms << ", pureOpaqueForced=" << pureOpaqueForced << std::endl;
        }
        flush();
        mcvr::log::info("SceneReplay") << "BLAS count=" << replay->blases.size() << " builtBytes=" << originalBlasBytes
                                       << " activeBytes=" << activeBlasBytes << " compacted=" << compactedCount
                                       << std::endl;
        // Indirection buffers are build inputs, no longer needed by the finished BLASes.
        replay->opacityBuildOwners.clear();
        if (replay->opacity) replay->opacity->geometries.clear();

        for (size_t offset = 0; offset + sizeof(medium::Filter) <= contactBytes.size();
             offset += sizeof(medium::Filter)) {
            medium::Filter f;
            std::memcpy(&f, contactBytes.data() + offset, sizeof(f));
            if (f.primitives) f.primitives = relocate(replay->ranges, f.primitives);
            if (f.neighbors) f.neighbors = relocate(replay->ranges, f.neighbors, uint64_t(f.neighborCount) * 32);
            std::memcpy(contactBytes.data() + offset, &f, sizeof(f));
        }
        check(contactBytes.size() >= replay->indices.size() * sizeof(medium::Filter),
              "Missing per-geometry contact metadata");
        replay->contacts =
            vk::DeviceLocalBuffer::create(vma, device, true, contactBytes.size(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        replay->contacts->uploadToStagingBuffer(contactBytes.data());
        replay->contacts->uploadToBuffer(cmd);
        replay->setupOwners.push_back(replay->contacts);
        batchBytes += contactBytes.size();
        flush();
        replay->previous = replay->capturedTransforms;
        replay->setupCommand.reset();
        replay->setupFence.reset();
        replay->initialized = true;
        mcvr::log::info("SceneReplay") << "Rebuilt snapshot BLAS once in bounded setup batches: "
                                       << replay->blases.size() << std::endl;
    }
} // namespace

// Standalone replay calls this seam instead of the Minecraft scene producer.
// It still uses the ordinary WorldPrepare metadata, SBT and downstream modules.
bool render(WorldPrepareContext &context, bool namedTraversal) {
    if (!replay) return false;
    auto fw = Renderer::instance().framework();
    auto device = fw->device();
    auto vma = fw->vma();
    auto cmd = context.frameworkContext.lock()->worldCommandBuffer;
    auto &m = replay->manifest;
    check(replay->initialized, "Replay geometry was not prepared before rendering");
    cmd->barriersMemory(
        {{VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
          VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
    if (!replay->frozenTlas) {
        context.tlasBuilder = vk::TLASBuilder::create();
        auto &instances = context.tlasBuilder->beginInstanceBuilder();
        // Captured transforms are camera relative, so this measures the GPU cost of far non-chunk instances.
        const char *radiusText = std::getenv("RADIANCE_REPLAY_NON_CHUNK_RADIUS");
        const float nonChunkRadius = radiusText ? std::stof(radiusText) : std::numeric_limits<float>::infinity();
        size_t droppedInstances = 0;
        for (const auto &i : replay->instances) {
            const bool chunk = i.isChunk;
            const glm::vec3 offset(i.transform.matrix[0][3], i.transform.matrix[1][3], i.transform.matrix[2][3]);
            if (!chunk && glm::length(offset) > nonChunkRadius) {
                ++droppedInstances;
                continue;
            }
            replay->hasPriorityInstances |= (i.mask & mcvr::abi::QUERY_PRIORITY) != 0;
            const auto pair = 2 * mcvr::hitgroups::builtinIndex(replay->hitGroups.at(i.sbt + 1));
            instances.defineInstance(i.transform, i.custom, i.mask, pair, i.flags, replay->blases.at(i.blas));
        }
        if (radiusText)
            std::printf("Replay dropped %zu of %zu instances\n", droppedInstances, replay->instances.size());
        replay->frozenTlas = instances.endInstanceBuilder(device, vma)
                                 ->defineBuildProperty(VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR)
                                 ->querySizeInfo(device)
                                 ->allocateBuffers(fw->physicalDevice(), device, vma)
                                 ->buildAndSubmit(device, cmd);
    }
    context.tlas = replay->frozenTlas;
    context.mayContainPriorityInstances = replay->hasPriorityInstances;
    cmd->barriersMemory(
        {{VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
          VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR}});
    if (!replay->hitLayout) {
        auto ids = std::make_shared<std::vector<mcvr::hitgroups::Id>>();
        for (const auto &name : replay->hitGroups) ids->push_back(mcvr::hitgroups::intern(name));
        replay->hitLayout = ids;
    }
    context.hitGroups = *replay->hitLayout;
    context.namedInput.reset();
    if (namedTraversal) {
        auto input = std::make_shared<NamedSceneInput>();
        for (const auto &i : replay->instances) {
            const auto model = replay->blases.at(i.blas);
            std::vector<hitgroups::Id> groups;
            for (size_t g = 0; g < model->sourceGeometries.size(); ++g)
                groups.push_back(hitgroups::intern(replay->hitGroups.at(i.sbt + 1 + g)));
            VkAccelerationStructureInstanceKHR value{};
            value.transform = i.transform;
            value.instanceCustomIndex = i.custom;
            value.mask = i.mask;
            value.flags = i.flags;
            input->instances.push_back(
                {value, model, replay->offsets.at(i.custom), replay->previous.at(i.custom), std::move(groups)});
        }
        for (const auto &buffer : replay->buffers) input->owners.push_back(buffer);
        context.namedInput = std::move(input);
    }
    context.uploadBuffer(replay->offsets, replay->indices, replay->positions, replay->materials, replay->indices,
                         replay->positions, replay->previous, replay->appearances, replay->water, nullptr, 0,
                         replay->sampleKeys, {});
    context.mediumContactBuffer = replay->contacts;
    return true;
}

namespace {
    void validateSnapshot() {
        const auto &m = replay->manifest;
        std::map<uint64_t, std::vector<uint8_t>> cpu;
        uint64_t total = 0;
        for (const auto &b : m.at("buffers")) {
            const uint64_t address = b.at("address"), size = b.at("bytes");
            addBytes(total, size, replayBudget());
            auto next = cpu.lower_bound(address);
            check(address != 0 && size <= std::numeric_limits<uint64_t>::max() - address &&
                      (next == cpu.end() || size <= next->first - address) &&
                      (next == cpu.begin() || std::prev(next)->second.size() <= address - std::prev(next)->first),
                  "Overlapping or invalid captured buffer range");
            cpu.emplace_hint(next, address, readBlob(b));
        }
        auto spanAt = [&](uint64_t address, uint64_t size) -> std::span<const uint8_t> {
            if (auto next = cpu.upper_bound(address); next != cpu.begin()) {
                const auto &[base, data] = *std::prev(next);
                if (address - base <= data.size() && size <= data.size() - (address - base))
                    return {data.data() + address - base, size};
            }
            throw std::runtime_error("Snapshot shader/AS input exceeds a captured buffer");
        };
        std::set<uint32_t> textures;
        for (const auto &t : m.at("textures")) {
            textures.insert(t.at("id").get<uint32_t>());
            addBytes(total, t.at("bytes"), replayBudget());
        }
        const auto fallbacks = m.at("fallbacks").get<std::map<uint32_t, uint32_t>>();
        auto needTexture = [&](uint32_t id) {
            const auto original = id;
            for (size_t n = 0; !textures.contains(id) && n <= fallbacks.size(); ++n) {
                auto it = fallbacks.find(id);
                if (it == fallbacks.end()) break;
                id = it->second;
            }
            if (!textures.contains(id))
                throw std::runtime_error("Scene uses an uncaptured texture " + std::to_string(original));
        };
        const auto &mapping = *replay->mapping;
        std::set<uint32_t> checkedMaterials;
        auto needMaterialTexture = [&](uint32_t id) {
            check(id < 4096, "Snapshot texture index exceeds descriptor capacity");
            if (!checkedMaterials.insert(id).second) return;
            needTexture(id);
            const auto &entry = mapping.entries[id];
            if (entry.normal >= 0) needTexture(entry.normal);
            if (entry.specular >= 0) needTexture(entry.specular);
            if (entry.flag >= 0) needTexture(entry.flag);
        };
        for (const auto &program : mapping.programs) {
            const auto type = program.settings.x;
            if (type == 1) {
                if (program.textures.x >= 0) needTexture(program.textures.x);
                if (program.textures.y >= 0) needTexture(program.textures.y);
            }
            if (type == 2) {
                for (auto id : {program.textures.x, program.textures.z, program.textures.w})
                    if (id >= 0) needTexture(id);
                if (program.settings.z) needTexture(program.settings.z);
            }
            if ((type == 3 || type == 4) && program.textures.y >= 0) needTexture(program.textures.y);
            check(type <= 4, "Snapshot requires an unknown world material program");
        }
        auto needVertex = [&](const vk::VertexFormat::MaterialVertex &v) {
            if (v.packedData & (1u << 1)) needMaterialTexture(v.textureID);
            if (v.packedData & (1u << 3)) needTexture(v.glintTexture);
            if (v.emissiveOverlayTextureID) needTexture(v.emissiveOverlayTextureID & mcvr::abi::EYE_TEXTURE_MASK);
        };
        const auto offsets = m.at("offsets").get<std::vector<uint32_t>>();
        const auto indices = m.at("indices").get<std::vector<uint64_t>>();
        const auto positions = m.at("positions").get<std::vector<uint64_t>>();
        const auto materials = m.at("materials").get<std::vector<uint64_t>>();
        check(indices.size() == positions.size() && indices.size() == materials.size() &&
                  indices.size() == replay->appearances.size(),
              "Snapshot geometry metadata arrays disagree");
        for (const auto &i : m.at("instances")) {
            const auto custom = i.at("custom").get<size_t>();
            const auto &geometries = m.at("blases").at(i.at("blas").get<size_t>());
            check(custom < offsets.size() && offsets[custom] <= indices.size() &&
                      geometries.size() <= indices.size() - offsets[custom],
                  "Invalid snapshot instance geometry range");
            for (size_t g = 0; g < geometries.size(); ++g) {
                const auto &geometry = geometries[g];
                const uint64_t count = geometry.at("primitives");
                if (!count) continue;
                const auto slot = offsets[custom] + g;
                const uint64_t maxVertex = geometry.at("max_vertex");
                const auto indexType = geometry.at("index_type").get<VkIndexType>();
                const bool narrow = indexType == VK_INDEX_TYPE_UINT16;
                const auto stride = geometry.at("stride").get<uint64_t>();
                const uint64_t streamTag = RADIANCE_COMPACT_MESH_STREAM;
                check((indexType == VK_INDEX_TYPE_UINT32 || narrow) && (stride == 12 || stride == 16) &&
                          indices[slot] == (geometry.at("indices").get<uint64_t>() | (narrow ? streamTag : 0)) &&
                          positions[slot] == (geometry.at("vertices").get<uint64_t>() | (stride == 12 ? streamTag : 0)),
                      "Snapshot shader geometry and AS input disagree");
                auto indexData = spanAt(indices[slot] & ~streamTag, narrow ? (count * 3 + 1) / 2 * 4 : count * 12);
                const bool dictionary = (materials[slot] & mcvr::materialPalette::addressTag) != 0;
                const bool compact = (materials[slot] & mcvr::compactMaterial::addressTag) != 0;
                check(!dictionary || !compact, "Snapshot material stream uses conflicting encodings");
                const auto materialAddress =
                    materials[slot] & ~(mcvr::materialPalette::addressTag | mcvr::compactMaterial::addressTag);
                std::span<const uint8_t> materialIds;
                std::span<const uint8_t> materialData;
                uint32_t paletteSize = 0;
                vk::VertexFormat::MaterialVertex compactBase{};
                if (dictionary) {
                    std::array<uint32_t, 4> header;
                    std::memcpy(header.data(), spanAt(materialAddress, sizeof(header)).data(), sizeof(header));
                    check(header[1] > maxVertex && uint64_t(header[0]) * 4 >= 16 + uint64_t(header[1]) * 4,
                          "Snapshot material dictionary header is inconsistent");
                    paletteSize = header[2];
                    materialIds = spanAt(materialAddress + 16, (maxVertex + 1) * 4);
                    materialData = spanAt(materialAddress + uint64_t(header[0]) * 4,
                                          uint64_t(paletteSize) * sizeof(vk::VertexFormat::MaterialVertex));
                } else if (compact) {
                    const auto header = spanAt(materialAddress, sizeof(compactBase));
                    std::memcpy(&compactBase, header.data(), sizeof(compactBase));
                    materialData = spanAt(materialAddress + sizeof(compactBase),
                                          (maxVertex + 1) * sizeof(mcvr::compactMaterial::Row));
                } else {
                    materialData = spanAt(materialAddress, (maxVertex + 1) * sizeof(vk::VertexFormat::MaterialVertex));
                }
                spanAt(positions[slot] & ~streamTag, maxVertex * stride + 12);
                const size_t indexWidth = narrow ? 2 : 4;
                for (size_t p = 0; p < count * 3; ++p) {
                    uint32_t vertex = 0;
                    std::memcpy(&vertex, indexData.data() + p * indexWidth, indexWidth);
                    check(vertex <= maxVertex, "Snapshot index exceeds BLAS maxVertex");
                    if (dictionary) {
                        std::memcpy(&vertex, materialIds.data() + size_t(vertex) * 4, 4);
                        check(vertex < paletteSize, "Snapshot material palette index exceeds its table");
                    }
                    vk::VertexFormat::MaterialVertex v;
                    if (compact) {
                        mcvr::compactMaterial::Row row;
                        std::memcpy(row.data(), materialData.data() + size_t(vertex) * sizeof(row), sizeof(row));
                        v = mcvr::compactMaterial::decode(compactBase, row);
                    } else {
                        std::memcpy(&v, materialData.data() + size_t(vertex) * sizeof(v), sizeof(v));
                    }
                    needVertex(v);
                }
                const auto &appearance = replay->appearances.at(slot);
                if (appearance.textureOverride) needMaterialTexture(appearance.textureOverride);
                const auto layerAddress =
                    uint64_t(appearance.surfaceLayerAddressLo) | (uint64_t(appearance.surfaceLayerAddressHi) << 32);
                if (layerAddress) {
                    auto ranges = spanAt(layerAddress, uint64_t(appearance.surfaceLayerPrimitiveCount) * 16);
                    for (size_t offset = 0; offset < ranges.size(); offset += 16) {
                        vk::VertexFormat::SurfaceLayerRange range;
                        std::memcpy(&range, ranges.data() + offset, sizeof(range));
                        if (!range.count) continue;
                        auto records = spanAt(uint64_t(range.addressLo) | (uint64_t(range.addressHi) << 32),
                                              uint64_t(range.count) * 256);
                        for (size_t at = 0; at < records.size(); at += 256) {
                            vk::VertexFormat::SurfaceLayerTriangle record;
                            std::memcpy(&record, records.data() + at, sizeof(record));
                            for (const auto &v : record.vertices) needVertex(v);
                        }
                    }
                }
            }
        }
        auto world = unraw<vk::Data::WorldUBO>(m.at("world"));
        auto sky = unraw<vk::Data::SkyUBO>(m.at("sky"));
        for (auto id : {world.overlayTextureID, world.lightMapTextureID, world.endSkyTextureID,
                        world.endPortalTextureID, sky.sunTextureID, sky.moonTextureID})
            if (id) needTexture(id);
        for (int a = 0; a < 3; ++a)
            if (world.cameraEffectTextureIDs[a] >= 0) needTexture(world.cameraEffectTextureIDs[a]);
        mcvr::log::info("SceneReplay")
            << "Validated every referenced triangle/index/material buffer and texture; instances="
            << m.at("instances").size() << " geometries=" << indices.size() << " captured_bytes=" << total << std::endl;
    }
    void buildBlueprint(const Json &description, const std::shared_ptr<Pipeline> &pipeline) {
        auto names = description.at("modules").get<std::vector<std::string>>();
        auto inputs = description.at("inputs").get<std::vector<std::vector<int>>>();
        auto outputs = description.at("outputs").get<std::vector<std::vector<int>>>();
        auto attributes = description.at("attributes").get<std::vector<std::vector<std::string>>>();
        auto formats = description.at("formats").get<std::vector<int>>();
        std::vector<char *> namePointers;
        std::vector<int *> inputPointers, outputPointers;
        std::vector<int> counts;
        std::vector<std::vector<char *>> attrPointers;
        std::vector<char **> kvPointers;
        for (size_t i = 0; i < names.size(); ++i) {
            check(Pipeline::worldModuleInOutImageNums.contains(names[i]), "Snapshot requires an unavailable module");
            auto arity = Pipeline::worldModuleInOutImageNums.at(names[i]);
            check(inputs.at(i).size() == arity.first && outputs.at(i).size() == arity.second,
                  "Snapshot module interface changed");
            check(attributes.at(i).size() % 2 == 0, "Invalid snapshot module attributes");
            namePointers.push_back(names[i].data());
            inputPointers.push_back(inputs[i].data());
            outputPointers.push_back(outputs[i].data());
            counts.push_back(static_cast<int>(attributes[i].size() / 2));
            auto &pointers = attrPointers.emplace_back();
            for (auto &a : attributes[i]) pointers.push_back(a.data());
        }
        for (auto &a : attrPointers) kvPointers.push_back(a.data());
        WorldPipelineBuildParams params{static_cast<int>(names.size()),
                                        0,
                                        namePointers.data(),
                                        formats.data(),
                                        inputPointers.data(),
                                        outputPointers.data(),
                                        counts.data(),
                                        kvPointers.data()};
        pipeline->buildWorldPipelineBlueprint(&params);
    }
    void loadTextures(const std::shared_ptr<Framework> &fw) {
        auto cmd = fw->safeAcquireCurrentContext()->uploadCommandBuffer;
        auto textures = Renderer::instance().textures();
        uint64_t total = 0;
        for (const auto &record : replay->manifest.at("textures")) {
            const auto id = record.at("id").get<uint32_t>();
            check(id < 4096, "Invalid snapshot texture slot");
            auto bytes = readBlob(record);
            addBytes(total, bytes.size(), replayBudget());
            auto image = vk::DeviceLocalImage::create(
                fw->device(), fw->vma(), false, record.at("mips").get<uint32_t>(), record.at("width").get<uint32_t>(),
                record.at("height").get<uint32_t>(), 1u, static_cast<VkFormat>(record.at("format").get<int>()),
                VK_IMAGE_USAGE_SAMPLED_BIT, VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
                VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            uint64_t expected;
            auto copies = regions(image, expected);
            check(expected == bytes.size(), "Snapshot texture dimensions/format disagree with bytes");
            auto staging =
                vk::HostVisibleBuffer::create(fw->vma(), fw->device(), bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            staging->uploadToBuffer(bytes.data());
            fw->frameResourceRetainer().retain(staging);
            transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            vkCmdCopyBufferToImage(cmd->vkCommandBuffer(), staging->vkBuffer(), image->vkImage(),
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<uint32_t>(copies.size()),
                                   copies.data());
            transition(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            image->imageLayout() = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            textures->textures_[id] = image;
            textures->samplers[id] =
                vk::Sampler::create(fw->device(), static_cast<VkFilter>(record.at("filter").get<int>()),
                                    static_cast<VkSamplerMipmapMode>(record.at("mipmap").get<int>()),
                                    static_cast<VkSamplerAddressMode>(record.at("address").get<int>()));
        }
        textures->releasedTextureFallbacks_ = replay->manifest.at("fallbacks").get<std::map<uint32_t, uint32_t>>();
        textures->bindAllTextures();
    }
    void frameUniforms() {
        auto b = Renderer::instance().buffers();
        const auto &captured = replay->capturedWorld;
        auto world = captured;
        glm::mat4 conversion(1.0f);
        conversion[1][1] = -1;
        conversion[2][2] = .5f;
        conversion[3][2] = .5f;
        world.cameraProjMat = glm::inverse(conversion) * world.cameraProjMat;
        world.cameraViewMat = replay->camera->view();
        world.cameraEffectedViewMat = replay->camera->effectedView();
        Renderer::instance().world()->setCameraPos(replay->camera->position());
        b->setAndUploadWorldUniformBuffer(world);
        // The ordinary setter allocates frame-owned buffers but derives random seed,
        // chunk state and jitter from the game. A replay restores frozen inputs and
        // advances one deterministic sequence, identically after every A/B reset.
        world.seed = captured.seed + replay->seedOffset + uint32_t(replay->sampleFrame) * 747796405u;
        world.samplingSeed = captured.samplingSeed + replay->seedOffset;
        world.samplingFrameIndex = captured.samplingFrameIndex + uint32_t(replay->sampleFrame);
        world.sceneCameraOffset = glm::vec4(0);
        world.sceneReserved = glm::vec4(0);
        world.chunkGridInfo = captured.chunkGridInfo;
        world.chunkStorageSectionPos = captured.chunkStorageSectionPos;
        auto radical = [](uint32_t n, uint32_t base) {
            float value = 0, weight = 1;
            while (n) {
                weight /= base;
                value += float(n % base) * weight;
                n /= base;
            }
            return value;
        };
        world.cameraJitter =
            replay->sampleFrame ?
                glm::vec2(radical(uint32_t(replay->sampleFrame), 2), radical(uint32_t(replay->sampleFrame), 3)) - .5f :
                captured.cameraJitter;
        b->worldUniformBuffer()->uploadToBuffer(&world);
        b->lastWorldUniformBuffer()->uploadToBuffer(replay->sampleFrame ? &replay->previousUniform : &world);
        replay->previousUniform = world;
        auto sky = replay->capturedSky;
        b->setAndUploadSkyUniformBuffer(sky);
    }

} // namespace

namespace {
    std::ofstream *gpuOutput = nullptr;
    std::ofstream *hostOutput = nullptr;
    std::ofstream *counterOutput = nullptr;

    Json windowResources(const std::shared_ptr<Framework> &framework) {
        VkPhysicalDeviceMemoryProperties properties{};
        vkGetPhysicalDeviceMemoryProperties(framework->physicalDevice()->vkPhysicalDevice(), &properties);
        VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
        vmaGetHeapBudgets(framework->vma()->allocator(), budgets);
        Json heaps = Json::array();
        for (uint32_t index = 0; index < properties.memoryHeapCount; ++index) {
            const auto &budget = budgets[index];
            heaps.push_back(
                {{"device_local", bool(properties.memoryHeaps[index].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)},
                 {"vma_allocation_bytes", budget.statistics.allocationBytes},
                 {"vma_block_bytes", budget.statistics.blockBytes},
                 {"estimated_heap_usage_bytes", budget.usage}});
        }
        Json resources{{"heaps", std::move(heaps)}};
#ifdef _WIN32
        const auto process = GetCurrentProcess();
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), counters.cb)) {
            resources["working_set_bytes"] = counters.WorkingSetSize;
            resources["private_bytes"] = counters.PrivateUsage;
        }
        FILETIME created{}, exited{}, kernel{}, user{};
        if (GetProcessTimes(process, &created, &exited, &kernel, &user)) {
            const auto ticks = [](const FILETIME &time) {
                return (uint64_t(time.dwHighDateTime) << 32u) | time.dwLowDateTime;
            };
            resources["process_cpu_100ns"] = ticks(kernel) + ticks(user);
        }
#endif
        return resources;
    }

    void observeProfile(uint64_t frame, uint32_t domain, const char *label, uint64_t ns, uint64_t) {
        if (gpuOutput && (domain == 2 || domain == 3 || domain == 4))
            *gpuOutput << frame << ',' << domain << ',' << label << ',' << double(ns) / 1e6 << '\n';
        if (counterOutput && domain == 5) {
            const std::string_view stage(label);
            if (stage.starts_with("sharc.") || stage.starts_with("shadow.sampled.") ||
                stage.starts_with("medium.sampled.") || stage.starts_with("guide.") || stage.starts_with("transport."))
                *counterOutput << frame << ',' << stage << ',' << ns << '\n';
        }
        if (hostOutput && domain == 0) {
            const std::string_view stage(label);
            if (stage == "swapchain-acquire" || stage == "frame-fence-wait" || stage == "queue-present" ||
                stage == "queue-submit" || stage == "frame-limiter")
                *hostOutput << frame << ',' << stage << ',' << double(ns) / 1e6 << '\n';
        }
    }
} // namespace
int run(const std::filesystem::path &snapshot,
        const std::filesystem::path &planPath,
        const std::filesystem::path &output) {
    check(!Renderer::is_initialized(), "Replay requires a standalone process");
    check(!std::filesystem::exists(output), "Replay output exists; use a new result directory");
    std::filesystem::create_directories(output);
    replay = std::make_unique<Replay>();
    replay->root = std::filesystem::absolute(snapshot);
    if (const auto path = replay->root / "scene.json"; std::filesystem::exists(path)) {
        std::ifstream source(path);
        source >> replay->manifest;
    } else {
        SnapshotReader metadata(replay->root / "scene.json.zip");
        const auto bytes = metadata.read("scene.json");
        replay->manifest = Json::parse(bytes.begin(), bytes.end());
    }
    const auto &m = replay->manifest;
    check(m.at("version") == 2, "Unsupported snapshot format/ABI");
    replay->mapping = std::make_unique<vk::Data::TextureMapping>();
    decodeInto(m.at("mapping"), *replay->mapping);
    replay->capturedWorld = unraw<vk::Data::WorldUBO>(m.at("world"));
    replay->capturedSky = unraw<vk::Data::SkyUBO>(m.at("sky"));
    replay->appearances.reserve(m.at("appearances").size());
    for (const auto &record : m.at("appearances"))
        replay->appearances.push_back(unraw<vk::VertexFormat::InstanceAppearance>(record));
    replay->archive = std::make_unique<SnapshotReader>(replay->root / "blobs.zip");
    validateSnapshot();
    std::ifstream planFile(planPath);
    Json plan;
    planFile >> plan;
    check(plan.is_array() && !plan.empty(), "Replay plan must contain windows");
    Renderer::folderPath = replay->root / "runtime";
    check(std::filesystem::is_directory(Renderer::folderPath / "shaders"), "Snapshot runtime/shaders is missing");
    decodeInto(m.at("options"), Renderer::options);
    Renderer::options.needRecreate = false;
    Renderer::options.presentationChanged = false;
    check(!Renderer::options.dlssFrameGeneration, "Unsupported FG snapshot");
    check(!Renderer::options.collectChunkEmission || m.contains("chunk_lights"),
          "Snapshot omits required chunk lights");
    p_glfwInit = glfwInit;
    p_glfwTerminate = glfwTerminate;
    p_glfwGetWindowSize = glfwGetWindowSize;
    p_glfwGetWindowAttrib = glfwGetWindowAttrib;
    p_glfwCreateWindowSurface = glfwCreateWindowSurface;
    p_glfwGetRequiredInstanceExtensions = glfwGetRequiredInstanceExtensions;
    p_glfwSetWindowTitle = glfwSetWindowTitle;
    p_glfwSetFramebufferSizeCallback = [](GLFWwindow *w, GLFWframebuffersizefun f) {
        glfwSetFramebufferSizeCallback(w, f);
    };
    p_glfwGetFramebufferSize = glfwGetFramebufferSize;
    p_glfwWaitEvents = glfwWaitEvents;
    p_glfwWaitEventsTimeout = glfwWaitEventsTimeout;
    p_glfwWindowShouldClose = glfwWindowShouldClose;
#ifdef _WIN32
    p_glfwGetWin32Window = glfwGetWin32Window;
#endif
    check(glfwInit() == GLFW_TRUE, "GLFW init failed");
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    auto *window = glfwCreateWindow(m.at("width"), m.at("height"), "Radiance scene replay", nullptr, nullptr);
    check(window != nullptr, "Cannot create replay window");
    auto close = [&] {
        gpuOutput = nullptr;
        hostOutput = nullptr;
        counterOutput = nullptr;
        if (Renderer::is_initialized()) {
            auto fw = Renderer::instance().framework();
            if (fw && !fw->isDeviceLost()) fw->waitDeviceIdle();
            replay.reset();
            Renderer::instance().close();
        }
        glfwDestroyWindow(window);
        glfwTerminate();
    };
    try {
        Renderer::init(window);
        auto fw = Renderer::instance().framework();
        // The snapshot's material table is immutable across frames and variants.
        replay->mappingBuffer = vk::HostVisibleBuffer::create(fw->vma(), fw->device(), sizeof(vk::Data::TextureMapping),
                                                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        replay->mappingBuffer->uploadToBuffer(replay->mapping.get());
        check(fw->swapchain()->vkExtent().width == m.at("width") &&
                  fw->swapchain()->vkExtent().height == m.at("height"),
              "Replay framebuffer differs from capture resolution");
        Pipeline::collectWorldModules();
        std::ofstream frames(output / "frames.csv"), gpu(output / "gpu.csv"), host(output / "host.csv"), counters;
        gpuOutput = &gpu;
        hostOutput = &host;
        if (mcvr::diagnostics::SharcAudit::enabled()) {
            counters.open(output / "shadow-counts.csv");
            check(bool(counters), "Cannot write replay shadow counters");
            counters << "frame,stage,count\n";
            counterOutput = &counters;
        }
        frames << "frame,window,local_frame,warmup,cpu_frame_ms,gpu_sequence,sl_frame_id,wall_epoch_ms\n";
        gpu << "frame,domain,stage,gpu_ms\n";
        host << "frame,stage,host_ms\n";
        static const McvrProfileSink sink{MCVR_PROFILE_ABI, sizeof(McvrProfileSink), observeProfile};
        check(mcvr::profile::install(&sink), "Replay profile sink already installed");
        Json windows = Json::array();
        uint64_t frame = 0;
        bool geometryReady = false, texturesLoaded = false;
        const int capturedRrModel = Renderer::options.dlssRrModel;
        const auto &capturedWorld = replay->capturedWorld;
        for (const auto &item : plan) {
            const std::string name = item.at("name");
            check(std::filesystem::path(name).filename() == name, "Window name must be a filename");
            check(name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
                      std::string::npos,
                  "Replay window name must contain only letters, digits, underscore or dash");
            const auto pack = std::filesystem::absolute(item.at("shader_pack").get<std::string>());
            check(std::filesystem::is_regular_file(pack), "Requested shader pack does not exist");
            // Replay needs emission metadata here; the selected executor validates its own graph.
            // Built-in packs deliberately have no external execution graph.
            std::string packError;
            const auto packRoot = ShaderPackLoader::extractBuiltInPackRoot(pack, packError);
            if (packRoot.empty()) throw std::runtime_error("Requested replay pack is invalid: " + packError);
            std::ifstream metadataStream(packRoot / "configs.json");
            const auto metadata = nlohmann::json::parse(metadataStream);
            check(!metadata.value("requires_emission", false) || Renderer::options.collectChunkEmission,
                  "Requested replay pack needs an uncaptured emission sampling table");
            const uint32_t warmup = item.value("warmup", 256u), count = item.value("frames", 480u);
            check(count > 0 && count <= 100000 && warmup <= 100000, "Unbounded replay window");
            const std::string route = item.value("route", std::string("fixed"));
            check(route == "fixed" || route == "turn", "Unknown camera route");
            const uint32_t imageSamples = item.value("image_samples", 1u);
            check(imageSamples >= 1 && imageSamples <= 64 && imageSamples <= count &&
                      (imageSamples == 1 || route == "fixed"),
                  "Accumulated replay images require 1 to 64 samples at a fixed camera");
            const auto captureFrames = item.value("capture_frames", std::set<uint32_t>{});
            const bool capturePt = item.value("capture_pt_inputs", false);
            check(captureFrames.empty() ||
                      (captureFrames.size() <= 8 && *captureFrames.rbegin() < count && imageSamples == 1),
                  "Replay accepts up to eight in-range capture frames without image accumulation");
            replay->seedOffset = item.value("seed_offset", 0u);
            replay->exposureFrameSeconds = item.value("exposure_frame_seconds", 0.0f);
            check(std::isfinite(replay->exposureFrameSeconds) && replay->exposureFrameSeconds >= 0 &&
                      replay->exposureFrameSeconds <= 1,
                  "Invalid replay exposure time step");
            check(fw->waitDeviceIdle() == VK_SUCCESS, "A/B boundary synchronization failed");
            const int rrModel = item.value("dlss_rr_model", capturedRrModel);
            check(rrModel == 0 || rrModel == 4 || rrModel == 5 || rrModel == 6,
                  "Unsupported replay Ray Reconstruction model");
            Renderer::options.dlssRrModel = rrModel;
            auto blueprint = m.at("pipeline");
            // Capture files preserve their original graph. Identify the world port ABI by its
            // attribute namespace so those files can use the sole current world executor.
            auto &modules = blueprint.at("modules");
            const auto &moduleAttributes = blueprint.at("attributes");
            check(modules.size() == moduleAttributes.size(), "Replay module attributes do not match graph");
            constexpr std::string_view worldAttribute = "render_pipeline.module.ray_tracing.attribute.";
            for (size_t module = 0; module < modules.size(); ++module) {
                const auto &attrs = moduleAttributes[module];
                for (size_t i = 0; i + 1 < attrs.size(); i += 2) {
                    if (attrs[i].get_ref<const std::string &>().starts_with(worldAttribute)) {
                        modules[module] = "render_pipeline.module.ray_tracing.name";
                        break;
                    }
                }
            }

            bool replaced = false;
            for (auto &attrs : blueprint["attributes"])
                for (size_t i = 0; i + 1 < attrs.size(); i += 2)
                    if (attrs[i] == "render_pipeline.module.ray_tracing.attribute.shader_pack_path") {
                        attrs[i + 1] = pack.string();
                        replaced = true;
                    }
            if (!replaced) {
                auto &attrs = blueprint["attributes"][0];
                attrs.push_back("render_pipeline.module.ray_tracing.attribute.shader_pack_path");
                attrs.push_back(pack.string());
            }
            // Window-local settings let quality A/B windows share one frozen scene and one process.
            if (item.contains("attributes")) {
                for (const auto &[key, value] : item.at("attributes").items()) {
                    bool found = false;
                    for (auto &attrs : blueprint["attributes"])
                        for (size_t i = 0; i + 1 < attrs.size(); i += 2)
                            if (attrs[i] == key) {
                                attrs[i + 1] = value.get<std::string>();
                                found = true;
                            }
                    if (found) continue;
                    // Older snapshots predate some attributes; add them to the module the key names.
                    const auto separator = key.find(".attribute.");
                    check(separator != std::string::npos, "Replay attribute override has no module");
                    const std::string module = key.substr(0, separator) + ".name";
                    const auto &modules = blueprint.at("modules");
                    const auto owner = std::find(modules.begin(), modules.end(), module);
                    check(owner != modules.end(), "Replay attribute override names an absent module");
                    auto &attrs = blueprint["attributes"][static_cast<size_t>(owner - modules.begin())];
                    attrs.push_back(key);
                    attrs.push_back(value.get<std::string>());
                }
            }
            const auto compilationStart = std::chrono::steady_clock::now();
            buildBlueprint(blueprint, fw->pipeline());
            check(fw->recreate(false, false) == VK_SUCCESS, "Replay pipeline preparation failed");
            fw->pipeline()->worldPipeline()->onResourceReload();
            Renderer::instance().buffers()->invalidateWorldHistory();
            const auto pipelineReady = std::chrono::steady_clock::now();
            if (!geometryReady) {
                prepareReplayGeometry(fw);
                geometryReady = true;
            }
            const double setupMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compilationStart).count();
            replay->camera = std::make_unique<ReplayCamera>(
                glm::dvec3(capturedWorld.cameraPos), capturedWorld.cameraViewMat, capturedWorld.cameraEffectedViewMat);
            replay->previousCameraOffset = glm::dvec3(0);
            replay->sampleFrame = 0;
            double previousYaw = 0;
            auto previousEnd = std::chrono::steady_clock::now();
            const auto warmupStart = previousEnd;
            double warmupMs = 0;
            Json firstResources, lastResources;
            std::vector<float> accumulated;
            for (uint32_t local = 0; local <= warmup + count; ++local) {
                if (local == warmup) {
                    warmupMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - warmupStart)
                                   .count();
                    firstResources = windowResources(fw);
                    previousEnd = std::chrono::steady_clock::now();
                } else if (local == warmup + count) {
                    lastResources = windowResources(fw);
                }
                check(!glfwWindowShouldClose(window), "Replay window closed before completion");
                glfwPollEvents();
                const double yaw = route == "turn" && local >= warmup ?
                                       .18 * std::sin(double(local - warmup) * 6.283185307179586 / double(count)) :
                                       0;
                CameraInput input;
                input.lookX = (yaw - previousYaw) / .0025;
                replay->camera->update(input, 0);
                previousYaw = yaw;
                mcvr::profile::beginFrame(++frame, MCVR_PROFILE_TIMING);
                auto &sl = mcvr::StreamlineRuntime::get();
                sl.beginFrame(Renderer::options.reflexMode, fw->effectiveFrameRateLimit());
                sl.beginSimulation();
                sl.beginRenderSubmission();
                uint32_t token = sl.frame() ? uint32_t(*sl.frame()) : 0;
                const bool useFrameWorker = mcvr::FrameExecution::enabled();
                auto result = fw->acquireContext(useFrameWorker);
                check(result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR, "Replay acquire failed");
                auto sequence = fw->beginGpuProfile();
                const bool sampleImage = local > warmup + count - imageSamples;
                const bool captureFrame = local >= warmup && captureFrames.contains(local - warmup);
                replay->wantImage = sampleImage || captureFrame;
                replay->wantPtInputs = capturePt && local == warmup + count;
                if (!texturesLoaded) {
                    loadTextures(fw);
                    texturesLoaded = true;
                } else
                    Renderer::instance().textures()->bindAllTextures();
                frameUniforms();
                Renderer::instance().world()->shouldRender() = true;
                fw->setMenuFrame(false);
                fw->pipeline()->acquirePipelineContext(fw->safeAcquireCurrentContext())->fuseWorld();
                if (useFrameWorker) {
                    check(fw->dispatchFrame(false) == VK_SUCCESS, "Replay frame handoff failed");
                    // The frozen capture state and readback are reused by the next iteration.
                    result = fw->finishExecutedFrame();
                } else {
                    check(fw->submitCommand() == VK_SUCCESS, "Replay submit failed");
                    sl.marker(sl::PCLMarker::eRenderSubmitEnd);
                    result = fw->present();
                }
                check(result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR, "Replay present failed");
                if (captureFrame) {
                    check(fw->waitDeviceIdle() == VK_SUCCESS, "Replay frame capture wait failed");
                    check(!replay->wantImage && bool(replay->imageReadback),
                          "Replay did not capture the requested frame");
                    replay->imageReadback->downloadFromBuffer();
                    write(output / (name + "-frame-" + std::to_string(local - warmup) + ".bin"),
                          replay->imageReadback->mappedPtr(), replay->imageReadback->size());
                }
                if (sampleImage && imageSamples > 1) {
                    check(fw->waitDeviceIdle() == VK_SUCCESS, "Replay calibration readback wait failed");
                    check(replay->imageReadback && replay->imageFormat == VK_FORMAT_R16G16B16A16_SFLOAT,
                          "Replay calibration requires a floating-point display canvas");
                    replay->imageReadback->downloadFromBuffer();
                    const auto *pixels = static_cast<const uint16_t *>(replay->imageReadback->mappedPtr());
                    if (accumulated.empty()) accumulated.resize(replay->imageReadback->size() / sizeof(*pixels));
                    for (size_t i = 0; i < accumulated.size(); ++i)
                        accumulated[i] += glm::unpackHalf1x16(pixels[i]) / float(imageSamples);
                }
                auto end = std::chrono::steady_clock::now();
                frames << frame << ',' << name << ',' << local << ','
                       << (local < warmup || local == warmup + count || (imageSamples > 1 && sampleImage) ||
                           !captureFrames.empty())
                       << ',' << std::chrono::duration<double, std::milli>(end - previousEnd).count() << ',' << sequence
                       << ',' << token << ','
                       << std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count()
                       << '\n';
                previousEnd = end;
                ++replay->sampleFrame;
            }
            check(fw->waitDeviceIdle() == VK_SUCCESS, "Window completion failed");
            // Collect the final frame slots before their query pools are rebuilt.
            Json ptInputFiles = Json::array();
            if (capturePt) {
                check(!replay->wantPtInputs && !replay->ptReadbacks.empty(),
                      "Replay did not produce requested PT inputs");
                for (auto &readback : replay->ptReadbacks) {
                    const auto file = name + "-pt-" + readback.info.at("name").get<std::string>() + ".bin";
                    readback.data->downloadFromBuffer();
                    write(output / file, readback.data->mappedPtr(), readback.data->size());
                    readback.info["file"] = file;
                    ptInputFiles.push_back(std::move(readback.info));
                }
                replay->ptReadbacks.clear();
            }
            const auto properties = fw->physicalDevice()->vkPhysicalDevice();
            VkPhysicalDeviceProperties physical{};
            vkGetPhysicalDeviceProperties(properties, &physical);
            VkQueueFamilyProperties family{};
            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(properties, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(properties, &familyCount, families.data());
            for (auto &ctx : fw->contexts())
                ctx->auditGpu.collect(fw->device()->vkDevice(),
                                      families.at(fw->physicalDevice()->mainQueueIndex()).timestampValidBits,
                                      physical.limits.timestampPeriod);
            check(bool(replay->imageReadback), "Replay did not execute its image frame");
            replay->imageReadback->downloadFromBuffer();
            write(output / (name + ".bin"), replay->imageReadback->mappedPtr(), replay->imageReadback->size());
            replay->imageReadback.reset();
            if (!accumulated.empty())
                write(output / (name + "-average.bin"), accumulated.data(), accumulated.size() * sizeof(float));
            windows.push_back(
                {{"name", name},
                 {"shader_pack", pack.string()},
                 {"route", route},
                 {"dlss_rr_model", rrModel},
                 {"warmup_frames", warmup},
                 {"timed_frames", count},
                 {"image_samples", imageSamples},
                 {"capture_frames", captureFrames},
                 {"pt_inputs", ptInputFiles},
                 {"seed_offset", replay->seedOffset},
                 {"exposure_frame_seconds", replay->exposureFrameSeconds},
                 {"prepare_ms", setupMs},
                 {"pipeline_prepare_ms",
                  std::chrono::duration<double, std::milli>(pipelineReady - compilationStart).count()},
                 {"scene_prepare_ms",
                  setupMs - std::chrono::duration<double, std::milli>(pipelineReady - compilationStart).count()},
                 {"warmup_ms", warmupMs},
                 {"resources_at_start", std::move(firstResources)},
                 {"resources_at_end", std::move(lastResources)},
                 {"end_frame", frame},
                 {"image_format", replay->imageFormat}});
        }
        const auto metadata = Json{{"snapshot", replay->root.string()},
                                   {"source", m.at("source")},
                                   {"windows", windows},
                                   {"width", m.at("width")},
                                   {"height", m.at("height")},
                                   {"sampling", "captured seed, frame-indexed sequence; reset for each window"}}
                                  .dump(2);
        write(output / "result.json", metadata.data(), metadata.size());
        close();
        return 0;
    } catch (...) {
        auto error = std::current_exception();
        try {
            bool lost = Renderer::is_initialized() && Renderer::instance().framework()->isDeviceLost();
            const auto failure = Json{{"deviceLost", lost}, {"automaticRetry", false}}.dump();
            write(output / "failure.json", failure.data(), failure.size());
        } catch (...) {}
        try {
            close();
        } catch (...) {}
        std::rethrow_exception(error);
    }
}

} // namespace mcvr::replay

#ifdef _WIN32
extern "C" __declspec(dllexport) int
MCVR_ReplayMain(const wchar_t *snapshot, const wchar_t *plan, const wchar_t *output) noexcept {
    try {
        return mcvr::replay::run(snapshot, plan, output);
    } catch (const std::exception &e) {
        try {
            mcvr::log::error("SceneReplay") << e.what() << std::endl;
        } catch (...) {}
        return 1;
    } catch (...) { return 2; }
}
#endif
