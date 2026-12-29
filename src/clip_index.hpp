#pragma once

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgl {

// Finds the clip rectangles a draw touches. The Hanse map is redrawn through several hundred rectangles, and most of
// its thousands of draws touch one or two of them, so the rectangles are listed by the bands of rows they reach into.
class ClipIndex {
public:
    // The rectangles must not be empty or start above row 0.
    void build(const std::vector<RECT>& rectangles) {
        for (auto& band : bands_) band.clear();
        for (std::size_t entry = 0; entry < rectangles.size(); ++entry) {
            const std::size_t last = band_of(rectangles[entry].bottom - 1);
            if (last >= bands_.size()) bands_.resize(last + 1);
            for (std::size_t band = band_of(rectangles[entry].top); band <= last; ++band)
                bands_[band].push_back(static_cast<std::uint32_t>(entry));
        }
    }

    // Lists the rectangles overlapping within in their original order. rectangles is the list given to build.
    void find(const std::vector<RECT>& rectangles, const RECT& within, std::vector<std::uint32_t>& found) const {
        found.clear();
        if (within.left >= within.right || within.top >= within.bottom || within.bottom <= 0 || bands_.empty()) return;
        const std::size_t first = band_of(std::max(within.top, 0L));
        const std::size_t last = std::min(band_of(within.bottom - 1), bands_.size() - 1);
        for (std::size_t band = first; band <= last; ++band) {
            for (const std::uint32_t entry : bands_[band]) {
                const RECT& region = rectangles[entry];
                if (region.left >= within.right || region.right <= within.left ||
                    region.top >= within.bottom || region.bottom <= within.top) continue;
                // A rectangle in several bands counts in the first one searched.
                if (band == std::max(first, band_of(region.top))) found.push_back(entry);
            }
        }
        if (last > first) std::sort(found.begin(), found.end());
    }

private:
    static constexpr LONG band_height = 32;
    static std::size_t band_of(LONG row) { return static_cast<std::size_t>(row / band_height); }
    std::vector<std::vector<std::uint32_t>> bands_;
};

}
