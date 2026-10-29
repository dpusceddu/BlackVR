#include "vr/types.h"
#include <algorithm>
#include <mutex>

namespace vr {
namespace { std::mutex lock; Tracking current; std::array<std::array<float,2>,2> haptics{}; }
Tracking ReadTracking() { std::lock_guard guard(lock); return current; }
void PublishTracking(const Tracking& value) { std::lock_guard guard(lock); current=value; }
void RequestHaptic(int hand, float amplitude, float seconds) {
    if(hand<0 || hand>1) return;
    std::lock_guard guard(lock);
    haptics[hand]={std::clamp(amplitude,0.f,1.f),std::clamp(seconds,0.f,1.f)};
}
std::array<float,2> TakeHaptic(int hand) {
    std::lock_guard guard(lock); auto value=haptics[hand]; haptics[hand]={}; return value;
}
}
