#pragma once
#include <string>

// The VR DEBUG rows of RECOMP SETTINGS, for trying things out without playing up to them. Each shows its
// value, stepped first when step is not zero. The menu only asks; the game's tick (VrTick) applies it.
namespace game::debug {

std::string Gun(int step);         // the gun put in the hands once play resumes, NONE for none
std::string Suppressor(int step);  // whether the held gun has a suppressor, as if picked up
std::string Refill(int step);      // fills the held gun's magazine and its ammunition
std::string NoDamage(int step);    // health held at full
std::string Flourishes(int step);  // whether the guns' idles skip their flourishes (on at start)
std::string Smoothing(int step);   // the held gun's turning smoothed while the hand is nearly still (on at start)
std::string BodyTracking(int step);  // whether the seen body follows body tracking (on at start; OFF (UNSUPPORTED
                                     // HEADSET) on a headset without it)

}  // namespace game::debug
