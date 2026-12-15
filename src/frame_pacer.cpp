#include "frame_pacer.hpp"

#include <windows.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace {
LONGLONG frequency = 0, period = 0, previous = 0;
HANDLE timer = nullptr;

LONGLONG ticks() noexcept {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}
}

void sgl::set_frame_pace(unsigned fps) noexcept {
    LARGE_INTEGER value{};
    QueryPerformanceFrequency(&value);
    frequency = value.QuadPart;
    period = fps ? (frequency + fps / 2) / fps : 0;
    previous = 0;
    // Windows 10 1803 and later. Without it the wait uses Sleep. Kept for the life of the process.
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_MODIFY_STATE | SYNCHRONIZE);
}

void __cdecl sgl::pace_frame() noexcept {
    const auto now = ticks();
    const auto due = previous + period;
    if (!previous || now >= due) {
        previous = now;
        return;
    }
    // Waits overshoot by up to about a millisecond (two for Sleep), so they end early and the rest is spun.
    const auto remaining = due - now;
    const auto millisecond = frequency / 1000;
    if (timer && remaining > millisecond) {
        LARGE_INTEGER delay{};
        delay.QuadPart = -((remaining - millisecond) * 10000000 / frequency);
        if (delay.QuadPart < 0 && SetWaitableTimer(timer, &delay, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, INFINITE);
    } else if (!timer && remaining > 2 * millisecond) {
        Sleep(static_cast<DWORD>((remaining - 2 * millisecond) / millisecond));
    }
    while (ticks() < due) YieldProcessor();
    previous = due;
}
