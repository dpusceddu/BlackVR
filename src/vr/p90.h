#pragma once
#include "vr/interaction.h"

namespace vr {
struct P90Grasp {
    bool enabled=false;
    // Measured magazine body, relative to its seated front pivot. Leave the feed
    // connector out of the grasp so reaching for the neighbouring bolt stays distinct.
    Vec3 body_min{-.027f,-.014f,.025f},body_max{.027f,.015f,.285f};
    Vec3 fist{.035f,.010f,-.080f};
    float contact_radius=.03f;
    float extraction_clearance=.06f,return_travel=.03f;
    // Held palm down on its top face, the hand's width along it, the fingers over its right side and their tips under
    // its edge, the thumb's pad on its left side; the hand centred on its middle (14 cm behind its pivot), the
    // knuckles 5 mm out past its right edge. Placed from those contacts on the model's box (fpguns/bg1_p90.db: 5 cm
    // wide, 2.8 cm thick, 2 cm ahead of the pivot to 30.5 cm behind), with the fingers closed by WrapFingers and the
    // thumb's pad set on the left face. The hand is drawn in this grasp however it took the magazine.
    Pose magazine_from_hand{{-.5f,.5f,.5f,.5f},{.0330f,-.1378f,-.0554f},true};
};
inline float P90MagazineDistance(const P90Grasp& grasp,const Pose& seat,const Pose& hand) {
    auto point=Rotate(Conjugate(seat.rotation),Attach(hand,{{},grasp.fist,true}).position-seat.position);
    Vec3 closest{std::clamp(point.x,grasp.body_min.x,grasp.body_max.x),
                 std::clamp(point.y,grasp.body_min.y,grasp.body_max.y),
                 std::clamp(point.z,grasp.body_min.z,grasp.body_max.z)};
    return (point-closest).Length();
}
inline Pose P90MagazineGrasp(const Pose& hand,const Pose& magazine) {
    auto inverse=Conjugate(hand.rotation);
    return {Multiply(inverse,magazine.rotation),Rotate(inverse,magazine.position-hand.position),hand.valid && magazine.valid};
}
// Separate the foregrip's centre from the handle above and to its left. Keep a
// forgiving side reach for the handle even when it is nearer the support palm.
inline bool P90BoltPriority(const Pose& gun,const Pose& hand,Vec3 support,const Rail& rail,float to_support) {
    if(to_support<=.035f) return false;
    float distance=ReadRail(rail,gun,hand.position).distance;
    if(distance>=rail.grab_radius) return false;
    auto at=Rotate(Conjugate(gun.rotation),hand.position-gun.position);
    bool handle_side=at.y>support.y+.02f && at.x<support.x-.01f;
    return handle_side || distance<to_support;
}
} // namespace vr
