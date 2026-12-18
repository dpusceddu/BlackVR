#pragma once
#include "vr/grasp.h"

namespace vr {
// The MP5's pad and the rifle copies share a frame at the back of the tube.
// The palm and fingers were fitted in Blender around the narrow lower end.
inline constexpr HandGrasp kPadFingers{true,
    {{1.3216f,1.4097f,2.8806f},{1.4f,2.1547f,2.4976f},{1.4f,2.38f,2.4778f},{1.38f,2.4427f,2.4427f}},
    {{-.3696f,-.7907f,.4881f},{-.573f,.2868f,.7678f},{-.1806f,.983f,-.0325f}}};

struct SlidingStock {
    enum class Click {None,Middle,End};
    float open=1,locked=1,grab_z=0;
    bool held=false,armed=false,detent=false;

    static float Nearest(float position) {return std::round(position*2)*.5f;}
    void Cancel() {held=armed=detent=false;open=locked;}
    // Low enough to curl the index finger under the G36C tab at full retraction.
    static Pose Palm(Vec3 mount) {
        return {{0,0,.05f,.99875f},mount+Vec3{-.033f,-.060f,.047f},true};
    }
    // Relative to the fully extended mount. Measure from the actual squeeze
    // so an off-centre grab never changes the length on its own.
    bool Grab(Vec3 point,float travel) {
        if(held) return false;
        Vec3 centre{0,-.052f,.029f-(1-open)*travel};
        if((point-centre).Length()>.053f) return false;
        grab_z=point.z-open*travel;
        detent=open==.5f;
        held=true;
        return true;
    }
    Click Step(Vec3 point,float travel,bool squeezed,float dt) {
        float previous=open;
        bool middle_ready=locked!=.5f || armed;
        bool crossed=false;
        if(held && squeezed) {
            // Rebase only against the physical stops. Keep the controller's
            // travel through the detent even while the pad is stationary.
            float hand=std::clamp((point.z-grab_z)/travel,0.f,1.f);
            grab_z=point.z-hand*travel;
            crossed=(previous<.5f && hand>=.5f) || (previous>.5f && hand<=.5f);
            if(middle_ready && (crossed || std::fabs(hand-.5f)<=.025f)) detent=true;
            open=hand;
            if(detent) {
                // Hold within 9 mm of centre in either direction. Ease back
                // to one-to-one motion by 24 mm without losing any stroke.
                constexpr float hold=.009f,free=.024f;
                float distance=std::fabs(hand-.5f)*travel;
                if(distance>=free) detent=false;
                else {
                    float t=std::clamp((distance-hold)/(free-hold),0.f,1.f);
                    open=.5f+(hand-.5f)*t*t*(3-2*t);
                }
            }
        } else {
            held=detent=false;
            float target=Nearest(open);
            open=std::clamp(target,open-dt*6,open+dt*6);
        }

        // A detent clicks on entry. Leave its wider quiet zone before it
        // can click again, so resting or releasing there doesn't chatter.
        if(std::fabs(open-locked)>.09f) armed=true;
        if(!armed) return Click::None;
        float stop=Nearest(open);
        // A quick stroke can cross the middle between tracking samples.
        if(middle_ready && crossed) stop=.5f;
        else if(std::fabs(open-stop)>(held ? .025f:0.f)) return Click::None;
        locked=stop;
        armed=std::fabs(open-stop)>.09f;
        return stop==.5f ? Click::Middle:Click::End;
    }
};
}
