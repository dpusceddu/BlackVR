#pragma once
namespace input { struct Pad; }
namespace vr {
// what the left stick moves along in gameplay: the head, as the game's camera does; the head as the stick left its
// centre; or the left controller. The values are game::Options::vr_movement's.
enum class Movement { Head, LatchedHead, Hand };
void SetMovement(Movement movement);
void SetWeaponCycle(bool on);
bool WeaponCycleEnabled();
bool ApplyPad(int port, input::Pad& pad);
}
