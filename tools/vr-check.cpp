#include "vr/stereo.h"
#include "vr/weapons.h"
#include <cstdio>
#include <cstdlib>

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
    auto step=[&] {auto frame=vr::UpdateWeapon(1,"BG1_PST",tracking,ammo);Require(ammo.loaded+ammo.reserve==42,"conserve ammunition through reload");return frame;};
    step();tracking.hands[1].primary=true;
    Require(step().phase==vr::ReloadPhase::Removed && ammo.loaded==0 && ammo.reserve==42,"eject returns retained rounds exactly once");
    step();tracking.hands[1].primary=false;step();
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;
    Require(step().phase==vr::ReloadPhase::FreshMagazine,"retrieve magazine from pouch");
    hand.grip.position=tracking.hands[1].grip.position+profile.magazine;hand.squeeze=0;
    Require(step().can_fire && ammo.loaded==15 && ammo.reserve==27,"tactical insertion commits once");
    ammo={0,42,15};tracking.hands[1].primary=true;step();tracking.hands[1].primary=false;step();
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;step();
    hand.grip.position=tracking.hands[1].grip.position+profile.magazine;hand.squeeze=0;
    Require(step().phase==vr::ReloadPhase::NeedsRack,"empty reload requires chamber operation");
    hand.grip.position=tracking.hands[1].grip.position+profile.mechanism;hand.squeeze=1;step();
    hand.grip.position.z+=.09f;
    Require(step().can_fire,"slide pull makes weapon ready");
    tracking.hands[1].primary=true;step();
    auto switched=vr::UpdateWeapon(2,"BG1_AK1",tracking,ammo);
    Require(switched.phase==vr::ReloadPhase::Ready && ammo.loaded+ammo.reserve==42,"interrupted reload survives weapon switch without hidden rounds");
    float yaw=0,pitch=0;
    tracking.head.rotation={std::sin(.2617994f),0,0,std::cos(.2617994f)};vr::PublishTracking(tracking);
    Require(vr::HeadLook(yaw,pitch,0) && std::fabs(pitch+30)<.001f,"initial head pitch follows gravity");
    tracking.head.rotation={std::sin(.6981317f),0,0,std::cos(.6981317f)};vr::PublishTracking(tracking);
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
    std::puts("VR: stereo, head pitch, magazine reloads, chamber operation, interruption and full pump cycle passed");
}
