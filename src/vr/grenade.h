#pragma once
#include "vr/suppressor.h"
#include <array>

namespace vr {
// Hand grenades are kept on the right of the chest, across from the suppressor, where one is drawn while any are
// left. A fresh grip of the free left hand there takes it into the fist. Let go, it is thrown at the speed the fist
// was moving and goes off 2 s later, as one the game throws does; let go back on the chest, it goes back there.
// Until it is thrown it is only drawn: the game's grenade is spawned as the hand lets go.
struct HandGrenade {
    bool held=false;              // the left hand holds one, at `pose`
    bool taken=false;             // set on the update a grenade is taken from the chest
    bool thrown=false;            // set on the update it is let go: thrown at `velocity`, from `pose`
    bool put_back=false;          // or put back on the chest
    Pose pose;                    // the grenade's centre, turned with the hand
    Pose chest;                   // where the one waiting on the chest is drawn; invalid without the head
    Vec3 velocity;                // tracking space, metres a second
};
// The grenade's centre in the fist, where a suppressor is held: 8 cm ahead of the wrist.
constexpr Vec3 kGrenadeFist=kSuppressorFist;
inline Pose GrenadeInHand(const Pose& hand) {return Attach(hand,{{},kGrenadeFist,true});}
// Where a grenade waits and is taken from: the suppressor's place on the chest mirrored to the right, at the
// suppressor's middle height, 10 cm below the neck and 19 cm ahead of it, turned with the body.
inline Pose GrenadeOnChest(const Pose& head,float body_yaw) {
    Quat facing{0,std::sin(body_yaw*.5f),0,std::cos(body_yaw*.5f)};
    Vec3 neck=head.position+Rotate(head.rotation,{0,-.10f,.09f});
    return {facing,neck+Rotate(facing,{.12f,-.30f+kSuppressorLength*.5f,-.19f}),head.valid};
}
// A throw is faster in the game than the hand: the room and the arm's reach cut a real throw short. 1.5 times
// takes a firm 10 m/s overhand throw to 15 m/s.
constexpr float kThrowGain=1.5f;
// The fist's recent path, for the velocity it is let go at. The grip opens after the arm has peaked, so the throw
// takes the fastest stretch of kThrowSpan seconds that ended in the last kThrowLookBack seconds.
constexpr double kThrowSpan=.05,kThrowLookBack=.15;
struct ThrowTracker {
    struct Sample {double t=0;Vec3 p;};
    static constexpr int kSize=48;
    std::array<Sample,kSize> samples{};int count=0,next=0;
    void Reset() {count=0;next=0;}
    void Add(double t,Vec3 p) {
        if(count && t<=samples[size_t((next+kSize-1)%kSize)].t) return; // a repeated tracking sample
        samples[size_t(next)]={t,p};next=(next+1)%kSize;count=std::min(count+1,kSize);
    }
    const Sample& Back(int i) const {return samples[size_t((next+kSize-1-i)%kSize)];} // 0 the newest
    Vec3 Velocity() const {
        Vec3 best;float fastest=-1;
        if(count<2) return best;
        double newest=Back(0).t;
        for(int end=0;end<count && newest-Back(end).t<=kThrowLookBack;end++) {
            const auto& e=Back(end);
            for(int start=end+1;start<count;start++) {
                const auto& s=Back(start);
                if(e.t-s.t<kThrowSpan) continue;
                Vec3 v=(e.p-s.p)*float(1/(e.t-s.t));
                if(v.Length()>fastest) {fastest=v.Length();best=v;}
                break;
            }
        }
        return best;
    }
};
} // namespace vr
