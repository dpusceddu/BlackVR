#pragma once
#include "vr/stereo.h"
#include <vector>

namespace vr {
inline float Dot(Vec3 a,Vec3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec3 Cross(Vec3 a,Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline Vec3 Normalized(Vec3 value,Vec3 fallback={0,0,1}) {
    float n=value.Length();return n>1e-5f ? value*(1/n):fallback;
}
inline Matrix RotateFromTo(Vec3 from,Vec3 to) {
    from=Normalized(from);to=Normalized(to);
    float d=std::clamp(Dot(from,to),-1.f,1.f);
    Vec3 axis=Cross(from,to);
    Quat q{axis.x,axis.y,axis.z,1+d};
    if(d<-.9999f) {
        axis=Normalized(Cross(from,std::fabs(from.y)<.8f ? Vec3{0,1,0}:Vec3{1,0,0}));
        q={axis.x,axis.y,axis.z,0};
    } else {
        float n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
        q={q.x/n,q.y/n,q.z/n,q.w/n};
    }
    return Rigid({q,{},true});
}
inline Vec3 Position(const Matrix& m) {return {m.m[12],m.m[13],m.m[14]};}
inline void Position(Matrix& m,Vec3 p) {m.m[12]=p.x;m.m[13]=p.y;m.m[14]=p.z;}
struct ArmJoints {Vec3 shoulder,elbow,wrist;};
// The pole fixes the elbow's bend plane. Reach is bounded before solving, including coincident targets.
inline ArmJoints SolveArm(Vec3 shoulder,Vec3 target,Vec3 pole,float upper,float lower) {
    upper=std::clamp(upper,.15f,.45f);lower=std::clamp(lower,.15f,.45f);
    Vec3 axis=Normalized(target-shoulder);
    float distance=std::clamp((target-shoulder).Length(),std::fabs(upper-lower)+.01f,upper+lower-.005f);
    Vec3 bend=pole-shoulder;bend=bend-axis*Dot(bend,axis);
    if(bend.Length()<.001f) {
        Vec3 fallback=std::fabs(axis.y)<.9f ? Vec3{0,-1,0}:Vec3{1,0,0};
        bend=fallback-axis*Dot(fallback,axis);
    }
    bend=Normalized(bend);
    float along=(upper*upper-lower*lower+distance*distance)/(2*distance);
    float out=std::sqrt(std::max(0.f,upper*upper-along*along));
    return {shoulder,shoulder+axis*along+bend*out,shoulder+axis*distance};
}
inline Matrix RotationOnly(Matrix m) {
    Position(m,{});m.m[3]=m.m[7]=m.m[11]=0;m.m[15]=1;return m;
}
} // namespace vr

namespace vr {
// Temporary render edits may encounter the same animation buffer through two aliases.
// Save it once and preserve the engine's non-geometric W lanes.
class RigPatch {
    struct Saved {float* at;std::array<float,16> value;};
    std::vector<Saved> saved_;
public:
    ~RigPatch() {Restore();}
    void Apply(float* at,const Matrix& value) {
        for(auto& entry:saved_) if(entry.at==at) return;
        Saved entry{at,{}};std::copy_n(at,16,entry.value.begin());saved_.push_back(entry);
        for(int row=0;row<4;row++) for(int column=0;column<3;column++) at[row*4+column]=value.m[row*4+column];
    }
    void Restore() {
        for(auto it=saved_.rbegin();it!=saved_.rend();++it) std::copy(it->value.begin(),it->value.end(),it->at);
        saved_.clear();
    }
};
}
