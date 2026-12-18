#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace sgl {

// Intro and event videos. The game plays them with the stock binkplay.exe (CreateProcessA, then waits for it) and
// asks binkplay to switch the desktop to 640x480 (/d508, or /d408 with /lowintro). That switch changes the desktop
// under the renderer's window, and through GOG's DirectDraw wrapper, which only pretends to switch, binkplay centres
// the video on the desktop height and writes past its 640x480 surface: it stops with an access violation and the game
// waits for it forever. The video launch binding replaces binkplay's display and placement switches instead: no mode
// switch, DIB section output without DirectDraw, a borderless topmost window, and the video scaled to fit the game's
// monitor with its aspect ratio over binkplay's black background. Other processes, and binkplay command lines it does
// not fully understand, start unchanged.

struct VideoSize {
    unsigned width;
    unsigned height;
};

struct VideoPlacement {
    int x;
    int y;
    int width;
    int height;
};

// Width and height from a Bink file header, or nothing when the file is not a readable Bink file.
std::optional<VideoSize> read_bink_size(const std::filesystem::path& file) noexcept;

// The largest placement of a video inside area that keeps its aspect ratio, centred.
VideoPlacement fit_video(VideoSize video, const RECT& area) noexcept;

// True when the program of a command line is binkplay.exe.
bool is_binkplay_command(std::string_view command_line);

// The binkplay command line with its display and placement switches replaced by a fit to area (in binkplay's screen
// coordinates). Nothing when the command line is not a binkplay call this function understands (quotes, no video,
// a video argument after a switch) or when its videos do not all have the same known size. video_size receives each
// video argument as written.
std::optional<std::string> adapt_binkplay_command(std::string_view command_line, const RECT& area,
    const std::function<std::optional<VideoSize>(std::string_view video)>& video_size);

// Binds the game executable's CreateProcessA import. Installed before the game's first video (the intro plays before
// sgl_InitScreen); false when the executable does not import CreateProcessA.
bool install_video_launch_binding() noexcept;
void remove_video_launch_binding() noexcept;

}
