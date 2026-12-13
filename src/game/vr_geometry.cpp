#include "common/options.h"
#include "game/vr.h"
#include "vr/weapons.h"
#include "xdk/d3d8.h"
#include <vector>

namespace game {
namespace {
using Mesh=std::vector<d3d::VrVertex>;
void Vertex(Mesh& mesh,vr::Vec3 p,uint32_t colour) {mesh.push_back({p.x,p.y,-p.z,colour});}
void Triangle(Mesh& mesh,vr::Vec3 a,vr::Vec3 b,vr::Vec3 c,uint32_t colour) {
    Vertex(mesh,a,colour);Vertex(mesh,b,colour);Vertex(mesh,c,colour);
}
void Quad(Mesh& mesh,vr::Vec3 a,vr::Vec3 b,vr::Vec3 c,vr::Vec3 d,uint32_t colour) {
    Triangle(mesh,a,b,c,colour);Triangle(mesh,a,c,d,colour);
}
uint32_t Shade(uint32_t colour,float light) {
    uint32_t result=0xFF000000;
    for(int shift:{0,8,16}) result|=uint32_t(std::min(255.f,float((colour>>shift)&255)*light))<<shift;
    return result;
}
void Box(Mesh& mesh,vr::Vec3 center,vr::Vec3 half,uint32_t colour) {
    vr::Vec3 p[8];for(int i=0;i<8;i++) p[i]=center+vr::Vec3{(i&1 ? 1:-1)*half.x,(i&2 ? 1:-1)*half.y,(i&4 ? 1:-1)*half.z};
    const int faces[6][4]={{0,2,3,1},{4,5,7,6},{0,4,6,2},{1,3,7,5},{2,6,7,3},{0,1,5,4}};
    const float light[]={.72f,.92f,.64f,.85f,1.f,.55f};
    for(int i=0;i<6;i++) Quad(mesh,p[faces[i][0]],p[faces[i][1]],p[faces[i][2]],p[faces[i][3]],Shade(colour,light[i]));
}
void Cylinder(Mesh& mesh,float y,float height,float radius,uint32_t colour) {
    constexpr int sides=12;
    for(int i=0;i<sides;i++) {
        float a=float(i)*6.2831853f/sides,b=float(i+1)*6.2831853f/sides;
        vr::Vec3 p{std::cos(a)*radius,y-height*.5f,std::sin(a)*radius},q{std::cos(b)*radius,p.y,std::sin(b)*radius};
        auto top_p=p,top_q=q;top_p.y+=height;top_q.y+=height;
        Quad(mesh,p,q,top_q,top_p,Shade(colour,.72f+.22f*std::cos(a)));
        Triangle(mesh,{0,y+height*.5f,0},top_p,top_q,colour);
        Triangle(mesh,{0,y-height*.5f,0},q,p,Shade(colour,.6f));
    }
}
void Draw(const d3d::VrVertex* verts,uint32_t count,const vr::Pose& pose,bool depth) {
    std::array<float,8> anchor={pose.rotation.x,pose.rotation.y,pose.rotation.z,pose.rotation.w,
        pose.position.x,pose.position.y,pose.position.z,pose.valid ? 1.f:0.f};
    d3d::DrawVrTriangles(verts,count,anchor,depth);
}
void Draw(const Mesh& mesh,const vr::Pose& pose,bool depth) {Draw(mesh.data(),uint32_t(mesh.size()),pose,depth);}
}

void VrDrawAmmo() {
    auto weapon=vr::ReadWeapon();auto tracking=vr::ReadGameTracking();
    // Native textured ammunition.
    if(weapon.profile.pistol_grasp.enabled || weapon.profile.spas_grasp.enabled || weapon.profile.socketed) return;
    if(!vr::ReadScene().gameplay || !tracking.active || !tracking.focused || !weapon.manual ||
       vr::PresentAmmo(weapon)!=vr::AmmoPresentation::Held || !weapon.magazine.valid) return;
    if(!weapon.profile.pistol && weapon.profile.loader!=vr::Loader::Tube) return;
    auto pose=weapon.magazine;
    pose.position=pose.position+vr::Rotate(pose.rotation,weapon.profile.pistol ? vr::Vec3{0,.015f,-.12f}:vr::Vec3{0,.06f,-.11f});
    if(weapon.profile.pistol) {
        // A separate reload prop remains visible even when the native animation hides its magazine mesh.
        static const Mesh pistol_mesh=[] {
            Mesh mesh;mesh.reserve(108);
            Box(mesh,{0,0,0},{.012f,.055f,.018f},0xFF879099);
            Box(mesh,{0,-.058f,0},{.015f,.004f,.021f},0xFF424950);
            Box(mesh,{0,.057f,0},{.009f,.005f,.015f},0xFFD8B65A);
            return mesh;
        }();
        Draw(pistol_mesh,pose,true);
    } else {
        static const Mesh tube_mesh=[] {
            Mesh mesh;mesh.reserve(288);
            Cylinder(mesh,.004f,.055f,.010f,0xFFBA3026);
            Cylinder(mesh,-.031f,.015f,.0105f,0xFFD4AD50);
            return mesh;
        }();
        Draw(tube_mesh,pose,true);
    }
}

void VrDrawReticle() {
    uint32_t style=Opt().vr_aim_dot;
    vr::Pose marker;if(!style || !VrAimMarker(marker)) return;
    uint32_t size=std::min(Opt().vr_aim_dot_size,2u);
    float distance=(marker.position-vr::ReadGameTracking().head.position).Length();
    struct Trig {float c,s;};
    static const std::array<Trig,13> kRing=[] {
        std::array<Trig,13> t;
        for(int i=0;i<=12;i++) {float a=float(i)*6.2831853f/12;t[size_t(i)]={std::cos(a),std::sin(a)};}
        return t;
    }();
    constexpr uint32_t kOutline=0xFF101010,kFill=0xFFFFFFFF;
    std::array<d3d::VrVertex,72> verts;size_t count=0;
    auto add=[&](float x,float y,uint32_t colour) {verts[count++]={x,y,0,colour};};
    auto disc=[&](float radius,uint32_t colour) {
        for(int i=0;i<12;i++) {
            add(0,0,colour);
            add(kRing[size_t(i)].c*radius,kRing[size_t(i)].s*radius,colour);
            add(kRing[size_t(i+1)].c*radius,kRing[size_t(i+1)].s*radius,colour);
        }
    };
    auto rect=[&](float x0,float y0,float x1,float y1,uint32_t colour) {
        add(x0,y0,colour);add(x1,y0,colour);add(x1,y1,colour);
        add(x0,y0,colour);add(x1,y1,colour);add(x0,y1,colour);
    };
    if(style==2) {
        // Compact native-style 4-tick crosshair with open center (no center dot).
        constexpr float kCrossScale[3]={.65f,1.f,1.45f};
        float s=distance*kCrossScale[size];
        float gap=s*.0014f,outer=s*.0040f,half=s*.00038f,border=s*.00032f;
        rect(gap-border,-half-border,outer+border,half+border,kOutline);
        rect(-outer-border,-half-border,-gap+border,half+border,kOutline);
        rect(-half-border,gap-border,half+border,outer+border,kOutline);
        rect(-half-border,-outer-border,half+border,-gap+border,kOutline);
        rect(gap,-half,outer,half,kFill);
        rect(-outer,-half,-gap,half,kFill);
        rect(-half,gap,half,outer,kFill);
        rect(-half,-outer,half,-gap,kFill);
    } else {
        constexpr float kDotOuter[3]={.0013f,.0020f,.0032f};
        constexpr float kDotInner[3]={.00075f,.0012f,.0019f};
        disc(distance*kDotOuter[size],kOutline);disc(distance*kDotInner[size],kFill);
    }
    Draw(verts.data(),uint32_t(count),marker,false);
}
void VrDrawFrontSight() {
    auto weapon=vr::ReadWeapon();auto tracking=vr::ReadGameTracking();
    const auto& post=weapon.profile.front_post;
    if(!weapon.id || !weapon.aim.valid || (post.insert<=0 && !post.drawn) || !vr::ReadScene().gameplay ||
       !tracking.active || !tracking.focused) return;
    float height=post.tip.y-post.foot.y;
    if(height<=0) return;
    auto gun=vr::DrawnAim(weapon);
    if(post.drawn) {
        // A dark tapered block, its faces shaded as the reload props are; the rest of the gun hides it where it should.
        auto at=vr::Attach(gun,{{},weapon.profile.muzzle+(post.foot+post.tip)*.5f,true});
        float h=height*.5f,d=post.thickness*.5f,foot=post.foot_width*.5f,tip=post.tip_width*.5f;
        vr::Vec3 p[8];
        for(int i=0;i<8;i++) {float w=i&2 ? tip:foot;p[i]={(i&1 ? 1:-1)*w,(i&2 ? 1:-1)*h,(i&4 ? 1:-1)*d};}
        const int faces[6][4]={{0,2,3,1},{4,5,7,6},{0,4,6,2},{1,3,7,5},{2,6,7,3},{0,1,5,4}};
        const float light[]={.72f,.92f,.64f,.85f,1.f,.55f};
        std::array<d3d::VrVertex,36> verts;size_t count=0;
        auto push=[&](vr::Vec3 v,uint32_t c) {verts[count++]={v.x,v.y,-v.z,c};};
        for(int i=0;i<6;i++) {
            uint32_t col=Shade(0xFF2E2E2E,light[i]);
            vr::Vec3 a=p[faces[i][0]],b=p[faces[i][1]],c=p[faces[i][2]],dv=p[faces[i][3]];
            push(a,col);push(b,col);push(c,col);push(a,col);push(c,col);push(dv,col);
        }
        Draw(verts.data(),uint32_t(count),at,true);
    }
    if(post.insert<=0) return;
    // The insert runs down the post's back face from the tip, 0.1 mm in from its sides and 0.05 mm behind the face, a
    // pale green at about half of full brightness: a tritium insert's daylight colour, not a fibre's glare.
    auto half=[&](float down) {return (post.tip_width+(post.foot_width-post.tip_width)*down/height)*.5f-.0001f;};
    float top=half(0),bottom=half(post.insert);
    vr::Vec3 centre=post.tip+vr::Vec3{0,-post.insert*.5f,post.thickness*.5f+.00005f};
    auto at=vr::Attach(gun,{{},weapon.profile.muzzle+centre,true});
    // Its sides lie within half a pixel of the post's edges at 0.4 m, where 2x multisampling flips pixels between
    // insert and post as the head moves; the colour fades from its middle to a dark grey at the sides, so those
    // pixels change little.
    float h=post.insert*.5f;const uint32_t colour=0xFF5E7F5E,side=0xFF262626;
    std::array<d3d::VrVertex,24> verts;size_t count=0;
    auto push=[&](vr::Vec3 v,uint32_t c) {verts[count++]={v.x,v.y,-v.z,c};};
    auto strip=[&](vr::Vec3 a,uint32_t ca,vr::Vec3 b,uint32_t cb,vr::Vec3 c,uint32_t cc,vr::Vec3 d,uint32_t cd) {
        for(bool back:{false,true}) { // either winding faces the eye
            if(back) {std::swap(a,d);std::swap(ca,cd);std::swap(b,c);std::swap(cb,cc);}
            push(a,ca);push(b,cb);push(c,cc);push(a,ca);push(c,cc);push(d,cd);
        }
    };
    strip({-bottom,-h,0},side,{0,-h,0},colour,{0,h,0},colour,{-top,h,0},side);
    strip({0,-h,0},colour,{bottom,-h,0},side,{top,h,0},side,{0,h,0},colour);
    Draw(verts.data(),uint32_t(count),at,true);
}
} // namespace game
