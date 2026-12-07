#include "image_decoder.hpp"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace {
HRESULT decode(sgl::ImageDecoder& decoder, const char* name, sgl::DecodedImage& output) {
    std::vector<std::uint8_t> encoded{1, 2, 3, 4};
    return decoder.decode(name, encoded, output);
}

// Whether the decode let a structured exception escape.
bool escapes(sgl::ImageDecoder& decoder, const char* name, sgl::DecodedImage& output, HRESULT& result) {
    __try {
        result = decode(decoder, name, output);
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 1;
    sgl::ImageDecoder decoder;
    if (FAILED(decoder.initialize(std::filesystem::path(argv[1])))) return 2;
    sgl::DecodedImage image;
    if (decode(decoder, "image", image) != S_OK || image.width != 2 || image.height != 2 ||
        image.format != sgl::ImageFormat::Bgra32 || image.pixels.size() != 16 || image.pixels[0] != 1) return 3;
    // AIM failing to allocate its pixels: a failed decode, not a crash, and the decoder stays usable.
    sgl::DecodedImage failed;
    HRESULT result = S_OK;
    if (escapes(decoder, "null_write", failed, result) || result != E_OUTOFMEMORY || !failed.pixels.empty()) return 4;
    if (decode(decoder, "image", image) != S_OK) return 5;
    // Any other fault inside AIM is not hidden. Last: the escaping exception skips the decoder's unwinding.
    if (!escapes(decoder, "other_fault", failed, result)) return 6;
    return 0;
}
