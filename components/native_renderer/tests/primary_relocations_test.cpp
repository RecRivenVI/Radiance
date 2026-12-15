#include "core/render/primary_relocations.hpp"

#include <iostream>
#include <limits>

namespace {
void require(bool value) {
    if (!value) throw std::runtime_error("Primary relocation ABI regression");
}
} // namespace
int main() {
    try {
        std::array<int64_t, 10> words{4, -30000000, -64, 30000000, INT64_MAX, 2, -16, 32, 0, 7};
        auto rows = mcvr::decodePrimaryRelocations(std::span(words));
        require(rows.size() == 2 && rows[0].index == 4 && rows[1].index == 2);
        require(rows[0].generation == INT64_MAX && rows[0].origin[0] == -30000000 && rows[0].origin[1] == -64);
        bool rejected = false;
        try {
            mcvr::decodePrimaryRelocations(std::span(words).first(9));
        } catch (const std::invalid_argument &) { rejected = true; }
        require(rejected);
        words[6] = int64_t(INT32_MAX) + 1;
        rejected = false;
        try {
            mcvr::decodePrimaryRelocations(std::span(words));
        } catch (const std::out_of_range &) { rejected = true; }
        require(rejected);
        words[6] = 0;
        words[9] = -1;
        rejected = false;
        try {
            mcvr::decodePrimaryRelocations(std::span(words));
        } catch (const std::invalid_argument &) { rejected = true; }
        require(rejected);
        std::span<const int64_t> empty;
        require(mcvr::decodePrimaryRelocations(empty).empty());
        std::cout << "Signed origins, generations, complete records and validation before publication passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
