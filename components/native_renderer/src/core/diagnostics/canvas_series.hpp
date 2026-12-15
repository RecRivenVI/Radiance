#pragma once

#include <cstdint>
#include <istream>
#include <string>

namespace mcvr::diagnostics {
// Explicit display audit requests only. Limit the amount of staging and file I/O
// independently of the dimensions or frame count supplied by the probe.
struct CanvasSeries {
    unsigned frames = 0;
    unsigned x = 0, y = 0, width = 0, height = 0;

    static CanvasSeries read(std::istream &input) {
        CanvasSeries roi;
        std::string mode;
        input.width(32);
        if (!(input >> mode) || mode != "canvas-series") return {};
        if (!(input >> roi.frames >> roi.x >> roi.y >> roi.width >> roi.height)) return {};
        if (!roi.frames || roi.frames > 64 || !roi.width || !roi.height ||
            uint64_t(roi.width) * roi.height > 1024 * 1024)
            return {};
        return roi;
    }

    bool fits(unsigned w, unsigned h) const {
        return frames && x < w && y < h && width <= w - x && height <= h - y;
    }
};
} // namespace mcvr::diagnostics
