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
static void CheckSpasPalmRegistration() {
    const auto grasp=vr::Profile("BG1_SHG").spas_grasp;
    vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
    auto& right=t.hands[1];auto& left=t.hands[0];
    vr::Ammunition ammo{6,24,6};
    auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(50,"BG1_SHG",t,ammo);};
    for(int i=0;i<120;i++) {
        float a=i*.052359878f;
        right.grip={{std::sin(a*.23f),0,0,std::cos(a*.23f)},{.18f,1.3f,-.2f},true};
        right.aim={vr::Multiply({0,std::sin(a/2),0,std::cos(a/2)},
            {std::sin(a*.17f),0,0,std::cos(a*.17f)}),right.grip.position+vr::Vec3{.02f,.03f,-.04f},true};
        left.grip={{0,0,std::sin(a/2),std::cos(a/2)},{-.2f,1.4f,-.3f},true};left.squeeze=0;
        auto f=tick();
        Require((f.aim.position+vr::Rotate(f.aim.rotation,grasp.rear_palm)-right.grip.position).Length()<1e-5f,
            "SPAS rear palm remains on the grip origin with distinct aim/grip poses and arbitrary rotations");
        Require((vr::SpasGripFromWrist(grasp,f.left_hand).position-left.grip.position).Length()<1e-5f,
            "free SPAS hand maps its palm, not its wrist, to the controller grip");
    }
    right.grip=right.aim={{},{.18f,1.3f,-.2f},true};
    auto gun=tick().aim;
    auto support=vr::SpasPumpGrip(grasp,gun);
    Require(std::fabs((support.position-right.grip.position).Length()-.313978f)<1e-4f,
        "controller support span matches the measured 31.4 cm native palm span");
    left.grip=support;left.squeeze=1;
    auto attached=tick();
    Require(attached.two_handed && std::fabs(attached.aim.rotation.w-1)<1e-5f,
        "SPAS palm support attaches without an aim jump");
    auto span=left.grip.position-right.grip.position;
    left.grip.position=right.grip.position+vr::Rotate({0,.25881905f,0,.96592583f},span);
    auto steered=tick();
    Require(steered.two_handed &&
        (steered.aim.position+vr::Rotate(steered.aim.rotation,grasp.rear_palm)-right.grip.position).Length()<1e-5f &&
        (vr::SpasGripFromWrist(grasp,steered.left_hand).position-left.grip.position).Length()<1e-4f,
        "two-hand steering rotates about the rear palm and retains both palm attachments");
    left.grip.position=right.grip.position+(left.grip.position-right.grip.position)*1.65f;
    Require(!tick().two_handed,"20 cm of support stretch detaches instead of snapping the wrist back");
    left.squeeze=0;tick();left.grip=support;left.grip.position.z-=.20f;left.squeeze=1;
    Require(!tick().two_handed,"the old 20 cm support capture is rejected");
    left.squeeze=0;tick();left.grip=support;left.grip.position.z-=.05f;left.squeeze=1;
    Require(tick().two_handed,"a 5 cm approach remains usable inside the new capture tolerance");
    left.grip.valid=false;
    Require(!tick().two_handed,"losing the support controller detaches the calibrated grasp");
    left.grip.valid=true;right.grip.valid=false;
    auto lost=tick();
    Require(!lost.aim.valid && !lost.two_handed,"SPAS placement requires a valid rear grip, not the aim pose origin");
    right.grip.valid=true;
    Require(tick().aim.valid,"rear grip recovery restores the calibrated weapon pose");
}
static void CheckSpasAutomaticPump() {
    auto profile=vr::Profile("BG1_SHG");const auto& grasp=profile.spas_grasp;
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    vr::Pose grip{{},{.18f,1.3f,-.2f},true};tracking.hands[1].grip=tracking.hands[1].aim=grip;
    auto gun=vr::SpasGunFromGrip(grasp,grip,grip);
    auto& left=tracking.hands[0];left.grip={{},{-.25f,1.3f,-.4f},true};
    vr::Ammunition ammo{2,10,6};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(40,"BG1_SHG",tracking,ammo);};
    tick();ammo.loaded--;auto fired=tick();
    Require(fired.can_fire && !fired.manual_pump,"default SPAS preserves automatic pumping after a shot");
    ammo.loaded=0;tick();left.grip.position={-.24f,1.12f,.1f};left.squeeze=1;tick();
    left.grip=vr::SpasGripFromWrist(grasp,vr::SpasHand(grasp,vr::SpasLoadPose(grasp,gun,-.015f)));left.squeeze=0;
    for(int i=0;i<4;i++) tick();
    Require(vr::ReadWeapon().phase==vr::ReloadPhase::NeedsRack && ammo.loaded==1 && ammo.reserve==9,
        "default SPAS still needs a physical pump after an empty load");
    left.grip=vr::SpasPumpGrip(grasp,gun);left.squeeze=1;tick();left.grip.position.z+=.09f;
    Require(!tick().can_fire,"default empty reload requires the forward pump stroke");
    left.grip.position.z-=.09f;
    Require(tick().can_fire && ammo.loaded==1 && ammo.reserve==9,"default full pump cycle chambers without spending another round");
}
static void CheckSpasGrasp() {
    auto profile=vr::Profile("BG1_SHG");const auto& grasp=profile.spas_grasp;
    Require(grasp.enabled && !vr::Profile("BG1_RM1").spas_grasp.enabled &&
        !vr::Profile("BG1_PST").spas_grasp.enabled,"native shell calibration is scoped to SPAS");
    vr::Pose gun{{},{.18f,1.3f,-.2f},true};
    for(int i=0;i<360;i++) {
        float angle=i*.017453293f;
        gun.rotation=vr::Multiply({0,std::sin(angle/2),0,std::cos(angle/2)},
            {std::sin(angle*.37f),0,0,std::cos(angle*.37f)});
        auto shell=vr::SpasLoadPose(grasp,gun,-.015f);
        auto hand=vr::SpasHand(grasp,shell);
        Require(vr::SpasApproach(grasp,gun,vr::SpasShell(grasp,hand)).aligned,
            "SPAS crimp alignment follows rotated loading ports");
        auto rolled=shell;rolled.rotation=vr::Multiply(shell.rotation,{0,0,.70710678f,.70710678f});
        Require(vr::SpasApproach(grasp,gun,rolled).aligned,"axial shell roll does not prevent loading");
        auto backwards=shell;backwards.rotation=vr::Multiply(shell.rotation,{0,1,0,0});
        Require(!vr::SpasApproach(grasp,gun,backwards).aligned,"a brass-first shell cannot load");
        auto front=vr::SpasPumpHand(grasp,gun),back=vr::SpasPumpHand(grasp,gun,1);
        Require((back.position-front.position-vr::Rotate(gun.rotation,{0,0,.08f})).Length()<1e-5f,
            "SPAS hand and pump use the same gun-relative stroke");
    }
    gun.rotation={};vr::Tracking tracking;tracking.active=tracking.focused=true;
    tracking.head={{},{0,1.65f,0},true};tracking.hands[1].grip=tracking.hands[1].aim=gun;
    gun=vr::SpasGunFromGrip(grasp,gun,gun);
    auto& left=tracking.hands[0];left.grip={{},{-.25f,1.3f,-.4f},true};
    vr::Ammunition ammo{0,12,6};
    int remaining=12;
    auto tick=[&] {tracking.display_seconds+=.05;auto f=vr::UpdateWeapon(30,"BG1_SHG",tracking,ammo);
        Require(ammo.loaded+ammo.reserve==remaining,"SPAS reload/pump conserves ammunition");return f;};
    auto retrieve=[&] {left.squeeze=0;tick();left.grip={{},{-.24f,1.12f,.1f},true};left.squeeze=1;return tick();};
    auto load=[&] {
        left.grip=vr::SpasGripFromWrist(grasp,vr::SpasHand(grasp,vr::SpasLoadPose(grasp,gun,-.015f)));tick();left.squeeze=0;
        return tick();
    };
    tick();auto held=retrieve();
    Require(held.left_shape==vr::HandShape::Shell && held.magazine_in_hand && ammo.reserve==12,
        "SPAS retrieves one visible shell without reserving hidden ammunition");
    auto seating=load();
    Require(seating.phase==vr::ReloadPhase::Seating && ammo.loaded==0 &&
        (vr::SpasShell(grasp,seating.left_hand).position-seating.magazine.position).Length()<1e-5f,
        "shell and grasp stay attached during delayed seating");
    tracking.focused=false;for(int i=0;i<6;i++) tick();tracking.focused=true;
    left.grip.valid=false;for(int i=0;i<6;i++) tick();
    Require(ammo.loaded==0 && ammo.reserve==12,"SPAS pause/tracking loss suspends seating");
    left.grip.valid=true;for(int i=0;i<4;i++) tick();
    Require(vr::ReadWeapon().phase==vr::ReloadPhase::NeedsRack && ammo.loaded==1 && ammo.reserve==11,
        "an empty SPAS transfers one shell and needs a pump cycle");
    retrieve();load();for(int i=0;i<4;i++) tick();
    Require(vr::ReadWeapon().phase==vr::ReloadPhase::NeedsRack && ammo.loaded==2 && ammo.reserve==10,
        "loading another shell cannot clear a pending pump cycle");
    retrieve();left.grip={{},{-.4f,1.4f,-.3f},true};left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::NeedsRack && ammo.loaded==2 && ammo.reserve==10,
        "dropping a shell preserves both reserve rounds and the pending pump");
    left.grip=vr::SpasPumpGrip(grasp,gun);left.squeeze=1;
    auto pump=tick();Require(pump.slide_grabbed && pump.mechanism_pull==0 && pump.left_shape==vr::HandShape::Pump,
        "grasping the pump starts at zero travel with the fore-end hand pose");
    left.grip.position.z+=.09f;
    Require(!tick().can_fire,"SPAS back stroke alone cannot chamber a round");
    left.squeeze=0;Require(!tick().can_fire,"releasing a partly cycled pump keeps firing blocked");
    left.grip=vr::SpasPumpGrip(grasp,gun);left.squeeze=1;tick();left.grip.position.x+=.20f;
    auto detached=tick();
    Require(!detached.slide_grabbed && !detached.can_fire,
        "leaving the pump stroke detaches the palm without clearing the pending cycle");
    left.grip=vr::SpasPumpGrip(grasp,gun);left.squeeze=1;tick();
    left.grip.position.z+=.09f;tick();left.grip.position.z-=.09f;
    Require(tick().can_fire && ammo.loaded==2 && ammo.reserve==10,"SPAS full back/forward pump unlocks firing exactly once");
    ammo.loaded--;remaining--;
    Require(!tick().can_fire,"optional manual pumping still applies after a SPAS shot");
}
static void CheckPistolGrasp() {
    auto profile=vr::Profile("BG1_PST");const auto& grasp=profile.pistol_grasp;
    Require(grasp.enabled && !vr::Profile("BG1_AK1").pistol_grasp.enabled &&
        !vr::Profile("BG1_PS5").pistol_grasp.enabled,"articulated reload is scoped to the calibrated pistol");
    vr::Pose gun{{},{.25f,1.3f,-.4f},true};
    for(int i=0;i<360;i++) {
        float angle=i*.017453293f;
        gun.rotation=vr::Multiply({0,std::sin(angle/2),0,std::cos(angle/2)},
            {std::sin(angle*.37f),0,0,std::cos(angle*.37f)});
        auto seated=vr::PistolSeat(grasp,gun,profile.magazine,.02f);
        auto hand=vr::PistolHand(grasp,seated);
        auto magazine=vr::PistolMagazine(grasp,hand);
        Require(vr::PistolApproach(grasp,gun,profile.magazine,magazine).aligned,
            "feed-end insertion works with pitched, yawed and rolled weapons");
        auto arm=vr::SolveAttachedArm({-.18f,1.42f,.06f},hand.position,{-.42f,1.15f,.12f},.255f,.25f);
        Require((arm.wrist-hand.position).Length()<1e-5f &&
            std::fabs((arm.elbow-arm.shoulder).Length()-.255f)<1e-4f &&
            std::fabs((arm.wrist-arm.elbow).Length()-.25f)<1e-4f,
            "reach resolution keeps the magazine grasp attached and preserves arm lengths");
        Require((magazine.position-seated.position).Length()<1e-5f,"hand/object attachment survives arbitrary rotation");
        auto backwards=magazine;backwards.rotation=vr::Multiply(gun.rotation,{0,1,0,0});
        Require(!vr::PistolApproach(grasp,gun,profile.magazine,backwards).aligned,"backwards magazine is rejected");
        auto inverted=magazine;inverted.rotation=vr::Multiply(gun.rotation,{0,0,1,0});
        Require(!vr::PistolApproach(grasp,gun,profile.magazine,inverted).aligned,"upside-down magazine is rejected");
    }
    gun.rotation={};
    vr::Pose head{{},{0,1.65f,0},true},far_hand{{},{-1.2f,2,-1.5f},true};
    auto reachable=vr::PistolReach(grasp,head,far_hand);
    Require((reachable.position-vr::Vec3{-.18f,1.42f,.06f}).Length()<=grasp.arm_reach+1e-5f &&
        (reachable.position-far_hand.position).Length()>.3f,"extreme reach moves the shared hand/object pose, not the whole arm away from the body");
    // A wrist at the old trigger sphere leaves the actual feed end in front of it.
    vr::Pose old_wrist{{},gun.position+profile.magazine,true};
    Require(!vr::PistolApproach(grasp,gun,profile.magazine,vr::PistolMagazine(grasp,old_wrist)).aligned,
        "wrist proximity alone cannot insert a magazine");

    std::array<vr::Matrix,15> reference;
    for(int digit=0;digit<5;digit++) for(int joint=0;joint<3;joint++) {
        auto& m=reference[size_t(digit*3+joint)];m=vr::Matrix::Identity();
        vr::Position(m,{-.08f-.025f*joint,.02f*(digit-2),0});
    }
    auto open=vr::PoseHandFingers(reference,vr::HandShape::Magazine,0);
    auto closed=vr::PoseHandFingers(reference,vr::HandShape::Magazine,1);
    for(int digit=0;digit<5;digit++) for(int joint=0;joint<2;joint++) {
        int slot=digit*3+joint;
        Require(std::fabs((vr::Position(closed[slot+1])-vr::Position(closed[slot])).Length()-.025f)<1e-5f,
            "authored finger poses preserve phalanx lengths");
    }
    Require((vr::Position(open[2])-vr::Position(closed[2])).Length()>.025f,"grasp closes fingers rather than moving only the wrist");

    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    tracking.hands[1].aim=tracking.hands[1].grip=gun;
    auto& left=tracking.hands[0];left.grip={{},{-.25f,1.3f,-.4f},true};
    vr::Ammunition ammo{0,30,15};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(20,"BG1_PST",tracking,ammo);};
    tick();tracking.hands[1].primary=true;for(int i=0;i<9;i++) tick();tracking.hands[1].primary=false;tick();
    Require(vr::ReadWeapon().phase==vr::ReloadPhase::Removed,"empty pistol magazine ejects");
    auto retrieve=[&] {left.squeeze=0;tick();left.grip={{},{-.24f,1.12f,.1f},true};left.squeeze=1;tick();};
    retrieve();
    auto bad=vr::PistolSeat(grasp,gun,profile.magazine,.02f);bad.rotation={0,1,0,0};
    left.grip=vr::PistolHand(grasp,bad);left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::Removed && ammo.loaded==0 && ammo.reserve==30,
        "releasing a misaligned magazine drops it without spending ammunition");
    retrieve();left.grip=vr::PistolHand(grasp,vr::PistolSeat(grasp,gun,profile.magazine,.02f));
    auto held=tick();
    Require(held.magazine_guided && held.left_shape==vr::HandShape::Magazine &&
        (vr::PistolMagazine(grasp,held.left_hand).position-held.magazine.position).Length()<1e-5f,
        "guidance moves hand and magazine together");
    left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::Seating && ammo.loaded==0,"seating delays ammunition transfer");
    tracking.focused=false;for(int i=0;i<10;i++) tick();tracking.focused=true;
    left.grip.valid=false;for(int i=0;i<10;i++) tick();
    Require(ammo.loaded==0 && ammo.reserve==30,"pause and tracking loss do not finish seating or lose rounds");
    left.grip.valid=true;tick();auto seated=tick();
    Require(seated.phase==vr::ReloadPhase::NeedsRack && !seated.can_fire && ammo.loaded==15 && ammo.reserve==15,
        "empty insertion commits once and still requires the slide");
    // Captured native BG1_PST magazine joint relative to the muzzle. Convert the
    // player's X/Z axes back to tracking space, then add the tracked muzzle offset.
    vr::Vec3 native_joint{0,-.06541f,-.20622f};
    auto inserted=gun.position+vr::Rotate(gun.rotation,profile.muzzle+vr::Vec3{-native_joint.x,native_joint.y,-native_joint.z});
    Require((seated.magazine.position-inserted).Length()<.0001f,
        "seating finishes at the original magazine joint without a pop to the native inserted mesh");
    left.grip={{},gun.position+profile.mechanism,true};left.squeeze=1;
    auto slide=tick();
    Require(slide.slide_grabbed && slide.left_shape==vr::HandShape::Slide,"slide grasp selects its own hand pose");
    left.grip.position.z+=.04f;slide=tick();
    Require(!slide.can_fire && slide.mechanism_pull>.45f && slide.mechanism_pull<.55f,
        "partial slide travel keeps firing blocked");
    left.grip.position.z+=.05f;
    Require(tick().can_fire && ammo.loaded==15 && ammo.reserve==15,"full slide pull completes the reload without another transfer");
    left.squeeze=0;tick();tracking.hands[1].primary=true;for(int i=0;i<9;i++) tick();
    tracking.hands[1].primary=false;tick();retrieve();
    left.grip=vr::PistolHand(grasp,vr::PistolSeat(grasp,gun,profile.magazine,.02f));left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::Seating,"start another seating motion for interruption check");
    auto switched=vr::UpdateWeapon(20,"BG1_AK1",tracking,ammo);
    Require(switched.phase==vr::ReloadPhase::Ready && ammo.loaded==0 && ammo.reserve==30,
        "weapon replacement during seating leaves all rounds in reserve");
    auto returned=tick();
    Require(returned.phase==vr::ReloadPhase::Ready && ammo.loaded==0 && ammo.reserve==30,
        "returning to the pistol cannot commit an abandoned seating motion");
}
int main(int argc,char** argv) {
    if(argc>1 && std::string(argv[1])=="--button-reload") {
        setenv("BLACK_VR_MANUAL_RELOAD","0",1);CheckSpasPalmRegistration();
        std::puts("VR: SPAS palm registration also applies with button reload passed");return 0;
    }
    if(argc==2 && std::string(argv[1])=="--auto-pump") {
        setenv("BLACK_VR_MANUAL_PUMP","0",1);CheckSpasAutomaticPump();
        std::puts("VR: default SPAS automatic/empty-reload pump behavior passed");return 0;
    }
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
    hand.grip=vr::PistolHand(profile.pistol_grasp,vr::PistolSeat(profile.pistol_grasp,step().aim,profile.magazine,.02f));hand.squeeze=0;
    Require(step().phase==vr::ReloadPhase::Seating && ammo.loaded==0,"pistol insertion waits for seating before transferring rounds");
    step();
    Require(step().can_fire && ammo.loaded==15 && ammo.reserve==27,"tactical insertion commits once");
    ammo={0,42,15};tracking.hands[1].primary=true;step();step();tracking.hands[1].primary=false;step();
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;step();
    hand.grip=vr::PistolHand(profile.pistol_grasp,vr::PistolSeat(profile.pistol_grasp,step().aim,profile.magazine,.02f));hand.squeeze=0;
    step();step();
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
    hand.grip=vr::SpasPumpGrip(shotgun.spas_grasp,cycle().aim);hand.squeeze=1;cycle();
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
    // Bring the receiver within the left arm's reach for physical loading.
    tracking.hands[1].aim=tracking.hands[1].grip={{},{.18f,1.3f,-.2f},true};
    vr::Ammunition tube{5,24,6};hand.squeeze=0;auto load=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(6,"BG1_SHG",tracking,tube);};
    Require(vr::PresentAmmo(load())==vr::AmmoPresentation::Hidden,"a ready shotgun has no floating reload shell");
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;
    Require(vr::PresentAmmo(load())==vr::AmmoPresentation::Held,"a shell appears only after retrieval from the pouch");
    hand.grip=vr::SpasGripFromWrist(shotgun.spas_grasp,
        vr::SpasHand(shotgun.spas_grasp,vr::SpasLoadPose(shotgun.spas_grasp,load().aim,-.015f)));hand.squeeze=0;
    Require(load().phase==vr::ReloadPhase::Seating && tube.loaded==5 && tube.reserve==24,"SPAS shell seats before spending reserve rounds");
    load();load();
    Require(vr::PresentAmmo(load())==vr::AmmoPresentation::Hidden && tube.loaded==6 && tube.reserve==23,"inserted shell disappears and transfers exactly one round");
    hand.grip=vr::SpasPumpGrip(shotgun.spas_grasp,load().aim);hand.squeeze=1;
    auto foregrip=load();
    Require(foregrip.two_handed && std::fabs(foregrip.aim.rotation.w-1)<.0001f,"shotgun support attaches without snapping the aim");
    hand.grip.position.x+=.05f;Require(load().two_handed,"support stays latched across small hand drift");
    hand.squeeze=0;Require(!load().two_handed,"releasing grip detaches the support hand");
    vr::WeaponFrame aimed;aimed.aim=tracking.hands[1].aim;aimed.profile=profile;
    auto straight=vr::AimPoint(aimed);aimed.aim.rotation={0,std::sin(.2f),0,std::cos(.2f)};
    Require(vr::AimPoint(aimed).x<straight.x-4.f,"reticle ray follows controller aim independently of the head");
    vr::Pose marker{{},{0,1.65f,-12},true};left.pose={{},{-.032f,1.65f,0},true};right.pose={{},{.032f,1.65f,0},true};
    auto ml=vr::ObjectClip(marker,left),mr=vr::ObjectClip(marker,right);
    Require(ml.m[15]>0 && ml.m[12]/ml.m[15]>0 && mr.m[12]/mr.m[15]<0,"weapon reticle has correct stereo depth");
    marker.position.x=2;ml=vr::ObjectClip(marker,left);mr=vr::ObjectClip(marker,right);
    Require(ml.m[12]/ml.m[15]>.1f && mr.m[12]/mr.m[15]>.1f,"weapon reticle moves off the center of both eyes");
    CheckPistolGrasp();
    CheckSpasGrasp();CheckSpasPalmRegistration();
    std::puts("VR: stereo, pistol/SPAS grasps, seating, support, ammunition, pump cycles and rig restoration passed");
}
