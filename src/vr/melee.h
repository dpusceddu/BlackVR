#pragma once
#include "vr/grasp.h"

namespace vr {
// A punch of the free left hand: a closed fist, knuckles first, moving faster than 2.5 m/s on two updates in a row.
// Knuckles first means within 50 degrees of the fist's forward (the grip's -Z, along the forearm), so pulling the hand
// back, swinging it sideways or reaching for the pouch is no punch. Two updates in a row, since a tracking glitch moves a
// controller in one. One punch then waits 0.4 s, and the hand must slow below 1.5 m/s before the next, so a long
// swing lands once. The point struck is the knuckles, 5 cm ahead of the grip.
//
// 2.5 m/s is a starting value for the headset: a jab peaks at about 4 to 7 m/s, a hand reaching for something at
// about 1.5.
struct Punch {Vec3 at,along;};
class PunchDetector {
    Vec3 last_;bool known_=false;int fast_=0;float wait_=0;bool armed_=true;
public:
    static constexpr float kSpeed=2.5f,kRearm=1.5f,kWait=.4f,kAlong=.6427876f,kKnuckles=.05f;
    void Reset() {known_=false;fast_=0;armed_=true;}
    // `fist`: the hand is closed and free (not bracing or holding anything). True on the update a punch lands.
    bool Update(const Pose& grip,bool fist,float dt,Punch& punch) {
        wait_=std::max(0.f,wait_-dt);
        if(!grip.valid || dt<=0) {known_=false;fast_=0;return false;}
        Vec3 velocity=known_ ? (grip.position-last_)*(1/dt):Vec3{};
        bool first=!known_;last_=grip.position;known_=true;
        if(first) return false;
        float speed=velocity.Length();
        if(speed<kRearm) armed_=true;
        Vec3 forward=Rotate(grip.rotation,{0,0,-1});
        bool knuckles=speed>kSpeed && Dot(velocity,forward)>kAlong*speed;
        fast_=fist && knuckles ? fast_+1:0;
        if(fast_<2 || wait_>0 || !armed_) return false;
        punch={grip.position+forward*kKnuckles,velocity*(1/speed)};
        wait_=kWait;armed_=false;fast_=0;
        return true;
    }
};
} // namespace vr
