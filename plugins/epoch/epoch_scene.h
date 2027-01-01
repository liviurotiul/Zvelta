#pragma once
// The display of Epoch: a small planet seen from orbit, lit by the sound that is playing.
//   sun        level (on risers: the position up to the peak; three suns climb forever on the endless patches)
//   aurora     spectrum, bass at the sun: left channel to the left, right channel to the right
//   moon       moves in front of the sun while the output limiter works
//   rim waves  run outwards on every new note, then on every ping-pong repeat of the echo (left, right, left ...)
//   landmark   one per patch category, each with a live detail (windows = voices, clock = notes, stones = gate steps)
// Header only, used by epoch_editor.cpp. Plain data stepped once per GUI frame; no allocation after construction,
// no clock and no rand(): the same frames give the same picture.
#include <cmath>
#include <cstdio>
#include <cstring>
#include "gui/pixel_gui.h"
#include "epoch_engine.h"

namespace epoch {

using gui::Canvas;

struct ScenePalette { uint32_t ice[5], gold[5], ink; };   // [0] = screen background, [4] = brightest

// Reads the stereo ring of the engine once per frame.
class ScopeTap {
public:
    static constexpr int kFft = 1024, kBands = 30;
    float l[kFft] = {}, r[kFft] = {};   // the newest samples, oldest first
    int fresh = 0;                      // how many of them are new since the last frame
    bool live = false;                  // false: nothing arrived for a while (the host stopped)
    float peak = 0;                     // of the new samples
    float band[2][kBands] = {};         // spectrum 0..1, smoothed
    float high = 0, low = 0;            // loudness 0..1 of the top / bottom third

    ScopeTap() {
        const double pi = 3.14159265358979;
        for (int i = 0; i < kFft; ++i) win_[i] = (float)(0.5 - 0.5 * std::cos(2 * pi * i / kFft));
        for (int i = 0; i < kFft / 2; ++i) { co_[i] = (float)std::cos(2 * pi * i / kFft); si_[i] = (float)-std::sin(2 * pi * i / kFft); }
    }
    void step(const Engine& e, bool snap) {
        constexpr int N = Engine::kScope;
        const int w = e.scopeWrite.load(std::memory_order_acquire);
        int n = (w - last_) & (N - 1);
        last_ = w;
        quiet_ = n ? 0 : quiet_ + 1;    // big host blocks are longer than a frame: a single empty frame means nothing
        live = quiet_ < 5;
        fresh = n > kFft ? kFft : n;
        peak = 0;
        if (n) {
            for (int i = 0, k = (w - kFft) & (N - 1); i < kFft; ++i, k = (k + 1) & (N - 1)) {
                l[i] = finite(e.scopeL[k].load(std::memory_order_relaxed));
                r[i] = finite(e.scopeR[k].load(std::memory_order_relaxed));
            }
            for (int i = kFft - fresh; i < kFft; ++i) peak = std::fmax(peak, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
            spectrum(e.scopeRate.load(std::memory_order_relaxed));
        } else if (!live) {
            for (auto& b : raw_) for (float& v : b) v = 0;
        }
        high = low = 0;
        for (int c = 0; c < 2; ++c)
            for (int b = 0; b < kBands; ++b) {
                float& v = band[c][b];
                v = snap ? raw_[c][b] : raw_[c][b] > v ? v + (raw_[c][b] - v) * 0.6f : v + (raw_[c][b] - v) * 0.16f;
                if (b >= kBands * 2 / 3) high = std::fmax(high, v);
                if (b < kBands / 3) low = std::fmax(low, v);
            }
    }

private:
    float win_[kFft], co_[kFft / 2], si_[kFft / 2], re_[kFft], im_[kFft];
    float raw_[2][kBands] = {};
    int last_ = 0, quiet_ = 100;

    static float finite(float v) { return std::fabs(v) < 100.0f ? v : 0.0f; }   // false for NaN too

    void spectrum(float rate) {
        for (int i = 0, j = 0; i < kFft; ++i) {   // left = real part, right = imaginary part, in bit-reversed order
            re_[j] = l[i] * win_[i]; im_[j] = r[i] * win_[i];
            int m = kFft >> 1;
            while (m && (j & m)) { j ^= m; m >>= 1; }
            j |= m;
        }
        for (int len = 2; len <= kFft; len <<= 1) {
            const int half = len / 2, hop = kFft / len;
            for (int a = 0; a < kFft; a += len)
                for (int k = 0; k < half; ++k) {
                    const float wr = co_[k * hop], wi = si_[k * hop];
                    const int p = a + k, q = p + half;
                    const float xr = re_[q] * wr - im_[q] * wi, xi = re_[q] * wi + im_[q] * wr;
                    re_[q] = re_[p] - xr; im_[q] = im_[p] - xi; re_[p] += xr; im_[p] += xi;
                }
        }
        const float hz = (rate > 1000.0f ? rate : 24000.0f) / (float)kFft;
        const float top = std::fmin(11000.0f, hz * (float)kFft * 0.46f), ratio = std::pow(top / 40.0f, 1.0f / (float)kBands);
        float f0 = 40.0f;
        for (int b = 0; b < kBands; ++b, f0 *= ratio) {
            int k0 = (int)std::lround(f0 / hz), k1 = (int)std::lround(f0 * ratio / hz);
            k0 = k0 < 1 ? 1 : k0; k1 = k1 <= k0 ? k0 + 1 : k1;
            float pl = 0, pr = 0;
            for (int k = k0; k < k1 && k < kFft / 2; ++k) {   // split the two real spectra again
                const float ar = re_[k], ai = im_[k], br = re_[kFft - k], bi = -im_[kFft - k];
                const float lr = ar + br, li = ai + bi, rr = ai - bi, ri = br - ar;
                pl = std::fmax(pl, lr * lr + li * li);
                pr = std::fmax(pr, rr * rr + ri * ri);
            }
            // 4 / N = amplitude of a sine through the Hann window; + 3.5 dB per octave so the top end is visible
            const float tilt = 3.5f * std::log2(std::fmax(f0, 120.0f) / 120.0f);
            const float norm = 10.0f * std::log10(4.0f / ((float)kFft * (float)kFft));
            raw_[0][b] = gui::clamp01((10.0f * std::log10(pl + 1e-12f) + norm + tilt + 54.0f) / 48.0f);
            raw_[1][b] = gui::clamp01((10.0f * std::log10(pr + 1e-12f) + norm + tilt + 54.0f) / 48.0f);
        }
    }
};

enum class Landmark : uint8_t { Tree, Cathedral, Bridge, Ship, Crater, Rocket, Stairs, Monolith, Dish, Henge, Clock, Pyramid };

inline Landmark landmarkOf(const Patch& p) {
    if (p.riser == Riser::Shepard) return Landmark::Stairs;
    if (p.gate || p.arp) return Landmark::Henge;
    struct Map { const char* cat; Landmark l; };
    static const Map m[] = {{"PAD", Landmark::Tree}, {"CHOIR", Landmark::Cathedral}, {"STRINGS", Landmark::Bridge}, {"BRASS", Landmark::Ship},
                            {"HIT", Landmark::Crater}, {"RISER", Landmark::Rocket}, {"DRONE", Landmark::Monolith}, {"TEXTURE", Landmark::Dish},
                            {"PULSE", Landmark::Henge}, {"KEYS", Landmark::Clock}, {"BASS/LEAD", Landmark::Pyramid}};
    for (const Map& e : m) if (!std::strcmp(e.cat, p.cat)) return e.l;
    return Landmark::Monolith;
}

class Scene {
public:
    static constexpr int W = gui::layout::kDisplay.x1 - gui::layout::kDisplay.x0 + 1;
    static constexpr int H = gui::layout::kDisplay.y1 - gui::layout::kDisplay.y0 + 1;
    static constexpr int X0 = gui::layout::kDisplay.x0, Y0 = gui::layout::kDisplay.y0;
    static constexpr int CX = W / 2, TOP = 24, SUN = 10;   // in display coordinates: centre column, top of the planet, sun radius

    struct In {
        const Engine* eng = nullptr;
        const Patch* patch = nullptr;
        int index = 0;
        unsigned frame = 0;
        bool modern = true, animated = true;
        float motion = 0.5f, shimmer = 0, echo = 0, space = 0.5f;
        float mouseX = -1;   // display x of the mouse, -1 = away
    };

    Scene() {
        gui::Rng g(0x0E90C411u);
        for (Star& s : stars_) s = {(int)(g.uni() * W), (int)(g.uni() * (TOP + 8)), g.range(0.3f, 1.0f), g.range(0.03f, 0.13f), g.uni() * 6.28f};
        for (int x = 0; x < W; ++x) { const int d = x - CX; limb_[x] = TOP + (d * d + 580) / 1160; }
        for (Wave& w : waves_) w.gain = 0;
    }

    // once per GUI frame
    void step(const In& in, const ScopeTap& tap) {
        in_ = in;
        const Engine& e = *in.eng;
        const auto rl = std::memory_order_relaxed;
        const Patch& p = *in.patch;
        const int voices = e.voicesActive.load(rl);
        const bool first = !started_;
        if (in.index != index_) {
            if (!first && in.animated) iris_ = 12;
            index_ = in.index;
            mark_ = landmarkOf(p);
            launch_ = 0; rows_ = 64;
            dust_.clear();
        }
        started_ = true;

        const float db = 20.0f * std::log10(tap.live ? std::fmax(tap.peak, env_ * 0.9f) + 1e-6f : 1e-6f);
        level_ = first ? gui::clamp01((db + 46.0f) / 40.0f) : gui::approach(level_, gui::clamp01((db + 46.0f) / 40.0f), 0.3f);
        heat_ = gui::approach(heat_, gui::clamp01(e.heatShown.load(rl) / 24.0f), first ? 1.0f : 0.15f);
        high_ = tap.high; low_ = tap.low;
        voices_ = voices;
        gate_ = e.gateShown.load(rl);
        stepAt_ = tap.live ? e.stepShown.load(rl) : -1;
        arpNote_ = tap.live ? e.arpNoteShown.load(rl) : -1;

        // the sun
        const float was = riser_;
        riser_ = tap.live ? e.riserShown.load(rl) : -1.0f;
        bars_ = e.riserBarsShown.load(rl);
        float want = level_, k = want > sun_ ? 0.10f : 0.035f;
        if (riser_ >= 0) { want = p.riser == Riser::Fall ? 1.0f - riser_ : riser_; k = 0.5f; }
        sun_ = first ? want : gui::approach(sun_, want, k);
        if (was >= 0 && was < 0.995f && riser_ >= 0.995f && p.riser != Riser::Fall && in.animated) flash_ = 7;
        const float lim = gui::clamp01((0.98f - e.limitShown.load(rl)) * 5.0f);
        moon_ = first ? (tap.live ? lim : 0.0f) : gui::approach(moon_, tap.live ? lim : 0.0f, lim > moon_ ? 0.35f : 0.06f);
        if (p.riser == Riser::Shepard && level_ > 0.02f) climb_ += p.shepDir * (0.006f + 0.006f * in.motion);

        // new notes
        const bool jump = tap.peak > env_ * 1.5f + 0.02f;
        onset_ = false;
        if (cool_ > 0) --cool_;
        if (!cool_ && (jump || (voices > lastVoices_ && tap.peak > 0.004f))) { onset_ = true; cool_ = 5; }
        lastVoices_ = voices;
        env_ = std::fmax(tap.peak, env_ * (tap.fresh ? 0.86f : 0.98f));
        if (onset_) {
            ++notes_;
            const float g = 0.35f + 0.65f * level_;
            addWave(in.frame, g, 0);
            const float sec = e.echoShownSec.load(rl);
            if (in.echo > 0.01f && sec > 0.02f)
                for (int i = 1; i <= 5; ++i) {
                    const float gi = g * std::pow(0.35f + 0.5f * in.echo, (float)i);
                    if (gi > 0.06f) addWave(in.frame + (unsigned)std::lround(30.0f * sec * (float)i), gi, i & 1 ? -1 : 1);
                }
        }
        if (in.animated) animate(p);
        if (iris_ > 0) --iris_;
        if (flash_ > 0) --flash_;
    }

    void draw(Canvas& c, const ScopeTap& tap, const ScenePalette& pal) {
        std::memset(ice_, 0, sizeof ice_);
        std::memset(gold_, 0, sizeof gold_);
        drawAurora(tap);
        drawSuns();
        drawPlanet();
        compose(c, pal);
        drawStars(c, pal);
        drawLandmark(c, pal);
        dust_.draw(c, gui::layout::kDisplay, pal.gold[4], pal.gold[1]);
        drawWords(c, pal);
    }

    Landmark landmark() const { return mark_; }
    float sun() const { return sun_; }
    float riser() const { return riser_; }

private:
    struct Star { int x, y; float b, rate, ph; };
    struct Wave { unsigned at = 0; float gain = 0; int side = 0; };

    In in_;
    Star stars_[64];
    Wave waves_[24];
    gui::Particles dust_{48};
    gui::Rng rng_{0x51A7E5u};
    int limb_[W];
    float ice_[H][W], gold_[H][W];
    bool started_ = false, onset_ = false;
    int index_ = -1, voices_ = 0, lastVoices_ = 0, cool_ = 0, iris_ = 0, flash_ = 0, stepAt_ = -1, arpNote_ = -1, rows_ = 64;
    unsigned notes_ = 0, still_ = 0, comet_ = 0;
    Landmark mark_ = Landmark::Tree;
    float level_ = 0, sun_ = 0, env_ = 0, heat_ = 0, high_ = 0, low_ = 0, moon_ = 0, riser_ = -1, bars_ = 0, gate_ = 0;
    float spin_ = 0, sway_ = 0, launch_ = 0, climb_ = 0;

    void addWave(unsigned at, float gain, int side) {
        Wave* w = &waves_[0];
        for (Wave& q : waves_) { if (q.gain <= 0) { w = &q; break; } if (q.at < w->at) w = &q; }
        *w = {at, gain, side};
    }

    void animate(const Patch& p) {
        spin_ += level_ * in_.motion * 0.9f;
        sway_ += 0.03f + 0.12f * in_.motion * level_;
        const int base = Y0 + TOP;
        // sparks, steam, dust, flames
        if (mark_ == Landmark::Crater && onset_)
            for (int i = 0; i < 22; ++i) dust_.spawn({(float)(X0 + CX) + rng_.bi() * 4, (float)base - 1, rng_.bi() * 2.4f, -rng_.range(0.6f, 2.3f), rng_.range(12, 30)});
        if (mark_ == Landmark::Ship && onset_)
            for (int i = 0; i < 15; ++i) dust_.spawn({(float)(X0 + CX - 7 + 7 * (i % 3)) + rng_.bi(), (float)base - 14, 0.25f + rng_.bi() * 0.3f, -rng_.range(0.3f, 0.8f), rng_.range(14, 34)});
        if (mark_ == Landmark::Dish && high_ > 0.1f && rng_.uni() < high_ * 1.2f)
            dust_.spawn({(float)X0 + rng_.uni() * W, (float)Y0 + 1, rng_.bi() * 0.25f, rng_.range(0.3f, 0.7f), rng_.range(20, 44)});
        if (mark_ == Landmark::Rocket) {
            if (riser_ >= 0) {
                launch_ = p.riser == Riser::Fall ? 1.0f - riser_ : riser_;
                rows_ = 64;
                const float y = (float)base - lift();
                for (int i = 0; i < 1 + (int)(launch_ * 3.0f); ++i) dust_.spawn({(float)(X0 + CX) + rng_.bi() * 1.5f, y, rng_.bi() * 0.5f, rng_.range(0.3f, 1.0f), rng_.range(5, 14)});
            } else if (launch_ > 0) {   // the next one comes up out of the ground
                rows_ = launch_ > 0.3f ? 0 : 64;
                launch_ = 0;
            } else if (rows_ < 14 && in_.frame % 3 == 0) ++rows_;
        }
        const bool falls = mark_ == Landmark::Crater;
        dust_.step(falls ? 0.11f : 0.0f, 0.985f);
        // a comet now and then while nothing plays
        still_ = level_ < 0.01f ? still_ + 1 : 0;
        if (comet_) { if (++comet_ > 46) comet_ = 0; }
        else if (still_ > 300 && still_ % 1100 == 320) comet_ = 1;
    }

    float lift() const { return launch_ * 9.0f + 420.0f * std::fmax(0.0f, launch_ - 0.92f); }   // climbs, then is gone at the peak
    float sunY(float s) const { return (float)(TOP + SUN + 1) - s * (float)(TOP + SUN + 1 - 12); }

    void drawAurora(const ScopeTap& tap) {
        for (int x = 0; x < W; ++x) {
            const int d = x < CX ? CX - x : x - CX;
            const float* b = tap.band[x < CX ? 0 : 1];
            const float u = (float)d / (float)CX * (float)(ScopeTap::kBands - 1);
            const int i = (int)u >= ScopeTap::kBands - 1 ? ScopeTap::kBands - 2 : (int)u;
            float v;
            if (in_.modern) {
                v = b[i] + (b[i + 1] - b[i]) * (u - (float)i);
                // folds of the curtain: they drift with MOTION
                v *= 0.84f + 0.16f * std::sin((float)x * 0.43f + 2.2f * std::sin((float)x * 0.071f + sway_) + sway_);
            } else {
                if (d % 4 == 3) continue;       // 1982: plain bars
                v = b[(d / 4) * 4 * (ScopeTap::kBands - 1) / CX];
            }
            const int h = (int)std::lround(v * 23.0f), y0 = limb_[x] - 1;
            for (int k = 0; k < h; ++k) {
                const int y = y0 - k;
                if (y < 0) break;
                const float t = (float)k / (float)h;
                ice_[y][x] = in_.modern ? (0.30f + 0.5f * v) * (1.0f - t) * (1.0f - 0.35f * t) + 0.05f : (k == h - 1 ? 0.75f : 0.36f);
                // HEAT sets the foot of the curtain on fire
                if (heat_ > 0.02f && t < 0.5f) gold_[y][x] = heat_ * v * (0.6f - t * 1.2f);
            }
        }
    }

    void sunDisc(float cy, float gain) {
        const float cx = (float)CX, rHalo = 15.0f + 12.0f * level_ + 8.0f * moon_;
        const float mx = cx + (1.0f - moon_) * 23.0f, my = cy - (1.0f - moon_) * 9.0f;
        const int x0 = (int)(cx - SUN - rHalo), x1 = (int)(cx + SUN + rHalo);
        for (int y = 0; y < H; ++y)
            for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < W; ++x) {
                const float dx = (float)x - cx, dy = (float)y - cy, d = std::sqrt(dx * dx + dy * dy);
                float v;
                if (d <= SUN + 0.3f) {
                    v = 0.98f - 0.10f * (dy / SUN + 1.0f);
                    if (!in_.modern && dy > 0.0f) {   // the sun of 1982 has slits
                        const int k = (int)std::lround(dy);
                        if (k == 1 || k == 4 || k == 6 || k == 8 || k == 9) v = 0.10f;
                    }
                } else {
                    const float t = 1.0f - (d - SUN) / rHalo;
                    if (t <= 0) continue;
                    v = t * t * (0.42f + 0.25f * level_ + 0.45f * moon_);
                }
                if (moon_ > 0.02f) {
                    const float ex = (float)x - mx, ey = (float)y - my, e2 = ex * ex + ey * ey;
                    if (e2 < (SUN - 0.2f) * (SUN - 0.2f)) v = 0.02f;
                }
                gold_[y][x] = std::fmax(gold_[y][x], v * gain);
                if (d <= SUN + 0.3f) ice_[y][x] *= 1.0f - gain;
            }
    }

    void drawSuns() {
        if (mark_ == Landmark::Stairs) {   // endless: one sets (or rises) while the next is on its way
            for (int i = 0; i < 3; ++i) {
                float s = climb_ + (float)i / 3.0f;
                s -= std::floor(s);
                const float g = std::sin(3.14159f * s);
                sunDisc((float)(TOP + SUN) - s * (float)(TOP + SUN * 2), g * g * gui::clamp01(0.15f + level_));
            }
            return;
        }
        sunDisc(sunY(sun_), 1.0f);
    }

    void drawPlanet() {
        for (int x = 0; x < W; ++x) {
            const int d = x < CX ? CX - x : x - CX, y0 = limb_[x];
            for (int y = y0; y < H; ++y) {
                ice_[y][x] = gold_[y][x] = 0;
                // layers of rock, one epoch on top of the other; they turn with MOTION
                const int depth = y - y0;
                if (depth == 3 || depth == 4 || depth == 7 || depth == 11 || depth == 12) {
                    const uint32_t h = (uint32_t)((x + (int)spin_ + depth * 37) >> 2) * 2654435761u ^ (uint32_t)depth * 40503u;
                    if ((h >> 13) % 5u > 1u) ice_[y][x] = 0.24f;
                }
            }
            const float near = 1.0f - (float)d / 52.0f;
            ice_[y0][x] = 0.50f + 0.25f * sun_;
            if (near > 0) {
                gold_[y0][x] = near * (0.35f + 0.65f * sun_);
                if (y0 + 1 < H) gold_[y0 + 1][x] = near * near * 0.5f * (0.3f + sun_);
            }
        }
        for (Wave& w : waves_) {
            if (w.gain <= 0) continue;
            const int age = (int)(in_.frame - w.at);
            if (age < 0) continue;
            const float pos = 8.0f + 3.4f * (float)age;
            if (pos > (float)CX + 4) { w.gain = 0; continue; }
            for (int side = -1; side <= 1; side += 2) {
                if (w.side && w.side != side) continue;
                for (int k = -4; k <= 4; ++k) {
                    const int x = CX + side * (int)(pos + (float)k);
                    if (x < 0 || x >= W) continue;
                    const float a = w.gain * (1.0f - std::fabs((float)k) / 5.0f);
                    const int y = limb_[x];
                    ice_[y][x] += a;
                    for (int j = 1; j <= (int)(4.0f * a); ++j) ice_[y - j][x] += a * 0.6f;
                }
            }
        }
    }

    void compose(Canvas& c, const ScenePalette& pal) {
        static const float bayer[4][4] = {{0.03f, 0.53f, 0.16f, 0.66f}, {0.78f, 0.28f, 0.91f, 0.41f}, {0.22f, 0.72f, 0.09f, 0.59f}, {0.97f, 0.47f, 0.84f, 0.34f}};
        uint32_t gold[5];
        for (int i = 0; i < 5; ++i) gold[i] = i ? gui::mixColour(pal.gold[i], i > 3 ? 0xFFB070 : 0xE0501A, heat_ * 0.75f) : pal.gold[0];
        const float add = (float)flash_ * 0.07f;
        const int ir = iris_ ? (12 - iris_) * 12 + 6 : 1000;
        for (int y = 0; y < H; ++y) {
            uint32_t* px = &c.px[(size_t)(Y0 + y) * (size_t)c.w + X0];
            for (int x = 0; x < W; ++x) {
                const float i = ice_[y][x] + add, g = gold_[y][x] + add;
                if (i <= 0.01f && g <= 0.01f) continue;
                const int dx = x - CX, dy = (y - H / 2) * 3;
                if (dx * dx + dy * dy > ir * ir) continue;
                const float b = bayer[y & 3][x & 3];
                int qi = (int)(i * 4.0f + b), qg = (int)(g * 4.0f + b);
                qi = qi > 4 ? 4 : qi; qg = qg > 4 ? 4 : qg;
                // the warm light covers the cold one where it is stronger
                if (qg > 0 && qg >= qi) px[x] = gold[qg];
                else if (qi > 0) px[x] = pal.ice[qi];
            }
        }
    }

    void drawStars(Canvas& c, const ScenePalette& pal) {
        const int n = 14 + (int)(in_.space * 50.0f);
        for (int i = 0; i < n && i < 64; ++i) {
            const Star& s = stars_[i];
            if (s.y >= limb_[s.x] - 1 || ice_[s.y][s.x] > 0.05f || gold_[s.y][s.x] > 0.05f || iris_) continue;
            float b = s.b * (1.0f - 0.45f * sun_);
            if (in_.animated) b *= 1.0f - (0.2f + 0.7f * in_.shimmer) * (0.5f + 0.5f * std::sin((float)in_.frame * s.rate + s.ph));
            b += in_.shimmer * high_ * 0.5f;
            c.put(X0 + s.x, Y0 + s.y, b < 0.5f ? gui::mixColour(pal.ice[1], pal.ice[2], b * 2.0f) : gui::mixColour(pal.ice[2], pal.ice[4], b * 2.0f - 1.0f));
        }
        if (comet_)
            for (int k = 0; k < 14; ++k) {
                const int x = 200 - (int)comet_ * 4 + k, y = 2 + (int)comet_ / 4 - k / 4;
                if (x >= 0 && x < W && y >= 0) c.put(X0 + x, Y0 + y, gui::mixColour(pal.ice[4], pal.ice[1], (float)k / 13.0f));
            }
    }

    // ---- landmarks. Silhouettes: body dark, edges that see the sky catch the light of the sun
    uint32_t body_ = 0, rim_ = 0, lit_ = 0;

    void block(Canvas& c, int x, int y, int w, int h) {   // display coordinates
        for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) dot(c, x + i, y + j, j == 0 ? rim_ : body_);
    }
    static void dot(Canvas& c, int x, int y, uint32_t col) { if (x >= 0 && x < W && y >= 0 && y < H) c.put(X0 + x, Y0 + y, col); }

    // '#' body, 'a'..'h' a window that lights up with voice 1..8
    void sprite(Canvas& c, const char* const* rows, int n, int x, int bottom, int from = 0, float sway = 0) {
        for (int j = from; j < n; ++j) {
            const int off = sway != 0.0f ? (int)std::lround(sway * (float)(n - j) / (float)n) : 0;
            for (int i = 0; rows[j][i]; ++i) {
                const char ch = rows[j][i];
                if (ch == '.') continue;
                uint32_t col = j == 0 || rows[j - 1][i] == '.' ? rim_ : body_;
                if (ch >= 'a') col = voices_ > ch - 'a' ? lit_ : gui::mixColour(body_, rim_, 0.35f);
                dot(c, x + i + off, bottom - n + 1 + j, col);
            }
        }
    }

    void drawLandmark(Canvas& c, const ScenePalette& pal) {
        if (iris_ > 8) return;
        const float s = mark_ == Landmark::Stairs ? level_ : sun_;
        body_ = gui::mixColour(pal.ice[1], pal.ice[0], 0.45f + 0.5f * s);
        rim_ = gui::mixColour(pal.ice[2], pal.gold[3], s);
        lit_ = pal.gold[4];
        const int g = TOP - 1;   // the row that stands on the planet
        switch (mark_) {
        case Landmark::Tree: {
            static const char* const t[] = {".......##.##.......", ".....#########.....", "...####.#######....", "..#####.##.######..", ".######.#.########.",
                ".####.###.#.######.", "..####.####.#####..", ".####.#.###.####.#.", "...##..####..##....", ".......####........", "........###........",
                "........##.........", "........##.........", "........###........", ".......####........", "......######......."};
            sprite(c, t, 16, CX - 9, g, 0, in_.animated ? 1.6f * in_.motion * level_ * std::sin(sway_ * 1.7f) : 0.0f);
            break;
        }
        case Landmark::Cathedral: {
            static const char* const t[] = {"...#.............#...", "...#.............#...", "..###.....#.....###..", "..###.....#.....###..", ".#####...###...#####.",
                ".#####...###...#####.", ".##b##..#####..##c##.", ".##b##.#######.##c##.", ".##b##############c##.", ".######.#.a.#.######.", ".#######.aaa.#######.",
                ".##d####.aaa.####e##.", ".##d#####.a.#####e##.", ".###################.", ".##f##g##.#.##h##b##.", ".##f##g##.#.##h##b##.", "#####################"};
            sprite(c, t, 17, CX - 10, g);
            break;
        }
        case Landmark::Bridge: bridge(c, g, pal); break;
        case Landmark::Ship: {
            static const char* const t[] = {"..............##.....##.....##............", "..............##.....##.....##............", ".........#....##.....##.....##...#........",
                ".........#....##.....##.....##...#........", "........##########################........", "........#a#b#c#d#e#f#g#h#a#b#c#d##........", "......###############################.....",
                "#...######################################", "##########################################", ".#a##b##c##d##e##f##g##h##a##b##c##d######", "..#######################################.",
                "...#####################################..", "....##################################...."};
            sprite(c, t, 13, CX - 21, g);
            break;
        }
        case Landmark::Crater:
            for (int i = -15; i <= 15; ++i) {
                const int a = i < 0 ? -i : i;
                const int h = a > 9 ? (15 - a) / 2 + 1 : a > 6 ? 2 : 0;
                for (int k = 0; k < h; ++k) dot(c, CX + i, g - k, k == h - 1 ? rim_ : body_);
            }
            if (env_ > 0.02f)   // the trail of what just came down
                for (int k = 0; k < (int)(24.0f * gui::clamp01(env_ * 2.5f)); ++k)
                    dot(c, CX + k * 2, g - k, gui::mixColour(pal.gold[4], pal.gold[1], (float)k / 24.0f));
            break;
        case Landmark::Rocket: {
            static const char* const t[] = {"....#....", "...###...", "...###...", "..#####..", "..##a##..", "..##a##..", "..#####..", "..#####..", "..#####..",
                ".#######.", "##.###.##", "#..###..#"};
            block(c, CX - 8, g, 17, 1);
            const int cut = rows_ < 12 ? 12 - rows_ : 0, up = (int)lift();
            for (int j = 0; j + cut < 12; ++j)
                for (int i = 0; i < 9; ++i) {
                    const char ch = t[j][i];
                    if (ch == '.') continue;
                    dot(c, CX - 4 + i, g - 12 + j + cut - up, ch == 'a' ? (voices_ ? lit_ : rim_) : j == 0 || t[j - 1][i] == '.' || i == 0 || t[j][i - 1] == '.' ? rim_ : body_);
                }
            break;
        }
        case Landmark::Stairs: stairs(c, g); break;
        case Landmark::Monolith: {
            block(c, CX - 5, g - 17, 11, 18);
            for (int j = 1; j < 18; ++j) dot(c, CX - 5, g - 17 + j, gui::mixColour(body_, rim_, 0.6f));
            // something in there wakes up, and looks at you
            const int open = (int)std::lround(3.0f * gui::clamp01(level_ * 1.5f)), ey = g - 10;
            if (open) {
                for (int i = -3; i <= 3; ++i) {
                    const int a = i < 0 ? -i : i, h = a == 3 ? 0 : a == 2 ? (open > 1) : open - 1;
                    for (int k = -h; k <= h; ++k) dot(c, CX + i, ey + k, pal.gold[3]);
                }
                const int look = in_.mouseX < 0 ? 0 : in_.mouseX < (float)CX - 12 ? -2 : in_.mouseX > (float)CX + 12 ? 2 : 0;
                for (int k = -(open - 1); k <= open - 1; ++k) dot(c, CX + look, ey + k, pal.gold[0]);
            }
            break;
        }
        case Landmark::Dish: {
            static const char* const t[] = {"....#................", "...###...............", "..#####.....##.......", "..######...##........", "..#######.##.........",
                "...########..........", "....########.........", ".....#########.......", "......#########......", "........#####........", ".........###.........",
                ".........###.........", "........#####........", "........#.#.#........", ".......##.#.##......."};
            sprite(c, t, 15, CX - 11, g);
            if (high_ > 0.15f) { dot(c, CX + 2, g - 12, lit_); dot(c, CX + 1, g - 12, lit_); }
            break;
        }
        case Landmark::Henge: henge(c, pal); break;
        case Landmark::Clock: {
            static const char* const t[] = {"......#......", "......#......", ".....###.....", "....#####....", "..#########..", "..#########..", "..#########..", "..#########..",
                "..#########..", "..#########..", "..#########..", "..#########..", "..#########..", "...#######...", "...###a###...", "...###a###...", "...##bab##...",
                "...##bab##...", "..#########..", ".###########."};
            sprite(c, t, 20, CX - 6, g);
            // the face: every new note moves the hands on
            const int fy = g - 19 + 8;
            for (int j = -3; j <= 3; ++j) for (int i = -3; i <= 3; ++i) { const int q = i * i + j * j; if (q < 12) dot(c, CX + i, fy + j, q > 7 ? pal.gold[2] : pal.ice[0]); }
            const float a = (float)(notes_ % 12u) * 0.5236f, b = (float)(notes_ / 12u % 12u) * 0.5236f;
            for (int k = 0; k <= 2; ++k) dot(c, CX + (int)std::lround(std::sin(a) * (float)k), fy - (int)std::lround(std::cos(a) * (float)k), lit_);
            dot(c, CX + (int)std::lround(std::sin(b)), fy - (int)std::lround(std::cos(b)), pal.ice[3]);
            break;
        }
        case Landmark::Pyramid: {
            const int up = (int)std::lround(4.0f * low_);
            for (int j = 0; j < 16; ++j) {
                const int hw = (j * 5 + 2) / 4, y = g - 15 + j - (j < 5 ? up + 1 : 0);
                for (int i = -hw; i <= hw; ++i) {
                    uint32_t col = i <= 0 ? gui::mixColour(body_, rim_, 0.22f) : body_;
                    if (i == -hw || i == hw) col = rim_;
                    else if (j >= 5 && j % 3 == 1) col = gui::mixColour(col, pal.ice[0], 0.5f);
                    dot(c, CX + i, y, col);
                }
            }
            if (up > 0) for (int i = -5; i <= 5; ++i) dot(c, CX + i, g - 11, gui::mixColour(pal.gold[4], pal.gold[2], (float)(i < 0 ? -i : i) / 5.0f));
            break;
        }
        }
    }

    void bridge(Canvas& c, int g, const ScenePalette& pal) {
        const int half = 46, tower = 27, deck = g - 3;
        for (int x = -half; x <= half; ++x) { dot(c, CX + x, deck, rim_); dot(c, CX + x, deck + 1, body_); }
        for (int s = -1; s <= 1; s += 2) block(c, CX + s * tower - 1, g - 16, 3, 17);
        // the hangers are strings: each one swings with its part of the spectrum
        for (int x = -half; x <= half; ++x) {
            const int a = x < 0 ? -x : x;
            const float u = a <= tower ? (float)a / (float)tower : 1.0f - (float)(a - tower) / (float)(half - tower);
            const int y = deck - 1 - (int)std::lround(a <= tower ? 1.0f + 11.0f * u * u : 12.0f * u);
            dot(c, CX + x, y, rim_);
            if (a % 4 == 2 && a != tower) {
                const float amp = a * 2 > tower * 3 ? high_ : level_;
                for (int k = y + 1; k < deck; ++k) {
                    const float bow = std::sin(3.14159f * (float)(k - y) / (float)(deck - y));
                    const int off = in_.animated ? (int)std::lround(1.3f * amp * bow * ((in_.frame + (unsigned)a) & 1u ? 1.0f : -1.0f)) : 0;
                    dot(c, CX + x + off, k, gui::mixColour(pal.ice[2], pal.ice[4], amp));
                }
            }
        }
    }

    void stairs(Canvas& c, int g) {
        // the steps move, the climber stays where he is
        const float ph = climb_ * 24.0f;
        const float fr = ph - std::floor(ph);
        const int shift = (int)(fr * 6.0f);
        const int dir = in_.patch->shepDir < 0 ? -1 : 1;
        for (int i = -5; i <= 5; ++i) {
            const int x = CX + i * 6 - shift;
            const int top = g - 7 - i * 2 + (shift * 2 + 3) / 6;
            for (int k = 0; k < 6; ++k) {
                const int px = x + k;
                if (px < CX - 27 || px > CX + 27) continue;
                for (int y = top < 1 ? 1 : top; y <= g; ++y) dot(c, px, y, y == top || (k == 0 && y < top + 2) ? rim_ : body_);
            }
        }
        const int foot = g - 8 + (shift * 2 + 3) / 6 - (shift > 2 ? 2 : 0), leg = level_ > 0.02f && ((int)(ph * 4.0f) & 1);
        // the climber: dark in front of a sun, lit without one
        const auto man = [&](int x, int y) { dot(c, x, y, y >= 0 && y < H && gold_[y][x] > 0.3f ? body_ : lit_); };
        man(CX, foot - 5); man(CX, foot - 4);
        for (int k = 2; k <= 3; ++k) { man(CX, foot - k); man(CX - dir, foot - k); }
        for (int k = 0; k <= 1; ++k) { man(CX - (leg ? 1 : 0), foot - k); if (leg) man(CX + 1, foot - k); }
    }

    void henge(Canvas& c, const ScenePalette& pal) {
        const Patch& p = *in_.patch;
        const int n = p.accLen > 0 && p.accLen <= 16 ? p.accLen : 16, pitch = n > 12 ? 14 : 18;
        for (int i = 0; i < n; ++i) {
            const float a = p.gate ? p.acc[i] : 1.0f;
            const int x = CX + (2 * i - n + 1) * pitch / 2 - 3, h = a <= 0.02f ? 1 : 4 + (int)std::lround(gui::clamp01(a) * 9.0f);
            const int y = limb_[x + 3 < 0 ? 0 : x + 3 >= W ? W - 1 : x + 3] - 1;
            const bool now = i == stepAt_;
            // the stones near the sun are black against it, the far ones catch the aurora
            const float away = gui::clamp01((float)(x + 3 < CX ? CX - x - 3 : x + 3 - CX) / 40.0f);
            const uint32_t stone = gui::mixColour(body_, gui::mixColour(pal.ice[1], pal.ice[2], 0.35f), away), edge = gui::mixColour(rim_, pal.ice[3], away);
            for (int k = 0; k < h; ++k)
                for (int j = 0; j < 7; ++j) {
                    if (k < h - 2 && (j == 0 || j == 6)) continue;   // the capstone is wider than the stone
                    uint32_t col = k == h - 1 ? edge : j == 1 && k < h - 2 ? gui::mixColour(stone, edge, 0.4f) : stone;
                    if (now) col = gui::mixColour(pal.gold[2], pal.gold[4], k == h - 1 ? 1.0f : 0.25f + 0.6f * gate_);
                    dot(c, x + j, y - k, col);
                }
        }
    }

    void words(Canvas& c, const char* t, uint32_t col, const ScenePalette& pal) {
        c.fill(X0, Y0, Canvas::textW(t) + 3, 9, pal.ice[0]);
        c.text(X0 + 1, Y0 + 1, t, col);
    }
    void drawWords(Canvas& c, const ScenePalette& pal) {
        char t[32];
        if (riser_ >= 0) {
            const float left = bars_ * (1.0f - riser_);
            if (riser_ >= 0.995f) std::snprintf(t, sizeof t, in_.patch->riser == Riser::Fall ? "DOWN" : "PEAK");
            else std::snprintf(t, sizeof t, in_.patch->riser == Riser::Fall ? "DOWN IN %.1f BARS" : "PEAK IN %.1f BARS", left);
            words(c, t, riser_ >= 0.995f ? pal.gold[4] : pal.ice[3], pal);
        } else if (arpNote_ >= 0 && arpNote_ < 128) {
            static const char* const nm[12] = {"C", "C\x01", "D", "D\x01", "E", "F", "F\x01", "G", "G\x01", "A", "A\x01", "B"};
            std::snprintf(t, sizeof t, "ARP %s%d", nm[arpNote_ % 12], arpNote_ / 12 - 2);   // C3 = 60, as in the play hints
            words(c, t, pal.ice[3], pal);
        }
    }
};

} // namespace epoch
