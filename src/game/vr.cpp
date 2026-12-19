#include "vr/types.h"
#include "vr/spas_stock.h"
#include "vr/sliding_stock.h"
#include "vr/weapons.h"
#include "vr/reload_hint.h"
#include "vr/rig.h"
#include "vr/sniper.h"
#include "vr/equip.h"
#include "vr/idle.h"
#include "vr/body.h"
#include "vr/self_damage.h"
#include <bit>
#include "vr/recording.h"
#include "vr/game_input.h"
#include "vr/slow_motion.h"
#include "game/vr.h"
#include "game/debug.h"
#include "game/layout.h"
#include "xdk/d3d8.h"
#include "app/app.h"
#include "core/log.h"
#include "common/options.h"
#include "common/menu.h"
#include "kernel/disc.h"
#include "kernel/memory.h"
#include "xdk/hle.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using namespace kernel;
using namespace layout;

namespace game {
static vr::EquippedPose equipped_pose;
static uint32_t equip_wait_weapon=0,equip_wait_frame=0;
static thread_local uint32_t equip_cut_clip=0;
// Set while a level loads; the first animation command after it is the level's own.
static bool level_first_command=false;
constexpr uint32_t kNativeFrame=0x2F4368;

// The native draw/holster request follows inventory streaming and selection.
// Keep those operations, replace drawing with the selector's actual idle clip,
// and apply it without blending from the incoming flat-screen pose.
X86_EXTERN_FUNC(__imp__sub_0017F270);
X86_FUNC(sub_0017F270) {
    uint32_t controller=ctx.ecx,request=ctx.eax,world=R32(kWorld),player=world ? world+kWorldPlayer:0;
    bool own=player && controller && R32(controller)==player && R32(player+0x328)==controller;
    // A level starts by drawing its first gun (command 6, about half a second
    // into immersive play) in native weapon state 0, outside any inventory
    // transition. Any first command consumes the chance, so later scripted
    // draws keep their native animation.
    bool first_after_load=false;
    if(own && R32(request)) {first_after_load=level_first_command;level_first_command=false;}
    if(!own || !vr::ReadTracking().active || !vr::ReadScene().gameplay) {__imp__sub_0017F270(ctx,base);return;}
    uint32_t inventory=player+0x278,weapon=R32(inventory+0x24),command=R32(request);
    if(!weapon) {__imp__sub_0017F270(ctx,base);return;}
    auto action=vr::EquipAnimationFor(command,weapon ? R32(weapon+0xD8):0,R32(inventory+0x38),first_after_load);
    if(action==vr::EquipAnimation::Holster) {
        // Native inventory events normally release this latch at the end of
        // holstering. Assets must still finish loading before the slot changes.
        G<uint8_t>(inventory+0x45)=G<uint8_t>(inventory+0x46)=0;
        G<float>(inventory+0x3C)=0;W32(weapon+0xD8,10);
        equipped_pose={};equip_wait_weapon=0;Return(ctx,1,0);return;
    }
    if(action==vr::EquipAnimation::Draw) {
        uint32_t selector=R32(controller+0x50),clip=R32(controller+0x54);
        if(selector && clip && R32(clip+4)) {
            static const uint32_t name=mem::AllocSystem(16);
            auto saved=ctx;G<uint8_t>(name)=0;
            ctx.ecx=selector;CallGuest(ctx,R32(R32(selector)+4),{name,player,0x27}); // native default idle
            if(G<uint8_t>(name)) {
                ctx.eax=controller;CallGuest(ctx,0x17E130,{name}); // select that clip
                uint32_t previous=equip_cut_clip;equip_cut_clip=clip;
                CallGuest(ctx,0x17B130,{controller}); // install it now, through the normal controller update
                equip_cut_clip=previous;
                bool idle=ReadCString(controller+0x5C,13)==ReadCString(name,13) && !R32(controller+0x98);
                ctx=saved;
                if(idle) {
                    if(R32(weapon+0xD8)==9) W32(weapon+0xD8,0);
                    equipped_pose={weapon,controller,clip,R32(clip+0x10),R32(kNativeFrame)};
                    equip_wait_weapon=weapon;equip_wait_frame=R32(kNativeFrame);
                    Return(ctx,1,0);return;
                }
            } else ctx=saved;
        }
    }
    if(command && equipped_pose.controller==controller) equipped_pose={};
    __imp__sub_0017F270(ctx,base);
}
// A native transition would retain and blend the previous pose. Reject only
// this one transition so the normal play routine falls back to its direct cut.
X86_EXTERN_FUNC(__imp__sub_00097240);
X86_FUNC(sub_00097240) {
    if(equip_cut_clip && R32(ctx.esp+4)==equip_cut_clip) {Return(ctx,0,0);return;}
    __imp__sub_00097240(ctx,base);
}

static float g_zoom=1,g_native_zoom=1;
static vr::SniperZoom sniper_zoom;
void VrSetZoom(uint32_t weapon,float zoom) {
    g_native_zoom=g_zoom=zoom;
    auto gun=vr::ReadWeapon();
    uint32_t data=weapon && gun.id==weapon && gun.profile.scope ? R32(weapon+kWeaponData):0;
    if(data) g_zoom=sniper_zoom.Magnification(G<float>(data+kDataAimZoom),G<float>(data+0xB8));
}

// sub_001BB110 clears weapon+0x102 when aim is released. Restore the chosen
// step before re-entry, so the scope animation and right-stick toggle keep it.
// Other weapons and flat-screen play retain the native transitions.
X86_EXTERN_FUNC(__imp__sub_001BB110);
X86_FUNC(sub_001BB110) {
    auto gun=vr::ReadWeapon();
    uint32_t weapon=ctx.ecx;
    if(vr::ReadTracking().active && weapon && gun.id==weapon && gun.profile.scope) {
        auto& step=G<uint8_t>(weapon+0x102);
        step=sniper_zoom.AimStep(G<uint8_t>(weapon+0x105)!=0,step);
    }
    __imp__sub_001BB110(ctx,base);
}

void VrCameraState() {
    auto head=vr::ReadScene().game_head;
    std::lock_guard<std::recursive_mutex> guard(d3d::Lock());
    d3d::State().vr_game_head={head.rotation.x,head.rotation.y,head.rotation.z,head.rotation.w,
        head.position.x,head.position.y,head.position.z,head.valid ? 1.f:0.f};
}

// The player's eye height above its feet (player+0x2E0): 1.65 m standing, eased to 1.2 m while the game's crouch
// is held (sub_001F08D0). The player's collision capsule is built from it each frame (sub_001BE010), and enemies'
// aim and sight read it. It follows the real head down instead: the game's own value is put back before the game
// eases it, and the view is raised by what was taken off, so the eyes stay on the real head.
constexpr uint32_t kPlayerHeight=0x2E0;
constexpr float kStandingHeight=1.65f,kLowestHeight=.6f;
constexpr uint32_t kWeaponScoped=0x107;  // set while the weapon looks through its scope
static float own_height=0,set_height=-1;
static float VrPlayerHeight(bool own) {
    uint32_t world=R32(kWorld);if(!world) return 0;
    float height=G<float>(world+kWorldPlayer+kPlayerHeight);
    return own && set_height>=0 && height==set_height ? own_height:height;
}
X86_EXTERN_FUNC(__imp__sub_001F08D0);
X86_FUNC(sub_001F08D0) {
    uint32_t player=R32(kWorld)+kWorldPlayer;
    if(ctx.ecx==player) {
        if(set_height>=0 && G<float>(player+kPlayerHeight)==set_height) G<float>(player+kPlayerHeight)=own_height;
        set_height=-1;
    }
    __imp__sub_001F08D0(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001BE010);
X86_FUNC(sub_001BE010) {
    uint32_t player=R32(kWorld)+kWorldPlayer;
    if(ctx.esi==player) {
        float& height=G<float>(player+kPlayerHeight);
        if(set_height<0 || height!=set_height) own_height=height;
        auto scene=vr::ReadScene();
        float wanted=own_height;
        if(scene.gameplay && scene.game_head.valid) wanted=std::clamp(kStandingHeight-scene.crouch,kLowestHeight,own_height);
        height=set_height=wanted;
        vr::SetCrouchView(own_height-wanted);VrCameraState();
    }
    __imp__sub_001BE010(ctx,base);
}

static vr::Matrix ReadMatrix(uint32_t at) {
    vr::Matrix m;
    std::memcpy(m.m.data(),HostPtr(at),64);
    // Game vector W lanes also carry unrelated flags; these are affine transforms.
    m.m[3]=m.m[7]=m.m[11]=0;m.m[15]=1;return m;
}
static bool VrPose(uint32_t player,vr::Pose pose,vr::Matrix& world) {
    auto scene=vr::ReadScene();auto tracking=vr::ReadGameTracking();
    uint32_t actual=R32(kWorld)+kWorldPlayer;
    if(!scene.gameplay || player!=actual || !tracking.active || !tracking.focused || !scene.game_head.valid || !pose.valid) return false;
    pose.position=vr::Rotate(vr::Conjugate(scene.game_head.rotation),pose.position-scene.game_head.position);
    pose.rotation=vr::Multiply(vr::Conjugate(scene.game_head.rotation),pose.rotation);
    // The player's local X points left. Its view matrix flips X before projection.
    pose.position.x=-pose.position.x;pose.position.z=-pose.position.z;
    pose.rotation={-pose.rotation.x,pose.rotation.y,-pose.rotation.z,pose.rotation.w};
    world=vr::Product(vr::Rigid(pose),ReadMatrix(player+0xD0));return true;
}
bool VrMuzzle(uint32_t player,vr::Matrix& world,bool drawn) {
    auto gun=vr::ReadWeapon();if(!gun.id || !gun.aim.valid) return false;
    auto pose=drawn ? vr::DrawnAim(gun):gun.aim;pose.position=pose.position+vr::Rotate(pose.rotation,gun.profile.muzzle);
    return VrPose(player,pose,world);
}
// The gun mesh is drawn with its muzzle locator moved onto the tracked muzzle (sub_001D25D0), so the
// locator's native world matrix (locator+0x40: the locator, the first-person root at player+0x420,
// then the player) and the tracked muzzle give the one rigid move that carries anything the game
// places on the native first-person gun (the muzzle flash, smoke, tracers) onto the drawn gun.
bool VrOntoGun(uint32_t player,uint32_t at,bool matrix) {
    uint32_t anim=R32(player+0x328),locator=anim ? R32(anim+0x44):0;
    vr::Matrix muzzle,native_inverse;
    if(!locator || !VrMuzzle(player,muzzle,true) || !vr::Inverse(ReadMatrix(locator+0x40),native_inverse)) return false;
    auto move=vr::Product(native_inverse,muzzle);
    float* v=&G<float>(at);
    if(!matrix) {
        vr::Matrix point;point.m[12]=v[0];point.m[13]=v[1];point.m[14]=v[2];point.m[15]=1;
        auto moved=vr::Product(point,move);for(int i=0;i<3;i++) v[i]=moved.m[12+i];
        return true;
    }
    auto moved=vr::Product(ReadMatrix(at),move);
    for(int row=0;row<4;row++) for(int column=0;column<3;column++) v[row*4+column]=moved.m[row*4+column]; // W lanes kept
    return true;
}
// Native targeting (1DCCFB) and HUD tint (139E14), applied to the bore hit instead
// of the camera target. The actor test is independent of the body part hit.
static uint32_t ReticleColour(X86Context& ctx,uint32_t target) {
    if(!target) return kNeutralReticle;
    uint32_t type=R32(target+0xC4);
    if(type==1) return R32(target+0x39C) ? 0xFFB30000 : 0xFF00B300;
    if(type!=3 && type!=4) return kNeutralReticle;

    uint8_t flags=G<uint8_t>(target+0xD0);
    if(!(flags&0x46)) return kNeutralReticle;
    // Use the game's checks for whether the prop can still be destroyed.
    if(type==3) ctx.ecx=target;
    else ctx.esi=target;
    if(!(CallGuest(ctx,type==3 ? 0x1BB670 : 0x1BC440,{})&0xFF)) return kNeutralReticle;
    return (flags&0x42) ? 0xFF000000 : 0xFF0033B3;
}

// Cast along the bore against world geometry, props, and actors (sub_001DAFF0 with mask 0x47,
// omitting the 0x10 patch-consumer bit so the query has no gameplay side effects). Places the
// VR aim dot on the actual impact surface so it has no stereo/parallax offset at close or far range.
static float aim_dot_distance=12.f;
static uint32_t aim_dot_colour=kNeutralReticle;
static float AimRayDistance(X86Context& ctx,uint32_t world,uint32_t player) {
    constexpr float kMaxDistance=100.f,kFallbackDistance=50.f,kMinDistance=.15f;
    vr::Matrix muzzle;
    if(!world || !R32(world+0x5AD0) || !VrMuzzle(player,muzzle,false)) return kFallbackDistance;
    float dx=muzzle.m[8],dy=muzzle.m[9],dz=muzzle.m[10];
    float len=std::sqrt(dx*dx+dy*dy+dz*dz);
    if(len<1e-5f) return kFallbackDistance;
    float scale=kMaxDistance/len;
    static const uint32_t buf=mem::AllocSystem(96,16); // +0x00 origin, +0x10 end, +0x20 BlackSegmentHit (52 B)
    uint32_t origin=buf,end=buf+0x10,hit=buf+0x20;
    G<float>(origin+0)=muzzle.m[12];G<float>(origin+4)=muzzle.m[13];G<float>(origin+8)=muzzle.m[14];G<float>(origin+12)=1.f;
    G<float>(end+0)=muzzle.m[12]+dx*scale;G<float>(end+4)=muzzle.m[13]+dy*scale;G<float>(end+8)=muzzle.m[14]+dz*scale;G<float>(end+12)=1.f;
    auto ray=ctx;
    ray.eax=origin;ray.ecx=end;
    uint32_t found=CallGuest(ray,0x1DAFF0,{world,0x47,player,1,hit});
    if((found&0xFF)==0) return kFallbackDistance;
    float frac=G<float>(hit+0x20);
    if(!std::isfinite(frac) || frac<0.f || frac>1.f) return kFallbackDistance;
    aim_dot_colour=ReticleColour(ray,R32(hit+0x24));
    return std::max(frac*kMaxDistance,kMinDistance);
}
bool VrAimMarker(vr::Pose& marker,uint32_t& colour) {
    auto gun=vr::ReadWeapon();auto tracking=vr::ReadGameTracking();
    if(!gun.id || !gun.aim.valid || !tracking.active || !tracking.focused ||
       !tracking.head.valid || !tracking.hands[vr::DominantHand()].aim.valid) return false;
    vr::Vec3 at=vr::AimPoint(gun,aim_dot_distance),dir=at-tracking.head.position;
    float horiz=std::hypot(dir.x,dir.z);
    vr::Quat orientation=tracking.head.rotation;
    if(horiz>1e-4f) {
        // Face the head while staying level with world up so head roll never tilts the crosshair.
        float yaw=std::atan2(-dir.x,-dir.z),pitch=std::atan2(dir.y,horiz);
        vr::Quat qy{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};
        vr::Quat qp{std::sin(pitch*.5f),0,0,std::cos(pitch*.5f)};
        orientation=vr::Multiply(qy,qp);
    }
    marker={orientation,at,true};colour=aim_dot_colour;return true;
}

// The latest unsettled rig measurement, for the diagnostics state file.
static int rig_steady=0,rig_palm_steady=0;
// The level's grenade mesh as measured (see the hand grenades below), and where the posed left fist last held one:
// the mesh origin's offset in the tracked hand's space, from GripGrenade.
static vr::VestItems VrVestItems(uint32_t player,float tube_radius);
static const vr::GrenadeShape& LevelGrenadeShape();
static const vr::GrenadeShape& SuppressorShape(uint32_t player);
static vr::Vec3 grenade_origin;static bool grenade_origin_known=false;
static std::string DecodeWeapon(uint32_t weapon);
static thread_local std::array<float,4> rifle_stock{};
void VrRig(bool begin) {
    static thread_local vr::RigPatch patch;
    if(!begin) {patch.Restore();return;}
    rifle_stock={};
    auto gun=vr::ReadWeapon();auto tracking=vr::ReadGameTracking();
    if(!gun.id || !tracking.active || !tracking.focused) return;
    const bool lh=vr::LeftHanded();
    const int dom_i=vr::DominantHand(),off_i=vr::OffHand();
    // A slide, stock or feed cover worked in a fitted grasp carries the hand, drawn on it.
    bool rack_fitted=gun.slide_grabbed && gun.profile.rack_fit.valid && gun.profile.root_known && gun.left_hand.valid;
    bool cover_fitted=gun.cover_held && gun.profile.cover_fit.valid && gun.profile.root_known && gun.left_hand.valid;
    bool fitted_palm=rack_fitted || cover_fitted || gun.stock_held;
    if((gun.two_handed || fitted_palm) && gun.left_hand.valid) gun.left_hand=vr::DrawnAttachment(gun,gun.left_hand);
    gun.aim=vr::DrawnAim(gun); // the rig is drawn with the shot's kick
    auto mirror_pose=[&](const vr::Pose& p) {return lh ? vr::MirrorInFrame(gun.aim,p):p;};
    auto mirror_point=[&](vr::Vec3 v) {return lh ? vr::MirrorPointInFrame(gun.aim,v):v;};
    bool pistol_hand=gun.manual && gun.profile.pistol_grasp.enabled;
    bool spas_hand=gun.profile.spas_grasp.enabled;
    bool tracked_hand=pistol_hand || spas_hand;
    // Other magazines are held in the pistol's grasp: the left hand is posed from the controller,
    // fingers closed on the magazine, while it holds one.
    bool magazine_hand=gun.manual && !tracked_hand && gun.profile.rig_seat && gun.profile.loader==vr::Loader::Magazine && gun.magazine_in_hand;
    // So are the revolver's speedloader, the Remington's shell, and the RPG's rocket and the M203's grenade. Left to
    // the native support hand's alignment, which is taken from the right hand at the grab, the wrist bent back from its
    // forearm by 45 degrees more than the empty fist at the same pose; the rocket and the grenade, held at the
    // controller, crossed that hand at a right angle.
    bool loader_hand=gun.manual && !tracked_hand && gun.magazine_in_hand &&
        (gun.profile.breech_swing!=0 || gun.profile.loader==vr::Loader::Tube || gun.profile.loader==vr::Loader::Single);
    // So is the hand bracing a gun whose native support hand is not on it (a pistol, the Uzi).
    // And the hand holding the suppressor.
    bool suppressor_hand=gun.suppressor==vr::SuppressorPlace::Hand;
    // Keep the P90 wrist basis consistent while reaching and carrying; taking a
    // magazine should close the fingers, not rotate the whole hand into another basis.
    bool p90_hand=gun.profile.p90_grasp.enabled && !gun.two_handed;
    bool sniper_hand=gun.profile.bolt_action && !gun.two_handed;
    // The Uzi's bolt hand follows its controller too, fingers closed on the handle.
    // The calibrated native wrist below depends on how both hands were turned at
    // the grab, and its idle left hand hangs off the gun.
    bool uzi_bolt_hand=gun.profile.support_grasp.valid && gun.slide_grabbed && !gun.two_handed;
    // And the hand lifting or shutting a feed cover, carried on its edge.
    bool cover_hand=gun.cover_held;
    // And the hand holding the BNS launcher's shell. One holding its open barrel is drawn as the bracing hand is,
    // carried by the barrel (support_shift).
    bool launcher_hand=gun.launcher_hand;
    // And the hand holding a hand grenade.
    bool grenade_hand=gun.grenade.held;
    bool supporting=gun.two_handed || gun.launcher_support;
    // An empty hand follows the controller with relaxed fingers, rather than
    // carrying the native animation's fore-end grasp away from the weapon.
    // A slide racked without a fitted grasp (the AK's) stays in the free hand as it was at the grab: following the
    // controller, closed in its fist. Left to the native support hand's alignment it turned, at the grab, to the
    // fore-end grasp's turn against the right hand.
    bool bare_rack_hand=gun.slide_grabbed && !rack_fitted && !gun.profile.breech && !tracked_hand && !p90_hand && !sniper_hand &&
        !uzi_bolt_hand;
    bool free_hand=!supporting && (gun.left_shape==vr::HandShape::Relaxed || bare_rack_hand);
    bool posed_left=gun.stock_held || tracked_hand || magazine_hand || loader_hand || suppressor_hand || p90_hand || sniper_hand || uzi_bolt_hand || cover_hand || launcher_hand || grenade_hand || free_hand || rack_fitted || (supporting && !gun.profile.native_support && !spas_hand);
    static vr::Pose last_left;
    static bool last_lh=false;
    if(lh!=last_lh) {last_lh=lh;last_left={};}
    if(tracking.hands[off_i].grip.valid) last_left=tracking.hands[off_i].grip;
    else if(last_left.valid) tracking.hands[off_i].grip=last_left;
    else return;
    vr::Pose off_grip_virtual=mirror_pose(tracking.hands[off_i].grip);
    uint32_t player=R32(kWorld)+kWorldPlayer,model=R32(player+0x320),anim=R32(player+0x328);
    uint32_t mesh=model ? R32(model) : 0,instance=anim ? R32(anim+0x54) : 0;
    if(!mesh || !instance) return;
    uint32_t count=R32(mesh+0x5C),names=R32(mesh+0x60),remap=R32(R32(anim+0x50)+0x34);
    if(!count || count>192 || !names || !remap) return;
    uint32_t palettes[]={R32(instance+0x50),R32(instance+0x54)};
    for(auto address:palettes) if(!address || !mem::IsCommitted(address) || !mem::IsCommitted(address+count*64-1)) return;
    vr::Matrix inverse_root;
    if(!vr::Inverse(ReadMatrix(player+0x460),inverse_root)) return;
    auto model_pose=[&](vr::Pose pose,vr::Matrix& result) {
        vr::Matrix world;if(!VrPose(player,pose,world)) return false;
        result=vr::Product(world,inverse_root);return true;
    };
    vr::Matrix left_model;
    // A captured magazine or rocket also carries the hand onto its insertion path.
    bool posed_hand=(posed_left || gun.magazine_guided) && gun.left_hand.valid;
    if(!model_pose(posed_hand ? gun.left_hand:off_grip_virtual,left_model)) return;
    struct RigBone {
        int8_t hand = -1;
        int8_t part = 2;
        int8_t finger = -1;
        bool is_crane : 1 = false;
        bool is_ammo : 1 = false;
        bool is_bullet : 1 = false;
        bool is_slide : 1 = false;
        bool is_pumpgrip : 1 = false;
        bool is_cover : 1 = false;
    };
    struct RigBoneCache {
        uint32_t mesh = 0, remap = 0, count = 0;
        uint64_t generation = 0;
        bool manual = false;
        std::vector<uint32_t> indices;
        std::vector<std::string> names;
        std::vector<RigBone> bones;
        int shoulder[2]{-1, -1}, elbow[2]{-1, -1}, wrist[2]{-1, -1}, knuckle[2]{-1, -1};
        int pump_bone = -1, twist_bone = -1, crane_pivot = -1, primary = -1, root_bone = -1;
        int launcher_barrel = -1, launcher_shell = -1;
    };
    static RigBoneCache bc;
    if (mesh != bc.mesh || remap != bc.remap || count != bc.count || gun.generation != bc.generation ||
        gun.manual != bc.manual) {
        bc = {mesh, remap, count, gun.generation, gun.manual};
        bc.indices.resize(count);
        bc.names.resize(count);
        bc.bones.resize(count);
        bool has_magazine = false;
        for (uint32_t i = 0; i < count; i++) {
            bc.indices[i] = R32(remap + i * 4);
            const std::string& bname = (bc.names[i] = ReadCString(R32(names + i * 4), 24));
            if (bname.find("Magazine") != std::string::npos) has_magazine = true;
            if (bname == "Shotgun_Pumpgrip") bc.pump_bone = int(i);
            if (bname == "Joint_wrist_twist") bc.twist_bone = int(i);
            if (bname == "Shoulder_lft") bc.shoulder[0] = int(i);
            else if (bname == "Elbow_lft") bc.elbow[0] = int(i);
            else if (bname == "Wrist_lft") bc.wrist[0] = int(i);
            else if (bname == "Finger2_Top_lft") bc.knuckle[0] = int(i);
            else if (bname == "Shoulder_rt") bc.shoulder[1] = int(i);
            else if (bname == "Elbow_rt") bc.elbow[1] = int(i);
            else if (bname == "Wrist_rt") bc.wrist[1] = int(i);
            else if (bname == "Finger2_Top_rt") bc.knuckle[1] = int(i);
            if (bc.crane_pivot < 0 && gun.profile.breech_swing && bc.indices[i] < count &&
                bname.size() > 4 && bname.compare(bname.size() - 4, 4, "_Pin") == 0) {
                bc.crane_pivot = int(i);
            }
            if (bc.root_bone < 0 && bc.indices[i] < count && bname.size() > 5 &&
                bname.compare(bname.size() - 5, 5, "_Root") == 0) {
                bc.root_bone = int(i);
            }
            if (gun.profile.underbarrel && gun.manual && bc.indices[i] < count) {
                if (bname == "G_Slide") bc.launcher_barrel = int(i);
                if (bname == "GrenadeShell") bc.launcher_shell = int(i);
            }
        }
        std::string crane_parent;
        if (bc.crane_pivot >= 0) {
            const std::string& pivot = bc.names[size_t(bc.crane_pivot)];
            crane_parent = pivot.substr(0, pivot.size() - 4);
        }
        for (uint32_t i = 0; i < count; i++) {
            const std::string& bname = bc.names[i];
            auto& b = bc.bones[i];
            if (bc.crane_pivot >= 0 && (bname == bc.names[size_t(bc.crane_pivot)] || bname == crane_parent))
                b.is_crane = true;
            bool is_prim = gun.profile.loader != vr::Loader::Magazine
                               ? (bname.find("Shell") != std::string::npos || bname.find("Rocket") != std::string::npos)
                               : (bname.find(has_magazine ? "Magazine" : "Clip") != std::string::npos);
            b.is_bullet = bname.find("Bullet") != std::string::npos;
            b.is_ammo = !b.is_crane && (is_prim || (gun.profile.loader == vr::Loader::Magazine && b.is_bullet));
            if (bc.primary < 0 && bc.indices[i] < count && is_prim) bc.primary = int(i);
            if (!(gun.profile.underbarrel && bname == "G_Slide")) {
                b.is_slide = bname.find("Slide") != std::string::npos || bname.find("Bolt") != std::string::npos ||
                             bname.find("Pumpgrip") != std::string::npos || bname == "Shotgun_Door";
            }
            b.is_pumpgrip = bname == "Shotgun_Pumpgrip";
            b.is_cover = gun.profile.cover.enabled &&
                         ((gun.profile.cover.bone && bname == gun.profile.cover.bone) ||
                          (gun.profile.cover.edge_bone && bname == gun.profile.cover.edge_bone));
            b.hand = (bname.find("_lft") != std::string::npos || bname == "Joint_wrist_twist") ? 0
                     : (bname.find("_rt") != std::string::npos ? 1 : -1);
            b.part = bname == "Joint_wrist_twist" ? 3
                     : (bname.find("Shoulder") != std::string::npos ? 0
                        : (bname.find("Elbow") != std::string::npos ? 1 : 2));
            b.finger = int8_t(vr::HandFingerSlot(bname));
        }
    }
    const auto& indices = bc.indices;
    const auto* shoulder = bc.shoulder;
    const auto* elbow = bc.elbow;
    const auto* wrist = bc.wrist;
    const auto* knuckle = bc.knuckle;
    int pump_bone = bc.pump_bone, twist_bone = bc.twist_bone;
    int crane_pivot = bc.crane_pivot, primary = bc.primary;
    // A gun cycled by hand (the sniper's bolt, a pump worked by hand) still plays the game's shot clip, in which the
    // arms work its action. The rig moves the wrists and elbows but keeps each finger's place on its wrist and each
    // arm bone's roll from the clip, so after every shot the fingers and sleeves moved by themselves. Through the
    // shot (weapon state 1) the bones are read as the idle last posed them against the muzzle locator, then eased
    // back to the game's over kIdleEase seconds once it ends. idle_weight is how much of the idle's pose is read.
    constexpr double kIdleEase=.2;
    static std::array<std::vector<vr::Matrix>,2> idle_rig;static uint64_t idle_weapon=0;static double shot_ended=-1;
    float idle_weight=0;vr::Matrix idle_muzzle;
    auto palette_bone=[&](int p,int i) {
        auto matrix=ReadMatrix(palettes[p]+indices[size_t(i)]*64);
        if(idle_weight<=0 || size_t(i)>=idle_rig[size_t(p)].size() || indices[size_t(i)]>=count) return matrix;
        auto idle=vr::Product(idle_rig[size_t(p)][size_t(i)],idle_muzzle);
        for(int k=0;k<16;k++) matrix.m[k]+=(idle.m[k]-matrix.m[k])*idle_weight;
        return matrix;
    };
    auto bone=[&](int i) {return palette_bone(0,i);};
    auto drawn_bone=[&](int i) {return i>=0 && indices[size_t(i)]<count;};
    // Report where the native rig draws the inserted ammunition, the action and both palms
    // (wrist/middle-knuckle midpoints) in the tracked gun frame, so weapons need no
    // hand-measured offsets. A report is published once it holds still for a few frames.
    vr::Matrix muzzle_inverse;
    bool muzzle=R32(anim+0x44) && vr::Inverse(ReadMatrix(R32(anim+0x44)),muzzle_inverse);
    bool hand_cycled=muzzle && gun.manual && (gun.profile.bolt_action || (gun.manual_pump && gun.profile.pump));
    if(!hand_cycled || gun.generation!=idle_weapon) {idle_rig[0].clear();idle_rig[1].clear();idle_weapon=gun.generation;shot_ended=-1;}
    if(hand_cycled) {
        uint32_t state=G<uint32_t>(gun.id+0xD8);double now=tracking.display_seconds;
        if(state==1) {idle_weight=1;shot_ended=now;}
        else if(shot_ended>=0 && now-shot_ended<kIdleEase) idle_weight=float(1-(now-shot_ended)/kIdleEase);
        else if(state==0) for(int p=0;p<2;p++) {
            if(p && palettes[1]==palettes[0]) continue;
            idle_rig[size_t(p)].resize(count);
            for(uint32_t i=0;i<count;i++) if(indices[i]<count)
                idle_rig[size_t(p)][i]=vr::Product(ReadMatrix(palettes[p]+indices[i]*64),muzzle_inverse);
        }
        if(idle_rig[0].empty()) idle_weight=0; // shot before the idle was seen
        idle_muzzle=ReadMatrix(R32(anim+0x44));
    }
    auto local=[&](int i) {
        auto relative=vr::Product(bone(i),muzzle_inverse);
        // Player X/Z point the other way from tracking; see VrPose.
        return gun.profile.muzzle+vr::Vec3{-relative.m[12],relative.m[13],-relative.m[14]};
    };
    auto local_axes=[&](int i,vr::Vec3& y,vr::Vec3& z) {
        auto relative=vr::Product(bone(i),muzzle_inverse);
        y={-relative.m[4],relative.m[5],-relative.m[6]};z={-relative.m[8],relative.m[9],-relative.m[10]};
    };
    float retract=(1-gun.stock_open)*gun.profile.stock_travel;
    vr::Vec3 stock_shift;
    if(muzzle) {
        if(gun.profile.stock_travel>0 && drawn_bone(bc.root_bone) &&
           bc.names[bc.root_bone]=="AssualtRifle_Root" && vr::ReadScene().gameplay) {
            auto end=gun.profile.stock_end;
            rifle_stock={-end.x,end.y,-end.z,retract};
            if(gun.profile.native_stock) {
                vr::Vec3 y,z;local_axes(bc.root_bone,y,z);
                stock_shift=z*retract;
            }
        }
        vr::RigReport report{gun.generation};
        bool resting=gun.phase==vr::ReloadPhase::Ready && gun.ammo.loaded>0;
        // Empty and equipping guns still need their shooting grip. Their magazine
        // and action, unlike the palms, are not safe rest-pose measurements yet.
        if(resting) {
            if(primary>=0) {report.seat_at=local(primary);report.seat=report.seat_at.Length()<.8f;}
            for(uint32_t i=0;i<count;i++) {
                if(indices[i]>=count) continue;
                if(bc.bones[i].is_slide && (!report.action || bc.bones[i].is_pumpgrip)) {
                    report.action_at=local(int(i));report.action=report.action_at.Length()<.8f;
                }
            }
        }
        if(drawn_bone(wrist[0]) && drawn_bone(wrist[1]) && drawn_bone(knuckle[0]) && drawn_bone(knuckle[1])) {
            report.rear_palm=(local(wrist[1])+local(knuckle[1]))*.5f;
            report.support_palm=(local(wrist[0])+local(knuckle[0]))*.5f;
            report.palms=report.rear_palm.Length()<.8f && report.support_palm.Length()<.8f;
        }
        // The right controller's grip point lies on its handle's axis, which a hand holds in its curled fingers, not in
        // its palm's middle. The gun puts on it the point the left hand puts on its own controller's (kGripFromWrist),
        // mirrored onto the native right wrist: in the left controller's frame +X runs into the palm, +Y to the thumb and
        // -Z down the fingers; the right wrist's +X into the palm, +Y to the thumb's side and +Z down the fingers
        // (BG1_AK1's rest pose: thumb root at +0.8, +2.5 cm, middle knuckle at +8.5 cm in Z). On the 9 of 16 guns whose
        // models have the right middle and ring fingers' three joints, the centre of the circles those fingers curl
        // through round the grip was 0.4 to 0.9 cm from it; the others' models lack the joints.
        if(report.palms) {
            vr::Vec3 y,z;local_axes(wrist[1],y,z);
            const vr::Vec3 point{vr::kGripFromWrist.x,vr::kGripFromWrist.y,-vr::kGripFromWrist.z};
            report.grip_at=local(wrist[1])+vr::Cross(y,z)*point.x+y*point.y+z*point.z;
            report.grip=report.grip_at.Length()<.8f;
            // Native left wrist (TrackedWristBasis): +Z into the palm, -Y to the thumb, -X down the fingers.
            local_axes(wrist[0],y,z);
            auto handle=local(wrist[0])+z*point.x-y*point.y-vr::Cross(y,z)*point.z;
            report.support_grip_height=handle.y-report.support_palm.y;
        }
        // The model's origin, its *_Root bone, places a support grasp fitted to the model.
        if(bc.root_bone>=0) {
            report.root_at=local(bc.root_bone);report.root=report.root_at.Length()<.8f;
        }
        static vr::RigReport previous;int& steady=rig_steady;
        auto still=[](bool a,bool b,vr::Vec3 p,vr::Vec3 q) {return a==b && (!a || (p-q).Length()<.001f);};
        bool same_rear=previous.generation==report.generation &&
            still(report.palms,previous.palms,report.rear_palm,previous.rear_palm);
        bool same_palms=same_rear && still(report.palms,previous.palms,report.support_palm,previous.support_palm) &&
            still(report.root,previous.root,report.root_at,previous.root_at);
        bool same=same_palms && still(report.seat,previous.seat,report.seat_at,previous.seat_at) &&
            still(report.action,previous.action,report.action_at,previous.action_at);
        rig_palm_steady=same_rear ? rig_palm_steady+1:0;
        steady=vr::RestingRigSamples(steady,same,G<uint32_t>(gun.id+0xD8));previous=report;
        // Keep correcting a settled report, e.g. if a reused weapon object still drew its old mesh,
        // but not while the gun is braced: a native pose such as the gun pulled back from a wall
        // also holds still, and must not move the support palm out from under the hand.
        uint32_t clip=R32(anim+0x54);
        bool equipped=clip && equipped_pose.Matches(gun.id,anim,clip,R32(clip+0x10),R32(kNativeFrame));
        int required=equipped ? 1:10; // two matching evaluated idle poses, or the ordinary ten-sample guard
        auto published=vr::ReadRig();
        bool initial=published.generation!=report.generation || !published.palms;
        bool settling=initial || (!supporting && !gun.slide_grabbed && !gun.magazine_guided);
        if(resting && steady>=required && settling && !(published.generation==report.generation && still(report.seat,published.seat,report.seat_at,published.seat_at) &&
           still(report.action,published.action,report.action_at,published.action_at) &&
           still(report.palms,published.palms,report.rear_palm,published.rear_palm) &&
           still(report.palms,published.palms,report.support_palm,published.support_palm) && published.settled)) {
            vr::PublishRig(report);if(equipped) equipped_pose={};
        } else if(report.palms && (initial ? rig_palm_steady>=1:steady>=required) && settling &&
                (initial || !published.settled || !still(true,true,report.rear_palm,published.rear_palm) ||
                 !still(true,true,report.support_palm,published.support_palm))) {
            // Two matching shooting-palm samples place a newly visible gun while
            // its support hand/bolt still animate. Preserve any known sockets.
            auto palms=published.generation==report.generation ? published:vr::RigReport{report.generation};
            palms.palms=true;palms.rear_palm=report.rear_palm;palms.support_palm=report.support_palm;
            palms.root=report.root;palms.root_at=report.root_at;
            palms.support_grip_height=report.support_grip_height;
            palms.grip=report.grip;palms.grip_at=report.grip_at;
            palms.settled=steady>=required;
            vr::PublishRig(palms);if(equipped && palms.settled) equipped_pose={};
        }
    }
    // A pump worked by hand (other than the SPAS's, drawn from its grasp) or a sliding breech is drawn from
    // where its parts rest on the gun, measured once the rig holds still: the shot animation's own stroke
    // (BG1_RM1's pump and bolt, BG1_GRL's barrel) does not show, and only the hand's stroke moves them.
    static uint64_t rest_weapon=0;static std::vector<std::pair<int,vr::Matrix>> slide_rest;
    bool sliding_breech=gun.profile.breech && gun.profile.action && !gun.profile.breech_swing;
    bool hand_pump=!spas_hand && gun.manual && ((gun.manual_pump && gun.profile.pump) || sliding_breech || gun.profile.bolt_action) && muzzle;
    if(hand_pump && gun.generation!=rest_weapon && gun.phase==vr::ReloadPhase::Ready && gun.ammo.loaded>0 && rig_steady>=10) {
        slide_rest.clear();
        for(uint32_t i=0;i<count;i++) if(indices[i]<count && bc.bones[i].is_slide) slide_rest.push_back({int(i),vr::Product(bone(int(i)),muzzle_inverse)});
        rest_weapon=gun.generation;
    }
    bool slide_at_rest=hand_pump && rest_weapon==gun.generation;
    vr::Matrix muzzle_matrix=muzzle ? ReadMatrix(R32(anim+0x44)):vr::Matrix::Identity();
    vr::Matrix pump_model;bool pump_pose=false;
    if(spas_hand) {
        auto pump=vr::Attach(gun.aim,{{},gun.profile.spas_grasp.pump_joint+
            vr::Vec3{0,0,gun.profile.spas_grasp.pump_stroke*gun.mechanism_pull},true});
        pump_pose=model_pose(pump,pump_model);
        if(pump_pose && !gun.manual_pump && gun.phase==vr::ReloadPhase::Ready && gun.two_handed &&
           pump_bone>=0 && indices[size_t(pump_bone)]<count) {
            // In automatic mode keep the native post-shot stroke and carry the
            // supported palm with it. Empty/manual cycles use the tracked stroke.
            vr::Position(left_model,vr::Position(left_model)+vr::Position(bone(pump_bone))-vr::Position(pump_model));
        }
    }
    static uint32_t finger_mesh=0,finger_instance=0;static uint64_t finger_weapon=0;
    static std::array<vr::Matrix,15> finger_reference;
    static vr::HandShape finger_shape=vr::HandShape::Support;
    static bool full_finger_rig=false;
    bool uzi_support=gun.two_handed && gun.profile.support_grasp.valid;
    // A support grasp fitted to the gun's fore-end closes the fingers into its own shape.
    bool fitted_support=gun.two_handed && gun.profile.support_fit.valid && gun.profile.root_known && !gun.profile.native_support && !spas_hand;
    bool fingers_ready=false;
    if(posed_left && wrist[0]>=0 && indices[size_t(wrist[0])]<count) {
        if(mesh!=finger_mesh || instance!=finger_instance || gun.generation!=finger_weapon) {
            vr::Matrix inverse_wrist;
            unsigned present=0;
            if(vr::Inverse(bone(wrist[0]),inverse_wrist)) for(uint32_t i=0;i<count;i++) {
                int slot=bc.bones[i].finger;
                if(slot>=0 && indices[i]<count) {
                    finger_reference[size_t(slot)]=vr::Product(bone(int(i)),inverse_wrist);present|=1u<<slot;
                }
            }
            full_finger_rig=present==(1u<<15)-1;
            bool uzi_fingers=gun.profile.support_grasp.valid && vr::CompleteUziFingers(finger_reference,present);
            finger_mesh=full_finger_rig || uzi_fingers ? mesh:0;finger_instance=instance;finger_weapon=gun.generation;
            finger_shape=vr::HandShape::Support;
        }
        // The Uzi's sparse rig also supplies a relaxed empty hand, its bolt grasp and
        // its fitted grasp on a magazine in the hand. Its native fingers still load otherwise.
        bool fitted_magazine=gun.magazine_in_hand && gun.profile.magazine_grasp.valid;
        fingers_ready=finger_mesh==mesh && (full_finger_rig || uzi_support || uzi_bolt_hand || free_hand || fitted_magazine || fitted_support || fitted_palm);
        // A free hand closes into a fist with its grip, once it has opened from what it last held.
        if(bare_rack_hand) finger_shape=vr::HandShape::Fist;
        else if(gun.left_shape!=vr::HandShape::Relaxed) finger_shape=gun.left_shape;
        else if(finger_shape==vr::HandShape::Fist || gun.hand_closure<.1f) finger_shape=vr::HandShape::Fist;
    }
    // A fingertip hook on the sniper handle stays loose; a full fist would curl
    // through the receiver even though the controller remains outside it. A fitted
    // rack grasp is fitted clear of it, and closes fully.
    float finger_closure=gun.hand_closure*(sniper_hand && gun.slide_grabbed && !rack_fitted ? .5f:1.f);
    // A magazine in the hand takes the gun's own grasp of it, where it has one, the launcher's shell the launcher's,
    // a held suppressor its fitted cylindrical grasp, and the bracing hand the fore-end's.
    const vr::HandGrasp suppressor_grasp=gun.suppressor==vr::SuppressorPlace::Hand ?
        vr::SuppressorGrasp(SuppressorShape(player).valid ? SuppressorShape(player).widest:vr::kSuppressorRadius):vr::HandGrasp{};
    const vr::HandGrasp* finger_grasp=suppressor_grasp.valid ? &suppressor_grasp:
        launcher_hand && gun.left_shape==vr::HandShape::Shell ? &gun.profile.launcher.grasp:
        gun.magazine_in_hand ? &gun.profile.magazine_grasp:fitted_support ? &gun.profile.support_fit.fingers:
        gun.stock_held ? (spas_hand ? &vr::kStockFingers:&vr::kPadFingers):
        cover_fitted ? &gun.profile.cover_fit.fingers:rack_fitted ? &gun.profile.rack_fit.fingers:nullptr;
    auto finger_pose=fingers_ready ? vr::PoseHandFingers(finger_reference,finger_shape,finger_closure,finger_grasp):finger_reference;
    if(uzi_support && fingers_ready)
        finger_pose=vr::PoseUziSupportFingers(finger_reference,gun.profile.support_grasp.rotation,gun.profile.support_palm,gun.hand_closure);
    // A held grenade: the fingers closed around the measured mesh, which is drawn where they hold it.
    if(fingers_ready && finger_shape==vr::HandShape::Grenade) {
        auto grip=vr::GripGrenade(finger_reference,LevelGrenadeShape(),vr::kGrenadeScale,finger_closure);
        if(grip.valid) {
            finger_pose=grip.fingers;
            if((!grenade_origin_known || (grip.origin-grenade_origin).Length()>1e-4f) && vr::DebugLog())
                LOGR("VR grenade: held with its middle %.1f cm down the fingers and %.1f cm into the palm from the wrist",
                     -grip.centre.x*100,grip.centre.z*100);
            grenade_origin=grip.origin;grenade_origin_known=true;
        }
    }
    vr::Matrix posed_left_wrist;
    vr::Matrix arm_delta[2][4];bool arm_valid[2]={};
    static uint32_t calibrated_mesh=0,calibrated_instance=0;static uint64_t calibrated_weapon=0;
    static vr::Matrix left_alignment;
    static uint32_t grasp_mesh=0;static uint64_t grasp_weapon=0;
    static vr::Matrix grasp_alignment[2];static vr::Vec3 grasp_palm[2];
    static bool grasp_known[2]={},grasp_settled[2]={};
    vr::Matrix grasp_reference;
    bool native_grasp=muzzle && drawn_bone(wrist[1]) && drawn_bone(knuckle[1]) && model_pose(gun.aim,grasp_reference);
    if(native_grasp && (mesh!=grasp_mesh || gun.generation!=grasp_weapon)) {
        grasp_mesh=mesh;grasp_weapon=gun.generation;
        grasp_known[0]=grasp_known[1]=grasp_settled[0]=grasp_settled[1]=false;
    }
    if(native_grasp) for(int hand=0;hand<2;hand++) if(drawn_bone(wrist[hand]) && drawn_bone(knuckle[hand]) &&
        (!grasp_known[hand] || (!grasp_settled[hand] && rig_steady>=10))) {
        // Retain the native grasps in the gun frame. Re-evaluating them during a shot would
        // carry the flat-screen animation's wrist motion into the independently recoiling VR gun.
        if(!vr::CaptureWristGrasp(bone(wrist[hand]),grasp_reference,grasp_alignment[hand])) continue;
        grasp_palm[hand]=(local(wrist[hand])+local(knuckle[hand]))*.5f;
        grasp_known[hand]=true;grasp_settled[hand]=rig_steady>=10;
    }
    if(mesh!=calibrated_mesh || instance!=calibrated_instance || gun.generation!=calibrated_weapon) {
        calibrated_mesh=calibrated_instance=0;
    }
    // Tracked shoulders more than 45 cm from the eyes (a level head's are 30 cm away) are not to be trusted.
    bool tracked_shoulders=tracking.body.valid;
    for(auto p:tracking.body.shoulders) tracked_shoulders=tracked_shoulders && (p-tracking.head.position).Length()<.45f;
    // The left arm's rest pose: its shoulder, elbow, wrist and twist joint (Joint_wrist_twist) as the mesh binds them,
    // from its inverse binds (+0x54, by bone, as the actors' draw takes them). Every gun's model on the disc binds them
    // alike, the elbow bent 15.7 degrees (the RPG's wrist alone turns 30 degrees about its length).
    vr::Matrix rest_arm[4];bool rest_known=false;
    if(uint32_t binds=R32(mesh+0x54);binds && mem::IsCommitted(binds) && mem::IsCommitted(binds+count*64-1) &&
       shoulder[0]>=0 && elbow[0]>=0 && wrist[0]>=0 && twist_bone>=0) {
        const int arm_bones[]={shoulder[0],elbow[0],wrist[0],twist_bone};rest_known=true;
        for(int k=0;k<4 && rest_known;k++) rest_known=vr::Inverse(ReadMatrix(binds+uint32_t(arm_bones[k])*64),rest_arm[k]);
    }
    for(int hand=0;hand<2;hand++) {
        if(shoulder[hand]<0 || elbow[hand]<0 || wrist[hand]<0 ||
           indices[size_t(shoulder[hand])]>=count || indices[size_t(elbow[hand])]>=count || indices[size_t(wrist[hand])]>=count) continue;
        vr::Matrix old_s=bone(shoulder[hand]),old_e=bone(elbow[hand]),old_w=bone(wrist[hand]);
        auto body=tracking.head;float yaw=vr::Yaw(body.rotation);
        body.rotation={0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};
        auto shoulder_pose=body,pole_pose=body;
        // The shoulder is the tracked root of the upper arm while body tracking runs, and otherwise hangs from the
        // base of the neck, so looking down leaves it in place. The right elbow bends towards the tracked elbow (the
        // forearm's root) while that stands at least 3 cm off the line from the shoulder to the hand; otherwise
        // towards a pole that keeps its place from the shoulder, down and out. The left elbow swings from there with
        // the drawn hand's roll, and follows a tracked elbow by how clearly it stands off that line
        // (vr::FollowingElbowPole).
        int real_side=lh ? (1-hand):hand;
        vr::Vec3 real_shoulder=tracked_shoulders ? tracking.body.shoulders[size_t(real_side)]:vr::HeadShoulder(tracking.head,real_side);
        vr::Vec3 real_pole=real_shoulder+vr::Rotate(body.rotation,{real_side ? .24f:-.24f,-.27f,.06f});
        bool elbow_tracked=false;
        if(!hand) {
            const auto drawn=posed_hand ? gun.left_hand:off_grip_virtual;
            const auto real_drawn=mirror_pose(drawn);
            const bool tracked=tracked_shoulders && tracking.body.elbows_valid;
            float follow=0;
            real_pole=vr::FollowingElbowPole(real_shoulder,real_drawn.position,vr::Rotate(real_drawn.rotation,{0,1,0}),
                real_pole,tracked ? &tracking.body.elbows[size_t(real_side)]:nullptr,&follow);
            elbow_tracked=follow>=.5f;
        } else if(tracked_shoulders && tracking.body.elbows_valid) {
            const auto elbow=tracking.body.elbows[size_t(real_side)];
            real_pole=vr::ElbowPole(real_shoulder,tracking.hands[size_t(dom_i)].grip.position,elbow,real_pole);
            elbow_tracked=(real_pole-elbow).Length()==0;
        }
        shoulder_pose.position=mirror_point(real_shoulder);
        pole_pose.position=mirror_point(real_pole);
        vr::Matrix shoulder_model,pole_model;
        if(!model_pose(shoulder_pose,shoulder_model) || !model_pose(pole_pose,pole_model)) continue;
        // The right palm stays on the gun grip.
        vr::Matrix desired_w=hand ? old_w:left_model;
        // The shooting palm stays on its rear grip, whatever the native animation's sway does with
        // the hand. The unregistered M9 retains the palm offset authored into its native rig.
        if(hand && (gun.profile.registered || native_grasp) && drawn_bone(knuckle[1])) {
            vr::Matrix target;
            auto palm=gun.profile.registered ? gun.profile.rear_palm:grasp_palm[1];
            if(model_pose(vr::Attach(gun.aim,{{},palm,true}),target)) {
                vr::Matrix gun_model,inverse_wrist;
                // The native grasp taken against the gun turned by the profile's hand turn turns the hand on the gun.
                auto turned=gun.aim;turned.rotation=vr::Multiply(gun.aim.rotation,vr::HandTurn(gun.profile));
                if(native_grasp && grasp_known[1] && model_pose(turned,gun_model) && vr::Inverse(old_w,inverse_wrist))
                    desired_w=vr::WristOnPalm(vr::Product(grasp_alignment[1],gun_model),
                        vr::Product(bone(knuckle[1]),inverse_wrist),vr::Position(target));
                else vr::Position(desired_w,vr::Position(target)+(vr::Position(old_w)-vr::Position(bone(knuckle[1])))*.5f);
            }
        }
        bool native_support=!hand && supporting && gun.profile.registered && gun.profile.native_support && !spas_hand;
        if(native_support) {
            // The native support hand stays on its palm on the gun, carried along by a pump, whatever
            // the animation does with the arm.
            desired_w=old_w;
            if(drawn_bone(knuckle[0])) {
                auto palm=gun.profile.support_palm+gun.support_shift;
                if(gun.profile.pump) palm=palm+gun.profile.rail.axis*(gun.profile.rail.travel*gun.mechanism_pull);
                vr::Matrix target;
                if(model_pose(vr::Attach(gun.aim,{{},palm,true}),target)) {
                    vr::Matrix gun_model,inverse_wrist;
                    if(native_grasp && grasp_known[0] && model_pose(gun.aim,gun_model) && vr::Inverse(old_w,inverse_wrist))
                        desired_w=vr::WristOnPalm(vr::Product(grasp_alignment[0],gun_model),
                            vr::Product(bone(knuckle[0]),inverse_wrist),vr::Position(target));
                    else vr::Position(desired_w,vr::Position(target)+(vr::Position(old_w)-vr::Position(bone(knuckle[0])))*.5f);
                }
            }
        } else if(!hand && posed_left) {
            desired_w=vr::Product(vr::TrackedWristBasis(),vr::RotationOnly(left_model));
            vr::Position(desired_w,vr::Position(left_model));
            // A posed hand bracing the gun puts its palm (wrist/middle-knuckle midpoint) on the support palm.
            vr::Matrix target;
            // The knuckle sits where the posed fingers put it, or the native hand's on an incomplete rig.
            vr::Matrix knuckle_local,wrist_inverse;
            bool knuckle_known=fingers_ready;
            static const int kMiddleKnuckleSlot=vr::HandFingerSlot("Finger2_Top_lft");
            if(fingers_ready) knuckle_local=finger_pose[size_t(kMiddleKnuckleSlot)];
            else if(drawn_bone(knuckle[0]) && vr::Inverse(old_w,wrist_inverse)) {knuckle_local=vr::Product(bone(knuckle[0]),wrist_inverse);knuckle_known=true;}
            // A fitted moving part's palm is where the hand's pose puts it, on the gun.
            vr::Pose palm_at=fitted_palm ? vr::Pose{{},gun.left_hand.position,true}:vr::Attach(gun.aim,{{},gun.profile.support_palm+gun.support_shift,true});
            if(((gun.two_handed && !spas_hand) || fitted_palm) && knuckle_known && model_pose(palm_at,target)) {
                auto knuckle_at=vr::Position(vr::Product(knuckle_local,desired_w));
                vr::Position(desired_w,vr::Position(desired_w)+vr::Position(target)-(vr::Position(desired_w)+knuckle_at)*.5f);
            }
        } else if(!hand) {
            if(!calibrated_mesh) {
                vr::Matrix reference_hand,inverse_hand;
                // Align the native palm against the gun grip, independent of where the off-hand was at equip.
                if(!model_pose(mirror_pose(tracking.hands[dom_i].grip),reference_hand) ||
                   !vr::Inverse(vr::RotationOnly(reference_hand),inverse_hand)) continue;
                left_alignment=vr::Product(vr::RotationOnly(old_w),inverse_hand);
                calibrated_mesh=mesh;calibrated_instance=instance;calibrated_weapon=gun.generation;
            }
            desired_w=vr::Product(left_alignment,vr::RotationOnly(left_model));
            vr::Position(desired_w,vr::Position(left_model));
        }
        auto solve=(!hand && (posed_left || native_support)) || (hand && (gun.profile.registered || native_grasp)) ? vr::SolveAttachedArm:vr::SolveArm;
        auto joints=solve(vr::Position(shoulder_model),vr::Position(desired_w),vr::Position(pole_model),
            (vr::Position(old_e)-vr::Position(old_s)).Length(),(vr::Position(old_w)-vr::Position(old_e)).Length());
        if(!hand && uzi_support && !elbow_tracked) {
            // Follow the actual wrist-to-palm axis, so changing the elbow cannot
            // leave the wrist pointing crosswise. The solver also bounds elbow bend.
            // A tracked elbow says which way the player's own forearm runs, so it is followed instead.
            auto hand_axis=vr::Normalized(vr::Position(vr::Product(finger_pose[3],desired_w))-vr::Position(desired_w));
            auto end=gun.aim;end.position=end.position+vr::Rotate(end.rotation,{0,1,0});
            vr::Matrix origin_model,end_model;
            if(model_pose(gun.aim,origin_model) && model_pose(end,end_model))
                joints=vr::SolveGraspArm(vr::Position(shoulder_model),vr::Position(desired_w),
                    hand_axis+vr::Normalized(vr::Position(end_model)-vr::Position(origin_model))*.2f,
                    (vr::Position(old_e)-vr::Position(old_s)).Length(),(vr::Position(old_w)-vr::Position(old_e)).Length());
        }
        // The left arm of an empty hand or one holding ammunition is carried from its rest pose, the others from the
        // game's pose for the gun. Carried from the game's, the empty arm's elbow hinge and the forearm's twist were
        // measured against each gun's own idle arm: switching from the MP5 to the sniper turned the forearm by about
        // 90 degrees against the hand, in the headset. A hand taking a magazine fell to the other rule below and its
        // forearm jumped at the grab. The hand and fingers are posed from the controller either way.
        const bool rest_hand=!hand && (free_hand || gun.stock_held || ((gun.magazine_in_hand || launcher_hand) && !supporting));
        const bool from_rest=rest_hand && rest_known && drawn_bone(twist_bone);
        const vr::Matrix& ref_s=from_rest ? rest_arm[0]:old_s;const vr::Matrix& ref_e=from_rest ? rest_arm[1]:old_e;
        const vr::Matrix& ref_w=from_rest ? rest_arm[2]:old_w;
        auto new_s=vr::Product(vr::RotationOnly(ref_s),vr::RotateFromTo(vr::Position(ref_e)-vr::Position(ref_s),joints.elbow-joints.shoulder));
        auto swing=vr::RotateFromTo(vr::Position(ref_w)-vr::Position(ref_e),joints.wrist-joints.elbow);
        // The empty left hand's arm is carried with the native elbow's hinge (vr::AlignWithHinge): the upper arm and
        // forearm are each swung onto their solved directions, and the native hinge onto the solved one (from the
        // pole when the solved arm is straight). Swung each by the shortest turn, the two bones lost the hinge
        // between them, the forearm's roll was read against a frame that wandered with the arm's pose, and the
        // sleeve wrung at the elbow. A native arm bent less than 6 degrees has no hinge to keep. The solved hinge leans
        // on the pole's plane by a fixed amount, the size an arm bent 6 degrees has of its own: a bent arm keeps its own
        // hinge, a straight one takes the pole's, and between them it turns smoothly. Taken from the pole only below
        // 6 degrees, the hinge of a relaxed arm hanging nearly straight swung by up to 90 degrees each time it crossed.
        const vr::Vec3 native_upper=vr::Position(ref_e)-vr::Position(ref_s),native_fore=vr::Position(ref_w)-vr::Position(ref_e);
        const vr::Vec3 upper=joints.elbow-joints.shoulder,fore=joints.wrist-joints.elbow;
        vr::Vec3 native_hinge=vr::Cross(native_upper,native_fore),hinge=vr::Cross(upper,fore);
        const bool hinged=rest_hand && native_hinge.Length()>.1f*native_upper.Length()*native_fore.Length();
        if(hinged) {
            hinge=hinge+vr::Normalized(vr::Cross(vr::Position(pole_model)-joints.shoulder,joints.wrist-joints.shoulder))*
                (.1f*upper.Length()*fore.Length());
            swing=vr::AlignWithHinge(native_fore,native_hinge,fore,hinge);
            new_s=vr::Product(vr::RotationOnly(ref_s),vr::AlignWithHinge(native_upper,native_hinge,upper,hinge));
        }
        auto new_e=vr::Product(vr::RotationOnly(ref_e),swing);
        auto new_t=new_e; // the twist joint (Joint_wrist_twist), at the cuff
        if(!hand) {
            // The left forearm rolls with the hand: what the tracked wrist turns about the forearm beyond the carried
            // native wrist, read afresh each frame as the turn nearest a centre and held within 120 degrees of it. The
            // elbow swings with the hand (vr::FollowingElbowPole), so the forearm is left only part of the hand's roll.
            // Carried from frame to frame and allowed 225 degrees, the roll could settle a whole turn off whenever the
            // hinge it is read against swung, and a relaxed hand then showed its cuff wrung by 240 degrees.
            // - The roll of an empty hand, or one holding ammunition, is centred where the hand stands thumb up across
            //   the hinge (vr::LeftPronation): in the rest pose, the sleeve's undeformed twist.
            //   The pistol's native hand is 30 degrees from that, so the old centre, 90 degrees for a hand resting palm
            //   up under a gun, wrapped once the real hand turned palm up, and the wring grew until it did. The hand
            //   takes the whole roll, the cuff two thirds and the forearm one third, so the sleeve twists evenly along
            //   the forearm, as a real one does, and the upper arm none, as its roll is the hinge's. Turned palm up,
            //   twice as far from the pistol's native hand as palm down, a half at the forearm and the whole at the
            //   cuff narrowed the sleeve towards the wrist.
            // - Otherwise the roll is centred on 90 degrees, as such a hand rests palm up; the forearm and the cuff
            //   take it and the upper arm half: given only to the cuff the sleeve pinched between it and the elbow,
            //   and only to the forearm it folded at the elbow.
            // The shooting wrist keeps its gun-local grasp while the forearm reaches its anchored position.
            vr::Matrix carried_inverse;
            if(vr::Inverse(vr::Product(vr::RotationOnly(ref_w),swing),carried_inverse)) {
                auto axis=joints.wrist-joints.elbow;
                constexpr float quarter=1.5707963f;
                float centre=hinged ? -vr::LeftPronation(native_fore,native_hinge,ref_w):quarter;
                float roll=vr::TwistAbout(vr::Product(carried_inverse,vr::RotationOnly(desired_w)),axis);
                constexpr float turn=6.2831853f,limit=2.0943951f; // 120 degrees
                roll=centre+std::clamp(std::remainder(roll-centre,turn),-limit,limit);
                new_t=vr::Product(new_e,vr::TurnAbout(axis,roll*(hinged ? 2.f/3:1.f)));
                new_e=vr::Product(new_e,vr::TurnAbout(axis,roll*(hinged ? 1.f/3:1.f)));
                if(!hinged) new_s=vr::Product(new_s,vr::TurnAbout(joints.elbow-joints.shoulder,roll*.5f));
            }
            // A native support forearm the solve straightens can show its sleeve twisted against the upper arm's.
            if(native_support && gun.profile.support_forearm_roll) {
                new_e=vr::Product(new_e,vr::TurnAbout(joints.wrist-joints.elbow,gun.profile.support_forearm_roll));
                new_t=new_e;
            }
            if(cover_fitted && gun.profile.cover.forearm_roll) {
                new_e=vr::Product(new_e,vr::TurnAbout(joints.wrist-joints.elbow,gun.profile.cover.forearm_roll));
                new_t=new_e;
            }
        }
        vr::Position(new_s,joints.shoulder);vr::Position(new_e,joints.elbow);vr::Position(new_t,joints.elbow);
        vr::Position(desired_w,joints.wrist);
        if(!hand) {
            posed_left_wrist=desired_w;
            // The drawn forearm, back in tracking space, for the watch worn on it
            vr::Matrix to_model=vr::Product(ReadMatrix(player+0xD0),inverse_root),from_model;
            auto game_head=vr::ReadScene().game_head;
            if(game_head.valid && vr::Inverse(to_model,from_model)) {
                auto tracked=[&](vr::Vec3 p) {
                    const auto& m=from_model.m;
                    vr::Vec3 head{p.x*m[0]+p.y*m[4]+p.z*m[8]+m[12],p.x*m[1]+p.y*m[5]+p.z*m[9]+m[13],p.x*m[2]+p.y*m[6]+p.z*m[10]+m[14]};
                    head.x=-head.x;head.z=-head.z;
                    return vr::Rotate(game_head.rotation,head)+game_head.position;
                };
                vr::PublishLeftForearm({mirror_point(tracked(joints.wrist)),mirror_point(tracked(joints.elbow)),true});
            }
        }
        vr::Matrix previous[]={old_s,old_e,old_w,old_e},next[]={new_s,new_e,desired_w,new_t};
        // The twist joint keeps its place on the elbow: the rest pose's for an arm carried from rest, else the game's.
        vr::Matrix rest_elbow_inverse;
        if(from_rest && vr::Inverse(rest_arm[1],rest_elbow_inverse)) {
            previous[3]=bone(twist_bone);next[3]=vr::Product(rest_arm[3],vr::Product(rest_elbow_inverse,new_t));
        }
        arm_valid[hand]=true;
        for(int part=0;part<4;part++) {
            vr::Matrix inverse;
            if(!vr::Inverse(previous[part],inverse)) {arm_valid[hand]=false;break;}
            arm_delta[hand][part]=vr::Product(inverse,next[part]);
        }
    }
    // In left-handed mode, guns with neither open_part nor mirrored_part draw their whole gun part (including ammo)
    // mirrored once across the bore, so held/falling ammo is placed in pre-mirrored space.
    bool ammo_mirrored=lh && gun.profile.open_part<0 && gun.profile.mirrored_part<0;
    auto ammo_pose=vr::WristFromGrip(off_grip_virtual); // where the hand holding it is drawn (UpdateWeapon)
    ammo_pose.position=ammo_pose.position+vr::Rotate(ammo_pose.rotation,{0,-.015f,-.075f});
    if(tracked_hand || gun.profile.socketed) ammo_pose=ammo_mirrored ? mirror_pose(gun.magazine):gun.magazine;
    vr::Matrix ammo_model,reference_model,inverse_reference;
    bool held_pose=model_pose(ammo_pose,ammo_model) && model_pose(gun.aim,reference_model) &&
        vr::Inverse(vr::RotationOnly(reference_model),inverse_reference);
    // A socketed weapon's held ammunition keeps its seated orientation relative to the muzzle
    // locator, the frame its seat was measured in, with the primary bone's origin at the held
    // pose. The seated orientation is recorded while the gun is loaded, because reload animations
    // turn the native ammunition bone. Other ammunition bones keep their native offset from it.
    static vr::Matrix seated_ammo;static uint64_t seated_weapon=0;
    vr::Matrix held_primary,primary_inverse,muzzle_rotation_inverse;
    bool muzzle_rotation=R32(anim+0x44) && vr::Inverse(vr::RotationOnly(ReadMatrix(R32(anim+0x44))),muzzle_rotation_inverse);
    if(muzzle_rotation && drawn_bone(primary) && gun.phase==vr::ReloadPhase::Ready && gun.ammo.loaded>0) {
        seated_ammo=vr::Product(vr::RotationOnly(bone(primary)),muzzle_rotation_inverse);seated_weapon=gun.generation;
    }
    bool held_native=gun.profile.socketed && !tracked_hand && held_pose && drawn_bone(primary) && muzzle_rotation &&
        vr::Inverse(bone(primary),primary_inverse);
    if(held_native) {
        auto seated=seated_weapon==gun.generation ? seated_ammo:vr::Product(vr::RotationOnly(bone(primary)),muzzle_rotation_inverse);
        held_primary=vr::Product(seated,vr::RotationOnly(ammo_model));
        vr::Position(held_primary,vr::Position(ammo_model));
    }
    auto ammo_presentation=vr::PresentAmmo(gun);
    // Actions move along their rail as they are pulled. An open breech moves its action's parts,
    // with any ammunition inserted in them, or turns its crane.
    const auto& profile=gun.profile;
    auto moved=[&](vr::Vec3 offset) {
        auto shifted=gun.aim;shifted.position=shifted.position+vr::Rotate(shifted.rotation,offset);
        vr::Matrix start,end;
        return model_pose(gun.aim,start) && model_pose(shifted,end) ? vr::Position(end)-vr::Position(start):vr::Vec3{};
    };
    auto stock_delta=profile.native_stock ? moved(stock_shift):vr::Vec3{};
    vr::Vec3 slide_delta,breech_delta;
    if(profile.breech) breech_delta=moved(profile.breech_shift*gun.breech_open);
    else slide_delta=moved(profile.rail.axis*(profile.rail.travel*gun.mechanism_pull));
    // The crane's parts turn about the crane's own axis, as the rig left it in each palette.
    vr::Matrix crane_turn[2];
    if(crane_pivot>=0) {
        auto turn=vr::Matrix::Identity();float swing=profile.breech_swing*gun.breech_open;
        turn.m[0]=turn.m[5]=std::cos(swing);turn.m[1]=-std::sin(swing);turn.m[4]=std::sin(swing);
        for(int p=0;p<2;p++) {
            auto pivot=ReadMatrix(palettes[p]+indices[size_t(crane_pivot)]*64);vr::Matrix inverse;
            crane_turn[p]=vr::Inverse(pivot,inverse) ? vr::Product(vr::Product(inverse,turn),pivot):vr::Matrix::Identity();
        }
    }
    // A feed cover's bone turns about its hinge: drawn from where the gun's own frame puts it to where the turned frame
    // does.
    vr::Matrix cover_from,cover_to;
    bool cover_turned=false;
    if(profile.cover.enabled && gun.cover_open>0) {
        vr::Matrix at;
        cover_turned=model_pose(gun.aim,at) && model_pose(vr::Attach(gun.aim,vr::CoverTurn(profile.cover,gun.cover_open)),cover_to) &&
            vr::Inverse(at,cover_from);
    }
    // The BNS's launcher loaded by hand (vr/launcher.h): its barrel ("G_Slide") is drawn from where it rests on the gun,
    // measured once the idle rig holds still, slid open as far as the hand has it; the launch clip's own stroke does
    // not show. Its shell ("GrenadeShell", which the rig parks below the gun) is drawn as the clip holds it seated in
    // the open barrel (frames 114 to 128): its matrix that one times the barrel's, rolled 48 degrees and 10.6 cm back
    // along the bore. In the barrel it is carried along; held or falling, it is moved from its seat to where it is.
    int launcher_barrel=muzzle ? bc.launcher_barrel:-1,launcher_shell=muzzle ? bc.launcher_shell:-1;
    static uint64_t barrel_weapon=0;static vr::Matrix barrel_rest;
    if(launcher_barrel>=0 && gun.generation!=barrel_weapon && G<uint32_t>(gun.id+0xD8)==0 && rig_steady>=10) {
        barrel_rest=vr::Product(bone(launcher_barrel),muzzle_inverse);barrel_weapon=gun.generation;
    }
    vr::Matrix barrel_model[2];
    if(launcher_barrel>=0) {
        auto open=moved(gun.profile.launcher.shift*gun.launcher.open);
        for(int p=0;p<2;p++) {
            barrel_model[p]=barrel_weapon==gun.generation ? vr::Product(barrel_rest,muzzle_matrix):ReadMatrix(palettes[p]+indices[size_t(launcher_barrel)]*64);
            vr::Position(barrel_model[p],vr::Position(barrel_model[p])+open);
        }
    }
    static const vr::Matrix kShellInBarrel{{-.7450f,-.6667f,-.0172f,0, .6664f,-.7452f,.0194f,0, -.0258f,.0030f,.9997f,0, .0010f,.0017f,-.1061f,1}};
    vr::Matrix shell_move;bool shell_out=false; // from its seat in the barrel to where it is held or falls
    if(launcher_shell>=0 && launcher_barrel>=0 && gun.launcher_shell.valid) {
        vr::Matrix seated,at,seated_inverse;
        auto lshell=ammo_mirrored ? mirror_pose(gun.launcher_shell):gun.launcher_shell;
        shell_out=model_pose(vr::Attach(gun.aim,vr::LauncherShellInGun(gun.profile.launcher,gun.launcher)),seated) &&
            model_pose(lshell,at) && vr::Inverse(seated,seated_inverse);
        if(shell_out) shell_move=vr::Product(seated_inverse,at);
    }
    bool shell_in=vr::LauncherShellInBarrel(gun.launcher);
    // Until the nose clears, the spent case follows the drawn barrel, including recoil.
    auto extraction=gun.launcher.extraction>0 ? moved({0,0,gun.launcher.extraction}):vr::Vec3{};
    for(uint32_t i=0;i<count;i++) {
        const auto& b=bc.bones[i];
        bool crane=b.is_crane;
        if(indices[i]>=count && !(crane && mem::IsCommitted(palettes[0]+indices[i]*64+63) && mem::IsCommitted(palettes[1]+indices[i]*64+63))) continue;
        bool magazine=b.is_ammo,slide=b.is_slide,cover=cover_turned && b.is_cover;
        int hand=b.hand,part=b.part;
        // A part the native rig parks out of its camera's sight hangs about 30 cm below the gun, in view in
        // VR (the revolver's speedloader and its rounds once loaded, the BNS's grenade shell): it is not drawn.
        bool parked=hand<0 && !crane && muzzle && local(int(i)).y<-.20f;
        bool launcher_part=int(i)==launcher_barrel || (int(i)==launcher_shell && launcher_barrel>=0);
        bool stock=profile.native_stock && retract>0 && bc.names[i]=="AssualtRifle_Stock";
        if(hand<0 && !stock && !magazine && !slide && !crane && !cover && !parked && !launcher_part) continue;
        for(int p=0;p<2;p++) {
            if(p && palettes[1]==palettes[0]) continue;
            uint32_t address=palettes[p]+indices[i]*64;
            auto matrix=palette_bone(p,int(i));
            if(hand>=0 && arm_valid[hand]) matrix=vr::Product(matrix,arm_delta[hand][part]);
            int finger=b.finger;
            if(fingers_ready && arm_valid[0] && finger>=0) matrix=vr::Product(finger_pose[size_t(finger)],posed_left_wrist);
            if(magazine && gun.manual) {
                // Socketed weapons draw their own held ammunition; others hide it behind VrDrawAmmo's prop.
                bool separate_model=!gun.profile.socketed && ((!pistol_hand && gun.profile.pistol) || (!spas_hand && gun.profile.loader==vr::Loader::Tube));
                if(ammo_presentation==vr::AmmoPresentation::Held && separate_model) {
                    for(int j=0;j<12;j++) matrix.m[j]=0;
                } else if(ammo_presentation==vr::AmmoPresentation::Held && tracked_hand && held_pose) {
                    // Submit the original mesh/material with an explicit joint frame.
                    // Do not inherit animation-driven scale/visibility from the old bone.
                    matrix=pistol_hand ? vr::Product(vr::PistolMagazineBasis(),ammo_model):ammo_model;
                } else if(ammo_presentation==vr::AmmoPresentation::Held && held_native) {
                    auto to_held=held_primary;
                    if(gun.profile.rounds_drop && b.is_bullet) {
                        auto drop=vr::Matrix::Identity();vr::Position(drop,{0,-gun.profile.rounds_drop,0});
                        to_held=vr::Product(drop,held_primary); // down the magazine, in its own frame
                    }
                    matrix=vr::Product(vr::Product(matrix,primary_inverse),to_held);
                } else if(ammo_presentation==vr::AmmoPresentation::Held && held_pose) {
                    matrix=vr::Product(vr::Product(vr::RotationOnly(matrix),inverse_reference),vr::RotationOnly(ammo_model));
                    vr::Position(matrix,vr::Position(ammo_model));
                } else if(ammo_presentation==vr::AmmoPresentation::Hidden) {
                    for(int j=0;j<12;j++) matrix.m[j]=0;
                } else if(ammo_presentation==vr::AmmoPresentation::Inserted) {
                    vr::Position(matrix,vr::Position(matrix)+breech_delta);
                }
                // A belt is fed in once its box is: out of the gun its rounds shrink to nothing where they are.
                if(gun.profile.belt_in_gun && ammo_presentation==vr::AmmoPresentation::Held && b.is_bullet)
                    for(int j=0;j<12;j++) matrix.m[j]=0;
            }
            if(slide) {
                if(spas_hand && b.is_pumpgrip && pump_pose) {
                    if(gun.manual_pump || gun.phase!=vr::ReloadPhase::Ready) matrix=pump_model;
                }
                else {
                    if(slide_at_rest) for(auto& [j,rest]:slide_rest) if(j==int(i)) matrix=vr::Product(rest,muzzle_matrix);
                    vr::Position(matrix,vr::Position(matrix)+slide_delta+breech_delta);
                }
            }
            if(stock) vr::Position(matrix,vr::Position(matrix)+stock_delta);
            if(crane) matrix=vr::Product(matrix,crane_turn[p]);
            if(cover) matrix=vr::Product(vr::Product(matrix,cover_from),cover_to);
            if(parked && !launcher_part && !(magazine && gun.manual && ammo_presentation==vr::AmmoPresentation::Held)) for(int j=0;j<12;j++) matrix.m[j]=0;
            if(int(i)==launcher_barrel) matrix=barrel_model[p];
            if(int(i)==launcher_shell && launcher_part) {
                if(shell_out) matrix=vr::Product(vr::Product(kShellInBarrel,barrel_model[p]),shell_move);
                else if(shell_in) {
                    matrix=vr::Product(kShellInBarrel,barrel_model[p]);
                    vr::Position(matrix,vr::Position(matrix)+extraction);
                }
                else for(int j=0;j<12;j++) matrix.m[j]=0;
            }
            patch.Apply(&G<float>(address),matrix);
        }
    }
    if(vr::RecordingOn()) {
        // every drawn bone as drawn, with the head, in the model's space
        std::vector<std::string> drawn_names;std::vector<vr::Matrix> drawn_bones;
        drawn_names.reserve(count);drawn_bones.reserve(count);
        for(uint32_t i=0;i<count;i++) if(indices[i]<count) {drawn_names.push_back(bc.names[i]);drawn_bones.push_back(ReadMatrix(palettes[0]+indices[i]*64));}
        vr::Matrix head;
        if(model_pose(tracking.head,head)) vr::RecordRig(DecodeWeapon(gun.id),drawn_names,drawn_bones,head);
    }
}
// Weapon types: the manager's table holds a 0x20-byte entry per type, its name key first and
// its data at +8.
static uint32_t WeaponTypes(uint32_t& count) {
    uint32_t manager=R32(0x2D12D0),table=manager ? R32(manager) : 0;
    count=table ? G<uint8_t>(table+1) : 0;return table ? R32(table+4) : 0;
}
static std::string DecodeKey(uint64_t key) {
    char text[13]{};
    for(int i=11;i>=0;i--) {
        int c=int(key%40);key/=40;
        text[i]=c==0?' ':c==1?'-':c==2?'/':c<13?char('0'+c-3):c<39?char('A'+c-13):'_';
    }
    std::string result=text;size_t end=result.find_last_not_of(' ');
    return end==std::string::npos ? "" : result.substr(0,end+1);
}
static std::string WeaponTypeName(uint32_t type) {
    uint32_t count,entries=WeaponTypes(count);
    if(type>=count || !entries) return {};
    return DecodeKey(G<uint64_t>(entries+type*0x20));
}
static std::string DecodeWeapon(uint32_t weapon) {
    std::string base=WeaponTypeName(G<uint8_t>(weapon));
    uint32_t streamer=R32(0x2D12D8),slot=streamer ? R32(streamer+0x7C) : 0;
    if(slot && R32(slot+4) && DecodeKey(G<uint64_t>(slot+0x20))==base) {
        std::string loaded=DecodeKey(G<uint64_t>(slot+0x28));
        if(!loaded.empty()) return loaded;
    }
    return base;
}
// A mesh part's triangles as a list, leaving out any with a corner on ammunition (a bone named for a magazine, clip or
// round, other than a feed cover's), and those, of them, on a magazine and no round. A vertex is three floats, two
// weights, two unused bytes and the registers of its two bones, three a bone in the mesh's order. The part is a
// triangle list (5) or a strip (6), whose every other triangle turns the other way.
static std::vector<uint16_t> WithoutAmmo(uint32_t mesh,uint32_t index,uint32_t& indices,std::vector<uint16_t>& only_ammo,
                                         std::vector<uint16_t>& only_magazine,const vr::FeedCover& cover) {
    std::vector<uint16_t> kept;only_ammo.clear();only_magazine.clear();
    uint32_t count=R32(mesh+0x5C),names=R32(mesh+0x60),part=R32(mesh+0x1C)+index*28;
    uint32_t vertices=mem::VirtualFromPhysical(R32(part+4)),stride=R32(part+20),draw=R32(part+12);
    uint32_t prim=R32(draw+0x20),list=R32(draw+0x28);indices=G<uint16_t>(draw+0x24);
    if(!vertices || stride<20 || !list || (prim!=5 && prim!=6) || indices<3) return kept;
    std::vector<bool> ammo(count),magazine(count);
    for(uint32_t i=0;i<count;i++) {
        auto name=ReadCString(R32(names+i*4),24);
        bool covers=cover.enabled && (name==cover.bone || name==cover.edge_bone);
        magazine[i]=name.find("Magazine")!=std::string::npos;
        ammo[i]=!covers && (magazine[i] || name.find("Clip")!=std::string::npos || name.find("Bullet")!=std::string::npos);
    }
    auto on=[&](uint16_t v,const std::vector<bool>& bones) {
        for(int k=0;k<2;k++) {
            uint32_t bone=G<uint16_t>(vertices+v*stride+16+k*2)/3;
            if(G<uint8_t>(vertices+v*stride+12+k) && bone<count && bones[bone]) return true;
        }
        return false;
    };
    auto on_ammo=[&](uint16_t v) {return on(v,ammo);};
    auto on_round=[&](uint16_t v) {
        for(int k=0;k<2;k++) {
            uint32_t bone=G<uint16_t>(vertices+v*stride+16+k*2)/3;
            if(G<uint8_t>(vertices+v*stride+12+k) && bone<count && ammo[bone] && !magazine[bone]) return true;
        }
        return false;
    };
    for(uint32_t t=0;t+2<indices;t+=prim==5 ? 3:1) {
        uint16_t a=G<uint16_t>(list+t*2),b=G<uint16_t>(list+t*2+2),c=G<uint16_t>(list+t*2+4);
        if(prim==6 && t%2) std::swap(a,b);
        if(a==b || b==c || a==c) continue;
        bool is_ammo=on_ammo(a) || on_ammo(b) || on_ammo(c);
        auto& to=is_ammo ? only_ammo:kept;
        to.insert(to.end(),{a,b,c});
        if(is_ammo && !on_round(a) && !on_round(b) && !on_round(c)) only_magazine.insert(only_magazine.end(),{a,b,c});
    }
    return kept;
}

// Calls `visit` with the position, in the gun frame from the mesh's origin, and the guest address of every vertex of the
// selected bone in a loaded first-person mesh, and keeps any change it makes to the position. Every draw reads these vertices,
// so a change shows at once, and a mesh the level loads again comes as modelled. A vertex's position is stored in the
// model's frame, the gun frame turned half a turn about +Y; its first bone register (byte 16) is three times the bone's
// index.
template<class Visit> static void EachBoneVertex(uint32_t mesh,const char* suffix,Visit&& visit) {
    uint32_t count=R32(mesh+0x5C),names=R32(mesh+0x60);
    std::vector<bool> selected(count);
    for(uint32_t bone=0;bone<count;bone++) selected[bone]=ReadCString(R32(names+bone*4),24).ends_with(suffix);
    for(uint32_t index=0;index<R32(mesh+0x24);index++) {
        uint32_t part=R32(mesh+0x1C)+index*28;
        uint32_t vertices=mem::VirtualFromPhysical(R32(part+4)),stride=R32(part+20),draw=R32(part+12);
        uint32_t list=draw ? R32(draw+0x28):0,indices=draw ? G<uint16_t>(draw+0x24):0;
        if(!vertices || stride<20 || !list) continue;
        uint32_t used=0;
        for(uint32_t i=0;i<indices;i++) used=std::max<uint32_t>(used,G<uint16_t>(list+i*2)+1u);
        for(uint32_t v=0;v<used;v++) {
            uint32_t vertex=vertices+v*stride,bone=G<uint16_t>(vertex+16)/3;
            if(bone>=count || !selected[bone]) continue;
            vr::Vec3 was{-G<float>(vertex),G<float>(vertex+4),-G<float>(vertex+8)},p=was;
            visit(p,vertex);
            if(p.x==was.x && p.y==was.y && p.z==was.z) continue;
            G<float>(vertex)=-p.x;G<float>(vertex+4)=p.y;G<float>(vertex+8)=-p.z;
        }
    }
}

// Draws a gun's sight lifted (vr::WeaponProfile::sight_lift) while `lifted`, and as modelled otherwise. Whether
// the mesh is lifted is read from the sight's top: a vertex at `sight_top` and none above it is a sight as modelled,
// one lifted by `sight_lift` and none at `sight_top` a lifted one, and anything else is another gun's mesh, left
// alone. So the mesh is never lifted twice, and one the level loads again comes as modelled and is lifted again.
struct SightVertexCache {uint32_t mesh=0;bool lifted=false;uint32_t vertex=0;float y=0;};
static SightVertexCache sight_cache;
static void LiftSight(uint32_t mesh,const vr::WeaponProfile& profile,bool lifted) {
    if(!mesh || profile.sight_lift==0) return;
    if(sight_cache.mesh==mesh && sight_cache.lifted==lifted && sight_cache.vertex &&
       mem::IsCommitted(sight_cache.vertex+4) && G<float>(sight_cache.vertex+4)==sight_cache.y) return;
    const auto& at=profile.sight_at;const auto& area=profile.sight_area;
    auto within=[&](const vr::Vec3& p) {return std::fabs(p.x-at.x)<=area.x && std::fabs(p.z-at.z)<=area.z;};
    const float top=profile.sight_top,lift=profile.sight_lift,tolerance=.00002f;
    bool modelled=false,raised=false;
    uint32_t witness=0;float witness_y=0;
    EachBoneVertex(mesh,profile.sight_bone_suffix,[&](vr::Vec3& p,uint32_t vert) {
        if(!within(p)) return;
        if(!witness) {witness=vert;witness_y=p.y;}
        modelled|=std::fabs(p.y-top)<tolerance;raised|=std::fabs(p.y-top-lift)<tolerance;
    });
    if(modelled==raised || raised==lifted) {
        if(witness && modelled!=raised) sight_cache={mesh,lifted,witness,witness_y};
        return;
    }
    // The top 2 mm include the DC3 bevel or the MAC 10 notch tips. Only the MAC 10 also lifts its base.
    float notch=top-.002f,base=profile.sight_base,sign=lifted ? 1.f:-1.f;
    if(!lifted) {notch+=lift;base+=profile.sight_base_lift;}
    int moved=0;
    witness=0;witness_y=0;
    EachBoneVertex(mesh,profile.sight_bone_suffix,[&](vr::Vec3& p,uint32_t vert) {
        if(!within(p)) return;
        if(p.y>=notch) p.y+=sign*lift;
        else if(profile.sight_base_lift!=0 && p.y>=base) p.y+=sign*profile.sight_base_lift;
        else return;
        if(!witness) {witness=vert;witness_y=p.y;}
        moved++;
    });
    if(witness) sight_cache={mesh,lifted,witness,witness_y};
    if(vr::DebugLog()) LOGR("VR sight: %d vertices %s %.1f mm at the top, %.1f mm at the base",moved,lifted ? "lifted":"lowered",
        lift*1000,profile.sight_base_lift*1000);
}

// Where widening an aperture moves a vertex at `p`; false if it stays. Within `depth` of a ring's plane, a vertex up to
// 6% past the ring's radius from its centre is moved `scale` times as far out in the plane, and to the drawn height;
// beyond, both ease linearly to nothing at `reach`. Then a vertex in the notch is lowered.
static bool WidenedAperturePoint(const vr::Aperture& a,vr::Vec3& p) {
    vr::Vec3 n=a.normal*(1/a.normal.Length());
    const float inner=a.radius*1.06f,reach=std::max(a.reach,inner);
    for(int ring=0;ring<a.ring_count;ring++) {
        vr::Vec3 c=a.rings[size_t(ring)],w=p-c;
        float off=w.x*n.x+w.y*n.y+w.z*n.z;vr::Vec3 in_plane=w-n*off;float from=in_plane.Length();
        if(std::fabs(off)>=a.depth || from>=reach) continue;
        float out=from<=inner ? a.scale*from : a.scale*inner+(from-inner)*(reach-a.scale*inner)/(reach-inner);
        float rise=(a.height-c.y)*(from<=inner ? 1.f:(reach-from)/(reach-inner));
        p=c+n*off+(from>1e-9f ? in_plane*(out/from):vr::Vec3{})+vr::Vec3{0,rise,0};
        return true;
    }
    vr::Vec3 d=p-a.notch_at;
    if(a.notch_drop!=0 && std::fabs(d.x)<=a.notch_area.x && std::fabs(d.y)<=a.notch_area.y &&
       std::fabs(d.z)<=a.notch_area.z) {
        p.y-=a.notch_drop;return true;
    }
    return false;
}
// The vertices widening an aperture moved, by mesh, with their modelled positions, to put them back.
struct ApertureVertex {uint32_t at;vr::Vec3 modelled;};
static std::map<uint32_t,std::vector<ApertureVertex>> widened_apertures;
struct ApertureVertexCache {uint32_t mesh=0;bool widened=false;uint32_t vertex=0;float y=0;};
static ApertureVertexCache aperture_cache;
// Draws a gun's rear aperture widened (vr::WeaponProfile::aperture) while `widened`, and as modelled otherwise. Which it
// is is read from its rings: all their vertices at the modelled radius from the modelled centres and none at the
// widened radius from the widened ones is an aperture as modelled, the converse a widened one, and anything else
// another gun's mesh, left alone. A mesh the level loads again comes as modelled and is widened again.
static void WidenAperture(uint32_t mesh,const vr::WeaponProfile& profile,bool widened) {
    const auto& a=profile.aperture;
    if(!mesh || a.scale==0) return;
    if(aperture_cache.mesh==mesh && aperture_cache.widened==widened && aperture_cache.vertex &&
       mem::IsCommitted(aperture_cache.vertex+4) && G<float>(aperture_cache.vertex+4)==aperture_cache.y) return;
    // On a ring: within `depth` of its plane, and within 6% of its radius from its centre in the plane.
    vr::Vec3 n=a.normal*(1/a.normal.Length());
    auto on_ring=[&](const vr::Vec3& p,bool wide) {
        float radius=a.radius*(wide ? a.scale:1.f);
        for(int ring=0;ring<a.ring_count;ring++) {
            vr::Vec3 c=a.rings[size_t(ring)];
            if(wide) c.y=a.height;
            vr::Vec3 w=p-c;float off=w.x*n.x+w.y*n.y+w.z*n.z,from=(w-n*off).Length();
            if(std::fabs(off)<a.depth && from>radius*.94f && from<radius*1.06f) return true;
        }
        return false;
    };
    int modelled=0,wide=0;
    uint32_t witness=0;float witness_y=0;
    EachBoneVertex(mesh,"_Root",[&](vr::Vec3& p,uint32_t vert) {
        bool m=on_ring(p,false),w=on_ring(p,true);
        modelled+=m;wide+=w;
        if(!witness && (m || w)) {witness=vert;witness_y=p.y;}
    });
    if(widened && modelled==a.vertices && wide==0) {
        auto& moved=widened_apertures[mesh];moved.clear();
        EachBoneVertex(mesh,"_Root",[&](vr::Vec3& p,uint32_t at) {
            vr::Vec3 was=p;
            if(WidenedAperturePoint(a,p)) moved.push_back({at,was});
        });
        if(!moved.empty()) aperture_cache={mesh,true,moved[0].at,G<float>(moved[0].at+4)};
        if(vr::DebugLog()) LOGR("VR sight: %zu aperture vertices widened %.2f times",moved.size(),a.scale);
    } else if(!widened && wide==a.vertices && modelled==0) {
        auto found=widened_apertures.find(mesh);
        if(found==widened_apertures.end()) return;
        for(auto& v:found->second) {
            G<float>(v.at)=-v.modelled.x;G<float>(v.at+4)=v.modelled.y;G<float>(v.at+8)=-v.modelled.z;
        }
        if(!found->second.empty()) aperture_cache={mesh,false,found->second[0].at,found->second[0].modelled.y};
        if(vr::DebugLog()) LOGR("VR sight: %zu aperture vertices put back",found->second.size());
        widened_apertures.erase(found);
    } else if(witness && widened==!modelled && widened==(wide==a.vertices)) {
        aperture_cache={mesh,widened,witness,witness_y};
    }
}

// Each level folder keeps identical copies of the first-person guns it uses. A gun missing from the
// current level's folder comes from any level that carries it, so any weapon can be given anywhere.
static std::vector<std::string> GunFromAnyLevel(const kernel::Disc& disc,const std::vector<std::string>& parts) {
    auto lower=[](std::string text) {for(auto& c:text) c=char(std::tolower(static_cast<unsigned char>(c)));return text;};
    if(parts.size()!=4 || lower(parts[0])!="levels" || lower(parts[2])!="fpguns") return {};
    for(int level=0;level<10;level++) {
        char folder[16];std::snprintf(folder,sizeof folder,"level_%02d",level);
        std::vector<std::string> other{parts[0],folder,parts[2],parts[3]};
        if(disc.Find(other)) {LOGR("VR give: %s from %s",parts[3].c_str(),folder);return other;}
    }
    return {};
}
static const bool gun_fallback=[] {kernel::SetDiscFallback(GunFromAnyLevel);return true;}();

// Session-only VR debug and cheat controls (game/debug.h).
static std::atomic<int> debug_gun{-1};         // a type to give, -1 none
static std::atomic<int> debug_silver{-1};      // -1 follow world+0x5CB0, 0 regular, 1 silver
static std::atomic<bool> restreaming_silver{false};
static std::atomic<int> debug_selected_gun{-1}; // the tuning target, separate from the queued give
static std::atomic<int> debug_suppressor{-1};  // a type's suppressor to set, type*2 + 0 or 1, -1 none
static std::atomic<bool> debug_refill{false},debug_no_damage{false};
static std::atomic<bool> invisible{false};
static std::atomic<bool> infinite_ammo{false},infinite_mag{false},one_hit_kill{false};
static std::atomic<bool> debug_no_flourishes{true};  // the idles loop their breathing (vr/idle.h)

// The debug row's gun, or BLACK_VR_GIVE, is handed to the player without walking to its pickup.
// BLACK_VR_GIVE is either a weapon name (BG1_AK1), given once, or a file naming one, given whenever
// its contents change. It queues the inventory's own pickup (player+0x278): the player's tick streams
// the weapon's first-person assets, then builds it in a free slot (or drops the current gun) and equips it.
static bool give_pending=false;
static bool given_type[256]{}; // every type given this run, which may have no world model in the level
static std::string GiveSetting() {
    static const char* setting=std::getenv("BLACK_VR_GIVE");
    if(!setting) return {};
    std::string wanted=setting;
    if(wanted.rfind("BG1_",0)!=0) {
        wanted.clear();
        if(FILE* file=std::fopen(setting,"r")) {
            char line[32]{};if(std::fgets(line,sizeof line,file)) wanted=line;std::fclose(file);
        }
        wanted.erase(wanted.find_last_not_of(" \r\n")+1);
    }
    return wanted;
}
static void Refill(uint32_t player,uint32_t weapon);
static void GiveWeapon(uint32_t player) {
    uint32_t inventory=player+0x278;
    if(!R32(inventory+0x38)) give_pending=false;
    if(R32(inventory+0x38)) return; // +0x38: a pickup or switch in progress
    static std::string given;std::string wanted;
    int asked=debug_gun.exchange(-1);
    if(asked>=0) {
        wanted=WeaponTypeName(uint32_t(asked));
    } else {
        wanted=GiveSetting();
        if(wanted.empty() || wanted==given) return;
        given=wanted;
    }
    uint32_t count,entries=WeaponTypes(count),type=0;
    while(type<count && WeaponTypeName(type)!=wanted) type++;
    uint32_t data=type<count ? R32(entries+type*0x20+8) : 0;
    if(!data) {LOGR("VR give: no weapon %s",wanted.c_str());return;}
    // A native pickup assumes a new type. Recreating an owned type reuses its weapon-manager
    // object while releasing the old copy's sound bank, leaving live voices pointing at freed data.
    // Keep an owned gun and refill it; if it is in the other slot, use the native switch request.
    uint32_t slots=R32(inventory+0x20),slot_count=G<uint8_t>(inventory+0x42);
    for(uint32_t slot=0;slots && slot<slot_count;slot++) {
        uint32_t owned=R32(slots+slot*4);
        if(!owned || G<uint8_t>(owned)!=type) continue;
        Refill(player,owned);
        if(owned!=R32(inventory+0x24)) {G<float>(inventory+0x3C)=0;W32(inventory+0x38,2);}
        LOGR("VR give: %s already owned, refilled%s",wanted.c_str(),owned==R32(inventory+0x24) ? "":" and switching");
        return;
    }
    uint32_t capacity=R32(data+0x60),ammo=R32(data+0x64);
    // The pickup reads the type's name key (+0x30), type (+0x44) and rounds (+0x40) once its timer (+0x3C) is spent.
    W32(inventory+0x30,R32(entries+type*0x20));W32(inventory+0x34,R32(entries+type*0x20+4));
    G<uint8_t>(inventory+0x44)=uint8_t(type);G<uint16_t>(inventory+0x40)=uint16_t(capacity);
    G<float>(inventory+0x3C)=0;W32(inventory+0x38,1);give_pending=true;given_type[type&0xFF]=true;
    if(ammo<10) G<uint16_t>(inventory+ammo*2)=uint16_t(std::max<uint32_t>(G<uint16_t>(inventory+ammo*2),std::min(capacity*3,999u)));
    LOGR("VR give: %s",wanted.c_str());
}

// With both slots full the pickup drops the gun it replaces into the world, which needs that gun's
// world model; a given gun may come from another level that has none here. A given weapon's pickup
// releases the replaced gun without the drop, and so does any drop of a given gun whose world model the
// level hasn't loaded: the drop (sub_001E0EB0: world in eax, type the first argument) looks the type up in
// the level's list (world+0x5844: count byte, 24-byte entries at +8, type at +0x10, the first entry if
// unlisted), loads its model by name into world+0x5800 if absent (sub_001F83E0) and uses it unchecked. A
// level lists every type but loads only its own guns', so the load comes back null and the drop crashes.
static bool WorldModelMissing(uint32_t world,uint8_t type) {
    uint32_t list=world ? R32(world+0x5844):0,models=world ? R32(world+0x5800):0;
    if(!list || !models) return false;
    uint32_t count=G<uint8_t>(list),entries=R32(list+8),index=0;
    for(uint32_t i=0;i<count;i++) if(G<uint8_t>(entries+i*24+0x10)==type) {index=i;break;}
    return !R32(models+index*4);
}
X86_EXTERN_FUNC(__imp__sub_001E0EB0);
X86_FUNC(sub_001E0EB0) {
    uint8_t type=G<uint8_t>(ctx.esp+4);
    // The give's drop is the one the inventory pickup (sub_001E2920) makes, identified by its return address.
    if(give_pending && R32(ctx.esp)==0x1E2A4A) {
        give_pending=false;LOGR("VR give: replaced gun released without a world drop");Return(ctx,0,5);return;
    }
    if(given_type[type] && WorldModelMissing(ctx.eax,type)) {
        LOGR("VR give: given gun %u released without a world drop, the level has no model for it",type);
        Return(ctx,0,5);return;
    }
    __imp__sub_001E0EB0(ctx,base);
}

// Each weapon's native reload sound events, as its reload animation fires them (recorded in the
// preview with BLACK_VR_MANUAL_RELOAD=0): magazine out, ammunition entering and seated, the action
// pulled and returned, and a breech closing. Physical reloading plays them as the hand does each step.
struct ReloadSounds {const char* code;const char* steps[6];};
static constexpr ReloadSounds kReloadSounds[]={
    {"PST",{"PSTUNLD0","PSTLD0","PSTLD0B","PSTCOCKP1"}},
    {"SHG",{nullptr,nullptr,"SHTG01-LD1","SHTG01-COCK0"}},
    {"AK1",{"AKUNLD0","AKLD0","AKLD1","AKCOCK0","AKCOCK1"}},
    {"SMG",{"SBMGN-UNLD0",nullptr,"SBMGN-LD0","SBMGN-COCK"}},
    {"SM3",{"SBMGN-UNLD0",nullptr,"SBMGN-LD0","SBMGN-COCK"}},
    {"RPG",{nullptr,nullptr,"RPG-LD0"}},
    {"SNR",{"SNPRFL-UNLD0",nullptr,"SNPRFL-LD0","SNPRFL-COCK0"}},
    {"ASR",{"ASSRFL-UNLD0",nullptr,"ASSRFL-LD0","ASSRFL-COCK"}},
    {"HVY",{"HVMGNULD0",nullptr,"HVMGNLD0","HVMGNULD1",nullptr,"HVMGNULD1"}}, // the native reload ends shutting its cover
    {"BNS",{"M16UNLD0","M16LD0","M16LD1","M16COCK0"}},
    {"M16",{"M16UNLD0","M16LD0","M16LD1","M16COCK0"}},
    {"P90",{"P90UNLD0","P90LD0","P90LD1","P90COCK0"}},
    {"GK1",{"GKUNLD0",nullptr,"GKLD0","GKCOCK0"}},
    {"MP1",{"MP1UNLD0","MP1TAP0","MP1LD0","MP1COCK0"}},
    {"GRL",{nullptr,nullptr,"GRDLCH-LD0","GRDLCH-COCK"}},
    {"MGN",{"MGNUNLD0","MGNLD0","MGNLD1",nullptr,nullptr,"MGNLD3"}},
    {"RM1",{nullptr,"SHTGRM-LD0","SHTGRM-LD1","SHTGRM-COCK0","SHTGRM-COCK1"}},
};
// A name's key: base-40 digits, most significant first, padded with spaces to 12.
static uint64_t NameKey(const char* name) {
    uint64_t key=0;
    for(int i=0;i<12;i++) {
        char c=*name ? *name++:' ';
        key=key*40+(c==' ' ? 0:c=='-' ? 1:c=='/' ? 2:c>='0' && c<='9' ? 3+(c-'0'):c>='A' && c<='Z' ? 13+(c-'A'):39);
    }
    return key;
}
// The animation event dispatcher (sub_00179830) hands sound events to sub_0014D600(key low, key
// high, animation), which plays the named sound on the player. Steps taken on one update follow
// each other 0.25 s apart, as the native animations space them.
static const ReloadSounds* held_sounds=nullptr; // the held weapon's
// The BNS's launcher by hand (vr::LauncherSound): its barrel opening and its shell going in, as its launch clip
// (FP_bns_S_126) fires them, and the barrel shutting, which that clip does silently, as BG1_GRL's does.
static constexpr const char* kLauncherSounds[3]={"M16LD0","GRDLCH-LD0","GRDLCH-COCK"};
static void PlayReloadSounds(X86Context& ctx,const std::string& name,uint8_t steps,uint8_t launcher_steps,uint32_t anim) {
    struct Pending {std::chrono::steady_clock::time_point at;uint64_t key;};
    static std::vector<Pending> pending;
    auto now=std::chrono::steady_clock::now();
    const ReloadSounds* sounds=nullptr;
    std::string base=vr::BaseWeaponName(name);
    for(const auto& entry:kReloadSounds) if(base.size()>4 && base.compare(4,std::string::npos,entry.code)==0) sounds=&entry;
    held_sounds=sounds;
    int queued=0;
    for(int step=0;step<6 && sounds;step++)
        if(steps&(1<<step) && sounds->steps[step]) pending.push_back({now+std::chrono::milliseconds(250*queued++),NameKey(sounds->steps[step])});
    for(int step=0;step<3;step++)
        if(launcher_steps&(1<<step)) pending.push_back({now+std::chrono::milliseconds(250*queued++),NameKey(kLauncherSounds[step])});
    for(auto it=pending.begin();it!=pending.end();) {
        if(it->at>now) {++it;continue;}
        CallGuest(ctx,0x14D600,{uint32_t(it->key),uint32_t(it->key>>32),anim});it=pending.erase(it);
    }
}

// The revolver's shot (native weapon state 1) is one first-person animation, its frame at instance (anim+0x54)
// +0x14, and +0x18 alongside, counting 60 a second from 2 to 108: the hammer falls and the gun recoils until frame
// 30, the thumb pulls the hammer back until 73 (the cylinder turning at 70) and returns by 108. The shot's wait
// (weapon+0xDC) runs down with it. In VR the hammer stays down after a shot: the animation and the wait hold at
// frame 30 until A cocks it. The whole animation, and its wait, run 50% faster.
static void RevolverShot(uint32_t player,uint32_t weapon,const vr::WeaponFrame& gun) {
    constexpr float kHammerDown=30,kFaster=1.5f,kFrames=60;
    static float last=-1;
    uint32_t anim=R32(player+0x328),instance=anim ? R32(anim+0x54) : 0;
    if(!instance || !gun.manual || gun.profile.breech_swing==0 || R32(weapon+0xD8)!=1) {last=-1;return;}
    float& now=G<float>(instance+0x14);float& wait=G<float>(weapon+0xDC);
    float step=last>=0 ? now-last : 0; // the game's advance since the last tick
    if(step<0 || step>12) step=0;       // another animation
    if(gun.hammer_down && now>=kHammerDown) {wait+=std::min(step,now-kHammerDown)/kFrames;now=kHammerDown;}
    else {float extra=step*(kFaster-1);now+=extra;wait-=extra/kFrames;}
    G<float>(instance+0x18)=now;last=now;
}

// With flourishes disabled, the gun's idle loops its breathing and never reaches its flourish (vr/idle.h). The frame
// is the instance's +0x14 and +0x18, as for the revolver's shot, its loop's length +0x1C.
static void CutFlourish(uint32_t player) {
    uint32_t anim=R32(player+0x328),instance=anim ? R32(anim+0x54) : 0;
    if(!instance || !debug_no_flourishes) return;
    float& now=G<float>(instance+0x14);
    float next=vr::IdleFrame(ReadCString(anim+0x5C,13).c_str(),now,G<float>(instance+0x1C));
    if(next!=now) {now=next;G<float>(instance+0x18)=next;}
}

// A pump worked by hand (BG1_SHG and BG1_RM1, unless --auto-pump) is cycled by the player, not by
// the shot animation, which still fires its pump sounds and SHELL EJECT after each shot: those
// play on the hand's strokes instead. So are the sniper bolt and grenade launcher's sliding barrel.
static bool HandCycled() {
    auto gun=vr::ReadWeapon();
    return gun.id && gun.manual && ((gun.manual_pump && gun.profile.pump) || gun.profile.sliding_barrel || gun.profile.bolt_action) &&
        vr::ReadGameTracking().active && vr::ReadScene().gameplay;
}
X86_EXTERN_FUNC(__imp__sub_0014D600);
X86_FUNC(sub_0014D600) {
    // Sound events from the animation dispatcher (return address 0x179884), key low and high words.
    uint64_t key=uint64_t(R32(ctx.esp+8))<<32|R32(ctx.esp+4);
    // The BNS's launch clip, ended early when its launcher is loaded by hand (VrWeaponUpdate), opens the barrel and
    // pushes a shell in, which the hand does instead.
    if(R32(ctx.esp)==0x179884) {
        auto gun=vr::ReadWeapon();
        if(gun.id && gun.manual && gun.profile.underbarrel && (key==NameKey(kLauncherSounds[0]) || key==NameKey(kLauncherSounds[1])) &&
           vr::ReadGameTracking().active && vr::ReadScene().gameplay) {
            if(vr::DebugLog()) LOGR("VR launcher: its clip's sound %s left out",key==NameKey(kLauncherSounds[0]) ? kLauncherSounds[0]:kLauncherSounds[1]);
            Return(ctx,0,0);return;
        }
    }
    if(R32(ctx.esp)==0x179884 && HandCycled() && held_sounds) {
        for(int step=3;step<5;step++)
            if(held_sounds->steps[step] && key==NameKey(held_sounds->steps[step])) {Return(ctx,0,0);return;}
    }
    __imp__sub_0014D600(ctx,base);
}
// The world's effects (0x2D1990, +0x506D0) throw a round or spent shell out of the held weapon's
// action through sub_00162FE0, from the ejection locator (anim+0x48), read once on entry: its first
// matrix, in the first-person frame, where the native gun would be (its world matrix is at +0x40, as
// the muzzle locator's). The shell starts at the matrix's origin and is drawn turned as it is. Its
// speed is the weapon type's data: +0x5C along z×up, level across the bore (negative to the gun's
// left), +0x60 square to both and +0x64 along z, the third row, which points down the bore.
// MoveEjector points anim+0x48 at a copy whose matrix takes the move VrOntoGun gives the muzzle,
// carried into that frame, so the shell leaves the tracked gun; nothing is moved without a tracked gun.
// A gun that throws to the right (eject_right) has the copy's origin mirrored across the bore, the
// locator's x being the gun's, and +0x5C negated until PutBackEjector.
struct Ejector {uint32_t native=0,data=0;};
static Ejector MoveEjector(uint32_t player) {
    static const uint32_t moved=mem::AllocSystem(0x80,16);
    uint32_t anim=player ? R32(player+0x328):0,native=anim ? R32(anim+0x48):0,muzzle=anim ? R32(anim+0x44):0;
    vr::Matrix world_inverse;
    if(!native || !muzzle || !vr::Inverse(ReadMatrix(native+0x40),world_inverse)) return {};
    std::memcpy(HostPtr(moved),HostPtr(native),0x80);
    if(!VrOntoGun(player,moved+0x40,true)) return {};
    auto local=ReadMatrix(native);
    auto frame=vr::Product(vr::Product(ReadMatrix(moved+0x40),world_inverse),local);
    Ejector ejector{native,0};
    uint32_t weapon=R32(player+0x29C),entry=weapon ? R32(weapon+0xE8):0;
    if((vr::ReadWeapon().profile.eject_right != vr::LeftHanded()) && entry && (ejector.data=R32(entry+0x10))) {
        // The bore across the locator's x, from its origin; the native frames, as the muzzle's is not moved.
        float bore=0;
        for(int i=0;i<3;i++) bore+=(G<float>(muzzle+48+i*4)-local.m[12+i])*local.m[i];
        for(int i=0;i<3;i++) frame.m[12+i]+=2*bore*frame.m[i];
        G<float>(ejector.data+0x5C)=-G<float>(ejector.data+0x5C);
    }
    float* v=&G<float>(moved);
    for(int row=0;row<4;row++) for(int column=0;column<3;column++) v[row*4+column]=frame.m[row*4+column]; // W lanes kept
    W32(anim+0x48,moved);
    return ejector;
}
static void PutBackEjector(uint32_t player,const Ejector& ejector) {
    if(!ejector.native) return;
    W32(R32(player+0x328)+0x48,ejector.native);
    if(ejector.data) G<float>(ejector.data+0x5C)=-G<float>(ejector.data+0x5C);
}
// The game's melee (the pad's B) plays the gun's melee clip, FP_*_S_111, in weapon state 0x1C. Its MELEE event
// (sub_001E8830 at 0x1E899F) calls sub_001E2D80 with the weapon in esi and sets state 0x1D. For the player's weapon
// that strikes 0.5 m ahead of the player along the forward row of its world matrix (+0xF0) from its position (+0x100):
// it gathers up to 8 objects within 0.5 m of that point (callback 0x1B5540, list at 0x2D6810), casts a ray from the
// position 1 m along forward for the impact's effect and sound (sub_001DAFF0, sub_00146260, sub_001C2880), and does
// the game's area damage there (sub_001E0970: type 13, 200, radius 1.5 m in xmm2). It reads no other part of the
// matrix. A punch or a strike with the gun calls it at once, with those two rows set for the call so the point is the
// fist's knuckles or the gun's striking point and forward is the way it moves; the clip, the state and the button are
// left alone. `hands` are the controllers that buzz (1 left, 2 right), and `what` names the hit in the log.
static void Strike(X86Context& ctx,uint32_t player,uint32_t weapon,const vr::Strike& punch,int hands,const char* what) {
    vr::Matrix at,ahead;
    if(!VrPose(player,{{},punch.at,true},at) || !VrPose(player,{{},punch.at+punch.along,true},ahead)) return;
    float* row=&G<float>(player+0xF0);float* origin=&G<float>(player+0x100);
    float saved_row[3]={row[0],row[1],row[2]},saved_origin[3]={origin[0],origin[1],origin[2]};
    float scale=std::sqrt(row[0]*row[0]+row[1]*row[1]+row[2]*row[2]); // the row's own length, in case it is scaled
    auto point=vr::Position(at),forward=vr::Normalized(vr::Position(ahead)-point);
    for(int i=0;i<3;i++) {
        float f=i==0 ? forward.x:i==1 ? forward.y:forward.z,p=i==0 ? point.x:i==1 ? point.y:point.z;
        row[i]=f*scale;origin[i]=p-f*.5f;
    }
    auto saved=ctx;ctx.esi=weapon;CallGuest(ctx,0x1E2D80,{});ctx=saved;
    for(int i=0;i<3;i++) {row[i]=saved_row[i];origin[i]=saved_origin[i];}
    for(int hand=0;hand<2;hand++) if(hands>>hand&1) vr::RequestHaptic(hand,.5f,.04f);
    if(vr::DebugLog()) LOGR("VR %s at %.2f,%.2f,%.2f along %.2f,%.2f,%.2f (world %.2f,%.2f,%.2f)",what,punch.at.x,punch.at.y,punch.at.z,
         punch.along.x,punch.along.y,punch.along.z,point.x,point.y,point.z);
}
// Throws one out as SHELL EJECT does: the player, the weapon type's data and 0, for weapons whose
// data marks them as ejecting (+0x6C).
static void ThrowOut(X86Context& ctx,uint32_t player,uint32_t weapon) {
    uint32_t entry=R32(weapon+0xE8),data=entry ? R32(entry+0x10):0,effects=R32(0x2D1990);
    if(!data || !effects || !G<uint8_t>(data+0x6C)) return;
    auto ejector=MoveEjector(player);
    uint32_t ecx=ctx.ecx;ctx.ecx=effects+0x506D0;
    CallGuest(ctx,0x162FE0,{player,data,0});ctx.ecx=ecx;
    PutBackEjector(player,ejector);
}

X86_EXTERN_FUNC(__imp__sub_001E8830);
X86_FUNC(sub_001E8830) {
    // First-person animation events (key words at esp+4 and esp+8; esp+12 points at the player).
    uint32_t low=R32(ctx.esp+4),high=R32(ctx.esp+8),owner=R32(ctx.esp+12),player=owner ? R32(owner):0;
    if(low==0xB22EDCC0u && high==0xB76B1021u && HandCycled()) {Return(ctx,ctx.eax,0);return;} // SHELL EJECT
    // SHELL EJECT and 0xA5ABBB58 throw from the ejection locator at 0x1E8A94, as ThrowOut does: a
    // self-loading gun's shot throws its case from the tracked gun, like a hand-worked action.
    bool ejects=high==0xB76B1021u && (low==0xB22EDCC0u || low==0xA5ABBB58u);
    auto ejector=ejects ? MoveEjector(player):Ejector{};
    __imp__sub_001E8830(ctx,base);
    PutBackEjector(player,ejector);
}

// Hand grenades. The game throws one in its THROW event (sub_001E8830 at 0x1E8925): it takes one off the player's
// count (player+0x286, the inventory's +0xE) and calls sub_001E32A0, which aims the player's facing with a little
// scatter and spawns it from the throwing hand's locator through sub_001DD000 on the grenade manager ([0x2D1998] in
// edi; stdcall: the world matrix, the velocity, the owner's kind, 3 for the player, and 0). The manager has 32
// grenades of 0x120 bytes, each in use while its byte at +0x3700 is set. A grenade's matrix is at +0x70 and its
// velocity at +0xF0. Its update (sub_001E4A30, ecx the grenade, the step in seconds) moves it under a gravity of
// 20 m/s² (0x2AD1F0, sub_001E4840) and counts its age at +0x110: it goes off at 2 s (sub_001E3680).
// The game draws a grenade with the world's objects (sub_001CB380): each part of its mesh, the one a level gives
// every grenade (manager+0x3730, at the grenade's +0xDC; sub_001D9320 copies the mesh's +0x38 and +0x40 to its +0xD0
// and +0xD4), queued with sub_0015A820 at the grenade's matrix, as the first-person draw queues a suppressor.
// In VR one waits on the right of the chest while any are left, and one is in the left hand while held
// (vr/grenade.h). Both are only drawn, queued after the first-person gun (VrDrawGrenades). A grenade of the game's
// pinned 10 cm in front of the eyes, as the one on the chest was at first, lifted the player far above the floor.
// The game's grenade is spawned as the hand lets go, at the fist and with its velocity, and one is taken off the
// count then, as the THROW event does; a grenade let go back on the chest was never spent. The game's own button
// still throws one from the camera.
constexpr uint32_t kGrenadeManager=0x2D1998,kGrenadeSlots=0x3700,kGrenadeMesh=0x3730,kGrenadeCount=0x286;
// `world`'s rotation rows scaled by `scale`, leaving its position.
static void ScaleRotation(vr::Matrix& world,float scale) {
    for(int row=0;row<3;row++) for(int column=0;column<3;column++) world.m[row*4+column]*=scale;
}
// The grenade's world matrix and velocity for the guest, 16-byte aligned as it copies them with movaps.
static uint32_t GrenadeBlock(const vr::Matrix& world,vr::Vec3 velocity) {
    static const uint32_t block=mem::AllocSystem(0x50,16);
    std::memcpy(HostPtr(block),world.m.data(),64);
    float* v=&G<float>(block+0x40);v[0]=velocity.x;v[1]=velocity.y;v[2]=velocity.z;v[3]=0;
    return block;
}
// A grenade of the game's at `world`, flying at `velocity` (world space); 0 when all 32 are in use.
static uint32_t SpawnGrenade(X86Context& ctx,uint32_t player,const vr::Matrix& world,vr::Vec3 velocity) {
    uint32_t manager=R32(kGrenadeManager);
    int free=-1;
    for(int i=0;manager && i<32 && free<0;i++) if(!G<uint8_t>(manager+kGrenadeSlots+i)) free=i;
    if(free<0) {if(vr::DebugLog()) LOGR("VR grenade: none thrown, all 32 of the game's grenades are in use");return 0;}
    // The owner's kind, as sub_001E32A0 passes it: 3 for the player (player state 2).
    uint32_t kind=R32(player+0xC4)==2 ? 3:R32(player+0x39C) ? 0:1;
    uint32_t block=GrenadeBlock(world,velocity);
    auto saved=ctx;ctx.edi=manager;CallGuest(ctx,0x1DD000,{block,block+0x40,kind,0});ctx=saved;
    return G<uint8_t>(manager+kGrenadeSlots+free) ? manager+free*0x120:0;
}
// `playing`: immersive play, where one can be thrown.
// A mesh's vertex positions, in its own space. Its parts are laid out as a character model's (VrDrawBody): vertices
// at part+4, their stride at part+20, the draw's index count and indices at +0x24/+0x28 of the part's draw at
// part+12; a vertex starts with its position.
static std::vector<vr::Vec3> MeshPoints(uint32_t mesh) {
    std::vector<vr::Vec3> points;
    uint32_t parts=R32(mesh+0x1C),count=R32(mesh+0x24);
    for(uint32_t i=0;parts && i<count && i<64;i++) {
        uint32_t part=parts+i*0x1C,vertices=mem::VirtualFromPhysical(R32(part+4)),stride=R32(part+20),draw=R32(part+12);
        if(!vertices || stride<12 || stride>128 || !draw || !mem::IsCommitted(draw)) continue;
        uint32_t indices_count=G<uint16_t>(draw+0x24),indices=R32(draw+0x28),used=0;
        if(!indices_count || !indices || !mem::IsCommitted(indices) || !mem::IsCommitted(indices+indices_count*2-1)) continue;
        for(uint32_t k=0;k<indices_count;k++) used=std::max<uint32_t>(used,G<uint16_t>(indices+k*2)+1u);
        if(used>8192 || !mem::IsCommitted(vertices) || !mem::IsCommitted(vertices+used*stride-1)) continue;
        for(uint32_t k=0;k<used;k++) {
            uint32_t at=vertices+k*stride;vr::Vec3 p{G<float>(at),G<float>(at+4),G<float>(at+8)};
            if(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && p.Length()<2) points.push_back(p);
        }
    }
    return points;
}
// The level's grenade mesh, measured once each time it changes.
static const vr::GrenadeShape& LevelGrenadeShape() {
    static uint32_t measured=0;static vr::GrenadeShape shape;
    uint32_t manager=R32(kGrenadeManager),mesh=manager ? R32(manager+kGrenadeMesh):0;
    if(mesh==measured) return shape;
    measured=mesh;shape={};
    if(!mesh) return shape;
    auto points=MeshPoints(mesh);
    shape=vr::MeasureGrenade(points);
    if(!shape.valid) {if(vr::DebugLog()) LOGR("VR grenade: mesh at %08X not measured (%zu vertices)",mesh,points.size());return shape;}
    std::string radii;
    for(float r:shape.radius) radii+=std::to_string(int(std::lround(r*1000)))+" ";
    if(vr::DebugLog()) LOGR("VR grenade: mesh at %08X, %zu vertices, %.1f x %.1f x %.1f cm (centre %.1f,%.1f,%.1f cm); radius by height, mm: %s",
         mesh,points.size(),(shape.high.x-shape.low.x)*100,(shape.high.y-shape.low.y)*100,(shape.high.z-shape.low.z)*100,
         shape.centre.x*100,shape.centre.y*100,shape.centre.z*100,radii.c_str());
    return shape;
}
static uint32_t PackMeshNormal(vr::Vec3 n) {
    auto s11=[](float v) {return uint32_t(int32_t(std::lround(std::clamp(v,-1.f,1.f)*1023.f)))&0x7FFu;};
    auto s10=[](float v) {return uint32_t(int32_t(std::lround(std::clamp(v,-1.f,1.f)*511.f)))&0x3FFu;};
    return s11(n.x)|(s11(n.y)<<11)|(s10(n.z)<<22);
}
// Both SPAS finishes skin the entire stock to Shotgun_Root. The three connected
// pieces in part zero are contiguous runs, but the silver mesh orders them
// differently. Keep the original positions and packed normals for exact folding.
// Only touch the currently loaded mesh, never a saved guest pointer on unequip.
struct StockVertex {
    uint32_t offset,normal;
    vr::Vec3 point;
    bool plate;
};
struct StockMesh {
    std::vector<StockVertex> rest;
    float open=0;
    uint32_t witness_y=0,witness_z=0;
};
static std::map<uint32_t,StockMesh> stock_meshes;
static void DrawSpasStock(uint32_t mesh,float open) {
    if((!open && stock_meshes.empty()) || !mesh || R32(mesh+0x24)!=2 || R32(mesh+0x5C)<=36) return;
    uint32_t part=R32(mesh+0x1C),names=R32(mesh+0x60);
    if(!part || !names || R32(part+20)!=36) return;
    uint32_t vb=mem::VirtualFromPhysical(R32(part+4)),draw=R32(part+12);
    if(!vb || !draw || G<uint16_t>(draw+0x24)!=5156 || !R32(draw+0x28)) return;
    auto it=stock_meshes.find(vb);
    if(it!=stock_meshes.end()) {
        uint32_t witness=vb+it->second.rest.front().offset;
        if(!mem::IsCommitted(witness) || R32(witness+4)!=it->second.witness_y || R32(witness+8)!=it->second.witness_z) {
            stock_meshes.erase(it);it=stock_meshes.end(); // level reloaded at the same address
        } else if(open==it->second.open) return;
    }
    if(it==stock_meshes.end()) {
        if(!open || ReadCString(R32(names+36*4),24)!="Shotgun_Root") return;
        uint32_t list=R32(draw+0x28),last=0;
        for(unsigned i=0;i<5156;i++) last=std::max(last,uint32_t(G<uint16_t>(list+i*2)));
        if(last!=4971 && last!=4972) return;
        StockMesh stock;
        stock.rest.reserve(1471);
        auto run=[&](unsigned first,unsigned count,bool plate) {
            for(unsigned i=first;i<first+count;i++) {
                uint32_t v=vb+i*36;
                if(G<uint16_t>(v+16)!=36*3 || G<uint8_t>(v+12)!=255) return false;
                vr::Vec3 p{-G<float>(v),G<float>(v+4),-G<float>(v+8)};
                if(plate) {
                    if(std::fabs(p.x)>.020f || p.y<.069f || p.y>.096f || p.z<-.202f || p.z>-.132f) return false;
                } else if(std::fabs(p.x)<.012f || std::fabs(p.x)>.019f || p.y<.024f || p.y>.094f ||
                          p.z<-.134f || p.z>.073f) return false;
                stock.rest.push_back({i*36,R32(v+24),p,plate});
            }
            return true;
        };
        if(last==4971) {
            if(!run(987,260,false) || !run(1247,247,true) || !run(1494,964,false)) return;
        } else if(!run(3749,1224,false) || !run(2683,247,true)) return;
        it=stock_meshes.emplace(vb,std::move(stock)).first;
    }
    auto& stock=it->second;
    vr::StockPose pose(open);
    for(const auto& v:stock.rest) {
        uint32_t at=vb+v.offset,n=v.normal;
        auto p=v.point;
        if(open) {
            p=pose.Position(p,v.plate);
            // DEC3N in model space, turned half a turn about Y from gun space.
            auto unpack=[](unsigned bits,int sign) {return float(int(bits^sign)-sign)/(sign-1);};
            vr::Vec3 normal{-unpack(n&2047,1024),unpack((n>>11)&2047,1024),-unpack(n>>22,512)};
            normal=vr::Rotate(v.plate ? pose.plate:pose.arms,normal);
            n=PackMeshNormal({-normal.x,normal.y,-normal.z});
        }
        G<float>(at+4)=p.y;G<float>(at+8)=-p.z;W32(at+24,n);
    }
    if(!open) {stock_meshes.erase(it);return;}
    uint32_t witness=vb+stock.rest.front().offset;
    stock.witness_y=R32(witness+4);stock.witness_z=R32(witness+8);stock.open=open;
}
// Close the open front face of any uncapped suppressor mesh with an annulus and recessed 4 cm muzzle bore, matching
// the capped MAC-10 / M16 cans so tilting it towards the eye does not show through backface-culled interior walls.
static void CapSuppressor(uint32_t mesh) {
    uint32_t parts=R32(mesh+0x1C),count=R32(mesh+0x24);
    if(!parts || count!=1) return;
    uint32_t part=parts,vertices=mem::VirtualFromPhysical(R32(part+4)),stride=R32(part+20),draw=R32(part+12);
    if(!vertices || stride!=24 || !draw || !mem::IsCommitted(draw)) return;
    uint32_t prim=R32(draw+0x20),indices=R32(draw+0x28);uint16_t indices_count=G<uint16_t>(draw+0x24);
    if((prim!=5 && prim!=6) || indices_count<3 || !indices || !mem::IsCommitted(indices) ||
       !mem::IsCommitted(indices+uint32_t(indices_count)*2-1)) return;
    struct CappedMesh {uint32_t mesh=0,vb=0,ib=0;};
    static CappedMesh cache[8];static int cache_count=0;
    for(int i=0;i<cache_count;i++) if(cache[i].vb==vertices) return;
    uint32_t used=0;
    for(uint32_t k=0;k<indices_count;k++) used=std::max<uint32_t>(used,G<uint16_t>(indices+k*2)+1u);
    if(!used || used>400 || !mem::IsCommitted(vertices) || !mem::IsCommitted(vertices+used*stride-1)) return;
    struct Vtx {float x,y,z;uint32_t n;float u,v;};
    static_assert(sizeof(Vtx)==24);
    const auto* src=reinterpret_cast<const Vtx*>(HostPtr(vertices));
    float max_z=-1e9f;
    for(uint32_t i=0;i<used;i++) max_z=std::max(max_z,src[i].z);
    std::vector<uint16_t> tris;tris.reserve(size_t(indices_count)*3);
    for(uint32_t t=0;t+2<indices_count;t+=prim==5 ? 3u:1u) {
        uint16_t a=G<uint16_t>(indices+t*2),b=G<uint16_t>(indices+t*2+2),c=G<uint16_t>(indices+t*2+4);
        if(prim==6 && (t&1)) std::swap(a,b);
        if(a==b || b==c || a==c) continue;
        vr::Vec3 pa{src[a].x,src[a].y,src[a].z},pb{src[b].x,src[b].y,src[b].z},pc{src[c].x,src[c].y,src[c].z};
        if(pa.z>=max_z-.002f && pb.z>=max_z-.002f && pc.z>=max_z-.002f) {
            vr::Vec3 fn=vr::Cross(pb-pa,pc-pa);
            if(fn.Length()>1e-9f && std::fabs(fn.z)/fn.Length()>.7f) return; // already front-capped
        }
        tris.push_back(a);tris.push_back(b);tris.push_back(c);
    }
    std::vector<Vtx> rim;
    float cx=0,cy=0;int rim_n=0;
    for(uint32_t i=0;i<used;i++) if(src[i].z>=max_z-.0015f) {cx+=src[i].x;cy+=src[i].y;rim_n++;}
    if(rim_n<6) return;
    cx/=float(rim_n);cy/=float(rim_n);
    for(uint32_t i=0;i<used;i++) {
        if(src[i].z<max_z-.0015f) continue;
        bool dup=false;
        for(const auto& r:rim) if(std::hypot(src[i].x-r.x,src[i].y-r.y)<=.0005f) {dup=true;break;}
        if(!dup) rim.push_back(src[i]);
    }
    const uint32_t N=uint32_t(rim.size());
    if(N<6 || N>64) return;
    std::sort(rim.begin(),rim.end(),[&](const Vtx& a,const Vtx& b) {
        return std::atan2(a.y-cy,a.x-cx)<std::atan2(b.y-cy,b.x-cx);
    });
    const uint32_t added=4*N+1,new_tris=5*N*3;
    constexpr uint32_t kVbBytes=16384,kIbBytes=6144;
    if((used+added)*stride>kVbBytes || (tris.size()+new_tris)*2>kIbBytes) return;
    CappedMesh* slot=nullptr;
    for(int i=0;i<cache_count;i++) if(cache[i].mesh==mesh) {slot=&cache[i];break;}
    if(!slot) {
        if(cache_count>=int(std::size(cache))) return;
        slot=&cache[cache_count++];slot->mesh=mesh;
        slot->vb=mem::AllocSystem(kVbBytes,16);slot->ib=mem::AllocSystem(kIbBytes,16);
    }
    if(!slot->vb || !slot->ib) return;
    auto* dst=reinterpret_cast<Vtx*>(HostPtr(slot->vb));
    std::memcpy(dst,src,used*stride);
    float r_front=0,u_avg=0,v_avg=0;
    for(const auto& q:rim) {r_front+=std::hypot(q.x-cx,q.y-cy);u_avg+=q.u;v_avg+=q.v;}
    u_avg/=float(N);v_avg/=float(N);
    const float bore_scale=.35f,z_bore=max_z-.04f;
    const uint32_t n_fwd=PackMeshNormal({0,0,1});
    const uint32_t base_a=used,base_b=base_a+N,base_c=base_b+N,base_d=base_c+N,idx_e=base_d+N;
    for(uint32_t i=0;i<N;i++) {
        const auto& q=rim[i];
        float bx=cx+(q.x-cx)*bore_scale,by=cy+(q.y-cy)*bore_scale;
        uint32_t n_in=PackMeshNormal(vr::Normalized({cx-q.x,cy-q.y,0}));
        dst[base_a+i]={q.x,q.y,max_z,n_fwd,q.u,q.v};
        dst[base_b+i]={bx,by,max_z,n_fwd,q.u,q.v};
        dst[base_c+i]={bx,by,max_z,n_in,q.u,q.v};
        dst[base_d+i]={bx,by,z_bore,n_in,q.u,q.v};
    }
    dst[idx_e]={cx,cy,z_bore,n_fwd,u_avg,v_avg};
    for(uint32_t i=0;i<N;i++) {
        uint32_t j=(i+1)%N;
        auto push=[&](uint32_t x,uint32_t y,uint32_t z) {
            tris.push_back(uint16_t(x));tris.push_back(uint16_t(y));tris.push_back(uint16_t(z));
        };
        push(base_a+i,base_a+j,base_b+j);push(base_a+i,base_b+j,base_b+i);
        push(base_c+i,base_c+j,base_d+j);push(base_c+i,base_d+j,base_d+i);
        push(idx_e,base_d+i,base_d+j);
    }
    std::memcpy(HostPtr(slot->ib),tris.data(),tris.size()*2);
    W32(part+4,mem::PhysicalFromVirtual(slot->vb));
    W32(draw+0x20,5);G<uint16_t>(draw+0x24)=uint16_t(tris.size());W32(draw+0x28,slot->ib);
    if(vr::DebugLog()) LOGR("VR suppressor: capped open front at z=%.1f cm (r=%.1f cm, %u rim, %u -> %zu indices)",
         max_z*100,(r_front/float(N))*100,N,indices_count,tris.size());
}
// The suppressor the player draws, its attachment model (player+0x26C): its mesh is the model's +0x0C entry for the
// level of detail at +0x19, as sub_001D25D0 takes it. Measured once each time it changes, taking each band's outer
// shell so an inner bore (BG1_SM3, BG1_M16) never narrows it: the shape's Y is the mesh's Z, the tube's axis, and its
// X and Z the mesh's X and Y. A mesh that is not at least twice as long as it is wide is not taken for a tube.
static const vr::GrenadeShape& SuppressorShape(uint32_t player) {
    static uint32_t measured=0;static vr::GrenadeShape shape;
    uint32_t model=R32(player+0x26C),lod=model && mem::IsCommitted(model+0x19) ? model+0x0C+G<uint8_t>(model+0x19)*4u:0;
    uint32_t mesh=lod && mem::IsCommitted(lod) ? R32(lod):0;
    if(mesh==measured) return shape;
    measured=mesh;shape={};
    if(!mesh || !mem::IsCommitted(mesh+0x24)) return shape;
    auto points=MeshPoints(mesh);
    for(auto& p:points) p={p.x,p.z,p.y};
    shape=vr::MeasureGrenade(points);
    vr::Vec3 size=shape.high-shape.low;
    if(shape.valid && size.y<2*std::max(size.x,size.z)) shape.valid=false;
    if(shape.valid) {
        std::array<float,vr::GrenadeShape::kBands> outer{};
        int filled=0;
        for(vr::Vec3 p:points) {
            int band=std::min(int((p.y-shape.low.y)/size.y*vr::GrenadeShape::kBands),vr::GrenadeShape::kBands-1);
            outer[size_t(band)]=std::max(outer[size_t(band)],std::hypot(p.x-shape.centre.x,p.z-shape.centre.z));
            filled|=1<<band;
        }
        float widest=0;
        for(float r:outer) widest=std::max(widest,r);
        for(int i=0;i<vr::GrenadeShape::kBands;i++) if(outer[size_t(i)]<widest*.7f) filled&=~(1<<i);
        if(filled) {
            for(int i=0;i<vr::GrenadeShape::kBands;i++) if(!(filled>>i&1)) {
                outer[size_t(i)]=widest;
                for(int d=1;d<vr::GrenadeShape::kBands;d++) {
                    if(i-d>=0 && (filled>>(i-d)&1)) {outer[size_t(i)]=outer[size_t(i-d)];break;}
                    if(i+d<vr::GrenadeShape::kBands && (filled>>(i+d)&1)) {outer[size_t(i)]=outer[size_t(i+d)];break;}
                }
            }
            shape.radius=outer;shape.widest=widest;
        }
        CapSuppressor(mesh);
    }
    std::string radii;
    for(float r:shape.radius) radii+=std::to_string(int(std::lround(r*1000)))+" ";
    if(vr::DebugLog()) LOGR("VR suppressor: mesh at %08X, %zu vertices, %.1f cm along its Z (%.1f to %.1f), %.1f by %.1f cm across, axis at "
         "(%.1f,%.1f) cm, widest radius %.1f cm%s; radius along it, mm: %s",mesh,points.size(),size.y*100,shape.low.y*100,
         shape.high.y*100,size.x*100,size.z*100,shape.centre.x*100,shape.centre.z*100,shape.widest*100,
         shape.valid ? "":" (not taken for a tube)",radii.c_str());
    return shape;
}
// Where a hand grenade is drawn and thrown from: where the posed fist holds it, else GrenadeInHand's place.
static vr::Pose HeldGrenadePose(const vr::HandGrenade& grenade) {
    if(!grenade_origin_known || !grenade.hand.valid) return grenade.pose;
    vr::Vec3 origin=vr::LeftHanded() ? vr::Vec3{-grenade_origin.x,grenade_origin.y,grenade_origin.z}:grenade_origin;
    return vr::Attach(grenade.hand,{{},origin,true});
}
static void HandGrenades(X86Context& ctx,uint32_t player,const vr::HandGrenade& hand,bool playing) {
    auto& count=G<uint16_t>(player+kGrenadeCount);
    if(hand.taken && vr::DebugLog()) LOGR("VR grenade: taken from the chest (%u in all)",count);
    if(hand.put_back && vr::DebugLog()) LOGR("VR grenade: put back on the chest");
    if(!hand.thrown) return;
    vr::Pose from=HeldGrenadePose(hand);
    vr::Matrix world,ahead;vr::Pose moved=from;moved.position=moved.position+hand.velocity;
    if(!playing || !count || !VrPose(player,from,world) || !VrPose(player,moved,ahead)) {
        if(vr::DebugLog()) LOGR("VR grenade: let go, but none thrown (%s)",count ? "not in play":"none left");return;
    }
    vr::Vec3 velocity=vr::Position(ahead)-vr::Position(world);
    // Thrown at the size it was drawn in the hand. The grenade keeps the matrix it is spawned with: its physics
    // (sub_001E4840) turns it by the spin and moves only its position.
    ScaleRotation(world,vr::kGrenadeScale);
    if(!SpawnGrenade(ctx,player,world,velocity)) return;
    if(!infinite_ammo) count--;
    // The throw's sound, as the THROW event plays it after the spawn (sub_00150230 on the sound bank's owner).
    uint32_t sounds=R32(0x2D0D60),bank=sounds ? R32(sounds+0xD3C8):0,owner=bank ? R32(bank+0xC):0;
    if(owner) {auto saved=ctx;ctx.eax=owner;CallGuest(ctx,0x150230,{});ctx=saved;}
    if(vr::DebugLog()) LOGR("VR grenade: thrown at %.1f m/s (hand %.1f,%.1f,%.1f; world %.1f,%.1f,%.1f), %u left",hand.velocity.Length(),
         hand.velocity.x,hand.velocity.y,hand.velocity.z,velocity.x,velocity.y,velocity.z,count);
}
// The grenade mesh's parts queued at `pose`, as sub_001D25D0 queues a suppressor's: lit as the first-person gun is
// (player+0x2C8), `scale` times the game's size. The queue keeps a pointer to the matrix, so `matrix` stays as
// written until the next frame.
static void DrawGrenade(X86Context& ctx,uint32_t player,uint32_t mesh,uint32_t matrix,const vr::Pose& pose,float scale=1) {
    vr::Matrix world;
    if(!VrPose(player,pose,world)) return;
    ScaleRotation(world,scale);
    uint32_t parts=R32(mesh+0x1C),pairs=R32(mesh+0x20),materials=R32(mesh+0x38),data=R32(mesh+0x40),queues=R32(0x2D67F4);
    uint32_t count=R32(mesh+0x24);
    if(!parts || !pairs || !queues || count>64) return;
    std::memcpy(HostPtr(matrix),world.m.data(),64);
    for(uint32_t i=0;i<count;i++) {
        uint32_t part=parts+i*0x1C,pair=pairs+i*6;
        auto saved=ctx;
        ctx.ecx=queues+G<uint8_t>(part+0x19)*24+0xCA6C;ctx.edx=matrix;
        ctx.esi=materials+uint32_t(int32_t(G<int16_t>(pair)));ctx.xmm[0].f[0]=0;
        CallGuest(ctx,0x15A820,{part,data+uint32_t(int32_t(G<int16_t>(pair+2))),player+0x2C8});
        ctx=saved;
    }
}
static void VrDrawGrenades(X86Context& ctx,uint32_t player) {
    static const uint32_t hand_matrix=mem::AllocSystem(64,16),chest_matrix=mem::AllocSystem(64,16);
    uint32_t manager=R32(kGrenadeManager),mesh=manager ? R32(manager+kGrenadeMesh):0,world=R32(kWorld);
    if(!mesh || !world || player!=world+kWorldPlayer) return;
    auto gun=vr::ReadWeapon();
    uint32_t count=G<uint16_t>(player+kGrenadeCount);
    if(!count) return;
    // The chest stays empty while a grenade is in the hand: the next one shows there once this one is thrown, if
    // any are left, or put back.
    if(gun.grenade.held) DrawGrenade(ctx,player,mesh,hand_matrix,HeldGrenadePose(gun.grenade),vr::kGrenadeScale);
    else if(gun.grenade.chest.valid) DrawGrenade(ctx,player,mesh,chest_matrix,gun.grenade.chest,vr::kGrenadeScale);
}

// The game fits and takes off a suppressor in its first-person animation events (sub_001E8830:
// 0x7DB30CD0 and 0x7DB30BA2 with 0xB796AC6F): sub_001C29A0 with the weapon and whether it is fitted,
// then the weapon's flag (+0x108). Its own button (the pad's Y, sub_001BB2F0) plays those animations
// only for the types the player has a suppressor for: a byte per type in the inventory's table
// (weapon+0xFC is the inventory, its +0x14 the table), set for the Glock and SM3 (MAC 10) that come with one
// and for a gun once its suppressor is picked up, like the AK's on level 2. The player draws it from
// its attachment model (+0x26C) while +0x3A5 is set.
static uint32_t SuppressorOwned(uint32_t inventory,uint32_t type) {
    uint32_t count,owned=inventory ? R32(inventory+0x14) : 0;
    WeaponTypes(count);
    return owned && type<count ? owned+type : 0;
}
static bool TakesSuppressor(uint32_t player,uint32_t weapon) {
    uint32_t owned=SuppressorOwned(R32(weapon+0xFC),G<uint8_t>(weapon));
    return owned && G<uint8_t>(owned) && G<uint8_t>(player+0x3A5) && R32(player+0x26C);
}
static void FitSuppressor(X86Context& ctx,uint32_t weapon,bool fitted) {
    uint32_t eax=ctx.eax,edx=ctx.edx;ctx.eax=weapon;ctx.edx=fitted;
    CallGuest(ctx,0x1C29A0,{});ctx.eax=eax;ctx.edx=edx;
    G<uint8_t>(weapon+0x108)=fitted;
}

// AI target lists refer to the 32 entries at manager+0xFAC. Only kind
// zero holds an actor pointer. Match the live player, never a reused slot.
static bool IsPlayerTarget(uint32_t slot) {
    if(slot>=32) return false;
    uint32_t manager=R32(0x2D1988),world=R32(kWorld);
    if(!manager || !world) return false;
    uint32_t entry=manager+0xFAC+slot*12;
    return !R32(entry+4) && R32(entry+8)==world+kWorldPlayer;
}

// Both direct and shared target acquisition use this insertion routine.
// Return the same failure as a rejected candidate (1A7A81).
X86_EXTERN_FUNC(__imp__sub_001A7930);
X86_FUNC(sub_001A7930) {
    if(invisible && IsPlayerTarget(R32(ctx.esp+8))) {Return(ctx,0xFFFFFFFFu,3);return;}
    __imp__sub_001A7930(ctx,base);
}

// Before the AI scores its three candidates, forget an existing player
// target through the game's removal path. This also releases an active
// attack and notifies the controller without clearing other targets.
X86_EXTERN_FUNC(__imp__sub_001AEF40);
X86_FUNC(sub_001AEF40) {
    if(invisible) {
        uint32_t targets=R32(ctx.esp+4);
        for(uint32_t i=0;i<3;i++) {
            uint32_t slot=R32(targets+i*0x60);
            if(!IsPlayerTarget(slot)) continue;
            auto saved=ctx;
            ctx.esi=targets;ctx.edx=slot;
            CallGuest(ctx,0x1A78E0,{});
            ctx=saved;
            break;
        }
    }
    __imp__sub_001AEF40(ctx,base);
}

// All five player damage handlers check +0x8F2 before subtracting health or
// dispatching death. Use the game's protected path (including its hit feedback)
// for this call only, leaving scripted protection and current health intact.
static void PlayerDamage(X86Context& ctx,uint8_t* base,uint32_t player,void (*original)(X86Context&,uint8_t*)) {
    if(!debug_no_damage || !player || player!=R32(kWorld)+kWorldPlayer) {
        original(ctx,base);
        return;
    }
    auto& protected_flag=G<uint8_t>(player+0x8F2);
    uint8_t saved=protected_flag;
    protected_flag=1;
    original(ctx,base);
    protected_flag=saved;
}
X86_EXTERN_FUNC(__imp__sub_001ED1E0);
X86_FUNC(sub_001ED1E0) { PlayerDamage(ctx,base,ctx.esi,__imp__sub_001ED1E0); }
X86_EXTERN_FUNC(__imp__sub_001ED2B0);
X86_FUNC(sub_001ED2B0) { PlayerDamage(ctx,base,ctx.ecx,__imp__sub_001ED2B0); }
X86_EXTERN_FUNC(__imp__sub_001ED5D0);
X86_FUNC(sub_001ED5D0) { PlayerDamage(ctx,base,ctx.ecx,__imp__sub_001ED5D0); }
X86_EXTERN_FUNC(__imp__sub_001ED700);
X86_FUNC(sub_001ED700) { PlayerDamage(ctx,base,ctx.ecx,__imp__sub_001ED700); }
X86_EXTERN_FUNC(__imp__sub_001ED990);
X86_FUNC(sub_001ED990) { PlayerDamage(ctx,base,ctx.ecx,__imp__sub_001ED990); }

// Only the NPC bullet handler's lethal-hit check (1E78A4). ESI is the
// shooter, and the damage after armour and scripted immunity is at ESP+20
// before the call. Leave blocked hits and all other uses of this test alone.
X86_EXTERN_FUNC(__imp__sub_00013FF0);
X86_FUNC(sub_00013FF0) {
    if(one_hit_kill && R32(ctx.esp)==0x1E78A9 && ctx.esi==ctx.eax && G<float>(ctx.esp+0x24)>0) {
        Return(ctx,1,0);
        return;
    }
    __imp__sub_00013FF0(ctx,base);
}

// Both VR strikes reach the NPC melee handler through 1C2966. It ignores
// the damage argument and computes its own 50/100 points. Let it perform
// the hit checks and death animation, restoring health if the hit was blocked.
X86_EXTERN_FUNC(__imp__sub_001DFA90);
X86_FUNC(sub_001DFA90) {
    uint32_t target=ctx.ecx;
    if(!one_hit_kill || R32(ctx.esp+0x10)!=R32(kWorld)+kWorldPlayer ||
       R32(target+0xC4)!=1 || !R32(target+0x39C) || G<uint8_t>(target+0x3B0)) {
        __imp__sub_001DFA90(ctx,base);
        return;
    }
    auto& health=G<float>(target+0x2F0);
    float saved=health;
    if(saved>1.f) health=1.f;
    __imp__sub_001DFA90(ctx,base);
    if(saved>1.f && health==1.f) health=saved;
}

// The delayed blast dispatch at 1CE80F passes the attenuated damage in
// argument 3 and credit in argument 6. Direct player hits carry 3, and
// exploding props propagate 2 (1E416B, 1E543B). Keep native cover checks.
X86_EXTERN_FUNC(__imp__sub_001DF830);
X86_FUNC(sub_001DF830) {
    if(one_hit_kill && R32(ctx.esp)==0x1CE812 && R32(ctx.ecx+0xC4)==1) {
        uint32_t credit=R32(ctx.esp+0x18);
        auto& damage=G<float>(ctx.esp+0xC);
        if((credit==2 || credit==3) && damage>0)
            damage=std::max(damage,G<float>(ctx.ecx+0x2F0));
    }
    __imp__sub_001DF830(ctx,base);
}

// The held gun's magazine filled, and its ammunition up to three magazines (at most 999), as a given gun's.
static void Refill(uint32_t player,uint32_t weapon) {
    uint32_t magazine=R32(weapon+0xF4),data=magazine ? R32(magazine+8) : 0;
    if(!data) return;
    uint32_t capacity=R32(data+0x60),ammo=R32(data+0x64);
    G<uint16_t>(magazine+0x18)=uint16_t(capacity);
    if(ammo<10) G<uint16_t>(player+0x278+ammo*2)=uint16_t(std::max<uint32_t>(G<uint16_t>(player+0x278+ammo*2),std::min(capacity*3,999u)));
    LOGR("VR debug: refilled to %u",capacity);
}
static bool WantSilver(uint32_t world) {
    int s=debug_silver;return s>=0 ? s!=0 : (world && G<uint8_t>(world+0x5CB0)!=0);
}
static std::string SilverWeaponName(const std::string& base) {
    static const std::pair<const char*,const char*> kBaseToSilver[]={
        {"BG1_PST","BG1_PS5"},{"BG1_GK1","BG1_GK5"},{"BG1_SHG","BG1_SH5"},{"BG1_RM1","BG1_RM5"},
        {"BG1_SMG","BG1_SM5"},{"BG1_MP1","BG1_MP5"},{"BG1_SM3","BG1_MC5"},{"BG1_P90","BG1_P95"},
        {"BG1_AK1","BG1_AK5"},{"BG1_ASR","BG1_AS5"},{"BG1_M16","BG1_M45"},{"BG1_SNR","BG1_SN5"},
        {"BG1_HVY","BG1_HV5"},{"BG1_MGN","BG1_MG5"}};
    for(const auto& [reg,sil]:kBaseToSilver) if(base==reg) return sil;
    return base;
}
X86_EXTERN_FUNC(__imp__sub_001D4F30);
X86_FUNC(sub_001D4F30) {
    if(restreaming_silver && R32(ctx.esp)==0x1F084Cu) {Return(ctx,0,2);return;}
    int forced=debug_silver;uint32_t world=R32(kWorld);
    if(forced<0 || !world) {__imp__sub_001D4F30(ctx,base);return;}
    uint8_t was=G<uint8_t>(world+0x5CB0);G<uint8_t>(world+0x5CB0)=uint8_t(forced);
    __imp__sub_001D4F30(ctx,base);
    G<uint8_t>(world+0x5CB0)=was;
}
// Apply queued requests once play resumes and any requested gun has arrived.
static void ApplyDebug(X86Context& ctx,uint32_t player,uint32_t weapon,bool immersive) {
    if(!immersive || !weapon) {restreaming_silver=false;return;}
    int suppressor=debug_suppressor.exchange(-1);
    if(uint32_t owned=suppressor>=0 ? SuppressorOwned(player+0x278,uint32_t(suppressor/2)) : 0) {
        bool has=suppressor%2;G<uint8_t>(owned)=has;
        if(!has && G<uint8_t>(weapon)==suppressor/2 && G<uint8_t>(weapon+0x108)) FitSuppressor(ctx,weapon,false);
        LOGR("VR debug: %s suppressor %s",WeaponTypeName(uint32_t(suppressor/2)).c_str(),has ? "given" : "taken away");
    }
    if(debug_gun<0 && !R32(player+0x278+0x38) && debug_refill.exchange(false)) Refill(player,weapon);
    bool swap_silver=false;
    if(debug_gun<0 && !R32(player+0x278+0x38) && debug_silver>=0) {
        uint32_t world=R32(kWorld),type=G<uint8_t>(weapon);
        std::string base_name=WeaponTypeName(type);
        std::string wanted=WantSilver(world) ? SilverWeaponName(base_name) : base_name;
        uint32_t streamer=R32(0x2D12D8),count=0,entries=WeaponTypes(count);
        if(!wanted.empty() && DecodeWeapon(weapon)!=wanted && world && streamer && entries && type<count) {
            swap_silver=true;restreaming_silver=true;
            auto saved=ctx;
            uint8_t was=G<uint8_t>(world+0x5CB0);G<uint8_t>(world+0x5CB0)=uint8_t(WantSilver(world));
            ctx.eax=streamer;
            uint32_t ready=CallGuest(ctx,0x1D4F30,{R32(entries+type*0x20),R32(entries+type*0x20+4)});
            G<uint8_t>(world+0x5CB0)=was;
            if((ready&0xFF)!=0) {
                uint32_t inventory=player+0x278;
                ctx.eax=streamer;CallGuest(ctx,0x1CBF40,{player,uint32_t(G<uint8_t>(inventory+0x43))});
                W32(inventory+0x28,weapon);G<uint8_t>(inventory+0x45)=0;G<uint8_t>(inventory+0x46)=0;
                ctx.esi=inventory;CallGuest(ctx,0x1D3A70,{});
                if(R32(weapon+0xD8)==9) {
                    static const uint32_t request=mem::AllocSystem(20);
                    std::memset(HostPtr(request),0,20);W32(request,6);
                    ctx.ecx=R32(player+0x328);ctx.eax=request;CallGuest(ctx,0x17F270,{});
                    if(R32(weapon+0xD8)==9) W32(weapon+0xD8,0);
                }
                restreaming_silver=false;
                LOGR("VR debug: %s -> %s",base_name.c_str(),wanted.c_str());
            }
            ctx=saved;
        }
    }
    if(!swap_silver) restreaming_silver=false;
}

// The held gun when the game is being played, for the debug rows read from the menu.
static uint32_t HeldWeapon() {
    uint32_t world=R32(kWorld),player=world ? world+kWorldPlayer : 0;
    if(!world || R32(world+0x5AE0)!=0x1C || R32(player+0xC4)!=2) return 0;
    uint32_t weapon=R32(player+0x29C);
    return weapon && R32(weapon+0xF0)==player ? weapon : 0;
}
// The guns' names in the type table, as the game's own text names them (its pickups, unlocks and intel: "MAC 10
// Suppressor", "black intel: the walther 2000 has two levels of zoom").
static std::string GunName(uint32_t type) {
    static const std::pair<const char*,const char*> names[]={{"BG1_PST","DC3 ELITE"},{"BG1_GK1","GLOCK"},
        {"BG1_SHG","SPAS-12"},{"BG1_RM1","REMINGTON 870"},{"BG1_SMG","UZI"},{"BG1_MP1","MP5"},{"BG1_SM3","MAC 10"},
        {"BG1_P90","P90"},{"BG1_AK1","AK47"},{"BG1_ASR","G36C"},{"BG1_M16","M16"},{"BG1_BNS","M16A2"},
        {"BG1_SNR","WALTHER 2000"},{"BG1_HVY","M249"},{"BG1_MGN","MAGNUM"},{"BG1_RPG","RPG"},{"BG1_GRL","M203"}};
    std::string code=WeaponTypeName(type);
    for(auto& [key,name]:names) if(code==key) return name;
    return code;
}
static int SelectedDebugGun() {
    uint32_t count;
    if(!WeaponTypes(count) || !count) return -1;
    int selected=debug_selected_gun;
    if(selected<0 || uint32_t(selected)>=count) {
        uint32_t held=HeldWeapon();
        selected=held ? G<uint8_t>(held):0;
        if(uint32_t(selected)>=count) selected=0;
        debug_selected_gun=selected;
    }
    return selected;
}
std::string debug::Gun(int step) {
    uint32_t count;
    if(!WeaponTypes(count) || !count) return "NONE";
    int gun=debug_gun;
    if(step) {
        gun=(gun+1+step+int(count)+1)%(int(count)+1)-1;
        debug_gun=gun;
    }
    return gun<0 ? "NONE":GunName(uint32_t(gun));
}
std::string debug::WeaponCycle(int step) {
    bool on=vr::WeaponCycleEnabled();
    if(step) {on=!on;vr::SetWeaponCycle(on);}
    return on ? "ON" : "OFF";
}
std::string debug::Silver(int step) {
    bool on=WantSilver(R32(kWorld));
    if(step) {on=!on;debug_silver=on ? 1:0;}
    return on ? "ON" : "OFF";
}
std::string debug::RecoilGun(int step) {
    int gun=SelectedDebugGun();
    if(gun<0) return "NO GUN";
    uint32_t count;WeaponTypes(count);
    if(step) debug_selected_gun=gun=(gun+step%int(count)+int(count))%int(count);
    return GunName(uint32_t(gun));
}
std::string debug::Recoil(RecoilValue value,int step) {
    char text[32]{};
    auto shared=vr::GetSharedRecoil();
    // Round only on a deliberate step, preserving the exact original radians/metres at startup.
    auto adjust=[&](float current,float unit,int low,int high) {
        return step ? float(std::clamp(int(std::lround(current/unit))+step,low,high))*unit:current;
    };
    if(value==RecoilValue::TwoHand || value==RecoilValue::Cap) {
        if(value==RecoilValue::TwoHand) {
            shared.two_hand=adjust(shared.two_hand,.05f,0,20);
            std::snprintf(text,sizeof text,"%.0f%%",shared.two_hand*100);
        } else {
            shared.cap=adjust(shared.cap,.1f,10,50);
            std::snprintf(text,sizeof text,"%.1fx",shared.cap);
        }
        if(step) vr::SetSharedRecoil(shared);
    } else {
        int gun=SelectedDebugGun();
        if(gun<0) return "NO GUN";
        auto name=WeaponTypeName(uint32_t(gun));auto recoil=vr::GetWeaponRecoil(name);
        switch(value) {
        case RecoilValue::Lift:
            recoil.turn=adjust(recoil.turn,.25f/57.29578f,0,120);
            std::snprintf(text,sizeof text,"%.2f DEG",recoil.turn*57.29578f);break;
        case RecoilValue::Pushback:
            recoil.back=adjust(recoil.back,.001f,0,150);
            std::snprintf(text,sizeof text,"%.1f CM",recoil.back*100);break;
        case RecoilValue::Speed:
            recoil.speed=adjust(recoil.speed,1.f,5,100);
            std::snprintf(text,sizeof text,"%.0f",recoil.speed);break;
        default: break;
        }
        if(step) vr::SetWeaponRecoil(name,recoil);
    }
    return text;
}
std::string debug::ResetGunRecoil(int step) {
    int gun=SelectedDebugGun();
    if(gun<0) return "NO GUN";
    if(step) vr::ResetWeaponRecoil(WeaponTypeName(uint32_t(gun)));
    return "RESET";
}
std::string debug::ResetSharedRecoil(int step) {
    if(step) vr::SetSharedRecoil({});
    return "RESET";
}
// for the gun about to be given, else the held one
std::string debug::Suppressor(int step) {
    uint32_t weapon=HeldWeapon();
    int gun=debug_gun;uint32_t type=gun>=0 ? uint32_t(gun) : weapon ? G<uint8_t>(weapon) : 0;
    uint32_t owned=weapon ? SuppressorOwned(R32(weapon+0xFC),type) : 0;
    if(!owned) return "NO GUN";
    int asked=debug_suppressor;
    bool has=asked>=0 && uint32_t(asked/2)==type ? asked%2 : G<uint8_t>(owned)!=0;
    if(step) {has=!has;debug_suppressor=int(type*2+has);}
    return has ? "ON" : "OFF";
}
std::string debug::Refill(int step) {
    if(step) debug_refill=true;
    return debug_refill ? "ON RESUME" : "FILL";
}
static std::string CheatToggle(std::atomic<bool>& enabled,int step) {
    if(step) enabled=!enabled;
    return enabled ? "ON" : "OFF";
}
std::string debug::Invisible(int step) {return CheatToggle(invisible,step);}
std::string debug::NoDamage(int step) {return CheatToggle(debug_no_damage,step);}
std::string debug::InfiniteAmmo(int step) {return CheatToggle(infinite_ammo,step);}
std::string debug::InfiniteMag(int step) {return CheatToggle(infinite_mag,step);}
std::string debug::OneHitKill(int step) {return CheatToggle(one_hit_kill,step);}
std::string debug::Flourishes(int step) {
    if(step) debug_no_flourishes=!debug_no_flourishes;
    return debug_no_flourishes ? "ON" : "OFF";
}
std::string debug::Smoothing(int step) {
    if(step) vr::SetAimSmoothing(!vr::AimSmoothing());
    return vr::AimSmoothing() ? "ON" : "OFF";
}
std::string debug::DebugLog(int step) {
    bool on=vr::DebugLog();
    if(step) {on=!on;vr::SetDebugLog(on,(app::ExeDir()/"recordings").string());}
    return on ? "ON" : "OFF";
}

// Opt-in showcase shortcut (VR DEBUG -> WEAPON CYCLE): Y cycles through all 17 weapons in campaign unlock order
// (Right Grip + Y steps backwards), giving each gun with its suppressor unattached on the chest.
static void StepWeaponCycle(X86Context& ctx,uint32_t player,uint32_t weapon,bool immersive,const vr::Tracking& tracking) {
    static constexpr const char* kShowcaseOrder[]={
        "BG1_PST","BG1_SHG","BG1_AK1","BG1_SMG","BG1_RPG",
        "BG1_GK1","BG1_SNR","BG1_GRL","BG1_ASR","BG1_MGN",
        "BG1_P90","BG1_MP1","BG1_M16","BG1_SM3","BG1_RM1",
        "BG1_HVY","BG1_BNS",
    };
    constexpr int kCount=int(std::size(kShowcaseOrder));
    static bool prev_y=false;
    static int cycle_equip_type=-1;
    bool y_down=immersive && tracking.active && tracking.focused && tracking.hands[0].secondary && tracking.hands[0].squeeze<.8f;
    bool y_pressed=y_down && !prev_y;
    prev_y=y_down;
    if(!vr::WeaponCycleEnabled() || !immersive) {cycle_equip_type=-1;return;}
    uint32_t inventory=player+0x278;
    bool busy=R32(inventory+0x38)!=0 || debug_gun>=0;
    if(cycle_equip_type>=0 && weapon && !busy && G<uint8_t>(weapon)==uint8_t(cycle_equip_type)) {
        if(G<uint8_t>(weapon+0x108)) FitSuppressor(ctx,weapon,false);
        if(uint32_t launcher=R32(weapon+0xF8);launcher && R32(launcher+0x14)<3) W32(launcher+0x14,3);
        cycle_equip_type=-1;
    }
    if(!y_pressed || !weapon || busy) return;
    int dir=tracking.hands[vr::DominantHand()].squeeze>.65f ? -1:1;
    std::string cur=WeaponTypeName(G<uint8_t>(weapon));
    int next_idx=dir>0 ? 0:kCount-1;
    for(int i=0;i<kCount;i++) {
        if(cur==kShowcaseOrder[i]) {next_idx=(i+dir+kCount)%kCount;break;}
    }
    uint32_t count=0,type=0;
    if(!WeaponTypes(count)) return;
    while(type<count && WeaponTypeName(type)!=kShowcaseOrder[next_idx]) type++;
    if(type>=count) return;
    if(uint32_t owned=SuppressorOwned(inventory,type)) G<uint8_t>(owned)=1;
    debug_gun=int(type);
    cycle_equip_type=int(type);
    LOGR("VR debug: weapon cycle -> %s (%d/%d)",GunName(type).c_str(),next_idx+1,kCount);
}

void VrTick(X86Context& ctx) {
    // VR SETTINGS: the body tracker runs while the body is shown and BODY TRACKING is LOW or HIGH.
    vr::WantBodyTracking(Opt().vr_player_body && Opt().vr_body_tracking>0);
    vr::WantHighFidelityBody(Opt().vr_body_tracking>=2);
    {
        auto tracking=vr::ReadGameTracking();
        g_body_tracking_unsupported=tracking.active && !tracking.body.offered;
        g_body_fidelity_fixed=tracking.active && tracking.body.offered && !tracking.body.fidelity_offered;
    }
    uint32_t world=R32(kWorld),player=world ? world+kWorldPlayer : 0;
    uint32_t state=world ? R32(world+0x5AE0) : 0;
    bool playing=world && state==0x1C && R32(player+0xC4)==2;
    uint32_t weapon=playing ? R32(player+0x29C) : 0;
    if(weapon && R32(weapon+0xF0)!=player) weapon=0;
    uint32_t ui=R32(kUi);std::string page=ui ? ReadCString(ui+kPageName,64) : "";
    bool immersive=playing && page.empty();
    // each change of presentation, with the world and player states and the menu page behind it
    static std::string last_scene;
    uint32_t player_state=world ? R32(player+0xC4) : 0;
    std::string scene=std::to_string(immersive)+" "+std::to_string(state)+" "+std::to_string(player_state)+" "+page;
    if(scene!=last_scene) {
        last_scene=scene;
        LOGR("VR scene: %s (world state %X, player state %u, page '%s')",immersive ? "immersive" : "screen",state,
             player_state,page.c_str());
    }
    vr::SetGameplay(immersive,weapon);
    // A restart or a death loads the level again, as a start from the menu does: the head is forgotten there too.
    if(state!=0x1C) {
        vr::ResetGameHead();level_first_command=true;
        if(!world) stock_meshes.clear();
        widened_apertures.clear();sight_cache={};aperture_cache={};
    }
    if(immersive && weapon) GiveWeapon(player);
    if(playing) ApplyDebug(ctx,player,weapon,immersive);
    uint32_t magazine=weapon ? R32(weapon+0xF4) : 0;
    uint32_t data=magazine ? R32(magazine+8) : 0;
    uint32_t type=data ? R32(data+0x64) : 0;
    uint32_t clip=magazine ? G<uint16_t>(magazine+0x18) : 0;
    uint32_t reserve=data && type<10 ? G<uint16_t>(player+0x278+type*2) : 0;
    std::string name=weapon ? DecodeWeapon(weapon) : "";
    // An underbarrel launcher (weapon+0xF8) counts its shells at its +0x14.
    uint32_t launcher=weapon ? R32(weapon+0xF8) : 0;
    vr::Ammunition ammo{int(clip),int(reserve),data ? int(R32(data+0x60)) : 0,launcher ? int(R32(launcher+0x14)) : -1,
                        world ? int(G<uint16_t>(player+kGrenadeCount)) : 0};
    auto tracking=vr::LatchGameTracking();
    vr::RecordTracking(tracking);
    static vr::SlowMotion slow;
    auto now=vr::SlowMotion::Clock::now();
    int turn=vr::TurnHand();
    bool in_game=immersive && tracking.active && tracking.focused && tracking.head.valid && !app::MenuOpen();
    if(slow.Update(now,vr::slow_motion_quarters,in_game,tracking.hands[turn].stick_click))
        vr::RequestHaptic(turn,.3f,.045f);
    vr::gameplay_rate.store(slow.Rate(now),std::memory_order_relaxed);
    StepWeaponCycle(ctx,player,weapon,immersive,tracking);
    // The level can begin drawing its first gun before immersive play starts.
    // Finish that one in-progress draw when VR takes over, rather than replaying
    // it each tick or leaving its original animation running behind the rig.
    static bool was_vr_scene=false;
    bool vr_scene=immersive && tracking.active;
    if(vr_scene && !was_vr_scene && weapon && R32(weapon+0xD8)==9) {
        static const uint32_t request=mem::AllocSystem(20);
        std::memset(HostPtr(request),0,20);W32(request,6);
        auto saved=ctx;ctx.ecx=R32(player+0x328);ctx.eax=request;
        CallGuest(ctx,0x17F270,{});ctx=saved;
    }
    was_vr_scene=vr_scene;
    auto interaction_tracking=tracking;interaction_tracking.focused=tracking.focused && immersive;
    vr::Suppressor suppressor{weapon && TakesSuppressor(player,weapon),weapon && G<uint8_t>(weapon+0x108)!=0};
    if(suppressor.available && SuppressorShape(player).valid) suppressor.radius=SuppressorShape(player).widest;
    bool can_supply=immersive && tracking.active && data && type<10 && ammo.capacity>0 && ammo.capacity<=500;
    bool keep_reserves=immersive && tracking.active && infinite_ammo;
    // The chest and native throw button share this inventory count.
    if(keep_reserves && !ammo.grenades) {
        ammo.grenades=1;
        G<uint16_t>(player+kGrenadeCount)=1;
    }
    bool keep_loaded=can_supply && infinite_mag;
    auto interaction=vr::UpdateWeapon(weapon,name,interaction_tracking,ammo,suppressor,
                                      VrVestItems(player,suppressor.radius),keep_loaded,can_supply && keep_reserves);
    aim_dot_colour=kNeutralReticle;
    if(Opt().vr_aim_dot && immersive && weapon && tracking.active && tracking.focused)
        aim_dot_distance=AimRayDistance(ctx,world,player);
    // Removing the draw must not let a held trigger fire before VR has latched
    // this weapon's ammo and shooting palm. This is pose readiness, not a timer.
    if(!playing) {equipped_pose={};equip_wait_weapon=0;}
    else if(weapon==equip_wait_weapon && R32(kNativeFrame)!=equip_wait_frame &&
            ((interaction.profile.registered && interaction.profile.support_ready) || interaction.profile.pistol_grasp.enabled)) equip_wait_weapon=0;
    if(immersive && weapon && (suppressor.fit || suppressor.remove)) {
        FitSuppressor(ctx,weapon,suppressor.fit);
        if(vr::DebugLog()) LOGR("VR suppressor %s by hand",suppressor.fit ? "fitted" : "taken off");
    }
    if(immersive && weapon) PlayReloadSounds(ctx,name,interaction.sounds,interaction.launcher_sounds,R32(player+0x328));
    if(immersive && weapon) RevolverShot(player,weapon,interaction);
    if(immersive && weapon && tracking.active) CutFlourish(player);
    // Each first-person clip the gun starts, so one that shouldn't play can be named from the log.
    if(immersive && weapon) {
        static std::string last_clip;uint32_t anim=R32(player+0x328);
        std::string clip=anim ? ReadCString(anim+0x5C,13):"";
        if(clip!=last_clip) {
            if(vr::DebugLog()) LOGR("VR clip: %s (%s, weapon state %u, %s, %d loaded, trigger %.2f, A %d)",clip.c_str(),name.c_str(),R32(weapon+0xD8),
                vr::PhaseName(interaction.phase),interaction.ammo.loaded,tracking.hands[vr::DominantHand()].trigger,int(tracking.hands[vr::DominantHand()].primary));
            last_clip=clip;
        }
    }
    if(immersive && weapon && interaction.shell_out) ThrowOut(ctx,player,weapon);
    static uint32_t punches_seen=0,gun_strikes_seen=0;
    bool can_strike=immersive && weapon && tracking.active && R32(weapon+0xD8)!=0x1C;
    if(interaction.punches!=punches_seen) {
        punches_seen=interaction.punches;
        if(can_strike) Strike(ctx,player,weapon,interaction.punch,1<<vr::OffHand(),"punch");
    }
    if(interaction.gun_strikes!=gun_strikes_seen) {
        gun_strikes_seen=interaction.gun_strikes;
        // A gun held in both hands buzzes both.
        if(can_strike) Strike(ctx,player,weapon,interaction.gun_strike,interaction.two_handed ? 3:(1<<vr::DominantHand()),"gun strike");
    }
    HandGrenades(ctx,player,interaction.grenade,immersive && playing);
    vr::SetScope(immersive && weapon ? vr::Scope(interaction,tracking.head,g_zoom) : vr::ScopeView{});
    {
        vr::OpenSide side=immersive && weapon ? vr::OpenSidePlane(interaction) : vr::OpenSide{};
        uint32_t mesh=side.valid && R32(player+0x320) ? R32(R32(player+0x320)) : 0;
        uint32_t num_parts=mesh ? R32(mesh+0x24) : 0;
        bool lh=vr::LeftHanded();
        auto part_vb=[&](uint32_t p) {return mem::VirtualFromPhysical(R32(R32(mesh+0x1C)+p*28+4));};
        // The special part's geometry never changes, so its ammo split is read once per gun.
        static uint32_t kept_for=0,kept_count=0;static uint64_t kept_generation=0;
        static std::shared_ptr<const std::vector<uint16_t>> kept,only_ammo,only_magazine;
        int split_part=interaction.profile.open_part>=0 ? interaction.profile.open_part:
            (!lh ? interaction.profile.mirrored_part:-1);
        uint32_t split_vb=(mesh && split_part>=0 && uint32_t(split_part)<num_parts) ? part_vb(uint32_t(split_part)):0;
        if(split_vb && (split_vb!=kept_for || interaction.generation!=kept_generation)) {
            std::vector<uint16_t> ammo_triangles,magazine_triangles;
            kept_for=split_vb;kept_generation=interaction.generation;
            kept=std::make_shared<const std::vector<uint16_t>>(WithoutAmmo(mesh,uint32_t(split_part),kept_count,ammo_triangles,
                magazine_triangles,interaction.profile.cover));
            only_ammo=std::make_shared<const std::vector<uint16_t>>(std::move(ammo_triangles));
            only_magazine=std::make_shared<const std::vector<uint16_t>>(std::move(magazine_triangles));
            if(vr::DebugLog()) LOGR("VR open side: %u of the part's %u indices kept without its ammunition, %u on it, %u on a magazine",
                unsigned(kept->size()),kept_count,unsigned(only_ammo->size()),unsigned(only_magazine->size()));
        }
        bool own_mirror=interaction.profile.mirror_magazine;
        bool inserted=vr::PresentAmmo(interaction)==vr::AmmoPresentation::Inserted;
        if(side.valid && mesh) {
            if(!lh) {
                if(split_vb) {
                    auto& mp=side.parts[side.part_count++];
                    mp.vertices=split_vb;mp.replace=interaction.profile.open_part<0;
                    if(!kept->empty() && (own_mirror || !inserted)) {
                        mp.kept=kept;mp.count=kept_count;
                        if(mp.replace) mp.ammo=only_ammo;
                        if(own_mirror && side.magazine_valid && !only_magazine->empty()) mp.magazine=only_magazine;
                    }
                }
            } else {
                for(uint32_t p=0;p<num_parts && side.part_count<side.parts.size();p++) {
                    // AK1's gun part is already left-handed natively: leave it unmirrored while mirroring its arms.
                    if(int(p)==interaction.profile.mirrored_part) continue;
                    uint32_t vb=part_vb(p);
                    if(!vb) continue;
                    auto& mp=side.parts[side.part_count++];
                    mp.vertices=vb;
                    if(int(p)==interaction.profile.open_part) {
                        mp.replace=false;
                        if(!kept->empty()) {
                            if(own_mirror && inserted) {
                                // HVY inserted: draw only gun body unmirrored, full part (with box on right) mirrored.
                                mp.kept=kept;mp.count=kept_count;mp.keep_original=true;
                            } else if(own_mirror || !inserted) {
                                mp.kept=kept;mp.count=kept_count;
                                if(own_mirror && side.magazine_valid && !only_magazine->empty()) mp.magazine=only_magazine;
                            }
                        }
                    } else {
                        // Arms part on all guns, and gun part on all non-open/non-AK guns: mirror once across bore.
                        mp.replace=true;
                    }
                }
            }
        }
        side.valid=side.part_count>0;
        vr::SetOpenSide(side);
    }
    // A sight lifted to the bore's line or an aperture widened in VR is drawn as modelled again in flat play.
    if(weapon && interaction.id==weapon && R32(player+0x320)) {
        uint32_t mesh=R32(R32(player+0x320));
        if(interaction.profile.spas_grasp.enabled) DrawSpasStock(mesh,tracking.active ? interaction.stock_open:0.f);
        LiftSight(mesh,interaction.profile,tracking.active);
        WidenAperture(mesh,interaction.profile,tracking.active);
    }
    // A pump worked by hand fires again as soon as its stroke returns, not once the shot's wait (which
    // covers BG1_RM1's own animated stroke) runs out.
    if(immersive && weapon && interaction.manual && interaction.manual_pump && interaction.profile.pump &&
       (interaction.sounds&vr::SoundCockReturn) && G<float>(weapon+0xDC)>0) G<float>(weapon+0xDC)=0;
    if(tracking.active && magazine && data && type<10) {
        if(ammo.loaded!=int(clip) || ammo.reserve!=int(reserve)) {
            G<uint16_t>(magazine+0x18)=uint16_t(ammo.loaded);
            G<uint16_t>(player+0x278+type*2)=uint16_t(ammo.reserve);
            // Replacing a fired round must not cancel the shot clip or reset burst timing.
            bool topping_up=keep_loaded && (clip>0 || R32(weapon+0xD8)==1);
            if(ammo.loaded>int(clip) && !topping_up) {
                uint32_t firing=R32(magazine+0xC);
                W32(magazine+0x14,firing ? R32(firing+0x98) : 1);
                // A revolver closed with its hammer down keeps its shot clip, held at the hammer's fall
                // (RevolverShot), so A plays the clip's cocking and its sound, as after any shot.
                bool hammer_held=interaction.hammer_down && R32(weapon+0xD8)==1;
                if(!hammer_held) {W32(weapon+0xD8,0);G<uint8_t>(weapon+0x10B)=0;}
            }
            if(vr::DebugLog()) LOGR("VR reload %s: %u/%u -> %d/%d (%s)",name.c_str(),clip,reserve,ammo.loaded,ammo.reserve,vr::PhaseName(interaction.phase));
        }
        // A launcher loaded by hand is given one shell while it is shut on a live one, and none otherwise, so the game
        // fires it only then; with none it fires nothing (0x1EFDD8).
        if(launcher && interaction.profile.underbarrel && ammo.launcher>=0 &&
           ammo.launcher!=int(R32(launcher+0x14))) {
            if(vr::DebugLog()) LOGR("VR launcher %s: %u -> %d",name.c_str(),R32(launcher+0x14),ammo.launcher);W32(launcher+0x14,uint32_t(ammo.launcher));
        }
        // Firing haptics are triggered per weapon (and on both hands when two-handed) in vr::UpdateWeapon.
    }
    if(vr::RecordingOn()) {
        // the game's state, whenever it changes
        char line[256];
        std::snprintf(line,sizeof line,"page=%s playing=%d weapon=%s clip=%u reserve=%u launcher=%d phase=%s in_hand=%d slide=%d two_handed=%d",
                      page.c_str(),immersive,name.c_str(),clip,reserve,ammo.launcher,weapon ? vr::PhaseName(interaction.phase) : "",
                      weapon && interaction.magazine_in_hand,weapon && interaction.slide_grabbed,weapon && interaction.two_handed);
        static std::string last;
        if(last!=line) {last=line;vr::RecordState(line);}
    }
}

// The player's body (vr/body.h), drawn with Tom's model where the level loads it. A level's character models sit in
// the actor manager's table ([0x2D1980]+0x7A20, 0x40 bytes an entry, the model first; reset by 0x1E69C6), filled
// by name from the table at 0x288A10, where BC1_TOM is entry 0x1E. It is queued as the actors' draw does
// (sub_001C6150, sub_001C5B40): each skinned material (types 5 to 7) takes the palette, the bone remap, the inverse
// binds, 1.0 and the bone count, and each part shown goes on its draw list (sub_0015A820) with the world matrix and
// the lighting block, here the player's own (+0x2C8). Part masks come from the model's table at +0x48 (+0x68 for the
// closest detail). The draw lists keep pointers, so everything lives in buffers of its own.
constexpr uint32_t kActors=0x2D1980,kActorModels=0x7A20,kActorModelSize=0x40,kTomModel=0x1E;
constexpr uint32_t kCharacterNames=0x288A10; // 8 bytes a name, by the table's entry
constexpr uint32_t kMaxBodyBones=32,kMaxBodyMaterials=0x200,kMaxBodyParams=0x400;

// Only levels 4, 6 and 7 carry Tom's model, so the body brings its own: a copy of the model and its textures out of
// level 4's level file, made once and kept for the whole run. A level file starts with the offset of its model
// container (+0xC), whose directories (+0x1C textures, +0x20 models, +0x24 characters, offsets from the container)
// count their entries at +8 and list them from the offset at +0xC, 16 bytes each: a 64-bit name, then the object's
// offset from the directory. A model's and a texture's own pointers are offsets from themselves, so each is copied
// whole, up to the next object any directory lists, and fixed up by the game's own code: the model by sub_001640B0
// and a texture by sub_000B2940, which also turn vertex and pixel data into physical addresses. A model names its
// textures (model+0x4C, model+0x50 of them), and a material's +4 is its texture's number in that list; the game
// finds them by name among the textures the level has registered (sub_001FBCE0), so the copy's materials are given
// the copied textures afterwards, matched by the name a texture carries at +0x44. Everything goes in contiguous
// memory, which the GPU reads by physical address, each object at the same offset from a 4 KB page as in the file.
static uint32_t VrLoadTomModel(X86Context& ctx) {
    static uint32_t model=0;static bool tried=false;
    if(tried) return model;
    tried=true;
    auto started=std::chrono::steady_clock::now();
    const char* path="D:\\levels\\level_04\\stg_0001\\StLevel.bin";
    const kernel::Disc* disc=kernel::MountedDisc();
    const kernel::Disc::Entry* entry=disc ? disc->Find("levels\\level_04\\stg_0001\\StLevel.bin") : nullptr;
    std::vector<uint8_t> file;
    size_t file_size=0;
    if(entry && entry->size>0) file_size=entry->size;
    else {
        if(!kernel::ReadGameFile(path,file)) {LOGR("VR body: %s not found; the body is drawn only where a level loads Tom",path);return 0;}
        file_size=file.size();
    }
    auto read_span=[&](size_t at,void* dst,size_t len)->bool {
        if(at>file_size || len>file_size-at) return false;
        if(entry) return disc->Read(*entry,at,dst,uint32_t(len))==uint32_t(len);
        std::memcpy(dst,file.data()+at,len);
        return true;
    };
    auto u=[&](size_t at)->uint32_t {
        uint32_t v=0;read_span(at,&v,4);return v;
    };
    struct Entry {uint32_t low,high;size_t at;};
    auto entries=[&](size_t directory) {
        std::vector<Entry> list;
        uint32_t n=u(directory+8),first_rel=u(directory+0xC);
        size_t first=directory+first_rel;
        uint32_t count=std::min<uint32_t>(n,4096);
        if(first<file_size && count>0) {
            uint32_t avail=uint32_t(std::min<size_t>(count,(file_size-first)/16));
            std::vector<uint32_t> raw(size_t(avail)*4);
            if(avail>0 && read_span(first,raw.data(),size_t(avail)*16)) {
                list.reserve(avail);
                for(uint32_t i=0;i<avail;i++)
                    list.push_back({raw[i*4],raw[i*4+1],directory+raw[i*4+2]});
            }
        }
        return list;
    };
    size_t container=u(0xC);
    uint32_t dir_off[7]{};
    read_span(container+0x1C,dir_off,sizeof(dir_off));
    auto textures=entries(container+dir_off[0]),models=entries(container+dir_off[1]),
         characters=entries(container+dir_off[2]);
    auto find=[](const std::vector<Entry>& list,uint32_t low,uint32_t high)->size_t {
        for(auto& e:list) if(e.low==low && e.high==high) return e.at;
        return 0;
    };
    size_t character=find(characters,R32(kCharacterNames+kTomModel*8),R32(kCharacterNames+kTomModel*8+4));
    size_t found=character ? find(models,u(character),u(character+4)):0;
    if(!found) {LOGR("VR body: Tom's model is not in %s",path);return 0;}
    // where each object ends: at the next one any directory lists, or the file's end
    std::vector<size_t> starts{file_size};
    for(auto* list:{&textures,&models,&characters}) for(auto& e:*list) starts.push_back(e.at);
    for(uint32_t off:dir_off) starts.push_back(container+off);
    auto span=[&](size_t at) {
        size_t end=file_size;
        for(size_t s:starts) if(s>at && s<end) end=s;
        return end-at;
    };
    struct Piece {size_t at,size;uint32_t offset;std::string name;};
    std::vector<Piece> pieces{{found,span(found),0,{}}};
    auto string_at=[&](size_t at) {
        char buf[33]{};
        size_t avail=at<file_size ? std::min<size_t>(32,file_size-at):0;
        if(avail>0) read_span(at,buf,avail);
        return std::string(buf,size_t(std::find(buf,buf+avail,'\0')-buf));
    };
    std::vector<std::string> wanted;
    for(uint32_t i=0,n=u(found+0x50);i<n && i<16;i++) wanted.push_back(string_at(found+u(found+u(found+0x4C)+i*4)));
    std::vector<bool> found_tex(wanted.size(),false);
    size_t remaining=wanted.size();
    for(auto& e:textures) {
        if(!remaining) break;
        std::string tname=string_at(e.at+0x44);
        for(size_t i=0;i<wanted.size();i++) {
            if(!found_tex[i] && wanted[i]==tname) {
                found_tex[i]=true;remaining--;
                pieces.push_back({e.at,span(e.at),0,tname});
            }
        }
    }
    uint32_t total=0;
    for(auto& piece:pieces) {
        uint32_t page=uint32_t(piece.at&0xFFF);
        piece.offset=total+page;total=(piece.offset+uint32_t(piece.size)+0xFFF)&~0xFFFu;
    }
    uint32_t base=mem::AllocContiguous(total,0,0xFFFFFFFF,0x1000);
    if(!base) {LOGR("VR body: no room for Tom's model (%u KB)",total>>10);return 0;}
    for(auto& piece:pieces) if(!read_span(piece.at,HostPtr(base+piece.offset),piece.size)) {
        LOGR("VR body: short read copying Tom's model");return 0;
    }
    uint32_t copy=base+pieces[0].offset;
    // the materials' texture numbers, which the model's fix-up replaces with what the level's textures give
    std::vector<std::pair<uint32_t,uint32_t>> numbers;
    for(uint32_t i=0,parts=R32(copy+0x24);i<parts && i<64;i++) {
        uint32_t material=copy+R32(copy+0x38)+uint32_t(int32_t(G<int16_t>(copy+R32(copy+0x20)+i*6)));
        numbers.push_back({material,R32(material+4)});
    }
    auto saved=ctx;
    for(size_t i=1;i<pieces.size();i++) {ctx.ecx=base+pieces[i].offset;CallGuest(ctx,0xB2940,{});}
    ctx.edi=copy;CallGuest(ctx,0x1640B0,{});
    ctx=saved;
    for(auto& [material,number]:numbers) {
        if(!number || number>wanted.size()) continue;
        uint32_t texture=0;
        for(size_t i=1;i<pieces.size();i++) if(pieces[i].name==wanted[number-1]) texture=base+pieces[i].offset;
        W32(material+4,texture);
    }
    model=copy;
    auto memory=mem::Query();
    LOGR("VR body: Tom's model copied from level 4 with %zu texture(s), %u KB at %08X, in %.1f ms; %u KB of memory left",
         pieces.size()-1,total>>10,base,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count(),
         memory.available_pages*4);
    return model;
}
// The draw hook owns model loading. Interaction can use its bind data from the next tick.
static vr::BodyRig body_rig;
static vr::BodyPlacement VrBodyPlacement(uint32_t player,const vr::BodyRig& rig,vr::Matrix& head,
                                         bool& tracked_body,vr::Vec3* hips=nullptr) {
    if(!rig.valid) return {};
    auto tracking=vr::ReadGameTracking();
    if(!VrPose(player,tracking.head,head)) return {};
    const float feet=G<float>(player+0x70+0x34);
    // With body tracking, the hips and spine come from it; with BODY TRACKING OFF in VR SETTINGS, the tracker
    // doesn't run and the body is the one a headset without it gets. The player's own standing eye height is the stage's eye height plus how far the
    // head is below the highest it has stood.
    vr::BodyPlacement placement;
    const bool body_tracking=tracking.body.valid;
    const float own=tracking.eye_height>0 ? tracking.eye_height+vr::ReadScene().crouch:kStandingHeight;
    if(body_tracking) {
        auto world=[&](vr::Vec3 p,vr::Vec3& out) {
            vr::Matrix m;if(!VrPose(player,{{},p,true},m)) return false;
            out=vr::Position(m);return true;
        };
        vr::BodyJoints joints;
        if(world(tracking.body.hips,joints.hips) && world(tracking.body.neck,joints.neck) &&
           world(tracking.body.shoulders[0],joints.shoulders[0]) && world(tracking.body.shoulders[1],joints.shoulders[1])) {
            placement=vr::PlaceTrackedBody(rig,head,joints,feet,kStandingHeight,std::clamp(kStandingHeight/own,.8f,1.25f));
        }
    }
    static int placed_from=-1,changes=0; // 0 the head, 1 body tracking
    if(int(placement.valid)!=placed_from && changes<8) {
        changes++;
        LOGR("VR body: placed from %s",placement.valid ? "body tracking":body_tracking ? "the head (tracked joints rejected)":"the head");
    }
    placed_from=int(placement.valid);
    tracked_body=placement.valid;
    // Following the head, the body stands upright with the player's own head height above the game's floor, which
    // vr/tracking.cpp puts on the real floor; a head below 1.45 m keeps the game's 1.45 m, as that does.
    // The player's own standing height is taken from the highest the neck has stood above the floor: the eyes' highest
    // (`own`) also counts looking up, which raises the eyes, and in the headset crept 4 cm over a minute. It starts
    // again when the eyes' highest does, on recentring.
    static float standing_neck=-1,last_own=0;
    if(own<last_own-.01f) standing_neck=-1;
    last_own=own;
    if(tracking.eye_height>0)
        standing_neck=std::max(standing_neck,tracking.eye_height-(vr::Position(head).y-vr::HeadNeck(head).y));
    const float own_eye=standing_neck>0 ? standing_neck+vr::kEyesAboveNeck:own;
    if(!placement.valid) {
        placement=vr::PlaceBody(rig,head,feet,kStandingHeight,std::clamp(own_eye,1.45f,2.05f));
        // How high the head-following body stands, whenever the torso's drop changes by 5 cm, the first 16 times.
        static int height_logs=0;static float logged_drop=-1;
        float down=placement.drop*placement.world.m[5];
        if(placement.valid && height_logs<16 && std::fabs(down-logged_drop)>.05f) {
            height_logs++;logged_drop=down;
            float pitch=std::asin(std::clamp(vr::Normalized(vr::Vec3{head.m[8],head.m[9],head.m[10]}).y,-1.f,1.f))*57.29578f;
            LOGR("VR body: following the head, standing eye height %.2f m (eyes' highest %.2f), eyes %.2f m and neck %.2f m above the feet, pitch %.0f degrees, torso %.0f cm down",
                 own_eye,own,vr::Position(head).y-feet,vr::HeadNeck(head).y-feet,pitch,down*100);
        }
    }
    if(!placement.valid) return {};
    // Keep the unadjusted hip position for gait, so eye clearance never counts as walking.
    if(hips) *hips=vr::Carry(placement.world,vr::Pelvis(rig));
    vr::KeepBehindEyes(placement,rig,vr::Position(head));
    return placement;
}

static vr::VestItems VrVestItems(uint32_t player,float tube_radius) {
    if(!Opt().vr_player_body || !body_rig.valid) return {};
    vr::Matrix head,inverse;
    bool tracked=false;
    auto placement=VrBodyPlacement(player,body_rig,head,tracked);
    if(!placement.valid || !vr::Inverse(head,inverse)) return {};
    auto torso=vr::Product(vr::TorsoMove(body_rig,placement.drop,placement.lean),placement.world);
    auto local=vr::Product(torso,inverse);
    auto eye=vr::ReadGameTracking().head;
    int side=vr::LeftHanded() ? 1:0;
    auto tube=vr::VestMount(local,eye,body_rig.tube_mount[side]);
    auto grenade=vr::VestMount(local,eye,body_rig.grenade_mount[1-side]);
    // The tube pose is its bottom end. The grenade pose is the mesh origin, which
    // can be off centre. Its lowest model Z faces the vest.
    float radius=tube_radius>0 ? tube_radius:vr::kSuppressorRadius;
    const auto& shape=LevelGrenadeShape();
    vr::Vec3 offset=shape.valid ? vr::Vec3{shape.centre.x,-shape.centre.y,shape.low.z}*vr::kGrenadeScale
                                : vr::Vec3{0,0,-.03f};
    return {vr::Attach(tube,{{.70710678f,0,0,.70710678f},{0,-vr::kSuppressorLength*.5f,-radius},true}),
            vr::Attach(grenade,{{},offset,true})};
}

// Cache the posed torso relative to the neck so player movement between the
// last draw and bullet creation carries both hit volumes along with it.
static vr::ShotBody shot_torso;
static std::chrono::steady_clock::time_point torso_time;

static void VrDrawBody(X86Context& ctx,uint32_t player) {
    if(!Opt().vr_player_body) return; // VR SETTINGS: PLAYER BODY off; Tom's model is copied when it is first shown
    uint32_t actors=R32(kActors),model=VrLoadTomModel(ctx);
    if(!model && actors) model=R32(actors+kActorModels+kTomModel*kActorModelSize);
    if(!model) return;
    uint32_t bones=R32(model+0x5C),materials_size=R32(model+0x3C),params_size=R32(model+0x44),parts=R32(model+0x24);
    if(!bones || bones>kMaxBodyBones || materials_size>kMaxBodyMaterials || params_size>kMaxBodyParams || parts>64) return;
    static uint32_t rig_model=0;auto& rig=body_rig;static std::vector<vr::Matrix> binds;
    if(model!=rig_model) {
        std::vector<std::string> names;std::vector<std::string_view> views;std::vector<vr::Matrix> inverse;
        binds.clear();
        for(uint32_t i=0;i<bones;i++) {
            names.push_back(ReadCString(R32(R32(model+0x60)+i*4),32));
            inverse.push_back(ReadMatrix(R32(model+0x54)+i*64));
            vr::Matrix bind;
            if(!vr::Inverse(inverse.back(),bind)) bind=vr::Matrix::Identity();
            binds.push_back(bind);
        }
        for(auto& name:names) views.push_back(name);
        rig=vr::MakeBodyRig(views,inverse);rig_model=model;
        // The torso's front, from the drawn parts' vertices: a position, two weights at +12 and their bones'
        // registers at +16, three registers a bone.
        std::vector<std::pair<vr::Vec3,int>> skin;
        uint32_t drawn=R32(R32(model+0x48)+0x68);
        for(uint32_t i=0;i<parts && i<32;i++) {
            if(!(drawn>>i&1)) continue;
            uint32_t part=R32(model+0x1C)+i*0x1C,vertices=R32(part+4)|0x80000000,stride=R32(part+20),draw=R32(part+12);
            uint32_t count=draw ? G<uint16_t>(draw+0x24):0,indices=draw ? R32(draw+0x28):0,used=0;
            if(stride<20 || !count || !indices) continue;
            for(uint32_t k=0;k<count;k++) used=std::max<uint32_t>(used,G<uint16_t>(indices+k*2)+1u);
            for(uint32_t k=0;k<used;k++) {
                uint32_t at=vertices+k*stride;
                int bone=(G<uint8_t>(at+12)>=G<uint8_t>(at+13) ? G<uint16_t>(at+16):G<uint16_t>(at+18))/3;
                skin.push_back({{G<float>(at),G<float>(at+4),G<float>(at+8)},bone});
            }
        }
        rig.front=vr::TorsoFront(rig,skin);
        if(rig.valid) for(int side=0;side<2;side++) {
            float sign=side ? -1.f:1.f;
            rig.tube_mount[side]=vr::VestSurface(rig,skin,sign*.12f,.095f,.075f);
            rig.grenade_mount[side]=vr::VestSurface(rig,skin,sign*.08f,.075f,.04f);
        }
        float front=-1;for(auto p:rig.front) front=std::max(front,p.z);
        LOGR("VR body: torso front measured at %zu heights from %zu vertices, %.0f cm ahead of the shoulders",
             rig.front.size(),skin.size(),(front-rig.Shoulders().z)*100);
        LOGR("VR body: Tom's model at %08X, %u bones, %s",model,bones,rig.valid ? "rigged":"missing a joint");
    }
    vr::Matrix head;vr::Vec3 hips;bool tracked_body=false;
    auto placement=VrBodyPlacement(player,rig,head,tracked_body,&hips);
    if(!placement.valid) return;
    // The legs step with how far the player's feet (player+0x70's place) have moved since the last frame, in the
    // model's own axes and metres. While body tracking places the hips, they are followed instead, so walking in the
    // room steps too. Following the head, the hips would move with every nod, so then only the game's own movement
    // counts.
    static vr::BodyGait gait;static vr::Vec3 last_at{};static auto last_time=std::chrono::steady_clock::now();
    static int last_source=-1;
    auto now=std::chrono::steady_clock::now();
    float seconds=std::chrono::duration<float>(now-last_time).count();
    int source=tracked_body ? 1:0;
    vr::Vec3 at=source ? hips:
        vr::Vec3{G<float>(player+0x70+0x30),G<float>(player+0x70+0x34),G<float>(player+0x70+0x38)};
    if(seconds>.002f || source!=last_source) { // a second draw in the same frame adds nothing
        const auto& w=placement.world.m;
        float scale=std::hypot(w[0],w[1],w[2]);
        vr::Vec3 moved=at-last_at,left{w[0],w[1],w[2]},ahead{w[8],w[9],w[10]};
        if(source==last_source && scale>0)
            vr::AdvanceGait(gait,{vr::Dot(moved,left)/(scale*scale),0,vr::Dot(moved,ahead)/(scale*scale)},seconds);
        last_at=at;last_time=now;last_source=source;
        static bool stepping=false;static int logged=0;
        if((gait.amount>0)!=stepping && logged<16) {
            logged++;
            if(vr::DebugLog()) LOGR("VR body: legs %s at %.2f m/s, %.2f m steps",gait.amount>0 ? "stepping":"standing",gait.velocity.Length(),gait.stride);
        }
        stepping=gait.amount>0;
    }
    if(Opt().vr_self_damage) {
        auto torso=vr::Product(vr::TorsoMove(rig,placement.drop,placement.lean),placement.world);
        auto neck=vr::HeadNeck(head);
        // Centre the capsule inside the vest, inset from the shoulder and hip joints.
        shot_torso.hips=vr::Carry(torso,vr::Pelvis(rig)+vr::Vec3{0,.06f,.045f})-neck;
        shot_torso.chest=vr::Carry(torso,rig.Shoulders()+vr::Vec3{0,-.06f,.065f})-neck;
        torso_time=now;
    }
    auto moves=vr::PoseBody(rig,placement.drop,placement.lean,gait);
    static const uint32_t world=mem::AllocSystem(64,16),palette=mem::AllocSystem(64*kMaxBodyBones,16),
        remap=mem::AllocSystem(4*kMaxBodyBones,16),materials=mem::AllocSystem(kMaxBodyMaterials,16),
        params=mem::AllocSystem(kMaxBodyParams,16);
    std::memcpy(HostPtr(world),placement.world.m.data(),64);
    for(uint32_t i=0;i<bones;i++) {
        auto entry=vr::Product(binds[i],moves[i]);
        entry.m[3]=entry.m[7]=entry.m[11]=0;entry.m[15]=1;
        std::memcpy(HostPtr(palette+i*64),entry.m.data(),64);W32(remap+i*4,i);
    }
    std::memcpy(HostPtr(materials),HostPtr(R32(model+0x38)),materials_size);
    std::memcpy(HostPtr(params),HostPtr(R32(model+0x40)),params_size);
    uint32_t shown=R32(R32(model+0x48)+0x68);
    for(uint32_t i=0;i<parts && i<32;i++) {
        if(!(shown>>i&1)) continue;
        uint32_t part=R32(model+0x1C)+i*0x1C,pair=R32(model+0x20)+i*6;
        uint32_t material=materials+uint32_t(int32_t(G<int16_t>(pair))),param=params+uint32_t(int32_t(G<int16_t>(pair+2)));
        uint8_t type=G<uint8_t>(material);
        if(type<5 || type>7) continue; // only skinned parts follow the pose
        W32(material+0x08,palette);W32(material+0x0C,remap);W32(material+0x10,R32(model+0x54));
        G<float>(material+0x14)=1;G<uint8_t>(material+0x18)=uint8_t(bones);
        uint32_t list=R32(kDisplay)+kDisplayDrawLists+G<uint8_t>(part+0x19)*kDrawListSize;
        auto saved=ctx;
        ctx.ecx=list;ctx.edx=world;ctx.esi=material;ctx.xmm[0].f[0]=0;
        CallGuest(ctx,0x15A820,{part,param,player+0x2C8});
        ctx=saved;
    }
}

// Match the gun mesh to the controller by replacing the first-person root only while submitting it.
static void SubmitFirstPerson(X86Context& ctx,uint8_t* base);
X86_EXTERN_FUNC(__imp__sub_001D25D0);
X86_FUNC(sub_001D25D0) {
    uint32_t player=ctx.ecx;
    SubmitFirstPerson(ctx,base);
    VrDrawBody(ctx,player);
    VrDrawGrenades(ctx,player);
}
// The planes the gun's open part and its magazine are mirrored across, from the weapon frame the gun was last
// submitted with. The renderer runs up to a frame behind the game, and VrTick publishes the next tick's OpenSide
// meanwhile, so a plane read from there could be a tick ahead of the gun it mirrored: the halves parted by however
// far the gun had turned in a tick. Carried in the gun draw list's state instead, it reaches the renderer with it.
static std::array<float,12> submitted_mirror{};
static void SubmitMirror(const vr::WeaponFrame& gun) {
    auto side=vr::OpenSidePlane(gun);
    submitted_mirror={};
    if(!side.valid) return;
    auto put=[](size_t at,vr::Vec3 v) {submitted_mirror[at]=v.x;submitted_mirror[at+1]=v.y;submitted_mirror[at+2]=v.z;};
    put(0,side.point);put(3,side.normal);
    if(side.magazine_valid) {put(6,side.magazine_point);put(9,side.magazine_normal);}
}
void VrMirrorState(bool begin) {
    std::lock_guard<std::recursive_mutex> guard(d3d::Lock());
    d3d::State().vr_stock=begin ? rifle_stock:std::array<float,4>{};
    d3d::State().vr_mirror=begin ? submitted_mirror:std::array<float,12>{};
}
static void SubmitFirstPerson(X86Context& ctx,uint8_t* base) {
    uint32_t player=ctx.ecx,anim=R32(player+0x328);
    vr::Matrix muzzle,local_inverse,player_inverse;
    if(!anim || !VrMuzzle(player,muzzle,true) || !R32(anim+0x44) ||
       !vr::Inverse(ReadMatrix(R32(anim+0x44)),local_inverse) || !vr::Inverse(ReadMatrix(player+0xD0),player_inverse)) {
        submitted_mirror={};__imp__sub_001D25D0(ctx,base);return;
    }
    std::array<float,16> saved;
    std::memcpy(saved.data(),HostPtr(player+0x420),64);
    auto transform=vr::Product(vr::Product(local_inverse,muzzle),player_inverse);
    std::memcpy(HostPtr(player+0x420),transform.m.data(),64);
    // A fitted suppressor is queued after the gun with the muzzle locator's world matrix (its +0x40), which the
    // animation computed from the native root, so it hung off the native gun. It is queued by pointer and drawn
    // later, so while submitting the locator is swapped for a stand-in whose world matrix is the tracked muzzle,
    // kept until the next frame; nothing else in the call reads the locator. One in the left hand or on the
    // chest is drawn the same way, as if fitted, at its own pose.
    static const uint32_t stand_in=mem::AllocSystem(0x80);
    uint32_t locator=R32(anim+0x44),weapon=R32(player+0x29C);
    auto gun=vr::ReadWeapon();vr::Matrix held;
    SubmitMirror(gun);
    bool away=weapon && (gun.suppressor==vr::SuppressorPlace::Hand || gun.suppressor==vr::SuppressorPlace::Chest) &&
        VrPose(player,gun.suppressor_pose,held);
    std::memcpy(HostPtr(stand_in+0x40),(away ? held:muzzle).m.data(),64);
    uint8_t fitted=weapon ? G<uint8_t>(weapon+0x108):0;
    if(away) G<uint8_t>(weapon+0x108)=1;
    // Looking through a scope the game leaves the gun out; in VR the eye looks into the scope on the gun.
    uint8_t scoped=weapon ? G<uint8_t>(weapon+kWeaponScoped):0;
    if(scoped) G<uint8_t>(weapon+kWeaponScoped)=0;
    W32(anim+0x44,stand_in);
    __imp__sub_001D25D0(ctx,base);
    W32(anim+0x44,locator);
    if(away) G<uint8_t>(weapon+0x108)=fitted;
    if(scoped) G<uint8_t>(weapon+kWeaponScoped)=scoped;
    std::memcpy(HostPtr(player+0x420),saved.data(),64);
}

// Opening a front-end page over the game, eax its name. In VR the scope's picture is drawn on its eyepiece, so the
// sniper scope's flat screen (its mask and zoom marks), opened on aiming, is left closed.
X86_EXTERN_FUNC(__imp__sub_00122330);
X86_FUNC(sub_00122330) {
    if(vr::ReadTracking().active && ReadCString(ctx.eax,16)=="sniperhud") {Return(ctx,1,2);return;}
    __imp__sub_00122330(ctx,base);
}

// Bullet direction uses the weapon's target and the game's original spread calculation.
// The sniper's scoped path substitutes the player's eye at 0x1DBFED. Replace the
// caller's scoped origin too, so its collision ray starts at the visible barrel.
X86_EXTERN_FUNC(__imp__sub_001CEF40);
X86_FUNC(sub_001CEF40) {
    uint32_t weapon=R32(ctx.esi+4);
    vr::Matrix muzzle;
    if(!weapon || !VrMuzzle(R32(weapon+0xF0),muzzle)) {__imp__sub_001CEF40(ctx,base);return;}
    std::array<float,8> saved;
    std::memcpy(saved.data(),HostPtr(weapon+0x10),32);
    uint32_t origin=R32(ctx.esp+4),direction=ctx.edi;
    auto gun=vr::ReadWeapon();bool sniper=gun.id==weapon && gun.profile.scope;
    bool scoped=sniper && G<uint8_t>(weapon+kWeaponScoped)!=0;
    if(scoped) for(int i=0;i<3;i++) G<float>(origin+i*4)=muzzle.m[12+i]; // keep the vector's W/flags
    for(int i=0;i<3;i++) {
        float target=G<float>(origin+i*4)+muzzle.m[8+i]*1000;
        G<float>(weapon+0x10+i*4)=G<float>(weapon+0x20+i*4)=target;
    }
    __imp__sub_001CEF40(ctx,base);
    std::memcpy(HostPtr(weapon+0x10),saved.data(),32);
}

// At 1DC0D1 each player pellet has its final origin (ECX) and spread
// direction (second argument). Consume a self-hit before allocating a bullet
// so it cannot also strike the scenery or another actor behind the player.
static bool SelfHit(X86Context& ctx) {
    uint32_t world=R32(kWorld),shot=R32(ctx.esp+4);
    if(!world || !shot || !R32(world+0x5AD0)) return false;
    uint32_t player=world+kWorldPlayer,weapon=R32(shot+4),data=R32(shot+0xC);
    if(!weapon || !data || R32(weapon+0xF0)!=player || weapon!=vr::ReadWeapon().id) return false;
    vr::Matrix head;
    if(!VrPose(player,vr::ReadGameTracking().head,head)) return false;
    auto neck=vr::HeadNeck(head);
    vr::ShotBody body;
    if(Opt().vr_player_body && std::chrono::steady_clock::now()-torso_time<std::chrono::milliseconds(150)) {
        body=shot_torso;
        body.hips=body.hips+neck;
        body.chest=body.chest+neck;
    } else {
        // Hidden or unavailable character model.
        body.chest=neck-vr::Vec3{0,.12f,0};
        body.hips=neck-vr::Vec3{0,.54f,0};
    }
    auto vector=[](uint32_t p) {return vr::Vec3{G<float>(p),G<float>(p+4),G<float>(p+8)};};
    auto origin=vector(ctx.ecx),direction=vector(R32(ctx.esp+8));
    float length=direction.Length();
    if(!(length>1e-5f)) return false;
    direction=direction*(1.f/length);
    auto hit=vr::TraceSelfHit(head,body,origin,direction);
    float distance=hit.distance;
    if(!std::isfinite(distance) || distance>G<float>(ctx.esp+12)) return false;

    // Same non-mutating obstruction query as the reticle, ending at the body.
    static const uint32_t point=mem::AllocSystem(80,16);
    auto impact=origin+direction*distance;
    G<float>(point)=impact.x;G<float>(point+4)=impact.y;G<float>(point+8)=impact.z;G<float>(point+12)=1;
    auto call=ctx;
    call.eax=ctx.ecx;call.ecx=point;
    if(distance>0 && (CallGuest(call,0x1DAFF0,{world,0x47,player,1,point+16})&0xFF)) return false;

    // The close-range pellet damage at 1D8A9A. The enemy bullet handler
    // checks the attacking AI controller (+324/+4D). Use the native general
    // damage path with no attacker, preserving protection and death dispatch.
    // 1ED1E0 dispatches death at zero health. Consume subsequent pellets
    // without dispatching it again, and respect No Damage.
    float health=G<float>(player+0x2F0);
    if(debug_no_damage || !(health>0)) return true;
    float damage=hit.Damage(G<float>(data+0x18),health);
    if(!std::isfinite(damage) || damage<=0) return false;
    call.esi=player;
    CallGuest(call,0x1ED1E0,{point,std::bit_cast<uint32_t>(damage)});
    if(vr::DebugLog()) LOGR("VR self hit: %s, %.3f m, %.1f damage requested",hit.headshot ? "head":"torso",distance,damage);
    return true;
}
X86_EXTERN_FUNC(__imp__sub_001DB7B0);
X86_FUNC(sub_001DB7B0) {
    if(Opt().vr_self_damage && SelfHit(ctx)) {Return(ctx,1,5);return;}
    __imp__sub_001DB7B0(ctx,base);
}

// A rocket (sub_001E8540, ebx the shot) leaves the muzzle towards the weapon's target point, which the game
// aims from its camera; in VR the target is set along the tracked launcher while the rocket is launched.
X86_EXTERN_FUNC(__imp__sub_001E8540);
X86_FUNC(sub_001E8540) {
    uint32_t weapon=R32(ctx.ebx+4);
    vr::Matrix muzzle;
    if(!weapon || !VrMuzzle(R32(weapon+0xF0),muzzle)) {__imp__sub_001E8540(ctx,base);return;}
    std::array<float,8> saved;
    std::memcpy(saved.data(),HostPtr(weapon+0x10),32);
    for(int i=0;i<3;i++) G<float>(weapon+0x10+i*4)=G<float>(weapon+0x20+i*4)=muzzle.m[12+i]+muzzle.m[8+i]*1000;
    __imp__sub_001E8540(ctx,base);
    std::memcpy(HostPtr(weapon+0x10),saved.data(),32);
}

// In VR physical mode, the guest must not start a timed automatic reload or transfer rounds on an animation event.
static bool PhysicalWeapon(uint32_t weapon) {
    auto tracking=vr::ReadGameTracking();auto current=vr::ReadWeapon();
    return weapon && current.id==weapon && current.manual && tracking.active && vr::ReadScene().gameplay;
}
static bool EquipWaiting(uint32_t weapon) {
    return weapon && weapon==equip_wait_weapon && vr::ReadGameTracking().active && vr::ReadScene().gameplay;
}
// This caller also records the trigger's held edge in weapon+0x109. Masking
// only the inner fire request would spend a semi-automatic trigger press while
// the new pose was pending, so preserve that edge at its original input too.
X86_EXTERN_FUNC(__imp__sub_001F0210);
X86_FUNC(sub_001F0210) {
    uint32_t fire=ctx.ebx;
    if(EquipWaiting(ctx.esi)) ctx.ebx&=0xFFFFFF00u;
    __imp__sub_001F0210(ctx,base);ctx.ebx=fire;
}
// Its requests are the player's controls (sub_001EC450, through sub_001F0650 and sub_001F0210): fire, alternate
// fire (+0x42, weapon state 2 when the gun has a launcher at weapon+0xF8), a hand grenade (+0x43, state 0xC with
// one in the inventory's count at weapon+0xFC +0xE) and reload. On a gun with an underbarrel launcher VR also
// fires it with the left trigger (vr::GrenadeButtons). The launcher's grenades are counted at its +0x14.
X86_EXTERN_FUNC(__imp__sub_001EEFD0);
void VrWeaponUpdate(X86Context& ctx,uint8_t* base) {
    uint32_t stack=ctx.esp,weapon=R32(stack+4);
    bool physical=PhysicalWeapon(weapon);
    bool waiting=EquipWaiting(weapon);
    if(!physical && !waiting) {__imp__sub_001EEFD0(ctx,base);return;}
    auto interaction=vr::ReadWeapon();auto tracking=vr::ReadGameTracking();
    uint32_t fire=R32(stack+8),alternate=R32(stack+12),grenade=R32(stack+16),reload=R32(stack+20);
    static vr::GrenadeButtons grenade_buttons;
    auto requests=grenade_buttons.Update(interaction.profile,alternate&0xFF,grenade&0xFF,
                                         tracking.focused && tracking.hands[vr::OffHand()].trigger>vr::kTriggerPulled);
    W32(stack+12,requests.launcher);W32(stack+16,requests.hand);
    if(requests.launcher && !(alternate&0xFF) && vr::DebugLog()) LOGR("VR launcher: off-hand trigger");
    if(physical) W32(stack+20,0);
    if(waiting) ctx.eax&=0xFFFFFF00u; // defer scope entry too, until its eyepiece is placed
    bool focused=tracking.focused && tracking.hands[vr::DominantHand()].aim.valid;
    // A launcher loaded by hand fires whatever the rifle's reload is doing, once it is shut on a live shell.
    bool hand_launcher=interaction.manual && interaction.profile.underbarrel;
    bool launcher_ready=hand_launcher ? interaction.launcher_ready : interaction.can_fire;
    if(waiting || !interaction.can_fire || !focused) W32(stack+8,0);
    if(waiting || !launcher_ready || !focused) W32(stack+12,0);
    // The game clicks a trigger pulled on an empty magazine (0x1EFCB1) only with no reserve left; with rounds left
    // it starts the timed reload, blocked here, and a gun that can't fire never gets the trigger (game_input.cpp).
    // So the click (sub_0014C6F0 on [[0x2D0D60]+0xD3C8]+0xC) is played here while the right trigger is pulled
    // (kTriggerPulled) on a dry gun. Like the game it asks on every update: the click's own count
    // (+0x1320, set to 3 by each call) keeps a held trigger to one click.
    uint32_t sounds=R32(0x2D0D60),bank=sounds ? R32(sounds+0xD3C8) : 0,owner=bank ? R32(bank+0xC) : 0;
    // So is a launcher pulled while it can't fire, once a pull.
    bool dry_launcher=hand_launcher && requests.launcher && !interaction.launcher_ready;
    if(physical && !waiting && focused && ((tracking.hands[vr::DominantHand()].trigger>vr::kTriggerPulled && interaction.dry) || dry_launcher) && owner) {
        auto saved=ctx;ctx.ecx=sounds;ctx.edx=bank;ctx.eax=owner;
        CallGuest(ctx,0x14C6F0,{});ctx=saved;
    }
    // The launch clip (FP_bns_S_126, the shot's 2.7 s wait at the launcher's [+0xC]+0x20) also reloads it: the barrel
    // opens 0.55 s in. Loaded by hand, the launch ends 0.4 s in, when the grenade has long left (sub_001E8540, on the
    // update it is asked for). Its state (2) ends only once its clip has too (0x1EF06D), and a clip that ends while the
    // state goes on starts again, so the state is ended as its handler does (0x1EF0D1) and the clip jumped to its end,
    // after which the idle plays.
    uint32_t launcher=hand_launcher ? R32(weapon+0xF8) : 0,shells=launcher ? R32(launcher+0x14) : 0;
    uint32_t player=R32(weapon+0xF0),anim=player ? R32(player+0x328) : 0,clip=anim ? R32(anim+0x54) : 0;
    if(launcher && R32(weapon+0xD8)==2 && G<float>(weapon+0xDC)<=0 && owner && clip && ReadCString(anim+0x5C,13)=="FP_bns_S_126") {
        auto saved=ctx;ctx.esi=owner;ctx.ecx=R32(owner+0x12C4);ctx.edx=R32(owner+0x35C);ctx.eax=(R32(owner+0x358)&0xFFFFFF00u)|1;
        CallGuest(ctx,0x147FD0,{ctx.ecx,ctx.eax,ctx.edx});ctx=saved;
        G<uint8_t>(weapon+0x10A)=0;W32(weapon+0xD8,0);
        float end=G<float>(clip+0x1C)-.5f;G<float>(clip+0x14)=G<float>(clip+0x18)=end;
        if(vr::DebugLog()) LOGR("VR launcher: launch ended, its clip jumped to frame %.1f",end);
    }
    __imp__sub_001EEFD0(ctx,base);
    if(launcher && R32(launcher+0x14)<shells) {
        float& wait=G<float>(weapon+0xDC);wait=std::min(wait,.4f);
        if(vr::DebugLog()) LOGR("VR launcher: fired, its clip cut to %.2f s",wait);
    }
    W32(stack+8,fire);W32(stack+12,alternate);W32(stack+16,grenade);W32(stack+20,reload);
}
X86_EXTERN_FUNC(__imp__sub_001BB340);
X86_FUNC(sub_001BB340) {
    if(PhysicalWeapon(ctx.esi)) {Return(ctx,0,0);return;}
    __imp__sub_001BB340(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001BAF70);
X86_FUNC(sub_001BAF70) {
    if(PhysicalWeapon(R32(ctx.edx+4))) {Return(ctx,ctx.eax,0);return;}
    __imp__sub_001BAF70(ctx,base);
}
X86_EXTERN_FUNC(__imp__sub_001BAF30);
X86_FUNC(sub_001BAF30) {
    if(PhysicalWeapon(R32(ctx.eax+4))) {Return(ctx,0,0);return;}
    __imp__sub_001BAF30(ctx,base);
}
} // namespace game
