#pragma once
// The hint below the view for a physical reload's next step, shown once the player has stayed on that step for
// kHintSeconds. Each step has one text for every gun but two words: what is loaded and where it goes.
#include "vr/weapons.h"

namespace vr {
constexpr float kTriggerPulled=.6f; // the right trigger's travel that counts as a pull, as far as the left one aims
constexpr double kHintSeconds=5;

inline bool LauncherNeedsTip(const WeaponFrame& weapon) {
    return weapon.profile.underbarrel && weapon.launcher.opened && weapon.launcher.shell==LauncherShell::Spent;
}
inline const char* ReloadHint(const WeaponFrame& weapon) {
    if(!weapon.manual) return nullptr;
    const auto& p=weapon.profile;
    bool cylinder=p.breech_swing!=0,barrel=p.sliding_barrel,tube=p.loader==Loader::Tube,
        rocket=p.loader==Loader::Single && !barrel;
    bool left=LeftHanded();
    switch(weapon.phase) {
    case ReloadPhase::Ready:
        if(LauncherNeedsTip(weapon)) return "TIP THE MUZZLE UP";
        if(weapon.hammer_down) return left ? "PRESS X TO COCK THE HAMMER":"PRESS A TO COCK THE HAMMER";
        if(p.cover.enabled && weapon.cover_open>0 && weapon.ammo.loaded>0) return "CLOSE THE COVER";
        if(weapon.ammo.loaded>0) return nullptr;
        if(p.cover.enabled && weapon.cover_open<.5f) return "LIFT THE COVER";
        if(cylinder) return left ? "FLICK RIGHT TO OPEN THE CYLINDER":"FLICK LEFT TO OPEN THE CYLINDER";
        if(barrel) return "PUSH THE BARREL FORWARD";
        if(tube) return left ? "TAKE A SHELL FROM YOUR RIGHT HIP":"TAKE A SHELL FROM YOUR LEFT HIP";
        if(rocket) return left ? "TAKE A ROCKET FROM YOUR RIGHT HIP":"TAKE A ROCKET FROM YOUR LEFT HIP";
        return p.magazine_by_hand ? "PULL OUT THE MAGAZINE":
            left ? "HOLD X TO EJECT THE MAGAZINE":"HOLD A TO EJECT THE MAGAZINE";
    case ReloadPhase::Removed:
        if(weapon.spent_in) return "TIP THE MUZZLE UP";
        return cylinder ? (left ? "TAKE A SPEEDLOADER FROM YOUR RIGHT HIP":"TAKE A SPEEDLOADER FROM YOUR LEFT HIP"):
            barrel ? (left ? "TAKE A GRENADE FROM YOUR RIGHT HIP":"TAKE A GRENADE FROM YOUR LEFT HIP"):
            (left ? "TAKE A MAGAZINE FROM YOUR RIGHT HIP":"TAKE A MAGAZINE FROM YOUR LEFT HIP");
    case ReloadPhase::FreshMagazine:
        if(weapon.magazine_guided) return "PUSH IT IN";
        return cylinder ? "BRING THE SPEEDLOADER TO THE CYLINDER":barrel ? "BRING THE GRENADE TO THE BARREL":
            tube ? "BRING THE SHELL TO THE LOADING PORT":rocket ? "BRING THE ROCKET TO THE TUBE":"BRING THE MAGAZINE TO THE WELL";
    case ReloadPhase::Seating: return nullptr; // over in a fraction of a second
    case ReloadPhase::NeedsRack:
        return cylinder ? (left ? "FLICK LEFT TO CLOSE THE CYLINDER":"FLICK RIGHT TO CLOSE THE CYLINDER"):
            barrel ? "PULL THE BARREL BACK":tube ? "PUMP BACK, THEN FORWARD":
            p.pistol ? "PULL THE SLIDE BACK":"PULL THE BOLT BACK";
    }
    return nullptr;
}

// When the step began. An empty gun's step begins at its first trigger pull, so carrying one isn't nagged.
struct HintClock {
    const char* step=nullptr;uint64_t generation=0;
    bool started=false;double since=0;
};
// The hint to show now: null outside a physical reload (pass a default frame to reset), and until the step has
// lasted kHintSeconds.
inline const char* ShownReloadHint(HintClock& clock,const WeaponFrame& weapon,bool trigger,double seconds) {
    const char* step=ReloadHint(weapon);
    if(step!=clock.step || weapon.generation!=clock.generation) clock={step,weapon.generation,false,seconds};
    bool waits_for_pull=weapon.phase==ReloadPhase::Ready && !LauncherNeedsTip(weapon);
    if(step && !clock.started && (!waits_for_pull || trigger)) {clock.started=true;clock.since=seconds;}
    return step && clock.started && seconds-clock.since>=kHintSeconds ? step:nullptr;
}
} // namespace vr
