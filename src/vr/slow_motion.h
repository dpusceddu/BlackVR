#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>

namespace vr {

// Each step removes 25% of normal speed. Only the game thread
// advances the ramp. The mixer and sound clock read its current value.
inline std::atomic<int> slow_motion_quarters{0};
inline std::atomic<float> gameplay_rate{1.f};

struct SlowMotion {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start{};
    float from = 1, to = 1;
    bool armed = false;

    float Rate(Clock::time_point now) const {
        if (from == to) return to;
        float seconds = std::chrono::duration<float>(now - start).count();
        float t = std::clamp(seconds / (to < from ? .25f : .40f), 0.f, 1.f);
        if (t == 1) return to;
        return from + (to - from) * t * t * (3 - 2 * t);
    }

    // Require a release after menus, focus changes or enabling the cheat.
    // Reversing mid-ramp starts at the current speed, without a jump.
    bool Update(Clock::time_point now, int quarters, bool playing, bool pressed) {
        if (!playing || !quarters) {
            *this = {};
            return false;
        }
        bool toggle = armed && pressed;
        armed = !pressed;
        if (toggle) {
            from = Rate(now);
            to = to == 1 ? 1.f - quarters * .25f : 1.f;
            start = now;
        }
        return toggle;
    }
};

}  // namespace vr
