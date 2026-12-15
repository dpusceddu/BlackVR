#include "vr/types.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <chrono>
#include <cstdlib>
#include <string>

namespace vr {
namespace {
std::mutex lock; Tracking current,game_tracking; Scene scene; std::array<std::array<float,2>,2> haptics{};
Forearm left_forearm; std::chrono::steady_clock::time_point left_forearm_time;
Vec3 origin; float crouch_view=0; bool head_reset=false; ScopeView scope; OpenSide open_side;
}
std::atomic<int> body_wanted{-1};
void WantBodyTracking(bool on) {body_wanted=on ? 1:0;}
int BodyTrackingWanted() {return body_wanted;}
std::atomic<int> high_fidelity_wanted{-1};
void WantHighFidelityBody(bool high) {high_fidelity_wanted=high ? 1:0;}
int HighFidelityBodyWanted() {return high_fidelity_wanted;}
std::atomic<uint32_t> turn_degrees{30};
void SetTurn(uint32_t degrees) {turn_degrees.store(degrees,std::memory_order_relaxed);}
constexpr float kHapticsScales[]={0.f,.4f,.75f,1.f};
std::atomic<float> haptics_scale{.75f};
void SetHapticsLevel(uint32_t level) {
    haptics_scale.store(kHapticsScales[std::min<size_t>(level,std::size(kHapticsScales)-1)],std::memory_order_relaxed);
}
std::atomic<bool> left_handed{false};
std::atomic<bool> swap_sticks{false};
void SetLeftHanded(bool on) {left_handed.store(on,std::memory_order_relaxed);}
bool LeftHanded() {return left_handed.load(std::memory_order_relaxed);}
void SetSwapSticks(bool on) {swap_sticks.store(on,std::memory_order_relaxed);}
bool SwapSticks() {return swap_sticks.load(std::memory_order_relaxed);}
Tracking ReadTracking() { std::lock_guard guard(lock); return current; }
Tracking ReadGameTracking() {std::lock_guard guard(lock);return game_tracking;}
Tracking LatchGameTracking() {std::lock_guard guard(lock);game_tracking=current;return game_tracking;}
void PublishTracking(const Tracking& value) {
    std::lock_guard guard(lock);current=value;
    if(!value.active || !value.focused) {game_tracking.active=value.active;game_tracking.focused=value.focused;}
}
void RequestHaptic(int hand, float amplitude, float seconds) {
    if(hand<0 || hand>1) return;
    amplitude*=haptics_scale.load(std::memory_order_relaxed);
    if(amplitude<=0.f || seconds<=0.f) return;
    std::lock_guard guard(lock);
    haptics[hand]={std::max(haptics[hand][0],std::clamp(amplitude,0.f,1.f)),
                   std::max(haptics[hand][1],std::clamp(seconds,0.f,1.f))};
}
std::array<float,2> TakeHaptic(int hand) {
    std::lock_guard guard(lock); auto value=haptics[hand]; haptics[hand]={}; return value;
}
Scene ReadScene() {std::lock_guard guard(lock);return scene;}
void SetScope(const ScopeView& view) {std::lock_guard guard(lock);scope=view;}
ScopeView ReadScope() {std::lock_guard guard(lock);return scope;}
void SetOpenSide(const OpenSide& side) {std::lock_guard guard(lock);open_side=side;}
OpenSide ReadOpenSide() {std::lock_guard guard(lock);return open_side;}
void PublishLeftForearm(const Forearm& forearm) {
    std::lock_guard guard(lock);left_forearm=forearm;left_forearm_time=std::chrono::steady_clock::now();
}
Forearm ReadLeftForearm() {
    std::lock_guard guard(lock);
    if(std::chrono::steady_clock::now()-left_forearm_time>std::chrono::milliseconds(250)) return {};
    return left_forearm;
}
void SetGameplay(bool playing,uint32_t weapon) {
    std::lock_guard guard(lock); scene.gameplay=playing; scene.weapon=weapon;
}
void ResetGameHead() {std::lock_guard guard(lock);scene.game_head={};scene.crouch=0;head_reset=true;}
bool HeadLook(float& yaw_degrees,float& pitch_degrees,float current_pitch_degrees) {
    auto tracking=ReadGameTracking();
    static bool initialized=false,turned=false,recentered=false,lifted=false;
    static uint32_t recenters=0;
    static float standing=0;
    static float last_yaw=0;
    static auto last_time=std::chrono::steady_clock::now();
    auto now=std::chrono::steady_clock::now();
    float dt=std::clamp(std::chrono::duration<float>(now-last_time).count(),0.f,.05f);last_time=now;
    if(!tracking.active || !tracking.focused || !tracking.head.valid) {
        initialized=false;std::lock_guard guard(lock);scene.crouch=0;return false;
    }
    {std::lock_guard guard(lock);if(head_reset) initialized=head_reset=false;}
    auto head=tracking.head;
    const Vec3 forward=Rotate(head.rotation,{0,0,-1});
    float yaw=HeadYaw(head.rotation),pitch=std::asin(std::clamp(forward.y,-1.f,1.f));
    bool recenter=tracking.hands[0].secondary && tracking.hands[0].squeeze>0.8f;
    // A recentre by the runtime moves the tracking space under the head: the head's yaw jumps, which would turn the
    // game camera, and the origin no longer stands under it. It is taken as left grip + Y is.
    bool moved=tracking.recenters!=recenters;recenters=tracking.recenters;
    if(!initialized || (recenter && !recentered) || moved) {
        origin=head.position;last_yaw=yaw;initialized=true;lifted=false;standing=head.position.y;
    }
    // The crouch is measured from the highest the head has stood since recentring, which also corrects a start
    // made seated or crouched once the player stands.
    standing=std::max(standing,head.position.y);
    // The game's camera stands 1.45 m above its floor (measured in the preview; the game works in metres).
    // Lowering the origin by the difference from the player's own eye height at recentring puts the
    // game's floor on the real floor: head and hands rise together. A head below the game's (seated) keeps
    // the game's height. The stage may only report the floor some frames after the origin is taken.
    constexpr float game_eye_height=1.45f;
    if(!lifted && tracking.eye_height>0) {
        float origin_height=tracking.eye_height-(head.position.y-origin.y);
        origin.y-=std::clamp(origin_height-game_eye_height,0.f,.6f);lifted=true;
    }
    recentered=recenter;
    constexpr float degrees=57.295779513f;
    yaw_degrees=std::remainder(yaw-last_yaw,6.283185307f)*degrees;
    // The original controller clamps at +/-70 degrees. The eye correction supplies the remaining pitch.
    float game_pitch=std::clamp(-pitch*degrees,-70.f,70.f);
    pitch_degrees=game_pitch-current_pitch_degrees;
    last_yaw=yaw;
    float turn=tracking.hands[TurnHand()].stick_x;
    uint32_t deg=turn_degrees.load(std::memory_order_relaxed);
    bool smooth=deg==0;
    float snap=std::clamp(float(deg),15.f,90.f);
    if(smooth) {
        if(std::fabs(turn)>.2f) yaw_degrees-=std::copysign((std::fabs(turn)-.2f)/.8f*90.f*dt,turn);
    } else {
        if(std::fabs(turn)<0.3f) turned=false;
        if(std::fabs(turn)>0.7f && !turned) {yaw_degrees-=std::copysign(snap,turn);turned=true;}
    }
    Quat yaw_q{0,std::sin(yaw*0.5f),0,std::cos(yaw*0.5f)};
    float applied_pitch=-game_pitch/degrees;
    Quat pitch_q{std::sin(applied_pitch*0.5f),0,0,std::cos(applied_pitch*0.5f)};
    {
        std::lock_guard guard(lock);
        scene.game_head={Multiply(yaw_q,pitch_q),origin-Vec3{0,crouch_view,0},true};scene.crouch=standing-head.position.y;
    }
    return true;
}
void SetCrouchView(float lowered) {
    std::lock_guard guard(lock);crouch_view=lowered;
    if(scene.game_head.valid) scene.game_head.position=origin-Vec3{0,lowered,0};
}
}
