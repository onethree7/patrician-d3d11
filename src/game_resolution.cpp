#include "game_resolution.hpp"
#include "archive_reader.hpp"
#include "archive_state.hpp"
#include "diagnostics.hpp"
#include "fast_forward_map.hpp"
#include "frame_pacer.hpp"
#include "unimplemented.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace {
std::uint32_t game_width = 0, game_height = 0;
std::uint8_t* game = nullptr;
bool accelerated_map_loaded = false;
sgl::DisplaySize accelerated_map_source = sgl::original_display_size;
std::uint8_t* accelerated_map_layout = nullptr;
std::uint8_t* accelerated_map_frame = nullptr;
sgl::DisplaySize accelerated_map_layout_size{};
HMODULE aim_map_module = nullptr;
std::uint8_t* original_aim_map_decoder = nullptr;
bool aim_map_hook_installed = false;
// The fast-forward map of one game size (the current one, see sgl::prepare_fast_forward_map) as an encoded BMP. Only
// one is kept: the address space is tight, and a resolution or ui scale change prepares the next one.
std::vector<std::uint8_t> accelerated_map_asset;
sgl::DisplaySize accelerated_map_asset_size{};
// The game size last prepared, and whether the loaded map was made from the game's own sea map. A map prepared before
// the game opened its archive is made at its first use; a sea map that cannot be used leaves the game's 1280x1024 map,
// resampled, in charge for the rest of the session.
sgl::DisplaySize accelerated_map_prepared_size{};
bool accelerated_map_generated = false;
bool accelerated_map_generation_failed = false;
std::filesystem::path game_folder;
void* after_options = nullptr;
void* before_scene = nullptr;
void* after_scene = nullptr;
void* after_sidebar = nullptr;
void* after_top_bar = nullptr;
void* after_top_bar_width = nullptr;
void* after_city_name_1 = nullptr;
void* after_city_name_2 = nullptr;
void* after_city_name_3 = nullptr;
void* after_city_name_area = nullptr;
void* after_cursor_draw = nullptr;
void* after_options_begin = nullptr;
void* after_resolution_label = nullptr;
void* after_ui_scale_title = nullptr;
void* after_ui_scale_label = nullptr;
void* after_color_depth_load = nullptr;
void* after_convoy_route = nullptr;
void* skip_convoy_route = nullptr;
void* original_selection_marker_draw = nullptr;
void* original_fast_forward_layout = nullptr;

// The map renderer resolves each selected ship to its 16-bit convoy leader before this hook.
// Its selection loop runs on the game thread and starts at index zero on every map redraw.
bool __cdecl first_convoy_route(std::uint16_t ship, std::uint32_t index) noexcept {
    static std::array<bool, 65536> seen{};
    if (!index) seen.fill(false);
    if (seen[ship]) return false;
    seen[ship] = true;
    return true;
}

__declspec(naked) void convoy_route_hook() {
    __asm {
        // ESI is the resolved leader; [esp + 34h] is the selection index at this instruction.
        pushfd
        pushad
        mov eax, [esp + 58h]
        push eax
        push esi
        call first_convoy_route
        add esp, 8
        test al, al
        jz duplicate
        popad
        popfd
        mov ebx, dword ptr ds:[6dfc14h]
        jmp [after_convoy_route]
    duplicate:
        popad
        popfd
        jmp [skip_convoy_route]
    }
}

// The original marker call has six cdecl arguments. After it returns, advance the selection loop to its end.
__declspec(naked) void selection_marker_hook() {
    __asm {
        push dword ptr [esp + 18h]
        push dword ptr [esp + 18h]
        push dword ptr [esp + 18h]
        push dword ptr [esp + 18h]
        push dword ptr [esp + 18h]
        push dword ptr [esp + 18h]
        call [original_selection_marker_draw]
        add esp, 18h
        pushfd
        push eax
        mov eax, [esp + 54h]
        dec eax
        mov [esp + 4ch], eax
        pop eax
        popfd
        ret
    }
}

constexpr auto& supported_sizes = sgl::supported_display_sizes;
constexpr std::uint32_t resolution_count = static_cast<std::uint32_t>(sgl::supported_display_size_count);
constexpr std::uint32_t original_resolution =
    static_cast<std::uint32_t>(sgl::display_size_index(sgl::original_display_size));

// The options' resolution row shows "<width> x <height>" for each supported size.
using ResolutionLabel = std::array<char, 16>;

constexpr ResolutionLabel make_resolution_label(sgl::DisplaySize size) noexcept {
    ResolutionLabel label{};
    std::size_t length = 0;
    const auto append_number = [&](unsigned value) {
        char digits[10]{};
        std::size_t count = 0;
        do { digits[count++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
        while (count) label[length++] = digits[--count];
    };
    append_number(size.width);
    for (const char c : {' ', 'x', ' '}) label[length++] = c;
    append_number(size.height);
    return label;
}

constexpr auto make_resolution_labels() noexcept {
    std::array<ResolutionLabel, sgl::supported_display_size_count> labels{};
    for (std::size_t index = 0; index < labels.size(); ++index)
        labels[index] = make_resolution_label(supported_sizes[index]);
    return labels;
}

constexpr auto resolution_labels = make_resolution_labels();
static_assert(resolution_labels[original_resolution][0] == '1' && resolution_labels[original_resolution][11] == 0);
// The label of the selected resolution, read by options_resolution_label_hook.
const char* resolution_label = resolution_labels[original_resolution].data();

// The sidebar filler (adapt_game_chrome) keeps 24 artwork rows at each end.
constexpr unsigned sidebar_filler_edge = 24;
static_assert(sgl::smallest_display_height() > sgl::sidebar_controls_height + 2 * sidebar_filler_edge);

// Build identities. The GOG, Steam and p3-lib modloader executables are the same build: the Steam release wraps it in
// a DRM section that decrypts .text at startup, and the modloader adds an import section. Their unchanged .rdata
// section and link time identify the build; every patch still compares its own bytes in memory before writing.
// Steam's AIM.dll differs from GOG's only in one header byte, so AIM.dll is identified by its code section.
constexpr std::uint32_t executable_timestamp = 0x3f544d3c;
constexpr std::array<std::uint8_t, 32> executable_rdata_sha256 = {
    0x1f,0x5b,0x5a,0xb4,0xb9,0x9f,0x30,0x44,0x2a,0x84,0x75,0xb9,0x97,0xe9,0x2a,0x2c,
    0x26,0x9a,0x0d,0xcf,0x1a,0xab,0xad,0x16,0x46,0xf8,0x96,0xd7,0xe4,0x2b,0xc6,0x5a};
constexpr std::uint32_t aim_timestamp = 0x39d35554;
constexpr std::array<std::uint8_t, 32> aim_text_sha256 = {
    0xe7,0xa3,0xbc,0x55,0xa3,0x12,0xc3,0x47,0xfc,0xf9,0xaf,0x09,0xa2,0xd6,0xac,0xec,
    0x22,0x7b,0xe0,0x5e,0xff,0x41,0x97,0x18,0x60,0x73,0x06,0xe0,0xca,0xa7,0x4d,0x8f};
constexpr std::uint32_t aim_map_decode_call_rva = 0x2984;
constexpr std::array<std::uint8_t, 5> aim_map_decode_call_original = {0xe8,0x47,0x16,0,0};

// The supported display size whose game size at the active ui scale this is; the original size for any other.
std::uint32_t resolution_index(std::uint32_t width, std::uint32_t height) noexcept {
    const auto display = sgl::display_size_for_game({width, height}, sgl::active_ui_scale());
    const auto index = sgl::display_size_index(display);
    return index < resolution_count ? static_cast<std::uint32_t>(index) : original_resolution;
}

// The resolution selected in the options' resolution row.
std::uint32_t pending_resolution = original_resolution;

void select_options_resolution(std::uint32_t index) noexcept {
    pending_resolution = index < resolution_count ? index : original_resolution;
    resolution_label = resolution_labels[pending_resolution].data();
}

// The options dialog's color depth row selects the ui scale: the renderer always outputs 32 bits. The title stays
// English in every language. The row shows the scale that applies at the selected resolution; the requested scale
// returns when a larger resolution is selected again.
constexpr char ui_scale_title[] = "UI scale";
const char* const ui_scale_labels[] = {"100%", "125%", "150%", "175%", "200%", "225%"};
unsigned requested_ui_scale = sgl::ui_scale_unit;
const char* ui_scale_label = ui_scale_labels[0];

unsigned selected_ui_scale() noexcept {
    return (std::min)(requested_ui_scale, sgl::max_ui_scale(supported_sizes[pending_resolution]));
}

void update_ui_scale_label() noexcept {
    ui_scale_label = ui_scale_labels[selected_ui_scale() - sgl::ui_scale_unit];
}

void begin_options_resolution() noexcept {
    select_options_resolution(resolution_index(game_width, game_height));
    requested_ui_scale = sgl::effective_ui_scale(supported_sizes[pending_resolution], sgl::active_ui_scale());
    update_ui_scale_label();
}

void discard_options_resolution() noexcept {
    begin_options_resolution();
}

std::uint32_t __fastcall decrement_options_resolution(void* enumeration, void*) noexcept {
    if (pending_resolution) select_options_resolution(pending_resolution - 1);
    update_ui_scale_label();
    return enumeration ? *reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(enumeration) + 4) : 0;
}

std::uint32_t __fastcall increment_options_resolution(void* enumeration, void*) noexcept {
    if (pending_resolution + 1 < resolution_count) select_options_resolution(pending_resolution + 1);
    update_ui_scale_label();
    return enumeration ? *reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(enumeration) + 4) : 0;
}

// The color depth buttons step the ui scale; the game's color depth stays 32 bits (1).
std::uint32_t __fastcall decrement_options_ui_scale(void*, void*) noexcept {
    const unsigned selected = selected_ui_scale();
    if (selected > sgl::ui_scale_unit) requested_ui_scale = selected - 1;
    update_ui_scale_label();
    return 1;
}

std::uint32_t __fastcall increment_options_ui_scale(void*, void*) noexcept {
    const unsigned selected = selected_ui_scale();
    if (selected < sgl::max_ui_scale(supported_sizes[pending_resolution])) requested_ui_scale = selected + 1;
    update_ui_scale_label();
    return 1;
}

bool resize_accelerated_map_layout() noexcept {
    if (!game || !accelerated_map_loaded) return false;
    auto* const map = *reinterpret_cast<std::uint8_t**>(game + 0x2cba64);
    if (!map) return false;

    auto** const rectangles = *reinterpret_cast<std::uint8_t***>(map + 0x164 + 0xa0);
    if (!rectangles || !rectangles[0]) return false;

    auto* const frame = rectangles[0];
    const sgl::DisplaySize size{game_width, game_height};
    const sgl::FastForwardMapLayoutState state{
        *reinterpret_cast<std::int32_t*>(map + 0x14),
        *reinterpret_cast<std::int32_t*>(map + 0x18),
        *reinterpret_cast<std::uint32_t*>(map + 0x2c),
        *reinterpret_cast<std::uint32_t*>(map + 0x30),
        *reinterpret_cast<std::uint32_t*>(frame + 8),
        *reinterpret_cast<std::uint32_t*>(frame + 0xc)
    };
    const auto* clip = reinterpret_cast<const RECT*>(map + 0x4c);
    const bool clip_active = clip->right > clip->left && clip->bottom > clip->top;
    const bool clip_matches = !clip_active || (clip->left == 0 && clip->top == 0 &&
        clip->right == static_cast<LONG>(size.width) && clip->bottom == static_cast<LONG>(size.height));
    if (map == accelerated_map_layout && frame == accelerated_map_frame &&
        size.width == accelerated_map_layout_size.width &&
        size.height == accelerated_map_layout_size.height &&
        clip_matches && sgl::fast_forward_map_layout_matches(state, size, accelerated_map_source)) return true;

    *reinterpret_cast<std::int32_t*>(map + 0x14) = 0;
    *reinterpret_cast<std::int32_t*>(map + 0x18) = 0;
    *reinterpret_cast<std::uint32_t*>(map + 0x2c) = game_width;
    *reinterpret_cast<std::uint32_t*>(map + 0x30) = game_height;
    *reinterpret_cast<std::uint32_t*>(frame + 8) = accelerated_map_source.width;
    *reinterpret_cast<std::uint32_t*>(frame + 0xc) = accelerated_map_source.height;
    if (clip_active && !clip_matches) {
        const RECT bounds{0, 0, static_cast<LONG>(size.width), static_cast<LONG>(size.height)};
        using SetClip = void (__thiscall*)(void*, const RECT*);
        reinterpret_cast<SetClip>(game + 0xb1ad0)(map, &bounds);
    }
    accelerated_map_layout = map;
    accelerated_map_frame = frame;
    accelerated_map_layout_size = size;
    return true;
}

void __fastcall place_fast_forward_map_ui_element(void* element, void*, std::uint32_t zero, void* animation) {
    using Original = void (__thiscall*)(void*, std::uint32_t, void*);
    if (!original_fast_forward_layout) sgl::unimplemented("fast-forward map layout continuation");
    resize_accelerated_map_layout();
    reinterpret_cast<Original>(original_fast_forward_layout)(element, zero, animation);
    resize_accelerated_map_layout();
}

void __fastcall load_accelerated_map(void* loader, void*, const char* path) {
    using Original = void (__thiscall*)(void*, const char*);
    reinterpret_cast<Original>(game + 0x24f2c1)(loader, path);
    if (path && std::strcmp(path, "./scripts/accelMap.ini") == 0) {
        accelerated_map_loaded = true;
        accelerated_map_layout = nullptr;
        accelerated_map_frame = nullptr;
        accelerated_map_layout_size = {};
        resize_accelerated_map_layout();
    }
}

void set_option_button_enabled(std::uint8_t* button, bool enabled) noexcept {
    if (button[0x41] == static_cast<std::uint8_t>(enabled)) return;
    using SetEnabled = char (__thiscall*)(void*, char);
    reinterpret_cast<SetEnabled>(game + 0xb17f0)(button, static_cast<char>(enabled));
}

// The dialog tests its buttons (array at +0x2a8, 0xe8 bytes each) in order on every update, starting with the
// resolution's decrement button. The game's display-mode list (FUN_00402ba0) enables the resolution and color depth
// buttons for its own modes, so their states are set here from the renderer's selection before each test.
std::uint32_t __fastcall options_button_hit_test(void* button, void* options) noexcept {
    if (!game || !button) return 0;
    auto* const options_bytes = static_cast<std::uint8_t*>(options);
    if (options && button == options_bytes + 0x2a8) {
        const unsigned scale = selected_ui_scale();
        set_option_button_enabled(options_bytes + 0x2a8, pending_resolution != 0);
        set_option_button_enabled(options_bytes + 0x390, pending_resolution + 1 < resolution_count);
        set_option_button_enabled(options_bytes + 0x478, scale > sgl::ui_scale_unit);
        set_option_button_enabled(options_bytes + 0x560,
            scale < sgl::max_ui_scale(supported_sizes[pending_resolution]));
    }

    using Original = std::uint32_t (__thiscall*)(void*);
    return reinterpret_cast<Original>(game + 0xc78b0)(button);
}

__declspec(naked) void options_button_hit_test_hook() {
    __asm {
        mov edx, ebp
        jmp options_button_hit_test
    }
}

void __fastcall cancel_options_resolution(void* options, void*) {
    discard_options_resolution();
    using Original = void (__thiscall*)(void*);
    reinterpret_cast<Original>(game + 0x60250)(options);
}

void __fastcall apply_options_resolution(void* options, void*) noexcept {
    using Original = void (__thiscall*)(void*);
    try {
        reinterpret_cast<Original>(game + 0x5df10)(options);
        std::string error;
        switch (sgl::apply_options_display_resolution(error)) {
        case sgl::DisplayApplyResult::Failed:
            // DIAG(fallback)
            sgl::log_line("resolution change failed: %s", error.c_str());
            discard_options_resolution();
            MessageBoxA(GetForegroundWindow(), error.empty() ?
                "The selected resolution could not be applied; the current size was kept." : error.c_str(),
                "Patrician III", MB_OK | MB_ICONWARNING);
            break;
        case sgl::DisplayApplyResult::AppliedNotSaved:
            // DIAG(fallback)
            sgl::log_line("resolution changed but not saved: %s", error.c_str());
            MessageBoxA(GetForegroundWindow(), error.empty() ?
                "The resolution changed for this session, but high_res.ini could not be saved." : error.c_str(),
                "Patrician III", MB_OK | MB_ICONWARNING);
            break;
        case sgl::DisplayApplyResult::Applied:
            break;
        }
    } catch (...) {
        // DIAG(fallback)
        sgl::log_line("resolution change failed with an exception");
        discard_options_resolution();
        MessageBoxA(GetForegroundWindow(),
            "The selected resolution could not be applied; the current size was kept.",
            "Patrician III", MB_OK | MB_ICONWARNING);
    }
}

__declspec(naked) void options_resolution() {
    __asm {
        push eax
        mov eax, game_width
        mov [esp + 50h], eax
        mov eax, game_height
        mov [esp + 54h], eax
        pop eax
        jmp [after_options]
    }
}

__declspec(naked) void scene_resolution_before() {
    __asm {
        push eax
        mov eax, game_width
        mov [esp + 40h], eax
        mov eax, game_height
        mov [esp + 44h], eax
        pop eax
        jmp [before_scene]
    }
}

__declspec(naked) void scene_resolution_after() {
    __asm {
        push eax
        mov eax, game_width
        mov [esp + 28h], eax
        mov eax, game_height
        mov [esp + 2ch], eax
        pop eax
        jmp [after_scene]
    }
}

std::uint32_t __cdecl layout_width() {
    return std::min(*reinterpret_cast<std::uint32_t*>(game + 0x2dcce0), sgl::original_layout_width);
}

std::uint32_t __cdecl position_sidebar() {
    const auto width = *reinterpret_cast<std::uint32_t*>(game + 0x2dcce0);
    if (width >= sgl::original_layout_width) {
        auto* ui = *reinterpret_cast<std::uint8_t**>(game + 0x2cbb40);
        if (!ui) sgl::unimplemented("game resolution: missing city layout");
        auto** rectangles = *reinterpret_cast<std::uint8_t***>(ui + 0xa90 + 0xa0);
        if (!rectangles || !rectangles[0]) sgl::unimplemented("game resolution: missing city frame");
        *reinterpret_cast<std::uint32_t*>(rectangles[0] + 8) = width - sgl::sidebar_width;
        *reinterpret_cast<std::uint32_t*>(ui + 0xdf0 + 0x20) = width - sgl::sidebar_width;
        auto** sidebar_rectangles = *reinterpret_cast<std::uint8_t***>(ui + 0xdf0 + 0xa0);
        if (!sidebar_rectangles || !sidebar_rectangles[0])
            sgl::unimplemented("game resolution: missing sidebar frame");
        *reinterpret_cast<std::uint32_t*>(sidebar_rectangles[0] + 12) = game_height - sgl::sidebar_controls_height;
    }
    return layout_width();
}

__declspec(naked) void sidebar_layout() {
    __asm {
        push ecx
        push edx
        call position_sidebar
        pop edx
        pop ecx
        jmp [after_sidebar]
    }
}

__declspec(naked) void top_bar_layout() {
    __asm {
        push ecx
        push edx
        call layout_width
        pop edx
        pop ecx
        jmp [after_top_bar]
    }
}

// With a ui scale the top bar is presented that many times larger (PresentLayout), so its contents are laid out
// over 1/scale of the bar's width, as in the original 1280-pixel layout at scale 2.
unsigned top_bar_scale() noexcept {
    const sgl::DisplaySize size{game_width, game_height};
    const auto display = sgl::display_size_for_game(size, sgl::active_ui_scale());
    return display.width ? sgl::effective_ui_scale(display, sgl::active_ui_scale()) : sgl::ui_scale_unit;
}

std::int32_t __cdecl top_bar_content_width(std::int32_t width) noexcept {
    return width < 0 ? width : static_cast<std::int32_t>(sgl::divide_by_ui_scale(static_cast<unsigned>(width),
        top_bar_scale()));
}

// FUN_00429fe0 reads the top bar's width (city frame element +0xa90) into EBP and [esp+0x14].
__declspec(naked) void top_bar_width_hook() {
    __asm {
        push ecx
        push edx
        push eax
        call top_bar_content_width
        add esp, 4
        pop edx
        pop ecx
        mov ebp, eax
        mov dword ptr [esp + 14h], ebp
        jmp [after_top_bar_width]
    }
}

// The top bar centers the city name (FUN_004285c0, three branches) on half the city view's width; with a ui scale
// the bar's contents are laid out over 1/scale of it. city_name_area_hook marks the same center for redrawing.
std::int32_t __cdecl top_bar_center(std::int32_t view_width) noexcept {
    return top_bar_content_width(view_width) / 2;
}

// Each replaces "cdq / sub eax, edx / sar eax, 1 / push eax" after the view width is read into EAX.
#define TOP_BAR_CENTER_HOOK(name, continuation) \
    __declspec(naked) void name() { \
        __asm push ecx \
        __asm push edx \
        __asm push eax \
        __asm call top_bar_center \
        __asm add esp, 4 \
        __asm pop edx \
        __asm pop ecx \
        __asm cdq \
        __asm push eax \
        __asm jmp [continuation] \
    }
TOP_BAR_CENTER_HOOK(city_name_center_hook_1, after_city_name_1)
TOP_BAR_CENTER_HOOK(city_name_center_hook_2, after_city_name_2)
TOP_BAR_CENTER_HOOK(city_name_center_hook_3, after_city_name_3)
#undef TOP_BAR_CENTER_HOOK

// When the name changes, the code at 0x42b475 marks its old area for redrawing around the same center. This replaces
// "cdq / sub eax, edx / mov ecx, eax" before "sar ecx, 1".
__declspec(naked) void city_name_area_hook() {
    __asm {
        push eax
        call top_bar_content_width
        add esp, 4
        cdq
        sub eax, edx
        mov ecx, eax
        jmp [after_city_name_area]
    }
}

bool __cdecl take_cursor_draw(void* object, const std::int32_t* arguments) noexcept {
    sgl::GameCursorDraw draw;
    draw.object = object;
    std::memcpy(draw.arguments, arguments, sizeof(draw.arguments));
    draw.mouse_x = *reinterpret_cast<const std::int32_t*>(0x6dab50);
    draw.mouse_y = *reinterpret_cast<const std::int32_t*>(0x6dab48);
    return sgl::defer_game_cursor(draw);
}

// Replaces "call [ebx + 0x9c]" at 0x4b8e11 (ECX: cursor object; four stack arguments, removed by the callee).
__declspec(naked) void cursor_draw_hook() {
    __asm {
        push ecx
        lea eax, [esp + 4]
        push eax
        push ecx
        call take_cursor_draw
        add esp, 8
        pop ecx
        test al, al
        jnz taken
        call dword ptr [ebx + 9ch]
        jmp [after_cursor_draw]
    taken:
        add esp, 16
        jmp [after_cursor_draw]
    }
}

__declspec(naked) void begin_options_resolution_hook() {
    __asm {
        pushfd
        pushad
        call begin_options_resolution
        popad
        popfd
        mov [ebp + 1b8h], ecx
        jmp [after_options_begin]
    }
}

__declspec(naked) void options_resolution_label_hook() {
    __asm {
        mov edx, resolution_label
        jmp [after_resolution_label]
    }
}

// These replace "mov ecx, [0x69adec]" (the color depth row's title, which translations rewrite) at 0x45eb0d and
// "mov edx, [ecx * 4 + 0x69adf0]" (its "16 bit"/"32 bit" value) at 0x45ef06; both strings are drawn by FUN_004bb3e0.
__declspec(naked) void ui_scale_title_hook() {
    __asm {
        mov ecx, offset ui_scale_title
        jmp [after_ui_scale_title]
    }
}

__declspec(naked) void ui_scale_label_hook() {
    __asm {
        mov edx, ui_scale_label
        jmp [after_ui_scale_label]
    }
}

__declspec(naked) void force_32bit_color_depth_on_load() {
    __asm {
        mov dword ptr [esi + 164h], 1
        jmp [after_color_depth_load]
    }
}

// Original GOG instruction ranges, including the branches skipped by each detour.
const std::uint8_t options_bytes[] = {
    0x8a,0x41,0x1f,0x84,0xc0,0x75,0x12,0xc7,0x44,0x24,0x4c,0x20,0x03,0,0,0xc7,
    0x44,0x24,0x50,0x58,0x02,0,0,0xeb,0x2a,0x3c,0x01,0x75,0x12,0xc7,0x44,0x24,
    0x4c,0,0x04,0,0,0xc7,0x44,0x24,0x50,0,0x03,0,0,0xeb,0x14,0x3c,0x02,0x75,
    0x10,0xc7,0x44,0x24,0x4c,0,0x05,0,0,0xc7,0x44,0x24,0x50,0,0x04,0,0};
const std::uint8_t before_bytes[] = {
    0x48,0x74,0x27,0x48,0x74,0x12,0xc7,0x44,0x24,0x3c,0x20,0x03,0,0,0xc7,0x44,
    0x24,0x40,0x58,0x02,0,0,0xeb,0x22,0xc7,0x44,0x24,0x3c,0,0x05,0,0,0xc7,0x44,
    0x24,0x40,0,0x04,0,0,0xeb,0x10,0xc7,0x44,0x24,0x3c,0,0x04,0,0,0xc7,0x44,
    0x24,0x40,0,0x03,0,0};
const std::uint8_t after_bytes[] = {
    0x3b,0xc3,0x75,0x12,0xc7,0x44,0x24,0x24,0x20,0x03,0,0,0xc7,0x44,0x24,0x28,
    0x58,0x02,0,0,0xeb,0x2c,0x83,0xf8,0x01,0x75,0x12,0xc7,0x44,0x24,0x24,0,0x04,
    0,0,0xc7,0x44,0x24,0x28,0,0x03,0,0,0xeb,0x15,0x83,0xf8,0x02,0x75,0x10,0xc7,
    0x44,0x24,0x24,0,0x05,0,0,0xc7,0x44,0x24,0x28,0,0x04,0,0};
const std::uint8_t width_bytes[] = {0xa1,0xe0,0xcc,0x6d,0};
const std::uint8_t top_bar_width_bytes[] = {0x8b,0xe8,0x89,0x6c,0x24,0x14};
const std::uint8_t city_name_center_bytes[] = {0x99,0x2b,0xc2,0xd1,0xf8,0x50};
const std::uint8_t city_name_area_bytes[] = {0x99,0x2b,0xc2,0x8b,0xc8};
const std::uint8_t cursor_draw_bytes[] = {0xff,0x93,0x9c,0x00,0x00,0x00};
// Use the existing 1280-wide accelerated-map layout for every supported wider mode.
constexpr std::uint32_t accelerated_map_width_branch_rva = 0x29ae0;
constexpr std::array<std::uint8_t, 6> accelerated_map_width_branch_original = {
    0x0f,0x85,0xff,0x01,0,0};
constexpr std::array<std::uint8_t, 6> accelerated_map_width_branch_replacement = {
    0x0f,0x82,0xff,0x01,0,0};
// The building views share one animation (*0x6cc7f4: frame array +4, frame count +0x20, current frame +0x1f, slot +0x38),
// which FUN_0046b710 loads for a slot. Closing a tavern released its frames and marked the slot unset (0x5cd4f2-
// 0x5cd503), while the church view (update at 0x5c962a, paint at 0x5c9973 and FUN_0046b6a0) reads the frame array
// without a check and only restarts its animation when the slot is its intro slot: a church shown afterwards wrote
// through a null array (FUN_0046b110). The tavern now keeps the frames, which the next building animation frees when
// it loads its own; the church restarts its animation whenever the slot is not its idle slot (EBP; ESI: intro slot), so
// it never appends its frames to another building's.
struct CodeReplacement {
    std::uint32_t rva;
    std::array<std::uint8_t, 6> original;
    std::array<std::uint8_t, 6> replacement;
    std::size_t length;
};
constexpr std::array<CodeReplacement, 2> code_replacements = {{
    // mov ecx, [0x6cc7f4] (release call and slot reset follow) -> jmp 0x5cd507
    {0x1cd4f2, {0x8b,0x0d,0xf4,0xc7,0x6c,0x00}, {0xeb,0x13,0xf4,0xc7,0x6c,0x00}, 6},
    // cmp eax, esi / jnz -> cmp eax, ebp / jz
    {0x1c962f, {0x3b,0xc6,0x75,0x09}, {0x3b,0xc5,0x74,0x09}, 4},
}};
const std::uint8_t options_begin_bytes[] = {0x89,0x8d,0xb8,0x01,0,0};
const std::uint8_t resolution_label_bytes[] = {0x8b,0x14,0x8d,0x38,0xae,0x69,0};
const std::uint8_t ui_scale_title_bytes[] = {0x8b,0x0d,0xec,0xad,0x69,0};
const std::uint8_t ui_scale_label_bytes[] = {0x8b,0x14,0x8d,0xf0,0xad,0x69,0};
const std::uint8_t color_depth_load_bytes[] = {0x89,0x86,0x64,0x01,0x00,0x00};
const std::uint8_t fast_forward_layout_call_bytes[] = {0xe8,0xc6,0x39,0x0b,0x00};
const std::uint8_t accelerated_map_load_call_bytes[] = {0xe8,0xf7,0x55,0x22,0x00};
const std::uint8_t decrement_call_bytes[] = {0xe8,0x5d,0x3a,0xfa,0xff};
const std::uint8_t increment_call_bytes[] = {0xe8,0xeb,0x39,0xfa,0xff};
const std::uint8_t color_depth_decrement_call_bytes[] = {0xe8,0xbe,0x3a,0xfa,0xff};
const std::uint8_t color_depth_increment_call_bytes[] = {0xe8,0x71,0x3a,0xfa,0xff};
const std::uint8_t options_hit_test_call_bytes[] = {0xe8,0x3a,0x86,0x06,0x00};
const std::uint8_t cancel_escape_call_bytes[] = {0xe8,0x0b,0x10,0,0};
const std::uint8_t cancel_button_call_bytes[] = {0xe8,0x6e,0x01,0,0};
const std::uint8_t apply_button_call_bytes[] = {0xe8,0x52,0xdd,0xff,0xff};
const std::uint8_t convoy_route_bytes[] = {0x8b,0x1d,0x14,0xfc,0x6d,0};
const std::uint8_t convoy_route_skip_bytes[] = {0x8b,0x4c,0x24,0x34,0x8b,0x44,0x24,0x3c};
const std::uint8_t selection_marker_bytes[] = {0xe8,0xba,0xe0,0x06,0x00};

struct Patch {
    std::uint32_t rva;
    const std::uint8_t* original;
    std::size_t length;
    void (*entry)();
    void** continuation;
    bool relative_call = false;
    bool requires_accelerated_map = false;
};
const Patch patches[] = {
    {0x4b3ae, convoy_route_bytes, sizeof(convoy_route_bytes), convoy_route_hook, &after_convoy_route},
    {0x4d271, selection_marker_bytes, sizeof(selection_marker_bytes), selection_marker_hook, nullptr, true},
    {0x12c5, fast_forward_layout_call_bytes, sizeof(fast_forward_layout_call_bytes), reinterpret_cast<void (*)()>(place_fast_forward_map_ui_element), nullptr, true, true},
    {0x23bbd, options_bytes, sizeof(options_bytes), options_resolution, &after_options},
    {0x32d1e, before_bytes, sizeof(before_bytes), scene_resolution_before, &before_scene},
    {0x63fbb, after_bytes, sizeof(after_bytes), scene_resolution_after, &after_scene},
    {0x29ac0, width_bytes, sizeof(width_bytes), sidebar_layout, &after_sidebar},
    {0x29fe0, width_bytes, sizeof(width_bytes), top_bar_layout, &after_top_bar},
    {0x2a012, top_bar_width_bytes, sizeof(top_bar_width_bytes), top_bar_width_hook, &after_top_bar_width},
    {0x28963, city_name_center_bytes, sizeof(city_name_center_bytes), city_name_center_hook_1, &after_city_name_1},
    {0x289b7, city_name_center_bytes, sizeof(city_name_center_bytes), city_name_center_hook_2, &after_city_name_2},
    {0x28ac1, city_name_center_bytes, sizeof(city_name_center_bytes), city_name_center_hook_3, &after_city_name_3},
    {0x2b480, city_name_area_bytes, sizeof(city_name_area_bytes), city_name_area_hook, &after_city_name_area},
    {0xb8e11, cursor_draw_bytes, sizeof(cursor_draw_bytes), cursor_draw_hook, &after_cursor_draw},
    {0x5e6e0, options_begin_bytes, sizeof(options_begin_bytes), begin_options_resolution_hook, &after_options_begin},
    {0x5eec9, resolution_label_bytes, sizeof(resolution_label_bytes), options_resolution_label_hook, &after_resolution_label},
    {0x5eb0d, ui_scale_title_bytes, sizeof(ui_scale_title_bytes), ui_scale_title_hook, &after_ui_scale_title},
    {0x5ef06, ui_scale_label_bytes, sizeof(ui_scale_label_bytes), ui_scale_label_hook, &after_ui_scale_label},
    {0x5cf6e, color_depth_load_bytes, sizeof(color_depth_load_bytes), force_32bit_color_depth_on_load, &after_color_depth_load},
    {0x29cc5, accelerated_map_load_call_bytes, sizeof(accelerated_map_load_call_bytes), reinterpret_cast<void (*)()>(load_accelerated_map), nullptr, true, true},
    {0x5f271, options_hit_test_call_bytes, sizeof(options_hit_test_call_bytes), reinterpret_cast<void (*)()>(options_button_hit_test_hook), nullptr, true},
    {0x5f2ae, decrement_call_bytes, sizeof(decrement_call_bytes), reinterpret_cast<void (*)()>(decrement_options_resolution), nullptr, true},
    {0x5f2d0, increment_call_bytes, sizeof(increment_call_bytes), reinterpret_cast<void (*)()>(increment_options_resolution), nullptr, true},
    {0x5f2dd, color_depth_decrement_call_bytes, sizeof(color_depth_decrement_call_bytes), reinterpret_cast<void (*)()>(decrement_options_ui_scale), nullptr, true},
    {0x5f2ea, color_depth_increment_call_bytes, sizeof(color_depth_increment_call_bytes), reinterpret_cast<void (*)()>(increment_options_ui_scale), nullptr, true},
    {0x5f240, cancel_escape_call_bytes, sizeof(cancel_escape_call_bytes), reinterpret_cast<void (*)()>(cancel_options_resolution), nullptr, true},
    {0x600dd, cancel_button_call_bytes, sizeof(cancel_button_call_bytes), reinterpret_cast<void (*)()>(cancel_options_resolution), nullptr, true},
    {0x601b9, apply_button_call_bytes, sizeof(apply_button_call_bytes), reinterpret_cast<void (*)()>(apply_options_resolution), nullptr, true}
};
constexpr std::size_t patch_start = 0x1000;
// Covers every patched instruction; the tavern's animation release at 0x1cd4f2 is the highest.
constexpr std::size_t patch_end = 0x1cd4f8;
constexpr std::size_t patch_span = patch_end - patch_start;

bool sha256_matches(const unsigned char* data, std::size_t size, const std::array<std::uint8_t, 32>& expected) {
    if (size > std::numeric_limits<ULONG>::max()) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 32> digest{};
    ULONG object_size = 0, written = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    bool success = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &written, 0) >= 0;
    std::vector<unsigned char> object(success ? object_size : 0);
    success = success && BCryptCreateHash(algorithm, &hash, object.data(), object_size, nullptr, 0, 0) >= 0;
    success = success && BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0) >= 0;
    success = success && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return success && digest == expected;
}

// True when the PE file at path has the given link time and its named section's raw data has the expected SHA-256.
bool verified_section(const std::filesystem::path& path, std::uint32_t timestamp, const char* section_name,
    const std::array<std::uint8_t, 32>& expected) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), {});
    if (file.bad() || bytes.size() < sizeof(IMAGE_DOS_HEADER)) return false;
    IMAGE_DOS_HEADER dos{};
    std::memcpy(&dos, bytes.data(), sizeof(dos));
    const auto headers = static_cast<std::size_t>(static_cast<std::uint32_t>(dos.e_lfanew));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || headers > bytes.size() ||
        bytes.size() - headers < sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER)) return false;
    DWORD signature = 0;
    IMAGE_FILE_HEADER header{};
    std::memcpy(&signature, bytes.data() + headers, sizeof(signature));
    std::memcpy(&header, bytes.data() + headers + sizeof(signature), sizeof(header));
    if (signature != IMAGE_NT_SIGNATURE || header.Machine != IMAGE_FILE_MACHINE_I386 || header.TimeDateStamp != timestamp)
        return false;
    const std::size_t table = headers + sizeof(signature) + sizeof(header) + header.SizeOfOptionalHeader;
    for (std::size_t index = 0; index < header.NumberOfSections; ++index) {
        const std::size_t offset = table + index * sizeof(IMAGE_SECTION_HEADER);
        if (offset > bytes.size() || bytes.size() - offset < sizeof(IMAGE_SECTION_HEADER)) return false;
        IMAGE_SECTION_HEADER section{};
        std::memcpy(&section, bytes.data() + offset, sizeof(section));
        if (std::strncmp(reinterpret_cast<const char*>(section.Name), section_name, IMAGE_SIZEOF_SHORT_NAME) != 0)
            continue;
        if (section.PointerToRawData > bytes.size() || bytes.size() - section.PointerToRawData < section.SizeOfRawData)
            return false;
        return sha256_matches(bytes.data() + section.PointerToRawData, section.SizeOfRawData, expected);
    }
    return false;
}

bool verified_executable(const std::filesystem::path& path) {
    return verified_section(path, executable_timestamp, ".rdata", executable_rdata_sha256);
}

constexpr std::size_t map_header_size = 54;

// A bottom-up BMP of the expected size with 8-, 24- or 32-bit pixels inside the image.
bool valid_map_header(const std::uint8_t* header, std::uintmax_t file_size, sgl::DisplaySize expected_size) noexcept {
    std::uint32_t dib_size = 0, pixel_offset = 0;
    std::int32_t width = 0, height = 0;
    std::uint16_t bits_per_pixel = 0;
    std::memcpy(&pixel_offset, header + 10, sizeof(pixel_offset));
    std::memcpy(&dib_size, header + 14, sizeof(dib_size));
    std::memcpy(&width, header + 18, sizeof(width));
    std::memcpy(&height, header + 22, sizeof(height));
    std::memcpy(&bits_per_pixel, header + 28, sizeof(bits_per_pixel));
    return header[0] == 'B' && header[1] == 'M' && dib_size >= 40 && width > 0 && height > 0 &&
        static_cast<std::uint32_t>(width) == expected_size.width &&
        static_cast<std::uint32_t>(height) == expected_size.height &&
        (bits_per_pixel == 8 || bits_per_pixel == 24 || bits_per_pixel == 32) && pixel_offset < file_size;
}

bool is_original_accelerated_map(const char* path, const std::uint8_t* data, long size) noexcept {
    constexpr char map_name[] = "images/Vollansichtskarte1280.bmp";
    if (!path || !data || size < 54) return false;
    const auto path_length = std::strlen(path);
    if (path_length < sizeof(map_name) - 1 ||
        _stricmp(path + path_length - (sizeof(map_name) - 1), map_name) != 0 ||
        data[0] != 'B' || data[1] != 'M') return false;
    std::uint32_t width = 0, height = 0;
    std::memcpy(&width, data + 18, sizeof(width));
    std::memcpy(&height, data + 22, sizeof(height));
    return width == sgl::original_display_size.width && height == sgl::original_display_size.height;
}

int __cdecl decode_accelerated_map(void* image, const char* path, std::uint8_t* data, long size) noexcept {
    using Decoder = int (__cdecl*)(void*, const char*, std::uint8_t*, long);
    auto original = reinterpret_cast<Decoder>(original_aim_map_decoder);
    if (!original) return 0;
    const sgl::DisplaySize current{game_width, game_height};
    if (sgl::image_decoder_active() || sgl::same_size(current, sgl::original_display_size) ||
        !is_original_accelerated_map(path, data, size))
        return original(image, path, data, size);

    const auto* asset = sgl::fast_forward_map_asset(current);
    if (!asset) {
        // This size has no map: decode the game's own map, as without the hook, and lay it out at its size.
        const int result = original(image, path, data, size);
        if (result) sgl::set_fast_forward_map_source_size(sgl::original_display_size);
        return result;
    }
    if (asset->size() > LONG_MAX) return 0;
    const int result = original(image, path, const_cast<std::uint8_t*>(asset->data()), static_cast<long>(asset->size()));
    if (result) sgl::set_fast_forward_map_source_size(current);
    return result;
}

// A bottom-up 8-, 24- or 32-bit BMP resampled (bilinear, pixel centers mapped) to any size, as a new 24-bit BMP.
bool resample_map_asset(const std::vector<std::uint8_t>& source, sgl::DisplaySize size, std::vector<std::uint8_t>& bytes) {
    if (source.size() < map_header_size || !size.width || !size.height) return false;
    std::uint32_t pixel_offset = 0, dib_size = 0, width = 0, colors_used = 0;
    std::int32_t height = 0;
    std::uint16_t bits_per_pixel = 0;
    std::memcpy(&pixel_offset, source.data() + 10, sizeof(pixel_offset));
    std::memcpy(&dib_size, source.data() + 14, sizeof(dib_size));
    std::memcpy(&width, source.data() + 18, sizeof(width));
    std::memcpy(&height, source.data() + 22, sizeof(height));
    std::memcpy(&bits_per_pixel, source.data() + 28, sizeof(bits_per_pixel));
    std::memcpy(&colors_used, source.data() + 46, sizeof(colors_used));
    if (width == 0 || height <= 0 || (bits_per_pixel != 8 && bits_per_pixel != 24 && bits_per_pixel != 32)) return false;
    const std::uint32_t pixel_size = bits_per_pixel / 8u;
    const std::uint64_t source_pitch = (static_cast<std::uint64_t>(width) * pixel_size + 3u) & ~3ull;
    if (pixel_offset + source_pitch * static_cast<std::uint64_t>(height) > source.size()) return false;
    // An 8-bit image's palette (BGRA entries) follows the info header.
    const std::uint8_t* palette = nullptr;
    if (bits_per_pixel == 8) {
        const std::uint64_t palette_offset = 14ull + dib_size;
        const std::uint64_t entries = colors_used ? colors_used : 256u;
        if (entries > 256u || palette_offset + entries * 4u > pixel_offset) return false;
        palette = source.data() + palette_offset;
    }
    const std::uint32_t pitch = (size.width * 3u + 3u) & ~3u;
    const std::uint32_t image_size = pitch * size.height;
    std::vector<std::uint8_t> out(map_header_size + static_cast<std::size_t>(image_size));
    const auto put = [&](std::size_t at, std::uint32_t value, std::size_t length) { std::memcpy(out.data() + at, &value, length); };
    out[0] = 'B';
    out[1] = 'M';
    put(2, static_cast<std::uint32_t>(out.size()), 4);
    put(10, static_cast<std::uint32_t>(map_header_size), 4);
    put(14, 40, 4);
    put(18, size.width, 4);
    put(22, size.height, 4);
    put(26, 1, 2);
    put(28, 24, 2);
    put(34, image_size, 4);
    const auto* pixels = source.data() + pixel_offset;
    // The BGR color of a source pixel; rows are stored bottom-up in both images.
    const auto color = [&](const std::uint8_t* row, std::uint32_t x) noexcept {
        return palette ? palette + row[x] * 4u : row + static_cast<std::size_t>(x) * pixel_size;
    };
    const auto last_row = static_cast<std::uint32_t>(height) - 1;
    const double sx = static_cast<double>(width) / size.width;
    const double sy = static_cast<double>(height) / size.height;
    for (std::uint32_t y = 0; y < size.height; ++y) {
        const double fy = (std::max)(0.0, (y + 0.5) * sy - 0.5);
        const auto y0 = (std::min)(static_cast<std::uint32_t>(fy), last_row);
        const auto y1 = (std::min)(y0 + 1, last_row);
        const double wy = fy - y0;
        const auto* row0 = pixels + y0 * source_pitch;
        const auto* row1 = pixels + y1 * source_pitch;
        auto* row = out.data() + map_header_size + static_cast<std::size_t>(y) * pitch;
        for (std::uint32_t x = 0; x < size.width; ++x) {
            const double fx = (std::max)(0.0, (x + 0.5) * sx - 0.5);
            const auto x0 = (std::min)(static_cast<std::uint32_t>(fx), width - 1);
            const auto x1 = (std::min)(x0 + 1, width - 1);
            const double wx = fx - x0;
            const auto* a = color(row0, x0);
            const auto* b = color(row0, x1);
            const auto* c = color(row1, x0);
            const auto* d = color(row1, x1);
            for (std::uint32_t channel = 0; channel < 3; ++channel) {
                const double top = a[channel] * (1 - wx) + b[channel] * wx;
                const double bottom = c[channel] * (1 - wx) + d[channel] * wx;
                row[x * 3 + channel] = static_cast<std::uint8_t>(top * (1 - wy) + bottom * wy + 0.5);
            }
        }
    }
    bytes = std::move(out);
    return true;
}

void release_map_asset() noexcept {
    accelerated_map_asset.clear();
    accelerated_map_asset.shrink_to_fit();
    accelerated_map_asset_size = {};
    accelerated_map_generated = false;
}

// Reads an image from the game's archive. False while the game has not opened its archive yet.
bool read_game_image(const char* name, std::vector<std::uint8_t>& bytes) {
    void* const archive = sgl::active_archive();
    if (!archive || game_folder.empty()) return false;
    sgl::ArchiveReader reader;
    return SUCCEEDED(reader.initialize(game_folder / L"archiver.dll")) && SUCCEEDED(reader.read(archive, name, bytes));
}

// Makes the map of a game size from the game's own sea map (images/Vollansichtskarte.bmp in the game's archive, the
// full-detail source of the original fast-forward map). False while the game's archive is not open yet, and when the
// sea map cannot be used; the loaded map is then unchanged.
bool generate_map_asset(sgl::DisplaySize size) {
    if (!sgl::active_archive() || game_folder.empty() || accelerated_map_generation_failed) return false;
    std::vector<std::uint8_t> map;
    {
        std::vector<std::uint8_t> sea_map;
        if (!read_game_image("images/Vollansichtskarte.bmp", sea_map) ||
            !sgl::build_fast_forward_map(sea_map, size, map)) {
            accelerated_map_generation_failed = true;
            // DIAG(fallback)
            sgl::log_line("fast-forward map %ux%u: the game's sea map images/Vollansichtskarte.bmp could not be read "
                "or is not the original 2400x1800 image; the game's 1280x1024 map is resampled instead",
                size.width, size.height);
            return false;
        }
    }
    accelerated_map_asset = std::move(map);
    accelerated_map_asset_size = size;
    accelerated_map_generated = true;
    // DIAG(info)
    sgl::log_line("fast-forward map %ux%u: made from the game's sea map", size.width, size.height);
    return true;
}

// Makes the map of a game size the loaded one: made from the game's sea map, or else the game's own 1280x1024 map
// resampled to it. Nothing is loaded while the game's archive is not open; the map is then made at its first use.
// When neither can be read, that size shows the game's own map at its original size.
bool load_map_asset(sgl::DisplaySize size) {
    release_map_asset();
    if (!sgl::active_archive() || game_folder.empty()) return false;
    if (generate_map_asset(size)) return true;
    std::vector<std::uint8_t> original;
    if (read_game_image("images/Vollansichtskarte1280.bmp", original) && original.size() >= map_header_size &&
        valid_map_header(original.data(), original.size(), sgl::original_display_size) &&
        resample_map_asset(original, size, accelerated_map_asset)) {
        accelerated_map_asset_size = size;
        // DIAG(fallback)
        sgl::log_line("fast-forward map %ux%u: resampled from the game's 1280x1024 map", size.width, size.height);
        return true;
    }
    release_map_asset();
    // DIAG(fallback)
    sgl::log_line("fast-forward map %ux%u: could not be made; this size uses the game's 1280x1024 map",
        size.width, size.height);
    return false;
}

bool install_aim_map_hook(const std::filesystem::path& executable, std::string& error) {
    const auto module = GetModuleHandleW(L"AIM.dll");
    if (!module) { error = "Fast-forward map requires the original AIM.dll to be loaded"; return false; }
    std::array<wchar_t, 32768> module_path{};
    const auto path_length = GetModuleFileNameW(module, module_path.data(), static_cast<DWORD>(module_path.size()));
    if (!path_length || path_length == module_path.size()) {
        error = "Fast-forward map cannot resolve the loaded AIM.dll path";
        return false;
    }
    const std::filesystem::path aim_path(module_path.data());
    if (_wcsicmp(aim_path.filename().c_str(), L"AIM.dll") != 0) {
        error = "Fast-forward map loaded an unexpected module name: " + aim_path.filename().string();
        return false;
    }
    if (!verified_section(aim_path, aim_timestamp, ".text", aim_text_sha256)) {
        error = "Fast-forward map AIM.dll code does not match the verified original";
        return false;
    }
    game_folder = executable.parent_path();
    accelerated_map_generation_failed = false;

    auto* const base = reinterpret_cast<std::uint8_t*>(module);
    auto* const call_site = base + aim_map_decode_call_rva;
    if (std::memcmp(call_site, aim_map_decode_call_original.data(), aim_map_decode_call_original.size()) != 0) {
        error = "Fast-forward map: AIM.dll decode call does not match the verified profile";
        release_map_asset();
        return false;
    }
    std::int32_t original_displacement = 0;
    std::memcpy(&original_displacement, call_site + 1, sizeof(original_displacement));
    auto* const original = call_site + aim_map_decode_call_original.size() + original_displacement;
    if (original != base + 0x3fd0) {
        error = "Fast-forward map: AIM.dll decoder target does not match the verified profile";
        release_map_asset();
        return false;
    }
    const auto displacement = reinterpret_cast<std::intptr_t>(&decode_accelerated_map) -
        reinterpret_cast<std::intptr_t>(call_site + aim_map_decode_call_original.size());
    if (displacement < LONG_MIN || displacement > LONG_MAX) {
        error = "Fast-forward map: AIM.dll hook is outside the x86 relative-call range";
        release_map_asset();
        return false;
    }

    DWORD previous_protection = 0;
    if (!VirtualProtect(call_site, aim_map_decode_call_original.size(), PAGE_EXECUTE_READWRITE, &previous_protection)) {
        error = "Fast-forward map: cannot patch the verified AIM.dll decoder call";
        release_map_asset();
        return false;
    }
    const std::uint8_t opcode = 0xe8;
    std::memcpy(call_site, &opcode, sizeof(opcode));
    const auto relative = static_cast<std::int32_t>(displacement);
    std::memcpy(call_site + 1, &relative, sizeof(relative));
    DWORD discarded = 0;
    if (!FlushInstructionCache(GetCurrentProcess(), call_site, aim_map_decode_call_original.size()) ||
        !VirtualProtect(call_site, aim_map_decode_call_original.size(), previous_protection, &discarded)) {
        DWORD restore_protection = 0;
        if (VirtualProtect(call_site, aim_map_decode_call_original.size(), PAGE_EXECUTE_READWRITE, &restore_protection)) {
            std::memcpy(call_site, aim_map_decode_call_original.data(), aim_map_decode_call_original.size());
            FlushInstructionCache(GetCurrentProcess(), call_site, aim_map_decode_call_original.size());
            VirtualProtect(call_site, aim_map_decode_call_original.size(), previous_protection, &discarded);
        }
        error = "Fast-forward map: could not finalize the AIM.dll decoder hook";
        release_map_asset();
        return false;
    }
    aim_map_module = module;
    original_aim_map_decoder = original;
    aim_map_hook_installed = true;
    return true;
}

void remove_aim_map_hook() noexcept {
    if (aim_map_hook_installed && aim_map_module) {
        auto* const call_site = reinterpret_cast<std::uint8_t*>(aim_map_module) + aim_map_decode_call_rva;
        DWORD protection = 0, discarded = 0;
        if (!VirtualProtect(call_site, aim_map_decode_call_original.size(), PAGE_EXECUTE_READWRITE, &protection))
            sgl::unimplemented("fast-forward map: cannot restore AIM.dll decoder call");
        std::memcpy(call_site, aim_map_decode_call_original.data(), aim_map_decode_call_original.size());
        if (!FlushInstructionCache(GetCurrentProcess(), call_site, aim_map_decode_call_original.size()) ||
            !VirtualProtect(call_site, aim_map_decode_call_original.size(), protection, &discarded))
            sgl::unimplemented("fast-forward map: cannot finalize restored AIM.dll decoder call");
    }
    aim_map_hook_installed = false;
    aim_map_module = nullptr;
    original_aim_map_decoder = nullptr;
    release_map_asset();
    accelerated_map_prepared_size = {};
}
}

namespace {
// FUN_004bd180 runs once per frame: if fewer than 20 ms passed since the previous frame it sleeps for the rest,
// otherwise Sleep(1). The accumulated timeGetTime delta drives game time, so the limit sets the frame rate only.
// Bytes: cmp ecx, 20 / jae +0x18 / sub eax, esi / add eax, 20.
constexpr std::size_t frame_limiter_rva = 0xbd1a9;
using FrameLimiterCode = std::array<std::uint8_t, 10>;
constexpr FrameLimiterCode frame_limiter_original{0x83, 0xf9, 0x14, 0x73, 0x18, 0x2b, 0xc6, 0x83, 0xc0, 0x14};
// jmp 0x4bd1ba: skips both waits, the Sleep(1) after a late frame included, and reads the time.
constexpr FrameLimiterCode frame_limiter_removed{0xeb, 0x0f, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};

// Whole milliseconds and Sleep cannot hold a rate such as 239 fps (4 ms plus the overshoot gave about 200), so a set
// limit waits in sgl::pace_frame instead: call pace_frame / jmp 0x4bd1ba, where the game reads the time after its Sleep.
FrameLimiterCode paced_frame_limiter(const std::uint8_t* code) noexcept {
    FrameLimiterCode paced{0xe8, 0, 0, 0, 0, 0xeb, 0x0a, 0x90, 0x90, 0x90};
    const auto offset = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&sgl::pace_frame) -
        reinterpret_cast<std::uintptr_t>(code + 5));
    std::memcpy(paced.data() + 1, &offset, sizeof(offset));
    return paced;
}

bool write_frame_limiter(std::uint8_t* base, const FrameLimiterCode& replacement) noexcept {
    auto* const code = base + frame_limiter_rva;
    FrameLimiterCode current{};
    std::memcpy(current.data(), code, current.size());
    if (current != frame_limiter_original && current != frame_limiter_removed && current != paced_frame_limiter(code))
        return false;
    DWORD protection = 0, discarded = 0;
    if (!VirtualProtect(code, replacement.size(), PAGE_EXECUTE_READWRITE, &protection)) return false;
    std::memcpy(code, replacement.data(), replacement.size());
    const bool flushed = FlushInstructionCache(GetCurrentProcess(), code, replacement.size()) != FALSE;
    return VirtualProtect(code, replacement.size(), protection, &discarded) && flushed;
}
}

bool sgl::game_binding_active() noexcept { return game != nullptr; }

bool sgl::set_game_frame_limit(std::optional<unsigned> max_fps) noexcept {
    if (!game) return true;
    if (!max_fps) return write_frame_limiter(game, frame_limiter_original);
    if (*max_fps == 0) return write_frame_limiter(game, frame_limiter_removed);
    if (*max_fps < 10 || *max_fps > 1000) return false;
    set_frame_pace(*max_fps);
    return write_frame_limiter(game, paced_frame_limiter(game + frame_limiter_rva));
}

bool sgl::install_game_resolution(DisplaySize size, std::string& error) {
    if (game) {
        if (game_width == size.width && game_height == size.height) return true;
        error = "Game resolution is already installed at " + std::to_string(game_width) + "x" +
            std::to_string(game_height) + "; a second screen requested " + std::to_string(size.width) + "x" +
            std::to_string(size.height);
        return false;
    }
    std::array<wchar_t, 32768> path{};
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length == path.size()) { error = "Cannot identify the game executable"; return false; }
    const std::filesystem::path executable(path.data());
    auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    const bool verified = verified_executable(executable);
    if (!verified || base != reinterpret_cast<void*>(0x400000)) {
        // Offscreen SGL comparison programs do not contain the game's layout code.
        if (_wcsnicmp(executable.filename().c_str(), L"Patrician3", 10) != 0) return true;
        char where[32] = {};
        std::snprintf(where, sizeof(where), "%p", static_cast<void*>(base));
        error = executable.filename().u8string() + (verified ?
            std::string(" is loaded at ") + where + " instead of 0x00400000" :
            std::string(" is not the verified Patrician III 1.1 executable (link time and .rdata hash differ)")) +
            ". The renderer supports the GOG and Steam releases, with or without the P3Modding modloader.";
        return false;
    }
    // Usually another mod patched the same code, such as the modloader's high_res mod that this renderer replaces.
    const auto changed_code = [&](const char* feature, std::uint32_t rva) {
        char address[16] = {};
        std::snprintf(address, sizeof(address), "0x%06lx", static_cast<unsigned long>(0x400000 + rva));
        error = std::string(feature) + ": executable code at " + address + " does not match the verified original. "
            "Another mod changed it; remove the modloader's high_res.dll and other display mods from the mods folder.";
        return false;
    };
    for (const auto& patch : patches) {
        if (std::memcmp(base + patch.rva, patch.original, patch.length) != 0)
            return changed_code("Game resolution", static_cast<std::uint32_t>(patch.rva));
    }
    if (std::memcmp(base + 0x4b609, convoy_route_skip_bytes, sizeof(convoy_route_skip_bytes)) != 0)
        return changed_code("Convoy route", 0x4b609);
    if (std::memcmp(base + accelerated_map_width_branch_rva,
            accelerated_map_width_branch_original.data(), accelerated_map_width_branch_original.size()) != 0)
        return changed_code("Fast-forward map", accelerated_map_width_branch_rva);
    for (const auto& replacement : code_replacements) {
        if (std::memcmp(base + replacement.rva, replacement.original.data(), replacement.length) != 0)
            return changed_code("Building animation", static_cast<std::uint32_t>(replacement.rva));
    }
    std::string accelerated_map_error;
    const bool accelerated_map_available = install_aim_map_hook(executable, accelerated_map_error);
    if (!accelerated_map_available) {
        const auto aim_module = GetModuleHandleW(L"AIM.dll");
        if (aim_module && std::memcmp(
            reinterpret_cast<std::uint8_t*>(aim_module) + aim_map_decode_call_rva,
            aim_map_decode_call_original.data(), aim_map_decode_call_original.size()) != 0) {
            error = "Fast-forward map hook could not be installed or safely restored: " + accelerated_map_error;
            return false;
        }
        // DIAG(startup)
        sgl::report_startup_warning("installing the fast-forward map",
            ("Every resolution shows the game's original 1280x1024 map.\n" + accelerated_map_error).c_str());
    }
    std::int32_t fast_forward_layout_displacement = 0;
    std::memcpy(&fast_forward_layout_displacement, base + 0x12c6, sizeof(fast_forward_layout_displacement));
    original_fast_forward_layout = reinterpret_cast<void*>(
        reinterpret_cast<std::intptr_t>(base + 0x12ca) + fast_forward_layout_displacement);
    DWORD code_protection = 0;
    if (!VirtualProtect(base + patch_start, patch_span, PAGE_EXECUTE_READWRITE, &code_protection)) {
        remove_aim_map_hook();
        error = "Cannot make game resolution instructions writable";
        return false;
    }
    game_width = size.width;
    game_height = size.height;
    accelerated_map_source = size;
    game = base;
    skip_convoy_route = base + 0x4b609;
    original_selection_marker_draw = base + 0xbb330;
    for (const auto& patch : patches) {
        if (patch.requires_accelerated_map && !accelerated_map_available) continue;
        if (patch.continuation) *patch.continuation = base + patch.rva + patch.length;
        const auto relative = reinterpret_cast<std::uintptr_t>(patch.entry) -
            reinterpret_cast<std::uintptr_t>(base + patch.rva + 5);
        base[patch.rva] = patch.relative_call ? 0xe8 : 0xe9;
        std::memcpy(base + patch.rva + 1, &relative, 4);
    }
    if (accelerated_map_available) {
        std::memcpy(base + accelerated_map_width_branch_rva,
            accelerated_map_width_branch_replacement.data(), accelerated_map_width_branch_replacement.size());
    }
    for (const auto& replacement : code_replacements)
        std::memcpy(base + replacement.rva, replacement.replacement.data(), replacement.length);
    DWORD discarded = 0;
    if (!FlushInstructionCache(GetCurrentProcess(), base + patch_start, patch_span) ||
        !VirtualProtect(base + patch_start, patch_span, code_protection, &discarded))
        sgl::unimplemented("game resolution: cannot finalize instruction patches");
    prepare_fast_forward_map(size);
    return true;
}

bool sgl::update_game_resolution(DisplaySize size) noexcept {
    if (!is_supported_game_size(size, active_ui_scale())) return false;
    if (game) {
        game_width = size.width;
        game_height = size.height;
        accelerated_map_source = size;
        resize_accelerated_map_layout();
    }
    return true;
}

bool sgl::refresh_accelerated_map_layout() noexcept {
    return resize_accelerated_map_layout();
}

sgl::DisplaySize sgl::current_game_resolution() noexcept {
    return {game_width, game_height};
}

const std::vector<std::uint8_t>* sgl::fast_forward_map_asset(DisplaySize size) noexcept {
    // A map prepared before the game opened its archive is replaced by the generated one at its first use.
    if (aim_map_hook_installed && !accelerated_map_generated && !accelerated_map_generation_failed &&
        same_size(accelerated_map_prepared_size, size) && !same_size(size, original_display_size) && active_archive()) {
        try {
            load_map_asset(size);
        } catch (...) {
            release_map_asset();
            accelerated_map_generation_failed = true;
        }
    }
    return !accelerated_map_asset.empty() && same_size(accelerated_map_asset_size, size) ? &accelerated_map_asset :
        nullptr;
}

void sgl::prepare_fast_forward_map(DisplaySize size) noexcept {
    if (!aim_map_hook_installed) return;
    accelerated_map_prepared_size = size;
    if (fast_forward_map_asset(size)) return;
    // The original size shows the game's own map.
    if (same_size(size, original_display_size)) {
        release_map_asset();
        return;
    }
    try {
        load_map_asset(size);
    } catch (...) {
        release_map_asset();
        // DIAG(fallback)
        sgl::log_line("fast-forward map %ux%u: could not be prepared; this size uses the game's 1280x1024 map",
            size.width, size.height);
    }
}

sgl::DisplaySize sgl::fast_forward_map_source_size() noexcept {
    return accelerated_map_source;
}

void sgl::set_fast_forward_map_source_size(DisplaySize size) noexcept {
    if (!size.width || !size.height ||
        (size.width == accelerated_map_source.width && size.height == accelerated_map_source.height)) return;
    accelerated_map_source = size;
    resize_accelerated_map_layout();
}

void sgl::remove_game_resolution() noexcept {
    if (!game) return;
    write_frame_limiter(game, frame_limiter_original);
    remove_aim_map_hook();
    DWORD protection = 0, discarded = 0;
    if (!VirtualProtect(game + patch_start, patch_span, PAGE_EXECUTE_READWRITE, &protection))
        sgl::unimplemented("game resolution: cannot restore instructions");
    for (const auto& patch : patches) std::memcpy(game + patch.rva, patch.original, 5);
    std::memcpy(game + accelerated_map_width_branch_rva,
        accelerated_map_width_branch_original.data(), accelerated_map_width_branch_original.size());
    for (const auto& replacement : code_replacements)
        std::memcpy(game + replacement.rva, replacement.original.data(), replacement.length);
    if (!FlushInstructionCache(GetCurrentProcess(), game + patch_start, patch_span) ||
        !VirtualProtect(game + patch_start, patch_span, protection, &discarded))
        sgl::unimplemented("game resolution: cannot finalize restored instructions");
    game = nullptr;
    accelerated_map_loaded = false;
    original_fast_forward_layout = nullptr;
    accelerated_map_source = original_display_size;
    accelerated_map_layout = nullptr;
    accelerated_map_frame = nullptr;
    accelerated_map_layout_size = {};
}

namespace {
// The game's UI root (the same object as the city layout above) lists every interface element in 16-byte entries
// at +0x94, with their count at +0xc0 (added by FUN_004b4ce0, removed by FUN_004b4eb0). An entry holds the element
// and, at +4/+8, the screen origin of its position: zero for most elements, the list's corner for the rows of a list
// (the goods buttons of a trade route stop). An element has its position at +0x14/+0x18 and its size at
// +0x2c/+0x30, and is shown while the byte at +0x48 is set. Dialogs, notifications and building pictures are such
// elements over the city or sea view.
struct UiElementRect { std::int32_t left, top, width, height; };
constexpr std::size_t max_ui_elements = 1024;

std::int32_t read_int(const std::uint8_t* object, std::size_t offset) noexcept {
    return *reinterpret_cast<const std::int32_t*>(object + offset);
}

// Copies the shown elements' rectangles. The list belongs to the game thread, which presents the frame.
std::size_t read_shown_ui_elements(const std::uint8_t* root, UiElementRect* result, std::size_t capacity) noexcept {
    std::size_t found = 0;
    __try {
        const auto count = *reinterpret_cast<const std::int32_t*>(root + 0xc0);
        const auto* entries = *reinterpret_cast<const std::uint8_t* const*>(root + 0x94);
        if (count <= 0 || !entries) return 0;
        for (std::int32_t index = 0; index < count && static_cast<std::size_t>(index) < max_ui_elements; ++index) {
            const auto* entry = entries + index * 16;
            const auto* element = *reinterpret_cast<const std::uint8_t* const*>(entry);
            if (!element || !element[0x48]) continue;
            if (found == capacity) break;
            result[found++] = {read_int(entry, 4) + read_int(element, 0x14), read_int(entry, 8) + read_int(element, 0x18),
                read_int(element, 0x2c), read_int(element, 0x30)};
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return found;
}
}

std::size_t sgl::visible_game_windows(std::array<RECT, max_present_windows>& windows) noexcept {
    if (!game || game_width <= sidebar_width || game_height <= top_bar_height) return 0;
    const auto* root = *reinterpret_cast<const std::uint8_t* const*>(game + 0x2cbb40);
    if (!root) return 0;
    static std::array<UiElementRect, max_ui_elements> shown;
    const std::size_t shown_count = read_shown_ui_elements(root, shown.data(), shown.size());
    const LONG view_right = static_cast<LONG>(game_width - sidebar_width);
    const LONG view_top = static_cast<LONG>(top_bar_height);
    const LONG view_bottom = static_cast<LONG>(game_height);
    static std::array<RECT, max_ui_elements> candidates;
    std::size_t candidate_count = 0;
    for (std::size_t index = 0; index < shown_count; ++index) {
        const auto& element = shown[index];
        if (element.width <= 0 || element.height <= 0) continue;
        const RECT rect{element.left, element.top, element.left + element.width, element.top + element.height};
        // Elements inside the sidebar belong to it; a popup reaching from the view into it (a sidebar dropdown) is a
        // window of its own.
        if (rect.left < 0 || rect.top < view_top || rect.left >= view_right ||
            rect.right > static_cast<LONG>(game_width) || rect.bottom > view_bottom) continue;
        // The city and sea views themselves fill the view area.
        if (element.width * 10 >= view_right * 9 && element.height * 10 >= (view_bottom - view_top) * 9) continue;
        candidates[candidate_count++] = rect;
    }
    const auto contains = [](const RECT& outer, const RECT& inner) {
        return outer.left <= inner.left && outer.top <= inner.top && outer.right >= inner.right &&
            outer.bottom >= inner.bottom;
    };
    std::size_t count = 0;
    for (std::size_t index = 0; index < candidate_count; ++index) {
        const RECT& rect = candidates[index];
        bool nested = false;
        for (std::size_t other = 0; other < candidate_count && !nested; ++other) {
            if (other == index || !contains(candidates[other], rect)) continue;
            // Of two identical rectangles, the first one stands for both.
            nested = !contains(rect, candidates[other]) || other < index;
        }
        if (nested) continue;
        // The topmost windows come last; when there are too many, the earliest are dropped.
        if (count == windows.size()) {
            std::copy(windows.begin() + 1, windows.end(), windows.begin());
            --count;
        }
        windows[count++] = rect;
    }
    return count;
}

void sgl::draw_game_cursor(const GameCursorDraw& draw, std::int32_t x, std::int32_t y) noexcept {
    using Draw = void(__thiscall*)(void*, std::int32_t, std::int32_t, std::int32_t, std::int32_t);
    const auto table = *static_cast<const std::uintptr_t*>(draw.object);
    const auto function = *reinterpret_cast<const Draw*>(table + 0x9c);
    function(draw.object, draw.arguments[0], x, y, draw.arguments[3]);
}

void sgl::adapt_game_chrome(const char* name, DecodedImage& image) {
    adapt_game_chrome(name, image, {game_width, game_height});
}

sgl::DisplaySize sgl::pending_game_resolution() noexcept {
    return supported_sizes[pending_resolution];
}

unsigned sgl::pending_ui_scale() noexcept {
    return selected_ui_scale();
}

namespace {
// The sidebar and top bar layouts assume the original art sizes; other sizes mean the game's art was replaced.
[[noreturn]] void unexpected_chrome(const char* name, const sgl::DecodedImage& image, unsigned width, unsigned height) {
    char message[384];
    std::snprintf(message, sizeof(message),
        "game resolution: %s is %ux%u, expected the original %ux%u. The game's art differs from the original "
        "release; a translation or graphics patch may have replaced it.",
        name, image.width, image.height, width, height);
    sgl::unimplemented(message);
}
}

void sgl::adapt_game_chrome(const char* name, DecodedImage& image, DisplaySize size) {
    if (!game || !name) return;
    if (_stricmp(name, "images/HauptscreenE1280.bmp") == 0) {
        if (image.width != 284 || image.height != 424) unexpected_chrome(name, image, 284, 424);
        // Below its controls the sidebar fills the view's height; the buffer holds the tallest supported size so
        // the pixels the game locked stay in place across resolution changes.
        const auto height = size.width >= original_layout_width ? size.height - sidebar_controls_height : 424u;
        if (!image.pixels.empty()) {
            const auto capacity = static_cast<std::uint64_t>(image.pitch) *
                (largest_display_height() - sidebar_controls_height);
            if (capacity > SIZE_MAX) sgl::unimplemented("game resolution: sidebar image capacity");
            try { image.pixels.reserve(static_cast<std::size_t>(capacity)); }
            catch (const std::bad_alloc&) { sgl::unimplemented("game resolution: sidebar image allocation"); }
            catch (const std::length_error&) { sgl::unimplemented("game resolution: sidebar image allocation"); }
        }
        if (!image.pixels.empty()) {
            std::vector<std::uint8_t> pixels(static_cast<std::size_t>(image.pitch) * height);
            constexpr unsigned edge = sidebar_filler_edge;
            for (unsigned y = 0; y < height; ++y) {
                const auto source_y = y < edge ? y : y >= height - edge ? image.height - (height - y) :
                    edge + (y - edge) * (image.height - 2 * edge) / (height - 2 * edge);
                std::memcpy(pixels.data() + static_cast<std::size_t>(y) * image.pitch,
                    image.pixels.data() + static_cast<std::size_t>(source_y) * image.pitch, image.pitch);
            }
            image.pixels.resize(pixels.size());
            std::memcpy(image.pixels.data(), pixels.data(), pixels.size());
        }
        image.height = height;
        return;
    }
    if (_stricmp(name, "images/HauptscreenA1280.bmp") != 0) return;
    if (image.width != 996 || image.height != 42) unexpected_chrome(name, image, 996, 42);
    const auto width = size.width >= original_layout_width ? size.width - sidebar_width : 996u;
    const auto pixel_size = bytes_per_pixel(image.format);
    const auto pitch = (width * pixel_size + 3u) & ~3u;
    if (!image.pixels.empty()) {
        const auto maximum_pitch = ((largest_display_width() - sidebar_width) * pixel_size + 3u) & ~3u;
        const auto capacity = static_cast<std::uint64_t>(maximum_pitch) * image.height;
        if (capacity > SIZE_MAX) sgl::unimplemented("game resolution: top bar image capacity");
        try { image.pixels.reserve(static_cast<std::size_t>(capacity)); }
        catch (const std::bad_alloc&) { sgl::unimplemented("game resolution: top bar image allocation"); }
        catch (const std::length_error&) { sgl::unimplemented("game resolution: top bar image allocation"); }
    }
    if (!image.pixels.empty()) {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(pitch) * image.height);
        constexpr unsigned edge = 24;
        // With a ui scale only the first 1/scale of the bar is presented, enlarged (top_bar_width_hook); the artwork
        // spans that part, repeated over the rest. At 2560x1440 and scale 2 that part has the original width.
        const auto display = sgl::display_size_for_game(size, sgl::active_ui_scale());
        const unsigned scale = display.width ? sgl::effective_ui_scale(display, sgl::active_ui_scale()) :
            sgl::ui_scale_unit;
        const unsigned content = sgl::divide_by_ui_scale(width, scale);
        for (unsigned y = 0; y < image.height; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                const unsigned cx = x % content;
                const auto source_x = cx < edge ? cx : cx >= content - edge ? image.width - (content - cx) :
                    edge + (cx - edge) * (image.width - 2 * edge) / (content - 2 * edge);
                std::memcpy(pixels.data() + static_cast<std::size_t>(y) * pitch + x * pixel_size,
                    image.pixels.data() + static_cast<std::size_t>(y) * image.pitch + source_x * pixel_size,
                    pixel_size);
            }
        }
        image.pixels.resize(pixels.size());
        std::memcpy(image.pixels.data(), pixels.data(), pixels.size());
    }
    image.width = width;
    image.pitch = pitch;
}
