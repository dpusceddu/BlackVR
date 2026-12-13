#include "common/setup_window.h"

#ifndef __ANDROID__
#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>

#include "core/input.h"
#include "core/log.h"

extern const uint8_t kAppIconPng[];
extern const size_t kAppIconPngSize;

namespace app {

void ApplyWindowIcon(SDL_Window* window) {
    if (!window || !kAppIconPngSize) return;
    SDL_IOStream* io = SDL_IOFromConstMem(kAppIconPng, kAppIconPngSize);
    if (!io) return;
    SDL_Surface* icon = SDL_LoadPNG_IO(io, true);
    if (!icon) {
        LOGW("ApplyWindowIcon: SDL_LoadPNG_IO failed (%s)", SDL_GetError());
        return;
    }
    if (!SDL_SetWindowIcon(window, icon)) {
        LOGW("ApplyWindowIcon: SDL_SetWindowIcon failed (%s)", SDL_GetError());
    }
    SDL_DestroySurface(icon);
}

namespace {

constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr int kWindowW = 1120;
constexpr int kWindowH = 630;

constexpr int kStripL = 248;
constexpr int kStripR = 472;
constexpr int kColX = 532;
constexpr int kBoxL = 516;
constexpr int kBoxR = 1132;
constexpr int kMaxW = kBoxR - kColX;

// Fallback 8x8 ASCII bitmap font if no system TrueType font can be opened.
constexpr uint8_t kFallbackFont[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00},
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00},
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06},
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00},
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00},
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00},
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00},
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00},
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00},
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00}, {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00},
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00}, {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F},
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00},
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00},
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00},
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78},
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00},
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00},
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00},
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F},
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00},
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00},
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00},
};

struct Color {
    uint8_t r, g, b, a = 255;
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool Empty() const { return w <= 0 || h <= 0; }
    bool Contains(float px, float py) const {
        return !Empty() && px >= float(x) && px < float(x + w) && py >= float(y) && py < float(y + h);
    }
};

constexpr uint32_t Pack(Color c) {
    return uint32_t(c.r) | (uint32_t(c.g) << 8) | (uint32_t(c.b) << 16) | (uint32_t(c.a) << 24);
}

inline uint32_t Blend(uint32_t dst, Color src, uint8_t alpha) {
    if (alpha == 0) return dst;
    if (alpha == 255) return Pack({src.r, src.g, src.b, 255});
    uint32_t dr = dst & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = (dst >> 16) & 0xFFu;
    uint32_t inv = 255u - alpha;
    uint8_t r = uint8_t((src.r * alpha + dr * inv) / 255u);
    uint8_t g = uint8_t((src.g * alpha + dg * inv) / 255u);
    uint8_t b = uint8_t((src.b * alpha + db * inv) / 255u);
    return Pack({r, g, b, 255});
}

inline Color LerpColor(Color a, Color b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {
        uint8_t(a.r + (b.r - a.r) * t + 0.5f),
        uint8_t(a.g + (b.g - a.g) * t + 0.5f),
        uint8_t(a.b + (b.b - a.b) * t + 0.5f),
        uint8_t(a.a + (b.a - a.a) * t + 0.5f),
    };
}

void FillRect(uint32_t* px, int x0, int y0, int w, int h, Color color) {
    int x1 = std::min(kWidth, x0 + w);
    int y1 = std::min(kHeight, y0 + h);
    x0 = std::max(0, x0);
    y0 = std::max(0, y0);
    if (x0 >= x1 || y0 >= y1) return;
    if (color.a == 255) {
        uint32_t packed = Pack(color);
        for (int y = y0; y < y1; y++) {
            uint32_t* row = px + size_t(y) * kWidth;
            for (int x = x0; x < x1; x++) row[x] = packed;
        }
    } else {
        for (int y = y0; y < y1; y++) {
            uint32_t* row = px + size_t(y) * kWidth;
            for (int x = x0; x < x1; x++) row[x] = Blend(row[x], color, color.a);
        }
    }
}

void StrokeRect(uint32_t* px, int x, int y, int w, int h, int thickness, Color color) {
    if (w <= 0 || h <= 0 || thickness <= 0) return;
    FillRect(px, x, y, w, thickness, color);
    FillRect(px, x, y + h - thickness, w, thickness, color);
    FillRect(px, x, y, thickness, h, color);
    FillRect(px, x + w - thickness, y, thickness, h, color);
}

void FillGradV(uint32_t* px, int x0, int y0, int w, int h, Color top, Color bot) {
    int x1 = std::min(kWidth, x0 + w);
    int y1 = std::min(kHeight, y0 + h);
    int cy0 = std::max(0, y0);
    int cx0 = std::max(0, x0);
    if (cx0 >= x1 || cy0 >= y1 || h <= 0) return;
    for (int y = cy0; y < y1; y++) {
        float t = h > 1 ? float(y - y0) / float(h - 1) : 0.0f;
        Color c = LerpColor(top, bot, t);
        uint32_t* row = px + size_t(y) * kWidth;
        if (c.a == 255) {
            uint32_t packed = Pack(c);
            for (int x = cx0; x < x1; x++) row[x] = packed;
        } else {
            for (int x = cx0; x < x1; x++) row[x] = Blend(row[x], c, c.a);
        }
    }
}

std::string ToUpper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

class FontFace {
public:
    bool Loaded() const { return loaded_; }

    bool LoadFile(const std::string& path) {
        if (path.empty()) return false;
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        std::streamoff sz = f.tellg();
        if (sz <= 0) return false;
        std::vector<uint8_t> buf(static_cast<size_t>(sz));
        f.seekg(0);
        if (!f.read(reinterpret_cast<char*>(buf.data()), sz)) return false;
        int offset = stbtt_GetFontOffsetForIndex(buf.data(), 0);
        if (offset >= 0 && stbtt_InitFont(&info_, buf.data(), offset)) {
            data_ = std::move(buf);
            loaded_ = true;
            return true;
        }
        return false;
    }

    bool Load(std::initializer_list<const char*> paths) {
        for (const char* path : paths) {
            if (LoadFile(path)) return true;
        }
        data_.clear();
        loaded_ = false;
        return false;
    }

    struct Glyph {
        int w = 0, h = 0;
        int xoff = 0, yoff = 0;
        int advance = 0;
        std::vector<uint8_t> alpha;
    };

    const Glyph& GetGlyph(int px_size, int cp) {
        uint64_t key = (uint64_t(uint32_t(px_size)) << 32) | uint32_t(cp);
        auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;
        Glyph g;
        float scale = stbtt_ScaleForPixelHeight(&info_, float(px_size));
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info_, cp, &adv, &lsb);
        g.advance = int(std::round(adv * scale));
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetCodepointBitmapBox(&info_, cp, scale, scale, &x0, &y0, &x1, &y1);
        g.w = x1 - x0;
        g.h = y1 - y0;
        g.xoff = x0;
        g.yoff = y0;
        if (g.w > 0 && g.h > 0) {
            g.alpha.resize(size_t(g.w) * size_t(g.h));
            stbtt_MakeCodepointBitmap(&info_, g.alpha.data(), g.w, g.h, g.w, scale, scale, cp);
        }
        return cache_.emplace(key, std::move(g)).first->second;
    }

    int Ascent(int px_size) const {
        if (!loaded_) return px_size;
        int asc = 0, desc = 0, gap = 0;
        stbtt_GetFontVMetrics(&info_, &asc, &desc, &gap);
        return int(std::round(asc * stbtt_ScaleForPixelHeight(&info_, float(px_size))));
    }

    int MeasureWidth(int px_size, const std::string& text, int tracking = 0) {
        if (!loaded_) {
            int scale = std::max(1, px_size / 9);
            return int(text.size()) * (scale * 8 + tracking);
        }
        int w = 0;
        for (size_t i = 0; i < text.size(); i++) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (c < 32 || c > 126) c = '?';
            w += GetGlyph(px_size, c).advance;
            if (i + 1 < text.size()) w += tracking;
        }
        return w;
    }

    int DrawText(uint32_t* px, int x, int top_y, int px_size, const std::string& text, Color color_top,
                 Color color_bot, int tracking = 0, bool shadow = false) {
        if (!loaded_) {
            int scale = std::max(1, px_size / 9);
            int cx = x;
            for (char raw : text) {
                char c = (raw < 32 || raw > 126) ? '?' : raw;
                const uint8_t* rows = kFallbackFont[c - 32];
                for (int r = 0; r < 8; r++) {
                    Color rc = LerpColor(color_top, color_bot, float(r) / 7.0f);
                    for (int col = 0; col < 8; col++) {
                        if (rows[r] & (1u << col)) FillRect(px, cx + col * scale, top_y + r * scale, scale, scale, rc);
                    }
                }
                cx += 8 * scale + tracking;
            }
            return cx;
        }

        int baseline = top_y + Ascent(px_size);
        auto blit_pass = [&](int ox, int oy, bool use_shadow) {
            int cx = x + ox;
            for (size_t i = 0; i < text.size(); i++) {
                unsigned char c = static_cast<unsigned char>(text[i]);
                if (c < 32 || c > 126) c = '?';
                const Glyph& g = GetGlyph(px_size, c);
                if (g.w > 0 && g.h > 0) {
                    int gx = cx + g.xoff;
                    int gy = baseline + g.yoff + oy;
                    for (int row = 0; row < g.h; row++) {
                        int dy = gy + row;
                        if (dy < 0 || dy >= kHeight) continue;
                        float grad_t = std::clamp(float(dy - top_y) / float(std::max(1, px_size)), 0.0f, 1.0f);
                        Color sc = use_shadow ? Color{0, 0, 0, 170} : LerpColor(color_top, color_bot, grad_t);
                        uint32_t* dst_row = px + size_t(dy) * kWidth;
                        const uint8_t* src_row = g.alpha.data() + size_t(row) * size_t(g.w);
                        for (int col = 0; col < g.w; col++) {
                            int dx = gx + col;
                            if (dx < 0 || dx >= kWidth) continue;
                            uint8_t cov = src_row[col];
                            if (!cov) continue;
                            uint8_t a = uint8_t((uint32_t(cov) * sc.a) / 255u);
                            dst_row[dx] = Blend(dst_row[dx], sc, a);
                        }
                    }
                }
                cx += g.advance + tracking;
            }
            return cx - ox;
        };
        if (shadow) blit_pass(2, 2, true);
        return blit_pass(0, 0, false);
    }

    int DrawText(uint32_t* px, int x, int top_y, int px_size, const std::string& text, Color color, int tracking = 0,
                 bool shadow = false) {
        return DrawText(px, x, top_y, px_size, text, color, color, tracking, shadow);
    }

    int DrawWrapped(uint32_t* px, int x, int y, int max_w, int max_y, int px_size, int line_h,
                    const std::string& text, Color color, int tracking = 0) {
        int cy = y;
        int cx = x;
        int space_w = MeasureWidth(px_size, " ", tracking);
        size_t i = 0;
        while (i < text.size() && cy + px_size <= max_y) {
            if (text[i] == '\n') {
                cx = x;
                cy += line_h;
                i++;
                continue;
            }
            size_t j = i;
            while (j < text.size() && text[j] != ' ' && text[j] != '\n') j++;
            std::string word = text.substr(i, j - i);
            int word_w = MeasureWidth(px_size, word, tracking);
            if (cx > x && cx + word_w > x + max_w) {
                cx = x;
                cy += line_h;
                if (cy + px_size > max_y) break;
            }
            if (word_w <= max_w) {
                cx = DrawText(px, cx, cy, px_size, word, color, tracking, false);
            } else {
                for (char ch : word) {
                    std::string one(1, ch);
                    int cw = MeasureWidth(px_size, one, tracking);
                    if (cx > x && cx + cw > x + max_w) {
                        cx = x;
                        cy += line_h;
                        if (cy + px_size > max_y) break;
                    }
                    cx = DrawText(px, cx, cy, px_size, one, color, tracking, false);
                }
            }
            i = j;
            if (i < text.size() && text[i] == ' ') {
                cx += space_w;
                i++;
            }
        }
        return cy + line_h;
    }

private:
    std::vector<uint8_t> data_;
    stbtt_fontinfo info_{};
    bool loaded_ = false;
    std::unordered_map<uint64_t, Glyph> cache_;
};

// Pre-renders Black's dark olive-black menu backdrop with the vertical aperture caliper strip.
void BuildBackdrop(std::vector<uint32_t>& bg) {
    bg.resize(size_t(kWidth) * kHeight);
    for (int y = 0; y < kHeight; y++) {
        float ny = float(y) / float(kHeight - 1);
        float scan = (y & 1) ? 0.94f : 1.0f;
        uint32_t* row = bg.data() + size_t(y) * kWidth;
        for (int x = 0; x < kWidth; x++) {
            float nx = float(x) / float(kWidth - 1);
            float diag = std::exp(-std::pow((nx * 0.85f + ny * 0.55f - 0.88f) * 2.6f, 2.0f));
            float glow = std::exp(-std::pow((nx - 0.68f) * 2.1f, 2.0f) - std::pow((ny - 0.36f) * 2.4f, 2.0f));
            float edge_x = 1.0f - 0.45f * std::pow(nx * 2.0f - 1.0f, 2.0f);
            float edge_y = 1.0f - 0.35f * std::pow(ny * 2.0f - 1.0f, 2.0f);
            float v = (0.35f + 0.55f * diag + 0.45f * glow) * edge_x * edge_y * scan;
            uint8_t r = uint8_t(std::clamp(4.0f + v * 15.0f, 0.0f, 255.0f));
            uint8_t g = uint8_t(std::clamp(7.0f + v * 22.0f, 0.0f, 255.0f));
            uint8_t b = uint8_t(std::clamp(6.0f + v * 18.0f, 0.0f, 255.0f));
            row[x] = Pack({r, g, b, 255});
        }
    }

    // Pure black vertical aperture band framed by double sage-white caliper rails.
    FillRect(bg.data(), kStripL, 0, kStripR - kStripL, kHeight, {1, 2, 2, 255});
    FillRect(bg.data(), kStripL + 8, 0, 2, kHeight, {16, 20, 18, 255});
    FillRect(bg.data(), kStripR - 10, 0, 2, kHeight, {16, 20, 18, 255});

    constexpr Color kRailBright{204, 212, 202, 255};
    constexpr Color kRailInner{128, 138, 130, 255};
    FillRect(bg.data(), kStripL - 2, 0, 3, kHeight, kRailBright);
    FillRect(bg.data(), kStripL + 4, 0, 1, kHeight, kRailInner);
    FillRect(bg.data(), kStripR - 5, 0, 1, kHeight, kRailInner);
    FillRect(bg.data(), kStripR - 1, 0, 3, kHeight, kRailBright);

    for (int y = 4; y < kHeight; y += 8) {
        bool major = (y % 40) == 4;
        int len = major ? 12 : 6;
        Color tc = major ? Color{170, 180, 170, 255} : Color{96, 108, 100, 255};
        FillRect(bg.data(), kStripL - 2 - len, y, len, 1, tc);
        FillRect(bg.data(), kStripR + 2, y, len, 1, tc);
    }
}

void DrawButton(uint32_t* px, FontFace& bold, const Rect& r, const std::string& label, bool primary, bool hovered,
                bool pressed, bool enabled = true, int text_px = 23, int track = 2) {
    Color fill;
    if (!enabled) {
        fill = {14, 17, 15, 255};
    } else if (primary) {
        fill = pressed ? Color{42, 36, 22, 255} : (hovered ? Color{29, 36, 30, 255} : Color{18, 22, 19, 255});
    } else {
        fill = pressed ? Color{32, 38, 34, 255} : (hovered ? Color{22, 28, 24, 255} : Color{10, 14, 12, 255});
    }
    FillRect(px, r.x, r.y, r.w, r.h, fill);

    Color border = !enabled ? Color{62, 72, 66, 255}
                            : (primary ? (hovered ? Color{242, 222, 174, 255} : Color{218, 194, 144, 255})
                                       : (hovered ? Color{148, 162, 152, 255} : Color{92, 106, 96, 255}));
    StrokeRect(px, r.x, r.y, r.w, r.h, (primary && enabled) ? 2 : 1, border);
    if (primary && enabled) FillRect(px, r.x, r.y, 4, r.h, {234, 211, 162, 255});

    int lw = bold.MeasureWidth(text_px, label, track);
    int tx = r.x + (r.w - lw) / 2;
    int ty = r.y + (r.h - text_px) / 2 - 1;
    Color text_col = !enabled ? Color{96, 108, 100, 255}
                              : (primary ? Color{246, 248, 244, 255}
                                         : (hovered ? Color{218, 226, 220, 255} : Color{166, 178, 168, 255}));
    bold.DrawText(px, tx, ty, text_px, label, text_col, track, enabled);
}

std::string EllipsizeLeft(FontFace& font, int px_size, const std::string& text, int max_w) {
    if (font.MeasureWidth(px_size, text, 0) <= max_w) return text;
    if (text.empty()) return {};
    size_t best = text.size();
    for (size_t i = text.size(); i > 0; i--) {
        if ((static_cast<unsigned char>(text[i - 1]) & 0xC0) == 0x80) continue;
        std::string cand = "..." + text.substr(i - 1);
        if (font.MeasureWidth(px_size, cand, 0) > max_w) break;
        best = i - 1;
    }
    return "..." + text.substr(best);
}

}  // namespace

struct SetupWindow::Impl {
    SDL_Window* window = nullptr;
    SDL_Surface* canvas = nullptr;
    bool owns_video = false;
    std::vector<uint32_t> backdrop;
    FontFace bold_font;
    FontFace regular_font;

    // Dirty tracking for progress mode to avoid unnecessary redraws.
    std::string last_title, last_stage, last_detail, last_footer;
    int last_fill_w = -2;
    int last_pct = -2;

    void LoadFonts() {
#ifdef _WIN32
        bold_font.Load({"C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf",
                        "C:\\Windows\\Fonts\\calibrib.ttf"});
        regular_font.Load({"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf",
                           "C:\\Windows\\Fonts\\calibri.ttf"});
#elif defined(__APPLE__)
        bold_font.Load({"/System/Library/Fonts/Supplemental/Arial Bold.ttf", "/System/Library/Fonts/SFNS.ttf"});
        regular_font.Load({"/System/Library/Fonts/Supplemental/Arial.ttf", "/System/Library/Fonts/SFNS.ttf"});
#else
        auto query_fc = [](const char* cmd) -> std::string {
            FILE* p = popen(cmd, "r");
            if (!p) return {};
            char buf[512]{};
            std::string out;
            if (fgets(buf, sizeof(buf), p)) {
                out = buf;
                while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
            }
            pclose(p);
            return out;
        };
        std::string fc_bold = query_fc("fc-match -f '%{file}\\n' 'sans-serif:weight=bold:fontformat=TrueType' 2>/dev/null");
        if (!bold_font.LoadFile(fc_bold)) {
            fc_bold = query_fc("fc-match -f '%{file}\\n' 'sans-serif:weight=bold' 2>/dev/null");
            bold_font.LoadFile(fc_bold);
        }
        std::string fc_reg = query_fc("fc-match -f '%{file}\\n' 'sans-serif:fontformat=TrueType' 2>/dev/null");
        if (!regular_font.LoadFile(fc_reg)) {
            fc_reg = query_fc("fc-match -f '%{file}\\n' 'sans-serif' 2>/dev/null");
            regular_font.LoadFile(fc_reg);
        }
        if (!bold_font.Loaded()) {
            bold_font.Load({"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                            "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
                            "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
                            "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
                            "/usr/share/fonts/liberation-sans/LiberationSans-Bold.ttf",
                            "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Bold.ttf",
                            "/usr/share/fonts/noto/NotoSans-Bold.ttf",
                            "/usr/share/fonts/google-noto/NotoSans-Bold.ttf",
                            "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
                            "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf",
                            "/usr/share/fonts/truetype/freefont/FreeSansBold.ttf"});
        }
        if (!regular_font.Loaded()) {
            regular_font.Load({"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                               "/usr/share/fonts/TTF/DejaVuSans.ttf",
                               "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                               "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                               "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
                               "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
                               "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
                               "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                               "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
                               "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                               "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
                               "/usr/share/fonts/truetype/freefont/FreeSans.ttf"});
        }
        if (!bold_font.Loaded() && !fc_reg.empty()) bold_font.LoadFile(fc_reg);
        if (!regular_font.Loaded() && !fc_bold.empty()) regular_font.LoadFile(fc_bold);
#endif
        if (!bold_font.Loaded() || !regular_font.Loaded()) {
            LOGW("SetupWindow: TrueType font missing (bold=%d regular=%d); using 8x8 fallback",
                 int(bold_font.Loaded()), int(regular_font.Loaded()));
        }
    }

    void DrawHeader(uint32_t* px, const std::string& title, const std::string& stage) {
        std::memcpy(px, backdrop.data(), backdrop.size() * sizeof(uint32_t));

        constexpr Color kBrassTop{234, 211, 162, 255};
        constexpr Color kBrassBot{122, 99, 58, 255};
        constexpr Color kWhite{244, 247, 243, 255};
        constexpr Color kRule{232, 238, 230, 255};
        constexpr Color kSubtle{88, 100, 92, 255};

        std::string header = ToUpper(title.empty() ? "BLACK VR" : title);
        bold_font.DrawText(px, kColX, 82, 54, header, kBrassTop, kBrassBot, 6, true);
        regular_font.DrawText(px, kColX + 2, 146, 19, "FIRST-TIME SETUP", kSubtle, 3);

        constexpr int kBarY = 236;
        constexpr int kBarH = 48;
        constexpr int kLineY = kBarY + kBarH / 2;
        FillRect(px, kStripR + 2, kLineY, kBoxL - (kStripR + 2), 2, kRule);
        FillRect(px, kBoxR, kLineY, kWidth - kBoxR, 2, kRule);
        FillRect(px, kBoxL, kBarY, kBoxR - kBoxL, kBarH, {2, 4, 3, 215});
        FillRect(px, kBoxL, kBarY, 2, kBarH, kRule);
        FillRect(px, kBoxR - 2, kBarY, 2, kBarH, kRule);

        std::string active = ToUpper(!stage.empty() ? stage : "STATUS");
        int active_px = 27;
        int active_track = 2;
        while (active_px > 18 && bold_font.MeasureWidth(active_px, active, active_track) > kMaxW - 16) {
            active_px -= 2;
            if (active_px <= 23) active_track = 1;
            if (active_px <= 20) active_track = 0;
        }
        int active_y = kBarY + (kBarH - active_px) / 2 - 1;
        bold_font.DrawText(px, kColX, active_y, active_px, active, kWhite, active_track, true);
    }

    void BlitToWindow() {
        if (!window || !canvas) return;
        SDL_Surface* surface = SDL_GetWindowSurface(window);
        if (!surface) return;
        SDL_BlitSurfaceScaled(canvas, nullptr, surface, nullptr, SDL_SCALEMODE_LINEAR);
        SDL_UpdateWindowSurface(window);
    }

    void MapPointer(float wx, float wy, float& lx, float& ly) const {
        int win_w = 1, win_h = 1;
        if (window) SDL_GetWindowSize(window, &win_w, &win_h);
        lx = wx * float(kWidth) / float(std::max(1, win_w));
        ly = wy * float(kHeight) / float(std::max(1, win_h));
    }
};

SetupWindow::~SetupWindow() { Close(); }

bool SetupWindow::Open(const std::string& window_title) {
    if (impl_) return true;
    auto* d = new Impl;
    if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0) {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            LOGW("SetupWindow: SDL video init failed (%s)", SDL_GetError());
            delete d;
            return false;
        }
        d->owns_video = true;
    }
    d->window = SDL_CreateWindow(window_title.c_str(), kWindowW, kWindowH,
                                 SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE);
    if (!d->window) {
        LOGW("SetupWindow: SDL_CreateWindow failed (%s)", SDL_GetError());
        if (d->owns_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        delete d;
        return false;
    }
    SDL_SetWindowMinimumSize(d->window, 800, 450);
    SDL_SetWindowAspectRatio(d->window, 16.0f / 9.0f, 16.0f / 9.0f);
    ApplyWindowIcon(d->window);
    SDL_SetWindowPosition(d->window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    if (!SDL_GetWindowSurface(d->window)) {
        LOGW("SetupWindow: SDL_GetWindowSurface failed (%s)", SDL_GetError());
        SDL_DestroyWindow(d->window);
        if (d->owns_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        delete d;
        return false;
    }
    d->canvas = SDL_CreateSurface(kWidth, kHeight, SDL_PIXELFORMAT_RGBA32);
    if (!d->canvas) {
        LOGW("SetupWindow: SDL_CreateSurface failed (%s)", SDL_GetError());
        SDL_DestroyWindow(d->window);
        if (d->owns_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        delete d;
        return false;
    }
    BuildBackdrop(d->backdrop);
    d->LoadFonts();
    impl_ = d;
    return true;
}

void SetupWindow::Close() {
    if (!impl_) return;
    if (impl_->canvas) SDL_DestroySurface(impl_->canvas);
    if (impl_->window) SDL_DestroyWindow(impl_->window);
    if (impl_->owns_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    delete impl_;
    impl_ = nullptr;
}

bool SetupWindow::IsOpen() const { return impl_ != nullptr && impl_->window != nullptr; }

SDL_Window* SetupWindow::NativeWindow() const { return impl_ ? impl_->window : nullptr; }

void SetupWindow::PumpEvents() {
    if (!impl_) return;
    SDL_Event e;
    bool expose = false;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_RESIZED ||
            e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            expose = true;
        }
    }
    if (expose) impl_->BlitToWindow();
}

void SetupWindow::FlashAttention() {
    if (!impl_ || !impl_->window) return;
    SDL_FlashWindow(impl_->window, SDL_FLASH_UNTIL_FOCUSED);
    SDL_RaiseWindow(impl_->window);
}

bool SetupWindow::UpdateProgress(const std::string& title, const std::string& stage, const std::string& detail,
                                 float fraction, const std::string& footer) {
    if (!impl_) return true;
    Impl& d = *impl_;

    bool expose = false;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return false;
        if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_RESIZED ||
            e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            expose = true;
        }
    }

    float clamped = std::clamp(fraction, 0.0f, 1.0f);
    int cur_pct = int(clamped * 100.0f + 0.5f);
    int bar_w = kMaxW - 96;
    int cur_fill_w = int(float(bar_w - 4) * clamped);

    bool dirty = title != d.last_title || stage != d.last_stage || detail != d.last_detail || footer != d.last_footer ||
                 cur_fill_w != d.last_fill_w || cur_pct != d.last_pct;

    if (dirty) {
        d.last_title = title;
        d.last_stage = stage;
        d.last_detail = detail;
        d.last_footer = footer;
        d.last_fill_w = cur_fill_w;
        d.last_pct = cur_pct;

        auto* px = static_cast<uint32_t*>(d.canvas->pixels);
        d.DrawHeader(px, title, stage);

        constexpr Color kBrassTop{234, 211, 162, 255};
        constexpr Color kWhite{244, 247, 243, 255};
        constexpr Color kMuted{122, 136, 126, 255};
        constexpr Color kSubtle{88, 100, 92, 255};

        int y = 318;
        int bar_h = 22;
        FillRect(px, kColX, y, bar_w, bar_h, {4, 7, 6, 235});
        StrokeRect(px, kColX, y, bar_w, bar_h, 1, {76, 88, 80, 255});
        if (cur_fill_w > 0) {
            FillGradV(px, kColX + 2, y + 2, cur_fill_w, bar_h - 4, kBrassTop, {158, 130, 76, 255});
            FillRect(px, kColX + 2 + std::max(0, cur_fill_w - 2), y + 2, 2, bar_h - 4, kWhite);
        }
        for (int i = 0; i <= 20; i++) {
            int tx = kColX + (bar_w - 1) * i / 20;
            bool major = (i % 5) == 0;
            FillRect(px, tx, y + bar_h + 4, 1, major ? 8 : 4, major ? kMuted : kSubtle);
        }

        std::string pct_text = std::to_string(cur_pct) + "%";
        int pw = d.bold_font.MeasureWidth(26, pct_text, 2);
        d.bold_font.DrawText(px, kBoxR - pw, y - 3, 26, pct_text, kWhite, 2, true);

        y += bar_h + 36;
        if (!detail.empty()) {
            d.bold_font.DrawText(px, kColX, y, 24, ToUpper(detail), kMuted, 2);
        }
        if (!footer.empty()) {
            d.regular_font.DrawWrapped(px, kColX, 588, kMaxW, 672, 21, 28, ToUpper(footer), kSubtle, 1);
        }
    }

    if (dirty || expose) d.BlitToWindow();
    return true;
}

SetupWindow::PromptResult SetupWindow::ShowPromptEx(const PromptOptions& opts) {
    if (!impl_) return PromptResult::Secondary;
    Impl& d = *impl_;

    // Reset progress dirty state so a subsequent progress screen always redraws.
    d.last_fill_w = -2;
    d.last_pct = -2;

    std::string p_label = ToUpper(opts.primary_label.empty() ? "OK" : opts.primary_label);
    std::string s_label = ToUpper(opts.secondary_label);
    std::string t_label = ToUpper(opts.tertiary_label);
    std::string cb_label = ToUpper(opts.checkbox_label);
    bool has_checkbox = !cb_label.empty() && opts.checkbox_value != nullptr;

    int btn_y = 588;
    int btn_h = 58;
    Rect primary_rect;
    Rect tertiary_rect;
    Rect secondary_rect;
    if (!t_label.empty()) {
        constexpr int kGap = 16;
        int p_w = std::max(180, d.bold_font.MeasureWidth(23, p_label, 2) + 48);
        int t_w = std::max(170, d.bold_font.MeasureWidth(23, t_label, 2) + 44);
        primary_rect = {kColX, btn_y, p_w, btn_h};
        tertiary_rect = {primary_rect.x + primary_rect.w + kGap, btn_y, t_w, btn_h};
        if (!s_label.empty()) {
            int s_w = std::max(110, d.bold_font.MeasureWidth(23, s_label, 2) + 40);
            secondary_rect = {tertiary_rect.x + tertiary_rect.w + kGap, btn_y, s_w, btn_h};
        }
    } else {
        int p_w = std::max(240, d.bold_font.MeasureWidth(23, p_label, 2) + 72);
        primary_rect = {kColX, btn_y, p_w, btn_h};
        if (!s_label.empty()) {
            int s_w = std::max(150, d.bold_font.MeasureWidth(23, s_label, 2) + 64);
            secondary_rect = {primary_rect.x + primary_rect.w + 24, btn_y, s_w, btn_h};
        }
    }
    Rect checkbox_rect;
    if (has_checkbox) {
        int cb_w = 34 + d.regular_font.MeasureWidth(21, cb_label, 1) + 12;
        checkbox_rect = {kColX, 530, std::min(kMaxW, cb_w), 32};
    }

    int hovered = 0;  // 0 none, 1 primary, 2 secondary, 3 checkbox, 4 tertiary
    int pressed = 0;
    uint16_t pad_held = input::HeldOnAnyController();

    auto hit_test = [&](float lx, float ly) -> int {
        if (primary_rect.Contains(lx, ly)) return 1;
        if (tertiary_rect.Contains(lx, ly)) return 4;
        if (secondary_rect.Contains(lx, ly)) return 2;
        if (checkbox_rect.Contains(lx, ly)) return 3;
        return 0;
    };

    auto redraw = [&]() {
        auto* px = static_cast<uint32_t*>(d.canvas->pixels);
        d.DrawHeader(px, opts.title, opts.stage);

        constexpr Color kBody{194, 204, 196, 255};
        constexpr Color kBrassTop{234, 211, 162, 255};
        constexpr Color kMuted{136, 148, 138, 255};
        constexpr Color kWhite{244, 247, 243, 255};

        if (!opts.body.empty()) {
            int max_body_y = has_checkbox ? 518 : 570;
            d.regular_font.DrawWrapped(px, kColX, 312, kMaxW + 40, max_body_y, 22, 29, opts.body, kBody, 0);
        }

        if (has_checkbox) {
            bool checked = *opts.checkbox_value;
            int bx = checkbox_rect.x;
            int by = checkbox_rect.y + 5;
            int bs = 22;
            FillRect(px, bx, by, bs, bs, hovered == 3 ? Color{28, 34, 29, 255} : Color{10, 14, 12, 255});
            StrokeRect(px, bx, by, bs, bs, 2,
                       (checked || hovered == 3) ? Color{218, 194, 144, 255} : Color{104, 118, 108, 255});
            if (checked) FillRect(px, bx + 5, by + 5, bs - 10, bs - 10, kBrassTop);
            d.regular_font.DrawText(px, bx + 34, checkbox_rect.y + 5, 21, cb_label,
                                    (checked || hovered == 3) ? kWhite : kMuted, 1);
        }

        DrawButton(px, d.bold_font, primary_rect, p_label, true, hovered == 1, pressed == 1);
        if (!tertiary_rect.Empty()) {
            DrawButton(px, d.bold_font, tertiary_rect, t_label, false, hovered == 4, pressed == 4);
        }
        if (!secondary_rect.Empty()) {
            DrawButton(px, d.bold_font, secondary_rect, s_label, false, hovered == 2, pressed == 2);
        }
        d.BlitToWindow();
    };

    redraw();

    while (true) {
        bool dirty = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    return PromptResult::Secondary;
                case SDL_EVENT_WINDOW_EXPOSED:
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    dirty = true;
                    break;
                case SDL_EVENT_MOUSE_MOTION: {
                    float lx = 0, ly = 0;
                    d.MapPointer(e.motion.x, e.motion.y, lx, ly);
                    int hit = hit_test(lx, ly);
                    if (hit != hovered) {
                        hovered = hit;
                        dirty = true;
                    }
                    break;
                }
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        float lx = 0, ly = 0;
                        d.MapPointer(e.button.x, e.button.y, lx, ly);
                        pressed = hit_test(lx, ly);
                        dirty = true;
                    }
                    break;
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        float lx = 0, ly = 0;
                        d.MapPointer(e.button.x, e.button.y, lx, ly);
                        int hit = hit_test(lx, ly);
                        int was_pressed = pressed;
                        pressed = 0;
                        dirty = true;
                        if (hit == was_pressed) {
                            if (hit == 1) return PromptResult::Primary;
                            if (hit == 2) return PromptResult::Secondary;
                            if (hit == 4) return PromptResult::Tertiary;
                            if (hit == 3 && has_checkbox) *opts.checkbox_value = !*opts.checkbox_value;
                        }
                    }
                    break;
                case SDL_EVENT_KEY_DOWN:
                    if (e.key.repeat) break;
                    if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) return PromptResult::Primary;
                    if (e.key.key == SDLK_ESCAPE) return PromptResult::Secondary;
                    if (e.key.key == SDLK_SPACE && has_checkbox) {
                        *opts.checkbox_value = !*opts.checkbox_value;
                        dirty = true;
                    }
                    break;
                case SDL_EVENT_GAMEPAD_ADDED:
                    input::OnDevice(true, e.gdevice.which);
                    break;
                case SDL_EVENT_GAMEPAD_REMOVED:
                    input::OnDevice(false, e.gdevice.which);
                    break;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) return PromptResult::Primary;
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) return PromptResult::Secondary;
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_WEST && has_checkbox) {
                        *opts.checkbox_value = !*opts.checkbox_value;
                        dirty = true;
                    }
                    break;
                default:
                    break;
            }
        }

        // Also poll Windows' WGI/SDL controller helper when input::Init() is active.
        uint16_t pad_now = input::HeldOnAnyController();
        uint16_t pad_edge = pad_now & ~pad_held;
        pad_held = pad_now;
        if (pad_edge & 0x4000) {  // X
            if (has_checkbox) {
                *opts.checkbox_value = !*opts.checkbox_value;
                dirty = true;
            }
        }
        if (pad_edge & 0x1000) return PromptResult::Primary;   // A
        if (pad_edge & 0x2000) return PromptResult::Secondary;  // B

        if (dirty) redraw();
        SDL_Delay(16);
    }
}

bool SetupWindow::ShowPrompt(const PromptOptions& opts) {
    return ShowPromptEx(opts) == PromptResult::Primary;
}

SetupWindow::SetupAction SetupWindow::ShowSetup(const SetupOptions& opts) {
    if (!impl_) return SetupAction::Secondary;
    Impl& d = *impl_;

    d.last_fill_w = -2;
    d.last_pct = -2;

    std::string p_label = ToUpper(opts.primary_label.empty() ? "OK" : opts.primary_label);
    std::string s_label = ToUpper(opts.secondary_label);
    std::string cb_label = ToUpper(opts.checkbox_label);
    bool has_checkbox = !cb_label.empty() && opts.checkbox_value != nullptr;

    constexpr int kFormW = 680;
    Rect row_box_rect[2] = {
        {kColX, 382, kFormW, 42},
        {kColX, 466, kFormW, 62},
    };
    Rect row_btn_rect[2];
    std::string row_btn_label[2];
    std::string row_label[2];
    std::string row_meta[2];
    constexpr int kHdrY[2] = {357, 441};
    constexpr int kBtnY[2] = {348, 432};
    for (int i = 0; i < 2; i++) {
        row_label[i] = ToUpper(opts.rows[i].label);
        row_meta[i] = ToUpper(opts.rows[i].meta);
        row_btn_label[i] = ToUpper(opts.rows[i].button_label);
        if (!row_btn_label[i].empty()) {
            row_btn_rect[i] = {kColX + kFormW - 124, kBtnY[i], 124, 30};
        }
    }

    Rect checkbox_rect;
    if (has_checkbox) {
        int cb_w = 34 + d.regular_font.MeasureWidth(21, cb_label, 1) + 12;
        checkbox_rect = {kColX, 540, std::min(kFormW, cb_w), 32};
    }

    int btn_y = opts.footer.empty() ? 590 : 582;
    int btn_h = 58;
    int p_w = std::max(240, d.bold_font.MeasureWidth(23, p_label, 2) + 72);
    Rect primary_rect{kColX, btn_y, p_w, btn_h};
    Rect secondary_rect;
    if (!s_label.empty()) {
        int s_w = std::max(150, d.bold_font.MeasureWidth(23, s_label, 2) + 64);
        secondary_rect = {primary_rect.x + primary_rect.w + 24, btn_y, s_w, btn_h};
    }

    int hovered = 0;  // 0 none, 1 primary, 2 secondary, 3 checkbox, 4 row0, 5 row1
    int pressed = 0;
    uint16_t pad_held = input::HeldOnAnyController();

    auto hit_test = [&](float lx, float ly) -> int {
        if (opts.primary_enabled && primary_rect.Contains(lx, ly)) return 1;
        if (secondary_rect.Contains(lx, ly)) return 2;
        if (checkbox_rect.Contains(lx, ly)) return 3;
        if (row_btn_rect[0].Contains(lx, ly)) return 4;
        if (row_btn_rect[1].Contains(lx, ly)) return 5;
        return 0;
    };

    auto redraw = [&]() {
        auto* px = static_cast<uint32_t*>(d.canvas->pixels);
        d.DrawHeader(px, opts.title, opts.stage);

        constexpr Color kBody{194, 204, 196, 255};
        constexpr Color kWarn{234, 176, 118, 255};
        constexpr Color kBrassTop{234, 211, 162, 255};
        constexpr Color kMuted{136, 148, 138, 255};
        constexpr Color kWhite{244, 247, 243, 255};

        if (!opts.status.empty()) {
            d.regular_font.DrawWrapped(px, kColX, 294, kFormW, 342, 20, 23, opts.status,
                                       opts.status_error ? kWarn : kBody, 0);
        }

        for (int i = 0; i < 2; i++) {
            int hdr_x = kColX;
            if (!row_label[i].empty()) {
                hdr_x = d.bold_font.DrawText(px, kColX, kHdrY[i], 16, row_label[i], kMuted, 2);
            }
            if (!row_meta[i].empty()) {
                int meta_x = row_label[i].empty() ? kColX : (hdr_x + 20);
                d.bold_font.DrawText(px, meta_x, kHdrY[i] + 1, 15, row_meta[i], kMuted, 1);
            }
            if (!row_btn_rect[i].Empty()) {
                int code = 4 + i;
                DrawButton(px, d.bold_font, row_btn_rect[i], row_btn_label[i], false, hovered == code, pressed == code,
                           true, 15, 1);
            }

            const Rect& box = row_box_rect[i];
            FillRect(px, box.x, box.y, box.w, box.h, {10, 14, 12, 255});
            StrokeRect(px, box.x, box.y, box.w, box.h, 1, {72, 84, 76, 255});
            Color val_col = opts.rows[i].muted_value ? kMuted : kWhite;
            if (i == 0) {
                std::string val = EllipsizeLeft(d.regular_font, 21, opts.rows[i].value, box.w - 24);
                if (!val.empty()) d.regular_font.DrawText(px, box.x + 12, box.y + 10, 21, val, val_col, 0);
            } else if (!opts.rows[i].value.empty()) {
                d.regular_font.DrawWrapped(px, box.x + 12, box.y + 8, box.w - 24, box.y + box.h - 2, 21, 25,
                                           opts.rows[i].value, val_col, 0);
            }
        }

        if (has_checkbox) {
            bool checked = *opts.checkbox_value;
            int bx = checkbox_rect.x;
            int by = checkbox_rect.y + 5;
            int bs = 22;
            FillRect(px, bx, by, bs, bs, hovered == 3 ? Color{28, 34, 29, 255} : Color{10, 14, 12, 255});
            StrokeRect(px, bx, by, bs, bs, 2,
                       (checked || hovered == 3) ? Color{218, 194, 144, 255} : Color{104, 118, 108, 255});
            if (checked) FillRect(px, bx + 5, by + 5, bs - 10, bs - 10, kBrassTop);
            d.regular_font.DrawText(px, bx + 34, checkbox_rect.y + 5, 21, cb_label,
                                    (checked || hovered == 3) ? kWhite : kMuted, 1);
        }

        DrawButton(px, d.bold_font, primary_rect, p_label, true, hovered == 1, pressed == 1, opts.primary_enabled);
        if (!secondary_rect.Empty()) {
            DrawButton(px, d.bold_font, secondary_rect, s_label, false, hovered == 2, pressed == 2);
        }
        if (!opts.footer.empty()) {
            d.regular_font.DrawWrapped(px, kColX, btn_y + btn_h + 14, kFormW, kHeight - 10, 18, 22, opts.footer, kMuted,
                                       0);
        }
        d.BlitToWindow();
    };

    redraw();

    while (true) {
        bool dirty = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    return SetupAction::Secondary;
                case SDL_EVENT_WINDOW_EXPOSED:
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    dirty = true;
                    break;
                case SDL_EVENT_MOUSE_MOTION: {
                    float lx = 0, ly = 0;
                    d.MapPointer(e.motion.x, e.motion.y, lx, ly);
                    int hit = hit_test(lx, ly);
                    if (hit != hovered) {
                        hovered = hit;
                        dirty = true;
                    }
                    break;
                }
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        float lx = 0, ly = 0;
                        d.MapPointer(e.button.x, e.button.y, lx, ly);
                        pressed = hit_test(lx, ly);
                        dirty = true;
                    }
                    break;
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        float lx = 0, ly = 0;
                        d.MapPointer(e.button.x, e.button.y, lx, ly);
                        int hit = hit_test(lx, ly);
                        int was_pressed = pressed;
                        pressed = 0;
                        dirty = true;
                        if (hit == was_pressed) {
                            if (hit == 1 && opts.primary_enabled) return SetupAction::Primary;
                            if (hit == 2) return SetupAction::Secondary;
                            if (hit == 4) return SetupAction::Row0;
                            if (hit == 5) return SetupAction::Row1;
                            if (hit == 3 && has_checkbox) *opts.checkbox_value = !*opts.checkbox_value;
                        }
                    }
                    break;
                case SDL_EVENT_KEY_DOWN:
                    if (e.key.repeat) break;
                    if ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) && opts.primary_enabled)
                        return SetupAction::Primary;
                    if (e.key.key == SDLK_ESCAPE) return SetupAction::Secondary;
                    if (e.key.key == SDLK_SPACE && has_checkbox) {
                        *opts.checkbox_value = !*opts.checkbox_value;
                        dirty = true;
                    }
                    break;
                case SDL_EVENT_GAMEPAD_ADDED:
                    input::OnDevice(true, e.gdevice.which);
                    break;
                case SDL_EVENT_GAMEPAD_REMOVED:
                    input::OnDevice(false, e.gdevice.which);
                    break;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH && opts.primary_enabled)
                        return SetupAction::Primary;
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) return SetupAction::Secondary;
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_WEST && has_checkbox) {
                        *opts.checkbox_value = !*opts.checkbox_value;
                        dirty = true;
                    }
                    break;
                default:
                    break;
            }
        }

        uint16_t pad_now = input::HeldOnAnyController();
        uint16_t pad_edge = pad_now & ~pad_held;
        pad_held = pad_now;
        if (pad_edge & 0x4000) {  // X
            if (has_checkbox) {
                *opts.checkbox_value = !*opts.checkbox_value;
                dirty = true;
            }
        }
        if ((pad_edge & 0x1000) && opts.primary_enabled) return SetupAction::Primary;  // A
        if (pad_edge & 0x2000) return SetupAction::Secondary;                             // B

        if (dirty) redraw();
        SDL_Delay(16);
    }
}

}  // namespace app
#endif
