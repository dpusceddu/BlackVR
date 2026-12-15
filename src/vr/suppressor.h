#pragma once
#include "vr/interaction.h"

namespace vr {
// The game draws a fitted suppressor in the muzzle's frame, a tube running forward along the bore
// from the muzzle. In VR it is taken off and fitted by hand along that line, and kept on the left of
// the chest in between.
struct Suppressor {
    bool available=false;        // the held gun takes one and the player has its model
    bool fitted=false;           // the gun's own flag
    bool fit=false,remove=false; // set by UpdateWeapon: commit to the gun this tick
    float radius=0;              // the game's tube, measured from its mesh; 0 until measured
};
enum class SuppressorPlace { None, Muzzle, Hand, Chest };
constexpr float kSuppressorLength=.15f;
// The tube's back end slides the last 4 cm back along the bore onto the muzzle, at any roll.
inline Socket SuppressorSocket(Vec3 muzzle) {
    Socket s;
    s.seated={{},muzzle,true};s.open={{},muzzle+Vec3{0,0,-.04f},true};
    return s;
}
// Where a hand closes on it: 8 cm ahead of the wrist (the hand's pose), where the pistol's magazine grasp holds a
// magazine.
constexpr Vec3 kSuppressorFist{.02f,.01f,-.08f};
// Held across the fist, as a magazine is, `along` metres from its back end (its middle unless taken hold of
// elsewhere) at the fist's middle: its axis runs from the little finger to the thumb (the hand's +Y), its front end
// out by the thumb, or the other way round, as the hand took it. Fitted with tools/grip on GK1 (1.80 cm) and
// SM3/MP1 (2.64 cm): palm against the underside, fingers wrapped round it and thumb pressing against its side.
constexpr Vec3 kSuppressorAcross{.0180f,.0020f,-.0760f}; // the fist's middle, less the radius
constexpr float kSuppressorRadius=.015f;                // until the game's mesh is measured
inline Pose SuppressorFromHand(float along,float radius,bool thumb_forward) {
    constexpr float h=.70710678f;
    Quat turn=thumb_forward ? Quat{h,0,0,h}:Quat{-h,0,0,h}; // the tube's front (its -Z) to the hand's +Y or -Y
    Vec3 middle=kSuppressorAcross+Vec3{radius>0 ? radius:kSuppressorRadius,0,0};
    return {turn,middle+Rotate(turn,Vec3{0,0,along}),true};
}
inline HandGrasp SuppressorGrasp(float radius) {
    static constexpr float narrow_curl[4][3]={
        {.9520f,1.3523f,2.4577f},{1.0612f,1.3972f,2.5691f},{.8892f,1.5845f,2.3822f},{.3983f,1.4906f,1.4906f}};
    static constexpr float wide_curl[4][3]={
        {.8356f,1.0169f,1.9385f},{.9263f,1.0444f,2.0406f},{.7643f,1.1553f,1.9276f},{.3433f,1.1183f,1.2059f}};
    static constexpr Vec3 narrow_thumb[3]={{-.3993f,-.7843f,.4748f},{-.3374f,.2577f,.9054f},{-.6549f,.7541f,-.0495f}};
    static constexpr Vec3 wide_thumb[3]={{-.4494f,-.7116f,.5401f},{-.0612f,.2606f,.9635f},{-.7035f,.6254f,.3375f}};
    float r=radius>0 ? radius:kSuppressorRadius;
    float t=std::clamp((r-.0180f)/(.0264f-.0180f),-.2f,1.6f);
    HandGrasp g;g.valid=true;
    for(int f=0;f<4;f++) for(int j=0;j<3;j++) g.curl[f][j]=narrow_curl[f][j]*(1-t)+wide_curl[f][j]*t;
    for(int k=0;k<3;k++) g.thumb[k]=Normalized(narrow_thumb[k]*(1-t)+wide_thumb[k]*t);
    return g;
}
inline Pose SuppressorInHand(const Pose& hand,float along,float radius,bool thumb_forward) {
    return Attach(hand,SuppressorFromHand(along,radius,thumb_forward));
}
// Where along a tube whose back end is at `tube` a fist holds it, kept 2 cm in from either end.
inline float SuppressorAlong(const Pose& tube,Vec3 fist) {
    return std::clamp(-Rotate(Conjugate(tube.rotation),fist-tube.position).z,.02f,kSuppressorLength-.02f);
}
// The body's facing, from the head's (`pitch` its pitch, radians up): it is dragged along once the head turns
// more than 30 degrees away from it, and otherwise eases towards the head's facing, slowly (about 2 seconds)
// so that glancing around does not turn the chest but turning on the spot settles, and quickly (about a
// quarter of a second) while looking down more than 35 degrees, as when looking for something on the chest.
inline float BodyYaw(float body,float head,float pitch,float dt) {
    constexpr float kPi=3.14159265f,kSlack=.52f;
    float turn=std::remainder(head-body,2*kPi);
    if(turn>kSlack) {body+=turn-kSlack;turn=kSlack;}
    if(turn<-kSlack) {body+=turn+kSlack;turn=-kSlack;}
    body+=turn*(1-std::exp(-(pitch<-.61f ? 4.f:.5f)*dt));
    return std::remainder(body,2*kPi);
}
// Kept upright, front end up, on the left of the chest, facing the way the body faces, below the neck: 10 cm below and 9 cm
// behind the eyes, where nodding or turning the head moves it least. Hanging front-up gives a natural palm-up/inward
// chest grab with the thumb forward so insertion onto the barrel stays comfortable from below.
inline Pose SuppressorOnChest(const Pose& head,float body_yaw) {
    Quat facing{0,std::sin(body_yaw*.5f),0,std::cos(body_yaw*.5f)},hanging{.70710678f,0,0,.70710678f}; // -Z turned up
    Vec3 neck=head.position+Rotate(head.rotation,{0,-.10f,.09f});
    float side=LeftHanded() ? .12f:-.12f;
    return {Multiply(facing,hanging),neck+Rotate(facing,{side,-.30f,-.19f}),true};
}
constexpr float kChestReach=.12f;
// How far a point is from the fitted tube, in gun space.
inline float SuppressorDistance(Vec3 muzzle,Vec3 point) {
    float along=std::clamp(muzzle.z-point.z,0.f,kSuppressorLength);
    return (point-Vec3{muzzle.x,muzzle.y,muzzle.z-along}).Length();
}
} // namespace vr
