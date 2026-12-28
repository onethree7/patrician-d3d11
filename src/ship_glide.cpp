#include "ship_glide.hpp"
#include "diagnostics.hpp"

#include <windows.h>

#include <cstring>

sgl::ShipDrawOffset sgl::ship_draw_offset;

namespace {

// Sea map ships (0x44cbf0). Two loops over the visible ships, whose indices are at [view + 0x28a4], draw first each
// ship with its flag, convoy number and route bar, then the selection markers. Both start an iteration with a load of
// that list, with the loop counter at [esp + 0x18]; the function leaves through 0x44d305.
constexpr std::uintptr_t ship_loop = 0x44cc55;
constexpr std::uintptr_t marker_loop = 0x44d0a1;
constexpr std::uintptr_t loops_end = 0x44d305;
// Ships coming into or going out of sight (0x4530b0, just before 0x44cbf0) are drawn once more while they fade, from
// the list at [view + 0x28a8]: first each ship with its flag and number (ECX: byte offset of its entry), then the
// markers (EBX: index). At the game's own position such a ship would show as a second one beside the smooth one.
constexpr std::uintptr_t fading_ship_loop = 0x453129;
constexpr std::uintptr_t fading_marker_loop = 0x45368f;
constexpr std::uintptr_t fading_end = 0x45388c;
constexpr std::uintptr_t ships_pointer = 0x6dd7a4;
constexpr std::uintptr_t game_time = 0x6de4b4;
constexpr std::size_t ship_size = 0x180;
constexpr std::size_t ship_x = 0x1c;
constexpr std::size_t ship_y = 0x20;

sgl::ShipGlide glide;

double seconds() noexcept {
    static const double period = [] {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        return 1.0 / static_cast<double>(frequency.QuadPart);
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * period;
}

void __cdecl begin_ship(std::uint32_t ship, std::uint32_t starts_frame) noexcept {
    try {
        if (starts_frame) glide.begin_frame(*reinterpret_cast<const volatile std::uint32_t*>(game_time), seconds());
        const auto* const data = *reinterpret_cast<const std::uint8_t* const*>(ships_pointer) + ship * ship_size;
        std::int32_t x, y;
        std::memcpy(&x, data + ship_x, sizeof(x));
        std::memcpy(&y, data + ship_y, sizeof(y));
        const auto offset = glide.offset(ship, x, y);
        sgl::ship_draw_offset = {true, offset.x, offset.y};
    } catch (...) {
        // Out of memory: the ship is drawn where the game puts it.
        sgl::ship_draw_offset = {};
    }
}

void __cdecl end_ships() noexcept { sgl::ship_draw_offset = {}; }

// Replaces "mov ecx, [esi + 0x28a4]". Every other register is kept.
__declspec(naked) void ship_loop_entry() {
    __asm {
        pushad
        mov ecx, [esp + 0x3c]
        mov eax, [esi + 0x28a4]
        xor edx, edx
        test ecx, ecx
        sete dl
        push edx
        push dword ptr [eax + ecx * 4]
        call begin_ship
        add esp, 8
        popad
        mov ecx, [esi + 0x28a4]
        ret
    }
}

// Replaces "mov eax, [esi + 0x28a4]".
__declspec(naked) void marker_loop_entry() {
    __asm {
        pushad
        mov ecx, [esp + 0x3c]
        mov eax, [esi + 0x28a4]
        push 0
        push dword ptr [eax + ecx * 4]
        call begin_ship
        add esp, 8
        popad
        mov eax, [esi + 0x28a4]
        ret
    }
}

// Replaces "mov ecx, [esp + 0x54]; pop edi", which the stub at the jump's target repeats before returning to 0x44d30a.
__declspec(naked) void loops_end_entry() {
    __asm {
        pushad
        call end_ships
        popad
        mov ecx, [esp + 0x54]
        pop edi
        push 0x44d30a
        ret
    }
}

// Replaces "mov edx, [esi + 0x28a8]". The fading ships are drawn first, so they may start the frame.
__declspec(naked) void fading_ship_loop_entry() {
    __asm {
        pushad
        mov eax, [esi + 0x28a8]
        xor edx, edx
        test ecx, ecx
        sete dl
        push edx
        push dword ptr [eax + ecx]
        call begin_ship
        add esp, 8
        popad
        mov edx, [esi + 0x28a8]
        ret
    }
}

// Replaces "mov ecx, [esi + 0x28a8]".
__declspec(naked) void fading_marker_loop_entry() {
    __asm {
        pushad
        mov eax, [esi + 0x28a8]
        push 0
        push dword ptr [eax + ebx * 4]
        call begin_ship
        add esp, 8
        popad
        mov ecx, [esi + 0x28a8]
        ret
    }
}

// Replaces "mov ecx, [esp + 0x64]; pop edi" and returns to 0x453891.
__declspec(naked) void fading_end_entry() {
    __asm {
        pushad
        call end_ships
        popad
        mov ecx, [esp + 0x64]
        pop edi
        push 0x453891
        ret
    }
}

struct Site {
    std::uintptr_t address;
    std::size_t size;
    std::uint8_t original[6];
    std::uint8_t opcode;
    void (*entry)();
};

}

void sgl::install_smooth_ships() noexcept {
    static bool attempted = false;
    if (attempted) return;
    attempted = true;
    const Site sites[] = {
        {ship_loop, 6, {0x8b, 0x8e, 0xa4, 0x28, 0x00, 0x00}, 0xe8, ship_loop_entry},
        {marker_loop, 6, {0x8b, 0x86, 0xa4, 0x28, 0x00, 0x00}, 0xe8, marker_loop_entry},
        {loops_end, 5, {0x8b, 0x4c, 0x24, 0x54, 0x5f}, 0xe9, loops_end_entry},
        {fading_ship_loop, 6, {0x8b, 0x96, 0xa8, 0x28, 0x00, 0x00}, 0xe8, fading_ship_loop_entry},
        {fading_marker_loop, 6, {0x8b, 0x8e, 0xa8, 0x28, 0x00, 0x00}, 0xe8, fading_marker_loop_entry},
        {fading_end, 5, {0x8b, 0x4c, 0x24, 0x64, 0x5f}, 0xe9, fading_end_entry},
    };
    MEMORY_BASIC_INFORMATION region{};
    const bool mapped = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)) == 0x400000 &&
        VirtualQuery(reinterpret_cast<const void*>(ship_loop), &region, sizeof(region)) == sizeof(region) &&
        region.State == MEM_COMMIT &&
        reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize >= fading_end + 5;
    for (const Site& site : sites) {
        if (!mapped || std::memcmp(reinterpret_cast<const void*>(site.address), site.original, site.size) != 0) {
            // DIAG(fallback)
            log_line("smooth ships skipped: code at 0x%06zx does not match the verified executable",
                static_cast<std::size_t>(site.address));
            return;
        }
    }
    auto* const first = reinterpret_cast<std::uint8_t*>(ship_loop);
    constexpr std::size_t span = fading_end + 5 - ship_loop;
    DWORD protection = 0;
    if (!VirtualProtect(first, span, PAGE_EXECUTE_READWRITE, &protection)) {
        // DIAG(fallback)
        log_line("smooth ships skipped: the game's code cannot be made writable (error %lu)", GetLastError());
        return;
    }
    for (const Site& site : sites) {
        std::uint8_t code[6] = {site.opcode, 0, 0, 0, 0, 0x90};
        const auto relative = reinterpret_cast<std::uintptr_t>(site.entry) - (site.address + 5);
        std::memcpy(code + 1, &relative, 4);
        std::memcpy(reinterpret_cast<void*>(site.address), code, site.size);
    }
    DWORD ignored = 0;
    VirtualProtect(first, span, protection, &ignored);
    FlushInstructionCache(GetCurrentProcess(), first, span);
    // DIAG(info)
    log_line("smooth ships: sea map ship drawing bound");
}
