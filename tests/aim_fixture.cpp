// Stand-in for AIM.dll with its decorated exports. AIM_CONVERT_MEMFILE describes a 2x2 BGRA image; the image named
// "null_write" reproduces AIM's unchecked pixel allocation failing (the pixel pointer stays null and the copy writes
// relative to it), and "other_fault" faults with a valid pixel pointer.
#include <cstdint>
#include <cstring>

struct AIM_IMAGE;
struct AIM_GFXDEF;

namespace {
std::uint32_t pixels[4] = {0xff000001u, 0xff000002u, 0xff000003u, 0xff000004u};

std::uint32_t* fields(AIM_IMAGE* image) { return reinterpret_cast<std::uint32_t*>(image); }

void write_low_address() {
    *reinterpret_cast<volatile std::uint32_t*>(std::uintptr_t{0x100}) = 1;
}
}

__declspec(dllexport) void AIM_INIT(AIM_IMAGE* image) { std::memset(image, 0, 23 * sizeof(std::uint32_t)); }

__declspec(dllexport) int AIM_CONVERT_MEMFILE(AIM_IMAGE* image, const char* name, unsigned char*, long) {
    auto* field = fields(image);
    field[2] = 2;
    field[3] = 2;
    field[4] = 4;
    field[5] = 4;
    field[6] = 8;
    if (std::strcmp(name, "null_write") == 0) {
        write_low_address();
        return 1;
    }
    field[0] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(pixels));
    if (std::strcmp(name, "other_fault") == 0) write_low_address();
    return 1;
}

__declspec(dllexport) int AIM_GETFILEFORMAT_FROMMEM(AIM_GFXDEF*, const char*, unsigned char*, long) { return 0; }

__declspec(dllexport) void AIM_FREE(AIM_IMAGE*) {}

__declspec(dllexport) int AIM_CONVERT_RAW(AIM_IMAGE*) { return 0; }
