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
        p.muzzle={0,.04f,-.20f};p.magazine={0,-.07f,.015f};p.mechanism={0,.055f,-.035f};p.support_distance=.02f;p.pistol=true;
    }
    p.pistol_grasp.enabled=code=="PST";
    if(p.pistol_grasp.enabled) p.magazine={0,-.078f,.0135f};
    if(code.rfind("SH",0)==0 || code.rfind("RM",0)==0) {
        p.loader=Loader::Tube;p.muzzle={0,.04f,-.65f};p.magazine={0,-.035f,-.20f};p.mechanism={0,0,-.35f};p.support_distance=.35f;
    }
    p.spas_grasp.enabled=code=="SHG";
    if(p.spas_grasp.enabled) {
        p.magazine=p.spas_grasp.port.position;
        p.mechanism=SpasGripFromWrist(p.spas_grasp,p.spas_grasp.support_hand).position;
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
        case ReloadPhase::Seating:return "seating ammunition";
        case ReloadPhase::NeedsRack:return "operate slide / bolt";
    }
    return "";
}
WeaponFrame ReadWeapon() {std::lock_guard guard(weapon_lock);return published;}
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking& tracking,Ammunition& ammo) {
    static WeaponFrame frame;
    static std::string equipped_name;static uint64_t generation=0;
    static bool gripped=false,pressed=false,empty_reload=false,racking=false,pump_back=false;
    static Vec3 rack_start;
    static Vec3 support_axis;
    static double eject_start=0;static bool eject_sent=false,left_tracked=false;
    static double previous_time=0;
    float dt=float(std::clamp(tracking.display_seconds-previous_time,0.,.05));previous_time=tracking.display_seconds;
    bool fired=id==frame.id && name==equipped_name && ammo.loaded<frame.ammo.loaded;
    // Native pickups can replace the weapon in the same object. Address alone is not identity.
    if(id!=frame.id || name!=equipped_name) {
        equipped_name=name;frame={};frame.id=id;frame.generation=++generation;frame.profile=Profile(name);
        gripped=tracking.hands[0].squeeze>.65f;pressed=tracking.hands[1].primary;
        empty_reload=racking=pump_back=false;
        eject_start=tracking.display_seconds;eject_sent=pressed;left_tracked=tracking.hands[0].grip.valid;
    }
    auto finish=[&] {
        frame.magazine_in_hand=frame.phase==ReloadPhase::FreshMagazine || frame.phase==ReloadPhase::Seating;
        frame.can_fire=frame.phase==ReloadPhase::Ready;
        frame.two_handed=frame.two_handed && frame.can_fire;
        frame.slide_grabbed=racking;
        bool spas=frame.profile.spas_grasp.enabled;
        frame.left_shape=frame.magazine_in_hand ? (spas ? HandShape::Shell:HandShape::Magazine):
            racking ? (spas ? HandShape::Pump:HandShape::Slide):
            frame.two_handed ? (spas ? HandShape::Pump:HandShape::Support):HandShape::Relaxed;
        float target=frame.left_shape==HandShape::Relaxed ? 0.f:1.f;
        if(tracking.active && tracking.focused) frame.hand_closure+=(target-frame.hand_closure)*std::min(1.f,dt*20.f);
        frame.ammo=ammo;std::lock_guard guard(weapon_lock);published=frame;return frame;
    };
    frame.manual=id && frame.profile.loader!=Loader::Unsupported && ManualReloadEnabled();
    frame.can_fire=frame.phase==ReloadPhase::Ready;
    if(!id || !tracking.active || !tracking.focused || !tracking.hands[1].aim.valid ||
       (frame.profile.spas_grasp.enabled && !tracking.hands[1].grip.valid)) {
        if(frame.profile.spas_grasp.enabled) {frame.aim.valid=false;frame.two_handed=false;}
        gripped=tracking.hands[0].squeeze>.65f;pressed=tracking.hands[1].primary;
        eject_start=tracking.display_seconds;eject_sent=pressed;left_tracked=false;
        racking=pump_back=false;frame.mechanism_pull=0;return finish();
    }
    const auto& right=tracking.hands[1];const auto& left=tracking.hands[0];
    frame.aim=right.aim;
    if(right.grip.valid) frame.aim.position=right.grip.position;
    const auto& pistol=frame.profile.pistol_grasp;
    bool articulated=pistol.enabled && frame.manual;
    const auto& spas=frame.profile.spas_grasp;
    bool spas_hand=spas.enabled && frame.manual;
    if(spas.enabled) frame.aim=SpasGunFromGrip(spas,right.grip,right.aim);
    frame.magazine_guided=false;
    if(left.grip.valid) {
        frame.left_hand=articulated ? PistolReach(pistol,tracking.head,left.grip):
            spas.enabled ? TrackedHandReach(tracking.head,SpasWristFromGrip(spas,left.grip)):left.grip;
        frame.magazine=articulated ? PistolMagazine(pistol,frame.left_hand):
            spas_hand ? SpasShell(spas,frame.left_hand):left.grip;
    }
    // Reacquiring a held controller is not a new grip/release gesture.
    bool suppress_edges=!left_tracked || !left.grip.valid;left_tracked=left.grip.valid;
    bool grip=left.squeeze>(gripped ? .35f:.65f),grab=grip && !gripped && !suppress_edges,
        release=!grip && gripped && !suppress_edges;
    if(right.primary && !pressed) {eject_start=tracking.display_seconds;eject_sent=false;}
    if(!right.primary) eject_sent=false;
    bool eject=right.primary && !eject_sent && tracking.display_seconds-eject_start>=.35;
    if(eject) eject_sent=true;
    pressed=right.primary;gripped=grip;
    static bool manual_pump=[] {auto* value=std::getenv("BLACK_VR_MANUAL_PUMP");return value && std::string(value)=="1";}();
    frame.manual_pump=manual_pump;
    bool pump=frame.profile.loader==Loader::Tube && (manual_pump || spas_hand);
    if(manual_pump && frame.profile.loader==Loader::Tube && frame.manual && fired && ammo.loaded>0 && frame.phase==ReloadPhase::Ready) {
        frame.phase=ReloadPhase::NeedsRack;racking=pump_back=false;
    }
    bool supported=frame.two_handed;
    Vec3 relative=Rotate(Conjugate(right.aim.rotation),left.grip.position-frame.aim.position);
    if(spas.enabled) {
        // Steer around the rear palm, then measure retention against the posed
        // fore-end palm. Turning cannot move the rear hand off its controller.
        auto candidate=frame.aim;
        auto span=left.grip.position-right.grip.position;
        if(supported && left.grip.valid && span.Length()>.10f) {
            candidate.rotation=Multiply(FromTo(Rotate(right.aim.rotation,support_axis),span),right.aim.rotation);
            candidate=SpasGunFromGrip(spas,right.grip,candidate);
        }
        float distance=(left.grip.position-SpasPumpGrip(spas,candidate).position).Length();
        frame.two_handed=left.grip.valid && grip && frame.phase==ReloadPhase::Ready &&
            distance<(supported ? spas.support_retention:spas.support_capture);
        if(frame.two_handed) {
            if(!supported) {
                support_axis=Rotate(Conjugate(right.aim.rotation),Unit(span));RequestHaptic(0,.2f,.025f);
            }
            frame.aim=candidate;frame.left_hand=SpasPumpHand(spas,frame.aim);
        }
    } else {
        Vec3 support{frame.profile.pistol ? -.04f:0.f,-.025f,-frame.profile.support_distance};
        float support_range=(relative-support).Length();
        frame.two_handed=left.grip.valid && grip && frame.phase==ReloadPhase::Ready &&
            support_range<(supported ? .48f:.25f);
        if(frame.two_handed && !frame.profile.pistol && relative.Length()>.10f) {
            // Keep the existing aim when the support hand attaches; subsequent hand movement steers the gun.
            if(!supported) {support_axis=Unit(relative);RequestHaptic(0,.2f,.025f);}
            auto from=Rotate(right.aim.rotation,support_axis);
            frame.aim.rotation=Multiply(FromTo(from,left.grip.position-frame.aim.position),right.aim.rotation);
        }
    }
    if(!left.grip.valid) {racking=pump_back=false;frame.mechanism_pull=0;return finish();}
    if(!frame.manual || ammo.capacity<1 || ammo.capacity>500) return finish();
    if(spas.enabled) relative=Rotate(Conjugate(frame.aim.rotation),left.grip.position-frame.aim.position);
    float well=(relative-frame.profile.magazine).Length();
    float slide=(relative-frame.profile.mechanism).Length();
    if(frame.phase==ReloadPhase::Ready && frame.profile.loader==Loader::Magazine && eject) {
        if(ammo.reserve+ammo.loaded<=65535) {
            empty_reload=ammo.loaded==0;
            ammo.reserve+=ammo.loaded;ammo.loaded=0; // retained rounds return to the pouch, once
            frame.phase=ReloadPhase::Removed;
            RequestHaptic(0,.35f,.04f);RequestHaptic(1,.25f,.04f);
        }
    }
    Vec3 pouch=tracking.head.position+Rotate({0,std::sin(Yaw(tracking.head.rotation)*.5f),0,std::cos(Yaw(tracking.head.rotation)*.5f)},{-.24f,-.53f,.10f});
    bool at_pouch=(left.grip.position-pouch).Length()<.28f;
    bool can_take=frame.phase==ReloadPhase::Removed ||
        ((frame.phase==ReloadPhase::Ready || (spas_hand && frame.phase==ReloadPhase::NeedsRack && !racking)) &&
         frame.profile.loader!=Loader::Magazine && ammo.loaded<ammo.capacity);
    if(can_take && grab && at_pouch && ammo.reserve>0) {
        if(frame.profile.loader!=Loader::Magazine) empty_reload=ammo.loaded==0 || (spas_hand && frame.phase==ReloadPhase::NeedsRack);
        frame.phase=ReloadPhase::FreshMagazine;
        RequestHaptic(0,.25f,.035f);
    }
    auto approach=articulated ? PistolApproach(pistol,frame.aim,frame.profile.magazine,frame.magazine):MagazineApproach{};
    auto shell_approach=spas_hand ? SpasApproach(spas,frame.aim,frame.magazine):ShellApproach{};
    if(articulated && frame.phase==ReloadPhase::FreshMagazine && approach.aligned) {
        frame.magazine_guided=true;
        frame.magazine=BlendPose(frame.magazine,PistolSeat(pistol,frame.aim,frame.profile.magazine,.025f),approach.guidance);
        frame.left_hand=PistolHand(pistol,frame.magazine);
    }
    if(spas_hand && frame.phase==ReloadPhase::FreshMagazine && shell_approach.aligned) {
        frame.magazine_guided=true;
        frame.magazine=BlendPose(frame.magazine,SpasLoadPose(spas,frame.aim,-.015f),shell_approach.guidance);
        frame.left_hand=SpasHand(spas,frame.magazine);
    }
    if(frame.phase==ReloadPhase::FreshMagazine && (release || (suppress_edges && !grip))) {
        if((articulated ? !approach.aligned:spas_hand ? !shell_approach.aligned:well>=.13f) || suppress_edges) {
            // Dropped ammunition was never deducted from reserve.
            frame.phase=frame.profile.loader==Loader::Magazine ? ReloadPhase::Removed:
                spas_hand && empty_reload ? ReloadPhase::NeedsRack:ReloadPhase::Ready;
        } else if(articulated || spas_hand) {
            frame.phase=ReloadPhase::Seating;frame.seating=0;
        } else {
            int count=std::min(ammo.reserve,frame.profile.loader==Loader::Magazine ? ammo.capacity-ammo.loaded : 1);
            ammo.loaded+=count;ammo.reserve-=count;
            frame.phase=empty_reload ? ReloadPhase::NeedsRack : ReloadPhase::Ready;
            RequestHaptic(0,.45f,.045f);RequestHaptic(1,.3f,.045f);
        }
    }
    if(frame.phase==ReloadPhase::Seating) {
        // Follow the moving gun during seating. Commit ammunition only at the end,
        // and advance with active frame time so pause/tracking loss cannot skip it.
        frame.seating=std::min(1.f,frame.seating+dt/(spas_hand ? spas.seating_seconds:pistol.seating_seconds));
        frame.magazine=spas_hand ? SpasLoadPose(spas,frame.aim,-.015f+.065f*frame.seating):
            BlendPose(PistolSeat(pistol,frame.aim,frame.profile.magazine,.025f),PistolInserted(pistol,frame.aim),frame.seating);
        frame.left_hand=spas_hand ? SpasHand(spas,frame.magazine):PistolHand(pistol,frame.magazine);
        frame.magazine_guided=true;
        if(frame.seating>=1) {
            int count=std::min(ammo.reserve,spas_hand ? std::min(1,ammo.capacity-ammo.loaded):ammo.capacity-ammo.loaded);
            ammo.loaded+=count;ammo.reserve-=count;
            frame.phase=empty_reload ? ReloadPhase::NeedsRack:ReloadPhase::Ready;
            RequestHaptic(0,.45f,.045f);RequestHaptic(1,.3f,.045f);
        }
    }
    if(frame.phase==ReloadPhase::NeedsRack) {
        if(!racking && (grab || (pump && grip)) && slide<(spas_hand ? spas.support_capture:.16f)) {racking=true;rack_start=relative;}
        if(racking && grip) frame.mechanism_pull=std::clamp((relative.z-(pump && !spas_hand ? frame.profile.mechanism.z:rack_start.z))/.08f,0.f,1.f);
        if(spas_hand && racking &&
           (left.grip.position-SpasPumpGrip(spas,frame.aim,frame.mechanism_pull).position).Length()>spas.support_retention) {
            racking=pump_back=false;frame.mechanism_pull=0;
        }
        if(pump && frame.mechanism_pull>=1) pump_back=true;
        bool complete=pump ? pump_back && frame.mechanism_pull<.2f : frame.mechanism_pull>=1;
        if(racking && complete) {
            frame.phase=ReloadPhase::Ready;racking=false;frame.mechanism_pull=0;
            pump_back=false;
            if(spas_hand) empty_reload=false;
            RequestHaptic(0,.4f,.04f);RequestHaptic(1,.3f,.04f);
        }
        if(release) {racking=pump_back=false;frame.mechanism_pull=0;}
        if(articulated && racking) {
            // Palm down over the slide, with fingers and thumb on opposite sides.
            Pose slide_pose=Attach(frame.aim,{{0,0,-.70710678f,.70710678f},
                frame.profile.mechanism+Vec3{0,0,.08f*frame.mechanism_pull},true});
            frame.left_hand=Detach(slide_pose,pistol.magazine_from_hand);
        }
        if(spas_hand && racking) frame.left_hand=SpasPumpHand(spas,frame.aim,frame.mechanism_pull);
    }
    return finish();
}
} // namespace vr
