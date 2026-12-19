#pragma once
#include "vr/types.h"
#include "vr/pistol.h"
#include "vr/spas.h"
#include "vr/melee.h"
#include "vr/p90.h"
#include "vr/suppressor.h"
#include "vr/grenade.h"
#include "vr/cover.h"
#include "vr/launcher.h"
#include <string>

namespace vr {
// Session-only recoil tuning. Angles are radians, distances metres, and speed inverse seconds.
struct WeaponRecoil { float turn=3.f/57.29578f,back=.015f,speed=30.f; };
struct SharedRecoil { float two_hand=.5f,cap=1.5f; };
WeaponRecoil GetWeaponRecoil(const std::string& name);
void SetWeaponRecoil(const std::string& name,WeaponRecoil recoil);
void ResetWeaponRecoil(const std::string& name);
SharedRecoil GetSharedRecoil();
void SetSharedRecoil(SharedRecoil recoil);
std::string BaseWeaponName(const std::string& name);
// VR SETTINGS: RECOIL, game::Options::vr_recoil: 0 none to 5 absurd, 3 the tuned values above.
void SetRecoilLevel(uint32_t level);
enum class Loader { Magazine, Tube, Single, Unsupported };
enum class ReloadPhase { Ready, Removed, FreshMagazine, Seating, NeedsRack };
enum class AmmoPresentation { Hidden, Inserted, Held };
// A gun's front post, in the gun frame from the muzzle: the centres of its foot and tip, halfway through its thickness
// along the bore, and its width at each. `drawn`: the model has no post, so VR draws one. `insert`: how far down from
// the tip an insert in its back face runs, drawn in VR, unlit, so the post shows against a dark background; 0 none.
struct FrontPost {
    Vec3 foot,tip;float foot_width=0,tip_width=0,thickness=0;
    bool drawn=false;float insert=0;
};
// A rear aperture drawn wider in VR, by moving the gun root's vertices in the loaded first-person mesh. Positions are
// in the gun frame from the mesh's origin.
struct Aperture {
    std::array<Vec3,2> rings{};int ring_count=0; // the modelled centres of its rings: a tube's two ends, or one ring
    Vec3 normal{0,0,1};  // the rings' planes' normal, the hole's axis
    float radius=0;      // the rings' modelled radius; their vertices are those within 6% of it from a centre
    int vertices=0;      // how many vertices the rings have in the gun's mesh: all of them, so a mesh with some is another gun's
    float scale=0;       // how many times as wide the rings are drawn, 0 as modelled
    float height=0;      // the height the rings' centres are drawn at
    // The vertices within `depth` of a ring's plane and `reach` of its centre are stretched with it, less the farther
    // out, so a rim close round the hole moves out rather than being cut through. 0: only the rings.
    float reach=0,depth=.0005f;
    // The vertices within `notch_area` (half sizes) of `notch_at` are lowered by `notch_drop`: a wall beyond the hole
    // that would fill the lower part of a wider one.
    Vec3 notch_at,notch_area;float notch_drop=0;
};
struct WeaponProfile {
    Loader loader=Loader::Unsupported;
    Vec3 muzzle{0,.04f,-.30f}, magazine{0,-.09f,-.10f}, mechanism{.04f,.04f,-.08f};
    bool pistol=false;
    // Physical loading. A socketed weapon draws ammunition along `feed`, then needs its
    // `action` rail operated after an empty load (a pump also needs the return stroke).
    // Rig-seated sockets take their seat and rail from the native rig while it is drawn.
    // Unsocketed profiles (none of the game's weapons now) keep the older release-near-the-well check.
    bool socketed=false,action=false,pump=false,rig_seat=false;
    bool bolt_action=false; // the sniper rifle needs its action worked after every shot
    Socket feed;
    Rail rail;
    Vec3 feed_axis{0,1,0};float feed_travel=.05f;
    Pose item_from_hand{{},{0,-.015f,-.075f},true};
    // The ammunition is round about its feed axis: captured, it keeps the roll it has in the hand and straightens as it
    // goes in (SocketKeepHand), so the hand holding it is not snapped onto the path.
    bool round_feed=false;
    // A breech opens to load: ejecting opens it, and loading closes it, or with an `action` the
    // hand closes it along the rail. When open, the action's parts move by `breech_shift` (a
    // sliding barrel), and the crane bone turns `breech_swing` radians about its own axis (a
    // revolver cylinder).
    bool breech=false;
    Vec3 breech_shift;float breech_swing=0;
    // The seated magazine can be taken out by hand, where its release is a paddle or catch and the
    // magazine is rocked, stripped or lifted out; a magazine that drops free on a button is ejected.
    bool magazine_by_hand=false;
    // A curved magazine's exposed body (the MP5's): its middle line from the well down, as two straight runs through
    // three points relative to its seated pivot in the gun frame. A fist within `magazine_contact` of the line also
    // takes the seated magazine out by hand. 0: only the carried pivot's distance counts. `magazine_fist` is the point
    // the grasp closes on, in the controller grip frame: the middle of the magazine where the fingers hold it.
    Vec3 magazine_line[3];float magazine_contact=0;Vec3 magazine_fist{.035f,.010f,-.080f};
    // Palm registration: the rear palm sits on the right controller's grip, and the left hand
    // braces at one fixed support palm. Rig-seated weapons register once the native rig reports
    // both. The left hand takes hold within `support_capture` of the support palm and keeps hold
    // while its grip stays closed. `native_support`: the native support hand is on the gun and is
    // drawn there; otherwise the controller's posed hand is. `steer`: the support hand steers the
    // aim (not on a pistol).
    bool registered=false,support=true,native_support=false,steer=false;
    // Radians the braced native support arm's forearm, with its twist joint, turns about its length, right-handed.
    float support_forearm_roll=0;
    bool support_ready=false; // a settled grasp; early draw-pose placement alone cannot anchor a support hand
    Vec3 rear_palm,support_palm;
    float support_grip_height=0; // controller handle height relative to the support palm, in gun space
    // The point the gun puts on the right controller's grip point: the handle point on the native right wrist
    // (RigReport::grip_at), or the rear palm until the rig has measured it.
    Vec3 grip_point;bool grip_known=false;
    // The shooting hand drawn turned on the gun from the native rig's grasp: radians about the gun's x axis (positive
    // lifts the hand's front and lowers its wrist) about `hand_pivot`, a point of the hand from the rear palm the rig
    // reports, in the gun frame. The rear palm turns with the hand, so the gun is placed with the turned palm on the
    // controller's grip.
    float hand_turn=0;Vec3 hand_pivot;
    // An authored support palm, relative to the rear palm, with a fixed hand rotation in the gun.
    // The Uzi has no native fore-end grasp; rendering poses its 14 visible finger joints while braced.
    Pose support_grasp;
    // A support grasp fitted to the gun model's fore-end (fpguns/*.db), locked to the gun as support_grasp is: the
    // hand's rotation against the gun, its palm in the model's frame, placed where the rig draws the model's root,
    // and the fingers' grasp.
    struct FittedSupport {bool valid=false;Quat rotation;Vec3 palm;HandGrasp fingers;} support_fit;
    // A grasp racking the slide, fitted as support_fit is, its palm in the model's frame, carried back with the slide.
    // The slide is taken hold of anywhere up to its front (rack_front, along the bore in the model's frame).
    FittedSupport rack_fit;float rack_front=0;
    // A grasp lifting or shutting the feed cover, fitted in the shut cover's model frame and slid along Z.
    FittedSupport cover_fit;
    // Where the rig draws the model's origin (its *_Root bone) in the gun frame, which places the fitted grasps.
    bool root_known=false;Vec3 root_at;
    float support_capture=.12f;
    // A rifle's charging handle (rack_knob, in the model's frame, drawn across the bore with a mirrored part) and the
    // point of the hand that takes hold of it, from the controller's grip point in the controller's frame: the open
    // hand's fingers (their last knuckles' centre), or the AK's fist. A fresh grip with that point within
    // rack_knob_capture of the handle takes hold of the slide, before the support palm, the magazine or a feed cover
    // unless it is nearer them.
    bool rack_knob_known=false;Vec3 rack_knob,knob_in_fist;float rack_knob_capture=.07f;
    // A rifle's fore-end and seated magazine as measured in its model (each body's extent, in the model's frame). A fresh
    // grip takes whichever of them or the handle is nearest the open hand's fingers (UpdateWeapon's fingers_part).
    bool fore_end_known=false;Vec3 fore_end_min,fore_end_max;
    bool magazine_body_known=false;Vec3 magazine_body_min,magazine_body_max;
    // A pistol's slide as measured in its model (its extent in the model's frame). A fresh grip with the open hand's
    // fingers within slide_body_capture of the slide takes hold of it before the wrist alone reaches the rail point.
    bool slide_body_known=false;Vec3 slide_body_min,slide_body_max;float slide_body_capture=.04f;
    // How far ahead of the rear palm a native support palm must lie to count as on the gun.
    float native_reach=.12f;
    // The hand may also take hold anywhere along the bore up to this far ahead of the support palm, and is
    // drawn there.
    float support_ahead=0;
    // The support hand holds a barrel that slides forward to open the breech (BG1_GRL): pushed forward most of
    // the way, it opens it as the eject does.
    bool sliding_barrel=false;
    float seating_seconds=.14f; // remaining travel after the grip opens on a captured item
    // A shot's drawn kick at its height: radians muzzle-up about the shooting hand, metres back, spring speed in 1/s.
    // Defaults; session tuning and the shared two-hand multiplier are applied on each tick.
    float kick_turn=3.f/57.29578f,kick_back=.015f,kick_speed=30.f;
    PistolGrasp pistol_grasp;
    SpasGrasp spas_grasp;
    P90Grasp p90_grasp;
    // A feed cover lifted by hand: the magazine comes out only while it is up, and the gun fires only with it shut.
    FeedCover cover;
    // A telescopic sight, in the gun frame from the muzzle: the eyepiece lens's centre and radius and the objective's
    // centre, on the scope's axis. The scope magnifies at the game's own zoom.
    bool scope=false;
    Vec3 eyepiece,objective;float eyepiece_radius=0;
    // The first-person mesh's part (one draw) that has faces only on the gun's left side, -1 none
    int open_part=-1;
    // A sight drawn taller in VR, so that the sights line up along a line parallel to the bore, which VR shoots
    // along. Of the selected bone's vertices within `sight_area` (half sizes in x and z) of `sight_at`, in the gun frame
    // from the mesh's origin, those within 2 mm below the height `sight_top` are lifted by
    // `sight_lift` metres, and those from the height `sight_base` up to there by `sight_base_lift`. 0: the sights are
    // left as modelled.
    const char* sight_bone_suffix="_Root";
    float sight_lift=0,sight_base_lift=0,sight_top=0,sight_base=0;Vec3 sight_at,sight_area;
    Aperture aperture;
    FrontPost front_post;
    // Fully extended buttpad mount in the first-person mesh frame.
    Vec3 stock_end;
    float stock_travel=0;
    bool native_stock=false;
    // A magazine modelled without one end (BG1_HVY's box, open at the front): it stays out of the mirror across the
    // bore and is mirrored across its own middle, a plane through this point and square to this axis, both in the
    // gun frame from its origin when seated.
    bool mirror_magazine=false;Vec3 magazine_middle,magazine_axis;
    // The left hand's shape around a magazine out of the gun, and whether its separate rounds (a belt) are drawn
    // only while it is in the gun.
    HandShape magazine_shape=HandShape::Magazine;bool belt_in_gun=false;
    HandGrasp magazine_grasp; // the left hand's own closed shape around this gun's magazine, where fitted
    // Metres a magazine's separate rounds are drawn lower along it while it is out of the gun: a model that puts them up
    // in the receiver, above the magazine's lips, would otherwise carry them floating above it.
    float rounds_drop=0;
    // The part (one draw) VR draws only as its mirror image across the bore, -1 none: the AK, modelled with its bolt
    // and handle on the left, has them on the right.
    int mirrored_part=-1;
    // The game throws this gun's cases out of its left side; VR throws them from the mirrored point on the right.
    bool eject_right=false;
    // A strike with the gun (vr/melee.h): its point, from the rear palm in the gun frame, and the way its face points.
    bool strikes=false;Vec3 strike_from_palm,strike_face;
    // A grenade launcher under the barrel (BG1_BNS), fired by the left trigger, which doesn't aim this gun, and loaded
    // by hand (vr/launcher.h).
    bool underbarrel=false;Launcher launcher;
};
WeaponProfile Profile(const std::string& name);
// How far a fist is from a curved magazine's middle line, the magazine seated at `seat`.
inline float CurvedMagazineDistance(const WeaponProfile& p,const Pose& seat,const Pose& hand) {
    Vec3 fist=Rotate(Conjugate(seat.rotation),Attach(hand,{{},p.magazine_fist,true}).position-seat.position);
    float best=1e9f;
    for(int i=0;i<2;i++) {
        Vec3 a=p.magazine_line[i],run=p.magazine_line[i+1]-a;
        float t=std::clamp(Dot(fist-a,run)/std::max(Dot(run,run),1e-8f),0.f,1.f);
        best=std::min(best,(fist-(a+run*t)).Length());
    }
    return best;
}
// The grenade requests the game's weapon update takes: its alternate fire, which is an underbarrel launcher, and a
// hand grenade. On a gun with a launcher the game sends the grenade button (left X) to the launcher, and in VR the
// left trigger fires it too, as left grip + X is the suppressor's button while both hands hold the gun. Like the
// game's own request, the trigger's is made only on the update it is pulled, so a held trigger fires once.
// The grenade button can't throw a hand grenade with the BNS: it has no throw clip of its own, and with the
// fallback the game plays (SH_AR_S_104) the weapon stays in its throw (state 0xD) and the grenade is never thrown.
struct GrenadeRequests {bool launcher=false,hand=false;};
struct GrenadeButtons {
    bool pulled=false; // the left trigger, past kTriggerPulled on the last update
    GrenadeRequests Update(const WeaponProfile& profile,bool game_alternate,bool game_grenade,bool trigger_pulled) {
        bool pull=trigger_pulled && !pulled;pulled=trigger_pulled;
        return {game_alternate || (profile.underbarrel && pull),game_grenade};
    }
};
// Take registered palms. An authored support grasp follows the rear palm, and a fitted one the model's root
// (`root`, where the rig draws it); otherwise a native support palm counts only where it lies on the gun, more than
// `native_reach` ahead of the rear palm. The fallback braces beside a pistol's grip, where the left hand wraps the
// right, or under the barrel 14 cm ahead.
void RegisterPalms(WeaponProfile& profile,Vec3 rear_palm,Vec3 support_palm,const Vec3* root=nullptr,const Vec3* grip=nullptr);
// The drawn support hand's rotation: locked to the gun by an authored or fitted grasp, else the controller's.
Quat SupportRotation(const WeaponProfile& profile,Quat aim,Quat controller);
// The shooting hand's turn on the gun (WeaponProfile::hand_turn), in the gun frame.
inline Quat HandTurn(const WeaponProfile& profile) {
    return {std::sin(profile.hand_turn*.5f),0,0,std::cos(profile.hand_turn*.5f)};
}
// Rendering reports where the native rig draws the inserted ammunition, the action and both
// palms, in the tracked gun frame, for the weapon generation it drew.
struct RigReport {
    uint64_t generation=0;
    bool seat=false,action=false,palms=false,root=false;
    Vec3 seat_at,action_at,rear_palm,support_palm,root_at; // root_at: the model's origin (its *_Root bone)
    // grip_at: where the left hand's handle point (kGripFromWrist), mirrored, falls on the native right wrist
    bool grip=false;Vec3 grip_at;
    float support_grip_height=0;
    bool settled=true; // false until the native idle pose has 10 matching samples
};
// Draw/reload animations can pause on a temporary pose. Matching samples count
// towards a final grasp only in native weapon state 0 (idle).
inline int RestingRigSamples(int previous,bool matching,uint32_t native_state) {
    return matching && native_state==0 ? previous+1:0;
}
void PublishRig(const RigReport& report);
RigReport ReadRig();
// `launcher`: the underbarrel launcher's count (its +0x14), -1 without one.
struct Ammunition { int loaded=0,reserve=0,capacity=0,launcher=-1,grenades=0; }; // grenades: hand grenades in the inventory
// Steps of a physical reload that stand in for the native reload animation's sound events: the
// magazine out, ammunition entering and seated, an action pulled and returned, a breech closing.
enum WeaponSound : uint8_t {SoundUnload=1,SoundLoad=2,SoundSeat=4,SoundCock=8,SoundCockReturn=16,SoundClose=32};
struct WeaponFrame {
    uint32_t id=0;
    uint64_t generation=0;
    WeaponProfile profile;
    ReloadPhase phase=ReloadPhase::Ready;
    Ammunition ammo;
    Pose aim, magazine, left_hand;
    Pose held; // the ammunition pose interaction reads, from the tracked controller
    bool manual=false,can_fire=true,two_handed=false,magazine_in_hand=false;
    // No round for the trigger: an empty magazine, none in the gun, or a fresh one not yet chambered; or, for a pull
    // begun after the shot, a fired case waiting for its pump or bolt, or a revolver's hammer down. Not while the
    // action is held back.
    bool dry=false;
    bool hammer_down=false; // a revolver after a shot, until A cocks its hammer
    float mechanism_pull=0;
    float breech_open=0; // 0 closed to 1 fully open
    bool stock_held=false;
    float stock_open=0; // 0 folded or retracted to 1 extended
    float cover_open=0;  // a feed cover, 0 shut to 1 fully up
    bool cover_held=false;
    HandShape left_shape=HandShape::Relaxed;
    bool wrist_hud_ready=true; // off-hand free and past the release cooldown
    float hand_closure=0,seating=0;
    bool magazine_guided=false,slide_grabbed=false;
    bool magazine_dropping=false; // an ejected magazine falls from the well; `magazine` is its pose
    // An opened cylinder still holds the last speedloader and its rounds, and an opened launcher its fired grenade's
    // case, at the seat (`magazine`), until the muzzle is tipped up and they fall out
    bool spent_in=false;
    bool manual_pump=false;
    Vec3 support_shift; // where along the bore the support hand holds, from the support palm, in the gun frame
    uint8_t sounds=0; // WeaponSound steps taken on this update
    bool shell_out=false; // a round or spent shell was thrown out of the action on this update
    // Where the held gun's suppressor is drawn: on the muzzle (by the game), in the left hand, or on
    // the chest, at `suppressor_pose` (its back end, running along its -Z).
    SuppressorPlace suppressor=SuppressorPlace::None;
    Pose suppressor_pose;
    // A shot's kick, drawn only: the gun turned muzzle-up about the shooting hand and pushed back, in the
    // gun frame. Shots keep following `aim`.
    Pose kick{{},{},true};
    // The free left hand's last punch and the held gun's last strike (vr/melee.h), in tracking space, and how many
    // there have been of each: one more on the update it lands.
    Strike punch,gun_strike;uint32_t punches=0,gun_strikes=0;
    // The underbarrel launcher: its state, whether it can fire, the left hand holding its shell or barrel, a shell out
    // of the gun (held or falling) in tracking space, and its LauncherSound steps taken on this update.
    // launcher_support: the left hand holds the launcher's open barrel, drawn as the bracing hand at support_shift.
    LauncherState launcher;bool launcher_ready=false,launcher_hand=false,launcher_support=false;Pose launcher_shell;uint8_t launcher_sounds=0;
    // A hand grenade taken from the chest by the left hand, held, and thrown or put back (vr/grenade.h).
    HandGrenade grenade;
};
inline Pose DrawnAim(const WeaponFrame& weapon) {return Attach(weapon.aim,weapon.kick);}
// A hand attached to the gun keeps its local pose as the drawn gun recoils.
inline Pose DrawnAttachment(const WeaponFrame& weapon,const Pose& attached) {
    auto inverse=Conjugate(weapon.aim.rotation);
    return Attach(DrawnAim(weapon),{Multiply(inverse,attached.rotation),
        Rotate(inverse,attached.position-weapon.aim.position),attached.valid});
}
// Called only by the game thread. Ammunition changes are committed to the guest in the same tick.
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking&,Ammunition& ammo);
// The same, where the gun can take a suppressor: the hand takes it off and fits it, and `fit` or
// `remove` asks the game to change the gun's own flag this tick.
struct VestItems {Pose suppressor,grenade;};
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking&,Ammunition& ammo,Suppressor& suppressor,
                         VestItems vest={},bool infinite_mag=false,bool infinite_ammo=false);
WeaponFrame ReadWeapon();
bool WristHudReady();
inline AmmoPresentation PresentAmmo(const WeaponFrame& weapon) {
    // An open cylinder shows its speedloader at the seat: the old one until tipped out, a fresh one until shut.
    bool in_cylinder=weapon.spent_in || (weapon.profile.breech_swing!=0 && weapon.phase==ReloadPhase::NeedsRack);
    if(weapon.magazine_in_hand || weapon.magazine_dropping || in_cylinder) return AmmoPresentation::Held;
    bool loaded=weapon.phase==ReloadPhase::Ready || weapon.phase==ReloadPhase::NeedsRack;
    if(weapon.profile.loader==Loader::Magazine && loaded) return AmmoPresentation::Inserted;
    // A launcher shows its loaded rocket; tube shells stay inside the gun.
    if(weapon.profile.loader==Loader::Single && loaded && weapon.ammo.loaded>0) return AmmoPresentation::Inserted;
    return AmmoPresentation::Hidden;
}
inline Vec3 AimPoint(const WeaponFrame& weapon,float distance=12.f) {
    return weapon.aim.position+Rotate(weapon.aim.rotation,weapon.profile.muzzle+Vec3{0,0,-distance});
}
// The held gun's scope view at the game's zoom, and how squarely either eye sits behind its eyepiece. Invalid
// without a scope.
ScopeView Scope(const WeaponFrame& weapon,const Pose& head,float zoom);
// The plane through the drawn gun's bore, upright in the gun, that its open part is mirrored across. Invalid
// without an open part; the caller fills in the part's vertices.
OpenSide OpenSidePlane(const WeaponFrame& weapon);
const char* PhaseName(ReloadPhase phase);
bool ManualReloadEnabled();
// The held gun's turning is smoothed while the hand is nearly still, as a small controller's tremor turns a
// long gun; a deliberate turn passes through. On unless switched off.
void SetAimSmoothing(bool on);
bool AimSmoothing();
} // namespace vr
