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
// Held in the fist by its middle, running along the grip's -Z. The hand's pose is its wrist, and the
// fist closes 8 cm ahead of it, where the pistol's magazine grasp holds a magazine.
inline Pose SuppressorFromHand() {return {{},{.02f,.01f,-.08f+kSuppressorLength*.5f},true};}
inline Pose SuppressorInHand(const Pose& hand) {return Attach(hand,SuppressorFromHand());}
// Kept upright on the left of the chest, below the head and facing the way it faces.
inline Pose SuppressorOnChest(const Pose& head) {
    float yaw=Yaw(head.rotation);
    Quat facing{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)},upright{.70710678f,0,0,.70710678f}; // -Z turned up
    return {Multiply(facing,upright),head.position+Rotate(facing,{-.12f,-.40f,-.10f}),true};
}
constexpr float kChestReach=.12f;
// How far a point is from the fitted tube, in gun space.
inline float SuppressorDistance(Vec3 muzzle,Vec3 point) {
    float along=std::clamp(muzzle.z-point.z,0.f,kSuppressorLength);
    return (point-Vec3{muzzle.x,muzzle.y,muzzle.z-along}).Length();
}
} // namespace vr
