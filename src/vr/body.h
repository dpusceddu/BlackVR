#pragma once
#include "vr/rig.h"
#include <optional>
#include <string_view>
#include <vector>

namespace vr {
// The player's body below the head, drawn with one of the game's character models (Tom's, BC1_TOM). A character
// model's space is Y up, +Z forward and +X to the character's left, in metres, with the feet at 0. Its bones carry
// inverse bind matrices, and a palette entry is a bone's posed matrix in the model's space. The body's palette entry
// for a bone is its bind matrix times a move in the model's space (`PoseBody`), so the bone's vertices at rest are
// carried by that move alone.
enum class BodyPart : uint8_t {Torso, Head, Arm, Thigh, Shin, Foot};
struct BodyRig {
    std::vector<BodyPart> parts;  // by bone
    std::vector<int> sides;       // by bone: 0 left, 1 right, -1 neither
    std::vector<Vec3> joints;     // rest joint positions, by bone
    int hip[2]={-1,-1},knee[2]={-1,-1},ankle[2]={-1,-1},shoulder[2]={-1,-1},neck_base=-1;
    std::vector<Vec3> front;      // the torso's front by height (TorsoFront), measured from the mesh
    Vec3 tube_mount[2]{},grenade_mount[2]{}; // left and right vest surfaces, model space
    bool valid=false;
    Vec3 Shoulders() const {return (joints[size_t(shoulder[0])]+joints[size_t(shoulder[1])])*.5f;}
};
// A bone's rest joint from its inverse bind matrix (row vectors): the point the matrix carries to the origin.
inline Vec3 InverseBindJoint(const Matrix& inverse_bind) {
    const auto& m=inverse_bind.m;
    Vec3 t{m[12],m[13],m[14]};
    return {-(t.x*m[0]+t.y*m[1]+t.z*m[2]),-(t.x*m[4]+t.y*m[5]+t.z*m[6]),-(t.x*m[8]+t.y*m[9]+t.z*m[10])};
}
inline BodyRig MakeBodyRig(const std::vector<std::string_view>& names,const std::vector<Matrix>& inverse_binds) {
    BodyRig rig;
    if(names.size()!=inverse_binds.size()) return rig;
    for(size_t i=0;i<names.size();i++) {
        auto name=names[i];
        int side=name.ends_with("_lt") ? 0:name.ends_with("_rt") ? 1:-1;
        auto base=side<0 ? name:name.substr(0,name.size()-3);
        BodyPart part=BodyPart::Torso;
        if(base=="NeckBase" || base=="Neck" || base=="Head") part=BodyPart::Head;
        else if(side>=0 && (base=="Shoulder" || base=="Elbow" || base=="Wrist")) part=BodyPart::Arm;
        else if(side>=0 && base=="UpperLeg") part=BodyPart::Thigh;
        else if(side>=0 && base=="Knee") part=BodyPart::Shin;
        else if(side>=0 && (base=="Ankle" || base=="Toe")) part=BodyPart::Foot;
        if(side>=0) {
            int index=int(i);
            if(base=="UpperLeg") rig.hip[side]=index;
            if(base=="Knee") rig.knee[side]=index;
            if(base=="Ankle") rig.ankle[side]=index;
            if(base=="Shoulder") rig.shoulder[side]=index;
        }
        if(name=="NeckBase") rig.neck_base=int(i);
        rig.parts.push_back(part);rig.sides.push_back(side);rig.joints.push_back(InverseBindJoint(inverse_binds[i]));
    }
    rig.valid=rig.neck_base>=0;
    for(int side=0;side<2;side++) rig.valid=rig.valid && rig.hip[side]>=0 && rig.knee[side]>=0 && rig.ankle[side]>=0 && rig.shoulder[side]>=0;
    return rig;
}
// A point carried by a row-vector matrix.
inline Vec3 Carry(const Matrix& m,Vec3 v) {
    return {v.x*m.m[0]+v.y*m.m[4]+v.z*m.m[8]+m.m[12],v.x*m.m[1]+v.y*m.m[5]+v.z*m.m[9]+m.m[13],
            v.x*m.m[2]+v.y*m.m[6]+v.z*m.m[10]+m.m[14]};
}
// The rest point midway between the hip joints, about which the torso leans.
inline Vec3 Pelvis(const BodyRig& rig) {return (rig.joints[size_t(rig.hip[0])]+rig.joints[size_t(rig.hip[1])])*.5f;}
// Turn by `rotation` about `from`, then carry `from` to `to` (row vectors).
inline Matrix MoveAbout(const Matrix& rotation,Vec3 from,Vec3 to) {
    Matrix m=RotationOnly(rotation);
    Vec3 turned{from.x*m.m[0]+from.y*m.m[4]+from.z*m.m[8],from.x*m.m[1]+from.y*m.m[5]+from.z*m.m[9],
                from.x*m.m[2]+from.y*m.m[6]+from.z*m.m[10]};
    Position(m,to-turned);return m;
}
// Shrink everything about `from` to a point at `to`. A tiny scale rather than none keeps the normals finite.
inline Matrix CollapseAbout(Vec3 from,Vec3 to) {
    constexpr float k=1e-3f;
    Matrix m=Matrix::Identity();m.m[0]=m.m[5]=m.m[10]=k;
    Position(m,to-from*k);return m;
}
// The knee for a hip and an ankle, bent towards `forward`, keeping both bones' lengths.
inline Vec3 SolveKnee(Vec3 hip,Vec3 ankle,Vec3 forward,float thigh,float shin) {
    Vec3 axis=Normalized(ankle-hip,{0,-1,0});
    float distance=std::clamp((ankle-hip).Length(),std::fabs(thigh-shin)+.001f,thigh+shin-.001f);
    Vec3 bend=Normalized(forward-axis*Dot(forward,axis),{0,0,1});
    float along=(thigh*thigh-shin*shin+distance*distance)/(2*distance);
    return hip+axis*along+bend*std::sqrt(std::max(0.f,thigh*thigh-along*along));
}
// How far below rest the hips and torso may go: the hips stop 30 cm above the ankles.
inline float BodyLowestDrop(const BodyRig& rig) {
    float hips=(rig.joints[size_t(rig.hip[0])].y+rig.joints[size_t(rig.hip[1])].y)*.5f;
    float ankles=(rig.joints[size_t(rig.ankle[0])].y+rig.joints[size_t(rig.ankle[1])].y)*.5f;
    return std::max(0.f,hips-ankles-.3f);
}
// A step cycle for the legs, driven by how far the body moves along the ground, in the model's metres (x to its left,
// z ahead). A cycle is two steps. Each foot spends half of it planted, sliding back under the body exactly as fast as
// the body moves on, so it stays put on the ground. In the other half it swings forward, lifted up to kStepLift. The
// feet are half a cycle apart. A step is 50 cm at a walk, growing 12 cm with each metre a second, up to 90 cm. The
// legs join in from 0.25 m/s and are fully stepping by 0.6, so a sway of the head doesn't shuffle the feet; they
// settle back to standing over about a quarter of a second. A frame over half a second, or a move faster than 8 m/s,
// is a stall or a jump in place, not a walk.
constexpr float kStepLift=.12f,kGaitSmoothing=.15f,kGaitFrom=.25f,kGaitFull=.6f,kGaitSettle=4.f,kGaitFastest=8.f;
struct BodyGait {
    float phase=0,amount=0,stride=.5f;
    Vec3 velocity{},direction{0,0,1};
};
inline float GaitStride(float speed) {return std::clamp(.5f+.12f*speed,.5f,.9f);}
inline void AdvanceGait(BodyGait& gait,Vec3 moved,float seconds) {
    moved.y=0;
    if(seconds<=0) return;
    if(seconds>.5f || moved.Length()>kGaitFastest*seconds) {gait.velocity={};return;}
    float follow=1-std::exp(-seconds/kGaitSmoothing);
    gait.velocity=gait.velocity+(moved*(1/seconds)-gait.velocity)*follow;
    float speed=gait.velocity.Length();
    if(speed>.05f) gait.direction=gait.velocity*(1/speed);
    float wanted=std::clamp((speed-kGaitFrom)/(kGaitFull-kGaitFrom),0.f,1.f);
    float most=kGaitSettle*seconds;
    gait.amount+=std::clamp(wanted-gait.amount,-most,most);
    gait.stride=GaitStride(speed);
    gait.phase=std::fmod(gait.phase+speed*seconds/(2*gait.stride),1.f);
}
// A foot's place in the step cycle, from where it stands at rest: along the walking direction and up.
inline Vec3 GaitFoot(const BodyGait& gait,int side) {
    constexpr float pi=3.14159265f;
    float p=std::fmod(gait.phase+(side ? .5f:0.f),1.f),along,lift=0;
    if(p<.5f) along=gait.stride*(.5f-2*p); // planted: from half a step ahead to half a step behind
    else {
        float t=(p-.5f)*2;
        along=-gait.stride*.5f*std::cos(pi*t);lift=kStepLift*std::sin(pi*t);
    }
    return (gait.direction*along+Vec3{0,lift,0})*gait.amount;
}
// The torso's move in the model's space: turned by `lean` about the point between the hips, then dropped by `drop`.
inline Matrix TorsoMove(const BodyRig& rig,float drop,const Matrix& lean) {
    const Vec3 pelvis=Pelvis(rig);
    return MoveAbout(lean,pelvis,pelvis-Vec3{0,std::clamp(drop,0.f,BodyLowestDrop(rig)),0});
}
// Each bone's move in the model's space. The torso turns by `lean` about the point between the hips and drops by
// `drop` metres straight down, with the feet kept where they stand, so the knees bend forward. Walking, each foot
// goes where the step cycle puts it (`GaitFoot`), as far as the leg reaches. The head, the neck and the neck's base are shrunk together into the base's
// joint: the neck's skin is weighted between the neck and its base, so shrinking the head and neck alone left a
// funnel of skin in the collar, and the head left in place is cut open by the near plane, as the eyes sit inside it.
// The collar's front, weighted mostly to the neck's base, closes over the point. The arms are shrunk into the
// shoulders, as the first-person arms are drawn from there.
inline std::vector<Matrix> PoseBody(const BodyRig& rig,float drop,const Matrix& lean=Matrix::Identity(),
                                    const BodyGait& gait={}) {
    std::vector<Matrix> moves(rig.joints.size(),Matrix::Identity());
    if(!rig.valid) return moves;
    drop=std::clamp(drop,0.f,BodyLowestDrop(rig));
    const Matrix torso=TorsoMove(rig,drop,lean);
    Vec3 knees[2];Matrix thighs[2],shins[2],feet[2];
    for(int side=0;side<2;side++) {
        Vec3 hip=rig.joints[size_t(rig.hip[side])],knee=rig.joints[size_t(rig.knee[side])],ankle=rig.joints[size_t(rig.ankle[side])];
        Vec3 lowered=Carry(torso,hip);
        // The knee bends the way it already does at rest, so standing is the rest pose exactly.
        Vec3 line=Normalized(ankle-hip),bend=(knee-hip)-line*Dot(knee-hip,line);
        float shin=(ankle-knee).Length();
        Vec3 target=ankle+GaitFoot(gait,side);
        knees[side]=SolveKnee(lowered,target,bend.Length()>.005f ? bend:Vec3{0,0,1},(knee-hip).Length(),shin);
        Vec3 reached=knees[side]+Normalized(target-knees[side],{0,-1,0})*shin;
        thighs[side]=MoveAbout(RotateFromTo(knee-hip,knees[side]-lowered),hip,lowered);
        shins[side]=MoveAbout(RotateFromTo(ankle-knee,reached-knees[side]),knee,knees[side]);
        feet[side]=Matrix::Identity();Position(feet[side],reached-ankle);
    }
    for(size_t i=0;i<rig.joints.size();i++) {
        int side=rig.sides[i];
        switch(rig.parts[i]) {
        case BodyPart::Torso: moves[i]=torso;break;
        case BodyPart::Head: {Vec3 at=rig.joints[size_t(rig.neck_base)];moves[i]=CollapseAbout(at,Carry(torso,at));break;}
        case BodyPart::Arm: {Vec3 at=rig.joints[size_t(rig.shoulder[side])];moves[i]=CollapseAbout(at,Carry(torso,at));break;}
        case BodyPart::Thigh: moves[i]=thighs[side];break;
        case BodyPart::Shin: moves[i]=shins[side];break;
        case BodyPart::Foot: moves[i]=feet[side];break;
        }
    }
    return moves;
}
// Where a level head puts the shoulders: 23 cm below the eyes, 6 cm behind them and 18 cm either side. The
// first-person arms hang from there without body tracking (`HeadShoulder`), and the body's shoulders go there too.
constexpr float kShoulderBelowEyes=.23f,kShoulderBehindEyes=.06f,kShoulderOut=.18f;
struct BodyPlacement {Matrix world,lean=Matrix::Identity();float drop=0;bool valid=false;};
// The model's world matrix: scaled by `scale`, turned to `left` and `forward`, with its origin at `origin`.
inline Matrix BodyWorld(Vec3 left,Vec3 forward,float scale,Vec3 origin) {
    Matrix m=Matrix::Identity();
    const Vec3 axes[3]={left*scale,Vec3{0,scale,0},forward*scale};
    for(int r=0;r<3;r++) {m.m[r*4]=axes[r].x;m.m[r*4+1]=axes[r].y;m.m[r*4+2]=axes[r].z;}
    Position(m,origin);return m;
}
// The point the head turns about, at the base of the neck: 18 cm below the eyes and 8 cm behind them, in the head's
// own axes. Looking far down bends the whole neck, not just the head on it. In the headset, from 11 degrees down,
// looking 57 degrees down lowered the eyes 13 cm and 67 degrees 17 cm; both fit this point. Headsets' usual neck
// model, 7.5 cm below the eyes, left 5 cm of that as a crouch, and 10 cm left 4 cm at 67 degrees.
constexpr float kEyesAboveNeck=.18f,kEyesAheadOfNeck=.08f;
// How far the neck may sit below its standing height before the body crouches: a slight bend, or what the neck
// model misses, stays standing. Below that the body catches up, following the neck exactly from twice as far down.
constexpr float kCrouchSlack=.05f;
inline float CrouchFor(float lowered) {
    if(lowered<=kCrouchSlack) return 0;
    return lowered<2*kCrouchSlack ? 2*(lowered-kCrouchSlack):lowered;
}
inline Vec3 HeadNeck(const Matrix& head) {
    const Vec3 up=Normalized(Vec3{head.m[4],head.m[5],head.m[6]},{0,1,0}),forward=Normalized(Vec3{head.m[8],head.m[9],head.m[10]},{0,0,1});
    return Position(head)-up*kEyesAboveNeck-forward*kEyesAheadOfNeck;
}
// The first-person arms' shoulder on `side` (0 left, 1 right) without body tracking, for a head pose in the runtime's
// space, where the head looks down its -z: hung from the base of the neck (`HeadNeck`) where a level head puts it,
// turned with the head's yaw. Hung from the eyes, the shoulders dropped and came forward with every look down; turning
// about the neck, the head leaves them where they were.
inline Vec3 HeadShoulder(const Pose& head,int side) {
    const Vec3 neck=head.position-Rotate(head.rotation,{0,kEyesAboveNeck,-kEyesAheadOfNeck});
    const float yaw=HeadYaw(head.rotation);
    const Quat turn{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};
    return neck+Rotate(turn,{side ? kShoulderOut:-kShoulderOut,kEyesAboveNeck-kShoulderBelowEyes,kShoulderBehindEyes-kEyesAheadOfNeck});
}
// The body's world matrix for a head's world matrix, whose rows are its left, up and forward (the game's world is
// Y up), and the height of the player's feet. The model is scaled so that its shoulders stand where a head at
// `standing_eye` above the feet puts them. `own_eye` is how high the player's own head stands above the feet (the
// game's floor is on the real floor, so a shorter player's head is lower than the game's); a head lower than that
// drops the torso by the difference (`drop`, in the model's metres, past kCrouchSlack), so a player of any height
// stands the body upright. The body hangs from the neck (`HeadNeck`), not the eyes, so looking down, which lowers
// the eyes, doesn't crouch it. The body turns with the head's yaw, taken from the top of the head when it looks almost straight down
// or up.
inline BodyPlacement PlaceBody(const BodyRig& rig,const Matrix& head,float feet,float standing_eye,float own_eye=0) {
    BodyPlacement placement;
    if(!rig.valid) return placement;
    const Vec3 up{0,1,0};
    Vec3 forward{head.m[8],0,head.m[10]};
    if(std::hypot(forward.x,forward.z)<.2f) {
        float sign=head.m[9]<0 ? 1.f:-1.f; // looking down, the top of the head points forward
        forward={head.m[4]*sign,0,head.m[6]*sign};
    }
    forward=Normalized(forward);
    Vec3 left=Cross(up,forward);
    const Vec3 neck=HeadNeck(head);
    Vec3 shoulders=neck-up*(kShoulderBelowEyes-kEyesAboveNeck)-forward*(kShoulderBehindEyes-kEyesAheadOfNeck);
    Vec3 rest=rig.Shoulders();
    if(rest.y<.5f) return placement;
    float scale=(standing_eye-kShoulderBelowEyes)/rest.y;
    if(own_eye<=0) own_eye=standing_eye;
    // How far the neck is below where it stands with the player upright, in the world's metres.
    float lowered=own_eye-kEyesAboveNeck-(neck.y-feet);
    placement.drop=std::clamp(CrouchFor(lowered)/scale,0.f,BodyLowestDrop(rig));
    Vec3 origin=shoulders-left*(rest.x*scale)-forward*(rest.z*scale);origin.y=feet;
    placement.world=BodyWorld(left,forward,scale,origin);
    placement.valid=true;return placement;
}
// The torso's front, by height: for each 10 cm from the point between the hips up, the furthest-forward vertex whose
// heaviest bone is the torso's, in the model's space. `skin` is each vertex with that bone. Tom's vest and pouches
// reach 20 cm ahead of his spine at the belly, 23 cm ahead of his shoulder joints.
inline std::vector<Vec3> TorsoFront(const BodyRig& rig,const std::vector<std::pair<Vec3,int>>& skin) {
    std::vector<Vec3> front;
    if(!rig.valid) return front;
    const float from=Pelvis(rig).y;
    std::vector<std::optional<Vec3>> bands;
    for(const auto& [p,bone]:skin) {
        if(bone<0 || size_t(bone)>=rig.parts.size() || rig.parts[size_t(bone)]!=BodyPart::Torso || p.y<from) continue;
        size_t band=size_t((p.y-from)/.1f);
        if(band>=bands.size()) bands.resize(band+1);
        if(!bands[band] || p.z>bands[band]->z) bands[band]=p;
    }
    for(auto& p:bands) if(p) front.push_back(*p);
    return front;
}
// Measure once per model. Keep the lateral and vertical coordinates fixed even on sparse
// geometry. Take the front of the vest within the item's footprint, widening for sparse panels.
inline Vec3 VestSurface(const BodyRig& rig,const std::vector<std::pair<Vec3,int>>& skin,
                        float left,float below,float half_height) {
    Vec3 at=rig.Shoulders()+Vec3{left,-below,0};
    for(float extra:{0.f,.04f,.08f}) {
        for(const auto& [p,bone]:skin) {
            if(bone<0 || size_t(bone)>=rig.parts.size() || rig.parts[bone]!=BodyPart::Torso) continue;
            if(std::fabs(p.x-at.x)<=.03f+extra && std::fabs(p.y-at.y)<=half_height+extra)
                at.z=std::max(at.z,p.z);
        }
        if(at.z>rig.Shoulders().z) break;
    }
    return at;
}
// Undo VrPose relative to the tracked head. Model +X/+Z are left/forward, tracking
// +X/+Z are right/back. Scale the mount position with the body, never the equipment.
inline Pose VestMount(const Matrix& torso_in_head,const Pose& head,Vec3 surface) {
    auto xr=[](Vec3 v) {return Vec3{-v.x,v.y,-v.z};};
    const auto& m=torso_in_head.m;
    Quat facing=FromAxes(Normalized({m[0],-m[1],m[2]}),Normalized({-m[4],m[5],-m[6]}),
                         Normalized({m[8],-m[9],m[10]}));
    return Attach(head,{facing,xr(Carry(torso_in_head,surface)),true});
}
// How far the eyes stay ahead of the torso's front, along the body's facing. The model's chest stands out further
// than a player's, so a body hung from the head at a player's proportions put the vest 17 cm ahead of the eyes:
// looking down showed only the vest, and a lean brought it inside the 8 cm near plane, which cut it open. With the
// eyes 10 cm ahead of it, the chest showed only when looking far down. At 4 cm, a head held level over its neck
// sees the toes past the belly's pouches looking straight down, and a real head, whose eyes move about 5 cm further
// forward as it tips down, sees the feet.
constexpr float kEyesAheadOfChest=.04f;
// Moves the placed body straight back along its facing, as far as it takes for every point of the torso's front, as
// posed (`drop`, `lean`), to be kEyesAheadOfChest behind the eyes. A body already that far back stays where it is.
inline void KeepBehindEyes(BodyPlacement& placement,const BodyRig& rig,Vec3 eyes) {
    if(!placement.valid || rig.front.empty()) return;
    const auto& w=placement.world.m;
    const Vec3 forward=Normalized(Vec3{w[8],0,w[10]},{0,0,1});
    const Matrix torso=TorsoMove(rig,placement.drop,placement.lean);
    float most=-1e9f;
    for(Vec3 p:rig.front) most=std::max(most,Dot(Carry(placement.world,Carry(torso,p))-eyes,forward));
    float back=most+kEyesAheadOfChest;
    if(back>0) Position(placement.world,Position(placement.world)-forward*back);
}
// Tracked joints in the game's world, from the runtime's body tracking.
struct BodyJoints {Vec3 hips,neck;std::array<Vec3,2> shoulders;}; // shoulders: left, right
constexpr float kMostLean=1.1f; // radians, about 63 degrees: further than a player bends over a rifle
// The body's placement from tracked joints. Their offsets from the head are scaled by `proportion`, the game's
// standing eye height over the player's own, so a tall or short player's hips land where the model's would. The
// body faces square to the line between the upper arms, stands with its hips under the tracked hips, drops by as
// far as those are below its own, and leans its torso about the hips so the base of its neck points at the tracked
// neck, by at most kMostLean. A chest facing more than 120 degrees from the head means the joints are not to be
// trusted, and gives no placement.
inline BodyPlacement PlaceTrackedBody(const BodyRig& rig,const Matrix& head,BodyJoints joints,float feet,
                                      float standing_eye,float proportion) {
    BodyPlacement placement;
    Vec3 rest=rig.valid ? rig.Shoulders():Vec3{};
    if(!rig.valid || rest.y<.5f) return placement;
    const Vec3 up{0,1,0},eye=Position(head);
    for(Vec3* p:{&joints.hips,&joints.neck,&joints.shoulders[0],&joints.shoulders[1]}) *p=eye+(*p-eye)*proportion;
    Vec3 left=joints.shoulders[0]-joints.shoulders[1];left.y=0;
    if(left.Length()<.1f) return placement;
    left=Normalized(left);
    Vec3 forward=Cross(left,up);
    Vec3 looking{head.m[8],0,head.m[10]};
    if(looking.Length()>.2f && Dot(Normalized(looking),forward)<-.5f) return placement;
    float scale=(standing_eye-kShoulderBelowEyes)/rest.y;
    Vec3 pelvis=Pelvis(rig);
    placement.drop=std::clamp(pelvis.y-(joints.hips.y-feet)/scale,0.f,BodyLowestDrop(rig));
    Vec3 origin=joints.hips-left*(pelvis.x*scale)-forward*(pelvis.z*scale);origin.y=feet;
    placement.world=BodyWorld(left,forward,scale,origin);
    Vec3 spine=joints.neck-joints.hips;
    Vec3 tracked=Normalized({Dot(spine,left),Dot(spine,up),Dot(spine,forward)},up);
    Vec3 resting=Normalized(rig.joints[size_t(rig.neck_base)]-pelvis,up);
    if(std::acos(std::clamp(Dot(resting,tracked),-1.f,1.f))>kMostLean) {
        Vec3 across=Normalized(tracked-resting*Dot(tracked,resting),{0,0,1});
        tracked=resting*std::cos(kMostLean)+across*std::sin(kMostLean);
    }
    placement.lean=RotateFromTo(resting,tracked);
    placement.valid=true;return placement;
}
} // namespace vr
