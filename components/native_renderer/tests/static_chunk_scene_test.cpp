#include "core/render/scene_metadata_layout.hpp"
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
    std::array<mcvr::ChunkBlasPartition, 1> partitions() const {
        return {{{blas, 0, 2, uint8_t(mcvr::chunkGeometry::ChunkTraversalBucket::nonOpaque),
                  VkDeviceAddress(uintptr_t(blas.get()))}}};
    }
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
                                                                       p->groups, p->flags, p->partitions());
            metadata->mediumMesh = p->medium;
            next->add(slot, p->origin, metadata);
        }
        return next;
    }
};
void compare(const mcvr::StaticChunkScene &scene, const Fixture &fixture, uint32_t dynamicCount, glm::dvec3 camera) {
    std::vector<uint32_t> offsets(dynamicCount, 0), referenceOffsets = offsets;
    std::vector<mcvr::hitgroups::Id> groups(dynamicCount, mcvr::hitgroups::intern("prefix")), refGroups = groups;
    mcvr::SceneMetadataScratch expected;
    auto &columns = expected.geometry;
    columns.indices.resize(dynamicCount, 3);
    columns.positions.resize(dynamicCount, 4);
    columns.materials.resize(dynamicCount, 5);
    columns.lastIndices.resize(dynamicCount, 6);
    columns.lastPositions.resize(dynamicCount, 7);
    columns.appearances.resize(dynamicCount);
    scene.appendHeader(dynamicCount, offsets, groups);
    uint32_t base = dynamicCount;
    scene.eachInstance([&](const auto &page, size_t i) {
        const auto &entry = page.instances[i];
        const auto &p = fixture.slots.at(entry.slot);
        mcvr::ChunkSceneMetadata uncached(p, 2, p->indices, p->positions, p->materials, p->groups, p->flags,
                                          p->partitions());
        referenceOffsets.push_back(base);
        uncached.append(false, columns, &refGroups);
        base += 2;
    });
    check(offsets == referenceOffsets && groups == refGroups);
    // Dense snapshots have a dynamic prefix, the primary chunks and an external suffix.
    for (bool suffix : {false, true}) {
        mcvr::SceneMetadataScratch changing;
        mcvr::forEachGeometryColumn(
            [&](auto &rows, const auto &flat) {
                rows.assign(flat.begin(), flat.begin() + dynamicCount);
                if (suffix && !flat.empty()) rows.push_back(flat.back());
            },
            changing.geometry, columns);
        const auto input = changing.view();
        const auto tables = scene.captureTables(input.geometry, dynamicCount, {});
        const auto again = scene.captureTables(input.geometry, dynamicCount, {});
        mcvr::forEachGeometryColumn(
            [&](const auto &table, const auto &second, auto flat) {
                if (suffix && !flat.empty()) flat.push_back(flat.back());
                check(table.directory == second.directory && table.segments.empty());
                std::vector<std::byte> packed(table.size());
                table.write(packed);
                const auto reference = std::as_bytes(std::span(flat));
                check(std::equal(packed.begin(), packed.end(), reference.begin(), reference.end()));
            },
            tables, again, columns);
    }
    // A GPU selector uses the same global geometry offset as the TLAS, including
    // the static directory inserted between dynamic prefix and external suffix.
    for (uint32_t externalCount : {0u, 1u, 3u}) {
        mcvr::SceneMetadataScratch changing;
        const uint64_t lodHeader = 0x123456789abcdef0ull;
        mcvr::forEachGeometryColumn([&](auto &rows) { rows.resize(size_t(dynamicCount) + externalCount + 1); },
                                    changing.geometry);
        changing.geometry.materials.back() = lodHeader;
        std::vector<uint32_t> geometryOffsets(dynamicCount, 0);
        std::vector<mcvr::hitgroups::Id> geometryGroups;
        scene.appendHeader(dynamicCount, geometryOffsets, geometryGroups);
        const auto geometry = dynamicCount + uint32_t(scene.geometryCount) + externalCount;
        geometryOffsets.push_back(geometry);
        auto upload = scene.captureTables(changing.view().geometry, dynamicCount, {}).materials;
        std::vector<uint64_t> gpu(upload.size() / sizeof(uint64_t));
        upload.write(std::as_writable_bytes(std::span(gpu)));
        const auto selector = geometryOffsets.back() + 1;
        check(gpu.at(selector - 1) == lodHeader);
        if (scene.geometryCount) check(gpu.at(changing.geometry.materials.size() - 1) != lodHeader);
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

template <typename T>
std::vector<T> readRows(const mcvr::SceneTable &table, T unused = {}) {
    check(table.size() % sizeof(T) == 0);
    std::vector<T> rows(table.size() / sizeof(T), unused);
    table.write(std::as_writable_bytes(std::span(rows)));
    return rows;
}

void metadataLayout() {
    using namespace mcvr;
    Fixture chunks;
    chunks.slots[0] = std::make_shared<Published>();
    auto scene = std::make_shared<StaticChunkScene>();
    scene->add(chunks.build({0}), 2);
    RigidSceneColumns rigid;
    rigid.resize(1, 1);
    rigid.geometry.indices.set(0, 41);
    rigid.geometry.positions.set(0, 42);
    rigid.geometry.materials.set(0, 43);
    rigid.geometry.lastIndices.set(0, 44);
    rigid.geometry.lastPositions.set(0, 45);
    vk::VertexFormat::InstanceAppearance appearance{};
    appearance.textureOverride = 46;
    rigid.geometry.appearances.set(0, appearance);

    SceneMetadataScratch frame;
    frame.geometry.indices = {51, 61};
    frame.geometry.positions = {52, 62};
    frame.geometry.materials = {53, 63};
    frame.geometry.lastIndices = {54, 64};
    frame.geometry.lastPositions = {55, 65};
    frame.geometry.appearances.resize(2);
    frame.geometry.appearances[0].textureOverride = 56;
    frame.geometry.appearances[1].textureOverride = 66;
    // A rigid model, an entity, the static chunk and an external model, in draw order.
    frame.offsets = {8, 9, 2, 10};
    frame.sampleKeys = {{0, 0}, {1, 1}, {2, 2}, {3, 4}};
    frame.transforms = {glm::mat4(2), glm::mat4(3), glm::mat4(1), glm::mat4(4)};
    ScenePartitions parts{.chunks = scene,
                          .rigid = rigid.publish(),
                          .reserved = {8, 4},
                          .hostStaticRows = {2, 1},
                          .staticSampleBase = glm::uvec2(2, 2)};
    SceneMetadataLayout layout;
    auto tables = layout.prepare(frame.view(), parts);
    const auto addresses = readRows<uint64_t>(tables.geometry.indices, 77);
    check(addresses == std::vector<uint64_t>({77, 77, 11, 12, 77, 77, 77, 77, 41, 51, 61}));
    check(readRows<uint64_t>(tables.geometry.lastPositions)[8] == 45);
    check(readRows<uint64_t>(tables.geometry.lastIndices)[10] == 64);
    check(readRows<vk::VertexFormat::InstanceAppearance>(tables.geometry.appearances)[8].textureOverride == 46);
    const auto offsets = readRows<uint32_t>(tables.offsets, 99);
    check(offsets == std::vector<uint32_t>({2, 99, 99, 99, 8, 9, 10}));
    const auto keys = readRows<glm::uvec2>(tables.sampleKeys);
    check(keys[0] == glm::uvec2(2, 2) && keys[6] == glm::uvec2(3, 4));
    const auto history = readRows<glm::mat4>(layout.history(frame.view(), parts));
    check(history == std::vector<glm::mat4>({glm::mat4(1), glm::mat4(1), glm::mat4(1), glm::mat4(1), glm::mat4(2),
                                             glm::mat4(3), glm::mat4(4)}));

    // A recording uses dense IDs, in the original order, without spare capacity.
    const auto dense = scene->captureTables(frame.view().geometry, 1, parts.rigid);
    check(readRows<uint64_t>(dense.indices) == std::vector<uint64_t>({41, 51, 11, 12, 61}));
    check(readRows<uint64_t>(dense.positions) == std::vector<uint64_t>({42, 52, 21, 22, 62}));
    check(readRows<uint64_t>(dense.materials) == std::vector<uint64_t>({43, 53, 31, 32, 63}));
    check(readRows<vk::VertexFormat::InstanceAppearance>(dense.appearances).back().textureOverride == 66);

    // A normal live frame omits static host rows. Its resident layout must be identical.
    frame.offsets.erase(frame.offsets.begin() + 2);
    frame.sampleKeys.erase(frame.sampleKeys.begin() + 2);
    frame.transforms.erase(frame.transforms.begin() + 2);
    parts.hostStaticRows = {};
    const auto compact = layout.prepare(frame.view(), parts);
    check(readRows<uint32_t>(compact.offsets, 99) == offsets);
    check(readRows<glm::uvec2>(compact.sampleKeys) == keys);
    check(readRows<glm::mat4>(layout.history(frame.view(), parts)) == history);
    check(compact.offsets.leading == tables.offsets.leading);
    check(compact.sampleKeys.leading == tables.sampleKeys.leading);
    parts.staticSampleBase = glm::uvec2(7, 17);
    const auto moved = layout.prepare(frame.view(), parts);
    check(moved.offsets.leading == compact.offsets.leading);
    check(readRows<glm::uvec2>(moved.sampleKeys)[0] == glm::uvec2(7, 17));
    check(readRows<glm::uvec2>(compact.sampleKeys)[0] == glm::uvec2(2, 2));

    frame.clear();
    const auto empty = layout.prepare(frame.view(), {});
    check(!empty.offsets.size() && !empty.geometry.positions.size());
    check(readRows<glm::uvec2>(empty.sampleKeys) == std::vector{glm::uvec2(UINT32_MAX)});
    parts.rigid = {};
    const auto onlyStatic = layout.prepare(frame.view(), parts);
    check(readRows<uint32_t>(onlyStatic.offsets, 99) == std::vector<uint32_t>({2, 99, 99, 99}));
    check(readRows<glm::uvec2>(onlyStatic.sampleKeys)[0] == glm::uvec2(7, 17));
    frame.geometry.lastIndices.push_back(5);
    try {
        layout.prepare(frame.view(), parts);
        check(false);
    } catch (const std::invalid_argument &) {}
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
        auto dense = scene->captureTables({}, 0, {}).indices;
        mcvr::SceneTable resident;
        resident.directory = scene->residentDirectories().indices;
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
    using Bucket = mcvr::chunkGeometry::ChunkTraversalBucket;
    std::vector<mcvr::ChunkBlasPartition> parts{{p->blas, 0, 1, uint8_t(Bucket::opaqueBack), 110},
                                                {std::make_shared<vk::BLAS>(), 1, 1, uint8_t(Bucket::nonOpaque), 220}};
    auto publish = [&] {
        return std::make_shared<mcvr::ChunkSceneMetadata>(p, 2, p->indices, p->positions, p->materials, p->groups,
                                                          p->flags, parts);
    };
    auto page = std::make_shared<mcvr::StaticChunkPage>();
    page->add(4, p->origin, publish());
    check(page->packedInstances.at(0).accelerationStructureReference == 110);
    check(page->packedInstances.at(1).accelerationStructureReference == 220);
    check(page->packedInstances[0].flags & VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR);
    check(!(page->packedInstances[1].flags & VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR));
    check(page->instanceModels[1] == parts[1].blas.get());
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
    {
        // Same row count after unload; new zero offsets must not reuse the retired directory.
        mcvr::RigidSceneColumn<uint32_t, 64> column;
        column.resize(1);
        column.set(0, 37);
        const auto old = column.publish();
        column.resize(0);
        check(!column.publish());
        column.resize(1);
        column.set(0, 0);
        const auto current = column.publish();
        if (old == current) {
            std::cerr << "retired directory reused after empty scene: expected offset 0, stored 37\n";
            return 26;
        }
        uint32_t value;
        std::memcpy(&value, current->segments.front().bytes.data(), sizeof(value));
        check(value == 0);
        std::memcpy(&value, old->segments.front().bytes.data(), sizeof(value));
        check(value == 37);
        check(column.publish() == current);
    }
    metadataLayout();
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
    check(updated->captureTables({}, 0, {}).lastPositions.directory ==
          frame->captureTables({}, 0, {}).lastPositions.directory);
    check(updated->captureTables({}, 0, {}).materials.directory != frame->captureTables({}, 0, {}).materials.directory);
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
        auto metadata =
            std::make_shared<mcvr::ChunkSceneMetadata>(source, 2, source->indices, source->positions, source->materials,
                                                       source->groups, source->flags, source->partitions());
        auto isolated = std::make_shared<mcvr::StaticChunkPage>();
        isolated->add(5, source->origin, metadata);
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
