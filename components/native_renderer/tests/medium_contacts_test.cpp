#include "core/render/medium_contact_publication.hpp"
#include "core/render/medium_contact_mesh.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <chrono>
#include <thread>
#include <stdexcept>
#include <type_traits>

#define REQUIRE(value)                                                                                                 \
    do {                                                                                                               \
        if (!(value)) throw std::runtime_error(#value);                                                                \
    } while (false)
using namespace mcvr::medium;
std::shared_ptr<Mesh> triangle(uint32_t geometry = 0, double z = 0) {
    auto mesh = std::make_shared<Mesh>();
    mesh->primitiveCounts = {1};
    mesh->triangles.push_back({{glm::dvec3(0, 0, z), glm::dvec3(1, 0, z), glm::dvec3(0, 1, z)}, geometry, 0, false});
    mesh->build();
    return mesh;
}

void checkIncrementalDirectory() {
    struct Buffer {
        std::vector<std::byte> bytes;
        uint64_t bufferAddress() const {
            return reinterpret_cast<uintptr_t>(bytes.data());
        }
        size_t size() const {
            return bytes.size();
        }
    };
    using Publication = ContactPublication<Buffer>;
    auto mesh = triangle();
    auto unbounded = std::make_shared<Mesh>();
    unbounded->complete = false;
    Publication directory, full;
    auto upload = [](std::span<const std::byte> bytes) {
        return std::make_shared<Buffer>(Buffer{{bytes.begin(), bytes.end()}});
    };
    auto keep = [](const auto &) {};
    auto phase = [](const char *) {};
    auto patch = [&](std::span<const Filter> rows, const auto &reusable, std::span<const Publication::Range> copies) {
        auto next = reusable ? reusable : std::make_shared<Buffer>();
        auto bytes = std::as_bytes(rows);
        next->bytes.resize(std::max(next->bytes.size(), bytes.size()));
        uint64_t submitted = 0;
        for (const auto &copy : copies) {
            const auto offset = copy.start * sizeof(Filter), size = (copy.end - copy.start) * sizeof(Filter);
            std::memcpy(next->bytes.data() + offset, bytes.data() + offset, size);
            submitted += size;
        }
        return Publication::DirectoryTransfer{next, submitted, 0};
    };
    auto run = [&](uint32_t count, int first, int second, int unknown = -1) {
        auto populate = [&](Publication &p, std::string_view mode) {
            p.begin(true);
            auto add = [&](uint64_t owner, const auto &source, double x, int base) {
                if (base < 0) return;
                const auto pose = glm::translate(glm::dmat4(1), glm::dvec3(x, 0, 0));
                p.scene.add({0, owner, 0}, source, pose, pose, 0, true, uint32_t(base), 1);
            };
            add(1, mesh, 0, first);
            add(2, mesh, 8, second);
            add(3, unbounded, 16, unknown);
            p.publish(count, upload, keep, patch, phase);
            const auto bytes = std::as_bytes(std::span(p.directory));
            REQUIRE(p.directoryBuffer->size() >= bytes.size());
            REQUIRE(std::equal(bytes.begin(), bytes.end(), p.directoryBuffer->bytes.begin()));
        };
        populate(directory, "verify");
        populate(full, "0");
        const auto bytes = std::as_bytes(std::span(directory.directory));
        REQUIRE(full.directory.size() == count);
        REQUIRE(std::equal(bytes.begin(), bytes.end(), full.directoryBuffer->bytes.begin()));
    };
    run(256, 100, 102);
    REQUIRE(directory.directoryRows == 256);
    run(256, 100, 102);
    REQUIRE(directory.directoryRows == 0);
    run(256, 102, 100);
    // Swapping equal proof rows produces no device copy, despite logical source changes.
    REQUIRE(directory.directoryRows == 0);
    REQUIRE(directory.uploadedBytes == 0 && directory.copiedBytes == 0);
    REQUIRE(directory.transportBytes == directory.uploadedBytes);
    run(256, 102, 100, 1);
    REQUIRE(directory.directory[102].flags == MEDIUM_FILTER_UNCERTAIN);
    run(256, 102, 100);
    REQUIRE(directory.directory[102].flags == 0);
    run(12, -1, 10);
    run(8, -1, 4);
    run(32, 30, 4);
    run(32, -1, -1);
    run(32, -1, 8);

    auto staticOwner = std::make_shared<const int>(1);
    size_t calls = 0;
    const auto staticFrame = [&](const auto &owner, uint32_t base, uint64_t key) {
        directory.begin(true);
        full.begin(true);
        for (auto *p : {&directory, &full}) {
            if (owner)
                p->staticSources(owner, base, [&](auto add) {
                    if (p == &directory) ++calls;
                    add({4, key, 0}, mesh, glm::dmat4(1), 0, 1);
                });
            p->publish(128, upload, keep, patch, phase);
        }
        REQUIRE(std::equal(directory.directoryBuffer->bytes.begin(),
                           directory.directoryBuffer->bytes.begin() + 128 * sizeof(Filter),
                           full.directoryBuffer->bytes.begin()));
    };
    staticFrame(staticOwner, 10, 1);
    staticFrame(staticOwner, 10, 1);
    REQUIRE(directory.scene.lifetimeVisits == 0 && directory.directoryRows == 0 && calls == 1);
    staticFrame(staticOwner, 11, 1);
    REQUIRE(directory.scene.lifetimeVisits == 0 && directory.directoryRows == 2 && calls == 1);
    REQUIRE(directory.uploadedBytes == 2 * sizeof(Filter) && directory.copiedBytes == 0);
    staticFrame(std::make_shared<const int>(2), 11, 2);
    REQUIRE(directory.scene.lifetimeVisits == 1 && calls == 2);
    staticFrame(std::shared_ptr<const int>{}, 11, 2);
    REQUIRE(directory.scene.lifetimeVisits == 1 && directory.directory[11].flags == MEDIUM_FILTER_UNCERTAIN);

    {
        Publication pages, reference;
        auto first = std::make_shared<const int>(1), second = std::make_shared<const int>(2);
        size_t populated = 0;
        const auto frame = [&](bool includeFirst, uint32_t base) {
            pages.begin(true);
            reference.begin(true);
            const auto add = [&](const auto &owner, uint32_t offset) {
                const auto pose = glm::translate(glm::dmat4(1), glm::dvec3(*owner * 8, 0, 0));
                pages.staticSources(owner, base + offset, [&](auto remember) {
                    ++populated;
                    remember({4, uint64_t(*owner), 0}, mesh, pose, 0, 1);
                });
                reference.scene.add({4, uint64_t(*owner), 0}, mesh, pose, pose, 0, true, base + offset, 1);
            };
            if (includeFirst) add(first, 0);
            add(second, 2);
            pages.publish(128, upload, keep, patch, phase);
            reference.publish(128, upload, keep, patch, phase);
            REQUIRE(std::memcmp(pages.directory.data(), reference.directory.data(), 128 * sizeof(Filter)) == 0);
        };
        frame(true, 10);
        frame(true, 10);
        REQUIRE(populated == 2);
        second = std::make_shared<const int>(3);
        frame(true, 10);
        REQUIRE(populated == 3);
        frame(true, 11);
        REQUIRE(populated == 3);
        frame(false, 11);
        REQUIRE(pages.directory[11].flags == MEDIUM_FILTER_UNCERTAIN);
        frame(true, 11);
        REQUIRE(populated == 4);
    }

    auto withReceiver = triangle();
    withReceiver->opaqueReceiverHints = {{1u}};
    withReceiver->internal.push_back({0, 0, 0, 0});
    const glm::dmat4 identity(1);
    directory.begin(true);
    directory.scene.add({4, 5, 0}, withReceiver, identity, identity, 0, true, 3, 1);
    directory.scene.add({4, 6, 0}, unbounded, identity, identity, 0, true, 4, 1);
    directory.publish(128, upload, keep, patch, phase);
    const auto &receiver = directory.directory[3];
    REQUIRE(receiver.flags == (MEDIUM_FILTER_OPAQUE_HINT | MEDIUM_FILTER_UNCERTAIN));
    REQUIRE(receiver.primitives != 0);
    std::array<uint32_t, 2> words{};
    std::memcpy(words.data(), reinterpret_cast<const void *>(receiver.primitives), sizeof(words));
    REQUIRE(words[0] == 1u && words[1] == 1u);
}

void checkSharedDirectory() {
    struct Buffer {
        std::vector<std::byte> bytes;
        uint64_t bufferAddress() const {
            return reinterpret_cast<uintptr_t>(bytes.data());
        }
        size_t size() const {
            return bytes.size();
        }
    };
    using Publication = ContactPublication<Buffer>;
    Publication publication(3);
    auto mesh = triangle();
    size_t uploads = 0, allocations = 0;
    std::array<std::shared_ptr<Buffer>, 3> frames;
    std::array<std::vector<std::byte>, 3> recorded;
    auto upload = [](std::span<const std::byte> bytes) {
        return std::make_shared<Buffer>(Buffer{{bytes.begin(), bytes.end()}});
    };
    auto patch = [&](std::span<const Filter> rows, const auto &reusable, std::span<const Publication::Range> copies) {
        ++uploads;
        auto buffer = reusable;
        if (!buffer) {
            ++allocations;
            buffer = std::make_shared<Buffer>();
        }
        auto bytes = std::as_bytes(rows);
        buffer->bytes.resize(std::max(buffer->bytes.size(), bytes.size()));
        uint64_t submitted = 0;
        for (const auto &copy : copies) {
            const auto offset = copy.start * sizeof(Filter), size = (copy.end - copy.start) * sizeof(Filter);
            std::memcpy(buffer->bytes.data() + offset, bytes.data() + offset, size);
            submitted += size;
        }
        return Publication::DirectoryTransfer{buffer, submitted, 0};
    };
    auto keep = [](const auto &) {};
    auto phase = [](const char *) {};
    const auto publish = [&](uint32_t base) {
        publication.begin(true);
        publication.scene.add({0, 1, 0}, mesh, glm::dmat4(1), glm::dmat4(1), 0, true, base, 1);
        publication.publish(128, upload, keep, patch, phase);
    };
    for (size_t frame = 0; frame < 150; ++frame) {
        const auto slot = frame % frames.size();
        frames[slot].reset();
        publish(1 + uint32_t(frame % 100));
        REQUIRE(publication.transportBytes == (frame < 3 ? 128 : 2) * sizeof(Filter));
        if (frame >= 3) REQUIRE(publication.comparedRows < 20);
        for (size_t other = 0; other < frames.size(); ++other)
            if (frames[other]) REQUIRE(frames[other]->bytes == recorded[other]);
        frames[slot] = publication.directoryBuffer;
        recorded[slot] = frames[slot]->bytes;
        const auto uploaded = uploads;
        publish(1 + uint32_t(frame % 100));
        REQUIRE(uploads == uploaded && publication.transportBytes == 0);
        REQUIRE(publication.directoryBuffer == frames[slot]);
    }
    REQUIRE(allocations <= frames.size());
}

void checkRetiredDirectoryIntervals() {
    struct Buffer {
        std::vector<std::byte> bytes;
        uint64_t bufferAddress() const {
            return reinterpret_cast<uintptr_t>(bytes.data());
        }
        size_t size() const {
            return bytes.size();
        }
    };
    using Publication = ContactPublication<Buffer>;
    Publication publication(3);
    auto mesh = triangle();
    constexpr uint32_t count = 32768;
    std::array<std::shared_ptr<Buffer>, 3> frames;
    std::array<std::vector<std::byte>, 3> recorded;
    auto upload = [](std::span<const std::byte> bytes) {
        return std::make_shared<Buffer>(Buffer{{bytes.begin(), bytes.end()}});
    };
    auto patch = [](std::span<const Filter> rows, const auto &reusable, std::span<const Publication::Range> copies) {
        auto result = reusable ? reusable : std::make_shared<Buffer>();
        uint64_t expected = 0, submitted = 0;
        if (reusable) {
            for (size_t row = 0; row < rows.size(); ++row)
                if (std::memcmp(result->bytes.data() + row * sizeof(Filter), &rows[row], sizeof(Filter)))
                    expected += sizeof(Filter);
        } else
            expected = rows.size_bytes();
        result->bytes.resize(rows.size_bytes());
        for (const auto &copy : copies) {
            const auto bytes = (copy.end - copy.start) * sizeof(Filter);
            std::memcpy(result->bytes.data() + copy.start * sizeof(Filter), rows.data() + copy.start, bytes);
            submitted += bytes;
        }
        REQUIRE(submitted == expected);
        REQUIRE(std::memcmp(result->bytes.data(), rows.data(), rows.size_bytes()) == 0);
        return Publication::DirectoryTransfer{result, submitted, 0};
    };
    const std::array<uint32_t, 12> bases{0, 4096, 8192, 0, 6144, 2048, 0, 8192, 4096, 0, 2048, 6144};
    for (size_t frame = 0; frame < bases.size(); ++frame) {
        const auto slot = frame % frames.size();
        frames[slot].reset();
        publication.begin(true);
        publication.scene.add({0, 1, 0}, mesh, glm::dmat4(1), glm::dmat4(1), 0, true, bases[frame], count / 2);
        const auto rows = frame == 4 || frame == 5 || frame == 8 ? count * 2 : count;
        publication.publish(rows, upload, [](const auto &) {}, patch, [](const char *) {});
        REQUIRE(publication.priorRangeViews <= 16);
        if (frame == 3) REQUIRE(publication.uploadedBytes == 0);
        for (size_t other = 0; other < frames.size(); ++other)
            if (frames[other]) REQUIRE(frames[other]->bytes == recorded[other]);
        frames[slot] = publication.directoryBuffer;
        recorded[slot] = frames[slot]->bytes;
    }
}

void checkSparseTransportAndProofLifetime() {
    struct Buffer {
        std::vector<std::byte> bytes;
        uint64_t bufferAddress() const {
            return reinterpret_cast<uintptr_t>(bytes.data());
        }
        size_t size() const {
            return bytes.size();
        }
    };
    using Publication = ContactPublication<Buffer>;
    using Snapshot = std::vector<std::shared_ptr<Buffer>>;
    Publication publication;
    auto mesh = triangle();
    mesh->internal.push_back({0, 0, 0, 0});
    std::shared_ptr<const Snapshot> snapshot, previous;
    size_t snapshotCalls = 0;
    auto upload = [](std::span<const std::byte> bytes) {
        return std::make_shared<Buffer>(Buffer{{bytes.begin(), bytes.end()}});
    };
    auto keep = [&](const auto &owner) {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(owner)>, std::shared_ptr<const Snapshot>>) {
            snapshot = owner;
            ++snapshotCalls;
        }
    };
    auto patch = [](std::span<const Filter> rows, const auto &reusable, std::span<const Publication::Range> copies) {
        auto result = reusable ? reusable : std::make_shared<Buffer>();
        result->bytes.resize(std::max(result->bytes.size(), rows.size_bytes()));
        uint64_t uploaded = 0;
        for (const auto &copy : copies) {
            const auto bytes = (copy.end - copy.start) * sizeof(Filter);
            std::memcpy(result->bytes.data() + copy.start * sizeof(Filter), rows.data() + copy.start, bytes);
            uploaded += bytes;
        }
        return Publication::DirectoryTransfer{result, uploaded, 0};
    };
    const auto frame = [&](int base) {
        publication.begin();
        if (base >= 0) publication.scene.add({0, 1, 0}, mesh, glm::dmat4(1), glm::dmat4(1), 0, true, uint32_t(base), 1);
        snapshotCalls = 0;
        publication.publish(131072, upload, keep, patch, [](const char *) {});
        REQUIRE(snapshotCalls == 1);
        const auto bytes = std::as_bytes(std::span(publication.directory));
        REQUIRE(std::equal(bytes.begin(), bytes.end(), publication.directoryBuffer->bytes.begin()));
    };
    frame(100);
    REQUIRE(snapshot && !snapshot->empty());
    previous = snapshot;
    const std::weak_ptr<Buffer> proof = previous->front();
    frame(100);
    REQUIRE(publication.comparedRows == 0 && publication.uploadedBytes == 0 && snapshot == previous);
    frame(101);
    REQUIRE(publication.comparedRows <= 8 && publication.uploadedBytes == 2 * sizeof(Filter));
    frame(-1);
    REQUIRE(snapshot->empty() && !proof.expired());
    previous.reset();
    REQUIRE(proof.expired());
}

void checkOpaqueReceiverHints() {
    auto medium = triangle();
    std::vector<std::vector<vk::VertexFormat::PBRVertex>> vertices(1);
    vertices[0].resize(3);
    vertices[0][0].pos = {.25f, .25f, .000001f};
    vertices[0][1].pos = {.75f, .25f, .000001f};
    vertices[0][2].pos = {.25f, .75f, .000001f};
    const std::vector<std::vector<uint32_t>> indices{{0, 1, 2}};
    const std::array types{mcvr::abi::GEOMETRY_WORLD_SOLID};
    const std::array flags{0u};
    markOpaqueReceivers(*medium, vertices, indices, std::span<const uint32_t>(types), flags);
    REQUIRE(medium->opaqueReceiverHints.empty());
    for (auto &vertex : vertices[0]) vertex.pos.z = 0;
    markOpaqueReceivers(*medium, vertices, indices, std::span<const uint32_t>(types), flags);
    REQUIRE(medium->opaqueReceiverHints.size() == 1 && medium->opaqueReceiverHints[0][0] == 1u);

    auto section = triangle();
    for (double z : {16.0, 8.0, 16.0 - 1e-6}) {
        auto surface = section->triangles.front();
        surface.primitive = uint32_t(section->triangles.size());
        for (auto &p : surface.points) p.z = z;
        section->triangles.push_back(surface);
    }
    section->primitiveCounts[0] = uint32_t(section->triangles.size());
    section->build();
    markOpaqueReceivers(*section, {}, {}, std::span<const uint32_t>{}, {}, true);
    REQUIRE(section->opaqueReceiverHints.size() == 1 && section->opaqueReceiverHints[0][0] == 3u);
}

int main() {
    checkIncrementalDirectory();
    checkSharedDirectory();
    checkRetiredDirectoryIntervals();
    checkSparseTransportAndProofLifetime();
    checkOpaqueReceiverHints();
    auto a = triangle(), b = triangle();
    REQUIRE(contacts(*a, *b, glm::dmat4(1)).size() == 1);
    REQUIRE(contacts(*a, *triangle(0, .000001), glm::dmat4(1)).empty());
    REQUIRE(contacts(*a, *b, glm::translate(glm::dmat4(1), glm::dvec3(.25, .25, 0))).size() == 1);
    REQUIRE(contacts(*a, *b, glm::translate(glm::dmat4(1), glm::dvec3(1, 0, 0))).empty());
    auto mesh = std::make_shared<Mesh>(*a);
    auto reverse = a->triangles.front();
    std::swap(reverse.points[1], reverse.points[2]);
    reverse.primitive = 1;
    mesh->triangles.push_back(reverse);
    mesh->primitiveCounts = {2};
    mesh->build();
    REQUIRE(contacts(*mesh, *mesh, glm::dmat4(1), true).size() == 2);
    auto diagonal = triangle();
    diagonal->triangles.front().sameMaterialSheet = true;
    diagonal->triangles.front().sheetPair = 7;
    auto opposite = diagonal->triangles.front();
    opposite.points = {glm::dvec3(1, 1, 0), glm::dvec3(1, 0, 0), glm::dvec3(0, 0, 0)};
    diagonal->triangles.push_back(opposite);
    diagonal->build();
    REQUIRE(contacts(*diagonal, *diagonal, glm::dmat4(1), true).empty());
    diagonal->triangles.back().sheetPair = 8;
    REQUIRE(contacts(*diagonal, *diagonal, glm::dmat4(1), true).size() == 2);
    for (auto &t : mesh->triangles) t.sameMaterialSheet = true;
    REQUIRE(contacts(*mesh, *mesh, glm::dmat4(1), true).empty());
    // A different material/geometry cannot disappear as an authored same-material sheet.
    mesh->triangles[1].geometry = 1;
    mesh->primitiveCounts = {1, 2};
    REQUIRE(contacts(*mesh, *mesh, glm::dmat4(1), true).size() == 2);
    const auto parent =
        glm::rotate(glm::translate(glm::dmat4(1), glm::dvec3(-30000000, 90, 30000000)), .67, glm::dvec3(0, 1, 0));
    const auto local = glm::translate(glm::dmat4(1), glm::dvec3(.125, .5, -.125));
    auto relative = relativePose(parent, parent * local);
    REQUIRE(glm::length(glm::dvec3(relative[3]) - glm::dvec3(local[3])) < 1e-8);
    const auto touching = parent * glm::translate(glm::dmat4(1), glm::dvec3(.25, .25, 0));
    REQUIRE(contacts(*a, *b, relativePose(parent, touching), false, poseUncertainty(parent, touching)).size() == 1);
    const auto farGap = parent * glm::translate(glm::dmat4(1), glm::dvec3(.25, .25, .000001));
    REQUIRE(contacts(*a, *b, relativePose(parent, farGap), false, poseUncertainty(parent, farGap)).empty());
    Scene scene;
    auto frame = [&](glm::dmat4 second, bool include = true, uint64_t space = 0, glm::dmat4 first = glm::dmat4(1)) {
        scene.begin();
        scene.add({0, 1, 0}, a, first, glm::dmat4(1), space, false, 0, 1);
        if (include) scene.add({0, 2, 0}, b, second, glm::dmat4(1), space, false, 1, 1);
        scene.finish();
    };
    frame(glm::translate(glm::dmat4(1), glm::dvec3(4, 0, 0)));
    REQUIRE(scene.pairs().empty()); // Independent dynamic glass, no external candidate.
    auto settle = [&](glm::dmat4 pose, uint64_t space = 0) {
        for (int i = 0; i < 200; ++i) {
            frame(pose, true, space, space ? pose : glm::dmat4(1));
            if (!scene.pairs().empty() && scene.pairs().begin()->second.known) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        throw std::runtime_error("Contact worker did not publish");
    };
    settle(glm::dmat4(1));
    REQUIRE(scene.pairs().begin()->second.links.size() == 1);
    frame(glm::dmat4(1));
    REQUIRE(scene.settlingVisits == 0);
    const auto originalB = b;
    b = triangle();
    b->triangles.front().points[2].z = .001;
    b->build();
    frame(glm::dmat4(1));
    REQUIRE(!scene.pairs().begin()->second.known); // Overlapping bounds do not preserve a stale content proof.
    settle(glm::dmat4(1));
    REQUIRE(scene.pairs().begin()->second.links.empty());
    b = originalB;
    settle(glm::dmat4(1));
    frame(glm::translate(glm::dmat4(1), glm::dvec3(0, 0, .001)));
    REQUIRE(scene.pairs().empty()); // Separation invalidates before the next draw.
    settle(glm::dmat4(1));
    frame(glm::dmat4(1), false);
    REQUIRE(scene.pairs().empty()); // Removal invalidates both sides, including pending jobs.
    frame(glm::dmat4(1));
    REQUIRE(scene.settlingVisits == 1);
    frame(glm::dmat4(1), false);
    REQUIRE(scene.pairs().empty() && scene.settlingVisits == 0);
    scene.clear();
    settle(parent, 91);
    const auto revision = scene.pairs().begin()->second.revision;
    frame(glm::translate(glm::dmat4(1), glm::dvec3(500, 0, 0)) * parent, true, 91,
          glm::translate(glm::dmat4(1), glm::dvec3(500, 0, 0)) * parent);
    REQUIRE(scene.pairs().begin()->second.known);
    REQUIRE(scene.pairs().begin()->second.revision == revision); // Parent motion reuses local relationships.
    REQUIRE(scene.publicationChanges().empty());
    scene.clear();
    auto unknown = std::make_shared<Mesh>();
    unknown->complete = false;
    scene.begin();
    scene.add({0, 3, 0}, unknown, glm::dmat4(1), glm::dmat4(1), 0, false, 0, 1);
    scene.finish();
    REQUIRE(scene.unboundedUnknown()); // Not prepared is never proof of no contact.
    REQUIRE(scene.publicationChanges().size() == 1);
    scene.begin();
    scene.finish();
    REQUIRE(!scene.unboundedUnknown());
    REQUIRE(scene.publicationChanges().size() == 1);
    scene.clear();
    REQUIRE(scene.sources().empty());
    scene.begin();
    const auto slot = scene.add({4, 9, 0}, a, parent, parent, 0, true, 3, 1);
    const auto generation = scene.source(slot).generation;
    scene.finish();
    scene.begin();
    REQUIRE(scene.touch(slot, generation, 7));
    scene.finish();
    REQUIRE(scene.source(slot).geometryBase == 7);
    REQUIRE(scene.publicationChanges() == std::set<uint32_t>{slot});
    scene.begin();
    REQUIRE(scene.touch(slot, generation, 7));
    scene.finish();
    REQUIRE(scene.publicationChanges().empty());
    scene.begin();
    scene.finish(); // Missing from the next static snapshot means actual removal.
    scene.begin();
    scene.add({4, 10, 0}, b, parent, parent, 0, true, 11, 1);
    REQUIRE(!scene.touch(slot, generation, 99)); // Reused slots cannot revive an obsolete snapshot.
    scene.finish();
}
