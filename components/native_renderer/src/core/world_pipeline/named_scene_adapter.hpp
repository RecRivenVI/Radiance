#pragma once
#include "core/render/path_tracing_scene.hpp"
#include <map>

class Framework;
namespace mcvr::world {
// External program overrides can subdivide a built-in class. The adapter owns
// those extra acceleration structures, never writes back into its published input,
// and uses the same fixed paired SBT convention as the built-in executor.
class NamedSceneAdapter {
    struct Part {
        uint32_t first, count, group;
        std::shared_ptr<vk::BLAS> model;
    };
    struct Refinement {
        std::weak_ptr<vk::BLAS> source;
        std::vector<Part> parts;
    };
    using Key = std::pair<const vk::BLAS *, std::vector<uint32_t>>;
    std::map<Key, Refinement> refinements_;

  public:
    hitgroups::Palette palette;
    void clear() {
        refinements_.clear();
    }
    std::shared_ptr<const PathTracingScene> prepare(const std::shared_ptr<const PathTracingScene> &source,
                                                    const std::shared_ptr<Framework> &framework,
                                                    const std::shared_ptr<vk::CommandBuffer> &command);
};
} // namespace mcvr::world
