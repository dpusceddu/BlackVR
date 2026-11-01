#pragma once
#include "vr/types.h"
#include <cmath>
#include <cstdlib>
#include <string_view>

// HUD parts worn on the body, unless BLACK_VR_HUD=plane: faces anchored to a tracked grip, shown only while the player
// looks at them. A face's +X runs along its text, +Y up it, +Z out of it towards whoever reads it; OpenXR axes.
namespace vr {

inline bool BodyHud() {
    static bool on=[] {auto* v=std::getenv("BLACK_VR_HUD");return !v || std::string_view(v)!="plane";}();
    return on;
}

// A watch on the back of the left wrist, 7.5 cm behind the grip's palm point. The grip faces its palm along +X
// and its fingers along -Z: read with the palm down and the forearm across the body, the text runs towards the
// fingers, up it away from the reader, out of the back of the hand.
inline Pose WristFace(const Pose& grip) {
    constexpr float h=.70710678f;
    Pose face{Multiply(grip.rotation,{h,0,-h,0}),grip.position+Rotate(grip.rotation,{-.03f,0,.075f}),grip.valid};
    return face;
}

// A counter on the left side of the gun in the right hand, over the hand, tipped 15 degrees up: its text runs
// back along the gun, read from the left. Aimed ahead or down the sights its edge faces the eyes; turning the gun
// across the body and rolling it to the right shows it
inline Pose GunFace(const Pose& grip) {
    constexpr float h=.70710678f,s=.13052619f,c=.99144486f;
    Quat side=Multiply({0,0,-s,c},{0,-h,0,h});
    return {Multiply(grip.rotation,side),grip.position+Rotate(grip.rotation,{-.035f,.06f,0}),grip.valid};
}

// Looked at: the face turned within 40 degrees of the eyes and within 30 degrees of where the head points; once
// shown, kept until 55 and 40, so it does not flicker at the edge
inline bool Glanced(const Pose& face,const Pose& head,bool shown) {
    if(!face.valid || !head.valid) return false;
    Vec3 to_eye=head.position-face.position;
    float distance=to_eye.Length();
    if(distance<1e-3f) return false;
    to_eye=to_eye*(1/distance);
    Vec3 normal=Rotate(face.rotation,{0,0,1}),forward=Rotate(head.rotation,{0,0,-1});
    float facing=normal.x*to_eye.x+normal.y*to_eye.y+normal.z*to_eye.z;
    float centred=-(forward.x*to_eye.x+forward.y*to_eye.y+forward.z*to_eye.z);
    float facing_limit=std::cos((shown ? 55.f : 40.f)*3.14159265f/180);
    float centred_limit=std::cos((shown ? 40.f : 30.f)*3.14159265f/180);
    return facing>facing_limit && centred>centred_limit;
}

// The camera a face's HUD plane is drawn from, space 4: 30 cm out of the face, looking into it
constexpr float kFaceDistance=.3f;
inline Pose FaceCamera(const Pose& face) {
    return {face.rotation,face.position+Rotate(face.rotation,{0,0,kFaceDistance}),face.valid};
}

} // namespace vr
