#pragma once
#include "vr/types.h"
#include "vr/pistol.h"
#include "vr/spas.h"
#include <string>

namespace vr {
enum class Loader { Magazine, Tube, Single, Unsupported };
enum class ReloadPhase { Ready, Removed, FreshMagazine, Seating, NeedsRack };
enum class AmmoPresentation { Hidden, Inserted, Held };
struct WeaponProfile {
    Loader loader=Loader::Unsupported;
    Vec3 muzzle{0,.04f,-.30f}, magazine{0,-.09f,-.10f}, mechanism{.04f,.04f,-.08f};
    float support_distance=.20f;
    bool pistol=false;
    PistolGrasp pistol_grasp;
    SpasGrasp spas_grasp;
};
WeaponProfile Profile(const std::string& name);
struct Ammunition { int loaded=0,reserve=0,capacity=0; };
struct WeaponFrame {
    uint32_t id=0;
    uint64_t generation=0;
    WeaponProfile profile;
    ReloadPhase phase=ReloadPhase::Ready;
    Ammunition ammo;
    Pose aim, magazine, left_hand;
    bool manual=false,can_fire=true,two_handed=false,magazine_in_hand=false;
    float mechanism_pull=0;
    HandShape left_shape=HandShape::Relaxed;
    float hand_closure=0,seating=0;
    bool magazine_guided=false,slide_grabbed=false;
    bool manual_pump=false;
};
// Called only by the game thread. Ammunition changes are committed to the guest in the same tick.
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking&,Ammunition& ammo);
WeaponFrame ReadWeapon();
inline AmmoPresentation PresentAmmo(const WeaponFrame& weapon) {
    if(weapon.magazine_in_hand) return AmmoPresentation::Held;
    if(weapon.profile.loader==Loader::Magazine && (weapon.phase==ReloadPhase::Ready || weapon.phase==ReloadPhase::NeedsRack))
        return AmmoPresentation::Inserted;
    return AmmoPresentation::Hidden;
}
inline Vec3 AimPoint(const WeaponFrame& weapon,float distance=12.f) {
    return weapon.aim.position+Rotate(weapon.aim.rotation,weapon.profile.muzzle+Vec3{0,0,-distance});
}
const char* PhaseName(ReloadPhase phase);
bool ManualReloadEnabled();
} // namespace vr
