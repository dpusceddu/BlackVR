#pragma once
#include "vr/stereo.h"
#include "xdk/hle.h"
namespace game {
bool VrMuzzle(uint32_t player,vr::Matrix& world);
bool VrAimMarker(vr::Pose& marker);
void VrDrawAmmo();
void VrDrawReticle();
void VrTick(X86Context&);
void VrRig(bool begin);
void VrCameraState();
void VrWeaponUpdate(X86Context&,uint8_t* base);
}
