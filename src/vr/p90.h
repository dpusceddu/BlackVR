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
    // Run the body along the thumb, across the curled fingers, not down their
    // length. Palm down, the magazine is flat with its feed end pointing left.
    // Keep the body's centre (14.5 cm behind its pivot) at the fist point.
    Pose magazine_from_hand{{-.5f,.5f,.5f,.5f},{.035f,-.135f,-.080f},true};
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
} // namespace vr
