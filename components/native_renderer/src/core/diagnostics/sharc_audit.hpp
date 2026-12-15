#pragma once
#include "common/sharc_audit_layout.hpp"
#include "core/diagnostics/frame_profile.hpp"
#include "core/render/render_framework.hpp"
#include "core/vulkan/buffer.hpp"
#include <array>
#include <string>
#include <string_view>

namespace mcvr::diagnostics {
// Local, opt-in sampled shader counters. The frame retainer and a GPU event
// separate recorded work from completed observations; no GPU wait is introduced.
struct SharcAudit {
    static constexpr size_t counterCount = RADIANCE_AUDIT_COUNTER_COUNT;

    static const std::array<std::string, counterCount> &counterNames() {
        static const auto names = [] {
            std::array<std::string, counterCount> result{};
            const char *base[]{"sharc.sampled.queries",
                               "sharc.sampled.hits",
                               "sharc.sampled.segments",
                               "sharc.sampled.pixels",
                               "sharc.update.first-near",
                               "sharc.update.first-rays",
                               "sharc.update.first-misses",
                               "sharc.update.first-hits",
                               "medium.sampled.eligible",
                               "medium.sampled.filtered",
                               "medium.sampled.queries",
                               "medium.sampled.candidates",
                               "medium.sampled.decoded",
                               "medium.sampled.contacts",
                               "medium.sampled.resumes",
                               "medium.sampled.camera-queries",
                               "shadow.sampled.celestial-rays",
                               "shadow.sampled.layered-rays",
                               "shadow.sampled.lod-rays",
                               "shadow.sampled.boundary-queries",
                               "shadow.sampled.celestial-anyhit",
                               "shadow.sampled.layered-anyhit",
                               "shadow.sampled.lod-anyhit",
                               "shadow.sampled.boundary-candidates",
                               "sharc.resolve.active-pages",
                               "guide.enqueued-pixels",
                               "guide.coverage-enqueued-pixels",
                               "guide.traced-branches",
                               "medium.sampled.resume-narrow-fallbacks",
                               "medium.sampled.thin-fallback-transitions",
                               "medium.sampled.thin-fallback-contact-queries"};
            static_assert(std::size(base) == RADIANCE_AUDIT_SECONDARY_SEGMENTS);
            for (size_t i = 0; i < std::size(base); ++i) result[i] = base[i];
            auto histogram = [&](size_t first, std::string_view prefix) {
                for (size_t b = 0; b < RADIANCE_AUDIT_BOUNCES; ++b)
                    result[first + b] = std::string(prefix) + ".bounce-" + std::to_string(b);
            };
            histogram(RADIANCE_AUDIT_SECONDARY_SEGMENTS, "transport.secondary.segments");
            histogram(RADIANCE_AUDIT_SECONDARY_QUERIES, "transport.secondary.queries");
            histogram(RADIANCE_AUDIT_SECONDARY_HITS, "transport.secondary.hits");
            histogram(RADIANCE_AUDIT_SECONDARY_LOW, "transport.secondary.weight-low");
            histogram(RADIANCE_AUDIT_SECONDARY_MID, "transport.secondary.weight-mid");
            histogram(RADIANCE_AUDIT_SECONDARY_HIGH, "transport.secondary.weight-high");
            histogram(RADIANCE_AUDIT_UPDATE_SEGMENTS, "transport.update.segments");
            histogram(RADIANCE_AUDIT_UPDATE_TRANSPARENT, "transport.update.transparent");
            histogram(RADIANCE_AUDIT_UPDATE_ACCEPTED, "transport.update.accepted");
            histogram(RADIANCE_AUDIT_UPDATE_REJECTED, "transport.update.rejected");
            histogram(RADIANCE_AUDIT_UPDATE_LOW, "transport.update.weight-low");
            histogram(RADIANCE_AUDIT_UPDATE_MID, "transport.update.weight-mid");
            histogram(RADIANCE_AUDIT_UPDATE_HIGH, "transport.update.weight-high");
            for (size_t i = 0; i < 16; ++i)
                result[RADIANCE_AUDIT_THIN_STEPS + i] = "transport.thin.prefix-step-" + std::to_string(i + 1);
            result[RADIANCE_AUDIT_PHYSICAL_ABSORPTIONS] = "transport.absorption.physical-count";
            result[RADIANCE_AUDIT_PHYSICAL_LOSS] = "transport.absorption.physical-loss-permille";
            result[RADIANCE_AUDIT_THIN_ABSORPTIONS] = "transport.absorption.thin-count";
            result[RADIANCE_AUDIT_THIN_LOSS] = "transport.absorption.thin-loss-permille";
            result[RADIANCE_AUDIT_CACHE_MATERIAL_REJECTS] = "transport.cache.material-rejects";
            result[RADIANCE_AUDIT_CACHE_FOOTPRINT_REJECTS] = "transport.cache.footprint-rejects";
            result[RADIANCE_AUDIT_COVERAGE_JOBS] = "transport.coverage.jobs";
            result[RADIANCE_AUDIT_COVERAGE_CONTINUATIONS] = "transport.coverage.continuations";
            result[RADIANCE_AUDIT_UPDATE_THIN_ENDPOINTS] = "transport.update.thin-endpoints";
            for (size_t i = 0; i < 8; ++i)
                result[RADIANCE_AUDIT_GUIDE_FRESNEL + i] = "guide.sampled.fresnel-bin-" + std::to_string(i);
            result[RADIANCE_AUDIT_GUIDE_FIRST_REFLECTED] = "guide.sampled.first-reflected";
            result[RADIANCE_AUDIT_GUIDE_FIRST_TRANSMITTED] = "guide.sampled.first-transmitted";
            result[RADIANCE_AUDIT_GUIDE_SECOND_PLANNED] = "guide.sampled.second-planned";
            result[RADIANCE_AUDIT_GUIDE_SECOND_FALLBACK] = "guide.sampled.second-fallback";
            result[RADIANCE_AUDIT_GUIDE_PIXELS] = "guide.sampled.pixels";
            result[RADIANCE_AUDIT_GUIDE_SPLIT_PIXELS] = "guide.sampled.split-pixels";
            for (size_t lobe = 0; lobe < 2; ++lobe)
                for (size_t steps = 0; steps < 13; ++steps)
                    result[RADIANCE_AUDIT_GUIDE_TRACE_STEPS + lobe * 13 + steps] =
                        std::string("guide.sampled.") + (lobe == 0 ? "reflected" : "transmitted") + ".traces-" +
                        std::to_string(steps);
            const char *terminations[]{"anchor", "sky", "direction", "budget", "continuation", "advance"};
            for (size_t i = 0; i < std::size(terminations); ++i)
                result[RADIANCE_AUDIT_GUIDE_TERMINATIONS + i] = std::string("guide.sampled.end-") + terminations[i];
            for (size_t lobe = 0; lobe < 4; ++lobe)
                histogram(RADIANCE_AUDIT_SECONDARY_LOBES + lobe * RADIANCE_AUDIT_BOUNCES,
                          "transport.secondary.lobe-" + std::to_string(lobe));
            histogram(RADIANCE_AUDIT_CACHE_MATERIAL_BOUNCES, "transport.cache.material-rejects");
            histogram(RADIANCE_AUDIT_CACHE_FOOTPRINT_BOUNCES, "transport.cache.footprint-rejects");
            result[RADIANCE_AUDIT_FIRST_CACHE_DISABLED] = "transport.secondary.first-cache-disabled";
            result[RADIANCE_AUDIT_FIRST_CACHE_ENABLED] = "transport.secondary.first-cache-enabled";
            result[RADIANCE_AUDIT_FIRST_RETURNS] = "transport.secondary.first-returns";
            result[RADIANCE_AUDIT_FIRST_GLASS_REFLECTIONS] = "transport.secondary.first-glass-reflections";
            result[RADIANCE_AUDIT_FIRST_GLASS_MISMATCHES] = "transport.secondary.first-glass-mismatches";
            result[RADIANCE_AUDIT_FIRST_PIXEL_MISMATCHES] = "transport.secondary.first-pixel-mismatches";
            return result;
        }();
        return names;
    }
    std::shared_ptr<vk::Device> device;
    std::shared_ptr<vk::HostVisibleBuffer> buffer;
    VkEvent completed = VK_NULL_HANDLE;
    uint64_t frame = 0;
    bool sealed = false;

    static bool enabled() {
        static const bool value = [] {
            const char *v = std::getenv("RADIANCE_SHARC_AUDIT");
            return v && std::string_view(v) == "1";
        }();
        return value;
    }
    static std::shared_ptr<SharcAudit> create(const std::shared_ptr<Framework> &framework) {
        auto value = std::make_shared<SharcAudit>();
        value->device = framework->device();
        value->frame = mcvr::profile::frame;
        value->buffer = vk::HostVisibleBuffer::create(framework->vma(), value->device, sizeof(uint32_t) * counterCount,
                                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        std::array<uint32_t, counterCount> zero{};
        value->buffer->uploadToBuffer(zero.data());
        VkEventCreateInfo info{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
        if (vkCreateEvent(value->device->vkDevice(), &info, nullptr, &value->completed) != VK_SUCCESS)
            throw std::runtime_error("Cannot create SHARC audit completion event");
        framework->frameResourceRetainer().retain(value);
        return value;
    }
    void seal(const std::shared_ptr<vk::CommandBuffer> &commands) {
        commands->barriersMemory(
            {{.srcStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
              .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
              .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
              .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT}});
        vkCmdSetEvent(commands->vkCommandBuffer(), completed,
                      VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        sealed = true;
    }
    ~SharcAudit() noexcept {
        if (sealed && vkGetEventStatus(device->vkDevice(), completed) == VK_EVENT_SET) {
            buffer->downloadFromBuffer();
            const auto *values = static_cast<const uint32_t *>(buffer->mappedPtr());
            const auto &names = counterNames();
            for (size_t i = 0; i < counterCount; ++i) mcvr::profile::emit(frame, 5, names[i].c_str(), values[i], 0);
        }
        if (completed) vkDestroyEvent(device->vkDevice(), completed, nullptr);
    }
};
} // namespace mcvr::diagnostics
