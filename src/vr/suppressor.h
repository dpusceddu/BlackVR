#pragma once
#include "vr/interaction.h"

namespace vr {
// The game draws a fitted suppressor in the muzzle's frame, a tube running forward along the bore
// from the muzzle. In VR it is taken off and fitted by hand along that line, and kept on the left of
// the chest in between.
struct Suppressor {
    bool available=false;        // the held gun takes one and the player has its model
    bool fitted=false;           // the gun's own flag
    bool fit=false,remove=false; // set by UpdateWeapon: commit to the gun this tick
};
enum class SuppressorPlace { None, Muzzle, Hand, Chest };
constexpr float kSuppressorLength=.15f;
// The tube's back end slides the last 4 cm back along the bore onto the muzzle, at any roll.
inline Socket SuppressorSocket(Vec3 muzzle) {
    Socket s;
    s.seated={{},muzzle,true};s.open={{},muzzle+Vec3{0,0,-.04f},true};
    return s;
}
// Held in the fist `along` metres from its back end (its middle unless taken hold of elsewhere), running
// along the grip's -Z. The hand's pose is its wrist, and the fist closes 8 cm ahead of it, where the
// pistol's magazine grasp holds a magazine.
constexpr Vec3 kSuppressorFist{.02f,.01f,-.08f};
inline Pose SuppressorFromHand(float along=kSuppressorLength*.5f) {return {{},kSuppressorFist+Vec3{0,0,along},true};}
inline Pose SuppressorInHand(const Pose& hand,float along=kSuppressorLength*.5f) {return Attach(hand,SuppressorFromHand(along));}
// Where along a tube whose back end is at `tube` a fist holds it, kept 2 cm in from either end.
inline float SuppressorAlong(const Pose& tube,Vec3 fist) {
    return std::clamp(-Rotate(Conjugate(tube.rotation),fist-tube.position).z,.02f,kSuppressorLength-.02f);
}
// The body's facing, from the head's (`pitch` its pitch, radians up): it is dragged along once the head turns
// more than 30 degrees away from it, and otherwise eases towards the head's facing, slowly (about 2 seconds)
// so that glancing around does not turn the chest but turning on the spot settles, and quickly (about a
// quarter of a second) while looking down more than 35 degrees, as when looking for something on the chest.
inline float BodyYaw(float body,float head,float pitch,float dt) {
    constexpr float kPi=3.14159265f,kSlack=.52f;
    float turn=std::remainder(head-body,2*kPi);
    if(turn>kSlack) {body+=turn-kSlack;turn=kSlack;}
    if(turn<-kSlack) {body+=turn+kSlack;turn=-kSlack;}
    body+=turn*(1-std::exp(-(pitch<-.61f ? 4.f:.5f)*dt));
    return std::remainder(body,2*kPi);
}
// Kept upright on the left of the chest, facing the way the body faces, below the neck: 10 cm below and 9 cm
// behind the eyes, where nodding or turning the head moves it least.
inline Pose SuppressorOnChest(const Pose& head,float body_yaw) {
    Quat facing{0,std::sin(body_yaw*.5f),0,std::cos(body_yaw*.5f)},upright{.70710678f,0,0,.70710678f}; // -Z turned up
    Vec3 neck=head.position+Rotate(head.rotation,{0,-.10f,.09f});
    return {Multiply(facing,upright),neck+Rotate(facing,{-.12f,-.30f,-.19f}),true};
}
constexpr float kChestReach=.12f;
// How far a point is from the fitted tube, in gun space.
inline float SuppressorDistance(Vec3 muzzle,Vec3 point) {
    float along=std::clamp(muzzle.z-point.z,0.f,kSuppressorLength);
    return (point-Vec3{muzzle.x,muzzle.y,muzzle.z-along}).Length();
}
} // namespace vr
