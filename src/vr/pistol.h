#pragma once
#include "vr/grasp.h"

namespace vr {
// BG1_PST only. All attachment positions are metres in the tracked gun/hand frame.
// The magazine pose is its original rig pivot, rather than an invented box centre.
struct PistolGrasp {
    bool enabled=false;
    Pose magazine_from_hand{{},{.022f,.018f,-.079f},true};
    // Measured from BG1_PST's skinned vertices and muzzle-relative magazine joint.
    Vec3 feed_end{0,.0326f,-.0152f}, seated_origin{0,-.02541f,.00622f};
    float capture_radius=.055f, capture_depth=.09f, seating_seconds=.14f;
    float arm_reach=.65f; // Allow shoulder flex beyond the short first-person rig.
};
inline Pose PistolReach(const PistolGrasp& grip,const Pose& head,Pose hand) {
    return TrackedHandReach(head,hand,grip.arm_reach);
}
inline Pose PistolMagazine(const PistolGrasp& grip,const Pose& hand) {return Attach(hand,grip.magazine_from_hand);}
inline Pose PistolHand(const PistolGrasp& grip,const Pose& magazine) {return Detach(magazine,grip.magazine_from_hand);}
inline Pose PistolSeat(const PistolGrasp& grip,const Pose& gun,Vec3 well,float gap=0) {
    return Attach(gun,{{},well-grip.feed_end+Vec3{0,-gap,0},true});
}
inline Pose PistolInserted(const PistolGrasp& grip,const Pose& gun) {
    return Attach(gun,{{},grip.seated_origin,true});
}
struct MagazineApproach {bool aligned=false;float guidance=0;};
inline MagazineApproach PistolApproach(const PistolGrasp& grip,const Pose& gun,Vec3 well,const Pose& magazine) {
    if(!gun.valid || !magazine.valid) return {};
    auto inverse=Conjugate(gun.rotation);
    auto tip=Rotate(inverse,magazine.position+Rotate(magazine.rotation,grip.feed_end)-gun.position)-well;
    auto rotation=Multiply(inverse,magazine.rotation);
    // Both axes matter: an upside-down or backwards magazine must not insert.
    bool orientation=Rotate(rotation,{0,1,0}).y>.766f && Rotate(rotation,{0,0,-1}).z<-.643f;
    float lateral=std::sqrt(tip.x*tip.x+tip.z*tip.z);
    bool aligned=orientation && lateral<grip.capture_radius && tip.y>-grip.capture_depth && tip.y<.025f;
    float distance=std::sqrt(lateral*lateral+tip.y*tip.y);
    return {aligned,aligned ? .65f*std::clamp(1-distance/.11f,0.f,1.f):0.f};
}
} // namespace vr
