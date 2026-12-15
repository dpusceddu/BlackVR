#pragma once
#include "vr/types.h"
#include "vr/grasp.h"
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

// A watch on the back of the drawn off-hand wrist: 3 cm up the forearm from the wrist joint and 3 cm out of its middle,
// on the side the back of the hand faces (-X on the left grip, +X on the right). Read with the palm down and the
// forearm across the body, its text runs left-to-right (+X along the forearm on the left wrist, -along on the right),
// up away from the reader. Without a drawn arm the forearm runs back from the grip along its +Z.
inline Pose WristFace(const Pose& grip,Forearm arm) {
    if(!arm.valid) arm={grip.position,grip.position+Rotate(grip.rotation,{0,0,.25f}),true};
    bool right_wrist=LeftHanded();
    Vec3 along=Normalized(arm.wrist-arm.elbow);
    Vec3 text_x=right_wrist ? along*-1.f:along;
    Vec3 back=Rotate(grip.rotation,{right_wrist ? 1.f:-1.f,0,0});
    Vec3 out=back-text_x*Dot(back,text_x);
    if(out.Length()<1e-3f) return {{},{},false};
    out=Normalized(out);
    Vec3 up{out.y*text_x.z-out.z*text_x.y,out.z*text_x.x-out.x*text_x.z,out.x*text_x.y-out.y*text_x.x};
    return {FromAxes(text_x,up,out),arm.wrist-along*.03f+out*.03f,grip.valid};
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
