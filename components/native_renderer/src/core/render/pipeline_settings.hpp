#pragma once

#include <algorithm>
#include <iterator>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mcvr::world {
struct ModuleEdits {
    size_t index;
    std::vector<std::string> pairs;
};

// Only values consumed directly by the next dispatch or push constants belong here.
// Never reapply unchanged quality/enable keys: their setters can change target dimensions.
inline bool runtimeSetting(std::string_view module, std::string_view key, std::string_view value) {
    if (module == "render_pipeline.module.tone_mapping.name") {
        constexpr std::string_view prefix = "render_pipeline.module.tone_mapping.attribute.";
        if (!key.starts_with(prefix)) return false;
        key.remove_prefix(prefix.size());
        static constexpr std::string_view dynamic[]{"method",
                                                    "middle_grey",
                                                    "exposure_up_speed",
                                                    "exposure_down_speed",
                                                    "log2_luminance_min",
                                                    "log2_luminance_max",
                                                    "histogram_epsilon",
                                                    "low_percent",
                                                    "high_percent",
                                                    "min_exposure",
                                                    "max_exposure",
                                                    "enable_auto_exposure",
                                                    "exposure_metering_mode",
                                                    "center_metering_percent",
                                                    "manual_exposure",
                                                    "exposure_bias",
                                                    "white_point",
                                                    "saturation",
                                                    "clamp_output"};
        return std::ranges::find(dynamic, key) != std::end(dynamic);
    }
    const bool sharpness = module == "render_pipeline.module.fsr_upscaler.name" &&
                           key == "render_pipeline.module.fsr_upscaler.attribute.sharpness";
    const bool preExposure = module == "render_pipeline.module.xess_sr.name" &&
                             key == "render_pipeline.module.xess_sr.attribute.pre_exposure";
    if ((!sharpness && !preExposure) || value.empty()) return false;
    float parsed = 0.f;
    const auto end = value.data() + value.size();
    auto result = std::from_chars(value.data(), end, parsed);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(parsed) && parsed >= 0.f &&
           parsed <= (sharpness ? 1.f : 16.f);
}

using ParameterLists = std::vector<std::vector<std::string>>;

inline std::optional<std::vector<ModuleEdits>>
runtimeEdits(const std::vector<std::string> &modules, const ParameterLists &before, const ParameterLists &after) {
    if (modules.size() != before.size() || modules.size() != after.size()) return {};
    std::vector<ModuleEdits> changes;
    for (size_t i = 0; i < modules.size(); ++i) {
        const auto &old = before[i];
        const auto &next = after[i];
        if (old.size() != next.size() || next.size() % 2 != 0) return {};
        ModuleEdits edit{i, {}};
        for (size_t j = 0; j < next.size(); j += 2) {
            if (next[j] != old[j]) return {};
            if (next[j + 1] == old[j + 1]) continue;
            if (!runtimeSetting(modules[i], next[j], next[j + 1])) return {};
            edit.pairs.push_back(next[j]);
            edit.pairs.push_back(next[j + 1]);
        }
        if (!edit.pairs.empty()) changes.push_back(std::move(edit));
    }
    return changes;
}
} // namespace mcvr::world
