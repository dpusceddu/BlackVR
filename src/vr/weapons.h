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
    // Physical loading. A socketed weapon draws ammunition along `feed`, then needs its
    // `action` rail operated after an empty load (a pump also needs the return stroke).
    // Rig-seated sockets take their seat and rail from the native rig while it is drawn.
    // Unsocketed profiles (none of the game's weapons now) keep the older release-near-the-well check.
    bool socketed=false,action=false,pump=false,rig_seat=false;
    Socket feed;
    Rail rail;
    Vec3 feed_axis{0,1,0};float feed_travel=.05f;
    Pose item_from_hand{{},{0,-.015f,-.075f},true};
    // A breech opens to load: ejecting opens it, and loading closes it, or with an `action` the
    // hand closes it along the rail. When open, the action's parts move by `breech_shift` (a
    // sliding barrel), and the crane bone turns `breech_swing` radians about its own axis (a
    // revolver cylinder).
    bool breech=false;
    Vec3 breech_shift;float breech_swing=0;
    // Palm registration: the rear palm sits on the right controller's grip, and the left hand
    // braces at the support palm. Rig-seated weapons register once the native rig reports both.
    // The support hand may hold anywhere from `support_back` behind to `support_front` ahead of
    // the support palm, within `support_capture` of the line through it parallel to the barrel.
    // `support` is false when the native support hand is not on the gun (a one-handed weapon).
    bool registered=false,support=false;
    Vec3 rear_palm,support_palm;
    // `support_back` is `support_reach_back`, shortened so the hands stay 10 cm apart.
    float support_capture=.08f,support_reach_back=.12f,support_back=.12f,support_front=.30f;
    float seating_seconds=.14f; // remaining travel after the grip opens on a captured item
    PistolGrasp pistol_grasp;
    SpasGrasp spas_grasp;
};
WeaponProfile Profile(const std::string& name);
// Take registered palms: support only where the native support palm lies on the gun, ahead of
// the rear palm, and never closer to it than 10 cm, where tracking jitter would swing the aim.
void RegisterPalms(WeaponProfile& profile,Vec3 rear_palm,Vec3 support_palm);
// Rendering reports where the native rig draws the inserted ammunition, the action and both
// palms, in the tracked gun frame, for the weapon generation it drew.
struct RigReport {
    uint64_t generation=0;
    bool seat=false,action=false,palms=false;
    Vec3 seat_at,action_at,rear_palm,support_palm;
};
void PublishRig(const RigReport& report);
RigReport ReadRig();
struct Ammunition { int loaded=0,reserve=0,capacity=0; };
struct WeaponFrame {
    uint32_t id=0;
    uint64_t generation=0;
    WeaponProfile profile;
    ReloadPhase phase=ReloadPhase::Ready;
    Ammunition ammo;
    Pose aim, magazine, left_hand;
    Pose held; // the ammunition pose interaction reads, from the tracked controller
    bool manual=false,can_fire=true,two_handed=false,magazine_in_hand=false;
    float mechanism_pull=0;
    float breech_open=0; // 0 closed to 1 fully open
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
    bool loaded=weapon.phase==ReloadPhase::Ready || weapon.phase==ReloadPhase::NeedsRack;
    if(weapon.profile.loader==Loader::Magazine && loaded) return AmmoPresentation::Inserted;
    // A launcher shows its loaded rocket; tube shells stay inside the gun.
    if(weapon.profile.loader==Loader::Single && loaded && weapon.ammo.loaded>0) return AmmoPresentation::Inserted;
    return AmmoPresentation::Hidden;
}
inline Vec3 AimPoint(const WeaponFrame& weapon,float distance=12.f) {
    return weapon.aim.position+Rotate(weapon.aim.rotation,weapon.profile.muzzle+Vec3{0,0,-distance});
}
const char* PhaseName(ReloadPhase phase);
bool ManualReloadEnabled();
} // namespace vr
