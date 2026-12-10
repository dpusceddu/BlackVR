#pragma once
#include "vr/rig.h"
#include <cmath>

namespace vr {
// A box held in the hand, where the grasp is not fixed: `held` is the box's pose in the tracked hand (whose origin is
// the wrist, -Z along the fingers, +X out of the palm, +Y towards the thumb), `low` and `high` its corners in its own
// frame, `along` the axis of its own frame the fingers close round.
struct HeldBox {Pose held;Vec3 low,high;int along=2;};
inline float Axis(Vec3 v,int axis) {return axis==0 ? v.x:axis==1 ? v.y:v.z;}
inline void SetAxis(Vec3& v,int axis,float value) {(axis==0 ? v.x:axis==1 ? v.y:v.z)=value;}
// A wrist-space point (the finger reference's space: the hand's (z,-y,x)) in the box's frame.
inline Vec3 BoxLocal(const HeldBox& box,Vec3 wrist) {
    return Rotate(Conjugate(box.held.rotation),Vec3{wrist.z,-wrist.y,wrist.x}-box.held.position);
}
// How far a point in the box's frame stands outside it; negative inside.
inline float BoxDistance(const HeldBox& box,Vec3 l) {
    Vec3 out{std::max({box.low.x-l.x,l.x-box.high.x,0.f}),std::max({box.low.y-l.y,l.y-box.high.y,0.f}),
             std::max({box.low.z-l.z,l.z-box.high.z,0.f})};
    if(out.Length()>0) return out.Length();
    return std::max({box.low.x-l.x,l.x-box.high.x,box.low.y-l.y,l.y-box.high.y,box.low.z-l.z,l.z-box.high.z});
}
// Where the thumb's pad goes: on the face whose outward normal is `sign` along `axis`, `inset` in from its edges, and no
// part of the thumb above `top` along the box's Y (below a stock, say).
struct ThumbFace {int axis=0;float sign=-1,inset=.004f,top=1e9f;};
constexpr float kBoxFinger=.009f,kBoxThumb=.011f;
// Close the four fingers on the box, as the offline fits did: WrapFingers curls each joint until it touches, then a joint
// left in the box straightens until it rests on it, the joint before it with it where it would otherwise bend back
// more than 9 degrees. Returns each joint's curl, as HandGrasp holds them.
inline void CloseFingersOnBox(const std::array<Matrix,15>& reference,const HeldBox& box,HandGrasp& grasp) {
    auto clearance=[&](Vec3 p,float margin) {return BoxDistance(box,BoxLocal(box,p))-margin;};
    // The fingers wrap round the box's middle line where it passes the palm.
    Vec3 at=BoxLocal(box,Position(reference[3])*kGrenadeAlongPalm),middle=(box.low+box.high)*.5f;
    SetAxis(middle,box.along,std::clamp(Axis(at,box.along),Axis(box.low,box.along),Axis(box.high,box.along)));
    Vec3 hand=box.held.position+Rotate(box.held.rotation,middle);
    auto fingers=WrapFingers(reference,clearance,Vec3{hand.z,-hand.y,hand.x},1.f,6);
    constexpr float kBack=.15f;
    for(int digit=0;digit<4;digit++) {
        float angle[3];
        for(int joint=0;joint<3;joint++) {
            const auto& m=fingers[size_t(digit*3+joint)];
            angle[joint]=std::atan2(-m.m[2],m.m[0]);
        }
        auto length=[&](int joint) {
            size_t s=size_t(digit*3+joint);
            return joint<2 ? (Position(reference[s+1])-Position(reference[s])).Length():
                (Position(reference[s])-Position(reference[s-1])).Length()*.8f;
        };
        auto start=[&](int joint) {
            Vec3 p=Position(reference[size_t(digit*3)]);
            for(int k=0;k<joint;k++) p=p+Vec3{-std::cos(angle[k]),0,std::sin(angle[k])}*length(k);
            return p;
        };
        auto worst=[&](int joint) {
            Vec3 p=start(joint),direction{-std::cos(angle[joint]),0,std::sin(angle[joint])};float w=1;
            for(int k=1;k<=8;k++) w=std::min(w,clearance(p+direction*(length(joint)*float(k)/8),kBoxFinger));
            return w;
        };
        for(int joint=0;joint<3;joint++)
            for(int i=0;i<200 && worst(joint)<-.001f;i++) {
                if(joint>0 && angle[joint]<=angle[joint-1]-kBack) for(int k=0;k<joint;k++) angle[k]-=.02f;
                angle[joint]-=.02f;
            }
        for(int joint=0;joint<3;joint++) grasp.curl[digit][joint]=angle[joint];
    }
}
// Set the thumb's pad on a face of the box, clear of it and of the fingers, from `grasp.thumb` as a start: a pattern
// search over each joint's two angles, scored as the offline fits were (the pad on the face, no skin in the box or in
// the fingers, the metacarpal within 40 degrees of rest, no joint bent more than 69 degrees). The fingers are those
// `grasp.curl` gives. A few hundred scores from each of three starts (more found no better grasp on eleven logged sniper
// grabs); run once per grasp, 0.5 to 3 ms.
inline float SetThumbOnBox(const std::array<Matrix,15>& reference,const HeldBox& box,ThumbFace face,HandGrasp& grasp,int starts=3) {
    // The fingers' segments, in the box's frame.
    Vec3 finger_a[12],finger_b[12];
    for(int digit=0;digit<4;digit++) {
        Vec3 p=Position(reference[size_t(digit*3)]);
        for(int joint=0;joint<3;joint++) {
            size_t s=size_t(digit*3+joint);
            float l=joint<2 ? (Position(reference[s+1])-Position(reference[s])).Length():
                (Position(reference[s])-Position(reference[s-1])).Length()*.8f;
            Vec3 q=p+Vec3{-std::cos(grasp.curl[digit][joint]),0,std::sin(grasp.curl[digit][joint])}*l;
            finger_a[digit*3+joint]=BoxLocal(box,p);finger_b[digit*3+joint]=BoxLocal(box,q);p=q;
        }
    }
    auto to_segment=[](Vec3 p,Vec3 a,Vec3 b) {
        Vec3 ab=b-a;float t=std::clamp(Dot(p-a,ab)/std::max(Dot(ab,ab),1e-9f),0.f,1.f);return (p-(a+ab*t)).Length();
    };
    Vec3 root=Position(reference[12]);
    float length[3]={(Position(reference[13])-root).Length(),(Position(reference[14])-Position(reference[13])).Length(),0};
    length[2]=length[1]*.8f;
    Vec3 rest=Normalized(Position(reference[13])-root);
    auto direction=[](float a,float e) {return Vec3{-std::cos(e)*std::cos(a),-std::cos(e)*std::sin(a),std::sin(e)};};
    auto on_face=[&](Vec3 l,float& off) {
        float plane=face.sign>0 ? Axis(box.high,face.axis):Axis(box.low,face.axis);
        off=0;
        for(int i=0;i<3;i++) if(i!=face.axis) {
            float v=Axis(l,i),o=std::max({0.f,Axis(box.low,i)+face.inset-v,v-Axis(box.high,i)+face.inset});off+=o*o;
        }
        return (Axis(l,face.axis)-plane)*face.sign;
    };
    auto cost=[&](const float* x) {
        Vec3 d[3];for(int k=0;k<3;k++) d[k]=direction(x[2*k],x[2*k+1]);
        Vec3 p=root;float c=0;
        for(int k=0;k<3;k++) {
            Vec3 q=p+d[k]*length[k];
            for(int i=0;i<=8;i++) {
                Vec3 l=BoxLocal(box,p+(q-p)*(float(i)/8));
                float in=std::min(0.f,BoxDistance(box,l)-kBoxThumb),high=std::max(0.f,l.y+kBoxThumb-face.top);
                c+=(in*in+high*high)*2000;
                float near=1;for(int f=0;f<12;f++) near=std::min(near,to_segment(l,finger_a[f],finger_b[f]));
                float touch=std::min(0.f,near-kBoxThumb-kBoxFinger);c+=touch*touch*500;
                if(k>0 && i>=2) {
                    float off,dist=on_face(l,off),w=k==2 ? 1.f:.4f;
                    c+=w*((dist-kBoxThumb)*(dist-kBoxThumb)*50+off*50);
                }
            }
            p=q;
        }
        float dev=std::acos(std::clamp(Dot(d[0],rest),-1.f,1.f))-.698f;if(dev>0) c+=dev*dev*20;
        for(int k=0;k<2;k++) {float b=std::acos(std::clamp(Dot(d[k],d[k+1]),-1.f,1.f))-1.2f;if(b>0) c+=b*b*20;}
        return c;
    };
    float start[6];
    for(int k=0;k<3;k++) {
        Vec3 v=Normalized(grasp.thumb[k]);start[2*k]=std::atan2(-v.y,-v.x);start[2*k+1]=std::asin(std::clamp(v.z,-1.f,1.f));
    }
    float best[6],best_cost=1e30f;
    for(int s=0;s<starts;s++) {
        float x[6];for(int i=0;i<6;i++) x[i]=start[i];
        if(s>0) {float turn=(s-1)%2 ? .5f:-.5f;x[((s-1)/2)%3*2+((s-1)/6)]+=turn;x[1]+=s>4 ? .3f:-.3f;}
        float c=cost(x);
        for(float step=.25f;step>.004f;) {
            bool better=false;
            for(int i=0;i<6;i++) for(float sign:{1.f,-1.f}) {
                float old=x[i];x[i]+=sign*step;float t=cost(x);
                if(t<c) {c=t;better=true;} else x[i]=old;
            }
            if(!better) step*=.5f;
        }
        if(c<best_cost) {best_cost=c;for(int i=0;i<6;i++) best[i]=x[i];}
    }
    for(int k=0;k<3;k++) grasp.thumb[k]=direction(best[2*k],best[2*k+1]);
    return best_cost;
}
} // namespace vr
