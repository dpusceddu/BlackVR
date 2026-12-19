#include "vr/game_input.h"
#include "vr/slow_motion.h"
#include "audio/output.h"
#include "common/options.h"
#include "vr/types.h"
#include "vr/weapons.h"
#include "vr/recording.h"
#include "core/input.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include "core/log.h"
#include "common/mouse_keyboard.h"

namespace vr {
static std::atomic<Movement> movement{Movement::Head};
static std::atomic<bool> weapon_cycle{false};
void SetMovement(Movement value) {movement=value;}
void SetWeaponCycle(bool on) {weapon_cycle.store(on,std::memory_order_relaxed);}
bool WeaponCycleEnabled() {return weapon_cycle.load(std::memory_order_relaxed);}
bool ApplyPad(int port, input::Pad& pad) {
    if(port!=0) return false;
    if(ReplayPad(pad)) return true;
    auto tracking=ReadTracking();
    static bool vr_audio_paused=false,was_focused=false;
    static int pause_pulse=0;
    if(!tracking.active) {
        if(vr_audio_paused) {audio::SetPaused(false);vr_audio_paused=false;}
        was_focused=false;pause_pulse=0;
        return false;
    }
    bool pause_enabled=game::Opt().pause_on_focus_loss;
    auto scene=ReadScene();
    bool gameplay=scene.gameplay && scene.game_head.valid;
    if(!tracking.focused && pause_enabled) {
        if(!vr_audio_paused) {audio::SetPaused(true);vr_audio_paused=true;}
        if(was_focused && gameplay) pause_pulse=6;
    } else {
        if(vr_audio_paused) {audio::SetPaused(false);vr_audio_paused=false;}
        pause_pulse=0;
    }
    was_focused=tracking.focused;
    pad={}; pad.connected=true;
    if(!tracking.focused) {
        if(pause_pulse>0) {
            if(gameplay) pad.buttons|=0x10;
            pause_pulse--;
        }
        return true;
    }
    auto axis=[](float v) { return int16_t(std::lround(std::clamp(v,-1.f,1.f)*32767)); };
    static bool latched=false,hand_known=false,suppress_next_weapon=false;
    static bool was[3]{};
    const auto& l=tracking.hands[0]; const auto& r=tracking.hands[1];
    if(!gameplay) {
        latched=hand_known=false;
        was[0]=was[1]=was[2]=false;
        // In menus either stick navigates so toggling STICKS mid-menu never strands the player.
        // A/B always stay on the physical right controller to match on-screen Xbox prompts and printed labels.
        const auto& nav=std::hypot(r.stick_x,r.stick_y)>std::hypot(l.stick_x,l.stick_y) ? r:l;
        pad.lx=axis(nav.stick_x); pad.ly=axis(nav.stick_y);
        pad.analog[0]=r.primary ? 255:0; // confirm / skip (A)
        pad.analog[1]=(r.secondary || r.stick_click) ? 255:0; // back (B / R stick click)
        if(l.secondary) suppress_next_weapon=true;
        if(l.menu) pad.buttons|=l.squeeze>.8f ? 0x20:0x10; // objectives / pause
        return true;
    }
    const auto& dom=tracking.hands[DominantHand()]; const auto& off=tracking.hands[OffHand()];
    const auto& move=tracking.hands[MoveHand()]; const auto& turn=tracking.hands[TurnHand()];
    pad.lx=axis(move.stick_x); pad.ly=axis(move.stick_y);
    // Latched head: the head's yaw as the stick leaves the game's dead zone (0.2), kept until it is back inside, so
    // looking around while moving doesn't steer. Turning with the turn stick still does: the yaw is the tracking
    // space's, which turns with the game camera. A recentre by the runtime moves that space, so it takes the head anew.
    static float latched_yaw=0,hand_yaw=0;static uint32_t recenters=0;
    bool moved=tracking.recenters!=recenters;recenters=tracking.recenters;
    float push=std::hypot(move.stick_x,move.stick_y);
    if(movement!=Movement::LatchedHead || !tracking.head.valid || push<.2f) latched=false;
    else if(!latched || moved) {latched_yaw=HeadYaw(tracking.head.rotation);latched=true;}
    // Move hand: the move controller's yaw. Within 30 degrees of straight up or down it has no steady one (at 10
    // degrees, a 5 degree wobble of the wrist swings it by 27; at 30, by 10), so the last is kept, in tracking space as
    // the latched head's is. Until the controller has had one since the mode, gameplay or the tracking space began,
    // the stick follows the head.
    bool hand=movement==Movement::Hand && move.aim.valid && tracking.head.valid;
    if(!hand || moved) hand_known=false;
    if(hand) {
        Vec3 pointing=Rotate(move.aim.rotation,{0,0,-1});
        if(std::fabs(pointing.y)<.866f) {hand_yaw=std::atan2(-pointing.x,-pointing.z);hand_known=true;}
    }
    if((hand && hand_known) || latched) {
        float yaw=(hand ? hand_yaw:latched_yaw)-HeadYaw(tracking.head.rotation);
        pad.lx=axis(std::cos(yaw)*move.stick_x-std::sin(yaw)*move.stick_y);
        pad.ly=axis(std::sin(yaw)*move.stick_x+std::cos(yaw)*move.stick_y);
    }
    // Turning is applied as a discrete yaw change beside head tracking in MouseLook.
    pad.analog[7]=uint8_t(std::clamp(dom.trigger,0.f,1.f)*255);
    const auto weapon=ReadWeapon();
    // Manual reload (eject/cock/release) reads DominantHand().primary directly in weapons.cpp, so Xbox A (pad.analog[0])
    // stays on physical A for menus, movies, cutscenes and notices unless manual reload is disabled.
    pad.analog[0]=((LeftHanded() && !weapon.manual) ? dom.primary : r.primary) ? 255:0;
    if(weapon.manual) {
        if(!weapon.can_fire) pad.analog[7]=0;
    }
    pad.analog[2]=r.secondary ? 255 : 0; // interact (B)
    bool melee=turn.stick_click && !slow_motion_quarters.load(std::memory_order_relaxed);
    pad.analog[1]=melee ? 255 : 0;
    // In left-handed manual mode, bare A stays Confirm/Skip/Notice (hand grenades come from the chest),
    // while R grip + A still triggers the suppressor fallback.
    pad.analog[6]=(LeftHanded() && weapon.manual) ? 0 : (off.primary ? 255 : 0); // grenade
    if(off.squeeze>.8f && off.primary) {pad.analog[6]=0;pad.analog[3]=255;} // suppressor
    // Aim (the scope's zoom steps with it) while the off-hand trigger is held or an eye is at the scope. On a gun with an
    // underbarrel launcher the off-hand trigger fires the launcher instead (game::VrWeaponUpdate).
    bool trigger_aims=!(weapon.manual && weapon.profile.underbarrel);
    if((trigger_aims && off.trigger>0.6f) || ReadScope().at_eye>.5f) pad.buttons|=0x80; // aim/scope
    if(move.stick_click) pad.buttons|=0x40; // crouch
    if(l.secondary && l.squeeze>=0.8f) suppress_next_weapon=true;
    if(!l.secondary) suppress_next_weapon=false;
    if(l.secondary && l.squeeze<0.8f && !suppress_next_weapon && !WeaponCycleEnabled()) pad.buttons|=4; // next weapon (Y); L grip+Y recenters
    // Physical left controller always hosts the OpenXR menu button (Quest right controller has no app menu button).
    if(l.menu) pad.buttons|=l.squeeze>.8f ? 0x20:0x10; // objectives / pause
    if(turn.stick_y>.7f) pad.buttons|=1; // firing mode / scope zoom
    if(turn.stick_y<-.7f) pad.buttons|=2; // health pack
    // The turn stick's actions are logged as they start, beside the flick lines: a thumb on the stick can set one off.
    bool now[3]={melee,turn.stick_y>.7f,turn.stick_y<-.7f};
    static const char* names[3]={"melee (turn stick click)","firing mode (turn stick up)","health pack (turn stick down)"};
    for(int i=0;i<3;i++) {if(now[i] && !was[i]) LOGR("VR pad: %s",names[i]);was[i]=now[i];}
    return true;
}
}
