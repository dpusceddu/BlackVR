#pragma once
#include "vr/grasp.h"

namespace vr {
// SPAS-12 in the first-person mesh frame, +Y up and -Z towards the muzzle.
// The two arms turn together on the pin above the grip. Once clear of the
// receiver the end plate turns down, finishing vertical (155 + 115 degrees).
constexpr Vec3 kStockPin{0,.03475f,.061f},kPlatePin{0,.082f,-.1332f};
constexpr float kStockSwing=155.f/57.29578f;
struct StockPose {
    Quat arms,plate;
    static Quat Turn(float angle) {return {std::sin(angle*.5f),0,0,std::cos(angle*.5f)};}
    explicit StockPose(float open) {
        arms=Turn(open*kStockSwing);
        float t=std::clamp((open-.55f)/.45f,0.f,1.f);
        plate=Multiply(arms,Turn((115.f/57.29578f)*t*t*(3-2*t)));
    }
    Vec3 Position(Vec3 point,bool end) const {
        Vec3 pin=end ? kPlatePin:kStockPin;
        return kStockPin+Rotate(arms,pin-kStockPin)+Rotate(end ? plate:arms,point-pin);
    }
};

// Overhand grasp fitted on the folded SPAS with the receiver as an obstacle.
// The thumb runs along the near rail, the fingers curl over the opposite one.
inline constexpr HandGrasp kStockFingers{true,
    {{1.20f,2.43f,2.43f},{1.22f,2.32f,2.32f},{1.34f,2.04f,2.04f},{1.112f,1.923f,1.927f}},
    {{.3821f,-.7983f,.4653f},{.2098f,-.8976f,.3873f},{.1474f,-.9720f,.1823f}}};

// Hold the perforated arms or the end plate. Measure angular travel from
// the actual grab, so the first squeeze never moves the stock. The wrist
// follows the selected contact while the fingers stay on the moving part.
struct SpasStock {
    float open=0;
    bool extended=false,held=false,latched=false;
    float contact_z=0;
    float last_angle=0;
    void Cancel() {held=false;open=extended ? 1.f:0.f;}
    Pose Palm(Vec3 root) const {
        StockPose pose(open);
        // Keep the folded grasp through the first quarter of the swing, then slide
        // inboard as the plate pivots down towards the little finger.
        float t=std::clamp((open-.25f)/.68f,0.f,1.f);
        float z=contact_z+std::max(0.f,-.061f-contact_z)*t*t*(3-2*t);
        Vec3 palm{-.0146f,.115f,z+.0033f};
        return {Multiply(pose.arms,{.4798f,-.3746f,-.4882f,.6253f}),root+pose.Position(palm,false),true};
    }
    static float Angle(Vec3 p) {return std::atan2(p.y-kStockPin.y,kStockPin.z-p.z);}
    bool Grab(Vec3 point) {
        if(held || (open!=0 && open!=1)) return false;
        StockPose pose(open);
        auto nearest=[&](Vec3 a,Vec3 b,bool plate) {
            Vec3 local=Rotate(Conjugate(plate ? pose.plate:pose.arms),point-pose.Position(a,plate));
            return a+Vec3{0,0,std::clamp(local.z,0.f,b.z-a.z)};
        };
        Vec3 arm=nearest(kPlatePin,{0,.082f,-.025f},false);
        Vec3 pad=nearest({0,.082f,-.201f},kPlatePin,true);
        float da=(pose.Position(arm,false)-point).Length(),dp=(pose.Position(pad,true)-point).Length();
        if(std::min(da,dp)>.055f) return false;
        contact_z=std::clamp(dp<da ? pad.z:arm.z,-.160f,-.065f);
        held=true;latched=false;last_angle=Angle(point);
        return true;
    }
    // Return true once, when a new detent seats. A short stroke springs back.
    bool Step(Vec3 point,bool squeezed,float dt) {
        if(held && squeezed) {
            if(latched) return false;
            float angle=Angle(point);
            float delta=std::remainder(angle-last_angle,6.2831853f);
            last_angle=angle;
            // Crossing the pin is not a swing over the receiver.
            if(std::hypot(point.y-kStockPin.y,point.z-kStockPin.z)<.05f || std::fabs(delta)>1.2f) {
                Cancel();return false;
            }
            open=std::clamp(open+delta/kStockSwing,0.f,1.f);
            if(extended ? open>.035f:open<.965f) return false;
            open=extended ? 0.f:1.f;
        } else {
            held=false;
            float step=dt*4.f;
            open=open>=.5f ? std::min(1.f,open+step):std::max(0.f,open-step);
        }
        if(open!=(extended ? 0.f:1.f)) return false;
        latched=held;extended=!extended;
        return true;
    }
};
} // namespace vr
