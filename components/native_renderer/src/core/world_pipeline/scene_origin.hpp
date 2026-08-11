#pragma once

#include <glm/glm.hpp>

#include <optional>

namespace mcvr::world {
inline glm::dvec3 sceneOrigin(glm::dvec3 camera, std::optional<glm::dvec3> previous) {
    constexpr double step = 64.0;
    // Leave slack across grid planes so moving back and forth does not rebuild the TLAS.
    if (previous && !glm::any(glm::greaterThan(glm::abs(camera - *previous), glm::dvec3(1.5 * step)))) return *previous;
    return glm::floor(camera / step) * step;
}
} // namespace mcvr::world
