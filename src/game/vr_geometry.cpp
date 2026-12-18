#include "common/options.h"
#include "game/vr.h"
#include "gpu/vertex.h"
#include "vr/weapons.h"
#include "xdk/d3d8.h"
#include "kernel/kernel.h"
#include <cstring>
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

struct GunVertex {
    float x,y,z;
    uint32_t weights,bones,extra,normal;
    float u,v;
};
static_assert(sizeof(GunVertex)==36);
using Pad=std::vector<GunVertex>;
constexpr unsigned kPadVertices=610*3;
// Read only the rubber end of the player's first-person MP5. Select whole
// triangles beyond the rail joint. The pad overlaps the tube by 3.8 mm.
Pad Mp5Buttpad(const std::vector<uint8_t>& db) {
    auto fits=[&](size_t at,size_t bytes) {return at<=db.size() && bytes<=db.size()-at;};
    auto word=[&](size_t at) {
        uint32_t v=0;if(fits(at,4)) std::memcpy(&v,db.data()+at,4);return v;
    };
    // Offsets are relative to the database, its model directory, the model,
    // then each part and draw respectively. Check the skeleton before skinning.
    size_t directory=word(0x20),model=directory+word(directory+0x98);
    if(word(directory)!=0x485c0000 || word(model+0x5c)!=44 || word(model+0x24)!=2) return {};
    constexpr char bone[]="AssualtRifle_Stock";
    constexpr unsigned stock=29;
    size_t names=model+word(model+0x60),name=model+word(names+stock*4);
    if(!fits(name,sizeof bone) || std::memcmp(db.data()+name,bone,sizeof bone)) return {};
    size_t part=model+word(model+0x1c),vb=part+word(part+4),draw=part+word(part+12);
    size_t indices=draw+word(draw+0x28),count=word(draw+0x24)&0xffff;
    constexpr size_t stride=36;
    if(word(part+20)!=stride || word(draw+0x20)!=6 || !fits(indices,count*2)) return {};
    Pad pad;
    pad.reserve(kPadVertices);
    struct Corner {GunVertex vertex;uint16_t index;bool pad;};
    Corner strip[3]{};
    for(size_t i=0;i<count;i++) {
        auto& c=strip[i%3];
        std::memcpy(&c.index,db.data()+indices+i*2,2);
        size_t v=vb+c.index*stride;
        if(!fits(v,stride)) return {};
        auto& p=c.vertex;
        std::memcpy(&p,db.data()+v,sizeof p);
        c.pad=(p.bones&0xffff)==stock*3 && p.z<-.280f;
        if(!c.pad) continue;
        // Stay in the native mesh frame. Retain the packed normals, including
        // the raised tread, and bind to AssualtRifle_Root on the recipient.
        p.x+=.00008f;p.y-=.067f;p.z+=.2846f;
        if(!(vr::Vec3{p.x,p.y,p.z}.Length()<.1f)) return {};
        p.weights=255;p.bones=25*3;p.extra=0;
        const auto& a=strip[(i+1)%3];const auto& b=strip[(i+2)%3];
        if(!a.pad || !b.pad || a.index==b.index || b.index==c.index || a.index==c.index) continue;
        const auto& first=(i&1) ? b:a;const auto& second=(i&1) ? a:b;
        pad.push_back(first.vertex);pad.push_back(second.vertex);pad.push_back(c.vertex);
    }
    if(pad.size()!=kPadVertices) return {};
    return pad;
}

// Use the neutral, low-gloss strip below the M16 carry handle and on the
// G36C lower receiver. Avoid the baked highlight on the round upper receiver
// and the bright edges of the selector cutout on both finish atlases.
Pad RiflePad(bool m16) {
    static const Pad donor=[] {
        std::vector<uint8_t> db;
        for(auto path:{R"(D:\levels\level_04\fpguns\bg1_mp1.db)",R"(D:\levels\level_08\fpguns\bg1_mp1.db)"}) {
            if(!kernel::ReadGameFile(path,db)) continue;
            auto mesh=Mp5Buttpad(db);
            if(!mesh.empty()) return mesh;
        }
        LOGR("VR stock: no compatible MP5 mesh found");
        return Pad{};
    }();
    Pad pad=donor;
    for(auto& p:pad) {
        float height=std::clamp((p.y+.085f)/.103f,0.f,1.f);
        float depth=std::clamp((.004f-p.z)/.046f,0.f,1.f);
        // Carry texture across the back as well as along the sides.
        float across=std::clamp((p.x+.018f)/.036f,0.f,1.f);
        float u=.65f*depth+.35f*across;
        p.u=(m16 ? 350.f+24.f*height:282.f+28.f*height)/512.f;
        p.v=(m16 ? 90.f+5.f*u:130.f+7.f*u)/256.f-1.f;
    }
    return pad;
}

// Intersect a moving tube edge with the stationary receiver. Interpolate
// both texture coordinates and the three signed fields of the packed normal.
GunVertex TubeCut(GunVertex a,GunVertex b,float plane) {
    if(a.z>b.z) std::swap(a,b);
    float t=(plane-a.z)/(b.z-a.z);
    auto field=[&](int shift,unsigned sign) {
        unsigned mask=2*sign-1;
        auto unpack=[&](unsigned n) {return int(((n>>shift)&mask)^sign)-int(sign);};
        int x=unpack(a.normal),y=unpack(b.normal);
        return (unsigned(std::lround(x+(y-x)*t))&mask)<<shift;
    };
    a.normal=field(0,1024)|field(11,1024)|field(22,512);
    a.x+=(b.x-a.x)*t;a.y+=(b.y-a.y)*t;a.z=plane;
    a.u+=(b.u-a.u)*t;a.v+=(b.v-a.v)*t;
    return a;
}

// Slide a rigid triangle forward with the pad. Only the portion outside
// the receiver is visible. A cut can leave a triangle or a quad.
template<class Emit>
void SlideTube(std::array<GunVertex,3> tri,float travel,float plane,Emit emit) {
    for(auto& v:tri) v.z+=travel;
    GunVertex clipped[4];
    unsigned count=0;
    auto prev=tri.back();
    for(auto v:tri) {
        if((prev.z<=plane)!=(v.z<=plane)) clipped[count++]=TubeCut(prev,v,plane);
        if(v.z<=plane) clipped[count++]=v;
        prev=v;
    }
    for(unsigned i=2;i<count;i++) {
        emit(clipped[0]);emit(clipped[i-1]);emit(clipped[i]);
    }
}

// The MP5's two short guide collars surround the long rails at the
// receiver face. Both finishes bind them to the sliding stock (29).
// Retarget only those two disconnected meshes to the receiver root (25).
void FixMp5Guides(gpu::Assembled& draw) {
    auto& buffer=draw.buffers[0];
    int first=3010+draw.base_vertex,last=3141+draw.base_vertex;
    if(first<0 || last>=int(draw.vertex_count) || buffer.bytes!=draw.vertex_count*sizeof(GunVertex)) return;
    auto& bytes=draw.gathered[0];
    bytes.assign(buffer.src,buffer.src+buffer.bytes);
    unsigned left=0,right=0;
    for(int i=first;i<=last;i++) {
        auto at=bytes.data()+i*sizeof(GunVertex);
        GunVertex p;std::memcpy(&p,at,sizeof p);
        if(p.weights!=255 || p.bones!=29*3 || p.z<-.137f || p.z>-.131f) continue;
        if(p.x<0) left++;else right++;
        p.bones=25*3;
        std::memcpy(at,&p,sizeof p);
    }
    if(left==31 && right==31) buffer.src=bytes.data();
}

}

// Called after assembly on the render thread. Guest vertices are read later
// than the draw command and a static Vulkan buffer can survive many frames.
// Build one draw-local copy for both eyes, including the end pad, so the
// whole stock uses the rifle's skinning, lighting, texture and finish.
void VrFitRifleStock(gpu::Assembled& draw,const std::array<float,4>& stock) {
    if(!draw.strip || !draw.index16 || draw.buffer_count!=1 || !draw.vertices.empty() ||
       draw.topology!=gpu::Topology::Triangles || !draw.index_src) return;
    auto& buffer=draw.buffers[0];
    if(buffer.stride!=sizeof(GunVertex) || !buffer.src || buffer.src==draw.gathered[0].data()) return;
    if(draw.index_count==7042) {
        if(stock[3]>0) FixMp5Guides(draw);
        return;
    }
    // Absolute indices in the rifle strip. The arm strip is a separate
    // draw, even on the M16A2 where its buffer also contains the rifle.
    unsigned first,last;
    switch(draw.index_count) {
        case 5679:first=3042;last=3071;break;
        case 6966:first=2579;last=2608;break;
        case 6856:first=5485;last=5518;break;
        default:return;
    }
    bool bottom=draw.index_count!=6856;
    float length=bottom ? .146668f:.140543f;
    float travel=stock[3];
    float plane=stock[2]+length;
    if(int(first)+draw.base_vertex<0 || int(last)+draw.base_vertex>=int(draw.vertex_count) ||
       buffer.bytes!=draw.vertex_count*sizeof(GunVertex) || !(travel>=0 && travel<length)) return;
    auto read=[&](unsigned i) {
        GunVertex p;
        std::memcpy(&p,buffer.src+(int(i)+draw.base_vertex)*sizeof p,sizeof p);
        return p;
    };
    // Both rings are isolated from the receiver. Check the complete strip
    // before replacing it, including the front ring and duplicated UV seams.
    for(unsigned i=first;i<=last;i++) {
        auto p=read(i);
        if(p.bones!=25*3 || p.weights!=255 || !(std::hypot(p.x-stock[0],p.y-stock[1])<.016f &&
           std::min(std::fabs(p.z-stock[2]),std::fabs(p.z-plane))<.00001f)) return;
    }
    static const Pad m16=RiflePad(true),g36=RiflePad(false);
    const auto& pad=bottom ? m16:g36;
    if(pad.empty()) return;
    auto& bytes=draw.gathered[0];
    bytes.reserve(buffer.bytes+(kPadVertices+30*6)*sizeof(GunVertex));
    bytes.assign(buffer.src,buffer.src+buffer.bytes);
    auto append=[&](GunVertex p) {
        auto data=reinterpret_cast<const uint8_t*>(&p);
        bytes.insert(bytes.end(),data,data+sizeof p);
    };
    for(auto p:pad) {
        p.x+=stock[0];p.y+=stock[1];p.z+=stock[2]+travel;
        append(p);
    }
    if(bottom) {
        // The M16 lacks the underside. Give it the same rigid motion and
        // clipping as the adjacent faces, including its texture.
        auto corner=[&](float x,float z) -> GunVertex {
            return {stock[0]+x,stock[1]-.012538f,stock[2]+z,255,75,0,0x401u<<11,z ? .978f:.998f,-.382f};
        };
        constexpr float x=.005192f;
        SlideTube({corner(-x,length),corner(-x,0),corner(x,0)},travel,plane,append);
        SlideTube({corner(-x,length),corner(x,0),corner(x,length)},travel,plane,append);
    }
    // Preserve the original strip's winding when expanding to a triangle
    // list. Indices include the offset removed by the assembler.
    auto& list=draw.indices;
    list.reserve(3*draw.index_count+pad.size()+6);
    auto ix=static_cast<const uint8_t*>(draw.index_src);
    unsigned a=0,b=0;
    for(unsigned i=0;i<draw.index_count;i++) {
        uint16_t c;std::memcpy(&c,ix+2*i,2);
        if(i>=2 && a!=b && a!=c && b!=c) {
            unsigned x=i&1 ? b:a,y=i&1 ? a:b;
            if(a>=first && a<=last && b>=first && b<=last && c>=first && c<=last)
                SlideTube({read(x),read(y),read(c)},travel,plane,append);
            else {
                list.push_back(x);list.push_back(y);list.push_back(c);
            }
        }
        a=b;b=c;
    }
    unsigned total=unsigned(bytes.size()/sizeof(GunVertex));
    for(unsigned i=draw.vertex_count;i<total;i++) list.push_back(i-draw.base_vertex);
    buffer.src=bytes.data();buffer.bytes=uint32_t(bytes.size());
    draw.vertex_count=total;draw.strip=false;draw.index16=false;
    draw.index_src=list.data();draw.index_count=uint32_t(list.size());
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
    vr::Pose marker;uint32_t fill;
    if(!style || !VrAimMarker(marker,fill)) return;
    uint32_t size=std::min(Opt().vr_aim_dot_size,2u);
    float distance=(marker.position-vr::ReadGameTracking().head.position).Length();
    struct Trig {float c,s;};
    static const std::array<Trig,13> kRing=[] {
        std::array<Trig,13> t;
        for(int i=0;i<=12;i++) {float a=float(i)*6.2831853f/12;t[size_t(i)]={std::cos(a),std::sin(a)};}
        return t;
    }();
    // Keep dark target colours readable against shadows.
    uint32_t outline=fill==kNeutralReticle ? 0xFF101010 : 0xFFFFFFFF;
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
        rect(gap-border,-half-border,outer+border,half+border,outline);
        rect(-outer-border,-half-border,-gap+border,half+border,outline);
        rect(-half-border,gap-border,half+border,outer+border,outline);
        rect(-half-border,-outer-border,half+border,-gap+border,outline);
        rect(gap,-half,outer,half,fill);
        rect(-outer,-half,-gap,half,fill);
        rect(-half,gap,half,outer,fill);
        rect(-half,-outer,half,-gap,fill);
    } else {
        constexpr float kDotOuter[3]={.0013f,.0020f,.0032f};
        constexpr float kDotInner[3]={.00075f,.0012f,.0019f};
        disc(distance*kDotOuter[size],outline);disc(distance*kDotInner[size],fill);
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
