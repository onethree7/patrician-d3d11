#include "image_decoder.hpp"

#include "diagnostics.hpp"

#include <array>
#include <climits>
#include <mutex>
#include <new>
#include <stdexcept>
#include <utility>

namespace {
std::mutex aim_mutex;
thread_local bool decoder_active = false;

using AimFileCall = int(__cdecl*)(void*, const char*, unsigned char*, long);

bool is_null_output_write(const EXCEPTION_POINTERS* pointers, const std::uint32_t* image) noexcept {
    const auto* record = pointers->ExceptionRecord;
    return record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2 &&
        record->ExceptionInformation[0] == 1 && image[0] == 0;
}

// AIM_CONVERT_MEMFILE allocates the pixel buffer itself and does not check the allocation: when the game's 32-bit
// address space is exhausted it writes the image relative to a null pointer, into the game's code. Only that write,
// with AIM's pixel pointer still null, is turned into a failed decode; any other fault is left to crash.
int call_aim(AimFileCall call, std::uint32_t* image, const char* name, unsigned char* data, long size,
    bool decoding, bool& out_of_memory) noexcept {
    __try {
        return call(image, name, data, size);
    } __except (decoding && is_null_output_write(GetExceptionInformation(), image) ?
        EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        out_of_memory = true;
        return 0;
    }
}
}

namespace sgl {

bool image_decoder_active() noexcept { return decoder_active; }

ImageDecoder::~ImageDecoder() {
    if (library_) FreeLibrary(library_);
}

HRESULT ImageDecoder::initialize(const std::filesystem::path& library_path) noexcept {
    if (library_ || !library_path.is_absolute()) return E_INVALIDARG;
    const HMODULE library = LoadLibraryExW(library_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!library) return HRESULT_FROM_WIN32(GetLastError());
    const auto initialize = reinterpret_cast<decltype(initialize_)>(GetProcAddress(library, "?AIM_INIT@@YAXPAUAIM_IMAGE@@@Z"));
    const auto decode = reinterpret_cast<decltype(decode_)>(GetProcAddress(library, "?AIM_CONVERT_MEMFILE@@YAHPAUAIM_IMAGE@@PBDPAEJ@Z"));
    const auto inspect = reinterpret_cast<decltype(inspect_)>(GetProcAddress(library, "?AIM_GETFILEFORMAT_FROMMEM@@YAHPAUAIM_GFXDEF@@PBDPAEJ@Z"));
    const auto release = reinterpret_cast<decltype(release_)>(GetProcAddress(library, "?AIM_FREE@@YAXPAUAIM_IMAGE@@@Z"));
    const auto convert = reinterpret_cast<decltype(convert_)>(GetProcAddress(library, "?AIM_CONVERT_RAW@@YAHPAUAIM_IMAGE@@@Z"));
    if (!initialize || !decode || !inspect || !release || !convert) {
        FreeLibrary(library);
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }
    library_ = library;
    initialize_ = initialize;
    decode_ = decode;
    inspect_ = inspect;
    release_ = release;
    convert_ = convert;
    return S_OK;
}

HRESULT ImageDecoder::decode(const char* name, std::vector<std::uint8_t>& encoded, DecodedImage& output) noexcept {
    return process(name, encoded, output, true);
}

HRESULT ImageDecoder::inspect(const char* name, std::vector<std::uint8_t>& encoded, DecodedImage& output) noexcept {
    return process(name, encoded, output, false);
}

HRESULT ImageDecoder::process(const char* name, std::vector<std::uint8_t>& encoded, DecodedImage& output, bool pixels) noexcept {
    if (!library_ || !name || !*name || encoded.empty() || encoded.size() > LONG_MAX) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(aim_mutex);
    std::array<std::uint32_t, 23> image = {};
    initialize_(image.data());
    decoder_active = true;
    bool out_of_memory = false;
    const int result = call_aim(pixels ? decode_ : inspect_, image.data(), name, encoded.data(),
        static_cast<long>(encoded.size()), pixels, out_of_memory);
    decoder_active = false;
    if (out_of_memory) {
        log_line("AIM could not allocate %ux%u pixels of %s: out of memory", image[2], image[3], name);
        release_(image.data());
        return E_OUTOFMEMORY;
    }
    HRESULT status = E_FAIL;
    last_layout_ = {image[4], image[5], image[6]};
    if (result) {
        const auto width = image[2];
        const auto height = image[3];
        const auto pitch = image[6];
        const bool bgra = image[4] == 4 && image[5] == 4;
        const bool indexed = image[4] == 1 && image[5] == 1 && (!pixels || image[1] != 0);
        const bool bgr24 = image[4] == 3 && image[5] == 6;
        const bool valid_size = width && height && width <= 65535 && height <= 65535;
        if (pixels && image[0] && valid_size && !bgra && !indexed && !bgr24) {
            // Other source formats (such as format 15 of the creature animations) are converted to 32-bit BGRA by
            // AIM_CONVERT_RAW, as the original library does: fields 11 to 17 describe the destination (pixels,
            // palette, width, height, bytes per pixel, format and pitch).
            try {
                DecodedImage decoded;
                decoded.width = width;
                decoded.height = height;
                decoded.pitch = width * 4;
                decoded.format = ImageFormat::Bgra32;
                decoded.pixels.assign(static_cast<std::size_t>(decoded.pitch) * height, 0);
                std::array<std::uint8_t, 1024> palette{};
                image[11] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(decoded.pixels.data()));
                image[12] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(palette.data()));
                image[13] = width;
                image[14] = height;
                image[15] = 4;
                image[16] = 4;
                image[17] = decoded.pitch;
                decoder_active = true;
                const int converted = convert_(image.data());
                decoder_active = false;
                image[11] = image[12] = 0;
                if (converted) {
                    output = std::move(decoded);
                    status = S_OK;
                } else {
                    status = E_NOTIMPL;
                }
            } catch (const std::bad_alloc&) {
                status = E_OUTOFMEMORY;
            } catch (const std::length_error&) {
                status = E_OUTOFMEMORY;
            }
        } else if (!pixels && valid_size) {
            const bool output_indexed = image[5] == 1;
            const auto output_bpp = output_indexed ? 1u : 4u;
            const auto output_pitch = (width * output_bpp + 3u) & ~3u;
            try {
                DecodedImage decoded;
                decoded.width = width;
                decoded.height = height;
                decoded.pitch = output_pitch;
                decoded.format = output_indexed ? ImageFormat::Indexed8 : ImageFormat::Bgra32;
                output = std::move(decoded);
                status = S_OK;
            } catch (const std::bad_alloc&) {
                status = E_OUTOFMEMORY;
            } catch (const std::length_error&) {
                status = E_OUTOFMEMORY;
            }
        } else if ((pixels && !image[0]) || !width || !height || width > 65535 || height > 65535 ||
            (!bgra && !indexed && !bgr24) || pitch < width * image[4] ||
            static_cast<std::uint64_t>(pitch) * height > SIZE_MAX) {
            status = E_NOTIMPL;
        } else {
            try {
                DecodedImage decoded;
                decoded.width = width;
                decoded.height = height;
                decoded.pitch = pitch;
                decoded.format = indexed ? ImageFormat::Indexed8 : bgr24 ? ImageFormat::Bgr24 : ImageFormat::Bgra32;
                if (pixels) {
                    const auto data = reinterpret_cast<const std::uint8_t*>(image[0]);
                    decoded.pixels.assign(data, data + static_cast<std::size_t>(pitch) * height);
                }
                if (pixels && indexed) {
                    const auto palette = reinterpret_cast<const std::uint8_t*>(image[1]);
                    decoded.palette.assign(palette, palette + 1024);
                }
                output = std::move(decoded);
                status = S_OK;
            } catch (const std::bad_alloc&) {
                status = E_OUTOFMEMORY;
            } catch (const std::length_error&) {
                status = E_OUTOFMEMORY;
            }
        }
    }
    release_(image.data());
    return status;
}

}
