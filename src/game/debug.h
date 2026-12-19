#pragma once
#include <string>

// The VR DEBUG and CHEATS rows of RECOMP SETTINGS, for trying things out without playing up to them. Each shows its
// value, stepped first when step is not zero. Guest changes are queued for VrTick; recoil/smoothing
// tuning is shared with the interaction tick directly.
namespace game::debug {

std::string Gun(int step);         // original NONE/gun selector; queues a give once play resumes
std::string WeaponCycle(int step); // cycles all weapons in campaign order on Y, with suppressor on chest; off at start
std::string Silver(int step);      // swaps first-person weapon models to their silver versions
std::string RecoilGun(int step);   // selects the gun to tune; does not equip it
enum class RecoilValue { Lift, Pushback, Speed, TwoHand, Cap };
std::string Recoil(RecoilValue value,int step);
std::string ResetGunRecoil(int step);
std::string ResetSharedRecoil(int step);
std::string Suppressor(int step);  // whether the held gun has a suppressor, as if picked up
std::string Refill(int step);      // fills the held gun's magazine and its ammunition
std::string InfiniteAmmo(int step); // unlimited reserves and hand grenades
std::string InfiniteMag(int step);  // replenish loaded rounds and launcher shells
std::string OneHitKill(int step);  // lethal player bullets, strikes and blasts
std::string Invisible(int step);    // keep the player off AI target lists
std::string NoDamage(int step);     // prevent incoming damage
std::string Flourishes(int step);  // whether the guns' idles skip their flourishes (on at start)
std::string Smoothing(int step);   // the held gun's turning smoothed while the hand is nearly still (on at start)
std::string DebugLog(int step);    // writes .bvr session recordings and verbose VR action logs (off at start)

}  // namespace game::debug
