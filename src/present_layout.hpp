#pragma once

#include "compositor.hpp"
#include "display_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace sgl {

// How the game's render surface is arranged on the presented canvas before the canvas is fitted to the output.
// Uniform: the canvas is the render surface (every view without a ui scale).
// Fill: the render surface is stretched over the canvas (full-screen views without the sidebar).
// ScaledSidebar: the game view stays 1:1 and the sidebar is enlarged by the ui scale, anchored to the canvas's
// right edge; only the sidebar's top render_height / ui_scale rows fit, which covers its controls. Game windows
// (dialogs, notifications) inside the view are enlarged in place, up to the ui scale; a popup reaching from the view
// into the sidebar (a sidebar dropdown) may grow over the sidebar too.
// Menu: a classic menu's logical screen is fitted to the canvas, as it is without a ui scale.
enum class PresentView { Uniform, Fill, ScaledSidebar, Menu };

constexpr std::size_t max_present_windows = 8;
// ScaledSidebar: the top bar, the view and the sidebar, then the windows.
constexpr std::size_t top_bar_present_region = 0;
constexpr std::size_t view_present_region = 1;
constexpr std::size_t sidebar_present_region = 2;
constexpr std::size_t fixed_present_regions = 3;
constexpr std::size_t max_present_regions = fixed_present_regions + max_present_windows;

// What one presented frame shows: the view, the logical screen of a menu and, for ScaledSidebar, the visible game
// windows as render-surface rectangles in drawing order.
struct PresentFrame {
    PresentView view = PresentView::Uniform;
    DisplaySize logical{};
    std::array<RECT, max_present_windows> windows{};
    std::size_t window_count = 0;
};

struct PresentRegion {
    Rect source;       // render pixels
    Rect destination;  // canvas pixels
    bool scaled() const noexcept {
        return destination.right - destination.left != source.right - source.left ||
            destination.bottom - destination.top != source.bottom - source.top;
    }
};

struct PresentLayout {
    DisplaySize render{};
    DisplaySize canvas{};
    std::array<PresentRegion, max_present_regions> regions{};
    std::size_t count = 0;

    static bool create(const PresentFrame& frame, DisplaySize render, unsigned ui_scale,
        PresentLayout& result) noexcept {
        if (!render.width || !render.height) return false;
        const DisplaySize display = display_size_for_game(render, ui_scale);
        const unsigned scale = display.width ? effective_ui_scale(display, ui_scale) : ui_scale_unit;
        const auto w = static_cast<float>(render.width);
        const auto h = static_cast<float>(render.height);
        PresentLayout layout;
        layout.render = render;
        if (frame.view == PresentView::Uniform || scale == ui_scale_unit) {
            layout.canvas = render;
            layout.regions[0] = {{0, 0, w, h}, {0, 0, w, h}};
            layout.count = 1;
        } else if (frame.view == PresentView::Fill) {
            layout.canvas = display;
            layout.regions[0] = {{0, 0, w, h},
                {0, 0, static_cast<float>(display.width), static_cast<float>(display.height)}};
            layout.count = 1;
        } else if (frame.view == PresentView::Menu) {
            if (!frame.logical.width || !frame.logical.height) return false;
            layout.canvas = display;
            layout.regions[0] = {fit(frame.logical, render), fit(frame.logical, display)};
            layout.count = 1;
        } else {
            // The game lays out its top bar 1/scale as wide as the view (game_resolution), so that it fills the
            // view's width when enlarged; the view below it moves down by the top bar's growth.
            layout.canvas = display;
            const auto view_width = w - sidebar_width;
            const auto bar = static_cast<float>(top_bar_height);
            const auto shift = static_cast<float>(ui_scale_growth(top_bar_height, scale));
            const auto canvas_width = static_cast<float>(display.width);
            const auto canvas_height = static_cast<float>(display.height);
            const auto bar_content = static_cast<float>(divide_by_ui_scale(render.width - sidebar_width, scale));
            layout.regions[top_bar_present_region] = {{0, 0, bar_content, bar}, {0, 0, view_width, bar + shift}};
            layout.regions[view_present_region] = {{0, bar, view_width, h}, {0, bar + shift, view_width, h + shift}};
            layout.regions[sidebar_present_region] = {{view_width, 0, w, canvas_height / ui_scale_factor(scale)},
                {view_width, 0, canvas_width, canvas_height}};
            layout.count = fixed_present_regions;
            const RECT view_area{0, static_cast<LONG>(bar + shift), static_cast<LONG>(view_width),
                static_cast<LONG>(canvas_height)};
            const RECT canvas_area{0, view_area.top, static_cast<LONG>(display.width), view_area.bottom};
            for (std::size_t index = 0; index < frame.window_count && index < max_present_windows; ++index) {
                const RECT& window = frame.windows[index];
                PresentRegion region;
                if (!enlarge({window.left, window.top + static_cast<LONG>(shift), window.right,
                    window.bottom + static_cast<LONG>(shift)}, window.right > view_area.right ? canvas_area : view_area,
                    ui_scale_factor(scale), region)) continue;
                region.source.top -= shift;
                region.source.bottom -= shift;
                layout.regions[layout.count++] = region;
            }
        }
        result = layout;
        return true;
    }

    bool identity() const noexcept {
        return count == 1 && canvas.width == render.width && canvas.height == render.height &&
            regions[0].source.left == 0 && regions[0].source.top == 0 && !regions[0].scaled();
    }

    // Render point to canvas point through the topmost region that shows it; false when none does.
    bool to_canvas(float x, float y, float& canvas_x, float& canvas_y) const noexcept {
        for (std::size_t index = count; index-- > 0;) {
            const auto& region = regions[index];
            if (x < region.source.left || x >= region.source.right ||
                y < region.source.top || y >= region.source.bottom) continue;
            canvas_x = map(x, region.source.left, region.source.right, region.destination.left, region.destination.right);
            canvas_y = map(y, region.source.top, region.source.bottom, region.destination.top, region.destination.bottom);
            return true;
        }
        return false;
    }

    // Canvas point to render point through the topmost region drawn there. Points outside the canvas are clamped to
    // its edge so that drags and releases keep a position. Returns whether the point was inside a drawn region.
    bool to_render(float canvas_x, float canvas_y, float& x, float& y) const noexcept {
        if (!count || !std::isfinite(canvas_x) || !std::isfinite(canvas_y)) return false;
        const bool inside_canvas = canvas_x >= 0 && canvas_y >= 0 &&
            canvas_x < static_cast<float>(canvas.width) && canvas_y < static_cast<float>(canvas.height);
        const float cx = std::clamp(canvas_x, 0.0f, std::nextafter(static_cast<float>(canvas.width), 0.0f));
        const float cy = std::clamp(canvas_y, 0.0f, std::nextafter(static_cast<float>(canvas.height), 0.0f));
        const PresentRegion* region = nullptr;
        for (std::size_t index = count; index-- > 0 && !region;) {
            const auto& candidate = regions[index];
            if (cx >= candidate.destination.left && cx < candidate.destination.right &&
                cy >= candidate.destination.top && cy < candidate.destination.bottom) region = &candidate;
        }
        // Outside every region (the bars beside a menu): the nearest point of the first region, for drags.
        const bool inside = inside_canvas && region;
        if (!region) region = &regions[0];
        const float rx = std::clamp(cx, region->destination.left, region->destination.right);
        const float ry = std::clamp(cy, region->destination.top, region->destination.bottom);
        x = (std::min)(map(rx, region->destination.left, region->destination.right, region->source.left,
            region->source.right), std::nextafter(region->source.right, region->source.left));
        y = (std::min)(map(ry, region->destination.top, region->destination.bottom, region->source.top,
            region->source.bottom), std::nextafter(region->source.bottom, region->source.top));
        return inside;
    }

private:
    static float map(float value, float from_begin, float from_end, float to_begin, float to_end) noexcept {
        return to_begin + (value - from_begin) * (to_end - to_begin) / (from_end - from_begin);
    }

    // The largest centered copy of a logical screen that fits a surface, as ScreenTransform places it.
    static Rect fit(DisplaySize logical, DisplaySize surface) noexcept {
        const double scale = (std::min)(static_cast<double>(surface.width) / logical.width,
            static_cast<double>(surface.height) / logical.height);
        const double width = logical.width * scale, height = logical.height * scale;
        const double left = (surface.width - width) / 2.0, top = (surface.height - height) / 2.0;
        return {static_cast<float>(left), static_cast<float>(top), static_cast<float>(left + width),
            static_cast<float>(top + height)};
    }

    // A window enlarged by up to scale, as far as the area allows, in whole pixels. It stays inside the area and
    // covers its original rectangle, so none of the original remains visible around it.
    static bool enlarge(const RECT& window, const RECT& area, float scale, PresentRegion& region) noexcept {
        const LONG width = window.right - window.left, height = window.bottom - window.top;
        if (width <= 0 || height <= 0 || window.left < area.left || window.top < area.top ||
            window.right > area.right || window.bottom > area.bottom) return false;
        const double factor = (std::max)(1.0, (std::min)({static_cast<double>(scale),
            static_cast<double>(area.right - area.left) / width, static_cast<double>(area.bottom - area.top) / height}));
        const auto scaled_width = (std::min<LONG>)(area.right - area.left, std::lround(width * factor));
        const auto scaled_height = (std::min<LONG>)(area.bottom - area.top, std::lround(height * factor));
        const auto place = [](LONG begin, LONG size, LONG scaled, LONG area_begin, LONG area_end) {
            const LONG centered = begin + (size - scaled) / 2;
            return std::clamp(centered, (std::max)(area_begin, begin + size - scaled), (std::min)(begin, area_end - scaled));
        };
        const LONG left = place(window.left, width, scaled_width, area.left, area.right);
        const LONG top = place(window.top, height, scaled_height, area.top, area.bottom);
        region = {{static_cast<float>(window.left), static_cast<float>(window.top), static_cast<float>(window.right),
            static_cast<float>(window.bottom)}, {static_cast<float>(left), static_cast<float>(top),
            static_cast<float>(left + scaled_width), static_cast<float>(top + scaled_height)}};
        return true;
    }
};

}
