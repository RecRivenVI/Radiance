#include "core/render/hit_groups.hpp"

#include <stdexcept>
#include <string>
#include <unordered_map>
#include <thread>

using namespace mcvr::hitgroups;

namespace {
void require(bool value, const char *what) {
    if (!value) throw std::runtime_error(what);
}
} // namespace

int main() {
    require(builtinNames.size() == 12, "built-in program palette has exactly twelve canonical groups");
    require(canonicalize("priority_outline_dark_blue") == "priority_outline", "outline alias");
    require(canonicalize("text_intensity_see_through") == "text", "text alias");
    require(canonicalize("text_background_see_through") == "text_background", "background alias");
    require(canonicalize("lightning") == "transparent_only" && canonicalize("beacon_beam") == "transparent_only",
            "transparent aliases");
    require(canonicalize("custom:layer") == "custom:layer", "unknown external names remain intact");
    for (auto alias : {"text_intensity", "text_see_through", "text_intensity_see_through", "text_polygon_offset",
                       "text_intensity_polygon_offset"})
        require(canonicalize(alias) == "text", "every text alias retains the text shader");
    for (auto alias :
         {"lightning", "beacon_beam", "entity_translucent_emissive", "energy_swirl", "dragon_rays", "crumbling"})
        require(canonicalize(alias) == "transparent_only", "every blend mode retains its transparent shader");
    Registry registry;
    require(registry.size() == 1 && registry.name(shadow) == "shadow", "shadow is id 0");
    require(registry.intern("shadow") == shadow, "shadow name maps to the shadow id");
    const Id block = registry.intern("block");
    const Id outline = registry.intern(std::string("priority_outline_red"));
    require(block != shadow && outline != block, "distinct names get distinct ids");
    require(registry.intern(std::string_view("block")) == block, "ids are stable");
    require(registry.size() == 3 && registry.name(outline) == "priority_outline_red", "append-only table");
    require(registry.builtinPairOffset(shadow) == 0, "shadow pair remains zero");
    for (const auto name : {"default", "custom:block", "end_portal", "text_intensity", "lightning",
                            "priority_outline_dark_green", "crumbling", "world_layers"})
        require(builtinPairOffset(name) == registry.builtinPairOffset(registry.intern(name)),
                "transient names and persistent ids select the same pair");
    require(registry.builtinPairOffset(block) == 2 * builtinIndex("default"), "unknown product name uses default pair");
    require(registry.builtinPairOffset(outline) == 2 * builtinIndex("priority_outline"),
            "interned alias has precomputed pair");
    Registry concurrent;
    const auto textId = concurrent.intern("text_intensity");
    std::array<std::atomic<Id>, 4096> published;
    for (auto &id : published) id.store(UINT32_MAX);
    std::thread producer([&] {
        for (size_t i = 0; i < published.size(); ++i)
            published[i].store(concurrent.intern("external-" + std::to_string(i)), std::memory_order_release);
    });
    for (auto &id : published) {
        Id value;
        while ((value = id.load(std::memory_order_acquire)) == UINT32_MAX)
            require(concurrent.builtinPairOffset(textId) == 2 * builtinIndex("text"),
                    "lookup remains valid during registry growth");
        require(concurrent.builtinPairOffset(value) == 2 * builtinIndex("default"),
                "newly published id is visible without locking");
    }
    producer.join();
    bool unknownPair = false;
    try {
        (void)registry.builtinPairOffset(1000);
    } catch (const std::out_of_range &) { unknownPair = true; }
    require(unknownPair, "unpublished pair ids fail closed");

    Palette builtin;
    require(builtin.names().size() == 12, "fixed builtin palette");
    require(builtin.index("lightning") == builtinIndex("transparent_only"), "canonical pair index");
    require(builtin.index("foreign:layer") == builtinIndex("default"), "unknown builtin fallback");
    Palette external;
    external.add("lightning");
    external.add("foreign:layer");
    const auto exact = external.index("lightning");
    require(exact != external.index("transparent_only"), "external exact alias has independent class");
    require(external.index("foreign:layer") != external.index("default"), "external custom class");
    external.add("lightning");
    require(external.names().size() == 14, "classes deduplicate");
    const std::unordered_map<std::string, uint32_t> mapping{
        {"shadow", 8}, {"default", 3}, {"transparent_only", 6}, {"lightning", 7}};
    const auto records = external.records(mapping, 3, 8);
    require(records.size() == 28, "two records per class");
    for (size_t i = 0; i < external.names().size(); ++i) require(records[i * 2] == 8, "every class starts with shadow");
    require(records[exact * 2 + 1] == 7 && records[external.index("transparent_only") * 2 + 1] == 6,
            "exact and canonical programs remain distinct");
    require(records[external.index("foreign:layer") * 2 + 1] == 3, "pass fallback is independent of class id");
    bool unknown = false;
    try {
        (void)registry.name(1000);
    } catch (const std::out_of_range &) { unknown = true; }
    require(unknown, "unknown ids are rejected");

    Registry bounded;
    bool overflow = false;
    try {
        for (size_t i = 0; i <= Registry::limit; ++i) bounded.intern("name-" + std::to_string(i));
    } catch (const std::length_error &) { overflow = true; }
    require(overflow && bounded.size() == Registry::limit, "registry growth is bounded");
    return 0;
}
