#pragma once
#include <cstdint>

namespace vr {
enum class EquipAnimation {None,Draw,Holster};
// Native first-person commands 6/7 draw/holster. Restrict them to inventory
// transitions: command 6 also appears in scripted actions outside equipping.
inline EquipAnimation EquipAnimationFor(uint32_t command,uint32_t state,uint32_t inventory) {
    if(command==6 && (state==9 || inventory==1 || inventory==2)) return EquipAnimation::Draw;
    if(command==7 && (state==10 || state==11) && (inventory==1 || inventory==2)) return EquipAnimation::Holster;
    return EquipAnimation::None;
}
// A hard-cut idle is safe to register after its palette has been evaluated in
// a later game frame. A different weapon/controller/clip cannot borrow it.
struct EquippedPose {
    uint32_t weapon=0,controller=0,clip=0,animation=0,frame=0;
    bool Matches(uint32_t held,uint32_t anim,uint32_t node,uint32_t playing,uint32_t now) const {
        return weapon && weapon==held && controller==anim && clip==node && animation==playing && frame!=now;
    }
};
} // namespace vr
