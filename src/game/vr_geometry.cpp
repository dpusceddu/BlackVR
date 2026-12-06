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
    if(!weapon.id || !weapon.aim.valid || weapon.profile.front_bead_radius<=0 || !vr::ReadScene().gameplay ||
       !tracking.active || !tracking.focused || !tracking.head.valid) return;
    vr::Pose bead=vr::Attach(vr::DrawnAim(weapon),{{},weapon.profile.muzzle+weapon.profile.front_bead,true});
    // A disc facing the eyes, brought 0.6 mm towards them so the post, 0.9 mm thick, doesn't cover it from behind.
    // Depth tested, so the rest of the gun still hides it.
    vr::Vec3 to_head=tracking.head.position-bead.position;float distance=to_head.Length();
    if(distance<.01f) return;
    bead.position=bead.position+to_head*(.0006f/distance);bead.rotation=tracking.head.rotation;
    float radius=weapon.profile.front_bead_radius;
    Mesh mesh;mesh.reserve(36);
    for(int i=0;i<12;i++) {
        float a=i*6.2831853f/12,b=(i+1)*6.2831853f/12;
        Triangle(mesh,{0,0,0},{std::cos(a)*radius,std::sin(a)*radius,0},{std::cos(b)*radius,std::sin(b)*radius,0},
            0xFF39FF14); // fluorescent green
    }
    Draw(mesh,bead,true);
}
} // namespace game
