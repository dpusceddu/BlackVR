#pragma once
#include "vr/interaction.h"

namespace vr {
// A feed cover over the receiver (BG1_HVY), in the gun frame. It hinges across the gun at its front, along the gun's
// X, and the left hand lifts it anywhere along its back. Measured from the native reload in the preview: the cover
// (Heavy_Case) turns about its own origin, carrying Heavy_Clip 18 cm behind, through up to 114 degrees.
struct FeedCover {
    bool enabled=false;
    const char* bone=nullptr,*edge_bone=nullptr; // the cover's bone in the first-person rig, and the part it carries
    Vec3 hinge,edge;          // a point on the hinge line, and the shut cover's part that the native hand holds
    Vec3 rear;                // the shut cover's visible rear end
    float swing=0;            // radians from shut to fully up
    // Where the native reload's left hand holds the rear edge, from the left grip: in the fist, 6 cm ahead.
    Vec3 in_hand{.028f,.037f,-.062f};
    // A fresh grip with its fist this near the cover, from 30% of the way back from its hinge to its rear end, takes
    // hold of it, unless the bolt is nearly as near.
    float reach=.06f,bolt_margin=.02f,front=.3f;
    float latch=.08f,spring=.3f; // pushed down this near shut it latches; let go past this far up it springs up
    float fit_z=0,z_min=0,z_max=0; // along the cover from Heavy_Root where cover_fit was posed and clamps
    bool body_known=false;Vec3 body_min,body_max;float body_reach=.04f; // cover box in model frame
    float forearm_roll=0; // unwinds a native forearm-to-wrist roll offset on rigs without a twist bone
};
// The turn that carries the shut cover to `open` (0 shut to 1 fully up) about its hinge: its rear edge goes up and
// forward.
inline Pose CoverTurn(const FeedCover& cover,float open) {
    float half=-cover.swing*open*.5f;Quat turn{std::sin(half),0,0,std::cos(half)};
    return {turn,cover.hinge-Rotate(turn,cover.hinge),true};
}
// How far a point in the gun frame is from the part of the cover a hand takes hold of, standing `open`.
inline float CoverDistance(const FeedCover& cover,float open,Vec3 point) {
    auto turn=CoverTurn(cover,open);
    Vec3 a=Attach(turn,{{},cover.hinge+(cover.rear-cover.hinge)*cover.front,true}).position,b=Attach(turn,{{},cover.rear,true}).position;
    float t=std::clamp(Dot(point-a,b-a)/std::max(Dot(b-a,b-a),1e-8f),0.f,1.f);
    return (point-(a+(b-a)*t)).Length();
}
// How far up about the hinge a point in the gun frame stands from the shut rear edge, in radians.
inline float CoverAngle(const FeedCover& cover,Vec3 point) {
    Vec3 edge=cover.edge-cover.hinge,at=point-cover.hinge;
    return -std::atan2(edge.y*at.z-edge.z*at.y,edge.y*at.y+edge.z*at.z);
}
// The fist point that holds the cover's edge, in the gun frame.
inline Vec3 CoverHandPoint(const FeedCover& cover,const Pose& gun,const Pose& grip) {
    return Rotate(Conjugate(gun.rotation),Attach(grip,{{},cover.in_hand,true}).position-gun.position);
}
// A pose relative to a parent pose, so that Attach(parent, result) gives it back.
inline Pose Relative(const Pose& parent,const Pose& pose) {
    auto inverse=Conjugate(parent.rotation);
    return {Multiply(inverse,pose.rotation),Rotate(inverse,pose.position-parent.position),parent.valid && pose.valid};
}
} // namespace vr
