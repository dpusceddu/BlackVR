// 2D is drawn 640x480 and shown as wide as the output. The game narrows its Flash menus itself; what its own 2D
// layer draws gets x' = x * narrow + anchor * spare width: HUD parts by their component's anchor, the rest 4:3 in
// the middle.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "app/app.h"
#include "common/aspect.h"
#include "common/options.h"
#include "game/layout.h"
#include "game/vr.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"
#include "vr/body_hud.h"
#include "vr/types.h"
#include "vr/weapons.h"

using namespace kernel;
using namespace layout;

namespace {

constexpr uint32_t kAnchors = 0x2AD968;  // x, y share of the safe area per anchor id
constexpr uint32_t kAnchorSize = 8;
constexpr uint32_t kTaller = 0x2AD9BC;   // frame height the game gives the middle anchors on a widescreen
// return addresses
constexpr uint32_t kFromHud = 0x13C02F;
constexpr uint32_t kFromFlash = 0x121E82;
constexpr uint32_t kFromHost = 0xFFFFFFF0;
constexpr uint32_t kTitleFade = 0xD71A0;  // draw callback of the level title card's full screen rectangle
constexpr float kOff = -1;
constexpr float kCentre = 0.5f;

float g_anchor = kOff;
// In VR each HUD part keeps its size and comes this share of the way in from the screen's edges to its middle: the
// corners from 36 degrees off the middle to 20
constexpr float kHudPull = 0.5f;
float g_width = 640;
uint32_t g_hud = 0;  // the player's HUD while its list draws
float g_inset = 0;   // 640x480 pixels a sprite's uv is pulled in by at each edge
float g_height = 480;
// In VR, the HUD part being drawn moved toward the screen's middle, in pixels
struct Pull {
    float x = 0, y = 0;
    bool on = false;
};
Pull g_pull;
// The watch's two groups, health and ammunition: where each was drawn last before being moved, from its points, and
// the one being drawn. Stacked by these boxes, health over ammunition, each is centred whatever its frame
struct Box {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    bool Empty() const { return x0 > x1; }
};
Box g_drawing[2], g_drawn[2];
int g_group = -1;

// The game takes the screen's shape once at boot: its flag, the view and the Flash stage follow the output.
// View width: the game's 1 on 4:3 and 1.2 on 16:9, past that the 16:9 height of view is kept
void FollowOutput() {
    uint32_t display = R32(kDisplay);
    uint32_t ui = R32(kUi);
    if (!display) return;
    float k = game::Narrow();
    G<uint8_t>(display + kDisplayWidescreen) = game::Wide();
    G<float>(display + kDisplayViewWidth) = std::max(0.4f + 0.6f / k, 0.9f / k);
    G<float>(display + kDisplayAspect) = game::Aspect();
    G<float>(kStageX) = 320 * (1 / k - 1);
    if (ui) G<float>(ui + kStageScaleX) = float(int32_t(R32(display + kDisplayWidth))) / 640 * k;
}

// An emitter's points, eax: x, y pairs, each drawn at itself plus the offset at [esp+4]. Moved for the call, not
// in the vertex buffer: strips are joined there with copies of vertices. Centred, a point on a screen side stays
template <typename F>
void Emit(X86Context& ctx, uint8_t* base, uint32_t count, F emit) {
    if (g_anchor < 0 && !g_pull.on) return emit(ctx, base);
    static std::vector<float> saved;
    uint32_t points = ctx.eax;
    float offset = G<float>(R32(ctx.esp + 4));
    saved.resize(count * 2);
    for (uint32_t i = 0; i < count; i++) {
        float& x = G<float>(points + i * 8);
        float& y = G<float>(points + i * 8 + 4);
        float at = (saved[i * 2] = x) + offset;
        saved[i * 2 + 1] = y;
        bool side = at <= 0 || at >= g_width;
        if (g_anchor >= 0 && !(g_anchor == kCentre && side)) {
            x = at * game::Narrow() + g_anchor * g_width * (1 - game::Narrow()) - offset;
        }
        if (g_group >= 0) {
            Box& box = g_drawing[g_group];
            box = {std::min(box.x0, x + offset), std::min(box.y0, y), std::max(box.x1, x + offset), std::max(box.y1, y)};
        }
        // a moved part moves whole, a plate reaching the screen's side with it
        if (g_pull.on) {
            x += g_pull.x;
            y += g_pull.y;
        }
    }
    emit(ctx, base);
    for (uint32_t i = 0; i < count; i++) {
        G<float>(points + i * 8) = saved[i * 2];
        G<float>(points + i * 8 + 4) = saved[i * 2 + 1];
    }
}

// Upscaled, a sprite's outer pixels sample up to half a texel past its edge texels and the filter blends in what lies
// next to it in the HUD texture (thin lines); its uv is pulled in to where 480p samples
float PullIn(float from, float to, float length) {
    if (length <= 0) return from;
    return from + (to - from) / length * g_inset;
}

// corner b's u and v lie across the quad from corner a's
void InsetQuads(const float* xy, float* uv, uint32_t quads) {
    for (uint32_t q = 0; q < quads; q++, xy += 4, uv += 4) {
        float w = std::fabs(xy[2] - xy[0]);
        float h = std::fabs(xy[3] - xy[1]);
        float u = uv[0];
        float v = uv[1];
        uv[0] = PullIn(u, uv[2], w);
        uv[1] = PullIn(v, uv[3], h);
        uv[2] = PullIn(uv[2], u, w);
        uv[3] = PullIn(uv[3], v, h);
    }
}

// the point of a 4 point strip sharing point i's other coordinate, -1 if none
int Partner(const float* uv, int i, int axis) {
    int other = 1 - axis;
    for (int j = 0; j < 4; j++) {
        bool shares = uv[j * 2 + other] == uv[i * 2 + other];
        if (shares && uv[j * 2 + axis] != uv[i * 2 + axis]) return j;
    }
    return -1;
}

// a rotated sprite: each point's u moves toward the point sharing its v, and v toward the one sharing its u
void InsetStrip(const float* xy, float* uv) {
    float in[8];
    std::copy(uv, uv + 8, in);
    for (int i = 0; i < 4; i++) {
        for (int axis = 0; axis < 2; axis++) {
            int j = Partner(in, i, axis);
            if (j < 0) continue;
            float length = std::hypot(xy[j * 2] - xy[i * 2], xy[j * 2 + 1] - xy[i * 2 + 1]);
            uv[i * 2 + axis] = PullIn(in[i * 2 + axis], in[j * 2 + axis], length);
        }
    }
}

// An emitter's uv pairs at [esp+0xC], put back after the call: the game's own tables hold them
struct SavedUv {
    float* uv;
    size_t count;
    float inline_buf[32];
    std::vector<float> heap;
    SavedUv(X86Context& ctx, uint32_t pairs) : uv(&G<float>(R32(ctx.esp + 0xC))), count(size_t(pairs) * 2) {
        float* dst = count <= 32 ? inline_buf : (heap.resize(count), heap.data());
        std::copy(uv, uv + count, dst);
    }
    ~SavedUv() {
        const float* src = count <= 32 ? inline_buf : heap.data();
        std::copy(src, src + count, uv);
    }
};

}  // namespace

// textured quads and solid quads, two corners each
X86_EXTERN_FUNC(__imp__sub_000D6C00);

namespace {

enum class Film { None, Shown, Logos, Menu };
Film g_film = Film::None;

Film CurrentFilm() {
    uint32_t game = R32(kGame);
    uint32_t film = game ? R32(game + kCurrentFilm) : kFilms;
    bool menu = film < kFilms && G<uint8_t>(kFilmTable + film * kFilmEntry + kFilmBehindMenu);
    if (menu) return Film::Menu;
    return film == kLogoFilm ? Film::Logos : Film::Shown;
}

// corners are x, y pairs: x (axis 0) or y (axis 1) scaled about the middle
void ScaleQuad(float* q, int axis, float scale) {
    float middle = (q[axis] + q[axis + 2]) / 2;
    q[axis] = middle + (q[axis] - middle) * scale;
    q[axis + 2] = middle + (q[axis + 2] - middle) * scale;
}

}  // namespace

// The film quad covers the frame, shown as wide as the output. A menu's film stays stretched, no wider than 16:9.
// Filled, a film is made taller about the middle so it fills the screen, top and bottom cut; else narrowed to 4:3.
// The EA intro is always 4:3: filling cuts its text
X86_FUNC(sub_000D6C00) {
    uint32_t quads = R32(ctx.esp + 8);
    if (g_film == Film::None && g_inset > 0) {
        SavedUv uv(ctx, quads * 2);
        InsetQuads(&G<float>(ctx.eax), uv.uv, quads);
        return Emit(ctx, base, quads * 2, __imp__sub_000D6C00);
    }
    if (g_film == Film::None || !game::Wide()) return Emit(ctx, base, quads * 2, __imp__sub_000D6C00);
    float* q = &G<float>(ctx.eax);
    float saved[4] = {q[0], q[1], q[2], q[3]};
    if (g_film == Film::Menu) ScaleQuad(q, 0, std::min(1.0f, 16.0f / 9.0f / game::Aspect()));
    else if (g_film == Film::Shown && game::Opt().fmv_scale == 0) ScaleQuad(q, 1, 1 / game::Narrow());
    else ScaleQuad(q, 0, game::Narrow());
    __imp__sub_000D6C00(ctx, base);
    std::copy(saved, saved + 4, q);
}
X86_EXTERN_FUNC(__imp__sub_001217C0);
X86_FUNC(sub_001217C0) {
    g_film = CurrentFilm();
    __imp__sub_001217C0(ctx, base);
    g_film = Film::None;
}
X86_EXTERN_FUNC(__imp__sub_000D6AA0);
X86_FUNC(sub_000D6AA0) { Emit(ctx, base, R32(ctx.esp + 8) * 2, __imp__sub_000D6AA0); }
// textured strip
X86_EXTERN_FUNC(__imp__sub_000D6850);
X86_FUNC(sub_000D6850) {
    uint32_t points = R32(ctx.esp + 8);
    if (points != 4 || g_inset <= 0) return Emit(ctx, base, points, __imp__sub_000D6850);
    SavedUv uv(ctx, points);
    InsetStrip(&G<float>(ctx.eax), uv.uv);
    Emit(ctx, base, points, __imp__sub_000D6850);
}

// Begin. Left alone: the Flash player's, the host's, a smaller target's
X86_EXTERN_FUNC(__imp__sub_000D99A0);
X86_FUNC(sub_000D99A0) {
    uint32_t from = R32(ctx.esp);
    uint32_t display = R32(kDisplay);
    FollowOutput();
    __imp__sub_000D99A0(ctx, base);
    std::lock_guard<std::recursive_mutex> lock(d3d::Lock());
    uint32_t width = d3d::State().viewport.w;
    bool screen = display && width == R32(display) && from != kFromFlash && from != kFromHost;
    g_anchor = screen && game::Wide() ? kCentre : kOff;
    g_width = float(width);
    g_height = float(d3d::State().viewport.h);
    bool native = from != kFromFlash && from != kFromHost;
    g_inset = native ? std::max(0.0f, 0.5f - 0.5f / app::RenderScale(480)) : 0;
}

// End
X86_EXTERN_FUNC(__imp__sub_000D3740);
X86_FUNC(sub_000D3740) {
    g_anchor = kOff;
    g_inset = 0;
    __imp__sub_000D3740(ctx, base);
}

// HUD and its components
constexpr uint32_t kHudList = 0x40;
constexpr uint32_t kHudComponents = 0xA0;
constexpr uint32_t kComponentFrame = 4;
constexpr uint32_t kComponentNext = 8;
constexpr uint32_t kComponentAnchor = 0x10;
// list item and its frame
constexpr uint32_t kItemFrame = 0x40;
constexpr uint32_t kItemCallback = 0x44;
constexpr uint32_t kFrameHeight = 0xC;
constexpr uint32_t kReticleComponent = 0x290F64; // USA HUD crosshair component's vtable
// USA components drawn over the whole view: a level's title card (its fade and typed text) and the black screen it
// opens on
constexpr uint32_t kTitleComponent = 0x290EEC;
constexpr uint32_t kBlackComponent = 0x290F1C;
// USA components worn on the left wrist unless BLACK_VR_HUD=plane: the health bar, its frame and the health packs; and
// the rounds, the reserve and the grenades
constexpr uint32_t kHealthComponents[] = {0x290F90, 0x290FC4, 0x290FB8};
constexpr uint32_t kAmmoComponent = 0x290F28;
// 640x480 pixels between the health and ammunition groups stacked on the watch
constexpr float kWatchGap = 4;
// the game's 2D batch: its vertex count, and the call that draws and empties it
constexpr uint32_t kQuads = 0x2F3710;
constexpr uint32_t kFlush = 0xD4C50;

// Where the HUD part being drawn goes in VR. The game batches 2D quads across parts, so the batch is drawn whenever
// the place changes, each draw then taking its own part's place
namespace {
enum class Place { Screen, Plane, Wrist };
Place g_place = Place::Screen;
bool g_wrist_shown = false;
std::array<float, 8> g_saved_head{};

bool ShowWrist(const vr::Pose& face, const vr::Pose& head) {
    g_wrist_shown = vr::WristHudReady() && vr::Glanced(face, head, g_wrist_shown);
    return g_wrist_shown;
}

bool ScreenOnly() {
    static bool screen_only = [] {
        auto* v = std::getenv("BLACK_VR_IMMERSIVE");
        return v && v[0] == '0' && !v[1];
    }();
    return screen_only;
}
}  // namespace

// List draw, ecx the list
X86_EXTERN_FUNC(__imp__sub_000DA4B0);
X86_FUNC(sub_000DA4B0) {
    std::lock_guard<std::recursive_mutex> guard(d3d::Lock());
    auto& state = d3d::State();
    uint32_t previous_space = state.vr_space;
    auto previous_head = state.vr_game_head;
    g_saved_head = previous_head;
    bool hud = R32(ctx.esp) == kFromHud;
    g_hud = hud ? ctx.ecx - kHudList : 0;
    __imp__sub_000DA4B0(ctx, base);
    if (g_place != Place::Screen && R32(kQuads)) CallGuest(ctx, kFlush, {});
    state.vr_space = previous_space;
    state.vr_game_head = previous_head;
    g_hud = 0;
    g_pull = {};
    g_place = Place::Screen;
    for (int group = 0; group < 2; group++) {
        if (!g_drawing[group].Empty()) g_drawn[group] = g_drawing[group];
        g_drawing[group] = {};
    }
    g_group = -1;
}

// A list's item before it draws, ebx. Hidden, the HUD draws only the title card's fade: false skips the callback
bool HudItem(X86Context& ctx, uint8_t*) {
    if (g_hud && game::g_hide_hud && R32(ctx.ebx + kItemCallback) != kTitleFade) return false;
    uint32_t frame = R32(ctx.ebx + kItemFrame);
    float anchor = kCentre;
    bool reticle=false,screen=false,health=false,ammo=false;
    for (uint32_t c = g_hud ? R32(g_hud + kHudComponents) : 0; c; c = R32(c + kComponentNext)) {
        if (R32(c + kComponentFrame) != frame) continue;
        reticle=R32(c)==kReticleComponent;
        screen=R32(c)==kTitleComponent || R32(c)==kBlackComponent;
        health=std::find(std::begin(kHealthComponents),std::end(kHealthComponents),R32(c))!=std::end(kHealthComponents);
        ammo=R32(c)==kAmmoComponent;
        anchor = G<float>(kAnchors + R32(c + kComponentAnchor) * kAnchorSize);
        if (float& height = G<float>(frame + kFrameHeight); height == G<float>(kTaller)) height = 1;
    }
    bool screen_only = ScreenOnly();
    if(g_hud) {
        auto tracking=vr::ReadGameTracking();
        bool gameplay=vr::ReadScene().gameplay;
        if(!gameplay) g_wrist_shown=false;
        bool worn=vr::BodyHud() && !screen_only && tracking.active;
        Place place=!gameplay || screen ? Place::Screen : worn && (health || ammo) ? Place::Wrist : Place::Plane;
        if (place != g_place && R32(kQuads)) CallGuest(ctx, kFlush, {});
        auto& state=d3d::State();
        if (g_place == Place::Wrist && place != Place::Wrist) state.vr_game_head = g_saved_head;
        g_place=place;
        state.vr_space=place==Place::Screen ? 0 : place==Place::Plane ? 2 : 4;
        // the frame's middle where Emit puts it, as a share of the screen: on the plane pulled in, worn centred
        float narrow=game::Wide() ? game::Narrow() : 1;
        float x=(G<float>(frame)*narrow+anchor*640*(1-narrow))/640,y=G<float>(frame+4)/480;
        float pull=place==Place::Plane ? kHudPull : 0;
        g_pull=place==Place::Screen ? Pull{} : Pull{(pull-1)*(x-.5f)*g_width,(pull-1)*(y-.5f)*g_height,true};
        g_group=place==Place::Wrist ? (health ? 0 : 1) : -1;
        if (place == Place::Wrist) {
            if (const Box& box = g_drawn[g_group]; !box.Empty())
                g_pull = {g_width / 2 - (box.x0 + box.x1) / 2,
                          health ? g_height / 2 - kWatchGap / 2 - box.y1 : g_height / 2 + kWatchGap / 2 - box.y0, true};
            vr::Pose face=vr::WristFace(tracking.hands[vr::OffHand()].grip,vr::ReadLeftForearm());
            if (!ShowWrist(face, tracking.head)) return false;
            vr::Pose camera=vr::FaceCamera(face);
            state.vr_game_head={camera.rotation.x,camera.rotation.y,camera.rotation.z,camera.rotation.w,
                                camera.position.x,camera.position.y,camera.position.z,1};
        }
    }
    if(reticle && !screen_only && vr::ReadScene().gameplay && vr::ReadGameTracking().active) return false;
    if (g_anchor != kOff) g_anchor = anchor;
    return true;
}

namespace game {
VrWristHud VrWristHudState() {
    auto tracking = vr::ReadGameTracking();
    if (!vr::BodyHud() || ScreenOnly() || !tracking.active || !vr::ReadScene().gameplay)
        return {};
    vr::Pose face = vr::WristFace(tracking.hands[vr::OffHand()].grip, vr::ReadLeftForearm());
    if (!ShowWrist(face, tracking.head)) return {true, false, 0, {}};
    float y = g_height / 2 + kWatchGap / 2 + kWatchGap;
    if (!g_drawn[1].Empty()) y += g_drawn[1].y1 - g_drawn[1].y0;
    float below_480 = g_height > 0 ? y * 480.0f / g_height : 240.0f;
    return {true, true, below_480, vr::FaceCamera(face)};
}
}  // namespace game
