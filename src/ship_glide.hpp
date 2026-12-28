#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

namespace sgl {

// Display positions for the sea map's ships. The game moves them once per game tick (about every 350 ms at the slow
// speed) by roughly one pixel and draws them at whole pixels. This draws each ship on the way between its positions at
// past ticks. The game shortens the step at every waypoint and, for pirates, puts the ship back on a pixel center every
// fourth tick, sometimes backwards; the average of four positions evens that out. The picture runs about three ticks
// (up to four pixels) behind; the game's own data is only read.
class ShipGlide {
public:
    struct Offset { float x = 0, y = 0; };

    // Before a frame's first ship; calling it again within the frame changes nothing noticeable. time is the game's tick counter, now a steady clock in seconds.
    void begin_frame(std::uint32_t time, double now) {
        // After another view the clock goes on from where it stopped instead of jumping.
        const double elapsed = std::clamp(now - frame_, 0.0, longest_frame);
        frame_ = now;
        // A tick counter that went back is another loaded game.
        if (!started_ || time < time_) {
            ships_.clear();
            duration_ = 0;
            measured_ = false;
            started_ = true;
            time_ = time;
            changed_ = now;
            phase_ = ++tick_;
            return;
        }
        if (time != time_) {
            const double interval = now - changed_;
            // The map was opened somewhere inside the first tick; the next one is the first to be measured. Longer gaps
            // are a pause or another view. A changed game speed applies at once, jitter is averaged.
            if (measured_ && interval > 0 && interval <= longest_tick)
                duration_ = duration_ > 0 && interval > duration_ * 0.5 && interval < duration_ * 2
                    ? duration_ + (interval - duration_) * 0.25 : interval;
            measured_ = true;
            time_ = time;
            changed_ = now;
            ++tick_;
        }
        if (duration_ <= 0) {
            phase_ = tick_;
            return;
        }
        // The shown tick runs on its own clock. Restarting it at every tick would show the uneven frames around a tick
        // (the game's own work makes that frame about four times longer) as a stutter. It only leans towards its place,
        // a little more than one tick behind, and waits at the last known position when no tick follows.
        const double ideal = std::min<double>(tick_ - 1 + (now - changed_) / duration_ - reserve, tick_);
        const double advance = elapsed / duration_;
        const double error = ideal - (phase_ + advance);
        phase_ = error > 1 ? ideal
            : std::min<double>(phase_ + advance * (1 + std::clamp(error * 0.5, -0.2, 0.2)), tick_);
    }

    // Where to draw a ship, relative to the whole pixel the game uses. x and y are the game's 16.16 position.
    Offset offset(std::size_t index, std::int32_t x, std::int32_t y) {
        if (index >= ships_.size()) ships_.resize(index + 1);
        Ship& ship = ships_[index];
        const Point raw{x / 65536.0, y / 65536.0};
        const Point& last = ship.raw[ship.last];
        if (ship.tick != tick_ || last.x != raw.x || last.y != raw.y) {
            // Only a ship drawn during the previous tick and moved a little glides; others appear at their place.
            if (ship.tick != 0 && ship.tick + 1 == tick_ && std::abs(raw.x - last.x) <= longest_step &&
                std::abs(raw.y - last.y) <= longest_step) {
                ship.last = (ship.last + 1) % kept_ticks;
                ship.raw[ship.last] = raw;
            } else {
                std::fill(std::begin(ship.raw), std::end(ship.raw), raw);
            }
            ship.tick = tick_;
        }
        const double behind = std::clamp(tick_ - phase_, 0.0, kept_ticks - averaged_ticks - 0.001);
        const auto newer = static_cast<unsigned>(behind);
        const double share = behind - newer;
        const Point to = average(ship, newer), from = average(ship, newer + 1);
        return {static_cast<float>(to.x + (from.x - to.x) * share - std::floor(raw.x)),
            static_cast<float>(to.y + (from.y - to.y) * share - std::floor(raw.y))};
    }

private:
    static constexpr double longest_tick = 1.0;
    static constexpr double longest_frame = 0.1;
    static constexpr double longest_step = 16.0;
    // Ticks kept in hand for a late tick, so that the shown clock need not wait for it.
    static constexpr double reserve = 0.25;
    static constexpr unsigned averaged_ticks = 4;
    static constexpr unsigned kept_ticks = 8;
    struct Point { double x = 0, y = 0; };
    struct Ship {
        Point raw[kept_ticks];
        unsigned last = 0;
        std::uint32_t tick = 0;
    };
    // The average position of the averaged_ticks ticks up to the one ago ticks back.
    static Point average(const Ship& ship, unsigned ago) {
        Point sum;
        for (unsigned index = 0; index < averaged_ticks; ++index) {
            const Point& point = ship.raw[(ship.last + 2 * kept_ticks - ago - index) % kept_ticks];
            sum.x += point.x;
            sum.y += point.y;
        }
        return {sum.x / averaged_ticks, sum.y / averaged_ticks};
    }
    std::vector<Ship> ships_;
    std::uint32_t time_ = 0;
    std::uint32_t tick_ = 0;
    double frame_ = 0;
    double changed_ = 0;
    double duration_ = 0;
    // The shown place on the tick axis; tick_ is the newest known position.
    double phase_ = 0;
    bool started_ = false;
    bool measured_ = false;
};

// Set while the game draws one ship of the sea map: the draws to the screen move by (x, y).
struct ShipDrawOffset {
    bool active = false;
    float x = 0, y = 0;
};
extern ShipDrawOffset ship_draw_offset;

// [display] smooth_ships: binds the verified executable's sea map ship drawing; once per process.
void install_smooth_ships() noexcept;

}
