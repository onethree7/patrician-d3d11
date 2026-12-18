#include "video_launch.hpp"

#include "diagnostics.hpp"
#include "import_slot.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <utility>
#include <vector>

namespace {

using CreateProcessAFunction = BOOL(WINAPI*)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
    LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION);

void** create_process_slot = nullptr;
CreateProcessAFunction original_create_process = nullptr;

std::vector<std::string_view> split_arguments(std::string_view command_line) {
    std::vector<std::string_view> arguments;
    std::size_t position = 0;
    while (position < command_line.size()) {
        const auto start = command_line.find_first_not_of(" \t", position);
        if (start == std::string_view::npos) break;
        const auto end = command_line.find_first_of(" \t", start);
        arguments.push_back(command_line.substr(start, end == std::string_view::npos ? end : end - start));
        position = end == std::string_view::npos ? command_line.size() : end;
    }
    return arguments;
}

bool equal_ignoring_case(std::string_view left, std::string_view right) {
    return left.size() == right.size() && _strnicmp(left.data(), right.data(), left.size()) == 0;
}

// binkplay's display (/D), blit (/B), window style (/I) and placement (/X /Y /W /H) switches: the adapted command line
// sets all of them itself.
bool replaced_switch(std::string_view argument) {
    if (argument.size() < 2) return false;
    switch (argument[1]) {
    case 'b': case 'B': case 'd': case 'D': case 'h': case 'H': case 'i': case 'I':
    case 'w': case 'W': case 'x': case 'X': case 'y': case 'Y': return true;
    default: return false;
    }
}

// The game's window: the largest top-level window of the thread that starts the video. The game hides it while an
// event video plays, but its rectangle still names the monitor.
BOOL CALLBACK find_largest_window(HWND window, LPARAM found) {
    RECT rect{};
    if (!GetWindowRect(window, &rect)) return TRUE;
    const long long area = static_cast<long long>(rect.right - rect.left) * (rect.bottom - rect.top);
    auto& largest = *reinterpret_cast<std::pair<HWND, long long>*>(found);
    if (area > largest.second) largest = {window, area};
    return TRUE;
}

HWND game_window() {
    std::pair<HWND, long long> largest{nullptr, 0};
    EnumThreadWindows(GetCurrentThreadId(), &find_largest_window, reinterpret_cast<LPARAM>(&largest));
    return largest.first;
}

// The monitor of the game's window in binkplay's screen coordinates. binkplay is not DPI aware, so Windows scales its
// coordinates by the system DPI; the game executable may be DPI aware.
bool video_area(HWND game, RECT& area) {
    const HMONITOR monitor = game ? MonitorFromWindow(game, MONITOR_DEFAULTTOPRIMARY)
                                  : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
    const HDC screen = GetDC(nullptr);
    const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 0;
    if (screen) ReleaseDC(nullptr, screen);
    if (dpi <= 0) return false;
    area = {MulDiv(info.rcMonitor.left, 96, dpi), MulDiv(info.rcMonitor.top, 96, dpi),
        MulDiv(info.rcMonitor.right, 96, dpi), MulDiv(info.rcMonitor.bottom, 96, dpi)};
    return area.right > area.left && area.bottom > area.top;
}

BOOL WINAPI game_create_process(LPCSTR application, LPSTR command_line, LPSECURITY_ATTRIBUTES process_attributes,
    LPSECURITY_ATTRIBUTES thread_attributes, BOOL inherit_handles, DWORD flags, LPVOID environment,
    LPCSTR current_directory, LPSTARTUPINFOA startup, LPPROCESS_INFORMATION information) {
    if (!application && command_line && sgl::is_binkplay_command(command_line)) {
        std::optional<std::string> adapted;
        try {
            RECT area{};
            if (video_area(game_window(), area)) {
                const std::filesystem::path directory =
                    current_directory ? std::filesystem::path(current_directory) : std::filesystem::current_path();
                adapted = sgl::adapt_binkplay_command(command_line, area, [&](std::string_view video) {
                    return sgl::read_bink_size(directory / std::filesystem::path(std::string(video)));
                });
            }
        } catch (...) {
            adapted.reset();
        }
        if (adapted) {
            // DIAG(info)
            sgl::log_line("video: %s", adapted->c_str());
            return original_create_process(application, adapted->data(), process_attributes, thread_attributes,
                inherit_handles, flags, environment, current_directory, startup, information);
        }
        // DIAG(fallback)
        sgl::log_line("video started unchanged: %s", command_line);
    }
    return original_create_process(application, command_line, process_attributes, thread_attributes, inherit_handles,
        flags, environment, current_directory, startup, information);
}

}

namespace sgl {

std::optional<VideoSize> read_bink_size(const std::filesystem::path& file) noexcept {
    try {
        std::ifstream stream(file, std::ios::binary);
        unsigned char header[28] = {};
        if (!stream.read(reinterpret_cast<char*>(header), sizeof(header))) return std::nullopt;
        if (std::memcmp(header, "BIK", 3) != 0) return std::nullopt;
        const auto little_endian = [&](std::size_t offset) {
            return static_cast<std::uint32_t>(header[offset]) | static_cast<std::uint32_t>(header[offset + 1]) << 8 |
                static_cast<std::uint32_t>(header[offset + 2]) << 16 |
                static_cast<std::uint32_t>(header[offset + 3]) << 24;
        };
        const auto width = little_endian(20);
        const auto height = little_endian(24);
        if (!width || !height || width > 16384 || height > 16384) return std::nullopt;
        return VideoSize{width, height};
    } catch (...) {
        return std::nullopt;
    }
}

VideoPlacement fit_video(VideoSize video, const RECT& area) noexcept {
    const long long area_width = area.right - area.left;
    const long long area_height = area.bottom - area.top;
    long long width = area_width;
    long long height = area_height;
    if (area_width * video.height <= area_height * video.width)
        height = (area_width * video.height + video.width / 2) / video.width;
    else
        width = (area_height * video.width + video.height / 2) / video.height;
    return {static_cast<int>(area.left + (area_width - width) / 2),
        static_cast<int>(area.top + (area_height - height) / 2), static_cast<int>(width), static_cast<int>(height)};
}

bool is_binkplay_command(std::string_view command_line) {
    const auto arguments = split_arguments(command_line);
    if (arguments.empty()) return false;
    const auto program = arguments.front();
    const auto separator = program.find_last_of("\\/");
    return equal_ignoring_case(separator == std::string_view::npos ? program : program.substr(separator + 1),
        "binkplay.exe");
}

std::optional<std::string> adapt_binkplay_command(std::string_view command_line, const RECT& area,
    const std::function<std::optional<VideoSize>(std::string_view video)>& video_size) {
    if (command_line.find('"') != std::string_view::npos || !is_binkplay_command(command_line)) return std::nullopt;
    const auto arguments = split_arguments(command_line);
    std::optional<VideoSize> size;
    std::string adapted(arguments.front());
    std::string switches;
    bool black_background = false;
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        const auto argument = arguments[index];
        if (argument.front() != '/') {
            if (!switches.empty()) return std::nullopt;
            const auto video = video_size(argument);
            if (!video || (size && (video->width != size->width || video->height != size->height))) return std::nullopt;
            size = video;
            adapted.append(" ").append(argument);
        } else if (!replaced_switch(argument)) {
            black_background = black_background || equal_ignoring_case(argument, "/r");
            switches.append(" ").append(argument);
        }
    }
    if (!size) return std::nullopt;
    if (!black_background) switches.append(" /r");
    const auto placement = fit_video(*size, area);
    char placement_switches[96];
    std::snprintf(placement_switches, sizeof(placement_switches), " /b2 /i102 /x%d /y%d /w%d /h%d", placement.x,
        placement.y, placement.width, placement.height);
    return adapted + switches + placement_switches;
}

bool install_video_launch_binding() noexcept {
    if (create_process_slot) return true;
    void** const slot = find_import_slot(GetModuleHandleW(nullptr), "KERNEL32.dll", "CreateProcessA");
    if (!slot || !*slot) return false;
    original_create_process = reinterpret_cast<CreateProcessAFunction>(*slot);
    if (!write_import_slot(slot, reinterpret_cast<void*>(&game_create_process))) {
        original_create_process = nullptr;
        return false;
    }
    create_process_slot = slot;
    return true;
}

void remove_video_launch_binding() noexcept {
    // A slot that something else has rebound since keeps calling through this binding, so it stays installed.
    if (!create_process_slot || *create_process_slot != reinterpret_cast<void*>(&game_create_process)) return;
    if (!write_import_slot(create_process_slot, reinterpret_cast<void*>(original_create_process))) return;
    create_process_slot = nullptr;
    original_create_process = nullptr;
}

}
