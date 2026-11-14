#pragma once
#include "vr/grasp.h"

namespace vr {
// A hit's point and the way it moves, in tracking space.
struct Strike {Vec3 at,along;};
// A fast swing that landed no hit: its peak speed, and how far its way was from the striking face at best.
struct MissedStrike {float speed=0,degrees=0;};

// A swing of a striking point: faster than `speed` on two updates in a row, within the cone (its cosine `along`) about
// the way its face points, so the face leads. Two updates in a row, since a tracking glitch moves a controller in one.
// One hit then waits 0.4 s, and the point must slow below 1.5 m/s before the next, so a long swing lands once.
//
// The punch's 2.5 m/s and 50 degrees held in the headset: a jab peaks at about 4 to 7 m/s, a hand reaching for
// something at about 1.5.
class SwingDetector {
    Vec3 last_;bool known_=false;int fast_=0;float wait_=0;bool armed_=true;
    int swing_=0;float peak_=0,best_=-1;bool landed_=false,missed_=false;MissedStrike miss_;
    float speed_,along_;
public:
    static constexpr float kRearm=1.5f,kWait=.4f;
    explicit SwingDetector(float speed=2.5f,float along=.6427876f) : speed_(speed),along_(along) {}
    void Reset() {known_=false;fast_=0;armed_=true;swing_=0;}
    // `at`: the striking point; `face`: the unit way its face points; `ready`: it may strike now; `away`: when set,
    // the point must not move straight back towards it across the floor (no more than half its speed that way). True on the update a hit lands, with the unit way
    // it moved in `along`.
    bool Update(Vec3 at,Vec3 face,bool valid,bool ready,float dt,Vec3& along,const Vec3* away=nullptr) {
        if(dt<=0) return false; // the same sample again
        wait_=std::max(0.f,wait_-dt);
        if(!valid) {known_=false;fast_=0;swing_=0;return false;}
        Vec3 velocity=known_ ? (at-last_)*(1/dt):Vec3{};
        bool first=!known_;last_=at;known_=true;
        if(first) return false;
        float speed=velocity.Length();
        float lead=speed>0 ? Dot(velocity,face)/speed:0;
        bool outward=true;
        if(away) {
            float x=at.x-away->x,z=at.z-away->z,d=std::sqrt(x*x+z*z);
            outward=d<1e-4f || (velocity.x*x+velocity.z*z)/d>-.5f*speed;
        }
        if(ready && speed>speed_) {swing_++;peak_=std::max(peak_,speed);best_=std::max(best_,lead);}
        if(speed<kRearm) {
            armed_=true;
            if(swing_>=2 && !landed_) {missed_=true;miss_={peak_,std::acos(std::clamp(best_,-1.f,1.f))*57.29578f};}
            swing_=0;peak_=0;best_=-1;landed_=false;
        }
        fast_=ready && speed>speed_ && lead>along_ && outward ? fast_+1:0;
        if(fast_<2 || wait_>0 || !armed_) return false;
        along=velocity*(1/speed);
        wait_=kWait;armed_=false;fast_=0;landed_=true;
        return true;
    }
    // A swing that ended without landing, once.
    bool Missed(MissedStrike& miss) {
        if(!missed_) return false;
        missed_=false;miss=miss_;return true;
    }
};

// A punch of the free left hand: a closed fist, knuckles first. Knuckles first means within 50 degrees of the
// controller's aim (its -Z, pointing out of the fist along the forearm), so pulling the hand back, swinging it sideways
// or reaching for the pouch is no punch. The grip pose's -Z won't do: OpenXR runs it through the closed hand from the
// little finger to the thumb, across a punch. The point struck is the knuckles, 5 cm ahead of the grip.
class PunchDetector {
    SwingDetector swing_;
public:
    static constexpr float kKnuckles=.05f;
    void Reset() {swing_.Reset();}
    // `grip` places the fist and `aim` gives its forward; `fist`: the hand is closed and free (not bracing or
    // holding anything). True on the update a punch lands.
    bool Update(const Pose& grip,const Pose& aim,bool fist,float dt,Strike& punch) {
        Vec3 forward=Rotate(aim.rotation,{0,0,-1}),along;
        if(!swing_.Update(grip.position,forward,grip.valid && aim.valid,fist,dt,along)) return false;
        punch={grip.position+forward*kKnuckles,along};
        return true;
    }
    bool Missed(MissedStrike& miss) {return swing_.Missed(miss);}
};

// A strike with the held gun: the butt of a long gun's stock or a launcher's rear end, the bottom of a pistol's or
// revolver's grip (the profile's `strike_from_palm` and `strike_face`, in the gun frame). The struck point must not move
// straight back towards the head across the floor, so bringing a stock to the shoulder is no strike. Faster than 2 m/s
// and within 65 degrees of the face: in the headset, swings of 3 to 12 m/s missed the punch's 50 degrees by a few, the
// butt swung round more than driven along the bore.
class GunStrikeDetector {
    SwingDetector swing_{kSpeed,kAlong};
public:
    static constexpr float kSpeed=2.f,kAlong=.4226183f;
    void Reset() {swing_.Reset();}
    bool Update(const Pose& gun,Vec3 strike,Vec3 face,const Pose& head,bool ready,float dt,Strike& hit) {
        Vec3 at=gun.position+Rotate(gun.rotation,strike),along;
        if(!swing_.Update(at,Rotate(gun.rotation,face),gun.valid,ready,dt,along,head.valid ? &head.position:nullptr))
            return false;
        hit={at,along};
        return true;
    }
    bool Missed(MissedStrike& miss) {return swing_.Missed(miss);}
};
} // namespace vr
