// The sound library's millisecond clock steps the time stamp counter since its last call: a focus pause is no time
#include "common/options.h"
#include "vr/slow_motion.h"
#include "xdk/hle.h"

using namespace kernel;

namespace {

constexpr uint32_t kSoundClockMs = 0x2C02A0;
constexpr uint32_t kSoundClockLastTsc = 0x2C02A4;  // low half of the counter at the clock's last step, 0x82266

uint32_t g_pauses_seen = 0;

}  // namespace

// the clock step 0x82210: clock 0x2C02A0 += counter ticks since kSoundClockLastTsc as ms
X86_EXTERN_FUNC(__imp__sub_00082210);
X86_FUNC(sub_00082210) {
    uint32_t pauses = game::g_focus_pauses;
    if (game::g_focus_paused || pauses != g_pauses_seen) {
        W32(kSoundClockLastTsc, uint32_t(x86_rdtsc()));
        g_pauses_seen = pauses;
    }
    // Keep the native TSC baseline in real time. Scale only the elapsed
    // milliseconds used for virtual voices, carrying fractional ms forward.
    float rate = vr::gameplay_rate.load(std::memory_order_relaxed);
    uint32_t before = R32(kSoundClockMs);
    __imp__sub_00082210(ctx, base);
    if (rate != 1.f) {
        static double carry = 0;
        carry += double(R32(kSoundClockMs) - before) * rate;
        uint32_t elapsed = uint32_t(carry);
        carry -= elapsed;
        W32(kSoundClockMs, before + elapsed);
    }
}
