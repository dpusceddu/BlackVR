#pragma once
#include "vr/stereo.h"
#include "vr/grasp.h"
#include "vr/grenade.h"
#include <cstring>
#include <string_view>
#include <vector>

namespace vr {
inline Vec3 Cross(Vec3 a,Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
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
// The pole an arm bends towards: a tracked elbow, while it stands at least 3 cm off the line from the shoulder to the
// hand, as then it says which way the elbow points; otherwise `fallback`.
inline Vec3 ElbowPole(Vec3 shoulder,Vec3 hand,Vec3 elbow,Vec3 fallback) {
    const Vec3 line=Normalized(hand-shoulder),off=elbow-shoulder-line*Dot(elbow-shoulder,line);
    return off.Length()>=.03f ? elbow:fallback;
}
// The pole the left elbow bends towards, placed as VR arm solvers commonly place it: the elbow swings with the hand's
// roll. `fallback` gives the direction a hand-free elbow takes (down and out from the shoulder); the back of the hand,
// opposite `thumb`, turns that by up to 44 degrees (the two directions across the arm summed, the hand's at
// kElbowFollow), so the elbow drops out as the palm turns down and tucks in as it turns up, and the forearm twists
// only the rest. At that weight the sum never vanishes, so the elbow never flips. A tracked elbow is then followed by
// how clearly it stands off the line from the shoulder to the hand: not at all within 1 cm, wholly from 4 cm, turning
// about that line between the two directions; `follow` is how far. No state is kept from frame to frame.
constexpr float kElbowFollow=.7f;
inline Vec3 FollowingElbowPole(Vec3 shoulder,Vec3 hand,Vec3 thumb,Vec3 fallback,const Vec3* tracked,float* follow) {
    const Vec3 axis=Normalized(hand-shoulder);
    auto across=[&](Vec3 v) {Vec3 p=v-axis*Dot(v,axis);return p.Length()>1e-5f ? Normalized(p):Vec3{};};
    const Vec3 base=across(fallback-shoulder);
    Vec3 direction=across(base+across(thumb*-1.f)*kElbowFollow);
    if(direction.Length()==0) direction=base;
    float weight=0;
    if(tracked) {
        Vec3 off=*tracked-shoulder;off=off-axis*Dot(off,axis);
        weight=std::clamp((off.Length()-.01f)/.03f,0.f,1.f);
        if(weight>0) {
            Vec3 toward=Normalized(off);
            float angle=weight*std::atan2(Dot(axis,Cross(direction,toward)),Dot(direction,toward));
            direction=direction*std::cos(angle)+Cross(axis,direction)*std::sin(angle);
        }
    }
    if(follow) *follow=weight;
    return shoulder+axis*((hand-shoulder).Length()*.5f)+direction*.3f;
}
// Keep a held object's wrist attachment exact. At extreme reach let the shoulder
// yield, rather than stretching the bones or detaching the hand from its object.
inline ArmJoints SolveAttachedArm(Vec3 shoulder,Vec3 target,Vec3 pole,float upper,float lower) {
    auto joints=SolveArm(shoulder,target,pole,upper,lower);
    auto correction=target-joints.wrist;
    return {joints.shoulder+correction,joints.elbow+correction,target};
}
// Keep a short fore-end grasp in place while the forearm approaches it at an
// authored angle. Move the virtual shoulder only as far as the upper arm needs;
// neither bone stretches and the wrist/palm attachment remains exact.
inline ArmJoints SolveGraspArm(Vec3 shoulder,Vec3 wrist,Vec3 approach,float upper,float lower) {
    upper=std::clamp(upper,.15f,.45f);lower=std::clamp(lower,.15f,.45f);
    auto forward=Normalized(approach),elbow=wrist-forward*lower;
    auto upper_axis=Normalized(elbow-shoulder,{0,-1,0});
    constexpr float cosine=.4226183f,sine=.9063078f; // at most 65 degrees of elbow bend
    float alignment=Dot(upper_axis,forward);
    if(alignment<cosine) {
        auto fallback=Normalized(Cross(forward,std::fabs(forward.y)<.9f ? Vec3{0,1,0}:Vec3{1,0,0}));
        auto side=Normalized(upper_axis-forward*alignment,fallback);
        upper_axis=forward*cosine+side*sine;
    }
    return {elbow-upper_axis*upper,elbow,wrist};
}
inline Matrix RotationOnly(Matrix m) {
    Position(m,{});m.m[3]=m.m[7]=m.m[11]=0;m.m[15]=1;return m;
}
// The rotation carrying a bone lying along `from` onto `to`, and the hinge `from_hinge` across it onto `to_hinge`. Two
// bones carried with the same hinges turn against each other about the hinge alone, as an elbow does.
inline Matrix AlignWithHinge(Vec3 from,Vec3 from_hinge,Vec3 to,Vec3 to_hinge) {
    auto frame=[](Vec3 along,Vec3 hinge,Vec3* axes) {
        axes[0]=Normalized(along);axes[1]=Normalized(hinge-axes[0]*Dot(hinge,axes[0]));axes[2]=Cross(axes[0],axes[1]);
    };
    Vec3 a[3],b[3];frame(from,from_hinge,a);frame(to,to_hinge,b);
    auto at=[](Vec3 v,int i) {return i==0 ? v.x:i==1 ? v.y:v.z;};
    Matrix m=Matrix::Identity();
    for(int i=0;i<3;i++) for(int j=0;j<3;j++) {
        float sum=0;for(int k=0;k<3;k++) sum+=at(a[k],i)*at(b[k],j);
        m.m[i*4+j]=sum;
    }
    return m;
}
// How far a left hand is turned palm down (pronated) about its forearm, in radians: from where it stands thumb up
// across the elbow's hinge, its thumb square to the hinge and the forearm (a forearm held forward from an upper arm
// hanging down, thumb up, palm facing in). `forearm` runs from elbow to wrist, `hinge` is the upper arm crossed with
// the forearm, and `wrist` a native wrist frame, whose -Y points to the thumb (TrackedWristBasis).
inline float LeftPronation(Vec3 forearm,Vec3 hinge,const Matrix& wrist) {
    forearm=Normalized(forearm);hinge=Normalized(hinge-forearm*Dot(hinge,forearm));
    const Vec3 up=Cross(hinge,forearm),thumb{-wrist.m[4],-wrist.m[5],-wrist.m[6]};
    return std::atan2(Dot(Cross(up,thumb),forearm),Dot(up,thumb));
}
// Capture against the actual gun transform in the palette's model space. Applying the
// same reference must reproduce the native wrist exactly, without a coordinate-system flip.
inline bool CaptureWristGrasp(const Matrix& native_wrist,const Matrix& gun_model,Matrix& grasp) {
    Matrix inverse;
    if(!Inverse(RotationOnly(gun_model),inverse)) return false;
    grasp=RotationOnly(Product(RotationOnly(native_wrist),inverse));return true;
}
// Place a wrist at the requested orientation with the wrist/knuckle midpoint on the grip.
// The knuckle offset is in wrist space, so it must turn with the hand during recoil.
inline Matrix WristOnPalm(Matrix orientation,const Matrix& knuckle_from_wrist,Vec3 palm) {
    orientation=RotationOnly(orientation);
    auto knuckle=Position(Product(knuckle_from_wrist,orientation));
    Position(orientation,palm-knuckle*.5f);return orientation;
}
// The angle a rotation turns by about an axis, right-handed, from -pi to pi: its swing-twist split, so a bend about
// any axis across this one adds nothing
inline float TwistAbout(const Matrix& rotation,Vec3 axis) {
    axis=Normalized(axis);
    const auto& m=rotation.m;
    Quat q=FromAxes({m[0],m[1],m[2]},{m[4],m[5],m[6]},{m[8],m[9],m[10]});
    if(q.w<0) q={-q.x,-q.y,-q.z,-q.w};
    return 2*std::atan2(q.x*axis.x+q.y*axis.y+q.z*axis.z,q.w);
}
inline Matrix TurnAbout(Vec3 axis,float angle) {
    axis=Normalized(axis);float s=std::sin(angle/2);
    return Rigid({{axis.x*s,axis.y*s,axis.z*s,std::cos(angle/2)},{},true});
}

// Native first-person wrist axes: -X runs down the fingers, -Y towards the thumb,
// +Z into the palm. Map those to a tracked left palm facing right, fingers forward.
// X/Z signs here include VrPose's conversion from OpenXR to player coordinates.
inline Matrix TrackedWristBasis() {
    Matrix m;m.m={0,0,-1,0, 0,-1,0,0, -1,0,0,0, 0,0,0,1};return m;
}
// Original magazine joint axes relative to the muzzle, including VrPose's X/Z conversion.
inline Matrix PistolMagazineBasis() {
    Matrix m=Matrix::Identity();m.m[0]=m.m[10]=-1;return m;
}
inline int HandFingerSlot(std::string_view name) {
    constexpr std::string_view digits[]={"Finger1","Finger2","Finger3","Finger4","Thumb"};
    constexpr std::string_view joints[]={"_Top_lft","_Mid_lft","_Tip_lft"};
    for(int digit=0;digit<5;digit++) for(int joint=0;joint<3;joint++)
        if(name.starts_with(digits[digit]) && name.substr(digits[digit].size())==joints[joint]) return digit*3+joint;
    return -1;
}
// The Uzi omits only Finger4_Tip_lft. Supply its reference length from the adjacent
// finger so its visible middle joint can be posed; no missing bone is drawn or added.
inline bool CompleteUziFingers(std::array<Matrix,15>& reference,unsigned present) {
    constexpr unsigned all=(1u<<15)-1,tip=1u<<11;
    if(present!=(all^tip)) return false;
    Vec3 middle=Position(reference[10]),direction=Normalized(middle-Position(reference[9]));
    float length=(Position(reference[8])-Position(reference[7])).Length();
    reference[11]=reference[10];Position(reference[11],middle+direction*length);
    return true;
}
// The thumb's three joints, open and closed on a magazine (wrist space).
constexpr Vec3 kThumbOpen[]={{-.8f,-.4f,.25f},{-.9f,-.2f,.1f},{-1,0,0}};
constexpr Vec3 kThumbClosed[]={{-.75f,-.20f,.63f},{-.95f,.25f,-.20f},{-.95f,.2f,-.1f}};
// The fingers' joint angles, open: each phalanx's direction from the wrist's, about its Y.
constexpr float kRelaxedCurl[]={.18f,.45f,.70f};
// The free hand's fist: the fingers rolled in, their tips back against the palm.
constexpr float kFistCurl[]={1.40f,2.95f,3.95f};
// Reference matrices are captured in wrist space, so native animation no longer
// opens the fingers while carrying a magazine. Preserve each phalanx's length.
// A valid `grasp` replaces the magazine, support, slide, shell or box shape's curl and closed thumb.
inline std::array<Matrix,15> PoseHandFingers(const std::array<Matrix,15>& reference,HandShape shape,float closure,
                                             const HandGrasp* grasp=nullptr) {
    if(grasp && (!grasp->valid || (shape!=HandShape::Magazine && shape!=HandShape::Support && shape!=HandShape::Slide &&
                                   shape!=HandShape::Shell && shape!=HandShape::Box && shape!=HandShape::Grenade))) grasp=nullptr;
    // The SPAS artist-authored fore-end grasp is also its pump grasp.
    if(shape==HandShape::Pump && closure>.999f) return reference;
    std::array<Matrix,15> result;
    const float* relaxed=kRelaxedCurl;
    const float magazine[]={.95f,2.40f,3.15f},slide[]={.75f,1.90f,2.70f},support[]={.80f,2.10f,2.80f};
    const float shell[]={.95f,2.4f,3.15f};
    // A box held by its side: the fingers flat along it and hooked over its far edge, the thumb half closed.
    const float box[]={.30f,1.25f,1.80f};
    const float* fist=kFistCurl;
    const float* curled=shape==HandShape::Shell ? shell:shape==HandShape::Magazine || shape==HandShape::Grenade ? magazine:shape==HandShape::Slide ? slide:
        shape==HandShape::Box ? box:shape==HandShape::Fist ? fist:support;
    closure=shape==HandShape::Relaxed ? 0.f:std::clamp(closure,0.f,1.f);
    for(int digit=0;digit<5;digit++) {
        Vec3 position=Position(reference[digit*3]);
        for(int joint=0;joint<3;joint++) {
            int slot=digit*3+joint;
            Vec3 direction;
            if(digit<4) {
                float target=grasp ? grasp->curl[digit][joint]:curled[joint];
                float angle=relaxed[joint]+(target-relaxed[joint])*(shape==HandShape::Pump ? 0.f:closure);
                if(shape==HandShape::Shell && digit>0 && !grasp) angle+=(joint==0 ? .35f:.15f)*closure;
                direction={-std::cos(angle),0,std::sin(angle)};
            } else {
                const Vec3* open=kThumbOpen;const Vec3* closed=kThumbClosed;
                constexpr Vec3 pinch[]={{-.95f,-.1f,.3f},{-.95f,.15f,-.1f},{-.95f,.15f,.15f}};
                float blend=shape==HandShape::Pump ? 0.f:shape==HandShape::Box && !grasp ? .4f*closure:closure;
                Vec3 shut=grasp ? grasp->thumb[joint]:shape==HandShape::Shell ? pinch[joint]:closed[joint];
                direction=Normalized(open[joint]*(1-blend)+shut*blend);
            }
            Vec3 old_direction{-reference[slot].m[0],-reference[slot].m[1],-reference[slot].m[2]};
            if(shape==HandShape::Pump) direction=Normalized(direction*(1-closure)+Normalized(old_direction)*closure);
            result[slot]=Product(RotationOnly(reference[slot]),RotateFromTo(old_direction,direction));
            Position(result[slot],position);
            if(joint<2) position=position+direction*(Position(reference[slot+1])-Position(reference[slot])).Length();
        }
    }
    return result;
}
// A grenade held in the posed left fist, fitted to its measured shape (`scale` times the game's size). Its middle
// sits kGrenadeAlongPalm of the way from the wrist to the middle knuckle, with its widest band kGrenadePalm out from
// the bones' line, against the palm; its mesh Y runs along the fist, from the little finger to the thumb. Further
// back, towards the wrist, a 3 cm grenade left the first finger joints curled into the palm as far as a fist without
// reaching it; at 85% they bend 45 to 60 degrees and the rest wrap it, from a 3 to a 5 cm radius.
// Each finger then curls joint by joint, from open, until the end of the phalanx touches the grenade's surface at
// that finger's height, kGrenadeFinger out from the bone, or as far as a fist where it misses the grenade. The thumb
// wraps it from the other side, ending opposite the fingers: closed as a magazine is held, it lay along the fingers,
// which looked awkward in the headset. `closure` eases from the open hand as other shapes do. `origin` is where the mesh's
// own origin goes, in the tracked hand's space, as GrenadeInHand's offset is.
constexpr float kGrenadeAlongPalm=.85f,kGrenadePalm=.015f,kGrenadeFinger=.009f,kGrenadeThumb=.011f,kThumbShort=.44f; // 25 degrees
// Closes the posed fingers and thumb on a body, from the open hand by `closure`. `clearance(p,margin)` is how far a
// wrist-space point stands outside the body's surface, less `margin`; `centre` is the middle of the body the fingers
// wrap, in wrist space, its axis taken across the palm, along Y. Each finger curls joint by joint, from open, until
// the end of the phalanx touches it, kGrenadeFinger out from the bone, or as far as a fist where it misses. The thumb
// wraps it from the other side, ending opposite the fingers (see below). A phalanx is tested at its end, enough on a
// round body, or at `samples` points along it, so that a box's edge does not cut into its middle.
template<class Clearance>
inline HandGrasp WrapFingersGrasp(const std::array<Matrix,15>& reference,Clearance clearance,Vec3 centre,int samples=1) {
    HandGrasp grasp;
    grasp.valid=true;
    Vec3 knuckle=Position(reference[3]);
    // How far a phalanx from `at` along `direction` stands clear: at its end, or at `samples` points along it.
    auto segment=[&](Vec3 at,Vec3 direction,float length,float margin) {
        float worst=1e9f;
        for(int i=1;i<=samples;i++) worst=std::min(worst,clearance(at+direction*(length*float(i)/float(samples)),margin));
        return worst;
    };
    auto length=[&](int slot,int joint) {
        // The tip has no bone past it: its phalanx is taken as 80% of the middle one.
        int from=joint<2 ? slot:slot-1;
        return (Position(reference[size_t(from+1)])-Position(reference[size_t(from)])).Length()*(joint<2 ? 1.f:.8f);
    };
    auto curl=[](float angle) {return Vec3{-std::cos(angle),0,std::sin(angle)};};
    // How far round the grenade a point is, looking down its axis: 0 on the wrist's side, 90 degrees on the far side
    // from the palm, 180 past the knuckles, and on round to 270 against the palm.
    auto around=[&](Vec3 p) {
        float angle=std::atan2(p.z-centre.z,p.x-centre.x);
        return angle<-1.5707963f ? angle+6.2831853f:angle;
    };
    // The fingertips' place round it, the nearest the thumb's side of those that wrap it.
    float fingertips=2.6f;
    for(int digit=0;digit<5;digit++) {
        int first=digit*3;
        Vec3 position=Position(reference[size_t(first)]);
        if(digit<4) {
            float previous=kRelaxedCurl[0];Vec3 at=position;int touching=0;
            for(int joint=0;joint<3;joint++) {
                float low=std::max(kRelaxedCurl[joint],previous),high=std::max(kFistCurl[joint],low),l=length(first+joint,joint);
                float touch=high;
                constexpr int steps=48;
                for(int i=1;i<=steps;i++) {
                    float angle=low+(high-low)*float(i)/steps;
                    if(segment(at,curl(angle),l,kGrenadeFinger)>0) continue;
                    float a=low+(high-low)*float(i-1)/steps,b=angle;
                    for(int k=0;k<8;k++) {float m=(a+b)*.5f;(segment(at,curl(m),l,kGrenadeFinger)>0 ? a:b)=m;}
                    touch=a;touching|=1<<joint;break;
                }
                previous=touch;at=at+curl(touch)*l;
                grasp.curl[digit][joint]=touch;
            }
            // A finger past the grenade's end rolls into a fist, and its tip may still meet the narrow end from the
            // wrist's side: only one lying on the grenade from its first joint wraps it.
            if((touching&5)==5) fingertips=std::min(fingertips,around(at));
        } else {
            // The thumb wraps the other way round, from the wrist's side: each joint turns from across the palm
            // (+Z) towards the fingertips (-X) until it touches, so it ends on the grenade's far side, opposite the
            // fingers, and stops kThumbShort short of their tips rather than crossing them. A joint that would start
            // inside the grenade, where it widens down its side, turns back out to its surface instead. The thumb
            // runs down across the grenade to between the first two fingers' heights.
            float index=Position(reference[0]).y;
            for(int other=1;other<4;other++) index=std::min(index,Position(reference[size_t(other*3)]).y);
            float meet=(index+knuckle.y)*.5f,remaining=0,previous=0;
            for(int joint=0;joint<3;joint++) remaining+=length(first+joint,joint);
            Vec3 at=position;
            for(int joint=0;joint<3;joint++) {
                float l=length(first+joint,joint),slope=std::clamp((meet-at.y)/std::max(remaining,1e-3f),-.7f,.7f);
                auto wrap=[&](float angle) {return Normalized(Vec3{-std::sin(angle),slope,std::cos(angle)});};
                // Clear while outside the grenade and short of the fingertips.
                auto clear=[&](float angle) {
                    Vec3 dir=wrap(angle);
                    Vec3 end=at+dir*l;
                    return segment(at,dir,l,kGrenadeThumb)>0 && around(end)<fingertips-kThumbShort;
                };
                float low=previous,high=low+(joint ? 1.2f:1.6f),touch=high;
                constexpr int steps=48;
                if(!clear(low)) {
                    // Already in: back out, towards across the palm, to where it is clear.
                    touch=low;
                    for(int i=1;i<=steps;i++) {float angle=low-1.2f*float(i)/steps;touch=angle;if(clear(angle)) break;}
                } else for(int i=1;i<=steps;i++) {
                    float angle=low+(high-low)*float(i)/steps;
                    if(clear(angle)) continue;
                    float a=low+(high-low)*float(i-1)/steps,b=angle;
                    for(int k=0;k<8;k++) {float m=(a+b)*.5f;(clear(m) ? a:b)=m;}
                    touch=a;break;
                }
                Vec3 fitted=wrap(touch);
                previous=touch;at=at+fitted*l;remaining-=l;
                grasp.thumb[joint]=fitted;
            }
        }
    }
    return grasp;
}
template<class Clearance>
inline std::array<Matrix,15> WrapFingers(const std::array<Matrix,15>& reference,Clearance clearance,Vec3 centre,float closure,
                                         int samples=1) {
    HandGrasp grasp=WrapFingersGrasp(reference,clearance,centre,samples);
    return PoseHandFingers(reference,HandShape::Grenade,closure,&grasp);
}
struct GrenadeGrip {bool valid=false;Vec3 centre,origin;std::array<Matrix,15> fingers;};
inline GrenadeGrip GripGrenade(const std::array<Matrix,15>& reference,const GrenadeShape& shape,float scale,float closure) {
    GrenadeGrip grip;
    if(!shape.valid || scale<=0) return grip;
    closure=std::clamp(closure,0.f,1.f);
    struct Cache {
        std::array<Matrix,15> reference{};
        GrenadeShape shape{};
        float scale=0;
        Vec3 centre,origin;
        HandGrasp grasp{};
    };
    static Cache cache;
    if(cache.scale!=scale || std::memcmp(&cache.reference,&reference,sizeof(reference))!=0 ||
       std::memcmp(&cache.shape,&shape,sizeof(shape))!=0) {
        // Wrist space: -X down the fingers, -Y towards the thumb, +Z into the palm. The mesh is drawn turned as the
        // tracked hand, so its X, Y and Z run along the wrist's -Z, -Y and -X.
        Vec3 knuckle=Position(reference[3]);float across=0;
        for(int digit=0;digit<4;digit++) across+=Position(reference[size_t(digit*3)]).y*.25f;
        Vec3 centre{knuckle.x*kGrenadeAlongPalm,across,knuckle.z*kGrenadeAlongPalm+kGrenadePalm+shape.widest*scale};
        Vec3 c=shape.centre;
        Vec3 origin=centre+Vec3{c.z,c.y,c.x}*scale;
        auto clearance=[&](Vec3 p,float margin) {
            float height=c.y-(p.y-centre.y)/scale;
            return std::hypot(p.x-centre.x,p.z-centre.z)-(shape.Radius(height)*scale+margin);
        };
        cache.reference=reference;cache.shape=shape;cache.scale=scale;
        cache.centre=centre;cache.origin={origin.z,-origin.y,origin.x};
        cache.grasp=WrapFingersGrasp(reference,clearance,centre);
    }
    grip.centre=cache.centre;grip.origin=cache.origin;
    grip.fingers=PoseHandFingers(reference,HandShape::Grenade,closure,&cache.grasp);
    grip.valid=true;
    return grip;
}
// An angled wrist needs an opposing grasp, not the same crosswise finger curl.
// Place the fingers and thumb around the two handguard sides with a two-bone
// solve, preserving the reference lengths and easing from the unclosed pose.
inline std::array<Matrix,15> PoseUziSupportFingers(const std::array<Matrix,15>& reference,Quat rotation,Vec3 palm_at,float closure) {
    auto result=PoseHandFingers(reference,HandShape::Support,closure);
    float t=std::clamp(closure,0.f,1.f);if(t<=0) return result;
    auto basis=TrackedWristBasis();
    auto to_gun=[&](Vec3 v) {
        const auto& m=basis.m;
        Vec3 player{v.x*m[0]+v.y*m[4]+v.z*m[8],v.x*m[1]+v.y*m[5]+v.z*m[9],v.x*m[2]+v.y*m[6]+v.z*m[10]};
        return Rotate(rotation,{-player.x,player.y,-player.z});
    };
    auto x=to_gun({1,0,0}),y=to_gun({0,1,0}),z=to_gun({0,0,1});
    auto from_gun=[&](Vec3 v) {return Vec3{Dot(v,x),Dot(v,y),Dot(v,z)};};
    auto palm=Position(reference[3])*.5f;
    for(int digit=0;digit<5;digit++) {
        int first=digit*3;bool thumb=digit==4;float side=thumb ? -1.f:1.f;
        auto base=to_gun(Position(result[first])-palm);
        auto middle=to_gun(Position(result[first+1])-palm),tip=to_gun(Position(result[first+2])-palm);
        Vec3 target{side*.037f-palm_at.x,.04f,base.z-(thumb ? .04f:0.f)};
        auto end=tip*(1-t)+target*t;
        float upper=(Position(reference[first+1])-Position(reference[first])).Length();
        float lower=(Position(reference[first+2])-Position(reference[first+1])).Length();
        auto axis=Normalized(end-base);float distance=std::clamp((end-base).Length(),std::fabs(upper-lower)+.00001f,upper+lower-.00001f);
        end=base+axis*distance;
        auto pole=middle*(1-t)+(base+Vec3{side*.1f,0,0})*t;
        auto bend=Normalized(pole-base-axis*Dot(pole-base,axis),Normalized(Cross(axis,{0,0,1})));
        float along=(upper*upper-lower*lower+distance*distance)/(2*distance);
        middle=base+axis*along+bend*std::sqrt(std::max(0.f,upper*upper-along*along));
        auto last=Normalized(end-middle);
        auto old_tip=to_gun({-result[first+2].m[0],-result[first+2].m[1],-result[first+2].m[2]});
        Vec3 directions[]={Normalized(middle-base),last,Normalized(old_tip*(1-t)+Normalized(last+Vec3{-side*.8f,0,0})*t)};
        Vec3 positions[]={base,middle,end};
        for(int joint=0;joint<3;joint++) {
            int slot=first+joint;Vec3 old_direction{-reference[slot].m[0],-reference[slot].m[1],-reference[slot].m[2]};
            result[slot]=Product(RotationOnly(reference[slot]),RotateFromTo(old_direction,from_gun(directions[joint])));
            Position(result[slot],palm+from_gun(positions[joint]));
        }
    }
    return result;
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
