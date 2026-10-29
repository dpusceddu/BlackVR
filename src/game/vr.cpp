#include "vr/types.h"
#include "vr/weapons.h"
#include "game/vr.h"
#include "game/layout.h"
#include "core/log.h"
#include "xdk/hle.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace kernel;
using namespace layout;

namespace game {
static vr::Matrix ReadMatrix(uint32_t at) {
    vr::Matrix m;
    std::memcpy(m.m.data(),HostPtr(at),64);
    // Game vector W lanes also carry unrelated flags; these are affine transforms.
    m.m[3]=m.m[7]=m.m[11]=0;m.m[15]=1;return m;
}
static bool VrPose(uint32_t player,vr::Pose pose,vr::Matrix& world) {
    auto scene=vr::ReadScene();auto tracking=vr::ReadTracking();
    uint32_t actual=R32(kWorld)+kWorldPlayer;
    if(!scene.gameplay || player!=actual || !tracking.active || !tracking.focused || !scene.game_head.valid || !pose.valid) return false;
    pose.position=vr::Rotate(vr::Conjugate(scene.game_head.rotation),pose.position-scene.game_head.position);
    pose.rotation=vr::Multiply(vr::Conjugate(scene.game_head.rotation),pose.rotation);
    // The player's local X points left. Its view matrix flips X before projection.
    pose.position.x=-pose.position.x;pose.position.z=-pose.position.z;
    pose.rotation={-pose.rotation.x,pose.rotation.y,-pose.rotation.z,pose.rotation.w};
    world=vr::Product(vr::Rigid(pose),ReadMatrix(player+0xD0));return true;
}
bool VrMuzzle(uint32_t player,vr::Matrix& world) {
    auto gun=vr::ReadWeapon();if(!gun.id || !gun.aim.valid) return false;
    auto pose=gun.aim;pose.position=pose.position+vr::Rotate(pose.rotation,gun.profile.muzzle);
    return VrPose(player,pose,world);
}

void VrRig(bool begin) {
    struct Saved {uint32_t address;std::array<float,16> matrix;};
    static thread_local std::vector<Saved> saved;
    if(!begin) {
        for(auto& bone:saved) std::memcpy(HostPtr(bone.address),bone.matrix.data(),64);
        saved.clear();return;
    }
    auto gun=vr::ReadWeapon();auto tracking=vr::ReadTracking();
    if(!gun.id || !tracking.active || !tracking.focused || !tracking.hands[0].grip.valid) return;
    uint32_t player=R32(kWorld)+kWorldPlayer,model=R32(player+0x320),anim=R32(player+0x328);
    uint32_t mesh=model ? R32(model) : 0,instance=anim ? R32(anim+0x54) : 0;
    if(!mesh || !instance) return;
    uint32_t count=R32(mesh+0x5C),names=R32(mesh+0x60),remap=R32(R32(anim+0x50)+0x34);
    if(!count || count>192 || !names || !remap) return;
    uint32_t palettes[]={R32(instance+0x50),R32(instance+0x54)};
    for(auto address:palettes) if(!address || !mem::IsCommitted(address) || !mem::IsCommitted(address+count*64-1)) return;
    vr::Matrix left_world,inverse_root;
    if(!VrPose(player,tracking.hands[0].grip,left_world) || !vr::Inverse(ReadMatrix(player+0x460),inverse_root)) return;
    auto left_model=vr::Product(left_world,inverse_root);
    vr::Vec3 target{left_model.m[12],left_model.m[13],left_model.m[14]},hand_delta;
    bool wrist=false,has_magazine=false;
    std::vector<std::string> bone_names(count);
    for(uint32_t i=0;i<count;i++) {
        bone_names[i]=ReadCString(R32(names+i*4),24);
        if(bone_names[i].find("Magazine")!=std::string::npos) has_magazine=true;
        if(bone_names[i]=="Wrist_lft") {
            uint32_t index=R32(remap+i*4);if(index>=count) continue;
            auto matrix=ReadMatrix(palettes[0]+index*64);
            hand_delta=target-vr::Vec3{matrix.m[12],matrix.m[13],matrix.m[14]};wrist=true;
        }
    }
    for(uint32_t i=0;i<count;i++) {
        uint32_t index=R32(remap+i*4);if(index>=count) continue;
        const auto& name=bone_names[i];
        bool shell=gun.profile.loader!=vr::Loader::Magazine && (name.find("Shell")!=std::string::npos || name.find("Rocket")!=std::string::npos);
        bool magazine=shell || name.find(has_magazine ? "Magazine":"Clip")!=std::string::npos;
        bool slide=name.find("Slide")!=std::string::npos || name.find("Bolt")!=std::string::npos || name.find("Pumpgrip")!=std::string::npos;
        float weight=name.find("_lft")!=std::string::npos ? 1.f:0.f;
        if(name=="Shoulder_lft") weight=0;
        if(name=="Elbow_lft") weight=.45f;
        if(name=="Joint_wrist_twist") weight=.8f;
        if(!weight && !magazine && !slide) continue;
        for(uint32_t palette:palettes) {
            uint32_t address=palette+index*64;Saved old{address,{}};
            std::memcpy(old.matrix.data(),HostPtr(address),64);saved.push_back(old);
            auto matrix=ReadMatrix(address);
            if(weight && wrist) for(int j=0;j<3;j++) {
                const float delta[]={hand_delta.x,hand_delta.y,hand_delta.z};matrix.m[12+j]+=delta[j]*weight;
            }
            if(magazine && gun.phase!=vr::ReloadPhase::Ready && gun.phase!=vr::ReloadPhase::NeedsRack) {
                if(gun.magazine_in_hand) {
                    if(shell) matrix=left_model;
                    matrix.m[12]=target.x;matrix.m[13]=target.y;matrix.m[14]=target.z;
                }
                else for(int j=0;j<12;j++) matrix.m[j]=0;
            }
            if(slide) matrix.m[14]-=.08f*gun.mechanism_pull;
            std::memcpy(HostPtr(address),matrix.m.data(),64);
        }
    }
}
static std::string DecodeWeapon(uint32_t weapon) {
    uint32_t manager=R32(0x2D12D0),table=manager ? R32(manager) : 0;
    if(!table) return {};
    uint32_t type=G<uint8_t>(weapon),count=G<uint8_t>(table+1),entries=R32(table+4);
    if(type>=count || !entries) return {};
    uint64_t key=G<uint64_t>(entries+type*0x20);
    char text[13]{};
    for(int i=11;i>=0;i--) {
        int c=int(key%40);key/=40;
        text[i]=c==0?' ':c==1?'-':c==2?'/':c<13?char('0'+c-3):c<39?char('A'+c-13):'_';
    }
    std::string result=text;size_t end=result.find_last_not_of(' ');
    return end==std::string::npos ? "" : result.substr(0,end+1);
}

void VrTick(X86Context&) {
    uint32_t world=R32(kWorld),player=world ? world+kWorldPlayer : 0;
    uint32_t state=world ? R32(world+0x5AE0) : 0;
    bool playing=world && state==0x1C && R32(player+0xC4)==2;
    uint32_t weapon=playing ? R32(player+0x29C) : 0;
    if(weapon && R32(weapon+0xF0)!=player) weapon=0;
    uint32_t ui=R32(kUi);std::string page=ui ? ReadCString(ui+kPageName,64) : "";
    bool immersive=playing && page.empty();
    vr::SetGameplay(immersive,weapon);
    uint32_t magazine=weapon ? R32(weapon+0xF4) : 0;
    uint32_t data=magazine ? R32(magazine+8) : 0;
    uint32_t type=data ? R32(data+0x64) : 0;
    uint32_t clip=magazine ? G<uint16_t>(magazine+0x18) : 0;
    uint32_t reserve=data && type<10 ? G<uint16_t>(player+0x278+type*2) : 0;
    std::string name=weapon ? DecodeWeapon(weapon) : "";
    vr::Ammunition ammo{int(clip),int(reserve),data ? int(R32(data+0x60)) : 0};
    auto tracking=vr::ReadTracking();
    auto interaction_tracking=tracking;interaction_tracking.focused=tracking.focused && immersive;
    auto interaction=vr::UpdateWeapon(weapon,name,interaction_tracking,ammo);
    if(tracking.active && magazine && data && type<10) {
        if(ammo.loaded!=int(clip) || ammo.reserve!=int(reserve)) {
            G<uint16_t>(magazine+0x18)=uint16_t(ammo.loaded);
            G<uint16_t>(player+0x278+type*2)=uint16_t(ammo.reserve);
            if(ammo.loaded>int(clip)) {
                uint32_t firing=R32(magazine+0xC);
                W32(magazine+0x14,firing ? R32(firing+0x98) : 1);
                W32(weapon+0xD8,0);G<uint8_t>(weapon+0x10B)=0;
            }
            LOGR("VR reload %s: %u/%u -> %d/%d (%s)",name.c_str(),clip,reserve,ammo.loaded,ammo.reserve,vr::PhaseName(interaction.phase));
        }
        static uint32_t last_weapon=0,last_clip=0;
        if(last_weapon==weapon && clip<last_clip) vr::RequestHaptic(1,interaction.two_handed ?.45f:.7f,.045f);
        last_weapon=weapon;last_clip=uint32_t(ammo.loaded);
    }
    static const char* debug=std::getenv("BLACK_VR_STATE");
    if(!debug) return;
    static auto next=std::chrono::steady_clock::time_point{};
    auto now=std::chrono::steady_clock::now();if(now<next) return;next=now+std::chrono::milliseconds(250);
    if(FILE* output=std::fopen(debug,"w")) {
        std::fprintf(output,"page=%s\nplaying=%d\nworld=%08X\nworld_state=%X\nplayer=%08X\nweapon=%08X\nweapon_name=%s\nweapon_state=%u\nmagazine=%08X\nclip=%u\nreserve=%u\ncapacity=%u\nburst_remaining=%u\n",
            page.c_str(),immersive,world,state,player,weapon,name.c_str(),weapon ? R32(weapon+0xD8) : 0,
            magazine,clip,reserve,data ? R32(data+0x60) : 0,magazine ? R32(magazine+0x14) : 0);
        std::fprintf(output,"manual=%d\nreload_phase=%s\ncan_fire=%d\ntwo_handed=%d\n",interaction.manual,
                     vr::PhaseName(interaction.phase),interaction.can_fire,interaction.two_handed);
        std::fclose(output);
    }
}

// Match the gun mesh to the controller by replacing the first-person root only while submitting it.
X86_EXTERN_FUNC(__imp__sub_001D25D0);
X86_FUNC(sub_001D25D0) {
    uint32_t player=ctx.ecx,anim=R32(player+0x328);
    vr::Matrix muzzle,local_inverse,player_inverse;
    if(!anim || !VrMuzzle(player,muzzle) || !R32(anim+0x44) ||
       !vr::Inverse(ReadMatrix(R32(anim+0x44)),local_inverse) || !vr::Inverse(ReadMatrix(player+0xD0),player_inverse)) {
        __imp__sub_001D25D0(ctx,base);return;
    }
    std::array<float,16> saved;
    std::memcpy(saved.data(),HostPtr(player+0x420),64);
    auto transform=vr::Product(vr::Product(local_inverse,muzzle),player_inverse);
    std::memcpy(HostPtr(player+0x420),transform.m.data(),64);
    __imp__sub_001D25D0(ctx,base);
    std::memcpy(HostPtr(player+0x420),saved.data(),64);
}

// Bullet direction uses the weapon's target and the game's original spread calculation.
X86_EXTERN_FUNC(__imp__sub_001CEF40);
X86_FUNC(sub_001CEF40) {
    uint32_t weapon=R32(ctx.esi+4);
    vr::Matrix muzzle;
    if(!weapon || !VrMuzzle(R32(weapon+0xF0),muzzle)) {__imp__sub_001CEF40(ctx,base);return;}
    std::array<float,8> saved;
    std::memcpy(saved.data(),HostPtr(weapon+0x10),32);
    uint32_t origin=R32(ctx.esp+4),direction=ctx.edi;
    for(int i=0;i<3;i++) {
        float target=G<float>(origin+i*4)+muzzle.m[8+i]*1000;
        G<float>(weapon+0x10+i*4)=G<float>(weapon+0x20+i*4)=target;
    }
    __imp__sub_001CEF40(ctx,base);
    static bool debug=std::getenv("BLACK_VR_STATE")!=nullptr;
    if(debug) LOGR("VR shot: origin %.3f %.3f %.3f; direction %.3f %.3f %.3f",
       G<float>(origin),G<float>(origin+4),G<float>(origin+8),
       G<float>(direction),G<float>(direction+4),G<float>(direction+8));
    std::memcpy(HostPtr(weapon+0x10),saved.data(),32);
}

// In VR physical mode, the guest must not start a timed automatic reload or transfer rounds on an animation event.
static bool PhysicalWeapon(uint32_t weapon) {
    auto tracking=vr::ReadTracking();auto current=vr::ReadWeapon();
    return weapon && current.id==weapon && current.manual && tracking.active && vr::ReadScene().gameplay;
}
X86_EXTERN_FUNC(__imp__sub_001EEFD0);
void VrWeaponUpdate(X86Context& ctx,uint8_t* base) {
    uint32_t stack=ctx.esp,weapon=R32(stack+4);
    if(!PhysicalWeapon(weapon)) {__imp__sub_001EEFD0(ctx,base);return;}
    auto interaction=vr::ReadWeapon();auto tracking=vr::ReadTracking();
    uint32_t fire=R32(stack+8),alternate=R32(stack+12),reload=R32(stack+20);
    W32(stack+20,0);
    if(!interaction.can_fire || !tracking.focused || !tracking.hands[1].aim.valid) {W32(stack+8,0);W32(stack+12,0);}
    __imp__sub_001EEFD0(ctx,base);
    W32(stack+8,fire);W32(stack+12,alternate);W32(stack+20,reload);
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
