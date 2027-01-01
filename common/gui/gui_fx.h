#pragma once
// Flare helpers for the pixel GUI: easing, colour maths, a small RNG, phosphor persistence, particles and
// a level meter with peak hold. Everything is plain data advanced by the caller (normally once per paint),
// never by a clock, so screenshots and tests stay deterministic. Included by pixel_gui.h.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gui {

// ---------------------------------------------------------------- easing (t and the result are 0..1)
inline float clamp01(float t) { return !(t > 0.f) ? 0.f : t > 1.f ? 1.f : t; }
inline float easeInCubic(float t) { t = clamp01(t); return t * t * t; }
inline float easeOutCubic(float t) { t = 1.f - clamp01(t); return 1.f - t * t * t; }
inline float easeInOut(float t) { t = clamp01(t); return t * t * (3.f - 2.f * t); }
// overshoots by about 10 % before it settles
inline float easeOutBack(float t) { t = clamp01(t) - 1.f; return 1.f + 2.70158f * t * t * t + 1.70158f * t * t; }
// one-pole step towards a target, for values that chase something every frame (k = 0..1 per frame)
inline float approach(float now, float target, float k, float snap = 0.002f) {
    const float v = now + (target - now) * k;
    return std::fabs(target - v) < snap ? target : v;
}

// ---------------------------------------------------------------- colour (0x00RRGGBB)
inline uint32_t mixColour(uint32_t a, uint32_t b, float t) { // t = 0: a, 1: b
    const int k = (int)(clamp01(t) * 256.f + 0.5f);
    const int r = (int)((a >> 16) & 255), g = (int)((a >> 8) & 255), bl = (int)(a & 255);
    return ((uint32_t)(r + (((int)((b >> 16) & 255) - r) * k >> 8)) << 16) |
           ((uint32_t)(g + (((int)((b >> 8) & 255) - g) * k >> 8)) << 8) | (uint32_t)(bl + (((int)(b & 255) - bl) * k >> 8));
}
inline uint32_t addColour(uint32_t a, uint32_t b) { // saturating add
    const uint32_t r = std::min(255u, ((a >> 16) & 255) + ((b >> 16) & 255));
    const uint32_t g = std::min(255u, ((a >> 8) & 255) + ((b >> 8) & 255));
    return (r << 16) | (g << 8) | std::min(255u, (a & 255) + (b & 255));
}
inline int luma(uint32_t c) { return (int)(((c >> 16) & 255) * 77 + ((c >> 8) & 255) * 150 + (c & 255) * 29) >> 8; }

// ---------------------------------------------------------------- deterministic random numbers
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed = 0x5A56454Cu) : s(seed ? seed : 1u) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float)(next() >> 8) * (1.f / 16777216.f); }     // 0..1
    float bi() { return uni() * 2.f - 1.f; }                              // -1..1
    float range(float a, float b) { return a + (b - a) * uni(); }
};

// ---------------------------------------------------------------- phosphor persistence
// An intensity buffer the size of a CRT panel: draw the trace into it every frame, call decay() once per
// frame, then draw() maps intensity to screen -> faint -> dim -> mid -> bright. Old traces fade out.
//   ph_.resize(W, H);  ph_.decay(0.72f);  ph_.line(x0, y0, x1, y1);  ph_.draw(c, rect.x0, rect.y0, crtStyle);
struct Phosphor {
    int w = 0, h = 0;
    std::vector<uint8_t> v;
    void resize(int W, int H) { if (W != w || H != h) { w = W; h = H; v.assign((size_t)W * H, 0); } }
    void clear() { std::fill(v.begin(), v.end(), (uint8_t)0); }
    void decay(float keep) {
        const int k = (int)(clamp01(keep) * 256.f);
        for (uint8_t& p : v) p = (uint8_t)((p * k) >> 8);
    }
    // intensity 0..255; the brighter of old and new wins
    void plot(int x, int y, int i = 255) {
        if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) {
            uint8_t& p = v[(size_t)y * w + x];
            if (i > p) p = (uint8_t)(i > 255 ? 255 : i);
        }
    }
    void vline(int x, int y0, int y1, int i = 255) { if (y0 > y1) std::swap(y0, y1); for (int y = y0; y <= y1; ++y) plot(x, y, i); }
    void line(int x0, int y0, int x1, int y1, int i = 255) {
        const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            plot(x0, y0, i);
            if (x0 == x1 && y0 == y1) break;
            const int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
    // C = Canvas, S = CrtStyle (templates only so this header does not depend on pixel_gui.h).
    // Pixels below `floor` stay untouched, so a graticule drawn before stays visible.
    template <class C, class S> void draw(C& c, int ox, int oy, const S& s, int floor = 14) const {
        uint32_t ramp[256];
        for (int i = 0; i < 256; ++i) {
            const float t = (float)i / 255.f;
            ramp[i] = t < 0.25f ? mixColour(s.screen, s.faint, t * 4.f)
                    : t < 0.5f ? mixColour(s.faint, s.dim, t * 4.f - 1.f)
                    : t < 0.75f ? mixColour(s.dim, s.mid, t * 4.f - 2.f) : mixColour(s.mid, s.bright, t * 4.f - 3.f);
        }
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int i = v[(size_t)y * w + x];
                if (i >= floor) c.put(ox + x, oy + y, ramp[i]);
            }
    }
};

// ---------------------------------------------------------------- particles
// Fixed pool (no allocation after construction): sparks, dust, bubbles, stars.
//   ps_.spawn({x, y, vx, vy, life, 0});  ps_.step(gravity, drag);  ps_.draw(c, clipRect, crt.bright, crt.faint);
struct Particle { float x = 0, y = 0, vx = 0, vy = 0, life = 0 /* frames left */, age = 0; };
class Particles {
public:
    explicit Particles(int capacity = 64) : p_((size_t)capacity) {}
    void spawn(const Particle& q) { // reuses the slot that is closest to its end
        Particle* best = &p_[0];
        for (Particle& p : p_) { if (p.life <= 0.f) { best = &p; break; } if (p.life < best->life) best = &p; }
        *best = q;
    }
    void step(float gravity = 0.f, float drag = 1.f) {
        for (Particle& p : p_) {
            if (p.life <= 0.f) continue;
            p.vy += gravity; p.vx *= drag; p.vy *= drag;
            p.x += p.vx; p.y += p.vy; p.life -= 1.f; p.age += 1.f;
        }
    }
    void clear() { for (Particle& p : p_) p.life = 0.f; }
    int alive() const { int n = 0; for (const Particle& p : p_) n += p.life > 0.f; return n; }
    template <class F> void each(F f) const { for (const Particle& p : p_) if (p.life > 0.f) f(p); }
    // one pixel each, colour goes from `young` to `old` over the particle's life; clipped to r
    template <class C, class R> void draw(C& c, const R& r, uint32_t young, uint32_t old) const {
        for (const Particle& p : p_) {
            if (p.life <= 0.f) continue;
            const int x = (int)std::floor(p.x), y = (int)std::floor(p.y);
            if (r.contains(x, y)) c.put(x, y, mixColour(young, old, p.age / (p.age + p.life)));
        }
    }
private:
    std::vector<Particle> p_;
};

// ---------------------------------------------------------------- level meter with peak hold
// push() once per frame with a 0..1 level; fast attack, smooth fall, the peak sticks for ~1 s and then drops.
struct LevelMeter {
    float level = 0.f, peak = 0.f;
    int hold = 0;
    void push(float v) {
        v = clamp01(v);
        level = v > level ? v : level + (v - level) * 0.35f;
        if (v >= peak) { peak = v; hold = 30; }
        else if (hold > 0) --hold;
        else peak = std::max(v, peak - 0.03f);
    }
    // n segments of sw x sh px, `gap` px apart, left to right (vertical: bottom to top)
    template <class C> void draw(C& c, int x, int y, int n, int sw, int sh, int gap, uint32_t on, uint32_t peakCol, uint32_t off,
                                 bool vertical = false) const {
        const int lit = (int)std::lround(level * (float)n), pk = (int)std::lround(peak * (float)n) - 1;
        for (int k = 0; k < n; ++k) {
            const uint32_t col = k < lit ? on : k == pk ? peakCol : off;
            if (vertical) c.fill(x, y + (n - 1 - k) * (sh + gap), sw, sh, col);
            else c.fill(x + k * (sw + gap), y, sw, sh, col);
        }
    }
};

} // namespace gui
