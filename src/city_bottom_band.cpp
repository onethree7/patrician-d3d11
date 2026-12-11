#include "diagnostics.hpp"
#include "game_resolution.hpp"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

bool city_executable_verified = false;

void verify_city_scroll_executable() noexcept {
    static constexpr std::uintptr_t address = 0x592FCF;
    static constexpr std::uint8_t original[] = {
        0x6A, 0xFD, 0xE8, 0xEA, 0x89, 0xF2, 0xFF, 0x6A, 0xFD, 0xE8, 0xD3, 0x89, 0xF2, 0xFF, 0x8B, 0x44,
        0x24, 0x18, 0x8B, 0x4C, 0x24, 0x1C, 0x8B, 0x54, 0x24, 0x20, 0x6A, 0x04, 0x57, 0x53, 0x55, 0x50,
        0x51, 0x52, 0xE8, 0x5A, 0x83, 0xF2, 0xFF};
    if (reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000) return;
    auto* code = reinterpret_cast<const std::uint8_t*>(address);
    MEMORY_BASIC_INFORMATION region{};
    if (VirtualQuery(code, &region, sizeof(region)) != sizeof(region) || region.State != MEM_COMMIT ||
        reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize < address + sizeof(original)) return;
    city_executable_verified = std::memcmp(code, original, sizeof(original)) == 0;
}

// City Map bottom band (R2). Three City Map passes in Patrician3.exe walk tile rows, 11 pixels apart, down to
// the bottom of the view and then through a band below it. From each band cell they also step further down to
// cells whose sprites reach up into the view: 0x590F30 renders the ground and terrain objects into the map
// buffer, 0x591440 draws buildings and walls, and 0x590100 is the third pass with the same structure. Each
// band ends at view bottom + [view+0x514] = 21 pixels, which holds two rows (one of each parity) unless the
// view height is 1 modulo 11. The 2560x1440 City Map view is 1398 = 11 * 127 + 1 pixels high, so one row
// parity below the bottom edge was skipped: every other column of mountains, buildings and walls entering at
// the bottom was never drawn, and scrolling carried those gaps up through the picture. Each band end, at loop
// entry and at the loop's back edge, is widened to 22 pixels. That always covers exactly two rows, so no row
// is visited twice at any view height. The replacements keep every register value of the original sequence
// except the band end, which is one larger.
void patch_bottom_band() noexcept {
    struct Site {
        std::uintptr_t address;
        std::size_t size;
        std::uint8_t original[17];
        std::uint8_t replacement[17];
    };
    static constexpr Site sites[] = {
        // 0x590100 pass, entry: mov eax,[esi+18]; mov ebp,[esi+514]; mov ebx,[esi+30]; add eax,ebp; add eax,ebx
        // -> mov ebp,[esi+514]; mov ebx,[esi+30]; lea eax,[ebp+ebx+1]; add eax,[esi+18]
        {0x590233, 16,
            {0x8B, 0x46, 0x18, 0x8B, 0xAE, 0x14, 0x05, 0x00, 0x00, 0x8B, 0x5E, 0x30, 0x03, 0xC5, 0x03, 0xC3},
            {0x8B, 0xAE, 0x14, 0x05, 0x00, 0x00, 0x8B, 0x5E, 0x30, 0x8D, 0x44, 0x1D, 0x01, 0x03, 0x46, 0x18}},
        // 0x590100 pass, back edge: mov ecx,[esi+18]; lea eax,[eax+ebx*4]; mov ebx,[esi+30]; add ecx,ebp;
        // xor dl,1; add ecx,ebx -> lea eax,[eax+ebx*4]; mov ebx,[esi+30]; xor dl,1; lea ecx,[ebp+ebx+1];
        // add ecx,[esi+18]
        {0x5904D1, 16,
            {0x8B, 0x4E, 0x18, 0x8D, 0x04, 0x98, 0x8B, 0x5E, 0x30, 0x03, 0xCD, 0x80, 0xF2, 0x01, 0x03, 0xCB},
            {0x8D, 0x04, 0x98, 0x8B, 0x5E, 0x30, 0x80, 0xF2, 0x01, 0x8D, 0x4C, 0x1D, 0x01, 0x03, 0x4E, 0x18}},
        // Ground pass, entry: mov edx,[esi+30]; mov ebp,[esi+514]; mov edi,[esi+18]; add edx,ebp; add edx,edi
        // -> mov ebp,[esi+514]; mov edi,[esi+18]; lea edx,[ebp+edi+1]; add edx,[esi+30]
        {0x591039, 16,
            {0x8B, 0x56, 0x30, 0x8B, 0xAE, 0x14, 0x05, 0x00, 0x00, 0x8B, 0x7E, 0x18, 0x03, 0xD5, 0x03, 0xD7},
            {0x8B, 0xAE, 0x14, 0x05, 0x00, 0x00, 0x8B, 0x7E, 0x18, 0x8D, 0x54, 0x3D, 0x01, 0x03, 0x56, 0x30}},
        // Ground pass, back edge: mov edx,[esi+30]; lea ebx,[ebx+ecx*4]; mov cl,[esp+13]; add edx,ebp; xor cl,1;
        // add edx,edi -> lea ebx,[ebx+ecx*4]; mov cl,[esp+13]; xor cl,1; lea edx,[ebp+edi+1]; add edx,[esi+30]
        {0x5912BD, 17,
            {0x8B, 0x56, 0x30, 0x8D, 0x1C, 0x8B, 0x8A, 0x4C, 0x24, 0x13, 0x03, 0xD5, 0x80, 0xF1, 0x01, 0x03, 0xD7},
            {0x8D, 0x1C, 0x8B, 0x8A, 0x4C, 0x24, 0x13, 0x80, 0xF1, 0x01, 0x8D, 0x54, 0x3D, 0x01, 0x03, 0x56, 0x30}},
        // Building pass, entry: mov ecx,[esi+30]; mov eax,[esi+514]; mov ebx,[esi+18]; add ecx,eax; add ecx,ebx
        // -> mov eax,[esi+514]; mov ebx,[esi+18]; lea ecx,[eax+ebx+1]; add ecx,[esi+30]
        {0x591611, 16,
            {0x8B, 0x4E, 0x30, 0x8B, 0x86, 0x14, 0x05, 0x00, 0x00, 0x8B, 0x5E, 0x18, 0x03, 0xC8, 0x03, 0xCB},
            {0x8B, 0x86, 0x14, 0x05, 0x00, 0x00, 0x8B, 0x5E, 0x18, 0x8D, 0x4C, 0x18, 0x01, 0x03, 0x4E, 0x30}},
        // Building pass, back edge: mov eax,[esi+30]; xor dl,1; add eax,ecx; mov [esp+14],edi; add eax,ebx
        // -> lea eax,[ecx+ebx+1]; add eax,[esi+30]; xor dl,1; mov [esp+14],edi
        {0x591940, 14,
            {0x8B, 0x46, 0x30, 0x80, 0xF2, 0x01, 0x03, 0xC1, 0x89, 0x7C, 0x24, 0x14, 0x03, 0xC3},
            {0x8D, 0x44, 0x19, 0x01, 0x03, 0x46, 0x30, 0x80, 0xF2, 0x01, 0x89, 0x7C, 0x24, 0x14}},
    };
    static bool attempted = false;
    if (attempted || !city_executable_verified) return;
    attempted = true;
    for (const Site& site : sites) {
        if (std::memcmp(reinterpret_cast<const void*>(site.address), site.original, site.size) != 0) {
            // DIAG(fallback)
            sgl::log_line("City Map bottom band patch skipped: code at 0x%06zx does not match the verified executable",
                static_cast<std::size_t>(site.address));
            return;
        }
    }
    for (const Site& site : sites) {
        auto* const code = reinterpret_cast<std::uint8_t*>(site.address);
        DWORD protection = 0;
        if (!VirtualProtect(code, site.size, PAGE_EXECUTE_READWRITE, &protection)) return;
        std::memcpy(code, site.replacement, site.size);
        DWORD ignored = 0;
        VirtualProtect(code, site.size, protection, &ignored);
        FlushInstructionCache(GetCurrentProcess(), code, site.size);
    }
}

}

void sgl::patch_city_bottom_band() noexcept {
    verify_city_scroll_executable();
    patch_bottom_band();
}
