#pragma once
#include "vr/grasp.h"

namespace vr {
// A punch of the free left hand: a closed fist, knuckles first, moving faster than 2.5 m/s on two updates in a row.
// Knuckles first means within 50 degrees of the controller's aim (its -Z, pointing out of the fist along the forearm),
// so pulling the hand back, swinging it sideways or reaching for the pouch is no punch. The grip pose's -Z won't do:
// OpenXR runs it through the closed hand from the little finger to the thumb, across a punch. Two updates in a row,
// since a tracking glitch moves a controller in one. One punch then waits 0.4 s, and the hand must slow below 1.5 m/s
// before the next, so a long swing lands once. The point struck is the knuckles, 5 cm ahead of the grip.
//
// 2.5 m/s is a starting value for the headset: a jab peaks at about 4 to 7 m/s, a hand reaching for something at
// about 1.5.
struct Punch {Vec3 at,along;};
// A fast swing of the closed fist that landed no punch: its peak speed, and how far its way was from the aim at best.
struct MissedPunch {float speed=0,degrees=0;};
class PunchDetector {
    Vec3 last_;bool known_=false;int fast_=0;float wait_=0;bool armed_=true;
    int swing_=0;float peak_=0,best_=-1;bool landed_=false,missed_=false;MissedPunch miss_;
public:
    static constexpr float kSpeed=2.5f,kRearm=1.5f,kWait=.4f,kAlong=.6427876f,kKnuckles=.05f;
    void Reset() {known_=false;fast_=0;armed_=true;swing_=0;}
    // `grip` places the fist and `aim` gives its forward; `fist`: the hand is closed and free (not bracing or
    // holding anything). True on the update a punch lands.
    bool Update(const Pose& grip,const Pose& aim,bool fist,float dt,Punch& punch) {
        if(dt<=0) return false; // the same sample again
        wait_=std::max(0.f,wait_-dt);
        if(!grip.valid || !aim.valid) {known_=false;fast_=0;swing_=0;return false;}
        Vec3 velocity=known_ ? (grip.position-last_)*(1/dt):Vec3{};
        bool first=!known_;last_=grip.position;known_=true;
        if(first) return false;
        float speed=velocity.Length();
        Vec3 forward=Rotate(aim.rotation,{0,0,-1});
        float along=speed>0 ? Dot(velocity,forward)/speed:0;
        if(fist && speed>kSpeed) {swing_++;peak_=std::max(peak_,speed);best_=std::max(best_,along);}
        if(speed<kRearm) {
            armed_=true;
            if(swing_>=2 && !landed_) {missed_=true;miss_={peak_,std::acos(std::clamp(best_,-1.f,1.f))*57.29578f};}
            swing_=0;peak_=0;best_=-1;landed_=false;
        }
        bool knuckles=speed>kSpeed && along>kAlong;
        fast_=fist && knuckles ? fast_+1:0;
        if(fast_<2 || wait_>0 || !armed_) return false;
        punch={grip.position+forward*kKnuckles,velocity*(1/speed)};
        wait_=kWait;armed_=false;fast_=0;landed_=true;
        return true;
    }
    // A swing that ended without landing, once.
    bool Missed(MissedPunch& miss) {
        if(!missed_) return false;
        missed_=false;miss=miss_;return true;
    }
};
} // namespace vr
