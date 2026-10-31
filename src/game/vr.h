#pragma once
#include "vr/stereo.h"
#include "xdk/hle.h"
namespace game {
bool VrMuzzle(uint32_t player,vr::Matrix& world);
// Moves a world matrix (or, with matrix false, a point) the game placed on the player's
// first-person gun onto the gun as drawn on the controller. False when the gun is not drawn there.
bool VrOntoGun(uint32_t player,uint32_t at,bool matrix);
bool VrAimMarker(vr::Pose& marker);
void VrDrawAmmo();
void VrDrawReticle();
void VrTick(X86Context&);
void VrRig(bool begin);
void VrCameraState();
void VrWeaponUpdate(X86Context&,uint8_t* base);
}
