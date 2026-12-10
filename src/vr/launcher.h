#pragma once
#include "vr/suppressor.h"

namespace vr {
// BG1_BNS's underbarrel launcher, an M203, loaded by hand one shell at a time. Its barrel slides forward to open, as
// BG1_GRL's does. It stays locked while it holds a live shell; after a shot the bracing hand opens it by pushing it
// forward, the fired case falls out, and the hand keeps hold of the open barrel until the grip opens. A fresh shell is taken from the hip pouch, which gives shells instead of
// magazines while the barrel is open, brought nose first to the open barrel's back, where it slides in, and the barrel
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
    // A shell is caught on a path from 4 cm behind its seat, and up to 4 cm short of that: from where its nose
    // is a centimetre short of the mouth.
    float entry=.04f;
    float opens=.8f;      // pushed this far, the barrel opens all the way and stays open
    // The open barrel is taken hold of anywhere from the support palm to this far ahead of where the hand pushed it
    // open, and this near that line.
    float reach=.15f,capture=.12f;
    float seating_seconds=.2f; // up to 10 cm home from the mouth
    // The shell (7.2 cm long, 4.6 cm across) is held as BG1_GRL's grenade is, across the palm in the finger roots,
    // its nose towards the thumb, so it goes in nose first with the thumb's side leading. Fitted on its triangles
    // (tools/grip): the palm's skin on its side at its middle, 0.85 of the way from the wrist to the knuckles, the
    // fingers and thumb closed with the game's wrap; all four fingers along it, the thumb over the far side, 40 of
    // the palm's 130 skin points within 5 mm of it, nothing into it. Before, it lay along the fingers, its back end
    // 6 cm out in the fist, the fingers in a generic pinch.
    Pose shell_from_hand{{.7071f,0,0,.7071f},{.0400f,-.0288f,-.0726f},true};
    HandGrasp grasp{true,{{1.0541f,1.1314f,2.4262f},{1.1566f,1.1566f,2.5074f},{1.0178f,1.3687f,2.4151f},{.6739f,1.3287f,1.7451f}},
                    {{-.6340f,.0319f,.7727f},{-.2348f,.0320f,.9715f},{-.9906f,.0320f,.1332f}}};
};
inline float LauncherTravel(const Launcher& l) {return l.shift.Length();}
inline Socket LauncherSocket(const Launcher& l) {
    Socket s;
    s.seated={{},l.seat+l.shift+l.mouth,true};s.open={{},l.seat+l.shift+l.mouth+Vec3{0,0,l.entry},true};
    return s;
}
// Shutting it, the hand pulls the barrel back from where it pushed it open.
inline Rail LauncherRail(const Launcher& l,Vec3 support_palm) {
    Rail r;r.rest=support_palm+l.shift;r.axis=Normalized(l.shift*-1.f);r.travel=LauncherTravel(l);
    return r;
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
    float drop_age=-1;Pose drop;Vec3 drop_velocity; // the fired case, falling for a second
};
inline bool LauncherReady(const LauncherState& s) {return s.shell==LauncherShell::Live && !s.opened && s.open==0;}
struct LauncherHands {
    Pose gun,grip,drawn_grip; // the tracked gun, the left grip, and the grip as drawn within the arm's reach
    bool at_pouch=false;      // the left wrist at the hip pouch, where shells are taken
    bool closed=false,grab=false; // the left grip closed, and closing on this update
    bool free=false;          // the left hand holds and works nothing else
    // The bracing hand, and how much further apart the hands are than when it took hold, in metres: it pushes the
    // barrel by that much while the barrel is unlocked.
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
    Pose shell;           // a shell out of the gun, in the hand or falling, in tracking space; invalid when none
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
            if(s.shell==LauncherShell::Spent) {
                // Out of the back of the barrel, downwards.
                s.drop_age=0;s.drop=Attach(in.gun,{{},l.seat+l.shift+l.mouth,true});
                s.drop_velocity=Rotate(in.gun.rotation,{0,-.4f,.3f});
            }
            s.opened=true;s.open=1;s.shell=LauncherShell::None;out.let_go=true;out.push=0;out.sounds|=LauncherOpen;
            RequestHaptic(0,.35f,.04f);RequestHaptic(1,.25f,.04f);
            // The hand stays on the barrel it pushed: opened, it leaves it open; pulled back, it shuts it.
            if(in.closed) {
                auto rail=LauncherRail(l,in.support_palm);
                s.rail={true,false,ReadRail(rail,in.gun,in.grip.position).along,0};s.rail_along=std::min(in.support_along,0.f);
            }
        }
    }
    if(s.drop_age>=0) {
        s.drop_age+=in.dt;s.drop_velocity.y-=9.8f*in.dt;s.drop.position=s.drop.position+s.drop_velocity*in.dt;
        if(s.drop_age>1) s.drop_age=-1;
    }
    Pose item=Attach(in.grip,l.shell_from_hand);
    bool idle=!s.held && s.seating<0 && !s.rail.held;
    if(s.opened && idle && s.shell==LauncherShell::None && in.grab && in.free && in.at_pouch) {
        s.held=true;s.socket={};s.drop_age=-1;out.took=true; // one shell is drawn at a time
        RequestHaptic(0,.25f,.035f);
    }
    if(s.held) {
        if(TrackSocket(socket,s.socket,in.gun,item,in.dt)) RequestHaptic(0,.15f,.02f);
        out.shell=s.socket.captured ? SocketHeld(socket,s.socket,in.gun,item):Attach(in.drawn_grip,l.shell_from_hand);
        out.hand=true;out.guided=s.socket.captured;out.shape=HandShape::Shell;out.hand_pose=Detach(out.shell,l.shell_from_hand);
        // Lined up at the barrel's mouth, it slides onto its seat; let go anywhere else, it goes back.
        if(s.socket.captured) {s.held=false;s.seating=0;out.sounds|=LauncherLoad;}
        else if(!in.closed) {
            s.held=false;s.socket={};out.shell={};out.hand=out.guided=false;out.shape=HandShape::Relaxed;RequestHaptic(0,.1f,.03f);
        }
    }
    if(s.seating>=0) {
        s.seating=std::min(1.f,s.seating+in.dt/l.seating_seconds);
        out.shell=SocketPose(socket,in.gun,s.socket.depth+(1-s.socket.depth)*s.seating);
        out.hand=out.guided=true;out.shape=HandShape::Shell;out.hand_pose=Detach(out.shell,l.shell_from_hand);
        if(s.seating>=1) {
            s.seating=-1;s.socket={};s.shell=LauncherShell::Live;out.shell={};
            RequestHaptic(0,.45f,.045f);RequestHaptic(1,.3f,.045f);
        }
    }
    if(s.opened && !s.held && s.seating<0) {
        auto rail=LauncherRail(l,in.support_palm);
        Vec3 hand=Rotate(Conjugate(in.gun.rotation),in.grip.position-in.gun.position);
        if(!s.rail.held && in.grab && in.free && !out.took) {
            float front=in.support_palm.z+l.shift.z-l.reach;
            Vec3 line{in.support_palm.x,in.support_palm.y,std::clamp(hand.z,front,in.support_palm.z)};
            if((hand-line).Length()<l.capture) {
                s.rail={true,false,ReadRail(rail,in.gun,in.grip.position).along,0};out.took=true;
                s.rail_along=std::clamp(hand.z-(in.support_palm.z+l.shift.z),-l.reach,0.f);
                RequestHaptic(0,.2f,.025f);
            }
        }
        // Held for as long as the grip stays closed, wherever the hand drifts, as the bracing hand is: the barrel
        // follows only how far the hand has drawn back along the gun since it took hold.
        if(s.rail.held && !in.closed) s.rail={};
        if(s.rail.held) s.rail.pull=std::clamp((ReadRail(rail,in.gun,in.grip.position).along-s.rail.grab)/rail.travel,0.f,1.f);
        s.open=1-s.rail.pull;
        if(s.rail.held) {out.barrel=true;out.barrel_shift=s.rail_along+l.shift.z*s.open;}
        if(s.rail.held && s.rail.pull>=1) {
            s.opened=false;s.open=0;s.rail={};out.rehold=true;out.barrel=false;out.sounds|=LauncherClose;
            RequestHaptic(0,.4f,.04f);RequestHaptic(1,.3f,.04f);
        }
    }
    if(!out.shell.valid && s.drop_age>=0) out.shell=s.drop;
    return out;
}
} // namespace vr
