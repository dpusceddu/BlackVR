#pragma once
#include <array>
#include <cmath>
#include <cstdint>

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
inline float Yaw(Quat q) { auto v=Rotate(q,{0,0,-1}); return std::atan2(-v.x,-v.z); }
struct Hand {
    Pose grip, aim;
    float trigger=0, squeeze=0, stick_x=0, stick_y=0;
    bool primary=false, secondary=false, stick_click=false, menu=false;
};
struct Tracking {
    Pose head;
    std::array<Hand,2> hands;
    double display_seconds=0;
    uint64_t serial=0;
    bool active=false, focused=false;
};
// A complete snapshot is handed between XR/render and game threads.
Tracking ReadTracking();
void PublishTracking(const Tracking& value);
void RequestHaptic(int hand, float amplitude, float seconds);
} // namespace vr
