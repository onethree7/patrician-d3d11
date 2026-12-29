#pragma once

#include <windows.h>
#include <climits>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>

namespace sgl {

struct DisplaySize { unsigned width, height; };

enum class DisplayMode { Windowed, Borderless };
enum class Upscaler { PresentSharp, Nis };

// A ui scale is a number of quarters: ui_scale_unit (4) is 1x, 6 is 1.5x, ui_scale_max (9) is 2.25x.
constexpr unsigned ui_scale_unit = 4;
constexpr unsigned ui_scale_max = 9;

// The values here are the defaults: a setting missing from high_res.ini has the value of the supplied high_res.ini
// (display_config_test compares the two).
struct DisplayConfig {
    DisplaySize size{};
    DisplayMode mode = DisplayMode::Borderless;
    // [display] max_fps: 0 removes the game's own 50 fps limiter (presentation still waits for vertical blank with
    // vsync=1); 10..1000 holds that frame rate (sgl::pace_frame).
    unsigned max_fps = 0;
    // [display] vsync: 1 waits for vertical blank; 0 presents without waiting and permits tearing when supported by
    // the system.
    bool vsync = false;
    // [display] show_fps: 0 off, 1 frame rate, 2 detailed frame statistics.
    unsigned show_fps = 0;
    Upscaler upscaler = Upscaler::Nis;
    unsigned nis_sharpness = 1;
    // [display] smooth_ships: 1 draws the sea map's ships between game ticks and pixels (ship_glide.hpp); 0 keeps
    // the game's own steps.
    bool smooth_ships = true;
    // [display] ui_scale: 1, 1.25, 1.5, 1.75, 2 or 2.25, in quarters; see effective_ui_scale.
    unsigned ui_scale = ui_scale_unit;
};

// The city and sea views place the game's sidebar at the right edge; its controls occupy the top 600 rows and the
// rest is decorative filler (game_resolution).
constexpr unsigned sidebar_width = 284;
constexpr unsigned sidebar_controls_height = 600;
// The top bar above the city and sea views.
constexpr unsigned top_bar_height = 42;

// [display] ui_scale presents the sidebar and the top bar this many times larger while the game view stays at native
// size. The game surface is then smaller than the display by the sidebar's and the top bar's growth. Only displays
// tall enough for the enlarged sidebar controls, whose game surface stays wider than the original 1280-pixel layout
// (the widened layout of game_resolution), are scaled; any other display keeps scale 1.
constexpr float ui_scale_factor(unsigned ui_scale) noexcept {
    return static_cast<float>(ui_scale) / static_cast<float>(ui_scale_unit);
}

// A length divided by the ui scale, rounded down (the part of a game element that fills length when enlarged).
constexpr unsigned divide_by_ui_scale(unsigned length, unsigned ui_scale) noexcept {
    return length * ui_scale_unit / ui_scale;
}

// How much longer a length gets at the ui scale, in whole pixels.
constexpr unsigned ui_scale_growth(unsigned length, unsigned ui_scale) noexcept {
    return (length * (ui_scale - ui_scale_unit) + ui_scale_unit / 2) / ui_scale_unit;
}

constexpr unsigned original_layout_width = 1280;

constexpr unsigned effective_ui_scale(DisplaySize display, unsigned ui_scale) noexcept {
    return ui_scale > ui_scale_unit && ui_scale <= ui_scale_max &&
        display.height * ui_scale_unit >= sidebar_controls_height * ui_scale &&
        display.width > original_layout_width + ui_scale_growth(sidebar_width, ui_scale) ? ui_scale : ui_scale_unit;
}

// The largest ui scale that applies at a display; ui_scale_unit where none does.
constexpr unsigned max_ui_scale(DisplaySize display) noexcept {
    for (unsigned scale = ui_scale_max; scale > ui_scale_unit; --scale)
        if (effective_ui_scale(display, scale) == scale) return scale;
    return ui_scale_unit;
}

constexpr DisplaySize game_size_for_display(DisplaySize display, unsigned ui_scale) noexcept {
    const unsigned scale = effective_ui_scale(display, ui_scale);
    return {display.width - ui_scale_growth(sidebar_width, scale),
        display.height - ui_scale_growth(top_bar_height, scale)};
}

// The display sizes the renderer supports, in the order the game's options step through them (width, then height).
// This table is the only list of supported sizes: high_res.ini validation, the options' resolution row, the game
// layout buffers and the fast-forward maps (game_resolution) all follow it. Every size keeps at least the original
// 1280-pixel layout width, which the widened sidebar and top bar layouts build on, and room below the top bar for
// the sidebar controls. The sea map's view must fit inside the game's sea map image: a wider view (3440x1440 was
// tried) shows the image framed in part of the view, with the rest left undrawn.
inline constexpr DisplaySize supported_display_sizes[] = {
    {1280, 720}, {1280, 800}, {1280, 960}, {1280, 1024}, {1366, 768}, {1440, 900}, {1600, 900}, {1600, 1200},
    {1680, 1050}, {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600}};
inline constexpr std::size_t supported_display_size_count = std::size(supported_display_sizes);
// The game's own largest mode: its original layout, art and fast-forward map.
inline constexpr DisplaySize original_display_size{1280, 1024};
// The sea map (images/Vollansichtskarte.bmp) is drawn straight into the view area beside the sidebar and below the
// top bar; the view cannot be larger than this image.
inline constexpr DisplaySize sea_map_image_size{2400, 1800};

constexpr bool same_size(DisplaySize a, DisplaySize b) noexcept {
    return a.width == b.width && a.height == b.height;
}

constexpr bool is_supported_display_size(DisplaySize size) noexcept {
    for (const auto display : supported_display_sizes)
        if (same_size(display, size)) return true;
    return false;
}

// The index of a supported display size in supported_display_sizes, or supported_display_size_count.
constexpr std::size_t display_size_index(DisplaySize size) noexcept {
    for (std::size_t index = 0; index < supported_display_size_count; ++index)
        if (same_size(supported_display_sizes[index], size)) return index;
    return supported_display_size_count;
}

constexpr unsigned largest_display_width() noexcept {
    unsigned width = 0;
    for (const auto display : supported_display_sizes) width = display.width > width ? display.width : width;
    return width;
}

constexpr unsigned largest_display_height() noexcept {
    unsigned height = 0;
    for (const auto display : supported_display_sizes) height = display.height > height ? display.height : height;
    return height;
}

constexpr unsigned smallest_display_height() noexcept {
    unsigned height = UINT_MAX;
    for (const auto display : supported_display_sizes) height = display.height < height ? display.height : height;
    return height;
}

constexpr bool valid_display_size_table() noexcept {
    for (std::size_t index = 0; index < supported_display_size_count; ++index) {
        const auto display = supported_display_sizes[index];
        if (display.width < original_layout_width || display.height < top_bar_height + sidebar_controls_height ||
            display.width - sidebar_width > sea_map_image_size.width ||
            display.height - top_bar_height > sea_map_image_size.height)
            return false;
        if (index) {
            const auto previous = supported_display_sizes[index - 1];
            if (previous.width > display.width || (previous.width == display.width && previous.height >= display.height))
                return false;
        }
    }
    return is_supported_display_size(original_display_size);
}
static_assert(valid_display_size_table(), "supported_display_sizes must be sorted, unique and fit the game layout");

// The supported display size whose game size this is, or {0, 0}.
constexpr DisplaySize display_size_for_game(DisplaySize game, unsigned ui_scale) noexcept {
    for (const auto display : supported_display_sizes) {
        const auto candidate = game_size_for_display(display, ui_scale);
        if (candidate.width == game.width && candidate.height == game.height) return display;
    }
    return {0, 0};
}

constexpr bool is_supported_game_size(DisplaySize game, unsigned ui_scale) noexcept {
    return display_size_for_game(game, ui_scale).width != 0;
}

// At every ui scale each supported display has a game size of its own, so a game size identifies its display.
constexpr bool unique_game_sizes() noexcept {
    for (unsigned scale = ui_scale_unit; scale <= ui_scale_max; ++scale)
        for (std::size_t a = 0; a < supported_display_size_count; ++a)
            for (std::size_t b = a + 1; b < supported_display_size_count; ++b)
                if (same_size(game_size_for_display(supported_display_sizes[a], scale),
                        game_size_for_display(supported_display_sizes[b], scale))) return false;
    return true;
}
static_assert(unique_game_sizes(), "two supported display sizes share a game size at some ui scale");

// "1280x720, 1280x800, ... or 2560x1600", for messages.
std::string supported_display_size_list();

// The ui_scale in use: the configuration's when the screen opened, then the one last applied in the game's options
// (ui_scale_unit before that).
unsigned active_ui_scale() noexcept;
void set_active_ui_scale(unsigned ui_scale) noexcept;
bool display_config(HWND window, const std::filesystem::path& path, DisplayConfig& config, std::string& error);
// Writes width, height and mode, and ui_scale where the file has it or it differs from 1; keeps every other line.
bool save_display_config(const std::filesystem::path& path, DisplaySize size, DisplayMode mode, unsigned ui_scale,
    std::string& error);

}
