// Fit the left hand to a part of a gun model, contact first: the hand is placed from a statement of where it holds
// the part, the fingers and thumb are closed on the part's triangles with the game's own solver (vr::WrapFingers),
// and the result is checked and written out as the values the game's profiles take (src/vr/weapons.cpp).
//
// Build (from the repository's root):
//   c++ -std=c++20 -O2 -I src -o grip_fit tools/grip/grip_fit.cpp
// Run:
//   grip_fit joints.json part.txt [key=value ...]
// joints.json is `model.py MODEL.db hand`, part.txt `model.py MODEL.db part BONE`: the part's triangles in the gun
// frame, relative to its bone's origin. That is the item's frame: a held item's pose (item_from_hand) puts its bone's
// origin there. Where the hand is, either:
//   held=qx,qy,qz,qw,px,py,pz    the item in the hand, as the profile's Pose (the controller's frame: +X into the
//                                palm, +Y to the thumb, -Z along the fingers, the origin at the wrist)
//   hand=qx,qy,qz,qw palm_at=x,y,z
//                                the hand's rotation in the item's frame and its palm (halfway from the wrist to the
//                                middle finger's knuckle) there, as a fitted rack or support grasp has them
//   palm=x,y,z fingers=x,y,z at=x,y,z [along=0.5]
//                                the direction from the palm into the item, the fingers' direction, and a point of
//                                the item the palm is pressed onto: the palm's point `along` of the way from the
//                                wrist to the middle knuckle is put on the line through `at` along `palm`, and the
//                                hand pushed along it until its palm touches the item or an obstacle
// and the rest:
//   obstacle=part.txt            another part (the receiver, say), the hand closed clear of it too; repeatable
//   centre=x,y,z                 the middle of what the fingers wrap, in the item's frame (default `at`, or the
//                                item's middle); the thumb wraps round it from the other side
//   thumb=x,y,z                  instead, the thumb's tip pressed onto this point of the item
//   back=radians                 how far a finger's joint may bend back from the one before it (default 0)
//   curl=12 numbers thumbs=9 numbers
//                                check a grasp the profile already has (HandGrasp's curl and thumb) instead of fitting
//   out=draw.txt                 the fitted hand for render.py
// Every position is in metres.
#include "vr/rig.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
using namespace vr;

struct Tri {Vec3 p[3],n[3];};
struct Part {std::string path;Vec3 origin;std::vector<Tri> tris;Vec3 low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};};
static Part ReadPart(const std::string& path) {
    Part part;part.path=path;std::ifstream f(path);std::string line;
    while(std::getline(f,line)) {
        if(line.rfind("#",0)==0) {
            auto at=line.find("origin ");
            if(at!=std::string::npos) sscanf(line.c_str()+at+7,"%f %f %f",&part.origin.x,&part.origin.y,&part.origin.z);
            continue;
        }
        if(line.rfind("t ",0)!=0) continue;
        Tri t;std::istringstream s(line.substr(2));
        for(auto& p:t.p) s>>p.x>>p.y>>p.z;
        for(auto& n:t.n) s>>n.x>>n.y>>n.z;
        for(auto& p:t.p) {
            part.low={std::min(part.low.x,p.x),std::min(part.low.y,p.y),std::min(part.low.z,p.z)};
            part.high={std::max(part.high.x,p.x),std::max(part.high.y,p.y),std::max(part.high.z,p.z)};
        }
        part.tris.push_back(t);
    }
    if(part.tris.empty()) {fprintf(stderr,"no triangles in %s\n",path.c_str());exit(1);}
    return part;
}
// The closest point of a triangle to p, as barycentric weights (Ericson, Real-Time Collision Detection 5.1.5).
static Vec3 Closest(const Tri& t,Vec3 p) {
    Vec3 a=t.p[0],b=t.p[1],c=t.p[2],ab=b-a,ac=c-a,ap=p-a;
    float d1=Dot(ab,ap),d2=Dot(ac,ap);if(d1<=0 && d2<=0) return {1,0,0};
    Vec3 bp=p-b;float d3=Dot(ab,bp),d4=Dot(ac,bp);if(d3>=0 && d4<=d3) return {0,1,0};
    float vc=d1*d4-d3*d2;if(vc<=0 && d1>=0 && d3<=0) {float v=d1/(d1-d3);return {1-v,v,0};}
    Vec3 cp=p-c;float d5=Dot(ab,cp),d6=Dot(ac,cp);if(d6>=0 && d5<=d6) return {0,0,1};
    float vb=d5*d2-d1*d6;if(vb<=0 && d2>=0 && d6<=0) {float w=d2/(d2-d6);return {1-w,0,w};}
    float va=d3*d6-d5*d4;if(va<=0 && d4-d3>=0 && d5-d6>=0) {float w=(d4-d3)/((d4-d3)+(d5-d6));return {0,1-w,w};}
    float denom=1/(va+vb+vc),v=vb*denom,w=vc*denom;return {1-v-w,v,w};
}
// How far p stands outside the part's surface (negative inside): the distance to the nearest triangle, signed by the
// vertex normals blended at the nearest point, summed over every triangle that near (an edge's or a corner's), so a
// point just off a sharp convex edge reads outside from either face; and outside the part's box, always outside.
static float Clearance(const Part& part,Vec3 p) {
    Vec3 out{std::max({part.low.x-p.x,p.x-part.high.x,0.f}),std::max({part.low.y-p.y,p.y-part.high.y,0.f}),
             std::max({part.low.z-p.z,p.z-part.high.z,0.f})};
    if(out.Length()>.05f) return out.Length();
    float best=1e9f;Vec3 at,normal;
    for(const auto& t:part.tris) {
        Vec3 w=Closest(t,p),c=t.p[0]*w.x+t.p[1]*w.y+t.p[2]*w.z;float d=(p-c).Length();
        Vec3 n=Normalized(t.n[0]*w.x+t.n[1]*w.y+t.n[2]*w.z);
        if(d<best-1e-6f) {best=d;at=c;normal=n;}
        else if(d<best+1e-6f) normal=normal+n;
    }
    // Outside the part's box nothing is inside it, whatever the normals say: thin open parts (the AK's bolt carrier)
    // have faces whose normals point every way.
    if(out.Length()>0) return best;
    return Dot(p-at,normal)>=0 ? best:-best;
}
static Vec3 ParseVec(const std::string& s) {Vec3 v;sscanf(s.c_str(),"%f,%f,%f",&v.x,&v.y,&v.z);return v;}
static Quat FromColumns(Vec3 x,Vec3 y,Vec3 z) { // the rotation whose columns are x, y and z
    float t=x.x+y.y+z.z;Quat q;
    if(t>0) {float s=std::sqrt(t+1)*2;q={(y.z-z.y)/s,(z.x-x.z)/s,(x.y-y.x)/s,s/4};}
    else if(x.x>y.y && x.x>z.z) {float s=std::sqrt(1+x.x-y.y-z.z)*2;q={s/4,(y.x+x.y)/s,(z.x+x.z)/s,(y.z-z.y)/s};}
    else if(y.y>z.z) {float s=std::sqrt(1+y.y-x.x-z.z)*2;q={(y.x+x.y)/s,s/4,(z.y+y.z)/s,(z.x-x.z)/s};}
    else {float s=std::sqrt(1+z.z-x.x-y.y)*2;q={(z.x+x.z)/s,(z.y+y.z)/s,s/4,(x.y-y.x)/s};}
    float l=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);return {q.x/l,q.y/l,q.z/l,q.w/l};
}
// The drawn wrist's frame (fingers -X, thumb -Y, palm +Z) and the controller's (palm +X, thumb +Y, fingers -Z).
static Vec3 ToHand(Vec3 w) {return {w.z,-w.y,w.x};}
static Vec3 ToWrist(Vec3 c) {return {c.z,-c.y,c.x};}

static std::array<Vec3,15> J;
static void LoadJoints(const char* path) {
    std::ifstream f(path);std::stringstream ss;ss<<f.rdbuf();std::string s=ss.str();size_t at=0;
    for(int i=0;i<15;i++) {
        at=s.find('[',at);if(at==std::string::npos) {fprintf(stderr,"%s: fewer than 15 joints\n",path);exit(1);}
        sscanf(s.c_str()+at,"[%f, %f, %f]",&J[i].x,&J[i].y,&J[i].z);at++;
    }
}
// The rig's bones as the game reads them (vr.cpp): each joint's -X along its phalanx.
static std::array<Matrix,15> Reference() {
    std::array<Matrix,15> r;
    for(int d=0;d<5;d++) for(int j=0;j<3;j++) {
        int s=d*3+j;Vec3 dir=j<2 ? Normalized(J[s+1]-J[s]):Normalized(J[s]-J[s-1]);
        Vec3 x=dir*-1.f,up=std::fabs(x.z)<.9f ? Vec3{0,0,1}:Vec3{0,1,0};
        Vec3 y=Normalized(Cross(up,x)),z=Cross(x,y);
        Matrix m{};m.m={x.x,x.y,x.z,0,y.x,y.y,y.z,0,z.x,z.y,z.z,0,J[s].x,J[s].y,J[s].z,1};r[s]=m;
    }
    return r;
}
// A phalanx's length as the game takes it: the tip's is 80% of the middle one's.
static float Length(int s) {int j=s%3;return j<2 ? (J[s+1]-J[s]).Length():(J[s]-J[s-1]).Length()*.8f;}
constexpr float kFingerSkin=.009f,kThumbSkin=.011f,kPalmSkin=.019f;

int main(int argc,char** argv) {
    if(argc<3) {fprintf(stderr,"usage: grip_fit joints.json part.txt [key=value ...]; see the comment at the top\n");return 1;}
    LoadJoints(argv[1]);auto reference=Reference();
    Part item=ReadPart(argv[2]);std::vector<Part> obstacles;
    std::map<std::string,std::string> opt;
    for(int i=3;i<argc;i++) {
        std::string a=argv[i];auto eq=a.find('=');if(eq==std::string::npos) {fprintf(stderr,"bad option %s\n",argv[i]);return 1;}
        std::string k=a.substr(0,eq),v=a.substr(eq+1);
        if(k=="obstacle") obstacles.push_back(ReadPart(v));else opt[k]=v;
    }
    // Obstacles were written relative to their own bones' origins; gun bones bind unturned, so they are moved by the
    // difference of the origins into the item's frame.
    for(auto& o:obstacles) {
        Vec3 shift=o.origin-item.origin;
        for(auto& t:o.tris) for(auto& p:t.p) p=p+shift;
        o.low=o.low+shift;o.high=o.high+shift;
    }
    auto item_clearance=[&](Vec3 p) {return Clearance(item,p);};
    auto obstacle_clearance=[&](Vec3 p) {float c=1e9f;for(const auto& o:obstacles) c=std::min(c,Clearance(o,p));return c;};
    auto any_clearance=[&](Vec3 p) {return std::min(item_clearance(p),obstacle_clearance(p));};

    // The palm's skin: a grid over the palm, wrist to knuckles and across the four fingers, kPalmSkin out.
    Vec3 knuckle=J[3];float across=(J[0].y+J[3].y+J[6].y+J[9].y)/4;
    std::vector<Vec3> palm_skin;
    for(int x=-84;x<=0;x+=7) for(int y=-35;y<=28;y+=7) palm_skin.push_back({x/1000.f,y/1000.f,kPalmSkin});

    // The hand in the item's frame: its rotation (columns: the controller frame's axes) and the wrist's origin.
    Quat hand_rotation;Vec3 wrist;
    if(opt.count("held")) {
        Quat q;Vec3 p;sscanf(opt["held"].c_str(),"%f,%f,%f,%f,%f,%f,%f",&q.x,&q.y,&q.z,&q.w,&p.x,&p.y,&p.z);
        hand_rotation=Conjugate(q);wrist=Rotate(hand_rotation,p*-1.f);
    } else if(opt.count("hand")) {
        Quat q;sscanf(opt["hand"].c_str(),"%f,%f,%f,%f",&q.x,&q.y,&q.z,&q.w);hand_rotation=q;
        wrist=ParseVec(opt["palm_at"])-Rotate(q,ToHand(knuckle*.5f));
    } else if(opt.count("palm")) {
        Vec3 n=Normalized(ParseVec(opt["palm"])),f=ParseVec(opt["fingers"]);f=Normalized(f-n*Dot(f,n));
        Vec3 z=f*-1.f,y=Cross(z,n);hand_rotation=FromColumns(n,y,z);
        float along=opt.count("along") ? atof(opt["along"].c_str()):.5f;
        Vec3 anchor=ToHand({knuckle.x*along,across,kPalmSkin}),at=ParseVec(opt["at"]);
        // From 10 cm back along `palm`, forward until the palm's skin first meets the item or an obstacle.
        auto touching=[&](float s) {
            Vec3 w=at+n*s-Rotate(hand_rotation,anchor);float c=1e9f;
            for(auto p:palm_skin) c=std::min(c,any_clearance(w+Rotate(hand_rotation,ToHand(p))));
            return c;
        };
        float s=-.1f;while(s<.1f && touching(s)>0) s+=.001f;
        float a=s-.001f,b=s;for(int k=0;k<20;k++) {float m=(a+b)*.5f;(touching(m)>0 ? a:b)=m;}
        wrist=at+n*a-Rotate(hand_rotation,anchor);
    } else {fprintf(stderr,"say where the hand is: held=, hand= with palm_at=, or palm= with fingers= and at=\n");return 1;}
    Pose held{Conjugate(hand_rotation),Rotate(Conjugate(hand_rotation),wrist*-1.f),true};
    // A wrist-space point in the item's frame, and back.
    auto to_item=[&](Vec3 w) {return wrist+Rotate(hand_rotation,ToHand(w));};
    auto to_wrist=[&](Vec3 i) {return ToWrist(Rotate(held.rotation,i)+held.position);};
    auto clearance=[&](Vec3 w,float margin) {return any_clearance(to_item(w))-margin;};

    Vec3 centre=opt.count("centre") ? ParseVec(opt["centre"]):opt.count("at") ? ParseVec(opt["at"]):(item.low+item.high)*.5f;
    auto fingers=WrapFingers(reference,clearance,to_wrist(centre),1.f,6);
    // A joint the solver left curled into the part (it only curls further) straightens until its phalanx rests on
    // it; one that would have to bend back past `back` radians from the joint before (default 0: a fingertip never
    // bends back) straightens that one too.
    float back=opt.count("back") ? atof(opt["back"].c_str()):0.f;
    float angle[4][3];
    for(int d=0;d<4;d++) {
        // Unwrapped from the joint before, so a fist's tip reads 3.95 radians, not -2.33: the game eases each angle
        // from open to it.
        for(int j=0;j<3;j++) {
            int s=d*3+j;Vec3 dir{-fingers[s].m[0],-fingers[s].m[1],-fingers[s].m[2]};angle[d][j]=std::atan2(dir.z,-dir.x);
            if(j>0 && angle[d][j]<angle[d][j-1]-3.1415927f) angle[d][j]+=6.2831853f;
        }
        auto start=[&](int j) {Vec3 at=J[d*3];for(int k=0;k<j;k++) at=at+Vec3{-std::cos(angle[d][k]),0,std::sin(angle[d][k])}*Length(d*3+k);return at;};
        auto worst=[&](int j) {Vec3 at=start(j),dir{-std::cos(angle[d][j]),0,std::sin(angle[d][j])};float w=1;
            for(int k=1;k<=8;k++) w=std::min(w,clearance(at+dir*(Length(d*3+j)*k/8.f),kGrenadeFinger));return w;};
        for(int j=0;j<3;j++) for(int i=0;i<200 && worst(j)<-.001f;i++) {
            if(j>0 && angle[d][j]<=angle[d][j-1]-back) for(int k=0;k<j;k++) angle[d][k]-=.02f;
            angle[d][j]-=.02f;
        }
    }
    std::array<Vec3,3> thumb;
    for(int j=0;j<3;j++) thumb[j]={-fingers[12+j].m[0],-fingers[12+j].m[1],-fingers[12+j].m[2]};
    if(opt.count("curl")) {
        float* a=&angle[0][0];std::istringstream s(opt["curl"]);for(int i=0;i<12;i++) {s>>a[i];s.ignore();}
        std::istringstream t(opt["thumbs"]);for(auto& v:thumb) {t>>v.x;t.ignore();t>>v.y;t.ignore();t>>v.z;t.ignore();}
    }
    // The joints' points, wrist space: each digit's three joints and its tip's end.
    auto chain=[&](int d,const Vec3* dirs) {
        std::array<Vec3,4> p;p[0]=J[d*3];for(int j=0;j<3;j++) p[j+1]=p[j]+dirs[j]*Length(d*3+j);return p;
    };
    auto finger_chain=[&](int d) {Vec3 dirs[3];for(int j=0;j<3;j++) dirs[j]={-std::cos(angle[d][j]),0,std::sin(angle[d][j])};return chain(d,dirs);};
    if(opt.count("thumb")) {
        // The thumb's tip pressed onto a point: each phalanx's direction by its azimuth and elevation, the first kept
        // within 40 degrees of its rest, no joint bent past 1.2 radians, every phalanx kThumbSkin clear of the item,
        // the obstacles and the fingers.
        Vec3 target=to_wrist(ParseVec(opt["thumb"])),rest=Normalized(J[13]-J[12]);
        std::vector<std::array<Vec3,4>> finger_points;for(int d=0;d<4;d++) finger_points.push_back(finger_chain(d));
        auto dirs=[](const float* x,Vec3* out) {
            for(int j=0;j<3;j++) out[j]={-std::cos(x[2*j+1])*std::cos(x[2*j]),-std::cos(x[2*j+1])*std::sin(x[2*j]),std::sin(x[2*j+1])};
        };
        auto cost=[&](const float* x) {
            Vec3 d[3];dirs(x,d);auto p=chain(4,d);float c=(p[3]-target).Length();c*=c;
            for(int j=0;j<3;j++) for(int k=0;k<=6;k++) {
                Vec3 q=p[j]+(p[j+1]-p[j])*(k/6.f);float e=std::min(0.f,clearance(q,kThumbSkin));c+=e*e*20;
                for(const auto& f:finger_points) for(int s=0;s<3;s++) for(int m=0;m<=4;m++) {
                    float g=std::min(0.f,(q-(f[s]+(f[s+1]-f[s])*(m/4.f))).Length()-kThumbSkin-kFingerSkin);c+=g*g*5;
                }
            }
            float dev=std::acos(std::clamp(Dot(d[0],rest),-1.f,1.f));c+=std::pow(std::max(0.f,dev-.698f),2.f)*.02f;
            for(int k=0;k<2;k++) {float b=std::acos(std::clamp(Dot(d[k],d[k+1]),-1.f,1.f));c+=std::pow(std::max(0.f,b-1.2f),2.f)*.02f;}
            return c;
        };
        std::mt19937 random(7);std::uniform_real_distribution<float> az(-1.05f,2.1f),el(-1.05f,1.92f);
        float best[6],best_cost=1e9f;
        for(int i=0;i<20000;i++) {
            float x[6];for(int j=0;j<3;j++) {x[2*j]=az(random);x[2*j+1]=el(random);}
            float c=cost(x);if(c<best_cost) {best_cost=c;std::copy(x,x+6,best);}
        }
        for(float step=.2f;step>1e-4f;step*=.5f) for(bool better=true;better;) {
            better=false;
            for(int k=0;k<6;k++) for(float sign:{-1.f,1.f}) {
                float x[6];std::copy(best,best+6,x);x[k]+=sign*step;float c=cost(x);
                if(c<best_cost) {best_cost=c;std::copy(x,x+6,best);better=true;}
            }
        }
        Vec3 d[3];dirs(best,d);for(int j=0;j<3;j++) thumb[j]=d[j];
        auto p=chain(4,d);printf("thumb tip %.1f mm from its point\n",(p[3]-target).Length()*1000);
    }

    // Checks: each phalanx's skin from the item and the obstacles, and what the palm rests on.
    const char* names[]={"index","middle","ring","little","thumb"};
    printf("skin clear of the item / obstacles (cm; negative is into it), each phalanx from the knuckle:\n");
    int into=0,touching=0;
    for(int d=0;d<5;d++) {
        auto p=d<4 ? finger_chain(d):chain(4,thumb.data());float skin=d<4 ? kFingerSkin:kThumbSkin;bool touches=false;
        printf("  %-7s",names[d]);
        for(int j=0;j<3;j++) {
            float wi=1e9f,wo=1e9f;
            for(int k=0;k<=8;k++) {Vec3 q=to_item(p[j]+(p[j+1]-p[j])*(k/8.f));wi=std::min(wi,item_clearance(q)-skin);wo=std::min(wo,obstacle_clearance(q)-skin);}
            printf("  %+5.1f",wi*100);if(!obstacles.empty()) printf("/%+5.1f",wo*100);
            into+=std::min(wi,wo)<-.003f;touches=touches || wi<.004f;
        }
        printf("%s\n",touches ? "   touches the item":"");touching+=touches && d<4;
    }
    int on=0,inside=0;float nearest=1e9f;
    for(auto p:palm_skin) {float c=any_clearance(to_item(p));nearest=std::min(nearest,c);on+=std::fabs(c)<.005f;inside+=c<-.002f;}
    printf("palm: %d of %zu skin points within 5 mm of the parts, %d into them by more than 2 mm, nearest %+.1f cm\n",
           on,palm_skin.size(),inside,nearest*100);
    printf("%d fingers touch the item; %d phalanges more than 3 mm into a part\n",touching,into);

    // The values for the profiles.
    Pose palm_pose{hand_rotation,to_item(knuckle*.5f),true};
    printf("item_from_hand {{%.4ff,%.4ff,%.4ff,%.4ff},{%.4ff,%.4ff,%.4ff},true}\n",held.rotation.x,held.rotation.y,held.rotation.z,
           held.rotation.w,held.position.x,held.position.y,held.position.z);
    printf("hand in the item {%.4ff,%.4ff,%.4ff,%.4ff}, palm at {%.4ff,%.4ff,%.4ff}\n",palm_pose.rotation.x,palm_pose.rotation.y,
           palm_pose.rotation.z,palm_pose.rotation.w,palm_pose.position.x,palm_pose.position.y,palm_pose.position.z);
    printf("curl {");
    for(int d=0;d<4;d++) printf("{%.4ff,%.4ff,%.4ff}%s",angle[d][0],angle[d][1],angle[d][2],d<3 ? ",":"}\n");
    printf("thumb {");
    for(int j=0;j<3;j++) printf("{%.4ff,%.4ff,%.4ff}%s",thumb[j].x,thumb[j].y,thumb[j].z,j<2 ? ",":"}\n");

    if(opt.count("out")) {
        FILE* out=fopen(opt["out"].c_str(),"w");
        fprintf(out,"part %s 0 0 0\n",item.path.c_str());
        for(const auto& o:obstacles) {Vec3 s=o.origin-item.origin;fprintf(out,"obstacle %s %f %f %f\n",o.path.c_str(),s.x,s.y,s.z);}
        for(int d=0;d<5;d++) {
            auto p=d<4 ? finger_chain(d):chain(4,thumb.data());
            for(int j=0;j<3;j++) {Vec3 a=to_item(p[j]),b=to_item(p[j+1]);fprintf(out,"s %d %f %f %f %f %f %f\n",d*3+j,a.x,a.y,a.z,b.x,b.y,b.z);}
        }
        for(auto p:palm_skin) {Vec3 q=to_item(p);fprintf(out,"p %f %f %f\n",q.x,q.y,q.z);}
        Vec3 w=to_item({});fprintf(out,"w %f %f %f\n",w.x,w.y,w.z);
        fclose(out);
    }
}
