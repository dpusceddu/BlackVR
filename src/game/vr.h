#pragma once
#include "vr/stereo.h"
#include "xdk/hle.h"
namespace game {
// The tracked muzzle's world matrix, where shots leave from; `drawn` adds the shot's kick, for drawing.
bool VrMuzzle(uint32_t player,vr::Matrix& world,bool drawn=false);
// Moves a world matrix (or, with matrix false, a point) the game placed on the player's
// first-person gun onto the gun as drawn on the controller. False when the gun is not drawn there.
bool VrOntoGun(uint32_t player,uint32_t at,bool matrix);
bool VrAimMarker(vr::Pose& marker);
void VrDrawAmmo();
void VrDrawReticle();
void VrTick(X86Context&);
void VrRig(bool begin);
void VrCameraState();
// The held weapon's zoom this frame, 1 unless aiming, for the scope's picture.
void VrSetZoom(float zoom);
void VrWeaponUpdate(X86Context&,uint8_t* base);
}
