#include "frame_pacer.hpp"

#include <windows.h>
#include <cstdio>
#include <initializer_list>

namespace {
double seconds() {
    LARGE_INTEGER value{}, frequency{};
    QueryPerformanceCounter(&value);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(value.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void work(double duration) {
    const auto end = seconds() + duration;
    while (seconds() < end) YieldProcessor();
}

double measure(unsigned fps, double duration) {
    sgl::set_frame_pace(fps);
    sgl::pace_frame();
    const auto start = seconds();
    const unsigned frames = fps / 2;
    for (unsigned i = 0; i < frames; ++i) {
        work(duration);
        sgl::pace_frame();
    }
    return frames / (seconds() - start);
}
}

int main() {
    // Rates whose frame time is not a whole number of milliseconds, with half of it spent working.
    for (const unsigned fps : {60u, 144u, 239u, 500u}) {
        const auto measured = measure(fps, 0.5 / fps);
        std::printf("limit %u: %.2f fps\n", fps, measured);
        if (measured > fps * 1.005 || measured < fps * 0.97) return 1;
    }
    // Frames slower than the limit are not delayed further.
    const auto slow = measure(239, 0.006);
    std::printf("6 ms frames at limit 239: %.2f fps\n", slow);
    if (slow < 160 || slow > 167.5) return 2;
    // A late frame is not followed by short ones.
    sgl::set_frame_pace(100);
    sgl::pace_frame();
    work(0.035);
    sgl::pace_frame();
    const auto start = seconds();
    sgl::pace_frame();
    if (seconds() - start < 0.0095) return 3;
    return 0;
}
