#pragma once
// Recording a headset session and replaying it without a headset, so a change to how the arms and hands are drawn can
// be looked at against a player's real motion.
//
// VR DEBUG LOG (in VR DEBUG) starts and stops recording into recordings/<date>-<time>.bvr beside the executable (or
// BLACK_VR_RECORD=DIR when set), and enables verbose VR action logging. Setting BLACK_VR_RECORD=DIR also starts
// recording on launch: each game frame's tracking as the game latched it, each drawn first-person rig (every bone's
// matrix in the first-person model's space, and the head there), a line of game state whenever it changes, and the
// headset's eyes once. A file stops at 1 GB, and none is started with less than 5 GB free.
//
// BLACK_VR_REPLAY=FILE plays a recording's tracking in place of the headset: no OpenXR session is opened, the two eyes
// are drawn side by side into the window from the recorded head, with the recorded eye fields. BLACK_VR_REPLAY_FROM
// and BLACK_VR_REPLAY_TO (seconds from the recording's first frame) pick the stretch played; it holds its first frame
// until the file BLACK_VR_REPLAY_GO exists, with no button pressed, then plays in real time and holds its last. Recording alongside writes
// what the replay drew.
//
// BLACK_VR_REPLAY_PAD=FILE takes the pad from a line written to FILE, "START 250" or "A 250" (a button and how many
// milliseconds it is held: START BACK UP DOWN LEFT RIGHT A B X Y BLACK WHITE LT RT), for reaching a level from the title.
#include "vr/types.h"
#include "vr/stereo.h"
#include <string>
#include <vector>

namespace input { struct Pad; }
namespace vr {
bool DebugLog();
void SetDebugLog(bool on,const std::string& default_dir={});
bool RecordingOn();
void RecordTracking(const Tracking& tracking);
// The headset's eyes, recorded once: their fields' angles and their poses relative to the head.
void RecordEyes(const Eye& left,const Eye& right,const Pose& head);
void RecordRig(const std::string& weapon,const std::vector<std::string>& names,const std::vector<Matrix>& bones,
               const Matrix& head);
void RecordState(const std::string& line);

bool Replaying();
// Publishes the tracking the replay has reached; called once per rendered frame.
void ReplayTick();
// Seconds into the recording the replay has reached, below zero before it starts.
double ReplayTime();
// The recorded eyes relative to the head; false when the recording has none.
bool ReplayEyes(Eye& left,Eye& right);
// The pad while a BLACK_VR_REPLAY_PAD press is held.
bool ReplayPad(input::Pad& pad);
} // namespace vr
