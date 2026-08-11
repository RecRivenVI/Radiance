#include "core/render/instancing.hpp"
#include "core/render/instance_parameters.hpp"

#include <cstdint>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <vector>

static void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    auto engine = std::make_shared<Instancing>(nullptr);

    const int modelId = engine->createModel(1);
    mcvr::scene::InstanceParameters params{};
    constexpr float identityPose[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    constexpr float identityNormal[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    constexpr uint64_t instanceId = 42;
    engine->updateInstance(instanceId, modelId, mcvr::abi::CANONICAL_INSTANCE_VERSION, 0, true, &params, sizeof(params),
                           identityPose, identityNormal, false);

    // Regression check for the former bug: running renderCrumbling immediately while beginFrame
    // remained deferred in stageWorldUpdate cleared crumbling_ before consumption.
    std::vector<std::function<void()>> deferredUpdates;
    deferredUpdates.emplace_back([engine] { engine->beginFrame({0, 64, 0}, 10.0); });

    uint64_t ids[1] = {instanceId};
    int64_t positions[1] = {123456};
    int32_t progress[1] = {6};
    int32_t textures[1] = {77};
    engine->renderCrumbling(ids, positions, progress, textures, 1);
    require(engine->hasCrumbling(instanceId), "Immediate renderCrumbling should record before deferred beginFrame");

    for (auto &fn : deferredUpdates) fn();
    deferredUpdates.clear();
    require(!engine->hasCrumbling(instanceId), "Unstaged renderCrumbling is wiped when deferred beginFrame drains");

    // Fixed staged order: beginFrame -> update -> renderCrumbling all execute FIFO in stageWorldUpdate,
    // even after caller buffers are overwritten/freed before drain.
    deferredUpdates.emplace_back([engine] { engine->beginFrame({0, 64, 0}, 11.0); });
    {
        std::vector<uint64_t> ownedIds = {instanceId};
        std::vector<int64_t> ownedPositions = {123456};
        std::vector<int32_t> ownedProgress = {6};
        std::vector<int32_t> ownedTextures = {88};
        deferredUpdates.emplace_back([engine, inst = std::move(ownedIds), pos = std::move(ownedPositions),
                                      prog = std::move(ownedProgress), tex = std::move(ownedTextures)] {
            engine->renderCrumbling(inst.data(), pos.data(), prog.data(), tex.data(), 1);
        });
    }
    ids[0] = 0;
    positions[0] = 0;
    progress[0] = 0;
    textures[0] = 0;

    for (auto &fn : deferredUpdates) fn();
    deferredUpdates.clear();
    require(engine->hasCrumbling(instanceId),
            "Staged renderCrumbling must survive beginFrame and be visible to consume");

    // Next frame with no crumbling clears cleanly; staged zero-count call is also valid.
    deferredUpdates.emplace_back([engine] { engine->beginFrame({0, 64, 0}, 12.0); });
    deferredUpdates.emplace_back([engine] { engine->renderCrumbling(nullptr, nullptr, nullptr, nullptr, 0); });
    for (auto &fn : deferredUpdates) fn();
    deferredUpdates.clear();
    require(!engine->hasCrumbling(instanceId), "Following frame without crumbling must clear previous crumbling");

    std::cout << "PASS: staged renderCrumbling ordering preserves crumbling across beginFrame\n";
    return 0;
}
