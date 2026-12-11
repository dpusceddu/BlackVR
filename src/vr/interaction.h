#pragma once
#include "vr/grasp.h"

namespace vr {
// Weapon interactions are built from gun-space primitives evaluated from the tracked
// hand every frame. A reload succeeds because of where the item is, never because of
// the pose at the instant the grip opens.

// A socket draws a held item along one straight insertion path: from the pose at which
// its feed point meets the opening to the fully inserted pose.
struct Socket {
    Pose open, seated; // item origin, gun space
    Vec3 feed;         // item-local point that enters first
    Vec3 key;          // item-local unit axis that must face its open-pose way; zero allows any roll
    float capture_radius=.045f, retention_radius=.075f;
    float capture_before=.04f, overshoot=.03f;               // metres outside the opening / past the seat
    float capture_cos=.643f, retention_cos=.26f, key_cos=.5f; // 50, 75 and 60 degrees
    float commit=.9f;  // insertion fraction that loads while still held
};
// Depth is a fraction of the travel; negative depths lie outside the opening. `roll` and `tilt` keep a round item as the
// hand holds it (SocketKeepHand).
struct SocketState {bool captured=false;float depth=0,snap=0;Quat roll,tilt;};

inline Vec3 SocketEntry(const Socket& s) {return s.open.position+Rotate(s.open.rotation,s.feed);}
inline float SocketTravel(const Socket& s) {return (s.seated.position-s.open.position).Length();}
inline Vec3 SocketAxis(const Socket& s) {return Normalized(s.seated.position-s.open.position);}
inline Pose SocketPose(const Socket& s,const Pose& gun,float depth,Quat roll={},Quat tilt={}) {
    auto local=BlendPose(s.open,s.seated,std::clamp(depth,0.f,1.f));
    local.position=s.open.position+(s.seated.position-s.open.position)*depth;
    local.rotation=Multiply(BlendRotation(tilt,{},std::clamp(depth*2.5f,0.f,1.f)),Multiply(local.rotation,roll));
    return Attach(gun,local);
}
// The shortest turn carrying direction `from` onto `to`.
inline Quat TurnOnto(Vec3 from,Vec3 to) {
    auto cross=[](Vec3 a,Vec3 b) {return Vec3{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};};
    from=Normalized(from);to=Normalized(to);
    float d=Dot(from,to);
    if(d<-.9999f) {
        auto side=Normalized(cross(from,std::fabs(from.x)<.9f ? Vec3{1,0,0}:Vec3{0,1,0}));
        return {side.x,side.y,side.z,0};
    }
    auto c=cross(from,to);float n=std::sqrt(c.x*c.x+c.y*c.y+c.z*c.z+(1+d)*(1+d));
    return {c.x/n,c.y/n,c.z/n,(1+d)/n};
}
// A round item (a grenade, a shell) goes in whatever its roll about its own axis, and straightens as it is pushed in:
// `roll` turns the path's pose about the item's axis to the roll the item has in the hand, and `tilt` (gun space) is the
// shortest turn from the path's axis to the item's, which SocketPose gives in full at the opening and none at the seat.
// The hand holding it then keeps its own turn at the opening and is turned onto the path as it pushes the item home.
inline void SocketKeepHand(const Socket& s,SocketState& state,const Pose& gun,const Pose& item) {
    auto path=SocketPose(s,gun,state.depth);
    auto axis=Rotate(Conjugate(s.open.rotation),SocketAxis(s)); // the item's own, along the path at the opening
    auto held=Rotate(item.rotation,axis),along=Rotate(path.rotation,axis);
    state.roll=Multiply(Conjugate(path.rotation),Multiply(TurnOnto(held,along),item.rotation));
    state.tilt=Multiply(Conjugate(gun.rotation),Multiply(TurnOnto(along,held),gun.rotation));
}
struct SocketReading {float alignment=-1,key=-1,depth=0,lateral=0;};
inline SocketReading ReadSocket(const Socket& s,const Pose& gun,const Pose& item) {
    if(!gun.valid || !item.valid) return {};
    auto inverse=Conjugate(gun.rotation);
    auto rotation=Multiply(inverse,item.rotation);
    auto offset=Rotate(inverse,item.position+Rotate(item.rotation,s.feed)-gun.position)-SocketEntry(s);
    auto axis=SocketAxis(s);float along=Dot(offset,axis);
    // Compare the item's own axes with the ones it has at the opening.
    float alignment=Dot(Rotate(rotation,Rotate(Conjugate(s.open.rotation),axis)),axis);
    float key=s.key.Length()>0 ? Dot(Rotate(rotation,s.key),Rotate(s.open.rotation,s.key)):1.f;
    return {alignment,key,along/SocketTravel(s),(offset-axis*along).Length()};
}
// Returns true on the frame the item is captured. A captured item follows the hand's
// projection onto the path, stopping at the seat, until it is pulled back out, twisted
// away or moved clearly off the path. Capture is generous; the path supplies precision.
inline bool TrackSocket(const Socket& s,SocketState& state,const Pose& gun,const Pose& item,float dt) {
    auto reading=ReadSocket(s,gun,item);
    float travel=SocketTravel(s),metres=reading.depth*travel;
    bool was=state.captured;
    if(!was) {
        state.snap=0;
        state.captured=reading.alignment>s.capture_cos && reading.key>s.key_cos &&
            reading.lateral<s.capture_radius && metres>-s.capture_before && metres<travel+s.overshoot;
    } else {
        state.captured=reading.alignment>s.retention_cos && reading.key>0 &&
            reading.lateral<s.retention_radius && metres>-s.capture_before-.015f;
    }
    if(state.captured) {
        state.depth=std::clamp(reading.depth,-s.capture_before/travel,1.f);
        state.snap=std::min(1.f,state.snap+dt*15);
    }
    return state.captured && !was;
}
// Rebuild a socket's path from a seat reported by the native rig.
inline void SeatSocket(Socket& s,Vec3 seated,Vec3 axis,float travel) {
    s.seated.position=seated;s.open.position=seated-axis*travel;
}
// The rendered item eases from the hand onto the path instead of popping.
inline Pose SocketHeld(const Socket& s,const SocketState& state,const Pose& gun,const Pose& item) {
    return state.captured ? BlendPose(item,SocketPose(s,gun,state.depth,state.roll,state.tilt),state.snap):item;
}

// A rail carries a grasped mechanism (slide, bolt, pump) from its rest point along one
// axis. Pull is measured from where the hand took hold, so grabbing never jumps.
struct Rail {
    Vec3 rest, axis; // grasp point at rest and unit pull direction, gun space
    float travel=.08f, grab_radius=.12f, retention_radius=.18f;
    float grab_ahead=0; // how far ahead of the rest point the part may also be taken hold of (a slide's front)
};
// `reached` latches a full stroke, so a pump can require the return stroke as well.
struct RailState {bool held=false,reached=false;float grab=0,pull=0;};
struct RailReading {float along=0,distance=0;};
inline RailReading ReadRail(const Rail& r,const Pose& gun,Vec3 hand) {
    auto offset=Rotate(Conjugate(gun.rotation),hand-gun.position)-r.rest;
    float along=Dot(offset,r.axis);
    return {along,(offset-r.axis*std::clamp(along,-r.grab_ahead,r.travel)).Length()};
}
inline bool GrabRail(const Rail& r,RailState& state,const Pose& gun,Vec3 hand) {
    auto reading=ReadRail(r,gun,hand);
    if(reading.distance>=r.grab_radius) return false;
    state={true,false,reading.along,0};return true;
}
// Returns false once the hand slips off the stroke that starts where it took hold; a
// released mechanism springs back to rest.
inline bool TrackRail(const Rail& r,RailState& state,const Pose& gun,Vec3 hand) {
    auto reading=ReadRail(r,gun,hand);
    auto offset=Rotate(Conjugate(gun.rotation),hand-gun.position)-r.rest;
    float distance=(offset-r.axis*std::clamp(reading.along,state.grab,state.grab+r.travel)).Length();
    if(!state.held || distance>r.retention_radius) {state={};return false;}
    state.pull=std::clamp((reading.along-state.grab)/r.travel,0.f,1.f);
    state.reached=state.reached || state.pull>=1;return true;
}
} // namespace vr
