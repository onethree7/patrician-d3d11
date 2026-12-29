#pragma once

#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgl {

// The shape of a game window: the pixels outside it are those reached from the window rectangle's edge through pixels
// the window drew less than opaquely. A pixel that belonged to the window once stays part of it: translucent draws over
// the window (its veil, soft text) lower the coverage's alpha again, but do not open it.
class WindowShape {
public:
    static constexpr std::uint8_t opaque_alpha = 230;

    // alpha(x, y) is the coverage of a pixel in window coordinates; previous is the window's last shape, if it is
    // still valid. Throws std::bad_alloc.
    template <typename Alpha>
    WindowShape(std::size_t width, std::size_t height, Alpha&& alpha, const WindowShape* previous = nullptr)
        : width_(width), height_(height), sums_((width + 1) * (height + 1), 0) {
        std::vector<std::uint8_t> outside(width * height, 0);
        auto& queue = outside_pixels_;
        const bool narrow = previous && previous->width_ == width && previous->height_ == height;
        const auto seed = [&](std::size_t x, std::size_t y) {
            const std::size_t at = y * width + x;
            if (outside[at] || (narrow && !previous->outside(x, y)) || alpha(x, y) >= opaque_alpha) return;
            outside[at] = 1;
            queue.push_back(static_cast<std::uint32_t>(at));
        };
        if (width && height) {
            for (std::size_t x = 0; x < width; ++x) { seed(x, 0); seed(x, height - 1); }
            for (std::size_t y = 0; y < height; ++y) { seed(0, y); seed(width - 1, y); }
        }
        for (std::size_t next = 0; next < queue.size(); ++next) {
            const std::size_t x = queue[next] % width, y = queue[next] / width;
            if (x > 0) seed(x - 1, y);
            if (x + 1 < width) seed(x + 1, y);
            if (y > 0) seed(x, y - 1);
            if (y + 1 < height) seed(x, y + 1);
        }
        for (std::size_t y = 0; y < height; ++y) {
            std::uint32_t row = 0;
            for (std::size_t x = 0; x < width; ++x) {
                row += outside[y * width + x];
                sums_[(y + 1) * (width + 1) + x + 1] = sums_[y * (width + 1) + x + 1] + row;
            }
        }
    }

    // Whether a new shape narrowed by this one would equal it, without working it out: a narrowed shape holds no other
    // pixels outside, and as long as all of these stay less than opaque, each is still reached through the others.
    template <typename Alpha>
    bool still_holds(std::size_t width, std::size_t height, Alpha&& alpha) const {
        return width == width_ && height == height_ && std::none_of(outside_pixels_.begin(), outside_pixels_.end(),
            [&](std::uint32_t at) { return alpha(at % width, at / width) >= opaque_alpha; });
    }

    bool outside(std::size_t x, std::size_t y) const noexcept { return count(x, y, x + 1, y + 1) != 0; }

    // Whether a rectangle in window coordinates holds a pixel outside the window. Only draws there can change the shape.
    bool reaches_outside(const RECT& rectangle) const noexcept {
        const auto left = static_cast<std::size_t>(std::clamp<LONG>(rectangle.left, 0, static_cast<LONG>(width_)));
        const auto top = static_cast<std::size_t>(std::clamp<LONG>(rectangle.top, 0, static_cast<LONG>(height_)));
        const auto right = static_cast<std::size_t>(std::clamp<LONG>(rectangle.right, 0, static_cast<LONG>(width_)));
        const auto bottom = static_cast<std::size_t>(std::clamp<LONG>(rectangle.bottom, 0, static_cast<LONG>(height_)));
        return left < right && top < bottom && count(left, top, right, bottom) != 0;
    }

private:
    std::uint32_t count(std::size_t left, std::size_t top, std::size_t right, std::size_t bottom) const noexcept {
        const std::size_t stride = width_ + 1;
        return sums_[bottom * stride + right] - sums_[top * stride + right] - sums_[bottom * stride + left] +
            sums_[top * stride + left];
    }

    std::size_t width_, height_;
    std::vector<std::uint32_t> outside_pixels_;
    // Summed-area table of the pixels outside, so that a rectangle is looked up in constant time.
    std::vector<std::uint32_t> sums_;
};

}
