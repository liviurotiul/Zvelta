#include "pixel_gui.h"
#include "gui_platform.h"
#include "zvelta_mark.h"
#include <emmintrin.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gui {

// ---------------------------------------------------------------- font
static const uint8_t* glyph(char ch) {
    static const struct { char c; uint8_t r[7]; } F[] = {
        {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
        {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
        {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
        {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
        {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
        {'A', {0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
        {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
        {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
        {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
        {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
        {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
        {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
        {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
        {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
        {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
        {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
        {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
        {'Y', {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
        {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}}, {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
        {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}}, {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
        {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}}, {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
        {'/', {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}}, {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
        {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}}, {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
        {'#', {0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}}, {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
        {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}}, {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
        {'*', {0x00, 0x15, 0x0E, 0x1F, 0x0E, 0x15, 0x00}}, {'\'', {0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}},
        {',', {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}}, {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
        {'&', {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}}, {';', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08}},
        {'"', {0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}}, {'~', {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}},
        {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}}, {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
        {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}}, {'\\', {0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00}},
        {'^', {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}}, {'$', {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}},
        {'@', {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0F}}, {'`', {0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00}},
        {'{', {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02}}, {'}', {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08}},
        {kGlyphSharp, {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}}, {kGlyphFlat, {0x10, 0x10, 0x16, 0x19, 0x11, 0x12, 0x1C}},
        {kGlyphUp, {0x00, 0x04, 0x0E, 0x1F, 0x00, 0x00, 0x00}}, {kGlyphDown, {0x00, 0x00, 0x00, 0x1F, 0x0E, 0x04, 0x00}},
        {kGlyphUndo, {0x04, 0x0C, 0x1E, 0x0D, 0x05, 0x01, 0x0E}}, {kGlyphRedo, {0x04, 0x06, 0x0F, 0x16, 0x14, 0x10, 0x0E}},
        {kGlyphNote, {0x02, 0x03, 0x02, 0x02, 0x0E, 0x1E, 0x0C}}, {kGlyphDot, {0x00, 0x0E, 0x1F, 0x1F, 0x1F, 0x0E, 0x00}},
        {kGlyphDegree, {0x0C, 0x12, 0x12, 0x0C, 0x00, 0x00, 0x00}}, {kGlyphCross, {0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x00}},
    };
    static const struct Table {
        uint8_t r[256][7];
        Table() {
            std::memset(r, 0, sizeof r);
            for (auto& g : F) std::memcpy(r[(unsigned char)g.c], g.r, 7);
            for (int c = 'a'; c <= 'z'; ++c) std::memcpy(r[c], r[c - 32], 7);
        }
    } T;
    return T.r[(unsigned char)ch];
}

// ---------------------------------------------------------------- canvas
void Canvas::fill(int x, int y, int fw, int fh, uint32_t c) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + fw > w ? w : x + fw, y1 = y + fh > h ? h : y + fh;
    for (int j = y0; j < y1; ++j) {
        uint32_t* row = px.data() + (size_t)j * w;
        for (int i = x0; i < x1; ++i) row[i] = c;
    }
}
void Canvas::hline(int x0, int x1, int y, uint32_t c, int step) { for (int x = x0; x <= x1; x += step) put(x, y, c); }
void Canvas::vline(int x, int y0, int y1, uint32_t c, int step) { for (int y = y0; y <= y1; y += step) put(x, y, c); }
void Canvas::bevel(int x, int y, int bw, int bh, uint32_t hi, uint32_t lo) {
    hline(x, x + bw - 1, y, hi); vline(x, y, y + bh - 1, hi);
    hline(x, x + bw - 1, y + bh - 1, lo); vline(x + bw - 1, y, y + bh - 1, lo);
}
void Canvas::disc(int cx, int cy, int r, uint32_t c) {
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx)
            if (dx * dx + dy * dy <= r * r + r) put(cx + dx, cy + dy, c);
}
void Canvas::line(int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        put(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
void Canvas::lineAA(float x0, float y0, float x1, float y1, float width, uint32_t c) {
    const float r = width * 0.5f, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    const int ax = (int)std::floor(std::min(x0, x1) - r - 1), bx = (int)std::ceil(std::max(x0, x1) + r + 1);
    const int ay = (int)std::floor(std::min(y0, y1) - r - 1), by = (int)std::ceil(std::max(y0, y1) + r + 1);
    for (int y = ay; y <= by; ++y)
        for (int x = ax; x <= bx; ++x) {
            const float t = len2 > 1e-6f ? clamp01((((float)x - x0) * dx + ((float)y - y0) * dy) / len2) : 0.f;
            const float ex = (float)x - (x0 + t * dx), ey = (float)y - (y0 + t * dy);
            const float a = r + 0.5f - std::sqrt(ex * ex + ey * ey);
            if (a > 0.f) blend(x, y, c, a);
        }
}
int Canvas::textW(const char* s, int sc) { int n = (int)std::strlen(s); return n ? (n * 6 - 1) * sc : 0; }
void Canvas::text(int x, int y, const char* s, uint32_t c, int sc) {
    for (; *s; ++s, x += 6 * sc) {
        const uint8_t* g = glyph(*s);
        for (int r = 0; r < 7; ++r)
            for (int b = 0; b < 5; ++b)
                if (g[r] & (0x10 >> b)) fill(x + b * sc, y + r * sc, sc, sc, c);
    }
}
void Canvas::textC(int cx, int y, const char* s, uint32_t c, int sc) { text(cx - textW(s, sc) / 2, y, s, c, sc); }
void Canvas::textR(int rx, int y, const char* s, uint32_t c, int sc) { text(rx - textW(s, sc), y, s, c, sc); }
void Canvas::textEngraved(int cx, int y, const char* s, uint32_t ink, uint32_t hi) {
    textC(cx + 1, y + 1, s, hi);
    textC(cx, y, s, ink);
}

// ---------------------------------------------------------------- knob
const KnobGeom& knobGeom(KnobSize s) {
    //                  body cap ring dots ptr0 ptr1 lblDy lcdDy lcdW hitDx up down val lbl well ridges glow
    static const KnobGeom G[4] = {
        /* Hero     */ {22, 15, 28, 27, 3.f, 17.f, -42, 30, 57, 29, 43, 43, 8, 9, 32, true, true},
        /* Standard */ {16, 11, 22, 21, 2.f, 10.5f, -32, 21, 55, 28, 33, 33, 8, 9, 26, true, true},
        /* Small    */ {12, 8, 16, 15, 2.f, 7.f, -26, 18, 47, 24, 27, 31, 7, 6, 19, false, false},
        /* Button   */ {12, 8, 16, 0, 0.f, 0.f, -26, 18, 47, 24, 27, 31, 7, 8, 19, false, false},
    };
    const int i = (int)s;
    return G[i >= 0 && i < 4 ? i : 1];
}

namespace {
// text that fits maxW px: drop spaces first ("-12.0 DB" -> "-12.0DB"), then cut
void fitText(const char* in, int maxW, char* out, size_t n) {
    std::snprintf(out, n, "%s", in ? in : "");
    if (Canvas::textW(out) <= maxW) return;
    char* d = out;
    for (const char* p = out; *p; ++p) if (*p != ' ') *d++ = *p;
    *d = 0;
    while (Canvas::textW(out) > maxW && d > out) *--d = 0;
}
uint32_t scaleColour(uint32_t col, int num, int den) {
    const uint32_t r = ((col >> 16) & 255) * num / den, g = ((col >> 8) & 255) * num / den, b = (col & 255) * num / den;
    return (r << 16) | (g << 8) | b;
}
uint32_t towardWhite(uint32_t col) {
    const uint32_t r = (((col >> 16) & 255) + 510) / 3, g = (((col >> 8) & 255) + 510) / 3, b = ((col & 255) + 510) / 3;
    return (r << 16) | (g << 8) | b;
}
void upperCopy(char* out, size_t n, const char* in) {
    std::snprintf(out, n, "%s", in ? in : "");
    for (char* p = out; *p; ++p) *p = (char)std::toupper((unsigned char)*p);
}
} // namespace

static void drawButton(Canvas& c, int cx, int cy, bool on, const char* label, const char* value, bool active,
                       const KnobStyle& s) {
    const KnobGeom& g = knobGeom(KnobSize::Button);
    const int lw = Canvas::textW(label), ly = cy + g.labelDy;
    if (active) {
        c.fill(cx - lw / 2 - 2, ly - 1, lw + 4, 9, s.activeLabelBg);
        c.textC(cx, ly, label, s.activeLabel);
    } else {
        c.textEngraved(cx, ly, label, s.ink, s.inkHi);
    }
    // bezel well + square cap (pressed = shifted 1 px down, darker rim), LED strip on the cap
    const int W = 26, H = 18, x0 = cx - W / 2, y0 = cy - H / 2;
    c.fill(x0 - 2, y0 - 2, W + 4, H + 4, s.shadow);
    c.bevel(x0 - 2, y0 - 2, W + 4, H + 4, s.lcdLo, s.lcdHi);
    // hover lifts a released cap by a pixel and catches more light
    const bool lift = active && !on;
    const int dy = on ? 1 : lift ? -1 : 0;
    c.fill(x0, y0 + dy, W, H - 1, lift ? 0x34343A : 0x2A2A2E);
    c.bevel(x0, y0 + dy, W, H - 1, on ? 0x1A1A1E : lift ? 0x7C7C86 : 0x5A5A62, on ? 0x4A4A52 : 0x101014);
    if (lift) c.hline(x0, x0 + W - 1, y0 + H - 2, 0x08080A);
    else if (!on) c.hline(x0 + 1, x0 + W - 2, y0 + 1, 0x3A3A40);
    c.fill(x0 + 7, y0 + 4 + dy, W - 14, 4, on ? s.ringOn : s.ringOff);
    if (on) { c.hline(x0 + 6, x0 + W - 7, y0 + 3 + dy, s.ringGlow); c.hline(x0 + 6, x0 + W - 7, y0 + 8 + dy, s.ringGlow); }
    // LCD
    const int lx = cx - g.lcdW / 2, lyy = cy + g.lcdDy;
    c.fill(lx, lyy, g.lcdW, 13, s.lcdBg);
    c.bevel(lx - 1, lyy - 1, g.lcdW + 2, 15, s.lcdLo, s.lcdHi);
    char t[16];
    std::snprintf(t, sizeof t, "%s", value ? value : (on ? "ON" : "OFF"));
    c.textC(cx, lyy + 3, t, active || on ? s.lcdActive : s.lcdText);
}

void drawKnob(Canvas& c, int cx, int cy, KnobSize size, float v, const char* label, const char* value, bool active,
              const KnobStyle& s) {
    if (size == KnobSize::Button) { drawButton(c, cx, cy, v > 0.5f, label, value, active, s); return; }
    const double PI = 3.14159265358979;
    const KnobGeom& g = knobGeom(size);
    v = v < 0.f ? 0.f : v > 1.f ? 1.f : v;
    const int lw = Canvas::textW(label);
    const int ly = cy + g.labelDy;
    if (active) {
        c.fill(cx - lw / 2 - 2, ly - 1, lw + 4, 9, s.activeLabelBg);
        c.textC(cx, ly, label, s.activeLabel);
    } else {
        c.textEngraved(cx, ly, label, s.ink, s.inkHi);
    }

    const int N = g.dots;
    for (int k = 0; k < N; ++k) {
        const double t = (double)k / (N - 1);
        const double a = (225.0 - t * 270.0) * PI / 180.0;
        const int x = (int)std::lround(cx + g.ring * std::cos(a)) - 1;
        const int y = (int)std::lround(cy - g.ring * std::sin(a)) - 1;
        // the dot at the value fades in, so small moves are visible; the leading dot is the brightest
        const float on = clamp01(v * (float)(N - 1) - (float)k + 1.0001f);
        const bool lit = t <= v + 1e-4, lead = lit && v * (float)(N - 1) - (float)k < 0.9999f;
        c.fill(x, y, 2, 2, lead ? mixColour(s.ringOn, 0xFFFFFF, active ? 0.65f : 0.4f) : mixColour(s.ringOff, s.ringOn, lit ? 1.f : on * 0.85f));
        if (lit && g.glow) { c.put(x - 1, y, s.ringGlow); c.put(x + 2, y + 1, s.ringGlow); }
    }

    const int R = g.body, CR = g.cap;
    c.disc(cx + 2, cy + 2, R, s.shadow);
    static const uint32_t skirt[4] = {0x1C1C1C, 0x2A2A2A, 0x3A3A3A, 0x545454};
    static const uint32_t cap[4] = {0x303030, 0x3A3A3A, 0x464646, 0x5A5A5A};
    const double ridgeK = (size == KnobSize::Hero ? 32.0 : 24.0) / PI; // 64 / 48 ridges
    for (int dy = -R; dy <= R; ++dy)
        for (int dx = -R; dx <= R; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > R * R + R) continue;
            const double l = (-dx - dy) / (R * 1.41421356);
            int band = (int)((l * 0.5 + 0.5) * 4.0);
            band = band < 0 ? 0 : band > 3 ? 3 : band;
            uint32_t col;
            if (d2 > (R - 1) * (R - 1) + 8) col = 0x101010;
            else if (d2 <= CR * CR + 6) {
                col = cap[band];
                if (d2 > (CR - 1) * (CR - 1) + 5) col = band >= 3 ? 0x8A8A8A : band >= 2 ? 0x6A6A6A : 0x222222;
            } else if (g.ridges) {
                const int ridge = (int)std::floor((std::atan2((double)dy, (double)dx) + PI) * ridgeK);
                col = skirt[(ridge & 1) ? (band > 0 ? band - 1 : 0) : band];
            } else {
                col = skirt[band > 0 ? band - 1 : 0];
            }
            c.put(cx + dx, cy + dy, col);
        }

    drawKnobPointer(c, cx, cy, g.ptr0, g.ptr1, v, 2.0f, s.pointer);

    const int lx = cx - g.lcdW / 2, lcy = cy + g.lcdDy;
    c.fill(lx + 1, lcy + 1, g.lcdW - 2, 11, s.lcdBg);
    c.bevel(lx, lcy, g.lcdW, 13, s.lcdLo, s.lcdHi);
    char val[48];
    fitText(value, g.lcdW - 4, val, sizeof val);
    c.textC(cx, lcy + 3, val, active ? s.lcdActive : s.lcdText);
}

void drawKnobPointer(Canvas& c, int cx, int cy, float r0, float r1, float v, float width, uint32_t col) {
    const double a = (225.0 - clamp01(v) * 270.0) * 3.14159265358979 / 180.0;
    const float ca = (float)std::cos(a), sa = (float)-std::sin(a);
    c.lineAA((float)cx + r0 * ca, (float)cy + r0 * sa, (float)cx + r1 * ca, (float)cy + r1 * sa, width, col);
}

void drawKnob(Canvas& c, int cx, int cy, float v, const char* label, const char* value, bool active, const KnobStyle& s) {
    drawKnob(c, cx, cy, KnobSize::Standard, v, label, value, active, s);
}

// ---------------------------------------------------------------- panel sections
void drawSeparator(Canvas& c, int y, const PanelStyle& ps) {
    c.hline(8, c.w - 9, y, ps.grooveLo);
    c.hline(8, c.w - 9, y + 1, ps.grooveHi);
}

void drawSections(Canvas& c, const Section* s, int n, const PanelStyle& ps) {
    using namespace layout;
    for (int i = 0; i < n; ++i) {
        const int x0 = colLeft(s[i].col0), x1 = colRight(s[i].col1);
        const int cx = (x0 + x1 + 1) / 2;
        const char* t = s[i].title ? s[i].title : "";
        const int tw = Canvas::textW(t);
        const int tl = cx - tw / 2, tr = tl + tw - 1;
        if (tw) {
            c.hline(x0 + 4, tl - 4, kBracketY, ps.bracket);
            c.hline(tr + 4, x1 - 4, kBracketY, ps.bracket);
            c.text(tl + 1, kTitleY + 1, t, ps.inkHi);
            c.text(tl, kTitleY, t, ps.ink);
        } else {
            c.hline(x0 + 4, x1 - 4, kBracketY, ps.bracket);
        }
        c.vline(x0 + 4, kBracketY, kBracketY + 3, ps.bracket);
        c.vline(x1 - 4, kBracketY, kBracketY + 3, ps.bracket);
        // groove where this section meets the next one
        for (int j = 0; j < n; ++j)
            if (s[j].col0 == s[i].col1 + 1) {
                const int b = colLeft(s[j].col0);
                c.vline(b - 1, kPanelY0, kPanelY1, ps.grooveLo);
                c.vline(b, kPanelY0, kPanelY1, ps.grooveHi);
            }
    }
}

// ---------------------------------------------------------------- CRT parts
void drawCrtScreen(Canvas& c, const CrtStyle& s) {
    using namespace layout;
    const Rect& b = kBezel;
    const Rect& r = kScreen;
    if (s.bezelDrawn) {
        c.fill(b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1, s.bezel);
        c.bevel(b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1, s.bezelLo, s.bezelHi);
        if (s.corner != 0xFFFFFFFFu) {
            c.put(b.x0, b.y0, s.corner); c.put(b.x1, b.y0, s.corner);
            c.put(b.x0, b.y1, s.corner); c.put(b.x1, b.y1, s.corner);
        }
    }
    c.fill(r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, s.screen);
    c.bevel(r.x0 - 1, r.y0 - 1, r.x1 - r.x0 + 3, r.y1 - r.y0 + 3, 0x000000, s.bezelHi);
    c.hline(28, 371, kHeaderDivY, s.dim, 2);
    c.vline(kReadoutDivX, 47, 88, s.dim, 2);
}

int drawCrtHeader(Canvas& c, const char* name, const char* descriptor, const Sprite* sprite, const CrtStyle& s,
                  int spriteYOffset) {
    using namespace layout;
    char nm[24], ds[24];
    upperCopy(nm, sizeof nm, name);
    upperCopy(ds, sizeof ds, descriptor);
    c.text(28, 18, nm, s.bright, 2);
    const int sx = 28 + Canvas::textW(nm, 2) + 4;
    if (sprite && sprite->rows && sx + sprite->w - 1 <= kTitle.x1) {
        for (int y = 0; y < sprite->h && y < 14; ++y)
            for (int x = 0; x < sprite->w && x < 24 && sprite->rows[y][x]; ++x) {
                const char ch = sprite->rows[y][x];
                const uint32_t col = ch == '#' ? s.bright : ch == '+' ? s.mid : ch == '-' ? s.dim : 0xFFFFFFFFu;
                if (col != 0xFFFFFFFFu) c.put(sx + x, 18 + y + spriteYOffset, col);
            }
    }
    if (ds[0]) c.text(28, 34, ds, s.dim);
    return sx <= kTitle.x1 ? sx : -1;
}

int hitPresetSelector(int x, int y) {
    const Rect& r = layout::kPreset;
    if (!r.contains(x, y)) return 0;
    if (x <= r.x0 + 13) return 1;
    if (x >= r.x1 - 13) return 3;
    return 2;
}

void drawPresetSelector(Canvas& c, const char* category, int index, int count, const char* name, bool modified,
                        const CrtStyle& s, int hot) {
    c.notes.crt = true;
    c.notes.crtStyle = s;
    const Rect& r = layout::kPreset;
    const uint32_t frame = hot ? s.dim : s.faint;
    c.bevel(r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, frame, frame);
    char buf[48];
    upperCopy(buf, sizeof buf, category && category[0] ? category : "PRESET");
    c.text(184, 17, buf, s.dim);
    if (count > 0) {
        std::snprintf(buf, sizeof buf, "%02d/%02d", index + 1, count);
        c.textR(357, 17, buf, s.dim);
        if (modified) c.text(358, 17, "*", s.bright);
    }
    c.text(172, 26, "<", hot == 1 ? s.bright : s.mid, 2);
    c.text(358, 26, ">", hot == 3 ? s.bright : s.mid, 2);
    upperCopy(buf, sizeof buf, name);
    if (Canvas::textW(buf, 2) <= 166) {
        c.textC(270, 26, buf, s.bright, 2);
    } else {
        char fit[48];
        fitText(buf, 166, fit, sizeof fit);
        c.textC(270, 30, fit, s.bright);
    }
}

void drawPanelLabel(Canvas& c, const Rect& panel, const char* label, const CrtStyle& s) {
    if (!label || !label[0]) return;
    c.fill(panel.x0 + 1, panel.y0 + 1, Canvas::textW(label) + 2, 9, s.screen);
    c.text(panel.x0 + 2, panel.y0 + 2, label, s.dim);
}

// ---------------------------------------------------------------- bottom strip
void drawVents(Canvas&, uint32_t, uint32_t) {}

// Remember the mark for the Editor, which draws it at output resolution. Colours left on kAuto: the accent,
// pushed away from the case colour until it reads, with a light top edge and an engraving line below.
// Editors that still draw something where the mark goes (vents, stripes): cover it with clean case material from
// the middle of the strip, same rows, so gradients and textures match.
static void clearMarkBox(Canvas& c) {
    const Rect& b = kMarkBox;
    const int w = b.x1 - b.x0 + 4;
    auto busy = [&](int x0) { // pixels that do not look like plain case
        int hist[16] = {}, n = 0;
        for (int y = b.y0; y <= b.y1; ++y) for (int x = 0; x < w; ++x) ++hist[luma(c.get(x0 + x, y)) >> 4];
        const int top = (int)(std::max_element(hist, hist + 16) - hist);
        for (int k = 0; k < 16; ++k) if (std::abs(k - top) > 1) n += hist[k];
        return n;
    };
    const int area = w * (b.y1 - b.y0 + 1);
    if (busy(b.x0) * 12 < area) return;
    int best = -1, least = area / 12;
    for (int x = 90; x + w < 372; x += 4) { const int n = busy(x); if (n < least) { least = n; best = x; } }
    if (best < 0) return;
    for (int y = b.y0; y <= b.y1; ++y) for (int x = 0; x < w; ++x) c.put(b.x0 + x, y, c.get(best + x, y));
}

static void noteBrand(Canvas& c, const char* name, const char* version, const PanelStyle& ps) {
    Canvas::Notes& n = c.notes;
    std::snprintf(n.name, sizeof n.name, "%s", name ? name : "");
    std::snprintf(n.version, sizeof n.version, "%s", version ? version : "");
    int bg = 0, cnt = 0;
    for (int y = 254; y < 268; y += 3)
        for (int x = 20; x < 78; x += 5) { bg += luma(c.get(x, y)); ++cnt; }
    bg /= cnt;
    const bool dark = bg < 120;
    uint32_t col = ps.brand;
    if (col == PanelStyle::kAuto) {
        col = ps.accent ? ps.accent : ps.ink;
        for (int k = 0; k < 6 && std::abs(luma(col) - bg) < (dark ? 95 : 75); ++k) col = mixColour(col, dark ? 0xFFFFFF : ps.ink, 0.2f);
    }
    n.brand = true;
    // on a light case the script gets darker towards the bottom instead of lighter towards the top
    n.brandHi = ps.brandHi != PanelStyle::kAuto ? ps.brandHi : dark ? mixColour(col, 0xFFFFFF, 0.55f) : col;
    n.brandCol = dark || ps.brand != PanelStyle::kAuto ? col : mixColour(col, ps.ink, 0.35f);
    n.brandShadow = ps.brandShadow != PanelStyle::kAuto ? ps.brandShadow
                    : dark ? mixColour(c.get(78, 262), 0x000000, 0.7f) : mixColour(c.get(78, 262), 0xFFFFFF, 0.6f);
}

int drawBottomStrip(Canvas& c, const char* name, const char* version, BadgeFn badge, const StripLed* leds, int n,
                    const PanelStyle& ps) {
    using namespace layout;
    drawSeparator(c, kSepBottom, ps);
    if (ps.brandClear) clearMarkBox(c);
    noteBrand(c, name, version, ps);
    const int y = kStripTextY;
    char nm[32], ver[16] = "";
    upperCopy(nm, sizeof nm, name);
    if (version && version[0]) { // "1.2.1" -> "V1.2"
        int dots = 0, k = 0;
        ver[k++] = 'V';
        for (const char* p = version; *p && k < 14; ++p) {
            if (*p == '.' && ++dots == 2) break;
            ver[k++] = *p;
        }
        ver[k] = 0;
    }
    int x = 84;
    c.text(x + 1, y + 1, nm, ps.shadow);
    c.text(x, y, nm, ps.ink);
    x += Canvas::textW(nm);
    if (ver[0]) {
        x += 6;
        c.text(x + 1, y + 1, ver, ps.shadow);
        c.text(x, y, ver, ps.accent);
        x += Canvas::textW(ver);
    }
    x += 8;
    if (badge) { badge(c, x, 256); x += 30; }
    // LEDs right to left; the last one ends at x 379. 34 px per group, more if a label needs it.
    int right = 379;
    for (int i = n - 1; i >= 0; --i) {
        const StripLed& L = leds[i];
        const int lx = right - 7;
        c.fill(lx, 258, 8, 6, scaleColour(L.on, 1, 4));
        c.fill(lx + 1, 259, 6, 4, L.lit ? L.on : scaleColour(L.on, 1, 3));
        if (L.lit) {
            c.put(lx + 2, 259, towardWhite(L.on));
            for (int k = 0; k < 8; ++k) { c.blend(lx + k, 257, L.on, 0.22f); c.blend(lx + k, 264, L.on, 0.22f); } // light on the case
            for (int k = 0; k < 6; ++k) { c.blend(lx - 1, 258 + k, L.on, 0.22f); c.blend(lx + 8, 258 + k, L.on, 0.22f); }
        }
        int left = lx;
        if (L.label && L.label[0]) {
            c.textR(lx - 3 + 1, y + 1, L.label, ps.shadow);
            c.textR(lx - 3, y, L.label, ps.ink);
            left = lx - 3 - Canvas::textW(L.label);
        }
        right = std::min(right - 34, left - 7);
    }
    return x;
}

// ---------------------------------------------------------------- user settings
namespace {
const int kScales2[] = {2, 3, 4, 5, 6, 8};           // supported scales x 2
const int kCanvasW = 400, kCanvasH = 270;
const Rect kNoRect{0, 0, -1, -1};

int snapScale2(float s) {
    int best = 4;
    float err = 1e9f;
    for (int k : kScales2) if (std::fabs((float)k * 0.5f - s) < err) { err = std::fabs((float)k * 0.5f - s); best = k; }
    return best;
}
struct Settings { bool loaded = false; int s2 = 4; bool anim = true; std::string text; };
Settings& settings(bool reload = false) {
    static Settings S;
    if (S.loaded && !reload) return S;
    S = Settings();
    S.loaded = true;
    if (!platform::readSettings(S.text)) return S;
    for (size_t p = 0; p < S.text.size();) {
        size_t e = S.text.find('\n', p);
        if (e == std::string::npos) e = S.text.size();
        const std::string line = S.text.substr(p, e - p);
        float f = 0.f;
        int i = 0;
        if (std::sscanf(line.c_str(), "scale=%f", &f) == 1 && f >= 0.5f && f <= 8.f) S.s2 = snapScale2(f);
        if (std::sscanf(line.c_str(), "animation=%d", &i) == 1) S.anim = i != 0;
        p = e + 1;
    }
    return S;
}
void saveSetting(const char* key, const char* value) { // keeps the lines it does not know
    Settings& S = settings(true);                      // another plugin may have written since
    std::string out;
    const std::string k = std::string(key) + "=";
    for (size_t p = 0; p < S.text.size();) {
        size_t e = S.text.find('\n', p);
        if (e == std::string::npos) e = S.text.size();
        const std::string line = S.text.substr(p, e - p);
        if (!line.empty() && line.compare(0, k.size(), k) != 0) out += line + "\n";
        p = e + 1;
    }
    out += k + value + "\n";
    platform::writeSettings(out);
    S.text = out;
}
} // namespace

float preferredScale() { return (float)settings(true).s2 * 0.5f; }
void setPreferredScale(float s) {
    char v[16];
    const int s2 = snapScale2(s);
    std::snprintf(v, sizeof v, "%d%s", s2 / 2, s2 & 1 ? ".5" : "");
    saveSetting("scale", v);
    settings().s2 = s2;
}
bool animationEnabled() { return settings().anim; }
void setAnimationEnabled(bool on) {
    saveSetting("animation", on ? "1" : "0");
    settings().anim = on;
}
void scaledSize(int& w, int& h) {
    const int s2 = snapScale2(preferredScale());
    w = w * s2 / 4;
    h = h * s2 / 4;
}
void constrainSize(int& w, int& h) {
    int best = 4;
    double err = 1e30;
    for (int k : kScales2) {
        const double a = w / (kCanvasW * k * 0.5) - 1.0, b = h / (kCanvasH * k * 0.5) - 1.0, e = std::fabs(a) + std::fabs(b);
        if (e < err) { err = e; best = k; }
    }
    w = kCanvasW * best / 2;
    h = kCanvasH * best / 2;
}

// ---------------------------------------------------------------- editor: life cycle
Editor::Editor(PluginCore* core, int canvasW, int canvasH, int scale)
    : core_(core), alive_(std::make_shared<bool>(true)), s2_(snapScale2((float)scale)), session_(std::make_shared<EditorSession>()) {
    presetTip_[0] = "Step back to the previous preset.";
    presetTip_[1] = "Click to open the list of all presets. A * after the number means a knob was changed since the preset was loaded.";
    presetTip_[2] = "Step forward to the next preset.";
    cv_.resize(canvasW, canvasH);
    resizeOutput();
}

Editor::~Editor() {
    close();
    *alive_ = false;
}

void Editor::opened() {
    settings(true);
    live_ = true;
    fx_.clear();
    allDirty_ = true;
    bootAt_ = animationEnabled() ? frame_ + 1 : 0;
    glint_ = 0;
    rng_ = Rng(platform::millis() * 2654435761u + 1u);
    ++frame_;
    renderFrame();
}

void Editor::closing() {
    evUp();
    endWheel();
    overlay_ = Overlay::Closed;
    hover_ = -1;
    mouseX_ = mouseY_ = -1;
    wantScale_ = 0.f;
    bootAt_ = 0;
    live_ = false;
}

void Editor::resizeOutput() {
    out_.assign((size_t)width() * (size_t)height(), 0);
    allDirty_ = true;
}

void Editor::setScale(float s) {
    const int s2 = snapScale2(s);
    if (s2 == s2_) return;
    // a drag anchored in old pixels would jump
    evUp();
    s2_ = s2;
    resizeOutput();
    if (native_) {
        nativeResize();
        renderFrame();
    }
}

bool Editor::resizeTo(int w, int h) {
    int best = kScales2[0];
    for (int k : kScales2) if (cv_.w * k / 2 <= w && cv_.h * k / 2 <= h) best = k;
    setScale((float)best * 0.5f);
    return true;
}

Rect Editor::knobHitBox(size_t i) const {
    const Knob& k = knobs_[i];
    const KnobGeom& g = knobGeom(k.size);
    return {k.cx - g.hitDx, k.cy - g.hitUp, k.cx + g.hitDx, k.cy + g.hitDown};
}

Rect Editor::knobFootprint(size_t i) const {
    const Knob& k = knobs_[i];
    const KnobGeom& g = knobGeom(k.size);
    const int half = std::max({g.ring + 1, g.lcdW / 2 + 1, (6 * g.maxLabel - 1) / 2 + 2});
    return {k.cx - half, k.cy + g.labelDy - 1, k.cx + half - 1, k.cy + g.lcdDy + 12};
}

int Editor::hitKnob(int x, int y) const {
    for (size_t i = 0; i < knobs_.size(); ++i)
        if (knobHitBox(i).contains(x, y)) return (int)i;
    return -1;
}

void Editor::addKnob(int param, int cx, int cy, KnobSize size) { knobs_.push_back({param, cx, cy, size}); }
void Editor::addHero(int param, int col) { addKnob(param, layout::colX(col), layout::kHeroY, KnobSize::Hero); }
void Editor::addPair(int col, int topParam, int bottomParam) {
    if (topParam >= 0) addKnob(topParam, layout::colX(col), layout::kRowTop);
    if (bottomParam >= 0) addKnob(bottomParam, layout::colX(col), layout::kRowBottom);
}
void Editor::addSmall(int topParam, int bottomParam) {
    const int x = layout::colX(layout::kOutputCol);
    if (topParam >= 0) addKnob(topParam, x, layout::kSmallTop, KnobSize::Small);
    if (bottomParam >= 0) addKnob(bottomParam, x, layout::kSmallBottom, KnobSize::Small);
}
void Editor::addButton(int param, int cx, int cy, bool momentary, bool shiftLatch) {
    knobs_.push_back({param, cx, cy, KnobSize::Button, momentary, momentary && shiftLatch});
}
void Editor::addTriangle(int col0, int col1, std::initializer_list<int> params) {
    const int k = (int)params.size(), top = (k + 1) / 2, bottom = k - top;
    const int mid2 = layout::colX(col0) + layout::colX(col1); // 2 x span centre
    int i = 0;
    for (int p : params) {
        if (i < top) addKnob(p, layout::colX(col0 + i), layout::kRowTop);
        else addKnob(p, (mid2 - 60 * (bottom - 1)) / 2 + 60 * (i - top), layout::kRowBottom);
        ++i;
    }
}

// ---------------------------------------------------------------- undo, A/B
Editor::State Editor::snapshot() const {
    State s;
    s.program = core_->currentProgram();
    s.v.resize((size_t)core_->numParams());
    for (size_t i = 0; i < s.v.size(); ++i) s.v[i] = core_->param((int)i);
    return s;
}

// from = the state being left. onlyParam >= 0: a single knob was moved; parameters the plugin moved along with
// it are restored too, unless something else (automation) has changed them since.
void Editor::apply(const State& s, const State& from, int onlyParam) {
    const size_t n = (size_t)core_->numParams();
    if (s.v.size() != n || from.v.size() != n) return;
    const bool program = onlyParam < 0 && s.program != core_->currentProgram() && s.program < core_->numPrograms();
    if (program) core_->loadProgram(s.program);
    // one complete gesture after the other: some plugins edit a linked parameter inside a gesture
    auto put = [&](size_t i) {
        core_->guiBegin((int)i);
        core_->guiSet((int)i, s.v[i]);
        core_->guiEnd((int)i);
    };
    std::vector<size_t> todo;
    if (onlyParam >= 0) todo.push_back((size_t)onlyParam);
    for (size_t i = 0; i < n; ++i) {
        if ((int)i == onlyParam) continue;
        const bool differs = std::fabs(s.v[i] - from.v[i]) > 1e-6f, untouched = std::fabs(core_->param((int)i) - from.v[i]) < 1e-6f;
        if (program || (onlyParam < 0 ? differs || !untouched : differs && untouched)) todo.push_back(i);
    }
    for (size_t i : todo) put(i);
    for (size_t i : todo) if (std::fabs(core_->param((int)i) - s.v[i]) > 1e-6f) put(i); // moved again by a linked one
    if (onlyParam < 0 && core_->host) core_->host->updateDisplay();
}

void Editor::record(State&& before, int param) {
    if ((int)before.v.size() != core_->numParams()) return;
    State now = snapshot();
    bool diff = param < 0 && before.program != now.program;
    for (size_t i = 0; i < now.v.size() && !diff; ++i)
        diff = (param < 0 || (int)i == param) && std::fabs(before.v[i] - now.v[i]) > 1e-6f;
    if (!diff) return;
    EditorSession& s = *session_;
    s.undo.resize(s.pos);
    if (s.undo.size() >= 64) s.undo.erase(s.undo.begin());
    EditorSession::Step st;
    st.before = std::move(before);
    st.after = std::move(now);
    st.param = param;
    st.frame = frame_;
    s.undo.push_back(std::move(st));
    s.pos = s.undo.size();
}

void Editor::undo() {
    endWheel();
    if (!canUndo()) return;
    const EditorSession::Step& s = session_->undo[--session_->pos];
    apply(s.before, s.after, s.param);
    shown_ = s.param;
    if (shown_ >= 0) { shownFrame_ = frame_; lastShown_ = shown_; }
}

void Editor::redo() {
    endWheel();
    if (!canRedo()) return;
    const EditorSession::Step& s = session_->undo[session_->pos++];
    apply(s.after, s.before, s.param);
    shown_ = s.param;
    if (shown_ >= 0) { shownFrame_ = frame_; lastShown_ = shown_; }
}

void Editor::selectAB(int slot) {
    endWheel();
    slot = slot ? 1 : 0;
    EditorSession& s = *session_;
    if (slot == s.slot) return;
    State now = snapshot();
    s.ab[s.slot] = now;
    s.slot = slot;
    if (s.ab[slot].v.size() != now.v.size()) { s.ab[slot] = now; return; } // first visit: starts as a copy
    apply(s.ab[slot], now, -1);
    record(std::move(now), -1);
}

void Editor::copyAB() { endWheel(); session_->ab[1 - session_->slot] = snapshot(); }

bool Editor::randomizable(int param) const {
    const ParamInfo& pi = core_->info(param);
    if (pi.stepCount > 0) return false;
    char n[48];
    upperCopy(n, sizeof n, pi.name);
    for (const char* w : {"OUTPUT", "VOLUME", "LEVEL", "GAIN", "MIX", "DRY", "PATCH", "PRESET", "GATE", "TUNING"})
        if (std::strstr(n, w) && std::strcmp(n, "SUB LEVEL")) return false;
    for (const Knob& k : knobs_) if (k.param == param) return k.size != KnobSize::Button;
    return false; // not on the panel
}

bool Editor::canRandomize() const {
    int panel = 0, may = 0;
    for (const Knob& k : knobs_) {
        panel += k.size != KnobSize::Button;
        may += randomizable(k.param);
    }
    return panel >= 6 && may > 0;
}

void Editor::randomize() {
    if (!canRandomize()) return;
    endWheel();
    State before = snapshot();
    State s = before;
    for (const Knob& k : knobs_) {
        if (!randomizable(k.param)) continue;
        // triangular distribution, +-0.3 at most, reflected at the ends so the knobs do not pile up there
        float v = s.v[(size_t)k.param] + 0.15f * (rng_.bi() + rng_.bi());
        if (v < 0.f) v = -v;
        if (v > 1.f) v = 2.f - v;
        s.v[(size_t)k.param] = clamp01(v);
    }
    apply(s, before, -1);
    record(std::move(before), -1);
    shown_ = -1;
}

// ---------------------------------------------------------------- mouse
bool Editor::mouseAt(int& x, int& y) const {
    if (mouseX_ < 0 || inOverlay(mouseX_, mouseY_)) return false;
    x = mouseX_;
    y = mouseY_;
    return true;
}

void Editor::setKnob(int p, float v) {
    State before = snapshot();
    core_->guiBegin(p);
    core_->guiSet(p, v);
    core_->guiEnd(p);
    record(std::move(before), p);
}

int Editor::entryOf(int param, float v) const { return (int)std::lround(v * (float)(entries(param) - 1)); }
float Editor::entryValue(int param, int entry) const { return (float)entry / (float)std::max(1, entries(param) - 1); }

void Editor::evDown(int px, int py, unsigned mods, bool dbl) {
    if (drag_ >= 0) return;
    endWheel();
    const int x = toCanvas(px), y = toCanvas(py);
    mouseX_ = x;
    mouseY_ = y;
    // no tip for what was just clicked, also if it had not shown up yet
    const char *tt = nullptr, *tx = nullptr;
    tipText_ = findTip(x, y, tt, tx) ? tx : nullptr;
    tipHidden_ = true;
    if (bootPhase() >= 0) { bootAt_ = 0; allDirty_ = true; } // do not make anybody wait for the show
    if (overlay_ != Overlay::Closed && overlayClick(x, y, dbl)) return;
    if (cv_.notes.brand && kMarkBox.contains(x, y)) {
        if (panelOpen()) closeOverlay();
        else openPanel();
        return;
    }
    const int k = hitKnob(x, y);
    if (k < 0) {
        // whatever the click changes (preset step, the editor's own buttons) is one undo step
        State before = snapshot();
        if (!presetClick(x, y, dbl)) onClick(x, y, dbl);
        record(std::move(before), -1);
        return;
    }
    const Knob& kn = knobs_[(size_t)k];
    const int p = kn.param;
    shown_ = p;
    if (kn.size == KnobSize::Button) {
        const bool on = core_->param(p) > 0.5f, shift = (mods & kModShift) != 0;
        if (kn.shiftLatch && (shift || on)) setKnob(p, shift && !on ? 1.f : 0.f); // Shift-click latches, a plain click unlatches
        else if (!kn.momentary) setKnob(p, on ? 0.f : 1.f);
        else { // held: evUp() releases it
            before_ = State();
            drag_ = k;
            core_->guiBegin(p);
            core_->guiSet(p, 1.f);
        }
    } else if (dbl) {
        setKnob(p, core_->resetValue(p));
    } else {
        before_ = snapshot();
        drag_ = k;
        dragY_ = py;
        const int n = entries(p);
        dragV_ = n > 1 ? (float)entryOf(p, core_->param(p)) / (float)(n - 1) : core_->param(p);
        core_->guiBegin(p);
    }
}

void Editor::evUp() {
    if (drag_ < 0) return;
    const Knob kn = knobs_[(size_t)drag_];
    drag_ = -1;
    if (kn.size == KnobSize::Button) core_->guiSet(kn.param, 0.f);
    core_->guiEnd(kn.param);
    if (kn.size != KnobSize::Button) record(std::move(before_), kn.param);
    before_ = State();
}

void Editor::evRight(int px, int py) {
    if (drag_ >= 0) return;
    endWheel();
    const int x = toCanvas(px), y = toCanvas(py);
    tipHidden_ = true;
    if (inOverlay(x, y)) return;
    const int k = hitKnob(x, y), p = k < 0 ? controlAt(x, y) : knobs_[(size_t)k].momentary ? -1 : knobs_[(size_t)k].param;
    if (p < 0) return;
    setKnob(p, core_->resetValue(p));
    if (k >= 0) shown_ = p; // own controls show their value themselves
}

void Editor::evMove(int px, int py, unsigned mods) {
    const int x = toCanvas(px), y = toCanvas(py);
    mouseX_ = std::max(0, x);
    mouseY_ = std::max(0, y);
    if (drag_ >= 0) {
        const Knob& kn = knobs_[(size_t)drag_];
        if (kn.size == KnobSize::Button || py == dragY_) return;
        // incremental, so pressing or releasing Shift changes the speed without a jump and turning back at
        // the end of the range answers at once
        const int p = kn.param, n = entries(p), steps = n > 1 ? n - 1 : core_->info(p).stepCount;
        const bool fine = (mods & kModShift) != 0;
        const float sens = steps > 0 ? 1.0f / (float)(steps * std::max(4, 24 - steps / 2)) : fine ? 0.0008f : 0.004f;
        dragV_ = clamp01(dragV_ + (float)(dragY_ - py) * sens);
        dragY_ = py;
        shown_ = p;
        if (n > 1) {
            const int e = (int)std::lround(dragV_ * (float)steps);
            if (e != entryOf(p, core_->param(p))) core_->guiSet(p, entryValue(p, e));
        } else {
            core_->guiSet(p, dragValue(p, dragV_, fine));
        }
        return;
    }
    const int k = inOverlay(x, y) ? -1 : hitKnob(x, y);
    if (k != hover_) {
        hover_ = k;
        if (k >= 0) shown_ = knobs_[(size_t)k].param;
    }
    const bool hot = cv_.notes.brand && kMarkBox.contains(x, y) && !inOverlay(x, y);
    if (hot && !markHot_ && animated()) glint_ = frame_ + 1;
    markHot_ = hot;
}

void Editor::evLeave() {
    mouseX_ = mouseY_ = -1;
    markHot_ = false;
    if (drag_ < 0) hover_ = -1;
}

bool Editor::evWheel(int px, int py, float notches, unsigned mods) {
    if (drag_ >= 0) return true;
    const int x = toCanvas(px), y = toCanvas(py);
    if (inOverlay(x, y)) {
        if (!browserOpen()) return true;
        const int n = wheelSteps(notches);
        if (!cats_.empty() && x < kBrowserSplit) { // over the categories: next / previous one
            const int c = std::max(-1, std::min((int)cats_.size() - 1, cat_ - n));
            if (c != cat_) { cat_ = c; scroll_ = 0; fillList(); }
        } else {
            scroll_ = std::max(0, std::min(maxScroll(), scroll_ - 2 * n));
        }
        return true;
    }
    const int k = hitKnob(x, y);
    if (k >= 0 && knobs_[(size_t)k].size == KnobSize::Button) return true;
    const int p = k >= 0 ? knobs_[(size_t)k].param : controlAt(x, y);
    if (p < 0) { // down = the next preset, as in a list; it stops at both ends
        const int count = core_->numPrograms();
        if (!presetsOn_ || !hitPresetSelector(x, y) || count <= 0) return false;
        beginWheel(kWheelPreset);
        const int cur = currentPreset(), to = std::max(0, std::min(count - 1, cur - wheelSteps(notches)));
        if (to != cur) { loadPreset(to); shown_ = -1; }
        if (!live_) endWheel();
        return true;
    }
    const int steps = core_->info(p).stepCount, count = entries(p);
    beginWheel(p);
    if (count > 1) {
        const int cur = entryOf(p, core_->param(p)), to = std::max(0, std::min(count - 1, cur + wheelSteps(notches)));
        if (to != cur) core_->guiSet(p, entryValue(p, to));
    } else {
        const float dv = steps > 0 ? (float)wheelSteps(notches) / (float)steps : notches * ((mods & kModShift) ? 0.005f : 0.025f);
        if (dv != 0.f) core_->guiSet(p, clamp01(core_->param(p) + dv));
    }
    if (k >= 0) { shown_ = p; shownFrame_ = frame_; }
    if (!live_) endWheel(); // nobody ticks
    return true;
}

// all notches in a row are one gesture for the host and one undo step
void Editor::beginWheel(int param) {
    wheelFrame_ = frame_;
    if (wheelParam_ == param) return;
    endWheel();
    before_ = snapshot();
    wheelParam_ = param;
    wheelAcc_ = 0.f;
    if (param >= 0) core_->guiBegin(param);
}

int Editor::wheelSteps(float notches) {
    wheelAcc_ += notches;
    const int n = (int)wheelAcc_;
    wheelAcc_ -= (float)n;
    return n;
}

void Editor::endWheel() {
    if (wheelParam_ == kNoWheel) return;
    const int p = wheelParam_;
    wheelParam_ = kNoWheel;
    wheelAcc_ = 0.f;
    if (p >= 0) core_->guiEnd(p);
    record(std::move(before_), std::max(p, -1));
    before_ = State();
}

CursorKind Editor::cursorAt(int px, int py) {
    if (drag_ >= 0) return knobs_[(size_t)drag_].size == KnobSize::Button ? CursorKind::Hand : CursorKind::Drag;
    const int x = toCanvas(px), y = toCanvas(py);
    if (inOverlay(x, y)) {
        if (browserOpen()) {
            for (int i = -1; i < (int)cats_.size(); ++i) if (!cats_.empty() && catRow(i).contains(x, y)) return CursorKind::Hand;
            for (int p : list_) if (browserRow(p).contains(x, y)) return CursorKind::Hand;
        } else {
            for (int i = 0; i < kPanelItems; ++i) if (panelItem((PanelItem)i).contains(x, y)) return CursorKind::Hand;
        }
        return CursorKind::Arrow;
    }
    if (cv_.notes.brand && kMarkBox.contains(x, y)) return CursorKind::Hand;
    const int k = hitKnob(x, y);
    if (k >= 0) return knobs_[(size_t)k].size == KnobSize::Button ? CursorKind::Hand : CursorKind::Drag;
    return clickableAt(x, y) || (presetsOn_ && hitPresetSelector(x, y)) ? CursorKind::Hand : CursorKind::Arrow;
}

void Editor::evTick() {
    ++frame_;
    if (wheelParam_ != kNoWheel && frame_ - wheelFrame_ > 10) endWheel();
    // an occasional glint on the mark
    if (live_ && animated() && !glint_ && frame_ % 420 == 300) glint_ = frame_;
    if (glint_ && (int)(frame_ - glint_) > 22) glint_ = 0;
    if (bootAt_ && bootPhase() < 0) { bootAt_ = 0; allDirty_ = true; }
    if (fx_.size() == knobs_.size())
        for (size_t i = 0; i < fx_.size(); ++i) {
            Fx& f = fx_[i];
            const float v = core_->param(knobs_[i].param);
            if (std::fabs(v - f.last) > 1e-4f) { f.last = v; f.flash = 1.f; }
            else f.flash = std::max(0.f, f.flash - 0.09f);
            f.shown = drag_ == (int)i || wheelParam_ == knobs_[i].param ? v : approach(f.shown, v, 0.38f, 0.004f);
        }
    if (wantScale_ > 0.f) { // last: the host may rebuild or close the editor from here
        const float s = wantScale_;
        wantScale_ = 0.f;
        const std::shared_ptr<bool> alive = alive_;
        const int s2 = snapScale2(s);
        if (host_ && !host_->requestResize(cv_.w * s2 / 2, cv_.h * s2 / 2)) {
            if (*alive) notice_ = "NEW SIZE APPLIES WHEN YOU REOPEN";
            return;
        }
        if (*alive) setScale(s); // nothing left to do if the host already called resizeTo()
    }
}

void Editor::simulatePress(int x, int y, unsigned mods, bool dbl) {
    if (!cv_.notes.brand) paint(cv_); // areas that register themselves while painting
    evDown(x * s2_ / 2 + s2_ / 4, y * s2_ / 2 + s2_ / 4, mods, dbl);
}
void Editor::simulateMove(int x, int y, unsigned mods) { evMove(x * s2_ / 2 + s2_ / 4, y * s2_ / 2 + s2_ / 4, mods); }
void Editor::simulateRelease() { evUp(); }
void Editor::simulateRightClick(int x, int y) { evRight(x * s2_ / 2 + s2_ / 4, y * s2_ / 2 + s2_ / 4); }
void Editor::simulateWheel(int x, int y, float n, unsigned mods) { evWheel(x * s2_ / 2 + s2_ / 4, y * s2_ / 2 + s2_ / 4, n, mods); }

// ---------------------------------------------------------------- knobs, presets, readout
float Editor::knobValue(size_t i) const {
    return live_ && i < fx_.size() && animationEnabled() ? fx_[i].shown : core_->param(knobs_[i].param);
}

KnobStyle Editor::knobStyle(size_t i, const KnobStyle& s) const {
    KnobStyle t = s;
    if (live_ && i < fx_.size() && fx_[i].flash > 0.f && animationEnabled()) {
        const float f = fx_[i].flash * 0.8f;
        const uint32_t hot = mixColour(s.lcdActive, 0xFFFFFF, 0.55f);
        t.lcdText = mixColour(s.lcdText, hot, f);
        t.lcdActive = mixColour(s.lcdActive, hot, f);
        t.lcdBg = mixColour(s.lcdBg, s.lcdText, f * 0.22f);
    }
    return t;
}

void Editor::drawKnobs(const KnobStyle& s) {
    char label[48], value[48];
    for (size_t i = 0; i < knobs_.size(); ++i) {
        const Knob& k = knobs_[i];
        const int p = k.param;
        upperCopy(label, sizeof label, core_->info(p).name);
        core_->displayText(p, value, sizeof value);
        const float v = k.size == KnobSize::Button ? core_->param(p) : knobValue(i);
        drawKnob(cv_, k.cx, k.cy, k.size, v, label, value, knobActive((int)i), knobStyle(i, s));
        drawKnobCap(cv_, k, v);
    }
}

bool Editor::presetModified() const {
    const int p = core_->currentProgram();
    for (int i = 0; i < core_->numParams(); ++i) {
        const float stored = core_->programValue(p, i);
        if (stored < 0.f) return false;
        if (core_->presetKeeps(i)) continue;
        const int steps = core_->info(i).stepCount;
        const float q = steps > 0 ? (float)((int)(stored * steps + 0.5f)) / (float)steps : stored;
        if (std::fabs(core_->param(i) - q) > 0.002f) return true;
    }
    return false;
}

void Editor::drawPresets(Canvas& c, const CrtStyle& s, const char* category) {
    presetsOn_ = true;
    const int cur = currentPreset(), n = core_->numPrograms();
    if (!category) category = core_->programCategory(cur);
    int x, y;
    const int hot = browserOpen() ? 2 : drag_ < 0 && mouseAt(x, y) ? hitPresetSelector(x, y) : 0;
    drawPresetSelector(c, category, cur, n, core_->programName(cur), presetModified(), s, hot);
}

bool Editor::presetClick(int x, int y, bool doubleClick) {
    if (!presetsOn_) return false;
    const int h = hitPresetSelector(x, y);
    const int n = core_->numPrograms();
    if (!h || n <= 0) return false;
    if (h == 2) {
        if (!doubleClick) presetMenu();
    } else {
        loadPreset((currentPreset() + (h == 1 ? -1 : 1) + n) % n);
        shown_ = -1;
    }
    return true;
}

bool Editor::presetMenu() {
    if (core_->numPrograms() <= 0) return false;
    if (browserOpen()) closeOverlay();
    else openBrowser();
    return false;
}

int Editor::readoutParam() const {
    if (drag_ >= 0 && drag_ < (int)knobs_.size()) return knobs_[(size_t)drag_].param;
    if (hover_ >= 0 && hover_ < (int)knobs_.size()) return knobs_[(size_t)hover_].param;
    if (shown_ >= 0 && frame_ - shownFrame_ <= 45) return shown_; // ~1.5 s hold
    return -1;
}

void Editor::drawReadout(Canvas& c, const char* const* idleLines, int nIdle, const char* meterLabel, float meterLevel,
                         const CrtStyle& s) {
    const int X = layout::kReadout.x0;
    const int p = readoutParam();
    if (meterFrame_ != frame_) { // once per frame, also while a knob is shown
        meterFrame_ = frame_;
        meter_.push(meterLevel);
    }
    if (p >= 0 && p < core_->numParams()) {
        char nm[48], val[48];
        upperCopy(nm, sizeof nm, core_->info(p).name);
        core_->displayText(p, val, sizeof val);
        c.text(X, 49, nm, s.mid);
        if (Canvas::textW(val, 2) <= 102) c.text(X, 59, val, s.bright, 2);
        else {
            char fit[48];
            fitText(val, 102, fit, sizeof fit);
            c.text(X, 62, fit, s.bright);
        }
        const int lit = (int)std::lround(clamp01(core_->param(p)) * 17.0f);
        for (int k = 0; k < 17; ++k) c.fill(X + 6 * k, 80, 5, 5, k < lit ? s.bright : s.faint);
        return;
    }
    for (int i = 0; i < nIdle && i < 3; ++i) {
        if (!idleLines || !idleLines[i] || !idleLines[i][0]) continue;
        char t[48], fit[48];
        upperCopy(t, sizeof t, idleLines[i]);
        fitText(t, 102, fit, sizeof fit);
        c.text(X, 49 + 10 * i, fit, s.mid);
    }
    if (meterLabel && meterLabel[0]) {
        c.text(X, 79, meterLabel, s.dim);
        LevelMeter now = meter_;
        now.level = clamp01(meterLevel); // the plugin's own ballistics; only the peak hold is added
        now.draw(c, X + 22, 80, 13, 5, 5, 1, s.bright, s.mid, s.faint);
    }
}

// ---------------------------------------------------------------- tooltips
bool Editor::tooltipAt(int x, int y, const char*& title, const char*& text) {
    if (presetsOn_) {
        static const char* const titles[3] = {"Previous preset", "Presets", "Next preset"};
        const int h = hitPresetSelector(x, y);
        if (h) { title = titles[h - 1]; text = presetTip_[h - 1]; return true; }
    }
    const int k = hitKnob(x, y);
    if (k < 0) return false;
    const ParamInfo& pi = core_->info(knobs_[(size_t)k].param);
    if (!pi.help) return false;
    title = pi.name;
    text = pi.help;
    return true;
}

bool Editor::findTip(int x, int y, const char*& title, const char*& text) {
    if (inOverlay(x, y)) {
        if (!panelOpen()) return false;
        static const char* const tips[kPanelItems][2] = {
            {"Size", "Window size for every Zvelta plugin. 200 % is the classic size."},
            {"Size", "Window size for every Zvelta plugin. 150 % saves space, the pixels get a little softer."},
            {"Size", "Window size for every Zvelta plugin. 200 % is the classic size."},
            {"Size", "Window size for every Zvelta plugin. 250 % is a little softer than 200 or 300."},
            {"Size", "Window size for every Zvelta plugin. 300 % is good for 4K screens."},
            {"Size", "Window size for every Zvelta plugin. 400 % is for very dense screens."},
            {"Motion", "Decorative animation on: power-on glow, gliding knobs, glints."},
            {"Motion", "Decorative animation off. Scopes and meters keep moving. Saves a little CPU."},
            {"Compare", "Slot A. A and B hold two complete settings: tweak one, switch, and listen to the difference."},
            {"Compare", "Slot B. It starts as a copy of A. Tweak it, then switch back and forth to compare."},
            {"Compare", "Copy the settings you hear now into the other slot."},
            {"Undo", "Take back your last change in this window: a knob move, a preset, a randomize."},
            {"Redo", "Do the change again that you took back."},
            {"Randomize", "Nudge the sound knobs a little around where they are. Level, mix and switches stay. Undo brings the old sound back."},
            {"Reset", "Put every knob back to the current preset."},
            {"Close", "Close this panel. A click on the zvelta mark does the same."}};
        for (int i = 0; i < kPanelItems; ++i)
            if (panelItem((PanelItem)i).contains(x, y)) { title = tips[i][0]; text = tips[i][1]; return true; }
        return false;
    }
    if (cv_.notes.brand && kMarkBox.contains(x, y)) {
        if (panelOpen()) return false;
        title = "Zvelta";
        text = "Window size, A/B compare, undo, randomize and more.";
        return true;
    }
    return tooltipAt(x, y, title, text) && text;
}

void Editor::simulateHover(int x, int y, bool showTip) {
    paint(cv_); // one paint first so areas registered while painting (preset selector) answer
    mouseX_ = x;
    mouseY_ = y;
    hover_ = inOverlay(x, y) ? -1 : hitKnob(x, y);
    if (hover_ >= 0) shown_ = knobs_[(size_t)hover_].param;
    tipHidden_ = false;
    if (!showTip) { tipText_ = nullptr; mouseX_ = mouseY_ = -1; return; }
    const char *t = nullptr, *s = nullptr;
    tipText_ = findTip(x, y, t, s) ? s : nullptr;
    tipSince_ = frame_ - 100;
}

void Editor::drawTooltip() {
    tipRect_ = kNoRect;
    const char *title = nullptr, *text = nullptr;
    const bool any = mouseX_ >= 0 && drag_ < 0 && findTip(mouseX_, mouseY_, title, text);
    if (!any) { tipText_ = nullptr; tipHidden_ = false; return; }
    if (text != tipText_) { tipText_ = text; tipSince_ = frame_; tipHidden_ = false; return; }
    if (tipHidden_ || frame_ - tipSince_ < 14) return; // ~0.45 s hover delay

    // word-wrap to at most 34 chars per line, 10 lines
    const int maxC = 34, maxL = 10;
    char lines[maxL][maxC + 1];
    int nl = 0;
    const char* p = text;
    while (*p && nl < maxL) {
        while (*p == ' ') ++p;
        if (!*p) break;
        int len = 0, lastSpace = -1;
        while (p[len] && p[len] != '\n' && len < maxC) { if (p[len] == ' ') lastSpace = len; ++len; }
        int take = len;
        if (p[len] && p[len] != '\n' && p[len] != ' ' && lastSpace > 0) take = lastSpace;
        std::memcpy(lines[nl], p, (size_t)take);
        lines[nl][take] = 0;
        ++nl;
        p += take;
        if (*p == '\n') ++p;
    }
    char head[48];
    upperCopy(head, sizeof head, title);
    int wpx = Canvas::textW(head);
    for (int i = 0; i < nl; ++i) wpx = std::max(wpx, Canvas::textW(lines[i]));
    const int bw = wpx + 10, bh = nl * 9 + (head[0] ? 12 : 0) + 7;
    int bx = mouseX_ + 10, by = mouseY_ + 14;
    if (bx + bw > cv_.w - 2) bx = std::max(2, mouseX_ - bw - 6);
    if (by + bh > cv_.h - 2) by = std::max(2, mouseY_ - bh - 6);
    const Rect keep = inOverlay(mouseX_, mouseY_) ? kNoRect : tipKeepOut(mouseX_, mouseY_);
    if (keep.x0 <= keep.x1 && bx <= keep.x1 && bx + bw + 1 >= keep.x0 && by <= keep.y1 && by + bh + 1 >= keep.y0) {
        // below, above, right or left of it (the shadow is 2 px wide), otherwise it stays at the mouse
        const int at[4][2] = {{bx, keep.y1 + 2}, {bx, keep.y0 - bh - 3}, {keep.x1 + 2, by}, {keep.x0 - bw - 3, by}};
        for (const auto& q : at)
            if (q[0] >= 2 && q[1] >= 2 && q[0] + bw <= cv_.w - 2 && q[1] + bh <= cv_.h - 2) { bx = q[0]; by = q[1]; break; }
    }
    Canvas& c = cv_;
    tipRect_ = {bx, by, bx + bw + 1, by + bh + 1};
    c.fill(bx + 2, by + 2, bw, bh, 0x000000);          // drop shadow
    c.fill(bx, by, bw, bh, 0x14161A);
    c.bevel(bx, by, bw, bh, 0xE8E0C8, 0x8A8270);
    c.bevel(bx + 1, by + 1, bw - 2, bh - 2, 0x3A3C44, 0x0A0B0E);
    int ty = by + 5;
    if (head[0]) {
        c.text(bx + 5, ty, head, 0xFFC24A);
        c.hline(bx + 4, bx + bw - 5, ty + 9, 0x5A5648, 2);
        ty += 12;
    }
    for (int i = 0; i < nl; ++i, ty += 9) c.text(bx + 5, ty, lines[i], 0xECE6D6);
}

// ---------------------------------------------------------------- overlays
Rect Editor::overlayRect() const {
    if (overlay_ == Overlay::Browser) return {21, 43, 378, 43 + 3 + 5 + rows_ * 12 + (info_ ? 13 : 0) + 2 + 3};
    if (overlay_ == Overlay::Panel) return {14, 129, 251, 249};
    return kNoRect;
}
Rect Editor::overlayScreen() const {
    const Rect r = overlayRect();
    return {r.x0 + 3, r.y0 + 3, r.x1 - 3, r.y1 - 3};
}
float Editor::overlayOpenness() const {
    if (!live_ || !animationEnabled()) return 1.f;
    return easeOutCubic((float)(frame_ - overlayAt_ + 1) / 5.f);
}
void Editor::closeOverlay() {
    overlay_ = Overlay::Closed;
    allDirty_ = true;
    notice_ = nullptr;
}
void Editor::openPanel() {
    overlay_ = Overlay::Panel;
    overlayAt_ = frame_;
    allDirty_ = true;
    hover_ = -1;
    notice_ = nullptr;
}
void Editor::openBrowser() {
    const int n = core_->numPrograms();
    if (n <= 0) return;
    cats_.clear();
    info_ = false;
    for (int p = 0; p < n; ++p) {
        const char* name = core_->programCategory(p);
        info_ = info_ || presetInfo(p);
        if (!name) continue;
        auto it = std::find_if(cats_.begin(), cats_.end(), [&](const Cat& k) { return !std::strcmp(k.name, name); });
        if (it == cats_.end()) cats_.push_back({name, 1});
        else ++it->count;
    }
    if (cats_.size() < 2) cats_.clear();
    int need = std::max((int)cats_.size() + 1, std::min(13, (n + 1) / 2)); // ALL may scroll
    for (const Cat& k : cats_) need = std::max(need, k.count);
    if (cats_.empty()) need = n <= 6 ? n : (n + 1) / 2;
    rows_ = std::min(info_ ? 14 : 16, need);
    overlay_ = Overlay::Browser;
    overlayAt_ = frame_;
    allDirty_ = true;
    hover_ = -1;
    showCurrent();
}
void Editor::fillList() {
    list_.clear();
    for (int p = 0; p < core_->numPrograms(); ++p) {
        const char* name = core_->programCategory(p);
        if (cat_ < 0 || (name && !std::strcmp(name, cats_[(size_t)cat_].name))) list_.push_back(p);
    }
}
// switch to the category of the current preset (unless ALL is shown) and scroll it into view
void Editor::showCurrent() {
    browserCur_ = currentPreset();
    const char* name = core_->programCategory(browserCur_);
    const bool first = list_.empty() || overlayAt_ == frame_;
    if (cats_.empty() || !name) cat_ = -1;
    else if (first || cat_ >= 0)
        for (size_t i = 0; i < cats_.size(); ++i) if (!std::strcmp(cats_[i].name, name)) cat_ = (int)i;
    const int keep = scroll_;
    fillList();
    scroll_ = std::max(0, std::min(maxScroll(), first ? 0 : keep));
    for (size_t i = 0; i < list_.size(); ++i)
        if (list_[i] == browserCur_) {
            const int at = (int)i, page = listCols() * rows_;
            if (at < scroll_) scroll_ = at;
            if (at >= scroll_ + page) scroll_ = at - page + 1;
        }
}
int Editor::listCols() const { return (int)list_.size() > rows_ ? 2 : 1; }
Rect Editor::catRow(int i) const {
    const int y = overlayScreen().y0 + 4 + (i + 1) * 12;
    return {28, y, kBrowserSplit - 7, y + 10};
}
Rect Editor::browserRow(int preset) const {
    if (!browserOpen()) return kNoRect;
    const int x0 = cats_.empty() ? 28 : kBrowserSplit + 1, x1 = 366;
    for (size_t i = 0; i < list_.size(); ++i)
        if (list_[i] == preset) {
            const int k = (int)i - scroll_;
            if (k < 0 || k >= listCols() * rows_) return kNoRect;
            const int cols = listCols(), w = (x1 - x0 + 1) / cols, x = x0 + k / rows_ * w, y = overlayScreen().y0 + 4 + k % rows_ * 12;
            return {x, y, x + w - 4, y + 10};
        }
    return kNoRect;
}

Rect Editor::panelItem(PanelItem i) const {
    const Rect s = overlayRect();
    if (overlay_ != Overlay::Panel) return kNoRect;
    const int X = s.x0 + 58, Y = s.y0 + 38;
    auto cell = [&](int row, int x, int w) { return Rect{X + x, Y + row * 16, X + x + w - 1, Y + row * 16 + 11}; };
    switch (i) {
    case kPanelSize100: case kPanelSize150: case kPanelSize200: case kPanelSize250: case kPanelSize300: case kPanelSize400:
        return cell(0, (int)i * 29, 27);
    case kPanelAnimOn: return cell(1, 0, 27);
    case kPanelAnimOff: return cell(1, 29, 27);
    case kPanelA: return cell(2, 0, 27);
    case kPanelB: return cell(2, 29, 27);
    case kPanelCopy: return cell(2, 58, 114);
    case kPanelUndo: return cell(3, 0, 85);
    case kPanelRedo: return cell(3, 87, 85);
    case kPanelRandomize: return canRandomize() ? cell(4, 0, 85) : kNoRect;
    case kPanelReset: return canRandomize() ? cell(4, 87, 85) : cell(4, 0, 85);
    case kPanelClose: return {s.x1 - 14, s.y0 + 5, s.x1 - 5, s.y0 + 14};
    default: return kNoRect;
    }
}

bool Editor::overlayClick(int x, int y, bool dbl) {
    const bool inside = inOverlay(x, y);
    if (browserOpen()) {
        if (!inside) {
            const int h = hitPresetSelector(x, y);
            if (h == 1 || h == 3) return false; // the arrows keep working while you browse
            closeOverlay();
            return !kMarkBox.contains(x, y);
        }
        if (!cats_.empty())
            for (int i = -1; i < (int)cats_.size(); ++i)
                if (catRow(i).contains(x, y)) {
                    cat_ = i;
                    scroll_ = 0;
                    fillList();
                    return true;
                }
        for (int p : list_)
            if (browserRow(p).contains(x, y)) {
                if (dbl) { closeOverlay(); return true; } // the first click has loaded it
                State before = snapshot();
                loadPreset(p);
                record(std::move(before), -1);
                shown_ = -1;
                return true;
            }
        return true;
    }
    if (!inside) {
        if (kMarkBox.contains(x, y) || hitKnob(x, y) >= 0 || hitPresetSelector(x, y)) return false; // tweak while comparing
        closeOverlay();
        return true;
    }
    int hit = -1;
    for (int i = 0; i < kPanelItems; ++i) if (panelItem((PanelItem)i).contains(x, y)) hit = i;
    switch (hit) {
    case kPanelSize100: case kPanelSize150: case kPanelSize200: case kPanelSize250: case kPanelSize300: case kPanelSize400: {
        const float s = (float)kScales2[hit] * 0.5f;
        notice_ = nullptr;
        setPreferredScale(s);
        if (live_) wantScale_ = s; // on the next tick: the host may do anything to us while it resizes
        else setScale(s);
        break;
    }
    case kPanelAnimOn: setAnimationEnabled(true); break;
    case kPanelAnimOff: setAnimationEnabled(false); allDirty_ = true; break;
    case kPanelA: selectAB(0); break;
    case kPanelB: selectAB(1); break;
    case kPanelCopy: copyAB(); break;
    case kPanelUndo: undo(); break;
    case kPanelRedo: redo(); break;
    case kPanelRandomize: randomize(); break;
    case kPanelReset: {
        State before = snapshot();
        resetToPreset();
        record(std::move(before), -1);
        shown_ = -1;
        break;
    }
    case kPanelClose: closeOverlay(); break;
    default: break;
    }
    return true;
}

namespace {
// small CRT window on the case: drop shadow, bezel, screen
void overlayFrame(Canvas& c, const Rect& r, const CrtStyle& s) {
    for (int y = r.y0 + 3; y <= r.y1 + 3; ++y)
        for (int x = r.x0 + 3; x <= r.x1 + 3; ++x)
            if (x > r.x1 || y > r.y1) c.blend(x, y, 0x000000, 0.45f);
    const int w = r.x1 - r.x0 + 1, h = r.y1 - r.y0 + 1;
    c.fill(r.x0, r.y0, w, h, s.bezel);
    c.bevel(r.x0, r.y0, w, h, s.bezelHi, 0x000000);
    c.bevel(r.x0 + 2, r.y0 + 2, w - 4, h - 4, 0x000000, s.bezelHi);
    c.fill(r.x0 + 3, r.y0 + 3, w - 6, h - 6, s.screen);
}
} // namespace

void Editor::drawBrowser(Canvas& c) {
    const CrtStyle& s = c.notes.crtStyle;
    const Rect r = overlayRect(), in = overlayScreen();
    if (currentPreset() != browserCur_) showCurrent(); // arrows, undo or the host changed it
    overlayFrame(c, r, s);
    const int mx = drag_ < 0 ? mouseX_ : -1, my = mouseY_;
    char t[64];
    if (!cats_.empty()) {
        const char* curCat = core_->programCategory(browserCur_);
        for (int i = -1; i < (int)cats_.size(); ++i) {
            const Rect q = catRow(i);
            const bool on = i == cat_, hot = q.contains(mx, my);
            if (on) c.fill(q.x0 - 2, q.y0, q.x1 - q.x0 + 3, 11, s.bar == CrtStyle::kAuto ? s.dim : s.bar);
            else if (hot) c.fill(q.x0 - 2, q.y0, q.x1 - q.x0 + 3, 11, s.faint);
            upperCopy(t, sizeof t, i < 0 ? "ALL" : cats_[(size_t)i].name);
            t[10] = 0;
            c.text(q.x0 + 1, q.y0 + 2, t, on || hot ? s.bright : s.mid);
            std::snprintf(t, sizeof t, "%d", i < 0 ? core_->numPrograms() : cats_[(size_t)i].count);
            c.textR(q.x1 - 1, q.y0 + 2, t, on ? s.bright : s.dim);
            if (i >= 0 && !on && curCat && !std::strcmp(curCat, cats_[(size_t)i].name)) c.fill(q.x0 - 2, q.y0 + 4, 2, 3, s.bright);
        }
        c.vline(kBrowserSplit - 3, in.y0 + 3, in.y1 - 3 - (info_ ? 13 : 0), s.dim, 2);
    }
    int hotPreset = -1;
    for (int p : list_) {
        const Rect q = browserRow(p);
        if (q.x1 < q.x0) continue;
        const bool on = p == browserCur_, hot = q.contains(mx, my);
        if (hot) hotPreset = p;
        if (on) c.fill(q.x0, q.y0, q.x1 - q.x0 + 1, 11, s.bright);
        else if (hot) c.fill(q.x0, q.y0, q.x1 - q.x0 + 1, 11, s.faint);
        std::snprintf(t, sizeof t, "%02d", p + 1);
        c.text(q.x0 + 2, q.y0 + 2, t, on ? s.screen : s.dim);
        char nm[48], fit[48];
        upperCopy(nm, sizeof nm, core_->programName(p));
        fitText(nm, q.x1 - q.x0 - 20, fit, sizeof fit);
        c.text(q.x0 + 19, q.y0 + 2, fit, on ? s.screen : hot ? s.bright : s.mid);
    }
    const int most = maxScroll();
    if (most > 0) { // scroll bar
        const int y0 = in.y0 + 4, h = rows_ * 12 - 1, total = (int)list_.size();
        const int th = std::max(8, h * listCols() * rows_ / total), ty = y0 + (h - th) * scroll_ / most;
        c.vline(370, y0, y0 + h - 1, s.faint);
        c.fill(369, ty, 3, th, s.mid);
    }
    if (info_) {
        const char* about = presetInfo(hotPreset >= 0 ? hotPreset : browserCur_);
        const int y = in.y1 - 11;
        c.hline(28, 371, y - 2, s.dim, 2);
        if (about) {
            char up[64], fit[64];
            upperCopy(up, sizeof up, about);
            std::snprintf(fit, sizeof fit, "%.57s", up);
            c.text(29, y + 2, fit, hotPreset >= 0 ? s.bright : s.mid);
        }
    }
}

void Editor::drawPanel(Canvas& c) {
    const CrtStyle& s = c.notes.crtStyle;
    const Rect r = overlayRect();
    overlayFrame(c, r, s);
    const int L = r.x0 + 9, Y = r.y0 + 38, R = r.x1 - 19;
    if (notice_) {
        c.textR(R, r.y0 + 10, "NEW SIZE APPLIES", s.bright);
        c.textR(R, r.y0 + 21, "WHEN YOU REOPEN", s.bright);
    } else {
        char t[40];
        upperCopy(t, sizeof t, c.notes.name);
        c.textR(R, r.y0 + 10, t, s.bright);
        std::snprintf(t, sizeof t, "V%s", c.notes.version);
        c.textR(R, r.y0 + 21, t, s.mid);
    }
    c.hline(L - 2, r.x1 - 7, r.y0 + 33, s.dim, 2);
    static const char* const rows[5] = {"SIZE %", "MOTION", "COMPARE", "HISTORY", "KNOBS"};
    for (int i = 0; i < 5; ++i) c.text(L, Y + i * 16 + 3, rows[i], s.dim);

    static const char crossT[] = {kGlyphCross, 0};
    const bool onB = session_->slot == 1, anim = animationEnabled();
    for (int i = 0; i < kPanelItems; ++i) {
        const Rect q = panelItem((PanelItem)i);
        if (q.x1 < q.x0) continue;
        const char* t = "";
        bool on = false, can = true;
        switch (i) {
        case kPanelSize100: case kPanelSize150: case kPanelSize200: case kPanelSize250: case kPanelSize300: case kPanelSize400: {
            static const char* const names[6] = {"100", "150", "200", "250", "300", "400"};
            t = names[i];
            on = kScales2[i] == s2_;
            break;
        }
        case kPanelAnimOn: t = "ON"; on = anim; break;
        case kPanelAnimOff: t = "OFF"; on = !anim; break;
        case kPanelA: t = "A"; on = !onB; break;
        case kPanelB: t = "B"; on = onB; break;
        case kPanelCopy: t = onB ? "COPY B TO A" : "COPY A TO B"; break;
        case kPanelUndo: t = "< UNDO"; can = canUndo(); break;
        case kPanelRedo: t = "REDO >"; can = canRedo(); break;
        case kPanelRandomize: t = "RANDOMIZE"; break;
        case kPanelReset: t = "RESET"; break;
        case kPanelClose: t = crossT; break;
        default: break;
        }
        const bool hot = can && drag_ < 0 && q.contains(mouseX_, mouseY_);
        const int w = q.x1 - q.x0 + 1, h = q.y1 - q.y0 + 1, cx = q.x0 + w / 2;
        if (i == kPanelClose) { c.text(q.x0 + 3, q.y0 + 2, t, hot ? s.bright : s.mid); continue; }
        if (on) c.fill(q.x0, q.y0, w, h, s.bright);
        else {
            if (hot) c.fill(q.x0, q.y0, w, h, s.faint);
            c.bevel(q.x0, q.y0, w, h, hot ? s.bright : can ? s.dim : s.faint, hot ? s.bright : can ? s.dim : s.faint);
        }
        c.textC(cx, q.y0 + 3, t, on ? s.screen : !can ? s.faint : hot ? s.bright : s.mid);
    }
}

// ---------------------------------------------------------------- output: upscale, CRT, mark
namespace {
inline uint32_t avg2(uint32_t a, uint32_t b) { return (a & b) + (((a ^ b) & 0xFEFEFE) >> 1); }
inline Rect meet(const Rect& a, const Rect& b) {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}
// canvas pixel(s) under output pixel o: at 1.5x and 2.5x the pixel on the seam is the average of two
inline void source(int o, int s2, int& a, int& b) {
    a = o * 2 / s2;
    b = (o * 2 + 1) / s2;
}
void upscaleSpan(uint32_t* d, const uint32_t* ra, const uint32_t* rb, int x0, int x1, int s2) { // canvas x0..x1
    if (ra == rb && !(s2 & 1)) {
        const int k = s2 / 2;
        d += x0 * k;
        if (k == 2) {
            int x = x0;
            for (; x + 4 <= x1 + 1; x += 4, d += 8) {
                const __m128i v = _mm_loadu_si128((const __m128i*)(ra + x));
                _mm_storeu_si128((__m128i*)d, _mm_unpacklo_epi32(v, v));
                _mm_storeu_si128((__m128i*)(d + 4), _mm_unpackhi_epi32(v, v));
            }
            for (; x <= x1; ++x, d += 2) d[0] = d[1] = ra[x];
            return;
        }
        for (int x = x0; x <= x1; ++x) for (int i = 0; i < k; ++i) *d++ = ra[x];
        return;
    }
    const int o1 = ((x1 + 1) * s2 + 1) / 2;
    for (int o = x0 * s2 / 2; o < o1; ++o) {
        int a, b;
        source(o, s2, a, b);
        a = std::max(a, x0); b = std::min(b, x1);
        const uint32_t p = avg2(ra[a], ra[b]), q = avg2(rb[a], rb[b]);
        d[o] = avg2(p, q);
    }
}
// brightness of output row o inside a CRT, 256 = full
int scanline(int o, int s2) {
    static const int m3[3] = {256, 212, 256}, m4[2] = {256, 190}, m5[5] = {256, 256, 198, 256, 198}, m6[3] = {256, 252, 182},
                     m8[4] = {256, 256, 226, 172};
    switch (s2) {
    case 3: return m3[o % 3];
    case 4: return m4[o & 1];
    case 5: return m5[o % 5];
    case 6: return m6[o % 3];
    case 8: return m8[o & 3];
    default: return 256;
    }
}
const int kGlowPad = 5, kGlowRim = 4;   // glow reaches this far over the bezel; margin for the blur
} // namespace

void Editor::plainRect(const Rect& area) {
    const Rect r = meet(area, {0, 0, cv_.w - 1, cv_.h - 1});
    if (r.x1 < r.x0 || r.y1 < r.y0) return;
    const int W = width(), o1 = ((r.y1 + 1) * s2_ + 1) / 2;
    const uint32_t* last = nullptr;
    int la = -1, lb = -1;
    const int ox = r.x0 * s2_ / 2, on = ((r.x1 + 1) * s2_ + 1) / 2 - ox;
    for (int o = r.y0 * s2_ / 2; o < o1 && o < height(); ++o) {
        int a, b;
        source(o, s2_, a, b);
        a = std::max(a, r.y0); b = std::min(b, r.y1);
        uint32_t* d = out_.data() + (size_t)o * W;
        if (last && a == la && b == lb) { std::memcpy(d + ox, last + ox, (size_t)on * 4); continue; }
        upscaleSpan(d, cv_.px.data() + (size_t)a * cv_.w, cv_.px.data() + (size_t)b * cv_.w, r.x0, r.x1, s2_);
        last = d;
        la = a;
        lb = b;
    }
}

// Turns the plain upscaled pixels of r into a picture tube: scanlines, darker edges with rounded corners, a soft
// sheen on the glass and light that blooms around bright pixels (and a little onto the bezel). boot >= 0: the
// tube is warming up, the picture unfolds from a bright line.
void Editor::crtPass(Crt& t, const Rect& r, int visY0, int visY1, const Rect& hole1, const Rect& hole2, const CrtStyle& s, int boot) {
    const int rw = r.x1 - r.x0 + 1, rh = r.y1 - r.y0 + 1;
    if (rw < 8 || rh < 8 || r.x0 < kGlowPad || r.y0 < kGlowPad || r.x1 + kGlowPad >= cv_.w || r.y1 + kGlowPad >= cv_.h) return;
    const int ox0 = r.x0 * s2_ / 2, ox1 = (r.x1 + 1) * s2_ / 2, oy0 = r.y0 * s2_ / 2, oy1 = (r.y1 + 1) * s2_ / 2;
    const int ow = ox1 - ox0, oh = oy1 - oy0, W = width();
    const int gx0 = (r.x0 - kGlowPad) * s2_ / 2, gx1 = (r.x1 + 1 + kGlowPad) * s2_ / 2, gn = gx1 - gx0; // glow span
    const int gw = rw + 2 * kGlowPad, gh = rh + 2 * kGlowPad, stride = gw + 2 * kGlowRim;

    if (t.s2 != s2_ || std::memcmp(&t.r, &r, sizeof r)) { // tables of this area
        t.r = r;
        t.s2 = s2_;
        t.vig.assign((size_t)ow * oh, 255);
        t.sheen.assign((size_t)ow * oh, 0);
        const float sc = scale(), rad = 5.f;
        for (int y = 0; y < oh; ++y)
            for (int x = 0; x < ow; ++x) {
                const float px = ((float)x + 0.5f) / sc, py = ((float)y + 0.5f) / sc;      // canvas px in the area
                const float ex = std::min(px, (float)rw - px), ey = std::min(py, (float)rh - py); // distance to the edges
                const float fx = 1.f - std::min(1.f, ex / 26.f), fy = 1.f - std::min(1.f, ey / 18.f);
                float v = 1.f - 0.20f * fx * fx * fx - 0.18f * fy * fy * fy;
                if (ex < rad && ey < rad) { // rounded corner of the tube
                    const float d = std::sqrt((rad - ex) * (rad - ex) + (rad - ey) * (rad - ey)) - rad;
                    v *= clamp01(0.5f - d * sc * 0.5f) * 0.9f + 0.1f;
                }
                t.vig[(size_t)y * ow + x] = (uint8_t)(255.f * v + 0.5f);
                // reflection: a wide soft window light across the top left, cut by the curve of the glass
                const float u = px / (float)rw, w = py / std::min((float)rh, 90.f);
                const float arc = 0.62f - 0.9f * w - 0.42f * (u - 0.12f) * (u - 0.12f) - 0.35f * u;
                const float edge = clamp01(arc * 5.f) * clamp01(ey / 2.f) * clamp01(ex / 2.f);
                t.sheen[(size_t)y * ow + x] = (uint8_t)(edge * (5.f + 9.f * clamp01(1.f - w * 1.5f)) + 0.5f);
            }
        t.gi.resize((size_t)gn);
        t.gw.resize((size_t)gn);
        for (int x = 0; x < gn; ++x) {
            const float u = ((float)(gx0 + x) + 0.5f) / sc - 0.5f - (float)(r.x0 - kGlowPad) + (float)kGlowRim;
            const int i = (int)std::floor(u);
            t.gi[(size_t)x] = std::max(0, std::min(stride - 2, i));
            t.gw[(size_t)x] = (int16_t)((u - (float)i) * 128.f);
        }
    }

    // ---- glow: what is brighter than the threshold, blurred twice
    const size_t gsize = (size_t)stride * (size_t)(gh + 2 * kGlowRim);
    glowA_.assign(gsize, 0);
    glowB_.assign(gsize, 0);
    const __m128i thr = _mm_set1_epi32(0x00545454);
    auto cell = [&](std::vector<uint32_t>& b, int x, int y) { return b.data() + (size_t)(y - (r.y0 - kGlowPad) + kGlowRim) * stride + (x - (r.x0 - kGlowPad) + kGlowRim); };
    for (int y = std::max(r.y0, visY0); y <= std::min(r.y1, visY1); ++y) {
        const uint32_t* p = cv_.px.data() + (size_t)y * cv_.w + r.x0;
        uint32_t* d = cell(glowA_, r.x0, y);
        int x = 0;
        for (; x + 4 <= rw; x += 4) _mm_storeu_si128((__m128i*)(d + x), _mm_subs_epu8(_mm_loadu_si128((const __m128i*)(p + x)), thr));
        for (; x < rw; ++x) {
            const __m128i v = _mm_subs_epu8(_mm_cvtsi32_si128((int)p[x]), thr);
            d[x] = (uint32_t)_mm_cvtsi128_si32(v);
        }
    }
    for (const Rect& h : {meet(hole1, r), meet(hole2, r)})
        for (int y = h.y0; y <= h.y1; ++y) for (int x = h.x0; x <= h.x1; ++x) *cell(glowA_, x, y) = 0;
    if (overlay_ == Overlay::Panel && &t == &crtT_[1] && logo_.w > 0) { // the big mark on the panel shines too
        const Rect o = overlayRect();
        for (int y = 0; y < 27; ++y)
            for (int x = 0; x < 88; ++x) {
                const int lx = (x * s2_ + s2_ / 2) / 2, ly = (y * s2_ + s2_ / 2) / 2;
                const int cv = lx < logo_.w && ly < logo_.h ? logo_.cov[(size_t)ly * logo_.w + lx] : 0;
                if (cv > 60) *cell(glowA_, o.x0 + 7 + x, o.y0 + 6 + y) = mixColour(0, s.bright, (float)cv / 380.f);
            }
    }
    auto tap = [](const __m128i& m2, const __m128i& m1, const __m128i& c, const __m128i& p1, const __m128i& p2) {
        const __m128i a = _mm_avg_epu8(m1, p1), b = _mm_avg_epu8(m2, p2);
        return _mm_avg_epu8(_mm_avg_epu8(c, a), _mm_avg_epu8(a, b)); // 1 2 2 2 1
    };
    const int rows = gh + 2 * kGlowRim;
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = kGlowRim - 2; y < rows - kGlowRim + 2; ++y) {
            const uint32_t* p = glowA_.data() + (size_t)y * stride;
            uint32_t* d = glowB_.data() + (size_t)y * stride;
            for (int x = 2; x + 6 <= stride; x += 4) {
                auto at = [&](int o) { return _mm_loadu_si128((const __m128i*)(p + x + o)); };
                _mm_storeu_si128((__m128i*)(d + x), tap(at(-2), at(-1), at(0), at(1), at(2)));
            }
        }
        for (int y = 2; y < rows - 2; ++y) {
            const uint32_t* p = glowB_.data() + (size_t)y * stride;
            uint32_t* d = glowA_.data() + (size_t)y * stride;
            for (int x = 0; x + 4 <= stride; x += 4) {
                auto at = [&](int o) { return _mm_loadu_si128((const __m128i*)(p + x + o * stride)); };
                _mm_storeu_si128((__m128i*)(d + x), tap(at(-2), at(-1), at(0), at(1), at(2)));
            }
        }
    }

    // ---- warming up
    float openX = 1.f, openY = 1.f, flash = 0.f;
    if (boot >= 0) {
        openX = easeOutCubic((float)(boot + 1) / 4.f);
        openY = boot < 4 ? 0.012f : easeOutCubic((float)(boot - 3) / 7.f);
        flash = boot < 4 ? 1.f : std::pow(std::max(0.f, 1.f - (float)(boot - 3) / 10.f), 1.6f);
    }
    const int glowK = boot >= 0 && openY < 0.999f ? 0 : 150, rimK = glowK / 3;
    const uint32_t flashCol = mixColour(0, mixColour(s.bright, 0xFFFFFF, 0.35f), flash * 0.85f);

    // ---- rows
    glowRow_.resize((size_t)gn + 4);
    int have[2] = {-1, -1};
    for (auto& h : glowH_) h.resize((size_t)gn + 4);
    const __m128i zero = _mm_setzero_si128();
    auto expand = [&](int gy) { // glow row at output width
        const int slot = gy & 1;
        if (have[slot] == gy) return;
        have[slot] = gy;
        const uint32_t* g = glowA_.data() + (size_t)gy * stride;
        uint32_t* d = glowH_[slot].data();
        for (int x = 0; x < gn; ++x) {
            const __m128i v = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(g + t.gi[(size_t)x])), zero);
            const int w = t.gw[(size_t)x];
            const __m128i m = _mm_mullo_epi16(v, _mm_unpacklo_epi64(_mm_set1_epi16((short)(128 - w)), _mm_set1_epi16((short)w)));
            const __m128i sum = _mm_srli_epi16(_mm_add_epi16(m, _mm_unpackhi_epi64(m, m)), 7);
            d[x] = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(sum, zero));
        }
    };
    const float sc = scale();
    const int rowA = std::max(0, (std::max(r.y0 - kGlowPad, visY0 - 3)) * s2_ / 2);
    const int rowB = std::min(height(), (std::min(r.y1 + kGlowPad, visY1 + 3) + 1) * s2_ / 2);
    for (int o = rowA; o < rowB; ++o) {
        uint32_t* d = out_.data() + (size_t)o * W + gx0;
        const bool inside = o >= oy0 && o < oy1;
        // vertical interpolation of the glow, scaled by its strength
        const float u = ((float)o + 0.5f) / sc - 0.5f - (float)(r.y0 - kGlowPad) + (float)kGlowRim;
        const int gy = std::max(0, std::min(rows - 2, (int)std::floor(u)));
        const int w = (int)((u - (float)gy) * 128.f);
        expand(gy);
        expand(gy + 1);
        const uint32_t *ga = glowH_[gy & 1].data(), *gb = glowH_[(gy + 1) & 1].data();
        const __m128i wa = _mm_set1_epi16((short)(128 - w)), wb = _mm_set1_epi16((short)w);
        for (int x = 0; x < gn; x += 4) {
            const __m128i a = _mm_loadu_si128((const __m128i*)(ga + x)), b = _mm_loadu_si128((const __m128i*)(gb + x));
            const __m128i lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(a, zero), wa), _mm_mullo_epi16(_mm_unpacklo_epi8(b, zero), wb)), 7);
            const __m128i hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(a, zero), wa), _mm_mullo_epi16(_mm_unpackhi_epi8(b, zero), wb)), 7);
            _mm_storeu_si128((__m128i*)(glowRow_.data() + x), _mm_packus_epi16(lo, hi));
        }
        auto addOnly = [&](int x0, int x1) {
            for (int x = x0; x < x1; ++x) d[x] = addColour(d[x], mixColour(0, glowRow_[(size_t)x], (float)rimK / 256.f));
        };
        if (!inside) { addOnly(0, gn); continue; }
        const int in = ox0 - gx0;
        addOnly(0, in);
        addOnly(in + ow, gn);
        uint32_t* q = d + in;
        const uint32_t* g = glowRow_.data() + in;
        if (boot >= 0 && openY < 1.f) { // unfold: rows come from further out, the rest is dark
            const float mid = (float)(oy0 + oy1) * 0.5f, rel = ((float)o + 0.5f - mid) / ((float)oh * 0.5f);
            if (std::fabs(rel) > std::max(openY, 1.5f / (float)oh)) { std::fill(q, q + ow, 0u); }
            else {
                const int cy = std::max(r.y0, std::min(r.y1, r.y0 + (int)((rel / openY * 0.5f + 0.5f) * (float)rh)));
                const uint32_t* row = cv_.px.data() + (size_t)cy * cv_.w;
                upscaleSpan(out_.data() + (size_t)o * W, row, row, r.x0, r.x1, s2_);
                const int cut = (int)((1.f - openX) * 0.5f * (float)ow);
                std::fill(q, q + cut, 0u);
                std::fill(q + ow - cut, q + ow, 0u);
                for (int x = cut; x < ow - cut; ++x) q[x] = addColour(q[x], flashCol);
            }
        } else if (boot >= 0) {
            for (int x = 0; x < ow; ++x) q[x] = addColour(q[x], flashCol);
        }
        const uint8_t* vig = t.vig.data() + (size_t)(o - oy0) * ow;
        const uint8_t* sheen = t.sheen.data() + (size_t)(o - oy0) * ow;
        const __m128i scan = _mm_set1_epi16((short)scanline(o, s2_)), gk = _mm_set1_epi16((short)glowK), round = _mm_set1_epi16(128);
        int x = 0;
        for (; x + 4 <= ow; x += 4) {
            int vb, sb;
            std::memcpy(&vb, vig + x, 4);
            std::memcpy(&sb, sheen + x, 4);
            __m128i v = _mm_cvtsi32_si128(vb), h = _mm_cvtsi32_si128(sb);
            v = _mm_unpacklo_epi8(v, v);
            v = _mm_unpacklo_epi16(v, v);                    // each byte four times: one factor per channel
            h = _mm_unpacklo_epi8(h, h);
            h = _mm_and_si128(_mm_unpacklo_epi16(h, h), _mm_set1_epi32(0x00FFFFFF));
            const __m128i p = _mm_loadu_si128((const __m128i*)(q + x)), gl = _mm_loadu_si128((const __m128i*)(g + x));
            auto half = [&](const __m128i& P, const __m128i& V, const __m128i& G) {
                const __m128i m = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(V, scan), round), 8); // vignette x scanline
                const __m128i lit = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(P, m), round), 8);
                return _mm_add_epi16(lit, _mm_srli_epi16(_mm_mullo_epi16(G, gk), 8));
            };
            const __m128i lo = half(_mm_unpacklo_epi8(p, zero), _mm_unpacklo_epi8(v, zero), _mm_unpacklo_epi8(gl, zero));
            const __m128i hi = half(_mm_unpackhi_epi8(p, zero), _mm_unpackhi_epi8(v, zero), _mm_unpackhi_epi8(gl, zero));
            _mm_storeu_si128((__m128i*)(q + x), _mm_adds_epu8(_mm_packus_epi16(lo, hi), h));
        }
        for (; x < ow; ++x) {
            const float m = (float)vig[x] * (float)scanline(o, s2_) / 65280.f;
            q[x] = addColour(addColour(mixColour(0, q[x], m), mixColour(0, g[x], (float)glowK / 256.f)), sheen[x] * 0x010101u);
        }
    }
}

// Coverage of the pen strokes at output resolution. unit = output px per glyph unit; reveal 0..1 = how much of
// the word has been written.
void Editor::rasterMark(Mark& m, float unit, float w, float h, float reveal) {
    m.unit = unit;
    m.reveal = reveal;
    m.w = (int)std::ceil(w);
    m.h = (int)std::ceil(h);
    m.cov.assign((size_t)m.w * m.h, 0);
    struct Dot { float x, y, r; };
    std::vector<Dot> dots;
    const int n = (int)(sizeof kMarkStrokes / sizeof kMarkStrokes[0]);
    for (int i = 0; i < n; ++i) {
        const MarkStroke& st = kMarkStrokes[i];
        auto joined = [&](int a, int b) { // stroke b goes on where a ended: no taper there
            if (a < 0 || b >= n) return false;
            const float* e = kMarkStrokes[a].p + kMarkStrokes[a].segments * 6;
            return e[0] == kMarkStrokes[b].p[0] && e[1] == kMarkStrokes[b].p[1];
        };
        std::vector<Dot> s;
        float len = 0.f, total = 0.f;
        const int per = 40;
        auto at = [&](int seg, float t, float& x, float& y) {
            const float* p = st.p + seg * 6;
            const float q = 1.f - t, a = q * q * q, b = 3.f * q * q * t, c = 3.f * q * t * t, d = t * t * t;
            x = a * p[0] + b * p[2] + c * p[4] + d * p[6];
            y = a * p[1] + b * p[3] + c * p[5] + d * p[7];
        };
        float px = st.p[0], py = st.p[1], width = -1.f;
        std::vector<float> along;
        for (int seg = 0; seg < st.segments; ++seg)
            for (int k = seg ? 1 : 0; k <= per; ++k) {
                float x, y;
                at(seg, (float)k / per, x, y);
                const float l = std::hypot(x - px, y - py);
                const float down = l > 1e-4f ? clamp01((py - y) / l) : 0.f;
                const float want = kMarkThin + (kMarkThick - kMarkThin) * std::pow(down, 1.2f);
                width = width < 0.f ? want : width + (want - width) * 0.14f; // the hand presses and lifts gradually
                total += l;
                along.push_back(total);
                s.push_back({x + kMarkSlant * y, y, width * st.weight});
                px = x;
                py = y;
            }
        const bool j0 = joined(i - 1, i), j1 = joined(i, i + 1);
        for (size_t k = 0; k < s.size(); ++k) {
            len = along[k];
            if (!j0) s[k].r *= std::min(1.f, 0.45f + len / 4.f);
            if (!j1) s[k].r *= std::min(1.f, 0.45f + (total - len) / 4.f);
            dots.push_back(s[k]);
        }
    }
    const size_t show = (size_t)((float)dots.size() * clamp01(reveal) + 0.5f);
    for (size_t i = 0; i < show; ++i) {
        const float x = (dots[i].x - kMarkX0) * unit, y = (kMarkY1 - dots[i].y) * unit, r = std::max(0.42f, dots[i].r * unit * 0.5f);
        for (int yy = std::max(0, (int)(y - r - 1)); yy <= std::min(m.h - 1, (int)(y + r + 1)); ++yy)
            for (int xx = std::max(0, (int)(x - r - 1)); xx <= std::min(m.w - 1, (int)(x + r + 1)); ++xx) {
                const float dx = (float)xx + 0.5f - x, dy = (float)yy + 0.5f - y;
                const int a = (int)(255.f * clamp01(r + 0.5f - std::sqrt(dx * dx + dy * dy)));
                uint8_t& c = m.cov[(size_t)yy * m.w + xx];
                if (a > c) c = (uint8_t)a;
            }
    }
}

int Editor::glintPhase() const { return glint_ && frame_ >= glint_ && (int)(frame_ - glint_) <= 22 ? (int)(frame_ - glint_) : -1; }
int Editor::bootPhase() const { return bootAt_ && (int)(frame_ - bootAt_) < 28 ? (int)(frame_ - bootAt_) : -1; }

void Editor::drawMark(const Rect& hole1, const Rect& hole2) {
    const float sc = scale(), unit = 0.62f * sc;
    const int boot = bootPhase();
    const float reveal = boot >= 0 ? easeInOut((float)(boot - 4) / 20.f) : 1.f;
    if (mark_.unit != unit || mark_.reveal != reveal)
        rasterMark(mark_, unit, (kMarkX1 - kMarkX0) * unit, (kMarkY1 - kMarkY0) * unit, reveal);
    const Canvas::Notes& n = cv_.notes;
    const int X = (int)(20.f * sc), Y = (int)std::lround(252.4f * sc), W = width(), off = std::max(1, s2_ / 4);
    const int gl = glintPhase();
    const int weight = luma(n.brandShadow) > luma(n.brandCol) ? 330 : 256; // dark on light looks thinner than light on dark
    const float gc = gl < 0 ? -1e3f : (-8.f + (float)gl * 4.6f) * sc;     // centre of the light, px from the left
    const float hot = markHot_ && drag_ < 0 ? 0.45f : 0.f;
    for (int y = 0; y < mark_.h + off; ++y) {
        const int oy = Y + y;
        if (oy < 0 || oy >= height()) continue;
        const int cy = oy * 2 / s2_;
        const uint32_t body = mixColour(mixColour(n.brandHi, n.brandCol, clamp01((float)y / (float)mark_.h * 1.5f - 0.15f)), n.brandHi, hot);
        for (int x = 0; x < mark_.w + off; ++x) {
            const int ox = X + x;
            if (ox >= W) break;
            const int cx = ox * 2 / s2_;
            if (hole1.contains(cx, cy) || hole2.contains(cx, cy)) continue;
            const int a = x < mark_.w && y < mark_.h ? mark_.cov[(size_t)y * mark_.w + x] : 0;
            const int sh = x >= off && y >= off ? mark_.cov[(size_t)(y - off) * mark_.w + (x - off)] : 0;
            if (!(a | sh)) continue;
            uint32_t& d = out_[(size_t)oy * W + ox];
            if (sh) d = mixColour(d, n.brandShadow, (float)sh * (0.75f / 255.f));
            if (!a) continue;
            uint32_t col = body;
            if (gl >= 0) {
                const float g = ((float)x + (float)y * 0.5f - gc) / (5.f * sc);
                if (std::fabs(g) < 1.f) col = mixColour(col, 0xFFFFFF, (1.f - g * g) * 0.85f);
            }
            d = mixColour(d, col, (float)(a * weight) / 65280.f);
        }
    }
}

// the big phosphor signature in the panel header; writes itself when the panel opens
void Editor::drawLogo(int visY0) {
    const Rect r = overlayRect();
    const float unit = 1.02f * scale();
    const float reveal = live_ && animationEnabled() ? easeInOut((float)(frame_ - overlayAt_) / 18.f) : 1.f;
    if (logo_.unit != unit || logo_.reveal != reveal)
        rasterMark(logo_, unit, (kMarkX1 - kMarkX0) * unit, (kMarkY1 - kMarkY0) * unit, reveal);
    const int X = (r.x0 + 7) * s2_ / 2, Y = (r.y0 + 6) * s2_ / 2, W = width();
    const CrtStyle& s = cv_.notes.crtStyle;
    for (int y = 0; y < logo_.h; ++y)
        for (int x = 0; x < logo_.w; ++x) {
            const int a = logo_.cov[(size_t)y * logo_.w + x];
            if (!a || (Y + y) * 2 / s2_ < visY0) continue;
            uint32_t& d = out_[(size_t)(Y + y) * W + X + x];
            d = mixColour(d, s.bright, (float)a / 255.f);
        }
}

void Editor::upscale() {
    const int H = cv_.h, cw = cv_.w;
    rowDirty_.assign((size_t)H, allDirty_);
    if (allDirty_ || prev_.size() != cv_.px.size()) {
        std::fill(rowDirty_.begin(), rowDirty_.end(), (uint8_t)1);
        prev_ = cv_.px;
    } else {
        for (int y = 0; y < H; ++y) {
            const uint32_t* a = cv_.px.data() + (size_t)y * cw;
            uint32_t* b = prev_.data() + (size_t)y * cw;
            if (std::memcmp(a, b, (size_t)cw * 4)) { rowDirty_[(size_t)y] = 1; std::memcpy(b, a, (size_t)cw * 4); }
        }
    }
    allDirty_ = false;

    // areas whose effects reach across rows are redone as a whole
    const int boot = bootPhase();
    const bool crt = crt_.x1 > crt_.x0 && crt_.y1 > crt_.y0;
    const Rect over = overlayRect();
    const float open = overlay_ == Overlay::Closed ? 0.f : overlayOpenness();
    int vis0 = over.y0, vis1 = over.y1; // visible part of the overlay while it unrolls
    if (browserOpen()) vis1 = over.y0 + (int)((float)(over.y1 - over.y0) * open);
    if (panelOpen()) vis0 = over.y1 - (int)((float)(over.y1 - over.y0) * open);
    const Rect seen = overlay_ == Overlay::Closed ? kNoRect : Rect{over.x0, vis0, over.x1 + 3, vis1 + (open >= 1.f ? 3 : 0)};
    auto spread = [&](int y0, int y1, bool force) {
        y0 = std::max(0, y0);
        y1 = std::min(H - 1, y1);
        for (int y = y0; y <= y1 && !force; ++y) force = rowDirty_[(size_t)y] != 0;
        if (force) for (int y = y0; y <= y1; ++y) rowDirty_[(size_t)y] = 1;
        return force;
    };
    const bool unrolling = overlay_ != Overlay::Closed && (open < 1.f || (panelOpen() && live_ && frame_ - overlayAt_ < 22));
    uint32_t key = 2166136261u;
    for (uint32_t v : {(uint32_t)glintPhase(), (uint32_t)(boot < 0 ? 99 : boot), (uint32_t)(markHot_ && drag_ < 0), cv_.notes.brandCol,
                       cv_.notes.brandHi, cv_.notes.brandShadow}) key = (key ^ v) * 16777619u;
    bool markDirty = false, crtDirty = false, overDirty = false;
    for (int pass = 0; pass < 3; ++pass) { // repeated, because the areas may touch each other
        if (s2_ & 1) // 1.5x and 2.5x: two canvas rows share an output row, so they go together
            for (int y = 0; y + 1 < H; y += 2) rowDirty_[(size_t)y] = rowDirty_[(size_t)y + 1] = rowDirty_[(size_t)y] | rowDirty_[(size_t)y + 1];
        if (cv_.notes.brand) markDirty = spread(252, 269, key != markKey_);
        if (crt) crtDirty = spread(crt_.y0 - kGlowPad, crt_.y1 + kGlowPad, boot >= 0 && boot < 14);
        if (overlay_ != Overlay::Closed) overDirty = spread(over.y0 - 3, over.y1 + 3, unrolling || (crtDirty && browserOpen()));
    }
    markKey_ = key;

    int lo = H, hi = -1;
    for (int y = 0; y < H;) {
        if (!rowDirty_[(size_t)y]) { ++y; continue; }
        int e = y;
        while (e + 1 < H && rowDirty_[(size_t)e + 1]) ++e;
        lo = std::min(lo, y);
        hi = e;
        plainRect({0, y, cw - 1, e});
        y = e + 1;
    }
    if (hi < 0) return;
    dirty0_ = std::min(dirty0_, std::max(0, lo * s2_ / 2));
    dirty1_ = std::max(dirty1_, std::min(height() - 1, ((hi + 1) * s2_ + 1) / 2 - 1));

    if (crtDirty) crtPass(crtT_[0], crt_, crt_.y0, crt_.y1, seen, tipRect_, cv_.notes.crtStyle, boot < 14 ? boot : -1);
    if (overDirty && overlay_ != Overlay::Closed) {
        if (crtDirty) plainRect(seen);
        if (panelOpen()) drawLogo(vis0);
        crtPass(crtT_[1], overlayScreen(), std::max(vis0, over.y0 + 3), std::min(vis1, over.y1 - 3), tipRect_, kNoRect, cv_.notes.crtStyle, -1);
    }
    if (crtDirty || overDirty) plainRect(tipRect_);
    if (markDirty) drawMark(seen, tipRect_);
}

const std::vector<uint32_t>& Editor::renderFrame() {
    if (live_ && fx_.size() != knobs_.size()) {
        fx_.resize(knobs_.size());
        for (size_t i = 0; i < fx_.size(); ++i) { fx_[i].shown = fx_[i].last = core_->param(knobs_[i].param); fx_[i].flash = 0.f; }
    }
    // readout hold: restart the 1.5 s timer while a knob is touched or the shown param changes
    if (drag_ >= 0 || hover_ >= 0 || shown_ != lastShown_) shownFrame_ = frame_;
    lastShown_ = shown_;
    paint(cv_);
    if (overlay_ != Overlay::Closed) {
        const Rect r = overlayRect();
        const float open = overlayOpenness();
        std::vector<uint32_t> under;
        if (open < 1.f) under = cv_.px;
        if (browserOpen()) drawBrowser(cv_);
        else drawPanel(cv_);
        if (open < 1.f) { // unroll: give back what is not covered yet
            const int h = (int)((float)(r.y1 - r.y0) * open);
            const int a = browserOpen() ? r.y0 + h + 1 : r.y0, b = browserOpen() ? std::min(cv_.h - 1, r.y1 + 3) : r.y1 - h - 1;
            if (b >= a) std::memcpy(cv_.px.data() + (size_t)a * cv_.w, under.data() + (size_t)a * cv_.w, (size_t)(b - a + 1) * (size_t)cv_.w * 4);
        }
    }
    drawTooltip();
    upscale();
    return out_;
}

bool Editor::takeDirty(int& y0, int& y1) {
    y0 = dirty0_;
    y1 = dirty1_;
    dirty0_ = 1 << 30;
    dirty1_ = -1;
    return y1 >= y0;
}

} // namespace gui
