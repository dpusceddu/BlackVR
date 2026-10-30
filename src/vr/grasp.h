#pragma once
#include "vr/types.h"
#include <algorithm>

namespace vr {
inline float Dot(Vec3 a,Vec3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec3 Normalized(Vec3 value,Vec3 fallback={0,0,1}) {
    float n=value.Length();return n>1e-5f ? value*(1/n):fallback;
}
inline Pose Attach(const Pose& parent,const Pose& local) {
    return {Multiply(parent.rotation,local.rotation),parent.position+Rotate(parent.rotation,local.position),parent.valid && local.valid};
}
inline Pose Detach(const Pose& object,const Pose& attachment) {
    auto rotation=Multiply(object.rotation,Conjugate(attachment.rotation));
    return {rotation,object.position-Rotate(rotation,attachment.position),object.valid && attachment.valid};
}
// Place a gun so its rear (shooting) palm sits on the grip origin, keeping the aim direction.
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

enum class HandShape { Relaxed, Support, Magazine, Slide, Shell, Pump };
inline Pose TrackedHandReach(const Pose& head,Pose hand,float reach=.65f) {
    if(!head.valid || !hand.valid) return hand;
    float yaw=Yaw(head.rotation);
    Vec3 shoulder=head.position+Rotate({0,std::sin(yaw/2),0,std::cos(yaw/2)},{-.18f,-.23f,.06f});
    Vec3 offset=hand.position-shoulder;float distance=offset.Length();
    if(distance>reach) hand.position=shoulder+offset*(reach/distance);
    return hand;
}
} // namespace vr
