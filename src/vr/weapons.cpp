#include "vr/weapons.h"
#include <algorithm>
#include <cstdlib>
#include <mutex>

namespace vr {
namespace {
std::mutex weapon_lock;
WeaponFrame published;
Vec3 Unit(Vec3 v) {float length=v.Length();return length>.00001f ? v*(1/length) : Vec3{0,0,-1};}
Quat FromTo(Vec3 a,Vec3 b) {
    a=Unit(a);b=Unit(b);float dot=a.x*b.x+a.y*b.y+a.z*b.z;
    if(dot<-.9999f) return {0,1,0,0};
    Quat q{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x,1+dot};
    float n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return {q.x/n,q.y/n,q.z/n,q.w/n};
}
}
bool ManualReloadEnabled() {
    static bool enabled=[] {auto* v=std::getenv("BLACK_VR_MANUAL_RELOAD");return !v || std::string(v)!="0";}();
    return enabled;
}
WeaponProfile Profile(const std::string& name) {
    WeaponProfile p;
    if(name.rfind("BG1_",0)!=0) return p;
    p.loader=Loader::Magazine;
    auto code=name.substr(4);
    if(code=="PST" || code=="PS5" || code.rfind("GK",0)==0 || code.rfind("MC",0)==0) {
        p.muzzle={0,.04f,-.20f};p.magazine={0,-.07f,.015f};p.mechanism={0,.055f,-.035f};p.support_distance=.11f;
    }
    if(code.rfind("SH",0)==0 || code.rfind("RM",0)==0) {
        p.loader=Loader::Tube;p.muzzle={0,.04f,-.65f};p.magazine={0,-.035f,-.20f};p.mechanism={0,0,-.35f};
    }
    if(code=="RPG" || code=="GRL") {
        p.loader=Loader::Single;p.muzzle={0,.04f,-.65f};p.magazine={0,.04f,-.50f};p.mechanism={0,.04f,-.30f};
    }
    return p;
}
const char* PhaseName(ReloadPhase phase) {
    switch(phase) {
        case ReloadPhase::Ready:return "ready";
        case ReloadPhase::Removed:return "take ammunition from left hip";
        case ReloadPhase::FreshMagazine:return "insert ammunition";
        case ReloadPhase::NeedsRack:return "operate slide / bolt";
    }
    return "";
}
WeaponFrame ReadWeapon() {std::lock_guard guard(weapon_lock);return published;}
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking& tracking,Ammunition& ammo) {
    static WeaponFrame frame;
    static bool gripped=false,pressed=false,holding_old=false,empty_reload=false,racking=false,pump_back=false;
    static Vec3 rack_start;
    bool fired=id==frame.id && ammo.loaded<frame.ammo.loaded;
    if(id!=frame.id) {
        frame={};frame.id=id;frame.profile=Profile(name);
        gripped=tracking.hands[0].squeeze>.65f;pressed=tracking.hands[1].primary;
        holding_old=empty_reload=racking=pump_back=false;
    }
    auto finish=[&] {frame.ammo=ammo;std::lock_guard guard(weapon_lock);published=frame;return frame;};
    frame.manual=id && frame.profile.loader!=Loader::Unsupported && ManualReloadEnabled();
    frame.can_fire=frame.phase==ReloadPhase::Ready;
    if(!id || !tracking.active || !tracking.focused || !tracking.hands[1].aim.valid) return finish();
    const auto& right=tracking.hands[1];const auto& left=tracking.hands[0];
    frame.aim=right.aim;
    bool grip=left.squeeze>.65f,grab=grip && !gripped,release=!grip && gripped;
    bool eject=right.primary && !pressed;
    pressed=right.primary;gripped=grip;
    Vec3 relative=Rotate(Conjugate(right.aim.rotation),left.grip.position-right.grip.position);
    float well=(relative-frame.profile.magazine).Length();
    float slide=(relative-frame.profile.mechanism).Length();
    static bool manual_pump=[] {auto* value=std::getenv("BLACK_VR_MANUAL_PUMP");return value && std::string(value)=="1";}();
    bool pump=manual_pump && frame.profile.loader==Loader::Tube;
    if(pump && frame.manual && fired && ammo.loaded>0 && frame.phase==ReloadPhase::Ready) {
        frame.phase=ReloadPhase::NeedsRack;racking=pump_back=false;
    }
    frame.two_handed=left.grip.valid && grip && frame.phase==ReloadPhase::Ready && relative.z<-.08f && well>.12f && relative.Length()<.65f;
    if(frame.two_handed) {
        Vec3 direction=left.grip.position-right.grip.position;
        if(direction.Length()>.10f) {
            auto forward=Rotate(frame.aim.rotation,{0,0,-1});
            frame.aim.rotation=Multiply(FromTo(forward,direction),frame.aim.rotation);
        }
    }
    if(!frame.manual || !left.grip.valid || ammo.capacity<1 || ammo.capacity>500) return finish();
    if(frame.phase==ReloadPhase::Ready && frame.profile.loader==Loader::Magazine && (eject || (grab && well<.14f))) {
        if(ammo.reserve+ammo.loaded<=65535) {
            empty_reload=ammo.loaded==0;
            ammo.reserve+=ammo.loaded;ammo.loaded=0; // retained rounds return to the pouch, once
            frame.phase=ReloadPhase::Removed;holding_old=grab;
            RequestHaptic(0,.35f,.04f);RequestHaptic(1,.25f,.04f);
        }
    }
    if(release) holding_old=false;
    Vec3 pouch=tracking.head.position+Rotate({0,std::sin(Yaw(tracking.head.rotation)*.5f),0,std::cos(Yaw(tracking.head.rotation)*.5f)},{-.24f,-.53f,.10f});
    bool at_pouch=(left.grip.position-pouch).Length()<.28f;
    bool can_take=frame.phase==ReloadPhase::Removed || (frame.phase==ReloadPhase::Ready && frame.profile.loader!=Loader::Magazine && ammo.loaded<ammo.capacity);
    if(can_take && grab && at_pouch && ammo.reserve>0 && !holding_old) {
        if(frame.profile.loader!=Loader::Magazine) empty_reload=ammo.loaded==0;
        frame.phase=ReloadPhase::FreshMagazine;
        RequestHaptic(0,.25f,.035f);
    }
    if(frame.phase==ReloadPhase::FreshMagazine && well<.13f && release) {
        int count=std::min(ammo.reserve,frame.profile.loader==Loader::Magazine ? ammo.capacity-ammo.loaded : 1);
        ammo.loaded+=count;ammo.reserve-=count;
        frame.phase=empty_reload ? ReloadPhase::NeedsRack : ReloadPhase::Ready;
        RequestHaptic(0,.45f,.045f);RequestHaptic(1,.3f,.045f);
    }
    if(frame.phase==ReloadPhase::NeedsRack) {
        if(!racking && (grab || (pump && grip)) && slide<.16f) {racking=true;rack_start=relative;}
        if(racking && grip) frame.mechanism_pull=std::clamp((relative.z-(pump ? frame.profile.mechanism.z:rack_start.z))/.08f,0.f,1.f);
        if(pump && frame.mechanism_pull>=1) pump_back=true;
        bool complete=pump ? pump_back && frame.mechanism_pull<.2f : frame.mechanism_pull>=1;
        if(racking && complete) {
            frame.phase=ReloadPhase::Ready;racking=false;frame.mechanism_pull=0;
            pump_back=false;
            RequestHaptic(0,.4f,.04f);RequestHaptic(1,.3f,.04f);
        }
        if(release) {racking=pump_back=false;frame.mechanism_pull=0;}
    }
    frame.magazine_in_hand=holding_old || frame.phase==ReloadPhase::FreshMagazine;
    frame.magazine=left.grip;
    frame.can_fire=frame.phase==ReloadPhase::Ready;
    return finish();
}
} // namespace vr
