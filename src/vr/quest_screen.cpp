#include "vr/quest_screen.h"

#ifdef __ANDROID__
#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <jni.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>

#include "app/app.h"
#include "core/log.h"
#include "vr/openxr.h"
#include "vr/types.h"

namespace vr {

namespace {

JavaVM* g_setup_vm = nullptr;
jobject g_setup_activity = nullptr;

struct ActiveJni {
    JNIEnv* env = nullptr;
    jobject activity = nullptr;
    bool local_activity = false;
    bool attached = false;

    ActiveJni() {
        if (g_setup_vm && g_setup_activity) {
            jint st = g_setup_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
            if (st == JNI_EDETACHED) {
                if (g_setup_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
                else env = nullptr;
            } else if (st != JNI_OK) {
                env = nullptr;
            }
            activity = g_setup_activity;
            return;
        }
        env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        activity = static_cast<jobject>(SDL_GetAndroidActivity());
        local_activity = activity != nullptr;
    }

    ~ActiveJni() {
        if (local_activity && env && activity) env->DeleteLocalRef(activity);
        if (attached && g_setup_vm) g_setup_vm->DetachCurrentThread();
    }
};

constexpr uint32_t kWidth = 1280;
constexpr uint32_t kHeight = 720;

// Fallback 8x8 ASCII bitmap font if no Android system TrueType font can be opened.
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
    int x1 = std::min<int>(kWidth, x0 + w);
    int y1 = std::min<int>(kHeight, y0 + h);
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

void FillGradV(uint32_t* px, int x0, int y0, int w, int h, Color top, Color bot) {
    int x1 = std::min<int>(kWidth, x0 + w);
    int y1 = std::min<int>(kHeight, y0 + h);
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

void FillCircleAA(uint32_t* px, float cx, float cy, float radius, Color fill, Color ring, float ring_w) {
    int x0 = std::max(0, int(std::floor(cx - radius - 1.5f)));
    int x1 = std::min<int>(kWidth, int(std::ceil(cx + radius + 1.5f)));
    int y0 = std::max(0, int(std::floor(cy - radius - 1.5f)));
    int y1 = std::min<int>(kHeight, int(std::ceil(cy + radius + 1.5f)));
    float inner = radius - ring_w;
    for (int y = y0; y < y1; y++) {
        uint32_t* row = px + size_t(y) * kWidth;
        float dy = (y + 0.5f) - cy;
        for (int x = x0; x < x1; x++) {
            float dx = (x + 0.5f) - cx;
            float dist = std::sqrt(dx * dx + dy * dy);
            float outer_cov = std::clamp(radius + 0.5f - dist, 0.0f, 1.0f);
            if (outer_cov <= 0.0f) continue;
            float inner_cov = std::clamp(inner + 0.5f - dist, 0.0f, 1.0f);
            Color c = LerpColor(ring, fill, inner_cov);
            uint8_t a = uint8_t(outer_cov * c.a + 0.5f);
            row[x] = Blend(row[x], c, a);
        }
    }
}

std::string ToUpper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

// Cached TrueType face backed by Android's built-in system fonts (zero APK size overhead).
class FontFace {
public:
    bool Load(std::initializer_list<const char*> paths) {
        for (const char* path : paths) {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f) continue;
            std::streamoff sz = f.tellg();
            if (sz <= 0) continue;
            data_.resize(size_t(sz));
            f.seekg(0);
            if (!f.read(reinterpret_cast<char*>(data_.data()), sz)) continue;
            if (stbtt_InitFont(&info_, data_.data(), stbtt_GetFontOffsetForIndex(data_.data(), 0))) {
                loaded_ = true;
                return true;
            }
        }
        data_.clear();
        loaded_ = false;
        return false;
    }

    bool Loaded() const { return loaded_; }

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
        if (!loaded_) return int(text.size()) * (std::max(1, px_size / 8) * 8 + tracking);
        int w = 0;
        for (size_t i = 0; i < text.size(); i++) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (c < 32 || c > 126) c = '?';
            const Glyph& g = GetGlyph(px_size, c);
            w += g.advance;
            if (i + 1 < text.size()) w += tracking;
        }
        return w;
    }

    // Draws single-line text with top at `top_y`. Optional vertical gradient when `color_bot` differs from `color_top`.
    int DrawText(uint32_t* px, int x, int top_y, int px_size, const std::string& text, Color color_top,
                 Color color_bot, int tracking = 0, bool shadow = false) {
        if (!loaded_) {
            int scale = std::max(1, px_size / 9);
            int cx = x;
            for (char raw : text) {
                char c = (raw < 32 || raw > 126) ? '?' : raw;
                const uint8_t* bits_rows = kFallbackFont[c - 32];
                for (int r = 0; r < 8; r++) {
                    Color row_col = LerpColor(color_top, color_bot, float(r) / 7.0f);
                    for (int col = 0; col < 8; col++) {
                        if (bits_rows[r] & (1u << col)) {
                            if (shadow) FillRect(px, cx + col * scale + 2, top_y + r * scale + 2, scale, scale,
                                                 {0, 0, 0, 160});
                            FillRect(px, cx + col * scale, top_y + r * scale, scale, scale, row_col);
                        }
                    }
                }
                cx += 8 * scale + tracking;
            }
            return cx;
        }
        int baseline = top_y + Ascent(px_size);
        int cx = x;
        for (size_t i = 0; i < text.size(); i++) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (c < 32 || c > 126) c = '?';
            const Glyph& g = GetGlyph(px_size, c);
            if (g.w > 0 && g.h > 0) {
                int gx0 = cx + g.xoff;
                int gy0 = baseline + g.yoff;
                if (shadow) {
                    for (int row = 0; row < g.h; row++) {
                        int py = gy0 + row + 2;
                        if (py < 0 || py >= int(kHeight)) continue;
                        uint32_t* dst_row = px + size_t(py) * kWidth;
                        const uint8_t* src_row = g.alpha.data() + size_t(row) * g.w;
                        for (int col = 0; col < g.w; col++) {
                            int px_x = gx0 + col + 2;
                            if (px_x < 0 || px_x >= int(kWidth)) continue;
                            uint8_t a = uint8_t((uint32_t(src_row[col]) * 165u) / 255u);
                            if (a) dst_row[px_x] = Blend(dst_row[px_x], {0, 0, 0, 255}, a);
                        }
                    }
                }
                for (int row = 0; row < g.h; row++) {
                    int py = gy0 + row;
                    if (py < 0 || py >= int(kHeight)) continue;
                    float grad_t = std::clamp(float(py - top_y) / float(std::max(1, px_size)), 0.0f, 1.0f);
                    Color row_col = LerpColor(color_top, color_bot, grad_t);
                    uint32_t* dst_row = px + size_t(py) * kWidth;
                    const uint8_t* src_row = g.alpha.data() + size_t(row) * g.w;
                    for (int col = 0; col < g.w; col++) {
                        int px_x = gx0 + col;
                        if (px_x < 0 || px_x >= int(kWidth)) continue;
                        uint8_t a = uint8_t((uint32_t(src_row[col]) * row_col.a) / 255u);
                        if (a) dst_row[px_x] = Blend(dst_row[px_x], row_col, a);
                    }
                }
            }
            cx += g.advance + tracking;
        }
        return cx;
    }

    int DrawText(uint32_t* px, int x, int top_y, int px_size, const std::string& text, Color color, int tracking = 0,
                 bool shadow = false) {
        return DrawText(px, x, top_y, px_size, text, color, color, tracking, shadow);
    }

    int DrawWrapped(uint32_t* px, int x, int y, int max_w, int max_y, int px_size, int line_h,
                    const std::string& text, Color color, int tracking = 0) {
        int space_w = MeasureWidth(px_size, " ", tracking);
        int cx = x;
        int cy = y;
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
                // Break overly long paths/tokens across lines cleanly.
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

// Pre-renders Black's signature dark olive-black menu backdrop with the vertical aperture caliper strip.
void BuildBackdrop(std::vector<uint32_t>& bg) {
    bg.resize(size_t(kWidth) * kHeight);
    constexpr int kStripL = 248;
    constexpr int kStripR = 472;

    for (uint32_t y = 0; y < kHeight; y++) {
        float ny = float(y) / float(kHeight - 1);
        float scan = (y & 1u) ? 0.94f : 1.0f;
        uint32_t* row = bg.data() + size_t(y) * kWidth;
        for (uint32_t x = 0; x < kWidth; x++) {
            float nx = float(x) / float(kWidth - 1);
            // Soft diagonal gunmetal-olive sheen across the right-hand field (matches Black's menu tone).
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

    // Pure black vertical aperture band on the left, framed by double sage-white caliper rails.
    FillRect(bg.data(), kStripL, 0, kStripR - kStripL, kHeight, {1, 2, 2, 255});

    // Subtle interior vignette edge inside the black band.
    FillRect(bg.data(), kStripL + 8, 0, 2, kHeight, {16, 20, 18, 255});
    FillRect(bg.data(), kStripR - 10, 0, 2, kHeight, {16, 20, 18, 255});

    // Double pale-sage vertical rules on both sides of the aperture.
    constexpr Color kRailBright{204, 212, 202, 255};
    constexpr Color kRailInner{128, 138, 130, 255};
    FillRect(bg.data(), kStripL - 2, 0, 3, kHeight, kRailBright);
    FillRect(bg.data(), kStripL + 4, 0, 1, kHeight, kRailInner);
    FillRect(bg.data(), kStripR - 5, 0, 1, kHeight, kRailInner);
    FillRect(bg.data(), kStripR - 1, 0, 3, kHeight, kRailBright);

    // Outward horizontal caliper tick marks along both vertical rails.
    for (int y = 4; y < int(kHeight); y += 8) {
        bool major = (y % 40) == 4;
        int len = major ? 12 : 6;
        Color tc = major ? Color{170, 180, 170, 255} : Color{96, 108, 100, 255};
        FillRect(bg.data(), kStripL - 2 - len, y, len, 1, tc);
        FillRect(bg.data(), kStripR + 2, y, len, 1, tc);
    }
}

uint32_t FindMemType(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    }
    return UINT32_MAX;
}

}  // namespace

struct QuestScreen::Impl {
    std::unique_ptr<OpenXR> xr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    uint32_t* mapped = nullptr;
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory img_mem = VK_NULL_HANDLE;
    std::vector<uint32_t> backdrop;
    FontFace bold_font;
    FontFace regular_font;
    bool uploaded = false;
    std::string last_title, last_stage, last_detail, last_footer, last_secondary;
    int last_fill_w = -2;
    int last_pct = -2;

    void Destroy() {
        if (dev) vkDeviceWaitIdle(dev);
        xr.reset();
        if (dev) {
            if (fence) vkDestroyFence(dev, fence, nullptr);
            if (pool) vkDestroyCommandPool(dev, pool, nullptr);
            if (img) vkDestroyImage(dev, img, nullptr);
            if (img_mem) vkFreeMemory(dev, img_mem, nullptr);
            if (staging_buf) vkDestroyBuffer(dev, staging_buf, nullptr);
            if (staging_mem) vkFreeMemory(dev, staging_mem, nullptr);
            vkDestroyDevice(dev, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
        dev = VK_NULL_HANDLE;
        instance = VK_NULL_HANDLE;
    }
};

QuestScreen::~QuestScreen() { Close(); }

bool QuestScreen::Open() {
    Close();
    auto* d = new Impl;
    d->xr = std::make_unique<OpenXR>();
    // Keep GPU cool during 2D status/compilation screens so CPU gets the thermal budget.
    d->xr->SetRequestedPerfLevels(XR_PERF_SETTINGS_LEVEL_BOOST_EXT, XR_PERF_SETTINGS_LEVEL_POWER_SAVINGS_EXT);
    if (!d->xr->Initialize()) {
        d->Destroy();
        delete d;
        return false;
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Black VR";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (d->xr->CreateInstance(ici, &d->instance) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    d->phys = d->xr->GraphicsDevice(d->instance);
    if (!d->phys) {
        d->Destroy();
        delete d;
        return false;
    }
    uint32_t qcount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(d->phys, &qcount, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(qcount);
    vkGetPhysicalDeviceQueueFamilyProperties(d->phys, &qcount, qprops.data());
    d->family = UINT32_MAX;
    for (uint32_t i = 0; i < qcount; i++) {
        if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            d->family = i;
            break;
        }
    }
    if (d->family == UINT32_MAX) {
        d->Destroy();
        delete d;
        return false;
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = d->family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    if (d->xr->CreateDevice(d->phys, dci, &d->dev) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    vkGetDeviceQueue(d->dev, d->family, 0, &d->queue);
    if (!d->xr->Bind(d->instance, d->phys, d->dev, d->queue, d->family)) {
        d->Destroy();
        delete d;
        return false;
    }

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = d->family;
    if (vkCreateCommandPool(d->dev, &cpci, nullptr, &d->pool) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = d->pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    vkAllocateCommandBuffers(d->dev, &cbai, &d->cmd);

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(d->dev, &fci, nullptr, &d->fence);

    VkDeviceSize buf_size = VkDeviceSize(kWidth) * kHeight * 4;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = buf_size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->dev, &bci, nullptr, &d->staging_buf) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    VkMemoryRequirements breq{};
    vkGetBufferMemoryRequirements(d->dev, d->staging_buf, &breq);
    uint32_t btype = FindMemType(d->phys, breq.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo bai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    bai.allocationSize = breq.size;
    bai.memoryTypeIndex = btype;
    if (btype == UINT32_MAX || vkAllocateMemory(d->dev, &bai, nullptr, &d->staging_mem) != VK_SUCCESS ||
        vkBindBufferMemory(d->dev, d->staging_buf, d->staging_mem, 0) != VK_SUCCESS ||
        vkMapMemory(d->dev, d->staging_mem, 0, buf_size, 0, reinterpret_cast<void**>(&d->mapped)) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }

    VkImageCreateInfo imgci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imgci.imageType = VK_IMAGE_TYPE_2D;
    imgci.format = VK_FORMAT_R8G8B8A8_UNORM;
    imgci.extent = {kWidth, kHeight, 1};
    imgci.mipLevels = 1;
    imgci.arrayLayers = 1;
    imgci.samples = VK_SAMPLE_COUNT_1_BIT;
    imgci.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imgci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imgci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(d->dev, &imgci, nullptr, &d->img) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    VkMemoryRequirements ireq{};
    vkGetImageMemoryRequirements(d->dev, d->img, &ireq);
    uint32_t itype = FindMemType(d->phys, ireq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo iai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    iai.allocationSize = ireq.size;
    iai.memoryTypeIndex = itype;
    if (itype == UINT32_MAX || vkAllocateMemory(d->dev, &iai, nullptr, &d->img_mem) != VK_SUCCESS ||
        vkBindImageMemory(d->dev, d->img, d->img_mem, 0) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }

    BuildBackdrop(d->backdrop);
    d->bold_font.Load({"/system/fonts/SourceSansPro-Bold.ttf", "/system/fonts/DroidSans-Bold.ttf",
                       "/system/fonts/Roboto-Regular.ttf"});
    d->regular_font.Load({"/system/fonts/SourceSansPro-SemiBold.ttf", "/system/fonts/SourceSansPro-Regular.ttf",
                          "/system/fonts/Roboto-Regular.ttf"});

    impl_ = d;
    return true;
}

void QuestScreen::Close() {
    if (!impl_) return;
    impl_->Destroy();
    delete impl_;
    impl_ = nullptr;
}

bool QuestScreen::QuitRequested() const { return !impl_ || impl_->xr->QuitRequested(); }

void QuestScreen::Present(const std::string& title, const std::string& stage, const std::string& detail,
                          float fraction, const std::string& footer, const std::string& secondary_footer) {
    if (!impl_) return;
    Impl& d = *impl_;
    if (!d.xr->BeginFrame() || !d.xr->FrameOpen()) {
        SDL_Delay(16);
        return;
    }
    vkWaitForFences(d.dev, 1, &d.fence, VK_TRUE, UINT64_MAX);
    vkResetFences(d.dev, 1, &d.fence);

    constexpr int kStripR = 472;
    constexpr int kColX = 532;
    constexpr int kBoxL = 516;
    constexpr int kBoxR = 1132;
    constexpr int kMaxW = kBoxR - kColX;

    int cur_pct = -1;
    int cur_fill_w = -1;
    if (fraction >= 0.0f) {
        float clamped = std::clamp(fraction, 0.0f, 1.0f);
        cur_pct = int(clamped * 100.0f + 0.5f);
        int bar_w = kMaxW - 96;
        cur_fill_w = int(float(bar_w - 4) * clamped);
    }
    bool dirty = !d.uploaded || title != d.last_title || stage != d.last_stage || detail != d.last_detail ||
                 footer != d.last_footer || secondary_footer != d.last_secondary || cur_fill_w != d.last_fill_w ||
                 cur_pct != d.last_pct;

    if (dirty) {
        d.last_title = title;
        d.last_stage = stage;
        d.last_detail = detail;
        d.last_footer = footer;
        d.last_secondary = secondary_footer;
        d.last_fill_w = cur_fill_w;
        d.last_pct = cur_pct;

        // Copy pre-rendered Black-style nocturnal olive/aperture backdrop.
        std::memcpy(d.mapped, d.backdrop.data(), d.backdrop.size() * sizeof(uint32_t));

        constexpr Color kBrassTop{234, 211, 162, 255};
        constexpr Color kBrassBot{122, 99, 58, 255};
        constexpr Color kWhite{244, 247, 243, 255};
        constexpr Color kRule{232, 238, 230, 255};
        constexpr Color kMuted{122, 136, 126, 255};
        constexpr Color kBody{194, 204, 196, 255};
        constexpr Color kSubtle{88, 100, 92, 255};

        // Wide-tracked metallic-brass title header (matching Black's menu title placement).
        std::string header = ToUpper(title.empty() ? "BLACK VR" : title);
        d.bold_font.DrawText(d.mapped, kColX, 82, 54, header, kBrassTop, kBrassBot, 6, true);
        d.regular_font.DrawText(d.mapped, kColX + 2, 146, 19, "FIRST-TIME SETUP", kSubtle, 3);

        // Signature horizontal white crosshair focus bar across the active status line.
        constexpr int kBarY = 236;
        constexpr int kBarH = 48;
        constexpr int kLineY = kBarY + kBarH / 2;
        FillRect(d.mapped, kStripR + 2, kLineY, kBoxL - (kStripR + 2), 2, kRule);
        FillRect(d.mapped, kBoxR, kLineY, int(kWidth) - kBoxR, 2, kRule);
        FillRect(d.mapped, kBoxL, kBarY, kBoxR - kBoxL, kBarH, {2, 4, 3, 215});
        FillRect(d.mapped, kBoxL, kBarY, 2, kBarH, kRule);
        FillRect(d.mapped, kBoxR - 2, kBarY, 2, kBarH, kRule);

        std::string active = ToUpper(!stage.empty() ? stage : "STATUS");
        int active_px = 27;
        int active_track = 2;
        while (active_px > 18 && d.bold_font.MeasureWidth(active_px, active, active_track) > kMaxW - 16) {
            active_px -= 2;
            if (active_px <= 23) active_track = 1;
            if (active_px <= 20) active_track = 0;
        }
        int active_y = kBarY + (kBarH - active_px) / 2 - 1;
        d.bold_font.DrawText(d.mapped, kColX, active_y, active_px, active, kWhite, active_track, true);

        int y = kBarY + kBarH + 34;

        if (fraction >= 0.0f) {
            int bar_w = kMaxW - 96;
            int bar_h = 22;

            // Recessed progress trough with crisp brass-gold fill and fine tick scale below.
            FillRect(d.mapped, kColX, y, bar_w, bar_h, {4, 7, 6, 235});
            FillRect(d.mapped, kColX, y, bar_w, 1, {76, 88, 80, 255});
            FillRect(d.mapped, kColX, y + bar_h - 1, bar_w, 1, {76, 88, 80, 255});
            FillRect(d.mapped, kColX, y, 1, bar_h, {76, 88, 80, 255});
            FillRect(d.mapped, kColX + bar_w - 1, y, 1, bar_h, {76, 88, 80, 255});

            if (cur_fill_w > 0) {
                FillGradV(d.mapped, kColX + 2, y + 2, cur_fill_w, bar_h - 4, kBrassTop, {158, 130, 76, 255});
                FillRect(d.mapped, kColX + 2 + cur_fill_w - 2, y + 2, 2, bar_h - 4, kWhite);
            }

            // Calibration ticks under the meter.
            for (int i = 0; i <= 20; i++) {
                int tx = kColX + (bar_w - 1) * i / 20;
                bool major = (i % 5) == 0;
                FillRect(d.mapped, tx, y + bar_h + 4, 1, major ? 8 : 4, major ? kMuted : kSubtle);
            }

            // Right-aligned live percentage.
            std::string pct_text = std::to_string(cur_pct) + "%";
            int pw = d.bold_font.MeasureWidth(26, pct_text, 2);
            d.bold_font.DrawText(d.mapped, kBoxR - pw, y - 3, 26, pct_text, kWhite, 2, true);

            y += bar_h + 36;
            if (!detail.empty()) {
                d.bold_font.DrawText(d.mapped, kColX, y, 25, ToUpper(detail), kMuted, 2);
                y += 38;
            }
            if (!footer.empty()) {
                d.regular_font.DrawWrapped(d.mapped, kColX, 588, kMaxW, 672, 21, 28, ToUpper(footer), kSubtle, 1);
            }
        } else {
            // Message / instruction layout (e.g. missing ISO or build error).
            if (!detail.empty()) {
                d.regular_font.DrawWrapped(d.mapped, kColX, y, kMaxW + 48, 576, 23, 31, detail, kBody, 0);
            }
            if (!footer.empty()) {
                // Circular green-ringed (A) prompt badge aligned to the same menu column, like Black's "A CONFIRM".
                int badge_cy = 626;
                FillCircleAA(d.mapped, float(kColX + 14), float(badge_cy), 14.0f, {24, 34, 22, 255}, {122, 184, 88, 255},
                             2.5f);
                int aw = d.bold_font.MeasureWidth(19, "A", 0);
                d.bold_font.DrawText(d.mapped, kColX + 14 - aw / 2, badge_cy - 10, 19, "A", {188, 232, 148, 255}, 0);
                int next_x = d.bold_font.DrawText(d.mapped, kColX + 40, badge_cy - 13, 24, ToUpper(footer), kWhite, 2, true);
                if (!secondary_footer.empty()) {
                    int bx = next_x + 48;
                    FillCircleAA(d.mapped, float(bx + 14), float(badge_cy), 14.0f, {36, 22, 22, 255},
                                 {194, 96, 86, 255}, 2.5f);
                    int bw = d.bold_font.MeasureWidth(19, "B", 0);
                    d.bold_font.DrawText(d.mapped, bx + 14 - bw / 2, badge_cy - 10, 19, "B", {238, 152, 142, 255}, 0);
                    d.bold_font.DrawText(d.mapped, bx + 40, badge_cy - 13, 24, ToUpper(secondary_footer), kMuted, 2, true);
                }
            }
        }
    }

    vkResetCommandBuffer(d.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(d.cmd, &bi);

    if (dirty) {
        VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_dst.srcQueueFamilyIndex = to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = d.img;
        to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_dst.oldLayout = d.uploaded ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcAccessMask = d.uploaded ? VK_ACCESS_TRANSFER_READ_BIT : 0;
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(d.cmd, d.uploaded ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_dst);

        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {kWidth, kHeight, 1};
        vkCmdCopyBufferToImage(d.cmd, d.staging_buf, d.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        VkImageMemoryBarrier to_src = to_dst;
        to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(d.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &to_src);
        d.uploaded = true;
    }

    d.xr->CopyScreen(d.cmd, d.img, VK_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight);
    vkEndCommandBuffer(d.cmd);

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &d.cmd;
    vkQueueSubmit(d.queue, 1, &si, d.fence);
    d.xr->EndFrame();
}

void ShowQuestMessage(const std::string& title, const std::string& body) {
    if (QuestSetupActive()) {
        ActiveJni j;
        if (!j.env || !j.activity) return;
        jclass cls = j.env->GetObjectClass(j.activity);
        jmethodID mid = cls ? j.env->GetMethodID(cls, "showMessage", "(Ljava/lang/String;Ljava/lang/String;)V")
                            : nullptr;
        if (mid) {
            jstring jt = j.env->NewStringUTF(title.c_str());
            jstring jb = j.env->NewStringUTF(body.c_str());
            j.env->CallVoidMethod(j.activity, mid, jt, jb);
            if (j.env->ExceptionCheck()) j.env->ExceptionClear();
            j.env->DeleteLocalRef(jt);
            j.env->DeleteLocalRef(jb);
        }
        if (cls) j.env->DeleteLocalRef(cls);
        return;
    }
    QuestScreen screen;
    if (!screen.Open()) return;
    auto start = std::chrono::steady_clock::now();
    bool armed = false;
    while (!screen.QuitRequested()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) return;
        }
        screen.Present(title, "NOTICE", body, -1.0f, "CLOSE");
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        if (elapsed.count() > 800) {
            Tracking tr = ReadTracking();
            bool pressed = false;
            for (const auto& h : tr.hands) {
                if (h.primary || h.secondary || h.trigger > 0.7f || h.menu) pressed = true;
            }
            if (!pressed) armed = true;
            else if (armed) break;
        }
        if (elapsed.count() > 60000) break;
    }
}

bool ShowQuestActionPrompt(const std::string& title, const std::string& stage, const std::string& body,
                           const std::string& confirm_label, const std::string& cancel_label,
                           const std::string& checkbox_label, bool* checkbox_value) {
    if (QuestSetupActive()) {
        ActiveJni j;
        if (!j.env || !j.activity) return false;
        jclass cls = j.env->GetObjectClass(j.activity);
        bool with_checkbox = !checkbox_label.empty() && checkbox_value != nullptr;
        jmethodID mid =
            cls ? j.env->GetMethodID(
                      cls, with_checkbox ? "showPromptWithCheckbox" : "showPrompt",
                      with_checkbox
                          ? "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Z)Z"
                          : "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z")
                : nullptr;
        bool ok = false;
        if (mid) {
            jstring j1 = j.env->NewStringUTF(title.c_str());
            jstring j2 = j.env->NewStringUTF(stage.c_str());
            jstring j3 = j.env->NewStringUTF(body.c_str());
            jstring j4 = j.env->NewStringUTF(confirm_label.c_str());
            jstring j5 = j.env->NewStringUTF(cancel_label.c_str());
            if (with_checkbox) {
                jstring j6 = j.env->NewStringUTF(checkbox_label.c_str());
                ok = j.env->CallBooleanMethod(j.activity, mid, j1, j2, j3, j4, j5, j6,
                                              *checkbox_value ? JNI_TRUE : JNI_FALSE) == JNI_TRUE;
                j.env->DeleteLocalRef(j6);
            } else {
                ok = j.env->CallBooleanMethod(j.activity, mid, j1, j2, j3, j4, j5) == JNI_TRUE;
            }
            if (j.env->ExceptionCheck()) {
                j.env->ExceptionClear();
                ok = false;
            } else if (with_checkbox) {
                jmethodID cb_mid = cls ? j.env->GetMethodID(cls, "getPromptCheckboxValue", "()Z") : nullptr;
                if (cb_mid) {
                    jboolean checked = j.env->CallBooleanMethod(j.activity, cb_mid);
                    if (j.env->ExceptionCheck()) j.env->ExceptionClear();
                    else *checkbox_value = (checked == JNI_TRUE);
                }
            }
            j.env->DeleteLocalRef(j1);
            j.env->DeleteLocalRef(j2);
            j.env->DeleteLocalRef(j3);
            j.env->DeleteLocalRef(j4);
            j.env->DeleteLocalRef(j5);
        }
        if (cls) j.env->DeleteLocalRef(cls);
        return ok;
    }
    QuestScreen screen;
    if (!screen.Open()) return false;
    auto start = std::chrono::steady_clock::now();
    bool armed = false;
    while (!screen.QuitRequested()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) return false;
        }
        screen.Present(title, stage, body, -1.0f, confirm_label, cancel_label);
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        if (elapsed.count() > 450) {
            Tracking tr = ReadTracking();
            bool confirm = false;
            bool cancel = false;
            for (const auto& h : tr.hands) {
                if (h.primary || h.trigger > 0.7f) confirm = true;
                if (h.secondary || h.menu) cancel = true;
            }
            if (!confirm && !cancel) {
                armed = true;
            } else if (armed) {
                return confirm && !cancel;
            }
        }
    }
    return false;
}

bool QuestSetupActive() { return g_setup_vm != nullptr && g_setup_activity != nullptr; }

void QuestSetupUpdate(const std::string& title, const std::string& stage, const std::string& detail,
                      float fraction, const std::string& footer) {
    if (!QuestSetupActive()) return;
    ActiveJni j;
    if (!j.env || !j.activity) return;
    jclass cls = j.env->GetObjectClass(j.activity);
    jmethodID mid =
        cls ? j.env->GetMethodID(cls, "updateProgress",
                                 "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;FLjava/lang/String;)V")
            : nullptr;
    if (mid) {
        jstring j1 = j.env->NewStringUTF(title.c_str());
        jstring j2 = j.env->NewStringUTF(stage.c_str());
        jstring j3 = j.env->NewStringUTF(detail.c_str());
        jstring j4 = j.env->NewStringUTF(footer.c_str());
        j.env->CallVoidMethod(j.activity, mid, j1, j2, j3, jfloat(fraction), j4);
        if (j.env->ExceptionCheck()) j.env->ExceptionClear();
        j.env->DeleteLocalRef(j1);
        j.env->DeleteLocalRef(j2);
        j.env->DeleteLocalRef(j3);
        j.env->DeleteLocalRef(j4);
    }
    if (cls) j.env->DeleteLocalRef(cls);
}

bool QuestSetupCancelled() { return QuestSetupActive() && QuestActivityCallInt("isSetupCancelled") != 0; }

int QuestActivityCallInt(const char* method) {
    ActiveJni j;
    if (!j.env || !j.activity) return -1;
    jclass cls = j.env->GetObjectClass(j.activity);
    jmethodID mid = cls ? j.env->GetMethodID(cls, method, "()I") : nullptr;
    int result = mid ? int(j.env->CallIntMethod(j.activity, mid)) : -1;
    if (j.env->ExceptionCheck()) {
        j.env->ExceptionClear();
        result = -1;
    }
    if (cls) j.env->DeleteLocalRef(cls);
    return result;
}

std::string QuestActivityCallString(const char* method) {
    ActiveJni j;
    if (!j.env || !j.activity) return "game.iso";
    jclass cls = j.env->GetObjectClass(j.activity);
    jmethodID mid = cls ? j.env->GetMethodID(cls, method, "()Ljava/lang/String;") : nullptr;
    std::string out = "game.iso";
    if (mid) {
        auto jstr = static_cast<jstring>(j.env->CallObjectMethod(j.activity, mid));
        if (j.env->ExceptionCheck()) {
            j.env->ExceptionClear();
        } else if (jstr) {
            if (const char* utf = j.env->GetStringUTFChars(jstr, nullptr)) {
                out = utf;
                j.env->ReleaseStringUTFChars(jstr, utf);
            }
            j.env->DeleteLocalRef(jstr);
        }
    }
    if (cls) j.env->DeleteLocalRef(cls);
    return out;
}

void QuestActivityCallVoid(const char* method) {
    ActiveJni j;
    if (!j.env || !j.activity) return;
    jclass cls = j.env->GetObjectClass(j.activity);
    jmethodID mid = cls ? j.env->GetMethodID(cls, method, "()V") : nullptr;
    if (mid) {
        j.env->CallVoidMethod(j.activity, mid);
        if (j.env->ExceptionCheck()) j.env->ExceptionClear();
    }
    if (cls) j.env->DeleteLocalRef(cls);
}

}  // namespace vr

extern "C" JNIEXPORT jboolean JNICALL Java_org_blackvr_game_SetupActivity_nativeRunSetup(JNIEnv* env, jobject thiz) {
    static std::atomic<bool> running{false};
    if (running.exchange(true)) return JNI_FALSE;
    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK || !vm) {
        running = false;
        return JNI_FALSE;
    }
    vr::g_setup_vm = vm;
    vr::g_setup_activity = env->NewGlobalRef(thiz);
    logx::Init((app::ExeDir() / "logs").string(), "setup", false);
    {
        std::error_code ec;
        std::filesystem::path assets = app::ExeDir() / "assets";
        std::filesystem::create_directories(assets, ec);
        std::filesystem::remove(assets / "game.iso.tmp", ec);
    }
    app::GameFiles game;
    bool ok = app::FindGame(game) && app::PrepareGameCode(game);
    jobject ref = vr::g_setup_activity;
    vr::g_setup_activity = nullptr;
    vr::g_setup_vm = nullptr;
    if (ref) env->DeleteGlobalRef(ref);
    running = false;
    return ok ? JNI_TRUE : JNI_FALSE;
}
#endif
