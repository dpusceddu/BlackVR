// Frame rate (top left, or on the VR wrist HUD in gameplay) and the main menu watermark, drawn by the game in its small font over the finished frame.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

#include "app/app.h"
#include "build_info.h"
#include "common/aspect.h"
#include "common/options.h"
#include "game/flash.h"
#include "game/layout.h"
#include "game/vr.h"
#include "xdk/hle.h"
#include "xdk/layout.h"
#include "xdk/d3d8.h"
#include "vr/reload_hint.h"
#include "vr/weapons.h"

using namespace kernel;
using namespace layout;
using flash::kClipNext;
using flash::kClipX;
using flash::kClipY;

namespace {

// the game's 2D layer: Text(font, wide text, x, y, size, rgba floats), viewport pixels from the top left
constexpr uint32_t kBegin = 0xD99A0;
constexpr uint32_t kText = 0xD9600;
constexpr uint32_t kFlush = 0xD4C50;
constexpr uint32_t kEnd = 0xD3740;
constexpr uint32_t kApplyStates = 0x29EF0;
constexpr uint32_t kQuads = 0x2F3710;
constexpr uint32_t kTexture = 0x56EF30;
constexpr uint32_t kFont = 0x2F433C;  // the small font

// on a frame 480 high
constexpr float kSize = 15;
constexpr float kMargin = 8;
constexpr float kGrey = 186 / 255.0f;  // the HUD's text

// as SCDA: at rest it ends 80 in from the right, on the row of the menu's button legend
constexpr char kWatermark[] = "XBE Recomp V3";
constexpr char kModVersion[] = "Black VR " BLACK_VERSION;
constexpr float kWatermarkRight = 80;
constexpr float kWatermarkTop = 427;
constexpr float kWatermarkLineGap = 27.95f;
// the page's Main slides its legend in from the right and back out; x is the confirm prompt's at rest (frame 29)
struct TitlePage {
    const char* name;
    float legend_rest_x;
};
// longest name first, they are compared by prefix
constexpr TitlePage kTitlePages[] = {{"BlackTitleMenu2", -44.0f}, {"BlackTitleMenu", -53.5f}};

struct View {
    float unit;    // viewport pixels per line of a 480 frame
    float narrow;  // a wide frame is shown stretched: glyphs are drawn narrower by as much
};

// the glyph 0xD9600 draws for a code
uint32_t Glyph(uint32_t font, uint16_t code) {
    uint32_t glyph = R32(font + kFontGlyphs + (code & 0x7F) * 4);
    uint32_t last = R32(font + kFontLastGlyph);
    while (G<uint16_t>(glyph + kGlyphCode) != code && glyph != last) glyph += kGlyphSize;
    return glyph;
}

// in lines of a 480 frame, at kSize
float TextWidth(uint32_t font, const char* text) {
    float advance = 0;
    for (const char* c = text; *c; c++) advance += G<float>(Glyph(font, uint8_t(*c)) + kGlyphAdvance);
    return advance * G<float>(font + kFontScale) * kSize;
}

// x and y in lines of a 480 frame from the output's top left
void DrawText(X86Context& ctx, uint32_t font, const View& view, const char* text, float x, float y, bool shadow) {
    constexpr int kMaxChars = 63;  // the longest reload hint has 37
    static const uint32_t block = mem::AllocSystem(0x10 + (kMaxChars + 1) * 2);
    uint32_t colour = block;
    uint32_t chars = block + 0x10;
    int n = std::min(int(std::strlen(text)), kMaxChars);
    for (int i = 0; i <= n; i++) G<uint16_t>(chars + i * 2) = i < n ? uint8_t(text[i]) : 0;
    for (int s = shadow; s >= 0; s--) {
        float rgb = s ? 0.0f : kGrey;  // the shadow black
        for (int i = 0; i < 4; i++) G<float>(colour + i * 4) = i == 3 ? 1.0f : rgb;
        float px = (x + s) * view.unit * view.narrow;
        float py = (y + s) * view.unit;
        CallGuest(ctx, kText, {font, chars, std::bit_cast<uint32_t>(px), std::bit_cast<uint32_t>(py),
                               std::bit_cast<uint32_t>(kSize * view.unit), colour});
    }
}

const TitlePage* CurrentTitlePage() {
    uint32_t ui = R32(kUi);
    if (!ui) return nullptr;
    const char* name = static_cast<const char*>(HostPtr(ui + kPageName));
    for (const TitlePage& page : kTitlePages)
        if (_strnicmp(name, page.name, std::strlen(page.name)) == 0) return &page;
    return nullptr;
}

uint32_t Child(uint32_t clip, const char* name) {
    int left = 4096;
    for (uint32_t child = flash::FirstChild(clip); child && left; child = R32(child + kClipNext), left--)
        if (flash::IsClip(child) && _stricmp(flash::Name(child), name) == 0) return child;
    return 0;
}

struct TitleLegendInfo {
    float slide;
    float gap;
};

// reads the "Confirm" and "Select" prompt clips directly from Flash to align the two watermark lines with them
std::optional<TitleLegendInfo> TitleLegend(const TitlePage& page) {
    uint32_t main = Child(flash::Level(flash::kMenuLevel), "Main");
    if (!main) return std::nullopt;
    uint32_t confirm = Child(main, "ComfirmPrompt");
    if (!confirm) confirm = Child(main, "ConfirmPrompt");
    int left = 4096;
    if (!confirm) {
        for (uint32_t child = flash::FirstChild(main); child && left; child = R32(child + kClipNext), left--) {
            if (!flash::IsClip(child) || !Child(child, "Button") || !Child(child, "Text")) continue;
            if (!confirm || G<float>(child + kClipY) > G<float>(confirm + kClipY)) confirm = child;
        }
    }
    if (!confirm) return std::nullopt;
    float confirm_x = G<float>(confirm + kClipX);
    float confirm_y = G<float>(confirm + kClipY);
    uint32_t select = Child(main, "SelectPrompt");
    if (!select) {
        float best_y = 0.0f;
        left = 4096;
        for (uint32_t child = flash::FirstChild(main); child && left; child = R32(child + kClipNext), left--) {
            if (!flash::IsClip(child) || child == confirm) continue;
            float x = G<float>(child + kClipX);
            float y = G<float>(child + kClipY);
            if (std::abs(x - confirm_x) < 1.0f && y > confirm_y - 80.0f && y < confirm_y - 8.0f &&
                (!select || y > best_y)) {
                select = child;
                best_y = y;
            }
        }
    }
    float gap = kWatermarkLineGap;
    if (select) {
        float dy = confirm_y - G<float>(select + kClipY);
        if (dy > 8.0f && dy < 80.0f) gap = dy;
    }
    return TitleLegendInfo{confirm_x - page.legend_rest_x, gap};
}

}  // namespace

// D3DVIEWPORT8
constexpr uint32_t kViewportWidth = 8;
constexpr uint32_t kViewportHeight = 12;

// the back buffer is the target here, the frame is shown next
void DrawOverlay(X86Context& ctx, uint8_t*) {
    auto weapon=vr::ReadWeapon();
    bool in_vr=vr::ReadTracking().active && vr::ReadScene().gameplay;
    // the next reload step, once it has lasted 5 s
    static vr::HintClock hint_clock;
    auto tracking=vr::ReadGameTracking();
    const char* hint=vr::ShownReloadHint(hint_clock,in_vr && game::Opt().vr_reload_hints ? weapon:vr::WeaponFrame{},
        tracking.hands[vr::DominantHand()].trigger>vr::kTriggerPulled,tracking.display_seconds);
    uint32_t font = R32(kFont);
    uint32_t viewport = SYM(D3D_Device) + XDK_CDevice_Viewport;
    float w = float(R32(viewport + kViewportWidth));
    float h = float(R32(viewport + kViewportHeight));
    bool fps = game::Opt().fps_counter;
    game::VrWristHud wrist = fps ? game::VrWristHudState() : game::VrWristHud{};
    bool fps_on_wrist = fps && wrist.active && wrist.shown;
    bool fps_on_plane = fps && !wrist.active;
    const TitlePage* title = CurrentTitlePage();
    std::optional<TitleLegendInfo> legend = title ? TitleLegend(*title) : std::nullopt;
    bool watermark = legend.has_value();
    if (!(fps_on_plane || fps_on_wrist || watermark || hint) || !font || !(h > 0)) {
        if(in_vr) game::VrDrawReticle();
        return;
    }
    View view{h / 480, w / h / game::Aspect()};
    float& width = G<float>(font + kFontScale);
    float game_width = width;
    float output_width = game::Aspect() * 480;
    float right_edge = output_width - kWatermarkRight + (legend ? legend->slide : 0.0f);
    float watermark_x = right_edge - TextWidth(font, kWatermark);
    float version_x = right_edge - TextWidth(font, kModVersion);
    char fps_text[32] = {};
    float fps_w = 0;
    if (fps_on_plane || fps_on_wrist) {
        std::snprintf(fps_text, sizeof fps_text, "FPS: %.1f", double(game::g_fps.load()));
        if (fps_on_wrist) fps_w = TextWidth(font, fps_text);
    }
    CallGuest(ctx, kBegin, {});
    std::lock_guard<std::recursive_mutex> guard(d3d::Lock());
    uint32_t previous_space=d3d::State().vr_space;
    auto previous_head=d3d::State().vr_game_head;
    if(in_vr) d3d::State().vr_space=2;
    width = game_width * view.narrow;
    if (fps_on_plane) DrawText(ctx, font, view, fps_text, kMargin, kMargin, true);
    if (watermark) {
        DrawText(ctx, font, view, kModVersion, version_x, kWatermarkTop - legend->gap, false);
        DrawText(ctx, font, view, kWatermark, watermark_x, kWatermarkTop, false);
    }
    if (hint) DrawText(ctx,font,view,hint,(output_width-TextWidth(font,hint))*.5f,390,true);
    if (fps_on_wrist) {
        if (R32(kQuads)) CallGuest(ctx, kFlush, {});
        auto& state = d3d::State();
        state.vr_space = 4;
        state.vr_game_head = {wrist.camera.rotation.x, wrist.camera.rotation.y, wrist.camera.rotation.z,
                              wrist.camera.rotation.w, wrist.camera.position.x, wrist.camera.position.y,
                              wrist.camera.position.z, 1};
        DrawText(ctx, font, view, fps_text, (output_width - fps_w) * .5f, wrist.below_y, true);
    }
    width = game_width;
    if (R32(kQuads)) CallGuest(ctx, kFlush, {});
    CallGuest(ctx, kEnd, {});
    d3d::State().vr_space=previous_space;
    d3d::State().vr_game_head=previous_head;
    W32(kTexture, 0);
    CallGuest(ctx, kApplyStates, {});
    if(in_vr) game::VrDrawReticle();
}
