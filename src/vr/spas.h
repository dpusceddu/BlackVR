#pragma once
#include "vr/interaction.h"

namespace vr {
// BG1_SHG only. Shell dimensions and the closed fore-end/wrist frames come
// from the native skinned mesh, rather than a generic shotgun cylinder.
struct SpasGrasp {
    bool enabled=false;
    // The right wrist/knuckle midpoint estimate from the native rig, where the drawn right hand's palm goes; the gun
    // is placed on the controller by its handle point (WeaponProfile::grip_point), as every gun is.
    Vec3 rear_palm{.023369f,-.035839f,.059990f}; // same gun frame as muzzle and port
    // Tripod pinch near the brass half: index and middle pads oppose the thumb, pitched 18 degrees towards the palm.
    Pose shell_from_hand{{0,-.1564f,0,.9877f},{.0560f,.0210f,-.1170f},true};
    Vec3 tip{0,0,-.020756f};
    // Crimp contact at the loading gate in the original reload animation, moved 8 cm back: the
    // animation pushes shells in at the magazine tube's mouth, at the front of the port, and a
    // hand loads through the middle of the port, in front of the trigger guard.
    Pose port{{.280402f,-.423159f,.533715f,.676358f},{.005559f,-.032805f,-.155938f},true};
    Pose support_hand{{-.321688f,-.341051f,.496224f,.730705f},{-.035981f,-.016371f,-.228701f},true};
    Vec3 pump_joint{0,.01493f,-.37785f};
    float load_depth=.05f,pump_stroke=.08f;
    float support_capture=.06f,support_retention=.10f;
};
// The left hand on its controller, as every gun's (WristFromGrip): the handle in its curled fingers, not its palm's
// middle, which drew it 3.7 cm ahead of the player's own. The pump is reached by the same point on its hand.
inline Pose SpasWristFromGrip(const SpasGrasp&,const Pose& grip) {return WristFromGrip(grip);}
inline Pose SpasGripFromWrist(const SpasGrasp&,const Pose& wrist) {return Attach(wrist,{{},kGripFromWrist,true});}
inline Pose SpasShell(const SpasGrasp& grasp,const Pose& hand) {return Attach(hand,grasp.shell_from_hand);}
inline Pose SpasHand(const SpasGrasp& grasp,const Pose& shell) {return Detach(shell,grasp.shell_from_hand);}
inline Pose SpasLoadPose(const SpasGrasp& grasp,const Pose& gun,float depth) {
    return Attach(Attach(gun,grasp.port),{{},grasp.tip*-1+Vec3{0,0,-depth},true});
}
inline Pose SpasPumpHand(const SpasGrasp& grasp,const Pose& gun,float pull=0) {
    auto hand=grasp.support_hand;hand.position.z+=grasp.pump_stroke*pull;return Attach(gun,hand);
}
inline Pose SpasPumpGrip(const SpasGrasp& grasp,const Pose& gun,float pull=0) {
    return SpasGripFromWrist(grasp,SpasPumpHand(grasp,gun,pull));
}
// Shells travel crimp-first through the loading gate with any roll. The sampled gate axis
// points mostly up into the receiver, so capture accepts a shell held more along the
// barrel and the path supplies the remaining alignment.
inline Socket SpasGate(const SpasGrasp& grasp) {
    Socket gate{Attach(grasp.port,{{},grasp.tip*-1,true}),
        Attach(grasp.port,{{},grasp.tip*-1+Vec3{0,0,-grasp.load_depth},true}),grasp.tip,{}};
    gate.capture_radius=.08f;gate.retention_radius=.11f;
    gate.capture_cos=.42f;gate.retention_cos=.17f;return gate;
}
// The pump is grasped at the fore-end palm and strokes straight back.
inline Rail SpasPump(const SpasGrasp& grasp) {
    return {SpasPumpGrip(grasp,{{},{},true}).position,{0,0,1},grasp.pump_stroke,grasp.support_capture,grasp.support_retention};
}
} // namespace vr
