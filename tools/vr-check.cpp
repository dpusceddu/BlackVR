#include "vr/stereo.h"
#include "vr/rig.h"
#include "vr/game_input.h"
#include "core/input.h"
#include "core/log.h"
#include "vr/weapons.h"
#include <cstdio>
#include <cstdlib>

// The input regression uses the actual pad mapper without a window or a guest process.
namespace input {void OnChar(unsigned) {}}
namespace logx {void Write(Level,const char*,...) {}}

static void Require(bool condition,const char* message) {
    if(!condition) {std::fprintf(stderr,"VR check failed: %s\n",message);std::exit(1);}
}
int main() {
    setenv("BLACK_VR_MANUAL_PUMP","1",1);
    vr::Matrix p;p.m={1.3f,0,0,0,0,1.7f,0,0,0,0,1.001f,1,0,0,-.08008f,0};
    vr::Matrix inverse;Require(vr::Inverse(p,inverse),"projection is invertible");
    auto identity=vr::Product(p,inverse);
    for(int i=0;i<16;i++) Require(std::fabs(identity.m[i]-(i%5==0?1.f:0.f))<1e-5f,"projection round trip");
    vr::Pose head;head.valid=true;vr::Eye left,right;
    left.pose.position.x=-.032f;right.pose.position.x=.032f;
    auto l=vr::Product(p,vr::EyeClip(p.m,head,left)),r=vr::Product(p,vr::EyeClip(p.m,head,right));
    Require(l.m[12]>0 && r.m[12]<0 && std::fabs(l.m[12]+r.m[12])<1e-5f,"opposite eye disparity");

    vr::Tracking tracking;tracking.active=tracking.focused=true;
    tracking.head={{},{0,1.65f,0},true};
    tracking.hands[1].aim=tracking.hands[1].grip={{},{.25f,1.3f,-.4f},true};
    auto& hand=tracking.hands[0];hand.grip={{},{-.25f,1.3f,-.4f},true};
    vr::Ammunition ammo{12,30,15};auto profile=vr::Profile("BG1_PST");
    auto step=[&] {tracking.display_seconds+=.4;auto frame=vr::UpdateWeapon(1,"BG1_PST",tracking,ammo);Require(ammo.loaded+ammo.reserve==42,"conserve ammunition through reload");return frame;};
    step();tracking.hands[1].primary=true;
    Require(step().phase==vr::ReloadPhase::Ready && ammo.loaded==12,"tapping A does not eject a magazine");
    vr::PublishTracking(tracking);vr::LatchGameTracking();vr::SetGameplay(true,1);input::Pad pad;
    Require(vr::ApplyPad(0,pad) && pad.analog[0]==255,"A reaches native tutorial notices during manual gameplay");
    Require(step().phase==vr::ReloadPhase::Removed && ammo.loaded==0 && ammo.reserve==42,"eject returns retained rounds exactly once");
    step();tracking.hands[1].primary=false;step();
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;
    Require(step().phase==vr::ReloadPhase::FreshMagazine,"retrieve magazine from pouch");
    hand.grip.position=tracking.hands[1].grip.position+profile.magazine;hand.squeeze=0;
    Require(step().can_fire && ammo.loaded==15 && ammo.reserve==27,"tactical insertion commits once");
    ammo={0,42,15};tracking.hands[1].primary=true;step();step();tracking.hands[1].primary=false;step();
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;step();
    hand.grip.position=tracking.hands[1].grip.position+profile.magazine;hand.squeeze=0;
    Require(step().phase==vr::ReloadPhase::NeedsRack,"empty reload requires chamber operation");
    hand.grip.position=tracking.hands[1].grip.position+profile.mechanism;hand.squeeze=1;step();
    hand.grip.position.z+=.09f;
    Require(step().can_fire,"slide pull makes weapon ready");
    tracking.hands[1].primary=true;step();step();
    auto switched=vr::UpdateWeapon(2,"BG1_AK1",tracking,ammo);
    Require(switched.phase==vr::ReloadPhase::Ready && ammo.loaded+ammo.reserve==42,"interrupted reload survives weapon switch without hidden rounds");
    float yaw=0,pitch=0;
    tracking.head.rotation={std::sin(.2617994f),0,0,std::cos(.2617994f)};vr::PublishTracking(tracking);vr::LatchGameTracking();
    Require(vr::HeadLook(yaw,pitch,0) && std::fabs(pitch+30)<.001f,"initial head pitch follows gravity");
    tracking.head.rotation={std::sin(.6981317f),0,0,std::cos(.6981317f)};vr::PublishTracking(tracking);vr::LatchGameTracking();
    Require(vr::HeadLook(yaw,pitch,-30) && std::fabs(pitch+40)<.001f,"game pitch clamp leaves residual rotation to the eyes");
    tracking.head.rotation={};tracking.hands[1].primary=false;hand.squeeze=0;
    vr::Ammunition shells{6,24,6};auto shotgun=vr::Profile("BG1_SHG");
    auto cycle=[&] {return vr::UpdateWeapon(3,"BG1_SHG",tracking,shells);};
    cycle();shells.loaded--;
    Require(!cycle().can_fire,"manual pump blocks a second shot");
    hand.grip.position=tracking.hands[1].grip.position+shotgun.mechanism;hand.squeeze=1;cycle();
    hand.grip.position.z+=.09f;
    Require(!cycle().can_fire,"pump needs its forward stroke too");
    hand.grip.position.z-=.09f;
    Require(cycle().can_fire && shells.loaded==5 && shells.reserve==24,"full pump cycle preserves ammunition");
    auto old_generation=vr::ReadWeapon().generation;
    vr::Ammunition rifle{60,120,60};auto replaced=vr::UpdateWeapon(3,"BG1_AK1",tracking,rifle);
    Require(replaced.profile.loader==vr::Loader::Magazine && replaced.phase==vr::ReloadPhase::Ready &&
        replaced.generation!=old_generation,"pickup replaces the profile even when the guest reuses the weapon address");
    vr::Ammunition interrupted{12,30,15};tracking.hands[1].primary=false;hand.squeeze=0;
    auto resume=[&] {tracking.display_seconds+=.4;return vr::UpdateWeapon(4,"BG1_PST",tracking,interrupted);};
    resume();tracking.hands[1].primary=true;resume();resume();tracking.hands[1].primary=false;resume();
    hand.grip.valid=false;resume();hand.grip.valid=true;hand.squeeze=1;hand.grip.position={-.24f,1.12f,.10f};
    Require(resume().phase==vr::ReloadPhase::Removed,"tracking recovery does not invent a grip gesture");
    hand.squeeze=0;resume();hand.squeeze=1;
    Require(resume().phase==vr::ReloadPhase::FreshMagazine && interrupted.loaded+interrupted.reserve==42,"a fresh grip resumes an interrupted reload");
    std::array<float,16> native=vr::Matrix::Identity().m;native[3]=.4f;native[15]=.95f;
    auto original=native;vr::RigPatch patch;auto changed=vr::Matrix::Identity();changed.m[12]=.3f;
    patch.Apply(native.data(),changed);changed.m[12]=.6f;patch.Apply(native.data(),changed);
    Require(native[12]==.3f && native[3]==.4f && native[15]==.95f,"aliased palettes are patched once and preserve W data");
    patch.Restore();Require(native==original,"bone palettes restore exactly after drawing");
    for(int i=0;i<1000;i++) {
        vr::Vec3 target{std::sin(i*.07f),std::cos(i*.09f)*.7f,std::sin(i*.11f)*.8f};
        auto arm=vr::SolveArm({0,0,0},target,{-.4f,-.3f,.1f},.27f,.25f);
        Require(std::fabs((arm.elbow-arm.shoulder).Length()-.27f)<.0001f &&
            std::fabs((arm.wrist-arm.elbow).Length()-.25f)<.0001f,"arm reach sweep preserves bone lengths");
    }
    tracking.hands[1].primary=false;tracking.head.rotation={};hand.grip.valid=true;hand.squeeze=0;
    vr::Ammunition braced{12,30,15};auto brace=[&] {tracking.display_seconds+=.4;return vr::UpdateWeapon(5,"BG1_PST",tracking,braced);};
    brace();hand.grip.position=tracking.hands[1].grip.position+profile.magazine;hand.squeeze=1;
    auto supported=brace();
    Require(supported.two_handed && supported.can_fire && braced.loaded==12 &&
        vr::PresentAmmo(supported)==vr::AmmoPresentation::Inserted,"pistol support at the magazine well never ejects ammunition");
    Require(std::fabs(supported.aim.rotation.w-1)<.0001f,"pistol support preserves the shooting hand's aim");
    hand.squeeze=0;brace();hand.squeeze=1;Require(brace().ammo.loaded==12,"regripping a pistol is safe");
    tracking.hands[1].primary=true;brace();supported=brace();
    Require(braced.loaded==0 && vr::PresentAmmo(supported)==vr::AmmoPresentation::Hidden,"only the eject button removes the pistol magazine");
    tracking.hands[1].primary=false;hand.squeeze=0;brace();hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;
    Require(vr::PresentAmmo(brace())==vr::AmmoPresentation::Held,"retrieved pistol magazine is visible in the hand");
    hand.grip.position={-.5f,1.4f,-.6f};hand.squeeze=0;
    Require(vr::PresentAmmo(brace())==vr::AmmoPresentation::Hidden && braced.reserve==42,"dropping a fresh magazine hides it without spending rounds");
    vr::Ammunition tube{5,24,6};hand.squeeze=0;auto load=[&] {return vr::UpdateWeapon(6,"BG1_SHG",tracking,tube);};
    Require(vr::PresentAmmo(load())==vr::AmmoPresentation::Hidden,"a ready shotgun has no floating reload shell");
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;
    Require(vr::PresentAmmo(load())==vr::AmmoPresentation::Held,"a shell appears only after retrieval from the pouch");
    hand.grip.position=tracking.hands[1].grip.position+shotgun.magazine;hand.squeeze=0;
    Require(vr::PresentAmmo(load())==vr::AmmoPresentation::Hidden && tube.loaded==6 && tube.reserve==23,"inserted shell disappears and transfers exactly one round");
    hand.grip.position=tracking.hands[1].grip.position+vr::Vec3{.04f,-.025f,-.35f};hand.squeeze=1;
    auto foregrip=load();
    Require(foregrip.two_handed && std::fabs(foregrip.aim.rotation.w-1)<.0001f,"shotgun support attaches without snapping the aim");
    hand.grip.position.x+=.2f;Require(load().two_handed,"support stays latched across ordinary hand drift");
    hand.squeeze=0;Require(!load().two_handed,"releasing grip detaches the support hand");
    vr::WeaponFrame aimed;aimed.aim=tracking.hands[1].aim;aimed.profile=profile;
    auto straight=vr::AimPoint(aimed);aimed.aim.rotation={0,std::sin(.2f),0,std::cos(.2f)};
    Require(vr::AimPoint(aimed).x<straight.x-4.f,"reticle ray follows controller aim independently of the head");
    vr::Pose marker{{},{0,1.65f,-12},true};left.pose={{},{-.032f,1.65f,0},true};right.pose={{},{.032f,1.65f,0},true};
    auto ml=vr::ObjectClip(marker,left),mr=vr::ObjectClip(marker,right);
    Require(ml.m[15]>0 && ml.m[12]/ml.m[15]>0 && mr.m[12]/mr.m[15]<0,"weapon reticle has correct stereo depth");
    marker.position.x=2;ml=vr::ObjectClip(marker,left);mr=vr::ObjectClip(marker,right);
    Require(ml.m[12]/ml.m[15]>.1f && mr.m[12]/mr.m[15]>.1f,"weapon reticle moves off the center of both eyes");
    std::puts("VR: stereo, weapon reticle, support grips, ammunition visibility, reloads and rig restoration passed");
}
