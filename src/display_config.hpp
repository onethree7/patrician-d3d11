#pragma once

#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>

namespace sgl {

struct DisplaySize { unsigned width, height; };

enum class DisplayMode { Windowed, Borderless };
enum class Upscaler { PresentSharp, Nis };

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
    unsigned nis_sharpness = 5;
    // [display] ui_scale: 1 (default) or 2; see effective_ui_scale.
    unsigned ui_scale = 1;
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
// tall enough for the enlarged sidebar controls are scaled; any other display keeps scale 1.
constexpr unsigned effective_ui_scale(DisplaySize display, unsigned ui_scale) noexcept {
    return ui_scale > 1 && display.height >= sidebar_controls_height * ui_scale &&
        display.width > sidebar_width * ui_scale * 2 ? ui_scale : 1;
}

constexpr DisplaySize game_size_for_display(DisplaySize display, unsigned ui_scale) noexcept {
    const unsigned scale = effective_ui_scale(display, ui_scale);
    return {display.width - sidebar_width * (scale - 1), display.height - top_bar_height * (scale - 1)};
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

// The ui_scale of the configuration that opened the current screen (1 before that).
unsigned active_ui_scale() noexcept;
void set_active_ui_scale(unsigned ui_scale) noexcept;
bool display_config(HWND window, const std::filesystem::path& path, DisplayConfig& config, std::string& error);
bool save_display_config(const std::filesystem::path& path, DisplaySize size, DisplayMode mode, std::string& error);

}
