#pragma once
#include "vr/types.h"
#include <algorithm>
#include <array>

namespace vr {
// Matrices use the game's row-vector convention. Transpose when uploading an HLSL column-major matrix.
struct Matrix {
    std::array<float,16> m{};
    static Matrix Identity() { Matrix a; a.m[0]=a.m[5]=a.m[10]=a.m[15]=1;return a; }
};
inline Matrix Product(const Matrix& a,const Matrix& b) {
    Matrix result;
    for(int r=0;r<4;r++) for(int c=0;c<4;c++) for(int k=0;k<4;k++) result.m[r*4+c]+=a.m[r*4+k]*b.m[k*4+c];
    return result;
}
inline bool Inverse(Matrix a,Matrix& result) {
    result=Matrix::Identity();
    for(int column=0;column<4;column++) {
        int pivot=column;
        for(int row=column+1;row<4;row++) if(std::fabs(a.m[row*4+column])>std::fabs(a.m[pivot*4+column])) pivot=row;
        if(std::fabs(a.m[pivot*4+column])<1e-8f) return false;
        for(int c=0;c<4;c++) {std::swap(a.m[column*4+c],a.m[pivot*4+c]);std::swap(result.m[column*4+c],result.m[pivot*4+c]);}
        float scale=a.m[column*4+column];
        for(int c=0;c<4;c++) {a.m[column*4+c]/=scale;result.m[column*4+c]/=scale;}
        for(int row=0;row<4;row++) if(row!=column) {
            float factor=a.m[row*4+column];
            for(int c=0;c<4;c++) {a.m[row*4+c]-=factor*a.m[column*4+c];result.m[row*4+c]-=factor*result.m[column*4+c];}
        }
    }
    return true;
}
inline Matrix Rigid(Pose pose) {
    Matrix result=Matrix::Identity();
    const Vec3 axes[]={Rotate(pose.rotation,{1,0,0}),Rotate(pose.rotation,{0,1,0}),Rotate(pose.rotation,{0,0,1})};
    for(int r=0;r<3;r++) {result.m[r*4]=axes[r].x;result.m[r*4+1]=axes[r].y;result.m[r*4+2]=axes[r].z;}
    result.m[12]=pose.position.x;result.m[13]=pose.position.y;result.m[14]=pose.position.z;
    return result;
}
struct Eye {Pose pose;float left=-0.8f,right=0.8f,up=0.8f,down=-0.8f;};
inline Matrix EyeClip(const std::array<float,16>& projection,const Pose& game_head,const Eye& eye) {
    Matrix old{projection},inverse;
    if(!Inverse(old,inverse) || std::fabs(projection[11])<0.5f || std::fabs(projection[15])>0.01f) return Matrix::Identity();
    Pose relative;
    relative.rotation=Multiply(Conjugate(game_head.rotation),eye.pose.rotation);
    relative.position=Rotate(Conjugate(game_head.rotation),eye.pose.position-game_head.position);
    // OpenXR is right handed, -Z forward; the game is left handed, +Z forward.
    relative.position.z=-relative.position.z;
    relative.rotation={-relative.rotation.x,-relative.rotation.y,relative.rotation.z,relative.rotation.w};
    Matrix view;
    if(!Inverse(Rigid(relative),view)) return Matrix::Identity();
    Matrix headset=old;
    float l=std::tan(eye.left),r=std::tan(eye.right),u=std::tan(eye.up),d=std::tan(eye.down);
    if(r-l<0.01f || u-d<0.01f) return Matrix::Identity();
    headset.m[0]=2/(r-l);headset.m[5]=2/(u-d);
    headset.m[8]=-(r+l)/(r-l);headset.m[9]=-(u+d)/(u-d);
    return Product(Product(inverse,view),headset);
}
// A reflection across a plane given in tracking space, as it acts in the game's view from `game_head`, which is
// left handed with +Z forward
inline Matrix GameViewReflection(const Pose& game_head,Vec3 point,Vec3 normal) {
    auto view=[&](Vec3 v) {v=Rotate(Conjugate(game_head.rotation),v);v.z=-v.z;return v;};
    Vec3 n=view(normal);n=n*(1/std::max(n.Length(),1e-6f));
    Vec3 o=view(point-game_head.position);
    const float a[3]={n.x,n.y,n.z};
    float d=o.x*n.x+o.y*n.y+o.z*n.z;
    Matrix result=Matrix::Identity();
    for(int r=0;r<3;r++) {
        for(int c=0;c<3;c++) result.m[r*4+c]-=2*a[r]*a[c];
        result.m[12+r]=2*d*a[r];
    }
    return result;
}
// The HUD on a plane 2.5 m ahead of the head, the screen 4 m by 2.25 m on it and 15 cm low
inline Matrix HudClip(const Pose& head,const Eye& eye) {
    Matrix projection;projection.m={1,0,0,0,0,1,0,0,0,0,1.00016f,1,0,0,-.08001f,0};
    Matrix plane;plane.m[0]=2.f;plane.m[5]=1.125f;plane.m[14]=2.5f;plane.m[15]=1;
    plane.m[13]=-.15f;
    return Product(Product(plane,projection),EyeClip(projection.m,head,eye));
}
// A HUD part worn on the body, space 4: the screen's middle on a face distance ahead of the camera, at 0.6 mm
// per 480p pixel (16:9, as HudClip's)
inline Matrix FaceHudClip(const Pose& camera,const Eye& eye,float distance) {
    Matrix projection;projection.m={1,0,0,0,0,1,0,0,0,0,1.00016f,1,0,0,-.08001f,0};
    Matrix plane;plane.m[0]=.256f;plane.m[5]=.144f;plane.m[14]=distance;plane.m[15]=1;
    return Product(Product(plane,projection),EyeClip(projection.m,camera,eye));
}
// Local left-handed geometry anchored by an OpenXR pose, projected directly into one eye. Its depth is the game
// view's, `game`'s third column, so it meets what the game draws exactly; 0.08 to 500 m without one.
inline Matrix ObjectClip(const Pose& anchor,const Eye& eye,const std::array<float,16>& game) {
    Matrix projection;projection.m={1,0,0,0,0,1,0,0,0,0,1.00016f,1,0,0,-.08001f,0};
    if(game[11]==1 && game[15]==0 && game[10]>0) {projection.m[10]=game[10];projection.m[14]=game[14];}
    return Product(projection,EyeClip(projection.m,anchor,eye));
}
} // namespace vr
