#include "window_shape.hpp"

#include <cstdio>
#include <vector>

namespace {
int failures = 0;
void check(bool condition, const char* what) {
    if (condition) return;
    std::printf("FAILED: %s\n", what);
    ++failures;
}

struct Coverage {
    std::size_t width, height;
    std::vector<std::uint8_t> alpha;
    Coverage(std::size_t w, std::size_t h, std::uint8_t value) : width(w), height(h), alpha(w * h, value) {}
    void fill(std::size_t left, std::size_t top, std::size_t right, std::size_t bottom, std::uint8_t value) {
        for (std::size_t y = top; y < bottom; ++y)
            for (std::size_t x = left; x < right; ++x) alpha[y * width + x] = value;
    }
    sgl::WindowShape shape(const sgl::WindowShape* previous = nullptr) const {
        return {width, height, [this](std::size_t x, std::size_t y) { return alpha[y * width + x]; }, previous};
    }
};
}

int main() {
    // A building picture: opaque but for two columns on the right.
    Coverage picture(40, 30, 255);
    picture.fill(38, 0, 40, 30, 0);
    const auto first = picture.shape();
    check(first.outside(38, 0) && first.outside(39, 29) && !first.outside(37, 0), "transparent columns are outside");
    check(!first.reaches_outside({0, 0, 38, 30}), "a draw over the picture does not reach outside");
    check(first.reaches_outside({0, 10, 39, 11}), "a draw into the transparent column reaches outside");
    check(first.reaches_outside({-50, -50, 500, 500}), "a rectangle beyond the window is limited to it");
    check(!first.reaches_outside({40, 0, 60, 30}) && !first.reaches_outside({10, 10, 10, 20}), "empty parts reach nothing");

    // The veil lowers the coverage up to the transparent columns; the picture stays the window.
    picture.fill(5, 5, 38, 30, 195);
    check(picture.shape().outside(20, 20), "without the previous shape the veil opens the window");
    const auto veiled = picture.shape(&first);
    check(!veiled.outside(20, 20) && !veiled.outside(37, 29) && veiled.outside(38, 0), "the veil does not open the window");

    // Drawing over pixels outside takes them into the window.
    picture.fill(38, 0, 40, 10, 255);
    const auto grown = picture.shape(&veiled);
    check(!grown.outside(38, 5) && grown.outside(38, 10), "opaque draws add to the window");

    // A shape of another size does not count.
    Coverage other(20, 30, 0);
    check(other.shape(&first).outside(10, 10), "a previous shape of another size is ignored");

    // Soft pixels enclosed by opaque ones belong to the window; soft pixels at the edge do not.
    Coverage scroll(30, 30, 255);
    scroll.fill(10, 10, 20, 20, 100);
    scroll.fill(0, 0, 30, 3, 100);
    const auto soft = scroll.shape();
    check(!soft.outside(15, 15) && soft.outside(15, 2) && !soft.outside(15, 3), "only soft pixels at the edge are outside");
    check(!soft.reaches_outside({5, 5, 25, 25}), "enclosed soft pixels are not outside");

    const auto empty = Coverage(0, 0, 0).shape();
    check(!empty.reaches_outside({0, 0, 10, 10}), "an empty window has no pixels");
    if (!failures) std::printf("window_shape: ok\n");
    return failures ? 1 : 0;
}
