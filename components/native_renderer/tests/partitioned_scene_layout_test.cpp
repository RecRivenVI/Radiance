#include "core/render/partitioned_scene_layout.hpp"
#include <cstring>
#include <stdexcept>
static void require(bool value) {
    if (!value) throw std::runtime_error("Partitioned scene invariant");
}
int main() {
    mcvr::PartitionedSceneLayout layout;
    layout.reserve(10000, 7000);
    const auto cap = layout.staticGeometries;
    for (uint32_t dynamic : {0u, 1u, 30u, 700u}) {
        for (uint32_t i : {0u, 1u, 9999u}) require(layout.geometry(dynamic + i, dynamic, 10000) == i);
        require(layout.geometry(0, dynamic + 1, 10000) == cap);
        require(layout.geometry(dynamic + 10000, dynamic, 10000) == cap + dynamic);
    }
    layout.reserve(10, 1);
    require(layout.staticGeometries == cap && layout.staticInstances == 8192);
    require(layout.instance(150, 100, 7000) == 50);
    require(layout.instance(7102, 100, 7000) == layout.staticInstances + 102);
    require(mcvr::sectionReferenceOrigin({255.999, -0.001, -256.0}) == glm::dvec3(0, -256, -256));
    const glm::dvec3 section(32, 96, -160);
    const auto a = glm::vec3(section - mcvr::sectionReferenceOrigin({1, 100, -20}));
    const auto b = glm::vec3(section - mcvr::sectionReferenceOrigin({255, 110, -1}));
    require(std::memcmp(&a, &b, sizeof(a)) == 0);
    const auto c = glm::vec3(section - mcvr::sectionReferenceOrigin({256, 110, -1}));
    require(c.x == a.x - 256);
    const glm::dvec3 camera(256.25, 64.5, -1.75);
    const auto reference = mcvr::sectionReferenceOrigin(camera);
    const glm::vec3 local(camera - reference), point(section - reference);
    require(glm::length((point - local) - glm::vec3(section - camera)) < 1e-5f);
}
