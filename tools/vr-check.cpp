#include "vr/stereo.h"
#include "vr/body_hud.h"
#include "vr/rig.h"
#include "vr/body.h"
#include "vr/game_input.h"
#include "core/input.h"
#include "core/log.h"
#include "vr/weapons.h"
#include "vr/sniper.h"
#include "vr/equip.h"
#include "vr/reload_hint.h"
#include "vr/idle.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>

// The input regression uses the actual pad mapper without a window or a guest process.
namespace input {void OnChar(unsigned) {}}
namespace logx {void Write(Level,const char*,...) {}}

// A failure is reported and the checks go on, so one failure does not hide the rest; the run fails at the end.
static const char* checking="";
static int failures=0;
static void Require(bool condition,const char* message) {
    if(!condition) {std::fprintf(stderr,"VR check failed%s%s: %s\n",*checking ? " for ":"",checking,message);failures++;}
}
static int Finish(const char* passed) {
    if(failures) {std::fprintf(stderr,"%d VR checks failed\n",failures);return 1;}
    std::puts(passed);return 0;
}
// The player's body: Tom's rest joints (measured from his inverse binds in level 4), posed standing and crouched,
// and placed under a head.
static void CheckPlayerBody() {
    checking="player body";
    const char* names[]={"World","GAME_RIG","Root","LowerSpine","MidSpine","UpperSpine","NeckBase","Clav_lt",
        "Shoulder_lt","Elbow_lt","Wrist_lt","Clav_rt","Shoulder_rt","Elbow_rt","Wrist_rt","Neck","Head","UpperLeg_lt",
        "Knee_lt","Ankle_lt","Toe_lt","UpperLeg_rt","Knee_rt","Ankle_rt","Toe_rt"};
    const vr::Vec3 joints[]={{0,0,0},{0,0,0},{0,.986f,-.015f},{0,1.066f,-.015f},{0,1.194f,-.031f},{0,1.318f,-.031f},
        {0,1.477f,-.046f},{.019f,1.462f,.025f},{.154f,1.47f,-.03f},{.341f,1.201f,-.038f},{.489f,1.007f,.028f},
        {-.019f,1.462f,.025f},{-.154f,1.47f,-.03f},{-.34f,1.2f,-.033f},{-.488f,1.004f,.028f},{0,1.537f,-.034f},
        {0,1.62f,-.014f},{.121f,.916f,-.018f},{.134f,.532f,.016f},{.146f,.117f,-.035f},{.147f,.028f,.077f},
        {-.121f,.916f,-.018f},{-.135f,.532f,.017f},{-.149f,.118f,-.032f},{-.149f,.026f,.079f}};
    // Inverse binds turned a quarter about Y, so recovering the joints exercises the rotation.
    std::vector<std::string_view> views;std::vector<vr::Matrix> inverse;
    for(size_t i=0;i<25;i++) {
        views.push_back(names[i]);
        vr::Matrix turn=vr::Rigid({{0,.7071068f,0,.7071068f},{},true}),ib=turn;
        auto at=vr::Product([&] {vr::Matrix p=vr::Matrix::Identity();vr::Position(p,joints[i]);return p;}(),turn);
        vr::Position(ib,vr::Position(at)*-1.f);inverse.push_back(ib);
    }
    auto rig=vr::MakeBodyRig(views,inverse);
    Require(rig.valid,"Tom's bones make a rig");
    if(!rig.valid) return;
    bool joints_back=true;
    for(size_t i=0;i<25;i++) joints_back=joints_back && (rig.joints[i]-joints[i]).Length()<1e-4f;
    Require(joints_back,"rest joints come back from turned inverse binds");
    auto apply=[](const vr::Matrix& m,vr::Vec3 v) {
        return vr::Vec3{v.x*m.m[0]+v.y*m.m[4]+v.z*m.m[8]+m.m[12],v.x*m.m[1]+v.y*m.m[5]+v.z*m.m[9]+m.m[13],
                        v.x*m.m[2]+v.y*m.m[6]+v.z*m.m[10]+m.m[14]};
    };
    auto standing=vr::PoseBody(rig,0);
    Require((apply(standing[2],{.1f,1,.1f})-vr::Vec3{.1f,1,.1f}).Length()<1e-5f,"standing leaves the torso at rest");
    Require((apply(standing[17],{.12f,.7f,0})-vr::Vec3{.12f,.7f,0}).Length()<1e-4f,"standing leaves the thighs at rest");
    Require((apply(standing[16],{0,1.75f,.1f})-joints[6]).Length()<1e-3f,"the head shrinks into the neck's base");
    Require((apply(standing[15],{.04f,1.55f,0})-joints[6]).Length()<1e-3f,"so does the neck");
    Require((apply(standing[6],{.03f,1.51f,.06f})-joints[6]).Length()<1e-3f,"and the neck's base");
    Require((apply(standing[10],{.6f,1,0})-joints[8]).Length()<1e-3f,"a hand shrinks into its shoulder");
    const float drop=.35f;
    auto crouched=vr::PoseBody(rig,drop);
    for(int side=0;side<2;side++) {
        int hip=side ? 21:17,knee=hip+1,ankle=hip+2;
        vr::Vec3 new_hip=apply(crouched[size_t(hip)],joints[hip]),new_knee=apply(crouched[size_t(hip)],joints[knee]);
        Require((new_hip-(joints[hip]-vr::Vec3{0,drop,0})).Length()<1e-4f,"the hips drop with the torso");
        Require((apply(crouched[size_t(knee)],joints[knee])-new_knee).Length()<1e-4f,"thigh and shin meet at the knee");
        Require((apply(crouched[size_t(knee)],joints[ankle])-joints[ankle]).Length()<1e-4f,"the shin ends on the planted ankle");
        Require(std::fabs((new_knee-new_hip).Length()-(joints[knee]-joints[hip]).Length())<1e-4f,"the thigh keeps its length");
        Require(new_knee.z>joints[knee].z+.1f,"the knee bends forward");
    }
    Require((apply(crouched[3],joints[3])-(joints[3]-vr::Vec3{0,drop,0})).Length()<1e-5f,"the torso drops straight down");
    auto deepest=vr::PoseBody(rig,5);
    Require(apply(deepest[2],joints[2]).y>joints[19].y+.25f,"a drop past the lowest keeps the hips above the ankles");
    // A head 1.65 m above feet at 10 m, facing world +X: standing, the shoulders sit under the eyes.
    vr::Matrix head=vr::Matrix::Identity();
    head.m={0,0,-1,0, 0,1,0,0, 1,0,0,0, 2,11.65f,3,1}; // rows: left (-Z), up, forward (+X)
    auto place=vr::PlaceBody(rig,head,10,1.65f);
    Require(place.valid && place.drop<1e-3f,"a standing head leaves the body standing");
    vr::Vec3 shoulders=apply(place.world,rig.Shoulders());
    Require((shoulders-vr::Vec3{2-vr::kShoulderBehindEyes,11.65f-vr::kShoulderBelowEyes,3}).Length()<1e-3f,
            "the shoulders hang where the arms' do");
    Require(std::fabs(apply(place.world,joints[20]).y-(10+.028f*place.world.m[5]))<1e-4f,"the feet stand at the player's feet");
    Require(apply(place.world,{0,0,1}).x>apply(place.world,{0,0,0}).x,"the body faces the head's way");
    head.m[13]=11.65f-.4f;
    place=vr::PlaceBody(rig,head,10,1.65f);
    Require(std::fabs(place.drop*place.world.m[5]-.4f)<1e-3f,"a head 40 cm lower drops the torso by as much");
    // A player whose own eyes stand 1.55 m up, on the game's floor: standing leaves the body standing, and a head
    // 40 cm below that drops it by as much.
    head.m[13]=11.55f;
    place=vr::PlaceBody(rig,head,10,1.65f,1.55f);
    Require(place.valid && place.drop<1e-3f,"a shorter player standing leaves the body standing");
    head.m[13]=11.15f;
    place=vr::PlaceBody(rig,head,10,1.65f,1.55f);
    Require(std::fabs(place.drop*place.world.m[5]-.4f)<1e-3f,"and crouching 40 cm drops it by as much");
    // That player looking 60 degrees down: the eyes turn down about the neck, which stays where it was.
    {
        const float pitch=1.0471976f;
        const vr::Vec3 neck=vr::Vec3{2,11.55f,3}-vr::Vec3{vr::kEyesAheadOfNeck,vr::kEyesAboveNeck,0};
        const vr::Vec3 up{std::sin(pitch),std::cos(pitch),0},ahead{std::cos(pitch),-std::sin(pitch),0};
        const vr::Vec3 eyes=neck+up*vr::kEyesAboveNeck+ahead*vr::kEyesAheadOfNeck;
        Require(eyes.y<11.55f-.09f,"looking 60 degrees down lowers the eyes about 10 cm");
        vr::Matrix down=vr::Matrix::Identity();
        down.m={0,0,-1,0, up.x,up.y,up.z,0, ahead.x,ahead.y,ahead.z,0, eyes.x,eyes.y,eyes.z,1};
        head.m[13]=11.55f;
        auto level=vr::PlaceBody(rig,head,10,1.65f,1.55f);
        place=vr::PlaceBody(rig,down,10,1.65f,1.55f);
        float most=0;for(int i=0;i<16;i++) most=std::max(most,std::fabs(place.world.m[i]-level.world.m[i]));
        Require(place.valid && place.drop<1e-3f && most<1e-3f,
                "looking down leaves the body standing where it stood");
    }
    // The arms' shoulders, in the runtime's space, where the head looks down -z: a level head turned 40 degrees hangs
    // them where it always did, and turning it 60 degrees down about the neck leaves them there.
    {
        const vr::Quat turn{0,std::sin(.35f),0,std::cos(.35f)},down{std::sin(-.5235988f),0,0,std::cos(-.5235988f)};
        const vr::Pose level{turn,{.3f,1.6f,-.2f},true};
        for(int side=0;side<2;side++)
            Require((vr::HeadShoulder(level,side)-(level.position+vr::Rotate(turn,{side ? .18f:-.18f,-.23f,.06f}))).Length()<1e-4f,
                    "a level head hangs the arms' shoulders 23 cm below, 6 cm behind and 18 cm either side of the eyes");
        const vr::Vec3 from_neck{0,vr::kEyesAboveNeck,-vr::kEyesAheadOfNeck};
        const vr::Vec3 neck=level.position-vr::Rotate(turn,from_neck);
        const auto tipped=vr::Multiply(turn,down);
        const vr::Pose looking{tipped,neck+vr::Rotate(tipped,from_neck),true};
        Require(looking.position.y<level.position.y-.1f,"looking 60 degrees down about the neck lowers the eyes");
        for(int side=0;side<2;side++)
            Require((vr::HeadShoulder(looking,side)-vr::HeadShoulder(level,side)).Length()<1e-4f,
                    "looking down leaves the arms' shoulders where they were");
    }
    // Lowered 4 cm, a slight bend, the body stands; 8 cm, it catches up; 20 cm, it follows exactly.
    for(auto [lower,expected]:{std::pair{.04f,0.f},{.08f,.06f},{.2f,.2f}}) {
        head.m[13]=11.55f-lower;
        place=vr::PlaceBody(rig,head,10,1.65f,1.55f);
        Require(std::fabs(place.drop*place.world.m[5]-expected)<1e-3f,"a head a little lower than standing crouches past kCrouchSlack");
    }
    // Looking straight down, the top of the head points forward and gives the yaw.
    head.m={0,0,-1,0, 1,0,0,0, 0,-1,0,0, 2,11.65f,3,1};
    place=vr::PlaceBody(rig,head,10,1.65f);
    Require(place.valid && apply(place.world,{0,0,1}).x>apply(place.world,{0,0,0}).x,"looking down keeps the body's yaw");
    // Tracked joints: Tom's own rest joints where the head-follow body puts them give that body back.
    head.m={0,0,-1,0, 0,1,0,0, 1,0,0,0, 2,11.65f,3,1};
    place=vr::PlaceBody(rig,head,10,1.65f);
    const vr::Vec3 pelvis=(joints[17]+joints[21])*.5f;
    auto at=[&](vr::Vec3 v) {return apply(place.world,v);};
    const vr::BodyJoints rest{at(pelvis),at(joints[6]),{at(joints[8]),at(joints[12])}};
    auto same_world=[](const vr::Matrix& a,const vr::Matrix& b) {
        float most=0;for(int i=0;i<16;i++) most=std::max(most,std::fabs(a.m[i]-b.m[i]));return most<1e-3f;
    };
    auto tracked=vr::PlaceTrackedBody(rig,head,rest,10,1.65f,1);
    Require(tracked.valid && tracked.drop<1e-3f && same_world(tracked.world,place.world),
            "tracked joints at rest place the body as the head does");
    Require((apply(tracked.lean,{0,1,0})-vr::Vec3{0,1,0}).Length()<1e-3f,"and do not lean it");
    // A taller player's joints, scaled back to the game's height.
    vr::BodyJoints tall=rest;const vr::Vec3 eye{2,11.65f,3};
    for(vr::Vec3* q:{&tall.hips,&tall.neck,&tall.shoulders[0],&tall.shoulders[1]}) *q=eye+(*q-eye)*1.1f;
    tracked=vr::PlaceTrackedBody(rig,head,tall,10,1.65f,1/1.1f);
    Require(tracked.valid && tracked.drop<1e-3f && same_world(tracked.world,place.world),"a taller player is scaled to the model");
    // The chest turned 60 degrees from the head: the body faces the chest's way.
    auto turn=[](vr::Vec3 v,vr::Vec3 about,float angle) {
        vr::Vec3 d=v-about;
        return about+vr::Vec3{d.x*std::cos(angle)+d.z*std::sin(angle),d.y,-d.x*std::sin(angle)+d.z*std::cos(angle)};
    };
    vr::BodyJoints turned=rest;const float sixty=1.0471976f;
    for(vr::Vec3* q:{&turned.neck,&turned.shoulders[0],&turned.shoulders[1]}) *q=turn(*q,rest.hips,sixty);
    tracked=vr::PlaceTrackedBody(rig,head,turned,10,1.65f,1);
    vr::Vec3 facing=vr::Normalized(apply(tracked.world,{0,0,1})-apply(tracked.world,{0,0,0}));
    Require(tracked.valid && (facing-vr::Vec3{std::cos(sixty),0,-std::sin(sixty)}).Length()<1e-3f,"the body faces its chest's way");
    vr::BodyJoints swapped=rest;std::swap(swapped.shoulders[0],swapped.shoulders[1]);
    Require(!vr::PlaceTrackedBody(rig,head,swapped,10,1.65f,1).valid,"a chest facing away from the head is not trusted");
    // Hips 20 cm lower drop the torso by as much.
    vr::BodyJoints low=rest;
    for(vr::Vec3* q:{&low.hips,&low.neck,&low.shoulders[0],&low.shoulders[1]}) q->y-=.2f;
    tracked=vr::PlaceTrackedBody(rig,head,low,10,1.65f,1);
    Require(tracked.valid && std::fabs(tracked.drop*tracked.world.m[5]-.2f)<1e-3f,"hips 20 cm lower drop the torso by as much");
    // Bent 30 degrees forward at the hips: the neck's base points along the tracked spine, and the legs stand.
    auto bend=[&](float angle) {
        vr::BodyJoints bent=rest;
        for(vr::Vec3* q:{&bent.neck,&bent.shoulders[0],&bent.shoulders[1]}) {
            vr::Vec3 d=*q-rest.hips; // forward is world +X here
            *q=rest.hips+vr::Vec3{d.x*std::cos(angle)+d.y*std::sin(angle),-d.x*std::sin(angle)+d.y*std::cos(angle),d.z};
        }
        return bent;
    };
    auto bent=bend(.5235988f);
    tracked=vr::PlaceTrackedBody(rig,head,bent,10,1.65f,1);
    auto leaning=vr::PoseBody(rig,tracked.drop,tracked.lean);
    vr::Vec3 spine=apply(tracked.world,apply(leaning[5],joints[6]))-apply(tracked.world,apply(leaning[5],pelvis));
    Require(tracked.valid && (vr::Normalized(spine)-vr::Normalized(bent.neck-bent.hips)).Length()<1e-3f,
            "a bend at the hips leans the torso along the tracked spine");
    Require((apply(leaning[17],joints[18])-joints[18]).Length()<1e-3f && (apply(leaning[18],joints[19])-joints[19]).Length()<1e-3f,
            "and leaves the legs standing");
    Require((apply(leaning[16],{0,1.75f,.1f})-apply(leaning[5],joints[6])).Length()<1e-3f,"the head shrinks into the leaning neck");
    tracked=vr::PlaceTrackedBody(rig,head,bend(1.5707963f),10,1.65f,1);
    vr::Vec3 resting=vr::Normalized(joints[6]-pelvis);
    Require(std::fabs(std::acos(std::clamp(vr::Dot(apply(tracked.lean,resting),resting),-1.f,1.f))-vr::kMostLean)<1e-3f,
            "a lean is held to kMostLean");
    // The torso's front: Tom's belly pouches and upper chest, with a head vertex and a knee vertex that don't count.
    rig.front=vr::TorsoFront(rig,{{{.02f,1.26f,.205f},3},{{.05f,1.22f,.15f},4},{{0,1.45f,.151f},5},{{0,1.7f,.4f},16},
                                   {{.1f,.5f,.3f},18}});
    Require(rig.front.size()==2 && rig.front[0].z==.205f && rig.front[1].z==.151f,
            "the torso's front is its furthest-forward skin at each height");
    auto ahead_of_eyes=[&](const vr::BodyPlacement& p,vr::Vec3 eyes) {
        vr::Vec3 forward=vr::Normalized({p.world.m[8],0,p.world.m[10]});
        auto torso=vr::TorsoMove(rig,p.drop,p.lean);float most=-1e9f,nearest=1e9f;
        for(vr::Vec3 q:rig.front) {
            vr::Vec3 w=apply(p.world,apply(torso,q));
            most=std::max(most,vr::Dot(w-eyes,forward));nearest=std::min(nearest,(w-eyes).Length());
        }
        return std::pair{most,nearest};
    };
    place=vr::PlaceBody(rig,head,10,1.65f);
    Require(ahead_of_eyes(place,eye).first>.1f,"hung from the head, the vest stands ahead of the eyes");
    vr::Vec3 feet_before=apply(place.world,joints[20]);
    vr::KeepBehindEyes(place,rig,eye);
    Require(std::fabs(ahead_of_eyes(place,eye).first+vr::kEyesAheadOfChest)<1e-4f,"so the body moves back until it is behind them");
    vr::Vec3 moved=apply(place.world,joints[20])-feet_before;
    Require(std::fabs(moved.y)<1e-5f && std::fabs(moved.z)<1e-5f && moved.x<-.1f,"straight back along its facing, the feet still on the ground");
    auto kept=place;vr::KeepBehindEyes(kept,rig,eye);
    Require(same_world(kept.world,place.world),"a body already behind the eyes stays where it is");
    for(float angle:{.5235988f,1.0471976f,1.5707963f}) {
        tracked=vr::PlaceTrackedBody(rig,head,bend(angle),10,1.65f,1);
        vr::KeepBehindEyes(tracked,rig,eye);
        auto [most,nearest]=ahead_of_eyes(tracked,eye);
        Require(most<-vr::kEyesAheadOfChest+1e-4f && nearest>.08f,"a tracked bend keeps the leaning chest behind the eyes, past the near plane");
    }
    // Walking at 1.4 m/s, 60 frames a second.
    vr::BodyGait gait;const float dt=1/60.f,speed=1.4f;
    for(int i=0;i<120;i++) vr::AdvanceGait(gait,{0,0,speed*dt},dt);
    Require(gait.amount>.99f && std::fabs(gait.stride-vr::GaitStride(speed))<1e-3f,"walking steps fully");
    float travelled=0,drift=0;vr::Vec3 planted{};bool held=false,both_lifted=false,leg_reaches=true,above_ground=true;
    for(int i=0;i<90;i++) {
        vr::Vec3 foot=vr::GaitFoot(gait,0)+vr::Vec3{0,0,travelled};
        if(gait.phase<.5f) {
            if(!held) planted=foot;
            held=true;drift=std::max(drift,(foot-planted).Length());
        } else held=false;
        both_lifted=both_lifted || (vr::GaitFoot(gait,0).y>1e-4f && vr::GaitFoot(gait,1).y>1e-4f);
        auto walking=vr::PoseBody(rig,0,vr::Matrix::Identity(),gait);
        for(int side=0;side<2;side++) {
            int knee=side ? 22:18,ankle=knee+1;
            vr::Vec3 shin_end=apply(walking[size_t(knee)],joints[ankle]),foot_at=apply(walking[size_t(ankle)],joints[ankle]);
            leg_reaches=leg_reaches && (shin_end-foot_at).Length()<1e-4f;
            above_ground=above_ground && foot_at.y>joints[ankle].y-1e-4f;
        }
        vr::AdvanceGait(gait,{0,0,speed*dt},dt);travelled+=speed*dt;
    }
    Require(drift<1e-3f,"a planted foot stays put on the ground");
    Require(!both_lifted,"one foot swings while the other is planted");
    Require(leg_reaches && above_ground,"the shin ends on its foot, which stays on or above the ground");
    for(int i=0;i<36;i++) vr::AdvanceGait(gait,{},dt);
    auto stopped=vr::PoseBody(rig,0,vr::Matrix::Identity(),gait);
    Require(gait.amount==0 && (apply(stopped[18],joints[19])-joints[19]).Length()<1e-4f,"stopping settles the legs back to standing");
    vr::BodyGait swaying;
    for(int i=0;i<120;i++) vr::AdvanceGait(swaying,{(i/30)%2 ? .2f*dt:-.2f*dt,0,0},dt);
    Require(swaying.amount==0,"a sway of the head doesn't step");
    vr::BodyGait jumped;vr::AdvanceGait(jumped,{0,0,5},dt);
    Require(jumped.amount==0 && jumped.velocity.Length()==0,"a jump in place isn't walked");
}
// The virtual screen goes ahead of the head, turned with its yaw alone: upright, at the eyes' height, facing back.
static void CheckScreenPose() {
    checking="virtual screen placement";
    auto about=[](vr::Vec3 axis,float angle) {return vr::Quat{axis.x*std::sin(angle*.5f),axis.y*std::sin(angle*.5f),axis.z*std::sin(angle*.5f),std::cos(angle*.5f)};};
    auto near=[](vr::Vec3 a,vr::Vec3 b) {return (a-b).Length()<1e-3f;};
    const float quarter=1.5707963f;
    vr::Pose head{vr::Multiply(about({0,1,0},quarter),vr::Multiply(about({1,0,0},.5f),about({0,0,1},.3f))),{1,1.6f,2},true};
    auto screen=vr::ScreenPose(head,2.5f);
    Require(screen.valid,"a tracked head places the screen");
    Require(near(screen.position,{-1.5f,1.6f,2}),"2.5 m ahead along the head's yaw, at the eyes' height");
    Require(near(vr::Rotate(screen.rotation,{0,1,0}),{0,1,0}),"upright whatever the head's pitch and roll");
    Require(near(vr::Rotate(screen.rotation,{0,0,1}),{1,0,0}),"facing back at the head");
    head.rotation=vr::Multiply(about({0,1,0},quarter),about({1,0,0},-quarter));
    Require(near(vr::ScreenPose(head,2.5f).position,{-1.5f,1.6f,2}),"a head looking straight down keeps its yaw");
    head.rotation=vr::Multiply(about({0,1,0},quarter),about({1,0,0},quarter));
    Require(near(vr::ScreenPose(head,2.5f).position,{-1.5f,1.6f,2}),"a head looking straight up keeps its yaw");
    Require(!vr::ScreenPose(vr::Pose{},2.5f).valid,"an untracked head places nothing");
    checking="";
}
static void CheckImmediateEquip() {
    checking="VR inventory animation replacement";
    using Action=vr::EquipAnimation;
    Require(vr::EquipAnimationFor(6,9,0)==Action::Draw,"the selected weapon draw is replaced even after streaming finishes");
    Require(vr::EquipAnimationFor(6,0,1)==Action::Draw && vr::EquipAnimationFor(6,0,2)==Action::Draw,
        "pickup and inventory switch requests cannot start a draw on the outgoing controller");
    Require(vr::EquipAnimationFor(7,11,1)==Action::Holster && vr::EquipAnimationFor(7,10,2)==Action::Holster,
        "holster start and wait release their pending inventory transition");
    Require(vr::EquipAnimationFor(6,0,0)==Action::None && vr::EquipAnimationFor(7,11,0)==Action::None,
        "unrelated scripted draw or holster commands are left alone");
    Require(vr::EquipAnimationFor(6,0,0,true)==Action::Draw,
        "a level's draw of its first gun, the first command after loading, is replaced in weapon state 0");
    Require(vr::EquipAnimationFor(7,0,0,true)==Action::None && vr::EquipAnimationFor(12,0,0,true)==Action::None,
        "a first command after loading that is not a draw keeps its native animation");
    for(uint32_t command:{10u,11u,12u,13u,14u,15u,19u,20u})
        Require(vr::EquipAnimationFor(command,9,1)==Action::None,"reload, fire, melee, aim and suppressor commands are not equip animations");
    vr::EquippedPose pose{100,200,300,400,50};
    Require(!pose.Matches(100,200,300,400,50),"a clip change cannot certify the palette from that same game frame");
    Require(pose.Matches(100,200,300,400,51),"the installed idle can certify its next evaluated pose");
    Require(!pose.Matches(101,200,300,400,51) && !pose.Matches(100,201,300,400,51) &&
        !pose.Matches(100,200,301,400,51) && !pose.Matches(100,200,300,401,51),
        "an idle stamp cannot certify another weapon, controller, clip node or animation");
    pose={};Require(!pose.Matches(0,0,0,0,51),"a consumed idle stamp cannot shorten subsequent calibration");
    checking="";
}
static void CheckSniperZoom() {
    checking="BG1_SNR scope zoom";
    vr::SniperZoom zoom;
    Require(zoom.AimStep(true,0)==1 && zoom.Magnification(2,4)==2,"first scope view uses the low zoom step");
    Require(zoom.AimStep(true,2)==2 && zoom.Magnification(2,4)==4,"native zoom toggle selects high magnification");
    for(int shot=0;shot<3;shot++) {
        Require(zoom.AimStep(false,0)==0 && zoom.Magnification(2,4)==4,"lowering or cycling the bolt keeps the selected picture magnification");
        Require(zoom.AimStep(true,0)==2,"re-entering a reset native aim restores high zoom");
    }
    Require(zoom.AimStep(true,1)==1 && zoom.Magnification(2,4)==2,"the native toggle can still select low zoom again");
    Require(zoom.AimStep(false,0)==0 && zoom.AimStep(true,0)==1,"low zoom also survives leaving the scope");
}
static void CheckSniperEyeRelief() {
    checking="BG1_SNR scope eye distance";
    vr::WeaponFrame rifle;rifle.profile=vr::Profile("BG1_SNR");rifle.aim={{},{.1f,1.4f,-.4f},true};
    for(float yaw:{0.f,.8f,-1.2f}) {
        rifle.aim.rotation={0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};
        auto lens=vr::Attach(rifle.aim,{{},rifle.profile.muzzle+rifle.profile.eyepiece,true});
        auto view=[&](vr::Vec3 offset) {
            vr::Pose head{lens.rotation,lens.position+vr::Rotate(lens.rotation,offset),true};
            return vr::Scope(rifle,head,5);
        };
        Require(view({.032f,0,.07f}).at_eye>.999f && view({.032f,0,.16f}).at_eye>.999f,
            "the aligned eye has a full picture from 7 to 16 cm");
        Require(view({.032f,0,.18f}).at_eye>.5f && vr::ScopeEyeRelief(.18f)>.5f,
            "the picture and automatic aim remain active at 18 cm");
        Require(view({.032f,0,.20f}).at_eye>0 && view({.032f,0,.20f}).at_eye<.5f,
            "the extended eye relief fades smoothly towards its limit");
        Require(view({.032f,0,.23f}).at_eye==0 && vr::ScopeEyeRelief(.23f)==0,
            "both rendering and automatic aim stop beyond 22 cm");
        Require(view({.032f,0,-.02f}).at_eye==0 && view({.12f,0,.18f}).at_eye==0,
            "an eye in front of the lens or away from the axis still cannot see the picture");
    }
}
// Ammunition at a distance in metres along its insertion path (negative: outside the gun).
static vr::Pose FeedAt(const vr::Socket& feed,const vr::Pose& gun,float metres) {
    return vr::SocketPose(feed,gun,metres/vr::SocketTravel(feed));
}
static vr::Pose PistolAt(const vr::Pose& gun,float metres) {return FeedAt(vr::PistolWell(),gun,metres);}
static bool Captures(const vr::Socket& feed,const vr::Pose& gun,const vr::Pose& item) {
    vr::SocketState state;return vr::TrackSocket(feed,state,gun,item,.05f);
}
static bool Captures(const vr::Pose& gun,const vr::Pose& magazine) {return Captures(vr::PistolWell(),gun,magazine);}
static vr::Quat Turn(vr::Vec3 axis,float angle) {
    axis=vr::Normalized(axis);float s=std::sin(angle/2);return {axis.x*s,axis.y*s,axis.z*s,std::cos(angle/2)};
}
// Rotate the ideal item about its feed point by a gun-space error, then shift it off the path.
static vr::Pose Approach(const vr::Socket& feed,const vr::Pose& gun,float metres,vr::Quat error,float side,float around) {
    auto axis=vr::SocketAxis(feed),u=vr::Normalized(vr::Cross(axis,std::fabs(axis.x)<.9f ? vr::Vec3{1,0,0}:vr::Vec3{0,1,0})),v=vr::Cross(axis,u);
    auto ideal=FeedAt(feed,gun,metres);
    auto point=ideal.position+vr::Rotate(ideal.rotation,feed.feed);
    auto lateral=vr::Rotate(gun.rotation,(u*std::cos(around)+v*std::sin(around))*side);
    vr::Pose item{vr::Multiply(vr::Multiply(gun.rotation,error),vr::Multiply(vr::Conjugate(gun.rotation),ideal.rotation)),{},true};
    item.position=point+lateral-vr::Rotate(item.rotation,feed.feed);return item;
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
    left.grip.position=right.grip.position+(left.grip.position-right.grip.position)*1.95f;
    Require(tick().two_handed,"a closed grip keeps hold through 30 cm of stretch");
    left.squeeze=0;tick();left.grip=support;left.grip.position.x-=.20f;left.squeeze=1;
    Require(!tick().two_handed,"a grip 20 cm beside the fore-end does not capture");
    left.squeeze=0;tick();left.grip=support;left.grip.position.z-=.20f;left.squeeze=1;
    Require(!tick().two_handed,"a grip 20 cm along the fore-end from the support palm does not capture");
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
    checking="BG1_SHG grasp";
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
        auto gate=vr::SpasGate(grasp);
        Require(Captures(gate,gun,vr::SpasShell(grasp,hand)),"SPAS crimp alignment follows rotated loading ports");
        auto rolled=shell;rolled.rotation=vr::Multiply(shell.rotation,{0,0,.70710678f,.70710678f});
        Require(Captures(gate,gun,rolled),"axial shell roll does not prevent loading");
        auto backwards=shell;backwards.rotation=vr::Multiply(shell.rotation,{0,1,0,0});
        Require(!Captures(gate,gun,backwards),"a brass-first shell cannot load");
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
    auto released=[&] {left.squeeze=0;return tick();};
    auto let_go=released();
    Require(!let_go.can_fire && let_go.mechanism_pull==1,"letting go at the back leaves the pump back and firing blocked");
    left.squeeze=1;tick();left.grip.position.z-=.09f;
    Require(tick().can_fire && ammo.loaded==2 && ammo.reserve==10,"holding again at the back and pushing forward finishes the cycle");
    ammo.loaded--;remaining--;auto fired=tick();
    Require(fired.phase==vr::ReloadPhase::NeedsRack,"the next shot needs the pump again");
    left.grip=vr::SpasPumpGrip(grasp,gun);released();left.squeeze=1;tick();left.grip.position.z-=.25f;
    Require(!tick().can_fire,"sliding forward without a back stroke never finishes a cycle");
    // A sloppy stroke: 85% back with the hand drifting 4 cm across the fore-end, past the end, then
    // most of the way forward, sounds the pull and the return once each.
    left.grip=vr::SpasPumpGrip(grasp,gun);released();left.squeeze=1;tick();
    uint8_t heard=0;int cocks=0;
    for(float z:{.03f,.06f,.07f,.12f,.16f,.10f,.05f,.02f}) {
        left.grip.position=vr::SpasPumpGrip(grasp,gun).position+vr::Vec3{.04f,-.02f,z};
        auto f=tick();heard|=f.sounds;cocks+=bool(f.sounds&vr::SoundCock);
    }
    Require(cocks==1 && heard==(vr::SoundCock|vr::SoundCockReturn) && vr::ReadWeapon().can_fire,
        "a sloppy, overshooting stroke finishes the cycle, sounding the pull and the return once each");
    ammo.reserve--;ammo.loaded++;tick(); // a round for the next shot
    ammo.loaded--;remaining--;
    Require(!tick().can_fire,"optional manual pumping still applies after a SPAS shot");
}
// Two-handed holding as players use it: brace, shoulder the gun (the hands' spacing changes),
// slide along the handguard and, on a pump gun, cycle after every shot without letting go.
static void CheckSupportSliding(const char* name,uint32_t id,vr::Ammunition ammo) {
    checking=name;
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={Turn({0,1,0},.4f),{.18f,1.3f,-.2f},true};left.grip={{},{-.25f,1.3f,-.4f},true};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,name,tracking,ammo);};
    auto first=tick();const auto& profile=first.profile;auto gun=first.aim;
    Require(profile.registered,"long guns are palm-registered");
    auto forward=[&](const vr::Pose& g) {return vr::Rotate(g.rotation,{0,0,-1});};
    auto barrel=forward(gun);
    left.grip={{},vr::Attach(gun,{{},profile.support_palm+vr::Vec3{.02f,-.01f,0},true}).position,true};left.squeeze=1;
    Require(tick().two_handed,"bracing at the support palm attaches");
    // Shoulder: the right hand comes back 15 cm along the barrel and 3 cm up; the left hand stays.
    for(int i=1;i<=5;i++) {
        right.grip.position=right.grip.position-barrel*.03f+vr::Vec3{0,.006f,0};right.aim.position=right.grip.position;
        auto f=tick();
        Require(f.two_handed,"shouldering the gun keeps the support hand attached");
        Require(vr::Dot(forward(f.aim),vr::Normalized(left.grip.position-right.grip.position-
            vr::Rotate(f.aim.rotation,{0,0,0})))>.95f,"the barrel still points through the support hand");
    }
    auto shouldered=tick();
    // Slide the support hand 8 cm back along the barrel over 1.6 s: the aim must not change, and a
    // ready pump must not take it for a stroke.
    int loaded=ammo.loaded;vr::WeaponFrame slid;
    for(int i=0;i<32;i++) {left.grip.position=left.grip.position-forward(shouldered.aim)*.0025f;slid=tick();}
    Require(slid.phase==vr::ReloadPhase::Ready && ammo.loaded==loaded,"sliding the hand along a ready pump does not cycle it");
    Require(slid.two_handed && vr::Dot(forward(slid.aim),forward(shouldered.aim))>.9999f,
        "sliding along the handguard keeps the aim");
    if(profile.pump) {
        Require(slid.manual_pump,"socketed pumps are cycled by hand after every shot by default");
        ammo.loaded--;auto fired=tick();
        Require(fired.phase==vr::ReloadPhase::NeedsRack && fired.two_handed && !fired.can_fire,
            "a shot needs the pump while the support hand keeps holding");
        Require(!fired.dry,"a fired shell waiting for the pump does not click the trigger");
        auto steady=fired.aim;
        left.grip.position=left.grip.position-forward(steady)*.09f;auto back=tick();
        Require(back.two_handed && back.mechanism_pull>.99f && !back.can_fire,"the back stroke keeps two-handed aim");
        left.grip.position=left.grip.position+forward(steady)*.09f;auto home=tick();
        Require(home.can_fire && home.two_handed && vr::Dot(forward(home.aim),forward(steady))>.9999f,
            "the forward stroke readies the gun without dropping the support or moving the aim");
        Require(!home.dry,"a pumped gun with a shell to fire does not click");
    }
    // A closed grip keeps hold wherever the hand goes, until it opens.
    left.grip.position=left.grip.position+vr::Vec3{.25f,-.2f,.15f};
    Require(tick().two_handed,"a closed grip keeps hold however far the hand drifts");
    left.squeeze=0;Require(!tick().two_handed,"releasing grip detaches the support");
}
// A braced long gun follows the left hand as it swings around the right one, up to 60 degrees off the right
// controller's aim; further, the gun stays there to 90 degrees, and then fades to the right hand's aim by 150, the hands
// folded back. It never jumps between them: steering that stopped at once past 60 degrees snapped the gun back.
static void CheckSteerLimit() {
    checking="BG1_AK1 steering limit";
    bool smoothing=vr::AimSmoothing();vr::SetAimSmoothing(false);
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.25f,1.3f,-.4f},true};
    vr::Ammunition ammo{30,60,30};
    auto tick=[&] {tracking.display_seconds+=1/60.;return vr::UpdateWeapon(106,"BG1_AK1",tracking,ammo);};
    auto first=tick();const auto& profile=first.profile;
    auto forward=[](const vr::Pose& g) {return vr::Rotate(g.rotation,{0,0,-1});};
    auto degrees=[](vr::Vec3 a,vr::Vec3 b) {return std::acos(std::clamp(vr::Dot(a,b),-1.f,1.f))*57.29578f;};
    left.grip={{},vr::Attach(first.aim,{{},profile.support_palm,true}).position,true};tick();left.squeeze=1;
    Require(tick().two_handed,"bracing at the support palm attaches");
    auto span=left.grip.position-right.grip.position;
    for(vr::Vec3 axis:{vr::Vec3{0,1,0},vr::Normalized({1,.3f,0})}) {
        vr::Vec3 last=forward(first.aim);float worst=0;bool held=true,followed=true,stayed=true,alone=true;
        for(int step=0;step<=175;step++) {
            float angle=step*.017453293f;
            left.grip.position=right.grip.position+vr::Rotate(Turn(axis,angle),span);
            auto f=tick();held&=f.two_handed;
            auto now=forward(f.aim);worst=std::max(worst,degrees(now,last));last=now;
            float off=degrees(now,forward(first.aim));
            if(step<=55) followed&=std::fabs(off-step)<1.5f;
            if(step>=62 && step<=88) stayed&=std::fabs(off-60)<1.5f;
            if(step>=160) alone&=off<.01f;
        }
        Require(held,"the closed grip keeps hold all the way round");
        Require(followed,"up to 55 degrees the gun follows the left hand");
        Require(stayed,"from 62 to 88 degrees the gun stays 60 degrees off the right hand's aim");
        Require(alone,"folded back past 160 degrees the right hand aims alone");
        Require(worst<2.f,"swinging the left hand a degree at a time never turns the gun more than 2");
        for(int step=175;step>=0;step--) {left.grip.position=right.grip.position+vr::Rotate(Turn(axis,step*.017453293f),span);tick();}
    }
    left.squeeze=0;tick();vr::SetAimSmoothing(smoothing);
    checking="";
}
// Guns whose native support hand is off them are braced too: the hand is drawn on the support
// point, the Uzi steers and a pistol keeps the shooting hand's aim.
static void CheckBracedOffNative(const char* name,uint32_t id) {
    checking=name;
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={Turn({0,1,0},.3f),{.18f,1.3f,-.2f},true};left.grip={{},{-.25f,1.1f,-.1f},true};
    vr::Ammunition ammo{20,40,20};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,name,tracking,ammo);};
    auto first=tick();
    vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.0279f,-.0398f,.0212f};rig.support_palm={-.2324f,-.4645f,.2983f};
    vr::PublishRig(rig);
    auto registered=tick();const auto profile=registered.profile;
    Require(profile.registered && profile.support && !profile.native_support,"the gun is braced away from its native support hand");
    auto on_point=[&](const vr::WeaponFrame& f) {return (f.left_hand.position-vr::Attach(f.aim,{{},profile.support_palm,true}).position).Length()<1e-5f;};
    left.grip={{},vr::Attach(registered.aim,{{},profile.support_palm+vr::Vec3{.03f,-.02f,0},true}).position,true};left.squeeze=1;
    auto braced=tick();
    Require(braced.two_handed && vr::Dot(vr::Rotate(braced.aim.rotation,{0,0,-1}),vr::Rotate(registered.aim.rotation,{0,0,-1}))>.99999f,
        "bracing attaches without an aim jump");
    Require(on_point(braced),"the drawn support hand sits on the support point, not at the controller");
    left.grip.position=left.grip.position+vr::Rotate(right.aim.rotation,{.06f,.04f,0});
    auto moved=tick();
    float turn=vr::Dot(vr::Rotate(moved.aim.rotation,{0,0,-1}),vr::Rotate(right.aim.rotation,{0,0,-1}));
    Require(moved.two_handed && on_point(moved) && (profile.steer ? turn<.999f:turn>.99999f),
        profile.steer ? "the support hand steers the gun":"a pistol keeps the shooting hand's aim");
    if(profile.support_grasp.valid) {
        // The player can roll the controller while braced without rolling the sparse native fingers
        // into the receiver. The authored hand follows the gun through the turn above.
        left.grip.rotation=Turn({0,0,1},2.4f);
        auto rolled=tick();
        auto expected=vr::Multiply(rolled.aim.rotation,profile.support_grasp.rotation);
        Require(rolled.two_handed && on_point(rolled) &&
            vr::Dot(vr::Rotate(rolled.left_hand.rotation,{0,1,0}),vr::Rotate(expected,{0,1,0}))>.99999f &&
            vr::Dot(vr::Rotate(rolled.left_hand.rotation,{0,0,-1}),vr::Rotate(expected,{0,0,-1}))>.99999f,
            "the Uzi support hand stays wrapped under the fore-end through controller roll and steering");
    }
    left.squeeze=0;auto released=tick();Require(!released.two_handed,"releasing grip lets go");
    if(profile.support_grasp.valid)
        Require((released.left_hand.position-left.grip.position).Length()<1e-5f &&
            vr::Dot(vr::Rotate(released.left_hand.rotation,{0,1,0}),vr::Rotate(left.grip.rotation,{0,1,0}))>.99999f,
            "releasing the Uzi restores the freely tracked support hand");
    checking="";
}
// A ready gun's action can be worked: it throws out the chambered round and feeds the next.
static void CheckChamberedRack(const char* name,uint32_t id) {
    checking=name;auto profile=vr::Profile(name);
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{10,20,profile.pistol ? 15:30};
    if(profile.pump) ammo={6,20,6};
    uint8_t heard=0;
    auto tick=[&] {tracking.display_seconds+=.05;auto f=vr::UpdateWeapon(id,name,tracking,ammo);heard|=f.sounds;return f;};
    auto first=tick();
    if(profile.rig_seat || (!profile.registered && !profile.pistol_grasp.enabled)) {
        // The rig reports the palms (BG1_RM1's, measured in the preview).
        vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.0251f,.0033f,.2425f};rig.support_palm={-.0185f,-.0411f,-.1536f};
        vr::PublishRig(rig);profile=tick().profile;
    }
    auto gun=tick().aim;
    if(!profile.pump) {
        const auto& rail=profile.rail;
        auto at=[&](float pull) {return gun.position+vr::Rotate(gun.rotation,rail.rest+rail.axis*(rail.travel*pull)+vr::Vec3{0,.02f,0});};
        left.grip={{},at(0),true};left.squeeze=1;
        auto grabbed=tick();
        Require(grabbed.slide_grabbed && !grabbed.two_handed,"gripping a ready gun's slide or bolt takes the action, not a two-handed hold");
        left.grip.position=at(.5f);Require(!tick().can_fire,"a slide pulled back is out of battery");
        heard=0;left.grip.position=at(1.1f);auto racked=tick();
        Require(racked.can_fire && ammo.loaded==9 && ammo.reserve==20 && heard==(vr::SoundCock|vr::SoundCockReturn),
            "racking a ready gun throws out the chambered round and sounds the action");
        ammo.loaded=0;left.squeeze=0;tick();left.grip.position=at(0);left.squeeze=1;tick();left.grip.position=at(1.1f);tick();
        Require(ammo.loaded==0,"racking an empty gun spends nothing");
    } else {
        left.grip={{},vr::Attach(gun,{{},profile.support_palm,true}).position,true};left.squeeze=1;
        Require(tick().two_handed,"bracing a ready pump");
        auto back=vr::Rotate(gun.rotation,profile.rail.axis);
        // The pump of a cocked gun is locked: a full stroke without the release does nothing.
        heard=0;
        for(int i=0;i<3;i++) {left.grip.position=left.grip.position+back*.03f;tick();}
        for(int i=0;i<3;i++) {left.grip.position=left.grip.position-back*.03f;tick();}
        Require(vr::ReadWeapon().phase==vr::ReloadPhase::Ready && ammo.loaded==6 && !heard,"a cocked pump is locked without its release");
        // Holding the release (A), a back stroke throws out the chambered shell.
        right.primary=true;tick();heard=0;bool thrown=false;
        for(int i=0;i<3;i++) {left.grip.position=left.grip.position+back*.03f;thrown|=tick().shell_out;}
        right.primary=false;
        auto opened=tick();
        Require(opened.phase==vr::ReloadPhase::NeedsRack && ammo.loaded==5 && heard==vr::SoundCock && thrown,
            "holding the release, a back stroke on a ready pump throws out the chambered shell");
        for(int i=0;i<3;i++) {left.grip.position=left.grip.position-back*.03f;tick();}
        Require(vr::ReadWeapon().can_fire && ammo.loaded==5 && heard==(vr::SoundCock|vr::SoundCockReturn),"the forward stroke feeds the next shell");
    }
    checking="";
}
// A seated magazine can be taken out by hand with its rounds, pushed back in, or dropped.
static void CheckMagazineByHand(const char* name,uint32_t id) {
    checking=name;
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{20,40,30};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,name,tracking,ammo);};
    auto first=tick();
    vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.0217f,-.0507f,.4689f};rig.support_palm={.0030f,-.0072f,.2035f};
    vr::PublishRig(rig);
    auto ready=tick();const auto profile=ready.profile;auto gun=ready.aim;
    auto hand_at=[&](float depth) {
        auto hand=vr::Detach(vr::SocketPose(profile.feed,gun,depth),profile.item_from_hand);hand.valid=true;return hand; // rig seats carry positions only
    };
    left.grip=hand_at(1);left.squeeze=0;tick();left.squeeze=1;
    auto taken=tick();
    Require(taken.phase==vr::ReloadPhase::FreshMagazine && taken.magazine_in_hand && !taken.two_handed && ammo.loaded==0 && ammo.reserve==40,
        "gripping the seated magazine takes it out with its rounds, not a two-handed hold");
    Require(tick().phase==vr::ReloadPhase::FreshMagazine,"a magazine just taken out is not pushed straight back");
    for(float depth:{.6f,.2f,.4f,.8f}) {left.grip=hand_at(depth);tick();}
    left.grip=hand_at(1.1f);tick();for(int i=0;i<4;i++) tick();
    Require(ammo.loaded==20 && ammo.reserve==40 && vr::ReadWeapon().phase==vr::ReloadPhase::Ready,"pushed back in, it brings back its own rounds");
    left.squeeze=0;tick();left.grip=hand_at(1);left.squeeze=1;tick();
    for(float depth:{.6f,0.f,-1.f}) {left.grip=hand_at(depth);tick();}
    left.grip.position=left.grip.position+vr::Vec3{-.2f,-.2f,0};tick();
    left.squeeze=0;auto dropped=tick();
    Require(dropped.phase==vr::ReloadPhase::Removed && dropped.magazine_dropping && ammo.loaded==0 && ammo.reserve==60,
        "dropped clear of the gun, it falls and its rounds go back to the pouch");
    checking="";
}
static void CheckMp5MagazineGrasp() {
    checking="MP5 curved magazine grasp";uint32_t id=950;
    for(auto gun_turn:{vr::Quat{},vr::Multiply(Turn({0,1,0},.4f),Turn({1,0,0},-.3f))})
    for(auto hand_turn:{vr::Quat{},Turn({0,1,0},.5235988f),Turn({0,1,0},-.5235988f),Turn({1,0,0},.4363323f)}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];right.grip=right.aim={gun_turn,{.18f,1.3f,-.2f},true};
        left.grip={{},{-.3f,1.1f,-.1f},true};vr::Ammunition ammo{20,40,30};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_MP1",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,true,true,true};
        rig.seat_at={0,-.0678f,.0061f};rig.action_at={0,.0641f,-.1066f};
        rig.rear_palm={.0219f,-.0605f,.1653f};rig.support_palm={-.0049f,-.0166f,-.0561f};vr::PublishRig(rig);
        auto ready=tick();auto seat=vr::SocketPose(ready.profile.feed,ready.aim,1);
        auto rotation=vr::Multiply(gun_turn,hand_turn);
        // A fist on the visible lower curve, not a wrist position derived from the attachment.
        auto contact=seat.position+vr::Rotate(gun_turn,{0,-.08f,-.07f});
        left.grip={rotation,contact-vr::Rotate(rotation,{.035f,.010f,-.080f}),true};tick();left.squeeze=1;
        auto taken=tick();Require(taken.magazine_in_hand && !taken.two_handed && ammo.loaded==0 && ammo.reserve==40,
            "gripping the MP5's lower curved body takes the magazine without reaching behind it");
    }
    checking="";
}
// Preserve the restored pickup region outside the measured MP5 and P90 grasps.
static void CheckMagazinePickupAngles() {
    uint32_t id=130;
    for(auto name:{"BG1_AK1","BG1_ASR"})
    for(auto gun_turn:{vr::Quat{},vr::Multiply(Turn({0,1,0},.4f),Turn({1,0,0},-.3f))})
    for(auto hand_turn:{Turn({0,1,0},1.0471976f),Turn({1,0,0},1.0471976f),Turn({0,1,0},-1.5707963f)})
    for(int placement=0;placement<3;placement++) {
        checking=name;
        vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
        auto& right=tracking.hands[1];auto& left=tracking.hands[0];
        right.aim=right.grip={gun_turn,{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
        vr::Ammunition ammo{60,180,60};++id;
        auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,name,tracking,ammo);};
        auto first=tick();
        vr::RigReport rig{first.generation,true,true,true};rig.seat_at=first.profile.magazine;rig.action_at=first.profile.mechanism;
        rig.rear_palm={.0217f,-.0507f,.4689f};rig.support_palm={.0030f,-.0072f,.2035f};vr::PublishRig(rig);
        auto ready=tick();auto seat=vr::SocketPose(ready.profile.feed,ready.aim,1);
        auto rotation=vr::Multiply(gun_turn,hand_turn);
        auto at=placement==0 ? seat.position-vr::Rotate(rotation,ready.profile.item_from_hand.position):
            vr::Detach(seat,ready.profile.item_from_hand).position;
        if(placement==2) at=seat.position+vr::Rotate(gun_turn,{0,-.50f,0});
        left.grip={rotation,at,true};tick();left.squeeze=1;auto taken=tick();
        if(placement==0)
            Require(taken.phase==vr::ReloadPhase::FreshMagazine && taken.magazine_in_hand && !taken.two_handed &&
                ammo.loaded==0 && ammo.reserve==180,"an angled hand carrying its magazine at the seat takes it out");
        else Require(!taken.magazine_in_hand && ammo.loaded==60,placement==1 ?
            "a fixed wrist hotspot alone does not pick up a magazine whose carried pivot misses the seat":
            "a distant hand does not pick up the magazine");
    }
    checking="";
}
// BG1_HVY's box comes off only from under its lifted feed cover, held as the native reload holds it, and the gun fires
// again once the cover is pushed shut. The seat, bolt and palms are the ones the preview's rig measures.
static void CheckFeedCover() {
    checking="BG1_HVY feed cover";
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{60,180,150};uint32_t id=1500;uint8_t heard=0;
    auto tick=[&] {tracking.display_seconds+=.05;auto f=vr::UpdateWeapon(id,"BG1_HVY",tracking,ammo);heard|=f.sounds;return f;};
    auto first=tick();
    vr::RigReport rig{first.generation,true,true,true};rig.seat_at={0,-.0895f,.3316f};rig.action_at={0,.0133f,.3529f};
    rig.rear_palm={.0219f,-.0946f,.4858f};rig.support_palm={-.0158f,-.0444f,.1884f};vr::PublishRig(rig);
    auto ready=tick();const auto profile=ready.profile;const auto gun=ready.aim;const auto& cover=profile.cover;
    Require(cover.enabled && ready.can_fire && !ready.dry && ready.cover_open==0,"the gun is drawn with its cover shut, ready to fire");
    // Its open right side is drawn as the left's mirror image, the seated box mirrored front to back across its middle.
    const auto seated_side=vr::OpenSidePlane(ready);const auto seated_box=vr::SocketPose(profile.feed,gun,1);
    const auto box_middle=vr::Relative(seated_box,{{},seated_side.magazine_point,true}).position;
    Require(seated_side.valid && !seated_side.replace && seated_side.magazine_valid &&
        (seated_side.magazine_point-vr::Attach(gun,{{},profile.feed.seated.position+profile.magazine_middle,true}).position).Length()<1e-4f &&
        vr::Dot(seated_side.magazine_normal,vr::Rotate(gun.rotation,{0,0,1}))>.9999f,
        "the gun's right side is its left's mirror image, and the seated box is mirrored front to back across its middle");
    // A hand carrying the box at the given depth of its well, turned from the native hold in the gun's frame.
    auto carrying=[&](float depth,vr::Quat turn) {
        auto at=vr::SocketPose(profile.feed,gun,depth);
        auto rotation=vr::Multiply(vr::Multiply(gun.rotation,turn),vr::Multiply(vr::Conjugate(gun.rotation),
            vr::Detach(at,profile.item_from_hand).rotation));
        return vr::Pose{rotation,at.position-vr::Rotate(rotation,profile.item_from_hand.position),true};
    };
    auto grab=[&](vr::Pose hand) {left.squeeze=0;left.grip=hand;tick();left.squeeze=1;return tick();};
    auto open=[&] {left.squeeze=0;tick();};
    // The native reload's hand on the shut cover's rear edge, and that hold carried through the cover's turn.
    const vr::Quat on_cover{.5804f,-.5761f,-.3022f,.4898f};
    auto rotation=vr::Multiply(gun.rotation,on_cover);
    const vr::Pose cover_hold=vr::Relative(gun,{rotation,vr::Attach(gun,{{},cover.edge,true}).position-vr::Rotate(rotation,cover.in_hand),true});
    auto on_edge=[&](float lifted) {return vr::Attach(vr::Attach(gun,vr::CoverTurn(cover,lifted)),cover_hold);};
    // The same hold on the cover's rear end, above the pistol grip, nearest the player.
    const vr::Pose rear_hold=vr::Relative(gun,{rotation,vr::Attach(gun,{{},cover.rear,true}).position-vr::Rotate(rotation,cover.in_hand),true});
    auto on_rear=[&](float lifted) {return vr::Attach(vr::Attach(gun,vr::CoverTurn(cover,lifted)),rear_hold);};

    auto held=grab(carrying(1,{}));
    Require(!held.magazine_in_hand && ammo.loaded==60 && held.cover_open==0,"under the shut cover the box stays on");
    open();
    // The bolt's grasp point is inside the receiver, 7 cm from the cover's rear edge.
    held=grab({gun.rotation,vr::Attach(gun,{{},profile.rail.rest,true}).position,true});
    Require(held.slide_grabbed && !held.cover_held,"a hand at the bolt takes the bolt, not the cover");
    open();
    held=grab(on_rear(0));left.grip=on_rear(.5f);held=tick();
    Require(held.cover_held && std::fabs(held.cover_open-.5f)<.01f,"the cover's rear end, above the pistol grip, lifts it too");
    left.grip=on_rear(.05f);held=tick();open();
    Require(held.cover_open==0 && !held.cover_held,"pushed back down from its rear end, it latches shut");
    held=grab(on_edge(0));
    Require(held.cover_held && !held.slide_grabbed && !held.two_handed && held.left_shape==vr::HandShape::Slide,
        "the native hold on the cover's rear edge takes hold of the cover");
    for(float lifted:{.2f,.5f,.8f,.97f}) {left.grip=on_edge(lifted);held=tick();}
    Require(held.cover_held && std::fabs(held.cover_open-.97f)<.01f && !held.can_fire && held.dry,
        "the cover follows the hand up about its hinge, and the gun can't fire with it up");
    auto drawn=vr::Attach(vr::Attach(gun,vr::CoverTurn(cover,held.cover_open)),vr::Relative(vr::Attach(gun,vr::CoverTurn(cover,0)),on_edge(0)));
    Require((held.left_hand.position-drawn.position).Length()<1e-4f,"the hand is drawn carried on the cover");
    open();held=tick();
    Require(held.cover_open==1 && !held.cover_held && held.phase==vr::ReloadPhase::Ready,"let go up, it springs fully open");
    // Up, the box comes out in the native hold however the hand is turned by 25 degrees, keeps its rounds and goes back.
    for(auto turn:{Turn({0,1,0},.44f),Turn({1,0,0},-.44f),Turn({0,0,1},.44f)}) {
        auto taken=grab(carrying(1,turn));
        Require(taken.phase==vr::ReloadPhase::FreshMagazine && taken.magazine_in_hand && !taken.two_handed &&
            ammo.loaded==0 && ammo.reserve==180,"under the lifted cover, the native hold takes the box out with its rounds");
        auto side=vr::OpenSidePlane(taken);
        auto turned=vr::Multiply(taken.magazine.rotation,vr::Conjugate(seated_box.rotation));
        Require(side.magazine_valid && (vr::Relative(taken.magazine,{{},side.magazine_point,true}).position-box_middle).Length()<1e-4f &&
            vr::Dot(side.magazine_normal,vr::Rotate(turned,vr::Rotate(gun.rotation,{0,0,1})))>.9999f,
            "the box in the hand carries its own mirror plane");
        for(float depth:{.6f,-.6f,-.2f,.4f,.8f}) {left.grip=carrying(depth,turn);tick();}
        left.grip=carrying(1.1f,turn);tick();for(int i=0;i<4;i++) tick();
        auto back=vr::ReadWeapon();
        Require(ammo.loaded==60 && ammo.reserve==180 && back.phase==vr::ReloadPhase::Ready && back.cover_open==1 && !back.can_fire,
            "pushed back up its well in the same hold, it brings back its rounds, and the cover stays up");
        open();
    }
    // Pulled well clear, the box is caught again 6 cm short of its well, 5 cm to the side and tilted 40 degrees, as
    // it comes up unseen under the gun, and pushed home.
    auto beside=[&](float depth,vr::Quat turn) {
        auto hand=carrying(depth,turn);hand.position=hand.position+vr::Rotate(gun.rotation,{.05f,0,0});return hand;
    };
    const auto tilt=Turn({1,0,0},.7f);
    grab(carrying(1,{}));left.grip=carrying(-.6f,{});tick();left.grip=carrying(-3,{});held=tick();
    Require(held.phase==vr::ReloadPhase::FreshMagazine && !held.magazine_guided,"pulled 15 cm down, the box is clear of its well");
    left.grip=beside(-1.2f,tilt);held=tick();
    Require(held.magazine_guided,"brought up short of its well, wide and tilted, the box is caught");
    Require(held.magazine.valid && held.left_hand.valid && (held.magazine.position-vr::SocketPose(profile.feed,gun,1).position).Length()>.04f &&
        (vr::Detach(held.magazine,profile.item_from_hand).position-held.left_hand.position).Length()<1e-3f,
        "caught, it stays short of its well, the hand drawn on it");
    for(float depth:{-.6f,.2f,.6f,1.1f}) {left.grip=beside(depth,tilt);tick();}
    for(int i=0;i<4;i++) tick();
    Require(ammo.loaded==60 && vr::ReadWeapon().phase==vr::ReloadPhase::Ready,"and pushed up, it goes home");
    open();
    Require(std::string(vr::ReloadHint(vr::ReadWeapon()) ? vr::ReloadHint(vr::ReadWeapon()):"")=="CLOSE THE COVER",
        "a loaded gun with its cover up asks for it to be shut");
    // Dropped short of 30% of its swing it falls shut; pushed down within 8% it latches.
    heard=0;held=grab(on_edge(1));
    for(float lifted:{.7f,.4f,.2f}) {left.grip=on_edge(lifted);held=tick();}
    Require(held.cover_held && !held.can_fire,"held down part way, it isn't shut");
    left.grip=on_edge(.05f);held=tick();
    Require(held.cover_open==0 && !held.cover_held && held.can_fire && (heard&vr::SoundClose),
        "pushed down, the cover latches shut with its sound and the hand comes off it");
    open();
    held=grab(on_edge(0));left.grip=on_edge(.2f);tick();open();held=tick();
    Require(held.cover_open==0 && held.can_fire,"lifted 20% and let go, it drops shut");
    held=grab(on_edge(0));left.grip=on_edge(.5f);tick();open();held=tick();
    Require(held.cover_open==1 && !held.can_fire,"lifted half way and let go, it springs open");
    held=grab(on_edge(1));for(float lifted:{.6f,.2f,.0f}) {left.grip=on_edge(lifted);held=tick();}
    open();left.grip={{},{-.3f,1.0f,-.1f},true};tick();
    // Held A ejects the box as on the other guns, opening the cover.
    right.primary=true;for(int i=0;i<10;i++) held=tick();right.primary=false;held=tick();
    Require(held.phase==vr::ReloadPhase::Removed && held.cover_open==1 && held.magazine_dropping && ammo.loaded==0 && ammo.reserve==240,
        "held A opens the cover and drops the box, its rounds back in the pouch");
    // An empty gun's hints walk through the cover.
    vr::Ammunition empty{0,180,150};
    auto dry=vr::UpdateWeapon(1501,"BG1_HVY",tracking,empty);
    Require(dry.dry && std::string(vr::ReloadHint(dry) ? vr::ReloadHint(dry):"")=="LIFT THE COVER","an empty gun asks for its cover to be lifted first");
    left.squeeze=0;left.grip={{},{-.3f,1.0f,-.1f},true};checking="";
}
// The P90's magazine lies on top of the gun: it goes back on from above, held under the fist, so the hand
// stays above it instead of inside the gun.
static void CheckTopMagazine() {
    checking="BG1_P90";auto profile=vr::Profile("BG1_P90");
    Require(profile.feed.open.valid && profile.feed.seated.valid,"P90 socket targets remain valid rendered poses");
    auto axis=vr::SocketAxis(profile.feed);
    Require(profile.magazine_by_hand && axis.z<-.8f && axis.y<-.4f,"its magazine goes on along the top, forward and down");
    Require(vr::Detach(profile.feed.seated,profile.item_from_hand).position.y>profile.feed.seated.position.y+.03f,
        "the hand holding it seated is above it");
    vr::Pose palm_down{Turn({0,0,1},-1.5707963f),{-.2f,1.3f,-.4f},true};
    auto carried=vr::Attach(palm_down,profile.item_from_hand);
    Require(vr::Rotate(carried.rotation,{0,0,-1}).x<-.999f && vr::Rotate(carried.rotation,{0,1,0}).y>.999f,
        "a fresh P90 magazine lies flat with its feed end left in a palm-down hand");
    Require((vr::Attach(carried,{{},{0,0,.145f},true}).position-
             vr::Attach(palm_down,{{},profile.p90_grasp.fist,true}).position).Length()<1e-5f,
        "the horizontal P90 grasp keeps the body centre in the fingers");
    // Slid forward along the top, or lowered onto it from above, in a hand rolled 60 degrees, it goes in.
    auto load=[&](uint32_t id,vr::Vec3 from) {
        vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
        auto& right=tracking.hands[1];auto& left=tracking.hands[0];
        right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
        vr::Ammunition ammo{0,100,50};
        auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_P90",tracking,ammo);};
        auto gun=tick().aim;
        right.primary=true;for(int i=0;i<9;i++) tick();right.primary=false;tick();
        left.grip={{},{-.24f,1.12f,.1f},true};left.squeeze=0;tick();left.squeeze=1;
        Require(tick().phase==vr::ReloadPhase::FreshMagazine,"a fresh magazine is taken");
        auto rolled=Turn({0,0,1},1.05f);
        for(int i=0;i<=20;i++) {
            vr::Pose item{rolled,vr::Attach(gun,{{},profile.feed.seated.position+from*(1-i/20.f),true}).position,true};
            left.grip=vr::Detach(item,profile.item_from_hand);tick();
        }
        for(int i=0;i<6;i++) tick();
        return ammo.loaded;
    };
    Require(load(108,{0,.01f,.16f})==50,"slid forward along the top, it goes in");
    Require(load(109,{0,.10f,0})==50,"lowered from above, it goes in");
    checking="";
}
// P90 pickup follows physical fist contact, and its removed magazine follows the
// controller until a deliberate return to the loading path.
static void CheckP90MagazineHandling() {
    checking="P90 body grasp and extraction";
    uint32_t id=900;
    for(auto gun_turn:{vr::Quat{},vr::Multiply(Turn({0,1,0},.4f),Turn({1,0,0},-.3f))})
    for(auto hand_turn:{vr::Quat{},Turn({0,1,0},1.0471976f),Turn({1,0,0},-.7853982f),Turn({0,0,1},-1.5707963f)}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];
        right.grip=right.aim={gun_turn,{.18f,1.32f,-.32f},true};left.grip={{},{-.3f,1.1f,-.15f},true};
        vr::Ammunition ammo{100,300,100};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_P90",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,true,true,true};
        rig.seat_at={0,.0757f,-.0871f};rig.action_at={0,.0749f,-.0516f};
        rig.rear_palm={.0219f,-.0330f,.0814f};rig.support_palm={-.0212f,-.0421f,-.0560f};vr::PublishRig(rig);
        auto ready=tick();auto seat=vr::SocketPose(ready.profile.feed,ready.aim,1);const auto grasp=ready.profile.p90_grasp;
        auto rotation=vr::Multiply(gun_turn,hand_turn);
        auto contact=vr::Attach(seat,{{},{0,0,.145f},true}).position;
        auto start=contact-vr::Rotate(rotation,grasp.fist);left.grip={rotation,start,true};tick();left.squeeze=1;auto f=tick();
        auto on_controller=[&](const vr::WeaponFrame& v) {
            return (v.left_hand.position-left.grip.position).Length()<1e-5f &&
                vr::Dot(vr::Rotate(v.left_hand.rotation,{0,1,0}),vr::Rotate(left.grip.rotation,{0,1,0}))>.99999f;
        };
        Require(f.magazine_in_hand && ammo.loaded==0 && ammo.reserve==300 && !f.two_handed,
            "P90 magazine body contact takes the magazine with yawed, pitched and palm-down hands");
        Require(f.magazine.valid && f.held.valid && !f.magazine_guided && on_controller(f) &&
            (f.magazine.position-seat.position).Length()<1e-5f &&
            vr::Dot(vr::Rotate(f.magazine.rotation,{0,1,0}),vr::Rotate(seat.rotation,{0,1,0}))>.99999f,
            "P90 pickup preserves the seated magazine pose and the controller wrist without a snap");
        for(float lift:{.04f,.08f,.12f,.11f}) {
            auto shift=vr::Rotate(gun_turn,{0,lift,0});left.grip.position=start+shift;f=tick();
            Require(!f.magazine_guided && on_controller(f) &&
                (f.magazine.position-seat.position-shift).Length()<1e-5f,
                "P90 extraction and a 1 cm inward wobble stay free of loading guidance");
        }
        left.grip.position=start+vr::Rotate(gun_turn,{0,.05f,0});f=tick();
        Require(f.magazine_guided,"a deliberate P90 return engages the insertion socket");
        left.grip.position=start;tick();left.squeeze=0;for(int i=0;i<6;i++) f=tick();
        Require(f.phase==vr::ReloadPhase::Ready && ammo.loaded==100 && ammo.reserve==300,
            "reinserting the P90 magazine restores its own rounds exactly once");
        // Taking hold and opening again without lifting leaves it seated.
        left.grip={rotation,start,true};tick();left.squeeze=1;tick();left.squeeze=0;f=tick();
        Require(f.phase==vr::ReloadPhase::Ready && ammo.loaded==100 && ammo.reserve==300 && !f.magazine_dropping,
            "letting go of a P90 magazine that has not been lifted leaves it seated");
        // A dropped magazine returns its rounds, and the next pouch item has a fresh grasp.
        left.squeeze=1;tick();left.grip.position=start+vr::Rotate(gun_turn,{0,.15f,0});tick();left.squeeze=0;f=tick();
        Require(f.phase==vr::ReloadPhase::Removed && f.magazine_dropping && ammo.loaded==0 && ammo.reserve==400,
            "dropping an extracted P90 magazine returns its rounds once");
        left.grip={{},{-.24f,1.12f,.10f},true};tick();left.squeeze=1;f=tick();
        auto fresh=vr::Attach(left.grip,ready.profile.item_from_hand);
        Require(f.magazine_in_hand && (f.held.position-fresh.position).Length()<1e-5f,
            "a fresh P90 pouch magazine does not inherit the removed magazine's grasp");
    }
    // The P90 body grasp leaves both the neighbouring bolt and the native foregrip available.
    for(auto offset:{vr::Vec3{},vr::Vec3{0,-.02f,0},vr::Vec3{0,0,.02f}}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];right.grip=right.aim={{},{.18f,1.32f,-.32f},true};
        left.grip={{},{-.3f,1.1f,-.15f},true};vr::Ammunition ammo{100,300,100};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_P90",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,true,true,true};rig.seat_at={0,.0757f,-.0871f};
        rig.action_at={0,.0749f,-.0516f};rig.rear_palm={.0219f,-.0330f,.0814f};rig.support_palm={-.0212f,-.0421f,-.0560f};vr::PublishRig(rig);
        auto f=tick();left.grip={{},vr::Attach(f.aim,{{},f.profile.rail.rest+offset,true}).position,true};tick();left.squeeze=1;f=tick();
        Require(f.slide_grabbed && !f.magazine_in_hand && ammo.loaded==100,
            "a P90 bolt grasp with a 2 cm miss does not take the magazine");
        left.squeeze=0;tick();left.grip={{},vr::Attach(f.aim,{{},f.profile.support_palm,true}).position,true};tick();left.squeeze=1;f=tick();
        Require(f.two_handed && !f.magazine_in_hand,"the P90 native foregrip stays available");
    }
    checking="";
}
static void CheckSniperContacts() {
    checking="sniper magazine and fingertip bolt contact";uint32_t id=1200;const vr::SniperGrasp grasp;
    for(auto turn:{vr::Quat{},vr::Multiply(Turn({0,1,0},.5f),Turn({1,0,0},-.3f))})
    for(auto hand_turn:{vr::Quat{},Turn({0,1,0},-.5f),Turn({1,0,0},.4f),Turn({0,0,1},-.5f)}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];right.grip=right.aim={turn,{.18f,1.32f,-.32f},true};
        left.grip={{},{-.3f,1.1f,-.15f},true};vr::Ammunition ammo{5,15,5};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_SNR",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,true,true,true};rig.seat_at={0,-.0198f,.3110f};
        rig.action_at={0,.0321f,.3764f};rig.rear_palm={.0292f,-.0515f,.4770f};rig.support_palm={-.0167f,-.0383f,.2279f};vr::PublishRig(rig);
        auto ready=tick();auto gun=ready.aim;auto rotation=vr::Multiply(turn,hand_turn);
        auto handle=vr::Attach(gun,{{},rig.action_at+vr::Vec3{-.025f,-.001f,-.028f},true}).position;
        // Fingertips may stay 3 cm outside the visible left face; the wrist stays well clear.
        auto start=handle+vr::Rotate(turn,{-.03f,0,0})-vr::Rotate(rotation,grasp.fingertip);
        left.grip={rotation,start,true};tick();left.squeeze=1;auto grabbed=tick();
        Require(grabbed.slide_grabbed && !grabbed.magazine_in_hand && !grabbed.two_handed && ammo.loaded==5,
            "a sniper fingertip reach beside the handle takes the bolt instead of the magazine");
        Require((grabbed.left_hand.position-left.grip.position).Length()<1e-5f && (start-handle).Length()>.10f,
            "the sniper bolt can be held with the controller wrist outside the receiver");
        left.grip.position=start+vr::Rotate(turn,{0,0,.10f});auto full=tick();
        Require(full.can_fire && ammo.loaded==4 && ammo.reserve==15,"optional fingertip racking ejects exactly one sniper round");
        left.squeeze=0;left.grip.position=start;tick();ammo.loaded--;tick();left.squeeze=1;tick();
        left.grip.position=start+vr::Rotate(turn,{0,0,.10f});full=tick();
        Require(full.can_fire && full.shell_out && ammo.loaded==3,"required sniper racking uses the same fingertip reach without a second live-round cost");
        left.squeeze=0;tick();
        auto seat=vr::SocketPose(ready.profile.feed,gun,1);
        auto high=seat.position+vr::Rotate(turn,{0,.04f,0});
        left.grip={rotation,high-vr::Rotate(rotation,grasp.palm),true};tick();left.squeeze=1;auto missed=tick();
        Require(!missed.magazine_in_hand && ammo.loaded==3,"a high hand near the sniper receiver cannot grab through the magazine's top");
        left.squeeze=0;tick();auto body=seat.position+vr::Rotate(turn,{0,-.028f,.004f});
        left.grip={rotation,body-vr::Rotate(rotation,grasp.palm),true};tick();left.squeeze=1;auto magazine=tick();
        Require(magazine.magazine_in_hand && !magazine.slide_grabbed && ammo.loaded==0 && ammo.reserve==15,
            "the exposed sniper magazine body remains easy to take with turned hands");
    }
    checking="";
}
static void CheckEmptyRegistration() {
    checking="empty weapon registration";
    vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
    t.hands[1].aim=t.hands[1].grip={Turn({0,1,0},.4f),{.18f,1.3f,-.2f},true};
    t.hands[0].grip={{},{-.3f,1,-.1f},true};
    for(auto name:{"BG1_SNR","BG1_MP1","BG1_P90"}) {
        vr::Ammunition ammo{0,0,5};
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(1300,name,t,ammo);};
        auto first=tick();vr::RigReport palms{first.generation,false,false,true};
        palms.rear_palm={.03f,-.05f,.45f};palms.support_palm={0,-.03f,.20f};vr::PublishRig(palms);
        auto empty=tick();
        Require(empty.profile.registered &&
                (vr::Attach(empty.aim,{{},palms.rear_palm,true}).position-t.hands[1].grip.position).Length()<1e-5f,
                "empty guns accept a palm-only report and stay on the shooting hand");
        Require(ammo.loaded==0 && ammo.reserve==0,"placing an empty gun never supplies ammunition");
        auto full=palms;full.action=true;full.action_at={-.02f,.05f,.31f};vr::PublishRig(full);
        auto measured=tick();
        Require((measured.profile.mechanism-full.action_at).Length()<1e-5f,
                "early palm registration does not consume the later action calibration");
        if(name!=std::string("BG1_MP1")) {
            full.action_at.x+=.1f;vr::PublishRig(full);
            Require((tick().profile.mechanism-measured.profile.mechanism).Length()<1e-5f,
                    "sniper and P90 actions still freeze after their own calibration");
        }
        vr::Ammunition other{15,30,15};vr::UpdateWeapon(1301,"BG1_PST",t,other);
        auto returned=tick();
        Require(!returned.profile.registered,"a switched weapon rejects the previous generation's report");
        palms.generation=returned.generation;vr::PublishRig(palms);
        Require(tick().profile.registered && ammo.loaded==0,"an empty switched-back gun can register again");
    }
    checking="";
}
// The rig measures a gun's well and action only while it is loaded and at rest, so one switched back to empty
// keeps what its last draw measured instead of the profile's guess.
static void CheckEmptySwitchKeepsSeat() {
    checking="empty switch-back keeps the measured well";
    vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
    t.hands[1].aim=t.hands[1].grip={{},{.18f,1.3f,-.2f},true};
    t.hands[0].grip={{},{-.3f,1,-.1f},true};
    vr::Ammunition ammo{30,60,30};
    auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(1400,"BG1_ASR",t,ammo);};
    auto loaded=tick();
    vr::RigReport rig{loaded.generation,true,true,true};
    rig.seat_at={.004f,-.071f,-.152f};rig.action_at={.031f,.046f,.019f};
    rig.rear_palm={.022f,-.079f,.248f};rig.support_palm={.003f,-.035f,0};vr::PublishRig(rig);
    auto measured=tick();
    Require((measured.profile.magazine-rig.seat_at).Length()<1e-5f,"a loaded gun takes its well from the rig");
    vr::Ammunition other{15,30,15};vr::UpdateWeapon(1401,"BG1_PST",t,other);
    ammo.loaded=0;
    auto returned=tick();
    vr::RigReport palms{returned.generation,false,false,true};palms.rear_palm=rig.rear_palm;palms.support_palm=rig.support_palm;
    vr::PublishRig(palms);
    auto empty=tick();
    Require(empty.generation!=measured.generation,"switching back draws the gun again");
    Require((empty.profile.magazine-rig.seat_at).Length()<1e-5f &&
            (empty.profile.feed.seated.position-measured.profile.feed.seated.position).Length()<1e-5f,
            "an empty switched-back gun keeps its measured well");
    Require((empty.profile.mechanism-rig.action_at).Length()<1e-5f,"and its measured action");
    checking="";
}
static void CheckSniperEveryShot() {
    checking="sniper bolt after every shot";
    Require(vr::Profile("BG1_SNR").bolt_action,"the sniper rifle cycles by hand after each shot");
    Require(vr::Profile("BG1_SNR").eject_right && vr::Profile("BG1_AK1").eject_right && !vr::Profile("BG1_SMG").eject_right,
        "the sniper rifle and AK have their cases thrown out of the right side, the Uzi as the game throws them");
    {
        vr::WeaponFrame ak;ak.profile=vr::Profile("BG1_AK1");ak.aim={{},{.1f,1.4f,-.4f},true};
        vr::WeaponFrame sniper=ak;sniper.profile=vr::Profile("BG1_SNR");
        auto drawn=vr::OpenSidePlane(ak),added=vr::OpenSidePlane(sniper);
        Require(drawn.valid && drawn.replace && ak.profile.mirrored_part==1 && added.valid && !added.replace,
            "the AK's gun part is drawn only mirrored; the sniper rifle's mirror image is added to it");
    }
    for(auto name:{"BG1_AK1","BG1_MP1","BG1_P90","BG1_SMG","BG1_SHG"})
        Require(!vr::Profile(name).bolt_action,"other weapons keep their existing cycling rules");
    vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
    auto& right=t.hands[1];auto& left=t.hands[0];right.grip=right.aim={{},{.18f,1.32f,-.32f},true};
    left.grip={{},{-.3f,1.1f,-.15f},true};vr::Ammunition ammo{3,9,3};
    auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(1100,"BG1_SNR",t,ammo);};
    auto first=tick();vr::RigReport rig{first.generation,true,true,true};
    rig.seat_at=first.profile.magazine;rig.action_at=first.profile.mechanism;
    rig.rear_palm={.02f,-.04f,.60f};rig.support_palm={0,-.02f,.30f};vr::PublishRig(rig);
    auto ready=tick();auto gun=ready.aim;auto rest=ready.profile.rail.rest;
    auto hand=[&](float pull) {
        auto pose=vr::Attach(gun,{{},rest+ready.profile.rail.axis*(ready.profile.rail.travel*pull),true});
        pose.position=pose.position-vr::Rotate(pose.rotation,vr::SniperGrasp{}.fingertip);return pose;
    };
    left.grip=vr::Attach(gun,{{},ready.profile.support_palm,true});tick();left.squeeze=1;
    Require(tick().two_handed,"the sniper can be braced before firing");
    ammo.loaded--;right.trigger=1;auto shot=tick();
    Require(shot.phase==vr::ReloadPhase::NeedsRack && !shot.can_fire && shot.two_handed && !shot.shell_out,
        "a sniper shot blocks firing, keeps support and leaves its fired case for the bolt");
    Require(!shot.dry,"a fired case waiting for the sniper bolt does not click the trigger");
    for(int i=0;i<40;i++) Require(!tick().can_fire && ammo.loaded==2,"waiting with the sniper trigger held does not bypass its bolt");
    left.squeeze=0;left.grip=hand(0);tick();left.squeeze=1;tick();left.grip=hand(.5f);
    Require(!tick().can_fire && ammo.loaded==2,"a partial sniper pull does not chamber a round or spend another one");
    left.squeeze=0;tick();t.focused=false;tick();t.focused=true;
    Require(!tick().can_fire,"pausing or losing tracking does not clear the sniper's pending bolt");
    auto rack=[&] {
        left.squeeze=0;left.grip=hand(0);tick();left.squeeze=1;tick();left.grip=hand(1.1f);return tick();
    };
    auto cycled=rack();Require(cycled.can_fire && cycled.shell_out && ammo.loaded==2 && ammo.reserve==9,
        "the sniper rack ejects the spent case and enables firing without losing a second round");
    Require(!tick().shell_out,"the sniper spent-case event fires exactly once");
    right.trigger=0;left.squeeze=0;left.grip={{},{-.3f,1.1f,-.15f},true};tick();ammo.loaded--;tick();
    Require(!vr::ReadWeapon().can_fire,"the next sniper shot requires another rack");
    Require(rack().can_fire && ammo.loaded==1,"a second sniper cycle preserves the remaining round");
    left.squeeze=0;left.grip={{},{-.3f,1.1f,-.15f},true};tick();ammo.loaded=0;
    auto last=tick();Require(!last.can_fire && !last.dry,"the last sniper shot still leaves a pending spent case, without a click");
    right.primary=true;for(int i=0;i<9;i++) tick();right.primary=false;auto removed=tick();
    Require(removed.phase==vr::ReloadPhase::Removed,"the sniper magazine can be ejected before cycling the last spent case");
    left.grip={{},{-.24f,1.12f,.10f},true};tick();left.squeeze=1;
    Require(tick().magazine_in_hand,"a fresh sniper magazine can be taken while its case awaits the bolt");
    for(float depth:{-.5f,0.f,.5f,1.1f}) {
        left.grip=vr::Detach(vr::SocketPose(ready.profile.feed,gun,depth),ready.profile.item_from_hand);left.grip.valid=true;tick();
    }
    for(int i=0;i<6;i++) tick();
    Require(vr::ReadWeapon().phase==vr::ReloadPhase::NeedsRack && ammo.loaded==3 && ammo.reserve==6,
        "replacing the sniper magazine cannot skip the pending bolt or spend rounds twice");
    Require(rack().can_fire && ammo.loaded==3 && ammo.reserve==6,"cycling after the last-shot reload keeps every fresh round");
    checking="";
}
static void CheckUziBoltRest() {
    checking="Uzi bolt rest";uint32_t id=1000;
    for(auto turn:{vr::Quat{},Turn({0,1,0},.5f)}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];right.aim=right.grip={turn,{.18f,1.32f,-.32f},true};
        left.grip={{},{-.3f,1.1f,-.15f},true};vr::Ammunition ammo{90,270,90};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_SMG",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,false,true,true};
        rig.rear_palm={.0279f,-.0398f,.0212f};rig.support_palm={-.2324f,-.4645f,.2983f};
        vr::Vec3 rest{-.0252f,.0545f,-.0757f};
        // Native action reports during a reload/rack are not resting grasp targets.
        for(auto shift:{vr::Vec3{0,0,.10f},vr::Vec3{0,-.04f,-.06f}}) {
            rig.action_at=rest+shift;vr::PublishRig(rig);auto ready=tick();
            auto before=ammo.loaded;
            Require((ready.profile.rail.rest-rest).Length()<1e-5f,"transient Uzi action reports do not move its resting bolt target");
            auto start=vr::Attach(ready.aim,{{},rest+vr::Vec3{.01f,.01f,-.02f},true}).position;
            left.grip={turn,start,true};left.squeeze=0;tick();left.squeeze=1;auto grabbed=tick();
            Require(grabbed.slide_grabbed && !grabbed.two_handed,"the Uzi bolt stays available beside the rearward support grasp");
            left.grip.position=start+vr::Rotate(turn,{0,0,.10f});tick();left.squeeze=0;auto done=tick();
            Require(done.can_fire && ammo.loaded==before-1 && ammo.reserve==270,
                "the Uzi completes its rack from the fixed resting target");
            before=ammo.loaded;
            left.grip={turn,vr::Attach(done.aim,{{},done.profile.support_palm,true}).position,true};tick();left.squeeze=1;
            Require(tick().two_handed && ammo.loaded==before,"the Uzi's rear handguard remains a separate support grasp");
            left.squeeze=0;tick();
        }
        Require(ammo.loaded==88,"two Uzi racks eject exactly two rounds despite changing native reports");
    }
    checking="";
}
static void CheckP90GripChoice() {
    checking="P90 bolt and support choice";uint32_t id=1120;
    const vr::Vec3 reaches[]={{-.025f,.025f,.005f},{-.04f,.03f,0},{-.02f,.04f,.005f},
        {},{.03f,0,0},{-.03f,0,0},{0,.03f,0},{0,-.03f,0},{0,0,.03f},{0,0,-.03f},{-.02f,.02f,0}};
    for(auto turn:{vr::Quat{},vr::Multiply(Turn({0,1,0},.7f),Turn({1,0,0},-.4f))})
    for(int choice=0;choice<11;choice++) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];right.aim=right.grip={turn,{.18f,1.32f,-.32f},true};
        left.grip={{},{-.3f,1.1f,-.15f},true};vr::Ammunition ammo{100,300,100};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_P90",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,true,true,true};rig.seat_at={0,.0757f,-.0871f};
        rig.action_at={0,.0749f,-.0516f};rig.rear_palm={.0219f,-.0330f,.0814f};rig.support_palm={-.0212f,-.0421f,-.0560f};vr::PublishRig(rig);
        auto ready=tick();auto gun=ready.aim;auto rest=ready.profile.rail.rest;
        auto start=vr::Attach(gun,{{},ready.profile.support_palm+reaches[choice],true}).position;
        left.grip={turn,start,true};tick();left.squeeze=1;auto grabbed=tick();
        if(choice<3) {
            Require(grabbed.slide_grabbed && !grabbed.two_handed && !grabbed.magazine_in_hand,
                "an upper-left P90 reach selects optional racking even when closer to the foregrip");
            left.grip.position=start+vr::Rotate(turn,{0,0,.10f});auto full=tick();
            Require(full.can_fire && ammo.loaded==99 && ammo.reserve==300,
                "an assisted optional P90 rack ejects exactly one live round");
        } else {
            Require(grabbed.two_handed && !grabbed.slide_grabbed && ammo.loaded==100,
                "P90 reaches within 3 cm of the support palm reliably brace the gun");
            left.grip.position=vr::Attach(gun,{{},rest,true}).position;
            Require(tick().two_handed && ammo.loaded==100,"a held P90 brace does not turn into a rack when the hand drifts");
            left.squeeze=0;tick();left.squeeze=1;
            Require(tick().slide_grabbed && !vr::ReadWeapon().two_handed,"opening and closing at the P90 handle deliberately changes grasp");
        }
        rig.action_at=rig.action_at+vr::Vec3{0,-.04f,.08f};vr::PublishRig(rig);left.squeeze=0;auto settled=tick();
        Require((settled.profile.rail.rest-rest).Length()<1e-5f,
            "native P90 action poses do not drag the calibrated handle target towards the support grip");
    }
    checking="";
}
static void CheckP90ChargingHandle() {
    checking="P90 exposed charging handle";uint32_t id=980;
    for(auto turn:{vr::Quat{},vr::Multiply(Turn({0,1,0},.4f),Turn({1,0,0},-.3f))})
    for(auto miss:{vr::Vec3{},vr::Vec3{-.06f,0,0},vr::Vec3{0,-.03f,0},vr::Vec3{0,.03f,0},vr::Vec3{0,0,-.03f}}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];right.grip=right.aim={turn,{.18f,1.32f,-.32f},true};
        left.grip={{},{-.3f,1.1f,-.15f},true};vr::Ammunition ammo{100,300,100};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_P90",t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,true,true,true};rig.seat_at={0,.0757f,-.0871f};
        rig.action_at={0,.0749f,-.0516f};rig.rear_palm={.0219f,-.0330f,.0814f};rig.support_palm={-.0212f,-.0421f,-.0560f};vr::PublishRig(rig);
        auto ready=tick();auto gun=ready.aim;
        // The measured handle front is left of and below its native pivot. Keep
        // the fist there and the wrist outside the gun, including imprecise reaches.
        auto contact=vr::Attach(gun,{{},rig.action_at+vr::Vec3{-.025f,-.035f,-.050f},true}).position;
        auto start=contact-vr::Rotate(turn,{.035f,.010f,-.080f})+vr::Rotate(turn,miss);
        left.grip={turn,start,true};tick();left.squeeze=1;auto grabbed=tick();
        Require(grabbed.slide_grabbed && !grabbed.magazine_in_hand && !grabbed.two_handed && ammo.loaded==100,
            "the P90 handle is grasped from outside the gun with 3 cm misses or 6 cm outward clearance");
        Require((grabbed.left_hand.position-left.grip.position).Length()<1e-5f && grabbed.mechanism_pull<.001f,
            "taking the P90 handle preserves the controller wrist and starts its stroke at zero");
        left.grip.position=start+vr::Rotate(turn,{0,0,.04f});auto half=tick();
        Require(half.slide_grabbed && std::fabs(half.mechanism_pull-.5f)<.001f && ammo.loaded==100,
            "the P90 keeps its 8 cm stroke and does not eject on a partial pull");
        left.squeeze=0;tick();Require(ammo.loaded==100,"letting go partway through the P90 stroke keeps its round");
        left.grip.position=start;tick();left.squeeze=1;tick();left.grip.position=start+vr::Rotate(turn,{0,0,.10f});auto full=tick();
        Require(full.can_fire && !full.magazine_in_hand && ammo.loaded==99 && ammo.reserve==300 && full.shell_out,
            "a complete P90 rack ejects exactly one chambered round without taking its magazine");
        for(int i=0;i<4;i++) tick();
        Require(ammo.loaded==99 && (vr::ReadWeapon().profile.rail.rest-(rig.action_at+vr::Vec3{-.060f,-.045f,.030f})).Length()<1e-5f,
            "rig refinement preserves the P90 handle offset without accumulating it or repeating ejection");
    }
    checking="";
}
// A magazine that drops free on its button stays in the gun when gripped.
static void CheckMagazineByButton(const char* name,uint32_t id) {
    checking=name;auto profile=vr::Profile(name);
    Require(!profile.magazine_by_hand,"this gun's magazine is ejected with its button");
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{10,20,20};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,name,tracking,ammo);};
    auto gun=tick().aim;
    left.grip=vr::Detach(vr::SocketPose(profile.feed,gun,1),profile.item_from_hand);left.grip.valid=true;left.squeeze=0;tick();left.squeeze=1;
    auto gripped=tick();
    Require(gripped.phase==vr::ReloadPhase::Ready && ammo.loaded==10,"gripping its seated magazine leaves it in the gun");
    checking="";
}
// The suppressor on the chest stays there while the head looks around or nods, follows the body as it turns on
// the spot, and is found in front of the head when looking down for it.
static void CheckChest() {
    checking="chest";
    auto hold=[](float head,float pitch,float seconds) {float body=0;for(float t=0;t<seconds;t+=1/60.f) body=vr::BodyYaw(body,head,pitch,1/60.f);return body;};
    Require(hold(.3f,0,.3f)<.05f,"a glance aside for a third of a second hardly turns the body");
    Require(std::fabs(vr::BodyYaw(0,1.2f,0,0)-.68f)<1e-4f && std::fabs(vr::BodyYaw(0,-1.2f,0,0)+.68f)<1e-4f,
        "the body is dragged along once the head is more than 30 degrees off it");
    Require(std::fabs(hold(.4f,0,6)-.4f)<.03f,"turned on the spot, the body settles in a few seconds");
    Require(hold(.4f,-.9f,.6f)>.35f,"looking down, it is found in front of the head within a fraction of a second");
    Require(std::fabs(vr::BodyYaw(3.f,-3.f,0,0)-3.f)<1e-5f,"turning across behind is a short turn");
    vr::Pose head{{},{0,1.65f,0},true};
    auto still=vr::SuppressorOnChest(head,0);
    // Nodding 30 degrees turns the head about the neck, 10 cm below and 9 cm behind the eyes.
    vr::Vec3 neck=head.position+vr::Vec3{0,-.10f,.09f};
    vr::Pose nodded{Turn({1,0,0},-.52f),{},true};nodded.position=neck-vr::Rotate(nodded.rotation,{0,-.10f,.09f});
    vr::Pose turned{Turn({0,1,0},.45f),{},true};turned.position=neck-vr::Rotate(turned.rotation,{0,-.10f,.09f});
    Require((vr::SuppressorOnChest(nodded,0).position-still.position).Length()<.001f &&
        (vr::SuppressorOnChest(turned,vr::BodyYaw(0,vr::Yaw(turned.rotation),0,0)).position-still.position).Length()<.001f,
        "looking around leaves it on the chest");
    checking="";
}
// The suppressor comes off the muzzle into the left hand, goes to the chest when let go, and is fitted by
// pushing it back along the bore.
static void CheckSuppressor() {
    checking="BG1_GK1 suppressor";
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{15,30,15};vr::Suppressor suppressor{true,true};
    auto tick=[&] {
        tracking.display_seconds+=.05;auto f=vr::UpdateWeapon(92,"BG1_GK1",tracking,ammo,suppressor);
        if(suppressor.fit || suppressor.remove) suppressor.fitted=suppressor.fit; // as the game commits it
        return f;
    };
    auto first=tick();auto gun=first.aim;auto muzzle=first.profile.muzzle;
    Require(first.suppressor==vr::SuppressorPlace::Muzzle,"a fitted suppressor is drawn on the muzzle");
    // The hand holds the tube `along` from its back end (by its middle unless taken elsewhere), so its back
    // end sits where the hand puts it.
    auto hand_at=[&](float ahead,float along=vr::kSuppressorLength*.5f) {
        return vr::Detach(vr::Attach(gun,{{},muzzle+vr::Vec3{0,0,-ahead},true}),vr::SuppressorFromHand(along));
    };
    left.grip=hand_at(0);left.squeeze=0;tick();left.squeeze=1;
    auto taken=tick();
    Require(taken.suppressor==vr::SuppressorPlace::Hand && !suppressor.fitted && !taken.two_handed,
        "gripping the fitted suppressor takes it off into the hand");
    Require(tick().suppressor==vr::SuppressorPlace::Hand && !suppressor.fitted,"one just taken off is not fitted straight back");
    for(float ahead:{.02f,.05f,.12f}) {left.grip=hand_at(ahead);tick();}
    left.squeeze=0;auto stowed=tick();
    Require(stowed.suppressor==vr::SuppressorPlace::Chest && !suppressor.fitted,"let go clear of the gun, it goes to the chest");
    auto chest=vr::Attach(stowed.suppressor_pose,{{},{0,0,-vr::kSuppressorLength*.5f},true});
    // The fist 5 cm from its middle, 3 cm of that below it along the upright tube: it is held there, 4.5 cm
    // from its back end.
    left.grip=vr::Detach({{},chest.position+vr::Vec3{.03f,-.03f,.02f+vr::kSuppressorLength*.5f},true},vr::SuppressorFromHand());
    tick();left.squeeze=1;
    Require(tick().suppressor==vr::SuppressorPlace::Hand,"gripping it on the chest takes it into the hand");
    left.grip=hand_at(.07f,.045f);tick();
    for(float ahead:{.03f,.01f,0.f}) {left.grip=hand_at(ahead,.045f);tick();}
    Require(suppressor.fitted && vr::ReadWeapon().suppressor==vr::SuppressorPlace::Muzzle,"pushed back along the bore, it is fitted");
    left.squeeze=0;tick();left.squeeze=1;tick();
    left.grip=hand_at(.02f);tick();left.squeeze=0;tick();
    Require(suppressor.fitted,"taken hold of and let go on the muzzle, it stays fitted");
    // Twisted across the bore, it is not captured.
    suppressor.fitted=false;left.grip={{},chest.position,true};tick();left.squeeze=1;tick();
    left.grip=hand_at(.02f);left.grip.rotation={0,.70710678f,0,.70710678f};tick();tick();
    Require(!suppressor.fitted,"held across the bore at the muzzle, it is not fitted");
    left.squeeze=0;tick();
    vr::Suppressor none;
    left.grip=hand_at(0);left.squeeze=0;vr::UpdateWeapon(92,"BG1_GK1",tracking,ammo,none);left.squeeze=1;
    Require(vr::UpdateWeapon(92,"BG1_GK1",tracking,ammo,none).suppressor==vr::SuppressorPlace::None && !none.remove,
        "a gun that takes none has nothing to take off");
    // Taken hold of near its back end, the fist 2 cm ahead of the muzzle and the wrist 6 cm behind it, it
    // comes off where the hand holds it: it does not move, and leaves the muzzle once pulled forward.
    vr::Suppressor back{true,true};left.squeeze=0;
    auto fist_at=[&](float ahead) {return vr::Detach(vr::Attach(gun,{{},muzzle+vr::Vec3{0,0,-ahead},true}),{{},vr::kSuppressorFist,true});};
    auto tick_back=[&] {
        tracking.display_seconds+=.05;auto f=vr::UpdateWeapon(92,"BG1_GK1",tracking,ammo,back);
        if(back.fit || back.remove) back.fitted=back.fit;
        return f;
    };
    left.grip=fist_at(.02f);tick_back();left.squeeze=1;
    auto by_back=tick_back();
    Require(by_back.suppressor==vr::SuppressorPlace::Hand && !back.fitted,"gripping the tube near its back end takes it off");
    Require((by_back.suppressor_pose.position-vr::Attach(gun,{{},muzzle,true}).position).Length()<.005f,
        "taken by its back end, it stays where it was");
    for(float ahead:{.04f,.08f,.14f}) {left.grip=fist_at(ahead);tick_back();}
    left.squeeze=0;
    Require(tick_back().suppressor==vr::SuppressorPlace::Chest,"pulled forward from there and let go, it goes to the chest");
    // BG1_SM3's support palm is 9 cm behind its muzzle, so a supporting fist reaches the tube's back end.
    checking="BG1_SM3 suppressor";
    vr::Suppressor sm3{true,true};left.squeeze=0;
    auto first_sm3=vr::UpdateWeapon(93,"BG1_SM3",tracking,ammo,sm3);
    vr::RigReport rig{first_sm3.generation,false,false,true};rig.rear_palm={.0279f,-.0457f,-.0967f};rig.support_palm={-.0044f,-.0328f,-.2099f};
    vr::PublishRig(rig);
    tracking.display_seconds+=.05;auto sm3_gun=vr::UpdateWeapon(93,"BG1_SM3",tracking,ammo,sm3);
    // The hand 3 cm off the support palm towards the muzzle and 2 cm up, as a miss can be: its fist is then
    // nearer the tube than the hand is to the support palm.
    left.grip=vr::Pose{sm3_gun.aim.rotation,vr::Attach(sm3_gun.aim,{{},sm3_gun.profile.support_palm+vr::Vec3{0,.02f,-.03f},true}).position,true};
    tracking.display_seconds+=.05;vr::UpdateWeapon(93,"BG1_SM3",tracking,ammo,sm3);left.squeeze=1;
    tracking.display_seconds+=.05;auto braced=vr::UpdateWeapon(93,"BG1_SM3",tracking,ammo,sm3);
    Require(braced.two_handed && !sm3.remove && braced.suppressor==vr::SuppressorPlace::Muzzle,
        "gripping BG1_SM3's support spot braces it and leaves its suppressor on");
    checking="";
}
// The BNS's launcher is loaded by hand (vr/launcher.h), with the palms its native rig reports: locked while loaded, its
// barrel is pushed open after a shot, and a shell from the hip pouch is brought to it before it is pulled shut. The
// game is given one shell only while the barrel is shut on a live one. Its suppressor waits on the chest, as other guns'.
static void CheckLauncherReload() {
    checking="BG1_BNS launcher reload";
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};left.squeeze=0;
    vr::Ammunition ammo{30,60,30,3};vr::Suppressor suppressor{true,false};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(130,"BG1_BNS",tracking,ammo,suppressor);};
    auto first=tick();
    vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.0219f,-.0745f,.4183f};rig.support_palm={-.0044f,-.0755f,.1116f};
    vr::PublishRig(rig);
    auto ready=tick();const auto& launcher=ready.profile.launcher;
    Require(ready.launcher_ready && ammo.launcher==1,"given loaded, it is shut on a live shell and the game counts one");
    Require(ready.suppressor==vr::SuppressorPlace::Chest,"its suppressor waits on the chest, as other guns' do");
    auto gun=ready.aim;auto palm=ready.profile.support_palm;
    auto on_gun=[&](vr::Vec3 at) {return vr::Pose{gun.rotation,vr::Attach(gun,{{},at,true}).position,true};};
    left.grip=on_gun(palm);tick();left.squeeze=1;
    Require(tick().two_handed,"it is braced at its support palm");
    vr::WeaponFrame pushed;
    for(float m=.01f;m<=.12f;m+=.01f) {left.grip=on_gun(palm+vr::Vec3{0,0,-m});pushed=tick();}
    Require(pushed.two_handed && pushed.launcher.open==0 && !pushed.launcher.opened && pushed.launcher_ready,
        "loaded, its barrel is locked: the hands moving apart don't open it");
    // Still 12 cm apart, it fires: the drift while it was locked doesn't open it.
    ammo.launcher=0; // the game fires the shell it was given
    auto fired=tick();
    Require(fired.launcher.shell==vr::LauncherShell::Spent && !fired.launcher_ready && ammo.launcher==0,"fired, it holds a spent case");
    Require(fired.two_handed && !fired.launcher.opened && fired.launcher.open==0 && !tick().launcher.opened,
        "fired with the hands 12 cm further apart than when it was braced, the barrel stays shut");
    for(float m=.01f;m<=.05f;m+=.01f) {left.grip=on_gun(palm+vr::Vec3{0,0,-.12f-m});pushed=tick();}
    Require(pushed.two_handed && std::fabs(pushed.launcher.open-.05f/vr::LauncherTravel(launcher))<.05f &&
        std::fabs(pushed.support_shift.z+.05f)<.005f,"pushed part of the way, the barrel and the hand follow");
    uint8_t sounds=0;
    for(float m=.06f;m<=.10f;m+=.01f) {left.grip=on_gun(palm+vr::Vec3{0,0,-.12f-m});pushed=tick();sounds|=pushed.launcher_sounds;}
    Require(pushed.launcher.opened && pushed.launcher.open==1 && !pushed.two_handed && (sounds&vr::LauncherOpen) &&
        pushed.launcher.shell==vr::LauncherShell::None && pushed.launcher_shell.valid,
        "pushed most of the way, it opens, the hand stops bracing the gun and the fired case falls out");
    Require(pushed.launcher.rail.held && pushed.launcher_support && !pushed.launcher_hand && std::fabs(pushed.support_shift.z-launcher.shift.z)<.002f,
        "the hand keeps hold of the open barrel, drawn as the bracing hand where the barrel carried it");
    {
        auto at=palm+vr::Vec3{0,0,-.22f};
        left.grip=on_gun(at+vr::Vec3{0,0,.04f});auto back=tick();
        // It opened 3 cm back from there, at 80% of its travel.
        Require(back.launcher.rail.held && back.launcher.opened && back.launcher.open>.6f && back.launcher.open<.85f,
            "drawn back a little, the held barrel follows the hand");
        left.grip=on_gun(at);auto again=tick();
        Require(again.launcher.open==1,"pushed forward again, it is open");
        left.grip=on_gun(at+vr::Vec3{.15f,.05f,-.20f});auto far=tick();
        Require(far.launcher.rail.held && far.launcher_support && far.launcher.open==1,
            "pushed 20 cm further and 15 cm aside, the hand still holds the open barrel");
        left.grip=on_gun(at);tick();
        left.squeeze=0;auto released=tick();
        Require(released.launcher.opened && released.launcher.open==1 && !released.launcher_support,"let go, the barrel stays open");
        left.squeeze=1;
    }
    Require(!pushed.launcher_ready && ammo.launcher==0,"open, it can't fire");
    left.squeeze=0;tick();left.squeeze=1;
    Require(!tick().two_handed,"while it is open, the hand doesn't brace the gun");
    left.squeeze=0;tick();
    // The chest still gives the suppressor, with the barrel open.
    auto chest=vr::Attach(vr::SuppressorOnChest(tracking.head,0),{{},{0,0,-vr::kSuppressorLength*.5f},true}).position;
    left.grip=vr::Detach({{},chest,true},{{},vr::kSuppressorFist,true});tick();left.squeeze=1;
    auto suppressed=tick();
    Require(suppressed.suppressor==vr::SuppressorPlace::Hand && !suppressed.launcher.held,"gripping the chest takes the suppressor, not a shell");
    left.squeeze=0;tick();
    Require(tick().suppressor==vr::SuppressorPlace::Chest,"let go there, the suppressor goes back to the chest");
    // A shell from the hip pouch, where magazines are taken.
    vr::Pose pouch{{},tracking.head.position+vr::Vec3{-.24f,-.53f,.10f},true};
    left.grip=pouch;tick();left.squeeze=1;
    auto taken=tick();
    Require(taken.launcher.held && taken.launcher_hand && taken.left_shape==vr::HandShape::Shell && taken.launcher_shell.valid &&
        taken.phase!=vr::ReloadPhase::FreshMagazine,"gripping the hip pouch while the barrel is open takes a shell");
    left.squeeze=0;auto dropped=tick();
    Require(!dropped.launcher.held && !dropped.launcher_shell.valid && dropped.launcher.shell==vr::LauncherShell::None,
        "let go away from the barrel, the shell goes back");
    tick();left.squeeze=1;tick();
    gun=tick().aim;
    auto socket=vr::LauncherSocket(launcher);
    auto shell_at=[&](float depth) {
        auto at=socket.open.position+(socket.seated.position-socket.open.position)*depth;
        return vr::Detach({gun.rotation,vr::Attach(gun,{{},at,true}).position,true},launcher.shell_from_hand);
    };
    sounds=0;vr::WeaponFrame loading;
    // The shell is 7.2 cm long and seats flush with the barrel's mouth, 4 cm along its path.
    left.grip=shell_at(-1.25f);loading=tick();
    Require(loading.launcher.held && !loading.launcher.socket.captured,"its nose 2 cm short of the barrel's mouth, the shell stays in the hand");
    // Its nose half a centimetre short of the mouth, held still: the shell slides in by itself.
    left.grip=shell_at(-.9f);
    for(int i=0;i<6;i++) {loading=tick();sounds|=loading.launcher_sounds;}
    Require(loading.launcher.shell==vr::LauncherShell::Live && loading.launcher.opened && !loading.launcher_ready && (sounds&vr::LauncherLoad),
        "brought to the open barrel's mouth, the shell slides in, and it can't fire until shut");
    left.squeeze=0;tick();
    left.grip=on_gun(palm+launcher.shift);tick();left.squeeze=1;
    auto closing=tick();
    Require(closing.launcher.rail.held && closing.launcher_support && closing.launcher.open==1,"gripping the open barrel takes hold of it");
    sounds=0;
    for(float m=.02f;m<=.12f;m+=.02f) {left.grip=on_gun(palm+launcher.shift+vr::Vec3{0,0,m});closing=tick();sounds|=closing.launcher_sounds;}
    Require(!closing.launcher.opened && closing.launcher.open==0 && closing.launcher_ready && ammo.launcher==1 && (sounds&vr::LauncherClose),
        "pulled back shut, it is ready and the game counts one shell");
    Require(tick().two_handed,"the hand that shut it braces the gun");
    // Fired and opened again with the rifle's magazine out too, the pouch gives a shell first, and a magazine once
    // the barrel is shut.
    ammo.launcher=0;tick();
    for(float m=.01f;m<=.10f;m+=.01f) {left.grip=on_gun(palm+vr::Vec3{0,0,-m});pushed=tick();}
    Require(pushed.launcher.opened,"fired again, it is pushed open again");
    left.squeeze=0;tick();
    right.primary=true;for(int i=0;i<10;i++) tick();right.primary=false;
    Require(tick().phase==vr::ReloadPhase::Removed,"held A takes the rifle's magazine out");
    left.grip=pouch;tick();left.squeeze=1;taken=tick();
    Require(taken.launcher.held && taken.phase==vr::ReloadPhase::Removed,"with both empty and the barrel open, the pouch gives a shell, not a magazine");
    left.squeeze=0;tick();
    left.grip=on_gun(palm+launcher.shift);tick();left.squeeze=1;tick();
    for(float m=.02f;m<=.12f;m+=.02f) {left.grip=on_gun(palm+launcher.shift+vr::Vec3{0,0,m});closing=tick();}
    Require(!closing.launcher.opened && !closing.launcher_ready,"shut empty, it can't fire");
    left.squeeze=0;tick();left.grip=pouch;tick();left.squeeze=1;
    Require(tick().phase==vr::ReloadPhase::FreshMagazine,"shut, the hip pouch gives a magazine");
    checking="";
}
// The support hand takes hold where the gun is held, with the palms the native rigs report: BG1_SM3's
// native support hand under the receiver, also near the trigger, and BG1_GRL's anywhere from its grip
// along the barrel, drawn where it holds; its barrel pushed forward opens the breech.
static void CheckSupportHolds() {
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    auto hold_at=[&](const char* name,uint32_t id,vr::Ammunition ammo,vr::Vec3 rear,vr::Vec3 support,vr::Vec3 at) {
        checking=name;left.grip={{},{-.3f,1.0f,-.1f},true};left.squeeze=0;
        auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,name,tracking,ammo);};
        auto first=tick();
        vr::RigReport rig{first.generation,false,false,true};rig.rear_palm=rear;rig.support_palm=support;vr::PublishRig(rig);
        auto gun=tick();
        left.grip={gun.aim.rotation,vr::Attach(gun.aim,{{},at,true}).position,true};tick();left.squeeze=1;
        auto held=tick();left.squeeze=0;tick();
        return held;
    };
    vr::Vec3 sm3_rear{.0279f,-.0457f,-.0967f},sm3_support{-.0044f,-.0328f,-.2099f};
    auto sm3=hold_at("BG1_SM3",94,{20,60,30},sm3_rear,sm3_support,{0,-.04f,-.14f});
    Require(sm3.profile.native_support && sm3.two_handed,"BG1_SM3 is braced by its native support hand, also near the trigger");
    vr::Vec3 grl_rear{.0319f,-.0221f,.0314f},grl_support{-.0175f,-.0326f,-.1254f};
    auto grip=hold_at("BG1_GRL",95,{1,5,1},grl_rear,grl_support,grl_support);
    Require(grip.two_handed && grip.support_shift.Length()<1e-4f,"BG1_GRL is braced at its grip");
    auto barrel=hold_at("BG1_GRL",96,{1,5,1},grl_rear,grl_support,{-.0175f,-.03f,-.38f});
    Require(barrel.two_handed && std::fabs(barrel.support_shift.z-(-.38f+.1254f))<.005f,
        "BG1_GRL is braced along its barrel, and drawn where the hand holds");
    auto beyond=hold_at("BG1_GRL",97,{1,5,1},grl_rear,grl_support,{-.0175f,-.03f,-.60f});
    Require(!beyond.two_handed,"BG1_GRL is not braced past the end of its barrel hold");
    // Held on the barrel of an empty launcher, or on its grip, and pushed forward, the barrel follows the hand
    // and opens the breech 80% of the way out; loaded, it is locked unless the right A button holds its release.
    auto push_from=[&](uint32_t id,vr::Ammunition& ammo,vr::Vec3 at,float metres,bool release=false) {
        checking="BG1_GRL barrel push";left.grip={{},{-.3f,1.0f,-.1f},true};left.squeeze=0;
        auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(id,"BG1_GRL",tracking,ammo);};
        auto first=tick();
        vr::RigReport rig{first.generation,false,false,true};rig.rear_palm=grl_rear;rig.support_palm=grl_support;vr::PublishRig(rig);
        auto gun=tick().aim;
        left.grip={gun.rotation,vr::Attach(gun,{{},at,true}).position,true};tick();left.squeeze=1;
        auto pushed=tick();right.primary=release;
        for(float m=.01f;m<=metres+1e-4f;m+=.01f) {left.grip.position=vr::Attach(gun,{{},at+vr::Vec3{0,0,-m},true}).position;pushed=tick();}
        right.primary=false;return pushed;
    };
    vr::Ammunition part{0,6,1},full{0,6,1},from_grip{0,6,1},locked{1,5,1},released{1,5,1};
    auto half=push_from(98,part,{-.0175f,-.03f,-.30f},.06f);
    Require(half.two_handed && half.phase==vr::ReloadPhase::Ready && std::fabs(half.breech_open-.06f/.14f)<.04f &&
        std::fabs(half.support_shift.z-(-.30f+.1254f-.06f))<.01f,"pushed part of the way, the barrel and the hand follow it");
    auto opened=push_from(99,full,{-.0175f,-.03f,-.30f},.12f);
    Require(opened.phase==vr::ReloadPhase::Removed && full.loaded==0 && full.reserve==6 && !opened.shell_out && opened.spent_in &&
        vr::PresentAmmo(opened)==vr::AmmoPresentation::Held,"pushed most of the way, the breech opens and keeps the fired case");
    auto held_shut=push_from(103,locked,{-.0175f,-.03f,-.30f},.12f);
    Require(held_shut.two_handed && held_shut.phase==vr::ReloadPhase::Ready && held_shut.breech_open==0 && locked.loaded==1,
        "a loaded launcher's barrel is locked");
    auto unloaded=push_from(104,released,{-.0175f,-.03f,-.30f},.12f,true);
    Require(unloaded.phase==vr::ReloadPhase::Removed && released.loaded==0 && released.reserve==6 && !unloaded.spent_in,
        "with its release held, a loaded launcher's barrel opens and its grenade goes back to the pouch");
    auto grip_push=push_from(100,from_grip,grl_support,.12f);
    Require(grip_push.phase==vr::ReloadPhase::Removed && from_grip.reserve==6,"pushed from its grip, the breech opens too");
    checking="";
}
// A hand still closed from pushing ammunition home does not take a two-handed hold until it grips again.
static void CheckEarlySupportRegistration() {
    checking="support registration during equip";
    vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
    auto& right=t.hands[1];auto& left=t.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1,-.1f},true};
    vr::Ammunition ammo{1,5,1};
    auto tick=[&](uint32_t id,const char* name) {t.display_seconds+=.05;return vr::UpdateWeapon(id,name,t,ammo);};
    auto launcher=tick(1400,"BG1_GRL");
    vr::RigReport rig{launcher.generation,false,false,true};rig.rear_palm={.0319f,-.0221f,.0314f};rig.support_palm={-.0175f,-.0326f,-.1254f};
    vr::PublishRig(rig);launcher=tick(1400,"BG1_GRL");
    left.grip={{},vr::Attach(launcher.aim,{{},rig.support_palm+vr::Vec3{0,0,-.20f},true}).position,true};
    left.squeeze=0;tick(1400,"BG1_GRL");left.squeeze=1;
    Require(tick(1400,"BG1_GRL").support_shift.z<-.19f,"the preceding launcher has a forward barrel hold");
    left.squeeze=0;auto uzi=tick(1401,"BG1_SMG");
    Require(uzi.profile.registered && uzi.profile.support_ready,"the Uzi has its measured authored grasp immediately on equip");
    left.grip.position=vr::Attach(uzi.aim,{{},uzi.profile.support_palm,true}).position;left.squeeze=1;
    auto braced=tick(1401,"BG1_SMG");
    Require(braced.two_handed && braced.support_shift.Length()<1e-5f &&
            (braced.left_hand.position-vr::Attach(braced.aim,{{},braced.profile.support_palm,true}).position).Length()<1e-5f,
            "an immediate Uzi hold never inherits the previous gun's barrel offset");
    rig={uzi.generation,false,false,true};rig.rear_palm={.1f,-.08f,.4f};rig.support_palm={0,0,.3f};rig.settled=false;
    vr::PublishRig(rig);auto transient=tick(1401,"BG1_SMG");
    Require((transient.profile.rear_palm-uzi.profile.rear_palm).Length()<1e-5f && transient.profile.support_ready,
            "a transient draw report cannot move an already known grasp under its held hand");
    left.squeeze=0;left.grip.position={-.3f,1,-.1f};auto mp5=tick(1402,"BG1_MP1");
    rig={mp5.generation,false,false,true};rig.rear_palm={.03f,-.05f,.3f};rig.support_palm=vr::Profile("BG1_MP1").mechanism;rig.settled=false;
    vr::PublishRig(rig);mp5=tick(1402,"BG1_MP1");
    left.grip.position=vr::Attach(mp5.aim,{{},mp5.profile.support_palm,true}).position;left.squeeze=1;
    auto waiting=tick(1402,"BG1_MP1");
    Require(!waiting.two_handed && !waiting.slide_grabbed && !waiting.profile.support_ready && ammo.loaded==1,
            "an early grip cannot anchor to a provisional support pose or its overlapping placeholder bolt");
    rig.settled=true;rig.action=true;rig.action_at={.04f,.04f,.28f};vr::PublishRig(rig);auto ready=tick(1402,"BG1_MP1");
    Require(ready.two_handed && ready.support_shift.Length()<1e-5f &&
            vr::Dot(vr::Rotate(ready.aim.rotation,{0,0,-1}),vr::Rotate(right.aim.rotation,{0,0,-1}))>.99999f,
            "a fresh early attempt attaches once settled without regripping or reusing old steering offsets");
    tick(1403,"BG1_PST");auto returned=tick(1402,"BG1_MP1");rig.generation=returned.generation;vr::PublishRig(rig);
    Require(!tick(1402,"BG1_MP1").two_handed,"a grip carried closed through switching never creates a deferred support attempt");
    left.squeeze=0;auto new_mp5=tick(1404,"BG1_MP1");rig.generation=new_mp5.generation;rig.settled=false;rig.action=false;vr::PublishRig(rig);
    new_mp5=tick(1404,"BG1_MP1");left.grip.position=vr::Attach(new_mp5.aim,{{},new_mp5.profile.support_palm,true}).position;
    left.squeeze=1;tick(1404,"BG1_MP1");left.grip.valid=false;tick(1404,"BG1_MP1");
    left.grip.valid=true;rig.settled=true;vr::PublishRig(rig);
    Require(!tick(1404,"BG1_MP1").two_handed,"tracking loss cancels a deferred attempt instead of latching on reacquisition");
    left.squeeze=0;tick(1404,"BG1_MP1");checking="";
}
static void CheckNativeDrawRegistration() {
    checking="native draw-pose support registration";
    Require(vr::RestingRigSamples(9,false,0)==0 && vr::RestingRigSamples(20,true,4)==0,
        "motion or a non-idle native animation resets the final-grasp sample count");
    uint32_t id=1450;
    for(auto name:{"BG1_HVY","BG1_GRL","BG1_SNR","BG1_BNS"}) {
        vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
        auto& right=t.hands[1];auto& left=t.hands[0];
        right.aim=right.grip={{},{.18f,1.32f,-.32f},true};left.grip={{},{-.3f,1.1f,-.15f},true};
        vr::Ammunition ammo{1,5,1};++id;
        auto tick=[&] {t.display_seconds+=.05;return vr::UpdateWeapon(id,name,t,ammo);};
        auto first=tick();vr::RigReport rig{first.generation,false,true,true};
        rig.rear_palm={.03f,-.06f,.48f};const vr::Vec3 rest{-.015f,-.04f,.20f};
        rig.support_palm=rest+vr::Vec3{0,.02f,-.04f};rig.action_at={.04f,.04f,.40f};rig.settled=false;
        vr::PublishRig(rig);auto placed=tick();
        left.grip={{},vr::Attach(placed.aim,{{},rest,true}).position,true};tick();left.squeeze=1;
        int stable=0;
        for(int sample=0;sample<24;sample++) {
            stable=vr::RestingRigSamples(stable,true,9);rig.settled=stable>=10;vr::PublishRig(rig);
            auto waiting=tick();
            Require(waiting.profile.registered && !waiting.profile.support_ready && !waiting.two_handed && !waiting.slide_grabbed,
                "a still interval during the native draw places the gun but cannot freeze its temporary support pose");
        }
        rig.support_palm=rest;
        for(int sample=0;sample<10;sample++) {
            stable=vr::RestingRigSamples(stable,true,0);rig.settled=stable>=10;vr::PublishRig(rig);
            auto ready=tick();
            Require(ready.two_handed==(sample==9),"a fresh held attempt attaches only after ten matching idle samples");
            if(sample==9) Require(ready.profile.support_ready && ready.support_shift.Length()<1e-5f &&
                (ready.profile.support_palm-rest).Length()<1e-5f && ammo.loaded==1,
                "deferred support uses the final palm without a barrel offset or ammunition change");
        }
    }
    checking="";
}
static void CheckFreshGripHold() {
    checking="BG1_SHG fresh grip";
    auto profile=vr::Profile("BG1_SHG");const auto& grasp=profile.spas_grasp;
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{4,20,6};
    auto tick=[&] {tracking.display_seconds+=.05;return vr::UpdateWeapon(87,"BG1_SHG",tracking,ammo);};
    auto gun=tick().aim;
    left.grip={{},{-.24f,1.12f,.1f},true};left.squeeze=1;tick();
    left.grip=vr::SpasGripFromWrist(grasp,vr::SpasHand(grasp,vr::SpasLoadPose(grasp,gun,-.015f)));tick();
    left.grip=vr::SpasGripFromWrist(grasp,vr::SpasHand(grasp,vr::SpasLoadPose(grasp,gun,grasp.load_depth+.01f)));
    for(int i=0;i<6;i++) tick();
    Require(ammo.loaded==5,"the shell is pushed home");
    left.grip=vr::SpasPumpGrip(grasp,gun);
    Require(!tick().two_handed,"a hand still closed from loading does not take hold at the fore-end");
    left.squeeze=0;tick();left.squeeze=1;
    Require(tick().two_handed,"gripping again there takes hold");
    checking="";
}
// Reloads must tolerate imprecise hands: sweep approach errors instead of checking one ideal pose.
static void CheckSocketForgiveness(const char* name) {
    checking=name;auto profile=vr::Profile(name);const auto& feed=profile.feed;
    Require(profile.socketed,"first-level weapons load through sockets");
    float travel=vr::SocketTravel(feed),limit=std::min(.70f,std::acos(feed.capture_cos)-.17f);
    vr::Vec3 axis=vr::SocketAxis(feed),u=vr::Normalized(vr::Cross(axis,std::fabs(axis.x)<.9f ? vr::Vec3{1,0,0}:vr::Vec3{0,1,0}));
    uint32_t seed=12345;auto random=[&] {seed=seed*1664525u+1013904223u;return float(seed>>8)/float(1u<<24);};
    for(int i=0;i<1000;i++) {
        vr::Pose gun{Turn({random()-.5f,random()-.5f,random()-.5f},random()*6.2832f),{.2f,1.3f,-.4f},true};
        auto error=Turn({random()-.5f,random()-.5f,random()-.5f},random()*limit); // up to 40 degrees, or 10 inside a wider cone
        float side=random()*.035f,around=random()*6.2832f,start=-.03f+random()*.04f;
        vr::SocketState state;
        Require(vr::TrackSocket(feed,state,gun,Approach(feed,gun,start,error,side,around),.05f),
            "roughly aligned ammunition near the opening is captured");
        for(float metres=start;metres<travel+.03f;metres+=.01f) {
            vr::TrackSocket(feed,state,gun,Approach(feed,gun,metres,error,side,around),.05f);
            Require(state.captured,"captured ammunition stays on its path while pushed in");
        }
        Require(state.depth==1.f,"pushing past the seat stops at the seat instead of failing");
        Require((vr::SocketHeld(feed,state,gun,{}).position-FeedAt(feed,gun,travel).position).Length()<1e-4f,
            "captured ammunition is drawn on its path, not at the hand");
        // Wrong end first never loads; a keyed magazine also rejects facing backwards.
        auto inverted=Turn(u,3.1416f),backwards=Turn(axis,3.1416f);
        for(float metres=-.03f;metres<travel+.03f;metres+=.02f) {
            auto wrong=feed.key.Length()>0 && random()<.5f ? backwards:inverted;
            auto small=Turn({random()-.5f,random()-.5f,random()-.5f},random()*.52f);
            Require(!Captures(feed,gun,Approach(feed,gun,metres,vr::Multiply(small,vr::Multiply(error,wrong)),side,around)),
                "ammunition inserted wrong end first is never captured");
        }
    }
    vr::Pose gun{{},{.25f,1.3f,-.4f},true};
    vr::SocketState state;vr::TrackSocket(feed,state,gun,Approach(feed,gun,0,{},.02f,0),.05f);
    vr::TrackSocket(feed,state,gun,Approach(feed,gun,.02f,{},.06f,0),.05f);
    Require(state.captured,"capture has hysteresis: modest drift keeps the ammunition");
    vr::TrackSocket(feed,state,gun,Approach(feed,gun,.02f,{},.10f,0),.05f);
    Require(!state.captured,"moving clearly off the path releases the capture");
    Require(!Captures(feed,gun,Approach(feed,gun,-.07f,{},0,0)),"ammunition far outside the opening is not captured");
}
// Palms measured from the first level's native rigs: a native support palm counts only on the
// gun; every other gun is braced beside its grip (a pistol) or under its barrel.
static void CheckPalmRegistration() {
    checking="palm registration";
    vr::Vec3 rear{.0279f,-.0398f,.0212f};
    auto uzi=vr::Profile("BG1_SMG");vr::RegisterPalms(uzi,rear,{-.2324f,-.4645f,.2983f});
    Require(uzi.registered && uzi.support && !uzi.native_support && uzi.steer &&
        (uzi.support_palm-vr::Vec3{-.005f,-.0028f,-.1438f}).Length()<1e-6f,
        "the Uzi is braced on the handguard, above and ahead of the trigger guard");
    vr::RegisterPalms(uzi,rear+vr::Vec3{.01f,0,.02f},{0,0,-.3f});
    Require(!uzi.native_support && (uzi.support_palm-vr::Vec3{.005f,-.0028f,-.1238f}).Length()<1e-6f,
        "native rig refinement carries the Uzi fore-end grasp with its shooting palm");
    auto glock=vr::Profile("BG1_GK1");vr::RegisterPalms(glock,rear,{-.2324f,-.4645f,.2983f});
    Require(glock.support && !glock.native_support && !glock.steer,"a pistol is braced beside its grip and aimed with the shooting hand");
    auto rpg=vr::Profile("BG1_RPG");vr::RegisterPalms(rpg,{.026f,-.0544f,-.3881f},{-.0368f,-.0624f,-.5515f});
    Require(rpg.native_support && rpg.steer,"a launcher's native support palm steers");
    auto ak=vr::Profile("BG1_AK1");
    Require(ak.native_support && ak.steer,"the rifle fore-end steers");
    checking="";
}
static void CheckUziForearm() {
    checking="Uzi forward forearm";
    for(auto turn:{vr::Quat{},Turn({0,1,0},.7f),Turn({1,0,0},-.4f)})
    for(auto wrist:{vr::Vec3{-.05f,1.3f,-.25f},vr::Vec3{.15f,1.4f,-.65f}}) {
        auto approach=vr::Rotate(turn,{.6f,.18f,-.78f});
        auto arm=vr::SolveGraspArm({-.18f,1.42f,.06f},wrist,approach,.25f,.27f);
        auto actual=vr::Rotate(vr::Conjugate(turn),vr::Normalized(arm.wrist-arm.elbow));
        Require(actual.z<-.7f && actual.x>.5f && actual.y>.15f &&
                vr::Dot(vr::Normalized(arm.elbow-arm.shoulder),vr::Normalized(arm.wrist-arm.elbow))>.42f,
            "the Uzi forearm points into the angled hand without a right-angle elbow bend");
        Require((arm.wrist-wrist).Length()<1e-6f && std::fabs((arm.elbow-arm.shoulder).Length()-.25f)<1e-5f &&
                std::fabs((arm.wrist-arm.elbow).Length()-.27f)<1e-5f,
            "the Uzi forearm keeps both bone lengths and the existing wrist/palm attachment");
    }
    checking="";
}
static void CheckUziForeendHand() {
    checking="Uzi fore-end hand";
    // Native wrist-space joint positions, including the absent little-finger tip.
    const vr::Vec3 positions[]={
        {-.0817f,-.0324f,-.0017f},{-.1025f,-.0326f,.0234f},{-.0996f,-.0326f,.0451f},
        {-.0854f,-.0112f,-.0015f},{-.1062f,-.0114f,.0236f},{-.1033f,-.0113f,.0453f},
        {-.0832f,.0085f,.0024f},{-.1030f,.0083f,.0264f},{-.1002f,.0083f,.0471f},
        {-.0797f,.0263f,.0083f},{-.0945f,.0262f,.0262f},{},
        {-.0130f,-.0251f,.0086f},{-.0404f,-.0600f,.0135f},{-.0728f,-.0601f,.0165f}};
    std::array<vr::Matrix,15> reference;
    for(int i=0;i<15;i++) {reference[i]=vr::Matrix::Identity();vr::Position(reference[i],positions[i]);}
    auto original=reference;constexpr unsigned all=(1u<<15)-1,missing_tip=all^(1u<<11);
    Require(vr::CompleteUziFingers(reference,missing_tip),"the Uzi's 14 visible joints can form a grasp");
    for(int i=0;i<15;i++) if(i!=11)
        Require(reference[i].m==original[i].m,"completing the reference preserves every visible native joint");
    Require(!vr::CompleteUziFingers(reference,all) && !vr::CompleteUziFingers(reference,missing_tip^(1u<<4)),
        "the Uzi completion applies only to its one absent little-finger tip");
    auto profile=vr::Profile("BG1_SMG");vr::RegisterPalms(profile,{.0279f,-.0398f,.0212f},{});
    auto closed=vr::PoseUziSupportFingers(reference,profile.support_grasp.rotation,profile.support_palm,1);
    auto wrist=vr::TrackedWristBasis();
    auto direction=[&](vr::Vec3 v) {
        auto& m=wrist.m;
        vr::Vec3 player{v.x*m[0]+v.y*m[4]+v.z*m[8],v.x*m[1]+v.y*m[5]+v.z*m[9],v.x*m[2]+v.y*m[6]+v.z*m[10]};
        return vr::Rotate(profile.support_grasp.rotation,{-player.x,player.y,-player.z});
    };
    Require(direction({-1,0,0}).x>.7f && direction({-1,0,0}).z<-.7f && direction({0,0,1}).y>.999f && direction({0,-1,0}).z<-.7f,
        "the Uzi wrist and hand point diagonally forward instead of crosswise");
    auto palm=vr::Position(closed[3])*.5f;
    auto placed=[&](int joint) {return profile.support_palm+direction(vr::Position(closed[joint])-palm);};
    auto knuckle=placed(3),tip=placed(5),middle=placed(4);
    Require(knuckle.x>.020f && knuckle.x<.026f && tip.x>.023f && tip.x<.043f && tip.y>0 && middle.y>knuckle.y,
        "the middle finger curls up the measured 2.3 cm fore-end side instead of away from the gun");
    Require(profile.support_palm.y>-.005f && profile.support_palm.y<.005f,
        "the Uzi palm meets the raised handguard instead of sitting under the trigger guard");
    for(int digit=0;digit<4;digit++) {
        auto at=placed(digit*3);
        Require(at.z>=-.20f && at.z<=-.13f,
            "the angled Uzi hand stays on the handguard, clear of the trigger guard and barrel");
        auto pad=placed(digit*3+2);
        Require(pad.x>.033f && pad.x<.041f && pad.y>.03f && pad.y<.05f,
            "each Uzi finger wraps the right side while the wrist points forward");
    }
    auto thumb=placed(14);Require(thumb.x<-.033f && thumb.x>-.041f && thumb.y>.03f,
        "the Uzi thumb opposes the fingers on the left side instead of clipping through the handguard");
    for(int digit=0;digit<5;digit++) for(int joint=0;joint<2;joint++) {
        int i=digit*3+joint;
        Require(std::fabs((vr::Position(closed[i+1])-vr::Position(closed[i])).Length()-
            (vr::Position(reference[i+1])-vr::Position(reference[i])).Length())<1e-5f,
            "the Uzi grasp preserves finger lengths, including the sparse little finger");
    }
    for(float closure:{.25f,.5f,.75f}) {
        auto pose=vr::PoseUziSupportFingers(reference,profile.support_grasp.rotation,profile.support_palm,closure);
        for(int digit=0;digit<5;digit++) for(int joint=0;joint<2;joint++) {
            int i=digit*3+joint;
            Require(std::fabs((vr::Position(pose[i+1])-vr::Position(pose[i])).Length()-
                (vr::Position(reference[i+1])-vr::Position(reference[i])).Length())<1e-5f,"closing the Uzi grasp does not stretch finger bones");
        }
    }
    checking="";
}
// The full live sequence through UpdateWeapon, with a tilted, offset hand and no exact poses.
static void CheckLiveReload(const char* name,uint32_t id,vr::Ammunition ammo) {
    checking=name;auto profile=vr::Profile(name);
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    tracking.hands[1].aim=tracking.hands[1].grip={{},{.18f,1.3f,-.2f},true};
    auto& left=tracking.hands[0];left.grip={{},{-.25f,1.3f,-.4f},true};
    int total=ammo.loaded+ammo.reserve;uint8_t heard=0; // reload steps reported since last cleared
    auto tick=[&] {tracking.display_seconds+=.05;auto f=vr::UpdateWeapon(id,name,tracking,ammo);heard|=f.sounds;
        Require(ammo.loaded+ammo.reserve==total,"live reloads conserve ammunition");return f;};
    auto first=tick();auto gun=first.aim;
    Require(first.dry && vr::ReloadHint(first),"an empty gun clicks its trigger and has a hint");
    if(profile.rig_seat) {
        // Rendering reports the native seat, action and palms. The Uzi keeps an
        // authored resting bolt target instead of following transient action poses;
        // a gun drawn mirrored (the AK) has its action across the bore.
        vr::RigReport rig{first.generation,true,true,true};
        rig.seat_at=profile.magazine+vr::Vec3{.004f,-.006f,.003f};rig.action_at=profile.mechanism+vr::Vec3{.01f,0,0};
        rig.rear_palm={.01f,-.05f,.33f};rig.support_palm={-.01f,-.03f,-.05f};
        auto drawn_action=rig.action_at;
        if(profile.mirrored_part>=0) drawn_action.x=2*profile.muzzle.x-drawn_action.x;
        auto action=std::string(name)=="BG1_SMG" ? profile.rail.rest:drawn_action+profile.breech_shift;
        vr::PublishRig(rig);
        auto registered=tick();profile=registered.profile;gun=registered.aim;
        Require((profile.feed.seated.position-(rig.seat_at+profile.breech_shift)).Length()<1e-6f &&
            (profile.rail.rest-action).Length()<1e-6f,"rig seats follow the native rig while authored action targets stay fixed");
        Require(profile.registered &&
            (gun.position+vr::Rotate(gun.rotation,rig.rear_palm)-tracking.hands[1].grip.position).Length()<1e-5f,
            "the native rear palm is registered to the right controller grip");
        // Brace at the registered support palm (authored on the Uzi), steer 20 degrees, then release.
        left.grip={{},vr::Attach(gun,{{},profile.support_palm,true}).position+vr::Vec3{.03f,0,0},true};left.squeeze=1;
        auto braced=tick();
        Require(braced.two_handed && std::fabs(vr::Dot(vr::Rotate(braced.aim.rotation,{0,0,-1}),vr::Rotate(gun.rotation,{0,0,-1}))-1)<1e-4f,
            "support attaches at the registered support palm without an aim jump");
        auto span=left.grip.position-tracking.hands[1].grip.position;
        left.grip.position=tracking.hands[1].grip.position+vr::Rotate(Turn({0,1,0},.35f),span);
        auto steered=tick();
        Require(steered.two_handed &&
            (steered.aim.position+vr::Rotate(steered.aim.rotation,rig.rear_palm)-tracking.hands[1].grip.position).Length()<1e-5f,
            "two-hand steering pivots about the registered rear palm");
        left.squeeze=0;left.grip={{},{-.25f,1.3f,-.4f},true};tick();
    }
    const auto& feed=profile.feed;float travel=vr::SocketTravel(feed);
    auto grip_for=[&](const vr::Pose& item) {
        if(profile.pistol_grasp.enabled) return vr::PistolHand(profile.pistol_grasp,item);
        if(profile.spas_grasp.enabled) return vr::SpasGripFromWrist(profile.spas_grasp,vr::SpasHand(profile.spas_grasp,item));
        return vr::Detach(item,profile.item_from_hand);
    };
    auto retrieve=[&] {left.squeeze=0;tick();left.grip={{},{-.24f,1.12f,.1f},true};left.squeeze=1;tick();};
    // Magazines eject, and a breech opens, returning any loaded rounds.
    bool ejects=profile.loader==vr::Loader::Magazine || profile.breech;
    auto on_barrel=[&](float ahead) {return vr::Attach(gun,{{},profile.support_palm+vr::Vec3{0,0,-ahead},true}).position;};
    auto eject=[&] {
        bool fired=ammo.loaded==0;
        if(profile.sliding_barrel) {
            // A sliding barrel is pushed open by the hand bracing it, its lock released while it is loaded.
            left.squeeze=0;left.grip={gun.rotation,on_barrel(.20f),true};tick();left.squeeze=1;tick();
            tracking.hands[1].primary=ammo.loaded>0;
            for(float m=.02f;m<.135f;m+=.02f) {left.grip.position=on_barrel(.20f+m);tick();}
            tracking.hands[1].primary=false;left.squeeze=0;left.grip={{},{-.25f,1.3f,-.4f},true};
        } else {tracking.hands[1].primary=true;for(int i=0;i<9;i++) tick();tracking.hands[1].primary=false;}
        tick();tick();auto opened=tick();
        Require(!profile.breech || opened.breech_open>.999f,"ejecting opens the breech");
        if(profile.breech_swing || (profile.sliding_barrel && fired)) {
            // The last speedloader stays in the open cylinder, or the fired case in the launcher, and no fresh
            // ammunition can be taken, until the muzzle tips up.
            Require(opened.spent_in && vr::PresentAmmo(opened)==vr::AmmoPresentation::Held,"the opened breech still holds its spent ammunition");
            retrieve();Require(tick().phase==vr::ReloadPhase::Removed,"no ammunition is taken while the spent is in");
            left.squeeze=0;left.grip={{},{-.25f,1.3f,-.4f},true};
            auto& right=tracking.hands[1];
            right.aim.rotation=right.grip.rotation=Turn({1,0,0},.6f);
            Require(tick().spent_in,"tipped 34 degrees up it stays in");
            right.aim.rotation=right.grip.rotation=Turn({1,0,0},1.f);
            auto tipped=tick();
            Require(!tipped.spent_in && tipped.magazine_dropping,"tipped 57 degrees up it falls out");
            right.aim.rotation=right.grip.rotation={};for(int i=0;i<20;i++) tick();
        } else Require(!opened.spent_in,"an opened breech holds nothing spent when its round goes back to the pouch");
    };
    // A loaded cylinder waits open: a still hand flicks it to the right to shut it, then rolls back slowly.
    auto flick_shut=[&] {
        auto& right=tracking.hands[1];
        for(int i=0;i<12;i++) tick();
        heard=0;
        // a flick swings the muzzle further than it rolls
        auto turned=[&](float swing,float roll) {return vr::Multiply(Turn({0,1,0},swing),Turn({0,0,1},roll));};
        for(int i=1;i<=2;i++) {right.aim.rotation=right.grip.rotation=turned(.9f*i,-.45f*i);tick();}
        for(int i=0;i<5;i++) tick(); // judged once it has stopped
        auto shut=tick();
        Require(shut.phase==vr::ReloadPhase::Ready && shut.can_fire && (heard&vr::SoundClose),"a flick to the right shuts the loaded cylinder");
        Require(!shut.dry,"a shut loaded cylinder does not click");
        for(int i=1;i<=20;i++) {right.aim.rotation=right.grip.rotation=turned(1.8f-.09f*i,-.9f+.045f*i);tick();}
        right.aim.rotation=right.grip.rotation={};for(int i=0;i<12;i++) tick();
    };
    if(ejects) {heard=0;eject();Require(ammo.loaded==0 && heard==vr::SoundUnload,"the magazine ejects, sounding only its removal");}
    if(ejects) Require(vr::ReadWeapon().dry && vr::ReloadHint(vr::ReadWeapon()),"a gun with its ammunition out clicks its trigger and has a hint");
    int before=ammo.loaded;
    retrieve();
    auto tilted=Turn({1,0,1},.52f);
    left.grip=grip_for(Approach(feed,gun,-.02f,tilted,.02f,1));
    Require(tick().magazine_guided,"tilted, offset ammunition is captured at the opening");
    left.grip=grip_for(Approach(feed,gun,.5f*travel,tilted,.02f,1));tick();tick();
    auto half=tick();
    Require(half.phase==vr::ReloadPhase::FreshMagazine && ammo.loaded==before &&
        (half.magazine.position-FeedAt(feed,gun,.5f*travel).position).Length()<1e-4f,"the ammunition follows the push along its path");
    Require(half.dry && vr::ReloadHint(half),"a gun with its ammunition on the way in clicks its trigger and has a hint");
    left.grip=grip_for(Approach(feed,gun,travel+.03f,tilted,.02f,1));
    heard=0;auto home=tick();
    int expected=profile.loader==vr::Loader::Magazine ? ammo.capacity:before+1;
    Require(ammo.loaded==expected,"pushing home loads once without releasing the grip");
    tick();Require(ammo.loaded==expected,"a held grip after loading cannot transfer again");
    Require(home.phase==(profile.action || profile.breech_swing ? vr::ReloadPhase::NeedsRack:vr::ReloadPhase::Ready),
        "an empty load needs the action exactly when the weapon has one, or a cylinder its flick");
    Require(home.dry==(home.phase==vr::ReloadPhase::NeedsRack),"a fresh load clicks until its action is worked or cylinder shut");
    Require(bool(vr::ReloadHint(home))==(home.phase==vr::ReloadPhase::NeedsRack),"a fresh load has a hint until it can fire");
    Require((heard&(vr::SoundLoad|vr::SoundSeat))==(vr::SoundLoad|vr::SoundSeat) && !(heard&(vr::SoundCock|vr::SoundUnload)) &&
        bool(heard&vr::SoundClose)==(profile.breech && !profile.action && !profile.breech_swing),
        "pushing ammunition home sounds its entry and seating, and a breech without an action or cylinder closing");
    if(profile.loader==vr::Loader::Single)
        Require(vr::PresentAmmo(home)==vr::AmmoPresentation::Inserted,"a loaded launcher shows its rocket");
    if(profile.breech_swing) {
        for(int i=0;i<20;i++) tick();
        auto waiting=tick();
        Require(waiting.breech_open>.999f && !waiting.can_fire && vr::PresentAmmo(waiting)==vr::AmmoPresentation::Held &&
            (waiting.magazine.position-FeedAt(feed,gun,travel).position).Length()<1e-3f,
            "a loaded cylinder stays open, its speedloader at the seat, until flicked shut");
        left.squeeze=1;left.grip={{},{-.24f,1.12f,.1f},true};tick();tick();
        Require(tick().phase==vr::ReloadPhase::NeedsRack,"no second speedloader is taken while the cylinder is open");
        left.squeeze=0;left.grip={{},{-.25f,1.3f,-.4f},true};tick();
        flick_shut();
        Require(tick().breech_open<.001f && ammo.loaded==expected,"the shut cylinder keeps its rounds");
    }
    // A breech without an action or cylinder closes once loaded.
    else if(profile.breech && !profile.action) {
        for(int i=0;i<4;i++) tick();
        Require(tick().breech_open<.001f,"a loaded breech closes by itself");
    }
    // Grab off-centre and let the hand drift while pulling the action; a sliding barrel anywhere along it.
    const auto& rail=profile.rail;float off=std::min(.05f,rail.grab_radius*.5f);
    vr::Vec3 grab_at=profile.sliding_barrel ? profile.support_palm+vr::Vec3{0,0,-.20f}+profile.breech_shift:rail.rest+vr::Vec3{0,off,0};
    auto at=[&](float pull,float drift) {
        return gun.position+vr::Rotate(gun.rotation,grab_at+rail.axis*(rail.travel*pull)+vr::Vec3{0,drift,0});
    };
    auto operate=[&] {
        heard=0;left.squeeze=0;tick();left.grip={{},at(0,0),true};left.squeeze=1;
        Require(tick().slide_grabbed,"the action can be grabbed off-centre");
        left.grip.position=at(.6f,.02f);auto partway=tick();
        Require(!profile.breech || std::fabs(partway.breech_open-(1-partway.mechanism_pull))<1e-6f,"a closing breech follows the hand");
        Require(!profile.breech || (partway.left_hand.position-at(.6f,0)).Length()<.001f,"the hand closing a breech is drawn on it");
        left.grip.position=at(1.1f,.03f);auto pulled=tick();
        if(profile.pump) {
            Require(!pulled.can_fire,"a pump also needs its return stroke");
            left.grip.position=at(0,.02f);
        }
        auto ready=tick();
        Require(ready.can_fire && ammo.loaded==expected && ready.breech_open==0,"operating the action readies the weapon without another transfer");
        Require(!ready.dry && !pulled.dry,"a readied gun does not click, nor one with its action held back");
        Require(heard==(vr::SoundCock|vr::SoundCockReturn),"operating the action sounds its pull and return");
        Require(!profile.sliding_barrel || ready.two_handed,"the hand that closed the barrel braces the gun there");
    };
    if(profile.action) operate();
    // Opening the hand partway in seats from that depth.
    left.squeeze=0;tick();
    if(ejects) eject();
    else ammo.loaded=0,ammo.reserve=total;
    before=ammo.loaded;retrieve();
    left.grip=grip_for(Approach(feed,gun,0,tilted,.02f,1));tick();
    left.grip=grip_for(Approach(feed,gun,.4f*travel,tilted,.02f,1));tick();left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::Seating && ammo.loaded==before,"releasing captured ammunition seats it from its depth");
    for(int i=0;i<6;i++) tick();
    Require(ammo.loaded==(profile.loader==vr::Loader::Magazine ? ammo.capacity:before+1),"partial-depth seating commits exactly once");
    // Releasing uncaptured ammunition drops it without spending rounds; an open breech stays open.
    if(profile.breech && profile.action) operate();
    if(profile.breech_swing) flick_shut();
    for(int i=0;i<4;i++) tick();
    if(ejects) eject();
    else ammo.loaded=0,ammo.reserve=total;
    retrieve();left.grip=grip_for(Approach(feed,gun,-.02f,{},.12f,0));left.squeeze=0;auto dropped=tick();
    Require(ammo.loaded==0 && ammo.reserve==total && !vr::ReadWeapon().magazine_in_hand,"an uncaptured release drops the ammunition");
    Require(!profile.breech || (dropped.phase==vr::ReloadPhase::Removed && dropped.breech_open>.999f),"a dropped round leaves the breech open");
}
// Each step's hint is worded for the gun by what it loads, and shows once the step has lasted 5 s; an empty gun's
// step only from its first trigger pull.
static void CheckReloadHints() {
    checking="reload hints";
    auto frame=[](const char* name,vr::ReloadPhase phase,int loaded) {
        vr::WeaponFrame f;f.manual=true;f.generation=1;f.profile=vr::Profile(name);f.phase=phase;f.ammo.loaded=loaded;return f;
    };
    auto says=[&](const char* name,vr::ReloadPhase phase,const char* text) {
        const char* hint=vr::ReloadHint(frame(name,phase,0));
        return hint && std::strcmp(hint,text)==0;
    };
    using P=vr::ReloadPhase;
    Require(says("BG1_AK1",P::Ready,"PULL OUT THE MAGAZINE") && says("BG1_P90",P::Ready,"PULL OUT THE MAGAZINE"),
        "a magazine taken out by hand is pulled out");
    Require(says("BG1_PST",P::Ready,"HOLD A TO EJECT THE MAGAZINE") && says("BG1_SMG",P::Ready,"HOLD A TO EJECT THE MAGAZINE"),
        "a magazine that drops free is ejected with A");
    Require(says("BG1_MGN",P::Ready,"FLICK LEFT TO OPEN THE CYLINDER") && says("BG1_GRL",P::Ready,"PUSH THE BARREL FORWARD") &&
        says("BG1_SHG",P::Ready,"TAKE A SHELL FROM YOUR LEFT HIP") && says("BG1_RPG",P::Ready,"TAKE A ROCKET FROM YOUR LEFT HIP"),
        "an empty cylinder, barrel, tube or launcher says how it is opened or loaded");
    Require(says("BG1_AK1",P::Removed,"TAKE A MAGAZINE FROM YOUR LEFT HIP") && says("BG1_MGN",P::Removed,"TAKE A SPEEDLOADER FROM YOUR LEFT HIP"),
        "ammunition out is taken from the hip");
    Require(says("BG1_P90",P::FreshMagazine,"BRING THE MAGAZINE TO THE WELL") && says("BG1_SHG",P::FreshMagazine,"BRING THE SHELL TO THE LOADING PORT") &&
        says("BG1_GRL",P::FreshMagazine,"BRING THE GRENADE TO THE BARREL"),"fresh ammunition is brought to where it goes");
    Require(says("BG1_PST",P::NeedsRack,"PULL THE SLIDE BACK") && says("BG1_SNR",P::NeedsRack,"PULL THE BOLT BACK") &&
        says("BG1_SHG",P::NeedsRack,"PUMP BACK, THEN FORWARD") && says("BG1_MGN",P::NeedsRack,"FLICK RIGHT TO CLOSE THE CYLINDER") &&
        says("BG1_GRL",P::NeedsRack,"PULL THE BARREL BACK"),"an action still to work says how");
    auto spent=frame("BG1_MGN",P::Removed,0);spent.spent_in=true;
    auto guided=frame("BG1_AK1",P::FreshMagazine,0);guided.magazine_guided=true;
    Require(std::strcmp(vr::ReloadHint(spent),"TIP THE MUZZLE UP")==0 && std::strcmp(vr::ReloadHint(guided),"PUSH IT IN")==0,
        "spent ammunition is tipped out and caught ammunition pushed in");
    Require(!vr::ReloadHint(frame("BG1_AK1",P::Ready,5)) && !vr::ReloadHint(frame("BG1_AK1",P::Seating,0)),
        "a loaded gun and seating ammunition have no hint");
    auto button=frame("BG1_AK1",P::Ready,0);button.manual=false;
    Require(!vr::ReloadHint(button),"button reloads have no hint");
    vr::HintClock clock;auto empty=frame("BG1_AK1",P::Ready,0);
    Require(!vr::ShownReloadHint(clock,empty,false,0) && !vr::ShownReloadHint(clock,empty,false,30),"carrying an empty gun shows no hint");
    vr::ShownReloadHint(clock,empty,true,30);
    Require(!vr::ShownReloadHint(clock,empty,false,34.9),"an empty gun's hint waits 5 s after its first trigger pull");
    Require(vr::ShownReloadHint(clock,empty,false,35),"an empty gun's hint shows 5 s after its first trigger pull");
    auto out=frame("BG1_AK1",P::Removed,0);
    Require(!vr::ShownReloadHint(clock,out,false,36) && !vr::ShownReloadHint(clock,out,false,40.9),"a new step starts its own 5 s");
    Require(vr::ShownReloadHint(clock,out,false,41),"a step after the first needs no trigger pull");
    Require(!vr::ShownReloadHint(clock,vr::WeaponFrame{},false,42) && !vr::ShownReloadHint(clock,out,false,46.9),
        "leaving play starts the step's 5 s again");
    checking="";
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
        auto seated=PistolAt(gun,-.02f);
        auto hand=vr::PistolHand(grasp,seated);
        auto magazine=vr::PistolMagazine(grasp,hand);
        Require(Captures(gun,magazine),"feed-end insertion works with pitched, yawed and rolled weapons");
        auto arm=vr::SolveAttachedArm({-.18f,1.42f,.06f},hand.position,{-.42f,1.15f,.12f},.255f,.25f);
        Require((arm.wrist-hand.position).Length()<1e-5f &&
            std::fabs((arm.elbow-arm.shoulder).Length()-.255f)<1e-4f &&
            std::fabs((arm.wrist-arm.elbow).Length()-.25f)<1e-4f,
            "reach resolution keeps the magazine grasp attached and preserves arm lengths");
        Require((magazine.position-seated.position).Length()<1e-5f,"hand/object attachment survives arbitrary rotation");
        auto backwards=magazine;backwards.rotation=vr::Multiply(gun.rotation,{0,1,0,0});
        Require(!Captures(gun,backwards),"backwards magazine is rejected");
        auto inverted=magazine;inverted.rotation=vr::Multiply(gun.rotation,{0,0,1,0});
        Require(!Captures(gun,inverted),"upside-down magazine is rejected");
    }
    gun.rotation={};
    vr::Pose head{{},{0,1.65f,0},true},far_hand{{},{-1.2f,2,-1.5f},true};
    auto reachable=vr::PistolReach(grasp,head,far_hand);
    Require((reachable.position-vr::Vec3{-.18f,1.42f,.06f}).Length()<=grasp.arm_reach+1e-5f &&
        (reachable.position-far_hand.position).Length()>.3f,"extreme reach moves the shared hand/object pose, not the whole arm away from the body");
    // A wrist at the old trigger sphere leaves the actual feed end in front of it.
    vr::Pose old_wrist{{},gun.position+profile.magazine,true};
    Require(!Captures(gun,vr::PistolMagazine(grasp,old_wrist)),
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
    auto bad=PistolAt(gun,-.02f);bad.rotation={0,1,0,0};
    left.grip=vr::PistolHand(grasp,bad);left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::Removed && ammo.loaded==0 && ammo.reserve==30,
        "releasing a misaligned magazine drops it without spending ammunition");
    retrieve();left.grip=vr::PistolHand(grasp,PistolAt(gun,-.02f));
    auto held=tick();
    Require(held.magazine_guided && held.left_shape==vr::HandShape::Magazine &&
        (vr::PistolMagazine(grasp,held.left_hand).position-held.magazine.position).Length()<1e-5f,
        "capture moves hand and magazine together");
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
    left.grip=vr::PistolHand(grasp,PistolAt(gun,-.02f));left.squeeze=0;
    Require(tick().phase==vr::ReloadPhase::Seating,"start another seating motion for interruption check");
    auto switched=vr::UpdateWeapon(20,"BG1_AK1",tracking,ammo);
    Require(switched.phase==vr::ReloadPhase::Ready && ammo.loaded==0 && ammo.reserve==30,
        "weapon replacement during seating leaves all rounds in reserve");
    auto returned=tick();
    Require(returned.phase==vr::ReloadPhase::Ready && ammo.loaded==0 && ammo.reserve==30,
        "returning to the pistol cannot commit an abandoned seating motion");
}
// The worn health display: shown for a glance at the back of the left wrist, hidden while the hand holds forward
static void CheckWristFace() {
    vr::Pose head{{},{0,1.65f,0},true};
    vr::Pose looking_down=head;looking_down.rotation=Turn({1,0,0},-.70f);
    // Palm down, fingers to the right, thumb towards the body, rolled 35 degrees back towards the eyes
    // grip axes X down, Y towards the body, Z to the left: a 120 degree turn about (1,-1,-1)
    vr::Quat watch_check=vr::Multiply(Turn({1,0,0},.61f),Turn({1,-1,-1},2.0943951f));
    vr::Pose wrist{watch_check,{-.05f,1.35f,-.30f},true};
    auto face=vr::WristFace(wrist,{});
    Require(vr::Rotate(face.rotation,{0,0,1}).y>.5f,"the watch faces up out of the back of a palm-down hand");
    Require(vr::Rotate(face.rotation,{1,0,0}).x>.9f,"the watch's text runs towards the fingers");
    Require(vr::Glanced(face,looking_down,false),"looking down at the raised wrist shows the watch");
    Require(!vr::Glanced(face,head,false),"the watch stays hidden while looking ahead");
    vr::Pose holding{{},{-.25f,1.3f,-.4f},true};
    Require(!vr::Glanced(vr::WristFace(holding,{}),looking_down,false),"a hand held forward keeps the watch hidden");
    // 47 degrees between the face and the eyes: not shown at first, kept once shown
    vr::Pose tilted=wrist;
    for(float roll=0;roll<1.5f;roll+=.005f) {
        tilted.rotation=vr::Multiply(Turn({1,0,0},-roll),watch_check);
        auto f=vr::WristFace(tilted,{});auto to_eye=vr::Normalized(looking_down.position-f.position);
        auto n=vr::Rotate(f.rotation,{0,0,1});
        if(n.x*to_eye.x+n.y*to_eye.y+n.z*to_eye.z<std::cos(47*3.14159265f/180)) break;
    }
    Require(!vr::Glanced(vr::WristFace(tilted,{}),looking_down,false) && vr::Glanced(vr::WristFace(tilted,{}),looking_down,true),
            "the watch turns on and off at different angles");
    // On a drawn forearm that runs 35 degrees off the grip's +Z, the watch lies on the forearm, not along the grip
    vr::Vec3 forearm_back=vr::Rotate(vr::Multiply(watch_check,Turn({0,1,0},.61f)),{0,0,.25f});
    vr::Forearm arm{wrist.position,wrist.position+forearm_back,true};
    auto worn=vr::WristFace(wrist,arm);
    auto along=vr::Normalized(arm.wrist-arm.elbow),normal=vr::Rotate(worn.rotation,{0,0,1});
    Require(vr::Dot(vr::Rotate(worn.rotation,{1,0,0}),along)>.999f,"the watch's text runs along the drawn forearm");
    Require(std::fabs(vr::Dot(normal,along))<1e-4f && normal.y>.5f,"the watch faces out of the drawn forearm's back");
    auto off=worn.position-arm.wrist;
    Require(std::fabs(vr::Dot(off,along)+.03f)<1e-4f && std::fabs(vr::Dot(off,normal)-.03f)<1e-4f,
            "the watch sits 3 cm up the drawn forearm from the wrist and 3 cm out of it");
}

// The left forearm's roll: the turn about the forearm is found, and a bend across it adds nothing
static void CheckForearmTwist() {
    vr::Vec3 axis=vr::Normalized({.3f,-.2f,.9f}),other=vr::Normalized({.1f,1,0});
    for(float roll:{-2.5f,-.8f,0.f,.4f,1.6f}) {
        Require(std::fabs(vr::TwistAbout(vr::TurnAbout(axis,roll),axis)-roll)<1e-4f,"a turn about the forearm is read back");
        auto about_other=vr::Product(vr::RotateFromTo(other,axis),vr::Product(vr::TurnAbout(axis,roll),vr::RotateFromTo(axis,other)));
        Require(std::fabs(vr::TwistAbout(about_other,other)-roll)<1e-3f,"the roll is read about the axis it is taken about");
    }
    Require(std::fabs(vr::TwistAbout(vr::RotateFromTo(axis,{.5f,.1f,.8f}),axis))<1e-4f,"a bend across the forearm reads no roll");
    // The drawn roll, centred on a quarter turn, follows a wrist turning a degree at a time through and past the ends
    // of the old -90 to 270 range without a jump, and wraps only 225 degrees from the centre.
    constexpr float degree=.017453293f,quarter=1.5707963f;
    auto read=[&](float roll) {return vr::TwistAbout(vr::TurnAbout(axis,roll),axis);};
    float last=vr::ContinuousRoll(read(0),quarter,0,false);bool smooth=true,followed=true;
    for(int step=0;step>=-130;step--) {
        float roll=vr::ContinuousRoll(read(step*degree),quarter,last,true);
        smooth&=std::fabs(roll-last)<1.5f*degree;followed&=std::fabs(roll-step*degree)<1e-3f;last=roll;
    }
    Require(smooth && followed,"turning the wrist on past -90 degrees, to -130, keeps the roll continuous");
    for(int step=-130;step<=310;step++) {
        float roll=vr::ContinuousRoll(read(step*degree),quarter,last,true);
        smooth&=std::fabs(roll-last)<1.5f*degree;followed&=std::fabs(roll-step*degree)<1e-3f;last=roll;
    }
    Require(smooth && followed,"turning it back through 270 degrees, to 310, keeps the roll continuous");
    float wrapped=vr::ContinuousRoll(read(320*degree),quarter,vr::ContinuousRoll(read(316*degree),quarter,last,true),true);
    Require(std::fabs(wrapped-(320-360)*degree)<1e-3f,"past 315 degrees, 225 from the centre, the roll wraps a turn");
    Require(std::fabs(vr::ContinuousRoll(read(300*degree),quarter,wrapped,true)-(300-360)*degree)<1e-3f,
        "once wrapped it stays wrapped coming back, until 225 degrees the other way");
    // Both arm bones carried with the elbow's hinge: each lies along its new direction, the hinge goes onto the new
    // one, and the forearm turns against the upper arm about the hinge alone, however the arm is swung.
    {
        auto apply=[](const vr::Matrix& m,vr::Vec3 v) {return vr::Vec3{v.x*m.m[0]+v.y*m.m[4]+v.z*m.m[8],v.x*m.m[1]+v.y*m.m[5]+v.z*m.m[9],v.x*m.m[2]+v.y*m.m[6]+v.z*m.m[10]};};
        const vr::Vec3 upper{.1f,-.3f,-.05f},fore{.05f,-.05f,-.28f},hinge=vr::Cross(upper,fore);
        const vr::Vec3 to_upper{-.2f,-.2f,-.1f},to_fore{-.1f,.15f,-.2f},to_hinge=vr::Cross(to_upper,to_fore);
        auto carry_upper=vr::AlignWithHinge(upper,hinge,to_upper,to_hinge),carry_fore=vr::AlignWithHinge(fore,hinge,to_fore,to_hinge);
        Require(vr::Dot(apply(carry_upper,vr::Normalized(upper)),vr::Normalized(to_upper))>.9999f &&
                vr::Dot(apply(carry_fore,vr::Normalized(fore)),vr::Normalized(to_fore))>.9999f,"each arm bone is carried onto its new direction");
        Require(vr::Dot(apply(carry_upper,vr::Normalized(hinge)),vr::Normalized(to_hinge))>.9999f &&
                vr::Dot(apply(carry_fore,vr::Normalized(hinge)),vr::Normalized(to_hinge))>.9999f,"and the elbow's hinge onto the new hinge");
        vr::Matrix inverse;vr::Inverse(carry_upper,inverse);
        Require(std::fabs(vr::TwistAbout(vr::Product(inverse,carry_fore),to_upper))<1e-3f,
                "so the forearm turns against the upper arm about the hinge alone, with no roll about the upper arm");
    }
    // A tracked elbow 10 cm out from a straight reach bends the solved elbow its way; one 1 cm off the line says
    // nothing, and the arm bends towards the usual pole.
    {
        const vr::Vec3 shoulder{0,1.4f,0},hand{0,1.0f,-.4f},fallback{-.3f,.9f,.1f},out{.1f,1.2f,-.2f};
        auto pole=vr::ElbowPole(shoulder,hand,out,fallback);
        auto joints=vr::SolveArm(shoulder,hand,pole,.3f,.3f);
        Require(joints.elbow.x>.05f,"a tracked elbow off the reach bends the arm its way");
        Require(vr::ElbowPole(shoulder,hand,{.01f,1.2f,-.2f},fallback).x==fallback.x,"one on the reach leaves the usual pole");
    }
    // A left forearm held forward from an upper arm hanging down: thumb up is no pronation, and the thumb turned in,
    // palm down, a quarter turn of it; palm up a quarter turn the other way.
    {
        const vr::Vec3 upper{0,-1,0},fore{0,0,-1},hinge=vr::Cross(upper,fore);
        auto wrist=[](vr::Vec3 thumb) {vr::Matrix m=vr::Matrix::Identity();m.m[4]=-thumb.x;m.m[5]=-thumb.y;m.m[6]=-thumb.z;return m;};
        Require(std::fabs(vr::LeftPronation(fore,hinge,wrist({0,1,0})))<1e-4f,"a left thumb up across the hinge is not pronated");
        Require(std::fabs(vr::LeftPronation(fore,hinge,wrist({1,0,0}))-quarter)<1e-4f &&
                std::fabs(vr::LeftPronation(fore,hinge,wrist({-1,0,0}))+quarter)<1e-4f,
                "turned palm down it is pronated a quarter turn, palm up a quarter turn the other way");
    }
    Require(std::fabs(vr::ContinuousRoll(read(-80*degree),quarter,0,false)-(-80*degree))<1e-3f &&
        std::fabs(vr::ContinuousRoll(read(-100*degree),quarter,0,false)-260*degree)<1e-3f,
        "without a last roll, the roll is taken from -90 to 270 degrees as before");
}

// A flick of the revolver to the left swings its cylinder out, and one to the right swings it back in, empty or
// not. A flick starts from a hand that hasn't rolled its way for a moment, rolls 30 degrees, and swings the muzzle
// further, at least 60 degrees, or snaps the wrist. A slow roll, a short quick one, one out of a hand rolling that
// way, the hand rolling back after a flick, the controller jumping in one update, or turning the gun over to look at
// it does nothing. A pause or a moment's counter-roll halfway doesn't end a flick. One that has nothing to do, such
// as the wind-up the other way, doesn't hold off the next.
static void CheckRevolverFlick() {
    checking="BG1_MGN flick";
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{6,18,6};
    // the hand's roll, positive to the left, its muzzle's tip up and swing, and the steps heard since the last move
    float at=0,up=0,yaw=0;uint8_t sounds=0;
    vr::WeaponFrame gun;
    auto tick=[&] {
        right.aim.rotation=right.grip.rotation=vr::Multiply(Turn({0,1,0},yaw),vr::Multiply(Turn({1,0,0},up),Turn({0,0,1},at)));
        tracking.display_seconds+=1/60.;
        gun=vr::UpdateWeapon(107,"BG1_MGN",tracking,ammo);sounds|=gun.sounds;
    };
    auto hold=[&](float seconds) {for(int i=0;i<int(seconds*60);i++) tick();};
    // roll `by` radians at `rate` radians a second, after the hand has rested, the muzzle swinging twice as far as a
    // flick swings it (flicks in the headset swung it 1.5 to 2.8 times their roll)
    auto roll=[&](float by,float rate,float rest=.6f) {
        hold(rest);sounds=0;
        int steps=std::max(1,int(std::fabs(by)/rate*60+.5f));
        for(int i=0;i<steps;i++) {at+=by/steps;yaw+=2*std::fabs(by)/steps;tick();}
    };
    // roll `by` radians over `seconds` as a hand does, speeding up and slowing down, after the hand has rested; a flick
    // swings the muzzle twice as far, a look turns the gun in place
    auto swing=[&](float by,float seconds,bool flick=true) {
        hold(.6f);sounds=0;
        int steps=int(seconds*60+.5f);float from=at,swing_from=yaw;
        for(int i=1;i<=steps;i++) {
            float t=float(i)/steps,eased=t-std::sin(6.2831853f*t)/6.2831853f;
            at=from+by*eased;if(flick) yaw=swing_from+2*std::fabs(by)*eased;tick();
        }
    };
    // a roll is judged once it has stopped, so each look lets the hand rest a moment first
    auto shut=[&] {hold(.1f);return gun.phase==vr::ReloadPhase::Ready;};
    auto open=[&] {hold(.1f);return gun.phase==vr::ReloadPhase::Removed;};
    roll(.5f,.5f);Require(shut(),"rolling the revolver slowly leaves it shut");
    roll(.35f,9);Require(shut(),"a quick roll of 20 degrees to the left leaves it shut");
    hold(.6f);for(int i=0;i<10;i++) {at+=4.f/60;tick();}
    roll(.9f,9,0);Require(shut(),"a flick out of a hand already rolling leaves it shut");
    hold(.6f);at+=.6f;yaw+=1.2f;tick();Require(shut(),"the controller jumping in one update leaves it shut");
    roll(-.9f,9);Require(shut(),"flicking it to the right leaves it shut");
    roll(.9f,9);Require(open() && ammo.loaded==0 && ammo.reserve==24,"flicking it to the left swings the cylinder out");
    roll(-.9f,9,0);Require(open(),"the hand rolling straight back leaves it open");
    roll(-.9f,9,.2f);Require(open(),"a flick to the right within half a second of the last leaves it open");
    roll(.9f,9);Require(open(),"flicking the open cylinder further left leaves it open");
    roll(-1.f,1.f);Require(open(),"rolling it back slowly leaves the cylinder open");
    hold(.6f);at-=.6f;yaw+=1.2f;tick();Require(open(),"the controller jumping right in one update leaves it open");
    roll(-.9f,9);
    Require(shut() && ammo.loaded==6 && ammo.reserve==18 && (sounds&vr::SoundClose),
        "flicked shut before its speedloader is tipped out, the cylinder keeps its rounds");
    roll(.9f,9);Require(open() && ammo.loaded==0 && ammo.reserve==24 && gun.spent_in,"a flick to the left opens it again");
    up=1;hold(.3f);up=0;hold(.3f);Require(open() && !gun.spent_in,"tipped up, its speedloader falls out");
    roll(-.9f,9);Require(shut() && ammo.loaded==0 && ammo.reserve==24,"flicked shut emptied, the cylinder has no rounds");
    roll(.9f,9);Require(open() && ammo.loaded==0 && ammo.reserve==24,"a flick to the left opens the empty cylinder");
    // A hand's flick: 45 degrees in 0.16 s, peaking near 10 rad/s, about a third of it slower than 6.
    swing(-.785f,.16f);Require(shut(),"a hand's flick of 45 degrees to the right shuts it");
    swing(.785f,.16f);Require(open(),"a hand's flick of 45 degrees to the left opens it");
    swing(-.5f,.16f);Require(open(),"a hand's flick of 29 degrees leaves it open");
    // Flicks of 33 to 39 degrees in about 0.1 s failed at a 40 degree threshold in the headset.
    swing(-.61f,.1f);Require(shut(),"a hand's flick of 35 degrees in 0.1 s shuts it");
    swing(.61f,.1f);Require(open(),"a hand's flick of 35 degrees in 0.1 s opens it");
    // A wind-up the other way, 30 degrees or more in the headset, once counted and held off the flick after it.
    roll(.6f,9);roll(-.9f,9,0);Require(shut(),"a flick to the right straight after a wind-up to the left shuts it");
    roll(-.6f,9);roll(.9f,9,0);Require(open(),"a flick to the left straight after a wind-up to the right opens it");
    // In the headset a right flick was dropped after the hand had rolled right, then left, within 0.15 s, and when
    // it paused for a moment halfway.
    roll(-.2f,4);roll(.3f,9,0);roll(-.9f,9,0);Require(shut(),"a flick to the right after a roll right, then left, shuts it");
    roll(.9f,9);Require(open(),"a flick to the left opens it again");
    roll(-.45f,9);tick();tick();tick();roll(-.45f,9,0);Require(shut(),"a flick to the right that pauses 0.05 s halfway shuts it");
    // Turning the revolver over to look at it opened the cylinder in the headset.
    swing(1.57f,.4f,false);Require(shut(),"turning it 90 degrees to the left over 0.4 s to look at it leaves it shut");
    swing(-1.57f,.4f,false);Require(shut(),"turning it back leaves it shut");
    // Quick looks counted in the headset: 101 degrees in 0.18 s, the muzzle swinging 70, and 88 in 0.19 s, 5.
    swing(1.54f,.19f,false);Require(shut(),"a quick turn of 88 degrees to the left in place leaves it shut");
    roll(.9f,9);Require(open(),"a flick to the left opens it");
    swing(-1.54f,.19f,false);Require(open(),"a quick turn of 88 degrees to the right in place leaves it open");
    hold(.6f);for(int i=1;i<=11;i++) {at-=1.76f/11;yaw+=1.22f/11;tick();}
    Require(open(),"a quick roll of 101 degrees to the right, its muzzle swinging 70, leaves it open");
    // Left flicks failed in the headset as 24 and 22 degrees either side of a 10 degree counter-roll, each half short.
    roll(-.9f,9);Require(shut(),"a flick to the right shuts it");
    hold(.6f);for(int i=0;i<3;i++) {at+=.14f;yaw+=.3f;tick();}
    hold(.5f);for(int i=0;i<2;i++) {at+=.19f;yaw+=.3f;tick();}
    Require(shut(),"two short rolls to the left half a second apart leave it shut");
    hold(.6f);sounds=0;
    for(int i=0;i<3;i++) {at+=.14f;yaw+=.3f;tick();}
    for(int i=0;i<2;i++) {at-=.09f;tick();}
    for(int i=0;i<2;i++) {at+=.19f;yaw+=.3f;tick();}
    Require(open(),"a flick to the left split by a moment's counter-roll opens it");
    // The counter-roll inside a split flick once carried the hand's roll straight back on, past the half second.
    roll(-.9f,9);Require(shut(),"a flick to the right shuts it");
    hold(.6f);
    for(int i=0;i<3;i++) {at+=.14f;yaw+=.3f;tick();}
    for(int i=0;i<2;i++) {at-=.09f;tick();}
    for(int i=0;i<2;i++) {at+=.19f;yaw+=.3f;tick();}
    for(int i=0;i<6;i++) {at-=.15f;yaw+=.3f;tick();}
    Require(open(),"rolling straight back after a split flick leaves it open");
    // A left flick failed in the headset as a snap of 46 degrees in 0.06 s peaking at 35 rad/s, the muzzle turning 21.
    roll(-.9f,9);Require(shut(),"a flick to the right shuts it");
    hold(.6f);for(int i=0;i<2;i++) {at+=.4f;tick();}
    Require(open(),"a snap of the wrist of 46 degrees in place at 24 rad/s opens it");
    checking="";
}
// After a shot the revolver's hammer is down until A cocks it; a tap only cocks it, a hold also opens the cylinder.
static void CheckRevolverHammer() {
    checking="BG1_MGN hammer";
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{6,18,6};float at=0,yaw=0;vr::WeaponFrame gun; // the hand's roll and its muzzle's swing
    auto tick=[&] {
        right.aim.rotation=right.grip.rotation=vr::Multiply(Turn({0,1,0},yaw),Turn({0,0,1},at));tracking.display_seconds+=1/60.;
        gun=vr::UpdateWeapon(108,"BG1_MGN",tracking,ammo);
    };
    auto hold=[&](float seconds) {for(int i=0;i<int(seconds*60);i++) tick();};
    auto flick=[&](float by) {hold(.6f);for(int i=0;i<6;i++) {at+=by/6;yaw+=std::fabs(by)/3;tick();}hold(.6f);};
    auto press=[&](float seconds) {right.primary=true;hold(seconds);right.primary=false;tick();};
    hold(.2f);Require(gun.can_fire && !gun.hammer_down,"a drawn revolver is cocked");
    ammo.loaded--;tick();
    Require(gun.hammer_down && !gun.can_fire && !gun.dry && gun.phase==vr::ReloadPhase::Ready,
        "a shot leaves the hammer down, the trigger blocked and silent");
    const char* hint=vr::ReloadHint(gun);
    Require(hint && std::string(hint)=="PRESS A TO COCK THE HAMMER","a revolver with its hammer down has a hint to cock it");
    hold(1);Require(gun.hammer_down,"the hammer stays down until A");
    press(.1f);
    Require(!gun.hammer_down && gun.can_fire && gun.phase==vr::ReloadPhase::Ready && ammo.loaded==5,
        "a tap of A cocks the hammer without swinging the cylinder out");
    ammo.loaded--;tick();Require(gun.hammer_down,"another shot leaves the hammer down");
    right.primary=true;tick();Require(!gun.hammer_down && gun.phase==vr::ReloadPhase::Ready,"A cocks the hammer as it is pressed");
    hold(.5f);right.primary=false;tick();
    Require(gun.phase==vr::ReloadPhase::Removed && ammo.loaded==0,"held on, the same press swings the cylinder out");
    flick(-.9f);
    Require(gun.phase==vr::ReloadPhase::Ready && gun.can_fire && !gun.hammer_down && ammo.loaded==4,"a revolver shut again is cocked");
    ammo.loaded--;tick();Require(gun.hammer_down,"the next shot leaves the hammer down again");
    flick(.9f);Require(gun.phase==vr::ReloadPhase::Removed && !gun.hammer_down,"a flick opens the cylinder with the hammer down");
    // Braced with both hands, the support hand keeps hold through a shot and the cocking.
    flick(-.9f);
    vr::RigReport rig{gun.generation,false,false,true};rig.rear_palm={.01f,-.05f,.12f};rig.support_palm={-.01f,-.04f,.02f};
    vr::PublishRig(rig);hold(.2f);
    Require(gun.profile.registered && gun.profile.support_ready,"the revolver registers its palms");
    left.grip={{},vr::Attach(gun.aim,{{},gun.profile.support_palm,true}).position,true};left.squeeze=1;hold(.2f);
    Require(gun.two_handed && gun.can_fire,"the revolver can be braced with both hands");
    ammo.loaded--;tick();Require(gun.hammer_down && gun.two_handed,"a braced shot keeps the support hand on the gun");
    hold(.5f);Require(gun.two_handed,"the support hand stays on while the hammer is down");
    press(.1f);hold(.2f);Require(!gun.hammer_down && gun.two_handed && gun.can_fire,"cocking keeps the support hand on the gun");
    left.squeeze=0;tick();
    checking="";
}
// The gun's turning is smoothed: a tremor of the controller is damped, a deliberate turn followed closely,
// and the shooting palm stays on the controller.
static void CheckSteady() {
    checking="BG1_AK1 smoothing";vr::SetAimSmoothing(true);
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{30,60,30};
    auto tick=[&] {tracking.display_seconds+=1/60.;return vr::UpdateWeapon(105,"BG1_AK1",tracking,ammo);};
    auto first=tick();
    vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.0217f,-.0507f,.4689f};rig.support_palm={.0030f,-.0072f,.2035f};
    vr::PublishRig(rig);tick();
    auto angle=[](vr::Quat a,vr::Quat b) {return 2*std::acos(std::min(1.f,std::fabs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w)));};
    // An 8 Hz tremor of a quarter of a degree.
    float worst=0;vr::WeaponFrame gun;
    for(int i=0;i<120;i++) {
        right.aim.rotation=right.grip.rotation=Turn({1,0,0},.004f*std::sin(2*3.14159265f*8*i/60.f));gun=tick();
        if(i>=60) worst=std::max(worst,angle(gun.aim.rotation,{0,0,0,1}));
    }
    Require(worst<.002f,"a tremor of the controller turns the gun less than half as much");
    Require((gun.aim.position+vr::Rotate(gun.aim.rotation,gun.profile.rear_palm)-right.grip.position).Length()<1e-5f,
        "the smoothed gun keeps its shooting palm on the controller");
    // A deliberate turn at 2 radians a second, for half a second.
    for(int i=1;i<=30;i++) {right.aim.rotation=right.grip.rotation=Turn({0,1,0},2.f*i/60.f);gun=tick();}
    Require(angle(gun.aim.rotation,right.grip.rotation)<.03f,"a deliberate turn is followed within 2 degrees");
    // A slow turn, at 0.2 radians a second for a second, trails as far at 120 Hz as at 60: the filter's speed is the
    // controller's, not its lag over a tick, which grows with the frame rate.
    auto slow=[&](int rate) {
        vr::SetAimSmoothing(false);right.aim.rotation=right.grip.rotation={0,0,0,1};tick();vr::SetAimSmoothing(true);
        for(int i=1;i<=rate;i++) {
            right.aim.rotation=right.grip.rotation=Turn({0,1,0},.2f*i/rate);
            tracking.display_seconds+=1./rate;gun=vr::UpdateWeapon(105,"BG1_AK1",tracking,ammo);
        }
        auto d=vr::Multiply(vr::Conjugate(gun.aim.rotation),right.grip.rotation);
        return 2*std::asin(std::min(1.f,std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z)));
    };
    float at60=slow(60),at120=slow(120);
    Require(std::fabs(at120/at60-1)<.1f,"a slow turn trails as far at 120 Hz as at 60 Hz");
    std::printf("  aim smoothing: a 0.2 rad/s turn trails %.2f deg at 60 Hz, %.2f deg at 120 Hz\n",at60*57.2958f,at120*57.2958f);
    vr::SetAimSmoothing(false);gun=tick();
    Require(angle(gun.aim.rotation,right.grip.rotation)<1e-5f,"switched off, the gun turns with the controller");
    checking="";
}
// With an eye at the sniper's scope its turning is smoothed by the magnification: the tremor seen through the scope
// is about what the bare gun shows, a deliberate turn still followed. Away from the eye it is the bare gun's.
static void CheckScopeSteady() {
    checking="BG1_SNR scope smoothing";vr::SetAimSmoothing(true);
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.32f,-.32f},true};left.grip={{},{-.3f,1.1f,-.15f},true};
    vr::Ammunition ammo{5,10,5};
    auto tick=[&] {tracking.display_seconds+=1/60.;return vr::UpdateWeapon(1170,"BG1_SNR",tracking,ammo);};
    auto first=tick();
    vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.02f,-.04f,.60f};rig.support_palm={0,-.02f,.30f};
    vr::PublishRig(rig);tick();
    // From the vector part of the rotation between them: an acos of their dot product can't resolve these small turns.
    auto angle=[](vr::Quat a,vr::Quat b) {
        auto d=vr::Multiply(vr::Conjugate(a),b);return 2*std::asin(std::min(1.f,std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z)));
    };
    auto scope=[](float zoom,float at_eye) {
        vr::ScopeView view;view.valid=true;view.apparent=std::tan(.4189f);view.field=view.apparent/zoom;view.at_eye=at_eye;
        vr::SetScope(view);
    };
    // The worst turn of the gun under an 8 Hz tremor of a quarter of a degree.
    auto tremor=[&] {
        float worst=0;
        for(int i=0;i<120;i++) {
            right.aim.rotation=right.grip.rotation=Turn({1,0,0},.004f*std::sin(2*3.14159265f*8*i/60.f));
            auto gun=tick();if(i>=60) worst=std::max(worst,angle(gun.aim.rotation,{0,0,0,1}));
        }
        return worst;
    };
    scope(5,0);float bare=tremor();
    scope(5,1);float x5=tremor();
    scope(2,1);float x2=tremor();
    Require(x5*5<bare*1.5f && x2*2<bare*1.5f,"through the scope, a tremor shows about as much as on the bare gun");
    Require(bare<.002f,"away from the eye, the scope's gun is smoothed as any other");
    // A deliberate turn at 2 radians a second, for half a second, with the eye at X5.
    scope(5,1);
    vr::WeaponFrame gun;
    for(int i=1;i<=30;i++) {right.aim.rotation=right.grip.rotation=Turn({0,1,0},2.f*i/60.f);gun=tick();}
    Require(angle(gun.aim.rotation,right.grip.rotation)<.105f,"a deliberate turn at X5 is followed within 6 degrees");
    std::printf("  scope smoothing: tremor %.2f deg bare, %.2f deg seen at X2, %.2f deg seen at X5; X5 turn lag %.2f deg\n",
        bare*57.2958f,x2*2*57.2958f,x5*5*57.2958f,angle(gun.aim.rotation,right.grip.rotation)*57.2958f);
    vr::SetScope({});checking="";vr::SetAimSmoothing(false);
}
// A shot kicks the drawn gun, not the aim, about the shooting hand, and settles.
// The left stick moves along the head, as the game's camera does; along the head as the stick left its centre; or along
// the left controller. Menus take it as it is.
static void CheckMovement() {
    checking="movement";
    auto scene=vr::ReadScene();
    auto turned=[](float degrees) {float half=degrees*.008726646f;return vr::Quat{0,std::sin(half),0,std::cos(half)};};
    vr::Tracking tracking;tracking.active=tracking.focused=true;
    tracking.head={{},{0,1.6f,0},true};
    auto& left=tracking.hands[0];
    left.aim={turned(90),{-.2f,1.2f,-.3f},true};  // pointing left
    left.stick_y=1;
    auto stick=[&](vr::Movement movement,bool gameplay) {
        vr::SetMovement(movement);vr::SetGameplay(gameplay,1);vr::PublishTracking(tracking);
        input::Pad pad;Require(vr::ApplyPad(0,pad),"tracking drives the pad");return pad;
    };
    auto forward=[](const input::Pad& pad) {return std::abs(pad.lx)<=1 && pad.ly==32767;};
    auto right=[](const input::Pad& pad) {return pad.lx==32767 && std::abs(pad.ly)<=1;};
    Require(forward(stick(vr::Movement::Head,true)),"head movement leaves the stick as it is");
    auto hand=stick(vr::Movement::Hand,true);
    Require(hand.lx==-32767 && std::abs(hand.ly)<=1,"hand movement turns forward to where the left controller points");
    auto pitched=[&](float yaw,float pitch) {float half=pitch*.008726646f;return vr::Multiply(turned(yaw),vr::Quat{std::sin(half),0,0,std::cos(half)});};
    left.aim.rotation=pitched(-120,-80);  // down at the hip, its tip towards the back right
    hand=stick(vr::Movement::Hand,true);
    Require(hand.lx==-32767 && std::abs(hand.ly)<=1,"a left controller pointing near straight down keeps its last heading");
    left.aim.rotation=pitched(-90,-50);
    Require(right(stick(vr::Movement::Hand,true)),"40 degrees from straight down, the left controller leads again");
    left.aim.rotation=pitched(90,75);
    stick(vr::Movement::Head,true);
    Require(forward(stick(vr::Movement::Hand,true)),"with no heading yet, a left controller pointing near straight up leaves the head's");
    left.aim.rotation=turned(90);
    Require(forward(stick(vr::Movement::Hand,false)),"menus take the stick as it is");
    Require(forward(stick(vr::Movement::LatchedHead,true)),"latched movement starts along the head");
    tracking.head.rotation=turned(90);
    Require(right(stick(vr::Movement::LatchedHead,true)),"looking left while moving keeps the heading: forward is now to the right");
    left.stick_y=.15f;
    stick(vr::Movement::LatchedHead,true);
    left.stick_y=1;
    Require(forward(stick(vr::Movement::LatchedHead,true)),"back in the dead zone, the next push takes the head anew");
    tracking.head.rotation={};
    auto back=stick(vr::Movement::LatchedHead,true);
    Require(back.lx==-32767 && std::abs(back.ly)<=1,"looking back right keeps that heading: forward is now to the left");
    tracking.recenters++;
    Require(forward(stick(vr::Movement::LatchedHead,true)),"a recentre by the runtime takes the head anew");
    tracking.head.rotation=turned(90);
    stick(vr::Movement::LatchedHead,false);
    Require(forward(stick(vr::Movement::LatchedHead,true)),"after a menu the next push takes the head anew");
    vr::SetMovement(vr::Movement::Head);vr::SetGameplay(scene.gameplay,scene.weapon);vr::PublishTracking({});
}
static void CheckRecoilTuning() {
    checking="live recoil tuning";
    for(float yaw:{0.f,1.1f,3.14159265f}) {
        auto native=vr::Rigid({vr::Multiply({.25881905f,0,0,.96592583f},{0,0,.38268343f,.92387953f}),{.03f,-.05f,.4f},true});
        auto reference=vr::Rigid({{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)},{.2f,1.3f,-.4f},true});
        vr::Matrix grasp;
        Require(vr::CaptureWristGrasp(native,reference,grasp),"the native shooting grasp can be captured in the actual gun model frame");
        auto restored=vr::Product(grasp,vr::RotationOnly(reference));
        auto kick=vr::Rigid({{std::sin(.12f),0,0,std::cos(.12f)},{},true});
        auto moved=vr::Product(grasp,vr::Product(vr::RotationOnly(reference),kick));
        auto expected=vr::Product(vr::RotationOnly(native),kick);
        float rest_error=0,kick_error=0;
        for(int row=0;row<3;row++) for(int axis=0;axis<3;axis++) {
            rest_error=std::max(rest_error,std::fabs(restored.m[row*4+axis]-native.m[row*4+axis]));
            kick_error=std::max(kick_error,std::fabs(moved.m[row*4+axis]-expected.m[row*4+axis]));
        }
        Require(rest_error<1e-5f,"zero recoil preserves the native wrist and finger directions, including a reversed gun reference");
        Require(kick_error<1e-5f,"recoil turns the native grasp without adding a half-turn");
    }
    for(auto name:{"BG1_PST","BG1_SHG","BG1_AK1","BG1_SMG","BG1_RPG","BG1_SNR","BG1_ASR","BG1_HVY","BG1_BNS",
                   "BG1_SM3","BG1_P90","BG1_M16","BG1_GK1","BG1_MP1","BG1_GRL","BG1_MGN","BG1_RM1"}) {
        vr::WeaponFrame weapon;weapon.profile=vr::Profile(name);
        weapon.aim={{0,.38268343f,0,.92387953f},{.18f,1.3f,-.3f},true};
        float angle=weapon.profile.kick_turn;
        weapon.kick={{std::sin(angle*.5f),0,0,std::cos(angle*.5f)},{0,0,weapon.profile.kick_back},true};
        vr::Pose grasp{{.25881905f,0,0,.96592583f},weapon.profile.support_palm,true};
        auto attached=vr::Attach(weapon.aim,grasp);
        auto drawn=vr::DrawnAttachment(weapon,attached),expected=vr::Attach(vr::DrawnAim(weapon),grasp);
        Require((drawn.position-expected.position).Length()<1e-5f &&
            (vr::Rotate(drawn.rotation,{0,1,0})-vr::Rotate(expected.rotation,{0,1,0})).Length()<1e-5f,
            "every gun's attached hand keeps its local position and orientation through recoil and a yawed aim");
    }
    // A shooting wrist has a real offset to its knuckle. Its palm and orientation must both
    // follow the gun through the recoil turn, rather than leaving the knuckle behind the grip.
    auto knuckle=vr::Matrix::Identity();vr::Position(knuckle,{-.075f,.012f,.025f});
    for(float turn:{0.f,12.f/57.29578f,14.f/57.29578f}) {
        vr::Pose pose{{std::sin(turn*.5f),0,0,std::cos(turn*.5f)},{.2f,1.3f,-.4f},true};
        auto orientation=vr::Rigid(pose);vr::Vec3 palm{.18f,1.32f,-.32f};
        auto wrist=vr::WristOnPalm(orientation,knuckle,palm);
        Require(((vr::Position(wrist)+vr::Position(vr::Product(knuckle,wrist)))*.5f-palm).Length()<1e-6f,
            "the shooting palm remains on the recoiling grip through the wrist turn");
        Require((vr::Vec3{wrist.m[4],wrist.m[5],wrist.m[6]}-vr::Rotate(pose.rotation,{0,1,0})).Length()<1e-6f,
            "the shooting hand turns with the recoiling gun");
    }
    const auto ak=vr::GetWeaponRecoil("BG1_AK1"),pistol=vr::GetWeaponRecoil("BG1_PST");
    const auto authored=vr::Profile("BG1_AK1");
    const auto shared=vr::GetSharedRecoil();
    Require(ak.turn==authored.kick_turn && ak.back==authored.kick_back && ak.speed==authored.kick_speed && shared.two_hand==.5f && shared.cap==1.5f,
        "session tuning starts from the authored recoil profile");
    vr::SetWeaponRecoil("BG1_PST",{.12f,.03f,60});
    vr::SetWeaponRecoil("BG1_AK1",{.08f,.025f,15});
    auto independent=vr::GetWeaponRecoil("BG1_PST");
    Require(independent.turn==.12f && independent.back==.03f && independent.speed==60,
        "each gun retains its own lift, pushback and speed");
    vr::Tracking t;t.active=t.focused=true;t.head={{},{0,1.65f,0},true};
    t.hands[1].aim=t.hands[1].grip={{},{.18f,1.3f,-.2f},true};
    t.hands[0].grip={{},{-.3f,1,-.1f},true};
    vr::Ammunition ammo{100,100,100};
    std::string active_name="BG1_AK1";uint32_t active_id=1600;
    auto tick=[&] {t.display_seconds+=1/240.;return vr::UpdateWeapon(active_id,active_name,t,ammo);};
    auto gun=tick();
    auto lift=[](const vr::WeaponFrame& f) {return 2*std::atan2(f.kick.rotation.x,f.kick.rotation.w);};
    struct Peak {float turn=0,back=0,time=0,settled=0;};
    auto shot=[&](bool burst=false) {
        for(int i=0;i<240;i++) tick();
        ammo.loaded--;tick();Peak peak;
        for(int i=1;i<=120;i++) {
            if(burst && i<24) ammo.loaded--;
            auto f=tick();float turn=lift(f);
            if(turn>peak.turn) {
                auto pivot=f.profile.registered ? f.profile.rear_palm:vr::Vec3{};
                peak={turn,(f.kick.position-pivot+vr::Rotate(f.kick.rotation,pivot)).z,float(i)/240};
            }
            if(!peak.settled && turn<peak.turn*.05f) peak.settled=float(i)/240;
        }
        return peak;
    };
    auto slow=shot();
    Require(std::fabs(slow.turn-.08f)<.0002f && std::fabs(slow.back-.025f)<.0001f && std::fabs(slow.time-1/15.f)<.005f,
        "an isolated shot peaks at its configured lift and travel after 1/speed seconds");
    vr::SetWeaponRecoil("BG1_AK1",{.12f,.03f,60});
    auto fast=shot();
    Require(std::fabs(fast.turn-.12f)<.0002f && std::fabs(fast.back-.03f)<.0001f && std::fabs(fast.time-1/60.f)<.005f,
        "editing the equipped gun changes both amplitudes and spring timing without re-equipping");
    gun=tick();t.hands[0].grip=vr::Attach(gun.aim,{{},gun.profile.support_palm,true});tick();
    t.hands[0].squeeze=1;gun=tick();Require(gun.two_handed,"recoil test takes a two-handed hold");
    vr::SetSharedRecoil({.25f,1.2f});auto braced=shot();
    Require(std::fabs(braced.turn-.03f)<.0002f && std::fabs(braced.back-.0075f)<.0001f,
        "two-hand strength scales lift and travel together");
    t.hands[0].squeeze=0;tick();auto burst=shot(true);
    Require(std::fabs(burst.turn-.144f)<.0002f && std::fabs(burst.back-.036f)<.0001f,
        "rapid shots stop at the shared accumulation cap");
    vr::ResetWeaponRecoil("BG1_AK1");gun=tick();
    Require(gun.profile.kick_turn==ak.turn && gun.profile.kick_back==ak.back && vr::GetWeaponRecoil("BG1_AK1").speed==ak.speed &&
        vr::GetWeaponRecoil("BG1_PST").speed==60 && vr::GetSharedRecoil().two_hand==.25f,
        "resetting a gun applies immediately and leaves other guns and shared values alone");
    vr::SetSharedRecoil({});
    Require(vr::GetSharedRecoil().cap==shared.cap && vr::GetWeaponRecoil("BG1_PST").speed==60,
        "resetting shared values leaves per-gun edits alone");
    vr::SetWeaponRecoil("BG1_PST",pistol);vr::SetSharedRecoil(shared);
    for(auto name:{"BG1_SHG","BG1_RM1"}) {
        active_name=name;active_id++;ammo={6,24,6};
        const auto profile=vr::Profile(name);
        const auto defaults=vr::GetWeaponRecoil(name);auto peak=shot();
        Require(defaults.speed==profile.kick_speed && std::fabs(peak.time-1/defaults.speed)<.005f &&
            std::fabs(peak.turn-defaults.turn)<.0005f && std::fabs(peak.back-defaults.back)<.0002f,
            "shotgun defaults reach their own configured peak and use their authored spring speed");
        Require(peak.settled>0 && std::fabs(peak.settled-5.744f/defaults.speed)<.005f,
            "shotgun recoil recovers below 5% on the configured slower spring");
        std::printf("  %s recoil: %.2f deg, %.1f cm, peak %.0f ms, below 5%% at %.0f ms\n",
            name,peak.turn*57.29578f,peak.back*100,peak.time*1000,peak.settled*1000);
    }
    checking="";
}
static void CheckKick() {
    checking="BG1_AK1 kick";vr::SetAimSmoothing(true);
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.grip={{},{-.3f,1.0f,-.1f},true};
    vr::Ammunition ammo{30,60,30};
    auto tick=[&] {tracking.display_seconds+=1/60.;return vr::UpdateWeapon(106,"BG1_AK1",tracking,ammo);};
    auto first=tick();
    vr::RigReport rig{first.generation,false,false,true};rig.rear_palm={.0217f,-.0507f,.4689f};rig.support_palm={.0030f,-.0072f,.2035f};
    vr::PublishRig(rig);
    auto angle=[](vr::Quat a,vr::Quat b) {return 2*std::acos(std::min(1.f,std::fabs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w)));};
    vr::WeaponFrame gun;
    for(int i=0;i<30;i++) gun=tick();
    auto before=gun.aim;ammo.loaded--;tick();tick();auto kicked=tick();
    auto muzzle_up=vr::Rotate(vr::DrawnAim(kicked).rotation,{0,0,-1}).y-vr::Rotate(kicked.aim.rotation,{0,0,-1}).y;
    Require(muzzle_up>.03f && angle(kicked.aim.rotation,before.rotation)<1e-4f,"a shot kicks the drawn gun muzzle-up, not the aim");
    Require(std::fabs((vr::Attach(vr::DrawnAim(kicked),{{},kicked.profile.rear_palm,true}).position-
        vr::Attach(kicked.aim,{{},kicked.profile.rear_palm,true}).position).Length()-kicked.profile.kick_back)<.0001f,
        "the kick turns about the shooting hand and moves it back by the configured travel");
    for(int i=0;i<18;i++) gun=tick();
    Require(angle(vr::DrawnAim(gun).rotation,gun.aim.rotation)<.002f,"the kick settles within a third of a second");
    checking="";vr::SetAimSmoothing(false);
}
// An idle loops its breathing: it jumps back from its cut, carrying on by what it passed it, in whichever loop it
// is; deep in a flourish it starts again at the jump's frame. Other clips, and frames before the cut, are untouched.
// A punch of the free left hand: a closed fist moving knuckles first faster than 2.5 m/s lands once, at the knuckles.
// An open hand, a hand pulled back or swung sideways, a slow reach and a controller that jumps in one update don't
// punch, nor does a second punch within 0.4 s or before the hand has slowed. A hand bracing the gun doesn't punch.
static void CheckPunch() {
    checking="left punch";
    const float dt=1/72.f;
    // The fist moves along `velocity` for `seconds`; returns how many punches landed, and the last.
    auto swing=[&](vr::PunchDetector& d,vr::Pose& grip,vr::Vec3 velocity,float seconds,bool fist,vr::Strike* landed=nullptr) {
        int count=0;
        for(float t=0;t<seconds;t+=dt) {
            grip.position=grip.position+velocity*dt;vr::Strike punch;
            if(d.Update(grip,grip,fist,dt,punch)) {count++;if(landed) *landed=punch;}
        }
        return count;
    };
    auto still=[&](vr::PunchDetector& d,vr::Pose& grip,float seconds) {return swing(d,grip,{},seconds,true);};
    vr::Pose grip{{},{-.2f,1.3f,-.2f},true};
    vr::PunchDetector d;still(d,grip,.1f);
    vr::Strike punch;auto start=grip.position;
    Require(swing(d,grip,{0,0,-4},.12f,true,&punch)==1,"a jab of 4 m/s lands once");
    Require(punch.along.z<-.999f && std::fabs(punch.at.z-(start.z-4*dt*2-.05f))<.03f,
        "it strikes at the knuckles, 5 cm ahead of the grip, along the way the fist moves");
    still(d,grip,.5f);
    Require(swing(d,grip,{0,0,-4},.12f,false)==0,"an open hand doesn't punch");
    still(d,grip,.5f);
    Require(swing(d,grip,{0,0,4},.12f,true)==0,"pulling the fist back doesn't punch");
    Require(swing(d,grip,{4,0,0},.12f,true)==0,"swinging it sideways doesn't punch");
    Require(swing(d,grip,{0,0,-2},.3f,true)==0,"reaching at 2 m/s doesn't punch");
    still(d,grip,.5f);
    vr::Strike jump;grip.position.z-=.2f;Require(!d.Update(grip,grip,true,dt,jump),"a controller that jumps in one update doesn't punch");
    still(d,grip,.5f);
    Require(swing(d,grip,{0,0,-4},.35f,true)==1,"a long swing lands once");
    Require(swing(d,grip,{0,0,-4},.12f,true)==0,"a fist still moving fast doesn't land again");
    still(d,grip,.5f);
    Require(swing(d,grip,{0,0,-4},.08f,true)==1,"a jab after it lands");
    still(d,grip,.05f);
    Require(swing(d,grip,{0,0,-4},.08f,true)==0,"a second jab within 0.4 s doesn't land");
    still(d,grip,.4f);
    Require(swing(d,grip,{0,0,-4},.12f,true)==1,"a second jab once the hand has slowed and 0.4 s passed lands");
    vr::Pose turned{Turn({0,1,0},.5f),{-.2f,1.3f,-.2f},true};still(d,turned,.5f);
    Require(swing(d,turned,vr::Rotate(turned.rotation,{0,0,-5}),.12f,true)==1,"a fist turned 29 degrees punches its own way");
    // A real controller's grip runs across the fist, little finger to thumb; its aim runs along the forearm.
    {
        vr::PunchDetector across;vr::Pose grip{Turn({0,1,0},1.5707964f),{-.2f,1.3f,-.2f},true},aim{{},grip.position,true};
        int landed=0;vr::Strike p;
        for(int i=0;i<40;i++) {aim.position=grip.position;landed+=across.Update(grip,aim,true,dt,p);}
        for(int i=0;i<9;i++) {grip.position.z-=4*dt;landed+=across.Update(grip,aim,true,dt,p);}
        Require(landed==1,"a jab along the aim punches, wherever the grip's own axes point");
        vr::MissedStrike miss;
        for(int i=0;i<40;i++) across.Update(grip,aim,true,dt,p);
        Require(!across.Missed(miss),"a punch that landed reports no miss");
        for(int i=0;i<9;i++) {grip.position.x+=4*dt;across.Update(grip,aim,true,dt,p);}
        for(int i=0;i<40;i++) across.Update(grip,aim,true,dt,p);
        Require(across.Missed(miss) && miss.speed>3.9f && std::fabs(miss.degrees-90)<1,"a fast sideways swing reports its miss");
        Require(!across.Missed(miss),"once");
        Require(!across.Update(grip,aim,true,0,p) && !across.Update(grip,aim,true,0,p),"a repeated sample is skipped");
    }
    // Through UpdateWeapon: a free fist punches; the same fist bracing the gun doesn't.
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head={{},{0,1.65f,0},true};
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={{},{.18f,1.3f,-.2f},true};left.aim=left.grip={{},{-.3f,1.2f,-.15f},true};
    vr::Ammunition ammo{30,60,30};
    auto tick=[&] {tracking.display_seconds+=dt;return vr::UpdateWeapon(107,"BG1_AK1",tracking,ammo);};
    auto first=tick();for(int i=0;i<20;i++) tick();
    Require(first.hand_closure<.01f,"an open free hand is drawn open");
    left.squeeze=.5f;vr::WeaponFrame half;for(int i=0;i<20;i++) half=tick();
    Require(std::fabs(half.hand_closure-.5f)<.02f && half.left_shape==vr::HandShape::Relaxed,
        "a free hand closes as far as its grip is squeezed, still free");
    left.squeeze=1;vr::WeaponFrame closed;for(int i=0;i<20;i++) closed=tick();
    Require(closed.hand_closure>.98f,"a fully squeezed free hand is a fist");
    uint32_t before=tick().punches;
    for(int i=0;i<9;i++) {left.grip.position.z-=4*dt;tick();}
    auto after=tick();
    Require(after.punches==before+1 && !after.two_handed,"a free closed left hand punches");
    left.squeeze=0;for(int i=0;i<40;i++) tick();
    left.grip.position=vr::Attach(first.aim,{{},first.profile.support_palm,true}).position;tick();left.squeeze=1;
    Require(tick().two_handed,"bracing at the support palm attaches");
    before=tick().punches;
    for(int i=0;i<9;i++) {left.grip.position.z-=4*dt;right.grip.position.z-=4*dt;right.aim.position=right.grip.position;tick();}
    Require(tick().punches==before,"the hand bracing the gun doesn't punch, however fast the gun moves");
    left.squeeze=0;tick();
    checking="";
}
static void CheckGunStrike() {
    checking="gun strikes";
    const float dt=1/72.f;
    auto ak=vr::Profile("BG1_AK1"),pistol=vr::Profile("BG1_PST"),revolver=vr::Profile("BG1_MGN");
    Require(ak.strikes && ak.strike_face.z==1 && pistol.strikes && pistol.strike_face.y==-1 && revolver.strike_face.y==-1,
        "long guns strike with the butt, pistols and the revolver with the grip");
    for(auto name:{"BG1_RPG","BG1_GRL"}) {
        auto launcher=vr::Profile(name);
        Require(launcher.strikes && launcher.strike_face.z==1,"launchers strike with their rear end");
    }
    vr::Pose head{{},{0,1.65f,0},true};
    // The gun moves along `velocity` for `seconds`; returns how many strikes landed.
    auto swing=[&](vr::GunStrikeDetector& d,vr::Pose& gun,const vr::WeaponProfile& p,vr::Vec3 velocity,float seconds,
            vr::Strike* landed=nullptr) {
        int count=0;
        for(float t=0;t<seconds;t+=dt) {
            gun.position=gun.position+velocity*dt;vr::Strike hit;
            if(d.Update(gun,p.strike_from_palm,p.strike_face,head,true,dt,hit)) {
                count++;if(landed) *landed={hit.at-gun.position,hit.along}; // the point from the hand
            }
        }
        return count;
    };
    vr::GunStrikeDetector d;
    vr::Pose aimed{{},{.2f,1.3f,-.3f},true};swing(d,aimed,ak,{},.3f);
    Require(swing(d,aimed,ak,{0,0,-4},.12f)==0,"thrusting a long gun muzzle first doesn't strike");
    swing(d,aimed,ak,{},.5f);
    Require(swing(d,aimed,ak,{0,0,4},.12f)==0,"bringing its stock back to the shoulder doesn't strike");
    swing(d,aimed,ak,{},.5f);
    Require(swing(d,aimed,ak,{4,0,0},.12f)==0,"swinging it sideways doesn't strike");
    vr::Pose reversed{Turn({0,1,0},3.1415927f),{.2f,1.3f,-.3f},true};swing(d,reversed,ak,{},.5f);
    vr::Strike hit;
    Require(swing(d,reversed,ak,{0,0,-4},.12f,&hit)==1 && hit.along.z<-.999f,"its butt driven forward strikes once");
    Require(std::fabs(hit.at.z+.2f)<.001f && std::fabs(hit.at.y-.06f)<.001f,
        "at the butt, 20 cm behind the hand");
    swing(d,reversed,ak,{},.5f);
    Require(swing(d,reversed,ak,{0,0,-1.8f},.3f)==0,"slower than 2 m/s doesn't strike");
    swing(d,reversed,ak,{},.5f);
    Require(swing(d,reversed,ak,{0,0,-2.3f},.3f)==1,"2.3 m/s strikes");
    swing(d,reversed,ak,{},.5f);
    // The butt swung round rather than driven along the bore: 60 degrees off its face strikes, 70 doesn't.
    Require(swing(d,reversed,ak,vr::Rotate(Turn({1,0,0},1.0471976f),{0,0,-4}),.12f)==1,"a butt swung 60 degrees off its face strikes");
    swing(d,reversed,ak,{},.5f);
    Require(swing(d,reversed,ak,vr::Rotate(Turn({1,0,0},1.2217305f),{0,0,-4}),.12f)==0,"70 degrees off doesn't");
    swing(d,reversed,ak,{},.5f);
    // Across the floor, square to the way from the head, as a horizontal butt stroke swings.
    vr::Pose across{Turn({0,1,0},1.5707964f),{-.2f,1.3f,-.5f},true};swing(d,across,ak,{},.5f); // the butt straight ahead
    Require(swing(d,across,ak,{4,0,0},.12f)==1,"a butt swung across in front strikes");
    vr::GunStrikeDetector p;vr::Pose held{{},{.2f,1.4f,-.4f},true};swing(p,held,pistol,{},.3f);
    Require(swing(p,held,pistol,{0,-4,0},.12f,&hit)==1 && std::fabs(hit.at.y+.06f)<.001f,
        "a pistol brought down grip first strikes, at the grip");
    swing(p,held,pistol,{},.5f);
    Require(swing(p,held,pistol,{0,4,0},.12f)==0,"raising it doesn't");
    // Through UpdateWeapon: the AK turned to lead with its butt.
    vr::Tracking tracking;tracking.active=tracking.focused=true;tracking.head=head;
    auto& right=tracking.hands[1];auto& left=tracking.hands[0];
    right.aim=right.grip={Turn({0,1,0},3.1415927f),{.18f,1.3f,-.2f},true};left.aim=left.grip={{},{-.3f,1.2f,-.15f},true};
    vr::Ammunition ammo{30,60,30};
    auto tick=[&] {tracking.display_seconds+=dt;return vr::UpdateWeapon(107,"BG1_AK1",tracking,ammo);};
    for(int i=0;i<40;i++) tick();
    uint32_t before=tick().gun_strikes;
    for(int i=0;i<9;i++) {right.grip.position.z-=4*dt;right.aim.position=right.grip.position;tick();}
    Require(tick().gun_strikes==before+1,"the held AK strikes with its butt");
    checking="";
}
static void CheckIdleCut() {
    checking="idle flourishes";
    constexpr float L=908;  // FP_mgn_S_001: cut at 716, back to 4
    Require(vr::IdleFrame("FP_mgn_S_001",700,L)==700,"the revolver's idle plays up to its cut");
    Require(std::fabs(vr::IdleFrame("FP_mgn_S_001",717.5f,L)-5.5f)<1e-3f,"the revolver's idle carries on from its start");
    Require(std::fabs(vr::IdleFrame("FP_mgn_S_001",3*L+716.5f,L)-(3*L+4.5f))<1e-2f,"a later loop jumps within itself");
    Require(vr::IdleFrame("FP_mgn_S_001",800,L)==4,"an idle in its flourish starts again");
    Require(vr::IdleFrame("FP_mgn_S_100",800,108)==800 && vr::IdleFrame("FP_mgn_S_050",800,L)==800,"other clips play on");
    Require(vr::IdleFrame("FP_bns_S_001",230,240)==230,"BG1_BNS's idle has no flourish");
    Require(vr::IdleFrame("FP_GL_S_001",721,977)==5,"BG1_GRL's idle, which plays once, loops before its flourish");
    // Every cut leaves at least the loop's first part, before the cut and the flourish after it.
    for(const auto& idle:vr::kIdleCuts) Require(idle.back>=0 && idle.cut-idle.back>200,idle.clip);
    checking="";
}
// The BNS's underbarrel launcher fires on the left trigger, once a pull, as well as on its grenade button, and the
// left trigger doesn't aim it. Other guns keep the left trigger's aim and the game's own requests.
static void CheckUnderbarrel() {
    checking="underbarrel launcher";
    auto bns=vr::Profile("BG1_BNS"),m16=vr::Profile("BG1_M16");
    Require(bns.underbarrel && !m16.underbarrel && !vr::Profile("BG1_GRL").underbarrel,"only the BNS has an underbarrel launcher");
    vr::GrenadeButtons buttons;
    auto x=buttons.Update(bns,true,false,false);
    Require(x.launcher && !x.hand,"the BNS's grenade button still fires its launcher");
    Require(buttons.Update(bns,false,false,true).launcher,"the left trigger fires the BNS's launcher");
    auto held=buttons.Update(bns,false,false,true);
    Require(!held.launcher && !held.hand,"a held left trigger fires the launcher once");
    buttons.Update(bns,false,false,false);
    Require(buttons.Update(bns,false,false,true).launcher,"a second pull fires it again");
    buttons.Update(m16,false,false,false);
    auto other=buttons.Update(m16,false,true,true);
    Require(!other.launcher && other.hand,"other guns ignore the left trigger and keep their grenade");

    vr::Tracking tracking;tracking.active=tracking.focused=true;
    tracking.head={{},{0,1.65f,0},true};
    tracking.hands[1].aim=tracking.hands[1].grip={{},{.25f,1.3f,-.4f},true};
    tracking.hands[0].grip=tracking.hands[0].aim={{},{-.25f,1.3f,-.4f},true};
    auto pad_for=[&](const char* name,uint32_t id) {
        vr::Ammunition ammo{30,60,30};vr::UpdateWeapon(id,name,tracking,ammo);
        vr::PublishTracking(tracking);vr::LatchGameTracking();vr::SetGameplay(true,id);
        input::Pad pad;Require(vr::ApplyPad(0,pad),"the pad follows the controllers");return pad;
    };
    tracking.hands[0].trigger=1;
    Require(!(pad_for("BG1_BNS",120).buttons&0x80),"the left trigger doesn't aim the BNS");
    Require(pad_for("BG1_M16",121).buttons&0x80,"the left trigger aims other guns");
    tracking.hands[0].trigger=0;tracking.hands[0].primary=true;
    Require(pad_for("BG1_BNS",120).analog[6]==255,"left X is the BNS's grenade button");
    tracking.hands[0].primary=false;pad_for("BG1_M16",121);
    checking="";
}
int main(int argc,char** argv) {
    // The other checks place the gun exactly where the controller is; smoothing is checked on its own.
    vr::SetAimSmoothing(false);
    if(argc>1 && std::string(argv[1])=="--button-reload") {
        setenv("BLACK_VR_MANUAL_RELOAD","0",1);CheckSpasPalmRegistration();
        return Finish("VR: SPAS palm registration also applies with button reload passed");
    }
    if(argc==2 && std::string(argv[1])=="--auto-pump") {
        setenv("BLACK_VR_MANUAL_PUMP","0",1);CheckSpasAutomaticPump();
        return Finish("VR: default SPAS automatic/empty-reload pump behavior passed");
    }
    setenv("BLACK_VR_MANUAL_PUMP","1",1);
    CheckPlayerBody();
    CheckWristFace();
    CheckForearmTwist();
    CheckIdleCut();CheckPunch();CheckGunStrike();CheckUnderbarrel();CheckLauncherReload();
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
    hand.grip=vr::PistolHand(profile.pistol_grasp,PistolAt(step().aim,-.02f));hand.squeeze=0;
    Require(step().phase==vr::ReloadPhase::Seating && ammo.loaded==0,"pistol insertion waits for seating before transferring rounds");
    step();
    Require(step().can_fire && ammo.loaded==15 && ammo.reserve==27,"tactical insertion commits once");
    ammo={0,42,15};tracking.hands[1].primary=true;step();step();tracking.hands[1].primary=false;step();
    hand.grip.position={-.24f,1.12f,.10f};hand.squeeze=1;step();
    hand.grip=vr::PistolHand(profile.pistol_grasp,PistolAt(step().aim,-.02f));hand.squeeze=0;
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
    // A restart loads the level again: the head is forgotten, so its title card is on the flat screen as on a first
    // start, and the next look recentres on the head where it now is.
    Require(vr::ReadScene().game_head.valid,"the game head is known once the camera looks with the head");
    vr::ResetGameHead();
    Require(!vr::ReadScene().game_head.valid,"a level loading forgets the game head");
    auto stood=tracking.head.position;tracking.head.position=stood+vr::Vec3{.5f,0,.5f};
    vr::PublishTracking(tracking);vr::LatchGameTracking();vr::HeadLook(yaw,pitch,-40);
    auto recentred=vr::ReadScene().game_head;
    Require(recentred.valid && std::fabs(recentred.position.x-tracking.head.position.x)<.001f &&
        std::fabs(recentred.position.z-tracking.head.position.z)<.001f,"the next look recentres on the head");
    // Holding the Meta button recentres the tracking space: the head's yaw and place jump although the player
    // hasn't moved. The game camera doesn't turn, and the origin moves under the head.
    tracking.head.rotation={0,std::sin(.7853982f),0,std::cos(.7853982f)};tracking.head.position=stood+vr::Vec3{1,0,-2};
    tracking.recenters++;vr::PublishTracking(tracking);vr::LatchGameTracking();
    Require(vr::HeadLook(yaw,pitch,0) && std::fabs(yaw)<.001f,"a recentre by the runtime doesn't turn the game camera");
    recentred=vr::ReadScene().game_head;
    Require(std::fabs(recentred.position.x-tracking.head.position.x)<.001f &&
        std::fabs(recentred.position.z-tracking.head.position.z)<.001f,"a recentre by the runtime moves the origin under the head");
    tracking.head.rotation={0,std::sin(1.5707963f),0,std::cos(1.5707963f)};vr::PublishTracking(tracking);vr::LatchGameTracking();
    Require(vr::HeadLook(yaw,pitch,0) && std::fabs(yaw-90)<.01f,"the head turns the game camera again after a recentre");
    tracking.head.position=stood;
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
    Require(braced.loaded==0 && supported.magazine_dropping && !supported.magazine_in_hand,"only the eject button removes the pistol magazine");
    // The ejected magazine falls out of the well, then goes.
    auto falling=brace();
    for(int i=0;i<4;i++) falling=brace(); // ticks advance at most 50 ms
    Require(falling.magazine.position.y<supported.magazine.position.y-.1f,"an ejected magazine falls");
    for(int i=0;i<20;i++) falling=brace();
    Require(!falling.magazine_dropping && vr::PresentAmmo(falling)==vr::AmmoPresentation::Hidden,"a dropped magazine goes after falling");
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
    CheckScreenPose();CheckImmediateEquip();CheckSniperZoom();CheckSniperEyeRelief();CheckPistolGrasp();
    // The first level's arsenal: pistol, SPAS, AK, Uzi and RPG.
    for(auto name:{"BG1_PST","BG1_SHG","BG1_AK1","BG1_SMG","BG1_RPG","BG1_MGN","BG1_GRL","BG1_RM1"}) CheckSocketForgiveness(name);
    CheckLiveReload("BG1_PST",70,{0,30,15});CheckLiveReload("BG1_SHG",71,{0,12,6});
    CheckLiveReload("BG1_AK1",72,{0,90,30});CheckLiveReload("BG1_SMG",73,{0,64,32});
    CheckLiveReload("BG1_RPG",74,{0,3,1});
    CheckLiveReload("BG1_MGN",77,{0,18,6});CheckLiveReload("BG1_GRL",78,{0,3,1});CheckLiveReload("BG1_RM1",79,{0,16,8});
    CheckSupportSliding("BG1_SHG",75,{6,24,6});CheckSupportSliding("BG1_AK1",76,{60,120,60});CheckSteerLimit();
    CheckChamberedRack("BG1_AK1",83);CheckChamberedRack("BG1_PST",84);CheckChamberedRack("BG1_SHG",85);CheckChamberedRack("BG1_RM1",86);
    CheckMagazineByHand("BG1_AK1",88);CheckMagazineByHand("BG1_MP1",89);CheckMagazineByHand("BG1_ASR",101);CheckMagazineByHand("BG1_P90",102);CheckMagazineByHand("BG1_SNR",1160);CheckMagazineByHand("BG1_M16",103);CheckMagazineByHand("BG1_BNS",104);CheckMp5MagazineGrasp();CheckMagazinePickupAngles();CheckFeedCover();CheckTopMagazine();CheckP90MagazineHandling();CheckP90ChargingHandle();CheckP90GripChoice();CheckUziBoltRest();CheckSniperContacts();CheckEmptyRegistration();CheckEmptySwitchKeepsSeat();CheckSniperEveryShot();CheckUziForearm();CheckEarlySupportRegistration();CheckNativeDrawRegistration();CheckFreshGripHold();CheckSupportHolds();
    CheckReloadHints();CheckMagazineByButton("BG1_SMG",90);CheckMagazineByButton("BG1_GK1",91);CheckSuppressor();CheckChest();CheckSteady();CheckScopeSteady();CheckKick();CheckRecoilTuning();CheckMovement();CheckRevolverFlick();CheckRevolverHammer();
    CheckBracedOffNative("BG1_SMG",80);CheckBracedOffNative("BG1_GK1",81);CheckBracedOffNative("BG1_MGN",82);
    CheckSpasGrasp();CheckSpasPalmRegistration();CheckPalmRegistration();CheckUziForeendHand();
    return Finish("VR: stereo, pistol/SPAS grasps, seating, support, ammunition, pump cycles, suppressor and rig restoration passed");
}
