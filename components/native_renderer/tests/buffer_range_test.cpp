#include "core/vulkan/buffer_slice.hpp"
#include "core/vulkan/image_access.hpp"
#include "core/vulkan/mapped_buffer_read.hpp"
#include "core/vulkan/staged_copies.hpp"
#include "core/vulkan/staging_payload_lifetime.hpp"

#include <array>
#include <cassert>
#include <set>
#include <stdexcept>

int main() {
    for (const auto layout : {VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}) {
        const auto external = vk::externalComputeAccess(layout);
        assert(external.layout == layout && (external.access & VK_ACCESS_2_MEMORY_WRITE_BIT));
        assert(external.stages == (VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT));
    }
    bool unsupportedExternalLayout = false;
    try {
        (void)vk::externalComputeAccess(VK_IMAGE_LAYOUT_UNDEFINED);
    } catch (const std::invalid_argument &) { unsupportedExternalLayout = true; }
    assert(unsupportedExternalLayout);
    for (const auto before : {VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR}) {
        const auto acquired = vk::acquiredSwapchainAccess(before);
        assert(acquired.layout == before && acquired.stages == vk::swapchainTransferWaitStage);
        assert(acquired.stages == VK_PIPELINE_STAGE_2_TRANSFER_BIT && acquired.access == 0);
    }
    vk::StagingPayloadLifetime lifetime;
    assert(lifetime.consumeAfterRecord(false));
    lifetime.holdForBuild();
    for (int canceled = 0; canceled < 3; ++canceled)
        assert(lifetime.buildPending() && !lifetime.consumeAfterRecord(false));
    lifetime.release();
    assert(!lifetime.buildPending() && lifetime.consumeAfterRecord(false));
    assert(!lifetime.consumeAfterRecord(true));
    struct CopyBuffer {
        bool released = false;
        size_t calls = 0;
        uint64_t bytes = 0;
        uint64_t uploadToBuffer(VkCommandBuffer, std::span<const VkBufferCopy> copies) {
            assert(!released);
            ++calls;
            const auto batch = vk::rebasedStagedCopies(copies, 256, 48, 96);
            assert(batch.regions.size() == 2);
            assert(batch.regions[0].srcOffset == 256 && batch.regions[0].dstOffset == 24 &&
                   batch.regions[0].size == 24);
            assert(batch.regions[1].srcOffset == 280 && batch.regions[1].dstOffset == 72 &&
                   batch.regions[1].size == 24);
            bytes += batch.bytes;
            return batch.bytes;
        }
        void releaseStaging() {
            assert(calls == 1);
            released = true;
        }
    } copyBuffer;
    const std::array<VkBufferCopy, 2> copies{{{0, 24, 24}, {24, 72, 24}}};
    assert(vk::recordStagedCopies(copyBuffer, VK_NULL_HANDLE, copies) == 48);
    assert(copyBuffer.released && copyBuffer.calls == 1 && copyBuffer.bytes == 48);
    assert(vk::rebasedStagedCopies({}, 256, 48, 96).regions.empty());
    const std::array<VkBufferCopy, 1> zeroCopy{{{999, 999, 0}}};
    assert(vk::rebasedStagedCopies(zeroCopy, 256, 48, 96).bytes == 0);
    const std::array<VkBufferCopy, 2> reverseCopies{{copies[1], copies[0]}};
    const auto sorted = vk::rebasedStagedCopies(reverseCopies, 256, 48, 96);
    assert(sorted.bytes == 48 && sorted.regions[0].srcOffset == 256 && sorted.regions[1].srcOffset == 280);
    for (const auto invalid : {VkBufferCopy{25, 72, 24}, VkBufferCopy{24, 73, 24},
                               VkBufferCopy{std::numeric_limits<VkDeviceSize>::max(), 0, 1}}) {
        bool rejectedCopy = false;
        try {
            (void)vk::rebasedStagedCopies(std::span(&invalid, 1), 256, 48, 96);
        } catch (const std::out_of_range &) { rejectedCopy = true; }
        assert(rejectedCopy && copyBuffer.calls == 1);
    }
    bool rejectedBase = false;
    try {
        (void)vk::rebasedStagedCopies(copies, std::numeric_limits<VkDeviceSize>::max() - 47, 48, 96);
    } catch (const std::out_of_range &) { rejectedBase = true; }
    assert(rejectedBase);
    bool rejectedOverlap = false;
    const std::array<VkBufferCopy, 2> overlap{{{0, 24, 24}, {24, 40, 24}}};
    try {
        (void)vk::rebasedStagedCopies(overlap, 256, 48, 96);
    } catch (const std::invalid_argument &) { rejectedOverlap = true; }
    assert(rejectedOverlap && copyBuffer.calls == 1);
    const std::array<uint32_t, 4> mapped{17, 93, 401, 997};
    std::array<uint32_t, 2> result{};
    vk::readMappedBuffer(result.data(), std::as_bytes(std::span(mapped)), sizeof(result), sizeof(uint32_t));
    assert((result == std::array<uint32_t, 2>{93, 401}));
    vk::readMappedBuffer(nullptr, std::as_bytes(std::span(mapped)), 0, sizeof(mapped));
    bool rejected = false;
    try {
        vk::readMappedBuffer(result.data(), std::as_bytes(std::span(mapped)), sizeof(result), sizeof(mapped));
    } catch (const std::out_of_range &) { rejected = true; }
    assert(rejected && (result == std::array<uint32_t, 2>{93, 401}));

    struct Page {
        uint64_t bytes = 64 * 1024 * 1024;
    };
    struct Lease {
        std::shared_ptr<Page> page;
    };
    auto page = std::make_shared<Page>();
    auto firstLease = std::make_shared<Lease>(Lease{page});
    auto secondLease = std::make_shared<Lease>(Lease{page});
    vk::BufferSlice<Page> first{{firstLease, page.get()}, 256, 96, firstLease.get()};
    vk::BufferSlice<Page> second{{secondLease, page.get()}, 512, 160, secondLease.get()};
    auto published = first;
    assert(first.get() == second.get() && first.identity() != second.identity());
    assert(first.size + second.size == 256 && first.size + second.size < page->bytes);
    std::set<std::weak_ptr<Page>, std::owner_less<std::weak_ptr<Page>>> owned{published.buffer};
    assert(owned.contains(first.buffer) && !owned.contains(second.buffer));
    std::weak_ptr<Page> retired = second.buffer;
    secondLease.reset();
    second = {};
    assert(retired.expired() && published && published.offset == 256 && published.size == 96);
}
