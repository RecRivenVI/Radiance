#include "core/render/frame_retention.hpp"
#include "core/vulkan/sbt_hit_table.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <string_view>

namespace {
size_t assertions = 0;
void require(bool condition, std::string_view message) {
    ++assertions;
    if (!condition) throw std::runtime_error(std::string(message));
}
template <class Error, class Action>
void rejects(Action &&action, std::string_view message) {
    bool rejected = false;
    try {
        action();
    } catch (const Error &) { rejected = true; }
    require(rejected, message);
}

struct Buffer {
    size_t serial;
    std::vector<uint8_t> bytes;
};
using Cache = mcvr::HitTableCache<Buffer>;

struct Recording {
    mcvr::FrameRetention<std::shared_ptr<Buffer>> inFlight;
    size_t creates = 0, records = 0;
    bool failPrepare = false, failRetain = false, failRecord = false;
    // One raygen, two misses, three hit groups, with nontrivial handle padding.
    std::vector<uint8_t> handles{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
    std::vector<std::shared_ptr<Buffer>> pendingRecording;

    Cache::Selection submit(Cache &cache, const std::vector<uint32_t> &indices) {
        return submitLayout(cache, std::make_shared<const std::vector<uint32_t>>(indices));
    }
    Cache::Selection submitLayout(Cache &cache, const std::shared_ptr<const std::vector<uint32_t>> &indices) {
        return cache.acquire(
            indices,
            [&] {
                if (failPrepare) throw std::bad_alloc();
                auto bytes = mcvr::packHitTable(*indices, handles, 3, 8, 3, 3);
                ++creates;
                return std::make_shared<Buffer>(Buffer{creates, std::move(bytes)});
            },
            [&](const std::shared_ptr<Buffer> &buffer) {
                require(!pendingRecording.empty() && pendingRecording.back() == buffer, "retain before recording");
                ++records;
                if (failRecord) throw std::runtime_error("injected record failure");
            },
            [&](const std::shared_ptr<Buffer> &buffer) {
                if (failRetain) throw std::bad_alloc();
                inFlight.retain(buffer);
                pendingRecording.push_back(buffer);
            });
    }
    void begin(uint64_t frame, uint64_t completed) {
        pendingRecording.clear(); // only the real frame-retention queue owns submitted versions now
        inFlight.beginFrame(frame, completed, 3);
    }
};

void packing() {
    std::mt19937 random(0x534254);
    for (size_t sample = 0; sample < 500; ++sample) {
        const size_t handleSize = 1 + random() % 64, stride = handleSize + random() % 64;
        const size_t firstHit = 1 + random() % 8, hitCount = 1 + random() % 32;
        std::vector<uint8_t> handles((firstHit + hitCount) * handleSize);
        for (auto &byte : handles) byte = static_cast<uint8_t>(random());
        std::vector<uint32_t> indices(1 + random() % 512);
        for (auto &index : indices) index = random() % hitCount;
        const auto packed = mcvr::packHitTable(indices, handles, handleSize, stride, firstHit, hitCount);
        require(packed.size() == indices.size() * stride, "exact record count and stride");
        for (size_t record = 0; record < indices.size(); ++record) {
            const auto begin = packed.begin() + record * stride;
            require(std::equal(begin, begin + handleSize, handles.begin() + (firstHit + indices[record]) * handleSize),
                    "each handle equals its actual pipeline group");
            require(std::all_of(begin + handleSize, begin + stride, [](auto byte) { return byte == 0; }),
                    "record padding remains zero");
        }
    }
    const std::array<uint8_t, 8> handles{};
    const std::array<uint32_t, 1> valid{0}, invalid{1};
    rejects<std::invalid_argument>([&] { mcvr::packHitTable({}, handles, 4, 8, 1, 1); }, "empty records");
    rejects<std::invalid_argument>([&] { mcvr::packHitTable(valid, handles, 0, 8, 1, 1); }, "zero handle size");
    rejects<std::invalid_argument>([&] { mcvr::packHitTable(valid, handles, 4, 3, 1, 1); }, "too-small stride");
    rejects<std::invalid_argument>([&] { mcvr::packHitTable(valid, handles, 3, 8, 1, 1); }, "incomplete palette");
    rejects<std::out_of_range>([&] { mcvr::packHitTable(valid, handles, 4, 8, 3, 1); }, "palette base overflow");
    rejects<std::out_of_range>([&] { mcvr::packHitTable(valid, handles, 4, 8, 1, 2); }, "palette count overflow");
    rejects<std::out_of_range>([&] { mcvr::packHitTable(invalid, handles, 4, 8, 1, 1); }, "hit index overflow");
    rejects<std::length_error>([] { mcvr::hitTableBytes(std::numeric_limits<size_t>::max(), 2); }, "byte overflow");
    rejects<std::invalid_argument>([] { mcvr::hitTableBytes(1, 0); }, "zero stride");
}

void stableBlocks() {
    mcvr::PackedHitBlocks cache;
    const std::vector<uint8_t> handles{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    std::vector<uint32_t> palette{2, 0, 1};
    auto block = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{0, 1, 2, 0});
    std::weak_ptr<const std::vector<uint32_t>> weak = block;
    auto write = [&](std::span<const uint32_t> indices, std::span<const mcvr::HitRange> ranges) {
        std::vector<uint8_t> destination(indices.size() * 8, 0xff);
        cache.pack(destination, indices, ranges, palette, handles, 3, 8, 1, 3);
        return destination;
    };
    auto pack = [&](const std::vector<uint32_t> &indices, const std::vector<mcvr::HitRange> &ranges) {
        auto actual = write(indices, ranges);
        require(actual == mcvr::packHitTable(indices, handles, 3, 8, 1, 3),
                "stable blocks equal full packing including padding and shifted prefix");
    };
    pack({1, 2, 0, 1, 2, 0}, {{1, block}});
    require(cache.generatedBytes == 48 && cache.reusedBytes == 0, "first block is generated");
    pack({0, 1, 1, 2, 0, 1, 2, 0, 2}, {{3, block}});
    require(cache.reusedBytes == 32 && cache.generatedBytes == 40, "moving prefix reuses unchanged physical block");
    palette.push_back(0);
    pack({2, 0, 1, 2}, {{0, block}});
    require(cache.reusedBytes == 32 && cache.generatedBytes == 0, "append-only name interning preserves blocks");
    palette[0] = 1;
    pack({1, 0, 1, 1}, {{0, block}});
    require(cache.reusedBytes == 0, "mapping changes invalidate packed handles");
    auto replacement = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{1, 0});
    pack({0, 1}, {{0, replacement}});
    block.reset();
    require(weak.expired(), "unused block cannot pin historical CPU identity");
    pack({0, 1}, {{0, replacement}});
    require(cache.reusedBytes == 16, "current block persists");
    rejects<std::invalid_argument>([&] { write(std::array{0u, 1u}, std::array{mcvr::HitRange{1, replacement}}); },
                                   "out-of-bounds stable range rejected");
    pack({0, 1}, {{0, replacement}});
    require(cache.reusedBytes == 0, "failed pack prunes temporary cache");
    pack({2, 1}, {});
    require(cache.generatedBytes == 16 && cache.reusedBytes == 0, "uncached dynamic-only path matches");
    auto bad = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{99});
    rejects<std::out_of_range>([&] { write(std::array{0u}, std::array{mcvr::HitRange{0, bad}}); },
                               "unknown stable identity rejected");
}

void retiredSharedVersions() {
    Cache cache(3);
    mcvr::FrameRetention<std::shared_ptr<Buffer>> retention;
    struct Pending {
        uint64_t frame;
        std::shared_ptr<Buffer> buffer;
        std::vector<uint8_t> expected;
    };
    std::vector<Pending> pending;
    size_t allocations = 0;
    const std::vector<uint8_t> handles{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    for (uint64_t frame = 1; frame <= 150; ++frame) {
        const auto completed = frame > 3 ? frame - 3 : 0;
        retention.beginFrame(frame, completed, 3);
        std::erase_if(pending, [&](const auto &entry) { return entry.frame <= completed; });
        auto indices = std::make_shared<const std::vector<uint32_t>>(3 + frame % 8, uint32_t(frame % 3));
        const auto expected = mcvr::packHitTable(*indices, handles, 3, 8, 1, 3);
        const auto selection = cache.acquire(
            indices, [&](const auto &buffer) { return buffer->bytes.size() >= expected.size(); },
            [&](const auto &reusable) {
                auto buffer = reusable;
                if (!buffer) buffer = std::make_shared<Buffer>(Buffer{++allocations, std::vector<uint8_t>(128)});
                std::copy(expected.begin(), expected.end(), buffer->bytes.begin());
                return buffer;
            },
            [](const auto &) {}, [&](const auto &buffer) { retention.retain(buffer); });
        require(selection.uploaded, "changing layouts publish new immutable versions");
        for (const auto &entry : pending)
            require(entry.buffer->bytes == entry.expected, "shared SBT pool cannot overwrite any in-flight frame");
        pending.push_back({frame, selection.buffer, selection.buffer->bytes});
        require(std::equal(expected.begin(), expected.end(), selection.buffer->bytes.begin()),
                "retired physical buffers preserve exact newly packed handles");
    }
    require(allocations <= 4, "three-slot shared SBT stops allocating after its bounded pool warms");
}

void versionsAndRetirement() {
    Recording recording;
    Cache cache;
    const std::vector<uint32_t> a{2, 0, 1, 2}, b{2, 1, 0, 2};
    recording.begin(1, 0);
    std::weak_ptr<Buffer> firstA, firstB;
    std::vector<uint8_t> firstBytes;
    {
        auto first = recording.submit(cache, a);
        firstA = first.buffer;
        firstBytes = first.buffer->bytes;
        require(first.uploaded && recording.records == 1, "first use uploads once");
        auto reused = recording.submit(cache, a);
        require(!reused.uploaded && reused.buffer == first.buffer && recording.creates == 1,
                "exact hit skips all work");
        auto second = recording.submit(cache, b);
        firstB = second.buffer;
        require(second.uploaded && second.buffer != first.buffer,
                "same byte count with reordered groups is a new version");
        require(first.buffer->bytes == firstBytes && second.buffer->bytes != firstBytes,
                "old recorded table is immutable");
        auto third = recording.submit(cache, a);
        require(third.uploaded && third.buffer != first.buffer && third.buffer != second.buffer,
                "A/B/A in one frame never overwrites a recorded version or grows a historical cache");
        require(third.buffer->bytes == firstBytes, "returning to A preserves exact bytes");
        auto shorter = recording.submit(cache, {2, 0});
        require(shorter.uploaded && shorter.buffer->bytes.size() == 16, "size change produces the exact new region");
    }
    recording.begin(2, 0);
    auto reused = recording.submit(cache, {2, 0});
    require(!reused.uploaded && recording.records == 4, "cross-frame unchanged content skips upload");
    recording.begin(100, 0);
    require(!firstA.expired() && !firstB.expired(), "many CPU frames cannot retire incomplete GPU work");
    recording.begin(101, 1);
    require(firstA.expired() && firstB.expired(), "completed frame retires replaced versions");

    // New SBT/pipeline, pass and frame-slot objects must not share a cache even
    // with identical numeric group IDs. This also models shader-pack rebuilding.
    Cache otherPipeline, otherPass, otherFrame;
    auto oldBytes = reused.buffer->bytes;
    for (auto &byte : recording.handles) byte ^= 0xFF;
    for (auto *other : {&otherPipeline, &otherPass, &otherFrame}) {
        auto fresh = recording.submit(*other, {2, 0});
        require(fresh.uploaded && fresh.buffer != reused.buffer && fresh.buffer->bytes != oldBytes,
                "pipeline/pass/frame cache identity is isolated");
    }
    std::weak_ptr<Buffer> last;
    {
        Cache reloaded;
        auto fresh = recording.submit(reloaded, a);
        last = fresh.buffer;
    }
    recording.begin(102, 1);
    require(!last.expired(), "destroying or reloading the SBT cannot destroy in-flight buffers");
    recording.begin(105, 101);
    require(last.expired(), "reload's old buffer retires after actual completion");
}

void failures() {
    Recording recording;
    Cache cache;
    recording.begin(1, 0);
    const std::vector<uint32_t> a{0, 1}, b{1, 0};
    auto first = recording.submit(cache, a);
    auto shared = std::make_shared<const std::vector<uint32_t>>(a);
    auto sharedFirst = recording.submitLayout(cache, shared);
    for (size_t i = 0; i < 100; ++i) {
        const auto selected = recording.submitLayout(cache, shared);
        require(!selected.uploaded && selected.buffer == sharedFirst.buffer,
                "accepted immutable layout reuses its buffer across consumers");
    }
    rejects<std::invalid_argument>([&] { recording.submitLayout(cache, nullptr); }, "null layout is rejected");
    for (auto failure : {&recording.failPrepare, &recording.failRetain, &recording.failRecord}) {
        *failure = true;
        rejects<std::exception>([&] { recording.submit(cache, b); }, "failure propagates");
        *failure = false;
        auto old = recording.submit(cache, a);
        require(!old.uploaded && old.buffer == first.buffer, "failed candidate does not poison the last valid cache");
    }
    rejects<std::out_of_range>([&] { recording.submit(cache, {0, 3}); },
                               "invalid group never records an out-of-bounds read");
    rejects<std::invalid_argument>([&] { recording.submit(cache, {}); }, "empty input remains rejected");
    auto old = recording.submit(cache, a);
    require(!old.uploaded && old.buffer == first.buffer, "bad input preserves the old version");
    recording.failRetain = true;
    const auto records = recording.records;
    rejects<std::bad_alloc>([&] { recording.submit(cache, a); }, "cache-hit retention failure propagates");
    require(records == recording.records, "retention failure cannot record work");
    recording.failRetain = false;
    Cache empty;
    rejects<std::logic_error>(
        [&] { empty.acquire(shared, [] { return std::shared_ptr<Buffer>{}; }, [](auto) {}, [](auto) {}); },
        "null preparation fails closed");
}

void inPlaceBufferReuse() {
    struct ReusableBuffer {
        size_t serial = 0;
        size_t capacity = 0;
        std::vector<uint8_t> bytes;
    };
    mcvr::FrameRetention<std::shared_ptr<ReusableBuffer>> inFlight;
    mcvr::HitTableCache<ReusableBuffer> cache;
    const std::vector<uint8_t> handles{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
    size_t allocations = 0;
    auto run = [&](const std::vector<uint32_t> &indices) {
        const size_t required = indices.size() * 8;
        return cache.acquire(
            std::make_shared<const std::vector<uint32_t>>(indices),
            [&](const std::shared_ptr<ReusableBuffer> &candidate) { return candidate->capacity >= required; },
            [&](const std::shared_ptr<ReusableBuffer> &reusable) {
                auto target = reusable;
                if (!target) {
                    target = std::make_shared<ReusableBuffer>(
                        ReusableBuffer{++allocations, std::max<size_t>(required, 32), {}});
                }
                target->bytes = mcvr::packHitTable(indices, handles, 3, 8, 3, 3);
                return target;
            },
            [](const std::shared_ptr<ReusableBuffer> &) {},
            [&](const std::shared_ptr<ReusableBuffer> &buffer) { inFlight.retain(buffer); });
    };

    const ReusableBuffer *firstPtr = nullptr;
    const ReusableBuffer *secondPtr = nullptr;

    inFlight.beginFrame(1, 0, 3);
    {
        auto first = run({0, 1});
        firstPtr = first.buffer.get();
        require(first.uploaded && allocations == 1 && first.buffer->serial == 1, "initial allocation");
    }

    inFlight.beginFrame(2, 0, 3);
    {
        auto second = run({1, 0});
        secondPtr = second.buffer.get();
        require(second.uploaded && allocations == 2 && secondPtr != firstPtr,
                "in-flight buffer with use_count > 1 cannot be rewritten in place");
    }

    std::shared_ptr<ReusableBuffer> externalPin;
    inFlight.beginFrame(6, 5, 3);
    {
        const std::vector<uint32_t> third{0, 2, 1};
        auto reused = run(third);
        require(reused.uploaded && allocations == 2 && reused.buffer.get() == secondPtr &&
                    reused.buffer->bytes == mcvr::packHitTable(third, handles, 3, 8, 3, 3),
                "completed sole-owner buffer fitting capacity is reused in place");
        externalPin = reused.buffer;
    }

    inFlight.beginFrame(10, 9, 3);
    {
        auto blockedByExternalOwner = run({2, 1});
        require(blockedByExternalOwner.uploaded && allocations == 3 && blockedByExternalOwner.buffer != externalPin,
                "externally pinned sole-slot buffer with use_count > 1 cannot be rewritten in place");
    }
    externalPin.reset();

    inFlight.beginFrame(14, 13, 3);
    {
        auto grown = run({0, 1, 2, 0, 1});
        require(grown.uploaded && allocations == 4 && grown.buffer->serial == 4,
                "growing past capacity triggers fresh allocation");
    }
}
} // namespace

int main() {
    packing();
    stableBlocks();
    retiredSharedVersions();
    versionsAndRetirement();
    failures();
    inPlaceBufferReuse();
    std::cout << "SBT packing/cache/retirement assertions: " << assertions << '\n';
}
