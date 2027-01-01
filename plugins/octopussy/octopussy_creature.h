#pragma once
// The octopus of the editor (GUI thread only): eight arms for the eight octaves from 20 Hz to 5 kHz. The arms are
// the level display of the two voices; the rest of the animal shows what the engine is doing.
// step() runs once per frame, draw() only paints. No clock, no allocation, no rand(): screenshots repeat.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "gui/pixel_gui.h"

namespace octo {

// One tentacle: centre line with radius, filled by the owner, painted with outline, light side and suckers.
struct Limb {
    static constexpr int kMax = 256;
    struct P { float x, y, r; };
    P p[kMax];
    int n = 0;
    void clear() { n = 0; }
    void add(float x, float y, float r) { if (n < kMax) p[n++] = {x, y, r}; }

    struct Look { uint32_t outline, dark, body, light, sucker; };
    // side: on which side of the line (seen in its direction) the suckers sit, +1 or -1. clip: nothing outside.
    void paint(gui::Canvas& c, const gui::Rect& clip, const Look& k, float side, int first = 0) const {
        for (int i = first; i < n; ++i) stamp(c, clip, p[i].x, p[i].y, p[i].r + 1.f, k.outline);
        for (int i = first; i < n; ++i) stamp(c, clip, p[i].x, p[i].y, p[i].r, k.dark);
        for (int i = first; i < n; ++i) stamp(c, clip, p[i].x - 0.35f, p[i].y - 0.35f, p[i].r * 0.72f, k.body);
        float since = 0.f;
        for (int i = std::max(first, 1); i < n; ++i) {
            const float dx = p[i].x - p[i - 1].x, dy = p[i].y - p[i - 1].y, len = std::sqrt(dx * dx + dy * dy) + 1e-6f;
            const float nx = -dy / len, ny = dx / len, r = p[i].r;
            // light falls from the upper left
            const float up = -(nx * 0.6f + ny * 0.8f) > 0.f ? 1.f : -1.f;
            if (r > 1.2f) put(c, clip, p[i].x + nx * up * r * 0.6f, p[i].y + ny * up * r * 0.6f, k.light);
            since += len;
            if (since >= 2.2f + r * 1.1f) {
                since = 0.f;
                const float d = side * r * 0.55f;
                put(c, clip, p[i].x + nx * d, p[i].y + ny * d, k.sucker);
                if (r > 3.4f) { // big enough for a cup with a hole
                    const int X = (int)std::floor(p[i].x + nx * d + 0.5f), Y = (int)std::floor(p[i].y + ny * d + 0.5f);
                    for (int yy = -1; yy <= 1; ++yy) for (int xx = -1; xx <= 1; ++xx)
                        if ((xx || yy) && clip.contains(X + xx, Y + yy)) c.put(X + xx, Y + yy, k.sucker);
                    if (clip.contains(X, Y)) c.put(X, Y, k.dark);
                }
            }
        }
    }

private:
    static void put(gui::Canvas& c, const gui::Rect& clip, float x, float y, uint32_t col) {
        const int X = (int)std::floor(x + 0.5f), Y = (int)std::floor(y + 0.5f);
        if (clip.contains(X, Y)) c.put(X, Y, col);
    }
    static void stamp(gui::Canvas& c, const gui::Rect& clip, float x, float y, float r, uint32_t col) {
        const int x0 = std::max(clip.x0, (int)std::ceil(x - r)), x1 = std::min(clip.x1, (int)std::floor(x + r));
        const int y0 = std::max(clip.y0, (int)std::ceil(y - r)), y1 = std::min(clip.y1, (int)std::floor(y + r));
        if (r < 0.75f) { put(c, clip, x, y, col); return; }
        for (int yy = y0; yy <= y1; ++yy)
            for (int xx = x0; xx <= x1; ++xx)
                if (((float)xx - x) * ((float)xx - x) + ((float)yy - y) * ((float)yy - y) <= r * r) c.put(xx, yy, col);
    }
};

class Creature {
public:
    static constexpr int kArms = 8;

    struct In {
        float level[kArms] = {};   // 0..1, both voices in this band
        float share2[kArms] = {};  // 0..1, how much of it is the -2 voice
        bool heard = false;        // a pick was just detected: its octave sounds in kLead frames
        bool sleepy = false;       // nothing to do at all (no input)
        float gate = 1.f;          // 0 = the gate mutes the octave
        float punch = 0.4f, grit = 0.f;
        bool legato = false, stereo = false;
        bool over = false;         // the output went over 0 dBFS
        bool look = false;         // look at (lookX, lookY) instead of at the loudest arm
        float lookX = 0, lookY = 0;
        bool motion = true;        // Editor::animated()
    };
    // The detector reports a pick about 125 ms before its octave is heard: the animal ducks first, then strikes.
    static constexpr int kLead = 4;

    Creature() : ink_(56), bubbles_(20) {}

    void place(const gui::Rect& r) { box_ = r; cx_ = (r.x0 + r.x1 + 1) / 2; }
    static float armX(const gui::Rect& r, int b) { return (float)r.x0 + (float)(r.x1 - r.x0 + 1) * ((float)b + 0.5f) / kArms; }
    bool hit(int x, int y) const { return std::abs(x - cx_) <= 14 && y >= box_.y0 + 2 && y <= box_.y0 + 28; }

    // a click: it flinches and inks. Every eighth one (it has eight arms) it takes up or puts away its guitar.
    void poke() {
        scare_ = 14;
        idle_ = 0;
        const bool eighth = ++pokes_ % kArms == 0;
        if (eighth) guitar_ = !guitar_;
        squirt(eighth ? 48 : 14);
        jump_ -= 1.6f;
    }
    bool playsGuitar() const { return guitar_; }
    bool asleep() const { return idle_ > kSleep; }
    bool struck() const { return struck_; }  // this frame

    void step(const In& in, bool first) {
        in_ = in;
        ++f_;
        const bool strike = (queue_ & 1) != 0;
        queue_ >>= 1;
        if (in.heard) queue_ |= 1u << (kLead - 1);
        struck_ = strike;
        float top = 0.f, sum = 0.f;
        int loudest = 3;
        for (int b = 0; b < kArms; ++b) {
            // PUNCH: arms snap up. LEGATO: they flow.
            const float t = in.level[b], up = in.legato ? 0.28f : 0.45f + 0.5f * in.punch, down = in.legato ? 0.09f : 0.17f;
            if (strike && in.motion) kick_[b] = t * (0.06f + 0.20f * in.punch) * (in.legato ? 0.4f : 1.f);
            arm_[b] = first ? t : gui::approach(arm_[b], t, t > arm_[b] ? up : down);
            mag_[b] = first ? in.share2[b] : gui::approach(mag_[b], t > 0.02f ? in.share2[b] : mag_[b], 0.3f);
            kick_[b] *= 0.72f;
            if (arm_[b] > top) { top = arm_[b]; loudest = b; }
            sum += arm_[b] * mag_[b];
        }
        float w = 0.f;
        for (float a : arm_) w += a;
        blush_ = first ? (w > 0.05f ? sum / w : 0.f) : gui::approach(blush_, w > 0.05f ? sum / w : 0.f, 0.12f);
        rage_ = in.over ? 1.f : std::max(0.f, rage_ - 0.035f);
        hide_ = first ? 1.f - in.gate : gui::approach(hide_, 1.f - in.gate, in.gate > 0.5f ? 0.45f : 0.10f);
        slow_ += (top - slow_) * 0.04f;

        // body: a damped spring. It ducks while it waits for a pick it already knows about, and jumps when it sounds.
        const bool waiting = queue_ != 0;
        const float rest = waiting ? -2.2f : 0.f;
        if (strike) jump_ += 1.1f + 1.6f * top * (0.5f + in.punch);
        jump_ += (rest - body_) * 0.32f;
        jump_ *= 0.70f;
        body_ += jump_;
        body_ = std::min(3.5f, std::max(-4.f, body_));
        if (!in.motion) body_ = jump_ = 0.f;

        // eyes
        if (scare_ > 0) --scare_;
        const float wantOpen = asleep() ? 0.f : scare_ > 0 || waiting ? 1.f : hide_ > 0.5f ? 0.55f : 0.85f;
        lid_ = first ? wantOpen : gui::approach(lid_, wantOpen, wantOpen > lid_ ? 0.7f : 0.25f);
        if (blink_ > 0) --blink_;
        else if (in.motion && (gui::Rng(f_ * 2654435761u + 17u).next() >> 8) % 110 == 0) blink_ = 4;
        wide_ = std::max(waiting || scare_ > 0 ? 1.f : 0.f, wide_ * 0.86f);
        float lx = 0.f, ly = 0.f;
        if (in.look) { lx = (in.lookX - (float)cx_) / 60.f; ly = (in.lookY - (float)(box_.y0 + 18)) / 40.f; }
        else if (top > 0.06f) { lx = (armX(box_, loudest) - (float)cx_) / 50.f; ly = 0.3f - top * 0.9f; }
        lx = std::min(1.f, std::max(-1.f, lx));
        ly = std::min(1.f, std::max(-1.f, ly));
        lookX_ = first ? lx : gui::approach(lookX_, lx, 0.35f);
        lookY_ = first ? ly : gui::approach(lookY_, ly, 0.35f);

        idle_ = in.sleepy ? std::min(idle_ + 1, 1 << 20) : 0;

        // one bubble per pick, from the arm that plays it; ink only for hits that stand out, or an overload
        if (in.motion) {
            gui::Rng rng(f_ * 747796405u + 5u);
            if (strike) bubbles_.spawn({armX(box_, loudest) + rng.bi() * 3.f, (float)box_.y1 - 6.f - arm_[loudest] * 28.f, rng.bi() * 0.12f, -0.35f - rng.uni() * 0.3f, 60.f});
            if (asleep() && f_ % 80 == 0) bubbles_.spawn({(float)cx_ + 9.f, (float)box_.y0 + 14.f, 0.10f, -0.25f, 60.f});
            if (inkWait_ > 0) --inkWait_;
            if (inkWait_ == 0 && ((strike && top > 0.72f && top - slow_ > 0.22f) || (in.over && rage_ > 0.99f))) { squirt(16); inkWait_ = 24; }
            ink_.step(0.012f, 0.90f);
            bubbles_.step(-0.004f, 0.995f);
        } else {
            ink_.clear();
            bubbles_.clear();
        }
    }

    void draw(gui::Canvas& c, const gui::CrtStyle& s, uint32_t magenta) {
        const uint32_t cream = 0xFFEBBE, red = 0xFF3A4A;
        const float sleep = asleep() ? 1.f : 0.f;
        // ---- arms, the outer ones first: they run behind the others
        const float ph = in_.motion ? (float)f_ * (in_.legato ? 0.055f : 0.085f) : 0.f;
        for (int rank = 3; rank >= 0; --rank)
            for (int sd = -1; sd <= 1; sd += 2) {
                const int b = sd < 0 ? 3 - rank : 4 + rank;
                const float h = std::min(1.f, arm_[b] + kick_[b]);
                buildArm(rank, sd, armX(box_, b) + (rank == 0 ? 2.5f * (float)sd : 0.f), h, ph + (float)b * 1.7f);
                const uint32_t hue = gui::mixColour(s.bright, magenta, mag_[b]);
                const float lit = std::min(1.f, 0.42f + h * 1.05f) * (1.f - 0.62f * hide_) * (1.f - 0.35f * sleep);
                Limb::Look k;
                k.outline = s.screen;
                k.dark = gui::mixColour(s.screen, hue, 0.38f * lit + 0.05f);
                k.body = gui::mixColour(s.screen, hue, 0.66f * lit + 0.06f);
                k.light = gui::mixColour(s.screen, hue, 0.95f * lit + 0.05f);
                k.sucker = gui::mixColour(s.screen, gui::mixColour(hue, cream, 0.75f), std::min(1.f, 1.05f * lit));
                limb_.paint(c, box_, k, (float)sd);
            }
        if (!bomb_) drawInk(c); // it squirts backwards, only the big cloud covers its face
        drawBody(c, s, magenta, red, cream, sleep);
        if (bomb_) drawInk(c);
        bubbles_.each([&](const gui::Particle& p) {
            const int x = (int)std::floor(p.x), y = (int)std::floor(p.y);
            const uint32_t col = gui::mixColour(s.mid, s.dim, p.age / (p.age + p.life));
            for (int k = 0; k < 8; ++k) {
                static const int8_t ox[8] = {1, 2, 0, 3, 0, 3, 1, 2}, oy[8] = {0, 0, 1, 1, 2, 2, 3, 3};
                if (p.age < 14.f) { if (k < 1 && box_.contains(x, y)) c.put(x, y, col); continue; } // grows on its way up
                if (box_.contains(x - 1 + ox[k], y - 1 + oy[k])) c.put(x - 1 + ox[k], y - 1 + oy[k], col);
            }
        });
    }

private:
    static constexpr int kSleep = 30 * 40;     // frames without input
    static constexpr int8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

    gui::Rect box_{0, 0, 235, 39};
    int cx_ = 118;
    In in_;
    Limb limb_;
    gui::Particles ink_, bubbles_;
    unsigned f_ = 0, queue_ = 0;
    float arm_[kArms] = {}, kick_[kArms] = {}, mag_[kArms] = {};
    float body_ = 0, jump_ = 0, hide_ = 0, blush_ = 0, rage_ = 0, slow_ = 0, lid_ = 0.85f, wide_ = 0, lookX_ = 0, lookY_ = 0;
    int scare_ = 0, blink_ = 0, idle_ = 0, pokes_ = 0, inkWait_ = 0;
    bool guitar_ = false, struck_ = false, bomb_ = false;

    void drawInk(gui::Canvas& c) const {
        ink_.each([&](const gui::Particle& p) {
            const float t = p.age / (p.age + p.life), r = 1.2f + 3.6f * gui::easeOutCubic(t);
            const int x0 = (int)std::floor(p.x - r), x1 = (int)std::ceil(p.x + r), y0 = (int)std::floor(p.y - r), y1 = (int)std::ceil(p.y + r);
            for (int y = std::max(y0, box_.y0); y <= std::min(y1, box_.y1); ++y)
                for (int x = std::max(x0, box_.x0); x <= std::min(x1, box_.x1); ++x) {
                    const float d = ((float)x - p.x) * ((float)x - p.x) + ((float)y - p.y) * ((float)y - p.y);
                    // ordered dither: the cloud thins out
                    if (d <= r * r && kBayer[y & 3][x & 3] > (int)(t * 17.f)) c.put(x, y, gui::mixColour(0x5A1E66, 0x2A0E30, t));
                }
        });
    }

    void squirt(int n) {
        if (!in_.motion) return;
        bomb_ = n > 30;
        gui::Rng rng(f_ * 40503u + 99u);
        const float side = pokes_ & 1 ? 1.f : -1.f;
        for (int i = 0; i < n; ++i) {
            const float v = 0.4f + rng.uni() * (bomb_ ? 6.f : 3.2f);
            ink_.spawn({(float)cx_ + side * 6.f, (float)box_.y0 + 26.f, (bomb_ ? rng.bi() * 1.3f : side) * v, rng.bi() * v * 0.35f - 0.25f, 22.f + rng.uni() * 26.f});
        }
    }

    // from under the head to the floor, along it, up by the level, and a curl at the tip
    void buildArm(int rank, int sd, float xt, float h, float ph) {
        limb_.clear();
        const float s = (float)sd, floorY = (float)box_.y1 - 2.f;
        const float x0 = (float)cx_ + s * (4.f + 2.3f * (float)rank), y0 = (float)box_.y0 + 25.f - body_ * 0.5f;
        const float x1 = xt - s * 4.f, y1 = floorY;
        const float qx = x0 + (x1 - x0) * 0.55f, qy = floorY + 2.f;
        const float len = std::fabs(x1 - x0) + 6.f;
        const int n0 = std::max(6, (int)len);
        const float rKnee = 1.75f + 0.45f * h;
        for (int i = 0; i <= n0; ++i) {
            const float t = (float)i / (float)n0, a = (1 - t) * (1 - t), m = 2 * t * (1 - t), z = t * t;
            limb_.add(a * x0 + m * qx + z * x1, a * y0 + m * qy + z * y1 - 0.8f * std::sin(ph + t * 5.f) * t * (1 - t) * 4.f,
                      2.7f + (rKnee - 2.7f) * t);
        }
        // upright part: one pixel per step, heading in degrees (0 = away from the body, 90 = up)
        const float curl = 9.f, up = h * 27.f, L = 5.f + up + curl;
        float x = x1, y = y1;
        const float sway = in_.motion ? 0.30f : 0.f, jag = in_.grit * 0.55f;
        for (float t = 1.f; t <= L; t += 1.f) {
            float a = 1.5708f * gui::easeInOut(t / 6.f);
            a += sway * std::sin(ph - t * 0.16f) * std::min(1.f, t / 8.f);
            if (in_.motion && h > 0.05f) a += jag * (((int)t + (int)(f_ / 2)) & 2 ? 0.6f : -0.6f) * std::min(1.f, t / 6.f); // GRIT: trembles
            if (t > L - curl) a += (t - (L - curl)) * (0.62f - 0.30f * h);
            x += s * std::cos(a);
            y -= std::sin(a);
            limb_.add(x, std::min(y, floorY + 1.f), rKnee + (0.55f - rKnee) * (t / L));
        }
    }

    void drawBody(gui::Canvas& c, const gui::CrtStyle& s, uint32_t magenta, uint32_t red, uint32_t cream, float sleep) {
        static const float kHalf[24] = {3.4f, 6, 8, 9.3f, 10.4f, 11.2f, 11.8f, 12.2f, 12.4f, 12.4f, 12.2f, 11.9f, 11.4f, 10.8f, 10.3f, 10, 9.9f, 10, 10.3f, 10.7f, 11.2f, 11.8f, 12.4f, 12};
        const float breath = in_.motion ? std::sin((float)f_ * (sleep > 0.f ? 0.035f : 0.075f)) * 0.6f : 0.f;
        const float tall = 24.f + body_ + breath, fat = 1.f - body_ * 0.035f;
        const int bottom = box_.y0 + 27, rows = std::max(12, (int)std::lround(tall));
        const uint32_t hue = gui::mixColour(gui::mixColour(s.bright, magenta, blush_ * 0.85f), red, rage_ * 0.85f);
        const float lum = (1.f - 0.66f * hide_) * (1.f - 0.30f * sleep);
        uint32_t tone[5];
        static const float kTone[5] = {0.22f, 0.36f, 0.55f, 0.76f, 1.f};
        for (int k = 0; k < 5; ++k) tone[k] = gui::mixColour(s.screen, hue, kTone[k] * lum);
        const int top = bottom - rows + 1;
        for (int j = -1; j <= rows; ++j) { // outline first
            const int y = top + j;
            const float w = kHalf[std::min(23, std::max(0, j) * 23 / (rows - 1))] * fat;
            if (y >= box_.y0) c.hline((int)std::lround((float)cx_ - w) - 1, (int)std::lround((float)cx_ + w) + 1, y, s.screen);
        }
        for (int j = 0; j < rows; ++j) {
            const int y = top + j;
            if (y < box_.y0) continue;
            const float v = (float)j / (float)(rows - 1), w = kHalf[(int)(v * 23.f)] * fat;
            float spike = 0.f; // GRIT: the skin stands up in thorns, as on a real one
            if (in_.grit > 0.12f && j > 1 && j < rows - 9 && j % 3 == 0) spike = 1.f + in_.grit * 1.6f;
            const int xa = (int)std::lround((float)cx_ - w), xb = (int)std::lround((float)cx_ + w);
            for (int x = xa; x <= xb; ++x) {
                const float nx = ((float)x - (float)cx_) / (w + 0.5f);
                float l = 0.74f - 0.42f * nx - 0.50f * (v - 0.22f) - 0.25f * nx * nx;
                // asleep, waves of colour run over the skin: octopuses do that
                float dream = 0.f;
                if (sleep > 0.f && in_.motion) dream = std::max(0.f, std::sin((float)f_ * 0.045f + v * 5.f + nx * 1.5f) - 0.35f);
                const float q = l * 4.f + ((float)kBayer[y & 3][x & 3] - 7.5f) / 22.f;
                uint32_t col = tone[std::min(4, std::max(0, (int)std::lround(q)))];
                if (dream > 0.f) col = gui::mixColour(col, magenta, dream * 0.5f);
                c.put(x, y, col);
            }
            for (int k = 1; k <= (int)spike; ++k) { c.put(xa - k, y, tone[3]); c.put(xb + k, y, tone[1]); }
        }
        // spots
        static const int8_t kSpot[7][2] = {{-4, 4}, {3, 3}, {7, 7}, {-8, 8}, {0, 7}, {5, 10}, {-3, 10}};
        for (const auto& q : kSpot) {
            const int x = cx_ + (int)std::lround((float)q[0] * fat), y = top + (int)std::lround((float)q[1] * tall / 24.f);
            if (y > box_.y0) { c.put(x, y, tone[1]); c.put(x + 1, y, tone[1]); }
        }
        if (in_.stereo) drawHeadphones(c, top, fat, rows, kHalf, magenta, s.screen);
        // ---- eyes: horizontal pupils, round when it is excited
        const float open = blink_ > 0 ? std::min(lid_, std::fabs((float)blink_ - 2.f) * 0.3f) : lid_;
        const int ey = bottom - 11 - (int)std::lround(body_ * 0.4f), px = (int)std::lround(lookX_ * 1.7f), py = (int)std::lround(lookY_ * 1.4f);
        const uint32_t white = gui::mixColour(s.screen, cream, std::max(0.75f, lum));
        for (int e = -1; e <= 1; e += 2) {
            const int ex = cx_ + e * 5;
            const int shut = (int)std::lround((1.f - open) * 6.f);
            for (int yy = 0; yy < 7; ++yy) {
                const int in = yy == 0 || yy == 6 ? 1 : 0;
                for (int xx = -3 + in; xx <= 3 - in; ++xx) {
                    // GRIT: a frown, the lids slope to the middle
                    const int lid = shut + (in_.grit > 0.3f ? (3 - e * xx) * (in_.grit > 0.65f ? 3 : 2) / 6 : 0);
                    c.put(ex + xx, ey + yy, yy < lid ? tone[2] : white);
                }
            }
            if (shut >= 5) { c.hline(ex - 2, ex + 2, ey + 4, s.screen); c.put(ex - 3, ey + 3, s.screen); c.put(ex + 3, ey + 3, s.screen); }
            if (open > 0.35f) {
                const int ph = wide_ > 0.35f ? 3 : 2, pw = wide_ > 0.35f ? 1 : 2; // half width
                for (int yy = 0; yy < ph + (ph == 3); ++yy)
                    for (int xx = -pw; xx <= pw; ++xx) {
                        const int X = ex + px + xx, Y = ey + 3 + py + yy - (ph == 3 ? 2 : 0);
                        if (Y > ey + shut && Y < ey + 6 && std::abs(X - ex) <= 3) c.put(X, Y, 0x1A0E04);
                    }
            }
        }
        if (guitar_) drawGuitar(c, magenta, s);
    }

    void drawHeadphones(gui::Canvas& c, int top, float fat, int rows, const float* half, uint32_t magenta, uint32_t dark) {
        const uint32_t hi = gui::mixColour(magenta, 0xFFFFFF, 0.45f), lo = gui::mixColour(magenta, 0x000000, 0.45f);
        const int ear = rows * 13 / 24;
        for (int j = 0; j < ear; ++j) {
            const int y = top + j - 1;
            const float w = half[std::min(23, j * 24 / rows)] * fat, w0 = j ? half[std::min(23, (j - 1) * 24 / rows)] * fat : -1.f;
            if (y < box_.y0) continue;
            for (int x = (int)std::lround(std::min(w, w0)); x <= (int)std::lround(w) + 1; ++x) { c.put(cx_ - x, y, magenta); c.put(cx_ + x, y, lo); }
        }
        for (int e = -1; e <= 1; e += 2) {
            const int x = cx_ + e * (int)std::lround(11.5f * fat), y = top + ear - 2;
            c.fill(x - 2, y - 1, 5, 9, dark);
            c.fill(x - 1, y - 1, 3, 9, e < 0 ? magenta : lo);
            c.fill(x - 2, y, 5, 7, e < 0 ? magenta : lo);
            c.vline(x - (e < 0 ? 1 : 0), y, y + 6, e < 0 ? hi : magenta);
        }
    }

    void drawGuitar(gui::Canvas& c, uint32_t magenta, const gui::CrtStyle& s) {
        static const char* const kV[7] = {"....................######", "...................######.", "oo...............######...", "oo-----------------#+#+#..",
                                          "oo...............######...", "...................######.", "....................######"};
        const int x0 = cx_ - 15, y0 = box_.y0 + 26 + (kick_[3] > 0.02f || kick_[2] > 0.02f ? 1 : 0);
        for (int pass = 0; pass < 2; ++pass)
            for (int y = 0; y < 7; ++y)
                for (int x = 0; kV[y][x]; ++x) {
                    const char k = kV[y][x];
                    if (k == '.') continue;
                    if (!pass) { c.fill(x0 + x - 1, y0 + y - 1, 3, 3, s.screen); continue; }
                    c.put(x0 + x, y0 + y, k == '#' ? magenta : k == '-' ? 0xFFEBBE : k == 'o' ? s.mid : s.screen);
                }
    }
};

} // namespace octo
