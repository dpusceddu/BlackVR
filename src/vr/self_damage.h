#pragma once
#include "vr/body.h"

namespace vr {
// The ray starts at the muzzle, with a unit direction. For a muzzle already
// inside the capsule only count shots going deeper, never shots on the way out.
inline float CapsuleEntry(Vec3 origin,Vec3 direction,Vec3 a,Vec3 b,float radius) {
    Vec3 axis=b-a, offset=origin-a;
    float length=axis.Length();
    axis=length>1e-5f ? axis*(1.f/length):Vec3{};
    float height=Dot(offset,axis),slope=Dot(direction,axis);
    Vec3 nearest=offset-axis*std::clamp(height,0.f,length);
    float r2=radius*radius;
    if(Dot(nearest,nearest)<=r2) return Dot(nearest,direction)<0 ? 0.f:INFINITY;

    // Entry into the infinite cylinder, clipped to the span between the caps.
    auto entry=[&](Vec3 p,Vec3 d) {
        float u=Dot(d,d),v=Dot(p,d),w=Dot(p,p)-r2;
        float discriminant=v*v-u*w;
        if(u<1e-8f || v>=0 || discriminant<0) return INFINITY;
        return w/(std::sqrt(discriminant)-v);
    };
    float t=entry(offset-axis*height,direction-axis*slope);
    if(std::isfinite(t) && t>=0 && height+t*slope>=0 && height+t*slope<=length) return t;
    return std::min(entry(offset,direction),entry(origin-b,direction));
}

struct ShotBody {
    Vec3 hips,chest;
    float radius=.145f;
};

struct SelfImpact {
    float distance;
    bool headshot;
    float Damage(float pellet,float health) const {return headshot ? health:pellet;}
};

inline SelfImpact TraceSelfHit(const Matrix& head,const ShotBody& body,Vec3 origin,Vec3 direction) {
    Vec3 centre=Carry(head,{0,-.015f,-.075f});
    float skull=CapsuleEntry(origin,direction,centre,centre,.105f);
    float torso=CapsuleEntry(origin,direction,body.hips,body.chest,body.radius);
    return {std::min(skull,torso),skull<torso};
}
} // namespace vr
