#pragma once

#include "compositor.hpp"
#include "display_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace sgl {

// How the game's render surface is arranged on the presented canvas before the canvas is fitted to the output.
// Uniform: the canvas is the render surface (menus, and every view without a ui scale).
// Fill: the render surface is stretched over the canvas (full-screen views without the sidebar).
// ScaledSidebar: the game view stays 1:1 and the sidebar is enlarged by the ui scale, anchored to the canvas's
// right edge; only the sidebar's top render_height / ui_scale rows fit, which covers its controls.
enum class PresentView { Uniform, Fill, ScaledSidebar };

struct PresentRegion {
    Rect source;       // render pixels
    Rect destination;  // canvas pixels
};

struct PresentLayout {
    DisplaySize render{};
    DisplaySize canvas{};
    std::array<PresentRegion, 2> regions{};
    std::size_t count = 0;

    static bool create(PresentView view, DisplaySize render, unsigned ui_scale, PresentLayout& result) noexcept {
        if (!render.width || !render.height) return false;
        const DisplaySize display = display_size_for_game(render, ui_scale);
        const unsigned scale = display.width ? effective_ui_scale(display, ui_scale) : 1;
        const auto w = static_cast<float>(render.width);
        const auto h = static_cast<float>(render.height);
        PresentLayout layout;
        layout.render = render;
        if (view == PresentView::Uniform || scale == 1) {
            layout.canvas = render;
            layout.regions[0] = {{0, 0, w, h}, {0, 0, w, h}};
            layout.count = 1;
        } else if (view == PresentView::Fill) {
            layout.canvas = display;
            layout.regions[0] = {{0, 0, w, h}, {0, 0, static_cast<float>(display.width), h}};
            layout.count = 1;
        } else {
            layout.canvas = display;
            const auto view_width = w - sidebar_width;
            layout.regions[0] = {{0, 0, view_width, h}, {0, 0, view_width, h}};
            layout.regions[1] = {{view_width, 0, w, h / scale},
                {view_width, 0, static_cast<float>(display.width), h}};
            layout.count = 2;
        }
        result = layout;
        return true;
    }

    bool identity() const noexcept {
        return count == 1 && canvas.width == render.width && canvas.height == render.height;
    }

    // Render point to canvas point; false when no region shows it.
    bool to_canvas(float x, float y, float& canvas_x, float& canvas_y) const noexcept {
        for (std::size_t index = 0; index < count; ++index) {
            const auto& region = regions[index];
            if (x < region.source.left || x >= region.source.right ||
                y < region.source.top || y >= region.source.bottom) continue;
            canvas_x = map(x, region.source.left, region.source.right, region.destination.left, region.destination.right);
            canvas_y = map(y, region.source.top, region.source.bottom, region.destination.top, region.destination.bottom);
            return true;
        }
        return false;
    }

    // Canvas point to render point. Points outside the canvas are clamped to its edge so that drags and releases
    // keep a position; the result reports whether the point was inside.
    bool to_render(float canvas_x, float canvas_y, float& x, float& y) const noexcept {
        if (!count || !std::isfinite(canvas_x) || !std::isfinite(canvas_y)) return false;
        const bool inside = canvas_x >= 0 && canvas_y >= 0 &&
            canvas_x < static_cast<float>(canvas.width) && canvas_y < static_cast<float>(canvas.height);
        const float cx = std::clamp(canvas_x, 0.0f, std::nextafter(static_cast<float>(canvas.width), 0.0f));
        const float cy = std::clamp(canvas_y, 0.0f, std::nextafter(static_cast<float>(canvas.height), 0.0f));
        for (std::size_t index = 0; index < count; ++index) {
            const auto& region = regions[index];
            if (cx < region.destination.left || cx >= region.destination.right ||
                cy < region.destination.top || cy >= region.destination.bottom) continue;
            x = std::min(map(cx, region.destination.left, region.destination.right, region.source.left,
                region.source.right), std::nextafter(region.source.right, region.source.left));
            y = std::min(map(cy, region.destination.top, region.destination.bottom, region.source.top,
                region.source.bottom), std::nextafter(region.source.bottom, region.source.top));
            return inside;
        }
        return false;
    }

private:
    static float map(float value, float from_begin, float from_end, float to_begin, float to_end) noexcept {
        return to_begin + (value - from_begin) * (to_end - to_begin) / (from_end - from_begin);
    }
};

}
