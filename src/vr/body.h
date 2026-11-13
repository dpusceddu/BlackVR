#pragma once
#include "vr/rig.h"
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
// Each bone's move in the model's space. The torso drops by `drop` metres straight down with the feet kept where
// they stand, so the knees bend forward. The head, the neck and the neck's base are shrunk together into the base's
// joint: the neck's skin is weighted between the neck and its base, so shrinking the head and neck alone left a
// funnel of skin in the collar, and the head left in place is cut open by the near plane, as the eyes sit inside it.
// The collar's front, weighted mostly to the neck's base, closes over the point. The arms are shrunk into the
// shoulders, as the first-person arms are drawn from there.
inline std::vector<Matrix> PoseBody(const BodyRig& rig,float drop) {
    std::vector<Matrix> moves(rig.joints.size(),Matrix::Identity());
    if(!rig.valid) return moves;
    drop=std::clamp(drop,0.f,BodyLowestDrop(rig));
    const Vec3 down{0,-drop,0};
    Matrix torso=Matrix::Identity();Position(torso,down);
    Vec3 knees[2];Matrix thighs[2],shins[2];
    for(int side=0;side<2;side++) {
        Vec3 hip=rig.joints[size_t(rig.hip[side])],knee=rig.joints[size_t(rig.knee[side])],ankle=rig.joints[size_t(rig.ankle[side])];
        Vec3 lowered=hip+down;
        // The knee bends the way it already does at rest, so standing is the rest pose exactly.
        Vec3 line=Normalized(ankle-hip),bend=(knee-hip)-line*Dot(knee-hip,line);
        knees[side]=SolveKnee(lowered,ankle,bend.Length()>.005f ? bend:Vec3{0,0,1},(knee-hip).Length(),(ankle-knee).Length());
        thighs[side]=MoveAbout(RotateFromTo(knee-hip,knees[side]-lowered),hip,lowered);
        shins[side]=MoveAbout(RotateFromTo(ankle-knee,ankle-knees[side]),knee,knees[side]);
    }
    for(size_t i=0;i<rig.joints.size();i++) {
        int side=rig.sides[i];
        switch(rig.parts[i]) {
        case BodyPart::Torso: moves[i]=torso;break;
        case BodyPart::Head: {Vec3 at=rig.joints[size_t(rig.neck_base)];moves[i]=CollapseAbout(at,at+down);break;}
        case BodyPart::Arm: {Vec3 at=rig.joints[size_t(rig.shoulder[side])];moves[i]=CollapseAbout(at,at+down);break;}
        case BodyPart::Thigh: moves[i]=thighs[side];break;
        case BodyPart::Shin: moves[i]=shins[side];break;
        case BodyPart::Foot: break;
        }
    }
    return moves;
}
// Where the first-person arms hang their shoulders: 23 cm below the eyes and 6 cm behind them, turned with the head's
// yaw (the arm rig in game/vr.cpp). The body's shoulders go there too.
constexpr float kShoulderBelowEyes=.23f,kShoulderBehindEyes=.06f;
struct BodyPlacement {Matrix world;float drop=0;bool valid=false;};
// The body's world matrix for a head's world matrix, whose rows are its left, up and forward (the game's world is
// Y up), and the height of the player's feet. The model is scaled so that its shoulders stand where a head at
// `standing_eye` above the feet puts them; a lower head drops the torso by the difference (`drop`, in the model's
// metres). The body turns with the head's yaw, taken from the top of the head when it looks almost straight down
// or up.
inline BodyPlacement PlaceBody(const BodyRig& rig,const Matrix& head,float feet,float standing_eye) {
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
    Vec3 shoulders=Position(head)-up*kShoulderBelowEyes-forward*kShoulderBehindEyes;
    Vec3 rest=rig.Shoulders();
    if(rest.y<.5f) return placement;
    float scale=(standing_eye-kShoulderBelowEyes)/rest.y;
    placement.drop=std::clamp(rest.y-(shoulders.y-feet)/scale,0.f,BodyLowestDrop(rig));
    Vec3 origin=shoulders-left*(rest.x*scale)-forward*(rest.z*scale);origin.y=feet;
    Matrix& m=placement.world;m=Matrix::Identity();
    const Vec3 axes[3]={left*scale,up*scale,forward*scale};
    for(int r=0;r<3;r++) {m.m[r*4]=axes[r].x;m.m[r*4+1]=axes[r].y;m.m[r*4+2]=axes[r].z;}
    Position(m,origin);
    placement.valid=true;return placement;
}
} // namespace vr
