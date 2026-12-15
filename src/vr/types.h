#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace vr {
struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(Vec3 b) const { return {x+b.x, y+b.y, z+b.z}; }
    Vec3 operator-(Vec3 b) const { return {x-b.x, y-b.y, z-b.z}; }
    Vec3 operator*(float k) const { return {x*k, y*k, z*k}; }
    float Length() const { return std::sqrt(x*x+y*y+z*z); }
};
struct Quat { float x=0, y=0, z=0, w=1; };
struct Pose { Quat rotation; Vec3 position; bool valid=false; };
inline Vec3 Rotate(Quat q, Vec3 v) {
    Vec3 t{2*(q.y*v.z-q.z*v.y), 2*(q.z*v.x-q.x*v.z), 2*(q.x*v.y-q.y*v.x)};
    return v+t*q.w+Vec3{q.y*t.z-q.z*t.y,q.z*t.x-q.x*t.z,q.x*t.y-q.y*t.x};
}
inline Quat Conjugate(Quat q) { return {-q.x,-q.y,-q.z,q.w}; }
inline Quat Multiply(Quat a, Quat b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
            a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,
            a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
inline float Yaw(Quat q) { auto v=Rotate(q,{0,0,-1}); return std::atan2(-v.x,-v.z); }
// Head yaw that stays well-defined when looking straight up or down by falling back to the top of the head.
inline float HeadYaw(Quat q) {
    Vec3 ahead=Rotate(q,{0,0,-1});
    if(std::hypot(ahead.x,ahead.z)<.2f) ahead=Rotate(q,{0,ahead.y<0 ? 1.f:-1.f,0});
    return std::atan2(-ahead.x,-ahead.z);
}
// Where the virtual screen for menus and films stands in tracking space: `distance` ahead of the head, centred at the
// eyes' height, upright and facing back at it, turned with the head's yaw alone. A head looking almost straight up or
// down takes its yaw from the top of the head, which then points forward or back.
inline Pose ScreenPose(const Pose& head,float distance) {
    float yaw=HeadYaw(head.rotation);
    Quat turn{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)};
    return {turn,head.position+Rotate(turn,{0,0,-distance}),head.valid};
}
struct Hand {
    Pose grip, aim;
    float trigger=0, squeeze=0, stick_x=0, stick_y=0;
    bool primary=false, secondary=false, stick_click=false, menu=false;
};
// The upper body from the runtime's body tracking (XR_FB_body_tracking), in tracking space: the hips, the base of the
// neck and the roots of the upper arms. Set only while the runtime tracks the body and locates all four. `offered`
// says the headset supports body tracking at all, whether or not the tracker is running, and `fidelity_offered` that
// the game may also choose its fidelity (XR_META_body_tracking_fidelity).
struct TrackedBody {
    Vec3 hips, neck;
    std::array<Vec3,2> shoulders; // left, right
    std::array<Vec3,2> elbows;    // left, right: the roots of the forearms, while `elbows_valid`
    bool valid=false, offered=false, elbows_valid=false, fidelity_offered=false;
};
struct Tracking {
    Pose head;
    std::array<Hand,2> hands;
    TrackedBody body;
    double display_seconds=0;
    uint64_t serial=0;
    bool active=false, focused=false, external_pacing=false;
    float eye_height=-1; // the head's height above the floor, below zero when the runtime has no floor
    uint32_t recenters=0; // how many times the runtime has recentred the tracking space (holding the Meta button)
};
// A complete snapshot is handed between XR/render and game threads.
Tracking ReadTracking();
Tracking ReadGameTracking();
// Latch once per native game frame; rendering may use a newer prediction.
Tracking LatchGameTracking();
void PublishTracking(const Tracking& value);
// Whether the game wants the runtime's body tracking running: it shows the body (VR SETTINGS: PLAYER BODY) and BODY
// TRACKING isn't OFF. The game says so each tick; until it has, -1, the tracker isn't started.
void WantBodyTracking(bool on);
int BodyTrackingWanted();
// The body tracking fidelity the game asks for (VR SETTINGS: BODY TRACKING HIGH or LOW): 1 high, 0 low, -1 not
// said yet.
void WantHighFidelityBody(bool high);
int HighFidelityBodyWanted();
// Mirror a point or pose across `frame`'s local x = 0 plane (e.g. a gun's sagittal bore plane).
// Mirroring a pose also negates its local X axis so it remains a proper right-handed rotation
// (converting between a left controller/hand frame and its mirrored right counterpart).
inline Vec3 MirrorPointInFrame(const Pose& frame, Vec3 point) {
    Vec3 local = Rotate(Conjugate(frame.rotation), point - frame.position);
    local.x = -local.x;
    return frame.position + Rotate(frame.rotation, local);
}
inline Pose MirrorInFrame(const Pose& frame, const Pose& pose) {
    Vec3 lp = Rotate(Conjugate(frame.rotation), pose.position - frame.position);
    lp.x = -lp.x;
    Quat lq = Multiply(Conjugate(frame.rotation), pose.rotation);
    lq = {lq.x, -lq.y, -lq.z, lq.w};
    return {Multiply(frame.rotation, lq), frame.position + Rotate(frame.rotation, lp), frame.valid && pose.valid};
}
void SetLeftHanded(bool on);
bool LeftHanded();
void SetSwapSticks(bool on);
bool SwapSticks();
inline int DominantHand() { return LeftHanded() ? 0 : 1; }
inline int OffHand() { return LeftHanded() ? 1 : 0; }
inline int MoveHand() { return SwapSticks() ? 1 : 0; }
inline int TurnHand() { return 1 - MoveHand(); }
void RequestHaptic(int hand, float amplitude, float seconds);
// VR SETTINGS: HAPTICS, game::Options::vr_haptics: 0 off, 1 low, 2 medium, 3 high.
void SetHapticsLevel(uint32_t level);
// Right-stick turning in VR: 0 for smooth (90 deg/s), otherwise snap turn angle in degrees (15..90).
void SetTurn(uint32_t degrees);
struct Scene {
    bool gameplay=false;
    uint32_t weapon=0;
    Pose game_head; // orientation applied to the game camera; translation origin before physical leaning
    float crouch=0; // how far the head is below the highest it has stood since recentring, in metres
};
Scene ReadScene();
// A scope's own picture and where it is shown, in tracking space. The picture is drawn from `camera` (at the
// objective, -Z along the barrel) and laid on the eyepiece's lens, `eyepiece` (its centre, -Z towards the target).
struct ScopeView {
    Pose camera, eyepiece;
    float radius=0;     // the eyepiece lens's, in metres
    float apparent=0;   // the tangent of the half field the eyepiece shows the picture over
    float field=0;      // the tangent of the picture's own half field: `apparent` over the magnification
    float at_eye=0;     // 0 to 1, how squarely an eye sits behind the eyepiece; the picture is drawn above 0
    bool valid=false;
};
// Shared by automatic aim and the lens compositor: full light to 16 cm behind
// the eyepiece, fading out by 22 cm. Crossing the lens still hides the picture.
inline float ScopeEyeRelief(float behind) {
    auto smooth=[](float a,float b,float x) {float t=std::clamp((x-a)/(b-a),0.f,1.f);return t*t*(3-2*t);};
    return (1-smooth(.16f,.22f,behind))*smooth(-.01f,.01f,behind);
}
void SetScope(const ScopeView& view);
ScopeView ReadScope();
// A drawn gun's mesh part modelled on its left side only, by the address of its vertex data, and the plane through
// the bore, in tracking space, that VR mirrors it across to close the right side. While its ammunition is out of the
// gun, `kept` holds the part's triangles without those on the ammunition, as a list, for the draw of the part's
// `count` indices: the mirrored copy draws only those, so a magazine in the hand or falling isn't mirrored too.
// A part drawn only mirrored (`replace`) skips its own draw, except, while `kept` is given, `ammo`: the ammunition's
// triangles, drawn where they are. The renderer mirrors across the planes in the gun draw's state (State::vr_mirror),
// taken from the weapon frame the gun was submitted with, not across these, which may be a tick newer.
struct MirrorPart {
    uint32_t vertices=0,count=0;
    std::shared_ptr<const std::vector<uint16_t>> kept,ammo;
    // A magazine's own triangles, drawn a second time mirrored across their own plane (FeedCover's gun only)
    std::shared_ptr<const std::vector<uint16_t>> magazine;
    bool replace=false;       // true: draw mirrored only (except `ammo` unmirrored); false: draw both original and mirrored
    bool keep_original=false; // when !replace && kept: draw only `kept` unmirrored and full part mirrored (left-handed HVY inserted)
};
struct OpenSide {
    std::array<MirrorPart,4> parts{};
    uint32_t part_count=0;
    Vec3 point, normal;
    bool valid=false;
    Vec3 magazine_point, magazine_normal;
    bool magazine_valid=false;
};
void SetOpenSide(const OpenSide& side);
OpenSide ReadOpenSide();
void SetGameplay(bool playing, uint32_t weapon);
// The drawn left forearm in tracking space, as the arm was last posed: the wrist joint and the elbow. Read back
// invalid once no arm has been posed for a quarter of a second.
struct Forearm { Vec3 wrist, elbow; bool valid=false; };
void PublishLeftForearm(const Forearm& forearm);
Forearm ReadLeftForearm();
bool HeadLook(float& yaw_degrees, float& pitch_degrees,float current_pitch_degrees);
// Forgets the game head while a level loads: as on a level's first start, the frame stays on the flat screen until
// the game's camera next looks with the head, which recentres on it.
void ResetGameHead();
// Lowers the game head's origin by the height the game camera was lowered for the real crouch, so the eyes stay
// on the real head.
void SetCrouchView(float lowered);
} // namespace vr
