#include "core/render/static_chunk_scene.hpp"
#include "core/world_pipeline/scene_origin.hpp"
#include "core/render/scene_table.hpp"
#include <algorithm>
#include <bit>
#include "core/render/frame_retention.hpp"
#include <iostream>
#include <map>
#include <cstring>
#include <random>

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
    scene.appendPackedInstances(history, packed, models, retained);
    check(packed.size() == dynamicCount + ordered.size() && models.size() == packed.size());
    for (const uint32_t suffix : {0u, 3u}) {
        using Row = VkAccelerationStructureInstanceKHR;
        auto dynamic = prefix;
        dynamic.resize(dynamicCount + suffix);
        for (size_t i = 0; i < dynamic.size(); ++i) dynamic[i].accelerationStructureReference = 1000 + i;
        std::vector<Row> staged(dynamic.size() + ordered.size());
        scene.stageInstances(std::as_writable_bytes(std::span(staged)), dynamic, dynamicCount);
        const auto verify = [&] {
            for (size_t i = 0; i < staged.size(); ++i) {
                const auto &expected = i < dynamicCount  ? dynamic[i] :
                                       i < packed.size() ? packed[i] :
                                                           dynamic[i - ordered.size()];
                check(!std::memcmp(&staged[i], &expected, sizeof(Row)));
            }
        };
        verify();
        for (auto &row : dynamic) row.accelerationStructureReference += 2000;
        size_t uploaded = 0;
        for (const auto &copy : scene.dynamicRanges(dynamicCount, dynamic.size())) {
            if (!copy.size) continue;
            check(copy.srcOffset + copy.size <= dynamic.size() * sizeof(Row));
            check(copy.dstOffset + copy.size <= staged.size() * sizeof(Row));
            std::memcpy(reinterpret_cast<std::byte *>(staged.data()) + copy.dstOffset,
                        reinterpret_cast<const std::byte *>(dynamic.data()) + copy.srcOffset, copy.size);
            uploaded += copy.size;
        }
        check(uploaded == dynamic.size() * sizeof(Row));
        verify();
    }
    check(retained.size() == scene.pages.size());
    if (dynamicCount) check(!std::memcmp(packed.data(), prefix.data(), prefix.size() * sizeof(prefix[0])));
    for (size_t i = 0; i < ordered.size(); ++i) {
        const auto &p = fixture.slots.at(ordered[i]->slot);
        const auto &input = packed[dynamicCount + i];
        const auto words = std::bit_cast<std::array<uint32_t, 16>>(input);
        for (int axis = 0; axis < 3; ++axis) check(std::bit_cast<int32_t>(words[4 * axis + 3]) == p->origin[axis]);
        check(input.instanceShaderBindingTableRecordOffset == 2 * mcvr::hitgroups::builtinIndex(p->groups.front()));
        check(input.mask == 1 && input.accelerationStructureReference == VkDeviceAddress(uintptr_t(p->blas.get())));
        check(models[dynamicCount + i] == p->blas.get());
        check(input.flags == mcvr::faces::ModelRules(p->flags).instanceFlags(input.transform));
    }
    check(history.size() == scene.instanceCount);
    for (const auto &matrix : history) check(matrix == glm::mat4(1));
    std::vector<uint32_t> captureOffsets;
    std::vector<mcvr::hitgroups::Id> untouchedGroups{mcvr::hitgroups::shadow};
    scene.appendHeader(7, captureOffsets, untouchedGroups, false);
    check(captureOffsets.size() == scene.instanceCount && untouchedGroups.size() == 1);
    std::vector<glm::mat4> dynamicHistory(2, glm::mat4(3));
    std::vector<VkAccelerationStructureInstanceKHR> packedOnly;
    std::vector<vk::BLAS *> modelsOnly;
    std::vector<std::shared_ptr<const void>> retainedOnly;
    scene.appendPackedInstances(dynamicHistory, packedOnly, modelsOnly, retainedOnly, false);
    check(dynamicHistory.size() == 2 && dynamicHistory.front() == glm::mat4(3));
    check(packedOnly.size() == scene.instanceCount && modelsOnly.size() == scene.instanceCount);
    check(retainedOnly.size() == scene.pages.size());
    // Packed bytes remain identical while the camera moves within one 256-cell region.
    std::vector<glm::mat4> secondHistory;
    std::vector<VkAccelerationStructureInstanceKHR> second(dynamicCount);
    std::vector<vk::BLAS *> secondModels(dynamicCount);
    std::vector<std::shared_ptr<const void>> secondOwners;
    scene.appendPackedInstances(secondHistory, second, secondModels, secondOwners);
    check(second.size() == packed.size() &&
          !std::memcmp(second.data(), packed.data(), packed.size() * sizeof(packed[0])));
}
void movingWindow() {
    Fixture fixture;
    auto changes = std::make_shared<mcvr::ChunkScenePublications>();
    mcvr::StaticChunkSceneCache cache;
    auto get = [&] { return cache.get(changes, [&](const auto &active) { return fixture.build(active); }); };
    for (uint32_t slot = 0; slot < 240; ++slot) {
        const uint32_t id = slot * mcvr::ChunkScenePublications::pageSize;
        auto source = std::make_shared<Published>();
        source->indices = {1000u + id, 1001u + id};
        fixture.slots[id] = std::move(source);
        changes->changed(id, true);
    }
    auto original = get();
    changes->changed(0, false);
    const auto after = get();
    check(after->pages.front() == original->pages[1]);
    check(after->placements.front().logical == 0);
    for (uint32_t i = 0; i < after->geometryCount; ++i)
        check(after->residentGeometry(i) == original->residentGeometry(i + 2));
    changes->changed(0, true);
    auto restored = get();
    check(restored->pages[1] == after->pages[0]);
    check(restored->placements.front().resident == 0 && original->geometryCount == 480);

    // A moving window backfills old holes and sometimes spills into the next
    // tile. GPU slots must remain unique and the capture order must stay dense.
    std::mt19937 generator(123);
    for (int tick = 0; tick < 100; ++tick) {
        for (int move = 0; move < 8; ++move) {
            const uint32_t id = (generator() % 240) * mcvr::ChunkScenePublications::pageSize;
            changes->changed(id, (generator() & 1u) != 0);
        }
        auto scene = get();
        check(scene->geometryCount == changes->activeCount() * 2);
        check(scene->residentCount >= scene->geometryCount && scene->residentCount <= 4096);
        auto dense = scene->table<uint64_t>({}, 0, &mcvr::StaticChunkPage::indices);
        mcvr::SceneTable resident;
        resident.directory = scene->residentDirectory(&mcvr::StaticChunkPage::indices);
        std::vector<uint64_t> device(scene->residentCount, UINT64_MAX), capture(scene->geometryCount);
        resident.write(std::as_writable_bytes(std::span(device)));
        dense.write(std::as_writable_bytes(std::span(capture)));
        check(std::count(device.begin(), device.end(), UINT64_MAX) == scene->residentCount - scene->geometryCount);
        uint32_t row = 0;
        for (size_t p = 0; p < scene->pages.size(); ++p) {
            auto slot = scene->pages[p]->instances.front().slot;
            check(scene->placements[p].logical == row);
            for (auto address : fixture.slots.at(slot)->indices) {
                check(device.at(scene->residentGeometry(row)) == address && capture.at(row) == address);
                ++row;
            }
        }
        check(row == scene->geometryCount);
    }
}

void partitionOrder() {
    auto p = std::make_shared<Published>();
    std::vector<mcvr::ChunkBlasPartition> parts{{p->blas, 0, 1}, {std::make_shared<vk::BLAS>(), 1, 1}};
    auto publish = [&] {
        return std::make_shared<mcvr::ChunkSceneMetadata>(p, 2, p->indices, p->positions, p->materials, p->groups,
                                                          p->flags, parts);
    };
    auto page = std::make_shared<mcvr::StaticChunkPage>();
    page->add(4, p->origin, p->blas, publish(), 0);
    check(page->offsets.size() == 2 && page->offsets[0] == 0 && page->offsets[1] == 1);
    std::swap(parts[0], parts[1]);
    try {
        publish();
        check(false);
    } catch (const std::invalid_argument &) {}
    parts.erase(parts.begin());
    try {
        publish();
        check(false);
    } catch (const std::invalid_argument &) {}
}
} // namespace
int main() {
    partitionOrder();
    movingWindow();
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
        scene->appendPackedInstances(history, packed, models, owners);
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
