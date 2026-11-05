#pragma once
#include "vr/interaction.h"

namespace vr {
// The native aim transition clears its zoom step when the eye leaves the scope.
// Keep the player's selection independent of that transition and the bolt cycle.
struct SniperZoom {
    uint8_t step=1;
    uint8_t AimStep(bool aiming,uint8_t native) {
        if(!aiming) return native;
        if(native==1 || native==2) step=native;
        return step;
    }
    float Magnification(float low,float high) const {return step==2 ? high:low;}
};
// BG1_SNR only. The action pivot is inside the receiver; the exposed handle is
// on its left face. Probe the loosely curled fingertips, not the wrist origin.
struct SniperGrasp {
    Vec3 fingertip{.045f,.010f,-.120f},palm{.035f,.010f,-.080f};
    Vec3 handle_offset{-.025f,-.001f,-.028f};
    Vec3 action_pivot{0,.0321f,.3764f},magazine_pivot{0,-.0198f,.3110f};
    // Exposed magazine body relative to its seated pivot; omit the feed neck.
    Vec3 body_min{-.012f,-.042f,-.041f},body_max{.012f,-.015f,.049f};
    float body_radius=.025f,top_margin=.005f;
    Pose magazine_from_hand{{},{.035f,.038f,-.084f},true};
};
inline Vec3 SniperActionPoint(const SniperGrasp& grasp,const Pose& hand) {
    return Attach(hand,{{},grasp.fingertip,true}).position;
}
inline float SniperMagazineDistance(const SniperGrasp& grasp,const Pose& seat,const Pose& hand) {
    auto point=Rotate(Conjugate(seat.rotation),Attach(hand,{{},grasp.palm,true}).position-seat.position);
    // A high hand at the receiver/bolt cannot take the magazine through its top.
    if(point.y>grasp.body_max.y+grasp.top_margin) return 1e9f;
    Vec3 closest{std::clamp(point.x,grasp.body_min.x,grasp.body_max.x),
                 std::clamp(point.y,grasp.body_min.y,grasp.body_max.y),
                 std::clamp(point.z,grasp.body_min.z,grasp.body_max.z)};
    return (point-closest).Length();
}
} // namespace vr
