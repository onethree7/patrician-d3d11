#include "presentation.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <utility>

int main() {
    wchar_t directory[MAX_PATH] = {}, filename[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"p3d", 0, filename)) return 1;
    const std::filesystem::path path(filename);
    struct RemoveFile { std::filesystem::path path; ~RemoveFile() { std::error_code error; std::filesystem::remove(path, error); } } remove_file{path};
    const auto write = [&path](const char* text) {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        return static_cast<bool>(output);
    };
    const auto read = [&path]() {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    sgl::DisplayConfig config{};
    std::string error;
    for (const auto resolution : sgl::supported_display_sizes) {
        const auto configuration = "[display]\nwidth=" + std::to_string(resolution.width) +
            "\nheight=" + std::to_string(resolution.height) + "\n";
        if (!write(configuration.c_str()) || !sgl::display_config(GetDesktopWindow(), path, config, error) ||
            config.size.width != resolution.width || config.size.height != resolution.height ||
            config.mode != sgl::DisplayMode::Borderless || config.upscaler != sgl::Upscaler::Nis ||
            config.nis_sharpness != 1) return 2;
    }
    for (const char* invalid : {"[display]\nwidth=800\nheight=600\n", "[display]\nwidth=1024\nheight=768\n",
        "[display]\nwidth=1152\nheight=864\n", "[display]\nwidth=1280\nheight=1023\n",
        "[display]\nwidth=1920\n", "[display]\nwidth=1920\nheight=1081\n",
        "[display]\nwidth=1920\nwidth=1920\nheight=1080\n", "[display]\nwidth=1920x\nheight=1080\n",
        "[display]\nwidth=1920\nheight=1080\nextra=1\n", "[display]\nwidth 1920\nheight=1080\n",
        "[display]\nwidth=\nheight=1080\n", "[display]\nwidth=1920\nheight=1080\nmode=fullscreen\n",
        "[display]\nwidth=1920\nheight=1080\nmode=windowed\nmode=borderless\n",
        "[display]\nwidth=1920\nheight=1080\nmax_fps=5\n", "[display]\nwidth=1920\nheight=1080\nmax_fps=1001\n",
        "[display]\nwidth=1920\nheight=1080\nmax_fps=\n", "[display]\nwidth=1920\nheight=1080\nshow_fps=yes\n", "[display]\nwidth=1920\nheight=1080\nshow_fps=3\n",
        "[display]\nwidth=1920\nheight=1080\nshow_fps=1\nshow_fps=0\n", "[display]\nwidth=1920\nheight=1080\nmax_fps=60\nmax_fps=60\n",
        "[display]\nwidth=1920\nheight=1080\nvsync=2\n", "[display]\nwidth=1920\nheight=1080\nvsync=\n",
        "[display]\nwidth=1920\nheight=1080\nvsync=0\nvsync=0\n"}) {
        if (!write(invalid) || sgl::display_config(GetDesktopWindow(), path, config, error) || error.empty()) return 3;
    }
    // A missing setting has the value of the supplied high_res.ini, which gives every setting.
    {
        std::ifstream input(P3_SUPPLIED_CONFIG, std::ios::binary);
        const std::string supplied((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        for (const char* key : {"width", "height", "mode", "max_fps", "show_fps", "vsync", "upscaler", "nis_sharpness",
            "ui_scale", "smooth_ships"})
            if (supplied.find("\n" + std::string(key) + "=") == std::string::npos) {
                std::fprintf(stderr, "the supplied high_res.ini does not give %s\n", key);
                return 22;
            }
        sgl::DisplayConfig given{}, missing{};
        if (!sgl::display_config(GetDesktopWindow(), P3_SUPPLIED_CONFIG, given, error) ||
            !write("[display]\nwidth=1920\nheight=1080\n") ||
            !sgl::display_config(GetDesktopWindow(), path, missing, error)) return 22;
        if (given.mode != missing.mode || given.max_fps != missing.max_fps || given.show_fps != missing.show_fps ||
            given.vsync != missing.vsync || given.upscaler != missing.upscaler ||
            given.nis_sharpness != missing.nis_sharpness || given.ui_scale != missing.ui_scale ||
            given.smooth_ships != missing.smooth_ships) {
            std::fputs("a default differs from the supplied high_res.ini\n", stderr);
            return 22;
        }
        if (missing.max_fps != 0 || missing.vsync || !missing.smooth_ships) return 22;
    }
    if (!write("[display]\nwidth=1920\nheight=1080\nsmooth_ships=0\n") ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.smooth_ships) return 23;
    config = {};
    // The messages are shown to the player when the game cannot start, so they are pinned word for word.
    const std::pair<const char*, const char*> messages[] = {
        {"[display]\nwidth=1920\nWIDTH=1920\nheight=1080\n", "high_res.ini line 3: duplicate setting WIDTH"},
        {"[display]\nwidth 1920\nheight=1080\n", "high_res.ini line 2: expected key=value"},
        {"[display]\nwidth=\nheight=1080\n", "high_res.ini line 2: width must be a positive integer"},
        {"[display]\nwidth=1920\nheight=1080x\n", "high_res.ini line 3: height must be a positive integer"},
        {"[display]\nwidth=1920\nheight=1080\nmode=fullscreen\n",
            "high_res.ini line 4: mode must be windowed or borderless"},
        {"[display]\nmode=windowed\nMode=windowed\n", "high_res.ini line 3: duplicate setting Mode"},
        {"[display]\nupscaler=fsr\n", "high_res.ini line 2: upscaler must be present_sharp or nis"},
        {"[display]\nupscaler=nis\nupscaler=nis\n", "high_res.ini line 3: duplicate setting upscaler"},
        {"[display]\nnis_sharpness=101\n", "high_res.ini line 2: nis_sharpness must be 0 to 100"},
        {"[display]\nnis_sharpness=5\nnis_sharpness=5\n", "high_res.ini line 3: duplicate setting nis_sharpness"},
        {"[display]\nui_scale=3\n", "high_res.ini line 2: ui_scale must be 1, 1.25, 1.5, 1.75, 2 or 2.25"},
        {"[display]\nui_scale=2\nui_scale=2\n", "high_res.ini line 3: duplicate setting ui_scale"},
        {"[display]\nshow_fps=3\n", "high_res.ini line 2: show_fps must be 0, 1 or 2"},
        {"[display]\nshow_fps=1\nshow_fps=1\n", "high_res.ini line 3: duplicate setting show_fps"},
        {"[display]\nvsync=2\n", "high_res.ini line 2: vsync must be 0 or 1"},
        {"[display]\nsmooth_ships=2\n", "high_res.ini line 2: smooth_ships must be 0 or 1"},
        {"[display]\nsmooth_ships=1\nsmooth_ships=1\n", "high_res.ini line 3: duplicate setting smooth_ships"},
        {"[display]\nVSYNC=0\nvsync=0\n", "high_res.ini line 3: duplicate setting vsync"},
        {"[display]\nmax_fps=5\n", "high_res.ini line 2: max_fps must be 0 or 10 to 1000"},
        {"[display]\nmax_fps=60\nmax_fps=60\n", "high_res.ini line 3: duplicate setting max_fps"},
        {"[display]\nwidth=1920\nheight=1080\nextra=1\n", "high_res.ini line 4: unknown display setting 'extra'"},
        {"[display]\nwidth=1920\n", "high_res.ini requires [display] width and height"},
        {"[display]\nwidth=800\nheight=600\n", "high_res.ini sets the unsupported resolution 800x600; set [display] width "
            "and height to 1280x720, 1280x800, 1280x960, 1280x1024, 1366x768, 1440x900, 1600x900, 1600x1200, 1680x1050, "
            "1920x1080, 1920x1200, 2560x1080, 2560x1440 or 2560x1600"},
    };
    for (const auto& [text, expected] : messages) {
        if (!write(text) || sgl::display_config(GetDesktopWindow(), path, config, error) || error != expected) {
            std::fprintf(stderr, "high_res.ini message: expected \"%s\", got \"%s\"\n", expected, error.c_str());
            return 53;
        }
    }
    for (const auto& [text, expected] : std::array<std::pair<const char*, bool>, 2>{{
        {"[display]\nwidth=1920\nheight=1080\nvsync=0\n", false},
        {"[display]\nwidth=1920\nheight=1080\nvsync=1\n", true}}}) {
        if (!write(text) || !sgl::display_config(GetDesktopWindow(), path, config, error) || config.vsync != expected)
            return 27;
    }
    if (!write("[display]\nwidth=1920\nheight=1080\nvsync=1\n") ||
        !sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error) ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || !config.vsync) return 28;
    if (!write("[display]\nwidth=1920\nheight=1080\nupscaler=nis\n") ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.upscaler != sgl::Upscaler::Nis ||
        !sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Borderless, sgl::ui_scale_unit, error) ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.upscaler != sgl::Upscaler::Nis)
        return 29;
    if (!write("[display]\nwidth=1920\nheight=1080\nupscaler=unknown\n") ||
        sgl::display_config(GetDesktopWindow(), path, config, error) || error.empty()) return 30;
    if (!write("[display]\nwidth=1920\nheight=1080\nupscaler=nis\nupscaler=present_sharp\n") ||
        sgl::display_config(GetDesktopWindow(), path, config, error) || error.empty()) return 31;
    for (const auto& [text, expected] : std::array<std::pair<const char*, unsigned>, 4>{{
        {"[display]\nwidth=1920\nheight=1080\n", 1u},
        {"[display]\nwidth=1920\nheight=1080\nnis_sharpness=0\n", 0u},
        {"[display]\nwidth=1920\nheight=1080\nnis_sharpness=37\n", 37u},
        {"[display]\nwidth=1920\nheight=1080\nnis_sharpness=100\n", 100u}}}) {
        if (!write(text) || !sgl::display_config(GetDesktopWindow(), path, config, error) ||
            config.nis_sharpness != expected ||
            !sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Borderless, sgl::ui_scale_unit, error) ||
            !sgl::display_config(GetDesktopWindow(), path, config, error) || config.nis_sharpness != expected) return 32;
    }
    for (const char* invalid : {"101", "-1", "1.5", "", "20 # comment"}) {
        const auto text = std::string("[display]\nwidth=1920\nheight=1080\nnis_sharpness=") + invalid + "\n";
        if (!write(text.c_str()) || sgl::display_config(GetDesktopWindow(), path, config, error) || error.empty()) return 33;
    }
    if (!write("[display]\nwidth=1920\nheight=1080\nnis_sharpness=20\nnis_sharpness=20\n") ||
        sgl::display_config(GetDesktopWindow(), path, config, error) || error.empty()) return 34;
    if (!write("# comment\n[display]\nwidth=1920\nheight=1080\n #nis_sharpness=100\n") ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.nis_sharpness != 1) return 35;
    if (config.ui_scale != 4) return 50;
    for (const auto& [text, expected] : std::array<std::pair<const char*, unsigned>, 6>{{
        {"[display]\nwidth=2560\nheight=1440\nui_scale=1\n", 4u},
        {"[display]\nwidth=2560\nheight=1440\nui_scale=1.25\n", 5u},
        {"[display]\nwidth=2560\nheight=1440\nui_scale=1.5\n", 6u},
        {"[display]\nwidth=2560\nheight=1440\nui_scale=1.75\n", 7u},
        {"[display]\nwidth=2560\nheight=1440\nui_scale=2\n", 8u},
        {"[display]\nwidth=2560\nheight=1440\nui_scale=2.25\n", 9u}}}) {
        if (!write(text) || !sgl::display_config(GetDesktopWindow(), path, config, error) || config.ui_scale != expected)
            return 51;
    }
    for (const char* invalid : {"[display]\nwidth=2560\nheight=1440\nui_scale=0\n",
        "[display]\nwidth=2560\nheight=1440\nui_scale=3\n", "[display]\nwidth=2560\nheight=1440\nui_scale=\n",
        "[display]\nwidth=2560\nheight=1440\nui_scale=1.3\n", "[display]\nwidth=2560\nheight=1440\nui_scale=2.5\n",
        "[display]\nwidth=2560\nheight=1440\nui_scale=2\nui_scale=2\n"}) {
        if (!write(invalid) || sgl::display_config(GetDesktopWindow(), path, config, error) || error.empty()) return 52;
    }
    // The game's options save the ui scale with the resolution. A file without ui_scale gets the line only for a scale
    // other than 1; an existing line is rewritten in place.
    for (const auto& [before, scale, expected] : std::array<std::tuple<const char*, unsigned, const char*>, 4>{{
        {"[display]\nwidth=1920\nheight=1080\n", sgl::ui_scale_unit,
            "[display]\r\nwidth=2560\r\nheight=1440\r\nmode=borderless\r\n"},
        {"[display]\nwidth=1920\nheight=1080\n", 6u,
            "[display]\r\nwidth=2560\r\nheight=1440\r\nmode=borderless\r\nui_scale=1.5\r\n"},
        {"[display]\nui_scale=2\nwidth=1920\nheight=1080\n", 7u,
            "[display]\r\nui_scale=1.75\r\nwidth=2560\r\nheight=1440\r\nmode=borderless\r\n"},
        {"[display]\nwidth=1920\nheight=1080\nui_scale=2.0\n", sgl::ui_scale_unit,
            "[display]\r\nwidth=2560\r\nheight=1440\r\nui_scale=1\r\nmode=borderless\r\n"}}}) {
        if (!write(before) ||
            !sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Borderless, scale, error) ||
            read() != expected || !sgl::display_config(GetDesktopWindow(), path, config, error) ||
            config.ui_scale != scale) {
            std::fprintf(stderr, "ui_scale save: expected \"%s\", got \"%s\"\n", expected, read().c_str());
            return 54;
        }
    }
    for (const unsigned invalid : {0u, 3u, 10u}) {
        const auto unchanged = read();
        if (sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Borderless, invalid, error) ||
            error.empty() || read() != unchanged) return 55;
    }
    // 2.25x fits only 2560x1440 (1350 rows of sidebar controls); its game surface is 2205x1387.
    static_assert(sgl::game_size_for_display({2560, 1440}, 9).width == 2205 &&
        sgl::game_size_for_display({2560, 1440}, 9).height == 1387 &&
        sgl::game_size_for_display({1920, 1080}, 9).width == 1920);
    // The options offer each display the scales it can show.
    static_assert(sgl::max_ui_scale({2560, 1440}) == 9 && sgl::max_ui_scale({1920, 1080}) == 7 &&
        sgl::max_ui_scale({1600, 900}) == 6 && sgl::max_ui_scale({1280, 1024}) == sgl::ui_scale_unit);
    // Displays only as wide as the original layout, or too short for 1.25x sidebar controls, are never scaled; the
    // taller and wider sizes reach the largest scale their height allows.
    static_assert(sgl::max_ui_scale({1280, 720}) == sgl::ui_scale_unit &&
        sgl::max_ui_scale({1280, 960}) == sgl::ui_scale_unit && sgl::max_ui_scale({1366, 768}) == 5 &&
        sgl::max_ui_scale({1440, 900}) == 6 && sgl::max_ui_scale({1600, 1200}) == 8 &&
        sgl::max_ui_scale({1920, 1200}) == 8 && sgl::max_ui_scale({2560, 1080}) == 7 &&
        sgl::max_ui_scale({2560, 1600}) == 9);
    // Every supported size is its own game size at scale 1, and the options step through them in table order.
    static_assert(sgl::display_size_for_game({1680, 1050}, sgl::ui_scale_unit).height == 1050 &&
        sgl::display_size_index({1280, 720}) == 0 && sgl::display_size_index({2560, 1600}) == 13 &&
        sgl::display_size_index({1024, 768}) == sgl::supported_display_size_count &&
        !sgl::is_supported_display_size({3440, 1440}) && !sgl::is_supported_display_size({3840, 2160}) &&
        sgl::largest_display_width() == 2560 && sgl::largest_display_height() == 1600 &&
        sgl::smallest_display_height() == 720);
    // Only a display tall enough for the doubled sidebar controls makes the game surface smaller.
    static_assert(sgl::game_size_for_display({2560, 1440}, 8).width == 2276 &&
        sgl::game_size_for_display({2560, 1440}, 8).height == 1398);
    static_assert(sgl::game_size_for_display({1920, 1080}, 8).width == 1920 &&
        sgl::game_size_for_display({1280, 1024}, 8).width == 1280 &&
        sgl::game_size_for_display({2560, 1440}, 4).width == 2560);
    static_assert(sgl::display_size_for_game({2276, 1398}, 8).width == 2560 &&
        sgl::is_supported_game_size({1920, 1080}, 8) && !sgl::is_supported_game_size({2276, 1398}, 4) &&
        !sgl::is_supported_game_size({2560, 1440}, 8));
    // Quarter steps: 1.5x at 2560x1440 grows the sidebar by 142 and the top bar by 21 pixels, 1.25x the top bar by
    // 10.5, rounded to 11. 1.5x fits 1920x1080 and 1600x900, 1.75x fits 1920x1080 but not 1600x900; 1280x1024 keeps the
    // original layout and is never scaled.
    static_assert(sgl::game_size_for_display({2560, 1440}, 6).width == 2418 &&
        sgl::game_size_for_display({2560, 1440}, 6).height == 1419 &&
        sgl::game_size_for_display({2560, 1440}, 5).height == 1429 &&
        sgl::game_size_for_display({1920, 1080}, 6).width == 1778 &&
        sgl::game_size_for_display({1280, 1024}, 6).width == 1280 &&
        sgl::game_size_for_display({1600, 900}, 6).width == 1458 &&
        sgl::game_size_for_display({1920, 1080}, 7).width == 1707 &&
        sgl::game_size_for_display({1600, 900}, 7).width == 1600);
    if (!write("[display]\nwidth=1920\nheight=1080\nshow_fps=1\n") ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.show_fps != 1) return 25;
    if (!write("[display]\nwidth=1920\nheight=1080\nshow_fps=2\n") ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.show_fps != 2) return 41;
    for (const auto& [text, expected] : std::array<std::pair<const char*, unsigned>, 3>{{
        {"[display]\nwidth=1920\nheight=1080\nmax_fps=0\n", 0u},
        {"[display]\nwidth=1920\nheight=1080\nmax_fps=144\n", 144u},
        {"[display]\nwidth=1920\nheight=1080\nmax_fps=1000\n", 1000u}}}) {
        if (!write(text) || !sgl::display_config(GetDesktopWindow(), path, config, error) ||
            config.max_fps != expected) return 23;
    }
    if (!write("[display]\nwidth=1920\nheight=1080\nmax_fps=144\n") ||
        !sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error) ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.max_fps != 144)
        return 24;
    if (!write("; keep this comment\n[other]\nvalue=preserved\n[display]\nwidth=1920\nheight=1080\nmode=windowed\n[tail]\nvalue=also preserved\n") ||
        !sgl::save_display_config(path, {2560, 1440}, sgl::DisplayMode::Borderless, sgl::ui_scale_unit, error)) return 13;
    const auto saved = read();
    if (saved.find("; keep this comment\r\n[other]\r\nvalue=preserved\r\n[display]\r\nwidth=2560\r\nheight=1440\r\nmode=borderless\r\n[tail]\r\nvalue=also preserved\r\n") == std::string::npos ||
        !sgl::display_config(GetDesktopWindow(), path, config, error) || config.size.width != 2560 ||
        config.size.height != 1440 || config.mode != sgl::DisplayMode::Borderless) return 14;
    const HANDLE keep_destination_open = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (keep_destination_open == INVALID_HANDLE_VALUE) return 19;
    const bool replaced_open_file = sgl::save_display_config(path, {1920, 1080}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error);
    const auto unchanged = read();
    CloseHandle(keep_destination_open);
    if (replaced_open_file || error.empty() || unchanged != saved) return 20;
    if (sgl::save_display_config(path, {1920, 1201}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error) || error.empty() || read() != saved) return 15;
    if (sgl::save_display_config(path, {1024, 768}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error) || error.empty() || read() != saved) return 17;
    if (sgl::save_display_config(path, {800, 600}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error) || error.empty() || read() != saved) return 18;
    if (sgl::save_display_config(path, {1920, 1080}, static_cast<sgl::DisplayMode>(99), sgl::ui_scale_unit, error) ||
        error.empty() || read() != saved) return 21;
    auto missing_parent = path;
    missing_parent += L".missing-parent\\high_res.ini";
    if (sgl::save_display_config(missing_parent, {1920, 1080}, sgl::DisplayMode::Windowed, sgl::ui_scale_unit, error) || error.empty()) return 16;
    if (!write("[display]\nwidth=1920\nheight=1080\n")) return 4;
    HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 8, 8,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 5;
    MONITORINFO output_monitor = {};
    output_monitor.cbSize = sizeof(output_monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &output_monitor)) return 6;
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
            D3D11_SDK_VERSION, &device, nullptr, nullptr))) return 7;
        sgl::Presentation presentation;
        if (FAILED(presentation.initialize_configured(device.Get(), window, path, error))) return 8;
        const auto render_size = presentation.render_size();
        const auto output_size = presentation.output_size();
        D3D11_TEXTURE2D_DESC desc = {};
        presentation.back_buffer()->GetDesc(&desc);
        if (render_size.width != 1920 || render_size.height != 1080 ||
            output_size.width != static_cast<UINT>(output_monitor.rcMonitor.right - output_monitor.rcMonitor.left) ||
            output_size.height != static_cast<UINT>(output_monitor.rcMonitor.bottom - output_monitor.rcMonitor.top) ||
            desc.Width != output_size.width || desc.Height != output_size.height) return 9;
    }
    // Feature level 10 cannot create the NIS shader; presentation must still work.
    {
        const D3D_FEATURE_LEVEL requested = D3D_FEATURE_LEVEL_10_0;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &requested, 1,
            D3D11_SDK_VERSION, &device, nullptr, &context))) return 36;
        sgl::NisScaler nis;
        if (SUCCEEDED(nis.initialize(device.Get()))) return 37;
        sgl::Presentation presentation;
        if (FAILED(presentation.initialize_configured(device.Get(), window, path, error))) return 38;
        sgl::Compositor compositor;
        if (FAILED(compositor.initialize(device.Get()))) return 39;
        const unsigned pixel = 0xff123456;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data{&pixel, sizeof(pixel), 0};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> source;
        if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) ||
            FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &source)) ||
            FAILED(presentation.draw(context.Get(), compositor, source.Get(), {0, 0, 1, 1}, {0, 0, 1920, 1080})) ||
            FAILED(presentation.present())) return 40;
    }
    const LONG_PTR prior_style = GetWindowLongPtrW(window, GWL_STYLE);
    if (!write("[display]\nwidth=1280\nheight=1024\nmode=windowed\n")) return 22;
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
            D3D11_SDK_VERSION, &device, nullptr, nullptr))) return 23;
        sgl::Presentation presentation;
        if (FAILED(presentation.initialize_configured(device.Get(), window, path, error)) ||
            presentation.display_mode() != sgl::DisplayMode::Windowed) return 24;
        RECT client = {};
        if (!GetClientRect(window, &client) || client.right - client.left != 1280 ||
            client.bottom - client.top != 1024 || (GetWindowLongPtrW(window, GWL_STYLE) & WS_POPUP) ||
            !(GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) || presentation.output_size().width != 1280 ||
            presentation.output_size().height != 1024) return 25;
        presentation.close();
    }
    if (GetWindowLongPtrW(window, GWL_STYLE) != prior_style) return 26;
    DestroyWindow(window);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (ec) return 9;
    if (sgl::display_config(nullptr, path, config, error) || error.empty()) return 12;
    MONITORINFOEXW monitor = {};
    monitor.cbSize = sizeof(monitor);
    const HMONITOR handle = MonitorFromWindow(GetDesktopWindow(), MONITOR_DEFAULTTONEAREST);
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (!handle || !GetMonitorInfoW(handle, &monitor) || !EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 10;
    const bool native_supported = (mode.dmPelsWidth == 1280 && mode.dmPelsHeight == 1024) ||
        (mode.dmPelsWidth == 1600 && mode.dmPelsHeight == 900) ||
        (mode.dmPelsWidth == 1920 && mode.dmPelsHeight == 1080) || (mode.dmPelsWidth == 2560 && mode.dmPelsHeight == 1440);
    const bool selected = sgl::display_config(GetDesktopWindow(), path, config, error);
    if (selected != native_supported || (selected && (config.size.width != mode.dmPelsWidth || config.size.height != mode.dmPelsHeight ||
        config.mode != sgl::DisplayMode::Borderless)) ||
        (!selected && error.empty())) return 11;
    return 0;
}
