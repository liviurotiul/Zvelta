#include "patina_metal.h"
#include <algorithm>
#include <cmath>

namespace pat {

namespace {
using gui::mixColour;

uint32_t hash2(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x8DA6B343u ^ (uint32_t)y * 0xD8163841u ^ seed * 0xCB1AB31Fu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
float rnd(int x, int y, uint32_t seed) { return (float)(hash2(x, y, seed) >> 8) * (1.f / 16777216.f); }
float noise(float x, float y, uint32_t seed) { // smooth value noise
    const int ix = (int)std::floor(x), iy = (int)std::floor(y);
    const float fx = gui::easeInOut(x - (float)ix), fy = gui::easeInOut(y - (float)iy);
    const float a = rnd(ix, iy, seed), b = rnd(ix + 1, iy, seed), c = rnd(ix, iy + 1, seed), d = rnd(ix + 1, iy + 1, seed);
    return (a + (b - a) * fx) * (1.f - fy) + (c + (d - c) * fx) * fy;
}
// everything people read or hold stays clear of verdigris: {area, how much later it turns}
struct Keep { gui::Rect r; float w; };
const Keep kKeep[] = {
    {{82, 116, 256, 236}, 0.62f},                           // device list
    {{28, 158, 73, 218}, 0.45f},                            // rotary: worn by the hand
    {{284, 146, 356, 226}, 0.5f},                           // MIX
    {{258, 203, 296, 214}, 0.75f}, {{346, 203, 380, 214}, 0.75f}, // CLEAN, FULL
    {{100, 103, 180, 113}, 0.75f}, {{300, 103, 340, 113}, 0.75f}, // section titles
    {{16, 252, 190, 269}, 0.85f}, {{290, 252, 384, 266}, 0.75f},  // mark, name, lamps
};
}

void Metal::build() {
    const size_t n = (size_t)W * H;
    px_.assign(n, 0);
    from_.assign(n, 255);
    grain_.assign(n, 0);
    rub_.assign(n, 0);
    sheen_.assign(n, 0);
    lut_.assign(64 * 32 * 4, 0);
    lutAge_ = -1;

    // runs: below the window, below the seams and below the screws, water leaves a green trail
    std::vector<float> drip(n, 9.f);
    gui::Rng rng(0x1889u);
    auto run = [&](float x, int y0, float len, float width, float start) {
        for (int y = y0; y < std::min(H, y0 + (int)len); ++y) {
            const float u = (float)(y - y0) / len, w = width * (1.f - 0.65f * u) + (u > 0.9f ? 0.5f : 0.f);
            x += rng.range(-0.18f, 0.18f);
            for (int q = (int)std::floor(x - w); q <= (int)std::ceil(x + w); ++q) {
                if (q < 0 || q >= W) continue;
                const float e = std::fabs((float)q - x) / std::max(0.6f, w);
                float& d = drip[(size_t)y * W + q];
                d = std::min(d, start + 0.55f * u + 0.18f * e * e);
            }
        }
    };
    for (int k = 0; k < 34; ++k) run(rng.range(16.f, 384.f), 98, rng.range(5.f, 14.f), rng.range(0.8f, 2.2f), rng.range(0.30f, 0.62f));
    for (int k = 0; k < 30; ++k) run(rng.range(8.f, 392.f), 103, rng.range(10.f, 62.f), rng.range(0.7f, 2.0f), rng.range(0.34f, 0.70f));
    for (int k = 0; k < 6; ++k) run(259.f + rng.range(-1.5f, 1.5f), 114, rng.range(40.f, 120.f), rng.range(1.0f, 2.2f), rng.range(0.4f, 0.6f));
    for (float x : {9.f, 391.f}) for (int y : {12, 112}) for (int k = 0; k < 3; ++k)
        run(x + rng.range(-2.f, 2.f), y, rng.range(20.f, 60.f), rng.range(1.0f, 2.4f), rng.range(0.28f, 0.45f));

    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = (size_t)y * W + x;
            const float fx = (float)x, fy = (float)y;
            const float n1 = noise(fx / 31.f, fy / 24.f, 1), n2 = noise(fx / 12.f, fy / 10.f, 2), n3 = noise(fx / 4.5f, fy / 4.f, 3);
            const float cloud = 0.5f * n1 + 0.32f * n2 + 0.18f * n3;
            // how close to an edge where water stands
            float e = (float)std::min(std::min(x, W - 1 - x), std::min(y, H - 1 - y));
            e = std::min(e, y >= 98 ? std::fabs(fy - 101.f) * 1.5f : 99.f);          // seam under the window
            e = std::min(e, y <= 251 ? (251.f - fy) * 1.1f : (fy - 251.f) * 2.f);     // seam above the strip
            if (y >= 114 && y <= 249) e = std::min(e, std::fabs(fx - 259.5f) * 1.6f); // groove
            if (y >= 5 && y <= 100) e = std::min(e, x < 18 ? 17.f - fx : x > 381 ? fx - 382.f : 99.f); // window frame
            float keep = 0.f;
            for (const Keep& k : kKeep) {
                const float dx = std::max(0.f, std::max((float)k.r.x0 - fx, fx - (float)k.r.x1)), dy = std::max(0.f, std::max((float)k.r.y0 - fy, fy - (float)k.r.y1));
                keep = std::max(keep, k.w * gui::easeInOut(1.f - (std::sqrt(dx * dx + dy * dy) - 14.f * (n1 - 0.5f)) / 26.f));
            }
            float t = 0.60f + 1.7f * (cloud - 0.36f) - 0.42f * std::exp(-e / 7.f);
            t = std::min(t, drip[i] + 0.25f * (n3 - 0.4f));
            t += keep;
            from_[i] = (uint8_t)std::lround(std::clamp(t, 0.12f, 1.9f) * (float)kAges);
            const int g = (int)(hash2(x, y, 5) & 255);
            grain_[i] = (uint8_t)(g > 236 ? 3 : g > 176 ? 2 : g < 40 ? 0 : 1); // how much lighter or darker the green is
            // brushed lines across, and a broad reflection from the upper left
            const float brush = 0.45f * (noise(fx / 90.f, fy, 7) - 0.5f) + 0.5f * (noise(fx / 22.f, fy, 8) - 0.5f) + 0.25f * (rnd(x / 3, y, 9) - 0.5f);
            const float refl = std::exp(-std::pow((fx + 0.8f * fy - 330.f) / 62.f, 2.f)) + 0.5f * std::exp(-std::pow((fx + 0.8f * fy - 130.f) / 26.f, 2.f));
            sheen_[i] = (int8_t)std::lround(std::clamp(30.f * brush + 46.f * refl - 13.f, -127.f, 127.f));
        }
    dirty(0, 0, W - 1, H - 1);
}

void Metal::dirty(int x0, int y0, int x1, int y1) {
    d0x_ = std::min(d0x_, std::max(0, x0)); d0y_ = std::min(d0y_, std::max(0, y0));
    d1x_ = std::max(d1x_, std::min(W - 1, x1)); d1y_ = std::max(d1y_, std::min(H - 1, y1));
    ++ver_;
}

void Metal::setAge(int age) {
    age = std::clamp(age, 0, kAges);
    if (age == age_) return;
    age_ = age;
    dirty(0, 0, W - 1, H - 1);
}

void Metal::rub(int x0, int y0, int x1, int y1) {
    const int R = 6;
    const float dx = (float)(x1 - x0), dy = (float)(y1 - y0), len2 = dx * dx + dy * dy;
    const int ax = std::max(0, std::min(x0, x1) - R), bx = std::min(W - 1, std::max(x0, x1) + R);
    const int ay = std::max(0, std::min(y0, y1) - R), by = std::min(H - 1, std::max(y0, y1) + R);
    if (ax > bx || ay > by) return;
    for (int y = ay; y <= by; ++y)
        for (int x = ax; x <= bx; ++x) {
            const float t = len2 > 0.f ? gui::clamp01(((float)(x - x0) * dx + (float)(y - y0) * dy) / len2) : 0.f;
            const float ex = (float)(x - x0) - t * dx, ey = (float)(y - y0) - t * dy, d2 = ex * ex + ey * ey;
            if (d2 > (float)(R * R)) continue;
            uint8_t& r = rub_[(size_t)y * W + x];
            const int to = (int)(235.f * (1.f - d2 / (float)(R * R)));
            if (to > r) r = (uint8_t)(r + (to - r + 1) * 5 / 8);
        }
    r0x_ = std::min(r0x_, ax); r0y_ = std::min(r0y_, ay); r1x_ = std::max(r1x_, bx); r1y_ = std::max(r1y_, by);
    dirty(ax, ay, bx, by);
}

void Metal::step() {
    if (r1x_ < r0x_ || (++tick_ & 3)) return;       // every 4th frame is enough for something that takes 10 s
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = r0y_; y <= r1y_; ++y) {
        uint8_t* r = &rub_[(size_t)y * W];
        for (int x = r0x_; x <= r1x_; ++x) if (r[x]) {
            r[x] = (uint8_t)(r[x] > 3 ? r[x] - 3 : 0);
            x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = y;
        }
    }
    dirty(r0x_, r0y_, r1x_, r1y_);
    r0x_ = x0; r0y_ = y0; r1x_ = x1; r1y_ = y1;
}

const std::vector<uint32_t>& Metal::picture() {
    if (d1x_ < d0x_) return px_;
    // tables for this age: bare metal by brightness, and patina by depth and grain
    const float a = (float)age_ / (float)kAges;
    uint32_t bare[2][64]; // [as it is now, freshly polished]
    for (int k = 0; k < 2; ++k) {
        const float t = k ? 0.f : gui::easeInOut(std::min(1.f, a * 1.5f));      // copper goes dull first, then green
        const uint32_t lo = mixColour(0x4A2616, 0x2B241C, t), mid = mixColour(0x74412A, 0x3D3328, t), hi = mixColour(0xC98A62, 0x64523E, t);
        for (int q = 0; q < 64; ++q) { const float u = (float)q / 63.f; bare[k][q] = u < 0.5f ? mixColour(lo, mid, u * 2.f) : mixColour(mid, hi, u * 2.f - 1.f); }
    }
    static const uint32_t verd[6] = {0x2A2A20, 0x2C4036, 0x335A4B, 0x427563, 0x57937D, 0x83C4A8};
    float thick[32];
    for (int d = 0; d < 32; ++d) thick[d] = d < 3 ? 0.5f : std::min(0.9f, 0.42f + 0.022f * (float)d);
    // a dark rim, then thin green that lets the metal through, then a pale crust where it is oldest
    auto patina = [&](uint32_t c, int d, int gr) {
        const int lv = std::clamp((d < 3 ? 0 : d < 7 ? 1 : d < 15 ? 2 : d < 27 ? 3 : 4) + (d >= 3 ? gr - 1 : 0), 0, 5);
        return d > 0 ? mixColour(c, verd[lv], thick[d]) : c;
    };
    if (lutAge_ != age_) {
        lutAge_ = age_;
        uint32_t* to = lut_.data();
        for (int q = 0; q < 64; ++q) for (int d = 0; d < 32; ++d) for (int gr = 0; gr < 4; ++gr) *to++ = patina(bare[0][q], d, gr);
    }
    for (int y = d0y_; y <= d1y_; ++y)
        for (int x = d0x_; x <= d1x_; ++x) {
            if (x == 24 && y >= 16 && y <= 90) x = 376;     // behind the window
            const size_t i = (size_t)y * W + x;
            const int q = std::clamp((sheen_[i] + 64) >> 1, 0, 63), r = rub_[i], gr = grain_[i];
            const int d = std::clamp(age_ - (int)from_[i] - (r * kAges >> 7), 0, 31);
            px_[i] = r ? patina(mixColour(bare[0][q], bare[1][q], (float)r * (1.f / 255.f)), d, gr) : lut_[(size_t)(q * 128 + d * 4 + gr)];
        }
    d0x_ = W; d0y_ = H; d1x_ = d1y_ = -1;
    return px_;
}

uint32_t Metal::brass(uint32_t clean, int band, int x, int y, float age) {
    const uint32_t h = hash2(x, y, 11) & 255;
    uint32_t c = mixColour(clean, 0x6E5C40, 0.42f * age);
    const float grow = age - 0.25f - 0.16f * (float)band;   // the lit side is the one that gets touched
    if ((float)h < 150.f * grow) c = mixColour(c, 0x4E8C78, 0.62f);
    return c;
}

} // namespace pat
