#pragma once

#include "display_config.hpp"

#include <cstdint>
#include <vector>

namespace sgl {

// The game's sea map image (images/Vollansichtskarte.bmp, 2400x1800 with its wooden frame). The original fast-forward
// map (images/Vollansichtskarte1280.bmp) is this image resized to 1280x1024, so the sea map is the fast-forward map's
// full-detail source.
inline constexpr DisplaySize sea_map_source_size{2400, 1800};

// Builds the fast-forward map for a game size from the sea map's BMP bytes, as a 24-bit bottom-up BMP. The map's
// content is resized to the whole size, because the game places cities and ships relative to the whole image; the
// frame is rebuilt at one uniform scale instead, so it keeps its proportions at every aspect ratio. False when the
// source is not the expected sea map.
bool build_fast_forward_map(const std::vector<std::uint8_t>& sea_map_bmp, DisplaySize size, std::vector<std::uint8_t>& bmp);

}
