#pragma once

#include "display_config.hpp"
#include "image_decoder.hpp"
#include "present_layout.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace sgl {
enum class DisplayApplyResult { Failed, Applied, AppliedNotSaved };

struct FastForwardMapLayoutState {
    std::int32_t x, y;
    std::uint32_t width, height;
    std::uint32_t frame_width, frame_height;
};

constexpr bool fast_forward_map_layout_matches(FastForwardMapLayoutState state,
    DisplaySize display, DisplaySize source) noexcept {
    return state.x == 0 && state.y == 0 &&
        state.width == display.width && state.height == display.height &&
        state.frame_width == source.width && state.frame_height == source.height;
}

bool install_game_resolution(DisplaySize size, std::string& error);
bool update_game_resolution(DisplaySize size) noexcept;
bool refresh_accelerated_map_layout() noexcept;
void remove_game_resolution() noexcept;
// Widens the City Map's bottom band by one pixel in the verified executable (city_bottom_band.cpp); once per process.
void patch_city_bottom_band() noexcept;
// Sets the game's frame limiter (FUN_004bd180, originally a minimum of 20 ms per frame): 0 removes the minimum, a rate
// replaces its wait with sgl::pace_frame and no value restores the original. Requires an installed game resolution
// binding; a no-op for programs without one.
bool set_game_frame_limit(std::optional<unsigned> max_fps) noexcept;
// True while the verified GOG executable's in-memory bindings are installed.
bool game_binding_active() noexcept;
// The display size and ui scale selected in the game's options; the scale always applies at that size.
DisplaySize pending_game_resolution() noexcept;
unsigned pending_ui_scale() noexcept;
DisplayApplyResult apply_options_display_resolution(std::string& error);
DisplaySize current_game_resolution() noexcept;
DisplaySize fast_forward_map_source_size() noexcept;
// The encoded fast-forward map (BMP) for a game size, as loaded for the game's own map decoder, or null.
const std::vector<std::uint8_t>* fast_forward_map_asset(DisplaySize size) noexcept;
// Makes the fast-forward map for a game size at the active ui scale, and releases maps made for another scale.
// Without one the size shows the game's own 1280x1024 map.
void prepare_fast_forward_map(DisplaySize size) noexcept;
void set_fast_forward_map_source_size(DisplaySize size) noexcept;
// The game's visible windows (dialogs, notifications, building pictures) inside the city or sea view, as game
// screen rectangles in drawing order; at most windows.size(). Windows nested in another are left out.
std::size_t visible_game_windows(std::array<RECT, max_present_windows>& windows) noexcept;
// The game draws its mouse cursor as the last draw of a frame (FUN_004b8a40 calls the cursor object's method +0x9c
// with -1, the cursor's top-left x and y, and 0) into the offscreen surface. With a scaled layout that surface is cut
// into regions, so the renderer may take the draw over and repeat it at the cursor's place in the composed output.
struct GameCursorDraw {
    void* object = nullptr;
    std::int32_t arguments[4]{};
    // The game's mouse position (DAT_006dab50, DAT_006dab48), in game screen coordinates.
    std::int32_t mouse_x = 0, mouse_y = 0;
};
// Implemented by the renderer: true takes the draw over, false lets the game draw as usual.
bool defer_game_cursor(const GameCursorDraw& draw) noexcept;
// Runs the game's cursor draw with the cursor's top-left at (x, y) of the current render destination.
void draw_game_cursor(const GameCursorDraw& draw, std::int32_t x, std::int32_t y) noexcept;
void adapt_game_chrome(const char* name, DecodedImage& image);
void adapt_game_chrome(const char* name, DecodedImage& image, DisplaySize size);
}
