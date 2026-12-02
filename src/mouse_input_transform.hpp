#pragma once

#include "present_layout.hpp"

#include <windows.h>

namespace sgl {

bool install_mouse_input_transform(HWND window, unsigned render_width, unsigned render_height,
    unsigned logical_width, unsigned logical_height) noexcept;
void update_mouse_input_transform(unsigned logical_width, unsigned logical_height,
    unsigned render_width, unsigned render_height) noexcept;
// The presented arrangement of the render surface (PresentLayout) between render and client coordinates.
void set_mouse_input_layout(const PresentFrame& frame, unsigned ui_scale) noexcept;
void remove_mouse_input_transform() noexcept;
// Maps a game (logical) client point to the physical client pixel at its center.
bool map_game_point_to_client(int& x, int& y) noexcept;

}
