#include "core/render/scene_spaces.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <cassert>
#include <limits>
#include <stdexcept>

#undef assert
#define assert(condition)                                                                                              \
    do {                                                                                                               \
        if (!(condition)) throw std::runtime_error(#condition);                                                        \
    } while (false)

int main() {
    mcvr::scene::Spaces spaces;
    mcvr::scene::SpacePose parent, child;
    parent.matrix = glm::translate(glm::dmat4(1), glm::dvec3(30000000.125, 100, -30000000.375));
    child.matrix = glm::translate(glm::dmat4(1), glm::dvec3(.0625, 2, .125));
    spaces.put(1, 0, parent);
    spaces.put(2, 1, child);
    auto first = spaces.at(2);
    assert(first.matrix[3].x == 30000000.1875);
    assert(first.matrix[3].z == -30000000.25);
    spaces.put(3, 0, child);
    auto independentVersion = spaces.version(3);
    auto childVersion = spaces.version(2);
    auto revision = spaces.revision();
    spaces.put(1, 0, parent);
    assert(spaces.revision() == revision);
    parent.matrix = glm::rotate(parent.matrix, .6, glm::dvec3(0, 1, 0));
    parent.normal = glm::mat3(parent.matrix);
    spaces.put(1, 0, parent);
    auto moved = spaces.at(2);
    assert(spaces.version(2) != childVersion);
    assert(spaces.version(3) == independentVersion);
    assert(moved.matrix == parent.matrix * child.matrix);
    assert(first.matrix != moved.matrix); // An already captured frame is immutable by value.
    auto saved = spaces.at(2);
    mcvr::scene::SpacePose::SectionColour gradient{{0, -1.f / 30, 0, 100.f / 30}, {.172f, .156f, .218f, 1}};
    spaces.sectionColour(1, gradient);
    assert(spaces.at(2).sectionColour == gradient);
    auto colourVersion = spaces.version(2);
    spaces.sectionColour(1, gradient);
    assert(spaces.version(2) == colourVersion);
    auto localPlane = glm::transpose(spaces.at(2).matrix) * glm::dvec4(gradient.plane);
    auto localPoint = glm::dvec4(0, -10, 0, 1);
    assert(std::abs(glm::dot(localPlane, localPoint) -
                    glm::dot(glm::dvec4(gradient.plane), spaces.at(2).matrix * localPoint)) < 1e-8);
    assert(std::abs(glm::dot(glm::dvec4(gradient.plane), glm::dvec4(0, 85, 0, 1)) - .5) < 1e-6);
    spaces.sectionColour(1, {});
    assert(spaces.at(2).sectionColour.target.w == 0);
    parent.matrix[3].x += .125;
    spaces.put(1, 0, parent);
    assert(saved.matrix != spaces.at(2).matrix);
    moved = spaces.at(2);
    bool rejected = false;
    try {
        spaces.put(1, 2, parent);
    } catch (const std::invalid_argument &) { rejected = true; }
    assert(rejected && spaces.at(2).matrix == moved.matrix);
    rejected = false;
    try {
        spaces.remove(1);
    } catch (const std::logic_error &) { rejected = true; }
    assert(rejected);
    child.matrix[0][0] = std::numeric_limits<double>::quiet_NaN();
    rejected = false;
    try {
        spaces.put(2, 1, child);
    } catch (const std::invalid_argument &) { rejected = true; }
    assert(rejected && spaces.at(2).matrix == moved.matrix);
    spaces.remove(2);
    assert(!spaces.contains(2) && spaces.at(2).matrix == moved.matrix);
    spaces.remove(1);
    spaces.remove(3);
    assert(spaces.size() == 0 && spaces.at(0).matrix == glm::dmat4(1));
    spaces.beginFrame();
    rejected = false;
    try {
        spaces.at(2);
    } catch (const std::out_of_range &) { rejected = true; }
    assert(rejected);
    spaces.clear();
}
