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
void Draw(const Mesh& mesh,const vr::Pose& pose,bool depth) {
    std::array<float,8> anchor={pose.rotation.x,pose.rotation.y,pose.rotation.z,pose.rotation.w,
        pose.position.x,pose.position.y,pose.position.z,pose.valid ? 1.f:0.f};
    d3d::DrawVrTriangles(mesh.data(),uint32_t(mesh.size()),anchor,depth);
}
}

void VrDrawAmmo() {
    auto weapon=vr::ReadWeapon();auto tracking=vr::ReadGameTracking();
    // Native textured ammunition.
    if(weapon.profile.pistol_grasp.enabled || weapon.profile.spas_grasp.enabled || weapon.profile.socketed) return;
    if(!vr::ReadScene().gameplay || !tracking.active || !tracking.focused || !weapon.manual ||
       vr::PresentAmmo(weapon)!=vr::AmmoPresentation::Held || !weapon.magazine.valid) return;
    if(!weapon.profile.pistol && weapon.profile.loader!=vr::Loader::Tube) return;
    Mesh mesh;mesh.reserve(288);auto pose=weapon.magazine;
    pose.position=pose.position+vr::Rotate(pose.rotation,weapon.profile.pistol ? vr::Vec3{0,.015f,-.12f}:vr::Vec3{0,.06f,-.11f});
    if(weapon.profile.pistol) {
        // A separate reload prop remains visible even when the native animation hides its magazine mesh.
        Box(mesh,{0,0,0},{.012f,.055f,.018f},0xFF879099);
        Box(mesh,{0,-.058f,0},{.015f,.004f,.021f},0xFF424950);
        Box(mesh,{0,.057f,0},{.009f,.005f,.015f},0xFFD8B65A);
    } else {
        Cylinder(mesh,.004f,.055f,.010f,0xFFBA3026);
        Cylinder(mesh,-.031f,.015f,.0105f,0xFFD4AD50);
    }
    Draw(mesh,pose,true);
}

void VrDrawReticle() {
    vr::Pose marker;if(!Opt().vr_aim_dot || !VrAimMarker(marker)) return;
    float distance=(marker.position-vr::ReadGameTracking().head.position).Length();
    Mesh mesh;mesh.reserve(72);
    auto disc=[&](float size,uint32_t colour) {
        for(int i=0;i<12;i++) {
            float a=i*6.2831853f/12,b=(i+1)*6.2831853f/12;
            Triangle(mesh,{0,0,0},{std::cos(a)*size,std::sin(a)*size,0},{std::cos(b)*size,std::sin(b)*size,0},colour);
        }
    };
    // Remain readable at the console's render resolution before the eye image is upscaled.
    disc(distance*.005f,0xFF101010);disc(distance*.003f,0xFFFFFFFF);
    Draw(mesh,marker,false);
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
        Mesh mesh;mesh.reserve(36);
        for(int i=0;i<6;i++) Quad(mesh,p[faces[i][0]],p[faces[i][1]],p[faces[i][2]],p[faces[i][3]],Shade(0xFF2E2E2E,light[i]));
        Draw(mesh,at,true);
    }
    if(post.insert<=0) return;
    // The insert runs down the post's back face from the tip, 0.1 mm in from its sides, a pale green at about two
    // thirds of full brightness: a tritium insert's daylight colour, not a fibre's glare.
    if(!tracking.head.valid) return;
    auto half=[&](float down) {return (post.tip_width+(post.foot_width-post.tip_width)*down/height)*.5f-.0001f;};
    float top=half(0),bottom=half(post.insert);
    vr::Vec3 centre=post.tip+vr::Vec3{0,-post.insert*.5f,post.thickness*.5f};
    auto at=vr::Attach(gun,{{},weapon.profile.muzzle+centre,true});
    // It stands off the face towards the eye by 0.05 mm plus 2 mm per square metre of the eye's distance. Props are
    // projected with the far plane at 500 m and the gun with the game's, much farther (its depth scale reads 1.0000),
    // so a prop's depth reads farther than the gun's by 0.1 to 0.24 mm at 0.4 m and up to 1 mm at 0.7 m, about
    // 2 mm times the distance squared at most; 0.05 mm alone left the post covering the insert seen head on.
    float distance=(tracking.head.position-at.position).Length();
    at.position=at.position+vr::Rotate(at.rotation,{0,0,.00005f+.002f*distance*distance});
    float h=post.insert*.5f;const uint32_t colour=0xFF8CBE8C;
    Mesh mesh;mesh.reserve(12);
    vr::Vec3 corners[4]={{-bottom,-h,0},{bottom,-h,0},{top,h,0},{-top,h,0}};
    Quad(mesh,corners[0],corners[1],corners[2],corners[3],colour);
    Quad(mesh,corners[3],corners[2],corners[1],corners[0],colour); // either winding faces the eye
    Draw(mesh,at,true);
}
} // namespace game
