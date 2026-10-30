#pragma once
#include "vr/grasp.h"

namespace vr {
// BG1_SHG only. Shell dimensions and the closed fore-end/wrist frames come
// from the native skinned mesh, rather than a generic shotgun cylinder.
struct SpasGrasp {
    bool enabled=false;
    // Wrist/knuckle midpoint estimates from the native rig. Treat the OpenXR
    // grip origin as the palm reference on both hands, never as a wrist joint.
    Vec3 rear_palm{.023369f,-.035839f,.059990f}; // same gun frame as muzzle and port
    Pose palm_from_wrist{{},{.000944f,.001105f,-.041256f},true};
    // Pinch near the brass rim, leaving the cartridge body ahead of the fingers.
    Pose shell_from_hand{{},{.027f,.028f,-.121f},true};
    Vec3 tip{0,0,-.020756f};
    // Crimp contact at the loading gate in the original reload animation.
    Pose port{{.280402f,-.423159f,.533715f,.676358f},{.005559f,-.032805f,-.235938f},true};
    Pose support_hand{{-.321688f,-.341051f,.496224f,.730705f},{-.035981f,-.016371f,-.228701f},true};
    Vec3 pump_joint{0,.01493f,-.37785f};
    float capture_radius=.045f,capture_depth=.075f,seating_seconds=.18f,pump_stroke=.08f;
    float support_capture=.06f,support_retention=.10f;
};
inline Pose SpasGunFromGrip(const SpasGrasp& grasp,const Pose& grip,Pose aim) {
    aim.position=grip.position-Rotate(aim.rotation,grasp.rear_palm);
    aim.valid=aim.valid && grip.valid;return aim;
}
inline Pose SpasWristFromGrip(const SpasGrasp& grasp,const Pose& grip) {return Detach(grip,grasp.palm_from_wrist);}
inline Pose SpasGripFromWrist(const SpasGrasp& grasp,const Pose& wrist) {return Attach(wrist,grasp.palm_from_wrist);}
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
struct ShellApproach {bool aligned=false;float guidance=0;};
inline ShellApproach SpasApproach(const SpasGrasp& grasp,const Pose& gun,const Pose& shell) {
    auto port=Attach(gun,grasp.port);
    if(!port.valid || !shell.valid) return {};
    auto inverse=Conjugate(port.rotation);
    auto tip=Rotate(inverse,shell.position+Rotate(shell.rotation,grasp.tip)-port.position);
    auto forward=Rotate(inverse,Rotate(shell.rotation,{0,0,-1}));
    float lateral=std::sqrt(tip.x*tip.x+tip.y*tip.y);
    // A shell can roll around its axis. Its crimp, never its brass rim, goes first.
    bool aligned=forward.z<-.7071f && lateral<grasp.capture_radius && tip.z>-.02f && tip.z<grasp.capture_depth;
    float distance=tip.Length();
    return {aligned,aligned ? .65f*std::clamp(1-distance/.10f,0.f,1.f):0.f};
}
} // namespace vr
