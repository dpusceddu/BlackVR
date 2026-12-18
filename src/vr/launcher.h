#pragma once
#include "vr/suppressor.h"

namespace vr {
// BG1_BNS's underbarrel launcher, an M203, loaded by hand one shell at a time. Its barrel slides forward to open, as
// BG1_GRL's does. It stays locked while it holds a live shell; after a shot the bracing hand opens it by pushing it
// forward. The barrel partially extracts the fired case. Tip the muzzle up to slide it out. The hand keeps hold
// until the grip opens. A fresh shell is taken from the hip pouch, which gives shells instead of magazines while
// the barrel is open, brought nose first to the open barrel's back, where it slides in, and the barrel
// is pulled back shut. The game counts the launcher's shells (game/vr.cpp): one while it is shut on a live shell, none otherwise,
// so it fires only then.
enum class LauncherShell : uint8_t {None,Live,Spent};
enum LauncherSound : uint8_t {LauncherOpen=1,LauncherLoad=2,LauncherClose=4};
struct Launcher {
    // In the gun frame, measured in the preview through the game's launch clip (FP_bns_S_126): the barrel's bone
    // (G_Slide) at rest, and the barrel's travel open. The clip seats the shell (GrenadeShell, whose axes are the
    // barrel's but for its roll, its origin its back end, 7.2 cm from its nose) 10.6 cm behind the open barrel's
    // bone: its back end flush with the barrel's mouth.
    Vec3 seat{0,-.0293f,.0176f},shift{0,0,-.1072f},mouth{0,.0023f,.1056f};
    // A shell is caught on a path from 9.5 cm behind its seat (clearing the receiver breech face so the nose
    // straightens coaxially outside the 2.1 cm-forward mouth), and up to 4 cm short of that.
    float entry=.095f;
    float opens=.8f;      // pushed this far, the barrel opens all the way and stays open
    // The open barrel is taken hold of anywhere from the support palm to this far ahead of where the hand pushed it
    // open, and this near that line.
    float reach=.15f,capture=.12f;
    float seating_seconds=.2f; // up to 10 cm home from the mouth
    // The shell (4.4 cm across, 7.2 cm long, GrenadeShell in bg1_bns.db) is held by its brass rear rim between
    // index/middle/ring pads and the opposing thumb (68 degree pitch, adapted from BG1_GRL), leaving the front warhead
    // exposed for aiming into the open breech. Fitted on its triangles (tools/grip): index +0.1 cm, middle +0.2 cm,
    // ring +0.0 cm, thumb +0.0 cm (0 phalanges > 3 mm inside).
    Pose shell_from_hand{{.5592f,0,0,.8290f},{.0615f,.0010f,-.1010f},true};
    HandGrasp grasp{true,{{.3400f,.7400f,1.1400f},{.4200f,.8800f,1.3400f},{.4600f,.9400f,1.4200f},{1.1500f,2.3000f,3.0000f}},
                    {{-.5471f,-.0497f,.8356f},{-.6597f,.3200f,.6800f},{-.8304f,.2000f,.5200f}}};
};
inline float LauncherTravel(const Launcher& l) {return l.shift.Length();}
inline Socket LauncherSocket(const Launcher& l) {
    Socket s;
    s.seated={{},l.seat+l.shift+l.mouth,true};s.open={{},l.seat+l.shift+l.mouth+Vec3{0,0,l.entry},true};
    s.capture_radius=.075f;s.retention_radius=.105f;s.commit=.65f;
    return s;
}
struct LauncherState {
    LauncherShell shell=LauncherShell::Live;
    float open=0;          // the barrel, 0 shut to 1 open
    bool opened=false;     // pushed open, it stays open until shut by hand
    bool held=false;       // a fresh shell in the left hand
    float seating=-1;      // 0 to 1 while a shell let go on its path slides home
    SocketState socket;
    // The hand holding the open barrel, and where on it: metres along the gun's z from the barrel's support spot,
    // at most 0 (ahead of it).
    RailState rail;float rail_along=0;
    float extraction=0;   // rearward travel of the spent case from its seat, metres
    float drop_age=-1;Pose drop; // tracking-space pose at the instant the case cleared the tube
};
inline bool LauncherReady(const LauncherState& s) {return s.shell==LauncherShell::Live && !s.opened && s.open==0;}
struct LauncherHands {
    Pose gun,grip,drawn_grip; // the tracked gun, the left grip, and the grip as drawn within the arm's reach
    bool at_pouch=false;      // the left wrist at the hip pouch, where shells are taken
    bool closed=false,grab=false; // the left grip closed, and closing on this update
    bool suppress_edges=false;    // controller just reacquired tracking; do not commit/seat on open grip
    bool free=false;          // the left hand holds and works nothing else
    // Change in controller separation since bracing, in metres. Keep the same reference while open,
    // including on a fresh barrel grab, so both strokes are independent of the rifle's rotation.
    bool braced=false;float apart=0;
    Vec3 support_palm;
    float support_along=0;    // where the bracing hand holds, along the gun's z from the support palm
    float dt=0;
};
struct LauncherResult {
    bool took=false;      // the grab went to the launcher
    bool let_go=false;    // the barrel opened under the bracing hand, which now holds the barrel instead of the gun
    bool rehold=false;    // the hand that shut the barrel braces the gun there
    float push=0;         // how far the bracing hand pushes the barrel, metres
    bool hand=false,guided=false;Pose hand_pose; // the left hand, drawn holding a shell
    // The left hand holding the open barrel, drawn as the bracing hand is but this far along the gun's z from the
    // support palm, carried by the barrel.
    bool barrel=false;float barrel_shift=0;
    HandShape shape=HandShape::Relaxed;
    uint8_t sounds=0;     // LauncherSound
    Pose shell;           // held in the hand's interaction frame, or falling in tracking space
};
// The shell's pose in the gun frame while it is in the barrel, which carries it.
inline Pose LauncherShellInGun(const Launcher& l,const LauncherState& s) {return {{},l.seat+l.shift*s.open+l.mouth,true};}
inline bool LauncherShellInBarrel(const LauncherState& s) {return s.shell!=LauncherShell::None && !s.held && s.seating<0;}

inline LauncherResult UpdateLauncher(const Launcher& l,LauncherState& s,const LauncherHands& in) {
    LauncherResult out;
    float travel=LauncherTravel(l);
    auto socket=LauncherSocket(l);
    if(!s.opened) {
        out.push=in.braced && s.shell!=LauncherShell::Live ? std::clamp(in.apart,0.f,travel):0.f;
        s.open=out.push/travel;
        if(s.open>=l.opens) {
            s.opened=true;s.open=1;out.let_go=true;out.push=0;out.sounds|=LauncherOpen;
            RequestHaptic(OffHand(),.35f,.04f);RequestHaptic(DominantHand(),.25f,.04f);
            // The hand stays on the barrel it pushed: opened, it leaves it open; pulled back, it shuts it.
            if(in.closed) {
                s.rail={true,false,in.apart,0};s.rail_along=std::min(in.support_along,0.f);
            }
        }
    }
    Pose item=Attach(in.grip,l.shell_from_hand);
    bool idle=!s.held && s.seating<0 && !s.rail.held;
    if(s.opened && idle && s.shell==LauncherShell::None && in.grab && in.free && in.at_pouch) {
        s.held=true;s.socket={};s.drop_age=-1;out.took=true; // one shell is drawn at a time
        RequestHaptic(OffHand(),.25f,.035f);
    }
    if(s.held) {
        if(TrackSocket(socket,s.socket,in.gun,item,in.dt)) RequestHaptic(OffHand(),.15f,.02f);
        if(s.socket.captured) SocketKeepHand(socket,s.socket,in.gun,item);
        out.shell=s.socket.captured ? SocketHeld(socket,s.socket,in.gun,item):Attach(in.drawn_grip,l.shell_from_hand);
        out.hand=true;out.guided=s.socket.captured;out.shape=HandShape::Shell;out.hand_pose=Detach(out.shell,l.shell_from_hand);
        // Pushing the shell home or letting go along its path seats it onto the breech.
        if(s.socket.captured && s.socket.depth>=socket.commit) {s.held=false;s.seating=1;out.sounds|=LauncherLoad;}
        else if(!in.closed) {
            if(s.socket.captured && !in.suppress_edges) {s.held=false;s.seating=0;out.sounds|=LauncherLoad;}
            else {s.held=false;s.socket={};out.shell={};out.hand=out.guided=false;out.shape=HandShape::Relaxed;RequestHaptic(OffHand(),.1f,.03f);}
        }
    }
    if(s.seating>=0) {
        s.seating=std::min(1.f,s.seating+in.dt/l.seating_seconds);
        out.shell=SocketPose(socket,in.gun,s.socket.depth+(1-s.socket.depth)*s.seating,s.socket.roll,s.socket.tilt);
        out.hand=out.guided=true;out.shape=HandShape::Shell;out.hand_pose=Detach(out.shell,l.shell_from_hand);
        if(s.seating>=1) {
            s.seating=-1;s.socket={};s.shell=LauncherShell::Live;out.shell={};
            RequestHaptic(OffHand(),.45f,.045f);RequestHaptic(DominantHand(),.3f,.045f);
        }
    }
    constexpr float extracted=.047f,case_length=.072f,clearance=case_length+.008f,exit_speed=.6f;
    bool sliding=s.extraction>extracted*s.open;
    if(s.opened && !s.held && s.seating<0) {
        Vec3 hand=Rotate(Conjugate(in.gun.rotation),in.grip.position-in.gun.position);
        if(!s.rail.held && in.grab && in.free && !out.took) {
            float front=in.support_palm.z+l.shift.z-l.reach;
            Vec3 line{in.support_palm.x,in.support_palm.y,std::clamp(hand.z,front,in.support_palm.z)};
            if((hand-line).Length()<l.capture) {
                s.rail={true,false,in.apart,0};out.took=true;
                s.rail_along=std::clamp(hand.z-(in.support_palm.z+l.shift.z),-l.reach,0.f);
                RequestHaptic(OffHand(),.2f,.025f);
            }
        }
        if(s.rail.held && !in.closed) s.rail={};
        // Drawing the hands together closes the barrel. Keep it clear while the case slides out.
        if(s.rail.held && !sliding) s.rail.pull=std::clamp((s.rail.grab-in.apart)/travel,0.f,1.f);
        s.open=1-s.rail.pull;
        if(s.rail.held) {out.barrel=true;out.barrel_shift=s.rail_along+l.shift.z*s.open;}
        if(s.rail.held && s.rail.pull>=1) {
            s.opened=false;s.open=0;s.rail={};out.rehold=true;out.barrel=false;out.sounds|=LauncherClose;
            RequestHaptic(OffHand(),.4f,.04f);RequestHaptic(DominantHand(),.3f,.04f);
        }
    }
    if(s.shell==LauncherShell::Spent) {
        // The extractor follows the barrel in both directions. Once tipped, let the case
        // finish sliding straight back even if the player lowers the muzzle again.
        if(!sliding) s.extraction=extracted*s.open;
        // Allow 5 mm of grip drift at the open stop, then release at 45 degrees muzzle-up.
        if(sliding || (s.opened && (1-s.open)*travel<=.005f && Rotate(in.gun.rotation,{0,0,-1}).y>=.707f)) {
            s.extraction+=exit_speed*in.dt;
            if(s.extraction>=clearance) {
                auto seat=LauncherShellInGun(l,s);
                seat.position.z+=clearance;
                s.drop=Attach(in.gun,seat);
                s.drop_age=(s.extraction-clearance)/exit_speed;
                s.extraction=0;s.shell=LauncherShell::None;
                RequestHaptic(DominantHand(),.2f,.03f);
            }
        }
    } else if(s.drop_age>=0) {
        s.drop_age+=in.dt;
        if(s.drop_age>1) s.drop_age=-1;
    }
    if(s.drop_age>=0) {
        // The joint is at the rim. Let the centre fall freely and tumble around it.
        float t=s.drop_age,half_angle=2.5f*t*.5f;
        out.shell=s.drop;
        out.shell.rotation=Multiply(s.drop.rotation,{std::sin(half_angle),0,0,std::cos(half_angle)});
        out.shell.position=s.drop.position+Rotate(s.drop.rotation,{0,0,exit_speed*t-case_length*.5f})
            +Rotate(out.shell.rotation,{0,0,case_length*.5f})+Vec3{0,-4.9f*t*t,0};
    }
    return out;
}
} // namespace vr
