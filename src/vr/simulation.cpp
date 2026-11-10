#include "vr/types.h"
#include "core/log.h"
#include <toml++/toml.hpp>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>

namespace vr {
namespace {
// A hand turning to its new rotation over `seconds`, sampled each frame, so a script can make a quick turn (a flick)
// that the 10 Hz file alone would only show as a jump
struct Turning {Quat from,to;std::chrono::steady_clock::time_point start;float seconds=0;};
// And moving to its new position over `seconds`, at an even speed, for a quick move such as a punch
struct Moving {Vec3 from,to;std::chrono::steady_clock::time_point start;float seconds=0;};
Quat Between(Quat a,Quat b,float t) {
    float dot=a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;
    if(dot<0) {b={-b.x,-b.y,-b.z,-b.w};dot=-dot;}
    float angle=std::acos(std::min(dot,1.f)),s=std::sin(angle);
    float ka=s<1e-5f ? 1-t:std::sin((1-t)*angle)/s,kb=s<1e-5f ? t:std::sin(t*angle)/s;
    return {a.x*ka+b.x*kb,a.y*ka+b.y*kb,a.z*ka+b.z*kb,a.w*ka+b.w*kb};
}
}
// The same snapshots consumed by gameplay and interaction code, driven from a small local TOML file.
void SimulateTracking() {
    static Tracking tracking=[] {
        Tracking t;t.active=t.focused=true;
        t.head={{},{0,1.65f,0},true};
        t.hands[0].grip=t.hands[0].aim={{},{-.25f,1.30f,-.4f},true};
        t.hands[1].grip=t.hands[1].aim={{},{ .25f,1.30f,-.4f},true};return t;
    }();
    static const char* file=std::getenv("BLACK_VR_POSES");
    static auto next=std::chrono::steady_clock::time_point{};
    static std::filesystem::file_time_type modified{};
    static Turning turning[2];static Moving moving[2];
    auto now=std::chrono::steady_clock::now();
    if(file && *file && now>=next) {
        next=now+std::chrono::milliseconds(100);
        std::error_code error;auto stamp=std::filesystem::last_write_time(file,error);
        if(!error && stamp!=modified) {
            modified=stamp;
            try {
                auto table=toml::parse_file(file);
                tracking.preview_stereo=table["preview"]["stereo"].value_or(true);
                auto pose=[&](const char* name,Pose& p) {
                    auto t=table[name];if(!t.is_table()) return;
                    if(auto* a=t["position"].as_array();a && a->size()==3)
                        p.position={(*a)[0].value_or(p.position.x),(*a)[1].value_or(p.position.y),(*a)[2].value_or(p.position.z)};
                    constexpr float half=0.00872664626f;
                    float y=t["yaw"].value_or(0.f)*half,x=t["pitch"].value_or(0.f)*half,z=t["roll"].value_or(0.f)*half;
                    p.rotation=Multiply(Multiply({0,std::sin(y),0,std::cos(y)},
                                                {std::sin(x),0,0,std::cos(x)}),{0,0,std::sin(z),std::cos(z)});
                    // A quaternion [x,y,z,w] replaces yaw/pitch/roll.
                    if(auto* q=t["rotation"].as_array();q && q->size()==4)
                        p.rotation={(*q)[0].value_or(0.f),(*q)[1].value_or(0.f),(*q)[2].value_or(0.f),(*q)[3].value_or(1.f)};
                    p.valid=t["valid"].value_or(true);
                };
                pose("head",tracking.head);
                for(int i=0;i<2;i++) {
                    const char* name=i ? "right" : "left";auto t=table[name];auto& hand=tracking.hands[i];
                    Quat was=hand.grip.rotation;Vec3 was_at=hand.grip.position;
                    pose(name,hand.grip);hand.aim=hand.grip;
                    // turn_seconds eases the hand to its new rotation from where it is
                    turning[i]={was,hand.grip.rotation,now,t["turn_seconds"].value_or(0.f)};
                    // move_seconds eases it to its new position from where it is
                    moving[i]={was_at,hand.grip.position,now,t["move_seconds"].value_or(0.f)};
                    hand.squeeze=t["grip"].value_or(0.f);hand.trigger=t["trigger"].value_or(0.f);
                    hand.primary=t["primary"].value_or(false);hand.secondary=t["secondary"].value_or(false);
                    hand.menu=t["menu"].value_or(false);hand.stick_click=t["stick_click"].value_or(false);
                    hand.stick_x=t["stick_x"].value_or(0.f);hand.stick_y=t["stick_y"].value_or(0.f);
                }
                LOGR("VR preview: pose input updated");
            } catch(const std::exception& error) {LOGR("VR preview pose file: %s",error.what());}
        }
    }
    for(int i=0;i<2;i++) if(turning[i].seconds>0) {
        float t=std::min(1.f,std::chrono::duration<float>(now-turning[i].start).count()/turning[i].seconds);
        tracking.hands[i].grip.rotation=tracking.hands[i].aim.rotation=Between(turning[i].from,turning[i].to,t);
        if(t>=1) turning[i].seconds=0;
    }
    for(int i=0;i<2;i++) if(moving[i].seconds>0) {
        float t=std::min(1.f,std::chrono::duration<float>(now-moving[i].start).count()/moving[i].seconds);
        tracking.hands[i].grip.position=tracking.hands[i].aim.position=moving[i].from+(moving[i].to-moving[i].from)*t;
        if(t>=1) moving[i].seconds=0;
    }
    tracking.serial++;tracking.display_seconds=std::chrono::duration<double>(now.time_since_epoch()).count();
    tracking.eye_height=tracking.head.valid ? tracking.head.position.y:-1.f; // preview positions stand on the floor
    PublishTracking(tracking);
}
}
