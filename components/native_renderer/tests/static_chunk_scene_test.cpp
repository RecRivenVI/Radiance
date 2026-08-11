#include "core/render/static_chunk_scene.hpp"
#include "core/world_pipeline/scene_origin.hpp"
#include "core/render/scene_table.hpp"
#include <algorithm>
#include <bit>
#include "core/render/frame_retention.hpp"
#include <iostream>
#include <map>
#include <cstring>

namespace vk {
class BLAS {};
} // namespace vk
namespace {
void check(bool value) {
    if (!value) throw std::runtime_error("static chunk scene regression");
}
struct Published {
    std::vector<uint64_t> indices{11, 12}, positions{21, 22}, materials{31, 32};
    std::vector<std::string> groups{"water", "block"};
    std::vector<uint32_t> flags{mcvr::faces::back, 0};
    std::shared_ptr<vk::BLAS> blas = std::make_shared<vk::BLAS>();
    std::shared_ptr<const mcvr::medium::Mesh> medium;
    glm::ivec3 origin{30000000, -64, -30000000};
};
struct Fixture {
    std::map<uint32_t, std::shared_ptr<Published>> slots;
    uint64_t visits = 0;
    std::shared_ptr<mcvr::StaticChunkPage> build(const std::set<uint32_t> &active) {
        auto next = std::make_shared<mcvr::StaticChunkPage>();
        for (auto slot : active) {
            ++visits;
            auto &p = slots.at(slot);
            // Owner of the arrays, like ChunkRenderData in production. No cycle.
            auto metadata = std::make_shared<mcvr::ChunkSceneMetadata>(p, 2, p->indices, p->positions, p->materials,
                                                                       p->groups, p->flags);
            metadata->mediumMesh = p->medium;
            next->add(slot, p->origin, p->blas, metadata, VkDeviceAddress(uintptr_t(p->blas.get())));
        }
        return next;
    }
};
void compare(const mcvr::StaticChunkScene &scene, const Fixture &fixture, uint32_t dynamicCount, glm::dvec3 camera) {
    std::vector<uint32_t> offsets(dynamicCount, 0), referenceOffsets = offsets;
    std::vector<mcvr::hitgroups::Id> groups(dynamicCount, mcvr::hitgroups::intern("prefix")), refGroups = groups;
    std::vector<uint64_t> indices(dynamicCount, 3), positions(dynamicCount, 4), materials(dynamicCount, 5);
    std::vector<uint64_t> lastI(dynamicCount, 6), lastP(dynamicCount, 7);
    auto refI = indices, refP = positions, refM = materials, refLI = lastI, refLP = lastP;
    std::vector<vk::VertexFormat::InstanceAppearance> appearance(dynamicCount), refA = appearance;
    scene.append(dynamicCount, offsets, groups, indices, positions, materials, lastI, lastP, appearance);
    uint32_t base = dynamicCount;
    scene.eachInstance([&](const auto &page, size_t i) {
        const auto &entry = page.instances[i];
        const auto &p = fixture.slots.at(entry.slot);
        mcvr::ChunkSceneMetadata uncached(p, 2, p->indices, p->positions, p->materials, p->groups, p->flags);
        referenceOffsets.push_back(base);
        uncached.append(false, refGroups, refI, refP, refM, refLI, refLP, refA);
        base += 2;
    });
    check(offsets == referenceOffsets && groups == refGroups && indices == refI && positions == refP &&
          materials == refM && lastI == refLI && lastP == refLP);
    check(appearance.size() == refA.size());
    check(!std::memcmp(appearance.data(), refA.data(), appearance.size() * sizeof(appearance[0])));
    // Production upload layout: dynamic prefix + immutable primary chunks + external suffix.
    auto compareUpload = [&]<class T>(const std::vector<T> &flat,
                                      mcvr::StaticPageField<T> mcvr::StaticChunkPage::*member) {
        std::vector<T> changing(flat.begin(), flat.begin() + dynamicCount);
        auto expected = flat;
        if (!flat.empty()) {
            changing.push_back(flat.back());
            expected.push_back(flat.back());
        }
        const auto table = scene.table<T>(changing, dynamicCount, member);
        check(table.directory == scene.table<T>(changing, dynamicCount, member).directory && table.segments.empty());
        std::vector<std::byte> packed(table.size());
        table.write(packed);
        const auto reference = std::as_bytes(std::span(expected));
        check(std::equal(packed.begin(), packed.end(), reference.begin(), reference.end()));
    };
    compareUpload(refI, &mcvr::StaticChunkPage::indices);
    compareUpload(refP, &mcvr::StaticChunkPage::positions);
    compareUpload(refM, &mcvr::StaticChunkPage::materials);
    compareUpload(refLI, &mcvr::StaticChunkPage::lastIndices);
    compareUpload(refLP, &mcvr::StaticChunkPage::lastPositions);
    compareUpload(refA, &mcvr::StaticChunkPage::appearances);
    // A GPU selector uses the same global geometry offset as the TLAS, including
    // the static directory inserted between dynamic prefix and external suffix.
    for (uint32_t externalCount : {0u, 1u, 3u}) {
        std::vector<uint64_t> changing(dynamicCount, 0);
        changing.insert(changing.end(), externalCount, 0);
        const uint64_t lodHeader = 0x123456789abcdef0ull;
        changing.push_back(lodHeader);
        std::vector<uint32_t> geometryOffsets(dynamicCount, 0);
        std::vector<mcvr::hitgroups::Id> geometryGroups;
        scene.appendHeader(dynamicCount, geometryOffsets, geometryGroups);
        const auto geometry = dynamicCount + uint32_t(scene.geometryCount) + externalCount;
        geometryOffsets.push_back(geometry);
        auto upload = scene.table<uint64_t>(changing, dynamicCount, &mcvr::StaticChunkPage::materials);
        std::vector<uint64_t> gpu(upload.size() / sizeof(uint64_t));
        upload.write(std::as_writable_bytes(std::span(gpu)));
        const auto selector = geometryOffsets.back() + 1;
        check(gpu.at(selector - 1) == lodHeader);
        if (scene.geometryCount) check(gpu.at(changing.size() - 1) != lodHeader);
    }
    std::vector<const mcvr::StaticChunkPage::Instance *> ordered;
    scene.eachInstance([&](const auto &page, size_t i) { ordered.push_back(&page.instances[i]); });
    std::vector<glm::mat4> history;
    std::vector<VkAccelerationStructureInstanceKHR> packed(dynamicCount);
    const auto prefix = packed;
    std::vector<vk::BLAS *> models(dynamicCount);
    std::vector<std::shared_ptr<const void>> retained;
    scene.appendInstances(camera, dynamicCount, 17, history, packed, models, retained);
    check(packed.size() == dynamicCount + ordered.size() && models.size() == packed.size());
    check(retained.size() == scene.pages.size());
    if (dynamicCount) check(!std::memcmp(packed.data(), prefix.data(), prefix.size() * sizeof(prefix[0])));
    for (size_t i = 0; i < ordered.size(); ++i) {
        const auto &p = fixture.slots.at(ordered[i]->slot);
        const auto d = glm::dvec3(p->origin) - camera;
        VkAccelerationStructureInstanceKHR expected{};
        expected.transform = {{{1, 0, 0, float(d.x)}, {0, 1, 0, float(d.y)}, {0, 0, 1, float(d.z)}}};
        expected.instanceCustomIndex = dynamicCount + uint32_t(i);
        expected.mask = 0x01;
        expected.instanceShaderBindingTableRecordOffset = 17 + uint32_t(i) * 3;
        expected.flags = mcvr::faces::ModelRules(p->flags).instanceFlags(expected.transform);
        expected.accelerationStructureReference = VkDeviceAddress(uintptr_t(p->blas.get()));
        check(!std::memcmp(&packed[dynamicCount + i], &expected, sizeof(expected)));
        check(models[dynamicCount + i] == p->blas.get());
    }
    check(history.size() == scene.instanceCount);
    for (size_t i = 0; i < history.size(); ++i) {
        glm::dmat4 original(1);
        original[3] = glm::dvec4(glm::dvec3(ordered[i]->origin) - camera, 1);
        check(history[i] == glm::mat4(original));
    }
    std::vector<glm::mat4> unusedHistory;
    std::vector<VkAccelerationStructureInstanceKHR> deviceInput(dynamicCount);
    std::vector<vk::BLAS *> deviceModels(dynamicCount);
    std::vector<std::shared_ptr<const void>> deviceOwners;
    scene.appendInstances(camera, dynamicCount, 17, unusedHistory, deviceInput, deviceModels, deviceOwners, true);
    size_t slot = dynamicCount;
    uint32_t groupBase = 17;
    for (const auto &page : scene.pages) {
        for (size_t i = 0; i < page->instances.size(); ++i, ++slot) {
            auto words = std::bit_cast<std::array<uint32_t, 16>>(deviceInput.at(slot));
            for (int axis = 0; axis < 3; ++axis) {
                const auto word = 4 * axis + 3;
                check(std::bit_cast<int32_t>(words[word]) == page->instances[i].origin[axis]);
                words[word] =
                    std::bit_cast<uint32_t>(float(double(std::bit_cast<int32_t>(words[word])) - camera[axis]));
            }
            constexpr uint32_t low24 = 0x00ffffffu;
            words[12] = (words[12] & ~low24) | (uint32_t(slot) & low24);
            words[13] = (words[13] & ~low24) | ((words[13] + groupBase) & low24);
            check(words == std::bit_cast<std::array<uint32_t, 16>>(packed.at(slot)));
        }
        groupBase += uint32_t(page->groups.size());
    }
}
} // namespace
int main() {
    {
        using mcvr::world::sceneOrigin;
        const glm::dvec3 camera{29'999'999.25, -17.125, -30'000'000.125};
        const auto anchor = sceneOrigin(camera, std::nullopt);
        check(anchor.z < camera.z && anchor.x <= camera.x);
        const glm::dvec3 section{30'000'032, -16, -29'999'952};
        check(glm::vec3(section - anchor) - glm::vec3(camera - anchor) == glm::vec3(section - camera));
        const auto nearby = camera + glm::dvec3(2, 0, -2);
        check(sceneOrigin(nearby, anchor) == anchor);
        const auto distant = camera + glm::dvec3(192, 0, 0);
        const auto next = sceneOrigin(distant, anchor);
        check(next != anchor && sceneOrigin(distant - glm::dvec3(8, 0, 0), next) == next);
    }
    {
        mcvr::ChunkScenePublications spatial(65, 24);
        auto slot = [](uint32_t x, uint32_t y, uint32_t z) { return (z * 24 + y) * 65 + x; };
        spatial.changed(slot(0, 0, 0), false);
        check(spatial.revision() == 0 && spatial.pages().empty() && spatial.activeCount() == 0);
        std::map<uint32_t, size_t> sizes;
        for (uint32_t z = 0; z < 65; ++z)
            for (uint32_t y = 0; y < 24; ++y)
                for (uint32_t x = 0; x < 65; ++x) {
                    const auto id = spatial.pageOf(slot(x, y, z));
                    ++sizes[id];
                    check(id == spatial.pageOf(slot(x / 4 * 4, y / 4 * 4, z / 4 * 4)));
                }
        for (auto [id, count] : sizes) check(count <= 64);
        std::set<uint32_t> xBoundary, zBoundary;
        for (uint32_t i = 0; i < 65; ++i)
            for (uint32_t y = 0; y < 24; ++y) {
                xBoundary.insert(spatial.pageOf(slot(64, y, i)));
                zBoundary.insert(spatial.pageOf(slot(i, y, 64)));
            }
        check(xBoundary.size() == 102 && xBoundary.size() == zBoundary.size());
        spatial.changed(0, true);
        spatial.changed(0, true); // An actual content replacement still invalidates.
        check(spatial.revision() == 2 && spatial.activeCount() == 1);
        spatial.changed(slot(64, 23, 64), true);
        check(spatial.activeCount() == 2);
        spatial.changed(0, false);
        const auto revision = spatial.revision();
        spatial.changed(0, false);
        check(spatial.revision() == revision && spatial.pages().begin()->second.active.empty() &&
              spatial.activeCount() == 1);
        spatial.changed(slot(64, 23, 64), false);
        check(spatial.activeCount() == 0);
    }
    Fixture fixture;
    fixture.slots[100000] = std::make_shared<Published>(); // Capacity is not a traversal bound.
    fixture.slots[5] = std::make_shared<Published>();
    fixture.slots[5]->indices = {111, 112};
    auto unknownMedium = std::make_shared<mcvr::medium::Mesh>();
    unknownMedium->complete = false;
    fixture.slots[5]->medium = unknownMedium;
    fixture.slots[100000]->medium = std::make_shared<mcvr::medium::Mesh>();
    auto publications = std::make_shared<mcvr::ChunkScenePublications>();
    mcvr::StaticChunkSceneCache cache;
    auto get = [&] { return cache.get(publications, [&](const auto &active) { return fixture.build(active); }); };
    auto empty = get();
    check(empty->instanceCount == 0 && fixture.visits == 0);
    publications->changed(5, false);
    check(get() == empty && cache.builds() == 1);
    publications->changed(100000, true);
    publications->changed(5, true);
    auto frame = get();
    check(frame->instanceCount == 2 && frame->pages.front()->instances[0].slot == 5 && fixture.visits == 2);
    check(frame->pages.front()->mediumInstances == std::vector<uint32_t>{0});
    check(frame->pages.back()->mediumInstances.empty());
    for (uint32_t i = 0; i < 100; ++i) {
        check(get() == frame);
        compare(*frame, fixture, i % 9, {30000000.125 + i * 0.125, -8, -30000000.25});
    }
    check(fixture.visits == 2 && cache.builds() == 2);
    mcvr::FrameRetention<std::shared_ptr<const mcvr::StaticChunkScene>> retention;
    retention.beginFrame(1, 0, 3);
    retention.retain(frame);
    std::weak_ptr<Published> old = fixture.slots[5];
    fixture.slots[5] = std::make_shared<Published>();
    fixture.slots[5]->materials = {1001, 1002}; // Replacement / resource reload at same slot.
    publications->changed(5, true);
    auto updated = get();
    check(updated != frame && updated->pages.front()->materials[0] == 1001 && !old.expired());
    check(updated->pages.front()->mediumInstances.empty() && frame->pages.front()->mediumInstances.size() == 1);
    check(updated->pages.back() == frame->pages.back() && fixture.visits == 3 && cache.pageBuilds() == 3);
    check(updated->pages.front()->groups.share() == frame->pages.front()->groups.share());
    check(updated->pages.front()->appearances.share() == frame->pages.front()->appearances.share());
    check(updated->table<uint64_t>({}, 0, &mcvr::StaticChunkPage::lastPositions).directory ==
          frame->table<uint64_t>({}, 0, &mcvr::StaticChunkPage::lastPositions).directory);
    check(updated->table<uint64_t>({}, 0, &mcvr::StaticChunkPage::materials).directory !=
          frame->table<uint64_t>({}, 0, &mcvr::StaticChunkPage::materials).directory);
    compare(*updated, fixture, 11, {0, 1, 2});
    frame.reset();
    retention.beginFrame(2, 0, 3);
    check(!old.expired());
    retention.beginFrame(4, 1, 3);
    check(old.expired());
    {
        // A cached TLAS must keep its BLAS after a material-only replacement,
        // without pinning the old metadata page once its frame has completed.
        auto source = std::make_shared<Published>();
        std::weak_ptr<Published> weakSource = source;
        std::weak_ptr<vk::BLAS> weak = source->blas;
        auto metadata = std::make_shared<mcvr::ChunkSceneMetadata>(source, 2, source->indices, source->positions,
                                                                   source->materials, source->groups, source->flags);
        auto isolated = std::make_shared<mcvr::StaticChunkPage>();
        isolated->add(5, source->origin, source->blas, metadata, VkDeviceAddress(uintptr_t(source->blas.get())));
        auto scene = std::make_shared<mcvr::StaticChunkScene>();
        scene->add(isolated);
        std::vector<glm::mat4> history;
        std::vector<VkAccelerationStructureInstanceKHR> packed;
        std::vector<vk::BLAS *> models;
        std::vector<std::shared_ptr<const void>> owners;
        scene->appendInstances({}, 0, 0, history, packed, models, owners);
        std::weak_ptr<mcvr::StaticChunkPage> page = isolated;
        source.reset();
        metadata.reset();
        isolated.reset();
        scene.reset();
        check(page.expired() && weakSource.expired());
        check(!weak.expired() && models.front() == weak.lock().get());
        owners.clear();
        check(weak.expired());
    }
    publications->changed(5, false);
    auto removed = get();
    check(removed->instanceCount == 1 && removed->pages.front()->instances[0].slot == 100000);
    publications->changed(100000, false); // Last geometry unloads, not a stale nonempty snapshot.
    check(get()->instanceCount == 0);
    publications->changed(5, true);
    try {
        cache.get(publications, [](const auto &) -> std::shared_ptr<mcvr::StaticChunkPage> { throw std::bad_alloc(); });
        check(false);
    } catch (const std::bad_alloc &) {}
    check(get()->instanceCount == 1); // Failed refresh does not acknowledge the revision.
    auto oldPublications = publications;
    publications = std::make_shared<mcvr::ChunkScenePublications>(); // World reset / identity ABA.
    check(get()->instanceCount == 0);
    oldPublications->changed(5, true); // An old world cannot dirty the current world.
    auto reset = get();
    check(get() == reset && reset->instanceCount == 0);
    cache.reset();
    check(get() != reset);
    std::cout
        << "static publication, suffix rebasing, camera/history, replacement, failure and frame retirement passed\n";
}
