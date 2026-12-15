#include "fast_forward_map.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr std::size_t bmp_header_size = 54;

// An 8-bit BGR image, top-down.
struct Image {
    unsigned width = 0, height = 0;
    std::vector<std::uint8_t> pixels;

    Image() = default;
    Image(unsigned w, unsigned h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * h * 3) {}
    std::uint8_t* at(unsigned x, unsigned y) noexcept { return pixels.data() + (static_cast<std::size_t>(y) * width + x) * 3; }
    const std::uint8_t* at(unsigned x, unsigned y) const noexcept {
        return pixels.data() + (static_cast<std::size_t>(y) * width + x) * 3;
    }
};

// The source BMP in place: 8-bit (palette entries are BGRA), 24- or 32-bit, uncompressed, either row order.
struct BmpView {
    const std::uint8_t* pixels = nullptr;
    const std::uint8_t* palette = nullptr;
    unsigned width = 0, height = 0, pitch = 0, bytes_per_pixel = 0;
    bool bottom_up = true;

    const std::uint8_t* color(unsigned x, unsigned y) const noexcept {
        const auto* row = pixels + static_cast<std::size_t>(bottom_up ? height - 1 - y : y) * pitch;
        return palette ? palette + row[x] * 4u : row + static_cast<std::size_t>(x) * bytes_per_pixel;
    }
};

template <class T> T read_le(const std::vector<std::uint8_t>& bytes, std::size_t offset) noexcept {
    T value{};
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

bool view_bmp(const std::vector<std::uint8_t>& bytes, BmpView& view) noexcept {
    if (bytes.size() < bmp_header_size || bytes[0] != 'B' || bytes[1] != 'M') return false;
    const auto pixel_offset = read_le<std::uint32_t>(bytes, 10);
    const auto dib_size = read_le<std::uint32_t>(bytes, 14);
    const auto width = read_le<std::int32_t>(bytes, 18);
    const auto height = read_le<std::int32_t>(bytes, 22);
    const auto bits = read_le<std::uint16_t>(bytes, 28);
    const auto compression = read_le<std::uint32_t>(bytes, 30);
    const auto colors_used = read_le<std::uint32_t>(bytes, 46);
    if (dib_size < 40 || width <= 0 || height == 0 || height == std::numeric_limits<std::int32_t>::min() ||
        compression != 0 || (bits != 8 && bits != 24 && bits != 32)) return false;
    view.width = static_cast<unsigned>(width);
    view.height = static_cast<unsigned>(height < 0 ? -height : height);
    view.bottom_up = height > 0;
    view.bytes_per_pixel = bits / 8u;
    view.pitch = (view.width * view.bytes_per_pixel + 3u) & ~3u;
    if (pixel_offset > bytes.size() ||
        static_cast<std::uint64_t>(view.pitch) * view.height > bytes.size() - pixel_offset) return false;
    view.pixels = bytes.data() + pixel_offset;
    view.palette = nullptr;
    if (bits == 8) {
        const std::uint64_t palette_offset = 14ull + dib_size;
        const std::uint64_t entries = colors_used ? colors_used : 256u;
        if (entries > 256u || palette_offset + entries * 4u > pixel_offset) return false;
        view.palette = bytes.data() + palette_offset;
        // Indices past the stored entries would read outside the palette.
        if (entries < 256u) {
            for (unsigned y = 0; y < view.height; ++y) {
                const auto* row = view.pixels + static_cast<std::size_t>(y) * view.pitch;
                for (unsigned x = 0; x < view.width; ++x)
                    if (row[x] >= entries) return false;
            }
        }
    }
    return true;
}

// Separable resampling: Lanczos-3, widened by the reduction factor when shrinking so that it also averages the area.
struct Taps {
    std::vector<std::uint32_t> first;   // per target index: offset into index/weight
    std::vector<std::uint32_t> count;
    std::vector<std::uint32_t> index;
    std::vector<float> weight;
};

double lanczos3(double x) noexcept {
    constexpr double pi = 3.14159265358979323846;
    x = std::fabs(x);
    if (x < 1e-9) return 1.0;
    if (x >= 3.0) return 0.0;
    return 3.0 * std::sin(pi * x) * std::sin(pi * x / 3.0) / (pi * pi * x * x);
}

Taps make_taps(unsigned source, unsigned target) {
    Taps taps;
    taps.first.resize(target);
    taps.count.resize(target);
    const double scale = static_cast<double>(target) / source;
    const double widen = (std::max)(1.0, 1.0 / scale);
    const double support = 3.0 * widen;
    for (unsigned i = 0; i < target; ++i) {
        const double center = (i + 0.5) / scale - 0.5;
        const auto lo = static_cast<long long>(std::ceil(center - support));
        const auto hi = static_cast<long long>(std::floor(center + support));
        taps.first[i] = static_cast<std::uint32_t>(taps.index.size());
        double sum = 0.0;
        for (long long j = lo; j <= hi; ++j) {
            const double w = lanczos3((static_cast<double>(j) - center) / widen);
            if (w == 0.0) continue;
            const auto clamped = static_cast<std::uint32_t>((std::min<long long>)((std::max<long long>)(j, 0), source - 1));
            taps.index.push_back(clamped);
            taps.weight.push_back(static_cast<float>(w));
            sum += w;
        }
        taps.count[i] = static_cast<std::uint32_t>(taps.index.size()) - taps.first[i];
        for (std::uint32_t k = taps.first[i]; k < taps.first[i] + taps.count[i]; ++k)
            taps.weight[k] = static_cast<float>(taps.weight[k] / sum);
    }
    return taps;
}

std::uint8_t to_byte(float value) noexcept {
    return static_cast<std::uint8_t>((std::min)(255.0f, (std::max)(0.0f, value + 0.5f)));
}

// Resizes a source (get(x, y) returns its BGR) to target_width x target_height, handing each pixel to put(x, y, bgr).
template <class Get, class Put>
void resample(unsigned source_width, unsigned source_height, Get get, unsigned target_width, unsigned target_height,
    Put put) {
    const Taps across = make_taps(source_width, target_width);
    const Taps down = make_taps(source_height, target_height);
    Image horizontal(target_width, source_height);
    for (unsigned y = 0; y < source_height; ++y) {
        for (unsigned x = 0; x < target_width; ++x) {
            float sum[3]{};
            for (std::uint32_t k = across.first[x]; k < across.first[x] + across.count[x]; ++k) {
                const auto* c = get(across.index[k], y);
                for (int ch = 0; ch < 3; ++ch) sum[ch] += across.weight[k] * c[ch];
            }
            auto* out = horizontal.at(x, y);
            for (int ch = 0; ch < 3; ++ch) out[ch] = to_byte(sum[ch]);
        }
    }
    for (unsigned y = 0; y < target_height; ++y) {
        for (unsigned x = 0; x < target_width; ++x) {
            float sum[3]{};
            for (std::uint32_t k = down.first[y]; k < down.first[y] + down.count[y]; ++k) {
                const auto* c = horizontal.at(x, down.index[k]);
                for (int ch = 0; ch < 3; ++ch) sum[ch] += down.weight[k] * c[ch];
            }
            const std::uint8_t bgr[3] = {to_byte(sum[0]), to_byte(sum[1]), to_byte(sum[2])};
            put(x, y, bgr);
        }
    }
}

Image resized(const Image& source, unsigned width, unsigned height) {
    if (source.width == width && source.height == height) return source;
    Image out(width, height);
    resample(source.width, source.height, [&](unsigned x, unsigned y) { return source.at(x, y); }, width, height,
        [&](unsigned x, unsigned y, const std::uint8_t* bgr) { std::memcpy(out.at(x, y), bgr, 3); });
    return out;
}

// The frame of the 2400x1800 sea map. Along the top edge, dark separator lines split it into bands (rows below);
// the left and right edges have three more outer columns. Band 1 is the bead chain, which repeats every 77 pixels;
// the other bands are boards and coloured fields of irregular length. The corner squares hold every band's corner piece.
constexpr unsigned frame_bands[] = {0, 4, 14, 19, 26, 43, 56, 65};
constexpr unsigned band_count = static_cast<unsigned>(std::size(frame_bands)) - 1;
constexpr unsigned bead_band = 1;
constexpr unsigned bead_period = 77;
constexpr unsigned side_extra = 3;
constexpr unsigned corner_size = 150;

enum class Side { Top, Bottom, Left, Right };

bool vertical(Side side) noexcept { return side == Side::Left || side == Side::Right; }

unsigned frame_thickness(Side side) noexcept { return frame_bands[band_count] + (vertical(side) ? side_extra : 0u); }

// The edge between the corners as an image: x runs along the edge, y from the outer side inwards.
Image edge_strip(const BmpView& source, Side side) {
    const unsigned thickness = frame_thickness(side);
    const unsigned length = (vertical(side) ? source.height : source.width) - 2 * corner_size;
    Image strip(length, thickness);
    for (unsigned depth = 0; depth < thickness; ++depth) {
        for (unsigned along = 0; along < length; ++along) {
            unsigned x = 0, y = 0;
            switch (side) {
            case Side::Top: x = corner_size + along; y = depth; break;
            case Side::Bottom: x = corner_size + along; y = source.height - 1 - depth; break;
            case Side::Left: x = depth; y = corner_size + along; break;
            case Side::Right: x = source.width - 1 - depth; y = corner_size + along; break;
            }
            std::memcpy(strip.at(along, depth), source.color(x, y), 3);
        }
    }
    return strip;
}

Image rows_of(const Image& image, unsigned first, unsigned last) {
    Image out(image.width, last - first);
    std::memcpy(out.pixels.data(), image.at(0, first), out.pixels.size());
    return out;
}

Image columns_of(const Image& image, unsigned first, unsigned last) {
    Image out(last - first, image.height);
    for (unsigned y = 0; y < image.height; ++y) std::memcpy(out.at(0, y), image.at(first, y), (last - first) * 3u);
    return out;
}

// The bead chain at a new length: one period from the middle, repeated.
Image retile(const Image& band, unsigned length) {
    const unsigned start = band.width / 2;
    Image out(length, band.height);
    for (unsigned y = 0; y < band.height; ++y)
        for (unsigned x = 0; x < length; ++x) std::memcpy(out.at(x, y), band.at(start + x % bead_period, y), 3);
    return out;
}

// A board or field band at a new length: the joints between boards keep their width, only the flat parts in between
// grow or shrink, each in proportion to its length.
Image joint_resample(const Image& band, unsigned length) {
    const unsigned n = band.width;
    if (length == n) return band;
    std::vector<float> energy(n > 1 ? n - 1 : 0);
    for (unsigned x = 0; x + 1 < n; ++x) {
        float sum = 0.0f;
        for (unsigned y = 0; y < band.height; ++y) {
            const auto* a = band.at(x, y);
            const auto* b = band.at(x + 1, y);
            for (int ch = 0; ch < 3; ++ch) sum += static_cast<float>(std::abs(a[ch] - b[ch]));
        }
        energy[x] = sum / (band.height * 3.0f);
    }
    float threshold = 25.0f;
    if (!energy.empty()) {
        auto sorted = energy;
        const auto rank = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() * 9 / 10);
        std::nth_element(sorted.begin(), rank, sorted.end());
        threshold = (std::max)(threshold, *rank);
    }
    std::vector<bool> joint(n, false);
    for (unsigned x = 0; x < energy.size(); ++x) {
        if (energy[x] <= threshold) continue;
        for (unsigned k = x > 0 ? x - 1 : 0; k < (std::min)(n, x + 3); ++k) joint[k] = true;
    }
    const auto fixed = static_cast<unsigned>(std::count(joint.begin(), joint.end(), true));
    if (fixed >= n || length <= fixed) return resized(band, length, band.height);
    const double factor = static_cast<double>(length - fixed) / (n - fixed);
    std::vector<Image> pieces;
    double wanted = 0.0;
    unsigned made = 0, total = 0;
    for (unsigned start = 0; start < n;) {
        unsigned end = start + 1;
        while (end < n && joint[end] == joint[start]) ++end;
        Image piece = columns_of(band, start, end);
        if (!joint[start]) {
            wanted += (end - start) * factor;
            const unsigned size = (std::max)(1u, static_cast<unsigned>(std::lround(wanted)) - made);
            made += size;
            piece = resized(piece, size, band.height);
        }
        total += piece.width;
        pieces.push_back(std::move(piece));
        start = end;
    }
    Image out(total, band.height);
    unsigned x = 0;
    for (const auto& piece : pieces) {
        for (unsigned y = 0; y < band.height; ++y) std::memcpy(out.at(x, y), piece.at(0, y), piece.width * 3u);
        x += piece.width;
    }
    return total == length ? out : resized(out, length, band.height);
}

// The edge at a new length in source pixels, band by band.
Image rebuild_edge(const BmpView& source, Side side, unsigned length) {
    const Image strip = edge_strip(source, side);
    const unsigned offset = vertical(side) ? side_extra : 0u;
    Image out(length, strip.height);
    for (unsigned band = 0; band < band_count; ++band) {
        const unsigned first = band == 0 ? 0u : frame_bands[band] + offset;
        const unsigned last = frame_bands[band + 1] + offset;
        const Image rows = rows_of(strip, first, last);
        const Image rebuilt = band == bead_band ? retile(rows, length) : joint_resample(rows, length);
        std::memcpy(out.at(0, first), rebuilt.pixels.data(), rebuilt.pixels.size());
    }
    return out;
}

}

bool sgl::build_fast_forward_map(const std::vector<std::uint8_t>& sea_map_bmp, DisplaySize size,
    std::vector<std::uint8_t>& bmp) {
    BmpView source;
    if (!view_bmp(sea_map_bmp, source) || source.width != sea_map_source_size.width ||
        source.height != sea_map_source_size.height || size.width < 2 * corner_size || size.height < 2 * corner_size)
        return false;
    const unsigned width = size.width, height = size.height;
    const std::uint32_t pitch = (width * 3u + 3u) & ~3u;
    const std::uint32_t image_size = pitch * height;
    std::vector<std::uint8_t> out(bmp_header_size + static_cast<std::size_t>(image_size));
    const auto put32 = [&](std::size_t at, std::uint32_t value) { std::memcpy(out.data() + at, &value, 4); };
    const auto put16 = [&](std::size_t at, std::uint16_t value) { std::memcpy(out.data() + at, &value, 2); };
    out[0] = 'B';
    out[1] = 'M';
    put32(2, static_cast<std::uint32_t>(out.size()));
    put32(10, static_cast<std::uint32_t>(bmp_header_size));
    put32(14, 40);
    put32(18, width);
    put32(22, height);
    put16(26, 1);
    put16(28, 24);
    put32(34, image_size);
    const auto pixel = [&](unsigned x, unsigned y) {
        return out.data() + bmp_header_size + static_cast<std::size_t>(height - 1 - y) * pitch + x * 3u;
    };

    // The map itself, resized to the whole size: cities and ships stay where the game draws them.
    resample(source.width, source.height, [&](unsigned x, unsigned y) { return source.color(x, y); }, width, height,
        [&](unsigned x, unsigned y, const std::uint8_t* bgr) { std::memcpy(pixel(x, y), bgr, 3); });

    // The frame at one uniform scale. The larger axis scale makes it at least as thick as the resized frame on both
    // axes, so it covers that completely.
    const double scale = (std::max)(static_cast<double>(width) / source.width,
        static_cast<double>(height) / source.height);
    const auto scaled = [&](unsigned length) { return (std::max)(1u, static_cast<unsigned>(std::lround(length * scale))); };
    const unsigned corner = scaled(corner_size);
    const unsigned top = scaled(frame_thickness(Side::Top));
    const unsigned side = scaled(frame_thickness(Side::Left));
    if (2 * corner >= width || 2 * corner >= height) return false;

    for (const Side edge : {Side::Top, Side::Bottom, Side::Left, Side::Right}) {
        const unsigned target_length = (vertical(edge) ? height : width) - 2 * corner;
        const unsigned source_length = (std::max)(1u, static_cast<unsigned>(std::lround(target_length / scale)));
        const Image rebuilt = resized(rebuild_edge(source, edge, source_length), target_length,
            vertical(edge) ? side : top);
        for (unsigned depth = 0; depth < rebuilt.height; ++depth) {
            for (unsigned along = 0; along < rebuilt.width; ++along) {
                unsigned x = 0, y = 0;
                switch (edge) {
                case Side::Top: x = corner + along; y = depth; break;
                case Side::Bottom: x = corner + along; y = height - 1 - depth; break;
                case Side::Left: x = depth; y = corner + along; break;
                case Side::Right: x = width - 1 - depth; y = corner + along; break;
                }
                std::memcpy(pixel(x, y), rebuilt.at(along, depth), 3);
            }
        }
    }

    // Corners: only their frame part; the rest of the square is map.
    for (int corner_index = 0; corner_index < 4; ++corner_index) {
        const bool right = (corner_index & 1) != 0, bottom = (corner_index & 2) != 0;
        Image square(corner_size, corner_size);
        const unsigned source_x = right ? source.width - corner_size : 0u;
        const unsigned source_y = bottom ? source.height - corner_size : 0u;
        for (unsigned y = 0; y < corner_size; ++y)
            for (unsigned x = 0; x < corner_size; ++x)
                std::memcpy(square.at(x, y), source.color(source_x + x, source_y + y), 3);
        const Image piece = resized(square, corner, corner);
        for (unsigned y = 0; y < corner; ++y) {
            for (unsigned x = 0; x < corner; ++x) {
                const unsigned from_edge_x = right ? corner - 1 - x : x;
                const unsigned from_edge_y = bottom ? corner - 1 - y : y;
                if (from_edge_x >= side && from_edge_y >= top) continue;
                std::memcpy(pixel((right ? width - corner : 0u) + x, (bottom ? height - corner : 0u) + y),
                    piece.at(x, y), 3);
            }
        }
    }
    bmp = std::move(out);
    return true;
}
