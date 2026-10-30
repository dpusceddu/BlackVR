#pragma once
#include <mutex>

#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();
struct VrVertex {float x,y,z;uint32_t colour;};
void DrawVrTriangles(const VrVertex* vertices,uint32_t count,const std::array<float,8>& pose,bool depth);

}  // namespace d3d
