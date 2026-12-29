#include "clip_index.hpp"

#include <cstdio>
#include <random>

// Compares the index with a search through the whole list, on rectangles and draws like those of the Hanse map.
int main() {
    std::mt19937 random(1412);
    const auto pick = [&](int low, int high) { return static_cast<LONG>(low + static_cast<int>(random() % static_cast<unsigned>(high - low + 1))); };
    sgl::ClipIndex index;
    std::vector<std::uint32_t> found, expected;
    index.find({}, {0, 0, 100, 100}, found);
    if (!found.empty()) { std::puts("FAILED: an unbuilt index finds nothing"); return 1; }
    for (int list = 0; list < 200; ++list) {
        // Lists of different sizes and heights on one index: nothing of an earlier list may remain.
        std::vector<RECT> rectangles;
        const int height = list % 3 == 0 ? 100 : 1400;
        for (LONG count = pick(0, 700); count > 0; --count) {
            const LONG left = pick(0, 2200), top = pick(0, height);
            rectangles.push_back({left, top, left + pick(1, count % 50 ? 60 : 2000), top + pick(1, count % 50 ? 60 : 1400)});
        }
        index.build(rectangles);
        for (int draw = 0; draw < 500; ++draw) {
            const LONG left = pick(-100, 2300), top = pick(-100, 1500);
            const RECT within{left, top, left + pick(-2, draw % 20 ? 40 : 2500), top + pick(-2, draw % 20 ? 40 : 1600)};
            expected.clear();
            if (within.left < within.right && within.top < within.bottom)
                for (std::size_t entry = 0; entry < rectangles.size(); ++entry) {
                    const RECT& region = rectangles[entry];
                    if (region.left < within.right && region.right > within.left &&
                        region.top < within.bottom && region.bottom > within.top) expected.push_back(static_cast<std::uint32_t>(entry));
                }
            index.find(rectangles, within, found);
            if (found != expected) {
                std::printf("FAILED: list %d draw %d finds %zu instead of %zu rectangles\n", list, draw, found.size(), expected.size());
                return 1;
            }
        }
    }
    std::puts("clip index: ok");
    return 0;
}
