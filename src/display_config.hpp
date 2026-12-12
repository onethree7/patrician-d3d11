#pragma once

#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>

namespace sgl {

struct DisplaySize { unsigned width, height; };

enum class DisplayMode { Windowed, Borderless };
enum class Upscaler { PresentSharp, Nis };

// A ui scale is a number of quarters: ui_scale_unit (4) is 1x, 6 is 1.5x, ui_scale_max (9) is 2.25x.
constexpr unsigned ui_scale_unit = 4;
constexpr unsigned ui_scale_max = 9;

struct DisplayConfig {
    DisplaySize size{};
    DisplayMode mode = DisplayMode::Borderless;
    // [display] max_fps: absent keeps the game's own 50 fps limiter; 0 removes it (presentation still waits for
    // vertical blank unless vsync=0); 10..1000 sets the limiter's minimum frame time to the nearest millisecond.
    std::optional<unsigned> max_fps;
    // [display] vsync: 1 (default) waits for vertical blank; 0 presents without waiting and permits tearing
    // when supported by the system.
    bool vsync = true;
    // [display] show_fps: 0 off, 1 frame rate, 2 detailed frame statistics.
    unsigned show_fps = 0;
    Upscaler upscaler = Upscaler::Nis;
    unsigned nis_sharpness = 1;
    // [display] ui_scale: 1 (default), 1.25, 1.5, 1.75, 2 or 2.25, in quarters; see effective_ui_scale.
    unsigned ui_scale = ui_scale_unit;
};

bool is_supported_display_size(DisplaySize size) noexcept;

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

inline constexpr DisplaySize supported_display_sizes[] = {{1280, 1024}, {1600, 900}, {1920, 1080}, {2560, 1440}};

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

// The ui_scale in use: the configuration's when the screen opened, then the one last applied in the game's options
// (ui_scale_unit before that).
unsigned active_ui_scale() noexcept;
void set_active_ui_scale(unsigned ui_scale) noexcept;
bool display_config(HWND window, const std::filesystem::path& path, DisplayConfig& config, std::string& error);
// Writes width, height and mode, and ui_scale where the file has it or it differs from 1; keeps every other line.
bool save_display_config(const std::filesystem::path& path, DisplaySize size, DisplayMode mode, unsigned ui_scale,
    std::string& error);

}
