#include "common/query_policy.hpp"
#include "core/render/water_clip.hpp"
#include <array>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <limits>
#include <stdexcept>

static void require(bool value) {
    if (!value) throw std::runtime_error("Query visibility contract failed");
}
template <class F>
static void rejected(F call) {
    bool failed = false;
    try {
        call();
    } catch (const std::exception &) { failed = true; }
    require(failed);
}
int main() {
    using namespace mcvr;
    struct Submission {
        uint32_t rayTracingFlag;
        std::vector<uint32_t> geometryTypes;
        int prebuiltBLAS = -1;
    };
    Submission hull{abi::QUERY_WORLD, {abi::GEOMETRY_WORLD_SOLID}};
    Submission mask{abi::QUERY_BOAT_WATER_MASK, {abi::GEOMETRY_BOAT_WATER_MASK, abi::GEOMETRY_BOAT_WATER_MASK}};
    Submission glass{abi::QUERY_WORLD, {abi::GEOMETRY_WORLD_TRANSPARENT}};
    std::vector pending{&hull, &mask, &glass};
    std::size_t volumes = 0;
    auto publish = [&](const auto &input) { volumes += input.geometryTypes.size(); };
    water::extractControls(pending, publish);
    require(volumes == 2 && pending == std::vector{&hull, &glass});
    pending = {&mask};
    water::extractControls(pending, publish);
    require(volumes == 4 && pending.empty());
    pending = {&mask};
    mask.geometryTypes.push_back(abi::GEOMETRY_WORLD_SOLID);
    rejected([&] { water::extractControls(pending, publish); });
    mask.geometryTypes.clear();
    rejected([&] { water::extractControls(pending, publish); });
    mask.geometryTypes = {abi::GEOMETRY_BOAT_WATER_MASK};
    mask.prebuiltBLAS = 1;
    rejected([&] { water::extractControls(pending, publish); });
    require(volumes == 4);

    using namespace mcvr::query;
    for (bool firstPerson : {false, true}) {
        require(queryIncludes(queryWorld, queryDirect, firstPerson));
        require(queryIncludes(queryWorld, queryTransport, firstPerson));
        require(queryIncludes(queryParticle, queryDirect, firstPerson));
        require(queryIncludes(queryParticle, queryTransport, firstPerson));
        require(queryIncludes(querySelf, queryDirect, firstPerson) == !firstPerson);
        require(queryIncludes(querySelf, queryTransport, firstPerson));
        require(queryIncludes(queryReceiveOnly, queryDirect, firstPerson));
        require(!queryIncludes(queryReceiveOnly, queryTransport, firstPerson));
        require(!queryIncludes(queryOverlay, queryDirect, firstPerson));
        require(queryIncludes(queryOverlay, queryPriority, firstPerson));
        require(queryIncludes(queryOverlay, queryTransport, firstPerson));
        require(!queryIncludes(queryWorld, queryPriority, firstPerson));
        require((queryMask(queryTransport, firstPerson) & 128u) == 0u);
        // A camera-launched SHARC path must not start inside the hidden local head.
        require(((cacheUpdateMask(queryDirect, firstPerson) & querySelf) != 0u) == !firstPerson);
        require((cacheUpdateMask(queryDirect, firstPerson) & queryOverlay) == 0u);
        require((cacheUpdateMask(queryTransport, firstPerson) & querySelf) != 0u);
        for (auto purpose : {queryDirect, queryTransport}) {
            require((cacheUpdateMask(purpose, firstPerson) & queryWorld) != 0u);
            require((cacheUpdateMask(purpose, firstPerson) & queryReceiveOnly) == 0u);
        }
    }
    uint purpose = queryDirect;
    for (unsigned step = 0; step < 64; ++step) purpose = advanceQuery(purpose, 2);
    require(purpose == queryDirect);
    purpose = advanceQuery(purpose, 1);
    require(advanceQuery(purpose, 2) == queryTransport);
    require(advanceQuery(advanceQuery(queryDirect, 0), 2) == queryTransport);
    require((cacheUpdateMask(advanceQuery(queryDirect, 2), true) & querySelf) == 0u);
    require((cacheUpdateMask(advanceQuery(queryDirect, 0), true) & querySelf) != 0u);

    // Same producer helper used by Entity: source mesh -> local convex planes.
    const std::array<glm::vec3, 8> positions{
        {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}};
    const std::array<uint32_t, 36> indices{
        {0, 1, 2, 2, 3, 0, 4, 7, 6, 6, 5, 4, 0, 4, 5, 5, 1, 0, 3, 2, 6, 6, 7, 3, 0, 3, 7, 7, 4, 0, 1, 5, 6, 6, 2, 1}};
    auto planes = mcvr::water::clipPlanes(positions, indices);
    require(planes.size() == 6);
    // Minecraft box faces duplicate corner vertices; normalOffset may displace
    // each face by a few float units. Use the real producer helper, not an AABB.
    std::vector<glm::vec3> faceVertices;
    std::vector<uint32_t> faceIndices;
    for (auto index : indices) {
        faceIndices.push_back(static_cast<uint32_t>(faceVertices.size()));
        faceVertices.push_back(positions[index]);
    }
    require(mcvr::water::clipPlanes(faceVertices, faceIndices).size() == 6);

    require(mcvr::water::contains(planes, {0, 0, 0}));
    require(!mcvr::water::contains(planes, {1.001f, 0, 0}));
    require(!mcvr::water::contains(planes, {0, 2, 0}));
    // Vertex extents emitted by the real BoatModel/ChestBoatModel adapter regression.
    // The old depth slab [0.375,0.5625] misses the source floating equilibrium.
    auto boat = positions;
    for (auto &p : boat) {
        p.x *= .875f;
        p.z *= .5f;
        p.y = p.y < 0 ? .1875f : .5625f;
    }
    auto interior = mcvr::water::clipPlanes(boat, indices);
    require(mcvr::water::contains(interior, {0, .65f * .5625f, 0}));
    require(!mcvr::water::contains(interior, {0, .1f, 0}));
    require(!mcvr::water::contains(interior, {2, .365625f, 0}));
    rejected([&] { mcvr::water::clipPlanes(positions, std::span(indices).first(33)); });
    rejected([&] { mcvr::water::clipPlanes(positions, std::span(indices).first(6)); });
    auto invalid = positions;
    invalid[0].x = std::numeric_limits<float>::quiet_NaN();
    rejected([&] { mcvr::water::clipPlanes(invalid, indices); });
    for (float scale : {-2.0f, 1.0f, 3.0f}) {
        auto transform = glm::translate(glm::mat4(1), glm::vec3(20, 4, -8));
        transform = glm::rotate(transform, 0.7f, glm::normalize(glm::vec3(1, 2, 3)));
        transform = glm::scale(transform, glm::vec3(scale, 1, 2));
        std::vector<glm::vec4> records;
        mcvr::water::appendVolume(records, planes, transform);
        require(std::bit_cast<uint32_t>(records[0].x) == 1);
        require(std::bit_cast<uint32_t>(records[1].x) == 6);
        glm::mat4 inverse(records[2], records[3], records[4], records[5]);
        auto point = inverse * transform * glm::vec4(0, 0, 0, 1);
        require(mcvr::water::contains(planes, glm::vec3(point)));
        mcvr::water::appendVolume(records, planes, transform);
        require(std::bit_cast<uint32_t>(records[0].x) == 2);
    }
    rejected([&] {
        std::vector<glm::vec4> out;
        mcvr::water::appendVolume(out, planes, glm::mat4(0));
    });
    // Convex and sparse occupied-cell records share a buffer. A partial last
    // row must still leave the next record at the shader's expected offset.
    std::vector<glm::vec4> mixed;
    mcvr::water::appendVolume(mixed, planes, glm::mat4(1));
    const auto firstVoxel = mixed.size();
    auto localToScene = glm::translate(glm::dmat4(1), glm::dvec3(-7, 4, 3));
    localToScene = glm::rotate(localToScene, 0.7, glm::dvec3(0, 1, 0));
    const std::array<uint32_t, 5> occupancy{1u, 0u, 0x80000000u, 0u, 1u};
    mcvr::water::appendVoxelVolume(mixed, {5, 5, 6}, occupancy, localToScene);
    require(std::bit_cast<uint32_t>(mixed.front().x) == 2u);
    require(std::bit_cast<uint32_t>(mixed[firstVoxel].x) == 0x80000002u);
    require(std::bit_cast<uint32_t>(mixed[firstVoxel + 5].z) == 0x80000000u);
    require(std::bit_cast<uint32_t>(mixed[firstVoxel + 6].x) == 1u);
    require(std::bit_cast<uint32_t>(mixed[firstVoxel + 6].y) == 0u);
    const glm::mat4 voxelInverse(mixed[firstVoxel + 1], mixed[firstVoxel + 2], mixed[firstVoxel + 3],
                                 mixed[firstVoxel + 4]);
    require(glm::length(voxelInverse * glm::mat4(localToScene) * glm::vec4(0.5, 0.5, 0.5, 1) -
                        glm::vec4(0.5, 0.5, 0.5, 1)) < 1e-5f);
    mcvr::water::appendVolume(mixed, planes, glm::mat4(1));
    require(std::bit_cast<uint32_t>(mixed[firstVoxel + 7].x) == planes.size());
    std::cout
        << "Query channels, 64 refractions, irreversible transport, source convex water exclusion, transforms and invalid masks passed\n";
}
