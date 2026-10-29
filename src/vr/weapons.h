#pragma once
#include "vr/types.h"
#include <string>

namespace vr {
enum class Loader { Magazine, Tube, Single, Unsupported };
enum class ReloadPhase { Ready, Removed, FreshMagazine, NeedsRack };
struct WeaponProfile {
    Loader loader=Loader::Unsupported;
    Vec3 muzzle{0,.04f,-.30f}, magazine{0,-.09f,-.10f}, mechanism{.04f,.04f,-.08f};
    float support_distance=.20f;
};
WeaponProfile Profile(const std::string& name);
struct Ammunition { int loaded=0,reserve=0,capacity=0; };
struct WeaponFrame {
    uint32_t id=0;
    uint64_t generation=0;
    WeaponProfile profile;
    ReloadPhase phase=ReloadPhase::Ready;
    Ammunition ammo;
    Pose aim, magazine;
    bool manual=false,can_fire=true,two_handed=false,magazine_in_hand=false;
    float mechanism_pull=0;
};
// Called only by the game thread. Ammunition changes are committed to the guest in the same tick.
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking&,Ammunition& ammo);
WeaponFrame ReadWeapon();
const char* PhaseName(ReloadPhase phase);
bool ManualReloadEnabled();
} // namespace vr
