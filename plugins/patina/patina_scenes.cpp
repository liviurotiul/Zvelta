// The 18 pictures of the device window. Plain drawing, no audio code.
#include "patina_scenes.h"
#include <algorithm>
#include <cmath>

namespace pat {

namespace {
constexpr float kPi = 3.14159265f;
inline int ri(float v) { return (int)std::lround(v); }
}

void Pic::clip(int x0, int y0, int x1, int y1) {
    cx0 = std::max(0, x0); cy0 = std::max(0, y0);
    cx1 = std::min(W - 1, x1); cy1 = std::min(H - 1, y1);
}
void Pic::mix(int x, int y, float i, float a) {
    if (x < cx0 || x > cx1 || y < cy0 || y > cy1 || a <= 0.f) return;
    uint8_t& p = v[y * W + x];
    p = (uint8_t)ri((float)p + (i - (float)p) * std::min(a, 1.f));
}
void Pic::fill(int x0, int y0, int x1, int y1, int i) {
    for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) set(x, y, i);
}
void Pic::box(int x0, int y0, int x1, int y1, int line, int inside, int round) {
    if (inside >= 0) {
        fill(x0 + 1, y0 + 1, x1 - 1, y1 - 1, inside);
    }
    hl(x0 + round, x1 - round, y0, line);
    hl(x0 + round, x1 - round, y1, line);
    vl(x0, y0 + round, y1 - round, line);
    vl(x1, y0 + round, y1 - round, line);
    if (round >= 2) for (int k = 1; k < round; ++k) {
        set(x0 + k, y0 + round - k, line); set(x1 - k, y0 + round - k, line);
        set(x0 + k, y1 - round + k, line); set(x1 - k, y1 - round + k, line);
        if (inside >= 0) for (int j = 1; j < round - k; ++j) { // outside the corner
            set(x0 + k, y0 + j, 0); set(x1 - k, y0 + j, 0); set(x0 + k, y1 - j, 0); set(x1 - k, y1 - j, 0);
        }
    }
}
void Pic::line(float x0, float y0, float x1, float y1, float i, float w) {
    const float r = w * 0.5f, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    const int ax = std::max(cx0, (int)std::floor(std::min(x0, x1) - r - 1)), bx = std::min(cx1, (int)std::ceil(std::max(x0, x1) + r + 1));
    const int ay = std::max(cy0, (int)std::floor(std::min(y0, y1) - r - 1)), by = std::min(cy1, (int)std::ceil(std::max(y0, y1) + r + 1));
    for (int y = ay; y <= by; ++y)
        for (int x = ax; x <= bx; ++x) {
            const float t = len2 > 1e-6f ? gui::clamp01((((float)x - x0) * dx + ((float)y - y0) * dy) / len2) : 0.f;
            const float ex = (float)x - (x0 + t * dx), ey = (float)y - (y0 + t * dy), d2 = ex * ex + ey * ey;
            if (d2 < (r + 0.5f) * (r + 0.5f)) mix(x, y, i, r + 0.5f - std::sqrt(d2));
        }
}
void Pic::disc(float cx, float cy, float rx, float ry, float i) {
    const float m = std::min(rx, ry), ro = 1.f + 0.51f / m, rn = std::max(0.f, 1.f - 0.51f / m), out = ro * ro, in = rn * rn;
    for (int y = std::max(cy0, (int)std::floor(cy - ry - 1)); y <= std::min(cy1, (int)std::ceil(cy + ry + 1)); ++y)
        for (int x = std::max(cx0, (int)std::floor(cx - rx - 1)); x <= std::min(cx1, (int)std::ceil(cx + rx + 1)); ++x) {
            const float ex = ((float)x - cx) / rx, ey = ((float)y - cy) / ry, d2 = ex * ex + ey * ey;
            if (d2 > out) continue;
            if (d2 < in) set(x, y, ri(i));
            else mix(x, y, i, (1.f - std::sqrt(d2)) * m + 0.5f);
        }
}
// arc from a0 to a1 (clockwise on the screen, 0 = right)
void Pic::ring(float cx, float cy, float rx, float ry, float i, float w, float a0, float a1) {
    const bool full = a1 - a0 > 6.28f;
    // no pixel further than this from the line gets any light: sorted out before the square roots
    const float k = (0.5f * w + 0.51f) / std::min(rx, ry), far2 = (1.f + k) * (1.f + k), near2 = k < 1.f ? (1.f - k) * (1.f - k) : 0.f;
    for (int y = std::max(cy0, (int)std::floor(cy - ry - w)); y <= std::min(cy1, (int)std::ceil(cy + ry + w)); ++y)
        for (int x = std::max(cx0, (int)std::floor(cx - rx - w)); x <= std::min(cx1, (int)std::ceil(cx + rx + w)); ++x) {
            const float ex = ((float)x - cx) / rx, ey = ((float)y - cy) / ry, d2 = ex * ex + ey * ey;
            if (d2 > far2 || d2 < near2) continue;
            const float d = std::sqrt(d2);
            // distance to the ellipse, first order
            const float gx = ex / rx, gy = ey / ry, g = std::sqrt(gx * gx + gy * gy) / std::max(d, 1e-4f);
            const float cov = 0.5f * w + 0.5f - std::fabs(d - 1.f) / std::max(g, 1e-4f);
            if (cov <= 0.f) continue;
            if (!full) {
                float an = std::atan2(ey, ex);
                while (an < a0) an += 2.f * kPi;
                if (an > a1) continue;
            }
            mix(x, y, i, cov);
        }
}
void Pic::digit(int x, int y, int d, int i) {
    static const uint16_t font[11] = {0x7B6F, 0x2492, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF, 0x0000};
    const uint16_t f = font[d < 0 || d > 9 ? 10 : d];
    for (int k = 0; k < 15; ++k) if (f >> (14 - k) & 1) set(x + k % 3, y + k / 3, i);
}

// ------------------------------------------------------------------ motion
void Scenes::strike(int hits) {
    hit_ *= 0.80f;
    for (float& q : pad_) q *= 0.82f;
    if (hits <= 0) return;
    hit_ = 1.f;
    ++hitN_;
    pad_[(hitN_ * 7 + hitN_ / 5) & 15] = 1.f;
}

void Scenes::step(const SceneIn& s, int hits, int crackles, bool moving) {
    needle_ += (s.gr - needle_) * 0.3f;
    fade_ += (s.fade - fade_) * 0.3f;
    strike(hits);
    if (!moving) {
        t_ = 0;
        swing_ = swingV_ = jumpY_ = jumpV_ = 0.f;
        dust_ = bump_ = 0;
        for (float& e : echo_) e = -1.f;
        return;
    }
    ++t_;
    speed_ = gui::approach(speed_, s.run ? 1.f : 0.f, s.run ? 0.3f : 0.13f, 0.01f); // the motor starts fast and coasts to rest
    const float dir = s.sideB ? -1.f : 1.f;
    const float wob = std::clamp(s.pitch * 60.f, -0.8f, 0.8f);
    turn_ += dir * speed_ * (1.f + wob);
    if (turn_ > 1e5f || turn_ < -1e5f) turn_ = 0.f;
    // the pack moves from one reel to the other in about four minutes, then the deck turns the tape round
    tape_ += (float)tapeDir_ * dir * speed_ / 7200.f;
    if (tape_ > 0.95f) tapeDir_ = s.sideB ? 1 : -1;
    if (tape_ < 0.05f) tapeDir_ = s.sideB ? -1 : 1;
    sway_ += 0.05f * speed_ + 2.2f * wob * speed_ * 0.12f;

    if (hits > 0) {
        swingV_ += (hitN_ & 1) ? 0.055f : -0.045f;
        if (jumpY_ <= 0.f) jumpV_ = 2.6f;
        echo_[echoAt_] = 0.f;
        echoAt_ = (echoAt_ + 1) & 3;
    }
    // the picture on the wall
    swingV_ += -0.10f * swing_;
    swingV_ *= 0.93f;
    swing_ = std::clamp(swing_ + swingV_, -0.5f, 0.5f);
    for (float& e : echo_) if (e >= 0.f && (e += 1.f) > 60.f) e = -1.f;

    if (crackles > 0) { dust_ = 3; dustN_ += crackles; }
    else if (dust_ > 0) --dust_;

    // the game: runs with the tape, jumps with the hits, stumbles over what it did not jump over
    jumpV_ -= 0.34f;
    jumpY_ += jumpV_;
    if (jumpY_ <= 0.f) { jumpY_ = 0.f; jumpV_ = 0.f; }
    ground_ += speed_ * 1.1f;
    if (ground_ > 4800.f) ground_ -= 4800.f;
    const float gap = std::fmod(ground_, 40.f); // a crate reaches the runner every 40 px
    if (gap < 1.1f && speed_ > 0.5f) { if (jumpY_ < 3.f) bump_ = 10; else coins_ = std::min(coins_ + 1, 99); }
    else if (bump_ > 0) --bump_;

    // dust in the light: slow, stirred up by the hits
    if (motes_.alive() < 16 && (t_ & 3) == 0)
        motes_.spawn({rng_.range(58.f, 112.f), rng_.range(4.f, 36.f), rng_.range(-0.08f, 0.08f), rng_.range(-0.05f, 0.08f), rng_.range(60.f, 160.f)});
    if (hits > 0) for (int k = 0; k < 3; ++k)
        motes_.spawn({rng_.range(70.f, 106.f), 24.f, rng_.range(-0.5f, 0.5f), rng_.range(-0.7f, -0.2f), rng_.range(30.f, 70.f)});
    motes_.step(0.004f, 0.985f);
}

void Scenes::draw(Pic& p, const SceneIn& s) const {
    p.clear();
    p.noClip();
    switch (s.device) {
    case 0: cassette(p, s); break;
    case 1: pocket(p, s); break;
    case 2: car(p, s); break;
    case 3: stretched(p, s); break;
    case 4: video(p, s); break;
    case 5: memo(p, s); break;
    case 6: vinyl(p, s); break;
    case 7: shellac(p, s); break;
    case 8: amRadio(p, s); break;
    case 9: fmRadio(p, s); break;
    case 10: nextRoom(p, s); break;
    case 11: call(p, s); break;
    case 12: phone(p, s); break;
    case 13: sampler(p, s); break;
    case 14: dusty(p, s); break;
    case 15: disco(p, s); break;
    case 16: handheld(p, s); break;
    default: arena(p, s); break;
    }
    p.noClip();
}

// ------------------------------------------------------------------ tape
void Scenes::hubs(Pic& p, float x, float y, float r, float ang, int i) const {
    p.disc(x, y, r, r, 12);
    p.ring(x, y, r, r, (float)i);
    for (int k = 0; k < 3; ++k) {
        const float an = ang + (float)k * 2.0944f;
        p.line(x + (r - 2.6f) * std::cos(an), y + (r - 2.6f) * std::sin(an), x + (r - 0.8f) * std::cos(an), y + (r - 0.8f) * std::sin(an), 235.f, 1.2f);
    }
}

void Scenes::cassette(Pic& p, const SceneIn& s) const {
    p.box(13, 1, 102, 38, 200, 34, 2);
    for (int k = 0; k < 4; ++k) p.set(k & 1 ? 99 : 16, k & 2 ? 35 : 4, 120); // screws
    // label: a stripe and what somebody wrote on it
    p.fill(20, 4, 95, 11, 172);
    p.hl(20, 95, 12, 96);
    p.set(24, 6, 20); p.set(25, 6, 20);
    if (s.sideB) { p.vl(23, 6, 10, 20); p.set(24, 8, 20); p.set(25, 7, 20); p.set(25, 9, 20); p.set(24, 10, 20); }
    else { p.vl(23, 7, 10, 20); p.vl(26, 7, 10, 20); p.hl(23, 26, 8, 20); }
    for (int x = 34; x < 88; ++x) { // handwriting
        const float w = std::sin((float)x * 0.9f) * 1.6f + std::sin((float)x * 0.37f + 1.f) * 1.2f;
        if (x % 17 > 2) p.set(x, 8 + ri(w * 0.7f), 60);
    }
    // window: the tape packs, then the hubs
    p.box(27, 15, 88, 29, 128, 8);
    p.clip(28, 16, 87, 28);
    const float rl = std::sqrt(30.f + 190.f * (1.f - tape_)), rr = std::sqrt(30.f + 190.f * tape_);
    p.disc(38.f, 22.f, rl, rl, 74);
    p.disc(77.f, 22.f, rr, rr, 74);
    p.ring(38.f, 22.f, rl - 0.5f, rl - 0.5f, 110);
    p.ring(77.f, 22.f, rr - 0.5f, rr - 0.5f, 110);
    p.noClip();
    hubs(p, 38.f, 22.f, 5.f, turn_ * 0.2f, 180);
    hubs(p, 77.f, 22.f, 5.f, turn_ * 0.186f + 0.6f, 180);
    // the raised part with the head openings
    p.line(27, 38, 31, 32, 128); p.line(88, 38, 84, 32, 128);
    p.hl(31, 84, 32, 128);
    for (int x : {40, 57, 74}) p.fill(x, 34, x + 1, 35, 128);
}

void Scenes::pocket(Pic& p, const SceneIn& s) const {
    // player
    p.box(6, 3, 48, 38, 200, 36, 2);
    for (int k = 0; k < 4; ++k) p.box(10 + 8 * k, 0, 15 + 8 * k, 3, k == 1 && s.run ? 230 : 128, k == 1 && s.run ? 120 : 20);
    p.box(10, 8, 44, 25, 128, 10);
    p.fill(12, 10, 42, 13, 100);
    hubs(p, 19.f, 19.f, 4.f, turn_ * 0.23f, 170);
    hubs(p, 35.f, 19.f, 4.f, turn_ * 0.21f + 0.5f, 170);
    p.hl(10, 30, 29, 96); p.hl(10, 30, 31, 96); p.hl(10, 30, 33, 96);
    p.disc(40.f, 31.f, 3.4f, 3.4f, 90);
    p.ring(40.f, 31.f, 3.4f, 3.4f, 170);
    // cable, a little nervous
    float lx = 48.f, ly = 33.f;
    for (int k = 1; k <= 16; ++k) {
        const float u = (float)k / 16.f, x = 48.f + 22.f * u;
        const float y = 33.f - 5.f * u + 6.f * std::sin(u * kPi) - 2.f * std::sin(u * kPi * 2.f + sway_);
        p.line(lx, ly, x, y, 130);
        lx = x; ly = y;
    }
    // headphones: foam pads that push with the level
    p.ring(90.f, 22.f, 20.f, 20.f, 190, 1.6f, kPi, 2.f * kPi);
    const float r = 7.f + 1.4f * s.lvl * s.a;
    for (int k = 0; k < 2; ++k) {
        const float x = k ? 109.f - 1.f : 72.f;
        p.disc(x, 26.f, r * 0.82f, r + 1.5f, 52);
        for (int y = 18; y < 36; y += 2) for (int q = (y / 2) & 1; q < 12; q += 2) { // foam
            const float ex = ((float)q - 5.5f) / (r * 0.8f), ey = ((float)y - 26.f) / (r + 1.f);
            if (ex * ex + ey * ey < 0.9f) p.set(ri(x) - 5 + q, y, 96);
        }
        p.ring(x, 26.f, r * 0.82f, r + 1.5f, 210);
        if (s.lvl * s.a > 0.35f) p.ring(x, 26.f, r * 0.82f + 3.f + 2.f * hit_, r + 4.f + 2.f * hit_, 90.f, 1.f, k ? kPi * 0.8f : -kPi * 0.2f, k ? kPi * 1.2f : kPi * 0.2f);
    }
}

void Scenes::car(Pic& p, const SceneIn& s) const {
    // the road at night through the windscreen
    p.clip(4, 0, 111, 16);
    const float d = turn_ * 0.045f;
    p.line(58, 5, 4, 18, 84); p.line(58, 5, 112, 18, 84);
    for (int k = 0; k < 5; ++k) { // centre line
        float z = d + (float)k * 0.2f;
        z -= std::floor(z);
        const float a = z * z, b = std::min(1.f, a + 0.03f + 0.22f * a);
        p.line(58.f, 5.f + 13.f * a, 58.f, 5.f + 13.f * b, 150.f, 0.6f + 1.8f * a);
    }
    for (int k = 0; k < 3; ++k) { // street lamps rush past on the right
        float z = d * 0.8f + (float)k / 3.f;
        z -= std::floor(z);
        const float a = z * z * z, x = 60.f + 52.f * a, y = 5.f - 5.f * a, h = 1.f + 12.f * a;
        p.line(x, y, x, y + h, 70.f + 60.f * a);
        p.disc(x - 1.f - 3.f * a, y, 0.8f + 1.6f * a, 0.6f + a, 120.f + 135.f * a);
    }
    for (int k = 0; k < 9; ++k) p.set((k * 37 + 11) % 50 + 6, (k * 5 + 1) % 5, 62); // stars
    p.noClip();
    // the deck
    p.box(4, 17, 111, 38, 200, 36, 2);
    for (int k = 0; k < 2; ++k) {
        const float x = k ? 101.f : 14.f;
        p.disc(x, 28.f, 6.f, 6.f, 80);
        p.ring(x, 28.f, 6.f, 6.f, 190);
        const float an = k ? -0.7f : -1.9f + 0.1f * std::sin(sway_);
        p.line(x + 2.f * std::cos(an), 28.f + 2.f * std::sin(an), x + 5.f * std::cos(an), 28.f + 5.f * std::sin(an), 250.f, 1.3f);
    }
    p.box(27, 20, 88, 28, 128, 6);
    p.box(33, 22, 82, 28, 190, 60);          // cassette, long edge first
    p.fill(38, 24, 77, 25, 150);
    p.set(45, 27, 200); p.set(70, 27, 200);
    for (int k = 0; k < 15; ++k) {           // level lights
        const bool on = (float)k < s.lvl * s.a * 15.f;
        p.fill(28 + 4 * k, 32, 30 + 4 * k, 34, on ? (k > 11 ? 255 : 200) : 58);
    }
}

void Scenes::stretched(Pic& p, const SceneIn& s) const {
    // the cassette has slipped
    const float ca = std::cos(-0.17f), sa = std::sin(-0.17f), ox = 31.f, oy = 16.f;
    auto X = [&](float x, float y) { return ox + x * ca - y * sa; };
    auto Y = [&](float x, float y) { return oy + x * sa + y * ca; };
    auto seg = [&](float x0, float y0, float x1, float y1, float i) { p.line(X(x0, y0), Y(x0, y0), X(x1, y1), Y(x1, y1), i); };
    for (int y = 0; y < Pic::H; ++y) for (int x = 0; x < 66; ++x) {
        const float dx = (float)x - ox, dy = (float)y - oy, u = dx * ca + dy * sa, w = -dx * sa + dy * ca;
        if (std::fabs(u) < 25.f && std::fabs(w) < 13.f) p.set(x, y, std::fabs(w + 7.f) < 3.f && std::fabs(u) < 21.f ? 150 : 34);
    }
    seg(-25, -13, 25, -13, 200); seg(25, -13, 25, 13, 200); seg(25, 13, -25, 13, 200); seg(-25, 13, -25, -13, 200);
    for (int k = 0; k < 2; ++k) {
        const float hx = k ? 11.f : -11.f, w = k ? 0.17f : 0.23f; // the reels do not agree any more
        const float slip = (k ? 0.5f : 1.f) * 0.8f * std::sin(sway_ * 1.7f + (float)k);
        hubs(p, X(hx, 3.f), Y(hx, 3.f), 5.f, turn_ * w + slip, 180);
    }
    // the tape that fell out: loops that breathe with the wow
    float lx = 0.f, ly = 0.f;
    const float w = sway_;
    for (int k = 0; k <= 110; ++k) {
        const float u = (float)k / 110.f, th = u * 2.f * kPi * 3.6f + 2.6f, amp = 5.f + 5.f * std::sin(u * kPi);
        const float x = 36.f + 72.f * u + amp * std::sin(th + 0.5f * std::sin(w + 3.f * u));
        const float y = 28.f - 3.f * u - 2.f * std::sin(w * 0.7f + 5.f * u) + amp * (0.85f + 0.12f * std::sin(w)) * std::cos(th);
        if (k > 0) p.line(lx, std::min(38.f, ly), x, std::min(38.f, y), 120.f + 70.f * std::sin(th + 0.8f), 1.7f);
        lx = x; ly = y;
    }
}

void Scenes::video(Pic& p, const SceneIn& s) const {
    // a tape waits on top of the recorder
    p.box(16, 3, 68, 13, 150, 24);
    p.fill(20, 5, 50, 8, 130); p.fill(54, 5, 64, 11, 70);
    p.hl(20, 50, 10, 70);
    p.box(3, 13, 112, 37, 200, 36, 1);
    p.box(9, 17, 60, 25, 128, 8);
    p.hl(10, 59, 21, 60);
    p.hl(10, 59, 18, 96);
    // the clock nobody ever set
    p.box(67, 17, 106, 27, 128, 4);
    if ((t_ / 16 & 1) == 0) {
        p.digit(76, 20, 1, 255); p.digit(80, 20, 2, 255);
        p.digit(88, 20, 0, 255); p.digit(92, 20, 0, 255);
    }
    p.set(85, 21, 255); p.set(85, 23, 255);
    for (int k = 0; k < 5; ++k) p.box(10 + 10 * k, 29, 17 + 10 * k, 33, k == 1 && s.run ? 220 : 110, k == 1 && s.run ? 110 : 20);
    for (int k = 0; k < 12; ++k) p.vl(68 + 3 * k, 30, 33, (float)k < s.lvl * s.a * 12.f ? 210 : 62);
    p.fill(10, 38, 18, 38, 110); p.fill(97, 38, 105, 38, 110);
}

void Scenes::memo(Pic& p, const SceneIn& s) const {
    p.box(17, 3, 98, 37, 200, 36, 3);
    p.box(66, 0, 80, 3, 128, 60); // thumb wheel
    for (int k = 0; k < 4; ++k) p.vl(68 + 3 * k, 0, 2, 120);
    // speaker grille, lit from the middle by the level
    for (int y = 8; y <= 32; y += 3) for (int x = 24; x <= 50; x += 3) {
        const float d = std::hypot((float)(x - 37), (float)(y - 20));
        if (d < 14.f) p.set(x, y, ri(80.f + 170.f * gui::clamp01(s.lvl * s.a * 1.6f - d / 16.f)));
    }
    p.box(57, 7, 91, 22, 128, 8);
    const float rl = 3.5f + 3.f * (1.f - tape_), rr = 3.5f + 3.f * tape_;
    p.disc(66.f, 14.5f, rl, rl, 84); p.disc(82.f, 14.5f, rr, rr, 84);
    hubs(p, 66.f, 14.5f, 3.4f, turn_ * 0.26f, 170);
    hubs(p, 82.f, 14.5f, 3.4f, turn_ * 0.24f + 0.4f, 170);
    // the automatic gain breathes: needle down while it squeezes
    p.box(68, 25, 91, 34, 128, 6);
    const float an = -kPi * 0.5f + 0.9f - 1.8f * gui::clamp01(s.a * needle_ / 16.f);
    p.line(79.5f, 34.f, 79.5f + 8.f * std::cos(an), 34.f + 8.f * std::sin(an), 220);
    for (int k = 0; k < 6; ++k) p.set(71 + 3 * k + (k > 2), 27, 100);
    const bool rec = s.run && (t_ / 18 & 1) == 0;
    p.disc(61.f, 29.5f, 2.6f, 2.6f, rec ? 255.f : 70.f);
}

// ------------------------------------------------------------------ disc
void Scenes::vinyl(Pic& p, const SceneIn& s) const {
    const float an = turn_ * 2.f * kPi * 0.5556f / 30.f;   // 33 1/3
    const float cx = 48.f + 0.9f * std::cos(an), cy = 21.f, warp = 0.8f * std::sin(an);
    p.box(1, 36, 114, 39, 110, 30);                        // plinth edge
    p.disc(cx, cy + 2.5f, 43.f, 15.5f, 70);
    p.disc(cx, cy, 43.f, 15.5f + 0.3f * warp, 26);
    // grooves with two still reflections, as a real record has
    for (int k = 0; k < 9; ++k) {
        const float q = 41.f - 2.9f * (float)k;
        p.ring(cx, cy, q, q * 0.36f, k == 3 || k == 6 ? 20.f : 58.f);
    }
    const float ta = 0.75f - 0.05f * std::sin(an * 2.f), tc = std::cos(ta), ts = std::sin(ta); // where the light stands
    for (int y = 6; y < 37; ++y) for (int x = 4; x < 92; ++x) {
        const float ex = ((float)x - cx) / 42.f, ey = ((float)y - cy) / 15.f, d = ex * ex + ey * ey;
        if (d > 1.f || d < 0.12f) continue;
        const float w = std::fabs(ey * tc - ex * ts) / std::sqrt(d); // |sin| of the angle to it
        if (w < 0.24f) { const float k = 1.f - w / 0.24f; uint8_t& q = p.v[y * Pic::W + x]; q = (uint8_t)std::min(255.f, (float)q * (1.f + 2.1f * k * (0.7f + 0.5f * s.lvl * s.a))); }
    }
    p.ring(cx, cy, 43.f, 15.5f + 0.3f * warp, 200);
    p.disc(cx, cy, 13.f, 4.8f, 176);
    p.ring(cx, cy, 13.f, 4.8f, 230);
    for (int k = 0; k < 2; ++k) { // print on the label goes round
        const float b = an + (float)k * kPi;
        p.line(cx + 5.f * std::cos(b), cy + 1.9f * std::sin(b), cx + 10.f * std::cos(b), cy + 3.8f * std::sin(b), k ? 90.f : 30.f, 1.6f);
    }
    p.set(ri(cx), ri(cy), 20);
    // arm: rides the warp, slowly inwards
    const float hx = 80.f - 14.f * tape_, hy = 27.f + warp * 0.8f;
    p.disc(104.f, 8.f, 5.f, 4.f, 60); p.ring(104.f, 8.f, 5.f, 4.f, 190);
    p.line(104.f, 8.f, 99.f, 21.f, 220, 1.5f);
    p.line(99.f, 21.f, hx + 3.f, hy - 1.f, 220, 1.5f);
    p.line(hx + 3.f, hy - 1.f, hx - 2.f, hy + 1.f, 250, 3.f);
    p.line(104.f, 8.f, 106.f, 3.f, 190, 3.f);
    if (dust_ > 0) for (int k = 0; k < 4; ++k) { // a click throws a spark
        const float b = 2.4f + 0.5f * (float)k + 0.3f * (float)(dustN_ & 3), r = 3.f + 1.6f * (float)(3 - dust_);
        p.set(ri(hx - 2.f + r * std::cos(b)), ri(hy + 1.f - 0.7f * r * std::sin(b)), 255);
    }
}

void Scenes::shellac(Pic& p, const SceneIn& s) const {
    const float an = turn_ * 2.f * kPi * 1.3f / 30.f;      // 78
    // case, record, crank
    p.box(16, 27, 70, 38, 200, 40);
    p.box(20, 30, 66, 35, 96, 24);
    p.hl(13, 73, 39, 128);
    p.disc(43.f, 24.f + 0.3f * std::sin(an), 24.f, 3.4f, 30);
    p.ring(43.f, 24.f + 0.3f * std::sin(an), 24.f, 3.4f, 190);
    p.disc(43.f, 24.f, 7.f, 1.4f, 170);
    p.set(43 + ri(5.f * std::cos(an)), 24 + ri(std::sin(an)), 20);
    p.line(16.f, 33.f, 11.f, 33.f, 170);
    const float ck = turn_ * 0.12f;
    p.line(11.f, 33.f, 11.f + 1.5f * std::cos(ck), 33.f + 5.f * std::sin(ck), 220, 1.4f);
    p.disc(9.f + 1.5f * std::cos(ck), 33.f + 5.f * std::sin(ck), 1.7f, 1.2f, 250);
    // sound box and horn
    p.line(56.f, 23.f, 62.f, 14.f, 210, 1.6f);
    p.disc(56.f, 21.f, 2.5f, 2.5f, 180);
    for (int x = 60; x <= 92; ++x) {                       // the flare, filled with a sheen
        const float u = (float)(x - 60) / 32.f, h = 1.6f + 15.5f * u * u * u + 2.f * u, my = 14.f + 3.f * std::sin(u * 1.6f);
        for (int y = ri(my - h); y <= ri(my + h); ++y) {
            const float q = ((float)y - my) / h;
            p.set(x, y, ri(40.f + 60.f * gui::clamp01(1.f - std::fabs(q + 0.45f) * 2.2f)));
        }
        p.mix(x, ri(my - h), 210, 1.f); p.mix(x, ri(my + h), 210, 1.f);
    }
    const float mx = 92.f, my = 17.f, rr = 19.f;
    p.disc(mx, my, 6.f, rr, 14);
    for (int k = 0; k < 7; ++k) {                          // petals inside
        const float b = (float)k * 0.898f + 0.3f;
        p.line(mx - 1.f, my, mx + 5.6f * std::cos(b), my + 18.f * std::sin(b), 84);
    }
    p.ring(mx, my, 6.f, rr, 235, 1.4f);
    const int arcs = ri(3.f * gui::clamp01(s.lvl * s.a * 1.25f));
    for (int k = 0; k < arcs; ++k) {
        const float r = 5.f + 5.f * (float)k + 2.f * hit_;
        p.ring(mx + 6.f, my, r, r * 1.5f, 170.f - 40.f * (float)k, 1.f, -0.75f, 0.75f);
    }
}

// ------------------------------------------------------------------ radio
void Scenes::amRadio(Pic& p, const SceneIn& s) const {
    const float sig = gui::clamp01(1.f - fade_ / 4.5f);  // reception: less while the signal fades
    // the station far away
    p.line(10, 38, 14, 12, 170); p.line(18, 38, 14, 12, 170);
    for (int k = 0; k < 4; ++k) { const float y = 17.f + 6.f * (float)k, w = (y - 12.f) * 0.154f; p.line(14.f - w, y, 14.f + w, y + 3.f, 110); }
    p.set(14, 10, (t_ / 12 & 1) ? 255 : 110);
    for (int k = 0; k < 4; ++k) {
        const float r = std::fmod((float)t_ * 0.45f + (float)k * 11.f, 44.f);
        if (r > 3.f) p.ring(14.f, 12.f, r, r, (1.f - r / 46.f) * (50.f + 130.f * sig), 1.f, -0.6f, 0.75f);
    }
    // cathedral set
    p.clip(56, 0, 115, 39);
    p.disc(84.f, 19.f, 25.f, 18.5f, 40);
    p.fill(59, 19, 109, 38, 40);
    p.ring(84.f, 19.f, 25.f, 18.5f, 205, 1.4f, kPi, 2.f * kPi);
    p.vl(59, 19, 38, 205); p.vl(109, 19, 38, 205); p.hl(57, 111, 38, 205); p.hl(57, 111, 39, 110);
    p.disc(84.f, 18.f, 19.f, 13.5f, 14);
    const float cloth = 90.f + 90.f * s.lvl * s.a;
    for (int x = 66; x <= 102; ++x) {                       // cloth behind wooden ribs
        const float q = ((float)x - 84.f) / 19.f, h = 13.5f * std::sqrt(std::max(0.f, 1.f - q * q));
        const bool rib = (x - 84) % 7 == 0;
        for (int y = ri(18.f - h); y <= 18; ++y) if (rib || ((x + y) & 1)) p.set(x, y, rib ? 190 : ri(cloth));
    }
    p.fill(64, 19, 104, 20, 40);
    // the dial lamp is the reception
    p.disc(84.f, 29.f, 8.f, 7.6f, 60.f + 130.f * sig);
    p.ring(84.f, 29.f, 8.f, 7.6f, 220);
    for (int k = 0; k < 7; ++k) { const float b = kPi * (1.1f + 0.133f * (float)k); p.set(ri(84.f + 6.f * std::cos(b)), ri(29.f + 5.6f * std::sin(b)), 20); }
    const float nb = -kPi * 0.5f + 0.35f + 0.22f * fade_ + 0.04f * std::sin((float)t_ * 0.9f) * fade_;
    p.line(84.f, 31.f, 84.f + 6.f * std::cos(nb), 31.f + 6.4f * std::sin(nb), 10, 1.3f);
    for (int k = 0; k < 2; ++k) { p.disc(k ? 101.f : 67.f, 31.f, 3.f, 3.f, 100); p.ring(k ? 101.f : 67.f, 31.f, 3.f, 3.f, 190); }
}

void Scenes::fmRadio(Pic& p, const SceneIn& s) const {
    p.line(98, 7, 113, 0, 190); p.set(113, 0, 255);
    p.line(26, 8, 29, 2, 160, 1.6f); p.line(90, 8, 87, 2, 160, 1.6f); p.line(29, 2, 87, 2, 190, 1.8f);
    p.box(3, 7, 112, 38, 200, 36, 2);
    const float push = s.lvl * s.a;
    for (int k = 0; k < 2; ++k) {
        const float x = k ? 95.f : 20.f, y = 23.f;
        p.disc(x, y, 13.f, 13.f, 12);
        p.ring(x, y, 13.f, 13.f, 190);
        p.ring(x, y, 9.f + 1.6f * push, 9.f + 1.6f * push, 110.f + 60.f * push, 1.4f);
        p.ring(x, y, 6.f + 1.4f * push, 6.f + 1.4f * push, 90);
        const float c = 3.f + 1.6f * push;
        p.disc(x, y, c, c, 130.f + 120.f * push);
    }
    p.box(37, 10, 78, 18, 128, 6);
    for (int k = 0; k <= 12; ++k) p.vl(40 + 3 * k, 12, k % 4 ? 13 : 14, 120);
    const float n = 66.f - 0.4f * s.a * needle_;
    p.vl(ri(n), 11, 17, 255);
    p.disc(72.f, 16.f, 1.f, 1.f, s.run ? 255.f : 70.f);       // stereo lamp
    p.box(41, 21, 74, 34, 128, 14);
    p.fill(44, 23, 71, 25, 90);
    hubs(p, 51.f, 29.f, 3.2f, turn_ * 0.2f, 130);
    hubs(p, 64.f, 29.f, 3.2f, turn_ * 0.19f, 130);
    for (int k = 0; k < 6; ++k) p.hl(40 + 6 * k, 43 + 6 * k, 36, 110);
}

// ------------------------------------------------------------------ room
void Scenes::nextRoom(Pic& p, const SceneIn& s) const {
    const float glow = 0.35f + 0.65f * s.lvl * s.a;
    for (int x = 2; x < 116; x += 7) p.vl(x, 0, 34, 34);     // wallpaper
    for (int x = 5; x < 116; x += 7) for (int y = 3 + (x / 7 % 2) * 4; y < 34; y += 8) p.set(x, y, 50);
    p.hl(0, 115, 34, 100); p.hl(0, 115, 36, 60);
    // the light under the door, on the floor
    for (int y = 37; y < 40; ++y) for (int x = 40; x < 84; ++x) {
        const float e = std::fabs((float)x - 61.f) - 13.f - 2.5f * (float)(y - 36);
        if (e < 0.f && ((x + y) & 1)) p.set(x, y, ri(60.f + 170.f * glow));
    }
    // door: light all round it, someone walks past behind
    p.fill(45, 2, 77, 36, ri(90.f + 150.f * glow));
    p.box(47, 4, 75, 35, 60, 26);
    p.box(51, 7, 71, 17, 84, 20); p.box(51, 21, 71, 32, 84, 20);
    p.disc(72.f, 20.f, 1.3f, 1.3f, 220);
    p.hl(48, 74, 36, ri(120.f + 135.f * glow));
    const float who = std::fmod((float)t_ * 0.35f, 150.f) - 60.f;
    for (int k = 0; k < 2; ++k) { const int x = 48 + ri(who) + 5 * k; if (x >= 48 && x < 72) p.hl(x, x + 2, 36, 40); }
    // a picture that never hangs straight again
    const float a = swing_ * s.a, ca = std::cos(a), sa = std::sin(a), nx = 23.f, ny = 4.f;
    auto X = [&](float x, float y) { return nx + x * ca - y * sa; };
    auto Y = [&](float x, float y) { return ny + x * sa + y * ca; };
    p.set(23, 4, 220);
    p.line(nx, ny, X(-7, 6), Y(-7, 6), 120); p.line(nx, ny, X(7, 6), Y(7, 6), 120);
    p.line(X(-11, 6), Y(-11, 6), X(11, 6), Y(11, 6), 200); p.line(X(11, 6), Y(11, 6), X(11, 22), Y(11, 22), 200);
    p.line(X(11, 22), Y(11, 22), X(-11, 22), Y(-11, 22), 200); p.line(X(-11, 22), Y(-11, 22), X(-11, 6), Y(-11, 6), 200);
    p.line(X(-8, 19), Y(-8, 19), X(-2, 11), Y(-2, 11), 130); p.line(X(-2, 11), Y(-2, 11), X(3, 17), Y(3, 17), 130);
    p.line(X(3, 17), Y(3, 17), X(5, 14), Y(5, 14), 130); p.line(X(5, 14), Y(5, 14), X(8, 19), Y(8, 19), 130);
    // the glass on the shelf: rings on every thud
    p.hl(88, 112, 26, 190); p.hl(90, 110, 27, 80); p.set(92, 28, 120); p.set(108, 28, 120);
    p.vl(96, 16, 25, 170); p.vl(103, 16, 25, 170); p.hl(96, 103, 25, 170);
    for (int x = 97; x < 103; ++x) p.vl(x, 20 + ri(1.2f * hit_ * s.a * std::sin((float)x * 2.1f + (float)t_)), 24, 96);
    if (hit_ * s.a > 0.25f) { p.line(93, 14, 91, 12, 200); p.line(106, 14, 108, 12, 200); p.vl(99, 10, 12, 200); }
}

void Scenes::arena(Pic& p, const SceneIn& s) const {
    const float on = s.lvl * s.a;
    // far away: roof truss, stage, two hanging PA lines
    p.hl(30, 86, 1, 90);
    for (int x = 30; x < 86; x += 4) { p.set(x + 1, 2, 80); p.set(x + 3, 0, 80); }
    for (int k = 0; k < 4; ++k) {                            // beams
        const float x = 40.f + 12.f * (float)k, sw = 5.f * std::sin((float)t_ * 0.03f + (float)k * 1.7f);
        for (int y = 3; y < 13; ++y) {
            const float u = (float)(y - 2) / 11.f, w = 0.4f + 2.f * u, c = x + sw * u;
            for (int q = (int)std::floor(c - w); q <= (int)std::ceil(c + w); ++q) p.mix(q, y, 200.f, (0.10f + 0.5f * on) * gui::clamp01(w + 0.5f - std::fabs((float)q - c)) * (1.f - 0.5f * u));
        }
    }
    p.box(42, 12, 74, 16, 170, 50);
    p.vl(58, 9, 12, 235); p.set(58, 8, 235); p.set(57, 10, 200); p.set(59, 11, 200); // one figure at the microphone
    p.vl(60, 10, 12, 130);
    for (int k = 0; k < 5; ++k) {
        const int i = ri(130.f + 125.f * on);
        p.fill(35 - k / 3, 3 + 2 * k, 37 - k / 3, 3 + 2 * k, i);
        p.fill(79 + k / 3, 3 + 2 * k, 81 + k / 3, 3 + 2 * k, i);
    }
    // empty seats, row after row, darker towards us; every hit rolls over them and comes back
    for (int row = 0; row < 6; ++row) {
        const float y0 = 20.f + 3.6f * (float)row, bend = 4.f + 0.8f * (float)row, gap = 3.f + 0.45f * (float)row;
        for (float x = std::fmod((float)row * 1.7f, gap); x < 116.f; x += gap) {
            const float u = (x - 58.f) / 58.f, y = y0 - bend * u * u;
            float i = 92.f - 6.f * (float)row;
            const float dist = std::hypot((x - 58.f) * 0.42f, y - 14.f);
            for (float e : echo_) if (e >= 0.f) {
                const float front = 1.3f * e, back = 62.f - 1.3f * e;
                const float near = std::min(std::fabs(dist - front), std::fabs(dist - back) + 0.6f);
                if (near < 2.2f) i += (1.f - near / 2.2f) * 170.f * s.a * (1.f - e / 62.f);
            }
            const int c = ri(std::min(i, 255.f));
            p.set(ri(x), ri(y), c);
            p.set(ri(x) + 1, ri(y), c);
            if (row > 2) { p.set(ri(x), ri(y) + 1, c * 2 / 3); p.set(ri(x) + 1, ri(y) + 1, c * 2 / 3); }
        }
    }
    // somebody has to sweep
    const float jx = std::fmod((float)t_ * 0.11f, 150.f) - 16.f, u = (jx - 58.f) / 58.f;
    const int x = ri(jx), y = ri(27.f - 5.5f * u * u);
    p.vl(x, y - 3, y, 190); p.set(x, y - 4, 230);
    p.line((float)x + 1.f, (float)y - 2.f, (float)x + 3.f + ((t_ / 14 & 1) ? 1.f : 0.f), (float)y + 1.f, 150);
}

// ------------------------------------------------------------------ phone
void Scenes::call(Pic& p, const SceneIn& s) const {
    // the set
    p.hl(66, 114, 39, 110);
    for (int y = 20; y <= 38; ++y) { const float w = 14.f + 0.45f * (float)(y - 20); p.hl(ri(90.f - w), ri(90.f + w), y, 38); }
    p.line(76, 20, 68, 38, 200); p.line(104, 20, 112, 38, 200); p.hl(68, 112, 38, 200);
    p.hl(76, 104, 20, 200);
    p.vl(78, 14, 20, 200); p.vl(80, 16, 20, 128); p.vl(102, 14, 20, 200); p.vl(100, 16, 20, 128); // empty cradle
    p.hl(78, 82, 14, 200); p.hl(98, 102, 14, 200);
    p.disc(90.f, 29.f, 8.6f, 7.6f, 90);
    p.ring(90.f, 29.f, 8.6f, 7.6f, 220);
    for (int k = 0; k < 10; ++k) { const float b = 0.9f + 0.52f * (float)k; p.disc(90.f + 6.f * std::cos(b), 29.f + 5.2f * std::sin(b), 0.9f, 0.9f, 10); }
    p.disc(90.f, 29.f, 2.4f, 2.2f, 170);
    // handset off the hook
    p.ring(22.f, 31.f, 19.f, 22.f, 60, 5.f, kPi * 1.12f, kPi * 1.88f);
    p.ring(22.f, 31.f, 21.4f, 24.4f, 210, 1.f, kPi * 1.1f, kPi * 1.9f);
    p.ring(22.f, 31.f, 16.6f, 19.6f, 150, 1.f, kPi * 1.16f, kPi * 1.84f);
    for (int k = 0; k < 2; ++k) {
        const float x = k ? 39.f : 5.f;
        p.box(ri(x) - 4, 21, ri(x) + 5, 29, 200, 60, 1);
        for (int q = 0; q < 3; ++q) p.set(ri(x) - 1 + 2 * q, 27, 200);
    }
    const int arcs = ri(3.f * gui::clamp01(s.lvl * s.a * 1.3f));
    for (int k = 0; k < arcs; ++k) p.ring(5.f, 31.f, 4.f + 3.f * (float)k, 2.f + 2.6f * (float)k, 190.f - 40.f * (float)k, 1.f, 0.5f, kPi - 0.5f);
    // the coiled cord carries the voice: its sag is the wave
    float lx = 0.f, ly = 0.f;
    for (int k = 0; k <= 84; ++k) {
        const float u = (float)k / 84.f, th = u * 2.f * kPi * 10.f, env = std::sin(u * kPi);
        const float wv = s.wave[std::min(63, (int)(u * 63.f))] * 7.f * env * s.a;
        const float x = 40.f + 31.f * u + 1.6f * std::sin(th);
        const float y = std::min(38.f, 30.f + 3.f * u + 4.f * env + wv + 2.f * std::cos(th));
        if (k) p.line(lx, ly, x, y, 130.f + 60.f * std::sin(th));
        lx = x; ly = y;
    }
}

void Scenes::phone(Pic& p, const SceneIn& s) const {
    const float on = s.lvl * s.a;
    // it buzzes across the table
    const int dx = on > 0.45f && s.run ? ((t_ & 1) ? 1 : 0) + ri(hit_) : 0;
    p.hl(2, 113, 35, 128); p.hl(6, 109, 37, 60, 2);
    p.box(22 + dx, 4, 88 + dx, 33, 210, 40, 3);
    p.box(29 + dx, 7, 80 + dx, 30, 110, 8);
    p.vl(25 + dx, 16, 21, 110);
    // on its screen: the sound it is trying to play
    for (int k = 0; k < 50; ++k) {
        const float w = s.wave[k + 7] * s.a;
        const int h = ri(std::fabs(w) * 10.f);
        p.vl(30 + dx + k, 18 - h, 18 + h, h ? 215 : 100);
    }
    for (int k = 0; k < 6; ++k) p.set(84 + dx, 13 + 2 * k, ri(110.f + 145.f * on));
    const int arcs = ri(4.f * gui::clamp01(on * 1.2f));
    for (int k = 0; k < arcs; ++k) { const float r = 5.f + 5.f * (float)k + hit_; p.ring(88.f + (float)dx, 18.f, r, r, 210.f - 36.f * (float)k, 1.f, -0.8f, 0.8f); }
    if (dx) { p.line(16, 27, 14, 31, 128); p.line(12, 25, 9, 31, 90); }
}

// ------------------------------------------------------------------ beat
void Scenes::sampler(Pic& p, const SceneIn& s) const {
    p.box(3, 1, 112, 38, 200, 36, 1);
    // the display shows the real signal in steps
    p.box(7, 4, 57, 22, 128, 6);
    p.hl(8, 56, 13, 56, 2);
    int last = 13;
    for (int k = 0; k < 12; ++k) {
        const int y = 13 - ri(std::clamp(s.wave[k * 5 + 2], -1.f, 1.f) * 4.f * s.a) * 2;
        const int x = 8 + 4 * k;
        if (k) p.vl(x, std::min(last, y), std::max(last, y), 200);
        p.hl(x, x + 4, y, 235);
        last = y;
    }
    p.box(7, 26, 43, 34, 128, 10); p.hl(10, 40, 30, 90); p.set(40, 32, s.run && (t_ & 4) ? 255 : 80); // disk slot
    for (int k = 0; k < 2; ++k) {
        const float x = 49.f + 8.f * (float)k;
        p.disc(x, 30.f, 3.f, 3.f, 80); p.ring(x, 30.f, 3.f, 3.f, 180);
        p.line(x, 30.f, x + 2.f * std::cos(-2.2f + (float)k), 30.f + 2.f * std::sin(-2.2f + (float)k), 250);
    }
    // pads: every attack strikes one
    for (int k = 0; k < 16; ++k) {
        const int x = 65 + (k % 4) * 11, y = 4 + (k / 4) * 8;
        const float g = pad_[k] * (0.3f + 0.7f * s.a);
        p.box(x, y, x + 9, y + 6, ri(116.f + 139.f * g), ri(44.f + 200.f * g));
    }
}

void Scenes::dusty(Pic& p, const SceneIn& s) const {
    // light from the attic window, with everything that floats in it
    for (int y = 0; y < 40; ++y) for (int x = 48; x < 116; ++x) {
        const float c = 108.f - 0.62f * (float)y, w = 7.f + 0.5f * (float)y;
        if (std::fabs((float)x - c) < w && ((x * 3 + y * 5) & 7) < 3) p.set(x, y, 42 - y / 3);
    }
    // crate of records
    for (int k = 0; k < 9; ++k) { const int x = 78 + 3 * k; p.line((float)x, 22.f - (float)((k * 5) % 4), (float)x + 1.f, 30.f, k == 4 ? 210.f : 120.f); }
    p.box(74, 27, 108, 38, 180, 34);
    p.hl(75, 107, 32, 90); p.box(86, 29, 96, 30, 110, 0);
    motes_.each([&](const gui::Particle& m) {
        const float f = std::min(1.f, std::min(m.age / 12.f, m.life / 20.f));
        p.mix(ri(m.x), ri(m.y), 235.f, f * (0.35f + 0.5f * s.a));
    });
    // one bar that never ends: 16 steps round the record
    const float cx = 32.f, cy = 20.f, an = turn_ * 0.08f;
    p.disc(cx, cy, 14.f, 14.f, 24);
    for (int k = 0; k < 4; ++k) p.ring(cx, cy, 13.f - 2.2f * (float)k, 13.f - 2.2f * (float)k, 58);
    p.ring(cx, cy, 14.f, 14.f, 150);
    p.disc(cx, cy, 4.6f, 4.6f, 170);
    p.line(cx + 1.5f * std::cos(an), cy + 1.5f * std::sin(an), cx + 3.6f * std::cos(an), cy + 3.6f * std::sin(an), 20, 1.4f);
    p.set(32, 20, 10);
    const int step = (int)std::floor(s.beat * 4.f) & 15;
    for (int k = 0; k < 16; ++k) {
        const float b = -kPi * 0.5f + (float)k * kPi / 8.f;
        const int x = ri(cx + 18.f * std::cos(b)), y = ri(cy + 18.f * std::sin(b));
        const int age = (step - k) & 15;
        const int i = s.run && age < 5 ? 255 - 34 * age : k % 4 == 0 ? 150 : 84;
        p.set(x, y, i); p.set(x + 1, y, i);
        if (s.run && age == 0) { p.set(x, y + 1, i); p.set(x + 1, y + 1, i); p.set(x, y - 1, i); p.set(x + 1, y - 1, i); }
    }
}

void Scenes::disco(Pic& p, const SceneIn& s) const {
    const float light = 1.f - 0.85f * s.pump;                // the lights duck with the pump
    const float cx = 58.f, cy = 16.f, r = 12.f;
    // beams through the smoke
    const float rot = turn_ * 0.088f, rc = std::cos(rot), rs = std::sin(rot);
    for (int y = 0; y < 33; ++y) for (int x = 0; x < 116; ++x) {
        const float dx = (float)x - cx, dy = (float)y - cy, d = std::sqrt(dx * dx + dy * dy);
        if (d < r + 1.f) continue;
        const float c1 = dx / d, s1 = dy / d, c2 = c1 * c1 - s1 * s1, s2 = 2.f * c1 * s1, c4 = c2 * c2 - s2 * s2, s4 = 2.f * c2 * s2;
        const float w = std::fabs(s4 * rc + c4 * rs);        // |sin| of four times the angle: eight beams
        if (w < 0.34f) { const float k = (1.f - w / 0.34f) * light * (1.f - d / 78.f); p.set(x, y, ri(std::max(0.f, 105.f * k))); }
    }
    // floor: one more tile row lights up on every quarter
    const int q = (int)std::floor(s.beat) & 3;
    for (int y = 33; y < 40; ++y) {
        const float z = (float)(y - 29) / 10.f;
        for (int x = 0; x < 116; ++x) {
            const float u = ((float)x - 58.f) / (z * 26.f) + 64.f;
            const int tile = (int)std::floor(u), row = y < 35 ? 0 : 1;
            const bool edge = u - std::floor(u) < 0.045f / z || y == 33 || y == 35;
            const bool lit = s.run && ((tile + row + q) & 3) == 0;
            p.set(x, y, edge ? 70 : lit ? ri(60.f + 150.f * light) : 26);
        }
    }
    p.vl(58, 0, 4, 150);
    // the ball
    for (int y = -13; y <= 13; ++y) for (int x = -13; x <= 13; ++x) {
        const float fy = (float)y / r, fx = (float)x / r, d = fx * fx + fy * fy;
        if (d > 1.f) continue;
        const float lat = std::asin(fy), cl = std::max(0.08f, std::cos(lat)), lon = std::asin(std::clamp(fx / cl, -1.f, 1.f)) + turn_ * 0.05f;
        const float a = lat * 4.2f + 20.f, b = lon * 4.2f * cl + 40.f;
        const int ia = (int)std::floor(a), ib = (int)std::floor(b);
        const uint32_t h = (uint32_t)(ia * 7919 + ib * 104729) * 2654435761u;
        float i = 70.f + (float)(h >> 24) * 0.55f;
        const float hl = gui::clamp01(1.f - std::hypot(fx + 0.4f, fy + 0.4f) * 1.1f);
        i = (i + 110.f * hl) * (0.45f + 0.55f * light);
        if (a - std::floor(a) < 0.24f || b - std::floor(b) < 0.24f) i *= 0.45f;
        p.set(58 + x, 16 + y, ri(std::min(255.f, i)));
    }
    if (light > 0.6f) for (int k = 0; k < 3; ++k) {          // glints
        const float b = (float)((t_ / 5 + (unsigned)k * 7) % 19) * 0.33f + (float)k * 2.f;
        const int x = ri(cx + 9.f * std::cos(b)), y = ri(cy + 9.f * std::sin(b));
        p.set(x, y, 255); p.mix(x - 1, y, 255, 0.5f); p.mix(x + 1, y, 255, 0.5f); p.mix(x, y - 1, 255, 0.5f); p.mix(x, y + 1, 255, 0.5f);
    }
}

void Scenes::handheld(Pic& p, const SceneIn& s) const {
    p.box(4, 0, 111, 39, 200, 40, 4);
    p.box(29, 2, 86, 36, 110, 66, 1);
    p.box(32, 4, 83, 33, 128, 14);
    // cross and buttons
    p.fill(15, 13, 18, 24, 170); p.fill(11, 17, 22, 20, 170); p.fill(16, 18, 17, 19, 90);
    const bool air = jumpY_ > 0.f;
    p.disc(95.f, 22.f, 3.4f, 3.4f, air ? 250.f : 120.f); p.ring(95.f, 22.f, 3.4f, 3.4f, 200);
    p.disc(103.f, 15.f, 3.4f, 3.4f, 120); p.ring(103.f, 15.f, 3.4f, 3.4f, 200);
    for (int k = 0; k < 4; ++k) p.line(94.f + 4.f * (float)k, 34.f, 97.f + 4.f * (float)k, 30.f, 90.f + 100.f * s.lvl * s.a);
    p.fill(12, 30, 16, 31, 110); p.fill(19, 30, 23, 31, 110);
    // the game: it jumps when you hit a note
    p.clip(33, 5, 82, 32);
    for (int k = 0; k < 3; ++k) { const int x = 88 - ri(std::fmod(ground_ * 0.3f + 26.f * (float)k, 78.f)); p.hl(x, x + 7, 11 + 3 * (k % 2), 62); p.hl(x + 2, x + 5, 10 + 3 * (k % 2), 62); }
    p.hl(33, 82, 29, 170);
    for (int x = 33; x <= 82; ++x) if (((x + ri(ground_)) % 8) == 0) p.vl(x, 30, 32, 96);
    for (int k = 0; k < 3; ++k) {
        const int x = 44 + ri(40.f * (float)k - std::fmod(ground_, 40.f));
        p.box(x, 25, x + 3, 28, 200, 80);
        if (jumpY_ < 6.f || k) { p.set(x + 1, 17, 230); p.set(x + 2, 17, 230); p.set(x + 1, 18, 230); p.set(x + 2, 18, 230); }
    }
    if (bump_ == 0 || (bump_ & 2)) {
        const int x = 42, y = 23 - ri(std::min(jumpY_, 14.f)), leg = air ? 0 : (int)(ground_ * 0.4f) & 1;
        p.fill(x + 1, y, x + 3, y + 1, 255); p.fill(x, y + 2, x + 3, y + 3, 230); p.set(x + 3, y, 60);
        p.set(x + (leg ? 0 : 1), y + 4, 255); p.set(x + (leg ? 3 : 2), y + 4, 255); p.set(x + (leg ? 0 : 1), y + 5, 255); p.set(x + (leg ? 3 : 2), y + 5, 255);
    }
    p.digit(75, 6, coins_ / 10, 170); p.digit(79, 6, coins_ % 10, 170);
    p.noClip();
}

} // namespace pat
