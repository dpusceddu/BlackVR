#pragma once
#include "vr/interaction.h"

namespace vr {
// BG1_PST only. All attachment positions are metres in the tracked gun/hand frame.
// The magazine pose is its original rig pivot, rather than an invented box centre.
struct PistolGrasp {
    bool enabled=false;
    Pose magazine_from_hand{{},{.022f,.018f,-.079f},true};
    float arm_reach=.65f; // Allow shoulder flex beyond the short first-person rig.
};
// Measured from BG1_PST's skinned vertices and muzzle-relative magazine joint: the feed
// end {0,.0326,-.0152} enters the grip base at {0,-.078,.0135}, and the joint seats at
// the original inserted position. The key keeps the bullets facing forward.
inline Socket PistolWell() {
    return {{{},{0,-.1106f,.0287f},true},{{},{0,-.02541f,.00622f},true},{0,.0326f,-.0152f},{0,0,-1}};
}
inline Rail PistolSlide() {return {{0,.055f,-.035f},{0,0,1}};}
inline Pose PistolReach(const PistolGrasp& grip,const Pose& head,Pose hand) {
    return TrackedHandReach(head,hand,grip.arm_reach);
}
inline Pose PistolMagazine(const PistolGrasp& grip,const Pose& hand) {return Attach(hand,grip.magazine_from_hand);}
inline Pose PistolHand(const PistolGrasp& grip,const Pose& magazine) {return Detach(magazine,grip.magazine_from_hand);}
} // namespace vr
