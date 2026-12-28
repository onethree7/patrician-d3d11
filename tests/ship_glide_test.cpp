#include "ship_glide.hpp"

#include <cmath>
#include <cstdio>

namespace {
constexpr std::int32_t fixed(double value) { return static_cast<std::int32_t>(value * 65536.0); }
bool near(double left, double right) { return std::abs(left - right) < 0.002; }
}

int main() {
    sgl::ShipGlide glide;
    double now = 10;
    std::uint32_t time = 1000;
    double x = 100.25, y = 200.5;
    double last_x = 0;
    // 100 frames per tick of 0.35 s, 1.2 pixels per tick: steps stay small and never go back.
    for (int tick = 0; tick < 24; ++tick) {
        for (int frame = 0; frame < 100; ++frame) {
            glide.begin_frame(time, now);
            const auto offset = glide.offset(3, fixed(x), fixed(y));
            const auto again = glide.offset(3, fixed(x), fixed(y));
            if (offset.x != again.x || offset.y != again.y) return 1;
            const double shown = std::floor(x) + offset.x;
            if (!tick && !near(shown, x)) return 2;
            if (tick >= 16 && (shown < last_x - 0.0001 || shown - last_x > 0.02 || shown > x + 0.002 || shown < x - 3.7)) {
                std::fprintf(stderr, "tick %d frame %d: %.4f after %.4f\n", tick, frame, shown, last_x);
                return 3;
            }
            if (!near(std::floor(y) + offset.y, y)) return 4;
            last_x = shown;
            now += 0.0035;
        }
        ++time;
        x += 1.2;
    }
    // Paused: the ship reaches its place and stays.
    x -= 1.2;
    for (int tick = 0; tick < 4; ++tick) {
        glide.begin_frame(time++, now += 0.35);
        glide.offset(3, fixed(x), fixed(y));
    }
    now += 5;
    glide.begin_frame(time - 1, now);
    if (!near(std::floor(x) + glide.offset(3, fixed(x), fixed(y)).x, x)) return 5;
    // The first tick after a pause keeps the measured duration.
    x += 1.2;
    glide.begin_frame(time - 1, now + 0.995);
    glide.begin_frame(time, now + 1);
    glide.offset(3, fixed(x), fixed(y));
    for (int frame = 1; frame <= 35; ++frame) glide.begin_frame(time, now + 1 + frame * 0.005);
    if (!(std::abs(std::floor(x) + glide.offset(3, fixed(x), fixed(y)).x - (x - 1.07)) < 0.04)) return 6;
    // A jump, a ship not drawn in the previous tick and another loaded game appear at their place.
    glide.begin_frame(++time, now + 1.35);
    if (!near(glide.offset(3, fixed(500.25), fixed(y)).x, 0.25) || !near(glide.offset(9, fixed(7.5), fixed(y)).x, 0.5)) return 7;
    glide.begin_frame(++time, now + 1.7);
    glide.offset(3, fixed(501), fixed(y));
    glide.begin_frame(++time, now + 2.05);
    if (!near(glide.offset(9, fixed(8.5), fixed(y)).x, 0.5)) return 8;
    glide.begin_frame(5, now + 2.4);
    if (!near(glide.offset(3, fixed(501.75), fixed(y)).x, 0.75)) return 9;
    // A pirate's recorded positions: every fourth one is put back on a pixel center, twice against its course. It is
    // shown without turning back and with nearly even steps.
    constexpr double pirate[][2] = {{267.5, 979.5}, {266.276, 979.759}, {265.052, 980.017}, {263.828, 980.276},
        {263.5, 980.5}, {262.327, 980.942}, {261.154, 981.385}, {259.981, 981.827}, {259.5, 981.5}, {258.438, 982.104},
        {257.375, 982.708}, {256.313, 983.312}, {256.5, 983.5}, {255.523, 984.295}, {254.545, 985.091}, {253.568, 985.886},
        {253.5, 985.5}, {252.659, 986.432}, {251.818, 987.364}, {250.977, 988.295}, {250.5, 988.5}, {249.841, 989.523},
        {249.182, 990.545}};
    sgl::ShipGlide patrol;
    double before_x = 0, before_y = 0, shortest = 10, longest = 0;
    int step = 0;
    for (const auto& position : pirate) {
        double shown_x = 0, shown_y = 0;
        for (int frame = 0; frame < 50; ++frame) {
            patrol.begin_frame(100 + step, 50 + step * 0.47 + frame * 0.0094);
            const auto offset = patrol.offset(1, fixed(position[0]), fixed(position[1]));
            shown_x = std::floor(position[0]) + offset.x;
            shown_y = std::floor(position[1]) + offset.y;
            if (step && (shown_x > before_x + 0.001 || shown_y < before_y - 0.001)) return 10;
            if (!frame && step >= 9) {
                static double tick_x = shown_x, tick_y = shown_y;
                if (step > 9) {
                    const double length = std::hypot(shown_x - tick_x, shown_y - tick_y);
                    shortest = std::min(shortest, length);
                    longest = std::max(longest, length);
                }
                tick_x = shown_x;
                tick_y = shown_y;
            }
            before_x = shown_x;
            before_y = shown_y;
        }
        ++step;
    }
    std::printf("Pirate steps per tick: %.3f to %.3f pixels\n", shortest, longest);
    if (shortest < 0.7 || longest > 1.35) return 11;
    // The frame that works out a tick takes four times longer than the others. Ships keep their speed over it.
    sgl::ShipGlide uneven;
    double clock = 5, shown_before = 0, clock_before = 0, slowest = 100, fastest = 0;
    for (int tick = 0; tick < 60; ++tick) {
        const double start = clock;
        clock += 0.066;
        while (clock < start + 0.351) {
            uneven.begin_frame(500 + tick, clock);
            uneven.offset(2, fixed(50 + tick * 1.23), fixed(9.5));
            uneven.begin_frame(500 + tick, clock + 0.0005);
            const double place = 50 + tick * 1.23;
            const double shown = std::floor(place) + uneven.offset(2, fixed(place), fixed(9.5)).x;
            if (tick >= 40) {
                const double speed = (shown - shown_before) / (clock - clock_before);
                slowest = std::min(slowest, speed);
                fastest = std::max(fastest, speed);
            }
            shown_before = shown;
            clock_before = clock;
            clock += 0.015;
        }
        clock = start + 0.351;
    }
    std::printf("Speed over uneven frames: %.2f to %.2f pixels/s\n", slowest, fastest);
    if (slowest < 3.504 * 0.95 || fastest > 3.504 * 1.05) return 12;
    std::puts("Ship glide: continuous motion, pause, jumps and reloads verified.");
    return 0;
}
