#pragma once
namespace input { struct Pad; }
namespace vr {
// what the left stick moves along in gameplay: the head, as the game's camera does, or the left controller
enum class Movement { Head, Hand };
void SetMovement(Movement movement);
bool ApplyPad(int port, input::Pad& pad);
}
