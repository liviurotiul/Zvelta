#pragma once
// The forge on Hellforge's screen (GUI thread only). Left: a furnace with a face. The fire in its mouth is the
// output spectrum, its jaws are the chop gate, its eyes the feedback loop. Right: a blade under a power hammer. The
// blade is the output waveform, its colour the level, every note-on is a hammer blow, and the 16 marks at the bottom
// are the pattern that is playing.
// step() runs once per frame, draw() only paints. No clock, no allocation, no rand(): screenshots repeat.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "gui/pixel_gui.h"

namespace hf {

// iron that heats up: 0 = black, 0.3 = dull red, 0.6 = orange, 1 = white
inline uint32_t heatColour(float t) {
    struct Stop { float at; uint32_t col; };
    static const Stop s[] = {{0.0f, 0x160504}, {0.18f, 0x5A120A}, {0.38f, 0xC4261A}, {0.55f, 0xFF4A22}, {0.72f, 0xFF8A2C}, {0.87f, 0xFFC45A}, {1.0f, 0xFFF2CC}};
    if (!(t > 0.0f)) return s[0].col;
    for (int i = 1; i < 7; ++i)
        if (t <= s[i].at) return gui::mixColour(s[i - 1].col, s[i].col, (t - s[i - 1].at) / (s[i].at - s[i - 1].at));
    return s[6].col;
}

class Forge {
public:
    static constexpr int kBands = 48, kWave = 92;
    enum Pattern { PT_NONE, PT_CHOP, PT_STUTTER, PT_PEDAL, PT_VOWEL };

    struct In {
        float band[kBands] = {};       // spectrum, 0..1
        float wave[kWave] = {};        // about three periods of the output, -1..1
        float level = 0;               // loudness, 0..1
        float gate = 1;                // chop gate, 1 = open
        float howl = 0;                // feedback at the output, 0..1
        float hit = 0;                 // velocity of a note that started since the last frame, 0 = none
        int pattern = PT_NONE, step = -1;   // step -1 = not running
        float mark[16] = {};           // height of the pattern marks, 0..1
        bool motion = true;            // decorative movement allowed
    };

    // the parts of the picture, for tooltips
    static gui::Rect furnace() { return {28, 48, 142, 87}; }
    static gui::Rect mouth() { return {kFaceX - kMouthW, 60, kFaceX + kMouthW - 1, 87}; }   // 40 Hz .. 16 kHz
    static gui::Rect smithy() { return {146, 48, 263, 81}; }
    static gui::Rect marks() { return {146, 82, 263, 87}; }

    Forge() : sparks_(72) {
        // tileable value noise for the flames
        gui::Rng rng(666);
        float g[16][16];
        for (auto& row : g) for (float& v : row) v = rng.bi();
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                const float fx = gui::easeInOut((float)(x & 3) * 0.25f), fy = gui::easeInOut((float)(y & 3) * 0.25f);
                const int x0 = x >> 2, y0 = y >> 2, x1 = (x0 + 1) & 15, y1 = (y0 + 1) & 15;
                const float a = g[y0][x0] + (g[y0][x1] - g[y0][x0]) * fx, b = g[y1][x0] + (g[y1][x1] - g[y1][x0]) * fx;
                noise_[y][x] = a + (b - a) * fy;
            }
        buildFace();
    }

    void poke() { poke_ = 14; }

    // temperature of the iron, 0..1: follows the level quickly up and slowly down
    float heat() const { return heat_; }

    void step(const In& in, bool first) {
        in_ = in;
        ++t_;
        heat_ = first ? in.level : gui::approach(heat_, in.level, in.level > heat_ ? 0.22f : 0.022f);
        live_ = first ? (in.level > 0.02f ? 1.0f : 0.0f) : gui::approach(live_, in.level > 0.02f ? 1.0f : 0.0f, 0.3f);
        if (in.level > 0.02f || in.hit > 0) quiet_ = 0;
        else if (quiet_ < 100000) ++quiet_;
        if (first && in.level <= 0.02f) quiet_ = kSleep;   // (it wakes up with the first note)

        // jaws: shut with the gate at once, open a little slower so that short steps can be seen
        const float shut = poke_ > 0 ? (poke_ > 9 || (poke_ > 3 && poke_ < 7) ? 1.0f : 0.1f) : 1.0f - in.gate;
        if (poke_ > 0) --poke_;
        jaw_ = first || shut > jaw_ ? shut : jaw_ + (shut - jaw_) * 0.55f;

        // eyes: shut when it sleeps, wide when it feeds back
        howl_ = first ? in.howl : gui::approach(howl_, in.howl, in.howl > howl_ ? 0.5f : 0.12f);
        float open = quiet_ >= kSleep ? 0.0f : 0.62f + 0.38f * gui::clamp01(howl_ * 1.6f);
        if (quiet_ >= kSleep && in.motion) {   // now and then it checks with one eye
            const int k = (quiet_ - kSleep) % 540;
            peek_ = k > 480 && k < 516 ? 0.45f : 0.0f;
        } else peek_ = 0;
        if (in.motion && open > 0 && howl_ < 0.2f && (t_ % 157) < 3) open = 0.1f;   // blink
        eye_ = first ? open : gui::approach(eye_, open, 0.45f);

        // hammer: down with the note (it cannot come earlier), then back up
        if (in.hit > 0) { blow_ = 1.0f; force_ = in.hit; }
        else if (blow_ > 0) blow_ = std::max(0.0f, blow_ - 0.13f);
        shake_ = in.hit > 0.8f && in.motion ? 2 : std::max(0, shake_ - 1);

        // the blade: rests on the anvil, lifts while it rings; heat spreads and is lost
        lift_ = first ? live_ : gui::approach(lift_, live_, 0.35f);
        float n[kWave];
        const float room = 0.10f + 0.68f * in.level;
        for (int x = 0; x < kWave; ++x) {
            const float l = temp_[std::max(0, x - 1)], r = temp_[std::min(kWave - 1, x + 1)];
            n[x] = temp_[x] + 0.30f * (l + r - 2.0f * temp_[x]);
            n[x] += (room - n[x]) * (room > n[x] ? 0.20f : 0.035f);
            if (first) n[x] = room;
            if (in.hit > 0) {
                const float d = (float)(x - (kRamX - kBladeX)) / 13.0f;
                n[x] = std::min(1.0f, n[x] + (0.25f + 0.45f * in.hit) * std::exp(-d * d));
            }
        }
        std::copy(n, n + kWave, temp_);

        trail_.resize(kWave, 24);
        trail_.decay(0.62f);
        int py = -1;
        for (int x = 0; x < kWave; ++x) {   // hilt and tip hold still
            const float hold = std::min(1.0f, std::min((float)x / 3.0f, (float)(kWave - 1 - x) / 7.0f));
            const int y = 12 - (int)std::lround(in.wave[x] * hold * 9.5f * lift_);
            y0_[x] = (int8_t)(py < 0 ? y : std::min(y, py));
            y1_[x] = (int8_t)(py < 0 ? y : std::max(y, py));
            if (lift_ > 0.3f) trail_.vline(x, y0_[x], y1_[x], 120);
            py = y;
        }

        if (in.motion) {
            if (in.hit > 0) {
                const int count = 5 + (int)(26.0f * in.hit * in.hit);
                for (int i = 0; i < count; ++i) {
                    const float side = rng_.bi(), up = rng_.uni();
                    sparks_.spawn({(float)kRamX + side * 9.0f, (float)bladeY() - 1.0f, side * (1.0f + 2.4f * in.hit) + rng_.bi() * 0.4f,
                                   -0.4f - 2.1f * up * in.hit, 9.0f + 15.0f * rng_.uni()});
                }
            }
            // embers over a hot fire
            if (rng_.uni() < 0.5f * heat_ && jaw_ < 0.5f)
                sparks_.spawn({(float)kFaceX + 84.0f * rng_.uni() - 42.0f, 80.0f, 0.3f * rng_.bi(), -0.9f - 0.5f * rng_.uni(), 16.0f + 14.0f * rng_.uni()});
        } else sparks_.clear();
        sparks_.step(0.10f, 0.985f);
    }

    void draw(gui::Canvas& c, const gui::CrtStyle& s) const {
        drawFurnace(c);
        drawSmithy(c, s);
        sparks_.each([&](const gui::Particle& p) {
            const int x = (int)std::floor(p.x), y = (int)std::floor(p.y);
            const float left = p.life / (p.age + p.life);
            if (gui::layout::kDisplay.contains(x, y)) c.put(x, y, heatColour(0.30f + 0.70f * left));
        });
    }

private:
    static constexpr int kFaceX = 85, kFaceTop = 48, kFaceW = 57;       // centre column, first row, half width
    static constexpr int kMouthW = 48;                                  // half width of the mouth: 2 px per band
    static constexpr int kBladeX = 150, kRamX = 203, kAnvilY = 71;      // tip of the blade, hammer, face of the anvil
    static constexpr int kSleep = 300;                                  // frames of silence until it dozes off

    float noise_[64][64];
    uint8_t face_[40][2 * kFaceW + 1] = {};   // 0 = not iron, else brightness
    In in_;
    unsigned t_ = 0;
    int quiet_ = 0, poke_ = 0, shake_ = 0;
    float heat_ = 0, live_ = 0, jaw_ = 0, eye_ = 0, peek_ = 0, howl_ = 0, blow_ = 0, force_ = 0, lift_ = 0;
    float temp_[kWave] = {};
    int8_t y0_[kWave] = {}, y1_[kWave] = {};
    gui::Phosphor trail_;
    gui::Particles sparks_;
    gui::Rng rng_{0xF0463u};

    int bladeY() const { return (int)std::lround(69.0f - 7.0f * lift_); }   // centre line
    static int lip(int dx) { return 60 - (dx * dx) * 5 / (kMouthW * kMouthW); }   // grins at the corners

    // ---------------------------------------------------------------- furnace
    void buildFace() {
        for (int y = 0; y < 40; ++y)
            for (int x = -kFaceW; x <= kFaceW; ++x) {
                const int ax = std::abs(x), sy = kFaceTop + y;
                int v = 0;
                // skull plate over the mouth, jaw plates beside it
                const float top = 48.3f + 7.5f * std::pow((float)ax / 45.0f, 3.0f);
                if (ax <= 45 && (float)sy >= top && sy < lip(x) + 1) v = 84 - ax / 3 + (sy - 48) * 2;
                if (ax >= 46 && ax <= 53 && sy >= 57 + (ax - 46) / 2 && sy <= 87 - (53 - ax) / 4) v = 66 - (ax - 46) * 4;
                if (v > 0) {
                    v += (int)(noise_[(sy * 3) & 63][(ax * 2) & 63] * 9.0f);
                    // edges catch the light
                    if (ax <= 45 && (float)(sy - 1) < top + 0.01f) v = 140;
                    if (ax == 53 || (ax >= 46 && ax <= 53 && sy == 57 + (ax - 46) / 2)) v = 120;
                    // brow ridges, falling towards the nose
                    const int brow = 53 - (ax - 10) / 5;
                    if (ax >= 8 && ax <= 31 && (sy == brow - 2 || sy == brow - 1)) v = sy == brow - 2 ? 210 : 40;
                    // nostrils
                    if ((ax == 2 || ax == 3) && sy >= 56 && sy <= 57) v = 8;
                }
                face_[y][x + kFaceW] = (uint8_t)std::max(0, std::min(255, v));
            }
        // horns: out from the temples, then up
        for (int i = 0; i <= 60; ++i) {
            const float k = (float)i / 60.0f, a = 0.15f + 1.35f * k;
            const float hx = 37.0f + 17.0f * std::sin(a), hy = 48.5f + 7.5f * std::cos(a * 1.12f), r = 3.0f * (1.0f - k) + 0.4f;
            for (int y = 0; y < 14; ++y)
                for (int x = 0; x <= kFaceW; ++x) {
                    const float dx = (float)x - hx, dy = (float)(kFaceTop + y) - hy;
                    if (dx * dx + dy * dy > r * r + 0.3f) continue;
                    const int ring = (i / 7) & 1, v = (dy < -0.3f ? 176 : 112) - ring * 34;
                    face_[y][kFaceW + x] = face_[y][kFaceW - x] = (uint8_t)v;
                }
        }
    }

    // the sliding part of a jaw: ribbed iron, in the shadow where it leaves its guide
    static uint32_t plate(int dx, int deep) {
        const uint32_t rib = ((dx + 48) % 8 == 0) ? 0x6A2014 : ((dx + 48) % 8 == 1) ? 0x240A07 : 0x40140D;
        return gui::mixColour(0x140504, rib, gui::clamp01(0.25f + 0.2f * (float)deep));
    }
    float height(int col) const {   // flame height in pixels at mouth column 0..95
        const float pos = ((float)col - 0.5f) * 0.5f;
        const int b = std::max(0, std::min(kBands - 2, (int)std::floor(pos)));
        const float f = gui::clamp01(pos - (float)b);
        return 26.0f * (in_.band[b] + (in_.band[b + 1] - in_.band[b]) * f);
    }

    void tooth(gui::Canvas& c, int cx, int root, int dir, int w, int len, float glow) const {   // dir 1 = hangs, -1 = stands
        const uint32_t body = gui::mixColour(0x2A0C08, 0x6A1C10, glow), rim = gui::mixColour(0x7A2014, 0xFF9A50, glow);
        for (int k = 0; k < len; ++k) {
            const int half = (w * (len - k) + len / 2) / (2 * len), y = root + dir * k;
            for (int x = -half; x <= half; ++x) {
                if (y > 87 || y < 48) continue;
                c.put(cx + x, y, x == -half || x == half || k == len - 1 ? rim : body);
            }
        }
    }

    void drawFurnace(gui::Canvas& c) const {
        const float t = in_.motion ? (float)t_ : 0.0f;
        const int drop = (int)std::lround(jaw_ * 10.0f);
        // the mouth: fire, or what glows when it is out
        const int up1 = (int)(t * 1.5f), up2 = (int)(t * 0.8f);
        for (int col = 0; col < 2 * kMouthW; ++col) {
            const int dx = col - kMouthW, x = kFaceX + dx, top = lip(dx) + 1;
            const float h = height(col);
            for (int y = top; y <= 87; ++y) {
                const float up = (float)(87 - y);
                const float n = 0.65f * noise_[(y * 2 + up1 * 2) & 63][(x * 2) & 63] + 0.35f * noise_[(y + up2) & 63][(x * 3 + 17) & 63];
                float v = (h + n * (1.5f + 0.30f * h) - up) / (5.0f + 0.35f * h);   // 0 at the tip
                v = v > 0 ? 0.30f + (0.34f + 0.26f * heat_) * std::min(1.0f, v) : 0.0f;
                // coals
                if (up < 2.5f + 1.5f * n) v = std::max(v, 0.17f + 0.30f * heat_ + 0.07f * noise_[(int)(t * 0.12f) & 63][(x * 3) & 63] + 0.05f * n);
                if (v <= 0) v = 0.02f + 0.13f * heat_ * (1.0f - up / 34.0f);
                c.put(x, y, heatColour(v));
            }
        }
        // the face, lit from below by its own fire
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x <= 2 * kFaceW; ++x) {
                const int v = face_[y][x];
                if (!v) continue;
                const float lit = heat_ * gui::clamp01((float)(y - 1) / 12.0f);
                c.put(kFaceX - kFaceW + x, kFaceTop + y, gui::mixColour(gui::mixColour(0x0E0403, 0x8E2A1C, (float)v / 255.0f), 0xFF5A24, 0.24f * lit * (0.4f + (float)v / 160.0f)));
            }
        // upper jaw: comes down with the gate
        if (drop > 0)
            for (int dx = -kMouthW; dx < kMouthW; ++dx)
                for (int y = lip(dx) + 1; y <= lip(dx) + drop; ++y) c.put(kFaceX + dx, y, plate(dx, y - lip(dx)));
        const float glow = gui::clamp01(0.10f + 0.75f * heat_);
        for (int dx = -kMouthW; dx < kMouthW; ++dx) c.put(kFaceX + dx, lip(dx) + drop, gui::mixColour(0x5A160C, 0xFF7A38, glow));   // gum line
        static const int8_t up[5][3] = {{4, 5, 4}, {13, 6, 9}, {23, 5, 6}, {32, 5, 5}, {40, 4, 4}};   // offset, width, length
        static const int8_t lo[4][3] = {{8, 5, 4}, {18, 6, 6}, {28, 4, 4}, {36, 4, 3}};
        for (const auto& k : up)
            for (int side : {-1, 1}) tooth(c, kFaceX + side * k[0], lip(k[0]) + drop, 1, k[1], k[2] + drop / 3, glow);
        const int rise = (int)std::lround(jaw_ * 10.0f);
        for (int y = 88 - rise; y <= 87; ++y)
            for (int dx = -kMouthW; dx < kMouthW; ++dx) c.put(kFaceX + dx, y, y == 88 - rise ? gui::mixColour(0x5A160C, 0xFF7A38, glow) : plate(dx, y - 87 + rise));
        for (const auto& k : lo)
            for (int side : {-1, 1}) tooth(c, kFaceX + side * k[0], 87 - rise, -1, k[1], k[2], glow);
        drawEye(c, -1);
        drawEye(c, 1);
    }

    void drawEye(gui::Canvas& c, int side) const {
        const float open = std::max(eye_, side > 0 ? peek_ : 0.0f), hot = gui::clamp01(howl_ * 1.4f);
        const uint32_t white = heatColour(0.60f + 0.40f * hot), rim = heatColour(0.34f + 0.3f * hot);
        for (int u = -6; u <= 6; ++u) {   // u grows away from the nose
            const int x = kFaceX + side * (20 + u);
            const float line = 55.0f - 0.24f * (float)(u + 6);
            const float h = open * 4.4f * (1.0f - (float)(u * u) / 42.0f);
            c.put(x, (int)std::lround(line), open > 0.05f ? rim : 0x160504);
            for (int y = (int)std::lround(line - h * 0.75f); y <= (int)std::lround(line + h * 0.25f); ++y)
                if (h > 0.8f) c.put(x, y, white);
        }
        if (open > 0.4f && hot < 0.75f)   // slit pupils, on the work
            for (int y = 52; y <= 55; ++y) c.put(kFaceX + side * 20 + 1, y, 0x2A0806);
    }

    // ---------------------------------------------------------------- hammer, blade, anvil
    void drawSmithy(gui::Canvas& c, const gui::CrtStyle& s) const {
        const int dy = shake_ > 0 ? 1 : 0, by = bladeY() + dy;
        const float ham = gui::easeOutCubic(blow_);
        const float glow = temp_[kRamX - kBladeX];
        // glow of the fire on the floor and of the blade on the anvil
        for (int x = 146; x <= 263; ++x) if (x & 1) c.put(x, 81, s.faint);

        // anvil: face with the horn to the left, waist, foot
        const int ay = kAnvilY + dy;
        for (int y = 0; y < 10; ++y) {
            int x0, x1;
            if (y < 4) { x0 = 168 + y * y - (y == 0 ? 11 : y == 1 ? 9 : y == 2 ? 5 : 0); x1 = 243 - (y == 3 ? 2 : 0); }
            else if (y < 7) { x0 = 187 + (y == 4 ? -3 : 0); x1 = 226 - (y == 4 ? -3 : 0); }
            else { x0 = 183 - (y - 7) * 3; x1 = 230 + (y - 7) * 3; }
            for (int x = x0; x <= x1; ++x) {
                const float near = gui::clamp01(1.0f - std::fabs((float)(x - kRamX)) / 40.0f);
                const bool edge = y == 0 || (y == 7);
                uint32_t col = gui::mixColour(0x2C0D09, 0x4E1810, (float)(9 - y) / 9.0f);
                if (edge) col = gui::mixColour(0x7C2216, 0xFFB070, gui::clamp01(glow * near * 1.1f - 0.15f));
                else if (y < 4) col = gui::mixColour(col, 0xC4301C, 0.5f * near * glow * (1.0f - 0.25f * (float)y));
                if (x == x0 || x == x1) col = gui::mixColour(col, 0x7C2216, 0.7f);
                c.put(x, ay + y, col);
            }
        }

        // power hammer: rod from the ceiling, ram with a hot face
        const int bottom = 51 + (int)std::lround(ham * (float)(by - 2 - 51) * (0.72f + 0.28f * force_));
        for (int y = 48; y < bottom - 6; ++y)
            for (int x = -4; x <= 4; ++x) c.put(kRamX + x, y, std::abs(x) == 4 ? 0x4A1610 : x == -1 ? 0x8C2A1C : 0x2C0D09);
        for (int y = std::max(48, bottom - 7); y <= bottom; ++y)
            for (int x = -13; x <= 13; ++x) {
                const int ax = std::abs(x);
                if ((y == bottom - 7 || y == bottom) && ax > 11) continue;
                uint32_t col = y == bottom - 7 ? 0xA83822 : y == bottom ? heatColour(0.24f + 0.62f * std::max(blow_ * force_, 0.4f * glow)) : ax == 13 ? 0x7C2216 : 0x40140D;
                if (y == bottom - 4 && (ax == 10)) col = 0x9C3420;   // bolts
                c.put(kRamX + x, y, col);
            }

        // the blade
        const float ring = lift_;
        trail_.draw(c, kBladeX, by - 12, s, 20);
        for (int x = 0; x < kWave; ++x) {
            const uint32_t col = heatColour(0.24f + 0.76f * temp_[x]);
            const int a = by - 12 + y0_[x], b = by - 12 + y1_[x];
            for (int y = std::max(49, a); y <= std::min(81, b); ++y) c.put(kBladeX + x, y, col);
            if (ring < 0.6f) {   // at rest it is a sword: edge, fuller, edge
                const uint32_t edge = heatColour(0.36f + 0.6f * temp_[x]), flat = heatColour(0.16f + 0.6f * temp_[x]);
                if (x > 3) { c.put(kBladeX + x, by, x < 10 ? edge : flat); c.put(kBladeX + x, by + 1, edge); }
                if (x > 9) c.put(kBladeX + x, by - 1, edge);
            } else if (b == a && x > 1) c.put(kBladeX + x, b + 1, heatColour(0.10f + 0.5f * temp_[x]));   // some body for flat parts
        }
        // hilt
        const int hx = kBladeX + kWave;
        for (int y = -4; y <= 4; ++y) { c.put(hx, by + y, 0xD02A1A); c.put(hx + 1, by + y, 0x6A1A10); }
        for (int x = 2; x < 13; ++x)
            for (int y = -1; y <= 1; ++y) c.put(hx + x, by + y, (x + y) % 3 == 0 ? 0x4A140C : 0xA02A1A);
        for (int x = 13; x < 16; ++x)
            for (int y = -2; y <= 2; ++y) if (x == 14 || std::abs(y) < 2) c.put(hx + x, by + y, 0xD02A1A);

        // the pattern: 16 marks on the floor
        if (in_.pattern == PT_NONE) return;
        for (int i = 0; i < 16; ++i) {
            const int x = 149 + i * 7, h = (int)std::lround(in_.mark[i] * 4.0f);
            const bool now = i == in_.step;
            for (int y = 0; y < 5; ++y)
                for (int k = 0; k < 5; ++k) {
                    if (y > h && !(y == 0)) continue;
                    if (y == 0 && h == 0 && !now && (k == 0 || k == 4)) continue;
                    c.put(x + k, 87 - y, now ? s.bright : h > 0 ? 0x9A2214 : s.faint);
                }
            if (now) c.hline(x, x + 4, 87 - std::max(h, 0), 0xFFC45A);
        }
    }
};

} // namespace hf
