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
// The magazine's box (fpguns/bg1_snr.db), from its pivot: 2.2 cm wide, its base 4.2 cm below the pivot and its top in the
// stock's well, 4 cm ahead of the pivot to 4.8 cm behind it.
constexpr Vec3 kSniperMagazineLow{-.011f,-.042f,-.040f},kSniperMagazineHigh{.011f,.029f,.048f};
// The magazine taken out of the well keeps the hand's turn as it took it: hands reached it with the fingers 17 to 63
// degrees forward of straight right and the palm 15 to 45 degrees from up, more than one fitted grasp can meet. Its
// base goes on the palm as the fitted grasp's does: the point three quarters of the way from the wrist to the middle
// knuckle under the base's centre, then the magazine lifted along itself until no palm skin is inside its base.
inline Pose SniperMagazineFromHand(const Pose& hand,const Pose& seat) {
    Quat turn=Multiply(Conjugate(hand.rotation),seat.rotation);
    constexpr Vec3 anchor{.019f,.0022f,-.0638f},base{0,-.042f,.004f};
    Vec3 at=anchor-Rotate(turn,base);
    auto inverse=Conjugate(turn);float lift=0;
    for(int x=-84;x<=0;x+=7) for(int y=-35;y<=28;y+=7) {
        Vec3 l=Rotate(inverse,Vec3{.019f,-y*.001f,x*.001f}-at);
        if(l.x>kSniperMagazineLow.x && l.x<kSniperMagazineHigh.x && l.z>kSniperMagazineLow.z && l.z<kSniperMagazineHigh.z &&
           l.y<kSniperMagazineHigh.y) lift=std::max(lift,l.y-kSniperMagazineLow.y);
    }
    return {turn,at+Rotate(turn,Vec3{0,lift,0}),hand.valid && seat.valid};
}
} // namespace vr
