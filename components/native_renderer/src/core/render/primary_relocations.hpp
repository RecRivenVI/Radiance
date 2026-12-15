#pragma once

#include "common/render_abi.hpp"
#include <array>
#include <concepts>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mcvr {
struct PrimaryRelocation {
    int64_t index, generation;
    std::array<int32_t, 3> origin;
};
template <std::signed_integral Word, size_t Extent>
std::vector<PrimaryRelocation> decodePrimaryRelocations(std::span<Word, Extent> words) {
    static_assert(sizeof(Word) == sizeof(int64_t));
    constexpr auto stride = abi::SECTION_RELOCATION_WORDS;
    if (words.size() % stride) throw std::invalid_argument("Incomplete primary relocation record");
    std::vector<PrimaryRelocation> result;
    result.reserve(words.size() / stride);
    for (size_t offset = 0; offset < words.size(); offset += stride) {
        if (words[offset] < 0 || words[offset + 4] < 0)
            throw std::invalid_argument("Negative primary slot or relocation generation");
        for (size_t axis = 1; axis <= 3; ++axis)
            if (!std::in_range<int32_t>(words[offset + axis]))
                throw std::out_of_range("Primary relocation coordinate exceeds int32");
        result.push_back({int64_t(words[offset]),
                          int64_t(words[offset + 4]),
                          {int32_t(words[offset + 1]), int32_t(words[offset + 2]), int32_t(words[offset + 3])}});
    }
    return result;
}
} // namespace mcvr
