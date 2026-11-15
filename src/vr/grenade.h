#pragma once
#include "vr/suppressor.h"
#include <array>

namespace vr {
// Hand grenades are kept on the right of the chest, across from the suppressor, where one is drawn while any are
// left and none is in the hand. A fresh grip of the free left hand there takes it into the fist. Let go, it is thrown at the speed the fist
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
// Where a grenade waits: on the right pectoral, against the vest, at the suppressor's middle height, turned with the
// body. 12 cm right of the neck, across from the suppressor, it sat by the armpit in the headset; 8 cm is over the
// pectoral. The neck is 9 cm behind the eyes and the vest's front 4 cm behind them (kEyesAheadOfChest), so 8 cm ahead
// of the neck puts the grenade's centre 3 cm out from the vest. At the suppressor's 19 cm it floated 14 cm out, where
// the right arm, across the chest to the gun, went through it.
constexpr float kGrenadeAheadOfNeck=.08f,kGrenadeRightOfNeck=.08f;
inline Pose GrenadeOnChest(const Pose& head,float body_yaw) {
    Quat facing{0,std::sin(body_yaw*.5f),0,std::cos(body_yaw*.5f)};
    Vec3 neck=head.position+Rotate(head.rotation,{0,-.10f,.09f});
    return {facing,neck+Rotate(facing,{kGrenadeRightOfNeck,-.30f+kSuppressorLength*.5f,-kGrenadeAheadOfNeck}),head.valid};
}
// Hand grenades are half the size of the game's, on the chest, in the hand and thrown: in the headset the game's size
// stood far too big on the chest, and a third was a little too small.
constexpr float kGrenadeScale=.5f;
// How far a fist is from where a grip takes one: within kChestReach of the drawn grenade or of the 7 cm from it
// towards the middle of the chest. A left hand reaching across closes short of it, and in the headset grips a little
// left of the grenade missed. The suppressor's reach, on the left, ends at the middle of the chest, and this one 11 cm
// past it; the suppressor, checked first, takes a grip where they overlap.
constexpr float kGrenadeReachInwards=.07f;
inline float GrenadeChestDistance(const Pose& chest,Vec3 fist) {
    Vec3 local=Rotate(Conjugate(chest.rotation),fist-chest.position);
    local.x-=std::clamp(local.x,-kGrenadeReachInwards,0.f);
    return local.Length();
}
// The game throws a grenade at about 19 m/s on the level, and faster looking up (sub_001E32A0), and its gravity is
// 20 m/s², twice the real one. Three throws in the headset left the fist at 3.9 to 8.3 m/s; at 1.5 times, 5.8 to
// 12.5 m/s, they dropped short. 2.5 times takes a firm 8 m/s throw to the game's 20.
constexpr float kThrowGain=2.5f;
// The fist's recent path, for the velocity it is let go at. The grip opens after the arm has peaked, so the speed is
// the fastest stretch of kThrowSpan seconds that ended in the last kThrowLookBack seconds. The way is the fist's
// travel over the kThrowAim seconds up to the end of that stretch: the last 50 ms of an overhand throw already turn
// down with the wrist, and a headset throw left 30 degrees below level.
constexpr double kThrowSpan=.05,kThrowLookBack=.15,kThrowAim=.1;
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
    // The fist's travel a second over at least `span` seconds ending at sample `end`, or nothing.
    bool Travel(int end,double span,Vec3& velocity) const {
        const auto& e=Back(end);
        for(int start=end+1;start<count;start++) {
            const auto& s=Back(start);
            if(e.t-s.t<span) continue;
            velocity=(e.p-s.p)*float(1/(e.t-s.t));return true;
        }
        return false;
    }
    Vec3 Velocity() const {
        if(count<2) return {};
        double newest=Back(0).t;float fastest=-1;int peak=-1;
        for(int end=0;end<count && newest-Back(end).t<=kThrowLookBack;end++)
            if(Vec3 v;Travel(end,kThrowSpan,v) && v.Length()>fastest) {fastest=v.Length();peak=end;}
        if(peak<0) return {};
        Vec3 way;
        if(!Travel(peak,kThrowAim,way) || way.Length()<1e-3f) Travel(peak,kThrowSpan,way);
        return Normalized(way)*fastest;
    }
};
} // namespace vr
