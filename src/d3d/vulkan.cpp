// The title's Direct3D 8 calls drawn with Vulkan on Linux and Windows (OpenXR takes Vulkan on every runtime): the
// passes, targets and read-backs of the original Direct3D 12 renderer, its HLSL compiled to SPIR-V at run time by
// shaderc
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#else
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif
#include <shaderc/shaderc.h>
#include <vulkan/vulkan.h>
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>
#ifdef _WIN32
#include <backends/imgui_impl_win32.h>
#endif

#include "app/app.h"
#include "common/aspect.h"
#include "common/options.h"
#include "core/diag.h"
#include "core/log.h"
#include "vr/recording.h"
#include "game/vr.h"
#include "d3d/gpu_frame.h"
#include "d3d/occlusion.h"
#include "d3d/smaa_shader.h"
#include "d3d/smaa_textures.h"
#include "gpu/backend.h"
#include "gpu/dxgi_format.h"
#include "gpu/shaders.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"
#include "vr/body_hud.h"
#include "vr/openxr.h"
#include "vr/stereo.h"

namespace gpu {

namespace {

#ifdef _WIN32
// The Windows game window is the SDK's own (app/main.cpp) rather than SDL's: its drawable size, ImGui's platform
// frame and the title in UTF-8 come from Win32 here
app::Mode WindowPixels() {
    RECT r{};
    GetClientRect(static_cast<HWND>(app::Window()), &r);
    return {uint32_t(std::max<LONG>(r.right - r.left, 1)), uint32_t(std::max<LONG>(r.bottom - r.top, 1))};
}
void UiFrame() { ImGui_ImplWin32_NewFrame(); }
std::string Utf8(const std::wstring& text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}
#else
using app::UiFrame;
using app::Utf8;
using app::WindowPixels;
#endif

// a capture file at its native path: wide on Windows, so non-ASCII folders open too
FILE* OpenFile(const std::filesystem::path& path, const char* mode) {
#ifdef _WIN32
    std::wstring wide(mode, mode + std::strlen(mode));
    return _wfopen(path.c_str(), wide.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

constexpr int kFrames = 3;
// The view a pass records, in g_vr_eye: the left eye, the right eye, a scope's own picture, or both
// eyes at once. In VR each target the eyes draw holds a layer per eye, the left eye's first; guest read-backs take
// that one. A draw for both eyes renders both layers in one pass (multiview). A scope's targets are its own.
constexpr uint32_t kEyeLeft = 0;
constexpr uint32_t kEyeRight = 2;
constexpr uint32_t kEyeScope = 3;
constexpr uint32_t kEyeBoth = 4;
thread_local uint32_t g_vr_eye = kEyeLeft;
struct EyeScope {
    uint32_t old = g_vr_eye;
    explicit EyeScope(uint32_t eye) { g_vr_eye = eye; }
    ~EyeScope() { g_vr_eye = old; }
};
constexpr uint32_t kAllLayers = ~0u;
// the layer of the eyes' targets the current view draws and reads, kAllLayers for both eyes
uint32_t EyeLayer() { return g_vr_eye == kEyeRight ? 1 : g_vr_eye == kEyeBoth ? kAllLayers : 0; }
// the same as a range, for passes that take one layer at a time
struct LayerRange {
    uint32_t first;
    uint32_t end;
};
LayerRange EyeLayers() { return g_vr_eye == kEyeBoth ? LayerRange{0, 2} : LayerRange{EyeLayer(), EyeLayer() + 1}; }
constexpr uint64_t kUploadSize = 64ull << 20;
constexpr VkFormat kBgra = VK_FORMAT_B8G8R8A8_UNORM;
// HDR10 output: back buffers in PQ over BT.2020; SDR white and peak in nits, XBE_HDR_PAPER_NITS and
// XBE_HDR_PEAK_NITS when set, as Linux has no system setting to read them from
constexpr VkFormat kHdr10Format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
constexpr VkFormat kOutFrameFormat = VK_FORMAT_R16G16B16A16_UNORM;  // the frame before PQ
constexpr int kOutFrame = 0;
constexpr int kOutPanel = 1;
constexpr int kOutTargets = 2;
constexpr float kDefaultPaperNits = 200.0f;
constexpr float kDefaultPeakNits = 1000.0f;
constexpr float kMaxPeakNits = 4000.0f;  // brighter is a display without calibration reporting PQ's 10000
// the descriptor set every pipeline shares: b0 and b1, t0 to t3, s0 to s3, as the HLSL registers number them
constexpr uint32_t kBindingCb = 0;
constexpr uint32_t kBindingTex = 2;
constexpr uint32_t kBindingSampler = 6;
constexpr uint32_t kBindings = 10;

// perf diagnostic: where a frame's time goes, logged once a second with diag::Perf. Without it the clock is never
// read: a draw takes several readings, and where the kernel has fallen back from the TSC to HPET each costs 1.4 us.
using PerfClock = std::chrono::steady_clock;
PerfClock::time_point PerfNow() { return diag::Perf() ? PerfClock::now() : PerfClock::time_point{}; }
double PerfMs(PerfClock::time_point t) {
    return diag::Perf() ? std::chrono::duration<double, std::milli>(PerfClock::now() - t).count() : 0.0;
}
struct Perf {
    // milliseconds
    double draw = 0;
    double assemble = 0;
    double bind = 0;
    double sig = 0;
    double texup = 0;
    double compile = 0;
    double pso = 0;
    double consts = 0;
    double desc = 0;
    double geom = 0;
    double clear = 0;
    double copy = 0;
    double present = 0;
    double wait = 0;
    double swap = 0;
    double sync = 0;
    // counts and bytes
    uint64_t draws = 0;
    uint64_t verts = 0;
    uint64_t upload = 0;
    uint64_t overflow = 0;
    uint64_t sigs = 0;
    uint64_t sig_bytes = 0;
    uint64_t texups = 0;
    uint64_t texup_bytes = 0;
    uint64_t newtex = 0;
    uint64_t targets = 0;
    uint64_t rtups = 0;
    uint64_t shrinks = 0;
    uint64_t syncs = 0;
    uint64_t psos = 0;
    uint64_t shaders = 0;
    uint64_t raw = 0;
    uint64_t lates = 0;
    // GPU timestamps and render-pass counters (populated when diag::Perf() is enabled)
    double gpu_total = 0;
    double gpu_pass[4] = {};  // 0: scene_z, 1: scene_c, 2: subres, 3: present
    uint64_t gpu_frames = 0;
    uint64_t passes = 0;
    uint64_t c_load = 0, c_clear = 0, c_discard = 0;
    uint64_t d_load = 0, d_clear = 0, d_discard = 0;
    uint64_t feedbacks = 0;
    uint64_t copies = 0;
    uint64_t transitions = 0;
    uint64_t clear_flushes = 0;
    uint64_t vsc_hits = 0;
    uint64_t dc_hits = 0;
    uint64_t desc_writes = 0;
    uint64_t vb_hits = 0;
    uint64_t vb_saved = 0;
};
Perf g_perf;
struct PerfScope {
    double& acc;
    PerfClock::time_point t = PerfNow();
    ~PerfScope() { acc += PerfMs(t); }
};

// F3 captures only with diag::CaptureDir set
bool CaptureOn() {
    if (diag::CaptureDir().empty()) LOG_FIRST(1, "capture: set XBE_CAPTURE_DIR");
    return !diag::CaptureDir().empty();
}

const char* kBlitHlsl = R"(
cbuffer B : register(b1) { float4 uvrect; float4 opts; };
Texture2D img : register(t0);
Texture2D lut : register(t1);
SamplerState ls : register(s0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uvrect.xy + t * uvrect.zw;
    return o;
}
float4 psmain(O i) : SV_Target {
    float4 c;
    int n = (int)opts.z;
    if (n <= 1) {
        c = img.SampleLevel(ls, i.uv, 0);
    } else {
        c = 0;
        float2 px = fwidth(i.uv);
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) c += img.SampleLevel(ls, i.uv + px * ((float2(x, y) + 0.5) / n - 0.5), 0);
        c /= n * n;
    }
    c.rgb *= opts.w;
    if (opts.x > 0) {
        float3 u = saturate(c.rgb) * (255.0 / 256.0) + (0.5 / 256.0);
        c.rgb = float3(lut.SampleLevel(ls, float2(u.r, 0.5), 0).r,
                       lut.SampleLevel(ls, float2(u.g, 0.5), 0).g,
                       lut.SampleLevel(ls, float2(u.b, 0.5), 0).b);
    }
    return float4(c.rgb, opts.y > 0 ? c.a : 1);
}
)";

// A scope's picture laid on its eyepiece in one eye's view. Each pixel's ray, in the eyepiece's frame (origin the
// lens's centre, -Z towards the target), shows the picture where it meets the lens: at the ray's own direction, as
// an ideal scope passes it on magnified, so the picture keeps still when the eye moves. A round field stop bounds it
// at the eyepiece's apparent field, and a cross marks the middle.
const char* kScopeHlsl = R"(
cbuffer P : register(b1) {
    float4 tangents;  // the eye's field: left, right, up and down tangents
    float4 eye;       // the eye in the eyepiece's frame; w the lens's radius
    float4 ax;        // the eye's axes in the eyepiece's frame; ax.w the tangent of the eyepiece's apparent half field,
    float4 ay;        // ay.w how bright the picture is from where this eye is
    float4 az;
};
Texture2D view : register(t0);
Texture2D picture : register(t1);
SamplerState ls : register(s0);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = t;
    return o;
}
float4 ps(O i) : SV_Target {
    float4 c = view.SampleLevel(ls, i.uv, 0);
    float3 local = float3(lerp(tangents.x, tangents.y, i.uv.x), lerp(tangents.z, tangents.w, i.uv.y), -1);
    float3 ray = ax.xyz * local.x + ay.xyz * local.y + az.xyz * local.z;
    if (ray.z > -1e-4 || eye.z <= 0) return c;
    float2 hit = eye.xy + ray.xy * (eye.z / -ray.z);
    float r = length(hit) / eye.w;
    if (r > 1) return c;
    float2 uv = 0.5 + float2(ray.x, -ray.y) / -ray.z * (0.5 / ax.w);
    float2 d = abs(uv - 0.5);
    float stop = 2 * length(uv - 0.5);
    float3 seen = stop < 1 ? picture.SampleLevel(ls, uv, 0).rgb * (1 - smoothstep(0.94, 1.0, stop)) : 0;
    bool cross = d.x < 0.002 || d.y < 0.002 || (d.x < 0.007 && d.y > 0.18) || (d.y < 0.007 && d.x > 0.18);
    seen *= cross ? 0 : 1;
    return float4(seen * ay.w * (1 - smoothstep(0.85, 1.0, r)), 1);
}
)";

// HDR10 output: the frame with the panel over it, its highlights stretched towards the display's peak
const char* kHdrHlsl = R"(
cbuffer P : register(b1) { float4 p0; float4 p1; };
Texture2D frame : register(t0);
Texture2D ui : register(t1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = t;
    return o;
}
static const float3 kLum = float3(0.2126, 0.7152, 0.0722);
static const float3x3 k709To2020 = {0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956};
// gamma 2.2 as SDR monitors show it; sRGB's linear toe lifts the darks
float3 to_linear(float3 c) {
    return pow(c, 2.2);
}
// inverse Reinhard on luminance so hues keep: the brighter, the more it gains, white reaches most
float3 expand(float3 c, float most) {
    return c / (1 - dot(c, kLum) * (1 - 1 / most));
}
float3 pq(float3 nits) {
    float3 y = pow(saturate(nits / 10000), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
// p0: SDR white nits, peak nits
float4 hdr10(O i) : SV_Target {
    int3 px = int3(i.p.xy, 0);
    float3 f = min(expand(to_linear(frame.Load(px).rgb), max(p0.y / p0.x, 1)) * p0.x, p0.y);
    float4 u = ui.Load(px);
    float3 panel = to_linear(u.a > 0 ? u.rgb / u.a : 0) * p0.x;
    return float4(pq(mul(k709To2020, lerp(f, panel, u.a))), 1);
}
)";

const char* kSmaaConfig = R"(
cbuffer P : register(b1) { float4 metrics; };
#define SMAA_RT_METRICS metrics
#define SMAA_CUSTOM_SL
#define SMAA_THRESHOLD 0.05
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
SamplerState LinearSampler : register(s0);
SamplerState PointSampler : register(s1);
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(LinearSampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(PointSampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(LinearSampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(LinearSampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(PointSampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(LinearSampler, coord, offset)
#define SMAAGather(tex, coord) tex.Gather(LinearSampler, coord, 0)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
)";

// after kSmaaHlsl: edges from the frame's luma, blend weights from edges, area and search, then the frame blended
const char* kSmaaPasses = R"(
Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
struct SmaaEdgeV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o[3] : TEXCOORD1; };
struct SmaaWeightV { float4 p : SV_Position; float2 uv : TEXCOORD0; float2 pix : TEXCOORD1; float4 o[3] : TEXCOORD2; };
struct SmaaBlendV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o : TEXCOORD1; };
float4 corner(uint id, out float2 uv) {
    uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
SmaaEdgeV vs_edges(uint id : SV_VertexID) {
    SmaaEdgeV o;
    o.p = corner(id, o.uv);
    SMAAEdgeDetectionVS(o.uv, o.o);
    return o;
}
SmaaWeightV vs_weights(uint id : SV_VertexID) {
    SmaaWeightV o;
    o.p = corner(id, o.uv);
    SMAABlendingWeightCalculationVS(o.uv, o.pix, o.o);
    return o;
}
SmaaBlendV vs_blend(uint id : SV_VertexID) {
    SmaaBlendV o;
    o.p = corner(id, o.uv);
    SMAANeighborhoodBlendingVS(o.uv, o.o);
    return o;
}
float4 smaa_edges(SmaaEdgeV i) : SV_Target { return float4(SMAALumaEdgeDetectionPS(i.uv, i.o, tex0), 0, 0); }
float4 smaa_weights(SmaaWeightV i) : SV_Target { return SMAABlendingWeightCalculationPS(i.uv, i.pix, i.o, tex0, tex1, tex2, 0); }
float4 smaa_blend(SmaaBlendV i) : SV_Target { return SMAANeighborhoodBlendingPS(i.uv, i.o, tex0, tex1); }
)";
constexpr int kSmaaTargets = 3;

const char* kDepthHlsl = R"(
#ifdef MULTIVIEW
Texture2DArray<float> img : register(t0);
#elif defined(MS)
Texture2DMS<float> img : register(t0);
#else
Texture2D<float> img : register(t0);
#endif
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
#ifdef MULTIVIEW
float psmain(O i, uint vid : SV_ViewID) : SV_Depth {
    return img.SampleLevel(ps, float3(i.uv, float(vid)), 0);
}
#else
float psmain(O i) : SV_Depth {
#ifdef MS
    uint w, h, n;
    img.GetDimensions(w, h, n);
    return img.Load(int2(i.uv * float2(w, h)), 0);
#else
    return img.SampleLevel(ps, i.uv, 0);
#endif
}
#endif
)";

// from the scene's depth: occlusion pass, then a blur across and one down that multiplies it into the colour.
// The sky is far: a pixel's samples there span less than one pixel and it stays lit
const char* kAoHlsl = R"(
cbuffer A : register(b1) { float4 proj; float4 zp; float4 vp; float4 opt; float4 fog; float4 fogcolor; };
// stencil bit 7: a blended or alpha tested surface wrote the depth last, it counts as the far plane like the sky
#ifdef MS
Texture2DMS<float> depth : register(t0);
Texture2DMS<uint2> stencil : register(t2);
float Raw(int2 p) { return stencil.Load(p, 0).g & 0x80 ? 1 : depth.Load(p, 0); }
#else
Texture2D<float> depth : register(t0);
Texture2D<uint2> stencil : register(t2);
float Raw(int2 p) { return stencil.Load(int3(p, 0)).g & 0x80 ? 1 : depth.Load(int3(p, 0)); }
#endif
Texture2D<float2> ao : register(t1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
// view space position of a pixel. proj: 1 / scale xy, centre xy; zp: z = x / (depth - y); vp: viewport in pixels
float3 View(float2 px) {
    int2 p = clamp(int2(px), int2(vp.xy), int2(vp.xy + vp.zw) - 1);
    float z = zp.x / (Raw(p) - zp.y);
    float2 ndc = (p + 0.5 - vp.xy) / vp.zw * float2(2, -2) + float2(-1, 1);
    return float3((ndc - proj.zw) * proj.xy * z, z);
}
// normal from the nearer neighbour each way: no bend over depth edges
float3 Normal(float2 pos, float3 c) {
    float3 l = View(pos - float2(1, 0));
    float3 r = View(pos + float2(1, 0));
    float3 u = View(pos - float2(0, 1));
    float3 d = View(pos + float2(0, 1));
    float3 dx = abs(r.z - c.z) < abs(c.z - l.z) ? r - c : c - l;
    float3 dy = abs(d.z - c.z) < abs(c.z - u.z) ? d - c : c - u;
    return normalize(cross(dx, dy));
}
static const float kDither[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
// opt: world radius, most pixels it may span; out: occlusion, view z
float2 occlusion(float4 pos : SV_Position) : SV_Target {
    float3 c = View(pos.xy);
    float2 rad = opt.x * 0.5 * vp.zw / (proj.xy * c.z);
    float span = max(rad.x, rad.y);
    if (span < 1) return float2(1, c.z);
    float3 n = Normal(pos.xy, c);
    float k = min(1, opt.y / span);
    float R = opt.x * k;
    int2 cell = int2(pos.xy) & 3;
    float turn = kDither[cell.y * 4 + cell.x] * (6.2831853 / 16);
    float a = 0;
    for (int i = 0; i < 16; i++) {
        float f = (i + 0.5) / 16;
        float t = i * 2.3999632 + turn;
        float3 v = (View(pos.xy + float2(cos(t), sin(t)) * rad * (k * f)) - c) / R;
        float vv = dot(v, v);
        float w = max(1 - vv, 0);
        a += w * w * w * max((dot(v, n) - 0.05) / (vv + 0.01), 0);
    }
    return float2(max(1 - a * 0.25, 0), c.z);
}
static const float kHalfPi = 1.5707963;
// GTAO (Jimenez 2016) at XeGTAO's high preset: 3 slices, 3 steps a side, squared step spread, falloff over the outer
// 61.5% of the radius, power 2.2. Per slice the highest horizon each side, the visible arc between integrated against
// the normal projected into the slice
float2 gtao(float4 pos : SV_Position) : SV_Target {
    float3 c = View(pos.xy);
    float2 rad = opt.x * 0.5 * vp.zw / (proj.xy * c.z);
    float span = max(rad.x, rad.y);
    if (span < 1) return float2(1, c.z);
    float3 n = Normal(pos.xy, c);
    float3 v = normalize(-c);
    float k = min(1, opt.y / span);
    float R = opt.x * k;
    int2 cell = int2(pos.xy) & 3;
    float slice_noise = kDither[cell.y * 4 + cell.x] / 16;
    float step_noise = kDither[cell.x * 4 + cell.y] / 16;
    float vis = 0;
    for (int s = 0; s < 3; s++) {
        float phi = (s + slice_noise) * (kHalfPi * 2 / 3);
        float3 dir = float3(cos(phi), sin(phi), 0);
        // in pixels; screen y runs down, view y up
        float2 omega = float2(dir.x, -dir.y) * rad * k;
        float3 ortho = dir - dot(dir, v) * v;
        float3 axis = normalize(cross(ortho, v));
        float3 pn = n - axis * dot(n, axis);
        float pn_len = max(length(pn), 1e-4);
        float cos_n = saturate(dot(pn, v) / pn_len);
        float an = sign(dot(ortho, pn)) * acos(cos_n);
        // x: the +omega side, y: the -omega side; lowest is flat along the slice's tangent
        float2 low = float2(cos(an + kHalfPi), cos(an - kHalfPi));
        float2 hc = low;
        for (int j = 0; j < 3; j++) {
            float f = (j + step_noise) / 3;
            // at least 1.3 pixels out, off the centre pixel
            float2 off = omega * (f * f + 1.3 / length(omega));
            float3 d0 = View(pos.xy + off) - c;
            float3 d1 = View(pos.xy - off) - c;
            float2 len = max(float2(length(d0), length(d1)), 1e-4);
            float2 w = saturate((R - len) / (R * 0.615));
            float2 sc = float2(dot(d0, v), dot(d1, v)) / len;
            hc = max(hc, lerp(low, sc, w));
        }
        float h0 = an + clamp(-acos(hc.y) - an, -kHalfPi, kHalfPi);
        float h1 = an + clamp(acos(hc.x) - an, -kHalfPi, kHalfPi);
        float sin_n = sin(an);
        float arc0 = (cos_n + 2 * h0 * sin_n - cos(2 * h0 - an)) / 4;
        float arc1 = (cos_n + 2 * h1 * sin_n - cos(2 * h1 - an)) / 4;
        vis += pn_len * (arc0 + arc1);
    }
    return float2(pow(saturate(vis / 3), 2.2), c.z);
}
// opt.zw: step; 5 taps average the 4 pixel dither, depth edges left out
float Smooth(float2 pos, out float z) {
    int2 p = int2(pos);
    int2 lo = int2(vp.xy);
    int2 hi = int2(vp.xy + vp.zw) - 1;
    z = ao.Load(int3(p, 0)).y;
    float sum = 0;
    float n = 0;
    for (int i = -2; i <= 2; i++) {
        float2 s = ao.Load(int3(clamp(p + i * int2(opt.zw), lo, hi), 0));
        float w = (abs(i) == 2 ? 0.5 : 1) * saturate(2 - abs(s.y - z) / (z * 0.02));
        sum += s.x * w;
        n += w;
    }
    return sum / n;
}
float2 occlusion_blur(float4 pos : SV_Position) : SV_Target {
    float z;
    float a = Smooth(pos.xy, z);
    return float2(a, z);
}
// the fog is already drawn: only the scene share under it is occluded, blended as colour * a + rgb
float4 occlusion_apply(float4 pos : SV_Position) : SV_Target {
    float z;
    float a = Smooth(pos.xy, z);
    float fogged = min(saturate(fog.x * z + fog.y), fog.z);
    return float4(fogcolor.rgb * fogged * (1 - a), a);
}
)";
constexpr int kAoTargets = 2;
constexpr int kAoConstants = 24;  // kAoHlsl's b1
constexpr VkFormat kAoFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr float kAoRadius = 0.8f;    // world units, the engine's are metres
constexpr float kAoMaxSpan = 0.15f;  // of the view's height, the most one pixel's samples may cover

// a rectangle in target pixels
struct Rect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

float Bits(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

void Color(uint32_t argb, float* o) {
    o[0] = ((argb >> 16) & 255) / 255.0f;
    o[1] = ((argb >> 8) & 255) / 255.0f;
    o[2] = (argb & 255) / 255.0f;
    o[3] = (argb >> 24) / 255.0f;
}

VkBlendFactor Blend(uint32_t v, bool alpha) {
    switch (v) {
        case 0: return VK_BLEND_FACTOR_ZERO;
        case 1: return VK_BLEND_FACTOR_ONE;
        case 0x300: return alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR;
        case 0x301: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case 0x302: return VK_BLEND_FACTOR_SRC_ALPHA;
        case 0x303: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case 0x304: return VK_BLEND_FACTOR_DST_ALPHA;
        case 0x305: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case 0x306: return alpha ? VK_BLEND_FACTOR_DST_ALPHA : VK_BLEND_FACTOR_DST_COLOR;
        case 0x307: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case 0x308: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        case 0x8001: case 0x8003: return VK_BLEND_FACTOR_CONSTANT_COLOR;
        case 0x8002: case 0x8004: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        default: return VK_BLEND_FACTOR_ONE;
    }
}

VkBlendOp BlendOp(uint32_t v) {
    switch (v) {
        case 0x800A: return VK_BLEND_OP_SUBTRACT;
        case 0x800B: return VK_BLEND_OP_REVERSE_SUBTRACT;
        case 0x8007: return VK_BLEND_OP_MIN;
        case 0x8008: return VK_BLEND_OP_MAX;
        default: return VK_BLEND_OP_ADD;
    }
}

// D3D's comparison numbering, NEVER 1 to ALWAYS 8, which the shaders' constants take less one
uint32_t Cmp(uint32_t v) {
    uint32_t n = v >= 0x200 && v <= 0x207 ? v - 0x200 : 7;
    return n + 1;
}

// Vulkan's runs in the same order from 0
VkCompareOp CompareOp(uint32_t v) { return VkCompareOp(Cmp(v) - 1); }

VkStencilOp StencilOp(uint32_t v) {
    switch (v) {
        case 0: return VK_STENCIL_OP_ZERO;
        case 0x1E01: return VK_STENCIL_OP_REPLACE;
        case 0x1E02: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case 0x1E03: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case 0x150A: return VK_STENCIL_OP_INVERT;
        case 0x8507: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case 0x8508: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        default: return VK_STENCIL_OP_KEEP;
    }
}

// The game's 2D layer (menus, text, HUD) leaves oPos.w at 0: screen space. Clamped to 2^-64 its clip space
// coordinates are near 1e-20 and AMD drops parts of those draws; w = 1 draws the same, as XYZRHW does
std::string VertexProgram(const VertexShader& vs, uint16_t regs, uint64_t decode) {
    const std::string clamp = "    p.w = magclamp(p.w);\n";
    const std::string screen_space = "    p.w = p.w == 0 ? 1 : magclamp(p.w);\n";
    std::string src = VertexProgramHlsl(vs.program, regs, decode);
    size_t at = src.find(clamp);
    if (at != std::string::npos) src.replace(at, clamp.size(), screen_space);
    return src;
}

// A small draw whose every float2 input lies in 0..1: sprites, HUD pieces, text. Upscaled, the far edge's last half
// texel is drawn too and wrap blends in the opposite edge (thin lines on HUD sprites); clamp takes the edge texel.
bool UnitTexcoords(const Assembled& a) {
    constexpr float kLo = -1e-4f;
    constexpr float kHi = 1.0001f;
    constexpr uint32_t kSmallDrawVertices = 4096;
    if (!a.vertices.empty() || !a.vertex_count || a.vertex_count > kSmallDrawVertices) return false;
    bool any = false;
    for (int r = 0; r < 16; r++) {
        const VertexElement& e = a.elements[size_t(r)];
        if (!(a.regs >> r & 1) || e.format != DXGI_FORMAT_R32G32_FLOAT) continue;
        const VertexBuffer& vb = a.buffers[e.buffer];
        if (!vb.src || !vb.stride || uint64_t(a.vertex_count) * vb.stride > vb.bytes) return false;
        auto in_unit = [&](uint32_t v) {
            float uv[2];
            std::memcpy(uv, vb.src + size_t(v) * vb.stride + e.offset, sizeof(uv));
            return uv[0] >= kLo && uv[0] <= kHi && uv[1] >= kLo && uv[1] <= kHi;
        };
        if (!in_unit(0) || !in_unit(a.vertex_count - 1) || !in_unit(a.vertex_count >> 1)) return false;
        for (uint32_t v = 1; v + 1 < a.vertex_count; v++) {
            if (!in_unit(v)) return false;
        }
        any = true;
    }
    return any;
}

constexpr uint32_t kTaddressWrap = 1;
constexpr uint32_t kTaddressClamp = 3;

struct Image;

// UnitTexcoords only changes bound stages that wrap
bool AnyStageWraps(const State& s, Image* const res[4]) {
    for (int i = 0; i < 4; i++) {
        if (!res[i]) continue;
        const auto& t = s.tss[size_t(i)];
        if (t[kTssAddressU] == kTaddressWrap || t[kTssAddressV] == kTaddressWrap) return true;
    }
    return false;
}

VkSamplerAddressMode Address(uint32_t v) {
    switch (v) {
        case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case 3: case 5: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case 4: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

// what a console format is uploaded as; a depth texture read with a comparison sampler needs a depth format
VkFormat HostFormat(Host h, bool depth) {
    switch (h) {
        case Host::BC1: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case Host::BC2: return VK_FORMAT_BC2_UNORM_BLOCK;
        case Host::BC3: return VK_FORMAT_BC3_UNORM_BLOCK;
        case Host::R32F: return depth ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R32_SFLOAT;
        default: return kBgra;
    }
}

// the input assembler's vertex formats, named as DXGI ones by vertex.cpp
VkFormat VertexFormat(uint32_t dxgi) {
    switch (dxgi) {
        case DXGI_FORMAT_R32G32B32A32_FLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case DXGI_FORMAT_R32G32B32_FLOAT: return VK_FORMAT_R32G32B32_SFLOAT;
        case DXGI_FORMAT_R16G16B16A16_SNORM: return VK_FORMAT_R16G16B16A16_SNORM;
        case DXGI_FORMAT_R16G16B16A16_SINT: return VK_FORMAT_R16G16B16A16_SINT;
        case DXGI_FORMAT_R32G32_FLOAT: return VK_FORMAT_R32G32_SFLOAT;
        case DXGI_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R16G16_SNORM: return VK_FORMAT_R16G16_SNORM;
        case DXGI_FORMAT_R16G16_SINT: return VK_FORMAT_R16G16_SINT;
        case DXGI_FORMAT_R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
        case DXGI_FORMAT_R32_UINT: return VK_FORMAT_R32_UINT;
        case DXGI_FORMAT_R8G8_UNORM: return VK_FORMAT_R8G8_UNORM;
        case DXGI_FORMAT_R16_SNORM: return VK_FORMAT_R16_SNORM;
        case DXGI_FORMAT_R16_SINT: return VK_FORMAT_R16_SINT;
        case DXGI_FORMAT_R8_UNORM: return VK_FORMAT_R8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
        default: return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
}

bool IsDepthFormat(VkFormat f) {
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D32_SFLOAT ||
           f == VK_FORMAT_D16_UNORM;
}

bool HasStencil(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT; }

// bytes of a 4x4 block of the BC formats, 0 for the others
uint32_t BlockBytes(VkFormat f) {
    if (f == VK_FORMAT_BC1_RGBA_UNORM_BLOCK) return 8;
    if (f == VK_FORMAT_BC2_UNORM_BLOCK || f == VK_FORMAT_BC3_UNORM_BLOCK) return 16;
    return 0;
}

uint32_t TexelBytes(VkFormat f) {
    switch (f) {
        case VK_FORMAT_R8_UNORM: return 1;
        case VK_FORMAT_R8G8_UNORM: return 2;
        case VK_FORMAT_R16G16B16A16_UNORM: return 8;
        default: return 4;
    }
}

constexpr uint32_t kFmtD16 = 0x2C;     // D3DFMT_D16
constexpr uint32_t kFmtLinD16 = 0x30;  // D3DFMT_LIN_D16

// TexInfo::shadow of a depth texture
uint8_t ShadowDepthKind(uint32_t format) { return format == kFmtD16 || format == kFmtLinD16 ? 2 : 1; }

// bytes per row of a 32 bit surface in guest memory, rounded to 64
uint32_t GuestPitch(uint32_t width) { return (width * 4 + 63) & ~63u; }

// an image's views of one layer
struct LayerViews {
    VkImageView view = VK_NULL_HANDLE;     // sampled: colour, or a depth format's depth
    VkImageView attach = VK_NULL_HANDLE;   // as an attachment: colour, or depth and stencil
    VkImageView stencil = VK_NULL_HANDLE;  // a depth format's stencil
};

// an image and the views draws, passes and attachments take of it; destroyed once the frame that last used it is
// done (the backend holds it in that frame's garbage)
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;  // null for a swap chain image
    VkImageView view = VK_NULL_HANDLE;     // sampled: colour, or a depth format's depth
    VkImageView attach = VK_NULL_HANDLE;   // as an attachment: colour, or depth and stencil
    VkImageView stencil = VK_NULL_HANDLE;  // a depth format's stencil
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;  // every layer's
    uint32_t w = 1;
    uint32_t h = 1;
    uint32_t depth = 1;
    uint32_t levels = 1;
    uint32_t layers = 1;
    uint32_t samples = 1;
    // a target the eyes draw in VR: a layer per eye, each with its own views (layer[0] holds view, attach and
    // stencil), and views of both layers, which a draw's shaders read at the layer of the view they draw (kTexLayers)
    bool per_eye = false;
    LayerViews layer[2];
    LayerViews both;
    // deferred full-image clears per layer (bit 0 = layer 0, bit 1 = layer 1), consumed by EnsureRendering as
    // LOAD_OP_CLEAR or flushed on demand before any read, copy, or partial write
    uint8_t clear_color_mask = 0;
    uint8_t clear_depth_mask = 0;
    uint8_t clear_stencil_mask = 0;
    VkClearColorValue clear_color{};
    float clear_z = 1.0f;
    uint32_t clear_s = 0;
};
using ImageRef = std::shared_ptr<Image>;

uint8_t LayerMask(const Image& i, uint32_t layer) {
    if (!i.per_eye) return 1;
    return layer == kAllLayers ? 0b11 : uint8_t(1u << layer);
}
uint8_t AllLayersMask(const Image& i) { return i.per_eye ? 0b11 : 1; }
bool HasPendingClear(const Image& i) { return (i.clear_color_mask | i.clear_depth_mask | i.clear_stencil_mask) != 0; }

// the views of the layer an eye draws and reads, or of both (kAllLayers); an image without a layer per eye has only
// its own
LayerViews ViewsOf(const Image& i, uint32_t layer) {
    if (!i.per_eye) return {i.view, i.attach, i.stencil};
    return layer == kAllLayers ? i.both : i.layer[layer];
}

// a layer index for copies and blits: 0 in an image without a layer per eye
uint32_t LayerOf(const Image& i, uint32_t layer) { return i.per_eye ? layer : 0; }

// the view mask of rendering to attachments with a layer per eye, both at once: one view per layer
uint32_t Multiview(const Image* color, const Image* depth, uint32_t layer) {
    bool per_eye = (color && color->per_eye) || (depth && depth->per_eye);
    return per_eye && layer == kAllLayers ? 0b11 : 0;
}

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    uint8_t* map = nullptr;
    uint64_t size = 0;
};
using BufferRef = std::shared_ptr<Buffer>;

// a P8 texture's palette: its colours, their address (part of the texture's key) and their hash, all 0 without one
struct StagePalette {
    uint32_t colours[256] = {};
    uint32_t va = 0;
    uint64_t hash = 0;
};

// a console surface the renderer draws into
struct Target {
    ImageRef res;
    bool depth = false;
    uint32_t gw = 0, gh = 0, w = 0, h = 0;
    uint32_t data = 0, bytes = 0;
    uint64_t epoch = 0, sig = 0;  // last lock seen, guest memory as last matched
    bool drawn = false;           // the GPU wrote it since the last readback
    std::vector<uint8_t> read;    // what Sync left in guest memory
    ImageRef fb;                  // copy read by draws that sample the target they render to
    VkFormat fmt = kBgra;
    float range = 1;  // colour held divided by it
};

// MemSig hashes a surface up to kSigWholeMax bytes whole, a bigger one as evenly spaced samples
constexpr uint32_t kSigSamples = 64;
constexpr uint32_t kSigSampleBytes = 64;
constexpr uint32_t kSigWholeMax = kSigSamples * kSigSampleBytes;

uint64_t MemSig(uint32_t data, uint32_t total) {
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
    uint64_t sig = Hash(&total, sizeof(total));
    g_perf.sigs++;
    g_perf.sig_bytes += total <= kSigWholeMax ? total : kSigSamples * kSigSampleBytes;
    if (total <= kSigWholeMax) return Hash(p, total, sig);
    for (uint32_t i = 0; i < kSigSamples; i++) {
        const uint8_t* sample = p + uint64_t(total - kSigSampleBytes) * i / (kSigSamples - 1);
        sig = Hash(sample, kSigSampleBytes, sig);
    }
    return sig;
}

// MemSig samples a big surface and misses small writes (XFONT text): after a Sync every byte is compared
bool Changed(const Target& t) {
    if (t.drawn || t.read.empty()) return false;
    uint32_t row = t.gw * 4;
    uint32_t pitch = GuestPitch(t.gw);
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
    for (uint32_t y = 0; y < t.gh; y++) {
        if (std::memcmp(p + size_t(y) * pitch, &t.read[size_t(y) * row], row)) return true;
    }
    return false;
}

// a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
bool LatchCpuWrite(Target& t) {
    uint64_t e = DirtyEpoch(t.data);
    if (e <= t.epoch) return false;
    t.epoch = e;
    uint64_t sig = MemSig(t.data, t.bytes);
    if (sig == t.sig && !Changed(t)) return false;
    t.sig = sig;
    return true;
}

uint32_t Ms(const Target& t) { return t.res->samples; }

// host pixels per console pixel across and down: they differ in VR, where eye targets take the eye image's shape
float ScaleX(const Target& t) { return float(t.w) / t.gw; }
float ScaleY(const Target& t) { return float(t.h) / t.gh; }

// the viewport in target pixels
Rect ViewRect(const Viewport& v, const Target& t) {
    float sx = ScaleX(t);
    float sy = ScaleY(t);
    Rect r;
    r.left = std::clamp<int32_t>(int32_t(v.x * sx), 0, t.w);
    r.top = std::clamp<int32_t>(int32_t(v.y * sy), 0, t.h);
    r.right = std::clamp<int32_t>(int32_t((v.x + v.w) * sx), 0, t.w);
    r.bottom = std::clamp<int32_t>(int32_t((v.y + v.h) * sy), 0, t.h);
    return r;
}

// b1 of kAoHlsl: proj, zp with the viewport's depth range, vp, opt (its step written per pass), fog, fog colour
void OcclusionConstants(const Viewport& v, const Rect& r, const float p[4 * kOcclusionRects],
                        float c[kAoConstants]) {
    float zr = v.max_z - v.min_z;
    float w = float(r.right - r.left);
    float h = float(r.bottom - r.top);
    const float out[kAoConstants] = {p[0], p[1], p[2], p[3], p[4] * zr, v.min_z + p[5] * zr, 0, 0,
                                     float(r.left), float(r.top), w, h, kAoRadius, kAoMaxSpan * h, 0, 0,
                                     p[8], p[9], p[10], 0, p[12], p[13], p[14], 0};
    std::memcpy(c, out, sizeof(out));
}


struct Tex {
    ImageRef res;
    TextureDesc d;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    uint32_t levels = 1;
    uint64_t sig = 0;
    uint64_t frame = 0;
    uint64_t palette = 0;  // hash of the colours a P8 texture was decoded with
};

struct PsoKey {
    uint64_t vs;
    uint64_t ps;
    uint32_t regs;
    uint32_t topo;
    uint32_t has_rt;
    uint32_t has_ds;
    uint32_t elements[16];  // per register: DXGI format, buffer << 8, offset << 16
    uint32_t blend;
    uint32_t src;
    uint32_t dst;
    uint32_t op;
    uint32_t wmask;
    uint32_t zen;
    uint32_t zwrite;
    uint32_t zfunc;
    uint32_t sten;
    uint32_t sfunc;
    uint32_t smask;
    uint32_t swmask;
    uint32_t sfail;
    uint32_t szfail;
    uint32_t spass;
    uint32_t cull;
    uint32_t ccw;
    uint32_t fill;
    uint32_t unclipped;  // no clipping at the near and far planes: NearDepthHlsl draws
    int32_t zbias;
    float zslope;
    uint32_t rtfmt;
    uint32_t msaa;     // samples of a multisampled target, 0 without
    uint32_t a2c;      // alpha-to-coverage enabled for alpha-tested draws under MSAA
    uint32_t ao_mark;  // the stencil holds ambient occlusion's mark, not the game's state
    uint32_t views;    // multiview's view mask: both eyes at once, 0 for one view
};

// Blit's settings past the source and its rectangle
struct BlitOptions {
    bool gamma = false;       // through the gamma lookup
    bool alpha = false;       // the source's alpha, else 1
    bool linear_out = false;  // decode sRGB to linear for an sRGB attachment
    uint32_t taps = 1;        // n x n box filter per pixel
    float mul = 1;            // colour scale
    VkFormat rtv = kBgra;     // the target's format
    bool over = false;        // premultiplied over the target, which keeps its alpha
    uint32_t samples = 1;     // the target's
    uint32_t layer = 0;       // the source's, when it has a layer per eye
};

// Shrink's settings past the source and the size
struct ShrinkOptions {
    uint32_t taps = 1;
    ImageRef into;  // a copy from an earlier call to draw over again
    float mul = 1;
};

// a draw's four texture stages: BindStageTexturesAndTargets fills them, the constants, views and samplers read them
struct DrawTextures {
    TexInfo info[4];
    Image* res[4] = {};
    uint32_t width[4] = {};
    uint32_t height[4] = {};
    uint32_t levels[4] = {1, 1, 1, 1};
    bool rt[4] = {};            // stage samples a render target
    float k[4] = {1, 1, 1, 1};  // texels per render scale texel, 1 without an extension
    float wide[4] = {};         // host texels per console texel of a target read into a smaller one, 0 otherwise
    bool blur[4] = {};          // wide for a blur between small targets
};

// a draw's shaders: what they are made from, their cache keys, the hashes Compile returned and the modules
struct DrawShaders {
    bool prog = false;  // a vertex program, else the fixed function pipeline
    bool fixed_transform = false;  // fixed function on untransformed vertices: the shader reads matrices and lights
    FixedKey fk;
    uint64_t vkey = 0;
    uint64_t vh = 0;
    uint64_t pkey = 0;
    uint64_t ph = 0;
    bool near_depth = false;  // the pixel shader writes the depth: NearDepthHlsl
    VkShaderModule vs_code = VK_NULL_HANDLE;
    VkShaderModule ps_code = VK_NULL_HANDLE;
};

// the render target's console size in pixels, or the depth buffer's without one
struct GuestExtent {
    uint32_t w;
    uint32_t h;
};

// what a draw or pass reads: b0 and b1, t0 to t3, s0 to s3
struct Bindings {
    VkDescriptorBufferInfo cb[2] = {};
    VkImageView views[4] = {};
    VkImageView stencil = VK_NULL_HANDLE;  // t2 of the occlusion pass: a depth target's stencil
    VkSampler samplers[4] = {};
};

// a full screen pass's pipeline: one colour target or a depth one, how it blends
enum class PassBlend { None, Over, Factor, Occlusion };
struct PassPipe {
    VkShaderModule vs;
    VkShaderModule ps;
    const char* vs_entry = "vs";  // SPIR-V keeps the HLSL entry points' names
    const char* ps_entry = "psmain";
    VkFormat color = VK_FORMAT_UNDEFINED;
    VkFormat depth = VK_FORMAT_UNDEFINED;  // DepthPass's, which writes depth alone
    uint32_t samples = 1;
    uint32_t views = 0;  // multiview mask, 0 for single view
    PassBlend blend = PassBlend::None;
};


#define VK_CHECK(call)                                                          \
    do {                                                                        \
        VkResult vk_result = (call);                                            \
        if (vk_result != VK_SUCCESS) LOGE("vulkan: %s failed (%d)", #call, int(vk_result)); \
    } while (0)

class VulkanBackend final : public Backend {
    std::unique_ptr<vr::OpenXR> xr_;
    bool vr_frame_started_ = false, stereo_frame_ = false;
    // the left eye, the right eye, and while an eye is at a scope, the scope's own picture
    std::array<vr::Eye,3> vr_eyes_;
    vr::Pose vr_head_;
    std::array<vr::Matrix,2> vr_hud_clip_;
    bool vr_hud_clip_valid_ = false;
    bool scope_frame_ = false;
    vr::ScopeView scope_;
    ImageRef scope_out_[2];  // each eye's picture with the scope's laid on its eyepiece
    // the views a draw is recorded for this frame, as g_vr_eye numbers them: the desktop's, or both eyes at once and
    // while an eye is at a scope, the scope's
    uint32_t Views() const { return stereo_frame_ && scope_frame_ ? 2 : 1; }
    uint32_t View(uint32_t i) const { return !stereo_frame_ ? kEyeLeft : i ? kEyeScope : kEyeBoth; }
    // an eye's picture: its layer of the frame, or the scope's composite
    struct EyeImage {
        Image* image = nullptr;
        uint32_t layer = 0;
    };
    bool CompositeScope(const Surface& front, EyeImage (&eyes)[2]);
    // a gun part modelled on one side only, drawn a second time mirrored across its bore to close the other; the
    // planes come with the draw's state (State::vr_mirror), posed as the gun was
    vr::OpenSide open_side_;
    int mirrored_ = 0; // 1 across the open side's plane, 2 across a magazine's own
    // this frame's game-camera corrections by eye, projection and game head: most draws share one of a few, and each
    // costs two matrix inversions
    struct EyeCorrection {
        uint32_t eye = 0;
        int mirrored = 0;
        std::array<float,16> projection{};
        std::array<float,8> head{};
        std::array<float,12> plane{};
        vr::Matrix correction;
    };
    std::vector<EyeCorrection> eye_corrections_;
    const vr::MirrorPart* OpenSidePart(const State& s) const;
    bool vr_draw_assembled_ = false, vr_geometry_uploaded_ = false;
    std::array<VkBuffer,16> vr_vertex_buffers_{};
    std::array<VkDeviceSize,16> vr_vertex_offsets_{},vr_vertex_sizes_{},vr_vertex_strides_{};
    VkBuffer vr_index_buffer_ = VK_NULL_HANDLE;
    VkDeviceSize vr_index_offset_ = 0;
    VkDescriptorBufferInfo vr_vertex_constants_{};
    DrawConstants draw_c_{};  // reused across draws to avoid zeroing unused fixed-function fields
    bool draw_c_had_fixed_ = false;
    bool last_vsc_valid_ = false;
    std::array<std::array<float, 4>, 192> last_vsc_{};
    VkDescriptorBufferInfo last_vsc_cb_{};
    bool last_dc_valid_ = false;
    DrawConstants last_dc_{};
    VkDescriptorBufferInfo last_dc_cb_{};
    void StartVrFrame();
    void DrawOne(const State&, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices);
    void ClearOne(const State&, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil);
    void CopyOne(const Surface&, const Surface&, uint32_t count, uint32_t src_rects, uint32_t dst_points);
public:
    ~VulkanBackend() override;
    bool Init(uint32_t width, uint32_t height) override;
    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
               uint32_t stencil) override;
    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override;
    void Present(const Surface& front) override;
    void Sync(uint32_t data, uint32_t size) override;
    void SyncLate(uint32_t data) override;
    bool DeliverLate(uint32_t data) override;
    void RecordLate(uint32_t data) override;
    void Flush() override;
    void SetGamma(const uint8_t* ramp) override;
    void WaitGpuFrame(uint64_t n);

private:
    struct Frame {
        static constexpr uint32_t kMaxTimestamps = 256;
        struct PassStamp {
            uint32_t begin = 0, end = 0;
            uint8_t kind = 0;
        };
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        BufferRef upload;
        uint64_t used = 0;
        uint64_t fence = 0;
        std::vector<ImageRef> garbage;
        std::vector<BufferRef> garbage_buffers;
        VkSemaphore acquired = VK_NULL_HANDLE;  // the swap chain image this frame presents is ready
        VkQueryPool ts_pool = VK_NULL_HANDLE;
        uint32_t ts_count = 0;
        std::vector<PassStamp> ts_passes;
    };
    struct Alloc {
        VkBuffer buffer;
        uint64_t off;
        uint8_t* cpu;
    };

    // resources
    ImageRef CreateImage(VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage, uint32_t samples = 1,
                         uint32_t levels = 1, uint32_t depth = 1, bool cube = false, bool per_eye = false);
    void DestroyImage(Image* img);
    BufferRef CreateBuffer(uint64_t size, VkBufferUsageFlags usage, bool readback);
    void DestroyBuffer(Buffer* b);
    void Release(ImageRef r) {
        if (r) CurrentFrame().garbage.push_back(std::move(r));
    }
    Alloc Upload(uint64_t size, uint64_t align = 256);
    Frame& CurrentFrame() { return frames_[frame_ % kFrames]; }
    // recording: layouts, the attachments drawn to, the pipeline and what it reads
    void FlushPendingClear(Image& img);
    void Transition(Image& img, VkImageLayout want, bool preserve_pending = false, bool discard = false);
    void SetAttachments(Image* color, Image* depth, uint32_t layer = 0);
    void EnsureRendering();
    void EndRendering();
    void BeginFrameTimestamps();
    void EndFrameTimestamps();
    void CollectFrameTimestamps(Frame& f);
    void HostReadBarrier();
    void SetViewport(float x, float y, float w, float h);
    // State recorded into cl_ since Begin: a call that would set it again unchanged is skipped. Every pipeline has
    // these states dynamic, so binding one leaves them as they were.
    struct Recorded {
        VkPipeline pipeline = VK_NULL_HANDLE;
        bool viewport_set = false, scissor_set = false, blend_set = false;
        bool blend_argb_set = false;
        uint32_t blend_argb = 0;
        bool vp_key_valid = false;
        uint32_t vp_w = 0, vp_h = 0, vp_gw = 0, vp_gh = 0;
        uint32_t vp_x = 0, vp_y = 0, vp_vw = 0, vp_vh = 0, vp_sc_count = 0;
        uint32_t vp_sc[4]{};
        VkViewport viewport{};
        VkRect2D scissor{};
        float blend[4] = {};
        uint32_t stencil_ref = ~0u;
        int topology = -1;
        VkBuffer index = VK_NULL_HANDLE;
        VkDeviceSize index_offset = 0;
        VkIndexType index_type = VK_INDEX_TYPE_UINT16;
        uint32_t vb_count = 0;
        VkBuffer vb[16]{};
        VkDeviceSize vb_off[16]{};
        VkDeviceSize vb_size[16]{};
        VkDeviceSize vb_stride[16]{};
        VkDescriptorBufferInfo cb[2]{};
        VkImageView views[4]{};
        VkSampler samplers[4]{};
    };
    Recorded recorded_;
    void BindPipeline(VkPipeline pso);
    void SetTopology(VkPrimitiveTopology topology);
    void SetBlendConstants(const float (&f)[4]);
    void SetStencilReference(uint32_t ref);
    void BindIndexBuffer(VkBuffer buffer, VkDeviceSize offset, VkIndexType type);
    void BindVertexBuffers(uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets,
                           const VkDeviceSize* sizes, const VkDeviceSize* strides);
    void SetScissor(const Rect& r);
    void SetFullViewport(uint32_t w, uint32_t h);
    void SetBlitTarget(Image* rtv, uint32_t w, uint32_t h, uint32_t layer = 0);
    void PushBindings(const Bindings& b);
    VkDescriptorBufferInfo ConstantBuffer(const void* data, uint64_t bytes);
    void Begin();
    void Submit(bool wait);
    void WaitFence(uint64_t value);
    uint64_t CompletedFence();
    // a surface's place in targets_: its key, console size and entry, end when it has none
    struct TargetSlot {
        uint32_t data;
        uint64_t key;
        uint32_t gw;
        uint32_t gh;
        std::unordered_map<uint64_t, Target>::iterator it;
        bool sized;  // the entry is there at the surface's size
    };
    Target* FindTarget(const Surface& s, bool depth);
    Target* EnsureTarget(const Surface& s, bool depth);
    // EnsureTarget's steps, in call order
    TargetSlot FindTargetSlot(const Surface& s, bool depth);
    void ReleaseTarget(std::unordered_map<uint64_t, Target>::iterator it);
    bool CreateTargetResource(Target& t);
    void ClearNewTarget(Target& t);
    // UploadTarget, then its step
    void UploadTarget(Target& t, const Surface& s);
    ImageRef CreatePixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h);
    void Blit(Image* src, const float uvrect[4], const BlitOptions& o);
    VkSampler EnsureSampler(const VkSamplerCreateInfo& info, const VkSamplerCustomBorderColorCreateInfoEXT* border);
    void BlitSamplers(VkSampler (&out)[4]);
    void DrawFullScreen(VkPipeline pso, Bindings& b, bool samplers_set = false);
    Image* Feedback(Target& t);
    Image* Flat(Target& t);
    uint32_t Samples(uint32_t want);
    bool Pass(const char* hlsl, const char* vs_entry, const char* entry, VkFormat rtv, Image* rh, uint32_t w,
              uint32_t h, Image* const src[3], const float* p, float blend, uint32_t floats = 8, uint32_t layer = 0,
              bool discard = false);
    VkPipeline EnsurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, VkFormat rtv, float blend);
    VkPipeline CreatePassPipeline(const PassPipe& p);
    bool BindTargets(const State& s);
    bool DepthCopy(const State& s);
    bool DepthPass(Image* src, Image* dst, uint32_t w, uint32_t h, uint32_t layer);
    VkPipeline EnsureDepthCopyPipeline(bool ms, uint32_t samples, uint32_t views = 0);
    // one full screen pass of kAoHlsl
    struct AoPass {
        const char* entry;
        VkFormat out = kAoFormat;
        uint32_t samples = 1;  // of the target written
        bool blend = false;    // onto that target, OcclusionBlend
        Image* rtv = nullptr;
        Image* depth = nullptr;  // the scene's depth and stencil, read by the first pass
        bool ms_depth = false;
        Image* src = nullptr;  // the pass before
        float step_x = 0;
        float step_y = 0;
        uint32_t layer = 0;  // of the scene's targets
    };
    void Occlusion(const State& s, const float p[4 * kOcclusionRects]);
    bool OcclusionFits(const Target* rt, const Target* ds) const;
    bool EnsureOcclusionTargets(uint32_t w, uint32_t h);
    VkPipeline EnsureOcclusionPipeline(const AoPass& a);
    bool OcclusionPass(const AoPass& a, float c[kAoConstants], const Rect& rect, uint32_t w, uint32_t h);
    Target* draw_rt_ = nullptr;  // the draw's targets, the bound ones go when a texture's copy is drawn
    Target* draw_ds_ = nullptr;
    // Draw, in call order, each callee right after its caller
    bool AssembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                      Assembled& a);
    void EnsureVertexShader(const State& s, const Assembled& a, DrawShaders& sh);
    bool BindStageTexturesAndTargets(const State& s, DrawTextures& stages);
    Image* BindTexture(const State& s, int stage, DrawTextures& stages);
    Image* BindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box,
                             DrawTextures& stages);
    Image* BindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi,
                            DrawTextures& stages);
    bool CreateTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key);
    void UploadTexture(Tex& tx, const TextureDesc& d, const uint8_t* p, const uint32_t* colours);
    void UploadTextureLevel(Tex& tx, const TextureDesc& d, uint32_t f, uint32_t l, const std::vector<uint8_t>& px,
                            uint32_t pitch);
    void EnsurePixelShader(const PixelKey& pk, DrawShaders& sh);
    void BuildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, bool a2c, PsoKey& k);
    void KeyDepthStencil(const State& s, const Assembled& a, PsoKey& k);
    bool MarksOcclusion(const PsoKey& k) const;
    VkPipeline EnsurePipeline(const PsoKey& k, VkShaderModule vs, VkShaderModule ps);
    // host pixels a render target's reads move, across and down
    std::array<float, 2> RenderTargetShift(const State& s, const DrawShaders& sh) const;
    void UploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages,
                         GuestExtent size, DrawConstants& c, Bindings& b);
    void FillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, DrawConstants& c);
    void FillTexelConstants(int i, const DrawTextures& stages, DrawConstants& c);
    void CaptureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c,
                     const DrawTextures& stages);
    void CaptureTextures(const State& s, const DrawTextures& stages);
    void EndDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c);
    void CaptureInputs(const State& s, const Assembled& a, const DrawConstants& c);
    void CaptureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk);
    void CaptureShader(const char* kind, uint64_t key, const std::string& src);
    void SetTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages, Bindings& b);
    bool UnitTexcoordsCached(const Assembled& a);
    void StageSamplers(const State& s, const DrawTextures& stages, bool clamp, VkSampler (&out)[4]);
    void SetViewportScissor(const State& s, uint32_t gw, uint32_t gh);
    void SetBlendFactorStencilRef(const State& s, const PsoKey& k);
    bool ResolveStaticVb(const uint8_t* src, uint32_t bytes, VkBuffer& out_buf, VkDeviceSize& out_off);
    void DrawGeometry(const Assembled& a);
    // shaders by source hash: Compile returns the module and sets hash
    VkShaderModule Compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash);
    VkPipeline EnsureBlitPipeline(VkFormat rtv, bool over, uint32_t samples);
    // Init, in order, each callee right after its caller
    bool CreateInstance();
    bool PickDevice();
    bool CreateDevice();
    bool CreateLayouts();
    void CreateFrames();
    void CreateDefaults();
    bool InitUi();
    void LoadSettings();
    void SetScale(float scale);
    // Present, in call order, each callee right after its caller
    void FinishCapture(const Surface& front);
    void StartCapture();
    void UpdateHdrDisplay();
    void ResizeSwap();
    bool CreateSwapchain(uint32_t w, uint32_t h, bool hdr);
    void DestroySwapchainImages();
    bool Acquire(uint32_t& index);
    void UploadGammaRamp();
    void DrawFrame(Target* t, uint32_t bi, EyeImage mirror, int mirror_eye);
    EyeImage PrepareShownFrame(Target* t, EyeImage frame);
    Image* Smaa(EyeImage src);
    struct SmaaLookup {
        VkFormat fmt;
        uint32_t w;
        uint32_t h;
        uint32_t bpp;  // bytes per texel
        const uint8_t* data;
    };
    bool EnsureSmaaLookups();
    ImageRef CreateLookupTexture(const SmaaLookup& l);
    bool EnsureSmaaTargets(VkFormat fmt, uint32_t w, uint32_t h);
    bool DrawSmaaPasses(EyeImage src, const char* hlsl);
    void DrawSdrFrame(EyeImage frame, Image* bb, int mirror_eye);
    bool EnsureOutTargets();
    void DrawHdrFrame(EyeImage frame, Image* bb, int mirror_eye);
    void BlitFrame(EyeImage frame, VkFormat rtv, int mirror_eye);
    void RenderUi();
    void SubmitPresent(bool acquired, uint32_t bi);
    void ReleaseOldTextures();
    void ResetFrame();
    void CountFps();
    void ApplySettings();
    ImageRef Shrink(Image* src, uint32_t w, uint32_t h, const ShrinkOptions& o = {});
    bool ReadBack(Image* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out);
    void CopyImageToBuffer(Image* src, VkBuffer dst, uint32_t w, uint32_t h);
    // a resource CapSave shrinks to w x h and writes, colour times mul
    struct CapImage {
        Image* res;
        uint32_t w;
        uint32_t h;
        float mul = 1;
    };
    void CapSave(const CapImage& img, const char* name) { CapSave(img, cap_dir_ / (std::string(name) + ".bmp")); }
    void CapSave(const CapImage& img, const std::filesystem::path& file);
    void CapSave(Target& t, const char* name, float mul);
    BufferRef RecordReplayShot(uint32_t bi);
    void SaveReplayShot(const Buffer& b);
    void CapStep(const Surface& rt);
    // Clear's arguments past the state
    struct ClearArgs {
        uint32_t count;
        const uint8_t* rects;
        uint32_t flags;
        uint32_t color;
        float z;
        uint32_t stencil;
    };
    void ClearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<VkClearRect>& rs);
    // Copy's guest lists: count src_rects, dst_points 0 or one per rect
    struct CopyList {
        uint32_t count;
        uint32_t src_rects;
        uint32_t dst_points;
    };
    void CopyByDraw(const Target& src_t, Image* src_res, Target& dst_t, const CopyList& l);
    void CopyByRegion(const Target& src_t, Image* src_res, Target& dst_t, const CopyList& l);
    // the target as a guest sized BGRA copy source, and the shrunk copy that holds it when it is not one already
    struct CopySource {
        Image* res;
        ImageRef down;
    };
    CopySource PrepareCopySource(Target& t, const ShrinkOptions& o);
    // RecordLate's steps, under late_lock_
    struct Late;
    void ResetLate(Late& l, const Target& t);
    Image* PrepareLateSource(Target& t, Late& l);
    void RecordLateCopy(Late& l, uint32_t slot, Image* src);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props_{};
    VkDevice dev_ = VK_NULL_HANDLE;
    uint32_t family_ = 0;
    VkQueue queue_ = VK_NULL_HANDLE;
    VmaAllocator vma_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swap_ = VK_NULL_HANDLE;
    std::vector<ImageRef> bb_;
    std::vector<VkSemaphore> rendered_;  // per swap chain image: its frame's commands are done
    VkFormat swap_fmt_ = kBgra;
    VkPresentModeKHR present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    bool swap_dirty_ = false;  // out of date or suboptimal: made again before the next present
    bool hdr_ext_ = false;     // VK_EXT_hdr_metadata
    bool custom_border_ = false;
    bool maintenance5_ = false;
    float max_aniso_ = 1;
    VkFormat depth_fmt_ = VK_FORMAT_D24_UNORM_S8_UINT;
    VkSemaphore fence_ = VK_NULL_HANDLE;  // a timeline: each submit signals fence_value_
    uint64_t fence_value_ = 0;
    Frame frames_[kFrames];
    uint64_t frame_ = 0;
    VkCommandBuffer cl_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool ui_pool_ = VK_NULL_HANDLE;
    shaderc_compiler_t compiler_ = nullptr;
    PFN_vkCmdPushDescriptorSetKHR push_descriptors_ = nullptr;
    Image* att_color_ = nullptr;  // the attachments the next draw renders to, and the layer of them
    Image* att_depth_ = nullptr;
    uint32_t att_layer_ = 0;
    bool att_discard_color_ = false;  // next EnsureRendering may use LOAD_OP_DONT_CARE on color
    bool att_discard_depth_ = false;  // next EnsureRendering may use LOAD_OP_DONT_CARE on depth/stencil
    bool rendering_ = false;          // a vkCmdBeginRendering with them is open
    double timestamp_ns_ = 0;         // nanoseconds per GPU timestamp tick, 0 when unsupported
    bool in_present_ = false;         // true inside Present() for GPU pass classification
    int32_t active_pass_ = -1;        // index in CurrentFrame().ts_passes while rendering_
    std::unordered_map<uint64_t, VkShaderModule> blobs_;
    std::unordered_map<uint64_t, uint64_t> shader_src_;  // vertex and pixel program keys to source hash
    std::unordered_map<uint64_t, VkPipeline> psos_;
    uint64_t last_vkey_ = 0, last_vh_ = 0;
    VkShaderModule last_vs_code_ = VK_NULL_HANDLE;
    uint64_t last_pkey_ = 0, last_ph_ = 0;
    VkShaderModule last_ps_code_ = VK_NULL_HANDLE;
    bool last_pso_valid_ = false;
    PsoKey last_pso_key_{};
    VkPipeline last_pso_ = VK_NULL_HANDLE;
    uint64_t last_guest_tex_key_[4]{};
    Tex* last_guest_tex_[4]{};
    std::unordered_map<uint64_t, VkSampler> samplers_;
    struct StageSamplerKey {
        uint32_t mag = 0, min = 0, mip = 0, max_aniso = 0;
        uint32_t addr_u = 0, addr_v = 0, addr_w = 0;
        uint32_t lod_bias = 0, max_mip = 0, border = 0;
        uint32_t flags = 0;
        bool operator==(const StageSamplerKey&) const = default;
    };
    StageSamplerKey last_sampler_key_[4]{};
    VkSampler last_sampler_[4]{};
    std::unordered_map<uint64_t, Target> targets_;
    std::unordered_map<uint64_t, Tex> textures_;  // by data address, a P8 texture's with its palette's above
    // Static guest vertex buffer cache: raw guest VBs that stay byte-identical across frames are promoted into a
    // persistent GPU buffer, validated with exact full-buffer wyhash once per frame (or after Sync/Flush).
    struct StaticVbKey {
        const uint8_t* src;
        uint32_t bytes;
        bool operator==(const StaticVbKey&) const = default;
    };
    struct StaticVbKeyHash {
        size_t operator()(const StaticVbKey& k) const {
            return size_t(reinterpret_cast<uintptr_t>(k.src) * 0x9E3779B97F4A7C15ull ^
                          uint64_t(k.bytes) * 0xBF58476D1CE4E5B9ull);
        }
    };
    struct StaticVb {
        uint64_t hash = 0;
        uint64_t sample_sig = 0;
        uint64_t checked_epoch = 0;
        uint64_t last_frame = 0;
        uint32_t stable = 0;
        uint32_t cooldown = 0;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize off = 0;
        uint16_t unit_uv_regs = 0;
        uint8_t unit_uv_valid = 0;
        uint8_t unit_uv_val = 0;
    };
    static constexpr uint64_t kStaticVbPoolSize = 16ull << 20;
    static constexpr uint32_t kStaticVbMinBytes = 512;
    static constexpr uint32_t kStaticVbMaxBytes = 2u << 20;
    static constexpr size_t kStaticVbMaxEntries = 4096;
    BufferRef static_vb_;
    uint64_t static_vb_used_ = 0;
    uint64_t sync_epoch_ = 0;
    std::unordered_map<StaticVbKey, StaticVb, StaticVbKeyHash> static_vbs_;
    struct FramePalette {
        uint64_t frame = 0, epoch = 0;  // read in that frame, after that lock
        StagePalette palette;
    };
    std::unordered_map<uint64_t, FramePalette> palettes_;  // by colours' address, their size code above
    const StagePalette& ReadStagePalette(const State& s, int stage, const TextureDesc& d);
    std::unordered_map<uint64_t, VkPipeline> blit_psos_;
    ImageRef dummy_[3];  // what a stage without a texture reads: 2D, 3D, cube
    VkSampler dummy_sampler_ = VK_NULL_HANDLE;
    // one frame capture: every draw in a text file, each target as the frame leaves it, the textures it read
    FILE* cap_ = nullptr;
    std::filesystem::path cap_dir_;
    uint32_t cap_i_ = 0;
    uint32_t cap_rt_ = 0;
    std::unordered_set<uint32_t> cap_seen_;
    std::unordered_set<uint64_t> cap_sh_;
    struct CapTex {
        ImageRef res;
        uint32_t data;
        uint32_t w;
        uint32_t h;
    };
    std::vector<CapTex> cap_tex_;
    ImageRef lut_;
    ImageRef lut_srgb_;  // same ramp in BGRA8_SRGB so direct sRGB swapchain blits decode to linear in hardware
    uint8_t ramp_[768] = {};
    bool ramp_dirty_ = false;
    bool gamma_ = false;
    Target* bound_rt_ = nullptr;
    Target* bound_ds_ = nullptr;
    uint32_t guest_w_ = 640;
    uint32_t guest_h_ = 480;
    std::array<float, 16> view_projection_{};  // the last projection a full-size world pass drew with
    uint32_t bb_w_ = 0;
    uint32_t bb_h_ = 0;
    float scale_ = 1.0f;     // the render scale setting's, host pixels per console pixel
    float scale_x_ = 1.0f;   // what targets of the view's shape are made at across and down: scale_ both ways,
    float scale_y_ = 1.0f;   // but in VR the eye image's shape at the same pixel count
    float eye_aspect_ = 0;   // VR: width over height of the image each eye is copied into, 0 on the desktop
    bool eye_layers_ = false;  // VR: the targets the eyes draw hold a layer per eye
    uint32_t msaa_ = 1;      // samples in use
    uint32_t msaa_set_ = 0;  // the setting they came from
    // ambient occlusion: the raw pass and its first blur, each with view z beside it
    ImageRef ao_[kAoTargets];
    uint32_t ao_w_ = 0;
    uint32_t ao_h_ = 0;
    uint64_t ao_frame_ = 0;  // presents_ plus one when the pass last ran, 0 before it ever did
    // surfaces locked without a wait: copies in flight, the newest finished one goes to guest memory
    struct Late {
        BufferRef rb[kFrames];
        ImageRef down;
        uint64_t fence[kFrames] = {};
        uint64_t frame[kFrames] = {};
        uint64_t delivered = 0;
        uint32_t gw = 0;
        uint32_t gh = 0;
        uint32_t next = 0;
    };
    std::unordered_map<uint32_t, Late> late_;
    std::mutex late_lock_;                      // DeliverLate runs on the title's thread
    std::atomic<uint64_t> presents_seen_{0};    // presents_ for DeliverLate
    std::atomic<uint64_t> present_fence_[kFrames + 1] = {};  // by presents_, for WaitGpuFrame
    Assembled asm_;  // kept between draws for its buffers
    // HDR10 output: the surface takes it, the output asked and in use, the frame and panel targets it draws first
    bool hdr_display_ = false;
    bool hdr_want_ = false;
    bool hdr_out_ = false;
    bool vsync_ = true;
    float paper_nits_ = kDefaultPaperNits;
    float peak_nits_ = kDefaultPeakNits;
    ImageRef out_[kOutTargets];
    uint32_t out_w_ = 0;
    uint32_t out_h_ = 0;
    // SMAA: edges, blend weights and the blended frame, at the frame's size; its area and search lookups
    ImageRef smaa_[kSmaaTargets];
    ImageRef smaa_lut_[2];
    uint32_t smaa_w_ = 0;
    uint32_t smaa_h_ = 0;
    VkFormat smaa_fmt_ = VK_FORMAT_UNDEFINED;
    uint64_t presents_ = 0;
    double fps_ = 0;
    std::chrono::steady_clock::time_point fps_t_ = std::chrono::steady_clock::now();
    uint64_t fps_n_ = 0;
};


VulkanBackend::~VulkanBackend() {
    if (dev_) {
        vkDeviceWaitIdle(dev_);
        for (auto& f : frames_) {
            if (f.ts_pool) vkDestroyQueryPool(dev_, f.ts_pool, nullptr);
        }
    }
    static_vbs_.clear();
    static_vb_.reset();
    xr_.reset();
}

namespace {
void ShowVrInitError() {
#ifdef _WIN32
    MessageBoxW(
        nullptr,
        L"BlackVR could not initialize VR with the current OpenXR runtime.\n\n"
        L"BlackVR uses OpenXR.\n"
        L"Virtual Desktop: set OpenXR Runtime to VDXR.\n"
        L"SteamVR: set SteamVR as your active OpenXR runtime.",
        L"Black VR", MB_ICONERROR | MB_OK);
#elif !defined(__ANDROID__)
    SDL_ShowSimpleMessageBox(
        SDL_MESSAGEBOX_ERROR, "Black VR",
        "BlackVR could not initialize VR with the current OpenXR runtime.\n\n"
        "Make sure your VR headset is connected and an OpenXR runtime (such as WiVRn or SteamVR) is active.",
        nullptr);
#endif
}

void ExitVrInitFailure(std::unique_ptr<vr::OpenXR>& xr, const char* reason) {
    LOGR("VR: %s; closing (use --no-vr or BLACK_VR=0 to run without VR)", reason);
    ShowVrInitError();
    xr.reset();
    logx::Flush();
#ifdef __ANDROID__
    app::Quit();
#else
    kernel::Shutdown(1);
#endif
}
}  // namespace

bool VulkanBackend::Init(uint32_t width, uint32_t height) {
    guest_w_ = width;
    guest_h_ = height;
    const char* enable = std::getenv("BLACK_VR");
#ifdef _WIN32
    // Windows players start the executable itself: VR whenever the OpenXR runtime has a headset, BLACK_VR=0 for none
    if (!enable) enable = "1";
#endif
    // A replay stands in for the headset (vr/recording.h).
    if (vr::Replaying()) enable = "0";
    if (enable && std::strcmp(enable, "0")) {
        xr_ = std::make_unique<vr::OpenXR>();
        if (!xr_->Initialize()) {
            ExitVrInitFailure(xr_, "headset/runtime unavailable");
            return false;
        }
    }
    if (!CreateInstance()) return false;
#ifdef _WIN32
    VkWin32SurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    si.hinstance = GetModuleHandleW(nullptr);
    si.hwnd = static_cast<HWND>(app::Window());
    if (VkResult r = vkCreateWin32SurfaceKHR(instance_, &si, nullptr, &surface_); r != VK_SUCCESS) {
        LOGE("vulkan: no surface for the window (%d)", int(r));
        return false;
    }
#elif defined(__ANDROID__)
    // the Quest shows only the headset's swap chains: no window surface, and the frame a window would show is drawn
    // offscreen for the headset's screen (CreateSwapchain)
#else
    if (!SDL_Vulkan_CreateSurface(static_cast<SDL_Window*>(app::Window()), instance_, nullptr, &surface_)) {
        LOGE("vulkan: no surface for the window: %s", SDL_GetError());
        return false;
    }
#endif
    if (!PickDevice() || !CreateDevice() || !CreateLayouts()) return false;
    if (xr_ && !xr_->Bind(instance_, phys_, dev_, queue_, family_)) {
        ExitVrInitFailure(xr_, "session initialization failed");
        return false;
    }
    CreateFrames();
    Begin();
    CreateDefaults();
    UpdateHdrDisplay();
    app::Mode px = WindowPixels();
    vsync_ = !xr_ && app::Get().vsync;
    if (!CreateSwapchain(px.width, px.height, false)) return false;
    if (!InitUi()) return false;
    eye_layers_ = xr_ != nullptr || vr::Replaying();
    if (xr_) {
        eye_aspect_ = xr_->EyeAspect();
    } else if (vr::Replaying()) {
        vr::Eye eye;
        eye_aspect_ = (std::tan(eye.right) - std::tan(eye.left)) / (std::tan(eye.up) - std::tan(eye.down));
        vr::Eye left, right;
        if (vr::ReplayEyes(left, right))
            eye_aspect_ = (std::tan(left.right) - std::tan(left.left)) / (std::tan(left.up) - std::tan(left.down));
    }
    LoadSettings();
    LOGI("vulkan: %ux%u guest, %ux%u window, render scale %.3f (%.3f across, %.3f down)", width, height, bb_w_, bb_h_,
         scale_, scale_x_, scale_y_);
    if (eye_aspect_ > 0)
        LOGR("VR: eye targets %ldx%ld, the eye image's shape (%.3f wide per unit of height)",
             std::lround(width * scale_x_), std::lround(height * scale_y_), eye_aspect_);
    return true;
}

bool VulkanBackend::CreateInstance() {
#ifdef _WIN32
    std::vector<const char*> ext{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
#else
    uint32_t count = 0;
    const char* const* sdl_ext = SDL_Vulkan_GetInstanceExtensions(&count);
    std::vector<const char*> ext(sdl_ext, sdl_ext + count);
#endif
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> have(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, have.data());
    for (auto& e : have)
        if (!std::strcmp(e.extensionName, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) ext.push_back(e.extensionName);
    std::vector<const char*> layers;
    // XBE_VK_DEBUG: the validation layer
    if (std::getenv("XBE_VK_DEBUG")) layers.push_back("VK_LAYER_KHRONOS_validation");
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    std::string name = Utf8(app::kGame.title);
    ai.pApplicationName = name.c_str();
    ai.pEngineName = "XboxXBE-Recomp";
    ai.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &ai;
    ci.enabledExtensionCount = uint32_t(ext.size());
    ci.ppEnabledExtensionNames = ext.data();
    ci.enabledLayerCount = uint32_t(layers.size());
    ci.ppEnabledLayerNames = layers.data();
    VkResult r = xr_ ? xr_->CreateInstance(ci, &instance_) : vkCreateInstance(&ci, nullptr, &instance_);
    if (r != VK_SUCCESS && !layers.empty()) {
        LOGW("vulkan: no validation layer, going on without it");
        ci.enabledLayerCount = 0;
        r = xr_ ? xr_->CreateInstance(ci, &instance_) : vkCreateInstance(&ci, nullptr, &instance_);
    }
    if (r != VK_SUCCESS) {
        LOGE("vulkan: no instance (%d), a Vulkan 1.3 driver is needed", int(r));
        return false;
    }
    return true;
}

// a discrete GPU first on hybrid laptops; it needs Vulkan 1.3, push descriptors and a queue that presents
bool VulkanBackend::PickDevice() {
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance_, &n, nullptr);
    std::vector<VkPhysicalDevice> list(n);
    vkEnumeratePhysicalDevices(instance_, &n, list.data());
    if (xr_) {
        auto required = xr_->GraphicsDevice(instance_);
        if (required) {
            list = {required};
        } else {
            ExitVrInitFailure(xr_, "OpenXR runtime could not select a GPU");
            return false;
        }
    }
    int best = -1;
    for (VkPhysicalDevice pd : list) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd, &p);
        if (p.apiVersion < VK_API_VERSION_1_3) continue;
        uint32_t en = 0;
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &en, nullptr);
        std::vector<VkExtensionProperties> ext(en);
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &en, ext.data());
        auto has = [&](const char* name) {
            return std::any_of(ext.begin(), ext.end(), [&](auto& e) { return !std::strcmp(e.extensionName, name); });
        };
        if (!has(VK_KHR_SWAPCHAIN_EXTENSION_NAME) || !has(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) continue;
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qs.data());
        for (uint32_t q = 0; q < qn; q++) {
            VkBool32 present = surface_ ? VK_FALSE : VK_TRUE;
            if (surface_) vkGetPhysicalDeviceSurfaceSupportKHR(pd, q, surface_, &present);
            if (!(qs[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) continue;
            int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
            if (score > best) {
                best = score;
                phys_ = pd;
                family_ = q;
                props_ = p;
                hdr_ext_ = has(VK_EXT_HDR_METADATA_EXTENSION_NAME);
                custom_border_ = has(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
                maintenance5_ = has(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
                timestamp_ns_ = qs[q].timestampValidBits && p.limits.timestampPeriod > 0
                                    ? double(p.limits.timestampPeriod)
                                    : 0.0;
            }
            break;
        }
    }
    if (!phys_) {
        LOGE("vulkan: no GPU with Vulkan 1.3, push descriptors and a queue that presents to the window");
        return false;
    }
    LOGR("GPU: %s (Vulkan %u.%u.%u, driver %08X)", props_.deviceName, VK_API_VERSION_MAJOR(props_.apiVersion),
         VK_API_VERSION_MINOR(props_.apiVersion), VK_API_VERSION_PATCH(props_.apiVersion), props_.driverVersion);
    // D24S8 as the console's depth, else D32S8 (AMD has no D24S8)
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(phys_, VK_FORMAT_D24_UNORM_S8_UINT, &fp);
    constexpr VkFormatFeatureFlags kNeed = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                           VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    depth_fmt_ = (fp.optimalTilingFeatures & kNeed) == kNeed ? VK_FORMAT_D24_UNORM_S8_UINT
                                                             : VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (depth_fmt_ != VK_FORMAT_D24_UNORM_S8_UINT) LOGI("vulkan: no D24S8, depth is D32S8");
    return true;
}

bool VulkanBackend::CreateDevice() {
    VkPhysicalDeviceFeatures have{};
    vkGetPhysicalDeviceFeatures(phys_, &have);
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.features.samplerAnisotropy = have.samplerAnisotropy;
    f2.features.textureCompressionBC = have.textureCompressionBC;
    f2.features.fillModeNonSolid = have.fillModeNonSolid;
    f2.features.depthClamp = have.depthClamp;
    f2.features.depthBiasClamp = have.depthBiasClamp;
    if (!have.textureCompressionBC) LOGW("vulkan: the GPU has no BC textures, DXT textures will be missing");
    max_aniso_ = have.samplerAnisotropy ? props_.limits.maxSamplerAnisotropy : 1.0f;
    // VR's shaders read the view they draw (SV_ViewID); every Vulkan 1.1 device has multiview
    VkPhysicalDeviceVulkan11Features v11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    v11.multiview = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.timelineSemaphore = VK_TRUE;
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    v13.dynamicRendering = VK_TRUE;
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceCustomBorderColorFeaturesEXT border{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    border.customBorderColors = VK_TRUE;
    border.customBorderColorWithoutFormat = VK_TRUE;
    VkPhysicalDeviceMaintenance5FeaturesKHR m5{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
    m5.maintenance5 = VK_TRUE;
    f2.pNext = &v11;
    v11.pNext = &v12;
    v12.pNext = &v13;
    void** tail = &v13.pNext;
    std::vector<const char*> ext = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};
    if (hdr_ext_) ext.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (custom_border_) {
        VkPhysicalDeviceCustomBorderColorFeaturesEXT q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 qf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q};
        vkGetPhysicalDeviceFeatures2(phys_, &qf);
        custom_border_ = q.customBorderColors && q.customBorderColorWithoutFormat;
    }
    if (custom_border_) {
        ext.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
        *tail = &border;
        tail = &border.pNext;
    }
    // points take size 1 without the vertex shader writing one
    if (maintenance5_) {
        ext.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
        *tail = &m5;
        tail = &m5.pNext;
    }
    float priority = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family_;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.pNext = &f2;
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = uint32_t(ext.size());
    di.ppEnabledExtensionNames = ext.data();
    VkResult r = xr_ ? xr_->CreateDevice(phys_, di, &dev_) : vkCreateDevice(phys_, &di, nullptr, &dev_);
    if (r != VK_SUCCESS) {
        LOGE("vulkan: no device (%d)", int(r));
        return false;
    }
    vkGetDeviceQueue(dev_, family_, 0, &queue_);
    push_descriptors_ =
        reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(dev_, "vkCmdPushDescriptorSetKHR"));
    VmaAllocatorCreateInfo ac{};
    ac.physicalDevice = phys_;
    ac.device = dev_;
    ac.instance = instance_;
    ac.vulkanApiVersion = VK_API_VERSION_1_3;
    if (vmaCreateAllocator(&ac, &vma_) != VK_SUCCESS) {
        LOGE("vulkan: no allocator");
        return false;
    }
    VkSemaphoreTypeCreateInfo ti{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    ti.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ti};
    VK_CHECK(vkCreateSemaphore(dev_, &si, nullptr, &fence_));
    compiler_ = shaderc_compiler_initialize();
    return compiler_ != nullptr;
}

// one push descriptor set for every pipeline: b0 b1 as uniform buffers, t0 to t3 sampled images, s0 to s3 samplers
bool VulkanBackend::CreateLayouts() {
    VkDescriptorSetLayoutBinding b[kBindings] = {};
    for (uint32_t i = 0; i < kBindings; i++) {
        b[i].binding = i;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        b[i].descriptorType = i < kBindingTex       ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                              : i < kBindingSampler ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                                    : VK_DESCRIPTOR_TYPE_SAMPLER;
    }
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = kBindings;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev_, &li, nullptr, &set_layout_) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    return vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_) == VK_SUCCESS;
}

void VulkanBackend::CreateFrames() {
    for (auto& f : frames_) {
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = family_;
        VK_CHECK(vkCreateCommandPool(dev_, &pi, nullptr, &f.pool));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(dev_, &ai, &f.cmd));
        f.upload = CreateBuffer(kUploadSize,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                false);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(dev_, &si, nullptr, &f.acquired));
        if (diag::Perf() && timestamp_ns_ > 0) {
            VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = Frame::kMaxTimestamps;
            if (vkCreateQueryPool(dev_, &qi, nullptr, &f.ts_pool) != VK_SUCCESS) f.ts_pool = VK_NULL_HANDLE;
        }
    }
    cl_ = CurrentFrame().cmd;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cl_, &bi);
    BeginFrameTimestamps();
}

// the gamma ramp as a 256 x 1 lookup, and the textures a stage without one reads
void VulkanBackend::CreateDefaults() {
    constexpr VkImageUsageFlags kSampled = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    lut_ = CreateImage(kBgra, 256, 1, kSampled);
    lut_srgb_ = CreateImage(VK_FORMAT_B8G8R8A8_SRGB, 256, 1, kSampled);
    dummy_[0] = CreateImage(kBgra, 1, 1, kSampled);
    dummy_[1] = CreateImage(kBgra, 1, 1, kSampled, 1, 1, 2);
    dummy_[2] = CreateImage(kBgra, 1, 1, kSampled, 1, 1, 1, true);
    for (ImageRef* i : {&dummy_[0], &dummy_[1], &dummy_[2]}) {
        Transition(**i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue black{};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0,
                                      VK_REMAINING_ARRAY_LAYERS};
        vkCmdClearColorImage(cl_, (*i)->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        Transition(**i, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    for (int i = 0; i < 256; i++) ramp_[i] = ramp_[256 + i] = ramp_[512 + i] = uint8_t(i);
    UploadGammaRamp();
    Transition(*lut_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(*lut_srgb_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = VK_LOD_CLAMP_NONE;
    dummy_sampler_ = EnsureSampler(si, nullptr);
}

bool VulkanBackend::InitUi() {
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = 16;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (vkCreateDescriptorPool(dev_, &pi, nullptr, &ui_pool_) != VK_SUCCESS) return false;
    ImGui_ImplVulkan_InitInfo ii{};
    ii.Instance = instance_;
    ii.PhysicalDevice = phys_;
    ii.Device = dev_;
    ii.QueueFamily = family_;
    ii.Queue = queue_;
    ii.DescriptorPool = ui_pool_;
    ii.MinImageCount = 2;
    ii.ImageCount = kFrames;
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    // the panel draws over the SDR back buffer, or into the BGRA panel target of an HDR10 frame
    static const VkFormat ui_format = kBgra;
    ii.PipelineRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &ui_format;
    std::lock_guard lock(app::UiLock());
    return ImGui_ImplVulkan_Init(&ii);
}

void VulkanBackend::LoadSettings() {
    SetScale(app::RenderScale(guest_h_));
    msaa_set_ = game::Opt().msaa;
    msaa_ = Samples(msaa_set_);
}

// Each eye's image is stretched into the image it is copied into: a target of the guest's 4:3 over a nearly square
// eye had 40% more pixels per degree across than down. In VR, targets of the view's shape take the eye image's
// shape instead, with the pixel count the setting gives.
void VulkanBackend::SetScale(float scale) {
    scale_ = scale_x_ = scale_y_ = scale;
    if (eye_aspect_ <= 0) return;
    float stretch = std::sqrt(eye_aspect_ * float(guest_h_) / float(guest_w_));
    // in VR, the setting is a percentage of the OpenXR eye image (app::RenderBase): targets match that eye image's size.
    // scale_ keeps the setting's own, which ApplySettings compares on every frame.
    if (xr_) scale *= stretch;
    scale_x_ = scale * stretch;
    scale_y_ = scale / stretch;
}

ImageRef VulkanBackend::CreateImage(VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage, uint32_t samples,
                                    uint32_t levels, uint32_t depth, bool cube, bool per_eye) {
    ImageRef img(new Image, [this](Image* i) { DestroyImage(i); });
    img->format = fmt;
    img->w = w;
    img->h = h;
    img->depth = depth;
    img->levels = levels;
    img->layers = cube ? 6 : per_eye ? 2 : 1;
    img->samples = samples;
    img->per_eye = per_eye;
    bool ds = IsDepthFormat(fmt);
    img->aspect = !ds ? VK_IMAGE_ASPECT_COLOR_BIT
                      : HasStencil(fmt) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    ci.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {w, h, depth};
    ci.mipLevels = levels;
    ci.arrayLayers = img->layers;
    ci.samples = VkSampleCountFlagBits(samples);
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(vma_, &ci, &ai, &img->image, &img->alloc, nullptr) != VK_SUCCESS) {
        LOGE("vulkan: no %ux%u image, format %d, %u samples", w, h, int(fmt), samples);
        return nullptr;
    }
    auto views = [&](VkImageViewType type, uint32_t first, uint32_t count) {
        LayerViews v;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img->image;
        vi.viewType = type;
        vi.format = fmt;
        vi.subresourceRange = {ds ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : img->aspect, 0, levels, first, count};
        VK_CHECK(vkCreateImageView(dev_, &vi, nullptr, &v.view));
        v.attach = v.view;
        if (ds && (usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
            vi.subresourceRange.aspectMask = img->aspect;
            VK_CHECK(vkCreateImageView(dev_, &vi, nullptr, &v.attach));
        }
        if (HasStencil(fmt) && (usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
            vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            VK_CHECK(vkCreateImageView(dev_, &vi, nullptr, &v.stencil));
        }
        return v;
    };
    VkImageViewType type = cube ? VK_IMAGE_VIEW_TYPE_CUBE : depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    LayerViews own = views(type, 0, per_eye ? 1 : img->layers);
    img->view = own.view;
    img->attach = own.attach;
    img->stencil = own.stencil;
    if (per_eye) {
        img->layer[0] = own;
        img->layer[1] = views(VK_IMAGE_VIEW_TYPE_2D, 1, 1);
        img->both = views(VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, 2);
    }
    return img;
}

void VulkanBackend::DestroyImage(Image* img) {
    auto destroy = [&](const LayerViews& v) {
        if (v.stencil) vkDestroyImageView(dev_, v.stencil, nullptr);
        if (v.attach && v.attach != v.view) vkDestroyImageView(dev_, v.attach, nullptr);
        if (v.view) vkDestroyImageView(dev_, v.view, nullptr);
    };
    destroy({img->view, img->attach, img->stencil});
    if (img->per_eye) {
        destroy(img->layer[1]);
        destroy(img->both);
    }
    if (img->alloc) vmaDestroyImage(vma_, img->image, img->alloc);
    delete img;
}

BufferRef VulkanBackend::CreateBuffer(uint64_t size, VkBufferUsageFlags usage, bool readback) {
    BufferRef b(new Buffer, [this](Buffer* p) { DestroyBuffer(p); });
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size;
    ci.usage = usage;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | (readback ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                                                            : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(vma_, &ci, &ai, &b->buffer, &b->alloc, &info) != VK_SUCCESS) {
        LOGE("vulkan: no %llu byte buffer", (unsigned long long)size);
        return nullptr;
    }
    b->map = static_cast<uint8_t*>(info.pMappedData);
    b->size = size;
    return b;
}

void VulkanBackend::DestroyBuffer(Buffer* b) {
    if (b->alloc) vmaDestroyBuffer(vma_, b->buffer, b->alloc);
    delete b;
}

VulkanBackend::Alloc VulkanBackend::Upload(uint64_t size, uint64_t align) {
    Frame& f = CurrentFrame();
    g_perf.upload += size;
    uint64_t o = (f.used + align - 1) & ~(align - 1);
    if (o + size <= kUploadSize) {
        f.used = o + size;
        return {f.upload->buffer, o, f.upload->map + o};
    }
    // too big for the ring: a buffer of its own, released with the frame
    g_perf.overflow++;
    BufferRef b = CreateBuffer(std::max<uint64_t>(size, 1),
                               VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                   VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               false);
    f.garbage_buffers.push_back(b);
    return {b->buffer, 0, b->map};
}

// executes any deferred full-image clears on img before it is read, copied, or partially written
void VulkanBackend::FlushPendingClear(Image& img) {
    if (!HasPendingClear(img)) return;
    g_perf.clear_flushes++;
    uint8_t cm = img.clear_color_mask;
    uint8_t dm = img.clear_depth_mask;
    uint8_t sm = img.clear_stencil_mask;
    img.clear_color_mask = img.clear_depth_mask = img.clear_stencil_mask = 0;
    EndRendering();
    bool ds = IsDepthFormat(img.format);
    bool has_stencil = ds && HasStencil(img.format);
    VkImageLayout attach_layout = ds ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                     : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    bool discard_all = ds ? (dm == AllLayersMask(img) && (!has_stencil || sm == AllLayersMask(img)))
                          : (cm == AllLayersMask(img));
    Transition(img, attach_layout, true, discard_all);
    auto run_clear = [&](uint32_t layer, bool clear_c, bool clear_d, bool clear_s) {
        VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        VkRenderingAttachmentInfo sa{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        if (!ds) {
            ca.imageView = ViewsOf(img, layer).attach;
            ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = clear_c ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            ca.clearValue.color = img.clear_color;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &ca;
        } else {
            da.imageView = ViewsOf(img, layer).attach;
            da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            da.loadOp = clear_d ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            da.clearValue.depthStencil = {img.clear_z, img.clear_s};
            ri.pDepthAttachment = &da;
            if (has_stencil) {
                sa = da;
                sa.loadOp = clear_s ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                ri.pStencilAttachment = &sa;
            }
        }
        ri.renderArea = {{0, 0}, {img.w, img.h}};
        ri.layerCount = 1;
        ri.viewMask = Multiview(ds ? nullptr : &img, ds ? &img : nullptr, layer);
        vkCmdBeginRendering(cl_, &ri);
        vkCmdEndRendering(cl_);
    };
    if (!ds) {
        if (img.per_eye && cm == 0b11) run_clear(kAllLayers, true, false, false);
        else for (uint32_t l = 0; l < 2; l++) if (cm & (1u << l)) run_clear(l, true, false, false);
    } else if (img.per_eye && (dm == 0 || dm == 0b11) && (sm == 0 || sm == 0b11)) {
        run_clear(kAllLayers, false, dm != 0, sm != 0);
    } else {
        for (uint32_t l = 0; l < 2; l++) {
            bool cd = (dm & (1u << l)) != 0;
            bool cs = (sm & (1u << l)) != 0;
            if (cd || cs) run_clear(l, false, cd, cs);
        }
    }
}

// every layout change waits for all earlier work, as D3D12's transitions between states do
void VulkanBackend::Transition(Image& img, VkImageLayout want, bool preserve_pending, bool discard) {
    if (!preserve_pending && HasPendingClear(img)) FlushPendingClear(img);
    if (img.layout == want) return;
    EndRendering();
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = discard ? VK_IMAGE_LAYOUT_UNDEFINED : img.layout;
    b.newLayout = want;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img.image;
    b.subresourceRange = {img.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cl_, &di);
    g_perf.transitions++;
    img.layout = want;
}

// copies into buffers the CPU reads once the fence is past them
void VulkanBackend::HostReadBarrier() {
    EndRendering();
    VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    m.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    m.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    m.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    m.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &m;
    vkCmdPipelineBarrier2(cl_, &di);
}

// the attachments of the next draws, and the layer of them an eye's draws take; rendering to them starts at the
// first that needs it
void VulkanBackend::SetAttachments(Image* color, Image* depth, uint32_t layer) {
    if (color == att_color_ && depth == att_depth_ && layer == att_layer_) return;
    EndRendering();
    att_color_ = color;
    att_depth_ = depth;
    att_layer_ = layer;
    att_discard_color_ = false;
    att_discard_depth_ = false;
}

void VulkanBackend::EnsureRendering() {
    if (rendering_ || (!att_color_ && !att_depth_)) return;
    bool discard_c = att_discard_color_;
    bool discard_d = att_discard_depth_;
    att_discard_color_ = false;
    att_discard_depth_ = false;
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingAttachmentInfo sa{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    uint32_t w = UINT32_MAX;
    uint32_t h = UINT32_MAX;
    if (att_color_) {
        uint8_t cmask = LayerMask(*att_color_, att_layer_);
        bool clear_c = !discard_c && (att_color_->clear_color_mask & cmask) == cmask;
        if (!discard_c && !clear_c && (att_color_->clear_color_mask & cmask)) FlushPendingClear(*att_color_);
        bool discard_all = (discard_c || clear_c) && cmask == AllLayersMask(*att_color_);
        Transition(*att_color_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true, discard_all);
        ca.imageView = ViewsOf(*att_color_, att_layer_).attach;
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        if (discard_c) {
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            att_color_->clear_color_mask &= ~cmask;
        } else if (clear_c) {
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            ca.clearValue.color = att_color_->clear_color;
            att_color_->clear_color_mask &= ~cmask;
        } else {
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        }
        ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &ca;
        w = att_color_->w;
        h = att_color_->h;
    }
    if (att_depth_) {
        uint8_t dmask = LayerMask(*att_depth_, att_layer_);
        bool has_stencil = HasStencil(att_depth_->format);
        bool clear_d = !discard_d && (att_depth_->clear_depth_mask & dmask) == dmask;
        bool clear_s = !discard_d && has_stencil && (att_depth_->clear_stencil_mask & dmask) == dmask;
        if ((!discard_d && !clear_d && (att_depth_->clear_depth_mask & dmask)) ||
            (!discard_d && has_stencil && !clear_s && (att_depth_->clear_stencil_mask & dmask))) {
            FlushPendingClear(*att_depth_);
            clear_d = clear_s = false;
        }
        bool discard_all = (discard_d || (clear_d && (!has_stencil || clear_s))) && dmask == AllLayersMask(*att_depth_);
        Transition(*att_depth_, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, discard_all);
        da.imageView = ViewsOf(*att_depth_, att_layer_).attach;
        da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        da.loadOp = discard_d ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                              : clear_d ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        da.clearValue.depthStencil = {att_depth_->clear_z, att_depth_->clear_s};
        if (discard_d || clear_d) att_depth_->clear_depth_mask &= ~dmask;
        ri.pDepthAttachment = &da;
        if (has_stencil) {
            sa = da;
            sa.loadOp = discard_d ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                  : clear_s ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            if (discard_d || clear_s) att_depth_->clear_stencil_mask &= ~dmask;
            ri.pStencilAttachment = &sa;
        }
        w = std::min(w, att_depth_->w);
        h = std::min(h, att_depth_->h);
    }
    ri.renderArea = {{0, 0}, {w, h}};
    ri.layerCount = 1;
    ri.viewMask = Multiview(att_color_, att_depth_, att_layer_);
    if (diag::Perf()) {
        g_perf.passes++;
        if (att_color_) {
            if (ca.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) g_perf.c_load++;
            else if (ca.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) g_perf.c_clear++;
            else g_perf.c_discard++;
        }
        if (att_depth_) {
            if (da.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) g_perf.d_load++;
            else if (da.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) g_perf.d_clear++;
            else g_perf.d_discard++;
        }
        Frame& f = CurrentFrame();
        if (f.ts_pool && f.ts_count + 2 < Frame::kMaxTimestamps) {
            uint8_t kind = 2;  // subres
            if (in_present_) kind = 3;
            else if (att_depth_) kind = 0;  // scene_z
            else if (w >= uint32_t(guest_w_ * scale_x_ * 0.9f) && h >= uint32_t(guest_h_ * scale_y_ * 0.9f)) kind = 1;
            uint32_t b = f.ts_count++;
            vkCmdWriteTimestamp2(cl_, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, f.ts_pool, b);
            active_pass_ = int32_t(f.ts_passes.size());
            f.ts_passes.push_back({b, b, kind});
        }
    }
    vkCmdBeginRendering(cl_, &ri);
    rendering_ = true;
}

void VulkanBackend::EndRendering() {
    if (!rendering_) return;
    vkCmdEndRendering(cl_);
    rendering_ = false;
    if (active_pass_ >= 0) {
        Frame& f = CurrentFrame();
        if (f.ts_pool && f.ts_count + 1 < Frame::kMaxTimestamps && size_t(active_pass_) < f.ts_passes.size()) {
            uint32_t e = f.ts_count++;
            vkCmdWriteTimestamp2(cl_, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, f.ts_pool, e);
            f.ts_passes[size_t(active_pass_)].end = e;
        }
        active_pass_ = -1;
    }
}

void VulkanBackend::BeginFrameTimestamps() {
    Frame& f = CurrentFrame();
    active_pass_ = -1;
    f.ts_passes.clear();
    f.ts_count = 0;
    if (!f.ts_pool) return;
    vkCmdResetQueryPool(cl_, f.ts_pool, 0, Frame::kMaxTimestamps);
    vkCmdWriteTimestamp2(cl_, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, f.ts_pool, 0);
    f.ts_count = 1;
}

void VulkanBackend::EndFrameTimestamps() {
    Frame& f = CurrentFrame();
    if (!f.ts_pool || f.ts_count == 0 || f.ts_count >= Frame::kMaxTimestamps) return;
    vkCmdWriteTimestamp2(cl_, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, f.ts_pool, f.ts_count++);
}

void VulkanBackend::CollectFrameTimestamps(Frame& f) {
    if (!f.ts_pool || f.ts_count < 2) {
        f.ts_count = 0;
        f.ts_passes.clear();
        return;
    }
    uint64_t q[Frame::kMaxTimestamps];
    VkResult r = vkGetQueryPoolResults(dev_, f.ts_pool, 0, f.ts_count, f.ts_count * sizeof(uint64_t), q,
                                       sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
    if (r == VK_SUCCESS) {
        double to_ms = timestamp_ns_ * 1e-6;
        if (q[f.ts_count - 1] >= q[0]) g_perf.gpu_total += double(q[f.ts_count - 1] - q[0]) * to_ms;
        for (const auto& p : f.ts_passes) {
            if (p.end > p.begin && p.end < f.ts_count && q[p.end] >= q[p.begin]) {
                g_perf.gpu_pass[p.kind] += double(q[p.end] - q[p.begin]) * to_ms;
            }
        }
        g_perf.gpu_frames++;
    }
    f.ts_count = 0;
    f.ts_passes.clear();
}

// the HLSL's clip space has y up: the viewport is flipped, as D3D's maps it
void VulkanBackend::SetViewport(float x, float y, float w, float h) {
    VkViewport vp{x, y + h, w, -h, 0, 1};
    Recorded& r = recorded_;
    if (r.viewport_set && !std::memcmp(&r.viewport, &vp, sizeof(vp))) return;
    r.viewport_set = true;
    r.viewport = vp;
    vkCmdSetViewport(cl_, 0, 1, &vp);
}

void VulkanBackend::SetScissor(const Rect& r) {
    VkRect2D sc{{std::max(r.left, 0), std::max(r.top, 0)},
                {uint32_t(std::max(r.right - std::max(r.left, 0), 0)), uint32_t(std::max(r.bottom - std::max(r.top, 0), 0))}};
    Recorded& rec = recorded_;
    if (rec.scissor_set && !std::memcmp(&rec.scissor, &sc, sizeof(sc))) return;
    rec.scissor_set = true;
    rec.scissor = sc;
    vkCmdSetScissor(cl_, 0, 1, &sc);
}

void VulkanBackend::BindPipeline(VkPipeline pso) {
    if (recorded_.pipeline == pso) return;
    recorded_.pipeline = pso;
    vkCmdBindPipeline(cl_, VK_PIPELINE_BIND_POINT_GRAPHICS, pso);
}

void VulkanBackend::SetTopology(VkPrimitiveTopology topology) {
    if (recorded_.topology == int(topology)) return;
    recorded_.topology = int(topology);
    vkCmdSetPrimitiveTopology(cl_, topology);
}

void VulkanBackend::SetBlendConstants(const float (&f)[4]) {
    Recorded& r = recorded_;
    r.blend_argb_set = false;
    if (r.blend_set && !std::memcmp(r.blend, f, sizeof(r.blend))) return;
    r.blend_set = true;
    std::memcpy(r.blend, f, sizeof(r.blend));
    vkCmdSetBlendConstants(cl_, f);
}

void VulkanBackend::SetStencilReference(uint32_t ref) {
    if (recorded_.stencil_ref == ref) return;
    recorded_.stencil_ref = ref;
    vkCmdSetStencilReference(cl_, VK_STENCIL_FACE_FRONT_AND_BACK, ref);
}

void VulkanBackend::BindIndexBuffer(VkBuffer buffer, VkDeviceSize offset, VkIndexType type) {
    Recorded& r = recorded_;
    if (r.index == buffer && r.index_offset == offset && r.index_type == type) return;
    r.index = buffer;
    r.index_offset = offset;
    r.index_type = type;
    vkCmdBindIndexBuffer(cl_, buffer, offset, type);
}

void VulkanBackend::BindVertexBuffers(uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets,
                                      const VkDeviceSize* sizes, const VkDeviceSize* strides) {
    Recorded& r = recorded_;
    if (r.vb_count == count && std::memcmp(r.vb, buffers, count * sizeof(VkBuffer)) == 0 &&
        std::memcmp(r.vb_off, offsets, count * sizeof(VkDeviceSize)) == 0 &&
        std::memcmp(r.vb_size, sizes, count * sizeof(VkDeviceSize)) == 0 &&
        std::memcmp(r.vb_stride, strides, count * sizeof(VkDeviceSize)) == 0) {
        return;
    }
    r.vb_count = count;
    std::memcpy(r.vb, buffers, count * sizeof(VkBuffer));
    std::memcpy(r.vb_off, offsets, count * sizeof(VkDeviceSize));
    std::memcpy(r.vb_size, sizes, count * sizeof(VkDeviceSize));
    std::memcpy(r.vb_stride, strides, count * sizeof(VkDeviceSize));
    vkCmdBindVertexBuffers2(cl_, 0, count, buffers, offsets, sizes, strides);
}

void VulkanBackend::SetFullViewport(uint32_t w, uint32_t h) {
    recorded_.vp_key_valid = false;
    SetViewport(0, 0, float(w), float(h));
    SetScissor({0, 0, int32_t(w), int32_t(h)});
}

// one w x h colour target for a Blit, or its layer, the draw's bound targets forgotten
void VulkanBackend::SetBlitTarget(Image* rtv, uint32_t w, uint32_t h, uint32_t layer) {
    SetAttachments(rtv, nullptr, layer);
    bound_rt_ = bound_ds_ = nullptr;
    SetFullViewport(w, h);
}

void VulkanBackend::PushBindings(const Bindings& b) {
    VkDescriptorImageInfo images[4];
    VkDescriptorImageInfo samplers[4];
    VkWriteDescriptorSet w[kBindings];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 2; i++) {
        if (!b.cb[i].buffer) continue;
        if (b.cb[i].buffer == recorded_.cb[i].buffer && b.cb[i].offset == recorded_.cb[i].offset &&
            b.cb[i].range == recorded_.cb[i].range) {
            continue;
        }
        recorded_.cb[i] = b.cb[i];
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstBinding = kBindingCb + i;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[n].pBufferInfo = &b.cb[i];
        n++;
    }
    for (uint32_t i = 0; i < 4; i++) {
        VkImageView view = b.views[i] ? b.views[i] : dummy_[0]->view;
        if (view == recorded_.views[i]) continue;
        recorded_.views[i] = view;
        images[i] = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstBinding = kBindingTex + i;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        w[n].pImageInfo = &images[i];
        n++;
    }
    for (uint32_t i = 0; i < 4; i++) {
        if (!b.samplers[i] || b.samplers[i] == recorded_.samplers[i]) continue;
        recorded_.samplers[i] = b.samplers[i];
        samplers[i] = {b.samplers[i], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstBinding = kBindingSampler + i;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        w[n].pImageInfo = &samplers[i];
        n++;
    }
    if (n) {
        g_perf.desc_writes += n;
        push_descriptors_(cl_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, n, w);
    }
}

VkDescriptorBufferInfo VulkanBackend::ConstantBuffer(const void* data, uint64_t bytes) {
    Alloc a = Upload(bytes, 256);
    std::memcpy(a.cpu, data, bytes);
    return {a.buffer, a.off, bytes};
}

void VulkanBackend::Begin() {
    recorded_ = {};
    bound_rt_ = bound_ds_ = nullptr;
    att_color_ = att_depth_ = nullptr;
    att_layer_ = 0;
    att_discard_color_ = false;
    att_discard_depth_ = false;
    rendering_ = false;
    last_vsc_valid_ = false;
    last_dc_valid_ = false;
}

void VulkanBackend::Submit(bool wait) {
    EndRendering();
    EndFrameTimestamps();
    vkEndCommandBuffer(cl_);
    uint64_t value = ++fence_value_;
    VkTimelineSemaphoreSubmitInfo ts{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    ts.signalSemaphoreValueCount = 1;
    ts.pSignalSemaphoreValues = &value;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, &ts};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cl_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &fence_;
    VK_CHECK(vkQueueSubmit(queue_, 1, &si, VK_NULL_HANDLE));
    Frame& f = CurrentFrame();
    f.fence = fence_value_;
    if (wait) {
        WaitFence(fence_value_);
        f.ts_count = 0;
        f.ts_passes.clear();
        vkResetCommandPool(dev_, f.pool, 0);
        f.garbage.clear();
        f.garbage_buffers.clear();
        f.used = 0;
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cl_, &bi);
        Begin();
        BeginFrameTimestamps();
    }
}

void VulkanBackend::Flush() {
    sync_epoch_++;
    Submit(true);
}

void VulkanBackend::WaitFence(uint64_t value) {
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &fence_;
    wi.pValues = &value;
    VK_CHECK(vkWaitSemaphores(dev_, &wi, UINT64_MAX));
}

uint64_t VulkanBackend::CompletedFence() {
    uint64_t v = 0;
    vkGetSemaphoreCounterValue(dev_, fence_, &v);
    return v;
}


// targets_ key of a surface's colour or depth target: the eyes share one, a layer each; a scope has its own
uint64_t TargetMapKey(uint32_t data, bool depth) {
    uint64_t owner = g_vr_eye == kEyeScope ? kEyeScope : kEyeLeft;
    return (owner << 60) | (uint64_t(data) << 1) | (depth ? 1 : 0);
}

// a resized target gives back its resources once the frame is done
void VulkanBackend::ReleaseTarget(std::unordered_map<uint64_t, Target>::iterator it) {
    if (bound_rt_ == &it->second || bound_ds_ == &it->second) bound_rt_ = bound_ds_ = nullptr;
    if (att_color_ == it->second.res.get() || att_depth_ == it->second.res.get()) SetAttachments(nullptr, nullptr);
    Release(it->second.res);
    Release(it->second.fb);
    targets_.erase(it);
}

// the host image of a new target, at render scale; the scene and its depth multisampled
bool VulkanBackend::CreateTargetResource(Target& t) {
    // the view and its scaled-down copies take the eye image's shape; shadow maps and other targets keep the scale
    bool view_shaped = uint64_t(t.gw) * guest_h_ == uint64_t(t.gh) * guest_w_;
#ifdef __ANDROID__
    // Sub-resolution view targets (160x120 / 80x60 glow and blur chain) stay at guest size on Quest: avoids a 9.6x
    // pixel blowup and 25-36 tap spreadtap box filter loops across every blur pass.
    if (view_shaped && t.gw < guest_w_) {
        t.w = t.gw;
        t.h = t.gh;
    } else
#endif
    {
        t.w = std::max(1u, uint32_t(std::lround(t.gw * (view_shaped ? scale_x_ : scale_))));
        t.h = std::max(1u, uint32_t(std::lround(t.gh * (view_shaped ? scale_y_ : scale_))));
    }
    // the game's small maps and blur chain stay as they are
    uint32_t samples = t.gw == guest_w_ && t.gh == guest_h_ ? msaa_ : 1;
    constexpr VkImageUsageFlags kCommon = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                          VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    bool per_eye = eye_layers_ && g_vr_eye != kEyeScope;
    if (t.depth) {
        t.res = CreateImage(depth_fmt_, t.w, t.h, kCommon | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, samples, 1, 1,
                            false, per_eye);
    } else {
        t.res = CreateImage(t.fmt, t.w, t.h, kCommon | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, samples, 1, 1, false,
                            per_eye);
    }
    if (!t.res) LOGE("vulkan: no %ux%u target with %u samples", t.w, t.h, samples);
    return t.res != nullptr;
}

// a new target starts cleared: colour transparent black, depth far
void VulkanBackend::ClearNewTarget(Target& t) {
    Image& img = *t.res;
    uint8_t mask = AllLayersMask(img);
    if (t.depth) {
        img.clear_z = 1.0f;
        img.clear_s = 0;
        img.clear_depth_mask = mask;
        if (HasStencil(img.format)) img.clear_stencil_mask = mask;
    } else {
        img.clear_color = {};
        img.clear_color_mask = mask;
    }
}

VulkanBackend::TargetSlot VulkanBackend::FindTargetSlot(const Surface& s, bool depth) {
    TargetSlot slot;
    slot.data = mem::VirtualFromPhysical(s.data);
    slot.key = TargetMapKey(slot.data, depth);
    SurfaceSize(s, slot.gw, slot.gh);
    slot.it = targets_.find(slot.key);
    slot.sized = slot.it != targets_.end() && slot.it->second.gw == slot.gw && slot.it->second.gh == slot.gh;
    return slot;
}

// the surface's target at its size, null when there is none
Target* VulkanBackend::FindTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    TargetSlot slot = FindTargetSlot(s, depth);
    if (!slot.sized) return nullptr;
    return &slot.it->second;
}

// the surface's target, made again at its size when that changed
Target* VulkanBackend::EnsureTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    TargetSlot slot = FindTargetSlot(s, depth);
    if (slot.sized) return &slot.it->second;
    if (slot.it != targets_.end()) ReleaseTarget(slot.it);
    Target t;
    t.depth = depth;
    t.gw = slot.gw;
    t.gh = slot.gh;
    if (!CreateTargetResource(t)) return nullptr;
    g_perf.targets++;
    ClearNewTarget(t);
    t.data = slot.data;
    t.bytes = GuestPitch(slot.gw) * slot.gh;
    if (depth) t.bytes = slot.gw * slot.gh * 4;
    t.epoch = DirtyEpoch(slot.data);
    t.sig = MemSig(slot.data, t.bytes);
    Target& ref = targets_[slot.key];
    ref = std::move(t);
    return &ref;
}

// the sample count the GPU has for the scene's formats, the one asked for or the next under it
uint32_t VulkanBackend::Samples(uint32_t want) {
    uint32_t n = std::clamp(want, 1u, 8u);
    auto has = [&](VkFormat f, VkImageUsageFlags usage) {
        VkImageFormatProperties p{};
        VkResult r = vkGetPhysicalDeviceImageFormatProperties(phys_, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                              usage | VK_IMAGE_USAGE_SAMPLED_BIT, 0, &p);
        return r == VK_SUCCESS && (p.sampleCounts & n);
    };
    while (n > 1 && !(has(kBgra, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
                      has(depth_fmt_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))) {
        n--;
    }
    // Vulkan counts in powers of two
    while (n & (n - 1)) n--;
    LOGI("vulkan: MSAA %ux (asked %u)", n, want);
    return n;
}

bool VulkanBackend::BindTargets(const State& s) {
    Target* rt = EnsureTarget(s.rt, false);
    bool use_ds = s.rs[kRsZEnable] || s.rs[kRsStencilEnable];
    Target* ds = use_ds ? EnsureTarget(s.zs, true) : FindTarget(s.zs, true);
    if (rt && ds && (rt->w != ds->w || rt->h != ds->h || Ms(*rt) != Ms(*ds))) ds = nullptr;
    if (!use_ds && ds) {
        // Keep an existing matching depth target only while a pass on (rt, ds) is already open or ds has a pending
        // clear (so a Z-disabled skybox or sprite doesn't split the scene pass), and never if this draw samples ds.
        uint32_t eye_layer = EyeLayer();
        bool keep = rt && ((rendering_ && att_color_ == rt->res.get() && att_depth_ == ds->res.get() &&
                            att_layer_ == eye_layer) ||
                           HasPendingClear(*ds->res));
        if (keep) {
            for (int i = 0; i < 4; i++) {
                TextureDesc d;
                if (s.textures[size_t(i)] && Describe(s.textures[size_t(i)], d) && Format(d.format).depth &&
                    d.data == ds->data) {
                    keep = false;
                    break;
                }
            }
        }
        if (!keep) ds = nullptr;
    }
    if (!rt && !ds) return false;
    if (rt) {
        if (LatchCpuWrite(*rt)) UploadTarget(*rt, s.rt);
        rt->drawn = true;
    }
    if (ds && use_ds) ds->drawn = true;
    // the eyes draw the same targets, each its own layer
    SetAttachments(rt ? rt->res.get() : nullptr, ds ? ds->res.get() : nullptr, EyeLayer());
    bound_rt_ = rt;
    bound_ds_ = ds;
    return true;
}

// a depth buffer drawn as colour into another depth buffer's memory: copied as depth
bool VulkanBackend::DepthCopy(const State& s) {
    TextureDesc d;
    if (!s.rt.header || !s.textures[0] || !Describe(s.textures[0], d) || Format(d.format).depth || d.cube ||
        d.depth != 1) {
        return false;
    }
    auto di = targets_.find(TargetMapKey(mem::VirtualFromPhysical(s.rt.data), true));
    auto si = targets_.find(TargetMapKey(d.data, true));
    if (di == targets_.end() || si == targets_.end() || di == si) return false;
    Target& dst = di->second;
    Target& src = si->second;
    Image* from = Flat(src);
    if (!from) return false;
    if (cap_) fprintf(cap_, "%04u depth copy %08X to %08X\n", cap_i_++, src.data, dst.data);
    if (EyeLayer() == kAllLayers && from->per_eye && dst.res->per_eye && from->samples == 1) {
        if (!DepthPass(from, dst.res.get(), dst.w, dst.h, kAllLayers)) return false;
    } else {
        LayerRange layers = EyeLayers();
        for (uint32_t layer = layers.first; layer < layers.end; layer++) {
            if (!DepthPass(from, dst.res.get(), dst.w, dst.h, layer)) return false;
        }
    }
    dst.drawn = true;
    return true;
}

// DepthPass's pipeline, kept in blit_psos_: writes depth only, always passing; null when it can't be made
VkPipeline VulkanBackend::EnsureDepthCopyPipeline(bool ms, uint32_t samples, uint32_t views) {
    VkPipeline& pso = blit_psos_[~(uint64_t(ms) | uint64_t(samples) << 1 | uint64_t(views) << 8)];
    if (pso) return pso;
    std::string hlsl = std::string(views ? "#define MULTIVIEW\n" : ms ? "#define MS\n" : "") + kDepthHlsl;
    uint64_t hash;
    VkShaderModule vs = Compile(hlsl, "vs", "vs_5_0", hash);
    VkShaderModule ps = Compile(hlsl, "psmain", "ps_5_0", hash);
    if (!vs || !ps) return VK_NULL_HANDLE;
    pso = CreatePassPipeline({.vs = vs, .ps = ps, .vs_entry = "vs", .ps_entry = "psmain", .depth = depth_fmt_,
                              .samples = samples, .views = views});
    return pso;
}

// src's depth over the w x h depth target dst, a multisampled src's first sample; the layer of both an eye takes
bool VulkanBackend::DepthPass(Image* src, Image* dst, uint32_t w, uint32_t h, uint32_t layer) {
    uint32_t views = Multiview(nullptr, dst, layer);
    VkPipeline pso = EnsureDepthCopyPipeline(src->samples > 1, dst->samples, views);
    if (!pso) return false;
    Transition(*src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    SetAttachments(nullptr, dst, layer);
    if (!rendering_) att_discard_depth_ = true;
    SetFullViewport(w, h);
    Bindings b;
    float zero[64] = {};
    b.cb[0] = b.cb[1] = ConstantBuffer(zero, sizeof(zero));
    b.views[0] = ViewsOf(*src, layer).view;
    DrawFullScreen(pso, b);
    bound_rt_ = bound_ds_ = nullptr;
    return true;
}

// multiplies occlusion from the scene's depth into its colour, p as d3d::Occlusion sends it
void VulkanBackend::Occlusion(const State& s, const float p[4 * kOcclusionRects]) {
    Target* rt = FindTarget(s.rt, false);
    Target* ds = FindTarget(s.zs, true);
    if (!OcclusionFits(rt, ds)) return;
    const Viewport& v = s.viewport;
    Rect rect = ViewRect(v, *rt);
    if (rect.right <= rect.left || rect.bottom <= rect.top || v.max_z <= v.min_z) return;
    if (!EnsureOcclusionTargets(rt->w, rt->h)) return;
    ao_frame_ = presents_ + 1;
    if (cap_) {
        CapStep(s.rt);
        fprintf(cap_, "%04u occlusion rt %08X ds %08X\n", cap_i_++, s.rt.data, s.zs.data);
    }
    uint32_t samples = Ms(*ds);
    LOG_FIRST(1, "vulkan: ambient occlusion %s %ux%u, %u samples, projection %.4f %.4f, view z %.6f / (depth - %.8f)",
              p[6] ? "GTAO" : "SSAO", rt->w, rt->h, samples, 1 / p[0], 1 / p[1], p[4], p[5]);
    float c[kAoConstants];
    OcclusionConstants(v, rect, p, c);
    const char* entry = p[6] ? "gtao" : "occlusion";
    bound_rt_ = bound_ds_ = nullptr;
    // each eye's layer in turn, through the same occlusion targets
    LayerRange layers = EyeLayers();
    for (uint32_t layer = layers.first; layer < layers.end; layer++) {
        AoPass raw{.entry = entry, .rtv = ao_[0].get(), .depth = ds->res.get(), .ms_depth = samples > 1,
                   .layer = layer};
        AoPass across{.entry = "occlusion_blur", .rtv = ao_[1].get(), .src = ao_[0].get(), .step_x = 1,
                      .layer = layer};
        AoPass down{.entry = "occlusion_apply", .out = rt->fmt, .samples = Ms(*rt), .blend = true,
                    .rtv = rt->res.get(), .src = ao_[1].get(), .step_y = 1, .layer = layer};
        Transition(*ds->res, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        bool ok = OcclusionPass(raw, c, rect, rt->w, rt->h);
        // a depth target left readable would pass for one whose single sample copy is current
        Transition(*ds->res, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        if (!ok) return;
        if (!OcclusionPass(across, c, rect, rt->w, rt->h)) return;
        if (OcclusionPass(down, c, rect, rt->w, rt->h)) rt->drawn = true;
    }
}

// the frame's own scene only: views drawn to smaller targets are left
bool VulkanBackend::OcclusionFits(const Target* rt, const Target* ds) const {
    if (!rt || !ds || rt->gw != guest_w_ || rt->gh != guest_h_) return false;
    return ds->w == rt->w && ds->h == rt->h && Ms(*ds) == Ms(*rt);
}

bool VulkanBackend::EnsureOcclusionTargets(uint32_t w, uint32_t h) {
    if (ao_[kAoTargets - 1] && ao_w_ == w && ao_h_ == h) return true;
    for (int i = 0; i < kAoTargets; i++) {
        Release(std::move(ao_[i]));
        ao_[i] = CreateImage(kAoFormat, w, h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        if (!ao_[i]) {
            LOGE("vulkan: no %ux%u ambient occlusion target", w, h);
            return false;
        }
    }
    ao_w_ = w;
    ao_h_ = h;
    return true;
}

VkPipeline VulkanBackend::EnsureOcclusionPipeline(const AoPass& a) {
    uint64_t bits = uint64_t(a.out) | uint64_t(a.ms_depth) << 32 | uint64_t(a.samples) << 40;
    VkPipeline& pso = blit_psos_[Hash(a.entry, std::strlen(a.entry), bits)];
    if (pso) return pso;
    // a stencil view reads the stencil in its first channel, D3D's X24G8 in its second
    std::string text = std::string(a.ms_depth ? "#define MS 1\n" : "") + kAoHlsl;
    for (size_t at; (at = text.find(".g & 0x80")) != std::string::npos;) text.replace(at, 2, ".r");
    uint64_t h;
    VkShaderModule vs = Compile(text, "vs", "vs_5_0", h);
    VkShaderModule ps = Compile(text, a.entry, "ps_5_0", h);
    if (!vs || !ps) return VK_NULL_HANDLE;
    pso = CreatePassPipeline({.vs = vs, .ps = ps, .vs_entry = "vs", .ps_entry = a.entry, .color = a.out,
                              .samples = a.samples, .blend = a.blend ? PassBlend::Occlusion : PassBlend::None});
    return pso;
}

// kAoHlsl's opt.zw: the pass's blur step
constexpr int kAoStepX = 14;
constexpr int kAoStepY = 15;

// t0 the scene's depth, t1 the pass before, t2 the scene's stencil
bool VulkanBackend::OcclusionPass(const AoPass& a, float c[kAoConstants], const Rect& rect, uint32_t w, uint32_t h) {
    VkPipeline pso = EnsureOcclusionPipeline(a);
    if (!pso) return false;
    if (a.src) Transition(*a.src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    c[kAoStepX] = a.step_x;
    c[kAoStepY] = a.step_y;
    Bindings b;
    b.cb[0] = b.cb[1] = ConstantBuffer(c, 256);
    b.views[0] = a.depth ? ViewsOf(*a.depth, a.layer).view : nullptr;
    b.views[1] = a.src ? a.src->view : nullptr;
    b.views[2] = a.depth ? ViewsOf(*a.depth, a.layer).stencil : nullptr;
    SetAttachments(a.rtv, nullptr, a.layer);
    SetViewport(0, 0, float(w), float(h));
    SetScissor(rect);
    DrawFullScreen(pso, b);
    return true;
}

// the pixels the CPU changed since the last Sync, opaque, the rest 0; t.read takes them
std::vector<uint8_t> LatchCpuChanges(Target& t) {
    std::vector<uint8_t> px(t.read.size(), 0);
    uint32_t guest_pitch = GuestPitch(t.gw);
    const uint8_t* guest = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
    for (uint32_t y = 0; y < t.gh; y++) {
        for (uint32_t x = 0; x < t.gw; x++) {
            const uint8_t* c = guest + size_t(y) * guest_pitch + x * 4;
            size_t i = (size_t(y) * t.gw + x) * 4;
            if (!std::memcmp(c, &t.read[i], 4)) continue;
            std::memcpy(&t.read[i], c, 4);
            std::memcpy(&px[i], c, 3);
            px[i + 3] = 255;
        }
    }
    return px;
}

// BGRA pixels into a new w x h texture, left readable
ImageRef VulkanBackend::CreatePixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h) {
    ImageRef tex = CreateImage(kBgra, w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (!tex) return nullptr;
    uint32_t row = w * 4;
    Alloc a = Upload(uint64_t(row) * h, 16);
    for (uint32_t y = 0; y < h; y++) std::memcpy(a.cpu + size_t(y) * row, &px[size_t(y) * pitch], row);
    Transition(*tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy r{};
    r.bufferOffset = a.off;
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cl_, a.buffer, tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    Transition(*tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return tex;
}

// CPU pixels of a color surface into its host target, scaled
void VulkanBackend::UploadTarget(Target& t, const Surface& s) {
    g_perf.rtups++;
    TextureDesc d;
    if (!Describe(s.header, d) || Format(d.format).depth) return;
    std::vector<uint8_t> px;
    uint32_t pitch;
    // after a Sync only the pixels the CPU changed go over the picture, which stays at render scale
    bool over = !t.drawn && d.width == t.gw && d.height == t.gh && t.read.size() == size_t(t.gw) * t.gh * 4;
    if (over) {
        LOG_FIRST(4, "vulkan: CPU pixels drawn over target %08X", t.data);
        pitch = t.gw * 4;
        px = LatchCpuChanges(t);
    } else {
        DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)), nullptr, px, pitch);
    }
    ImageRef tex = CreatePixelTexture(px, pitch, d.width, d.height);
    if (!tex) return;
    float uv[4] = {0, 0, 1, 1};
    float mul = 1 / t.range;
    // the CPU's pixels are every eye's
    for (uint32_t layer = 0; layer < (t.res->per_eye ? 2u : 1u); layer++) {
        SetBlitTarget(t.res.get(), t.w, t.h, layer);
        if (!over && !rendering_) att_discard_color_ = true;
        Blit(tex.get(), uv, {.alpha = true, .mul = mul, .rtv = t.fmt, .over = over, .samples = Ms(t)});
    }
    Release(tex);
    t.epoch = DirtyEpoch(t.data);
    t.sig = MemSig(t.data, t.bytes);
}

// samplers by their whole description, made once
VkSampler VulkanBackend::EnsureSampler(const VkSamplerCreateInfo& info,
                                       const VkSamplerCustomBorderColorCreateInfoEXT* border) {
    uint64_t key = Hash(&info.magFilter, offsetof(VkSamplerCreateInfo, unnormalizedCoordinates) -
                                             offsetof(VkSamplerCreateInfo, magFilter));
    if (border) key = Hash(&border->customBorderColor, sizeof(border->customBorderColor), key);
    auto it = samplers_.find(key);
    if (it != samplers_.end()) return it->second;
    VkSamplerCreateInfo ci = info;
    ci.pNext = border;
    VkSampler s = VK_NULL_HANDLE;
    VK_CHECK(vkCreateSampler(dev_, &ci, nullptr, &s));
    samplers_[key] = s;
    return s;
}

// four clamp samplers: linear at slot 0, point at slots 1 to 3
void VulkanBackend::BlitSamplers(VkSampler (&out)[4]) {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = VK_LOD_CLAMP_NONE;
    for (int i = 0; i < 4; i++) {
        VkFilter f = i == 0 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        si.magFilter = si.minFilter = f;
        si.mipmapMode = i == 0 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        out[i] = EnsureSampler(si, nullptr);
    }
}

// the full screen triangle with b's resources; without samplers set the passes take the blit samplers
void VulkanBackend::DrawFullScreen(VkPipeline pso, Bindings& b, bool samplers_set) {
    if (!samplers_set) BlitSamplers(b.samplers);
    BindPipeline(pso);
    PushBindings(b);
    SetTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    EnsureRendering();
    vkCmdDraw(cl_, 3, 1, 0, 0);
}

void VulkanBackend::Blit(Image* src, const float uvrect[4], const BlitOptions& o) {
    VkPipeline pso = EnsureBlitPipeline(o.rtv, o.over, o.samples);
    if (!pso) return;
    Image* lut = o.linear_out ? lut_srgb_.get() : lut_.get();
    Transition(*src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(*lut, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    float c[8] = {uvrect[0], uvrect[1], uvrect[2], uvrect[3],
                  (o.gamma || o.linear_out) ? 1.0f : 0.0f, o.alpha ? 1.0f : 0.0f, float(o.taps), o.mul};
    Bindings b;
    b.cb[0] = b.cb[1] = ConstantBuffer(c, sizeof(c));
    b.views[0] = ViewsOf(*src, o.layer).view;
    b.views[1] = lut->view;
    DrawFullScreen(pso, b);
}

VkShaderModule VulkanBackend::Compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash) {
    // one source can hold several entry points
    uint64_t profile_seed = Hash(profile, std::strlen(profile));
    uint64_t entry_seed = Hash(entry, std::strlen(entry), profile_seed);
    hash = Hash(src.data(), src.size(), entry_seed);
    auto it = blobs_.find(hash);
    if (it != blobs_.end()) return it->second;
    PerfScope perf_compile{g_perf.compile};
    g_perf.shaders++;
    bool vertex = profile[0] == 'v';
    shaderc_shader_kind kind = vertex ? shaderc_vertex_shader : shaderc_fragment_shader;
    shaderc_compile_options_t o = shaderc_compile_options_initialize();
    shaderc_compile_options_set_source_language(o, shaderc_source_language_hlsl);
    shaderc_compile_options_set_target_env(o, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_3);
    shaderc_compile_options_set_optimization_level(o, shaderc_optimization_level_performance);
    // HLSL registers as bindings: b0 b1 at 0, t0 to t3 at 2, s0 to s3 at 6; cbuffers packed as HLSL packs them
    shaderc_compile_options_set_hlsl_io_mapping(o, true);
    shaderc_compile_options_set_hlsl_offsets(o, true);
    shaderc_compile_options_set_auto_map_locations(o, true);
    shaderc_compile_options_set_binding_base_for_stage(o, kind, shaderc_uniform_kind_buffer, kBindingCb);
    shaderc_compile_options_set_binding_base_for_stage(o, kind, shaderc_uniform_kind_texture, kBindingTex);
    shaderc_compile_options_set_binding_base_for_stage(o, kind, shaderc_uniform_kind_sampler, kBindingSampler);
    shaderc_compilation_result_t r =
        shaderc_compile_into_spv(compiler_, src.data(), src.size(), kind, "shader.hlsl", entry, o);
    shaderc_compile_options_release(o);
    VkShaderModule module = VK_NULL_HANDLE;
    if (shaderc_result_get_compilation_status(r) != shaderc_compilation_status_success) {
        LOGE("vulkan: %s compile failed: %s", profile, shaderc_result_get_error_message(r));
        LOGE("%s", src.c_str());
    } else {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = shaderc_result_get_length(r);
        mi.pCode = reinterpret_cast<const uint32_t*>(shaderc_result_get_bytes(r));
        VK_CHECK(vkCreateShaderModule(dev_, &mi, nullptr, &module));
    }
    shaderc_result_release(r);
    blobs_[hash] = module;
    return module;
}

// what every pipeline here shares: dynamic viewport, scissor, blend constants, stencil reference and topology,
// one colour target at most
struct PipelineParts {
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    VkVertexInputBindingDescription bindings[16];
    VkVertexInputAttributeDescription attributes[16];
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState blend_att{};
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkDynamicState dynamic_states[6] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                        VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
                                        VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
                                        VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};

    PipelineParts(VkShaderModule vs, VkShaderModule ps, VkPipelineLayout layout, VkFormat color, VkFormat depth_format,
                  uint32_t samples, bool vertex_strides, const char* vs_entry = "main", const char* ps_entry = "main") {
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[0].pName = vs_entry;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = ps;
        stages[1].pName = ps_entry;
        input.pVertexBindingDescriptions = bindings;
        input.pVertexAttributeDescriptions = attributes;
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
        raster.lineWidth = 1;
        multisample.rasterizationSamples = VkSampleCountFlagBits(std::max(samples, 1u));
        blend_att.colorWriteMask = 0xF;
        blend.attachmentCount = color != VK_FORMAT_UNDEFINED ? 1 : 0;
        blend.pAttachments = &blend_att;
        dynamic.dynamicStateCount = vertex_strides ? 6 : 5;
        dynamic.pDynamicStates = dynamic_states;
        color_format = color;
        rendering.colorAttachmentCount = blend.attachmentCount;
        rendering.pColorAttachmentFormats = &color_format;
        rendering.depthAttachmentFormat = depth_format;
        rendering.stencilAttachmentFormat = HasStencil(depth_format) ? depth_format : VK_FORMAT_UNDEFINED;
        info.pNext = &rendering;
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &input;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = layout;
    }
};

VkPipeline VulkanBackend::CreatePassPipeline(const PassPipe& p) {
    PipelineParts parts(p.vs, p.ps, layout_, p.color, p.depth, p.samples, false, p.vs_entry, p.ps_entry);
    parts.rendering.viewMask = p.views;
    if (p.depth != VK_FORMAT_UNDEFINED) {
        parts.depth.depthTestEnable = VK_TRUE;
        parts.depth.depthWriteEnable = VK_TRUE;
        parts.depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    }
    auto& b = parts.blend_att;
    switch (p.blend) {
        case PassBlend::None:
            break;
        case PassBlend::Over:
            // premultiplied colour, the target keeps its alpha
            b.blendEnable = VK_TRUE;
            b.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            b.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            break;
        case PassBlend::Factor:
            b.blendEnable = VK_TRUE;
            b.srcColorBlendFactor = b.srcAlphaBlendFactor = VK_BLEND_FACTOR_CONSTANT_COLOR;
            b.dstColorBlendFactor = b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
            break;
        case PassBlend::Occlusion:
            // dst = dst * src.a + src; the alpha the game's blends read stays
            b.blendEnable = VK_TRUE;
            b.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            b.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            break;
    }
    VkPipeline pso = VK_NULL_HANDLE;
    g_perf.psos++;
    VkResult r = vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &parts.info, nullptr, &pso);
    if (r != VK_SUCCESS) {
        LOGE("vulkan: pass pipeline %s/%s creation failed (%d)", p.vs_entry, p.ps_entry, int(r));
        return VK_NULL_HANDLE;
    }
    return pso;
}

VkPipeline VulkanBackend::EnsureBlitPipeline(VkFormat rtv, bool over, uint32_t samples) {
    VkPipeline& pso = blit_psos_[uint64_t(rtv) | uint64_t(over) << 32 | uint64_t(samples) << 40];
    if (pso) return pso;
    uint64_t h;
    VkShaderModule vs = Compile(kBlitHlsl, "vs", "vs_5_0", h);
    VkShaderModule ps = Compile(kBlitHlsl, "psmain", "ps_5_0", h);
    if (!vs || !ps) return VK_NULL_HANDLE;
    pso = CreatePassPipeline({.vs = vs, .ps = ps, .vs_entry = "vs", .ps_entry = "psmain", .color = rtv,
                              .samples = samples, .blend = over ? PassBlend::Over : PassBlend::None});
    return pso;
}

// Pass's pipeline for the shader, kept in blit_psos_; null when it can't be made
VkPipeline VulkanBackend::EnsurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, VkFormat rtv,
                                             float blend) {
    uint64_t seed = uint64_t(rtv) << 1 | (blend >= 0 ? 1 : 0);
    uint64_t source_seed = Hash(hlsl, std::strlen(hlsl), seed);
    uint64_t entry_seed = Hash(entry, std::strlen(entry), source_seed);
    VkPipeline& pso = blit_psos_[Hash(vs_entry, std::strlen(vs_entry), entry_seed)];
    if (pso) return pso;
    uint64_t hv;
    uint64_t hp;
    VkShaderModule vs = Compile(hlsl, vs_entry, "vs_5_0", hv);
    VkShaderModule ps = Compile(hlsl, entry, "ps_5_0", hp);
    if (!vs || !ps) return VK_NULL_HANDLE;
    pso = CreatePassPipeline({.vs = vs, .ps = ps, .vs_entry = vs_entry, .ps_entry = entry, .color = rtv,
                              .blend = blend >= 0 ? PassBlend::Factor : PassBlend::None});
    return pso;
}

// layer: the one of each image with a layer per eye that the pass reads and draws
bool VulkanBackend::Pass(const char* hlsl, const char* vs_entry, const char* entry, VkFormat rtv, Image* rh,
                         uint32_t w, uint32_t h, Image* const src[3], const float* p, float blend, uint32_t floats,
                         uint32_t layer, bool discard) {
    VkPipeline pso = EnsurePassPipeline(hlsl, vs_entry, entry, rtv, blend);
    if (!pso) return false;
    Bindings b;
    for (int i = 0; i < 3; i++) {
        if (!src[i]) continue;
        Transition(*src[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        b.views[i] = ViewsOf(*src[i], layer).view;
    }
    b.cb[0] = b.cb[1] = ConstantBuffer(p, floats * sizeof(float));
    SetAttachments(rh, nullptr, layer);
    if (discard && blend < 0 && !rendering_) att_discard_color_ = true;
    SetFullViewport(w, h);
    if (blend >= 0) {
        float f[4] = {blend, blend, blend, blend};
        SetBlendConstants(f);
    }
    DrawFullScreen(pso, b);
    bound_rt_ = bound_ds_ = nullptr;
    return true;
}

// a single sample copy of the target to read: while drawing to it, or of a multisampled one; every layer of it
Image* VulkanBackend::Feedback(Target& t) {
    uint32_t samples = Ms(t);
    // every write takes a multisampled target out of this layout: the last copy still holds
    VkImageLayout read = t.depth ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    if (t.fb && samples > 1 && t.res->layout == read) {
        Transition(*t.fb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return t.fb.get();
    }
    if (!t.fb) {
        constexpr VkImageUsageFlags kCommon = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        t.fb = CreateImage(t.res->format, t.w, t.h,
                           kCommon | (t.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                              : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT),
                           1, 1, 1, false, t.res->per_eye);
        if (!t.fb) return nullptr;
    }
    if (t.depth) {
        for (uint32_t l = 0; l < t.res->layers; l++) {
            if (!DepthPass(t.res.get(), t.fb.get(), t.w, t.h, l)) {
                Release(std::move(t.fb));
                return nullptr;
            }
        }
        Transition(*t.fb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return t.fb.get();
    }
    Transition(*t.res, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    Transition(*t.fb, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    g_perf.feedbacks++;
    VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, t.res->layers};
    if (samples > 1) {
        VkImageResolve r{layer, {0, 0, 0}, layer, {0, 0, 0}, {t.w, t.h, 1}};
        vkCmdResolveImage(cl_, t.res->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.fb->image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    } else {
        VkImageCopy c{layer, {0, 0, 0}, layer, {0, 0, 0}, {t.w, t.h, 1}};
        vkCmdCopyImage(cl_, t.res->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.fb->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    Transition(*t.fb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return t.fb.get();
}

// what a read of the target takes: the target itself, or a multisampled one's single sample copy
Image* VulkanBackend::Flat(Target& t) { return Ms(t) > 1 ? Feedback(t) : t.res.get(); }


// the key's vertex attributes in register order, at locations 0 up as the HLSL input struct numbers them; the
// strides come with the buffers
uint32_t FillInputLayout(const PsoKey& k, PipelineParts& p) {
    uint32_t n = 0;
    uint32_t buffers = 0;
    for (uint32_t r = 0; r < 16; r++) {
        if (!((k.regs >> r) & 1)) continue;
        uint32_t e = k.elements[r];
        uint32_t buffer = (e >> 8) & 0xFF;
        p.attributes[n] = {n, buffer, VertexFormat(e & 0xFF), e >> 16};
        n++;
        buffers |= 1u << buffer;
    }
    uint32_t b = 0;
    for (uint32_t i = 0; i < 16; i++)
        if ((buffers >> i) & 1) p.bindings[b++] = {i, 0, VK_VERTEX_INPUT_RATE_VERTEX};
    p.input.vertexBindingDescriptionCount = b;
    p.input.vertexAttributeDescriptionCount = n;
    return n;
}

VkPrimitiveTopology TopologyClass(uint32_t topo) {
    switch (topo) {
        case 0: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        case 1: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

constexpr uint32_t kFillWireframe = 0x1B01;  // D3DFILL_WIREFRAME
constexpr uint32_t kCullCw = 0x900;          // D3DCULL_CW

void FillDepthStencil(const PsoKey& k, VkPipelineDepthStencilStateCreateInfo& ds) {
    ds.depthTestEnable = k.zen;
    ds.depthWriteEnable = k.zen && k.zwrite;
    ds.depthCompareOp = CompareOp(k.zfunc);
    ds.stencilTestEnable = k.sten;
    VkStencilOpState so{StencilOp(k.sfail), StencilOp(k.spass), StencilOp(k.szfail), CompareOp(k.sfunc), k.smask & 0xFF,
                        k.swmask & 0xFF, 0};
    ds.front = ds.back = so;
}

// the console's state: the D3D12 pipeline description's fields, as Vulkan names them
VkPipeline VulkanBackend::EnsurePipeline(const PsoKey& k, VkShaderModule vs, VkShaderModule ps) {
    if (last_pso_valid_ && std::memcmp(&k, &last_pso_key_, sizeof(k)) == 0) return last_pso_;
    uint64_t h = Hash(&k, sizeof(k));
    auto it = psos_.find(h);
    if (it != psos_.end()) {
        last_pso_key_ = k;
        last_pso_ = it->second;
        last_pso_valid_ = true;
        return it->second;
    }
    VkFormat color = k.has_rt ? VkFormat(k.rtfmt) : VK_FORMAT_UNDEFINED;
    VkFormat depth = k.has_ds ? depth_fmt_ : VK_FORMAT_UNDEFINED;
    PipelineParts p(vs, ps, layout_, color, depth, std::max(k.msaa, 1u), true);
    p.multisample.alphaToCoverageEnable = k.a2c ? VK_TRUE : VK_FALSE;
    p.rendering.viewMask = k.views;
    FillInputLayout(k, p);
    p.assembly.topology = TopologyClass(k.topo);
    auto& b = p.blend_att;
    b.blendEnable = k.blend;
    b.srcColorBlendFactor = Blend(k.src, false);
    b.dstColorBlendFactor = Blend(k.dst, false);
    b.colorBlendOp = BlendOp(k.op);
    b.srcAlphaBlendFactor = Blend(k.src, true);
    b.dstAlphaBlendFactor = Blend(k.dst, true);
    b.alphaBlendOp = BlendOp(k.op);
    b.colorWriteMask = k.wmask;
    p.raster.polygonMode = k.fill == kFillWireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    p.raster.cullMode = k.cull ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    p.raster.frontFace = k.ccw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    p.raster.depthBiasEnable = k.zbias != 0 || k.zslope != 0;
    p.raster.depthBiasConstantFactor = float(k.zbias);
    p.raster.depthBiasSlopeFactor = k.zslope;
    // no clipping at the near and far planes, depth clamped to the viewport's range: D3D's DepthClipEnable off
    p.raster.depthClampEnable = k.unclipped;
    FillDepthStencil(k, p.depth);
    VkPipeline pso = VK_NULL_HANDLE;
    g_perf.psos++;
    if (VkResult r = vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &p.info, nullptr, &pso); r != VK_SUCCESS) {
        LOGE("vulkan: pipeline creation failed (%d): colour %d depth %d, %u samples, views %x, %u attributes, "
             "topology %d, fill %u, clamp %u", int(r), int(color), int(depth), std::max(k.msaa, 1u), unsigned(k.views),
             p.input.vertexAttributeDescriptionCount, int(p.assembly.topology), unsigned(k.fill), unsigned(k.unclipped));
    }
    psos_[h] = pso;
    last_pso_key_ = k;
    last_pso_ = pso;
    last_pso_valid_ = true;
    return pso;
}

TexKind TextureKind(const TextureDesc& d) {
    if (d.cube) return kTexCube;
    if (d.depth > 1) return kTex3D;
    return kTex2D;
}

constexpr float kUpscaledMin = 1.01f;  // host texels per console texel past rounding: the target is upscaled

Image* VulkanBackend::BindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box,
                                        DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    if (&t == draw_ds_) return nullptr;
    bool feedback = &t == draw_rt_;
    stages.rt[stage] = true;
    info.flags |= kTexTarget;
    if (t.res->per_eye) info.flags |= kTexLayers;
    if (!t.depth && LatchCpuWrite(t)) {
        Surface su;
        su.header = s.textures[size_t(stage)];
        UploadTarget(t, su);
    }
    info.kind = kTex2D;
    // a pass shrinking it averages each tap over a console texel, else upscaled taps skip texels and ghost
    Target* rt = FindTarget(s.rt, false);
    float k = std::max(ScaleX(t), ScaleY(t)) / stages.k[stage];
    // a blur between the small targets reads texel for texel, whatever their sizes
    bool blur = rt && t.gw < guest_w_ && rt->gw < guest_w_;
    if (!t.depth && box && k > kUpscaledMin && rt && rt != &t && (blur || t.gw > rt->gw || t.gh > rt->gh)) {
        stages.wide[stage] = k;
        stages.blur[stage] = blur;
        info.flags |= kTexWide;
    }
    // the console reads the pixels it is about to overwrite: give the draw a copy
    if (feedback) return Feedback(t);
    if (t.depth) info.shadow = ShadowDepthKind(d.format);
    info.kind = kTex2D;
    Image* r = Flat(t);
    if (r) Transition(*r, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return r;
}

bool SameTexture(const Tex& tx, const TextureDesc& d) {
    return tx.res && tx.d.format == d.format && tx.d.width == d.width && tx.d.height == d.height &&
           tx.d.depth == d.depth && tx.d.levels == d.levels && tx.d.cube == d.cube && tx.d.pitch == d.pitch;
}

// false when the texture could not be made, its entry dropped
bool VulkanBackend::CreateTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key) {
    g_perf.newtex++;
    Release(std::move(tx.res));
    tx = Tex{};
    tx.d = d;
    tx.fmt = HostFormat(fi.host, fi.depth);
    bool bc = fi.compressed;
    uint32_t w = d.width;
    uint32_t h = d.height;
    tx.levels = d.levels;
    if (bc && ((w & 3) || (h & 3))) {
        w = (w + 3) & ~3u;
        h = (h + 3) & ~3u;
        tx.levels = 1;
    }
    tx.res = CreateImage(tx.fmt, w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         1, tx.levels, d.cube ? 1 : d.depth, d.cube);
    if (!tx.res) {
        std::fill(std::begin(last_guest_tex_), std::end(last_guest_tex_), nullptr);
        textures_.erase(key);
        return false;
    }
    return true;
}

// one level of one face from the decoded rows, missing rows zero
void VulkanBackend::UploadTextureLevel(Tex& tx, const TextureDesc& d, uint32_t f, uint32_t l,
                                       const std::vector<uint8_t>& px, uint32_t pitch) {
    const Image& img = *tx.res;
    uint32_t w = std::max(img.w >> l, 1u);
    uint32_t h = std::max(img.h >> l, 1u);
    uint32_t slices = d.cube ? 1 : std::max(img.depth >> l, 1u);
    uint32_t block = BlockBytes(tx.fmt);
    uint32_t rows = block ? (h + 3) / 4 : h;
    uint64_t row_size = block ? uint64_t((w + 3) / 4) * block : uint64_t(w) * TexelBytes(tx.fmt);
    Alloc a = Upload(row_size * rows * slices, 16);
    size_t src_rows = pitch ? px.size() / pitch / std::max(slices, 1u) : 0;
    for (uint32_t z = 0; z < slices; z++) {
        for (uint32_t y = 0; y < rows; y++) {
            uint8_t* dst = a.cpu + (size_t(z) * rows + y) * row_size;
            if (y < src_rows) {
                std::memcpy(dst, &px[(size_t(z) * src_rows + y) * pitch], std::min<size_t>(pitch, row_size));
            } else {
                std::memset(dst, 0, size_t(row_size));
            }
        }
    }
    VkBufferImageCopy r{};
    r.bufferOffset = a.off;
    r.imageSubresource = {img.aspect, l, f, 1};
    r.imageExtent = {w, h, slices};
    vkCmdCopyBufferToImage(cl_, a.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
}

void VulkanBackend::UploadTexture(Tex& tx, const TextureDesc& d, const uint8_t* p, const uint32_t* colours) {
    Transition(*tx.res, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    uint32_t faces = d.cube ? 6 : 1;
    std::vector<uint8_t> px;
    for (uint32_t f = 0; f < faces; f++) {
        for (uint32_t l = 0; l < tx.levels; l++) {
            uint32_t pitch;
            DecodeLevel(d, l, f, p, colours, px, pitch);
            UploadTextureLevel(tx, d, f, l, px, pitch);
        }
    }
    Transition(*tx.res, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

// a P8 texture is decoded with the stage's palette: 256 colours, fewer by the size code in the top two bits. Its
// colours are read and hashed once a frame, as the texture's bytes are checked, and again after a lock on them.
const StagePalette& VulkanBackend::ReadStagePalette(const State& s, int stage, const TextureDesc& d) {
    constexpr uint32_t kFmtP8 = 0x0B;          // D3DFMT_P8
    constexpr uint32_t kPaletteCommon = 0;     // D3DPalette: Common, its top two bits the size code
    constexpr uint32_t kPaletteData = 4;       // D3DPalette: Data, physical address of the colours
    constexpr uint32_t kPaletteSizeShift = 30;
    static const StagePalette kNone;
    if (d.format != kFmtP8 || !s.palettes[size_t(stage)]) return kNone;
    uint32_t header = s.palettes[size_t(stage)];
    uint32_t va = mem::VirtualFromPhysical(kernel::R32(header + kPaletteData));
    uint32_t size_code = kernel::R32(header + kPaletteCommon) >> kPaletteSizeShift;
    FramePalette& f = palettes_[uint64_t(size_code) << 32 | va];
    uint64_t epoch = DirtyEpoch(va);
    if (f.frame != presents_ + 1 || f.epoch != epoch) {
        f.frame = presents_ + 1;
        f.epoch = epoch;
        StagePalette& palette = f.palette;
        palette = {};
        palette.va = va;
        size_t bytes = (std::size(palette.colours) >> size_code) * sizeof(uint32_t);
        std::memcpy(palette.colours, kernel::HostPtr(va), bytes);
        palette.hash = Hash(palette.colours, sizeof(palette.colours));
    }
    return f.palette;
}

// a texture in guest memory: made again when its layout changed, uploaded again when its bytes did
Image* VulkanBackend::BindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi,
                                       DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    const StagePalette& palette = ReadStagePalette(s, stage, d);
    const uint64_t key = uint64_t(palette.va) << 32 | d.data;
    Tex* txp = (last_guest_tex_[stage] && last_guest_tex_key_[stage] == key) ? last_guest_tex_[stage] : &textures_[key];
    Tex& tx = *txp;
    bool same = SameTexture(tx, d);
    if (!same && !CreateTexture(tx, d, fi, key)) return nullptr;
    last_guest_tex_key_[stage] = key;
    last_guest_tex_[stage] = txp;
    // cheap change check once per frame: lock epochs plus a sample of the bytes
    if (tx.frame != presents_ + 1 || !same || tx.palette != palette.hash) {
        tx.frame = presents_ + 1;
        tx.palette = palette.hash;
        uint32_t total = TotalSize(d);
        const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
        auto perf_t = PerfNow();
        uint64_t sig = MemSig(d.data, total) ^ DirtyEpoch(d.data) ^ palette.hash;
        g_perf.sig += PerfMs(perf_t);
        if (sig != tx.sig || !same) {
            PerfScope perf_up{g_perf.texup};
            g_perf.texups++;
            g_perf.texup_bytes += total;
            tx.sig = sig;
            UploadTexture(tx, d, p, palette.va ? palette.colours : nullptr);
        }
    }
    stages.levels[stage] = tx.levels;
    if (fi.depth) info.shadow = ShadowDepthKind(d.format);
    Transition(*tx.res, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return tx.res.get();
}

Image* VulkanBackend::BindTexture(const State& s, int stage, DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    info = {};
    stages.rt[stage] = false;
    stages.k[stage] = 1;
    stages.wide[stage] = 0;
    stages.width[stage] = 0;
    stages.height[stage] = 0;
    stages.levels[stage] = 1;
    TextureDesc d;
    if (!s.textures[size_t(stage)] || !Describe(s.textures[size_t(stage)], d)) return nullptr;
    stages.width[stage] = d.width;
    stages.height[stage] = d.height;
    const FormatInfo& fi = Format(d.format);
    info.kind = TextureKind(d);
    info.rect = d.linear;

    // rendered by the GPU: sample the target itself; DXT data loaded over a target's memory is not it
    if (!d.cube && d.depth == 1 && !fi.compressed) {
        auto tit = targets_.find(TargetMapKey(d.data, fi.depth));
        if (tit != targets_.end()) {
            return BindTargetTexture(s, stage, d, tit->second, true, stages);
        }
    }
    return BindGuestTexture(s, stage, d, fi, stages);
}

// D3DTEXF: 1 point, 2 linear, 3 anisotropic
constexpr uint32_t kTexfLinear = 2;
constexpr uint32_t kTexfAnisotropic = 3;

// the stage's sampler as D3D12's StageSampler describes it
void VulkanBackend::StageSamplers(const State& s, const DrawTextures& stages, bool clamp, VkSampler (&out)[4]) {
    uint32_t aniso = app::Get().aniso;
    for (int i = 0; i < 4; i++) {
        if (!stages.res[i]) {
            out[i] = dummy_sampler_;
            continue;
        }
        const auto& t = s.tss[size_t(i)];
        uint32_t mag = t[kTssMagFilter];
        uint32_t min = t[kTssMinFilter];
        uint32_t mip = t[kTssMipFilter];
        uint32_t u = t[kTssAddressU];
        uint32_t v = t[kTssAddressV];
        uint32_t w = t[kTssAddressW];
        bool mipped = mip && stages.levels[i] > 1;
        bool shadow = stages.info[i].shadow != 0;
        uint32_t u_eff = clamp && u == kTaddressWrap ? kTaddressClamp : u;
        uint32_t v_eff = clamp && v == kTaddressWrap ? kTaddressClamp : v;
        bool bordered = u_eff == 4 || v_eff == 4 || w == 4;
        StageSamplerKey sk{mag,
                           min,
                           mip,
                           t[kTssMaxAnisotropy],
                           u_eff,
                           v_eff,
                           w,
                           t[kTssMipLodBias],
                           t[kTssMaxMipLevel],
                           bordered ? t[kTssBorderColor] : 0u,
                           (mipped ? 1u : 0u) | (shadow ? 2u : 0u) | ((aniso & 0x1Fu) << 2) |
                               ((shadow ? (s.rs[kRsShadowFunc] & 0xFFu) : 0u) << 8)};
        if (last_sampler_[i] != VK_NULL_HANDLE && sk == last_sampler_key_[i]) {
            out[i] = last_sampler_[i];
            continue;
        }
        VkSamplerCreateInfo sd{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        auto lin = [](uint32_t f) { return f >= kTexfLinear; };
        sd.minFilter = lin(min) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sd.magFilter = lin(mag) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sd.mipmapMode = mip == kTexfLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        bool anisotropic = min == kTexfAnisotropic || mag == kTexfAnisotropic;
        uint32_t an = anisotropic ? std::max<uint32_t>(t[kTssMaxAnisotropy], 1) : 1;
        // forced only where the title filters across mip levels and the texture has them
        if (aniso && lin(min) && mipped && !shadow) an = aniso;
        if (an > 1 && max_aniso_ > 1) {
            // D3D12's anisotropic filter is linear all the way
            sd.minFilter = sd.magFilter = VK_FILTER_LINEAR;
            sd.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            sd.anisotropyEnable = VK_TRUE;
            sd.maxAnisotropy = std::min(float(std::min<uint32_t>(an, 16)), max_aniso_);
        }
        // clamp: the draw's coordinates all lie in 0..1 (UnitTexcoords), so wrap is read as clamp
        sd.addressModeU = Address(u_eff);
        sd.addressModeV = Address(v_eff);
        sd.addressModeW = Address(w);
        sd.mipLodBias = Bits(t[kTssMipLodBias]);
        sd.minLod = float(t[kTssMaxMipLevel]);
        sd.maxLod = mip ? VK_LOD_CLAMP_NONE : sd.minLod;
        if (shadow) {
            // the console tests texel OP r, Vulkan tests r OP texel
            static const uint8_t swap[8] = {0, 4, 2, 6, 1, 5, 3, 7};
            sd.minFilter = sd.magFilter = lin(min) || lin(mag) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
            sd.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sd.compareEnable = VK_TRUE;
            sd.compareOp = VkCompareOp(swap[Cmp(s.rs[kRsShadowFunc]) - 1]);
            sd.anisotropyEnable = VK_FALSE;
            sd.maxAnisotropy = 1;
        }
        VkSampler sampler = VK_NULL_HANDLE;
        if (bordered) {
            VkSamplerCustomBorderColorCreateInfoEXT border{VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
            float rgba[4];
            Color(t[kTssBorderColor], rgba);
            if (custom_border_) {
                sd.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
                std::memcpy(border.customBorderColor.float32, rgba, sizeof(rgba));
                sampler = EnsureSampler(sd, &border);
            } else {
                // without custom border colours the nearest of the three Vulkan has
                bool white = rgba[0] + rgba[1] + rgba[2] > 1.5f;
                sd.borderColor = rgba[3] < 0.5f ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK
                                 : white        ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                                : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
                sampler = EnsureSampler(sd, nullptr);
            }
        } else {
            sd.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
            sampler = EnsureSampler(sd, nullptr);
        }
        last_sampler_key_[i] = sk;
        last_sampler_[i] = sampler;
        out[i] = sampler;
    }
}

uint32_t SimpleState(const State& s, uint32_t method) {
    return s.simple[method >> 2];
}

constexpr uint32_t kQuadVertices = 6;  // a quad drawn as two triangles

DrawShaders ClassifyShaders(const State& s, const Assembled& a) {
    DrawShaders sh;
    // a shader made from a declaration alone (no program) is the fixed function pipeline on those inputs
    sh.prog = (s.vs_handle & 1) && s.vs && !s.vs->program.empty();
    sh.fixed_transform = !sh.prog && !a.pretransformed;
    if (!sh.prog) sh.fk = MakeFixedKey(s);
    return sh;
}

// the program's hash is cached in the guest shader object
void EnsureProgramHash(const State& s) {
    if (!s.vs->hash) s.vs->hash = Hash(s.vs->program.data(), s.vs->program.size() * 4) | 1;
}

// vertex shader cache key salts
constexpr uint64_t kDeclarationSalt = 0x10000;    // fixed function seed, above the 16 bit register mask
constexpr uint64_t kPretransformedSalt = 0x5A5A;  // screen space fixed function vertices, apart from untransformed

uint64_t VertexKey(const State& s, const Assembled& a, const DrawShaders& sh) {
    uint64_t seed = sh.prog ? s.vs->hash ^ a.regs : Hash(&s.vs_handle, 4, a.regs | kDeclarationSalt);
    uint64_t vkey = Hash(&a.decode, 8, seed);
    if (!sh.prog && a.pretransformed) vkey ^= kPretransformedSalt;
    if (!sh.prog) vkey = Hash(&sh.fk, sizeof(sh.fk), vkey);
    return vkey;
}

// views: VR, where the correction is the view's: vr_clip for the first view a draw renders, vr_clip2 for the second
std::string VertexHlsl(const State& s, const Assembled& a, const DrawShaders& sh, bool views) {
    std::string source = sh.prog ? VertexProgram(*s.vs, a.regs, a.decode)
                                 : FixedVertexHlsl(a.regs, a.pretransformed, a.decode, sh.fk);
    size_t end = source.rfind("return o;");
    if (end == std::string::npos) return source;
    if (!views) {
        source.insert(end, "o.pos = mul(o.pos, vr_clip);\n    ");
        return source;
    }
    // the view's position chosen, not its matrix: a select of matrices (SPIR-V 1.4's OpSelect on composites) fails to
    // compile on the Quest's Adreno
    source.insert(end, "o.pos = vr_view_id ? mul(o.pos, vr_clip2) : mul(o.pos, vr_clip);\n    ");
    size_t head = source.find("VOut main(");
    size_t close = head == std::string::npos ? head : source.find(')', head);
    if (close != std::string::npos) source.insert(close, ", uint vr_view_id : SV_ViewID");
    return source;
}

// sets sh.vh and sh.vs_code, compiling the shader on a cache miss
void VulkanBackend::EnsureVertexShader(const State& s, const Assembled& a, DrawShaders& sh) {
    if (last_vs_code_ && sh.vkey == last_vkey_) {
        sh.vh = last_vh_;
        sh.vs_code = last_vs_code_;
        return;
    }
    auto vit = shader_src_.find(sh.vkey);
    if (vit != shader_src_.end()) {
        sh.vh = vit->second;
        sh.vs_code = blobs_[sh.vh];
    } else {
        sh.vs_code = Compile(VertexHlsl(s, a, sh, eye_layers_), "main", "vs_5_0", sh.vh);
        shader_src_[sh.vkey] = sh.vh;
    }
    last_vkey_ = sh.vkey;
    last_vh_ = sh.vh;
    last_vs_code_ = sh.vs_code;
}

// textures may have recorded copies that unbound the targets or moved them out of their attachment layouts
bool VulkanBackend::BindStageTexturesAndTargets(const State& s, DrawTextures& stages) {
    auto perf_t = PerfNow();
    draw_rt_ = bound_rt_;
    draw_ds_ = bound_ds_;
    for (int i = 0; i < 4; i++) stages.res[i] = BindTexture(s, i, stages);
    g_perf.bind += PerfMs(perf_t);
    if (bound_rt_ != draw_rt_ || bound_ds_ != draw_ds_) return BindTargets(s);
    SetAttachments(bound_rt_ ? bound_rt_->res.get() : nullptr, bound_ds_ ? bound_ds_->res.get() : nullptr, EyeLayer());
    return true;
}

constexpr uint64_t kPixelKeySalt = 0x9E3779B97F4A7C15ull;
constexpr uint64_t kNearDepthSalt = 0xC2B2AE3D27D4EB4Full;

// c-38, the viewport scale; its w the plane d3d8.cpp NearDepth set, 0 without
constexpr uint32_t kViewportScaleRow = 58;

bool NearDepth(const State& s) { return s.vsc[kViewportScaleRow][3] > 0; }

// The pixel shader writes the depth. Past the near plane it is the rasterizer's, squeezed behind a small front share
// of the range; nearer, the parts the plane would clip fill that share linearly in view depth (pos.w, which a
// Vulkan fragment position holds as its reciprocal), in order
std::string NearDepthHlsl(std::string src) {
    const std::string head = "float4 main(VOut i, bool front : SV_IsFrontFace";
    const std::string depth =
        "    const float front_share = 1.0 / 4096;\n"
        "    float plane = c[" + std::to_string(kViewportScaleRow) + "].w;\n"
        "    float past = front_share + (1 - front_share) * i.pos.z;\n"
        "    float view_w = 1.0 / i.pos.w;\n"
        "    depth = view_w < plane ? front_share * view_w / plane : past;\n";
    size_t at = src.find(head);
    if (at == std::string::npos) return src;
    src.insert(at + head.size(), ", out float depth : SV_Depth");
    size_t body = src.find("{\n", at);
    if (body != std::string::npos) src.insert(body + 2, depth);
    return src;
}

// sets sh.ph and sh.ps_code, compiling the shader on a cache miss
void VulkanBackend::EnsurePixelShader(const PixelKey& pk, DrawShaders& sh) {
    if (last_ps_code_ && sh.pkey == last_pkey_) {
        sh.ph = last_ph_;
        sh.ps_code = last_ps_code_;
        return;
    }
    // pixel shaders share the map with vertex shaders, the salt keeps their keys apart
    auto pit = shader_src_.find(sh.pkey ^ kPixelKeySalt);
    if (pit != shader_src_.end()) {
        sh.ph = pit->second;
        sh.ps_code = blobs_[sh.ph];
    } else {
        std::string src = PixelHlsl(pk);
        if (sh.near_depth) src = NearDepthHlsl(std::move(src));
        sh.ps_code = Compile(src, "main", "ps_5_0", sh.ph);
        shader_src_[sh.pkey ^ kPixelKeySalt] = sh.ph;
    }
    last_pkey_ = sh.pkey;
    last_ph_ = sh.ph;
    last_ps_code_ = sh.ps_code;
}

void KeyBlend(const State& s, PsoKey& k) {
    k.blend = SimpleState(s, kMBlendEnable) != 0;
    if (k.blend) {
        k.src = SimpleState(s, kMSrcBlend);
        k.dst = SimpleState(s, kMDestBlend);
        k.op = SimpleState(s, kMBlendOp);
    }
    uint32_t cw = SimpleState(s, kMColorWriteEnable);
    // console ARGB bytes to D3D12 RGBA bits
    k.wmask = ((cw >> 16) & 1) | ((cw >> 8) & 1) << 1 | (cw & 1) << 2 | ((cw >> 24) & 1) << 3;
}

constexpr float kDepth24Max = 16777215.0f;  // 2^24 minus 1: a 24 bit depth buffer's units per 1.0

// stencil bit 7 marks a blended or alpha tested surface for the occlusion pass; the game never tests stencil
constexpr uint32_t kAoStencilBit = 0x80;
constexpr uint32_t kStencilAlways = 0x207;    // D3DCMP_ALWAYS
constexpr uint32_t kStencilKeep = 0x1E00;     // D3DSTENCILOP_KEEP
constexpr uint32_t kStencilReplace = 0x1E01;  // D3DSTENCILOP_REPLACE
constexpr uint32_t kAlphaKillEnable = 4;      // D3DTALPHAKILL_ENABLE

bool VulkanBackend::MarksOcclusion(const PsoKey& k) const {
    if (ao_frame_ == 0 || ao_frame_ != presents_ || k.sten || !k.zen || !k.zwrite) return false;
    return bound_ds_ && bound_ds_->gw == guest_w_ && bound_ds_->gh == guest_h_;
}

void KeyOcclusionMark(PsoKey& k) {
    k.ao_mark = 1;
    k.sten = 1;
    k.sfunc = kStencilAlways;
    k.swmask = kAoStencilBit;
    k.sfail = kStencilKeep;
    k.szfail = kStencilKeep;
    k.spass = kStencilReplace;
}

bool Translucent(const State& s, const PsoKey& k) {
    if (k.blend || SimpleState(s, kMAlphaTestEnable)) return true;
    for (int i = 0; i < 4; i++) {
        if (s.textures[i] && s.tss[size_t(i)][kTssAlphaKill] == kAlphaKillEnable) return true;
    }
    return false;
}

void VulkanBackend::KeyDepthStencil(const State& s, const Assembled& a, PsoKey& k) {
    k.zen = s.rs[kRsZEnable] != 0;
    if (k.zen) {
        k.zwrite = SimpleState(s, kMZWriteEnable) != 0;
        k.zfunc = SimpleState(s, kMZFunc);
    }
    k.sten = s.rs[kRsStencilEnable] != 0;
    if (k.sten) {
        k.sfunc = SimpleState(s, kMStencilFunc);
        k.smask = SimpleState(s, kMStencilMask) & 0xFF;
        k.swmask = SimpleState(s, kMStencilWriteMask) & 0xFF;
        k.sfail = s.rs[kRsStencilFail];
        k.szfail = SimpleState(s, kMStencilZFail);
        k.spass = SimpleState(s, kMStencilPass);
    }
    if (MarksOcclusion(k)) KeyOcclusionMark(k);
    // polygon offset: bias in depth buffer units, the target is always 24 bit; the slope is per console pixel,
    // and an upscaled target's pixels are smaller
    if (a.topology == Topology::Triangles && SimpleState(s, kMSolidOffsetEnable)) {
        k.zbias = int32_t(std::lround(Bits(SimpleState(s, kMDepthOffset)) * kDepth24Max / s.zscale));
        float scale = bound_ds_ ? std::max(ScaleX(*bound_ds_), ScaleY(*bound_ds_)) : 1.0f;
        k.zslope = Bits(SimpleState(s, kMSlopeScale)) * scale;
    }
}

void KeyRasterizer(const State& s, const Assembled& a, PsoKey& k) {
    uint32_t cull = s.rs[kRsCullMode];
    k.cull = cull != 0 && a.topology == Topology::Triangles;
    k.ccw = cull == kCullCw;  // culling clockwise leaves counter clockwise as the front
    k.fill = s.rs[kRsFillMode];
    k.unclipped = NearDepth(s);
}

void VulkanBackend::BuildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, bool a2c, PsoKey& k) {
    std::memset(&k, 0, sizeof(k));
    k.vs = vh;
    k.ps = ph;
    k.regs = a.regs;
    for (int r = 0; r < 16; r++) {
        if ((a.regs >> r) & 1) {
            const VertexElement& e = a.elements[size_t(r)];
            k.elements[r] = e.format | uint32_t(e.buffer) << 8 | uint32_t(e.offset) << 16;
        }
    }
    k.topo = uint32_t(a.topology);
    k.has_rt = bound_rt_ != nullptr;
    k.has_ds = bound_ds_ != nullptr;
    k.rtfmt = bound_rt_ ? bound_rt_->fmt : 0;
    uint32_t samples = Ms(bound_rt_ ? *bound_rt_ : *bound_ds_);
    k.msaa = samples > 1 ? samples : 0;
    k.a2c = a2c ? 1u : 0u;
    k.views = Multiview(bound_rt_ ? bound_rt_->res.get() : nullptr, bound_ds_ ? bound_ds_->res.get() : nullptr,
                        EyeLayer());
    KeyBlend(s, k);
    if (k.has_ds) KeyDepthStencil(s, a, k);
    KeyRasterizer(s, a, k);
    if (mirrored_) k.ccw = !k.ccw;  // a reflection turns the winding over
}


// alpha test off: compare always, in Cmp() minus 1 terms like the enabled test
constexpr float kAlphaTestAlways = 7;

void FillFogConstants(const State& s, DrawConstants& c) {
    if (!s.rs[kRsFogEnable]) {
        std::memset(c.fog, 0, sizeof(c.fog));
        return;
    }
    c.fog[0] = Bits(s.rs[kRsFogStart]);
    c.fog[1] = Bits(s.rs[kRsFogEnd]);
    c.fog[2] = Bits(s.rs[kRsFogDensity]);
    c.fog[3] = float(s.rs[kRsFogTableMode]);
}

void FillSurfaceConstants(const State& s, GuestExtent size, DrawConstants& c) {
    c.surf[0] = float(size.w);
    c.surf[1] = float(size.h);
    c.surf[2] = 1.0f / s.zscale;
    c.surf[3] = 0;
    Color(s.rs[kRsFogColor], c.fog_color);
    c.misc[0] = float(SimpleState(s, kMAlphaRef) & 0xFF);
    c.misc[1] = SimpleState(s, kMAlphaTestEnable) ? float(Cmp(SimpleState(s, kMAlphaFunc)) - 1) : kAlphaTestAlways;
    c.misc[2] = float(Cmp(s.rs[kRsShadowFunc]) - 1);
    c.misc[3] = s.rs[kRsSpecularEnable] ? 1.0f : 0.0f;
}

void FillCombinerConstants(const State& s, DrawConstants& c) {
    for (int i = 0; i < 8; i++) {
        Color(SimpleState(s, kMPsConstant0 + i * 4), c.pc[i * 2]);
        Color(SimpleState(s, kMPsConstant1 + i * 4), c.pc[i * 2 + 1]);
    }
    Color(SimpleState(s, kMPsFinalConstant0), c.pc[16]);
    Color(SimpleState(s, kMPsFinalConstant1), c.pc[17]);
    Color(s.rs[kRsTextureFactor], c.tfactor);
}

constexpr float kGlowBoxTexels = 3.0f;  // console texels across the box each wide tap averages
constexpr float kBlurTapTexels = 7.0f / 6;  // console texels between a blur's taps

void VulkanBackend::FillTexelConstants(int i, const DrawTextures& stages, DrawConstants& c) {
    c.texsize[i][0] = float(stages.width[i]);
    c.texsize[i][1] = float(stages.height[i]);
    c.texsize[i][2] = 0;
    c.texsize[i][3] = 0;
    if (!stages.rt[i] || stages.wide[i] <= 0) {
        c.spread[i][0] = c.spread[i][1] = c.spread[i][2] = c.spread[i][3] = 0;
        return;
    }
    float k = stages.k[i];
    // a 3 console texel box per tap keeps the console chain's glow width and brightness; a blur's taps
    // are 7/6 texel apart, so each covers that much, a sample per host texel
    bool blur = stages.blur[i];
    float fw = blur ? kBlurTapTexels : kGlowBoxTexels;
    float per_texel = blur ? 1.0f : 0.5f;
    float n = std::ceil(fw * stages.wide[i] * per_texel);
    c.spread[i][0] = fw / (n * float(stages.width[i]) * k);
    c.spread[i][1] = fw / (n * float(stages.height[i]) * k);
    c.spread[i][2] = n;
    c.spread[i][3] = 0;
}

void VulkanBackend::FillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages,
                                        DrawConstants& c) {
    for (int i = 0; i < 4; i++) {
        if (stages.width[i]) {
            FillTexelConstants(i, stages, c);
        } else {
            c.texsize[i][0] = c.texsize[i][1] = c.texsize[i][2] = c.texsize[i][3] = 0;
            c.spread[i][0] = c.spread[i][1] = c.spread[i][2] = c.spread[i][3] = 0;
        }
        if (stages.rt[i]) {
            auto shift = RenderTargetShift(s, sh);
            c.rtshift[i] = shift[0];
            c.rtshifty[i] = shift[1];
        } else {
            c.rtshift[i] = 0;
            c.rtshifty[i] = 0;
        }
        const auto& t = s.tss[size_t(i)];
        c.bump[i][0] = Bits(t[kTssBumpEnvMat00]);
        c.bump[i][1] = Bits(t[kTssBumpEnvMat01]);
        c.bump[i][2] = Bits(t[kTssBumpEnvMat10]);
        c.bump[i][3] = Bits(t[kTssBumpEnvMat11]);
        c.bumpl[i][0] = Bits(t[kTssBumpEnvLScale]);
        c.bumpl[i][1] = Bits(t[kTssBumpEnvLOffset]);
        c.bumpl[i][2] = 0;
        c.bumpl[i][3] = 0;
    }
}

void MatMul(const float* x, const float* y, float* o) {
    for (int r = 0; r < 4; r++) {
        for (int col = 0; col < 4; col++) {
            o[r * 4 + col] = x[r * 4] * y[col] + x[r * 4 + 1] * y[4 + col] + x[r * 4 + 2] * y[8 + col] +
                             x[r * 4 + 3] * y[12 + col];
        }
    }
}

// HLSL mul(row vector, matrix) with column major packing wants the transpose
void Transpose(const float* m, float* o) {
    for (int r = 0; r < 4; r++) {
        for (int col = 0; col < 4; col++) o[col * 4 + r] = m[r * 4 + col];
    }
}

void InverseTranspose3x3(const float* wv, float* n) {
    float det = wv[0] * (wv[5] * wv[10] - wv[6] * wv[9]) - wv[1] * (wv[4] * wv[10] - wv[6] * wv[8]) +
                wv[2] * (wv[4] * wv[9] - wv[5] * wv[8]);
    float id = det != 0 ? 1.0f / det : 0.0f;
    for (int r = 0; r < 3; r++) {
        for (int col = 0; col < 3; col++) {
            int r1 = (r + 1) % 3;
            int r2 = (r + 2) % 3;
            int c1 = (col + 1) % 3;
            int c2 = (col + 2) % 3;
            n[r * 4 + col] = (wv[r1 * 4 + c1] * wv[r2 * 4 + c2] - wv[r1 * 4 + c2] * wv[r2 * 4 + c1]) * id;
        }
    }
}

// D3DTRANSFORMSTATETYPE indices into s.transforms
constexpr size_t kTsView = 2;
constexpr size_t kTsProjection = 3;
constexpr size_t kTsTexture0 = 16;
constexpr size_t kTsWorld = 256;

void FillTransformConstants(const State& s, GuestExtent size, DrawConstants& c) {
    uint32_t gw = size.w;
    uint32_t gh = size.h;
    // world, view, projection, then the viewport inside the target
    float wv[16];
    float wvp[16];
    MatMul(s.transforms[kTsWorld].data(), s.transforms[kTsView].data(), wv);
    MatMul(wv, s.transforms[kTsProjection].data(), wvp);
    const auto& v = s.viewport;
    float sx = float(v.w) / gw;
    float sy = float(v.h) / gh;
    float ox = (2.0f * v.x + v.w) / gw - 1;
    float oy = 1 - (2.0f * v.y + v.h) / gh;
    float vpm[16] = {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, v.max_z - v.min_z, 0, ox, oy, v.min_z, 1};
    float full[16];
    // Tracked geometry already uses the full eye projection, independent of the title's current HUD viewport.
    if(s.vr_space==3) std::memcpy(full,wvp,sizeof(full));
    else MatMul(wvp, vpm, full);
    Transpose(full, c.wvp);
    Transpose(wv, c.wv);
    // normals take the inverse transpose of the upper 3x3
    float n[16] = {};
    InverseTranspose3x3(wv, n);
    Transpose(n, c.wvn);
    for (int t = 0; t < 4; t++) Transpose(s.transforms[kTsTexture0 + size_t(t)].data(), c.tm[t]);
}

// D3DLIGHT8 as floats: Type, Diffuse[4], Specular[4], Ambient[4], Position[3], Direction[3], Range, Falloff,
// Attenuation0 to 2, Theta, Phi
constexpr int kLightFloats = 26;
constexpr int kLightDiffuse = 1;
constexpr int kLightSpecular = 5;
constexpr int kLightAmbient = 9;
constexpr int kLightPosition = 13;
constexpr int kLightDirection = 16;
constexpr int kLightRange = 19;
constexpr int kLightFalloff = 20;
constexpr int kLightAttenuation0 = 21;
constexpr int kLightAttenuation1 = 22;
constexpr int kLightAttenuation2 = 23;
constexpr int kLightTheta = 24;
constexpr int kLightPhi = 25;

void LightToView(const std::array<uint32_t, kLightFloats>& l, const float* vm, float (&o)[7][4]) {
    float f[kLightFloats];
    std::memcpy(f, l.data(), sizeof(f));
    for (int j = 0; j < 4; j++) {
        o[0][j] = f[kLightDiffuse + j];
        o[1][j] = f[kLightSpecular + j];
        o[2][j] = f[kLightAmbient + j];
    }
    const float* pos = f + kLightPosition;
    const float* dir = f + kLightDirection;
    for (int j = 0; j < 3; j++) {
        o[3][j] = pos[0] * vm[j] + pos[1] * vm[4 + j] + pos[2] * vm[8 + j] + vm[12 + j];
        o[4][j] = dir[0] * vm[j] + dir[1] * vm[4 + j] + dir[2] * vm[8 + j];
    }
    o[3][3] = f[kLightRange];
    o[4][3] = f[kLightFalloff];
    o[5][0] = f[kLightAttenuation0];
    o[5][1] = f[kLightAttenuation1];
    o[5][2] = f[kLightAttenuation2];
    o[6][0] = std::cos(f[kLightTheta] * 0.5f);
    o[6][1] = std::cos(f[kLightPhi] * 0.5f);
}

void FillLightConstants(const State& s, const FixedKey& fk, DrawConstants& c) {
    std::memcpy(c.mat, s.material.data(), sizeof(float) * 16);
    c.mat[4][0] = s.material[16];
    Color(s.rs[kRsAmbient], c.amb);
    // lights to view space
    const float* vm = s.transforms[kTsView].data();
    for (int i = 0; i < 8; i++) {
        if (!((fk.types >> (i * 2)) & 3)) continue;
        LightToView(s.lights[size_t(i)], vm, c.lt[i]);
    }
}

// the XDK's screen space offset puts the console's positions half a pixel right and down of the host's, unless a
// program writes them without c-37; render target reads move back that far (TexUv)
std::array<float, 2> VulkanBackend::RenderTargetShift(const State& s, const DrawShaders& sh) const {
    bool offset = !sh.prog || ReadsViewportOffset(s.vs->program);
    const Target* t = bound_rt_ ? bound_rt_ : bound_ds_;
    if (!offset) return {0, 0};
    if (!t || !t->gw || !t->gh) return {-0.5f, -0.5f};
    return {-0.5f * ScaleX(*t), -0.5f * ScaleY(*t)};
}

void VulkanBackend::UploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages,
                                    GuestExtent size, DrawConstants& c, Bindings& b) {
    if (!vr_vertex_constants_.buffer) {
        if (last_vsc_valid_ && std::memcmp(s.vsc.data(), last_vsc_.data(), sizeof(s.vsc)) == 0) {
            vr_vertex_constants_ = last_vsc_cb_;
            g_perf.vsc_hits++;
        } else {
            vr_vertex_constants_ = ConstantBuffer(s.vsc.data(), sizeof(s.vsc));
            std::memcpy(last_vsc_.data(), s.vsc.data(), sizeof(s.vsc));
            last_vsc_cb_ = vr_vertex_constants_;
            last_vsc_valid_ = true;
        }
    }
    b.cb[0] = vr_vertex_constants_;
    FillSurfaceConstants(s, size, c);
    FillFogConstants(s, c);
    FillCombinerConstants(s, c);
    FillTextureConstants(s, sh, stages, c);
    if (sh.fixed_transform) {
        std::memset(c.tm, 0, sizeof(c.tm));
        std::memset(c.lt, 0, sizeof(c.lt));
        FillTransformConstants(s, size, c);
        FillLightConstants(s, sh.fk, c);
        draw_c_had_fixed_ = true;
    } else if (draw_c_had_fixed_) {
        std::memset(c.wvp, 0, sizeof(c.wvp));
        std::memset(c.wv, 0, offsetof(DrawConstants, rtshift) - offsetof(DrawConstants, wv));
        draw_c_had_fixed_ = false;
    }
    // Light/shadow cameras and compositing passes retain their own transforms.
    // Level geometry and light volumes also draw directly, outside the model lists.
    // Their depth-tested perspective passes must share the models' eye transform.
    bool world_pass=s.vr_space==1 || (s.vr_space==0 && s.rs[kRsZEnable] &&
        Cmp(SimpleState(s,kMZFunc))!=8 && (sh.prog || sh.fixed_transform));
    const auto& projection = s.transforms[kTsProjection];
    bool full = size.w == guest_w_ && size.h == guest_h_;
    if (world_pass && full) view_projection_ = projection;
    // Scaled-down copies of the view, such as the glow buffers bright objects are drawn into at a quarter and an
    // eighth of the screen before they are blurred and laid back over it, come from the view's own camera: they
    // take each eye's transform as the view does. Shadow and light views have their own projections.
    auto same = [](float a, float b) { return std::fabs(a - b) <= 1e-4f * std::max(1.0f, std::fabs(b)); };
    bool view_copy = world_pass && size.w * guest_h_ == size.h * guest_w_ && size.w < guest_w_ &&
        same(projection[0], view_projection_[0]) && same(projection[5], view_projection_[5]) &&
        same(projection[10], view_projection_[10]) && same(projection[14], view_projection_[14]);
    bool eye_space = s.vr_space==3 || ((world_pass || s.vr_space==2 || s.vr_space==4) && full) || view_copy;
    vr::Pose head{{s.vr_game_head[0],s.vr_game_head[1],s.vr_game_head[2],s.vr_game_head[3]},
                  {s.vr_game_head[4],s.vr_game_head[5],s.vr_game_head[6]},s.vr_game_head[7] != 0};
    auto correct = [&](const vr::Eye& eye) {
        vr::Matrix correction = vr::Matrix::Identity();
        if (!stereo_frame_ || !eye_space) return correction;
        uint32_t index = uint32_t(&eye - vr_eyes_.data());
        if (s.vr_space == 2) {
            if (index < 2) {
                if (!vr_hud_clip_valid_) {
                    for (int i = 0; i < 2; i++) vr_hud_clip_[size_t(i)] = vr::HudClip(vr_head_, vr_eyes_[size_t(i)]);
                    vr_hud_clip_valid_ = true;
                }
                return vr_hud_clip_[index];
            }
            return vr::HudClip(vr_head_, eye);
        }
        else if (s.vr_space == 3) correction = vr::ObjectClip(head,eye,view_projection_);
        else if (s.vr_space == 4) correction = vr::FaceHudClip(head,eye,vr::kFaceDistance);
        else if (head.valid) {
            for (const auto& e : eye_corrections_) {
                if (e.eye == index && e.mirrored == mirrored_ && e.projection == projection && e.head == s.vr_game_head &&
                    (!mirrored_ || e.plane == s.vr_mirror))
                    return e.correction;
            }
            correction=vr::EyeClip(projection,head,eye);
            vr::Matrix inverse;
            if (mirrored_ && vr::Inverse(vr::Matrix{projection},inverse)) {
                const float* plane = s.vr_mirror.data() + (mirrored_ == 2 ? 6 : 0);
                correction=vr::Product(vr::Product(vr::Product(inverse,vr::GameViewReflection(head,
                    {plane[0],plane[1],plane[2]},{plane[3],plane[4],plane[5]})),vr::Matrix{projection}),correction);
            }
            constexpr size_t kMaxCorrections = 32;
            if (eye_corrections_.size() < kMaxCorrections)
                eye_corrections_.push_back({index, mirrored_, projection, s.vr_game_head, s.vr_mirror, correction});
        }
        return correction;
    };
    // the first view's correction and the layer of the eyes' targets it reads; for both eyes, the right eye's second
    vr::Matrix correction = correct(vr_eyes_[g_vr_eye == kEyeScope ? 2 : g_vr_eye == kEyeRight ? 1 : 0]);
    Transpose(correction.m.data(), c.vr_clip);
    if (g_vr_eye == kEyeBoth) {
        correction = correct(vr_eyes_[1]);
        Transpose(correction.m.data(), c.vr_clip2);
    } else {
        std::memcpy(c.vr_clip2, c.vr_clip, sizeof(c.vr_clip));
    }
    c.vr_layer[0] = g_vr_eye == kEyeRight ? 1.0f : 0.0f;
    (void)k;
    if (last_dc_valid_ && std::memcmp(&c, &last_dc_, sizeof(c)) == 0) {
        b.cb[1] = last_dc_cb_;
        g_perf.dc_hits++;
    } else {
        b.cb[1] = ConstantBuffer(&c, sizeof(c));
        std::memcpy(&last_dc_, &c, sizeof(c));
        last_dc_cb_ = b.cb[1];
        last_dc_valid_ = true;
    }
}

void VulkanBackend::CaptureTextures(const State& s, const DrawTextures& stages) {
    for (int i = 0; i < 4; i++) {
        Image* res = stages.res[i];
        TextureDesc d;
        if (!s.textures[size_t(i)] || !Describe(s.textures[size_t(i)], d)) continue;
        bool tg = targets_.count(TargetMapKey(d.data, Format(d.format).depth));
        fprintf(cap_, " | t%d %08X fmt %X %ux%u%s%s", i, d.data, d.format, d.width, d.height, tg ? " target" : "",
                res ? "" : " unbound");
        if (res && !tg && stages.info[i].kind == kTex2D && res->format == kBgra && cap_seen_.insert(d.data).second) {
            auto tx = textures_.find(uint64_t(d.data));
            if (tx != textures_.end()) cap_tex_.push_back({tx->second.res, d.data, d.width, d.height});
        }
    }
}

// s.vsc holds the 192 vertex shader constants in hardware order: D3D register + 96
constexpr int kVsConstants = 192;
constexpr int kVsConstantBias = 96;

void VulkanBackend::CaptureInputs(const State& s, const Assembled& a, const DrawConstants& c) {
    if(s.vr_space==3 && a.buffer_count) {
        const auto& buffer=a.buffers[0];
        fprintf(cap_,"\n     raw %u vertices %u bytes stride %u",a.draw_count,buffer.bytes,buffer.stride);
        for(uint32_t offset=0;offset<std::min(buffer.bytes,64u);offset+=4) {
            uint32_t word;std::memcpy(&word,buffer.src+offset,4);fprintf(cap_," %08X",word);
        }
    }
    fprintf(cap_, "\n     verts");
    uint32_t n = 0;
    for (int r = 0; r < 16; r++) n += (a.regs >> r) & 1;
    for (size_t v = 0; v < std::min<size_t>(4, n ? a.vertices.size() / (n * 4) : 0); v++) {
        fprintf(cap_, " [");
        for (uint32_t k = 0; k < n * 4; k++) fprintf(cap_, " %g", a.vertices[v * n * 4 + k]);
        fprintf(cap_, " ]");
    }
    for (int r = 0; r < kVsConstants; r++) {
        const auto& v = s.vsc[r];
        if (v[0] || v[1] || v[2] || v[3]) {
            fprintf(cap_, "\n     c%d %g %g %g %g", r - kVsConstantBias, v[0], v[1], v[2], v[3]);
        }
    }
    fprintf(cap_, "\n     pc");
    for (size_t r = 0; r < std::size(c.pc); r++) {
        fprintf(cap_, " (%.3f %.3f %.3f %.3f)", c.pc[r][0], c.pc[r][1], c.pc[r][2], c.pc[r][3]);
    }
}

// the draw's line: its state, then its textures
void VulkanBackend::CaptureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c,
                               const DrawTextures& stages) {
    fprintf(cap_, "eye %u space %u proj %.4f %.4f %.4f %.4f | ",g_vr_eye,s.vr_space,
        s.transforms[3][0],s.transforms[3][5],s.transforms[3][10],s.transforms[3][14]);
    fprintf(cap_,
            "%04u draw rt %08X ds %08X prim %u count %u vs %08X ps %08X blend %u %X %X zen %u %X zwrite %u zbias %d %.2f cull %u cw %X c0 %.3f %.3f %.3f %.3f",
            cap_i_++, s.rt.data, bound_ds_ ? s.zs.data : 0, prim, count, s.vs_handle, s.ps ? s.ps->handle : 0, k.blend,
            k.src, k.dst, k.zen, k.zfunc, k.zwrite, k.zbias, k.zslope, k.cull, k.wmask, c.pc[0][0], c.pc[0][1],
            c.pc[0][2], c.pc[0][3]);
    CaptureTextures(s, stages);
    if(s.vr_space==3) {
        fprintf(cap_,"\n     anchor");for(float x:s.vr_game_head) fprintf(cap_," %g",x);
        fprintf(cap_,"\n     clip");for(float x:c.vr_clip) fprintf(cap_," %g",x);
    }
}

// small draws: their inputs and constants; then ends the draw's line
void VulkanBackend::EndDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c) {
    if (count <= kQuadVertices || s.vr_space==3) CaptureInputs(s, a, c);
    fputc('\n', cap_);
}

// each shader once, as translated
void VulkanBackend::CaptureShader(const char* kind, uint64_t key, const std::string& src) {
    if (!cap_sh_.insert(key).second) return;
    char name[48];
    snprintf(name, sizeof(name), "%s_%016llX.hlsl", kind, (unsigned long long)key);
    if (FILE* f = OpenFile(cap_dir_ / name, "w")) {
        fwrite(src.data(), 1, src.size(), f);
        fclose(f);
    }
    fprintf(cap_, "     %s\n", name);
}

void VulkanBackend::CaptureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk) {
    CaptureShader("vs", sh.vkey, VertexHlsl(s, a, sh, eye_layers_));
    CaptureShader("ps", sh.pkey, PixelHlsl(pk));
}

uint64_t VbSampleSig(const uint8_t* src, uint32_t bytes) {
    constexpr uint32_t kVbSamples = 4;
    constexpr uint32_t kVbSampleBytes = 512;
    constexpr uint32_t kVbWholeMax = kVbSamples * kVbSampleBytes;  // 2048 B
    uint64_t sig = Hash(&bytes, sizeof(bytes));
    if (bytes <= kVbWholeMax) return Hash(src, bytes, sig);
    for (uint32_t i = 0; i < kVbSamples; i++) {
        const uint8_t* sample = src + uint64_t(bytes - kVbSampleBytes) * i / (kVbSamples - 1);
        sig = Hash(sample, kVbSampleBytes, sig);
    }
    return sig;
}

bool VulkanBackend::UnitTexcoordsCached(const Assembled& a) {
    if (a.vertices.empty() && a.buffer_count == 1 && a.buffers[0].src && a.buffers[0].src != a.gathered[0].data()) {
        auto it = static_vbs_.find({a.buffers[0].src, a.buffers[0].bytes});
        if (it != static_vbs_.end() && it->second.buffer != VK_NULL_HANDLE) {
            StaticVb& e = it->second;
            uint64_t frame = presents_ + 1;
            uint64_t epoch = (sync_epoch_ << 40) ^ frame;
            if (e.checked_epoch != epoch) {
                uint64_t sig = VbSampleSig(a.buffers[0].src, a.buffers[0].bytes);
                if (sig == e.sample_sig) {
                    e.checked_epoch = epoch;
                    e.last_frame = frame;
                } else {
                    e.buffer = VK_NULL_HANDLE;
                    e.stable = 0;
                    e.cooldown = 30;
                    e.hash = Hash(a.buffers[0].src, a.buffers[0].bytes);
                    e.checked_epoch = epoch;
                    e.last_frame = frame;
                    e.unit_uv_valid = 0;
                    return UnitTexcoords(a);
                }
            }
            if (e.unit_uv_valid && e.unit_uv_regs == a.regs) return e.unit_uv_val != 0;
            bool res = UnitTexcoords(a);
            e.unit_uv_regs = a.regs;
            e.unit_uv_valid = 1;
            e.unit_uv_val = res ? 1 : 0;
            return res;
        }
    }
    return UnitTexcoords(a);
}

// a stage without a texture reads a black one of its kind; the samplers read the views after
void VulkanBackend::SetTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages, Bindings& b) {
    for (int i = 0; i < 4; i++) {
        if (stages.res[i]) {
            // a target with a layer per eye is read as both, at the layer of the view drawing
            b.views[i] = stages.res[i]->per_eye ? stages.res[i]->both.view : stages.res[i]->view;
            continue;
        }
        uint8_t kind = stages.info[i].kind;
        b.views[i] = dummy_[kind == kTex3D ? 1 : kind == kTexCube ? 2 : 0]->view;
    }
    StageSamplers(s, stages, AnyStageWraps(s, stages.res) && UnitTexcoordsCached(a), b.samplers);
}

// viewport covers the target, the guest viewport is in the shader; scissor clips to it
void VulkanBackend::SetViewportScissor(const State& s, uint32_t gw, uint32_t gh) {
    uint32_t wi = bound_rt_ ? bound_rt_->w : bound_ds_->w;
    uint32_t hi = bound_rt_ ? bound_rt_->h : bound_ds_->h;
    if (s.vr_space == 3) {
        SetFullViewport(wi, hi);
        return;
    }
    Recorded& r = recorded_;
    uint32_t sc_cnt = s.scissor_count ? 1u : 0u;
    if (r.vp_key_valid && r.vp_w == wi && r.vp_h == hi && r.vp_gw == gw && r.vp_gh == gh &&
        r.vp_x == s.viewport.x && r.vp_y == s.viewport.y && r.vp_vw == s.viewport.w && r.vp_vh == s.viewport.h &&
        r.vp_sc_count == sc_cnt &&
        (!sc_cnt || (r.vp_sc[0] == s.scissors[0] && r.vp_sc[1] == s.scissors[1] && r.vp_sc[2] == s.scissors[2] &&
                     r.vp_sc[3] == s.scissors[3]))) {
        return;
    }
    float W = float(wi);
    float H = float(hi);
    SetViewport(0, 0, W, H);
    float sx = W / gw;
    float sy = H / gh;
    int32_t x0 = int32_t(s.viewport.x * sx);
    int32_t y0 = int32_t(s.viewport.y * sy);
    int32_t x1 = int32_t((s.viewport.x + s.viewport.w) * sx);
    int32_t y1 = int32_t((s.viewport.y + s.viewport.h) * sy);
    if (sc_cnt) {
        x0 = std::max(x0, int32_t(s.scissors[0] * sx));
        y0 = std::max(y0, int32_t(s.scissors[1] * sy));
        x1 = std::min(x1, int32_t(s.scissors[2] * sx));
        y1 = std::min(y1, int32_t(s.scissors[3] * sy));
        for (int i = 0; i < 4; i++) r.vp_sc[i] = s.scissors[size_t(i)];
    }
    SetScissor({std::clamp<int32_t>(x0, 0, int32_t(wi)), std::clamp<int32_t>(y0, 0, int32_t(hi)),
                std::clamp<int32_t>(x1, 0, int32_t(wi)), std::clamp<int32_t>(y1, 0, int32_t(hi))});
    r.vp_key_valid = true;
    r.vp_w = wi;
    r.vp_h = hi;
    r.vp_gw = gw;
    r.vp_gh = gh;
    r.vp_x = s.viewport.x;
    r.vp_y = s.viewport.y;
    r.vp_vw = s.viewport.w;
    r.vp_vh = s.viewport.h;
    r.vp_sc_count = sc_cnt;
}

void VulkanBackend::SetBlendFactorStencilRef(const State& s, const PsoKey& k) {
    uint32_t raw_blend = SimpleState(s, kMBlendColor);
    if (!recorded_.blend_argb_set || recorded_.blend_argb != raw_blend) {
        float bf[4];
        Color(raw_blend, bf);
        SetBlendConstants(bf);
        recorded_.blend_argb = raw_blend;
        recorded_.blend_argb_set = true;
    }
    uint32_t ref = SimpleState(s, kMStencilRef) & 0xFF;
    if (k.ao_mark) ref = Translucent(s, k) ? kAoStencilBit : 0;
    SetStencilReference(ref);
}

VkPrimitiveTopology PrimitiveTopology(const Assembled& a) {
    if (a.topology == Topology::Points) return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    if (a.topology == Topology::Lines) return a.strip ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP : VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    return a.strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

bool VulkanBackend::ResolveStaticVb(const uint8_t* src, uint32_t bytes, VkBuffer& out_buf, VkDeviceSize& out_off) {
    if (!src || bytes < kStaticVbMinBytes || bytes > kStaticVbMaxBytes) return false;
    uint64_t frame = presents_ + 1;
    uint64_t epoch = (sync_epoch_ << 40) ^ frame;
    StaticVbKey key{src, bytes};
    auto it = static_vbs_.find(key);
    if (it != static_vbs_.end()) {
        StaticVb& e = it->second;
        if (e.buffer != VK_NULL_HANDLE) {
            if (e.checked_epoch == epoch) {
                out_buf = e.buffer;
                out_off = e.off;
                g_perf.vb_hits++;
                g_perf.vb_saved += bytes;
                return true;
            }
            uint64_t sig = VbSampleSig(src, bytes);
            if (sig == e.sample_sig) {
                e.checked_epoch = epoch;
                e.last_frame = frame;
                out_buf = e.buffer;
                out_off = e.off;
                g_perf.vb_hits++;
                g_perf.vb_saved += bytes;
                return true;
            }
            e.buffer = VK_NULL_HANDLE;
            e.stable = 0;
            e.cooldown = 30;
            e.hash = Hash(src, bytes);
            e.checked_epoch = epoch;
            e.last_frame = frame;
            e.unit_uv_valid = 0;
            return false;
        }
        if (e.cooldown > 0) {
            if (e.last_frame != frame) {
                e.cooldown--;
                e.last_frame = frame;
            }
            return false;
        }
        if (e.checked_epoch == epoch) return false;
        uint64_t h = Hash(src, bytes);
        if (h == e.hash) {
            e.stable++;
            e.checked_epoch = epoch;
            e.last_frame = frame;
            if (e.stable >= 2) {
                uint64_t off = (static_vb_used_ + 15) & ~uint64_t(15);
                if (!static_vb_ || off + bytes > kStaticVbPoolSize || static_vbs_.size() >= kStaticVbMaxEntries) {
                    if (static_vb_) CurrentFrame().garbage_buffers.push_back(std::move(static_vb_));
                    static_vbs_.clear();
                    static_vb_used_ = 0;
                    static_vb_ = CreateBuffer(kStaticVbPoolSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, false);
                    if (!static_vb_) return false;
                    off = 0;
                }
                std::memcpy(static_vb_->map + off, src, bytes);
                static_vb_used_ = off + bytes;
                StaticVb& promoted = static_vbs_[key];
                promoted.hash = h;
                promoted.sample_sig = VbSampleSig(src, bytes);
                promoted.checked_epoch = epoch;
                promoted.last_frame = frame;
                promoted.stable = 2;
                promoted.buffer = static_vb_->buffer;
                promoted.off = off;
                out_buf = promoted.buffer;
                out_off = promoted.off;
                return true;
            }
            return false;
        }
        e.hash = h;
        e.stable = 0;
        e.cooldown = 30;
        e.checked_epoch = epoch;
        e.last_frame = frame;
        e.unit_uv_valid = 0;
        return false;
    }
    if (static_vbs_.size() >= kStaticVbMaxEntries) {
        if (static_vb_) CurrentFrame().garbage_buffers.push_back(std::move(static_vb_));
        static_vbs_.clear();
        static_vb_used_ = 0;
    }
    StaticVb& e = static_vbs_[key];
    e.hash = Hash(src, bytes);
    e.checked_epoch = epoch;
    e.last_frame = frame;
    return false;
}

void VulkanBackend::DrawGeometry(const Assembled& a) {
    auto& buffers=vr_vertex_buffers_;auto& offsets=vr_vertex_offsets_;
    auto& sizes=vr_vertex_sizes_;auto& strides=vr_vertex_strides_;
    for (uint32_t i = 0; !vr_geometry_uploaded_ && i < a.buffer_count; i++) {
        const VertexBuffer& b = a.buffers[i];
        bool raw_guest = a.vertices.empty() && b.src != a.gathered[i].data();
        VkBuffer buf = VK_NULL_HANDLE;
        VkDeviceSize off = 0;
        if (!raw_guest || !ResolveStaticVb(b.src, b.bytes, buf, off)) {
            Alloc vb = Upload(std::max<uint32_t>(b.bytes, 4), 16);
            if (b.bytes) std::memcpy(vb.cpu, b.src, b.bytes);
            buf = vb.buffer;
            off = vb.off;
        }
        buffers[i] = buf;
        offsets[i] = off;
        sizes[i] = std::max<uint32_t>(b.bytes, 4);
        strides[i] = b.stride;
    }
    if (a.buffer_count) BindVertexBuffers(a.buffer_count, buffers.data(), offsets.data(), sizes.data(), strides.data());
    SetTopology(PrimitiveTopology(a));
    if (a.index_count) {
        uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
        if (!vr_geometry_uploaded_) {
            Alloc ib = Upload(ibytes, 4);
            std::memcpy(ib.cpu, a.index_src, ibytes);
            vr_index_buffer_=ib.buffer;vr_index_offset_=ib.off;
        }
        BindIndexBuffer(vr_index_buffer_, vr_index_offset_, a.index16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        EnsureRendering();
        vkCmdDrawIndexed(cl_, a.index_count, 1, 0, a.base_vertex, 0);
    } else {
        EnsureRendering();
        vkCmdDraw(cl_, a.draw_count, 1, 0, 0);
    }
    vr_geometry_uploaded_=true;
}

// Assemble, timed and counted
bool VulkanBackend::AssembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count,
                                const uint8_t* indices, Assembled& a) {
    auto perf_t = PerfNow();
    bool assembled = Assemble(s, prim, start, count, indices, a);
    if (assembled && s.vr_stock[2] && stereo_frame_ && NearDepth(s)) game::VrFitRifleStock(a, s.vr_stock);
    g_perf.assemble += PerfMs(perf_t);
    g_perf.verts += a.vertex_count;
    g_perf.raw += a.vertices.empty();
    return assembled;
}

void VulkanBackend::StartVrFrame() {
    if (vr_frame_started_) return;
    vr_frame_started_ = true;
    eye_corrections_.clear();
    vr_hud_clip_valid_ = false;
    if (xr_) xr_->BeginFrame();
    vr_head_ = (xr_ || vr::Replaying()) ? vr::ReadTracking().head : vr::Pose{};
    stereo_frame_ = xr_ && xr_->FrameOpen() && xr_->Immersive();
    if (xr_ && stereo_frame_) for (int i=0;i<2;i++) {
        const auto& v = xr_->Views()[i];
        vr_eyes_[i] = {{{v.pose.orientation.x,v.pose.orientation.y,v.pose.orientation.z,v.pose.orientation.w},
                        {v.pose.position.x,v.pose.position.y,v.pose.position.z},true},
                       v.fov.angleLeft,v.fov.angleRight,v.fov.angleUp,v.fov.angleDown};
    }
    if (xr_ && stereo_frame_ && vr::RecordingOn()) vr::RecordEyes(vr_eyes_[0], vr_eyes_[1], vr_head_);
    if (vr::Replaying()) {
        // The recorded head, seen through the recorded eyes (or 3.2 cm to either side with a 77 degree field).
        vr::ReplayTick();
        vr_head_ = vr::ReadTracking().head;
        auto head = vr_head_;
        auto scene = vr::ReadScene();
        stereo_frame_ = scene.gameplay && scene.game_head.valid && head.valid;
        static int shown = -1;
        int state = scene.gameplay + 2 * scene.game_head.valid + 4 * head.valid;
        if (state != shown) LOGR("VR replay: gameplay %d, game head %d, head %d", state & 1, state >> 1 & 1, state >> 2);
        shown = state;
        vr::Eye eyes[2];
        if (!vr::ReplayEyes(eyes[0], eyes[1]))
            for (int i=0;i<2;i++) eyes[i].pose = {{}, {i ? .032f : -.032f, 0, 0}, true};
        for (int i=0;i<2;i++) {
            vr_eyes_[i] = eyes[i];
            vr_eyes_[i].pose.rotation = vr::Multiply(head.rotation, eyes[i].pose.rotation);
            vr_eyes_[i].pose.position = head.position + vr::Rotate(head.rotation, eyes[i].pose.position);
        }
    }
    // A third view, from the scope, only while an eye is at it: it repeats every world draw.
    open_side_ = vr::ReadOpenSide();
    scope_ = vr::ReadScope();
    scope_frame_ = stereo_frame_ && scope_.valid && scope_.at_eye > 0;
    if (scope_frame_) {
        float half = std::atan(scope_.field);
        vr_eyes_[2] = {scope_.camera, -half, half, half, -half};
    }
}

// whether the draw's state carries a mirror plane at `at` in State::vr_mirror: 0 the bore's, 6 a magazine's
static bool MirrorPlane(const State& s, size_t at) {
    return s.vr_mirror[at + 3] != 0 || s.vr_mirror[at + 4] != 0 || s.vr_mirror[at + 5] != 0;
}

void VulkanBackend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    StartVrFrame();
    // Both views consume the same protected inputs and uploaded geometry.
    vr_draw_assembled_=vr_geometry_uploaded_=false;vr_vertex_constants_={};
    const vr::MirrorPart* open = OpenSidePart(s);
    if (!open || !open->replace) {
        bool trim_orig = open && open->keep_original && open->kept && count == open->count;
        for (uint32_t view=0;view<Views();view++) {
            EyeScope scope(View(view));
            if (trim_orig) DrawOne(s,5,0,uint32_t(open->kept->size()),reinterpret_cast<const uint8_t*>(open->kept->data()));
            else DrawOne(s,prim,start,count,indices);
        }
    } else if (open->kept && open->ammo && count == open->count && !open->ammo->empty()) {
        // A part drawn only mirrored keeps its ammunition out of the gun where it is.
        for (uint32_t view=0;view<Views();view++) {
            EyeScope scope(View(view));
            DrawOne(s,5,0,uint32_t(open->ammo->size()),reinterpret_cast<const uint8_t*>(open->ammo->data()));
        }
    }
    if (open) {
        // With its ammunition out of the gun, the mirrored copy draws the part's own triangles without it.
        bool kept = !open->keep_original && open->kept && count == open->count;
        if (kept || open->keep_original) vr_draw_assembled_ = vr_geometry_uploaded_ = false;
        mirrored_ = 1;
        EyeScope scope(kEyeBoth);
        if (kept) DrawOne(s,5,0,uint32_t(open->kept->size()),reinterpret_cast<const uint8_t*>(open->kept->data()));
        else DrawOne(s,prim,start,count,indices);
        // A magazine kept out of that mirror is mirrored across its own middle.
        if (kept && open->magazine && !open->magazine->empty() && MirrorPlane(s, 6)) {
            vr_draw_assembled_ = vr_geometry_uploaded_ = false;
            mirrored_ = 2;
            DrawOne(s,5,0,uint32_t(open->magazine->size()),reinterpret_cast<const uint8_t*>(open->magazine->data()));
        }
        mirrored_ = 0;
    }
}

const vr::MirrorPart* VulkanBackend::OpenSidePart(const State& s) const {
    constexpr uint32_t kVertexData = 4;  // D3DVertexBuffer's Data
    if (!stereo_frame_ || !open_side_.valid || !MirrorPlane(s, 0) || !NearDepth(s) || !s.streams[0].vb) return nullptr;
    uint32_t vb = mem::VirtualFromPhysical(kernel::R32(s.streams[0].vb + kVertexData));
    for (uint32_t i = 0; i < open_side_.part_count; i++) {
        if (open_side_.parts[i].vertices == vb) return &open_side_.parts[i];
    }
    return nullptr;
}

void VulkanBackend::DrawOne(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    if((s.vr_space==3 || s.vr_space==4) && !stereo_frame_) return;
    // The scope sees the world: not the HUD, VR's own objects, or the first-person gun and arms it is mounted on.
    if (g_vr_eye == kEyeScope && (s.vr_space >= 2 || NearDepth(s))) return;
    PerfScope perf_draw{g_perf.draw};
    g_perf.draws++;
    if (cap_) CapStep(s.rt);
    if (DepthCopy(s)) return;
    Assembled& a = asm_;
    if (!vr_draw_assembled_ && !AssembleDraw(s, prim, start, count, indices, a)) return;
    vr_draw_assembled_=true;
    if (!BindTargets(s)) return;

    // vertex shader
    auto perf_pso = PerfNow();
    DrawShaders sh = ClassifyShaders(s, a);
    if (sh.prog) EnsureProgramHash(s);
    sh.vkey = VertexKey(s, a, sh);
    EnsureVertexShader(s, a, sh);
    g_perf.pso += PerfMs(perf_pso);

    // stage textures, then the pixel shader made for them
    DrawTextures stages;
    if (!BindStageTexturesAndTargets(s, stages)) return;
    perf_pso = PerfNow();
    PixelKey pk = MakePixelKey(s, stages.info);
    uint32_t samples = Ms(bound_rt_ ? *bound_rt_ : *bound_ds_);
    uint32_t afunc = Cmp(SimpleState(s, kMAlphaFunc)) - 1;
    uint32_t aref = SimpleState(s, kMAlphaRef) & 0xFF;
    bool a2c = bound_rt_ != nullptr && samples > 1 && pk.alphatest && !pk.quad && !SimpleState(s, kMBlendEnable) &&
               ((afunc == 4 && aref < 255) || (afunc == 6 && aref > 0));
    if (a2c) pk.alphatest = 2;
    sh.near_depth = NearDepth(s);
    sh.pkey = Hash(&pk, sizeof(pk)) ^ (sh.near_depth ? kNearDepthSalt : 0);
    EnsurePixelShader(pk, sh);
    if (!sh.vs_code || !sh.ps_code) return;

    // pipeline
    PsoKey k;
    BuildPipelineKey(s, a, sh.vh, sh.ph, a2c, k);
    VkPipeline pso = EnsurePipeline(k, sh.vs_code, sh.ps_code);
    if (!pso) return;
    BindPipeline(pso);
    g_perf.pso += PerfMs(perf_pso);

    // constants
    auto perf_c = PerfNow();
    GuestExtent size;
    SurfaceSize(bound_rt_ ? s.rt : s.zs, size.w, size.h);
    DrawConstants& c = draw_c_;
    Bindings b;
    UploadConstants(s, sh, k, stages, size, c, b);
    g_perf.consts += PerfMs(perf_c);

    if (cap_) {
        CaptureDraw(s, prim, count, k, c, stages);
        EndDrawCapture(s, a, count, c);
        CaptureShaders(s, a, sh, pk);
    }

    // texture views and samplers, viewport and scissor, blend factor and stencil reference
    auto perf_d = PerfNow();
    SetTextureViewsAndSamplers(s, a, stages, b);
    PushBindings(b);
    SetViewportScissor(s, size.w, size.h);
    SetBlendFactorStencilRef(s, k);
    g_perf.desc += PerfMs(perf_d);

    // geometry
    auto perf_g = PerfNow();
    DrawGeometry(a);
    g_perf.geom += PerfMs(perf_g);
}


// a guest rect scaled to the target and clamped to it
VkClearRect ScaledRect(const Target& t, int x0, int y0, int x1, int y1) {
    float sx = ScaleX(t);
    float sy = ScaleY(t);
    int32_t l = std::clamp<int32_t>(int32_t(x0 * sx), 0, int32_t(t.w));
    int32_t tp = std::clamp<int32_t>(int32_t(y0 * sy), 0, int32_t(t.h));
    int32_t r = std::clamp<int32_t>(int32_t(x1 * sx), 0, int32_t(t.w));
    int32_t b = std::clamp<int32_t>(int32_t(y1 * sy), 0, int32_t(t.h));
    return {{{l, tp}, {uint32_t(std::max(r - l, 0)), uint32_t(std::max(b - tp, 0))}}, 0, 1};
}

// rs: the rects buffer, reused across targets
void VulkanBackend::ClearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<VkClearRect>& rs) {
    rs.clear();
    auto add = [&](VkClearRect r) {
        if (r.rect.extent.width && r.rect.extent.height) rs.push_back(r);
    };
    if (c.count && c.rects) {
        for (uint32_t i = 0; i < c.count; i++) {
            int32_t r[4];
            std::memcpy(r, c.rects + size_t(i) * sizeof(r), sizeof(r));
            add(ScaledRect(t, r[0], r[1], r[2], r[3]));
        }
    } else {
        const auto& v = s.viewport;
        add(ScaledRect(t, int(v.x), int(v.y), int(v.x + v.w), int(v.y + v.h)));
    }
    if (rs.empty()) {
        t.drawn = true;
        return;
    }
    bool full = rs.size() == 1 && rs[0].rect.offset.x == 0 && rs[0].rect.offset.y == 0 &&
                rs[0].rect.extent.width == t.w && rs[0].rect.extent.height == t.h;
    uint32_t eye_layer = EyeLayer();
    bool same_img = rendering_ && (t.depth ? att_depth_ == t.res.get() : att_color_ == t.res.get());
    if (same_img && att_layer_ != eye_layer) {
        EndRendering();
        same_img = false;
    }
    // A full-target clear outside an active pass on this image is deferred to LOAD_OP_CLEAR on the next pass, avoiding
    // clear-only render passes and GMEM unresolves on tile GPUs.
    if (full && !same_img) {
        Image& img = *t.res;
        uint8_t mask = LayerMask(img, eye_layer);
        if (t.depth) {
            bool cz = (c.flags & kClearZ) != 0;
            bool cs = (c.flags & kClearStencil) != 0 && HasStencil(img.format);
            float z = std::clamp(c.z, 0.0f, 1.0f);
            uint32_t st = c.stencil & 0xFF;
            if ((cz && (img.clear_depth_mask & ~mask) && img.clear_z != z) ||
                (cs && (img.clear_stencil_mask & ~mask) && img.clear_s != st)) {
                FlushPendingClear(img);
            }
            if (cz) {
                img.clear_z = z;
                img.clear_depth_mask |= mask;
            }
            if (cs) {
                img.clear_s = st;
                img.clear_stencil_mask |= mask;
            }
        } else {
            if (LatchCpuWrite(t) && mask != AllLayersMask(img)) UploadTarget(t, s.rt);
            float col[4];
            Color(c.color, col);
            for (int i = 0; t.range != 1 && i < 3; i++) col[i] /= t.range;
            if ((img.clear_color_mask & ~mask) && std::memcmp(img.clear_color.float32, col, sizeof(col)) != 0) {
                FlushPendingClear(img);
            }
            std::memcpy(img.clear_color.float32, col, sizeof(col));
            img.clear_color_mask |= mask;
        }
        t.drawn = true;
        return;
    }
    VkClearAttachment ca{};
    if (t.depth) {
        ca.aspectMask = ((c.flags & kClearZ) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) |
                        ((c.flags & kClearStencil) && HasStencil(t.res->format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        ca.clearValue.depthStencil = {std::clamp(c.z, 0.0f, 1.0f), c.stencil & 0xFF};
        if (!same_img) {
            SetAttachments(nullptr, t.res.get(), eye_layer);
            bound_rt_ = bound_ds_ = nullptr;
        }
    } else {
        // pixels the CPU wrote before this clear go in first, a later upload would paint over the clear
        if (LatchCpuWrite(t)) {
            UploadTarget(t, s.rt);
            same_img = false;
        }
        ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        float col[4];
        Color(c.color, col);
        for (int i = 0; t.range != 1 && i < 3; i++) col[i] /= t.range;
        std::memcpy(ca.clearValue.color.float32, col, sizeof(col));
        if (!same_img) {
            SetAttachments(t.res.get(), nullptr, eye_layer);
            bound_rt_ = bound_ds_ = nullptr;
        }
    }
    if (ca.aspectMask) {
        EnsureRendering();
        vkCmdClearAttachments(cl_, 1, &ca, uint32_t(rs.size()), rs.data());
    }
    t.drawn = true;
}

void VulkanBackend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                          uint32_t stencil) {
    StartVrFrame();
    for (uint32_t view=0;view<Views();view++) {
        EyeScope scope(View(view)); ClearOne(s,count,rects,flags,color,z,stencil);
    }
}

void VulkanBackend::ClearOne(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                             uint32_t stencil) {
    if (flags & kClearOcclusion) {
        if (count != kOcclusionRects || !rects) return;
        float p[4 * kOcclusionRects];
        std::memcpy(p, rects, sizeof(p));
        Occlusion(s, p);
        return;
    }
    PerfScope perf_clear{g_perf.clear};
    if (cap_) {
        CapStep(s.rt);
        fprintf(cap_, "%04u clear rt %08X ds %08X flags %X color %08X z %.3f\n", cap_i_++, s.rt.data, s.zs.data, flags,
                color, z);
    }
    Target* rt = (flags & kClearTarget) ? EnsureTarget(s.rt, false) : nullptr;
    Target* ds = (flags & (kClearZ | kClearStencil)) ? EnsureTarget(s.zs, true) : nullptr;
    std::vector<VkClearRect> rs;
    ClearArgs c{.count = count, .rects = rects, .flags = flags, .color = color, .z = z, .stencil = stencil};
    for (Target* t : {rt, ds}) {
        if (t) ClearTarget(*t, s, c, rs);
    }
}

// CopyRects' guest lists: src_rects RECTs, dst_points POINTs, all int32
constexpr uint32_t kGuestRectBytes = 16;
constexpr uint32_t kRectLeft = 0;
constexpr uint32_t kRectTop = 4;
constexpr uint32_t kRectRight = 8;
constexpr uint32_t kRectBottom = 12;
constexpr uint32_t kGuestPointBytes = 8;
constexpr uint32_t kPointX = 0;
constexpr uint32_t kPointY = 4;

struct GuestRect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

struct GuestPoint {
    int32_t x;
    int32_t y;
};

GuestRect ReadGuestRect(uint32_t rects, uint32_t i) {
    uint32_t r = rects + i * kGuestRectBytes;
    GuestRect g;
    g.left = int32_t(kernel::R32(r + kRectLeft));
    g.top = int32_t(kernel::R32(r + kRectTop));
    g.right = int32_t(kernel::R32(r + kRectRight));
    g.bottom = int32_t(kernel::R32(r + kRectBottom));
    return g;
}

GuestPoint ReadGuestPoint(uint32_t points, uint32_t i) {
    uint32_t p = points + i * kGuestPointBytes;
    GuestPoint g;
    g.x = int32_t(kernel::R32(p + kPointX));
    g.y = int32_t(kernel::R32(p + kPointY));
    return g;
}

// a drawn copy's rect in guest pixels: the source corners and where it lands
struct DrawnRect {
    float x0 = 0;
    float y0 = 0;
    float x1 = 0;
    float y1 = 0;
    float dx = 0;
    float dy = 0;
};

// without dst_points the rect lands where it is
DrawnRect ReadDrawnRect(uint32_t src_rects, uint32_t dst_points, uint32_t i) {
    GuestRect g = ReadGuestRect(src_rects, i);
    DrawnRect r;
    r.x0 = float(g.left);
    r.y0 = float(g.top);
    r.x1 = float(g.right);
    r.y1 = float(g.bottom);
    r.dx = r.x0;
    r.dy = r.y0;
    if (dst_points) {
        GuestPoint p = ReadGuestPoint(dst_points, i);
        r.dx = float(p.x);
        r.dy = float(p.y);
    }
    return r;
}

// a guest coordinate read as unsigned, times the host scale
uint32_t ScaleUnsigned(int32_t v, float sc) { return uint32_t(uint32_t(v) * sc); }

// a drawn copy's taps round down a ratio a hair over a whole number
constexpr float kTapsSlack = 1e-3f;

// one Blit per rect: for formats that differ or a multisampled target
void VulkanBackend::CopyByDraw(const Target& src_t, Image* src_res, Target& dst_t, const CopyList& l) {
    g_perf.copies++;
    Transition(*src_res, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    float dst_sx = ScaleX(dst_t);
    float dst_sy = ScaleY(dst_t);
    float shrink = std::max(ScaleX(src_t) / dst_sx, ScaleY(src_t) / dst_sy);
    bool listed = l.count && l.src_rects;
    uint32_t n = listed ? l.count : 1;
    LayerRange layers = EyeLayers();
    bool full_overwrite = !listed && src_t.gw >= dst_t.gw && src_t.gh >= dst_t.gh;
    for (uint32_t layer = layers.first; layer < layers.end; layer++) {
        SetAttachments(dst_t.res.get(), nullptr, layer);
        if (full_overwrite && !rendering_) att_discard_color_ = true;
        for (uint32_t i = 0; i < n; i++) {
            float whole_w = float(std::min(src_t.gw, dst_t.gw));
            float whole_h = float(std::min(src_t.gh, dst_t.gh));
            DrawnRect r{.x0 = 0, .y0 = 0, .x1 = whole_w, .y1 = whole_h};
            if (listed) r = ReadDrawnRect(l.src_rects, l.dst_points, i);
            if (r.x1 <= r.x0 || r.y1 <= r.y0) continue;
            float vx = r.dx * dst_sx;
            float vy = r.dy * dst_sy;
            float vw = (r.x1 - r.x0) * dst_sx;
            float vh = (r.y1 - r.y0) * dst_sy;
            int32_t right = std::min(int32_t(vx + vw), int32_t(dst_t.w));
            int32_t bottom = std::min(int32_t(vy + vh), int32_t(dst_t.h));
            Rect scissor{int32_t(vx), int32_t(vy), right, bottom};
            if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) continue;
            SetViewport(vx, vy, vw, vh);
            SetScissor(scissor);
            float uv[4] = {r.x0 / src_t.gw, r.y0 / src_t.gh, (r.x1 - r.x0) / src_t.gw, (r.y1 - r.y0) / src_t.gh};
            uint32_t taps = uint32_t(std::ceil(std::max(shrink, 1.0f) - kTapsSlack));
            float mul = 1 / dst_t.range;
            BlitOptions o{.alpha = true, .taps = taps, .mul = mul, .rtv = dst_t.fmt, .samples = Ms(dst_t),
                          .layer = layer};
            Blit(src_res, uv, o);
        }
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

// one image copy per rect, clamped to both targets
void VulkanBackend::CopyByRegion(const Target& src_t, Image* src_res, Target& dst_t, const CopyList& l) {
    g_perf.copies++;
    Transition(*src_res, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    Transition(*dst_t.res, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    float dst_sx = ScaleX(dst_t);
    float dst_sy = ScaleY(dst_t);
    bool listed = l.count && l.src_rects;
    uint32_t n = listed ? l.count : 1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t left = 0;
        uint32_t top = 0;
        uint32_t right = std::min(src_t.w, dst_t.w);
        uint32_t bottom = std::min(src_t.h, dst_t.h);
        uint32_t dx = 0;
        uint32_t dy = 0;
        if (listed) {
            GuestRect r = ReadGuestRect(l.src_rects, i);
            left = ScaleUnsigned(r.left, dst_sx);
            top = ScaleUnsigned(r.top, dst_sy);
            right = std::min(ScaleUnsigned(r.right, dst_sx), src_t.w);
            bottom = std::min(ScaleUnsigned(r.bottom, dst_sy), src_t.h);
            dx = left;
            dy = top;
            if (l.dst_points) {
                GuestPoint p = ReadGuestPoint(l.dst_points, i);
                dx = ScaleUnsigned(p.x, dst_sx);
                dy = ScaleUnsigned(p.y, dst_sy);
            }
        }
        if (right <= left || bottom <= top || dx >= dst_t.w || dy >= dst_t.h) continue;
        right = std::min(right, left + dst_t.w - dx);
        bottom = std::min(bottom, top + dst_t.h - dy);
        // the view's layers, both in one copy for both eyes
        LayerRange layers = EyeLayers();
        VkImageSubresourceLayers from{VK_IMAGE_ASPECT_COLOR_BIT, 0, LayerOf(*src_res, layers.first),
                                      src_res->per_eye ? layers.end - layers.first : 1};
        VkImageSubresourceLayers to{VK_IMAGE_ASPECT_COLOR_BIT, 0, LayerOf(*dst_t.res, layers.first),
                                    dst_t.res->per_eye ? layers.end - layers.first : 1};
        VkImageCopy c{from, {int32_t(left), int32_t(top), 0}, to, {int32_t(dx), int32_t(dy), 0},
                      {right - left, bottom - top, 1}};
        vkCmdCopyImage(cl_, src_res->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_t.res->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

void VulkanBackend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects,
                         uint32_t dst_points) {
    StartVrFrame();
    for (uint32_t view=0;view<Views();view++) {
        EyeScope scope(View(view)); CopyOne(src,dst,count,src_rects,dst_points);
    }
}

void VulkanBackend::CopyOne(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects,
                            uint32_t dst_points) {
    PerfScope perf_copy{g_perf.copy};
    Target* src_t = FindTarget(src, false);
    if (cap_) {
        const char* from = "memory";
        if (src_t) from = src_t->drawn ? "target" : "idle target";
        fprintf(cap_, "%04u copy %08X %s to %08X\n", cap_i_++, src.data, from, dst.data);
    }
    // pixels the CPU made: the copy happens in memory, textures and targets pick it up from there. The left eye's
    // pass makes it and uploads it into every layer; a scope's own target takes the upload too
    if (!src_t || !src_t->drawn) {
        if (g_vr_eye == kEyeRight) return;
        if (g_vr_eye == kEyeScope) {
            if (Target* target = FindTarget(dst,false)) UploadTarget(*target,dst);
            return;
        }
        if (!CopySurfaceMemory(src, dst, count, src_rects, dst_points)) {
            LOG_FIRST(8, "vulkan: CopyRects %08X to %08X skipped", src.data, dst.data);
        } else if (Target* dst_t = FindTarget(dst, false)) {
            UploadTarget(*dst_t, dst);
        }
        return;
    }
    Target* dst_t = EnsureTarget(dst, false);
    if (!dst_t || src_t == dst_t) return;
    Image* from = Flat(*src_t);
    if (!from) return;
    CopyList l{.count = count, .src_rects = src_rects, .dst_points = dst_points};
    if (src_t->fmt != dst_t->fmt || Ms(*dst_t) > 1) {
        // formats differ, or a multisampled target takes no copy: drawn across
        CopyByDraw(*src_t, from, *dst_t, l);
        return;
    }
    CopyByRegion(*src_t, from, *dst_t, l);
    if (cap_) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_copy_%08X", cap_i_, dst_t->data);
        CapSave(*dst_t, name, dst_t->range);
    }
}

// HDR10 when the window's display has HDR headroom (SDL reads it from the compositor's preferred image description)
// and the surface takes PQ over BT.2020; the peak is the headroom over SDR white. XBE_HDR_PAPER_NITS and
// XBE_HDR_PEAK_NITS override what the compositor tells
void VulkanBackend::UpdateHdrDisplay() {
    if (!surface_) {
        hdr_display_ = game::g_hdr_display = false;
        return;
    }
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, formats.data());
    bool pq = std::any_of(formats.begin(), formats.end(), [](const VkSurfaceFormatKHR& f) {
        return f.format == kHdr10Format && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
    });
#ifdef _WIN32
    // no HDR output on Windows: only the Linux path below reads the display's HDR headroom
    bool headroom_on = false;
    float headroom = 1.0f;
#else
    SDL_PropertiesID props = SDL_GetWindowProperties(static_cast<SDL_Window*>(app::Window()));
    bool headroom_on = SDL_GetBooleanProperty(props, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
    float headroom = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f);
#endif
    auto nits = [](const char* var, float fallback) {
        const char* v = std::getenv(var);
        float f = v ? float(std::atof(v)) : 0.0f;
        return f > 0 ? f : fallback;
    };
    paper_nits_ = nits("XBE_HDR_PAPER_NITS", kDefaultPaperNits);
    float peak = headroom > 1 ? paper_nits_ * headroom : kDefaultPeakNits;
    peak_nits_ = std::min(nits("XBE_HDR_PEAK_NITS", peak), kMaxPeakNits);
    bool hdr = pq && headroom_on;
    static bool logged = false;
    if (hdr != hdr_display_ || !logged) {
        logged = true;
        LOGR("Display HDR: %s, peak %.0f nits, SDR white %.0f nits", hdr ? "on" : "off", peak_nits_, paper_nits_);
    }
    hdr_display_ = hdr;
    game::g_hdr_display = hdr_display_;
}

void VulkanBackend::DestroySwapchainImages() {
    for (VkSemaphore s : rendered_) vkDestroySemaphore(dev_, s, nullptr);
    rendered_.clear();
    for (auto& b : bb_) {
        if (b && b->view) vkDestroyImageView(dev_, b->view, nullptr);
        if (b) b->view = b->attach = VK_NULL_HANDLE;
    }
    bb_.clear();
}

// false when the surface takes no swap chain in that format; the old one is replaced either way
bool VulkanBackend::CreateSwapchain(uint32_t w, uint32_t h, bool hdr) {
    if (!surface_) {
        // no window: frames that are drawn and copied to the headset's screen, and never shown
        if (hdr) return false;
        DestroySwapchainImages();
        for (uint32_t i = 0; i < kFrames; i++) {
            ImageRef img = CreateImage(kBgra, w, h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            if (!img) return false;
            bb_.push_back(img);
        }
        swap_fmt_ = kBgra;
        bb_w_ = w;
        bb_h_ = h;
        swap_dirty_ = false;
        return true;
    }
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps);
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, formats.data());
    VkSurfaceFormatKHR want = hdr ? VkSurfaceFormatKHR{kHdr10Format, VK_COLOR_SPACE_HDR10_ST2084_EXT}
                                  : VkSurfaceFormatKHR{kBgra, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    bool found = std::any_of(formats.begin(), formats.end(), [&](const VkSurfaceFormatKHR& f) {
        return f.format == want.format && f.colorSpace == want.colorSpace;
    });
    if (!found) return false;
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &n, modes.data());
    auto has = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
    // without vsync the frame shows at once, torn, as D3D12's ALLOW_TEARING; mailbox when the window system has no
    // immediate mode
    present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_ && has(VK_PRESENT_MODE_IMMEDIATE_KHR)) present_mode_ = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (!vsync_ && has(VK_PRESENT_MODE_MAILBOX_KHR)) present_mode_ = VK_PRESENT_MODE_MAILBOX_KHR;
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = std::clamp(w, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!extent.width || !extent.height) return false;  // minimized
    uint32_t count = std::max<uint32_t>(caps.minImageCount, kFrames);
    if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = count;
    ci.imageFormat = want.format;
    ci.imageColorSpace = want.colorSpace;
    ci.imageExtent = extent;
    ci.imageArrayLayers = 1;
    // copied out for the headset's screen where the surface allows it
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                            : VkCompositeAlphaFlagBitsKHR(caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha);
    ci.presentMode = present_mode_;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swap_;
    VkSwapchainKHR swap = VK_NULL_HANDLE;
    VkResult r = vkCreateSwapchainKHR(dev_, &ci, nullptr, &swap);
    DestroySwapchainImages();
    if (swap_) vkDestroySwapchainKHR(dev_, swap_, nullptr);
    swap_ = swap;
    if (r != VK_SUCCESS) {
        LOGE("vulkan: no swap chain (%d)", int(r));
        return false;
    }
    vkGetSwapchainImagesKHR(dev_, swap_, &n, nullptr);
    std::vector<VkImage> images(n);
    vkGetSwapchainImagesKHR(dev_, swap_, &n, images.data());
    for (VkImage image : images) {
        auto img = std::make_shared<Image>();
        img->image = image;
        img->format = want.format;
        img->w = extent.width;
        img->h = extent.height;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = want.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(dev_, &vi, nullptr, &img->view));
        img->attach = img->view;
        bb_.push_back(img);
        VkSemaphore s = VK_NULL_HANDLE;
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(dev_, &si, nullptr, &s));
        rendered_.push_back(s);
    }
    swap_fmt_ = want.format;
    bb_w_ = extent.width;
    bb_h_ = extent.height;
    swap_dirty_ = false;
    if (hdr && hdr_ext_) {
        // BT.2020 primaries, D65, the peak the frame is stretched to
        auto set_hdr = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(vkGetDeviceProcAddr(dev_, "vkSetHdrMetadataEXT"));
        VkHdrMetadataEXT md{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
        md.displayPrimaryRed = {0.708f, 0.292f};
        md.displayPrimaryGreen = {0.170f, 0.797f};
        md.displayPrimaryBlue = {0.131f, 0.046f};
        md.whitePoint = {0.3127f, 0.3290f};
        md.maxLuminance = peak_nits_;
        md.minLuminance = 0.001f;
        md.maxContentLightLevel = peak_nits_;
        md.maxFrameAverageLightLevel = paper_nits_;
        if (set_hdr) set_hdr(dev_, 1, &swap_, &md);
    }
    return true;
}

// the window's size, HDR or vsync changed: the swap chain made again, once the GPU is done with the old one
void VulkanBackend::ResizeSwap() {
    app::Mode px = WindowPixels();
    bool hdr = !xr_ && hdr_display_ && game::Opt().hdr_output;
    bool vsync = !xr_ && app::Get().vsync;
    bool same = px.width == bb_w_ && px.height == bb_h_ && hdr == hdr_want_ && vsync == vsync_;
    if (same && !swap_dirty_ && (swap_ || (!surface_ && !bb_.empty()))) return;
    Flush();
    vkQueueWaitIdle(queue_);
    hdr_want_ = hdr;
    vsync_ = vsync;
    hdr_out_ = hdr && CreateSwapchain(px.width, px.height, true);
    if (!hdr_out_) CreateSwapchain(px.width, px.height, false);
    if (hdr && !hdr_out_) LOGR("Display HDR: the swap chain can't show HDR10, SDR it is");
}

// the next swap chain image; false when there is none to draw (minimized, or the chain is out of date)
bool VulkanBackend::Acquire(uint32_t& index) {
    if (!surface_ && !bb_.empty()) {
        index = uint32_t(presents_ % bb_.size());
        return true;
    }
    if (!swap_) return false;
    VkResult r = vkAcquireNextImageKHR(dev_, swap_, UINT64_MAX, CurrentFrame().acquired, VK_NULL_HANDLE, &index);
    if (r == VK_SUBOPTIMAL_KHR) swap_dirty_ = true;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) swap_dirty_ = true;
    return r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
}

void VulkanBackend::DrawFrame(Target* t, uint32_t bi, EyeImage mirror, int mirror_eye) {
    EyeImage frame = PrepareShownFrame(t, mirror);
    Image& bb = *bb_[bi];
    // the last frame's picture is not kept
    bb.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    // without its targets an HDR10 back buffer stays black: the SDR pipelines don't match its format
    if (!hdr_out_) {
        DrawSdrFrame(frame, &bb, mirror_eye);
    } else if (EnsureOutTargets()) {
        DrawHdrFrame(frame, &bb, mirror_eye);
    } else {
        Transition(bb, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue black{};
        black.float32[3] = 1;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cl_, bb.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    }
    Transition(bb, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
}

// Each eye's picture with the scope's laid on its eyepiece (kScopeHlsl), in scope_out_; eyes then names those.
bool VulkanBackend::CompositeScope(const Surface& front, EyeImage (&eyes)[2]) {
    Image* picture = nullptr;
    {
        EyeScope scope(kEyeScope);
        if (Target* t = FindTarget(front, false)) picture = Flat(*t);
    }
    if (!picture) return false;
    auto smooth = [](float a, float b, float x) {
        float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3 - 2 * t);
    };
    vr::Quat to_lens = vr::Conjugate(scope_.eyepiece.rotation);
    for (int i = 0; i < 2; i++) {
        Image* src = eyes[i].image;
        if (!src) continue;
        ImageRef& out = scope_out_[i];
        if (!out || out->w != src->w || out->h != src->h || out->format != src->format) {
            Release(std::move(out));
            out = CreateImage(src->format, src->w, src->h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            if (!out) return false;
        }
        const vr::Eye& eye = vr_eyes_[i];
        vr::Vec3 at = vr::Rotate(to_lens, eye.pose.position - scope_.eyepiece.position);
        vr::Vec3 axes[3];
        for (int k = 0; k < 3; k++) axes[k] = vr::Rotate(to_lens, vr::Rotate(eye.pose.rotation, {k == 0 ? 1.f : 0, k == 1 ? 1.f : 0, k == 2 ? 1.f : 0}));
        // A real scope's exit pupil: the picture darkens as the eye leaves the axis or backs away from the lens.
        float bright = (1 - smooth(.008f, .025f, std::hypot(at.x, at.y))) * vr::ScopeEyeRelief(at.z);
        const float p[20] = {std::tan(eye.left), std::tan(eye.right), std::tan(eye.up), std::tan(eye.down),
                             at.x, at.y, at.z, scope_.radius,
                             axes[0].x, axes[0].y, axes[0].z, scope_.apparent,
                             axes[1].x, axes[1].y, axes[1].z, bright,
                             axes[2].x, axes[2].y, axes[2].z, 0};
        Image* const sources[3] = {src, picture, nullptr};
        if (!Pass(kScopeHlsl, "vs", "ps", src->format, out.get(), src->w, src->h, sources, p, -1, 20, eyes[i].layer,
                  true))
            return false;
        eyes[i] = {out.get(), 0};
    }
    return true;
}

// what the frame shows: the target made readable, SMAA's blend of it when that is on
VulkanBackend::EyeImage VulkanBackend::PrepareShownFrame(Target* t, EyeImage frame) {
    if (!frame.image && t) frame = {Flat(*t), 0};
    if (!frame.image) return {};
    Transition(*frame.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (game::Opt().smaa) {
        if (Image* aa = Smaa(frame)) return {aa, 0};
    }
    return frame;
}

// src readable: SMAA's blend of it, null when it can't run
Image* VulkanBackend::Smaa(EyeImage src) {
    static const std::string hlsl = std::string(kSmaaConfig) + kSmaaHlsl + kSmaaPasses;
    if (!EnsureSmaaLookups()) return nullptr;
    if (!EnsureSmaaTargets(src.image->format, src.image->w, src.image->h)) return nullptr;
    if (!DrawSmaaPasses(src, hlsl.c_str())) return nullptr;
    return smaa_[2].get();
}

bool VulkanBackend::EnsureSmaaLookups() {
    // smaa_textures.h: area 160 x 560 in two channels, search 64 x 16 in one
    constexpr SmaaLookup area{VK_FORMAT_R8G8_UNORM, 160, 560, 2, kSmaaArea};
    constexpr SmaaLookup search{VK_FORMAT_R8_UNORM, 64, 16, 1, kSmaaSearch};
    static_assert(sizeof(kSmaaArea) == area.w * area.h * area.bpp);
    static_assert(sizeof(kSmaaSearch) == search.w * search.h * search.bpp);
    if (smaa_lut_[1]) return true;
    smaa_lut_[0] = CreateLookupTexture(area);
    smaa_lut_[1] = CreateLookupTexture(search);
    if (!smaa_lut_[0] || !smaa_lut_[1]) {
        smaa_lut_[0].reset();
        smaa_lut_[1].reset();
        return false;
    }
    return true;
}

// a lookup texture filled from l's data, left readable
ImageRef VulkanBackend::CreateLookupTexture(const SmaaLookup& l) {
    ImageRef r = CreateImage(l.fmt, l.w, l.h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (!r) return nullptr;
    uint32_t row = l.w * l.bpp;
    Alloc a = Upload(uint64_t(row) * l.h, 16);
    std::memcpy(a.cpu, l.data, size_t(row) * l.h);
    Transition(*r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c{};
    c.bufferOffset = a.off;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {l.w, l.h, 1};
    vkCmdCopyBufferToImage(cl_, a.buffer, r->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    Transition(*r, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return r;
}

// SMAA's own targets: edges, then blend weights, then the blended frame in the frame's format
constexpr VkFormat kSmaaEdgeFormat = VK_FORMAT_R8G8_UNORM;
constexpr VkFormat kSmaaWeightFormat = VK_FORMAT_R8G8B8A8_UNORM;

bool VulkanBackend::EnsureSmaaTargets(VkFormat fmt, uint32_t w, uint32_t h) {
    if (smaa_[2] && smaa_w_ == w && smaa_h_ == h && smaa_fmt_ == fmt) return true;
    smaa_w_ = smaa_h_ = 0;
    const VkFormat f[kSmaaTargets] = {kSmaaEdgeFormat, kSmaaWeightFormat, fmt};
    for (int i = 0; i < kSmaaTargets; i++) {
        Release(std::move(smaa_[i]));
        smaa_[i] = CreateImage(f[i], w, h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                               VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        if (!smaa_[i]) {
            for (auto& r : smaa_) Release(std::move(r));
            return false;
        }
    }
    smaa_w_ = w;
    smaa_h_ = h;
    smaa_fmt_ = fmt;
    LOGI("vulkan: SMAA %ux%u", w, h);
    return true;
}

// edges, blend weights, then the blend of src into smaa_[2], left readable
bool VulkanBackend::DrawSmaaPasses(EyeImage src, const char* hlsl) {
    // edge detection discards where there is no edge, so the edges and weights start clear each frame
    for (int i = 0; i < 2; i++) {
        smaa_[i]->clear_color = {};
        smaa_[i]->clear_color_mask = 1;
    }
    uint32_t w = src.image->w, h = src.image->h;
    float p[8] = {1.0f / w, 1.0f / h, float(w), float(h)};
    Image* const edges[3] = {src.image, nullptr, nullptr};
    if (!Pass(hlsl, "vs_edges", "smaa_edges", kSmaaEdgeFormat, smaa_[0].get(), w, h, edges, p, -1, 8, src.layer))
        return false;
    Image* const weights[3] = {smaa_[0].get(), smaa_lut_[0].get(), smaa_lut_[1].get()};
    if (!Pass(hlsl, "vs_weights", "smaa_weights", kSmaaWeightFormat, smaa_[1].get(), w, h, weights, p, -1)) return false;
    Image* const blend[3] = {src.image, smaa_[1].get(), nullptr};
    if (!Pass(hlsl, "vs_blend", "smaa_blend", src.image->format, smaa_[2].get(), w, h, blend, p, -1, 8, src.layer, true))
        return false;
    Transition(*smaa_[2], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return true;
}

void VulkanBackend::DrawSdrFrame(EyeImage frame, Image* bb, int mirror_eye) {
    bb->clear_color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    bb->clear_color_mask = 1;
    SetAttachments(bb, nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    if (frame.image) BlitFrame(frame, kBgra, mirror_eye);
    RenderUi();
}

bool VulkanBackend::EnsureOutTargets() {
    if (out_[kOutFrame] && out_[kOutPanel] && out_w_ == bb_w_ && out_h_ == bb_h_) return true;
    out_w_ = bb_w_;
    out_h_ = bb_h_;
    const VkFormat fmt[kOutTargets] = {kOutFrameFormat, kBgra};
    for (int i = 0; i < kOutTargets; i++) {
        Release(std::move(out_[i]));
        out_[i] = CreateImage(fmt[i], bb_w_, bb_h_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                        VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        if (!out_[i]) {
            LOGE("vulkan: no %ux%u HDR10 output target", bb_w_, bb_h_);
            return false;
        }
    }
    return true;
}

// frame and panel into their own targets, then both into the back buffer as HDR10, panel at SDR white
void VulkanBackend::DrawHdrFrame(EyeImage frame, Image* bb, int mirror_eye) {
    for (int i = 0; i < kOutTargets; i++) {
        out_[i]->clear_color = {};
        out_[i]->clear_color_mask = 1;
    }
    SetAttachments(out_[kOutFrame].get(), nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    if (frame.image) BlitFrame(frame, kOutFrameFormat, mirror_eye);
    SetAttachments(out_[kOutPanel].get(), nullptr);
    RenderUi();
    Image* const src[3] = {out_[kOutFrame].get(), out_[kOutPanel].get(), nullptr};
    float p[8] = {paper_nits_, peak_nits_, 0, 0};
    Pass(kHdrHlsl, "vs", "hdr10", kHdr10Format, bb, bb_w_, bb_h_, src, p, -1, 8, 0, true);
}

// the frame letterboxed to the game's aspect into the bound target, or cropped to 1:1 frustum aspect for VR mirror
void VulkanBackend::BlitFrame(EyeImage frame, VkFormat rtv, int mirror_eye) {
    float w = float(bb_w_);
    float h = float(bb_h_);
    if (mirror_eye >= 0 && mirror_eye < 2 && w > 0 && h > 0) {
        const vr::Eye& eye = vr_eyes_[size_t(mirror_eye)];
        float l = std::tan(eye.left), r = std::tan(eye.right), u = std::tan(eye.up), d = std::tan(eye.down);
        float uv[4] = {0, 0, 1, 1};
        float target_aspect = w / h;
        if (r - l > 0.01f && u - d > 0.01f && l < 0.0f && r > 0.0f && d < 0.0f && u > 0.0f) {
            float max_hx = std::min(-l, r);
            float max_hy = std::min(u, -d);
            float hx = max_hx, hy = hx / target_aspect;
            if (hy > max_hy) {
                hy = max_hy;
                hx = hy * target_aspect;
            }
            uv[0] = (-hx - l) / (r - l);
            uv[1] = (u - hy) / (u - d);
            uv[2] = (2.0f * hx) / (r - l);
            uv[3] = (2.0f * hy) / (u - d);
        }
        SetViewport(0, 0, w, h);
        SetScissor({0, 0, int32_t(bb_w_), int32_t(bb_h_)});
        Blit(frame.image, uv, {.gamma = gamma_, .rtv = rtv, .layer = frame.layer});
        return;
    }
    float aspect = game::Aspect();
    float vw = std::min(w, h * aspect);
    float vh = vw / aspect;
    float uv[4] = {0, 0, 1, 1};
    SetViewport((w - vw) / 2, (h - vh) / 2, vw, vh);
    SetScissor({0, 0, int32_t(bb_w_), int32_t(bb_h_)});
    Blit(frame.image, uv, {.gamma = gamma_, .rtv = rtv, .layer = frame.layer});
}

// the panel over the bound target; ImGui binds its own pipeline and viewport
void VulkanBackend::RenderUi() {
    std::lock_guard lock(app::UiLock());
    ImGui_ImplVulkan_NewFrame();
    UiFrame();
    ImGui::NewFrame();
    if (app::kGame.ui) app::kGame.ui(fps_);
    ImGui::Render();
    ImDrawData* dd = ImGui::GetDrawData();
    if (!dd || !dd->CmdListsCount) return;
    EnsureRendering();
    ImGui_ImplVulkan_RenderDrawData(dd, cl_);
    recorded_ = {};
}


void VulkanBackend::StartCapture() {
    std::time_t now = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%H%M%S", std::localtime(&now));
    std::error_code ec;
    cap_dir_ = std::filesystem::weakly_canonical(app::ExeDir() / diag::CaptureDir() / stamp, ec);
    std::filesystem::create_directories(cap_dir_, ec);
    cap_ = OpenFile(cap_dir_ / "frame.txt", "w");
    cap_i_ = cap_rt_ = 0;
    cap_seen_.clear();
    cap_sh_.clear();
}

// ramp_ holds the red, green and blue ramps, 256 entries each
constexpr int kRampRed = 0;
constexpr int kRampGreen = 256;
constexpr int kRampBlue = 512;

void VulkanBackend::UploadGammaRamp() {
    constexpr uint32_t kRampBytes = 256 * 4;  // one BGRA texel per ramp entry
    ramp_dirty_ = false;
    Alloc a = Upload(kRampBytes, 16);
    bool identity = true;
    for (int i = 0; i < 256; i++) {
        uint8_t* p = a.cpu + i * 4;
        p[0] = ramp_[kRampBlue + i];
        p[1] = ramp_[kRampGreen + i];
        p[2] = ramp_[kRampRed + i];
        p[3] = 255;
        identity &= ramp_[kRampRed + i] == i && ramp_[kRampGreen + i] == i && ramp_[kRampBlue + i] == i;
    }
    gamma_ = !identity;
    Transition(*lut_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    Transition(*lut_srgb_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c{};
    c.bufferOffset = a.off;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {256, 1, 1};
    vkCmdCopyBufferToImage(cl_, a.buffer, lut_->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    vkCmdCopyBufferToImage(cl_, a.buffer, lut_srgb_->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

void VulkanBackend::ReleaseOldTextures() {
    constexpr uint64_t kSweepEvery = 60;    // presents between sweeps
    constexpr size_t kTexturesKept = 2048;  // no sweep below this many
    constexpr uint64_t kIdleFrames = 600;
    // textures unused for ten seconds go, levels stream theirs in and out
    if (presents_ % kSweepEvery != 0 || textures_.size() <= kTexturesKept) return;
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (it->second.frame + kIdleFrames < presents_) {
            std::fill(std::begin(last_guest_tex_), std::end(last_guest_tex_), nullptr);
            Release(std::move(it->second.res));
            it = textures_.erase(it);
        } else {
            ++it;
        }
    }
}

void VulkanBackend::ResetFrame() {
    Frame& f = CurrentFrame();
    if (f.fence && CompletedFence() < f.fence) {
        auto perf_wait = PerfNow();
        WaitFence(f.fence);
        g_perf.wait += PerfMs(perf_wait);
    }
    if (f.fence) CollectFrameTimestamps(f);
    vkResetCommandPool(dev_, f.pool, 0);
    f.garbage.clear();
    f.garbage_buffers.clear();
    f.used = 0;
    cl_ = f.cmd;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cl_, &bi);
    Begin();
    BeginFrameTimestamps();
}

void VulkanBackend::CountFps() {
    fps_n_++;
    auto now = std::chrono::steady_clock::now();
    double el = std::chrono::duration<double>(now - fps_t_).count();
    if (el >= 0.5) {
        fps_ = fps_n_ / el;
        game::g_fps = float(fps_);
        fps_n_ = 0;
        fps_t_ = now;
    }
}

void LogPerf() {
    static PerfClock::time_point perf_start = PerfClock::now();
    static uint64_t perf_frames = 0;
    perf_frames++;
    double el = PerfMs(perf_start);
    if (el >= 1000.0) {
        Perf& p = g_perf;
        double n = double(perf_frames);
        double host = p.draw + p.clear + p.copy + p.present + p.sync;
        LOGR("perf: %.1f fps %.2f ms/frame | host %.2f (draw %.2f: assemble %.2f bind %.2f [check %.2f, upload %.2f] "
             "pso %.2f const %.2f desc %.2f geom %.2f compile %.2f; clear %.2f copy %.2f sync %.2f present %.2f [swap %.2f wait %.2f]) other %.2f",
             n * 1000.0 / el, el / n, host / n, p.draw / n, p.assemble / n, p.bind / n, p.sig / n, p.texup / n,
             p.pso / n, p.consts / n, p.desc / n, p.geom / n, p.compile / n, p.clear / n, p.copy / n, p.sync / n,
             p.present / n, p.swap / n, p.wait / n, (el - host) / n);
        LOGR("perf: title thread per frame: recording %.2f ms, waiting %.2f ms (%.1f waits: read-back %.2f resource %.2f fence %.2f "
             "flush %.2f copy %.2f, next frame %.2f) | read-backs waited for: %.1f lock, %.1f NOOVERWRITE",
             g_perf_capture_ns.exchange(0) / n / 1e6, g_perf_wait_ns.exchange(0) / n / 1e6,
             g_perf_waits.exchange(0) / n, g_perf_wait_kind_ns[0].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[1].exchange(0) / n / 1e6, g_perf_wait_kind_ns[2].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[3].exchange(0) / n / 1e6, g_perf_wait_kind_ns[4].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[5].exchange(0) / n / 1e6, g_perf_sync_block.exchange(0) / n,
             g_perf_sync_late.exchange(0) / n);
        LOGR("perf: per frame %.0f draws (%.0f raw) %.0fk verts %.1f MB upload %.1f overflow | %.0f checks %.2f MB hashed | %.1f tex uploads "
             "%.2f MB, %.1f new tex, %.1f new targets, %.1f target uploads, %.1f shrinks, %.1f read-backs %.1f late | %llu shaders %llu psos this second",
             p.draws / n, p.raw / n, p.verts / n / 1000.0, p.upload / n / 1048576.0, p.overflow / n, p.sigs / n,
             p.sig_bytes / n / 1048576.0, p.texups / n, p.texup_bytes / n / 1048576.0, p.newtex / n,
             p.targets / n, p.rtups / n, p.shrinks / n, p.syncs / n, p.lates / n,
             (unsigned long long)p.shaders, (unsigned long long)p.psos);
        if (p.gpu_frames || p.passes) {
            double gn = p.gpu_frames ? double(p.gpu_frames) : 1.0;
            double accounted = p.gpu_pass[0] + p.gpu_pass[1] + p.gpu_pass[2] + p.gpu_pass[3];
            double other = std::max(0.0, p.gpu_total - accounted);
            LOGR("perf: gpu %.2f ms (scene_z %.2f scene_c %.2f subres %.2f present %.2f other %.2f) | "
                 "passes %.1f | color L/C/D %.1f/%.1f/%.1f depth L/C/D %.1f/%.1f/%.1f | "
                 "barriers %.1f feedbacks %.1f copies %.1f flushes %.1f | vsc_hit %.0f dc_hit %.0f desc_w %.0f vb_hit %.0f (%.1f MB)",
                 p.gpu_total / gn, p.gpu_pass[0] / gn, p.gpu_pass[1] / gn, p.gpu_pass[2] / gn,
                 p.gpu_pass[3] / gn, other / gn, p.passes / n,
                 p.c_load / n, p.c_clear / n, p.c_discard / n,
                 p.d_load / n, p.d_clear / n, p.d_discard / n,
                 p.transitions / n, p.feedbacks / n, p.copies / n, p.clear_flushes / n,
                 p.vsc_hits / n, p.dc_hits / n, p.desc_writes / n,
                 p.vb_hits / n, p.vb_saved / n / 1048576.0);
        }
        g_perf = Perf{};
        perf_start = PerfClock::now();
        perf_frames = 0;
    }
}

// the frame's commands, then the swap chain image they drew to the screen
void VulkanBackend::SubmitPresent(bool drawn, uint32_t bi) {
    // an offscreen frame was not acquired from a swap chain and is not presented
    bool acquired = drawn && swap_;
    EndRendering();
    EndFrameTimestamps();
    vkEndCommandBuffer(cl_);
    uint64_t value = ++fence_value_;
    uint64_t values[2] = {value, 0};
    VkSemaphore signal[2] = {fence_, acquired ? rendered_[bi] : VK_NULL_HANDLE};
    VkTimelineSemaphoreSubmitInfo ts{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    uint64_t wait_value = 0;
    ts.waitSemaphoreValueCount = acquired ? 1 : 0;
    ts.pWaitSemaphoreValues = &wait_value;
    ts.signalSemaphoreValueCount = acquired ? 2 : 1;
    ts.pSignalSemaphoreValues = values;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, &ts};
    si.waitSemaphoreCount = acquired ? 1 : 0;
    si.pWaitSemaphores = &CurrentFrame().acquired;
    si.pWaitDstStageMask = &stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cl_;
    si.signalSemaphoreCount = acquired ? 2 : 1;
    si.pSignalSemaphores = signal;
    VK_CHECK(vkQueueSubmit(queue_, 1, &si, VK_NULL_HANDLE));
    CurrentFrame().fence = fence_value_;
    if (!acquired) return;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &rendered_[bi];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swap_;
    pi.pImageIndices = &bi;
    VkResult r = vkQueuePresentKHR(queue_, &pi);
    if (r == VK_SUBOPTIMAL_KHR || r == VK_ERROR_OUT_OF_DATE_KHR) swap_dirty_ = true;
}

void VulkanBackend::Present(const Surface& front) {
    PerfScope perf_present{g_perf.present};
    in_present_ = true;
    StartVrFrame();
    if (cap_) {
        FinishCapture(front);
    } else if (g_capture.exchange(false) && CaptureOn()) {
        StartCapture();
    }
    if (presents_ % 60 == 0) UpdateHdrDisplay();
    ResizeSwap();
    Target* t = EnsureTarget(front, false);
    if (t && LatchCpuWrite(*t)) UploadTarget(*t, front);
    if (ramp_dirty_) UploadGammaRamp();
    Transition(*lut_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(*lut_srgb_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // each eye's finished picture, its layer of the frame, with the scope's on its eyepiece while an eye is at it
    EyeImage eyes[2] = {};
    if (stereo_frame_) if (Target* target = FindTarget(front,false)) if (Image* image = Flat(*target)) {
        eyes[0] = {image, 0};
        eyes[1] = {image, 1};
    }
    if (scope_frame_) CompositeScope(front, eyes);
    if (xr_ && stereo_frame_) {
        for (uint32_t eye = 0; eye < 2; eye++) {
            Image* src = eyes[eye].image;
            if (!src) continue;
            vr::OpenXR::SwapchainImage dst = xr_->AcquireEyeTarget(int(eye));
            if (!dst.image) continue;
            bool same_channels = dst.srgb
                ? ((src->format == VK_FORMAT_B8G8R8A8_UNORM && dst.format == VK_FORMAT_B8G8R8A8_SRGB) ||
                   (src->format == VK_FORMAT_R8G8B8A8_UNORM && dst.format == VK_FORMAT_R8G8B8A8_SRGB))
                : src->format == dst.format;
            if (!gamma_ && src->w == dst.width && src->h == dst.height && same_channels) {
                Transition(*src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                xr_->CopyEye(int(eye), cl_, src->image, src->format, LayerOf(*src, eyes[eye].layer), src->w, src->h);
            } else if (dst.view) {
                // Render directly into the OpenXR swapchain image (with gamma LUT, scaling, and sRGB encoding in one pass),
                // avoiding both eye_ramp_ and OpenXR's staging+blit double copy.
                Image target{};
                target.image = dst.image;
                target.view = target.attach = dst.view;
                target.format = dst.format;
                target.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
                target.layout = VK_IMAGE_LAYOUT_UNDEFINED;
                target.w = dst.width;
                target.h = dst.height;
                SetBlitTarget(&target, dst.width, dst.height);
                att_discard_color_ = true;
                const float uv[4] = {0, 0, 1, 1};
                Blit(src, uv, {.gamma = gamma_, .linear_out = dst.srgb, .rtv = dst.format, .layer = eyes[eye].layer});
                EndRendering();
                SetAttachments(nullptr, nullptr);
                xr_->MarkEyeCopied(int(eye));
            } else {
                Transition(*src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                xr_->CopyEye(int(eye), cl_, src->image, src->format, LayerOf(*src, eyes[eye].layer), src->w, src->h);
            }
        }
    }

    // A headless build (Quest) uses bb_ only to feed the virtual screen: in stereo play nothing reads or presents it.
    uint32_t bi = 0;
    bool acquired = (surface_ || !stereo_frame_) && Acquire(bi);
    if (acquired) {
        static const int mirror_eye_index = [] {
            const char* eye = std::getenv("BLACK_VR_MIRROR_EYE");
            return (eye && std::strcmp(eye, "left") == 0) ? 0 : 1;
        }();
        bool vr_mirror = xr_ && stereo_frame_ && eyes[mirror_eye_index].image;
        DrawFrame(t, bi, vr_mirror ? eyes[mirror_eye_index] : EyeImage{}, vr_mirror ? mirror_eye_index : -1);
        if (vr::Replaying() && stereo_frame_) {
            // the two eyes side by side in the window
            Image& output = *bb_[bi];
            Transition(output, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            for (uint32_t eye = 0; eye < 2; eye++) {
                Image* image = eyes[eye].image;
                if (!image) continue;
                Transition(*image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                VkImageBlit blit{};
                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, LayerOf(*image, eyes[eye].layer), 1};
                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                blit.srcOffsets[1] = {int32_t(image->w), int32_t(image->h), 1};
                blit.dstOffsets[0] = {int32_t(eye * output.w / 2), 0, 0};
                blit.dstOffsets[1] = {int32_t((eye + 1) * output.w / 2), int32_t(output.h), 1};
                vkCmdBlitImage(cl_, image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, output.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            }
            Transition(output, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        }
        if (xr_ && xr_->FrameOpen() && !stereo_frame_) {
            Transition(*bb_[bi], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            xr_->CopyScreen(cl_, bb_[bi]->image, bb_[bi]->format, bb_[bi]->w, bb_[bi]->h);
            Transition(*bb_[bi], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        }
    }
    BufferRef shot = acquired && stereo_frame_ ? RecordReplayShot(bi) : nullptr;
    present_fence_[presents_ % (kFrames + 1)].store(fence_value_ + 1);
    auto perf_swap = PerfNow();
    SubmitPresent(acquired, bi);
    in_present_ = false;
    if (xr_) xr_->EndFrame();
    vr_frame_started_ = false;
    g_perf.swap += PerfMs(perf_swap);
    if (shot) {
        WaitFence(fence_value_);
        SaveReplayShot(*shot);
    }

    presents_++;
    presents_seen_.store(presents_);
    frame_++;
    ReleaseOldTextures();
    ResetFrame();
    CountFps();
    if (diag::Perf()) LogPerf();
    ApplySettings();
}

void VulkanBackend::ApplySettings() {
    float want = app::RenderScale(guest_h_);
    uint32_t msaa = game::Opt().msaa;
    if (std::fabs(want - scale_) > 1e-4f || msaa != msaa_set_) {
        Flush();
        targets_.clear();
        late_.clear();
        SetScale(want);
        if (msaa != msaa_set_) {
            msaa_set_ = msaa;
            msaa_ = Samples(msaa_set_);
        }
        bound_rt_ = bound_ds_ = nullptr;
        SetAttachments(nullptr, nullptr);
    }
}


// the target resolved, then shrunk with o when it is not guest sized BGRA; res null on failure
VulkanBackend::CopySource VulkanBackend::PrepareCopySource(Target& t, const ShrinkOptions& o) {
    CopySource out{Flat(t), nullptr};
    if (!out.res) return out;
    if (t.w != t.gw || t.h != t.gh || t.fmt != kBgra) {
        out.down = Shrink(out.res, t.gw, t.gh, o);
        out.res = out.down.get();
    }
    if (out.res) Transition(*out.res, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    return out;
}

// the CPU reads a surface the GPU drew: bring the pixels back
void VulkanBackend::Sync(uint32_t data, uint32_t) {
    sync_epoch_++;
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end() || !it->second.drawn) return;
    PerfScope perf_sync{g_perf.sync};
    g_perf.syncs++;
    if (diag::Perf()) {
        LOG_FIRST(16, "perf: read-back of %08X (%ux%u guest, %ux%u host)", data, it->second.gw, it->second.gh,
                  it->second.w, it->second.h);
    }
    Target& t = it->second;
    // src.down, when there is one, stays alive until ReadBack is done
    CopySource src = PrepareCopySource(t, {});
    if (!src.res) return;
    std::vector<uint8_t> px;
    if (!ReadBack(src.res, t.gw, t.gh, px)) return;
    // color targets are 32 bit linear in guest memory, the pitch rounds to 64 bytes
    uint32_t pitch = GuestPitch(t.gw);
    uint8_t* guest = static_cast<uint8_t*>(kernel::HostPtr(data));
    for (uint32_t y = 0; y < t.gh; y++) std::memcpy(guest + size_t(y) * pitch, &px[size_t(y) * t.gw * 4], t.gw * 4);
    t.read = std::move(px);
    t.drawn = false;
    t.sig = MemSig(t.data, t.bytes);
}

// A NOOVERWRITE lock: the console reads whatever the GPU has finished, so a surface locked every frame gets the newest
// finished copy (a frame or two old) and the CPU never waits on the GPU; one locked now and then still waits in Sync
void VulkanBackend::SyncLate(uint32_t data) {
    if (!DeliverLate(data)) Sync(data, 0);
    RecordLate(data);
}

bool VulkanBackend::DeliverLate(uint32_t data) {
    std::lock_guard lock(late_lock_);
    auto it = late_.find(data);
    if (it == late_.end()) return false;
    Late& l = it->second;
    uint64_t done = CompletedFence();
    uint64_t now = presents_seen_.load();
    int best = -1;
    for (int i = 0; i < kFrames; i++) {
        bool finished = l.fence[i] && l.fence[i] <= done;
        bool recent = now - l.frame[i] <= uint64_t(kFrames) + 1;
        bool newest = best < 0 || l.fence[i] > l.fence[best];
        if (finished && recent && newest) best = i;
    }
    if (best < 0) {
        if (diag::Perf()) {
            LOG_FIRST(16, "perf: late %08X nothing finished: done %llu now %llu, slots %llu/%llu %llu/%llu %llu/%llu",
                      data, (unsigned long long)done, (unsigned long long)now, (unsigned long long)l.fence[0],
                      (unsigned long long)l.frame[0], (unsigned long long)l.fence[1], (unsigned long long)l.frame[1],
                      (unsigned long long)l.fence[2], (unsigned long long)l.frame[2]);
        }
        return false;
    }
    if (l.fence[best] > l.delivered) {
        const Buffer& rb = *l.rb[best];
        vmaInvalidateAllocation(vma_, rb.alloc, 0, VK_WHOLE_SIZE);
        uint32_t pitch = GuestPitch(l.gw);
        uint8_t* dst = static_cast<uint8_t*>(kernel::HostPtr(data));
        for (uint32_t y = 0; y < l.gh; y++) std::memcpy(dst + size_t(y) * pitch, rb.map + size_t(y) * l.gw * 4, l.gw * 4);
        l.delivered = l.fence[best];
    }
    return true;
}

// a slot set for another size: its buffers go with the frame
void VulkanBackend::ResetLate(Late& l, const Target& t) {
    for (auto& r : l.rb) {
        if (r) CurrentFrame().garbage_buffers.push_back(r);
    }
    Release(l.down);
    l = Late{};
    l.gw = t.gw;
    l.gh = t.gh;
}

// the target as a guest sized BGRA copy source, shrunk into l.down when it is not one already
Image* VulkanBackend::PrepareLateSource(Target& t, Late& l) {
    ShrinkOptions reuse{.into = l.down};
    CopySource src = PrepareCopySource(t, reuse);
    if (src.down) l.down = src.down;
    return src.res;
}

// src into the readback buffer of the slot, made on first use
void VulkanBackend::RecordLateCopy(Late& l, uint32_t slot, Image* src) {
    if (!l.rb[slot]) {
        l.rb[slot] = CreateBuffer(uint64_t(l.gw) * l.gh * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        if (!l.rb[slot]) return;
    }
    CopyImageToBuffer(src, l.rb[slot]->buffer, l.gw, l.gh);
    HostReadBarrier();
    l.fence[slot] = fence_value_ + 1;  // the next submit carries it
    l.frame[slot] = presents_;
    l.next = (slot + 1) % kFrames;
}

void VulkanBackend::RecordLate(uint32_t data) {
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end()) return;
    Target& t = it->second;
    PerfScope perf_sync{g_perf.sync};
    g_perf.lates++;
    // what DeliverLate or Sync left in guest memory is no CPU write to upload back
    t.sig = MemSig(t.data, t.bytes);
    t.read.clear();
    std::lock_guard lock(late_lock_);
    Late& l = late_[data];
    if (l.gw != t.gw || l.gh != t.gh) {
        if (diag::Perf()) LOG_FIRST(16, "perf: late %08X ring reset, %ux%u -> %ux%u", data, l.gw, l.gh, t.gw, t.gh);
        ResetLate(l, t);
    }
    // a copy for a later lock, unless the GPU is a whole ring behind
    uint32_t slot = l.next;
    if (l.fence[slot] > CompletedFence()) return;
    Image* src = PrepareLateSource(t, l);
    if (!src) return;
    RecordLateCopy(l, slot, src);
}

// filters src into a w x h BGRA target, new or o.into, left as a copy source
ImageRef VulkanBackend::Shrink(Image* src, uint32_t w, uint32_t h, const ShrinkOptions& o) {
    g_perf.shrinks++;
    ImageRef down = o.into;
    if (!down || down->w != w || down->h != h) {
        down = CreateImage(kBgra, w, h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                            VK_IMAGE_USAGE_SAMPLED_BIT);
        if (!down) return nullptr;
    }
    SetBlitTarget(down.get(), w, h);
    if (!rendering_) att_discard_color_ = true;
    float uv[4] = {0, 0, 1, 1};
    Blit(src, uv, {.alpha = true, .taps = o.taps, .mul = o.mul});
    Transition(*down, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    return down;
}

// a guest sized BGRA image into a buffer, rows packed
void VulkanBackend::CopyImageToBuffer(Image* src, VkBuffer dst, uint32_t w, uint32_t h) {
    Transition(*src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {std::min(w, src->w), std::min(h, src->h), 1};
    c.bufferRowLength = w;
    vkCmdCopyImageToBuffer(cl_, src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &c);
}

// a BGRA copy source to the CPU, rows packed; waits for the GPU
bool VulkanBackend::ReadBack(Image* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out) {
    BufferRef rb = CreateBuffer(uint64_t(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    if (!rb) return false;
    CopyImageToBuffer(res, rb->buffer, w, h);
    HostReadBarrier();
    Flush();
    vmaInvalidateAllocation(vma_, rb->alloc, 0, VK_WHOLE_SIZE);
    out.assign(rb->map, rb->map + size_t(w) * h * 4);
    return true;
}

// BMP file and info header: byte offsets of the fields CapSave writes
constexpr int kBmpHeaderBytes = 54;
constexpr int kBmpFileSize = 2;
constexpr int kBmpPixelOffset = 10;
constexpr int kBmpInfoSize = 14;
constexpr int kBmpWidth = 18;
constexpr int kBmpHeight = 22;  // negative: rows top down
constexpr int kBmpPlanes = 26;
constexpr int kBmpBitCount = 28;
constexpr int kBmpImageSize = 34;
constexpr uint32_t kBmpInfoBytes = 40;

void VulkanBackend::CapSave(const CapImage& img, const std::filesystem::path& file) {
    ImageRef down = Shrink(img.res, img.w, img.h, {.mul = img.mul});
    std::vector<uint8_t> px;
    if (!down || !ReadBack(down.get(), img.w, img.h, px)) return;
    FILE* f = OpenFile(file, "wb");
    if (!f) return;
    uint8_t hd[kBmpHeaderBytes] = {'B', 'M'};  // BITMAPFILEHEADER and BITMAPINFOHEADER, top down 32 bit
    auto put = [&](int o, uint32_t v) { std::memcpy(hd + o, &v, 4); };
    put(kBmpFileSize, kBmpHeaderBytes + uint32_t(px.size()));
    put(kBmpPixelOffset, kBmpHeaderBytes);
    put(kBmpInfoSize, kBmpInfoBytes);
    put(kBmpWidth, img.w);
    put(kBmpHeight, uint32_t(-int32_t(img.h)));
    hd[kBmpPlanes] = 1;
    hd[kBmpBitCount] = 32;
    put(kBmpImageSize, uint32_t(px.size()));
    fwrite(hd, 1, kBmpHeaderBytes, f);
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
}

// BLACK_VR_REPLAY_SHOTS=DIR: while a replay plays, the window (both eyes) every BLACK_VR_REPLAY_EVERY seconds of it
// (.1 by default) to DIR/<seconds into the recording>.bmp. The back buffer is copied with the frame and written once
// the GPU is past it.
BufferRef VulkanBackend::RecordReplayShot(uint32_t bi) {
    static const char* dir = std::getenv("BLACK_VR_REPLAY_SHOTS");
    static const double every = [] {
        const char* v = std::getenv("BLACK_VR_REPLAY_EVERY");
        return v ? std::max(.01, std::atof(v)) : .1;
    }();
    static double next = 0;
    double t = vr::ReplayTime();
    if (!dir || t < next || swap_fmt_ != kBgra) return nullptr;
    next = t + every;
    Image& bb = *bb_[bi];
    BufferRef b = CreateBuffer(uint64_t(bb.w) * bb.h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    if (!b) return nullptr;
    CopyImageToBuffer(&bb, b->buffer, bb.w, bb.h);
    HostReadBarrier();
    Transition(bb, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    return b;
}

void VulkanBackend::SaveReplayShot(const Buffer& b) {
    std::error_code ec;
    std::filesystem::path dir = std::getenv("BLACK_VR_REPLAY_SHOTS");
    std::filesystem::create_directories(dir, ec);
    char name[32];
    snprintf(name, sizeof(name), "%08.3f.bmp", vr::ReplayTime());
    vmaInvalidateAllocation(vma_, b.alloc, 0, VK_WHOLE_SIZE);
    FILE* f = OpenFile(dir / name, "wb");
    if (!f) return;
    uint32_t bytes = bb_w_ * bb_h_ * 4;
    uint8_t hd[kBmpHeaderBytes] = {'B', 'M'};
    auto put = [&](int o, uint32_t v) { std::memcpy(hd + o, &v, 4); };
    put(kBmpFileSize, kBmpHeaderBytes + bytes);
    put(kBmpPixelOffset, kBmpHeaderBytes);
    put(kBmpInfoSize, kBmpInfoBytes);
    put(kBmpWidth, bb_w_);
    put(kBmpHeight, uint32_t(-int32_t(bb_h_)));
    hd[kBmpPlanes] = 1;
    hd[kBmpBitCount] = 32;
    put(kBmpImageSize, bytes);
    fwrite(hd, 1, kBmpHeaderBytes, f);
    fwrite(b.map, 1, bytes, f);
    fclose(f);
}

// depth is shown as colour through its depth view
void VulkanBackend::CapSave(Target& t, const char* name, float mul) {
    Image* r = Flat(t);
    if (!r) return;
    CapSave({.res = r, .w = t.gw, .h = t.gh, .mul = mul}, name);
}

void VulkanBackend::CapStep(const Surface& rt) {
    uint32_t d = rt.header ? mem::VirtualFromPhysical(rt.data) : 0;
    if (d == cap_rt_) return;
    auto it = targets_.find(TargetMapKey(cap_rt_, false));
    if (cap_rt_ && it != targets_.end()) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_%08X", cap_i_, cap_rt_);
        CapSave(it->second, name, it->second.range);
    }
    auto z = targets_.find(TargetMapKey(cap_rt_, true));
    if (cap_rt_ && z != targets_.end()) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_%08X_z", cap_i_, cap_rt_);
        CapSave(z->second, name, 1);
    }
    cap_rt_ = d;
}

void VulkanBackend::FinishCapture(const Surface& front) {
    CapStep(Surface{});
    if (Target* f = FindTarget(front, false)) CapSave(*f, "final", f->range);
    for (auto& t : cap_tex_) {
        char name[32];
        snprintf(name, sizeof(name), "tex_%08X", t.data);
        CapSave({.res = t.res.get(), .w = t.w, .h = t.h}, name);
    }
    fclose(cap_);
    cap_ = nullptr;
    cap_tex_.clear();
    LOGI("vulkan: frame captured to %s", cap_dir_.c_str());
}

void VulkanBackend::SetGamma(const uint8_t* ramp) {
    std::memcpy(ramp_, ramp, sizeof(ramp_));
    ramp_dirty_ = true;
}

// the slot is not reused before the caller's wait: the title runs at most one present ahead
void VulkanBackend::WaitGpuFrame(uint64_t n) {
    uint64_t fence = present_fence_[n % (kFrames + 1)].load();
    if (fence > CompletedFence()) WaitFence(fence);
}

VulkanBackend* g_vulkan = nullptr;

}  // namespace

std::unique_ptr<Backend> CreateBackend() {
    auto backend = std::make_unique<VulkanBackend>();
    g_vulkan = backend.get();
    return backend;
}

void WaitGpuFrame(uint64_t n) {
    if (g_vulkan) g_vulkan->WaitGpuFrame(n);
}

}  // namespace gpu
