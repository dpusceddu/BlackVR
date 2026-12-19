#include "vr/weapons.h"
#include "vr/spas_stock.h"
#include "vr/sliding_stock.h"
#include "vr/recording.h"
#include "vr/sniper.h"
#include "vr/reload_hint.h"
#include "core/log.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <mutex>

namespace vr {
namespace {
std::mutex weapon_lock;
std::mutex recoil_lock;
std::map<std::string,WeaponRecoil> weapon_recoil;
SharedRecoil shared_recoil;
std::atomic<uint64_t> recoil_revision{1};
std::atomic<bool> aim_smoothing{true};
// Each RECOIL level's share of the tuned lift and pushback; the spring speed stays the gun's own.
constexpr float kRecoilScales[]={0.f,.35f,.65f,1.f,1.5f,3.f};
std::atomic<float> recoil_scale{1.f};
WeaponFrame published;
RigReport rig_report;
// Put the P90 wrist outside the left face so its fist meets the exposed front
// of the charging handle, rather than the animation bone's internal pivot.
constexpr Vec3 kP90ChargingWrist{-.060f,-.045f,.030f};
// The off-hand hip pouch, where fresh ammunition is taken: about 24 cm to the off-hand side of, 53 cm below and
// 10 cm behind the head, turned with it; the wrist within 28 cm of it.
bool AtPouch(const Pose& head,const Pose& grip) {
    float yaw=HeadYaw(head.rotation);
    Vec3 pouch=head.position+Rotate({0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)},{LeftHanded() ? .24f:-.24f,-.53f,.10f});
    return (grip.position-pouch).Length()<.28f;
}
Vec3 Unit(Vec3 v) {float length=v.Length();return length>.00001f ? v*(1/length) : Vec3{0,0,-1};}
Quat FromTo(Vec3 a,Vec3 b) {
    a=Unit(a);b=Unit(b);float dot=a.x*b.x+a.y*b.y+a.z*b.z;
    if(dot<-.9999f) return {0,1,0,0};
    Quat q{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x,1+dot};
    float n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return {q.x/n,q.y/n,q.z/n,q.w/n};
}
// The turn that points a braced gun's support line (`from`) at the left hand (`to`). It is at most 60 degrees, so a
// hand that goes further holds the gun there instead of letting go of it, and it fades out between 90 and 150
// degrees, as the hands cross or fold back and the right hand aims alone. Both ends are gradual: steering
// that stopped at once past 60 degrees snapped the gun, and the arm on it, back to the right controller's aim.
Quat SteerTurn(Vec3 from,Vec3 to) {
    from=Unit(from);to=Unit(to);
    Vec3 axis{from.y*to.z-from.z*to.y,from.z*to.x-from.x*to.z,from.x*to.y-from.y*to.x};
    float sine=axis.Length(),cosine=std::clamp(from.x*to.x+from.y*to.y+from.z*to.z,-1.f,1.f);
    if(sine<1e-6f) return {0,0,0,1};
    float fade=std::clamp((cosine+.8660254f)/.8660254f,0.f,1.f);fade=fade*fade*(3-2*fade);
    float turn=std::min(std::atan2(sine,cosine),1.0471976f)*fade,s=std::sin(turn*.5f)/sine;
    return {axis.x*s,axis.y*s,axis.z*s,std::cos(turn*.5f)};
}
// A rotation turned further about a unit axis.
Quat Turned(Quat q,Vec3 axis,float angle) {
    float s=std::sin(angle*.5f);q=Multiply({axis.x*s,axis.y*s,axis.z*s,std::cos(angle*.5f)},q);
    float n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return {q.x/n,q.y/n,q.z/n,q.w/n};
}
// The 14 silver variants on the disc match their base guns' geometry; map silver codes to their base.
std::string BaseCode(const std::string& code) {
    static const std::pair<const char*,const char*> kSilverToBase[]={
        {"PS5","PST"},{"GK5","GK1"},{"SH5","SHG"},{"RM5","RM1"},{"SM5","SMG"},{"MP5","MP1"},
        {"MC5","SM3"},{"P95","P90"},{"AK5","AK1"},{"AS5","ASR"},{"M45","M16"},{"SN5","SNR"},
        {"HV5","HVY"},{"MG5","MGN"}};
    for(const auto& [silver,base]:kSilverToBase) if(code==silver) return base;
    return code;
}
}
void SetAimSmoothing(bool on) {aim_smoothing=on;}
bool AimSmoothing() {return aim_smoothing;}
std::string BaseWeaponName(const std::string& name) {
    if(name.rfind("BG1_",0)!=0) return name;
    return "BG1_"+BaseCode(name.substr(4));
}
WeaponRecoil GetWeaponRecoil(const std::string& name) {
    const std::string key=BaseWeaponName(name);
    std::lock_guard guard(recoil_lock);
    auto found=weapon_recoil.find(key);
    if(found!=weapon_recoil.end()) return found->second;
    auto profile=Profile(key);
    return weapon_recoil.emplace(key,WeaponRecoil{profile.kick_turn,profile.kick_back,profile.kick_speed}).first->second;
}
void SetWeaponRecoil(const std::string& name,WeaponRecoil recoil) {
    const std::string key=BaseWeaponName(name);
    {std::lock_guard guard(recoil_lock);weapon_recoil[key]=recoil;}
    recoil_revision.fetch_add(1,std::memory_order_relaxed);
}
void ResetWeaponRecoil(const std::string& name) {
    const std::string key=BaseWeaponName(name);
    {std::lock_guard guard(recoil_lock);weapon_recoil.erase(key);}
    recoil_revision.fetch_add(1,std::memory_order_relaxed);
}
SharedRecoil GetSharedRecoil() {std::lock_guard guard(recoil_lock);return shared_recoil;}
void SetSharedRecoil(SharedRecoil recoil) {
    {std::lock_guard guard(recoil_lock);shared_recoil=recoil;}
    recoil_revision.fetch_add(1,std::memory_order_relaxed);
}
void SetRecoilLevel(uint32_t level) {recoil_scale.store(kRecoilScales[std::min<size_t>(level,std::size(kRecoilScales)-1)],std::memory_order_relaxed);}
bool ManualReloadEnabled() {
    static bool enabled=[] {auto* v=std::getenv("BLACK_VR_MANUAL_RELOAD");return !v || std::string(v)!="0";}();
    return enabled;
}
WeaponProfile Profile(const std::string& name) {
    WeaponProfile p;
    if(name.rfind("BG1_",0)!=0) return p;
    p.loader=Loader::Magazine;
    const auto raw=name.substr(4);
    const auto code=BaseCode(raw);
    if(code=="PST" || code=="GK1") {
        p.muzzle={0,.04f,-.20f};p.magazine={0,-.07f,.015f};p.mechanism={0,.055f,-.035f};p.pistol=true;
    }
    p.pistol_grasp.enabled=code=="PST";
    if(code.rfind("SH",0)==0 || code.rfind("RM",0)==0) {
        p.loader=Loader::Tube;p.muzzle={0,.04f,-.65f};p.magazine={0,-.035f,-.20f};p.mechanism={0,0,-.35f};
    }
    p.spas_grasp.enabled=code=="SHG";
    if(code=="RPG" || code=="GRL") {
        p.loader=Loader::Single;p.muzzle={0,.04f,-.65f};p.magazine={0,.04f,-.50f};p.mechanism={0,.04f,-.30f};
    }
    // Most guns kick a little harder; shotguns carry a larger kick for longer. The pump is the heaviest.
    // Keep the other guns' sharp spring (30); a shot's peak is independent of its speed.
    if(p.pistol || code=="MGN") {p.kick_turn=4.75f/57.29578f;p.kick_back=.018f;}
    if(code=="MGN") p.kick_turn=6.75f/57.29578f;
    if(p.loader==Loader::Tube) {p.kick_turn=12.f/57.29578f;p.kick_back=.08f;p.kick_speed=18.f;}
    if(code=="RM1") {p.kick_turn=14.f/57.29578f;p.kick_back=.09f;p.kick_speed=14.f;}
    if(p.loader==Loader::Single) {p.kick_turn=8.f/57.29578f;p.kick_back=.035f;}
    if(code=="SNR") {p.kick_turn=6.75f/57.29578f;p.kick_back=.035f;p.bolt_action=true;}
    // The sniper rifle's scope, measured from its first-person mesh: its axis 6.2 cm
    // above the bore, the eyepiece's rear face 76.5 cm and the objective 50 cm behind the muzzle.
    if(code=="SNR") {p.scope=true;p.eyepiece={0,.062f,.765f};p.objective={0,.062f,.50f};p.eyepiece_radius=.018f;}
    // Its gun part, the first of the mesh's two (the arms are the second), has 946 cm2 of faces turned left and 163
    // turned right.
    if(code=="SNR") p.open_part=0;
    // The heavy machine gun's gun part, the first of two, is open on its right: from there the wall shows through the
    // receiver and grip (seen in the preview). Its box has both sides but no front end: its triangles face 63 cm2
    // back and 4 forward. Its middle, seen from the side in the preview, is 6.5 cm ahead of the seated origin the rig
    // reports: a plane 20 cm ahead drew the copy 28 cm ahead of the box.
    if(code=="HVY") {p.open_part=0;p.mirror_magazine=true;p.magazine_middle={0,0,-.065f};p.magazine_axis={0,0,1};}
    // The silver sniper and heavy MG models swap part 0 (arms) and part 1 (gun).
    if(raw=="SN5" || raw=="HV5") p.open_part=1;
    // Gun strikes. The game's hit gathers what lies within 0.5 m of its point and damages within 1.5 m, so one point
    // per kind of gun does: a long gun's butt 20 cm behind the shooting hand and 6 cm above it, on the stock's line
    // (four long guns' rear ends lie 16 to 26 cm behind the hand in their meshes), leading
    // backwards along the bore, as the launchers' rear ends do; a pistol's or the revolver's grip 6 cm below the hand,
    // leading downwards.
    {
        bool grip=p.pistol || code=="MGN";
        p.strikes=true;p.strike_from_palm=grip ? Vec3{0,-.06f,.02f}:Vec3{0,.06f,.20f};
        p.strike_face=grip ? Vec3{0,-1,0}:Vec3{0,0,1};
    }
    // Of the guns, only the BNS has an underbarrel launcher (weapon+0xF8, seen in the preview), to which the
    // player's controls (sub_001EC450, at 0x1ECBF2) send the grenade button.
    p.underbarrel=code=="BNS";
    if(code=="SNR") p.eject_right=true;
    // The AK's gun part, the second of the mesh's two (the arms are the first), is drawn mirrored, its cases thrown
    // from the mirrored port.
    if(code=="AK1") {p.mirrored_part=1;p.eject_right=true;}
    // Socketed loading and rail actions.
    // The authored pistol is braced below and beside its grip, where the left hand cups the right's fingers.
    if(p.pistol_grasp.enabled) {p.socketed=p.action=true;p.feed=PistolWell();p.rail=PistolSlide();p.support_palm={-.05f,-.05f,0};}
    if(p.spas_grasp.enabled) {
        const auto& spas=p.spas_grasp;
        p.socketed=p.action=p.pump=true;p.feed=SpasGate(spas);p.rail=SpasPump(spas);p.seating_seconds=.18f;
        RegisterPalms(p,spas.rear_palm,p.rail.rest);
        // Tripod pinch near the shell's brass half: index and middle pads oppose the thumb, ring and little tucked.
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{.4500f,1.0200f,1.4800f},{.4600f,1.0000f,1.4600f},{1.0500f,2.1500f,2.8500f},{1.1500f,2.3000f,3.0000f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={-.7233f,-.1005f,.6831f};g.thumb[1]={-.8016f,.1403f,.5812f};g.thumb[2]={-.9025f,.1805f,.3911f};
    }
    // Other magazine weapons take their seat, bolt and palms from the native rig. The revolver's
    // cylinder is not a magazine well.
    // They are held in the pistol's measured grasp, the magazine's rig pivot where the pistol's is.
    if(p.loader==Loader::Magazine && !p.pistol_grasp.enabled && code!="MGN") {
        p.socketed=p.action=p.rig_seat=true;p.feed.key={0,0,-1};p.item_from_hand=PistolGrasp{}.magazine_from_hand;
    }
    // The AK, sniper rifle, heavy machine gun, P90 and MP5 have their magazines taken out by hand, and
    // the assault rifle (G36), M16 and M16A2 (BNS) too, though their magazines also drop free on the button.
    p.magazine_by_hand=code=="AK1" || code=="SNR" || code=="HVY" || code=="P90" || code=="MP1" || code=="ASR" ||
        code=="M16" || code=="BNS";
    if(code=="P90") {
        // The fresh magazine lies across the closed fingers, feed end left when palm down.
        // Insertion follows an 8 cm path 30 degrees below level; extraction is free.
        p.feed_axis={0,-.5f,-.8660254f};p.feed_travel=.08f;p.feed.capture_radius=.06f;
        p.p90_grasp.enabled=true;p.item_from_hand=p.p90_grasp.magazine_from_hand;
        p.mechanism={0,.0749f,-.0516f};
        // Its fingers and thumb in that grasp (P90Grasp::magazine_from_hand).
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{1.2054f,1.7813f,2.0963f},{1.3859f,1.6890f,2.5919f},{1.1771f,1.8952f,2.1898f},{.3527f,2.1135f,1.9535f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={-.1441f,-.8856f,.4416f};g.thumb[1]={0,-.8512f,.5248f};g.thumb[2]={0,-.9201f,-.3917f};
    }
    if(code=="MP1") {
        p.stock_end={.00008f,.067f,.2846f};
        // Leave 2–3 mm between the pad and the back of the receiver.
        p.stock_travel=.141f;p.native_stock=true;
        // Its fitted grasp is in the table below. Taking it out: the carried pivot within 7 cm is one point on a magazine that curves 10 cm down and 9 cm
        // forward from the well, and turning the hand moves that point. A fist on the body anywhere from the well to
        // the bottom also takes it, through the held point above and the lower curve (8 cm below, 7 cm ahead) that
        // the preview grabbed, out to the bottom. 4.5 cm from the middle line is about 2.5 cm off the body's faces.
        p.magazine_line[0]={0,-.02f,-.01f};p.magazine_line[1]={0,-.055f,-.035f};p.magazine_line[2]={0,-.11f,-.09f};
        p.magazine_contact=.045f;p.magazine_fist={.0316f,.0175f,-.0675f}; // its grasp's middle, 3.4 cm behind its front
        // The rear aperture is a tube 2.4 mm across through the drum's wall, its back ring 0.5 mm higher than its front
        // one, so the opening along the sight line is 2.4 by 1.9 mm: from 8 cm behind it, it spans 1.7 degrees and
        // shows little more than the post. Both rings are drawn 1.45 times as wide, 3.4 mm, and centred at the height
        // halfway between them, on the sight line, so the aim is unchanged; 0.3 mm of the drum is left above the front
        // ring. From 5 cm behind, the front sight's hood ring then sits inside the aperture. Only this model and its
        // silver copy (BG1_MP5) have vertices on these rings, among every first-person model on the disc.
        auto& a=p.aperture;
        a.rings={Vec3{-.000221f,.117910f,.066615f},Vec3{-.000221f,.117388f,.064670f}};a.ring_count=2;
        a.normal={0,.259f,.966f};a.radius=.00118f;a.vertices=40;a.scale=1.45f;a.height=.117649f;
        // The front post, 4.4 mm tall, 2.1 mm wide at its foot and 0.9 mm at its tip and 0.9 mm thick, is dark against a
        // dark wall. Its tip is 46.4 mm above the bore and 10.2 cm behind the muzzle. The top 2 mm of its back face
        // carry an insert, like a tritium night sight's.
        auto& post=p.front_post;
        post.tip={-.000165f,.04643f,.10164f};post.foot={-.000165f,.04202f,.10164f};
        post.tip_width=.00089f;post.foot_width=.00207f;post.thickness=.00088f;post.insert=.002f;
    }
    // The M16's and M16A2's rear aperture is a hole 2.0 mm across in the flip leaf's front face, countersunk from an
    // opening 7.8 mm across in its back face. From 8 cm behind it, it shows the front post but not the ears around it.
    // It is drawn 2.25 times as wide, 4.5 mm, about the real rifle's large aperture, about its own centre, so the aim is
    // unchanged; 1.8 mm of leaf is left around it. The two models' leaves are a fraction of a millimetre apart, so each
    // counts its own ring's vertices (the M16A2 has two parts) and leaves the other's alone.
    if(code=="M16" || code=="BNS") {
        bool a2=code=="BNS";auto& a=p.aperture;
        p.stock_end=a2 ? Vec3{.000240f,.069349f,.265254f}:Vec3{.000375f,.069330f,.265305f};
        p.stock_travel=.140f;
        a.rings[0]=a2 ? Vec3{.0001531f,.1490843f,.04321f}:Vec3{.0002877f,.1490653f,.043261f};a.ring_count=1;
        a.normal={0,0,1};a.radius=.0010034f;a.vertices=a2 ? 14:7;a.scale=2.25f;a.height=a.rings[0].y;
    }
    // The G36C's rear aperture is a tube 1.45 mm across through the back wall of a hollow drum, its back ring 0.3 mm
    // higher than its front one, with the drum's top rim 1.4 mm above its centre; the drum's front wall rises to 0.5 mm
    // under the sight line. Through it the front sight's ring, 11 mm across inside and with no post, could not be seen
    // from 5 cm behind or more. The rings are drawn 2.2 times as wide, 3.2 mm, both at the front one's height, which
    // drops the aim 0.16 mm at the drum (5 mm at 10 m); the back wall is stretched with them up to 3 mm out, which
    // raises the rim over the hole 0.6 mm; and the front wall's top is lowered 1.5 mm across the hole's width. From
    // 5 cm behind, the whole front ring then sits inside the aperture.
    if(code=="ASR") {
        p.stock_end={0,.05845f,.251392f};
        // The lower tab projects 24 mm beyond the tube socket.
        p.stock_travel=.108f;
        auto& a=p.aperture;
        a.rings={Vec3{0,.1225097f,.0579456f},Vec3{0,.1228301f,.0591424f}};a.ring_count=2;
        a.normal={0,.259f,.966f};a.radius=.000727f;a.vertices=40;a.scale=2.2f;a.height=.12251f;a.reach=.003f;
        a.notch_at={0,.12193f,.05038f};a.notch_area={.002f,.00035f,.0009f};a.notch_drop=.0015f;
        // Its front sight is a ring 10.9 mm across inside and 26 mm long, with no post in it. One like the MP5's is
        // drawn halfway along the ring: its tip at the ring's centre, on the line the ring was aimed along, 0.9 mm
        // wide, widening as the MP5's does to 2.4 mm at its foot 5.7 mm lower, sunk 0.3 mm into the ring's bottom.
        auto& post=p.front_post;
        post.tip={0,.044123f,.20815f};post.foot={0,.03841f,.20815f};
        post.tip_width=.00089f;post.foot_width=.00242f;post.thickness=.00088f;post.drawn=true;
    }
    if(code=="HVY") {
        // The box is cradled by its lower-left edge, tilted ~50 degrees into the palm so the palm supports its weight
        // from underneath and the left: the fingers wrap forward round the front edge and the thumb hugs the tall
        // left wall (fitted to its mirrored triangles in tools/grip: 30 of 130 palm skin points within 5 mm, all
        // four fingers and thumb within +0.1..-0.0..+0.1 cm along the wall, 0 phalanges over 3 mm into it).
        p.item_from_hand={{.0531f,.0256f,-.4338f,.8991f},{.0382f,-.0623f,-.0048f},true};
        {
            auto& g=p.magazine_grasp;g.valid=true;
            const float curl[4][3]={{.7927f,1.4094f,2.3970f},{.7686f,1.6388f,2.3891f},{.9303f,.9303f,2.2793f},{.9400f,.9400f,.9400f}};
            for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
            g.thumb[0]={-.4500f,-.5283f,.7200f};g.thumb[1]={-.7574f,-.4200f,.5000f};g.thumb[2]={-.8874f,-.3000f,.3500f};
        }
        // A fist closed beside the 10 cm box pressed its knuckles into it, and its belt rode 10 cm off on the back of
        // the hand. The hand lies along the box's side instead, and the belt, fed in only after a box goes in in the
        // native reload, isn't drawn out of the gun.
        p.magazine_shape=HandShape::Box;p.belt_in_gun=true;
        // The box is caught well short of its seat and wide of it, tilted up to 60 degrees and turned up to 90, as
        // it is brought up from under the gun where the left hand cannot see it; the path lines it up.
        p.feed.capture_before=.07f;p.feed.capture_radius=.11f;p.feed.retention_radius=.14f;p.feed.overshoot=.06f;p.feed.capture_cos=.5f;p.feed.key_cos=0;
        // The feed cover (Heavy_Case) turns about its own origin, carrying Heavy_Clip; the native reload lifts it 104
        // to 114 degrees. Its back runs the receiver's length, to above the pistol grip, seen from above in the preview.
        auto& cover=p.cover;
        cover.enabled=true;cover.bone="Heavy_Case";cover.edge_bone="Heavy_Clip";
        cover.hinge={0,.0583f,.2246f};cover.edge={-.0176f,.0511f,.407f};cover.rear={0,.055f,.54f};
        cover.swing=105/57.29578f;
        cover.fit_z=-.025f;cover.z_min=-.085f;cover.z_max=.085f;
        cover.body_known=true;cover.body_min={-.0267f,.089f,-.173f};cover.body_max={.0265f,.125f,.122f};
        cover.forearm_roll=-105/57.29578f;
        {
            auto& fit=p.cover_fit;fit.valid=true;
            fit.rotation={.4735f,-.4527f,-.3456f,.6719f};fit.palm={-.0200f,.1380f,-.0250f};
            fit.fingers.valid=true;
            const float curl[4][3]={{1.2800f,2.2472f,2.2472f},{1.1800f,2.3289f,2.3289f},{1.3200f,2.2297f,2.2297f},{1.3400f,2.0560f,2.0560f}};
            for(int f=0;f<4;f++) for(int j=0;j<3;j++) fit.fingers.curl[f][j]=curl[f][j];
            fit.fingers.thumb[0]={-.7500f,-.5500f,.3674f};fit.fingers.thumb[1]={-.8396f,0,.5433f};fit.fingers.thumb[2]={-.7996f,0,.6006f};
        }
    }
    // The AK's model puts its rounds up in the receiver: the top round's top is 2.6 cm above the magazine's top, where
    // the M16's, MP5's, Glock's and SM3's stand 0.3 to 0.5 cm proud. Out of the gun they are drawn 2.2 cm lower, in its lips.
    if(code=="AK1" || code=="AK5") p.rounds_drop=.022f;
    if(code=="AK1" || code=="AK5") {
        // The AK's magazine, fitted to its model and the left hand's (bind-pose vertices and joints, fpguns/bg1_ak1.db).
        // It leans 20 degrees forward in the hand, so its top no longer tips back at the player. The palm rests on its
        // left face; the fingers wrap its front and lie on its right face, tips back towards its spine. The thumb opens
        // 45 degrees from the palm, crosses behind its spine and lies on its right face below the receiver. Every
        // segment and the palm rest on its surface, none inside it.
        p.item_from_hand={{-.17365f,0,0,.98481f},{.0306f,.018f,-.050f},true};
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{1.484f,1.888f,3.109f},{1.560f,1.931f,3.104f},{1.343f,2.039f,3.083f},{.514f,1.977f,1.977f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={0,-.952f,.305f};g.thumb[1]={-.474f,-.199f,.858f};g.thumb[2]={-.786f,.618f,.021f};
        // The banana magazine curves 11.2 cm down and 5.8 cm forward from its seated pivot (7 to 9 cm deep
        // front-to-back), so a hand grabbing its lower half sits well past the 7 cm single-point seat radius.
        // Tracing its centerline with a 6 cm fist contact catches grabs all the way to the bottom while staying
        // more than 5 cm clear of the fore-end (closest handguard vertex 11.5 cm away).
        p.magazine_line[0]={0,0,-.008f};p.magazine_line[1]={0,-.055f,-.032f};p.magazine_line[2]={0,-.115f,-.062f};
        p.magazine_contact=.060f;p.magazine_fist={.0306f,.0150f,-.0750f};
    }
    // The other box magazines' grasps, fitted the AK's way to each magazine's faces (fpguns/bg1_*.db, the outline
    // traced from vertices whose face normals point forward or back) and the left hand's joints: the magazine leaning
    // 20 degrees forward, the palm on its left face, the fingers round its front onto its right face, the thumb's web
    // 1.5 cm behind its spine and the thumb round it onto the right face, the hand as high as it can be while staying
    // 1 cm below the well when the magazine is seated. Each row's guns (a gun and its variants) share the magazine.
    static const struct {const char* code[3];float lean;Vec3 at;float curl[4][3];Vec3 thumb[3];} grips[]={
        {{"MP1","MP5",""},20,{.0316f,.0279f,-.0355f},{{1.496f,1.645f,2.940f},{1.549f,1.806f,2.991f},{1.504f,1.805f,3.017f},{.959f,1.943f,2.173f}},
         {{-.269f,-.936f,.227f},{-.391f,.050f,.919f},{-.862f,.399f,.314f}}},
        // The G36's sides are stepped: the step's own faces, inside its outline, do not count as its front or back.
        {{"ASR","AS5",""},20,{.0356f,.0381f,-.0643f},{{.432f,1.529f,1.694f},{.764f,1.364f,2.247f},{.478f,1.809f,1.843f},{.178f,1.377f,1.667f}},
         {{0,-.707f,.707f},{-.753f,-.170f,.636f},{-.766f,.643f,.008f}}},
        // Only 7.6 cm of the M16's magazine shows under its well, so its hand rides up to 0.5 cm under the well, where
        // three fingers hold the magazine and the little finger hooks under its base.
        {{"M16","M45","BNS"},20,{.0364f,.0514f,-.0662f},{{.253f,1.405f,1.625f},{.466f,1.745f,1.746f},{.600f,1.807f,1.830f},{1.520f,1.576f,2.641f}},
         {{0,-.729f,.684f},{-.640f,.184f,.746f},{-.591f,-.805f,.050f}}},
        {{"SMG","SM5",""},20,{.0286f,.0467f,-.0647f},{{1.238f,2.029f,3.105f},{1.559f,2.159f,3.146f},{1.570f,2.366f,3.048f},{1.570f,2.852f,2.990f}},
         {{-.200f,-.891f,.407f},{-.623f,.188f,.760f},{-.964f,.262f,-.042f}}},
        {{"SM3","MC5",""},20,{.0290f,.0509f,-.0620f},{{1.220f,1.999f,3.092f},{1.537f,2.135f,3.133f},{1.570f,2.314f,3.050f},{1.570f,2.315f,2.585f}},
         {{-.128f,-.695f,.707f},{-.950f,.040f,.310f},{-.999f,-.055f,-.004f}}},
        // The pistols' magazines already lean forward in their own frame (the M9's 15 degrees), so they lean 20 in the
        // hand with less tilt. Their wells take nearly all of them: the index and middle fingers wrap their lowest
        // 3 to 4 cm, the ring and little fingers curl under their base, and the thumb crosses behind their spine.
        {{"PST","PS5",""},5,{.0264f,.0574f,-.0613f},{{1.206f,2.164f,3.312f},{1.404f,2.443f,3.163f},{1.353f,3.039f,3.338f},{1.224f,2.857f,3.347f}},
         {{-.148f,-.718f,.681f},{-.990f,-.068f,.126f},{-.990f,.139f,.003f}}},
        // The Glock's leans 22 degrees in its own frame, so it is turned back 2.
        {{"GK1","GK5",""},-2,{.0340f,.0629f,-.0626f},{{.809f,2.040f,2.042f},{1.522f,1.522f,2.721f},{1.570f,1.992f,2.956f},{1.570f,2.710f,2.712f}},
         {{-.206f,-.676f,.707f},{-.757f,-.012f,.654f},{-.997f,.006f,-.073f}}},
    };
    for(const auto& grip:grips) if(code==grip.code[0] || code==grip.code[1] || code==grip.code[2]) {
        float half=grip.lean/2/57.29578f;p.item_from_hand={{-std::sin(half),0,0,std::cos(half)},grip.at,true};
        if(p.pistol_grasp.enabled) p.pistol_grasp.magazine_from_hand=p.item_from_hand; // the M9 holds it in its own grasp
        auto& g=p.magazine_grasp;g.valid=true;
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=grip.curl[f][j];
        for(int j=0;j<3;j++) g.thumb[j]=grip.thumb[j];
    }
    // The sniper rifle's magazine is a short box (fpguns/bg1_snr.db: 7.1 cm tall, 8.8 cm long, 2.1 cm wide), and the
    // stock's well takes its top 2.9 cm. Posed in Blender and checked on its triangles (tools/grip): it sits upright
    // in the palm, the palm on its left face, the index, middle and ring fingers wrapped round its front edge onto its
    // right face, the little finger curled under it, and the thumb pressing across its left face, leaving the top 2.9 cm
    // clear for the well; every phalanx and the palm stay clear of its surface.
    if(code=="SNR") {
        p.item_from_hand={{.1225f,.0215f,-.1713f,.9773f},{.0425f,.0199f,-.0647f},true};
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{.8039f,.8039f,1.7711f},{.5832f,.7155f,2.2780f},{.8828f,.8828f,2.1721f},{1.4000f,2.4919f,2.4919f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={-.6249f,-.7234f,.2937f};g.thumb[1]={-.9097f,.3915f,.1387f};g.thumb[2]={.0227f,.9803f,-.1962f};
    }
    // Support grasps fitted to the guns' first-person models (fpguns/*.db). Each row holds the hand's rotation against
    // the gun (the controller's frame), the palm (the wrist/middle-knuckle midpoint) in the model's frame, from its
    // root, the fingers' curls and the closed thumb's directions.
    static const struct {const char* code[3];Quat rotation;Vec3 palm;float curl[4][3];Vec3 thumb[3];} supports[]={
        // The Glock held in both hands: the left palm on the grip's left panel, the fingers wrapped round its front over
        // the right hand's (a layer 2.2 cm thick round the front strap, below the trigger guard), onto its right side, the
        // thumb forward along the frame's left side, below the slide, to above the trigger. The gun is its parts' vertices
        // in 5 mm bands of height, each band's convex section. The hand's axis runs along the gun, 11 degrees down.
        {{"GK1","GK5",""},{-.0985f,.0139f,.0044f,.9950f},{-.0354f,-.0408f,.0831f},{{.3395f,1.1890f,1.7193f},{.6715f,1.3210f,2.0717f},{.4632f,1.3417f,2.1390f},{1.2286f,1.4678f,2.4060f}},
         {{-.9128f,-.4082f,-.0113f},{-.9465f,-.3210f,.0338f},{-.9689f,-.1928f,.1550f}}},
        // The M9 and the PS5 (one model) the same way, its grip's sparse faces filled along the grip's lean: each band below the
        // trigger guard takes the grip's vertices within 2 cm of its height, slid along the front strap's slope. Its short
        // grip leaves the little finger under it.
        {{"PS5","PST",""},{-.0450f,.0006f,.0118f,.9989f},{-.0325f,-.0494f,.0739f},{{.4703f,1.0165f,2.1198f},{.6545f,1.2059f,2.4506f},{1.3079f,1.7620f,3.0473f},{1.3016f,2.1473f,3.0561f}},
         {{-.9103f,-.4139f,-.0014f},{-.9464f,-.3224f,.0184f},{-.9954f,-.0891f,.0337f}}},
        // The revolver the same way, its grip leaning 21 degrees. The thumb lies along the frame under the cylinder and
        // ends behind the trigger, 1.7 cm short of over it.
        {{"MGN","",""},{-.1322f,.0011f,.0260f,.9909f},{-.0392f,-.0508f,.0952f},{{.4553f,1.2429f,1.8546f},{.4905f,1.1870f,1.9737f},{.8900f,1.5047f,2.3735f},{1.1597f,1.8558f,2.3734f}},
         {{-.9386f,-.3345f,.0844f},{-.9404f,-.3261f,.0965f},{-.9514f,-.2974f,.0801f}}},
    };
    for(const auto& support:supports) if(code==support.code[0] || code==support.code[1] || code==support.code[2]) {
        auto& fit=p.support_fit;fit.valid=true;fit.rotation=support.rotation;fit.palm=support.palm;fit.fingers.valid=true;
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) fit.fingers.curl[f][j]=support.curl[f][j];
        for(int j=0;j<3;j++) fit.fingers.thumb[j]=support.thumb[j];
    }
    // Rack grasps fitted to the same models' slides (the Pistol_Slide bone's vertices), rows as above, the palm at rest:
    // palm on the slide's top-left corner along the forearm, the fingers hooked down its right side, the thumb pressed
    // onto its left side, clearing the frame below (tools/grip). The last field is the slide's front, from its vertices.
    static const struct {const char* code[3];Quat rotation;Vec3 palm;float curl[4][3];Vec3 thumb[3];float front;} racks[]={
        // The Glock's slide is 2.5 cm wide and 3.5 cm tall; palm rests flat across its top-left (20 of 130 skin points
        // within 5 mm), fingers wrap down its right side clearing the frame, thumb clamps its rear-left side (0 phalanges > 3 mm inside).
        {{"GK1","GK5",""},{.5221f,-.4046f,-.4599f,.5934f},{-.0222f,.0797f,.0519f},{{1.3200f,2.1200f,2.2600f},{1.3200f,2.1200f,2.2600f},{1.2800f,2.0600f,2.1800f},{1.1200f,1.8800f,2.0400f}},
         {{-.1153f,-.9933f,.0109f},{-.7694f,-.2364f,.5935f},{-.3971f,.8320f,.3874f}},-.101f},
        // The M9's and PS5's slide is 3.4 cm wide and 4.7 cm tall; palm on its top-left (18 of 130 skin points within 5 mm),
        // all four fingers snug down its right side, thumb pressed along its rear-left side (0 phalanges > 3 mm inside).
        {{"PS5","PST",""},{.5286f,-.4096f,-.4554f,.5877f},{-.0241f,.0832f,.0538f},{{1.1800f,2.0400f,2.3400f},{1.2000f,2.0600f,2.3600f},{1.1600f,2.0000f,2.2800f},{1.1000f,1.8800f,2.1400f}},
         {{-.1346f,-.9460f,.2947f},{-.9173f,-.0906f,.3878f},{-.4679f,.8829f,-.0387f}},-.129f},
        // The rifles' charging handles are held as the guns' own cocking clips hold them (fpguns/*.db, their animation
        // banks sampled as the game samples them): the left hand at the clip's deepest pull while it still holds the
        // handle, taken back to the handle's rest. Their fronts keep the hand where the clip has it on the short handle.
        // The SM3's hand closes round its handle on the left of the receiver (its clip pulls it 6 cm).
        {{"SM3","MC5",""},{.2370f,-.2978f,-.2939f,.8768f},{-.1049f,.0593f,-.0009f},{{.3755f,1.6519f,1.8024f},{1.1909f,2.3551f,3.5193f},{1.2667f,2.4309f,3.5951f},{1.4006f,2.4290f,3.3082f}},
         {{-.8267f,-.3750f,.4195f},{-.9207f,-.2432f,.3053f},{-.8907f,.2314f,.3913f}},-.0359f},
        // The M16's T-handle (wings 2.3 cm out each side, 6 mm thick) is taken from above and behind: the thumb lies
        // along the T's back face and presses on it (all of its last phalanx and 2.3 cm of the one before), the index
        // curls round in front of the left wing, and the middle, ring and little finger hang loosely curled beside the
        // receiver. Posed on the game's own hand mesh in Blender along the forearm the game draws
        // for a recorded rack, and checked on the model's triangles (tools/grip): the wrist bends 7 degrees, the middle
        // finger goes 3 mm into the receiver, the rest is clear. The front puts the palm's limit 3.5 cm ahead of it.
        {{"M16","M45","BNS"},{.4777f,-.2350f,-.6081f,.5889f},{-.0682f,.1240f,.0854f},{{1.6000f,3.2600f,3.7900f},{1.1900f,2.0600f,2.5500f},{1.2900f,2.2100f,2.7000f},{1.3900f,2.3600f,2.8500f}},
         {{-.8261f,-.5156f,.2273f},{-.8653f,-.4281f,.2609f},{-.9553f,0,-.2955f}},.0504f},
        // The AK's knob is drawn on the right (its gun part is mirrored), 3 cm below the receiver's top and 1.6 cm out
        // from its side, under the rear sight's block. Reaching over the top along the forearm (24 deg wrist bend, down
        // from 65 deg): the palm clears the dust cover on the top right, the index hooks round the front and underside of
        // the knob, the middle, ring and little fingers tuck loosely beside the receiver, and the thumb rests on the
        // dust cover's top left. Posed on the game's hand mesh in Blender against the mirrored model and checked on its
        // triangles (tools/grip). Its front is the palm's 3.5 cm ahead, so the hand is drawn where it was posed.
        {{"AK1","",""},{.2171f,-.3577f,-.8337f,.3603f},{.0250f,.1320f,-.1080f},{{.8500f,1.8000f,2.3000f},{1.0000f,2.1500f,2.8500f},{1.1500f,2.4000f,3.1500f},{1.2500f,2.5000f,3.2500f}},
         {{-.7542f,-.5833f,.3017f},{-.9022f,-.3509f,.2506f},{-.9636f,-.1504f,.2209f}},-.1430f},
        // The MP5's knob stands 1.3 cm out from the left of its cocking tube; its clip only slaps it. It is held in the
        // key grip of the maintainer's reference photo (a hand built for it, not fitted): the index curled 55, 80 and 35
        // degrees, the others in a fist, the thumb straight along under the index, 1.8 cm of gap between the thumb's pad
        // and the index's side by its last joint. The thumb is on the knob's top back edge and the index under its
        // front edge, opposite, the knob 1.4 cm across between them. The wrist is straight: the hand lies along the
        // forearm the arm is solved to (the shoulder placed from the head, the gun 10 cm below the aim, the elbow
        // towards its untracked pole), its knuckles 30 degrees in towards the gun and 28 up, rolled 27 degrees from
        // upright: rolled further, the index slides off onto the knob's end.
        {{"MP1","MP5",""},{.3100f,-.1445f,-.2809f,.8967f},{-.0877f,.0673f,-.2042f},{{.9599f,2.3562f,2.9671f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f}},
         {{-.7849f,-.5412f,.3017f},{-.7849f,-.5412f,.3017f},{-.8607f,-.3869f,.3308f}},-.2392f},
        // The G36's handle is a tab 6 mm square, 1.5 cm out from the receiver's left side under the carry handle. It is
        // held as the MP5's knob is, the receiver's wall over the tab bending the thumb: the photo's hand with the index
        // curled 55, 80 and 35 degrees and the thumb flexed 15 and 30 so its pad, near the tip, is on the tab's top while
        // the index is under its front edge. The wrist is straight on the forearm solved for the gun 10 cm below the
        // aim, the knuckles 42 degrees in towards the gun and 34 up, the palm facing 33 degrees down onto its side.
        {{"ASR","AS5",""},{.3742f,-.2212f,-.2185f,.8737f},{-.0914f,.0428f,-.1177f},{{.9599f,2.3562f,2.9671f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f}},
         {{-.6524f,-.7152f,.2508f},{-.8030f,-.5099f,.3086f},{-.9334f,-.0115f,.3588f}},-.1527f},
        // The heavy machine gun's knob stands 1.7 cm out from the receiver's left, its belt and ammunition box just ahead
        // and below; its clips press the bolt with the palm. It is pinched top to bottom across its 8.6 mm height in a
        // hand with 9 mm between the thumb and the index: the flexed thumb on its top, the index under its outer edge.
        // The forearm is solved for the gun 10 cm below the aim; the knuckles 36 degrees in towards the gun and 26 up,
        // the palm facing the gun, 18 degrees down, the wrist bent 17 degrees from it so the thumb clears the receiver.
        {{"HVY","",""},{.2602f,-.2593f,-.0953f,.9252f},{-.0991f,.0299f,-.0755f},{{.9599f,2.3562f,2.9671f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f}},
         {{-.7123f,-.6463f,.2738f},{-.8442f,-.4267f,.3245f},{-.9302f,.0826f,.3576f}},-.1105f},
        // The P90's left handle is 2 cm tall and 1.8 cm long, 1 cm out from the body. It is held as the G36's tab is, the
        // thumb flexed onto the handle's top, the index under its front edge; the wrist straight on the forearm solved for
        // the gun 10 cm below the aim, the knuckles 43 degrees in towards the gun and 28 up, the palm facing the gun, 21
        // degrees down: rolled flatter, the thumb's tip goes into the body.
        {{"P90","",""},{.2927f,-.3027f,-.1023f,.9013f},{-.0902f,-.0174f,-.1201f},{{.9599f,2.3562f,2.9671f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f}},
         {{-.6524f,-.7152f,.2508f},{-.8030f,-.5099f,.3086f},{-.9334f,-.0115f,.3588f}},-.1551f},
        // The Uzi's knob is a fin 3 mm thick and 7 mm tall, 7.6 mm out from the receiver's left below the top cover. It is
        // held as the G36's tab is, in a hand with 8 mm between the thumb and the index for the thin fin: the flexed
        // thumb on its top, the index under its front. The forearm is solved for the gun 10 cm below the aim; the
        // knuckles 52 degrees in towards the gun and 38 up, the palm 29 degrees down, the wrist bent 8 degrees from it.
        // Its little finger has no tip bone; the rig runs one along the middle bone, as its curls do.
        {{"SMG","SM5",""},{.4138f,-.2966f,-.1447f,.8484f},{-.0878f,.0149f,-.0565f},{{.9599f,2.3562f,2.9671f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,2.9500f}},
         {{-.7188f,-.6379f,.2763f},{-.8484f,-.4169f,.3261f},{-.9293f,.0935f,.3572f}},-.0915f},
        // The sniper rifle's handle is a knob 1 cm across, 8 mm out from the receiver's left above the magazine. The rig
        // draws its bolt 5.5 cm behind the mesh's bind pose (the slide bone at 3.7 cm from the origin, not 9.2), so the
        // knob is fitted where it is drawn. It is held as the G36's tab is, the thumb flexed onto its top, the index
        // under it; the wrist straight on the forearm solved for the gun 10 cm below the aim (the eye behind the
        // scope), the knuckles 45 degrees in towards the gun and 31 up, the palm facing the gun, 25 degrees down.
        {{"SNR","",""},{.3349f,-.2953f,-.1228f,.8863f},{-.0854f,.0005f,-.0860f},{{.9599f,2.3562f,2.9671f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f},{1.4500f,2.9500f,3.7500f}},
         {{-.6524f,-.7152f,.2508f},{-.8030f,-.5099f,.3086f},{-.9334f,-.0115f,.3588f}},-.121f},
    };
    for(const auto& rack:racks) if(code==rack.code[0] || code==rack.code[1] || code==rack.code[2]) {
        auto& fit=p.rack_fit;fit.valid=true;fit.rotation=rack.rotation;fit.palm=rack.palm;fit.fingers.valid=true;p.rack_front=rack.front;
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) fit.fingers.curl[f][j]=rack.curl[f][j];
        for(int j=0;j<3;j++) fit.fingers.thumb[j]=rack.thumb[j];
    }
    // Each fitted rifle's charging handle in the model's frame, where its fitted grasp's fingers close on it (as the rig
    // draws it at rest): the centre of the knob's box in the mesh, the M16's T-bar, the sniper's knob 5.5 cm behind its
    // bind pose. A fresh grip takes hold of the slide by where the open hand drawn before it closes its fingers: the
    // centre of their four last knuckles (kOpenFingersFromWrist), where the free hand's wrist sits. Racking the MP5 in
    // the headset, the knob lay within 0.7 to 3.4 cm of that centre in 28 of 29 grabs, and the index pad, 2.4 cm
    // further out and 3 cm higher, missed the 5 cm capture in 7 of them, which went to the fore-end.
    static const struct {const char* code[3];Vec3 knob;} knobs[]={
        {{"MP1","MP5",""},{-.0237f,.0958f,-.2055f}},{{"ASR","AS5",""},{-.0178f,.0754f,-.1021f}},
        {{"P90","",""},{-.0202f,.0279f,-.1009f}},{{"HVY","",""},{-.0263f,.0767f,-.0818f}},
        {{"SMG","SM5",""},{-.0218f,.0515f,-.0290f}},{{"SNR","",""},{-.0206f,.0452f,-.0650f}},
        {{"SM3","MC5",""},{-.0287f,.0736f,.0005f}},{{"M16","M45","BNS"},{0,.0951f,.0880f}},
        {{"AK1","",""},{-.0236f,.0650f,-.1316f}}};
    for(const auto& k:knobs) if(p.rack_fit.valid && (code==k.code[0] || code==k.code[1] || code==k.code[2])) {
        p.rack_knob_known=true;p.rack_knob=k.knob;p.knob_in_fist=kOpenFingersFromWrist;
    }
    // Each of those rifles' fore-end, from its model's surface (no magazine, rounds or hands) below the bore (the barrel's
    // centre at the muzzle end) and below the slide: its sides, bottom and length, from its front to the magazine well or
    // trigger guard. The AK's wooden handguard, the G36's and the M16's handguards, the P90's body round its front loop,
    // the heavy MG's handguard, the Uzi's and the MAC 10's receiver ahead of the grip, the sniper's forearm, and the
    // launcher under the M16's barrel. Only the P90's slide reaches below its bore: its knob, on the body's left side,
    // 1 cm above what is left.
    static const struct {const char* code[3];Vec3 min,max;} fore_ends[]={
        {{"MP1","",""},{-.023f,.034f,-.26f},{.023f,.069f,-.11f}},{{"MP5","",""},{-.022f,.036f,-.27f},{.022f,.069f,-.13f}},
        {{"ASR","AS5",""},{-.033f,.011f,-.36f},{.025f,.076f,-.13f}},{{"P90","",""},{-.018f,-.088f,-.17f},{.019f,.018f,-.03f}},
        {{"HVY","",""},{-.030f,.028f,-.45f},{.024f,.090f,-.20f}},{{"SMG","SM5",""},{-.023f,.005f,-.15f},{.023f,.037f,-.05f}},
        {{"SNR","",""},{-.017f,-.002f,-.42f},{.013f,.056f,-.15f}},{{"SM3","MC5",""},{-.028f,-.017f,-.095f},{.024f,.042f,-.02f}},
        {{"M16","M45",""},{-.032f,.039f,-.34f},{.032f,.072f,-.13f}},{{"BNS","",""},{-.032f,-.037f,-.40f},{.032f,.032f,-.14f}},
        {{"AK1","",""},{-.017f,.018f,-.31f},{.016f,.065f,-.15f}}};
    for(const auto& f:fore_ends) if(p.rack_knob_known && (code==f.code[0] || code==f.code[1] || code==f.code[2])) {
        p.fore_end_known=true;p.fore_end_min=f.min;p.fore_end_max=f.max;
    }
    if(raw=="MP5") {p.fore_end_min={-.022f,.036f,-.27f};p.fore_end_max={.022f,.069f,-.13f};}
    // Their box magazines as seated in the model (the magazine part, the length inside the well included): the MP5's
    // curved one, the G36's, the M16's, the Uzi's and the MAC 10's in their grips, and the heavy MG's box.
    static const struct {const char* code[3];Vec3 min,max;} magazines[]={
        {{"MP1","MP5",""},{-.012f,-.134f,-.142f},{.012f,.042f,-.053f}},{{"ASR","AS5",""},{-.015f,-.127f,-.120f},{.015f,.010f,-.035f}},
        {{"M16","M45","BNS"},{-.016f,-.095f,-.108f},{.016f,.047f,-.041f}},{{"SMG","SM5",""},{-.009f,-.150f,.014f},{.010f,.010f,.042f}},
        {{"SM3","MC5",""},{-.009f,-.166f,.009f},{.010f,.009f,.041f}},{{"HVY","",""},{-.0706f,-.0104f,-.1680f},{.0274f,.0659f,-.0928f}}};
    for(const auto& m:magazines) if(p.fore_end_known && (code==m.code[0] || code==m.code[1] || code==m.code[2])) {
        p.magazine_body_known=true;p.magazine_body_min=m.min;p.magazine_body_max=m.max;
    }
    // Pistols with fitted rack grasps also capture the slide by the open hand's fingers against the slide's body box,
    // so touching over the slide takes it even when the wrist itself is past the 12 cm rail radius.
    static const struct {const char* code[3];Vec3 min,max;} slides[]={
        {{"GK1","GK5",""},{-.0123f,.0275f,-.1006f},{.0123f,.0630f,.0898f}},
        {{"PS5","PST",""},{-.0174f,.0241f,-.1285f},{.0164f,.0710f,.0941f}}};
    for(const auto& s:slides) if(p.rack_fit.valid && (code==s.code[0] || code==s.code[1] || code==s.code[2])) {
        p.slide_body_known=true;p.slide_body_min=s.min;p.slide_body_max=s.max;
    }
    if(code=="AK1") {
        // Measured from BG1_AK1's native rig in the preview; the live rig report refines them.
        p.magazine={0,-.0507f,.2690f};p.mechanism={0,.0521f,.2859f};
        RegisterPalms(p,{.0217f,-.0507f,.4689f},{.0030f,-.0072f,.2035f});
    }
    if(code=="SMG") {
        // Native reload poses can park this joint away from its rest, beside the
        // support grasp. Keep the measured resting bolt target independent of them.
        p.mechanism={-.0252f,.0545f,-.0757f};
        // The wrist points diagonally forward into the palm under the handguard.
        // Fingers and opposing thumb wrap its sides instead of turning the whole
        // hand across the gun. Keep the existing height and fore/aft contact.
        p.support_grasp={{-.2705981f,-.2705981f,.6532815f,.6532815f},{-.0329f,.037f,-.165f},true};
        // This authored grasp has a measured shooting palm too. An incoming draw
        // animation must not replace it with a transient hand position.
        RegisterPalms(p,{.0279f,-.0398f,.0212f},{});
    }
    // The MAC 10's (BG1_SM3's) native support hand is under the receiver 11 cm ahead of the grip, just short of a
    // rifle's fore-end.
    if(code=="SM3") p.native_reach=.10f;
    // BG1_SM3's front post tip is 9.6 mm higher than the top of its rear notch, which is 9.3 cm behind it, so its sight
    // line climbs 5.9 degrees above the bore: on target, shots landed about 1 m low at 10 m. The notch's two prongs are
    // drawn 9.6 mm taller, their tops level with the post's tip. Their foot is shared: the base plate's top and the
    // blade the notch is cut in are drawn 4.8 mm higher, so the plate (4.7 mm thick) and the blade (4.6 mm tall) about
    // double and keep their proportion, and the prongs above the notch's floor grow by the other 4.8 mm, from 4.6 to
    // 9.4 mm. No other gun the game places has a vertex at the prongs' tops within this footprint (checked in every
    // first-person model on the disc), so a mesh left over from the last gun is never touched.
    if(code=="SM3") {
        p.sight_at={0,0,-.0055f};p.sight_area={.012f,0,.0315f};
        p.sight_top=.103681f;p.sight_lift=.009593f;p.sight_base=.095f;p.sight_base_lift=.0048f;
    }
    // Both DC3 finishes carry the sights on the slide. Lift the post and its bevel together
    // from 67.851 mm to the rear shoulders' 71.037 mm, leaving the foot on the slide.
    if(code=="PST") {
        p.sight_bone_suffix="Pistol_Slide";
        p.sight_at={0,0,-.121f};p.sight_area={.002f,0,.004f};
        p.sight_top=.067851f;p.sight_lift=.003186f;
    }
    // A rocket enters the front of the tube tail first, with any roll.
    if(code=="RPG") {p.socketed=p.rig_seat=true;p.feed_axis={0,0,1};p.feed_travel=.12f;}
    // The rocket (fpguns/bg1_rpg.db, RPG_Rocket) is a warhead 8.8 cm across ahead of a waist 4.6 cm across, 2.7 cm
    // behind its origin, and its tail's fins. It is held across the palm round the waist, as a bottle is, the nose
    // towards the thumb, so it goes in tail first with the little finger's side leading. Fitted on its triangles
    // (tools/grip): the palm's skin on the waist's side 0.85 of the way to the knuckles, the fingers and thumb closed
    // with the game's wrap; the index on the warhead's taper, the middle and ring on the waist, the little finger on
    // the fins' flare, all four along their phalanges, the thumb over the far side; nothing goes into it. Before, it
    // lay along the fingers through the fist, in a magazine's grip.
    if(code=="RPG") {
        p.item_from_hand={{.7071f,0,0,.7071f},{.0486f,.0292f,-.0726f},true};
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{.8801f,.9844f,1.8204f},{1.1116f,1.1116f,1.9106f},{1.1236f,1.1236f,2.0137f},{.9435f,.9435f,1.5432f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={-.4825f,.0319f,.8753f};g.thumb[1]={-.0038f,.0320f,.9995f};g.thumb[2]={-.9329f,.0320f,.3587f};
    }
    // The rest are sampled from the native reload animations in the preview, relative to the gun.
    if(code=="GRL") {
        // The barrel slides 14 cm forward to open the breech, and a grenade goes in nose first.
        // The rig refines the closed seat and the barrel's rest.
        p.socketed=p.rig_seat=p.action=p.breech=true;p.breech_shift={0,0,-.14f};
        p.magazine={0,.0248f,-.1727f};p.mechanism={0,.0149f,-.3778f};p.feed_axis={0,0,-1};p.feed_travel=.13f;
        p.feed.capture_radius=.075f;p.feed.retention_radius=.105f;
        p.feed.commit=.65f;
        // Its grenade (Shotgun_Shell) is a 40 mm round 5.0 cm across and 8.1 cm long, held by its brass rear rim
        // between index/middle/ring pads and the opposing thumb (68 degree pitch), leaving the front warhead clear for
        // aiming into the open breech. Fitted on its triangles (tools/grip): index +0.0 cm, middle +0.0 cm,
        // ring -0.1 cm, thumb -0.1 cm (0 phalanges > 3 mm inside).
        p.item_from_hand={{.5592f,0,0,.8290f},{.0640f,.0200f,-.1080f},true};
        // Pulled onto the breech's seat as the seat holds it, the grenade turned the hand holding it by 55 to 66 degrees in
        // five frames in a headset recording, mostly about the grenade's length; it now keeps the hand's roll and
        // straightens as it goes in (SocketKeepHand).
        p.round_feed=true;
        {
            auto& g=p.magazine_grasp;g.valid=true;
            const float curl[4][3]={{.3400f,.7400f,1.1400f},{.4200f,.8800f,1.3400f},{.4600f,.9400f,1.4200f},{1.1500f,2.3000f,3.0000f}};
            for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
            g.thumb[0]={-.5471f,-.0497f,.8356f};g.thumb[1]={-.6191f,.1598f,.7689f};g.thumb[2]={-.8184f,.1996f,.5389f};
        }
        // Its native support hand is on the grip under the receiver; the hand may also hold the barrel
        // up to 28 cm further forward, short of the breech's action.
        p.support_ahead=.28f;
        // Held anywhere from the grip along the barrel, which slide together, pushing it forward opens the breech.
        p.sliding_barrel=true;
    }
    if(code=="MGN") {
        // The cylinder swings out a quarter turn on its crane, and a speedloader pushes six rounds
        // in from behind, turned to the chambers but taken at any roll.
        p.socketed=p.breech=p.pistol=true;p.breech_swing=1.5707963f; // braced like a pistol
        p.feed.seated={{0,0,.2300f,.9732f},{-.0305f,.0118f,-.0617f},true};
        p.feed.open=p.feed.seated;p.feed.open.position.z+=.04f;
        // The speedloader (4 cm across, its rounds 4 cm long) is held forward (yawed 18 degrees into the palm) and
        // grasped firmly around its rear half: index, middle and ring wrap the right/outer side, little supports directly
        // underneath the puck, and the thumb presses straight across onto the left/top side. Checked visually in Blender
        // against 20261212-184837.bvr and on its triangles in tools/grip (index +0.0 cm, middle -0.2 cm, ring -0.2 cm,
        // little +0.3 cm underneath, thumb -0.6 cm on the opposite side).
        p.item_from_hand={{0,-.1564f,0,.9877f},{.0520f,.0060f,-.0980f},true};
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{.5200f,1.2000f,1.7200f},{.3400f,.8000f,1.1200f},{.3800f,.8400f,1.1600f},{.7200f,1.4400f,1.9800f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={-.9740f,.1000f,.2030f};g.thumb[1]={-.9620f,.1600f,.2200f};g.thumb[2]={-.9600f,.1400f,.2420f};
    }
    if(code=="RM1") {
        // A shell rises into the gate under the receiver, tipping towards level as it goes in
        // (as tolerant as SPAS shells), and the pump strokes 7 cm.
        p.socketed=p.action=p.pump=true;
        p.feed.open={{.4384f,0,0,.8988f},{.0123f,-.0393f,.0781f},true};
        p.feed.seated={{.3007f,0,0,.9537f},{.0049f,-.0022f,.0294f},true};
        p.feed.capture_radius=.08f;p.feed.retention_radius=.11f;p.feed.capture_cos=.42f;
        p.rail={{0,-.0103f,-.1987f},{0,0,1},.07f};
        // A shell (5.7 cm long, 2.2 cm across) is held in a 3-finger tripod pinch near its brass half: index and middle
        // pads oppose the thumb pad, shell nose pitched 18 degrees towards the palm, ring and little tucked clear. Fitted
        // on its triangles (tools/grip): index -0.2 cm, middle -0.2 cm, thumb -0.1 cm (0 phalanges > 3 mm inside).
        p.item_from_hand={{0,-.1564f,0,.9877f},{.0600f,.0220f,-.1180f},true};
        auto& g=p.magazine_grasp;g.valid=true;
        const float curl[4][3]={{.4200f,.9600f,1.4000f},{.4300f,.9400f,1.3800f},{1.0500f,2.1500f,2.8500f},{1.1500f,2.3000f,3.0000f}};
        for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=curl[f][j];
        g.thumb[0]={-.6782f,-.0997f,.7281f};g.thumb[1]={-.7409f,.1201f,.6608f};g.thumb[2]={-.8393f,.1599f,.5196f};
        // Reaching for the pump straightens the native elbow, and the sleeve's forearm then meets the upper arm's
        // in a ledge. Turned 80 degrees the two join smoothly at headset poses replayed in the preview; 60 still shows it.
        p.support_forearm_roll=80/57.29578f;
        // The native rig holds it with the palm level with the stock wrist's top and the back of the hand 5 to 6 cm
        // above it, so the line from the receiver's top to the bead ran 5.4 cm above the controller's grip (other long
        // guns: 15 to 20 cm), and the back of the hand stood 1 cm above that line, 27 cm before an eye on it, hiding the
        // bead. Slid 3 cm down the stock, the hand cleared the bead but the index left the trigger and the other
        // fingers stood twice as far from the stock. Turned 20 degrees wrist-down about the index's last joint, on the
        // trigger, the hand's top is 2.2 cm below the line, the line 8.4 cm above the grip, and the other fingers 27 mm
        // from the stock's vertices at the median (32 slid, 16 as the rig draws them).
        p.hand_turn=20/57.29578f;p.hand_pivot={-.0271f,-.0237f,-.0844f};
    }
    if(code.rfind("GK",0)==0) {
        // The Glock's path leans forward with the grip, at the real Glock's 22 degrees: at the M9's measured 15 the
        // magazine rode up ahead of the grip, through its front towards the trigger, in the headset.
        p.feed_axis={0,.9272f,-.3746f};
        // The path starts where the magazine's top meets the grip's base, 8.8 cm from the seat as on the M9: at the
        // rig seats' 5 cm the magazine had to be pushed into the grip by hand before it was caught.
        p.feed_travel=.088f;
    }
    // The other rig-seated magazine wells, measured from the guns' first-person models on the disc (fpguns/*.db), in
    // the gun frame: the lean, in degrees, of the magazine's side silhouette over the part of it inside the gun
    // (positive: the top ahead of the bottom), and the travel, how far its top sits above the lowest edge of the gun
    // around it. Curved magazines lean back at the top: their bottoms curve forward. The same method gives the M9 15
    // degrees and 9.3 cm (8.8 measured in the preview) and the Glock 23 degrees. The variants (AK5, AS5, MP5, SM5, M45,
    // MC5, PS5) carry their base gun's magazine; the PS5 is the M9's model and takes its measured well.
    static const struct {const char* code;float lean,travel;} wells[]={
        {"AK1",-4,.013f},{"AK5",-4,.013f},{"MP1",-10,.034f},{"MP5",-10,.034f},{"ASR",-2,.017f},{"AS5",-2,.017f},
        {"M16",0,.065f},{"M45",0,.065f},{"BNS",0,.065f},{"SMG",0,.087f},{"SM5",0,.087f},{"SM3",0,.079f},{"MC5",0,.079f},
        {"PS5",14.8f,.088f}};
    for(const auto& well:wells) if(code==well.code) {
        float lean=well.lean/57.29578f;p.feed_axis={0,std::cos(lean),-std::sin(lean)};p.feed_travel=well.travel;
    }
    // The rig's seat fills in only the path's positions, so its poses are marked valid: a caught magazine, rocket or
    // grenade is drawn riding in with the hand, as the M9's magazine is. Left unmarked, a caught one's pose was invalid
    // and the native rig drew it seated while the hand was still short of the well, so pushing it home showed nothing.
    if(p.rig_seat) {
        SeatSocket(p.feed,p.magazine+p.breech_shift,p.feed_axis,p.feed_travel);p.rail={p.mechanism,{0,0,1}};
        p.feed.open.valid=p.feed.seated.valid=true;
    }
    else if(p.socketed) {p.magazine=SocketEntry(p.feed);p.mechanism=p.rail.rest;}
    // A sliding breech closes the way it opened.
    if(p.breech && p.action) {float length=p.breech_shift.Length();p.rail={p.mechanism+p.breech_shift,p.breech_shift*(-1/length),length};}
    if(p.p90_grasp.enabled) {p.rail.rest=p.rail.rest+kP90ChargingWrist;p.rail.grab_radius=.14f;p.rail.retention_radius=.20f;}
    if(p.slide_body_known) p.rail.retention_radius=.22f;
    if(code=="HVY") p.rail.grab_radius=.05f;
    if(p.bolt_action) {
        const SniperGrasp grasp;
        p.mechanism=grasp.action_pivot;p.rail.rest=p.mechanism+grasp.handle_offset;
        p.rail.grab_radius=.06f;p.rail.retention_radius=.12f; // its magazine is carried in its fitted grasp
        p.magazine=grasp.magazine_pivot;SeatSocket(p.feed,p.magazine,p.feed_axis,p.feed_travel);
    }
    return p;
}
// Each gun's grip point once a draw, and again if it moves by 2 mm.
static void LogGunGrip(const std::string& name,const WeaponProfile& profile,uint64_t generation) {
    static uint64_t logged_generation=0;static Vec3 logged_grip;
    if(logged_generation==generation && (profile.grip_point-logged_grip).Length()<=.002f) return;
    logged_generation=generation;logged_grip=profile.grip_point;
    if(!DebugLog()) return;
    // From the point placed before: the rear palm, or the unregistered M9's frame origin.
    Vec3 d=profile.grip_point-(profile.registered ? profile.rear_palm:Vec3{});
    if(profile.grip_known)
        LOGR("VR gun grip: %s placed by its right hand's handle point, %.1f cm ahead of the %s, %.1f up, %.1f right: "
             "moves %.1f cm on the controller",name.c_str(),-d.z*100,profile.registered ? "rear palm":"frame's origin",d.y*100,
             d.x*100,d.Length()*100);
    else LOGR("VR gun grip: %s placed by its rear palm",name.c_str());
}
void RegisterPalms(WeaponProfile& p,Vec3 rear_palm,Vec3 support_palm,const Vec3* root,const Vec3* grip) {
    // A turned hand (the 870's) turns its palm and handle point with it about its pivot.
    const Vec3 pivot=rear_palm+p.hand_pivot;const Quat turn=HandTurn(p);
    p.registered=p.support_ready=true;p.rear_palm=pivot+Rotate(turn,rear_palm-pivot);
    p.grip_known=grip!=nullptr;p.grip_point=grip ? pivot+Rotate(turn,*grip-pivot):p.rear_palm;
    // the model's origin places fitted grasps, the Uzi's rack too, though its support grasp is authored
    if(root) {p.root_known=true;p.root_at=*root;}
    // The SPAS rail already reports a handle point. Native grasps get their offset from the settled rig.
    p.support_grip_height=0;
    if(p.support_grasp.valid) {
        // Authored palm is halfway to the middle knuckle, 4.3 cm down the fingers (grasp.h).
        p.support_grip_height=Rotate(p.support_grasp.rotation,kGripFromWrist-Vec3{0,0,-.043f}).y;
        p.native_support=false;p.support_palm=rear_palm+p.support_grasp.position;p.steer=true;return;
    }
    if(p.support_fit.valid && root) {
        p.native_support=false;p.support_palm=*root+p.support_fit.palm;p.steer=!p.pistol;return;
    }
    Vec3 line=support_palm-rear_palm;
    p.native_support=std::sqrt(line.x*line.x+line.y*line.y)<.15f && -line.z>p.native_reach;
    p.support_palm=p.native_support ? support_palm:p.pistol ? rear_palm+Vec3{-.04f,-.025f,-.02f}:
        Vec3{0,rear_palm.y+.04f,rear_palm.z-.14f};
    // Any held long gun steers; how far apart the hands really are fades it in as they hold it (UpdateWeapon).
    p.steer=!p.pistol;
}
Quat SupportRotation(const WeaponProfile& p,Quat aim,Quat controller) {
    return p.support_grasp.valid ? Multiply(aim,p.support_grasp.rotation):p.support_fit.valid ? Multiply(aim,p.support_fit.rotation):controller;
}
ScopeView Scope(const WeaponFrame& weapon,const Pose& head,float zoom) {
    ScopeView view;
    const auto& p=weapon.profile;
    if(!p.scope || !weapon.aim.valid || !head.valid) return view;
    auto gun=DrawnAim(weapon); // the picture moves with the drawn gun's kick
    view.camera=Attach(gun,{{},p.muzzle+p.objective,true});
    view.eyepiece=Attach(gun,{{},p.muzzle+p.eyepiece,true});
    view.radius=p.eyepiece_radius;
    // The eyepiece shows its picture over 48 degrees, at the game's zoom and never under its first step. Wider than
    // the 29 degrees its lens covers from 7 cm, an eye off the axis still finds the picture across the lens.
    view.apparent=std::tan(.4189f);
    view.field=view.apparent/std::max(zoom,2.f);
    auto smooth=[](float a,float b,float x) {float t=std::clamp((x-a)/(b-a),0.f,1.f);return t*t*(3-2*t);};
    for(float side:{-.032f,.032f}) {
        auto eye=Rotate(Conjugate(view.eyepiece.rotation),head.position+Rotate(head.rotation,{side,0,0})-view.eyepiece.position);
        float behind=eye.z,off=std::hypot(eye.x,eye.y);
        view.at_eye=std::max(view.at_eye,(1-smooth(.015f,.045f,off))*ScopeEyeRelief(behind));
    }
    view.valid=true;
    return view;
}

OpenSide OpenSidePlane(const WeaponFrame& weapon) {
    OpenSide side;
    bool lh=LeftHanded();
    if((!lh && weapon.profile.open_part<0 && weapon.profile.mirrored_part<0) || !weapon.aim.valid) return side;
    auto gun=DrawnAim(weapon);
    side.point=Attach(gun,{{},weapon.profile.muzzle,true}).position;
    side.normal=Rotate(gun.rotation,{1,0,0});
    side.valid=true;
    // The magazine is drawn turned from its seat to its pose in the hand or falling, carrying its middle plane.
    auto shown=PresentAmmo(weapon);
    if(weapon.profile.mirror_magazine && shown!=AmmoPresentation::Hidden && (!lh || shown==AmmoPresentation::Held)) {
        auto seated=Attach(gun,weapon.profile.feed.seated);
        auto item=shown==AmmoPresentation::Held ? weapon.magazine:seated;
        auto turn=Multiply(item.rotation,Conjugate(seated.rotation));
        side.magazine_point=item.position+Rotate(turn,Rotate(gun.rotation,weapon.profile.magazine_middle));
        side.magazine_normal=Rotate(turn,Rotate(gun.rotation,weapon.profile.magazine_axis));
        side.magazine_valid=item.valid;
    }
    return side;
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
bool WristHudReady() {std::lock_guard guard(weapon_lock);return published.wrist_hud_ready;}
void PublishRig(const RigReport& report) {std::lock_guard guard(weapon_lock);rig_report=report;}
RigReport ReadRig() {std::lock_guard guard(weapon_lock);return rig_report;}
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking& tracking,Ammunition& ammo) {
    Suppressor none;return UpdateWeapon(id,name,tracking,ammo,none);
}
WeaponFrame UpdateWeapon(uint32_t id,const std::string& name,const Tracking& tracking,Ammunition& ammo,Suppressor& suppressor,
                         VestItems vest,bool infinite_mag,bool infinite_ammo) {
    static WeaponFrame frame;
    static std::string equipped_name;static uint64_t generation=0;
    static bool action_registered=false;
    static bool support_pending=false;
    static bool gripped=false,pressed=false,empty_reload=false,racking=false,pump_back=false;
    static Vec3 rack_start;
    static bool spent=false; // a fired shell waits in a hand-worked pump's chamber
    static bool hammer_down=false; // a revolver's hammer fell on its last shot and waits for A to cock it
    // A magazine taken out by hand keeps its rounds (-1: the held magazine is a fresh one from the pouch),
    // and is not pushed home again until it has left the well.
    static int held_rounds=-1;static bool leaving=false;
    // A P90 magazine keeps the attachment at which it was taken, and is free of
    // insertion guidance until it has cleared the gun and deliberately moved back.
    static Pose p90_grasp;
    static float p90_extraction_peak=-1;
    static float support_along=0;         // and how far along the bore from the support palm it holds
    static float support_span=0;          // and how far from the right grip it was when it took hold
    static float barrel_push=0;           // a held barrel pushed forward, as a fraction of the breech's travel
    static double eject_start=0;static bool eject_sent=false,left_tracked=false;
    // An ejected magazine falls from the well under gravity for a second, then goes. The game's floor
    // is not at the tracked floor's height, so it is not laid on either.
    struct Drop {float age=-1;Pose pose;Vec3 velocity,spin;};
    static Drop drop;
    static double previous_time=0;
    // The drawn kick: critically damped springs for pitch/pushback, lateral chatter (yaw) and bore twist (roll).
    // Each isolated shot peaks at 1 after 1/speed seconds.
    static float kick=0,kick_rate=0,kick_yaw=0,kick_yaw_rate=0,kick_roll=0,kick_roll_rate=0;
    static uint32_t kick_rng=0x9E3779B9u;
    // The smoothed turning: the gun's rotation filtered with a cutoff that rises with its filtered turning speed,
    // measured from the unfiltered rotation of the tick before.
    static Quat steady_rotation,steady_raw;static float steady_speed=0;static bool steady_known=false;
    static Quat last_right;static bool right_known=false; // the right controller's last turn, for a flick
    static int flick_steps=0;static float flick_roll=0;   // and a flick's roll so far, positive to the left, and its fast updates
    static float flick_age=0,flick_peak=0,flick_pause=0;   // how long it has rolled, its fastest roll, and how long it has paused
    static float flick_span=0;                             // how long it had rolled at its last update above 3 rad/s
    static Vec3 flick_from,flick_aim,flick_last;static float flick_path=0; // the hand's start, muzzle and last place, and its path
    // A roll each way that stopped short of a flick, which one resuming its way within 0.1 s carries on.
    struct ShortRoll {float roll=0,span=0,peak=0,path=0,age=1;int steps=0;Vec3 from,aim;};
    static ShortRoll flick_short[2];
    static float flick_still[2]={},flick_wait=0;           // how long since it last rolled left and right, and before the next flick
    static bool flick_noted=false;                         // a fast roll ignored has been logged, until the hand slows
    // The rounds an opened cylinder still holds with its speedloader: shut again before it is tipped out, they are
    // loaded again; tipped out, they have gone back to the pouch.
    static int cylinder_rounds=0;
    static std::map<std::string,SlidingStock> sliders;
    static SlidingStock* slider=nullptr;
    static SpasStock stock; // keep the last latched position across weapon switches
    // A feed cover, 0 shut to 1 up; while the hand holds it, the angle it took hold at, less the cover's, and the
    // hand's pose against the cover, as it is drawn carried with it.
    static float cover=0,cover_grab=0;static bool cover_held=false,cover_lifted=false;static Pose cover_hand;
    // Interaction primitives own their state; it never outlives the weapon generation.
    // The suppressor in the left hand, held where the hand took hold of it, on the muzzle's path while
    // captured there; one just taken off is not fitted again until it has left the muzzle.
    static bool suppressor_held=false,suppressor_leaving=false,suppressor_thumb_forward=true;static float suppressor_along=kSuppressorLength*.5f;
    struct Mechanics {SocketState socket;RailState rail;SocketState suppressor;};
    // A hand grenade in the left hand, kept through weapon changes, and the fist's path while it is held.
    static bool grenade_held=false;static ThrowTracker throw_path;
    static Mechanics mechanics;
    static LauncherState launcher;LauncherResult launcher_out; // an underbarrel launcher's, and what its update did
    float dt=float(std::clamp(tracking.display_seconds-previous_time,0.,.05));previous_time=tracking.display_seconds;
    static float body_yaw=0;static bool body_known=false;
    if(tracking.head.valid) {
        float yaw=HeadYaw(tracking.head.rotation),pitch=std::asin(std::clamp(Rotate(tracking.head.rotation,{0,0,-1}).y,-1.f,1.f));
        body_yaw=body_known ? BodyYaw(body_yaw,yaw,pitch,dt):yaw;body_known=true;
        // No model (including PLAYER BODY off): retain the head-relative inventory.
        if(!vest.suppressor.valid) vest.suppressor=SuppressorOnChest(tracking.head,body_yaw);
        if(!vest.grenade.valid) vest.grenade=GrenadeOnChest(tracking.head,body_yaw);
    }
    const bool lh=LeftHanded();
    const int dom_i=DominantHand(),off_i=OffHand();
    auto haptic_off=[&](float amp,float sec) {RequestHaptic(off_i,amp,sec);};
    auto haptic_dom=[&](float amp,float sec) {RequestHaptic(dom_i,amp,sec);};
    auto mirror_vec=[&](Vec3 v) {return lh ? Vec3{-v.x,v.y,v.z}:v;};
    auto mirror_pose=[&](const Pose& p) {return lh ? MirrorInFrame(frame.aim,p):p;};
    auto mirror_dir=[&](Vec3 d) {
        if(!lh) return d;
        Vec3 l=Rotate(Conjugate(frame.aim.rotation),d);l.x=-l.x;
        return Rotate(frame.aim.rotation,l);
    };
    auto reached_left=[&](const Pose& virtual_wrist,float reach=.65f) {
        if(!lh) return TrackedHandReach(tracking.head,virtual_wrist,reach,0);
        return MirrorInFrame(frame.aim,TrackedHandReach(tracking.head,MirrorInFrame(frame.aim,virtual_wrist),reach,1));
    };
    static bool was_lh=false;
    if(lh!=was_lh) {
        stock.Cancel();if(slider) slider->Cancel();
        was_lh=lh;steady_known=right_known=false;
        racking=pump_back=suppressor_held=grenade_held=cover_held=support_pending=false;
        mechanics={};drop={};frame.mechanism_pull=0;throw_path.Reset();
        launcher.held=false;launcher.socket={};launcher.rail={};
    }
    frame.sounds=0;frame.shell_out=false;suppressor.fit=suppressor.remove=false;frame.grenade={};
    bool fired=id==frame.id && name==equipped_name && ammo.loaded<frame.ammo.loaded;
    if(infinite_ammo) ammo.reserve=std::max(ammo.reserve,ammo.capacity);
    // Detect the shot first for recoil, haptics and manual cycling. Never
    // create rounds in a removed magazine or bypass a pending rack.
    if(infinite_mag && (id!=frame.id || name!=equipped_name || frame.phase==ReloadPhase::Ready))
        ammo.loaded=ammo.capacity;
    // Whether the dominant trigger has been let go since the last shot: down to 0.2 below a pull, so a finger resting
    // near kTriggerPulled doesn't make two pulls of one.
    static bool trigger_rested=true;
    if(fired) trigger_rested=false;
    else if(tracking.hands[dom_i].trigger<kTriggerPulled-.2f) trigger_rested=true;
    // The game's launcher count falls when it fires: it was given one only while loaded and shut.
    bool launched=id==frame.id && name==equipped_name && frame.profile.underbarrel && ammo.launcher>=0 && ammo.launcher<frame.ammo.launcher;
    // Native pickups can replace the weapon in the same object. Address alone is not identity.
    static std::map<std::string,RigReport> measured;
    static RigReport* known_measured=&measured[""];
    static bool is_smg=false;
    static uint64_t recoil_gen=0,recoil_rev=0;
    static WeaponRecoil cached_recoil;static SharedRecoil cached_shared;
    if(id!=frame.id || name!=equipped_name) {
        stock.Cancel();if(slider) slider->Cancel();
        equipped_name=name;frame={};frame.id=id;frame.generation=++generation;frame.profile=Profile(name);mechanics={};drop={};
        slider=frame.profile.stock_travel>0 ? &sliders[BaseWeaponName(equipped_name)]:nullptr;
        known_measured=&measured[equipped_name];
        is_smg=BaseWeaponName(equipped_name)=="BG1_SMG";
        action_registered=false;
        support_pending=false;support_along=support_span=0;
        gripped=tracking.hands[off_i].squeeze>.65f;pressed=tracking.hands[dom_i].primary;
        empty_reload=racking=pump_back=spent=hammer_down=leaving=suppressor_held=suppressor_leaving=false;held_rounds=-1;barrel_push=0;
        p90_grasp={};p90_extraction_peak=-1;cover=0;cover_held=false;
        kick=kick_rate=kick_yaw=kick_yaw_rate=kick_roll=kick_roll_rate=0;steady_known=right_known=false;flick_steps=0;flick_roll=0;flick_age=flick_peak=flick_pause=flick_span=0;flick_still[0]=flick_still[1]=flick_wait=0;flick_noted=false;flick_short[0]=flick_short[1]={};cylinder_rounds=0;
        eject_start=tracking.display_seconds;eject_sent=pressed;left_tracked=tracking.hands[off_i].grip.valid;
        // A launcher drawn again keeps a shell only where the game still counts one.
        launcher={};if(ammo.launcher==0) launcher.shell=LauncherShell::None;
        if(!id) {grenade_held=false;throw_path.Reset();}
    }
    if(launched && launcher.shell==LauncherShell::Live) launcher.shell=LauncherShell::Spent;
    // Re-arm only a closed M16A2 tube. A reload already in progress must
    // finish normally, and the shot above still drives recoil and haptics.
    if(infinite_mag && frame.profile.underbarrel && ammo.launcher>=0 && !launcher.opened && launcher.open==0) {
        launcher.shell=LauncherShell::Live;
        launcher.extraction=0;
    }
    uint64_t cur_rev=recoil_revision.load(std::memory_order_relaxed);
    if(recoil_gen!=frame.generation || recoil_rev!=cur_rev) {
        cached_recoil=GetWeaponRecoil(name);
        cached_shared=GetSharedRecoil();
        recoil_gen=frame.generation;recoil_rev=cur_rev;
    }
    const auto& recoil=cached_recoil;
    const auto& shared=cached_shared;
    frame.profile.kick_turn=recoil.turn;frame.profile.kick_back=recoil.back;frame.profile.kick_speed=recoil.speed;
    {
        auto step_spring=[dt](float& x,float& v,float speed) {
            float decay=std::exp(-speed*dt),carry=(v+speed*x)*dt;
            x=(x+carry)*decay;v=(v-speed*carry)*decay;
        };
        float jitter_speed=recoil.speed*1.5f;
        step_spring(kick,kick_rate,recoil.speed);
        step_spring(kick_yaw,kick_yaw_rate,jitter_speed);
        step_spring(kick_roll,kick_roll_rate,jitter_speed);
        if(fired || launched) {
            kick_rate+=recoil.speed*2.7182818f;
            auto signed_impulse=[&]() {
                kick_rng^=kick_rng<<13;kick_rng^=kick_rng>>17;kick_rng^=kick_rng<<5;
                float u=float(kick_rng&0xFFFFu)/65535.f;
                float sign=(kick_rng&0x10000u) ? 1.f:-1.f;
                return sign*(.4f+.6f*u);
            };
            kick_yaw_rate+=signed_impulse()*jitter_speed*2.7182818f;
            kick_roll_rate+=signed_impulse()*jitter_speed*2.7182818f;
            float amp=.48f,dur=.032f;
            if(launched || frame.profile.loader==Loader::Single) {amp=.78f;dur=.065f;}
            else if(frame.profile.loader==Loader::Tube) {amp=.80f;dur=.060f;}
            else if(frame.profile.bolt_action) {amp=.72f;dur=.052f;}
            else if(frame.profile.kick_turn>=6.f/57.29578f) {amp=.68f;dur=.045f;}
            else if(frame.profile.pistol) {amp=.54f;dur=.036f;}
            if(frame.two_handed) {
                haptic_dom(amp*.85f,dur);
                haptic_off(amp*.40f,dur);
            } else {
                haptic_dom(amp,dur);
            }
        }
    }
    RigReport seen;{std::lock_guard guard(weapon_lock);seen=rig_report;}
    // The SPAS's and the M9's grasps are authored, but their guns are placed as every other's, by the handle point on
    // the native right wrist, once the rig has measured it. The M9, never registered, put its frame's origin on the
    // grip point instead: the pistol profile's guess, 20 cm behind its muzzle and 4 cm below it, which its fitted
    // well puts at the top of its grip, 2.5 cm above the magazine's joint and 7.8 cm above the grip's base.
    if(frame.profile.spas_grasp.enabled || frame.profile.pistol_grasp.enabled) {
        if(seen.generation==frame.generation && seen.grip) {
            if(frame.profile.spas_grasp.enabled && seen.root) {
                frame.profile.root_known=true;frame.profile.root_at=seen.root_at;
            }
            frame.profile.grip_point=seen.grip_at;frame.profile.grip_known=true;
            LogGunGrip(equipped_name,frame.profile,frame.generation);
        }
    }
    // Every weapon without a hand-authored grasp registers its palms from the native rig, whatever
    // its loading; rig-seated sockets and rails also take their seat and action from it.
    if(!frame.profile.pistol_grasp.enabled && !frame.profile.spas_grasp.enabled) {
        auto& profile=frame.profile;
        // The rig measures the ammunition and action only on a loaded gun at rest (VrRig), so a gun drawn
        // again empty keeps where its last draw measured them; without, its well stayed at the profile's guess.
        auto& known=*known_measured;
        if(seen.generation==frame.generation) {
            if(seen.seat) {known.seat=true;known.seat_at=seen.seat_at;}
            if(seen.action) {known.action=true;known.action_at=seen.action_at;}
        }
        // Nothing moves under the hand: a seat holding captured ammunition, or an action being worked,
        // keeps its place until let go.
        if(profile.rig_seat && known.seat && !mechanics.socket.captured) {
            SeatSocket(profile.feed,known.seat_at+profile.breech_shift,profile.feed_axis,profile.feed_travel);profile.magazine=known.seat_at;
        }
        if(profile.rig_seat && known.action && !mechanics.rail.held && !is_smg &&
           !((profile.bolt_action || profile.p90_grasp.enabled) && action_registered)) {
            auto action=known.action_at;
            if(profile.mirrored_part>=0) action.x=2*profile.muzzle.x-action.x; // the action drawn across the bore
            profile.mechanism=action;profile.rail.rest=action+profile.breech_shift;
            if(profile.p90_grasp.enabled) profile.rail.rest=profile.rail.rest+kP90ChargingWrist;
            if(profile.bolt_action) profile.rail.rest=profile.rail.rest+SniperGrasp{}.handle_offset;
            action_registered=seen.generation==frame.generation && seen.action; // the carried place is not this draw's calibration
        }
        if(seen.generation==frame.generation) {
            if(seen.palms && (seen.settled || !profile.support_ready)) {
                RegisterPalms(profile,seen.rear_palm,seen.support_palm,seen.root ? &seen.root_at:nullptr,
                    seen.grip ? &seen.grip_at:nullptr);
                if(profile.native_support) profile.support_grip_height=seen.support_grip_height;
                profile.support_ready=seen.settled;
                LogGunGrip(equipped_name,profile,frame.generation);
            }
        }
    }
    // The M9's grasps are authored and it registers no palms, but its fitted grasps are placed on the model's origin,
    // which the rig reports for it too. It is not moved under a hand on the gun.
    if(frame.profile.pistol_grasp.enabled && !frame.two_handed && !racking) {
        if(seen.generation==frame.generation && seen.root) {
            auto& profile=frame.profile;profile.root_known=true;profile.root_at=seen.root_at;
            if(profile.support_fit.valid) profile.support_palm=seen.root_at+profile.support_fit.palm;
        }
    }
    // A fitted slide is taken hold of anywhere along it, up to its front.
    if(frame.profile.rack_fit.valid && frame.profile.root_known) {
        auto& rail=frame.profile.rail;
        rail.grab_ahead=std::max(0.f,Dot(rail.rest,rail.axis)-Dot(frame.profile.root_at,rail.axis)-frame.profile.rack_front);
    }
    bool magazine_virtual=false;
    auto finish=[&] {
        frame.magazine_in_hand=frame.phase==ReloadPhase::FreshMagazine || frame.phase==ReloadPhase::Seating;
        // A suppressor fitted by the game itself (its own button) leaves the hand.
        if(!suppressor.available || (suppressor.fitted && !suppressor.remove)) suppressor_held=false;
        bool fitted=(suppressor.fitted && !suppressor.remove) || suppressor.fit;
        frame.suppressor=!suppressor.available ? SuppressorPlace::None:suppressor_held ? SuppressorPlace::Hand:
            fitted ? SuppressorPlace::Muzzle:tracking.head.valid ? SuppressorPlace::Chest:SuppressorPlace::None;
        if(frame.suppressor==SuppressorPlace::Chest) frame.suppressor_pose=vest.suppressor;
        if(frame.suppressor==SuppressorPlace::Muzzle) frame.suppressor_pose=Attach(frame.aim,{{},frame.profile.muzzle,true});
        if(frame.suppressor==SuppressorPlace::Hand && frame.suppressor_pose.valid) frame.suppressor_pose=mirror_pose(frame.suppressor_pose);
        // The emptied cylinder's speedloader, or the launcher's fired case, falls out of the back once the muzzle points
        // 45 degrees up or more.
        if(frame.phase!=ReloadPhase::Removed) frame.spent_in=false;
        if(frame.profile.breech_swing!=0 && frame.phase==ReloadPhase::NeedsRack) {frame.magazine=SocketPose(frame.profile.feed,frame.aim,1);magazine_virtual=true;}
        if(frame.spent_in) {
            const auto& feed=frame.profile.feed;
            float travel=SocketTravel(feed);
            float depth=frame.profile.sliding_barrel && travel>1e-4f ? 1.f-(.047f/travel)*frame.breech_open:1.f;
            frame.magazine=SocketPose(feed,frame.aim,depth);magazine_virtual=true;
            if(Rotate(frame.aim.rotation,{0,0,-1}).y>=.707f) {
                frame.spent_in=false;cylinder_rounds=0;
                drop={0,mirror_pose(frame.magazine),mirror_dir(Rotate(frame.aim.rotation,SocketAxis(feed)*-.6f)),
                    Rotate(frame.aim.rotation,{2.5f,0,lh ? -1.f:1.f})};
                drop.pose.valid=true;
                haptic_dom(.2f,.03f);
            }
        }
        if(drop.age>=0) {
            drop.age+=dt;drop.velocity.y-=9.8f*dt;
            auto& at=drop.pose.position;at=at+drop.velocity*dt;
            if(float rate=drop.spin.Length();rate>0) drop.pose.rotation=Turned(drop.pose.rotation,drop.spin*(1/rate),rate*dt);
            if(drop.age>1) drop.age=-1;
        }
        // Fresh ammunition replaces the falling magazine, which is drawn from the same bones.
        if(frame.phase!=ReloadPhase::Removed) drop.age=-1;
        frame.magazine_dropping=drop.age>=0;
        if(frame.magazine_dropping) frame.magazine=drop.pose;
        else if(magazine_virtual && frame.magazine.valid) frame.magazine=mirror_pose(frame.magazine);
        frame.hammer_down=hammer_down; // opening the cylinder leaves it down: only A cocks it
        frame.cover_open=cover;frame.cover_held=cover_held;
        bool cover_up=frame.profile.cover.enabled && cover>0; // no round reaches the chamber with the cover up
        frame.can_fire=frame.phase==ReloadPhase::Ready && !(racking && frame.mechanism_pull>.1f) && !hammer_down && !cover_up; // out of battery
        // A shot that leaves its action to be worked by hand (a case for the bolt or pump, a revolver's hammer down)
        // leaves the trigger dry too, but only for a pull begun after the shot, so a trigger held through it is silent.
        // A pump is held by its fore-end whenever the gun is held in two hands, and is easily moved part of its
        // stroke by accident, so working it never silences the trigger.
        bool uncocked=spent || hammer_down;
        bool working=racking && !frame.profile.pump;
        frame.dry=frame.manual && !working && (uncocked ? trigger_rested:
            frame.phase!=ReloadPhase::Ready || ammo.loaded==0 || cover_up);
        // The standalone launcher's barrel is the fore-end, including while pulling it shut.
        bool barrel_grip=frame.profile.sliding_barrel && (frame.phase==ReloadPhase::Removed || racking);
        frame.two_handed=frame.two_handed && (frame.can_fire || hammer_down || barrel_grip ||
            ((frame.profile.pump || frame.profile.bolt_action) && frame.phase==ReloadPhase::NeedsRack));
        frame.slide_grabbed=racking;
        if(!gripped || racking || suppressor_held || grenade_held || cover_held || frame.magazine_in_hand || launcher_out.hand || launcher_out.barrel) support_pending=false;
        bool spas=frame.profile.spas_grasp.enabled;
        frame.stock_open=spas ? stock.open:slider ? slider->open:0;
        frame.stock_held=stock.held || (slider && slider->held);
        bool shell=spas || (frame.magazine_in_hand && frame.profile.loader==Loader::Tube);
        frame.left_shape=frame.stock_held ? HandShape::Slide:
            frame.magazine_in_hand || suppressor_held ? (shell ? HandShape::Shell:
                frame.magazine_in_hand ? frame.profile.magazine_shape:HandShape::Magazine):
            barrel_grip && frame.two_handed ? HandShape::Support:
            racking || cover_held ? (spas ? HandShape::Pump:HandShape::Slide):
            frame.two_handed ? (spas ? HandShape::Pump:HandShape::Support):HandShape::Relaxed;
        // An underbarrel launcher's shell or barrel in the hand.
        frame.launcher=launcher;frame.launcher_ready=LauncherReady(launcher);frame.launcher_hand=launcher_out.hand;
        // A falling case is already in tracking space. Only the held shell uses the mirrored hand.
        frame.launcher_shell=launcher_out.hand ? mirror_pose(launcher_out.shell):launcher_out.shell;
        frame.launcher_sounds=launcher_out.sounds;
        if(launcher_out.hand) {frame.left_shape=launcher_out.shape;frame.left_hand=launcher_out.hand_pose;frame.magazine_guided|=launcher_out.guided;}
        frame.launcher_support=launcher_out.barrel;
        // A held grenade closes the hand on it, so the hand doesn't punch with it either.
        frame.grenade.held=grenade_held;
        if(grenade_held) frame.left_shape=HandShape::Grenade;
        if(grenade_held || frame.grenade.thrown) {
            Pose real_hand=mirror_pose(frame.left_hand);
            frame.grenade.hand=real_hand;
            frame.grenade.pose=Attach(real_hand,{{},mirror_vec(kGrenadeFist),true});
        }
        if(tracking.head.valid) frame.grenade.chest=vest.grenade;
        if(launcher_out.barrel || (launcher_out.rehold && frame.two_handed)) {
            frame.support_shift={0,0,launcher_out.barrel_shift};
            if(!frame.profile.native_support) {
                Pose off_g=mirror_pose(tracking.hands[off_i].grip);
                frame.left_hand={SupportRotation(frame.profile,frame.aim.rotation,off_g.rotation),
                    Attach(frame.aim,{{},frame.profile.support_palm+frame.support_shift,true}).position,true};
            }
        }
        // The manual pouch always supplies shells. In automatic mode top up
        // after shot detection so the next shot still produces a kick.
        if(frame.profile.underbarrel && ammo.launcher>=0) {
            if(frame.manual) ammo.launcher=frame.launcher_ready ? 1:0;
            else if(infinite_mag || infinite_ammo) ammo.launcher=std::max(ammo.launcher,1);
        }
        // A closed off-hand that braces, holds or works nothing punches.
        static PunchDetector punches;static Strike punch;static uint32_t punch_count=0; // kept across weapon changes
        const auto& fist=tracking.hands[off_i];
        bool off_free=frame.left_shape==HandShape::Relaxed && !frame.magazine_guided && !frame.launcher_support;
        // Time the release here so hidden HUD frames and weapon swaps don't lose the transition.
        static bool was_busy=false;
        static double released=-1;
        if(was_busy && off_free) released=tracking.display_seconds;
        was_busy=!off_free;
        frame.wrist_hud_ready=off_free && (tracking.display_seconds<released || tracking.display_seconds>=released+.2);
        bool free_fist=tracking.active && tracking.focused && fist.squeeze>.65f && off_free;
        if(punches.Update(fist.grip,fist.aim,free_fist,dt,punch)) punch_count++;
        if(MissedStrike miss;punches.Missed(miss) && DebugLog())
            LOGR("VR punch missed: closed fist at %.1f m/s, at best %.0f degrees off its aim",miss.speed,miss.degrees);
        // The held gun strikes while no hand works its action, ammunition, cover or suppressor.
        static GunStrikeDetector gun_strikes;static Strike gun_strike;static uint32_t gun_strike_count=0;
        bool armed=frame.profile.strikes && !frame.stock_held && tracking.active && tracking.focused && !racking && !cover_held &&
            !suppressor_held && !frame.magazine_in_hand && !frame.magazine_guided && !launcher_out.hand && !launcher_out.barrel;
        if(gun_strikes.Update(frame.aim,mirror_vec(frame.profile.rear_palm+frame.profile.strike_from_palm),
                mirror_vec(frame.profile.strike_face),tracking.head,armed,dt,gun_strike)) gun_strike_count++;
        if(MissedStrike miss;gun_strikes.Missed(miss) && DebugLog())
            LOGR("VR gun strike missed: %.1f m/s, at best %.0f degrees off its face",miss.speed,miss.degrees);
        frame.gun_strike=gun_strike;frame.gun_strikes=gun_strike_count;
        frame.punch=punch;frame.punches=punch_count;
        // A free hand closes as far as its grip is squeezed, into a fist; one holding something closes on it.
        float target=frame.left_shape==HandShape::Relaxed ? std::clamp(fist.squeeze,0.f,1.f):1.f;
        if(tracking.active && tracking.focused) frame.hand_closure+=(target-frame.hand_closure)*std::min(1.f,dt*20.f);
        // A breech swings open from the eject until it is loaded. One with an action then follows the
        // hand closing it, and one without swings shut by itself.
        if(frame.profile.breech) {
            bool open=frame.phase==ReloadPhase::Removed || frame.magazine_in_hand ||
                (frame.profile.breech_swing!=0 && frame.phase==ReloadPhase::NeedsRack),action=frame.profile.action;
            if(action && frame.phase==ReloadPhase::NeedsRack) frame.breech_open=1-frame.mechanism_pull;
            else if(action && !open) frame.breech_open=frame.two_handed ? barrel_push:0;
            else frame.breech_open=std::clamp(frame.breech_open+(open ? dt:-dt)/.15f,0.f,1.f);
            // Keep the same palm on the moving barrel through both strokes and the latch.
            if(frame.profile.sliding_barrel && frame.two_handed) {
                frame.support_shift=Vec3{0,0,support_along}+frame.profile.breech_shift*frame.breech_open;
                if(!frame.profile.native_support)
                    frame.left_hand.position=Attach(frame.aim,{{},frame.profile.support_palm+frame.support_shift,true}).position;
            }
        }
        {
            const auto& profile=frame.profile;
            float scale=(frame.two_handed ? shared.two_hand:1.f)*recoil_scale.load(std::memory_order_relaxed);
            float strength=std::min(kick,shared.cap)*scale;
            float turn=profile.kick_turn*strength;
            float yaw_turn=profile.kick_turn*.10f*std::clamp(kick_yaw,-shared.cap,shared.cap)*scale*(frame.two_handed ? .5f:1.f);
            float roll_turn=profile.kick_turn*.12f*std::clamp(kick_roll,-shared.cap,shared.cap)*scale*(frame.two_handed ? .35f:1.f);
            Quat up{std::sin(turn*.5f),0,0,std::cos(turn*.5f)};
            Quat yaw_q{0,std::sin(yaw_turn*.5f),0,std::cos(yaw_turn*.5f)};
            Quat roll_q{0,0,std::sin(roll_turn*.5f),std::cos(roll_turn*.5f)};
            Quat rot=Multiply(Multiply(yaw_q,up),roll_q);
            Vec3 pivot=mirror_vec(profile.registered ? profile.rear_palm:Vec3{});
            frame.kick={rot,pivot-Rotate(rot,pivot)+Vec3{0,0,profile.kick_back*strength},true};
        }
        // A hand that let go of a round on its path (seated, or pulled back out) eases back to the controller over
        // a quarter second from where the path held it, against the gun: in a headset recording it jumped back 38 to
        // 49 degrees and up to 10 cm in one frame as the M203's grenade seated.
        {
            static Pose path_hand;static float easing=0;static uint64_t easing_weapon=0;
            if(easing_weapon!=frame.generation) {easing=0;easing_weapon=frame.generation;}
            if(frame.profile.round_feed && frame.magazine_guided && frame.left_hand.valid) {
                path_hand=Relative(frame.aim,frame.left_hand);easing=1;
            } else if(frame.profile.sliding_barrel && frame.two_handed) easing=0;
            else if(easing>0) {
                easing=std::max(0.f,easing-dt/.25f);
                float weight=easing*easing*(3-2*easing);
                if(frame.left_hand.valid && frame.aim.valid) frame.left_hand=BlendPose(frame.left_hand,Attach(frame.aim,path_hand),weight);
            }
        }
        frame.ammo=ammo;std::lock_guard guard(weapon_lock);published=frame;return frame;
    };
    frame.manual=id && frame.profile.loader!=Loader::Unsupported && ManualReloadEnabled();
    frame.can_fire=frame.phase==ReloadPhase::Ready;
    if(!id || !tracking.active || !tracking.focused || !tracking.hands[dom_i].aim.valid ||
       (frame.profile.registered && !tracking.hands[dom_i].grip.valid)) {
        stock.Cancel();if(slider) slider->Cancel();
        if(frame.profile.registered) {frame.aim.valid=false;frame.two_handed=false;}
        frame.magazine.valid=false;
        gripped=tracking.hands[off_i].squeeze>.65f;pressed=tracking.hands[dom_i].primary;
        eject_start=tracking.display_seconds;eject_sent=pressed;left_tracked=false;
        racking=pump_back=suppressor_held=support_pending=false;mechanics.rail={};frame.mechanism_pull=0;steady_known=right_known=false;
        grenade_held=false;throw_path.Reset();
        launcher.held=false;launcher.socket={};launcher.rail={};
        if(cover_held) {cover_held=false;cover=cover>frame.profile.cover.spring ? 1.f:0.f;} // let go, it springs up or drops shut
        return finish();
    }
    // The off-hand is drawn round the controller's handle, its curled fingers' centre on the grip point
    // (WristFromGrip), and everything it holds or reaches is placed and measured from where that puts its wrist.
    // In left-handed mode, `left` is the real right off-hand mirrored across the gun's bore plane so every
    // gun-space interaction and fitted grasp evaluates identically to right-handed mode.
    const auto& right=tracking.hands[dom_i];
    const auto& real_off=tracking.hands[off_i];
    frame.aim=right.aim;
    if(right.grip.valid) frame.aim.position=right.grip.position;
    const auto& pistol=frame.profile.pistol_grasp;
    bool articulated=pistol.enabled && frame.manual;
    const auto& spas=frame.profile.spas_grasp;
    bool spas_hand=spas.enabled && frame.manual;
    if(frame.profile.registered || frame.profile.grip_known) frame.aim=GunFromGrip(mirror_vec(frame.profile.grip_point),right.grip,right.aim);
    Pose real_off_wrist=spas.enabled ? real_off.grip:Detach(real_off.grip,{{},mirror_vec(kGripFromWrist),true});
    auto left=real_off;
    left.grip=mirror_pose(real_off.grip);
    if(!spas.enabled) left.grip=WristFromGrip(left.grip);
    Vec3 rail_hand=frame.profile.bolt_action ? SniperActionPoint(SniperGrasp{},left.grip):left.grip.position;
    const auto& p90=frame.profile.p90_grasp;
    if(!p90.enabled || (frame.phase!=ReloadPhase::FreshMagazine && frame.phase!=ReloadPhase::Seating)) {
        p90_grasp={};p90_extraction_peak=-1;
    }
    Pose attachment=p90_grasp.valid ? p90_grasp:frame.profile.item_from_hand;
    frame.magazine_guided=false;
    // Interaction reads the controller itself; the arm's reach limit only shapes what is drawn.
    auto update_left_poses=[&] {
        Pose h=articulated ? PistolMagazine(pistol,left.grip):spas_hand ? SpasShell(spas,SpasWristFromGrip(spas,left.grip)):
            Attach(left.grip,attachment);
        frame.held=h;
        if(left.grip.valid) {
            frame.left_hand=articulated ? reached_left(left.grip,pistol.arm_reach):
                spas.enabled ? reached_left(SpasWristFromGrip(spas,left.grip)):left.grip;
            frame.magazine=articulated ? PistolMagazine(pistol,frame.left_hand):
                spas_hand ? SpasShell(spas,frame.left_hand):
                frame.profile.socketed ? Attach(frame.left_hand,attachment):left.grip;
            magazine_virtual=true;
            // A P90 magazine taken from the gun moves with the hand as it was taken, and the hand is drawn on it in its
            // grasp.
            if(p90.enabled && p90_grasp.valid) frame.left_hand=Detach(frame.magazine,p90.magazine_from_hand);
        }
        return h;
    };
    Pose held=update_left_poses();
    // Reacquiring a held controller is not a new grip/release gesture.
    bool suppress_edges=!left_tracked || !left.grip.valid;left_tracked=left.grip.valid;
    bool grip=left.squeeze>(gripped ? .35f:.65f),grab=grip && !gripped && !suppress_edges,
        release=!grip && gripped && !suppress_edges;
    if(right.primary && !pressed) {
        eject_start=tracking.display_seconds;eject_sent=false;
        // A press with the hammer down cocks it at once; held on as for an eject, it also swings the cylinder out,
        // so an emptied revolver opens with one hold.
        if(hammer_down && frame.phase==ReloadPhase::Ready) {hammer_down=false;haptic_dom(.2f,.02f);}
    }
    if(!right.primary) eject_sent=false;
    bool eject=right.primary && !eject_sent && tracking.display_seconds-eject_start>=.35;
    if(eject) eject_sent=true;
    // A revolver's cylinder also swings out on a flick of the gun to the left, and in on a flick to the right,
    // loaded or not. A flick starts from a hand that has rolled slower than 3 radians a second for 0.15 s, its top
    // rolling faster than that and passing 6 radians a second within 0.08 s, and counts once it has rolled 30 degrees
    // one way with two updates or more above 6. The whole roll counts, not only its fastest part: a hand speeds up
    // and slows down, and its fast middle alone was short of 40 degrees; at 40, flicks of 33 to 39 failed in the headset,
    // while handling rolled 27 or less. The hand rolling back after a flick,
    // ordinary handling, a slow wind-up and a controller that jumps in one update (a tracking glitch) are not
    // flicks, and none counts for half a second after one. Each fast roll is logged, counted or not.
    bool close=false;
    if(right_known && dt>0 && frame.profile.breech_swing!=0 &&
       (frame.phase==ReloadPhase::Ready || frame.phase==ReloadPhase::Removed || frame.phase==ReloadPhase::NeedsRack)) {
        auto turn=Multiply(right.aim.rotation,Conjugate(last_right));
        if(turn.w<0) turn={-turn.x,-turn.y,-turn.z,-turn.w};
        Vec3 axis{turn.x,turn.y,turn.z};float angle=2*std::atan2(axis.Length(),turn.w);
        float roll=axis.Length()>1e-6f ? Dot(axis*(1/axis.Length()),Rotate(right.aim.rotation,{0,0,1}))*angle/dt:0;
        if(lh) roll=-roll; // mirrored cylinder opens to the right and closes to the left
        flick_wait=std::max(0.f,flick_wait-dt);
        bool moving=std::fabs(roll)>3.f,fast=std::fabs(roll)>6.f;
        int side=roll>0 ? 0:1; // 0 to the left, 1 to the right
        auto end=[&](const char* why) {
            if(flick_peak>6.f && DebugLog()) LOGR("VR flick %s: %.0f degrees %s, %d fast updates, %.2f s, peak %.1f rad/s; hand moved %.1f cm "
                "(%.1f cm from its start), muzzle turned %.0f degrees",why,
                std::fabs(flick_roll)*57.3f,flick_roll>0 ? "left":"right",flick_steps,flick_span,flick_peak,flick_path*100,
                (right.grip.position-flick_from).Length()*100,
                std::acos(std::clamp(Dot(flick_aim,Rotate(right.aim.rotation,{0,0,-1})),-1.f,1.f))*57.3f);
            flick_age=flick_roll=flick_peak=flick_pause=flick_span=0;flick_steps=0;
        };
        // A roll is judged once it has stopped or turned. A flick is over in a moment and either swings the gun, its
        // muzzle turning 60 degrees or more and further than the gun rolls, or snaps the wrist, peaking at 22 rad/s or
        // more; turning the gun over to look at it goes on longer, or turns it in place more slowly (looks in the
        // headset peaked at 18 rad/s at most). Only a flick that does something counts: to the left a shut cylinder,
        // to the right an open one. One the other way, often the wind-up, neither counts nor holds off the next.
        auto judge=[&] {
            bool opens=flick_roll>0,wanted=opens==(frame.phase==ReloadPhase::Ready);
            float swung=std::acos(std::clamp(Dot(flick_aim,Rotate(right.aim.rotation,{0,0,-1})),-1.f,1.f));
            if(flick_steps<2 || std::fabs(flick_roll)<.52f) {
                flick_short[flick_roll>0 ? 0:1]={flick_roll,flick_span,flick_peak,flick_path,0,flick_steps,flick_from,flick_aim};
                end("not counted");
            }
            else if(flick_span>.2f) end("not counted, too long for a flick");
            else if((swung<1.05f || swung<std::fabs(flick_roll)) && flick_peak<22.f) end("not counted, the gun turned in place");
            else if(!wanted) {end("not counted, nothing to do that way");flick_noted=true;}
            else {(opens ? eject:close)=true;end("counted");flick_wait=.5f;}
        };
        // A flick goes on through a pause of up to 0.06 s, as a hand's roll to the right often has one halfway.
        if(flick_age>0) {flick_path+=(right.grip.position-flick_last).Length();flick_last=right.grip.position;}
        if(flick_age>0 && moving && (roll>0)==(flick_roll>0)) {
            flick_age+=dt;flick_roll+=roll*dt;flick_steps+=fast;flick_pause=0;flick_span=flick_age;
        }
        else if(flick_age>0 && !moving && (flick_pause+=dt)<=.06f) {flick_age+=dt;flick_roll+=roll*dt;}
        else if(flick_age>0) judge();
        // A flick starts from a hand that hasn't rolled its way for a moment, or has rolled the other way since, so a
        // wind-up doesn't stop it: it starts as the roll turns.
        // A roll that resumes within 0.1 s of stopping short, often split by a moment's counter-roll as the gun
        // swings, carries on from where it stopped.
        for(auto& stopped:flick_short) stopped.age+=dt;
        if(flick_age==0 && moving && flick_short[side].age<=.1f && flick_wait<=0) {
            const auto& stopped=flick_short[side];
            flick_age=flick_span=stopped.span+dt;flick_roll=stopped.roll+roll*dt;flick_steps=stopped.steps+fast;
            flick_peak=stopped.peak;flick_path=stopped.path;flick_from=stopped.from;flick_aim=stopped.aim;
            flick_last=right.grip.position;flick_short[side]={};
        }
        if(flick_age==0 && moving) {
            const char* ignored=nullptr;
            if(flick_still[side]<.15f) ignored="the hand was already rolling that way";
            else if(flick_wait>0) ignored="within half a second of the last";
            else {
                flick_age=flick_span=dt;flick_roll=roll*dt;flick_steps=fast;
                flick_from=flick_last=right.grip.position;flick_aim=Rotate(last_right,{0,0,-1});flick_path=0; // from before it moved
            }
            if(ignored && fast && !flick_noted) {if(DebugLog()) LOGR("VR flick ignored %s: %s",side ? "right":"left",ignored);flick_noted=true;}
        }
        if(!moving) flick_noted=false;
        flick_peak=flick_age>0 ? std::max(flick_peak,std::fabs(roll)):0;
        if(flick_age>.08f && flick_steps==0) end("not counted, wound up slowly");
        flick_still[side]=moving ? 0:flick_still[side]+dt;
        flick_still[1-side]=moving ? std::max(flick_still[1-side]+dt,.15f):flick_still[1-side]+dt;
    } else flick_short[0]=flick_short[1]={},flick_age=flick_roll=flick_peak=flick_pause=flick_span=0,flick_steps=0,flick_still[0]=flick_still[1]=0;
    last_right=right.aim.rotation;right_known=true;
    // A barrel that slides open (BG1_GRL) is opened by hand, not by the button, which only releases its lock.
    if(frame.profile.sliding_barrel) eject=false;
    pressed=right.primary;gripped=grip;
    // Socketed pumps are cycled by hand after every shot unless BLACK_VR_MANUAL_PUMP=0;
    // unsocketed tubes only when it is 1.
    static const int pump_override=[] {
        const char* s=std::getenv("BLACK_VR_MANUAL_PUMP");
        return s ? (std::string(s)=="1" ? 1:0):-1;
    }();
    bool manual_pump=pump_override>=0 ? pump_override==1:frame.profile.pump;
    frame.manual_pump=manual_pump;
    bool pump=frame.profile.loader==Loader::Tube && manual_pump && !frame.profile.socketed; // unsocketed tubes
    if(manual_pump && frame.profile.loader==Loader::Tube && frame.manual && fired && ammo.loaded>0 && frame.phase==ReloadPhase::Ready) {
        frame.phase=ReloadPhase::NeedsRack;racking=pump_back=false;mechanics.rail={}; // the stroke starts where the hand is
        spent=true;
    }
    if(frame.profile.breech_swing!=0 && frame.manual && fired && frame.phase==ReloadPhase::Ready) hammer_down=true;
    if(frame.profile.bolt_action && frame.manual && fired && frame.phase==ReloadPhase::Ready) {
        frame.phase=ReloadPhase::NeedsRack;racking=false;mechanics.rail={};spent=true;
    }
    bool supported=frame.two_handed;
    // Remember a fresh attempt made during placement, but never carry a closed
    // grip from the previous weapon or from another interaction into a hold.
    if(grab && frame.profile.support && !frame.profile.support_ready && !frame.profile.pistol_grasp.enabled) {
        support_pending=true;
        if(frame.profile.registered) grab=false; // a provisional placement cannot classify the attempt either
    }
    if(support_pending && frame.profile.support_ready && grip && left.grip.valid) {
        grab=true;support_pending=false; // replay once against the settled support, magazine and action
    }
    // Whether a fresh grip could take each part: a seated magazine out where it comes out by hand (not under a shut
    // cover), a rifle's slide by its charging handle, the fore-end as the hold below allows.
    auto magazine_free=[&] {
        const auto& profile=frame.profile;
        bool seated=frame.phase==ReloadPhase::Ready || (profile.bolt_action && frame.phase==ReloadPhase::NeedsRack);
        return profile.magazine_by_hand && profile.socketed && seated && !(profile.cover.enabled && cover<.5f);
    };
    auto handle_free=[&] {
        const auto& profile=frame.profile;
        return profile.root_known && !profile.pistol && left.grip.valid && profile.socketed && profile.action && !profile.pump &&
            !profile.breech && profile.rack_knob_known;
    };
    auto fore_end_free=[&] {
        const auto& profile=frame.profile;
        bool phase=frame.phase==ReloadPhase::Ready || ((profile.pump || profile.bolt_action) && frame.phase==ReloadPhase::NeedsRack);
        return profile.support && profile.support_ready && phase && !(profile.underbarrel && frame.manual && launcher.opened);
    };
    // A point or box measured in a rifle's model, in the gun's frame: drawn across the bore with a mirrored part.
    auto in_gun=[&](Vec3 at) {
        const auto& profile=frame.profile;at=profile.root_at+at;
        if(profile.mirrored_part>=0) at.x=2*profile.muzzle.x-at.x;
        return at;
    };
    auto box_distance=[&](Vec3 at,Vec3 min,Vec3 max) {
        Vec3 a=in_gun(min),b=in_gun(max),low{std::min(a.x,b.x),a.y,a.z},high{std::max(a.x,b.x),b.y,b.z};
        return Vec3{std::max({low.x-at.x,at.x-high.x,0.f}),std::max({low.y-at.y,at.y-high.y,0.f}),
            std::max({low.z-at.z,at.z-high.z,0.f})}.Length();
    };
    // Which part of a rifle with a measured fore-end a fresh grip takes: the one nearest the open hand's fingers (the
    // centre of their last knuckles, where the hand closes on what it takes, kOpenFingersFromWrist), within its reach.
    // The fore-end and the magazine are measured to their bodies, within 3 cm (half the open hand's span across its
    // knuckles); the handle to its knob, within rack_knob_capture and less 2 cm (unless cradling the fore-end palm-up,
    // where a fore-end touch wins cleanly; conversely palm-down over the handle beats the fore-end unconditionally).
    enum class Part {None,Handle,ForeEnd,Magazine};
    struct FingersReach {Part part=Part::None;float handle=1e9f,fore_end=1e9f,magazine=1e9f;};
    auto fingers_part=[&] {
        const auto& profile=frame.profile;FingersReach reach;
        if(!profile.fore_end_known || !profile.root_known || !left.grip.valid) return reach;
        Vec3 fingers=Rotate(Conjugate(frame.aim.rotation),
            left.grip.position+Rotate(left.grip.rotation,kOpenFingersFromWrist)-frame.aim.position);
        Vec3 palm_normal=Rotate(Conjugate(frame.aim.rotation),Rotate(left.grip.rotation,Vec3{1,0,0}));
        if(handle_free()) reach.handle=(fingers-in_gun(profile.rack_knob)).Length();
        if(fore_end_free()) reach.fore_end=box_distance(fingers,profile.fore_end_min,profile.fore_end_max);
        if(profile.magazine_body_known && magazine_free())
            reach.magazine=box_distance(fingers,profile.magazine_body_min,profile.magazine_body_max);
        float nearest=1e9f;
        bool palm_up=palm_normal.y>.35f;
        if(reach.handle<profile.rack_knob_capture) {nearest=reach.handle-(palm_up ? 0.f:.02f);reach.part=Part::Handle;}
        if(reach.fore_end<.03f && (reach.fore_end<nearest || palm_up) && !(reach.part==Part::Handle && palm_normal.y<0)) {
            nearest=reach.fore_end;reach.part=Part::ForeEnd;
        }
        if(reach.magazine<.03f && reach.magazine<nearest &&
           (reach.part!=Part::Handle || reach.magazine<reach.handle-.02f)) {
            nearest=reach.magazine;reach.part=Part::Magazine;
        }
        return reach;
    };
    // How far the held ammunition is from a ready gun's seated magazine, which a hand there can take out
    // where the gun's magazine comes out by hand.
    auto magazine_reach=[&] {
        const auto& profile=frame.profile;
        bool seated=frame.phase==ReloadPhase::Ready || (profile.bolt_action && frame.phase==ReloadPhase::NeedsRack);
        if(!profile.magazine_by_hand || !profile.socketed || !seated) return 1e9f;
        if(profile.cover.enabled && cover<.5f) return 1e9f; // under a shut cover the box stays on
        if(profile.magazine_body_known) { // the fingers on a part decide; off them, the carried point does as before
            auto reach=fingers_part();
            if(reach.part!=Part::None) return reach.part==Part::Magazine ? reach.magazine:1e9f;
        }
        if(p90.enabled) {
            float distance=P90MagazineDistance(p90,SocketPose(profile.feed,frame.aim,1),left.grip);
            return distance<p90.contact_radius ? distance:1e9f;
        }
        if(profile.bolt_action) {
            const SniperGrasp grasp;float distance=SniperMagazineDistance(grasp,SocketPose(profile.feed,frame.aim,1),left.grip);
            return distance<grasp.body_radius ? distance:1e9f;
        }
        auto seat=SocketPose(profile.feed,frame.aim,1);
        float carried=(held.position-seat.position).Length();
        if(profile.magazine_body_known && profile.cover.enabled) return std::min(carried,fingers_part().magazine);
        if(profile.magazine_contact>0) {
            float body=CurvedMagazineDistance(profile,seat,left.grip);
            if(body<profile.magazine_contact) return std::min(carried,body);
        }
        return carried;
    };
    // How far a rifle's charging handle is from where the hand's fingers would hold it, carried by the controller,
    // while within rack_knob_capture. The slide's rail point lies inside the receiver, 4 to 10 cm from the handle, so a
    // hand on the handle measured against it alone lost to the support palm or the magazine.
    auto rack_reach=[&] {
        const auto& profile=frame.profile;
        if(!profile.root_known || !left.grip.valid) return 1e9f;
        if(!profile.socketed || !profile.action || profile.pump || profile.breech) return 1e9f;
        if(profile.slide_body_known) {
            Vec3 fingers=Rotate(Conjugate(frame.aim.rotation),
                left.grip.position+Rotate(left.grip.rotation,kOpenFingersFromWrist)-frame.aim.position);
            float distance=box_distance(fingers,profile.slide_body_min,profile.slide_body_max);
            return distance<profile.slide_body_capture ? distance:1e9f;
        }
        if(profile.pistol || !profile.rack_knob_known) return 1e9f;
        if(profile.fore_end_known) {auto reach=fingers_part();return reach.part==Part::Handle ? reach.handle:1e9f;}
        Vec3 knob=profile.root_at+profile.rack_knob;
        if(profile.mirrored_part>=0) knob.x=2*profile.muzzle.x-knob.x; // drawn across the bore, as the action is
        Vec3 fist=Rotate(Conjugate(frame.aim.rotation),left.grip.position+Rotate(left.grip.rotation,profile.knob_in_fist)-frame.aim.position);
        float distance=(fist-knob).Length();
        return distance<profile.rack_knob_capture ? distance:1e9f;
    };
    // One line for each fresh grab that takes the handle, the fore-end or the magazine, with what decided it, all in the
    // gun's frame: the fingers' distance from the handle, the fore-end and the magazine and which of them they took
    // (fingers_part), the palm's angle from facing up, the hand's from the support palm, the rail point's and the
    // magazine's reach, and where the hand pointed and faced.
    auto grab_report=[&](const char* taken) {
        if(!DebugLog()) return;
        const auto& profile=frame.profile;
        Vec3 palm_normal=Rotate(Conjugate(frame.aim.rotation),Rotate(left.grip.rotation,Vec3{1,0,0}));
        Vec3 fingers=Rotate(Conjugate(frame.aim.rotation),Rotate(left.grip.rotation,Vec3{0,0,-1}));
        float fingers_to_knob=-1;
        if(profile.slide_body_known && profile.root_known) {
            Vec3 fingers_at=Rotate(Conjugate(frame.aim.rotation),
                left.grip.position+Rotate(left.grip.rotation,kOpenFingersFromWrist)-frame.aim.position);
            fingers_to_knob=box_distance(fingers_at,profile.slide_body_min,profile.slide_body_max);
        } else if(profile.rack_knob_known && profile.root_known)
            fingers_to_knob=(Rotate(Conjugate(frame.aim.rotation),left.grip.position+Rotate(left.grip.rotation,profile.knob_in_fist)-
                frame.aim.position)-in_gun(profile.rack_knob)).Length();
        Vec3 local=Rotate(Conjugate(frame.aim.rotation),left.grip.position-right.grip.position),palm=profile.support_palm-profile.grip_point;
        float along=std::clamp(local.z-palm.z,-profile.support_ahead,0.f);
        Vec3 from_support=local-(palm+Vec3{0,0,along});
        float magazine=magazine_reach();auto reach=fingers_part();
        auto cm=[](float distance) {return distance<1e8f ? distance*100:-1.f;};
        static const char* const parts[]={"none","handle","fore-end","magazine"};
        float cap=profile.slide_body_known ? profile.slide_body_capture:profile.rack_knob_capture;
        if(DebugLog()) LOGR("VR grab %s: %s %s; fingers to handle %.1f cm (capture %.1f), to fore-end %.1f cm, to magazine %.1f cm: %s; "
             "palm %.0f deg from up; to support %.1f cm (capture %.1f) at (%.1f, %.1f, %.1f); rail point %.1f cm (grab %.1f); "
             "magazine %.1f cm; fingers (%.2f, %.2f, %.2f), palm (%.2f, %.2f, %.2f)",
             taken,equipped_name.c_str(),PhaseName(frame.phase),cm(fingers_to_knob),cap*100,
             cm(reach.fore_end),cm(reach.magazine),!profile.fore_end_known ? "unmeasured":parts[int(reach.part)],
             std::acos(std::clamp(palm_normal.y,-1.f,1.f))*57.2958f,
             from_support.Length()*100,profile.support_capture*100,from_support.x*100,from_support.y*100,from_support.z*100,
             ReadRail(profile.rail,frame.aim,rail_hand).distance*100,profile.rail.grab_radius*100,
             cm(magazine),fingers.x,fingers.y,fingers.z,palm_normal.x,palm_normal.y,palm_normal.z);
    };
    // How far the fist is from a feed cover's back, where a fresh grip takes hold of it: nearer it than the
    // magazine, and nearer than the bolt by a margin, as the bolt's grasp point lies inside the receiver under it.
    auto cover_reach=[&] {
        const auto& profile=frame.profile;const auto& c=profile.cover;
        if(!c.enabled || !frame.manual || !left.grip.valid) return 1e9f;
        if(c.body_known && profile.root_known) {
            Pose cover_frame=Attach(frame.aim,CoverTurn(c,cover));
            Vec3 fingers=Rotate(Conjugate(cover_frame.rotation),
                left.grip.position+Rotate(left.grip.rotation,kOpenFingersFromWrist)-cover_frame.position);
            float distance=box_distance(fingers,c.body_min,c.body_max);
            return distance<c.body_reach && distance<magazine_reach() && distance<rack_reach() ? distance:1e9f;
        }
        float distance=CoverDistance(c,cover,CoverHandPoint(c,frame.aim,left.grip));
        float bolt=profile.action ? ReadRail(profile.rail,frame.aim,rail_hand).distance:1e9f;
        return distance<c.reach && distance+c.bolt_margin<bolt && distance<magazine_reach() && distance<rack_reach() ?
            distance:1e9f;
    };
    // A hand taking hold nearer a slide or bolt, the magazine or a feed cover than the support palm works that instead.
    auto nearer_action=[&](float to_support) {
        const auto& profile=frame.profile;
        float magazine=magazine_reach(),covered=cover_reach();
        bool bolt_nearer=p90.enabled ? P90BoltPriority(frame.aim,left.grip,profile.support_palm,profile.rail,to_support):
            ReadRail(profile.rail,frame.aim,rail_hand).distance<to_support;
        return (profile.socketed && profile.action && !profile.pump && !profile.breech &&
                (bolt_nearer || rack_reach()<to_support)) ||
            (magazine<.07f && magazine<to_support) || covered<to_support;
    };
    // Take the lower pad before checking chest items. Use the actual grip
    // centre, before the other interactions convert it to a wrist.
    if((spas.enabled || slider) && frame.profile.root_known) {
        Vec3 point=Rotate(Conjugate(frame.aim.rotation),mirror_pose(real_off.grip).position-frame.aim.position)-frame.profile.root_at;
        bool free=!supported && !racking && !grenade_held && !suppressor_held &&
            !launcher.held && !launcher.rail.held && launcher.seating<0 &&
            (frame.phase==ReloadPhase::Ready || frame.phase==ReloadPhase::NeedsRack);
        if(!left.grip.valid) {
            stock.Cancel();if(slider) slider->Cancel();
        } else {
            float travel=frame.profile.stock_travel;
            if(slider) point=point-frame.profile.stock_end;
            if(grab && free && (slider ? slider->Grab(point,travel):stock.Grab(point))) {
                grab=false;support_pending=false;haptic_off(.22f,.025f);
            }
            using Click=SlidingStock::Click;
            auto click=slider ? slider->Step(point,travel,grip,dt):
                stock.Step(point,grip,dt) ? Click::End:Click::None;
            if(click!=Click::None) {
                frame.sounds|=SoundSeat;
                bool middle=click==Click::Middle;
                haptic_off(middle ? .25f:.45f,middle ? .025f:.045f);
                haptic_dom(middle ? .12f:.25f,middle ? .020f:.035f);
            }
        }
    }
    bool holding_stock=stock.held || (slider && slider->held);
    // The suppressor: a fresh grip anywhere along the fitted tube, clear of the support palm and nearer the
    // tube than it or the gun's action or magazine, takes it off along the bore, and one on the chest takes it
    // from there; either is held where the hand took hold. Held, it is captured onto the muzzle's path and
    // fitted when pushed home or let go there; let go anywhere else, it goes back to the chest.
    if(suppressor.available && left.grip.valid) {
        auto socket=SuppressorSocket(frame.profile.muzzle);
        bool launcher_busy=launcher.held || launcher.seating>=0 || launcher.rail.held;
        bool hand_free=!supported && !racking && !launcher_busy && frame.phase!=ReloadPhase::FreshMagazine && frame.phase!=ReloadPhase::Seating;
        if(!suppressor_held && grab && hand_free) {
            Vec3 fist=Attach(left.grip,{{},kSuppressorFist,true}).position,local=Rotate(Conjugate(frame.aim.rotation),fist-frame.aim.position);
            Vec3 real_fist=Attach(real_off_wrist,{{},mirror_vec(kSuppressorFist),true}).position;
            Vec3 wrist=Rotate(Conjugate(frame.aim.rotation),left.grip.position-frame.aim.position);
            float to_tube=SuppressorDistance(frame.profile.muzzle,local);
            float to_support=frame.profile.support ? (wrist-frame.profile.support_palm).Length():1e9f;
            Pose chest=vest.suppressor;
            float to_chest=(real_fist-Attach(chest,{{},{0,0,-kSuppressorLength*.5f},true}).position).Length();
            // The wrist must be more than 4 cm ahead of the support palm: on BG1_SM3 that is 6 cm behind the
            // muzzle, so a hand bracing the gun already reaches the tube's back end; the AK's is 50 cm behind.
            bool clear=!frame.profile.support || frame.profile.support_palm.z-wrist.z>.04f;
            if(suppressor.fitted && clear && to_tube<.06f && to_tube<to_support && !nearer_action(to_tube)) {
                suppressor.remove=true;suppressor_held=suppressor_leaving=true;mechanics.suppressor={true,1,1};
                suppressor_along=std::clamp(frame.profile.muzzle.z-local.z,.02f,kSuppressorLength-.02f);
                // Across the fist, its front end out by whichever side of the hand faces the muzzle's way.
                suppressor_thumb_forward=Dot(Rotate(left.grip.rotation,{0,1,0}),Rotate(frame.aim.rotation,{0,0,-1}))>=0;
                grab=false;haptic_off(.25f,.035f);
            } else if(!suppressor.fitted && tracking.head.valid && to_chest<kChestReach) {
                suppressor_held=true;suppressor_leaving=false;mechanics.suppressor={};
                suppressor_along=SuppressorAlong(chest,real_fist);
                suppressor_thumb_forward=Dot(Rotate(real_off_wrist.rotation,{0,1,0}),Rotate(chest.rotation,{0,0,-1}))>=0;
                grab=false;haptic_off(.25f,.035f);
            }
        }
        Pose item=SuppressorInHand(left.grip,suppressor_along,suppressor.radius,suppressor_thumb_forward);
        if(suppressor_held) {
            auto& state=mechanics.suppressor;
            if(TrackSocket(socket,state,frame.aim,item,dt)) haptic_off(.15f,.02f);
            if(!state.captured || state.depth<.5f) suppressor_leaving=false;
            // Drawn, the hand and the suppressor share the arm's reach, as held ammunition does.
            if(state.captured) {
                SocketKeepHand(socket,state,frame.aim,item);
                frame.suppressor_pose=SocketHeld(socket,state,frame.aim,item);
                frame.left_hand=Detach(frame.suppressor_pose,SuppressorFromHand(suppressor_along,suppressor.radius,suppressor_thumb_forward));
            } else {
                frame.left_hand=reached_left(left.grip);
                frame.suppressor_pose=SuppressorInHand(frame.left_hand,suppressor_along,suppressor.radius,suppressor_thumb_forward);
            }
            bool home=state.captured && state.depth>=socket.commit && !suppressor_leaving;
            if(home || (release && state.captured)) {
                suppressor.fit=true;suppressor_held=false;state={};
                haptic_off(.45f,.045f);haptic_dom(.3f,.045f);
            } else if(release) {suppressor_held=false;state={};haptic_off(.1f,.03f);}
        }
    } else suppressor_held=false;
    // A hand grenade: a fresh grip of the free hand on the chest (GrenadeChestDistance) takes one while
    // any are left. Let go there, slower than 1 m/s, it goes back; let go anywhere else, it is thrown at the fist's fastest recent velocity
    // (ThrowTracker) times kThrowGain. A controller that lost tracking while holding one puts it back.
    {
        bool launcher_busy=launcher.held || launcher.seating>=0 || launcher.rail.held;
        bool hand_free=!supported && !racking && !suppressor_held && !cover_held && !launcher_busy &&
            frame.phase!=ReloadPhase::FreshMagazine && frame.phase!=ReloadPhase::Seating;
        Vec3 fist=Attach(real_off_wrist,{{},mirror_vec(kGrenadeFist),true}).position;
        float to_chest=tracking.head.valid && real_off_wrist.valid ? GrenadeChestDistance(vest.grenade,fist):1e9f;
        // A gun held against the chest is worked instead where the hand is nearer its support palm, magazine or action.
        Vec3 wrist=Rotate(Conjugate(frame.aim.rotation),left.grip.position-frame.aim.position);
        float to_support=frame.profile.support ? (wrist-frame.profile.support_palm).Length():1e9f;
        if(!grenade_held && grab && hand_free && ammo.grenades>0 && to_chest<kChestReach && to_chest<to_support &&
           !nearer_action(to_chest)) {
            grenade_held=true;frame.grenade.taken=true;throw_path.Reset();
            grab=false;haptic_off(.25f,.035f);
        }
        if(grenade_held) {
            if(ammo.grenades<=0) {
                grenade_held=false;throw_path.Reset();
            } else {
                if(real_off_wrist.valid) throw_path.Add(tracking.display_seconds,fist);
                frame.left_hand=reached_left(left.grip);
                if(!grip || !real_off_wrist.valid) {
                    Vec3 velocity=throw_path.Velocity();
                    grenade_held=false;
                    if(suppress_edges || (to_chest<kChestReach && velocity.Length()<1.f)) {frame.grenade.put_back=true;haptic_off(.1f,.03f);}
                    else {frame.grenade.thrown=true;frame.grenade.velocity=velocity*kThrowGain;haptic_off(.15f,.03f);}
                }
            }
        }
    }
    Vec3 relative=Rotate(Conjugate(right.aim.rotation),left.grip.position-frame.aim.position);
    // A small controller's tremor turns a long gun: its turning is filtered (a One Euro filter on the rotation),
    // heavily while the hand is nearly still and hardly at all once it turns deliberately. The shooting palm
    // stays on the controller. With an eye at a scope, whose picture magnifies what tremor is left, both of the
    // cutoff's terms are divided by the magnification, faded in with the eye's place (the last tick's view), so the
    // picture shakes about as much as the bare gun does.
    auto steady=[&] {
        if(!aim_smoothing || !steady_known) {steady_rotation=steady_raw=frame.aim.rotation;steady_speed=0;steady_known=true;}
        else if(dt>0) {
            auto smoothing=[&](float cutoff) {return 1/(1+1/(2*3.14159265f*cutoff*dt));};
            auto q=frame.aim.rotation;const auto& p=steady_rotation;const auto& r=steady_raw;
            // The speed is the controller's own turn since the tick before, not the filter's lag, which reads several
            // times the real speed on a slow turn and more at a higher frame rate. A tick's turn is too small for an
            // acos of the dot product, so it comes from the vector part of the rotation between them.
            auto d=Multiply(Conjugate(r),q);
            float speed=2*std::asin(std::min(1.f,std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z)))/dt;
            steady_raw=q;
            float steadier=1;
            if(frame.profile.scope) {
                auto scope=ReadScope();
                if(scope.valid && scope.field>0) steadier+=(scope.apparent/scope.field-1)*scope.at_eye;
            }
            steady_speed+=(speed-steady_speed)*smoothing(4.f);
            steady_rotation=BlendRotation(p,q,smoothing((2.f+8.f*steady_speed)/steadier));
        }
        frame.aim.rotation=steady_rotation;
        if(frame.profile.registered || frame.profile.grip_known) frame.aim=GunFromGrip(mirror_vec(frame.profile.grip_point),right.grip,frame.aim);
        if(lh) {
            left.grip=mirror_pose(real_off.grip);
            if(!spas.enabled) left.grip=WristFromGrip(left.grip);
            rail_hand=frame.profile.bolt_action ? SniperActionPoint(SniperGrasp{},left.grip):left.grip.position;
            if(grenade_held) frame.left_hand=reached_left(left.grip);
            else if(suppressor_held && !mechanics.suppressor.captured) {
                frame.left_hand=reached_left(left.grip);
                frame.suppressor_pose=SuppressorInHand(frame.left_hand,suppressor_along,suppressor.radius,suppressor_thumb_forward);
            } else if(!suppressor_held) held=update_left_poses();
        }
    };
    if(frame.profile.registered) {
        const auto& profile=frame.profile;
        auto span=real_off.grip.position-right.grip.position; // real span from shooting grip to off-hand grip
        bool phase=frame.phase==ReloadPhase::Ready || ((profile.pump || profile.bolt_action) && frame.phase==ReloadPhase::NeedsRack) ||
            (supported && profile.sliding_barrel && frame.phase==ReloadPhase::Removed);
        bool launcher_open=profile.underbarrel && frame.manual && launcher.opened; // the barrel is taken hold of instead
        bool hold=!holding_stock && profile.support && profile.support_ready && left.grip.valid && grip && phase && !launcher_open;
        // Only a fresh grip takes hold: a hand still closed from pushing ammunition home must open first.
        if(hold && !supported) {
            auto local=Rotate(Conjugate(frame.aim.rotation),left.grip.position-frame.aim.position)-profile.grip_point;
            auto palm=profile.support_palm-profile.grip_point;
            support_along=std::clamp(local.z-palm.z,-profile.support_ahead,0.f);
            float to_support=(local-(palm+Vec3{0,0,support_along})).Length();
            auto reach=fingers_part();
            hold=(grab || support_pending) && ((reach.part==Part::ForeEnd && !(cover_reach()<reach.fore_end)) ||
                (reach.part==Part::None && to_support<profile.support_capture && !nearer_action(to_support)));
            if(hold && grab) grab_report("fore-end");
            support_span=span.Length();
        }
        // The open M203 barrel is also the fore-end. Take hold before steering so the
        // hand aims the gun from the first frame of the closing stroke through the latch.
        if(profile.sliding_barrel && frame.manual && frame.phase==ReloadPhase::NeedsRack) {
            auto& rail=mechanics.rail;
            if(!grip || !left.grip.valid) rail={};
            else if(grab && !rail.held) {
                Vec3 hand=Rotate(Conjugate(frame.aim.rotation),left.grip.position-frame.aim.position);
                float front=profile.support_palm.z-profile.support_ahead-profile.rail.travel;
                Vec3 bore{profile.support_palm.x,profile.support_palm.y,std::clamp(hand.z,front,profile.support_palm.z)};
                if((hand-bore).Length()<profile.support_capture ||
                   ReadRail(profile.rail,frame.aim,rail_hand).distance<profile.rail.grab_radius) {
                    support_along=std::clamp(hand.z-profile.support_palm.z-profile.breech_shift.z,-profile.support_ahead,0.f);
                    rail={true,false,span.Length(),0};
                }
            }
            hold=rail.held;
            // As on opening, turning the gun without changing hand separation moves no part of the barrel.
            if(hold) rail.pull=std::clamp((rail.grab-span.Length())/profile.rail.travel,0.f,1.f);
        }
        if(profile.support_ready) support_pending=false;
        frame.two_handed=hold;
        // A held barrel follows the hand pushing it forward, by how far the hands have moved apart, and
        // opens the breech 80% of the way out. It is locked while loaded, as a pump gun's action is, unless
        // the dominant primary button holds its release.
        float travel=profile.breech_shift.Length(),push=0;
        bool unlocked=ammo.loaded==0 || right.primary;
        if(hold && frame.manual && profile.sliding_barrel && frame.phase==ReloadPhase::Ready && travel>0) {
            // Extension while aiming a loaded launcher isn't an opening stroke. A fully extended
            // arm can draw back after the shot to make room for a forward push.
            float distance=span.Length();
            if(!unlocked || fired) support_span=distance;
            else {
                support_span=std::min(support_span,distance);
                push=std::min(distance-support_span,travel);
            }
        }
        barrel_push=travel>0 ? push/travel:0;
        // So does an underbarrel launcher's, unlocked once its shell is fired (vr/launcher.h), by how far the hands
        // have moved apart since it fired: drift while it was locked doesn't open it.
        if(hold && frame.manual && profile.underbarrel && launched) support_span=span.Length();
        if(hold && frame.manual && profile.underbarrel && launcher.shell!=LauncherShell::Live && !launcher.opened)
            push=std::clamp(span.Length()-support_span,0.f,LauncherTravel(profile.launcher));
        if(hold) frame.support_shift={0,0,support_along-push};
        if(hold && barrel_push>=.8f) eject=true;
        // The hand on the open underbarrel launcher still steers the rifle. The launcher owns that grab and its haptics.
        bool barrel_held=launcher_open && launcher.rail.held && grip && left.grip.valid;
        if(frame.two_handed || barrel_held) {
            bool fresh=frame.two_handed && !supported;
            if(fresh) haptic_off(.2f,.025f);
            // A grip directly under the bore should leave yaw unchanged. The fingers wrap around
            // the fore-end from the side, so only take the height from the posed hand.
            Vec3 support{profile.muzzle.x,profile.support_palm.y+profile.support_grip_height,0};
            auto line=mirror_vec(support-profile.grip_point);
            float length=span.Length(),forward=length*length-line.x*line.x-line.y*line.y;
            if(profile.steer && forward>.0025f) {
                if(fresh) steady_known=false; // seed smoothing at the snapped aim
                auto from=Rotate(right.aim.rotation,Vec3{line.x,line.y,-std::sqrt(forward)}*(1/length));
                // Hands closer along the gun than 5 cm leave no support line; steering fades in by 10 cm.
                float near=std::clamp((forward-.0025f)/(.01f-.0025f),0.f,1.f);near=near*near*(3-2*near);
                auto steered=frame.aim;
                steered.rotation=Multiply(BlendRotation({0,0,0,1},SteerTurn(from,span),near),right.aim.rotation);
                frame.aim=GunFromGrip(mirror_vec(profile.grip_point),right.grip,steered);
            }
        }
        steady();
        if(frame.two_handed) {
            if(spas.enabled) frame.left_hand=SpasPumpHand(spas,frame.aim);
            else if(!profile.native_support) frame.left_hand={SupportRotation(profile,frame.aim.rotation,left.grip.rotation),
                Attach(frame.aim,{{},profile.support_palm+frame.support_shift,true}).position,true};
        }
    } else {
        // An unregistered gun (the authored pistol) aims with the dominant hand alone.
        steady();
        const auto& support=frame.profile.support_palm;
        bool hold=frame.profile.pistol_grasp.enabled && frame.profile.support && left.grip.valid && grip && frame.phase==ReloadPhase::Ready;
        if(hold && !supported) hold=grab && (relative-support).Length()<frame.profile.support_capture && !nearer_action((relative-support).Length());
        frame.two_handed=hold;
        if(hold) {
            if(!supported) haptic_off(.2f,.025f);
            // Drawn at a fixed angle to the gun, its fist turned 45 degrees down under the shooting hand's
            // fingers, whatever the controller's angle: turned with the controller, its fingers went into the frame.
            // Once the rig places the model, in the grasp fitted to it.
            bool fitted=frame.profile.support_fit.valid && frame.profile.root_known;
            frame.left_hand={Multiply(frame.aim.rotation,fitted ? frame.profile.support_fit.rotation:Quat{-.38268343f,0,0,.92387953f}),
                Attach(frame.aim,{{},support,true}).position,true};
        }
    }
    if(frame.profile.underbarrel && frame.manual) {
        const auto& profile=frame.profile;
        LauncherHands hands;
        hands.gun=frame.aim;hands.grip=left.grip;hands.drawn_grip=reached_left(left.grip);
        hands.at_pouch=AtPouch(tracking.head,real_off_wrist); // shells before magazines while the barrel is open
        hands.closed=grip && left.grip.valid;hands.grab=grab && left.grip.valid && tracking.head.valid;
        hands.suppress_edges=suppress_edges;
        hands.free=!holding_stock && !frame.two_handed && !racking && !cover_held && !grenade_held && !suppressor_held &&
            frame.phase!=ReloadPhase::FreshMagazine && frame.phase!=ReloadPhase::Seating;
        float span=(real_off.grip.position-right.grip.position).Length();
        hands.braced=frame.two_handed;hands.apart=span-support_span;
        hands.support_palm=profile.support_palm;hands.support_along=support_along;hands.dt=dt;
        launcher_out=UpdateLauncher(profile.launcher,launcher,hands);
        if(launcher_out.took) grab=false;
        if(launcher_out.let_go) frame.two_handed=false;
        // The M16A2 launcher can be held farther forward than a fresh fore-end grab reaches. Carry the
        // closed grip straight into bracing at the same point, even on the frame the barrel shuts.
        if(launcher_out.rehold && profile.support && profile.support_ready && frame.phase==ReloadPhase::Ready) {
            frame.two_handed=true;
            support_along=launcher_out.barrel_shift;
            support_span=span;
        }
    }
    if(slider && slider->held) {
        Vec3 mount=frame.profile.root_at+frame.profile.stock_end;
        mount.z-=(1-slider->open)*frame.profile.stock_travel;
        frame.left_hand=Attach(frame.aim,SlidingStock::Palm(mount));
    }
    if(stock.held) frame.left_hand=Attach(frame.aim,stock.Palm(frame.profile.root_at));
    if(!left.grip.valid) {
        racking=pump_back=support_pending=false;mechanics.rail={};frame.mechanism_pull=0;
        if(cover_held) {cover_held=false;cover=cover>frame.profile.cover.spring ? 1.f:0.f;}
        return finish();
    }
    if(!frame.manual || ammo.capacity<1 || ammo.capacity>500) return finish();
    // The release-near-the-well path keeps its offsets relative to the right grip.
    if(frame.profile.registered) relative=Rotate(Conjugate(frame.aim.rotation),
        left.grip.position-(frame.profile.socketed ? frame.aim.position:(lh ? MirrorPointInFrame(frame.aim,right.grip.position):right.grip.position)));
    const auto& profile=frame.profile;
    float well=(relative-profile.magazine).Length();
    float slide=(relative-profile.mechanism).Length();
    bool sniper_pending=profile.bolt_action && frame.phase==ReloadPhase::NeedsRack;
    // A feed cover: a fresh grip on its back takes hold of it, and it turns about its hinge with the fist, the
    // hand drawn carried with it. Let go past 30% of its swing, it springs up and stays; short of that, it drops
    // shut. Pushed down within 8% of shut once it has been up, it latches and the hand comes off it.
    if(profile.cover.enabled) {
        const auto& c=profile.cover;
        Vec3 point=CoverHandPoint(c,frame.aim,left.grip);
        bool hand_free=!frame.two_handed && !racking && !suppressor_held && !grenade_held &&
            frame.phase!=ReloadPhase::FreshMagazine && frame.phase!=ReloadPhase::Seating;
        if(!cover_held && grab && hand_free && cover_reach()<1e9f) {
            grab_report("cover");
            cover_held=true;cover_lifted=cover>c.spring;cover_grab=CoverAngle(c,point)-cover*c.swing;
            if(profile.cover_fit.valid && profile.root_known) {
                Pose cover_frame=Attach(frame.aim,CoverTurn(c,cover));
                Vec3 fingers=Rotate(Conjugate(cover_frame.rotation),
                    left.grip.position+Rotate(left.grip.rotation,kOpenFingersFromWrist)-cover_frame.position);
                float along=std::clamp(fingers.z-profile.root_at.z,c.z_min,c.z_max)-c.fit_z;
                cover_hand={profile.cover_fit.rotation,profile.root_at+profile.cover_fit.palm+Vec3{0,0,along},true};
            } else cover_hand=Relative(Attach(frame.aim,CoverTurn(c,cover)),left.grip);
            grab=false;haptic_off(.2f,.025f);
        }
        if(cover_held && !grip) {
            cover_held=false;
            if(cover>c.spring) cover=1;
            else {
                if(cover_lifted || cover>c.latch) {frame.sounds|=SoundClose;haptic_off(.3f,.035f);}
                cover=0;
            }
        } else if(cover_held) {
            float was=cover;
            cover=std::clamp((CoverAngle(c,point)-cover_grab)/c.swing,0.f,1.f);
            if(cover>c.spring && was<=c.spring) {cover_lifted=true;haptic_off(.15f,.02f);}
            if(cover_lifted && cover<c.latch) {
                cover=0;cover_held=false;frame.sounds|=SoundClose;haptic_off(.4f,.04f);haptic_dom(.3f,.04f);
            }
        }
        if(cover_held) frame.left_hand=Attach(Attach(frame.aim,CoverTurn(c,cover)),cover_hand);
    }
    if((frame.phase==ReloadPhase::Ready || sniper_pending) && (profile.loader==Loader::Magazine || profile.breech) && eject) {
        if(ammo.reserve+ammo.loaded<=65535) {
            empty_reload=ammo.loaded==0 || profile.breech || (profile.bolt_action && spent); // a spent case still needs the bolt
            // An opened cylinder keeps its speedloader, and an opened launcher its fired grenade's case, until tipped out.
            frame.spent_in=profile.breech_swing!=0 || (profile.sliding_barrel && ammo.loaded==0);
            cylinder_rounds=profile.breech_swing!=0 ? ammo.loaded:0;
            ammo.reserve+=ammo.loaded;ammo.loaded=0; // retained rounds return to the pouch, once
            if(profile.cover.enabled) {cover=1;cover_held=false;} // the box comes off from under the cover, which A opens
            frame.phase=ReloadPhase::Removed;frame.sounds|=SoundUnload;mechanics.rail={};racking=false;frame.mechanism_pull=0;
            if(profile.loader==Loader::Magazine && !profile.breech && profile.socketed) {
                // Out of the well along its path, with a slight tumble.
                drop={0,mirror_pose(SocketPose(profile.feed,frame.aim,1)),
                    mirror_dir(Rotate(frame.aim.rotation,SocketAxis(profile.feed)*-.6f)),
                    Rotate(frame.aim.rotation,{2.5f,0,lh ? -1.f:1.f})};
                drop.pose.valid=true; // a rig-measured seat carries positions only
            }
            haptic_off(.35f,.04f);haptic_dom(.25f,.04f);
        }
    }
    // An open cylinder is flicked shut, loaded or not. Shut with its old speedloader still in, it keeps the rounds it
    // had; emptied, it has none.
    if(close && (frame.phase==ReloadPhase::Removed || (frame.phase==ReloadPhase::NeedsRack && profile.breech_swing!=0))) {
        if(frame.phase==ReloadPhase::Removed && frame.spent_in) {
            int back=std::min(cylinder_rounds,ammo.reserve);ammo.loaded+=back;ammo.reserve-=back;
        }
        cylinder_rounds=0;
        frame.phase=ReloadPhase::Ready;frame.sounds|=SoundClose;
        haptic_off(.25f,.035f);haptic_dom(.35f,.04f);
    }
    // A fresh grip on the seated magazine, nearer it than the slide or bolt, takes it out along its well
    // with its rounds: the gun is empty until a magazine is pushed home.
    bool launcher_busy=launcher.held || launcher.seating>=0 || launcher.rail.held || launcher_out.took;
    if((frame.phase==ReloadPhase::Ready || sniper_pending) && grab && !launcher_busy && !frame.two_handed && magazine_reach()<.07f &&
       (!(profile.socketed && profile.action) || fingers_part().part==Part::Magazine ||
        magazine_reach()<ReadRail(profile.rail,frame.aim,rail_hand).distance) &&
       magazine_reach()<rack_reach()) {
        grab_report("magazine");
        held_rounds=ammo.loaded;empty_reload=ammo.loaded==0 || (profile.bolt_action && spent);ammo.loaded=0;
        frame.phase=ReloadPhase::FreshMagazine;mechanics.socket={true,1,1};leaving=true;
        if(p90.enabled) {
            auto seat=SocketPose(profile.feed,frame.aim,1);
            p90_grasp=P90MagazineGrasp(left.grip,seat);attachment=p90_grasp;
            held=seat;frame.held=held;frame.magazine=seat;magazine_virtual=true;frame.left_hand=Detach(seat,p90.magazine_from_hand);
            p90_extraction_peak=0;mechanics.socket={};mechanics.rail={};racking=false;frame.mechanism_pull=0;
        }
        frame.sounds|=SoundUnload;haptic_off(.25f,.035f);
    }
    bool at_pouch=AtPouch(tracking.head,real_off_wrist);
    bool can_take=(frame.phase==ReloadPhase::Removed && !frame.spent_in) ||
        ((frame.phase==ReloadPhase::Ready || (profile.socketed && frame.phase==ReloadPhase::NeedsRack && !racking)) &&
         profile.loader!=Loader::Magazine && !profile.breech && ammo.loaded<ammo.capacity);
    if(can_take && grab && !launcher_busy && at_pouch && ammo.reserve>0) {
        if(profile.loader!=Loader::Magazine) empty_reload=ammo.loaded==0 || frame.phase==ReloadPhase::NeedsRack;
        frame.phase=ReloadPhase::FreshMagazine;mechanics.socket={};
        haptic_off(.25f,.035f);
    }
    // Held ammunition and the hand carrying it stay one rigid grasp.
    auto hand_for=[&](const Pose& item) {
        return articulated ? PistolHand(pistol,item):spas_hand ? SpasHand(spas,item):
            Detach(item,p90.enabled ? p90.magazine_from_hand:attachment);
    };
    bool action=profile.socketed && profile.action;
    // A loaded cylinder stays open until it is flicked shut.
    auto loaded_phase=[&] {
        return (empty_reload && (action || !profile.socketed)) || profile.breech_swing!=0 ? ReloadPhase::NeedsRack:ReloadPhase::Ready;
    };
    bool p90_extracting=p90.enabled && p90_grasp.valid && p90_extraction_peak>=0;
    if(p90_extracting && frame.phase==ReloadPhase::FreshMagazine) {
        auto seat=SocketPose(profile.feed,frame.aim,1);
        float distance=(held.position-seat.position).Length();
        auto reading=ReadSocket(profile.feed,frame.aim,held);
        p90_extraction_peak=std::max(p90_extraction_peak,distance);
        if(p90_extraction_peak>=p90.extraction_clearance && distance<p90_extraction_peak-p90.return_travel) {
            p90_extracting=false;p90_extraction_peak=-1;leaving=false;
        } else if(release && p90_extraction_peak<p90.extraction_clearance && distance<.03f &&
                  reading.alignment>profile.feed.capture_cos && reading.key>profile.feed.key_cos) {
            // Opening a hand that has not lifted the magazine leaves it seated.
            ammo.loaded=held_rounds;held_rounds=-1;frame.phase=ReloadPhase::Ready;
            mechanics.socket={};leaving=false;frame.sounds|=SoundSeat;
        }
    }
    if(profile.socketed && frame.phase==ReloadPhase::FreshMagazine && !p90_extracting) {
        if(TrackSocket(profile.feed,mechanics.socket,frame.aim,held,dt)) haptic_off(.15f,.02f);
        if(!mechanics.socket.captured || mechanics.socket.depth<.5f) leaving=false;
        if(mechanics.socket.captured) {
            frame.magazine_guided=true;
            if(profile.round_feed) SocketKeepHand(profile.feed,mechanics.socket,frame.aim,frame.magazine);
            frame.magazine=SocketHeld(profile.feed,mechanics.socket,frame.aim,frame.magazine);magazine_virtual=true;
            frame.left_hand=hand_for(frame.magazine);
            // Pushing the ammunition home loads it; the grip may stay closed.
            if(mechanics.socket.depth>=profile.feed.commit && !leaving) {frame.phase=ReloadPhase::Seating;frame.seating=1;frame.sounds|=SoundLoad;}
        }
    }
    if(frame.phase==ReloadPhase::FreshMagazine && (release || (suppress_edges && !grip))) {
        // Opening the grip on captured ammunition seats it from wherever it is on the path.
        if((profile.socketed ? !mechanics.socket.captured:well>=.13f) || suppress_edges) {
            // Dropped ammunition was never deducted from reserve; a magazine taken out of the gun puts its
            // rounds back in the pouch, as the eject control does, and falls from the hand.
            frame.phase=profile.loader==Loader::Magazine || profile.breech ? ReloadPhase::Removed:
                action && empty_reload ? ReloadPhase::NeedsRack:ReloadPhase::Ready;
            if(held_rounds>=0) ammo.reserve+=held_rounds;
            if(held_rounds>=0 && !suppress_edges) {drop={0,mirror_pose(frame.magazine),{},Rotate(frame.aim.rotation,{2.f,0,lh ? -1.f:1.f})};drop.pose.valid=true;}
            held_rounds=-1;leaving=false;
            mechanics.socket={};haptic_off(.1f,.03f);
        } else if(profile.socketed) {
            frame.phase=ReloadPhase::Seating;frame.seating=0;frame.sounds|=SoundLoad;
        } else {
            int count=std::min(ammo.reserve,profile.loader==Loader::Magazine ? ammo.capacity-ammo.loaded : 1);
            ammo.loaded+=count;ammo.reserve-=count;
            frame.phase=loaded_phase();frame.sounds|=SoundSeat;
            haptic_off(.45f,.045f);haptic_dom(.3f,.045f);
        }
    }
    if(frame.phase==ReloadPhase::Seating) {
        // Follow the moving gun during seating. Commit ammunition only at the end,
        // and advance with active frame time so pause/tracking loss cannot skip it.
        frame.seating=std::min(1.f,frame.seating+dt/profile.seating_seconds);
        float depth=mechanics.socket.depth+(1-mechanics.socket.depth)*frame.seating;
        frame.magazine=SocketPose(profile.feed,frame.aim,depth,mechanics.socket.roll,mechanics.socket.tilt);magazine_virtual=true;
        frame.left_hand=hand_for(frame.magazine);
        frame.magazine_guided=true;
        if(frame.seating>=1) {
            int room=ammo.capacity-ammo.loaded;
            int count=std::min(ammo.reserve,profile.loader==Loader::Magazine ? room:std::min(1,room));
            if(held_rounds>=0) {ammo.loaded=held_rounds;held_rounds=-1;} // the magazine taken out goes back with its rounds
            else {ammo.loaded+=count;ammo.reserve-=count;}
            frame.phase=loaded_phase();mechanics.socket={};
            frame.sounds|=SoundSeat|(profile.breech && !action && !profile.breech_swing ? SoundClose:0);
            haptic_off(.45f,.045f);haptic_dom(.3f,.045f);
        }
    }
    // A ready gun's action can be worked too: it throws out the chambered round, and the next feeds.
    bool chambered=frame.phase==ReloadPhase::Ready && action && !profile.breech;
    if((frame.phase==ReloadPhase::NeedsRack || chambered) && action) {
        auto& rail=mechanics.rail;
        if(profile.pump && chambered) {
            // A cocked pump gun's action is locked, as on the real gun, until its release (the right A
            // button, which ejects nothing on a tube gun) is held: then a back stroke of the bracing hand
            // throws out the chambered shell, and the pump needs its forward stroke, as after a shot.
            auto along=ReadRail(profile.rail,frame.aim,rail_hand).along;
            if(!frame.two_handed || !right.primary) rail={};
            else {
                if(!rail.held) rail={true,false,along,0};
                if(along<rail.grab) rail.grab=along;
                rail.pull=std::clamp((along-rail.grab)/profile.rail.travel,0.f,1.f);
                if(rail.pull>=.85f) {
                    frame.shell_out=ammo.loaded>0;
                    if(ammo.loaded>0) ammo.loaded--;
                    frame.phase=ReloadPhase::NeedsRack;pump_back=true;frame.sounds|=SoundCock;
                    haptic_off(.3f,.03f);
                }
            }
            racking=false;frame.mechanism_pull=rail.held ? rail.pull:0.f;
        } else if(profile.pump) {
            // The supporting hand works the pump for as long as it holds the gun, wherever across the
            // fore-end it holds: the stroke is its travel along the barrel from where it took hold, and
            // pulling past either end only stops the pump there. The back stroke latches once a cycle at
            // 85% of the travel, and holding again after letting go at the back finds the pump there.
            auto along=ReadRail(profile.rail,frame.aim,rail_hand).along;
            bool holding=grip && !holding_stock && !grenade_held && !suppressor_held && !launcher_busy &&
                (frame.two_handed || ReadRail(profile.rail,frame.aim,rail_hand).distance<profile.rail.retention_radius);
            if(!rail.held && holding && (frame.two_handed || grab || pump_back)) {
                if(frame.two_handed || ReadRail(profile.rail,frame.aim,rail_hand).distance<profile.rail.grab_radius)
                    rail={true,pump_back,along-(pump_back ? profile.rail.travel:0.f),pump_back ? 1.f:0.f};
            }
            if(rail.held && !holding) rail={};
            if(rail.held) rail.pull=std::clamp((along-rail.grab)/profile.rail.travel,0.f,1.f);
            // The back stroke throws out a fired shell.
            if(rail.held && rail.pull>=.85f && !pump_back) {pump_back=true;frame.sounds|=SoundCock;frame.shell_out=spent;spent=false;}
            racking=rail.held;frame.mechanism_pull=rail.held ? rail.pull:pump_back ? 1.f:0.f;
        } else if(profile.sliding_barrel) {
            // The supporting hand already moved the barrel before steering.
            racking=rail.held;frame.mechanism_pull=rail.pull;
        } else {
            if(!rail.held && grab && !launcher_busy && !frame.two_handed) {
                // A hand at the fitted grasp on the charging handle takes hold of it wherever the rail point is.
                bool by_knob=rack_reach()<1e9f;
                if(by_knob) rail={true,false,ReadRail(profile.rail,frame.aim,rail_hand).along,0};
                else GrabRail(profile.rail,rail,frame.aim,rail_hand);
                if(rail.held) grab_report(by_knob ? "handle by its knob":"handle by its rail point");
            }
            if(rail.held && (!grip || !TrackRail(profile.rail,rail,frame.aim,rail_hand))) rail={};
            racking=rail.held;frame.mechanism_pull=rail.pull;
            // A slide with a fitted rack grasp is drawn in the hand, the palm carried back with it. The hand is drawn
            // where it took hold along the slide: no further back than the fitted grasp, at the slide's rear, nor so far
            // forward that its fingers, 3.5 cm ahead of the palm, pass the slide's front.
            if(racking && profile.rack_fit.valid && profile.root_known) {
                Vec3 palm=profile.root_at+profile.rack_fit.palm;
                float front=Dot(profile.root_at,profile.rail.axis)+profile.rack_front+.035f-Dot(palm,profile.rail.axis);
                float shift=std::clamp(Dot(profile.rail.rest,profile.rail.axis)+rail.grab-Dot(palm,profile.rail.axis),std::min(front,0.f),0.f);
                frame.left_hand={Multiply(frame.aim.rotation,profile.rack_fit.rotation),
                    Attach(frame.aim,{{},palm+profile.rail.axis*(shift+profile.rail.travel*rail.pull),true}).position,true};
            }
        }
        if(racking && articulated && !(profile.rack_fit.valid && profile.root_known)) {
            // Palm down over the slide, with fingers and thumb on opposite sides.
            Pose slide_pose=Attach(frame.aim,{{0,0,-.70710678f,.70710678f},
                profile.rail.rest+profile.rail.axis*(profile.rail.travel*rail.pull),true});
            frame.left_hand=Detach(slide_pose,pistol.magazine_from_hand);
        }
        if(racking && spas_hand) frame.left_hand=SpasPumpHand(spas,frame.aim,rail.pull);
        if(profile.pump ? pump_back && rail.held && rail.pull<.3f : rail.pull>=1) {
            if(chambered && !profile.pump && ammo.loaded>0) {ammo.loaded--;frame.shell_out=true;} // the chambered round is thrown out
            if(profile.bolt_action && spent) {frame.shell_out=true;spent=false;} // eject the fired case, not another live round
            frame.phase=ReloadPhase::Ready;rail={};racking=pump_back=false;frame.mechanism_pull=0;empty_reload=false;
            if(profile.sliding_barrel) support_span=(real_off.grip.position-right.grip.position).Length();
            frame.sounds|=profile.pump ? SoundCockReturn:SoundCock|SoundCockReturn; // a released slide or bolt springs back
            haptic_off(.4f,.04f);haptic_dom(.3f,.04f);
        }
    } else if(frame.phase==ReloadPhase::NeedsRack && profile.breech_swing==0) { // a cylinder is only flicked shut
        if(!racking && (grab || (pump && grip)) && slide<.16f) {racking=true;rack_start=relative;}
        if(racking && grip) frame.mechanism_pull=std::clamp((relative.z-(pump ? profile.mechanism.z:rack_start.z))/.08f,0.f,1.f);
        if(pump && frame.mechanism_pull>=1) pump_back=true;
        bool complete=pump ? pump_back && frame.mechanism_pull<.2f : frame.mechanism_pull>=1;
        if(racking && complete) {
            frame.phase=ReloadPhase::Ready;racking=false;frame.mechanism_pull=0;
            pump_back=false;frame.sounds|=SoundCock;
            haptic_off(.4f,.04f);haptic_dom(.3f,.04f);
        }
        if(release) {racking=pump_back=false;frame.mechanism_pull=0;}
    }
    return finish();
}
} // namespace vr
