#pragma once
#include <cmath>
#include <cstring>

namespace vr {
// Each gun's first-person idle breathes for most of its loop and ends with a flourish: the arms take the gun, rack
// its slide, pull or turn its magazine, spin the revolver's cylinder. In VR the arms follow the controllers, so the
// gun's parts would move on their own and fight the player's hands. With flourishes disabled the idle jumps back
// from `cut` to `back`, frames where every driven bone matches in place, turn and speed (1.5 mm and 0.2 degrees at
// most, measured in the preview), so it loops its breathing. BG1_BNS's idle has no flourish.
struct IdleCut {const char* clip;float cut,back;};
inline constexpr IdleCut kIdleCuts[]={
    {"FP_P_S_001",1196,2},   {"FP_SG_S_001",1367,2},  {"FP_AK_S_001",1063,2},  {"FP_SMG_S_001",1051,83},
    {"FP_RPG_S_001",1904,3}, {"FP_SR_S_001",1171,11}, {"FP_AR_S_001",818,71},  {"FP_hvy_S_001",263,23},
    {"FP_sm3_S_001",434,58}, {"FP_P90_S_001",798,2},  {"FP_M16_S_001",735,2},  {"FP_gk1_S_001",1671,2},
    {"FP_mp1_S_001",492,89}, {"FP_GL_S_001",720,4},   {"FP_mgn_S_001",716,4},
};
// The frame an idle clip plays next. A looping idle's place in its loop is its frame modulo its length (BG1_GRL's
// plays once and holds its last frame). A frame that has just passed the cut carries on from `back` by as much; one
// further in, as when flourishes are disabled during one, starts again at `back`.
inline float IdleFrame(const char* clip,float frame,float length) {
    if(!(length>0) || !(frame>=0)) return frame;
    for(const auto& idle:kIdleCuts) {
        if(std::strcmp(clip,idle.clip) || length<=idle.cut) continue;
        float at=std::fmod(frame,length),past=at-idle.cut;
        if(past<0) return frame;
        return frame-at+idle.back+(past<12 ? past:0);
    }
    return frame;
}
} // namespace vr
