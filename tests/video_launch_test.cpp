#include "video_launch.hpp"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;

constexpr RECT qhd{0, 0, 2560, 1440};

bool same(const sgl::VideoPlacement& actual, const sgl::VideoPlacement& expected) {
    return actual.x == expected.x && actual.y == expected.y && actual.width == expected.width &&
        actual.height == expected.height;
}

// Intro_1-3.bik are 640x480 and sound.cp0 is 640x350, as in the game's files.
std::optional<sgl::VideoSize> game_video(std::string_view video) {
    if (video.rfind("Intro_", 0) == 0) return sgl::VideoSize{640, 480};
    if (video == "sound.cp0") return sgl::VideoSize{640, 350};
    return std::nullopt;
}

bool adapts_to(std::string_view command_line, std::string_view expected) {
    const auto adapted = sgl::adapt_binkplay_command(command_line, qhd, &game_video);
    if (adapted && *adapted == expected) return true;
    std::printf("adapted: %s\nexpected: %.*s\n", adapted ? adapted->c_str() : "(unchanged)",
        static_cast<int>(expected.size()), expected.data());
    return false;
}

bool unchanged(std::string_view command_line) {
    return !sgl::adapt_binkplay_command(command_line, qhd, &game_video);
}

bool write_file(const fs::path& path, std::string_view contents) {
    std::ofstream stream(path, std::ios::binary);
    return static_cast<bool>(stream.write(contents.data(), static_cast<std::streamsize>(contents.size())));
}

std::string read_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

// A minimal Bink header: signature, then width and height at offsets 20 and 24.
std::string bink_header(unsigned width, unsigned height) {
    std::string header(28, '\0');
    header.replace(0, 4, "BIKi");
    for (int byte = 0; byte < 4; ++byte) {
        header[20 + byte] = static_cast<char>((width >> (8 * byte)) & 0xff);
        header[24 + byte] = static_cast<char>((height >> (8 * byte)) & 0xff);
    }
    return header;
}

// Starts command_line through this executable's CreateProcessA import, the same slot the game uses, and returns the
// command line the started copy of this test received.
std::string started_command_line(const fs::path& directory, std::string command_line) {
    const auto received = directory / "received.txt";
    fs::remove(received);
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(nullptr, command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
        return "(not started)";
    WaitForSingleObject(process.hProcess, 10000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return read_file(received);
}

int check_binding() {
    const auto directory = fs::current_path() / "video_launch_test_files";
    fs::create_directories(directory);
    wchar_t self[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return 40;
    fs::copy_file(self, directory / "binkplay.exe", fs::copy_options::overwrite_existing);
    if (!write_file(directory / "event.bik", bink_header(640, 350))) return 41;
    const auto previous = fs::current_path();
    fs::current_path(directory);

    int result = 0;
    const std::string game = "binkplay.exe event.bik /k /r /c /u1 /d508";
    if (!sgl::install_video_launch_binding() || !sgl::install_video_launch_binding()) result = 42;
    if (!result) {
        const auto received = started_command_line(directory, game);
        if (received.rfind("binkplay.exe event.bik /k /r /c /u1 /b2 /i102 /x", 0) != 0 ||
            received.find("/d508") != std::string::npos) {
            std::printf("bound launch received: %s\n", received.c_str());
            result = 43;
        }
    }
    if (!result && started_command_line(directory, "binkplay.exe missing.bik /k /d508") !=
        "binkplay.exe missing.bik /k /d508") result = 44;
    sgl::remove_video_launch_binding();
    if (!result && started_command_line(directory, game) != game) result = 45;
    fs::current_path(previous);
    return result;
}

} // namespace

int main() {
    // Started by check_binding as binkplay.exe: report the received command line.
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) &&
        _wcsicmp(fs::path(self).filename().c_str(), L"binkplay.exe") == 0)
        return write_file("received.txt", GetCommandLineA()) ? 0 : 1;

    if (!sgl::is_binkplay_command("binkplay.exe sound.cp0 /d508") ||
        !sgl::is_binkplay_command("  D:\\Game\\BinkPlay.EXE Intro_1.bik") ||
        sgl::is_binkplay_command("notepad.exe binkplay.exe") || sgl::is_binkplay_command("") ||
        sgl::is_binkplay_command("mybinkplay.exe x.bik")) return 1;

    // 4:3 intro and 640x350 event video on QHD, Full HD and a monitor left of the primary one.
    if (!same(sgl::fit_video({640, 480}, qhd), {320, 0, 1920, 1440})) return 2;
    if (!same(sgl::fit_video({640, 350}, qhd), {0, 20, 2560, 1400})) return 3;
    if (!same(sgl::fit_video({640, 350}, RECT{0, 0, 1920, 1080}), {0, 15, 1920, 1050})) return 4;
    if (!same(sgl::fit_video({640, 480}, RECT{-1280, 0, 0, 1024}), {-1280, 32, 1280, 960})) return 5;

    // The game's two command lines (format strings at 0x698920 and 0x698d38 in the GOG executable).
    if (!adapts_to("binkplay.exe Intro_1.bik Intro_2.bik Intro_3.bik /b2 /k /r /c /z /i101 /x0 /y0 /w-1 /h-1 "
                   "/e10000000 /u1 /d508",
            "binkplay.exe Intro_1.bik Intro_2.bik Intro_3.bik /k /r /c /z /e10000000 /u1 "
            "/b2 /i102 /x320 /y0 /w1920 /h1440")) return 10;
    if (!adapts_to("binkplay.exe sound.cp0 /k /r /c /u1 /d408",
            "binkplay.exe sound.cp0 /k /r /c /u1 /b2 /i102 /x0 /y20 /w2560 /h1400")) return 11;
    // The black background around the fitted video is added when missing.
    if (!adapts_to("binkplay.exe sound.cp0 /K", "binkplay.exe sound.cp0 /K /r /b2 /i102 /x0 /y20 /w2560 /h1400"))
        return 12;

    // Command lines that are not fully understood start unchanged.
    if (!unchanged("\"binkplay.exe\" sound.cp0 /d508")) return 20;
    if (!unchanged("binkplay.exe unknown.bik /d508")) return 21;
    if (!unchanged("binkplay.exe Intro_1.bik sound.cp0 /d508")) return 22;
    if (!unchanged("binkplay.exe /k sound.cp0")) return 23;
    if (!unchanged("binkplay.exe /k /d508")) return 24;
    if (!unchanged("notepad.exe sound.cp0")) return 25;

    // Bink headers.
    const auto directory = fs::current_path() / "video_launch_test_files";
    fs::create_directories(directory);
    if (!write_file(directory / "intro.bik", bink_header(640, 480)) ||
        !write_file(directory / "text.bik", "not a bink file, long enough to hold a header") ||
        !write_file(directory / "short.bik", "BIKi")) return 30;
    const auto intro = sgl::read_bink_size(directory / "intro.bik");
    if (!intro || intro->width != 640 || intro->height != 480) return 31;
    if (sgl::read_bink_size(directory / "text.bik") || sgl::read_bink_size(directory / "short.bik") ||
        sgl::read_bink_size(directory / "missing.bik")) return 32;

    return check_binding();
}
