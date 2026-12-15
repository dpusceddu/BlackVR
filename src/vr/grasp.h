#pragma once
#include "vr/types.h"
#include <algorithm>

namespace vr {
inline float Dot(Vec3 a,Vec3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec3 Normalized(Vec3 value,Vec3 fallback={0,0,1}) {
    float n=value.Length();return n>1e-5f ? value*(1/n):fallback;
}
// A rotation turning +X, +Y and +Z onto the given right-handed unit axes
inline Quat FromAxes(Vec3 x,Vec3 y,Vec3 z) {
    float trace=x.x+y.y+z.z;Quat q;
    if(trace>0) {float s=std::sqrt(trace+1)*2;q={(y.z-z.y)/s,(z.x-x.z)/s,(x.y-y.x)/s,s/4};}
    else if(x.x>y.y && x.x>z.z) {float s=std::sqrt(1+x.x-y.y-z.z)*2;q={s/4,(y.x+x.y)/s,(z.x+x.z)/s,(y.z-z.y)/s};}
    else if(y.y>z.z) {float s=std::sqrt(1+y.y-x.x-z.z)*2;q={(y.x+x.y)/s,s/4,(z.y+y.z)/s,(z.x-x.z)/s};}
    else {float s=std::sqrt(1+z.z-x.x-y.y)*2;q={(z.x+x.z)/s,(z.y+y.z)/s,s/4,(x.y-y.x)/s};}
    return q;
}

inline Pose Attach(const Pose& parent,const Pose& local) {
    return {Multiply(parent.rotation,local.rotation),parent.position+Rotate(parent.rotation,local.position),parent.valid && local.valid};
}
inline Pose Detach(const Pose& object,const Pose& attachment) {
    auto rotation=Multiply(object.rotation,Conjugate(attachment.rotation));
    return {rotation,object.position-Rotate(rotation,attachment.position),object.valid && attachment.valid};
}
// The left hand on its controller. OpenXR's grip pose runs its -Z along the handle, through the tube the closed fingers
// make, from the little finger to the thumb, and a hand holds a handle across its palm: drawn with its knuckles along
// that axis, the hand pointed up from the real one. The aim pose's -Z is the controller's pointing ray, which runs with
// the knuckles. The grip is turned about its +X, the palm's normal, until its -Z follows the aim's, so the palm faces
// the way it did and the grip point stays where it was. The turn is read from the runtime's two
// poses each frame (they are rigid on a controller), so it is the controller's own; `turn` returns it in radians and
// `off_palm` how far the ray stands out of the palm's plane, which the turn leaves.
inline Pose HandFromController(const Pose& grip,const Pose& aim,float* turn=nullptr,float* off_palm=nullptr) {
    if(!grip.valid || !aim.valid) return grip;
    Vec3 ray=Rotate(Conjugate(grip.rotation),Rotate(aim.rotation,Vec3{0,0,-1}));
    if(std::hypot(ray.y,ray.z)<.2f) return grip;
    float angle=std::atan2(ray.y,-ray.z);
    if(turn) *turn=angle;
    if(off_palm) *off_palm=std::asin(std::clamp(ray.x,-1.f,1.f));
    return {Multiply(grip.rotation,Quat{std::sin(angle*.5f),0,0,std::cos(angle*.5f)}),grip.position,true};
}
// The controller's grip point from the left wrist, in the controller's frame (+X into the palm, +Y to the thumb, -Z
// along the knuckles), so a hand that follows the controller is drawn with its wrist this far from it. OpenXR puts the
// grip point on the handle's axis, and a hand holds a handle in its curled fingers, across their roots: in BG1_AK1's
// hand, its fingers curled round a handle (the magazine grasp's curl), the circles their joints make are centred 8.0 cm
// out from the wrist, 2.2 cm into the palm and 0.2 cm to the thumb side of the middle finger, 2.0 cm in radius. The
// palm's middle (the wrist and middle knuckle's midpoint, 4.3 cm out on the bones' line), put there before, drew the
// hand 3.7 cm ahead of the player's own and 2.2 cm towards the handle.
inline constexpr Vec3 kGripFromWrist{.022f,.002f,-.080f};
inline Pose WristFromGrip(const Pose& grip) {return Detach(grip,{{},kGripFromWrist,true});}
// Where the open hand's fingers close on what it takes: the centre of their four last knuckles, relaxed as the free hand
// is drawn, from the wrist in the controller's frame (BG1_AK1's hand), 13 cm out.
inline constexpr Vec3 kOpenFingersFromWrist{.0160f,.0022f,-.1300f};
// Place a gun so a point on it (WeaponProfile::grip_point) sits on the grip origin, keeping the aim direction.
inline Pose GunFromGrip(Vec3 rear_palm,const Pose& grip,Pose aim) {
    aim.position=grip.position-Rotate(aim.rotation,rear_palm);
    aim.valid=aim.valid && grip.valid;return aim;
}
inline Quat BlendRotation(Quat a,Quat b,float t) {
    if(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w<0) b={-b.x,-b.y,-b.z,-b.w};
    Quat q{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,a.w+(b.w-a.w)*t};
    float n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return {q.x/n,q.y/n,q.z/n,q.w/n};
}
inline Pose BlendPose(Pose a,Pose b,float t) {
    return {BlendRotation(a.rotation,b.rotation,t),a.position+(b.position-a.position)*t,a.valid && b.valid};
}

enum class HandShape { Relaxed, Support, Magazine, Slide, Shell, Pump, Box, Fist, Grenade };
// A gun's own closed hand around its magazine, fitted to the magazine's and the left hand's models: each finger's
// three segment angles (index first; as the magazine shape's, radians from straight towards the palm) and the
// thumb's three segment directions, in the wrist frame. Invalid: the magazine shape's shared fist.
struct HandGrasp {bool valid=false;float curl[4][3]{};Vec3 thumb[3];};
inline Pose TrackedHandReach(const Pose& head,Pose hand,float reach=.65f,int side=0) {
    if(!head.valid || !hand.valid) return hand;
    const Vec3 neck=head.position-Rotate(head.rotation,{0,.09f,-.08f});
    float yaw=HeadYaw(head.rotation);
    Vec3 shoulder=neck+Rotate({0,std::sin(yaw/2),0,std::cos(yaw/2)},{side ? .18f:-.18f,-.14f,-.02f});
    Vec3 offset=hand.position-shoulder;float distance=offset.Length();
    if(distance>reach) hand.position=shoulder+offset*(reach/distance);
    return hand;
}
} // namespace vr
