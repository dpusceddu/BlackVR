#include "vr/game_input.h"
#include "vr/types.h"
#include "vr/weapons.h"
#include "core/input.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "core/log.h"
#include "gpu/backend.h"
#include "common/mouse_keyboard.h"

namespace vr {
// Development input goes to this game instance alone, allowing remote menu/combat checks.
// Write "START 300", "A 200", "LY=1 1000", or "TEXT:VR" to BLACK_PAD_COMMAND.
static bool CommandPad(input::Pad& pad) {
    static const char* path=std::getenv("BLACK_PAD_COMMAND");
    if(!path || !*path) return false;
    using Clock=std::chrono::steady_clock;
    static Clock::time_point next{},until{};
    static input::Pad held;
    auto now=Clock::now();
    if(now>=next) {
        next=now+std::chrono::milliseconds(50);
        std::ifstream file(path);
        std::string command;
        if(std::getline(file,command)) {
            file.close(); std::error_code error; std::filesystem::remove(path,error);
            std::istringstream line(command); std::string name; int milliseconds=200;
            line>>name>>milliseconds; held={}; held.connected=true;
            auto axis=[&](const char* prefix,int16_t& field) { if(name.rfind(prefix,0)==0) { try {field=int16_t(std::clamp(std::stof(name.substr(3)),-1.f,1.f)*32767);}catch(...){} } };
            axis("LX=",held.lx);axis("LY=",held.ly);axis("RX=",held.rx);axis("RY=",held.ry);
            if(name=="START") held.buttons=0x10;
            if(name=="BACK") held.buttons=0x20;
            if(name=="UP") held.buttons=1;
            if(name=="DOWN") held.buttons=2;
            if(name=="LEFT") held.buttons=4;
            if(name=="RIGHT") held.buttons=8;
            const char* names[]={"A","B","X","Y","BLACK","WHITE","LT","RT"};
            for(int i=0;i<8;i++) if(name==names[i]) held.analog[i]=255;
            if(name.rfind("TEXT:",0)==0) for(unsigned char c:name.substr(5)) input::OnChar(c);
            if(name=="CAPTURE") gpu::g_capture=true;
            until=now+std::chrono::milliseconds(std::clamp(milliseconds,1,10000));
            LOGR("Development input: %s (%d ms)",name.c_str(),milliseconds);
        }
    }
    if(now>=until) return false;
    pad=held;pad.connected=true;return true;
}
static std::atomic<Movement> movement{Movement::Head};
void SetMovement(Movement value) {movement=value;}
bool ApplyPad(int port, input::Pad& pad) {
    if(port!=0) return false;
    if(CommandPad(pad)) return true;
    auto tracking=ReadTracking();
    if(!tracking.active) return false;
    pad={}; pad.connected=true;
    if(!tracking.focused) return true;
    const auto& left=tracking.hands[0]; const auto& right=tracking.hands[1];
    bool gameplay=ReadScene().gameplay;
    auto axis=[](float v) { return int16_t(std::lround(std::clamp(v,-1.f,1.f)*32767)); };
    pad.lx=axis(left.stick_x); pad.ly=axis(left.stick_y);
    // Latched head: the head's yaw as the stick leaves the game's dead zone (0.2), kept until it is back inside, so
    // looking around while moving doesn't steer. Turning with the right stick still does: the yaw is the tracking
    // space's, which turns with the game camera. A recentre by the runtime moves that space, so it takes the head anew.
    static bool latched=false,hand_known=false;static float latched_yaw=0,hand_yaw=0;static uint32_t recenters=0;
    bool moved=tracking.recenters!=recenters;recenters=tracking.recenters;
    float push=std::hypot(left.stick_x,left.stick_y);
    if(movement!=Movement::LatchedHead || !gameplay || !tracking.head.valid || push<.2f) latched=false;
    else if(!latched || moved) {latched_yaw=Yaw(tracking.head.rotation);latched=true;}
    // Left hand: the left controller's yaw. Within 30 degrees of straight up or down it has no steady one (at 10
    // degrees, a 5 degree wobble of the wrist swings it by 27; at 30, by 10), so the last is kept, in tracking space as
    // the latched head's is. Until the controller has had one since the mode, gameplay or the tracking space began,
    // the stick follows the head.
    bool hand=movement==Movement::Hand && gameplay && left.aim.valid && tracking.head.valid;
    if(!hand || moved) hand_known=false;
    if(hand) {
        Vec3 pointing=Rotate(left.aim.rotation,{0,0,-1});
        if(std::fabs(pointing.y)<.866f) {hand_yaw=std::atan2(-pointing.x,-pointing.z);hand_known=true;}
    }
    if((hand && hand_known) || latched) {
        float yaw=(hand ? hand_yaw:latched_yaw)-Yaw(tracking.head.rotation);
        pad.lx=axis(std::cos(yaw)*left.stick_x-std::sin(yaw)*left.stick_y);
        pad.ly=axis(std::sin(yaw)*left.stick_x+std::cos(yaw)*left.stick_y);
    }
    // Turning is applied as a discrete yaw change beside head tracking in MouseLook.
    pad.analog[7]=uint8_t(std::clamp(right.trigger,0.f,1.f)*255);
    const auto weapon=ReadWeapon();
    // Notices use A over the active world; the weapon hook blocks timed reloads.
    pad.analog[0]=right.primary ? 255:0;
    if(gameplay && weapon.manual) {
        if(!weapon.can_fire) pad.analog[7]=0;
    }
    pad.analog[2]=right.secondary ? 255 : 0; // interact
    pad.analog[1]=right.stick_click ? 255 : 0; // melee
    pad.analog[6]=left.primary ? 255 : 0; // grenade
    if(gameplay && left.squeeze>.8f && left.primary) {pad.analog[6]=0;pad.analog[3]=255;} // suppressor
    if(!gameplay) {pad.analog[2]=0;pad.analog[1]=right.secondary || right.stick_click ? 255:0;} // menu back
    // Aim (the scope's zoom steps with it) while the left trigger is held or an eye is at the scope. On a gun with an
    // underbarrel launcher the left trigger fires the launcher instead (game::VrWeaponUpdate).
    bool trigger_aims=!(gameplay && weapon.manual && weapon.profile.underbarrel);
    if((trigger_aims && left.trigger>0.6f) || (gameplay && ReadScope().at_eye>.5f)) pad.buttons|=0x80; // aim/scope
    if(left.stick_click) pad.buttons|=0x40; // crouch
    if(left.secondary && left.squeeze<0.8f) pad.buttons|=4; // next weapon; grip+Y recenters
    if(left.menu) pad.buttons|=left.squeeze>.8f ? 0x20:0x10; // objectives / pause
    if(gameplay && right.stick_y>.7f) pad.buttons|=1; // firing mode / scope zoom
    if(gameplay && right.stick_y<-.7f) pad.buttons|=2; // health pack
    // The right stick's actions are logged as they start, beside the flick lines: a thumb on the stick can set one off.
    static bool was[3];
    bool now[3]={gameplay && right.stick_click,gameplay && right.stick_y>.7f,gameplay && right.stick_y<-.7f};
    static const char* names[3]={"melee (right stick click)","firing mode (right stick up)","health pack (right stick down)"};
    for(int i=0;i<3;i++) {if(now[i] && !was[i]) LOGR("VR pad: %s",names[i]);was[i]=now[i];}
    return true;
}
}
