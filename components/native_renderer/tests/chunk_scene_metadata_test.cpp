#include "core/render/chunk_scene_metadata.hpp"
#include "core/render/scene_resource_version.hpp"
#include <map>
#include <set>
#include "core/vulkan/buffer_slice.hpp"
#include <cstring>
#include <iostream>

namespace vk {
class BLAS {};
} // namespace vk
namespace {
void check(bool value) {
    if (!value) throw std::runtime_error("chunk scene regression");
}
struct Published {
    std::array<mcvr::ChunkBlasPartition, 1> partitions{
        {{std::make_shared<vk::BLAS>(), 0, 2, uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque), 121}}};
    std::vector<uint64_t> indices{11, 12}, positions{21, 22}, materials{31, 32};
    std::vector<std::string> groups{"block"}; // Published fallback must survive caching.
    std::vector<uint32_t> flags{mcvr::faces::back | 1u, 0};
};
auto make(const std::shared_ptr<Published> &p) {
    return std::make_shared<mcvr::ChunkSceneMetadata>(p, 2, p->indices, p->positions, p->materials, p->groups, p->flags,
                                                      p->partitions);
}
void appendCheck(const std::shared_ptr<mcvr::ChunkSceneMetadata> &metadata, const Published &p, bool custom) {
    using mcvr::hitgroups::intern;
    std::vector<mcvr::hitgroups::Id> groups{intern("prefix")};
    mcvr::SceneMetadataScratch frame;
    auto &rows = frame.geometry;
    rows.indices = {7};
    rows.positions = {8};
    rows.materials = {9};
    rows.lastIndices = {5};
    rows.lastPositions = {6};
    rows.appearances.resize(1);
    metadata->append(custom, rows, &groups);
    frame.view().validate();
    check(groups == std::vector<mcvr::hitgroups::Id>({intern("prefix"), intern("block"), intern("default")}));
    check(rows.indices == std::vector<uint64_t>({7, p.indices[0], p.indices[1]}));
    check(rows.positions == std::vector<uint64_t>({8, p.positions[0], p.positions[1]}));
    check(rows.materials == std::vector<uint64_t>({9, p.materials[0], p.materials[1]}));
    check(rows.lastIndices == std::vector<uint64_t>({5, custom ? p.indices[0] : 0, custom ? p.indices[1] : 0}));
    check(rows.lastPositions == std::vector<uint64_t>({6, custom ? p.positions[0] : 0, custom ? p.positions[1] : 0}));
    const mcvr::faces::ModelRules original(p.flags);
    for (size_t j = 0; j < 2; ++j) {
        vk::VertexFormat::InstanceAppearance expected{};
        expected.colorMultiply = glm::vec4(1);
        expected.colorReplace = glm::vec4(1);
        expected.fluidProgress = 1;
        expected.materialFlags = original.shaderFlags(p.flags[j]);
        check(std::memcmp(&expected, &rows.appearances[j + 1], sizeof(expected)) == 0);
    }
    for (float sign : {1.0f, -1.0f}) {
        VkTransformMatrixKHR transform{{{sign, 0, 0, 2}, {0, 1, 0, 3}, {0, 0, 1, 4}}};
        check(metadata->partitions.at(0).instanceFlags(transform) == original.instanceFlags(transform));
    }
}
} // namespace
int main() {
    {
        auto buffer = std::make_shared<uint64_t>(64ull << 20);
        int firstLease, secondLease;
        vk::BufferSlice<uint64_t> first{buffer, 0, 384, &firstLease};
        vk::BufferSlice<uint64_t> second{buffer, 4096, 256, &secondLease};
        auto a = make(std::make_shared<Published>()), b = make(std::make_shared<Published>());
        a->memoryFootprint = {{first.identity(), first.size}, {buffer.get(), 128}};
        b->memoryFootprint = {{second.identity(), second.size}, {buffer.get(), 128}};
        std::set<const void *> seen;
        check(a->accountStorage(seen) == 512);
        check(a->accountStorage(seen) == 0);
        check(b->accountStorage(seen) == 256 && seen.size() == 3);
    }

    using mcvr::scene::Completion;
    using mcvr::scene::mayPublish;
    using mcvr::scene::ResourceVersion;
    const ResourceVersion oldVersion{3, 5, 1}, nextVersion{3, 5, 2}, reusedVersion{4, 5, 2};
    check(!mayPublish(nextVersion, nextVersion, 1, Completion::pending));
    check(!mayPublish(nextVersion, oldVersion, 1, Completion::gpuComplete));
    check(!mayPublish(reusedVersion, nextVersion, 1, Completion::gpuComplete));
    check(mayPublish(nextVersion, nextVersion, 1, Completion::gpuComplete));
    check(mayPublish(nextVersion, nextVersion, 1, Completion::orderedFrame));
    check(!mayPublish(nextVersion, nextVersion, 2, Completion::gpuComplete));
    for (auto malformed : {0, 1, 2}) {
        auto p = std::make_shared<Published>();
        if (malformed == 0) p->partitions[0].blas.reset();
        if (malformed == 1) p->partitions[0].blasAddress = 0;
        try {
            const auto parts = std::span(p->partitions).first(malformed == 2 ? 0 : 1);
            mcvr::ChunkSceneMetadata broken(p, 2, p->indices, p->positions, p->materials, p->groups, p->flags, parts);
            check(false);
        } catch (const std::invalid_argument &) {}
    }
    mcvr::ChunkSceneCache cache;
    auto source = std::make_shared<Published>();
    std::weak_ptr<Published> oldOwner = source;
    mcvr::ChunkSceneKey key{3, 2, {source.get()}};
    int creates = 0;
    auto frame = cache.get(key, [&] {
        ++creates;
        return make(source);
    });
    for (int i = 0; i < 100; ++i) {
        check(cache.get(key, [&] {
            ++creates;
            return make(source);
        }) == frame);
        appendCheck(frame, *source, i % 2); // Same geometry, changing custom transform status.
    }
    check(creates == 1 && cache.builds() == 1);
    auto next = std::make_shared<Published>();
    next->positions = {121, 122};
    next->flags = {mcvr::faces::front, mcvr::faces::front};
    auto nextKey = key;
    nextKey.version++;
    try {
        cache.get(nextKey, []() -> std::shared_ptr<mcvr::ChunkSceneMetadata> { throw std::bad_alloc(); });
        check(false);
    } catch (const std::bad_alloc &) {}
    check(cache.get(key, [&] {
        check(false);
        return make(source);
    }) == frame);
    auto nextFrame = cache.get(nextKey, [&] {
        ++creates;
        return make(next);
    });
    check(nextFrame != frame && cache.builds() == 2);
    appendCheck(nextFrame, *next, true);
    source.reset();
    cache.reset(); // Unload/reload cannot invalidate already recorded frames.
    check(!oldOwner.expired());
    auto retained = std::static_pointer_cast<Published>(frame->owner);
    appendCheck(frame, *retained, false);
    retained.reset();
    frame.reset();
    check(oldOwner.expired());
    cache.get(nextKey, [&] {
        ++creates;
        return make(next);
    });
    check(cache.builds() == 3);
    // Resource replacement at an otherwise identical generation is also invalidating.
    nextKey.resources[4] = next.get();
    cache.get(nextKey, [&] {
        ++creates;
        return make(next);
    });
    check(cache.builds() == 4);
    try {
        mcvr::ChunkSceneMetadata broken(next, 3, next->indices, next->positions, next->materials, next->groups,
                                        next->flags, next->partitions);
        check(false);
    } catch (const std::invalid_argument &) {}

    using Key = std::shared_ptr<int>;
    using History = std::map<Key, glm::dmat4, std::owner_less<Key>>;
    History optimized, reference;
    auto normal = std::make_shared<int>(1), custom = std::make_shared<int>(2);
    glm::dmat4 current(1), previous(1);
    current[0][0] = -1; // Mirrored current transform still recomputed every frame.
    current[3] = glm::dvec4(30000000.25 - 30000000.125, -4, 8, 1);
    previous[3] = glm::dvec4(0.0625, -3, 7, 1);
    reference = {{normal, previous}, {custom, previous}};
    optimized.emplace(custom, previous);
    check(optimized.size() == 1 && reference.size() == 2);
    for (bool moving : {false, true}) {
        auto object = moving ? custom : normal;
        check(mcvr::previousChunkTransform(optimized, object, current, moving) ==
              mcvr::previousChunkTransform(reference, object, current, moving));
    }
    check(mcvr::previousChunkTransform(optimized, normal, current, false)[3][0] == 0.125);
    auto reused = std::make_shared<int>(2); // Same numeric slot, different published owner.
    check(mcvr::previousChunkTransform(optimized, reused, current, true) == current);
    auto pendingExternal = std::make_shared<int>(3);
    optimized.emplace(pendingExternal, previous);
    // First transform arrives after an earlier ordinary frame: retain that exact history.
    check(mcvr::previousChunkTransform(optimized, pendingExternal, current, true) == previous);
    History otherView;
    check(mcvr::previousChunkTransform(otherView, custom, current, true) == current);
    optimized.clear(); // World / history reset.
    check(mcvr::previousChunkTransform(optimized, custom, current, true) == current);
    std::cout << "cache append, faces, invalidation, retained owners and view history passed\n";
}
