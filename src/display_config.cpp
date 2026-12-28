#include "display_config.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

std::string_view trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

bool equal_ascii(std::string_view value, std::string_view expected) {
    if (value.size() != expected.size()) return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        char c = value[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c != expected[i]) return false;
    }
    return true;
}

}

std::string sgl::supported_display_size_list() {
    std::string list;
    for (std::size_t index = 0; index < supported_display_size_count; ++index) {
        if (index) list += index + 1 == supported_display_size_count ? " or " : ", ";
        list += std::to_string(supported_display_sizes[index].width) + "x" +
            std::to_string(supported_display_sizes[index].height);
    }
    return list;
}

namespace {
unsigned configured_ui_scale = sgl::ui_scale_unit;

// high_res.ini ui_scale values, from ui_scale_unit to ui_scale_max; the first spelling of each is the one written.
constexpr std::pair<std::string_view, unsigned> ui_scale_settings[] = {{"1", sgl::ui_scale_unit},
    {"1.0", sgl::ui_scale_unit}, {"1.25", 5}, {"1.5", 6}, {"1.75", 7}, {"2", 8}, {"2.0", 8},
    {"2.25", sgl::ui_scale_max}};

std::string_view ui_scale_setting(unsigned ui_scale) noexcept {
    for (const auto& [text, scale] : ui_scale_settings)
        if (scale == ui_scale) return text;
    return {};
}
}

unsigned sgl::active_ui_scale() noexcept { return configured_ui_scale; }

void sgl::set_active_ui_scale(unsigned ui_scale) noexcept { configured_ui_scale = ui_scale ? ui_scale : ui_scale_unit; }

bool sgl::display_config(HWND window, const std::filesystem::path& path, DisplayConfig& config, std::string& error) {
    error.clear();
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (ec) { error = "Cannot inspect high_res.ini: " + ec.message(); return false; }
    DisplayConfig selected{};
    if (!exists) {
        MONITORINFOEXW monitor = {};
        monitor.cbSize = sizeof(monitor);
        const HMONITOR handle = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        if (!window || !IsWindow(window) || !handle || !GetMonitorInfoW(handle, &monitor) ||
            !EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
            error = "Cannot determine the window's display resolution";
            return false;
        }
        selected.size = {mode.dmPelsWidth, mode.dmPelsHeight};
    } else {
        std::ifstream file(path, std::ios::binary);
        if (!file) { error = "Cannot read high_res.ini"; return false; }
        bool in_display = false, has_width = false, has_height = false, has_mode = false, has_max_fps = false,
            has_show_fps = false, has_vsync = false, has_upscaler = false, has_nis_sharpness = false,
            has_ui_scale = false, has_smooth_ships = false;
        std::string line;
        unsigned line_number = 0;
        // An error on the current line; returns false so a check can end the parse with return fail(...).
        const auto fail = [&](const std::string& message) {
            error = "high_res.ini line " + std::to_string(line_number) + ": " + message;
            return false;
        };
        // Marks a setting as given; a second one is an error naming it as written.
        const auto first = [&](bool& present, std::string_view name) {
            if (present) return fail("duplicate setting " + std::string(name));
            present = true;
            return true;
        };
        // A 0/1 setting given once.
        const auto read_flag = [&](std::string_view value, bool& present, bool& flag, const char* name) {
            if (!first(present, name)) return false;
            if (value != "0" && value != "1") return fail(std::string(name) + " must be 0 or 1");
            flag = value == "1";
            return true;
        };
        while (std::getline(file, line)) {
            ++line_number;
            auto text = trim(line);
            if (text.empty() || text.front() == ';' || text.front() == '#') continue;
            if (text.front() == '[' && text.back() == ']') {
                in_display = equal_ascii(text, "[display]");
                continue;
            }
            if (!in_display) continue;
            const auto equal = text.find('=');
            if (equal == std::string_view::npos) return fail("expected key=value");
            const auto key = trim(text.substr(0, equal));
            const auto value = trim(text.substr(equal + 1));
            unsigned* number = nullptr;
            bool* present = nullptr;
            if (equal_ascii(key, "width")) { number = &selected.size.width; present = &has_width; }
            else if (equal_ascii(key, "height")) { number = &selected.size.height; present = &has_height; }
            else if (equal_ascii(key, "mode")) {
                if (!first(has_mode, key)) return false;
                if (equal_ascii(value, "windowed")) selected.mode = DisplayMode::Windowed;
                else if (equal_ascii(value, "borderless")) selected.mode = DisplayMode::Borderless;
                else return fail("mode must be windowed or borderless");
                continue;
            } else if (equal_ascii(key, "upscaler")) {
                if (!first(has_upscaler, key)) return false;
                if (equal_ascii(value, "present_sharp")) selected.upscaler = Upscaler::PresentSharp;
                else if (equal_ascii(value, "nis")) selected.upscaler = Upscaler::Nis;
                else return fail("upscaler must be present_sharp or nis");
                continue;
            } else if (equal_ascii(key, "nis_sharpness")) {
                if (!first(has_nis_sharpness, key)) return false;
                const auto parsed = std::from_chars(value.data(), value.data() + value.size(), selected.nis_sharpness);
                if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
                    selected.nis_sharpness > 100) return fail("nis_sharpness must be 0 to 100");
                continue;
            } else if (equal_ascii(key, "ui_scale")) {
                if (!first(has_ui_scale, key)) return false;
                const auto scale = std::find_if(std::begin(ui_scale_settings), std::end(ui_scale_settings),
                    [&](const auto& entry) { return entry.first == value; });
                if (scale == std::end(ui_scale_settings)) return fail("ui_scale must be 1, 1.25, 1.5, 1.75, 2 or 2.25");
                selected.ui_scale = scale->second;
                continue;
            } else if (equal_ascii(key, "show_fps")) {
                if (!first(has_show_fps, key)) return false;
                if (value != "0" && value != "1" && value != "2") return fail("show_fps must be 0, 1 or 2");
                selected.show_fps = static_cast<unsigned>(value[0] - '0');
                continue;
            } else if (equal_ascii(key, "vsync")) {
                if (!read_flag(value, has_vsync, selected.vsync, "vsync")) return false;
                continue;
            } else if (equal_ascii(key, "smooth_ships")) {
                if (!read_flag(value, has_smooth_ships, selected.smooth_ships, "smooth_ships")) return false;
                continue;
            } else if (equal_ascii(key, "max_fps")) {
                if (!first(has_max_fps, key)) return false;
                unsigned fps = 0;
                const auto parsed = std::from_chars(value.data(), value.data() + value.size(), fps);
                if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
                    (fps != 0 && (fps < 10 || fps > 1000))) return fail("max_fps must be 0 or 10 to 1000");
                selected.max_fps = fps;
                continue;
            } else {
                return fail("unknown display setting '" + std::string(key) + "'");
            }
            if (!first(*present, key)) return false;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), *number);
            if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
                return fail(std::string(key) + " must be a positive integer");
        }
        if (file.bad()) { error = "Cannot read high_res.ini"; return false; }
        if (!has_width || !has_height) { error = "high_res.ini requires [display] width and height"; return false; }
    }
    if (!is_supported_display_size(selected.size)) {
        const auto size = std::to_string(selected.size.width) + "x" + std::to_string(selected.size.height);
        error = (exists ? "high_res.ini sets the unsupported resolution " + size :
            "high_res.ini is missing, and the monitor resolution " + size + " is not a supported game resolution") +
            "; set [display] width and height to " + supported_display_size_list();
        return false;
    }
    config = selected;
    return true;
}

bool sgl::save_display_config(const std::filesystem::path& path, DisplaySize size, DisplayMode mode, unsigned ui_scale,
    std::string& error) {
    error.clear();
    if (path.empty() || !is_supported_display_size(size) || ui_scale_setting(ui_scale).empty() ||
        (mode != DisplayMode::Windowed && mode != DisplayMode::Borderless)) {
        error = "Cannot save unsupported display configuration";
        return false;
    }

    std::filesystem::path temporary;
    HANDLE output = INVALID_HANDLE_VALUE;
    try {
        std::vector<std::string> lines;
        std::error_code filesystem_error;
        if (std::filesystem::exists(path, filesystem_error)) {
            if (filesystem_error) {
                error = "Cannot inspect high_res.ini: " + filesystem_error.message();
                return false;
            }
            std::ifstream input(path, std::ios::binary);
            if (!input) {
                error = "Cannot read high_res.ini before saving";
                return false;
            }
            std::string line;
            while (std::getline(input, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lines.push_back(std::move(line));
            }
            if (input.bad()) {
                error = "Cannot read high_res.ini before saving";
                return false;
            }
        } else if (filesystem_error) {
            error = "Cannot inspect high_res.ini: " + filesystem_error.message();
            return false;
        }

        const auto width_line = "width=" + std::to_string(size.width);
        const auto height_line = "height=" + std::to_string(size.height);
        const auto mode_line = std::string("mode=") + (mode == DisplayMode::Windowed ? "windowed" : "borderless");
        const auto ui_scale_line = "ui_scale=" + std::string(ui_scale_setting(ui_scale));
        std::size_t section_end = lines.size();
        bool found_display = false;
        bool found_width = false;
        bool found_height = false;
        bool found_mode = false;
        // A file without ui_scale keeps the default 1 without the line.
        bool found_ui_scale = ui_scale == ui_scale_unit;
        bool in_display = false;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const auto text = trim(lines[i]);
            if (!text.empty() && text.front() == '[' && text.back() == ']') {
                if (in_display) {
                    section_end = i;
                    break;
                }
                in_display = equal_ascii(text, "[display]");
                if (in_display) {
                    found_display = true;
                }
                continue;
            }
            if (!in_display) continue;
            const auto equal = text.find('=');
            if (equal == std::string_view::npos) continue;
            const auto key = trim(text.substr(0, equal));
            if (equal_ascii(key, "width")) {
                lines[i] = width_line;
                found_width = true;
            } else if (equal_ascii(key, "height")) {
                lines[i] = height_line;
                found_height = true;
            } else if (equal_ascii(key, "mode")) {
                lines[i] = mode_line;
                found_mode = true;
            } else if (equal_ascii(key, "ui_scale")) {
                lines[i] = ui_scale_line;
                found_ui_scale = true;
            }
        }
        if (found_display) {
            auto position = lines.begin() + static_cast<std::ptrdiff_t>(section_end);
            if (!found_width) position = lines.insert(position, width_line) + 1;
            if (!found_height) position = lines.insert(position, height_line) + 1;
            if (!found_mode) position = lines.insert(position, mode_line) + 1;
            if (!found_ui_scale) lines.insert(position, ui_scale_line);
        } else {
            if (!lines.empty() && !lines.back().empty()) lines.emplace_back();
            lines.emplace_back("[display]");
            lines.push_back(width_line);
            lines.push_back(height_line);
            lines.push_back(mode_line);
            if (!found_ui_scale) lines.push_back(ui_scale_line);
        }

        std::string contents;
        for (const auto& line : lines) {
            contents += line;
            contents += "\r\n";
        }

        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            temporary = path;
            temporary += ".tmp." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(attempt);
            output = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_TEMPORARY, nullptr);
            if (output != INVALID_HANDLE_VALUE) break;
            const DWORD code = GetLastError();
            if (code != ERROR_FILE_EXISTS && code != ERROR_ALREADY_EXISTS) {
                error = "Cannot create temporary high_res.ini: " +
                    std::system_category().message(static_cast<int>(code));
                return false;
            }
        }
        if (output == INVALID_HANDLE_VALUE) {
            error = "Cannot create a unique temporary high_res.ini";
            return false;
        }

        std::size_t offset = 0;
        while (offset < contents.size()) {
            const auto remaining = contents.size() - offset;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 1u << 20));
            DWORD written = 0;
            if (!WriteFile(output, contents.data() + offset, chunk, &written, nullptr) || written != chunk) {
                const DWORD code = GetLastError();
                CloseHandle(output);
                output = INVALID_HANDLE_VALUE;
                DeleteFileW(temporary.c_str());
                error = "Cannot write temporary high_res.ini: " + std::system_category().message(static_cast<int>(code));
                return false;
            }
            offset += written;
        }
        if (!FlushFileBuffers(output)) {
            const DWORD code = GetLastError();
            CloseHandle(output);
            output = INVALID_HANDLE_VALUE;
            DeleteFileW(temporary.c_str());
            error = "Cannot flush temporary high_res.ini: " + std::system_category().message(static_cast<int>(code));
            return false;
        }
        CloseHandle(output);
        output = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD code = GetLastError();
            DeleteFileW(temporary.c_str());
            error = "Cannot atomically replace high_res.ini: " + std::system_category().message(static_cast<int>(code));
            return false;
        }
        return true;
    } catch (const std::exception& exception) {
        if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
        if (!temporary.empty()) DeleteFileW(temporary.c_str());
        try { error = std::string("Cannot save high_res.ini: ") + exception.what(); }
        catch (...) { }
        return false;
    } catch (...) {
        if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
        if (!temporary.empty()) DeleteFileW(temporary.c_str());
        error = "Cannot save high_res.ini";
        return false;
    }
}
