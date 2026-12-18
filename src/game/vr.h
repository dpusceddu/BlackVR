#pragma once
#include "vr/stereo.h"
#include "xdk/hle.h"
namespace gpu {struct Assembled;}
namespace game {
// The tracked muzzle's world matrix, where shots leave from; `drawn` adds the shot's kick, for drawing.
bool VrMuzzle(uint32_t player,vr::Matrix& world,bool drawn=false);
// Moves a world matrix (or, with matrix false, a point) the game placed on the player's
// first-person gun onto the gun as drawn on the controller. False when the gun is not drawn there.
bool VrOntoGun(uint32_t player,uint32_t at,bool matrix);
inline constexpr uint32_t kNeutralReticle=0xFFC6C6C6; // native HUD grey at 0x2ADC20
bool VrAimMarker(vr::Pose& marker,uint32_t& colour);
void VrDrawAmmo();
void VrDrawReticle();
void VrDrawFrontSight();
void VrFitRifleStock(gpu::Assembled& draw,const std::array<float,4>& stock);
struct VrWristHud {
    bool active = false;  // VR gameplay is using the left-wrist HUD
    bool shown = false;   // wrist is currently glanced at and valid
    float below_y = 0;    // 480-line y just below the lower watch indicator
    vr::Pose camera{};    // space-4 FaceCamera pose for the watch face
};
VrWristHud VrWristHudState();
void VrTick(X86Context&);
void VrRig(bool begin);
// Puts the submitted gun's mirror planes in the draw state while its list is drawn (begin), and takes them out.
void VrMirrorState(bool begin);
void VrCameraState();
// Native aim zoom this frame; a sniper's picture retains its selected scope step.
void VrSetZoom(uint32_t weapon,float zoom);
void VrWeaponUpdate(X86Context&,uint8_t* base);
}
