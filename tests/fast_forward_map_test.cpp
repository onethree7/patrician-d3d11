#include "fast_forward_map.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr unsigned source_width = 2400, source_height = 1800;
constexpr unsigned frame_top = 65, frame_side = 68;
constexpr std::uint8_t frame_index = 255;

// An 8-bit sea map stand-in: the map is a horizontal gradient (index = x * 254 / width), the frame one colour.
std::vector<std::uint8_t> synthetic_sea_map(unsigned width = source_width, unsigned height = source_height) {
    const unsigned pitch = (width + 3u) & ~3u;
    std::vector<std::uint8_t> bytes(54 + 1024 + static_cast<std::size_t>(pitch) * height);
    const auto put32 = [&](std::size_t at, std::uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
    bytes[0] = 'B';
    bytes[1] = 'M';
    put32(2, static_cast<std::uint32_t>(bytes.size()));
    put32(10, 54 + 1024);
    put32(14, 40);
    put32(18, width);
    put32(22, height);
    bytes[26] = 1;
    bytes[28] = 8;
    for (unsigned i = 0; i < 256; ++i) {
        auto* entry = bytes.data() + 54 + i * 4;
        entry[0] = static_cast<std::uint8_t>(i);          // blue follows the index
        entry[1] = static_cast<std::uint8_t>(255 - i);
        entry[2] = i == frame_index ? 7 : 100;            // red marks the frame
    }
    for (unsigned y = 0; y < height; ++y) {
        auto* row = bytes.data() + 54 + 1024 + static_cast<std::size_t>(height - 1 - y) * pitch;
        for (unsigned x = 0; x < width; ++x) {
            const bool frame = x < frame_side || x >= width - frame_side || y < frame_top || y >= height - frame_top;
            row[x] = frame ? frame_index : static_cast<std::uint8_t>(x * 254u / (width - 1));
        }
    }
    return bytes;
}

const std::uint8_t* pixel(const std::vector<std::uint8_t>& bmp, unsigned x, unsigned y) {
    std::int32_t width = 0, height = 0;
    std::memcpy(&width, bmp.data() + 18, 4);
    std::memcpy(&height, bmp.data() + 22, 4);
    const unsigned pitch = (static_cast<unsigned>(width) * 3u + 3u) & ~3u;
    return bmp.data() + 54 + static_cast<std::size_t>(height - 1 - static_cast<std::int32_t>(y)) * pitch + x * 3u;
}

int fail(const char* what, unsigned width, unsigned height) {
    std::fprintf(stderr, "%s at %ux%u\n", what, width, height);
    return 1;
}

}

int main() {
    const auto source = synthetic_sea_map();
    std::vector<std::uint8_t> bmp;
    // Only the 2400x1800 sea map is accepted: the frame geometry belongs to it.
    if (sgl::build_fast_forward_map(synthetic_sea_map(1280, 1024), {1920, 1080}, bmp) || !bmp.empty()) return 2;
    std::vector<std::uint8_t> truncated(source.begin(), source.begin() + 2000);
    if (sgl::build_fast_forward_map(truncated, {1920, 1080}, bmp)) return 3;
    if (sgl::build_fast_forward_map(source, {200, 200}, bmp)) return 4;

    struct Case { unsigned width, height; };
    for (const Case size : {Case{1280, 720}, Case{1280, 1024}, Case{1600, 1200}, Case{1920, 1200}, Case{2560, 1080},
             Case{2560, 1440}, Case{2560, 1600}, Case{2276, 1398}}) {
        if (!sgl::build_fast_forward_map(source, {size.width, size.height}, bmp)) return fail("build failed", size.width, size.height);
        std::int32_t width = 0, height = 0;
        std::uint16_t bits = 0;
        std::memcpy(&width, bmp.data() + 18, 4);
        std::memcpy(&height, bmp.data() + 22, 4);
        std::memcpy(&bits, bmp.data() + 28, 2);
        const unsigned pitch = (size.width * 3u + 3u) & ~3u;
        if (bmp[0] != 'B' || bmp[1] != 'M' || width != static_cast<std::int32_t>(size.width) ||
            height != static_cast<std::int32_t>(size.height) || bits != 24 ||
            bmp.size() != 54 + static_cast<std::size_t>(pitch) * size.height)
            return fail("header", size.width, size.height);
        // The frame is at least as thick as the resized one on both axes: its colour along every edge.
        const double sx = static_cast<double>(size.width) / source_width;
        const double sy = static_cast<double>(size.height) / source_height;
        const auto inside_x = static_cast<unsigned>(frame_side * sx) - 2;
        const auto inside_y = static_cast<unsigned>(frame_top * sy) - 2;
        for (const auto& [x, y] : {std::pair<unsigned, unsigned>{1, 1}, {size.width / 2, 1}, {size.width - 2, size.height / 2},
                 {size.width / 3, size.height - 2}, {1, size.height / 3}, {inside_x, size.height / 2}, {size.width / 2, inside_y}}) {
            if (pixel(bmp, x, y)[2] != 7) return fail("frame colour", size.width, size.height);
        }
        // The map is resized to the whole size: a column keeps its place in proportion (gradient within rounding).
        for (const unsigned x : {size.width / 4, size.width / 2, size.width * 3 / 4}) {
            const double source_x = (x + 0.5) / sx - 0.5;
            const double expected = source_x * 254.0 / (source_width - 1);
            const int blue = pixel(bmp, x, size.height / 2)[0];
            if (std::abs(blue - static_cast<int>(expected + 0.5)) > 2 || pixel(bmp, x, size.height / 2)[2] != 100)
                return fail("map placement", size.width, size.height);
        }
    }
    std::puts("fast_forward_map: ok");
    return 0;
}
