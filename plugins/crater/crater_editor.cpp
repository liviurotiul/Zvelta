// CRATER editor: grey moon-dust case with a crater around every knob, a soot-black screen with ember phosphor.
//
// The screen is 19 px taller than the family's (the library is the instrument, so the key map gets the room) and the
// knobs below it are two heroes and five columns of small knobs. What each sound does on the moon:
//   bombs    leave a crater that glows, cools and slowly fills in     impacts  shock waves and a small dent
//   techno   ground ripples and sparks                                risers   lift the dust     swells  pull it in
// A riser or swell on its way is a meteor: its arc across the sky ends where and when it lands on the bar.
// Nothing here has a clock of its own: the picture depends only on the frame counter and what was played.
// (The Earth can be clicked. Somebody may come by. Loud hits are hard on visitors.)
#include "crater_editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "crater_core.h"

namespace crater {
namespace {

using gui::Canvas;
using gui::Rect;
namespace L = gui::layout;

constexpr int CW = 400, CH = 270;
// ---- material
constexpr uint32_t cCase = 0x3D3A38, cCaseHi = 0x6B6560, cCaseLo = 0x201E1D, cCaseDark = 0x141211;
constexpr uint32_t cInk = 0xEAE2D8, cInkHi = 0x1C1A19;
constexpr uint32_t cBezel = 0x1A1817, cBezelHi = 0x5A5550, cBezelLo = 0x0B0A09;
// ---- phosphor
constexpr uint32_t cScreen = 0x0D0706, cBright = 0xFF7A45, cMid = 0xD9502A, cDim = 0x84321F, cFaint = 0x3A1710;
constexpr uint32_t cAsh = 0xCFC5BB, cHot = 0xFFE9C8;
constexpr uint32_t kSec[kSections] = {0xFF5A2E, 0xE6D8C6, 0xFFB93E, 0x86B2E0, 0xFF4470};   // bombs, impacts, risers, swells, techno

// ---- the taller screen and what is on it
constexpr Rect kScr{24, 14, 375, 110}, kBez{18, 8, 381, 116};
constexpr Rect kMoon{231, 47, 371, 80}, kInfo{231, 83, 371, 108};
constexpr int kMapX = 71, kMapY = 48, kPitchX = 13, kPitchY = 11, kCellW = 12, kCellH = 10, kKeysY = 104;
constexpr int kSplitX = 228;
// ---- knobs: 2 heroes and 5 small columns, 3 px between the sections
constexpr int kHero1 = 43, kHero2 = 102, kHeroY = 190, kColA = 156, kColB = 208, kColC = 257, kColD = 309, kColE = 361;
constexpr int kTopY = 159, kBotY = 218, kSepY = 119, kTitleY = 122;
struct Sect { const char* title; int x0, x1; };
constexpr Sect kSects[] = {{"SOUND", 16, 180}, {"TIME", 184, 281}, {"LOW", 285, 333}, {"OUTPUT", 337, 384}};
constexpr Rect kLedMidi{246, 253, 283, 268}, kLedRender{286, 253, 335, 268}, kLedSnare{338, 253, 381, 268};

const char* const kRowName[kSections] = {"BOMBS", "IMPACTS", "RISERS", "SWELLS", "TECHNO"};
const char* const kRowTitle[kSections] = {"Snare bombs  C1-B1", "Impacts  C2-B2", "Risers  C3-B3", "Swells  C4-B4", "Techno  C5-B5"};
const char* const kRowTip[kSections] = {
    "Snares blown up into huge dark rooms. A new bomb cuts off the last one. Classic Bomb sits on D1, where drum maps have the snare.",
    "Booms, drums, metal and gongs. They ring on together; only Deep Boom and Sub Drop cut each other off.",
    "Start one on a downbeat: it lands LENGTH bars later, exactly on the bar. A note later in the bar joins the riser on its way up.",
    "They rise out of silence and end on the next bar line. Each one names the hit to play there.",
    "Kicks with a rumble that pumps with your tempo, distorted slams and clanks. A new rumble kick cuts off the last one."};

// ---------------------------------------------------------------- one 7 x 7 picture per sound
struct Glyph { uint8_t note; const char* px; };
const Glyph kGlyphs[] = {
    {36, "..###../.#####./.#####./..###../......./#######/..###.."},   // Sub Bomb
    {38, "....##./...#..#/..###../.#####./.#####./.#####./..###.."},   // Classic Bomb
    {39, ".....#./...####/.#####./#####../.##.##./#..#..#/.##.##."},   // Cannon
    {40, "...#.../..###../.##.##./.#...#./.#.#.#./.#.#.#./###.###"},   // Cathedral Bomb
    {41, "#.....#/#..#..#/#.###.#/#.###.#/#.###.#/#..#..#/#.....#"},   // Gated Bomb
    {42, "......./#..#..#/#..#..#/##.##.#/##.##.#/#######/#######"},   // Pump Bomb
    {43, "...#.../..#.#../.#.#.#./#.###.#/.#.#.#./..#.#../...#..."},   // Metal Bomb
    {44, "...##../...#.#./...#..#/...#.../.###.../####.../.##...."},   // Tonal Bomb
    {45, "#..#..#/.#.#.#./..###../#######/..###../.#.#.#./#..#..#"},   // Blast Bomb
    {48, "#######/#######/.#####./.#####./..###../..###../...#..."},   // Deep Boom
    {49, "...#.../...#.../.#.#.#./..###../...#.../......./#######"},   // Sub Drop
    {50, "...#.../..###../..###../.#####./.#####./#######/#######"},   // Trailer Hit
    {51, "....##./...##../..##.../.#####./...##../..##.../.##...."},   // Distant Thunder
    {52, "#.....#/.#...#./.#####./#.....#/#######/#.....#/.#####."},   // War Drums
    {53, "...#.../..###../.#####./#######/.#####./..###../...#..."},   // Metal Hit
    {54, "######./#######/..####./...##../...##../..####./.######"},   // Steel Slam
    {55, "..###../.#...#./#.....#/#..#..#/#.....#/.#...#./..###.."},   // Ash Gong
    {56, "#..#..#/.#.#.#./..###../###.###/..###../.#.#.#./#..#..#"},   // Frozen Hit
    {60, "....##./......#/######./......./####.../....#../...#..."},   // Dark Air
    {61, "#######/......./.#####./......./..###../......./...#..."},   // Vacuum
    {62, "...####/.....##/....#.#/...#..#/..#..../.#...../#......"},   // Tension
    {63, "....###/....#../..###../..#..../###..../#....../......."},   // Endless
    {64, "......#/......#/...#..#/...#..#/#..#..#/#..#..#/#..#..#"},   // Machine Pump
    {65, "...#.../...#.../.#####./#######/...#.../...#.../..###.."},   // Reverse Crash
    {66, "#.....#/.#...#./..#.#../...#.../..#.#../.##.##./##...##"},   // Snare Roll
    {72, "......#/....###/..#####/#######/..#####/....###/......#"},   // Reverse Boom
    {73, "......#/....###/..#####/#######/......./#######/......."},   // Sub Swell
    {74, "..#..../.#..##./#..####/##.####/#..####/.#..##./..#...."},   // Reverse Bomb
    {75, "......#/......#/....#.#/....#.#/..#.#.#/..#.#.#/#.#.#.#"},   // Delay Swell
    {76, "......#/....##./..##..#/##..###/..##..#/....##./......#"},   // Trailer Swell
    {77, "...#..#/..#..##/.#..###/#..####/.#..###/..#..##/...#..#"},   // Reverse Metal
    {78, "..####./.#....#/#..#..#/#.##..#/#..#..#/.#....#/..####."},   // Reverse Gong
    {84, ".###.../#####.#/#####.#/#####.#/#####.#/#####.#/.###..."},   // Rumble Kick
    {85, ".###.#./#.#.#.#/##.##.#/#.#.#.#/##.##.#/#.#.#.#/.###.#."},   // Dirty Rumble
    {86, "...#.../..###../.#####./#######/#.....#/#.###.#/#.###.#"},   // Warehouse Slam
    {87, "......./.##..../####.#./####.#.#/####.#./.##..../......."},  // Echo Bomb
    {88, ".#####./##...##/##...##/.######/.....##/....##./.####.."},   // Driven 909 Bomb
    {89, "...#.../..###../.#####./#######/......./#.#.#.#/.#.#.#."},   // Rumble Impact
    {90, ".#####./##...##/##...##/.#####./##...##/##...##/.#####."},   // Concert 808
    {91, ".#...#./.#...#./.#...#./.#####./...#.../...#.../...#..."},   // Resonator Hit
    {92, ".#.#.#./#######/.##.##./##...##/.##.##./#######/.#.#.#."},   // Factory Clank
    {93, "#..#.##/.##.#../#.##.#./.#..##./##.#..#/..##.#./#.#..##"},   // Noise Blast
    {94, "...#..#/..##.##/.##.##./##.##../.##.##./..##.##/...#..#"},   // Reverse Rumble
};
const char* glyphFor(int note) { for (const Glyph& g : kGlyphs) if (g.note == note) return g.px; return nullptr; }

// ---------------------------------------------------------------- small helpers
float sat(float t) { return !(t > 0.f) ? 0.f : t > 1.f ? 1.f : t; }
uint32_t mix(uint32_t a, uint32_t b, float t) {
    const int k = (int)(sat(t) * 256.f + 0.5f);
    const auto ch = [&](int s) { const int x = (int)((a >> s) & 255), y = (int)((b >> s) & 255); return (uint32_t)(x + (((y - x) * k) >> 8)) << s; };
    return ch(16) | ch(8) | ch(0);
}
uint32_t light(uint32_t a, uint32_t b, float t) {            // light on top: a + b * t
    const auto ch = [&](int s) { return (uint32_t)std::min(255.f, (float)((a >> s) & 255) + (float)((b >> s) & 255) * t) << s; };
    return t <= 0.f ? a : ch(16) | ch(8) | ch(0);
}
uint32_t hash(int x, int y, uint32_t seed = 0) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
float hash1(int x, int y, uint32_t seed = 0) { return (float)(hash(x, y, seed) >> 8) * (1.f / 16777216.f); }
float noise(float x, float y, uint32_t seed) {               // smooth value noise, 0..1
    const int ix = (int)std::floor(x), iy = (int)std::floor(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    const float a = hash1(ix, iy, seed), b = hash1(ix + 1, iy, seed), c = hash1(ix, iy + 1, seed), d = hash1(ix + 1, iy + 1, seed);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}
struct Dice {
    uint32_t s = 0x43524154u;
    float uni() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) * (1.f / 16777216.f); }
    float bi() { return uni() * 2.f - 1.f; }
};
void noteName(int note, char* b, size_t n) {                 // Live's octaves: 36 = C1
    static const char* const k[] = {"C", "C$", "D", "D$", "E", "F", "F$", "G", "G$", "A", "A$", "B"};
    std::snprintf(b, n, "%s%d", k[note % 12], note / 12 - 2);
}
bool blackKey(int col) { return col == 1 || col == 3 || col == 6 || col == 8 || col == 10; }
// the 5x7 font has no sharp sign ('#' is a solid block): "$" stands for it here
void putText(Canvas& c, int x, int y, const char* s, uint32_t col, int k = 1) {
    for (; *s; ++s, x += 6 * k) {
        if (*s != '$' && *s != '#') { const char t[2] = {*s, 0}; c.text(x, y, t, col, k); continue; }
        for (int i : {1, 3}) c.fill(x + i * k, y + k, k, 5 * k, col);
        for (int j : {2, 4}) c.fill(x, y + j * k, 5 * k, k, col);
    }
}
void upper(char* s) { for (; *s; ++s) *s = (char)std::toupper((unsigned char)*s); }

// The decoration switch of newer toolkits; older ones always animate
template <class E> auto motionOn(const E& e, int) -> decltype(e.animated()) { return e.animated(); }
template <class E> bool motionOn(const E&, long) { return true; }

// ================================================================== the moon
class Moon {
public:
    static constexpr int W = kMoon.x1 - kMoon.x0 + 1, H = kMoon.y1 - kMoon.y0 + 1, kHorizon = 13;
    static constexpr int kEarthX = 122, kEarthY = 5, kEarthR = 4;
    float size = 0.5f, dark = 0.5f, dirt = 0.5f;             // the knobs, for the weather
    bool motion = true;

    Moon() { for (int i = 0; i < 34; ++i) stars_[i] = {(int)(hash1(i, 1) * W), (int)(hash1(i, 2) * (kHorizon - 3)), hash1(i, 3), hash1(i, 4)}; }

    static void spot(int note, float& x, float& y) {
        static const float depth[kSections] = {27.f, 22.f, 20.f, 21.f, 29.f};
        x = 10.f + (float)(note % 12) * 11.f; y = depth[(note - kFirstNote) / 12];
    }
    void hit(const SoundDef& d, float v) {
        float x, y; spot(d.note, x, y);
        const uint32_t col = kSec[d.section];
        if (d.kind != K_HIT) { if (motion) burst(x, y, 4, 0.25f, col, 14); return; }
        x += 2.5f * dice_.bi(); y += 1.2f * dice_.bi();
        const float k = 0.75f + 0.5f * size;
        const int mess = (int)((8.f + 26.f * v) * (0.6f + 0.8f * dirt));
        flash(x, y, v, col);
        if (!motion) { dent(x, y, (2.f + 5.f * v) * k, 1.f, col); return; }     // decoration off: the light and the hole only
        if (d.section == S_BOMBS) {
            dent(x, y, (4.f + 6.5f * v) * k, 1.f, col);
            ring(x, y, 1.2f + 1.2f * v, (10.f + 26.f * v) * k, col);
            burst(x, y, mess, 0.45f + 0.75f * v, 0, 60);
            burst(x, y, mess / 2, 0.35f + 0.8f * v, col, 44);
            shake_ = std::max(shake_, 3.f + 5.f * v);
        } else if (d.section == S_IMPACTS) {
            dent(x, y, (2.5f + 3.f * v) * k, 0.5f, col);
            ring(x, y, 1.6f + 1.4f * v, (24.f + 60.f * v) * k, col);
            ring(x, y, 0.8f + 0.7f * v, (12.f + 30.f * v) * k, col);
            burst(x, y, mess * 2 / 3, 0.3f + 0.5f * v, 0, 50);
            shake_ = std::max(shake_, 2.f + 4.f * v);
        } else {
            dent(x, y, (1.8f + 1.8f * v) * k, 0.8f, col);
            ring(x, y, 2.4f + 1.2f * v, (30.f + 70.f * v) * k, col);
            burst(x, y, mess / 2, 0.25f + 0.45f * v, col, 26);
            shake_ = std::max(shake_, 2.f + 3.f * v);
        }
        if (walker_.on) { walker_.vy = std::max(walker_.vy, 0.5f + 0.9f * v); walker_.tumble = true; }
    }
    // a riser or swell came down on its bar
    void land(const SoundDef& d, float v) {
        float x, y; spot(d.note, x, y);
        flash(x, y, 0.5f + 0.5f * v, kSec[d.section]);
        if (!motion) return;
        ring(x, y, 1.6f, d.kind == K_RISER ? 70.f : 26.f, kSec[d.section]);
        burst(x, y, d.kind == K_RISER ? 26 : 12, 0.7f, kSec[d.section], 40);
        dent(x, y, 3.f, 0.8f, kSec[d.section]);
    }
    void wave() { if (!walker_.on) { walker_ = Walker(); walker_.on = true; } }
    int visitor() const { return walker_.on ? 1 : flag_ ? 2 : 0; }

    void step(const GuiState& g) {                           // one frame of 1/30 s
        ++t_;
        for (Dent& c : dents_) if (c.life > 0) { c.life -= 1.f / 900.f; c.heat *= 0.975f; }     // half a minute to fill in
        for (Ring& r : rings_) if (r.on) { r.r += r.v; r.v = std::max(0.4f, r.v * 0.97f); if (r.r > r.max) r.on = false; }
        for (Flash& f : flashes_) if (f.age < 8) ++f.age;
        for (Dust& p : dust_) {
            if (p.life <= 0) continue;
            p.life -= 1.f; p.age += 1.f; p.vy += p.g; p.x += p.vx; p.y += p.vy;
            if (p.g > 0 && p.y > p.floor) { p.y = p.floor; p.vx = p.vy = p.g = 0; p.life = std::min(p.life, 14.f); }
        }
        shake_ = std::max(0.f, shake_ - 1.f);
        if (motion) {
            for (int i = 0; i < numSounds(); ++i) {
                const float u = g.s[(size_t)i].landing;
                if (u < 0) continue;
                const SoundDef& d = sound(i);
                float x, y; spot(d.note, x, y);
                if (d.kind == K_RISER) {                     // dust leaves the ground everywhere, faster and faster
                    for (float n = 0.25f + 1.9f * u * u; n > dice_.uni(); n -= 1.f)
                        add({dice_.uni() * W, 16.f + dice_.uni() * 17.f, 0.05f * dice_.bi(), -(0.12f + (0.2f + 0.9f * u) * dice_.uni()), 26, 0, 0, 99, dice_.uni() < 0.4f + 0.5f * u ? kSec[S_RISERS] : 0u});
                } else {                                     // and is drawn to the place where the swell ends
                    const float R = 20.f + 26.f * dice_.uni(), a = 6.2832f * dice_.uni(), T = 20.f - 9.f * u;
                    if (dice_.uni() < 0.35f + 0.65f * u)
                        add({x + R * std::cos(a), y + 0.36f * R * std::sin(a), -R * std::cos(a) / T, -0.36f * R * std::sin(a) / T, T, 0, 0, 99, kSec[d.section]});
                }
            }
            if (t_ % 41 == 7) add({dice_.uni() * W, 18.f + dice_.uni() * 14.f, 0.06f * dice_.bi(), -0.05f, 50, 0, 0, 99, 0u});   // a mote
        }
        stepWalker();
    }

    void draw(Canvas& c, const GuiState& g) {
        ground(c);
        const float dayK = 1.f - 0.45f * dark;
        ox_ = shake_ > 0.5f ? ((int)shake_ & 1 ? 1 : -1) : 0;
        // ---- sky
        for (const Star& s : stars_) {
            const float tw = motion ? 0.55f + 0.45f * std::sin(0.03f * (float)t_ * (0.6f + s.speed) + 40.f * s.mag) : 0.8f;
            put(c, s.x, s.y, mix(cScreen, cAsh, (0.2f + 0.6f * s.mag * s.mag) * tw));
        }
        if (motion && t_ % 640 < 9 && t_ > 20) {             // a shooting star every 20 seconds
            const int k = (int)(t_ % 640), sx = 20 + (int)(hash(t_ / 640, 9) % 80);
            for (int i = 0; i < 6; ++i) put(c, sx + 4 * k - 2 * i, 1 + k - i / 2, mix(cScreen, cHot, 0.7f - 0.11f * (float)i));
        }
        for (int y = -kEarthR; y <= kEarthR; ++y)
            for (int x = -kEarthR; x <= kEarthR; ++x) {
                if (x * x + y * y > kEarthR * kEarthR + 2) continue;
                const bool lit = (x - 3) * (x - 3) + (y - 2) * (y - 2) > 22;
                const uint32_t col = lit ? (hash((x + (int)(t_ / 240)) / 2, y / 2, 5) % 5 < 2 ? 0xC9D9E6 : 0x5E8FC4) : 0x16202C;
                put(c, kEarthX + x, kEarthY + y, mix(cScreen, col, 0.55f + 0.45f * dayK));
            }
        // ---- ground
        std::array<const Dent*, kDents> order;
        for (int i = 0; i < kDents; ++i) order[(size_t)i] = &dents_[i];
        std::sort(order.begin(), order.end(), [](const Dent* a, const Dent* b) { return a->y < b->y || (a->y == b->y && a < b); });
        for (const Dent* d : order) if (d->life > 0) crater(c, *d);
        for (const Ring& r : rings_) if (r.on) shock(c, r);
        if (flag_) drawFlag(c, flagX_, 26);
        for (const Dust& p : dust_) if (p.life > 0) {
            const float a = std::min(1.f, p.life / 12.f), young = 1.f / (1.f + 0.08f * p.age);
            const int x = (int)std::floor(p.x), y = (int)std::floor(p.y);
            const uint32_t col = p.col ? mix(p.col, cHot, 0.7f * young) : mix(0x8E857C, cAsh, young);
            if (y < H) put(c, x, y, mix(at(c, x, y), col, a));
            if (p.floor > 90 && p.vy < -0.35f) for (int k = 1; k < 4 && y + k < H; ++k) put(c, x, y + k, mix(at(c, x, y + k), col, a * (0.5f - 0.12f * (float)k)));   // rising: a streak
        }
        for (int i = 0; i < numSounds(); ++i) if (g.s[(size_t)i].landing >= 0) meteor(c, sound(i), g.s[(size_t)i].landing);
        for (const Flash& f : flashes_) if (f.age < 8) glow(c, f);
        if (walker_.on) drawWalker(c);
    }

private:
    struct Star { int x, y; float mag, speed; };
    struct Dent { float x = 0, y = 0, r = 0, life = 0, heat = 0; uint32_t col = 0; };
    struct Ring { float x = 0, y = 0, r = 0, v = 0, max = 0; uint32_t col = 0; bool on = false; };
    struct Flash { float x = 0, y = 0, v = 0; uint32_t col = 0; int age = 99; };
    struct Dust { float x = 0, y = 0, vx = 0, vy = 0, life = 0, age = 0, g = 0, floor = 0; uint32_t col = 0; };
    struct Walker { bool on = false, tumble = false; float x = -5, h = 0, vy = 0; int rest = 0; };
    static constexpr int kDents = 18;
    Star stars_[34];
    Dent dents_[kDents];
    Ring rings_[10];
    Flash flashes_[6];
    Dust dust_[190];
    int nextRing_ = 0, nextFlash_ = 0, nextDust_ = 0;
    Dice dice_;
    unsigned t_ = 0;
    float shake_ = 0;
    int ox_ = 0;
    Walker walker_;
    bool flag_ = false;
    int flagX_ = 0;
    std::vector<uint32_t> bg_;
    int bgDark_ = -1;

    void put(Canvas& c, int x, int y, uint32_t col) const { x += ox_; if (x >= 0 && x < W && y >= 0 && y < H) c.put(kMoon.x0 + x, kMoon.y0 + y, col); }
    uint32_t at(const Canvas& c, int x, int y) const {
        x = std::max(0, std::min(W - 1, x + ox_)); y = std::max(0, std::min(H - 1, y));
        return c.px[(size_t)(kMoon.y0 + y) * (size_t)c.w + (size_t)(kMoon.x0 + x)];
    }
    void add(const Dust& p) { dust_[nextDust_] = p; nextDust_ = (nextDust_ + 1) % 190; }
    void ring(float x, float y, float v, float max, uint32_t col) { rings_[nextRing_] = {x, y, 2, v, max, col, true}; nextRing_ = (nextRing_ + 1) % 10; }
    void flash(float x, float y, float v, uint32_t col) { flashes_[nextFlash_] = {x, y, v, col, 0}; nextFlash_ = (nextFlash_ + 1) % 6; }
    void burst(float x, float y, int n, float v, uint32_t col, float life) {
        for (int i = 0; i < n; ++i) {
            const float a = 3.1416f * (0.12f + 0.76f * dice_.uni()), s = v * (0.35f + 0.9f * dice_.uni());
            add({x, y, 1.1f * s * std::cos(a), -1.25f * s * std::sin(a), life * (0.6f + 0.6f * dice_.uni()), 0, 0.045f, y + 3.f * dice_.bi(), col});
        }
    }
    void dent(float x, float y, float r, float heat, uint32_t col) {
        Dent* best = dents_;
        for (Dent& d : dents_) {
            if (d.life > 0.3f && std::fabs(d.x - x) < 5 && std::fabs(d.y - y) < 3) { best = &d; r = std::max(r, std::min(12.f, d.r)); break; }   // the same hole again
            if (d.life < best->life) best = &d;
        }
        *best = {x, y, r, 1.f, heat, col};
    }

    static float hill(int x) { return (x > kEarthX - 12 ? 0.6f : 1.f) * (1.f + 3.2f * noise((float)x * 0.075f, 3.f, 21) + 1.4f * noise((float)x * 0.3f, 8.f, 22)); }
    void ground(Canvas& c) {                                 // the picture nothing has touched yet
        const int dk = (int)std::lround(dark * 32.f);
        if (bgDark_ != dk) {
            bgDark_ = dk;
            bg_.assign((size_t)(W * H), cScreen);
            const float k = 1.12f - 0.5f * dark;
            for (int x = 0; x < W; ++x) {
                const int top = kHorizon - (int)hill(x);
                const bool lit = hill(x) > hill(x + 1);
                for (int y = top; y < H; ++y) {
                    uint32_t col;
                    if (y < kHorizon) col = y == top ? (lit ? 0x6E655E : 0x4B4440) : 0x2C2725;
                    else {
                        const float d = (float)(y - kHorizon) / (float)(H - kHorizon);
                        const float n = noise((float)x * (0.35f - 0.22f * d), (float)y * 0.8f, 31) - 0.5f + 0.35f * (hash1(x, y, 32) - 0.5f);
                        col = mix(0x342F2C, 0x6A615A, 0.15f + 0.6f * d + 0.38f * n);
                    }
                    bg_[(size_t)(y * W + x)] = mix(cScreen, col, k);
                }
            }
            const int old[][3] = {{18, 17, 4}, {47, 25, 7}, {70, 16, 3}, {88, 30, 9}, {109, 19, 5}, {131, 26, 5}, {5, 29, 5}, {33, 31, 4}, {97, 16, 2}, {62, 21, 3}};
            for (const auto& o : old)
                for (int y = -4; y <= 4; ++y) for (int x = -o[2] - 1; x <= o[2] + 1; ++x) {
                    const float q = shape((float)x, (float)y, (float)o[2]);
                    const int px = o[0] + x, py = o[1] + y;
                    if (q > 1.25f || px < 0 || px >= W || py < kHorizon || py >= H) continue;
                    uint32_t& b = bg_[(size_t)(py * W + px)];
                    b = q < 0.62f ? mix(b, 0x1B1716, 0.55f) : mix(b, (float)y + 0.5f * (float)x > 0 ? 0xA3988E : 0x241F1D, 0.5f * k);
                }
        }
        for (int y = 0; y < H; ++y) std::copy(bg_.begin() + y * W, bg_.begin() + (y + 1) * W, c.px.begin() + (kMoon.y0 + y) * c.w + kMoon.x0);
    }
    static float shape(float x, float y, float r) { const float ry = std::max(1.f, 0.38f * r); return (x * x) / (r * r) + (y * y) / (ry * ry); }
    void crater(Canvas& c, const Dent& d) const {
        const float open = std::min(1.f, d.life * 1.25f), r = d.r * (0.6f + 0.4f * open);
        const int R = (int)r + 2, cx = (int)std::lround(d.x), cy = (int)std::lround(d.y);
        for (int y = -R / 2 - 1; y <= R / 2 + 1; ++y) for (int x = -R; x <= R; ++x) {
            const float q = shape((float)x, (float)y, r);
            if (q > 1.35f || cy + y < kHorizon) continue;
            const uint32_t b = at(c, cx + x, cy + y);
            uint32_t col;
            if (q < 0.6f) col = light(mix(b, 0x0B0807, 0.85f * open), mix(d.col, cHot, d.heat * d.heat * 0.6f), d.heat * (1.f - 0.9f * q));
            else if (q < 1.05f) col = mix(b, (float)y + 0.45f * (float)x > 0.f ? mix(0xD8CCC0, d.col, 0.5f * d.heat) : 0x1A1514, 0.85f * open);
            else col = mix(b, 0x9A8F85, 0.35f * open);
            put(c, cx + x, cy + y, col);
        }
    }
    void shock(Canvas& c, const Ring& r) const {
        const float a = 1.f - r.r / r.max;
        const int n = (int)(r.r * 6.f) + 12;
        for (int i = 0; i < n; ++i) {
            const float w = 6.2832f * (float)i / (float)n;
            const int x = (int)std::lround(r.x + r.r * std::cos(w)), y = (int)std::lround(r.y + 0.36f * r.r * std::sin(w));
            if (y < kHorizon) continue;
            put(c, x, y, mix(at(c, x, y), mix(r.col, cHot, a * a), 0.75f * a));
        }
    }
    void glow(Canvas& c, const Flash& f) const {
        const float a = 1.f - (float)f.age / 8.f, R = (3.f + 9.f * f.v) * (0.5f + 0.5f * a);
        const int cx = (int)std::lround(f.x), cy = (int)std::lround(f.y), n = (int)R + 1;
        for (int y = -n; y <= n; ++y) for (int x = -n; x <= n; ++x) {
            const float d = std::sqrt((float)(x * x) + 1.6f * (float)(y * y)) / R;
            if (d < 1.f) put(c, cx + x, cy + y, light(at(c, cx + x, cy + y), mix(f.col, cHot, a * (1.f - d)), 1.3f * a * (1.f - d) * (1.f - d)));
        }
        if (f.age < 4) for (int i = 0; i < 26; ++i)          // the trail of what just came down
            put(c, cx - (i * 3) / 4, cy - i, light(at(c, cx - (i * 3) / 4, cy - i), mix(f.col, cHot, 0.5f), (0.25f + 0.6f * f.v) * (1.f - (float)f.age / 4.f) * (1.f - (float)i / 26.f)));
    }
    static void path(const SoundDef& d, float u, float& x, float& y) {
        float tx, ty; spot(d.note, tx, ty);
        const float sx = tx < 66.f ? (float)W + 1.f : -2.f, sy = (float)kHorizon - 1.f, top = 2.f + (float)(d.note % 3);
        x = sx + (tx - sx) * u;
        const float v = 1.f - u;
        y = v * v * sy + 2.f * v * u * (2.f * top - 0.5f * (sy + ty)) + u * u * ty;
    }
    void meteor(Canvas& c, const SoundDef& d, float u) const {
        const uint32_t col = kSec[d.section];
        float x, y;
        for (int i = 0; i <= 44; ++i) {                      // the arc ahead, dotted
            const float w = (float)i / 44.f;
            if (w <= u) continue;
            path(d, w, x, y);
            put(c, (int)std::lround(x), (int)std::lround(y), mix(at(c, (int)std::lround(x), (int)std::lround(y)), col, 0.5f));
        }
        for (int i = 60; i >= 0; --i) {                      // the tail behind
            const float w = u - 0.0042f * (float)i, k = 1.f - (float)i / 60.f;
            if (w < 0) continue;
            path(d, w, x, y);
            const int px = (int)std::lround(x), py = (int)std::lround(y);
            put(c, px, py, light(at(c, px, py), mix(col, cHot, k * k), 0.9f * k * k));
        }
        path(d, u, x, y);
        const int px = (int)std::lround(x), py = (int)std::lround(y);
        for (int j = -3; j <= 3; ++j) for (int i = -3; i <= 3; ++i) { const float q = (float)(i * i + j * j); if (q <= 10) put(c, px + i, py + j, light(at(c, px + i, py + j), col, (0.3f + 0.4f * u) * (1.f - q / 11.f))); }
        put(c, px, py, cHot); put(c, px + 1, py, cHot); put(c, px, py + 1, cHot); put(c, px + 1, py + 1, mix(col, cHot, 0.6f));
        float tx, ty; spot(d.note, tx, ty);                  // where it comes down
        const int m = 3 + (int)((t_ / 8) % 2);
        for (int s = -1; s <= 1; s += 2) { put(c, (int)tx + s * m, (int)ty, col); put(c, (int)tx + s * (m + 1), (int)ty, col); }
    }

    // ---- the visitor
    void stepWalker() {
        Walker& w = walker_;
        if (!w.on) return;
        w.h += w.vy; w.vy -= 0.055f;
        if (w.h <= 0) {
            w.h = 0; w.vy = 0; w.tumble = false;
            if (!flag_ && w.x > 86) { flag_ = true; flagX_ = (int)w.x + 5; w.rest = 50; }
            if (w.rest > 0) --w.rest; else w.vy = 0.62f;
        }
        if (w.h > 0) w.x += 0.42f;
        if (w.x > (float)W + 4) w.on = false;
    }
    void drawWalker(Canvas& c) const {
        static const char* const pose[2][7] = {{".###.", ".#o#.", "#####", "####.", ".###.", ".#.#.", ".#.##"}, {".###.", ".#o#.", "####.", "#####", ".###.", "##.#.", "...##"}};
        const Walker& w = walker_;
        const int x0 = (int)w.x - 2, y0 = 27 - 7 - (int)std::lround(w.h), p = w.h > 2.f ? 1 : 0;
        const bool flip = w.tumble && (t_ / 4) % 2;
        for (int y = 0; y < 7; ++y) for (int x = 0; x < 5; ++x) {
            const char ch = pose[p][flip ? 6 - y : y][x];
            if (ch != '.') put(c, x0 + x, y0 + y, ch == 'o' ? kSec[S_RISERS] : x == 0 ? 0xA79C92 : 0xF4EEE6);
        }
        for (int x = 0; x < 4; ++x) put(c, x0 + x, 27, 0x1A1615);
    }
    void drawFlag(Canvas& c, int x, int y) const {
        for (int i = 0; i < 9; ++i) put(c, x, y - i, cAsh);
        for (int j = 0; j < 4; ++j) for (int i = 0; i < 6; ++i) put(c, x + 1 + i, y - 8 + j, (j == 0 || j == 3 || i + j == 5 || i == 4 - j) ? cHot : kSec[S_BOMBS]);
    }
};

void sayCrater(Canvas& c, int x, int y) {                    // the badge: a crater rim with an ember in it
    for (int j = 0; j < 9; ++j) for (int i = 0; i < 26; ++i) {
        const float u = ((float)i - 12.5f) / 12.5f, v = ((float)j - 4.5f) / 4.f, q = u * u + v * v;
        if (q > 1.05f) continue;
        c.put(x + i, y + j, q > 0.62f ? (u * 0.5f + v > 0 ? 0xC8BDB2 : 0x151211) : mix(0x120B09, kSec[S_BOMBS], 1.15f * (0.62f - q) + 0.25f * (q < 0.2f)));
    }
}

const char* const kLogo[13] = {
    "-...................-.", ".-.......-............", "..+-..................", "...++-.........-......", "....+#+...............",
    ".....+##............-.", "......###.............", ".......##.............", "..--++##.##++--.......", ".-+##........##+-.....",
    "-+#...-+##+-...#+-....", ".-+###......###+-.....", "...--++####++--......."};

// ================================================================== the editor
class CraterEditor final : public CraterEditorBase {
public:
    explicit CraterEditor(CraterCore* core) : CraterEditorBase(core, CW, CH, 2), core2_(core), eng_(core->engine()) {
        addKnob(P_SIZE, kHero1, kHeroY, gui::KnobSize::Hero);
        addKnob(P_DARK, kHero2, kHeroY, gui::KnobSize::Hero);
        const auto small = [&](int p, int x, int y) { addKnob(p, x, y, gui::KnobSize::Small); };
        small(P_DIRT, kColA, kTopY);    addButton(P_SNARE, kColA, kBotY);
        small(P_TAIL, kColB, kTopY);    addButton(P_GATE, kColB, kBotY);      // GATE cuts at TAIL: one under the other
        small(P_LENGTH, kColC, kTopY);  small(P_PUMP, kColC, kBotY);
        small(P_KEY, kColD, kTopY);     addButton(P_SUB, kColD, kBotY);
        small(P_SPACE, kColE, kTopY);   small(P_VOLUME, kColE, kBotY);
        crt_ = kScr;
        acceptFiles_ = true;

        style_.ink = cInk; style_.inkHi = cInkHi;
        style_.ringOn = 0xFF6A35; style_.ringGlow = 0x7A3018; style_.ringOff = 0x67605B;
        style_.shadow = 0x171514;
        style_.lcdBg = 0x120907; style_.lcdText = 0xE8683A; style_.lcdActive = 0xFFC49A;
        style_.lcdLo = 0x1A1817; style_.lcdHi = 0x6B6560;
        style_.pointer = 0xFFE6CE;
        style_.activeLabelBg = 0xFF6A35; style_.activeLabel = 0x1A0E0A;

        crtStyle_.screen = cScreen; crtStyle_.bright = cBright; crtStyle_.mid = cMid; crtStyle_.dim = cDim; crtStyle_.faint = cFaint;
        crtStyle_.bezel = cBezel; crtStyle_.bezelHi = cBezelHi; crtStyle_.bezelLo = cBezelLo; crtStyle_.corner = cCase;

        panel_.ink = cInk; panel_.inkHi = cInkHi; panel_.bracket = 0x8B847D;
        panel_.grooveLo = cCaseLo; panel_.grooveHi = 0x5C5753; panel_.shadow = cCaseDark; panel_.accent = 0xFF7A45;

        presetTip_[1] = "Settings of the knobs for every sound at once. KEY, LENGTH and SNARE belong to your song and stay as they are. "
                        "A * means a knob was changed since.";
        for (int n = kFirstNote; n < kFirstNote + kNumNotes; ++n) {
            const int i = soundForNote(n);
            if (i < 0) continue;
            Tip& t = tips_[(size_t)i];
            static const char* const spoken[] = {"C", "C sharp ", "D", "D sharp ", "E", "F", "F sharp ", "G", "G sharp ", "A", "A sharp ", "B"};
            std::snprintf(t.title, sizeof t.title, "%s", sound(i).name);
            std::snprintf(t.text, sizeof t.text, "%s\n%s%d, note %d. Click to play.", sound(i).desc, spoken[n % 12], n / 12 - 2, n);
        }
        poll();
        for (int i = 0; i < numSounds(); ++i) seen_[(size_t)i] = st_.s[(size_t)i].hits;     // what was played before the window opened is history
        simFrame_ = frame_;
    }

    void setView(const GuiState* s) override { fake_ = s != nullptr; if (s) view_ = *s; }
    void step(int frames) override { for (int i = 0; i < frames; ++i) { ++frame_; renderFrame(); } }
    bool click(int x, int y) override { return onClick(x, y, false); }
    bool drop(const char* p) override { return fileDropped(p); }
    int visitor() const override { return moon_.visitor(); }

    // newer toolkits: one line about each preset for the browser
    virtual const char* presetInfo(int p) const {
        static const char* const t[kNumPresets] = {"Every sound as it was designed.", "Small, gated and dirty: stops and riffs.", "Bigger and darker rooms: intros, trailers.",
                                                   "More drive, more pump: techno, deathcore.", "No subs, less room: on top of your own kit.",
                                                   "Hardly any room: bring your own reverb.", "The longest, brightest hall: one hit per page.", "Driven flat out, cut on the quarter.",
                                                   "Full pump, a bar of tail: four to the floor.", "Everything huge and lightless: drones, endings."};
        return p >= 0 && p < kNumPresets ? t[p] : nullptr;
    }

protected:
    bool onClick(int x, int y, bool) override {
        const int n = noteAt(x, y);
        if (n >= 0 && soundForNote(n) >= 0) { eng_.audition(n, 100); press_ = n; pressAge_ = 0; shown_ = -1; return true; }
        if (onEarth(x, y)) { moon_.wave(); return true; }
        return false;
    }
    bool clickableAt(int x, int y) override { const int n = noteAt(x, y); return (n >= 0 && soundForNote(n) >= 0) || onEarth(x, y); }
    bool fileDropped(const char* path) override {
        const std::string p = path ? path : "";
        std::string ext = p.size() > 4 ? p.substr(p.size() - 4) : "";
        for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
        if (ext != ".wav") { say("ONLY WAV FILES"); return false; }
        shown_ = -1;
        if (!core2_->dropSnare(path)) { say("CAN'T READ THIS FILE"); return false; }     // the snare in use stays
        readSnareName();
        say("SNARE LOADED");
        return true;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        const int n = noteAt(x, y);
        if (n >= 0) {
            hover_n_ = n; hoverPaint_ = paints_;
            const int i = soundForNote(n);
            if (i >= 0) { title = tips_[(size_t)i].title; text = tips_[(size_t)i].text; }
            else { title = "Free key"; text = "No sound lives here."; }
            return true;
        }
        const int row = rowAt(x, y);
        if (row >= 0) { title = kRowTitle[row]; text = kRowTip[row]; return true; }
        if (kMoon.contains(x, y)) {
            title = "Surface";
            text = "What you play lands here, louder is bigger. Bombs leave craters that slowly fill in, risers lift the dust, swells pull it in. "
                   "A meteor is a riser or swell on its way: it comes down when it lands on the bar.";
            return true;
        }
        if (kInfo.contains(x, y)) {
            title = "Readout";
            text = "The key or knob under the mouse, otherwise the last sound. Below it: the bar a riser or swell lands on, renders in progress, "
                   "or your snare. The meter shows the way to the bar, the rendering or the output level.";
            return true;
        }
        if (kLedMidi.contains(x, y)) { title = "MIDI"; text = "Flashes with every note CRATER plays. Its keys go from C1 (36) to B5 (95)."; return true; }
        if (kLedRender.contains(x, y)) {
            title = "Render";
            text = "Lit while sounds are being made in the background, after a knob or the tempo changed. Until a new version is ready, the old one plays.";
            return true;
        }
        const int k = hitKnob(x, y);
        if (kLedSnare.contains(x, y) || (k >= 0 && knobs_[(size_t)k].param == P_SNARE)) {
            const bool yours = core_->param(P_SNARE) >= 0.5f;
            const char* s = st_.snare == SnareStatus::Missing ? "Your file can't be found or read, so the built-in snare plays. Drop it here again."
                          : st_.snare == SnareStatus::Loading ? "Loading your file."
                          : st_.snare == SnareStatus::Synth ? (yours ? "No file: drop a WAV on this window. The built-in snare plays. The VST2 version forgets the file when the project is closed." : "Drop a WAV of your own snare on this window to use it.")
                          : yours ? "Your snare is in use. The VST2 version forgets it when the project is closed, the VST3 keeps it." : "Your snare is loaded but not in use.";
            readSnareName();                                   // a loaded song may have brought another file
            const bool named = st_.snare != SnareStatus::Synth && !snareName_.empty();
            std::snprintf(snareTip_, sizeof snareTip_, "The snare the bombs, rolls and slams are made of. %s%s%s", s, named ? "\nFile: " : "", named ? snareName_.c_str() : "");
            title = "Snare"; text = snareTip_;
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }

    // a key's tooltip leaves the map, the moon and the readout with the sound's name in view
    Rect tipKeepOut(int x, int y) override {
        return noteAt(x, y) >= 0 || rowAt(x, y) >= 0 ? Rect{27, kMapY, kInfo.x1, kInfo.y1} : Rect{0, 0, -1, -1};
    }

    void drawKnobCap(Canvas& c, const Knob& k, float) override {
        char v[16];
        core_->displayText(k.param, v, sizeof v);
        if (k.param != P_KEY || !std::strchr(v, '#')) return;                  // the LCD again, with a real sharp sign
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        c.fill(k.cx - g.lcdW / 2 + 1, k.cy + g.lcdDy + 1, g.lcdW - 2, 11, style_.lcdBg);
        const bool on = drag_ >= 0 ? knobs_[(size_t)drag_].param == P_KEY : hover_ >= 0 && knobs_[(size_t)hover_].param == P_KEY;
        putText(c, k.cx - Canvas::textW(v) / 2, k.cy + g.lcdDy + 3, v, on ? style_.lcdActive : style_.lcdText);
    }
    void paint(Canvas& c) override {
        ++paints_;
        poll();
        advance();
        if (case_.empty()) { paintCase(c); case_ = c.px; } else c.px = case_;
        // ---- screen
        static const gui::Sprite logo{kLogo, 22, 13};
        gui::drawCrtHeader(c, "CRATER", "IMPACT DRUMS", &logo, crtStyle_);
        drawPresets(c, crtStyle_);
        drawMap(c);
        moon_.draw(c, st_);
        drawInfo(c);
        // ---- knobs and strip
        drawKnobs(style_);
        const bool blink = frame_ % 20 < 12;
        const uint32_t sn = st_.snare == SnareStatus::Missing ? 0xFF3020 : 0x86B2E0;
        const gui::StripLed leds[] = {{"MIDI", 0xFF8A3C, midi_ > 0}, {"RENDER", 0xFFC04A, st_.pending > 0},
                                      {"SNARE", sn, core_->param(P_SNARE) >= 0.5f && (st_.snare == SnareStatus::Yours || (st_.snare != SnareStatus::Synth && blink))}};
        gui::drawBottomStrip(c, "CRATER", pluginDescriptor().version, sayCrater, leds, 3, panel_);
    }

private:
    CraterCore* core2_;
    Engine& eng_;
    gui::KnobStyle style_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    Moon moon_;
    std::vector<uint32_t> case_;
    // ---- what the engine says
    GuiState st_, view_;
    bool fake_ = false;
    std::array<uint32_t, kMaxSounds> seen_{};
    std::array<float, kMaxSounds> flash_{}, was_{}, vel_{};  // cell light, landing progress of the last frame, last velocity
    std::array<int, kMaxSounds> still_{};
    long long polled_ = -1;
    int most_ = 0;                                           // renders missing when this round began
    float level_ = 0;
    int midi_ = 0;
    std::string snareName_;
    SnareStatus snareWas_ = SnareStatus::Synth;
    char snareTip_[420] = "";
    struct Tip { char title[24]; char text[200]; };
    std::array<Tip, kMaxSounds> tips_{};
    // ---- the mouse
    int hover_n_ = -1, press_ = -1, pressAge_ = 99;
    unsigned paints_ = 0, hoverPaint_ = ~0u - 9, simFrame_ = 0;
    char note_[28] = "";                                     // a short message in the readout
    int noteAge_ = 9999;

    static int noteAt(int x, int y) {
        x -= kMapX; y -= kMapY;
        if (x < 0 || y < 0 || x >= 12 * kPitchX || y >= 5 * kPitchY || x % kPitchX >= kCellW || y % kPitchY >= kCellH) return -1;
        return kFirstNote + 12 * (4 - y / kPitchY) + x / kPitchX;
    }
    static int rowAt(int x, int y) { return x >= 27 && x < kMapX - 1 && y >= kMapY && y < kMapY + 5 * kPitchY ? 4 - (y - kMapY) / kPitchY : -1; }
    static bool onEarth(int x, int y) { return std::abs(x - kMoon.x0 - Moon::kEarthX) <= Moon::kEarthR + 1 && std::abs(y - kMoon.y0 - Moon::kEarthY) <= Moon::kEarthR + 1; }
    int hoverNote() const { return paints_ - hoverPaint_ <= 1 && drag_ < 0 ? hover_n_ : -1; }
    void say(const char* s) { std::snprintf(note_, sizeof note_, "%s", s); noteAge_ = 0; }
    void readSnareName() {                                   // the file name only, in characters the font has
        const std::string p = eng_.snarePath();
        const size_t cut = p.find_last_of("/\\");
        snareName_.clear();
        for (size_t i = cut == std::string::npos ? 0 : cut + 1; i < p.size() && snareName_.size() < 60; ++i) {
            const unsigned char ch = (unsigned char)p[i];
            if (ch < 0x80) snareName_ += ch == '#' ? '-' : (char)ch;
            else if (ch >= 0xC0) snareName_ += '?';           // one per character, not per byte
        }
    }

    void poll() {
        if (!fake_ && polled_ == (long long)frame_) return;  // once per frame: painting twice must give the same picture
        polled_ = frame_;
        st_ = fake_ ? view_ : readGuiState(eng_);
        if (st_.snare != snareWas_) {
            snareWas_ = st_.snare;
            readSnareName();
        }
    }
    void advance() {
        const unsigned n = std::min(frame_ - simFrame_, 6u);  // a window that was hidden does not catch up
        simFrame_ = frame_;
        moon_.motion = motionOn(*this, 0);
        moon_.size = core_->param(P_SIZE); moon_.dark = core_->param(P_DARK); moon_.dirt = core_->param(P_DIRT);
        for (unsigned k = 0; k < n; ++k) {
            for (float& f : flash_) f = f < 0.02f ? 0.f : f * 0.86f;
            if (midi_ > 0) --midi_;
            level_ = std::max(0.f, level_ - 0.035f);
            ++noteAge_; ++pressAge_;
            moon_.step(st_);
        }
        const float db = st_.peak > 1e-6f ? 20.f * std::log10(st_.peak) : -120.f;
        level_ = std::max(level_, sat((db + 48.f) / 48.f));
        most_ = st_.pending > 0 ? std::max(most_, st_.pending) : 0;
        for (int i = 0; i < numSounds(); ++i) {
            const size_t q = (size_t)i;
            GuiState::Sound& s = st_.s[q];
            if (s.hits != seen_[q]) {
                seen_[q] = s.hits;
                vel_[q] = (float)(s.hits & 127) / 127.f;
                flash_[q] = 0.2f + 0.8f * vel_[q];
                midi_ = 5;
                moon_.hit(sound(i), vel_[q]);
            }
            // a host that stopped calling us would leave the last progress standing: after a second of rest it is over
            if (!fake_ && s.landing >= 0) { if (s.landing != was_[q]) still_[q] = 0; else still_[q] += (int)n; if (still_[q] > 30) s.landing = -1; }
            if (s.landing < 0 && was_[q] > 0.96f) { moon_.land(sound(i), vel_[q]); flash_[q] = 1.f; }
            if (still_[q] <= 30) was_[q] = s.landing;
        }
    }

    // ---------------------------------------------------------------- the case
    static void craterWell(Canvas& c, const int (*o)[2], int n, float r, bool rays) {
        int x0 = 999, x1 = 0, y0 = 999, y1 = 0;
        for (int i = 0; i < n; ++i) { x0 = std::min(x0, o[i][0]); x1 = std::max(x1, o[i][0]); y0 = std::min(y0, o[i][1]); y1 = std::max(y1, o[i][1]); }
        const int m = (int)r + (rays ? 14 : 3);
        for (int y = y0 - m; y <= y1 + m; ++y) for (int x = x0 - m; x <= x1 + m; ++x) {
            if (y < kSepY + 14 || y > 249 || x < 8 || x > 391) continue;
            float d = 1e9f, dx = 0, dy = 0;
            for (int i = 0; i < n; ++i) { const float ex = (float)(x - o[i][0]), ey = (float)(y - o[i][1]), e = std::sqrt(ex * ex + ey * ey); if (e < d) { d = e; dx = ex; dy = ey; } }
            uint32_t& p = c.px[(size_t)(y * CW + x)];
            const float lit = d > 0 ? (dx + dy) / (d * 1.414f) : 0;                    // +1: faces the light at the top left
            const float rough = r + 0.9f * (noise(0.25f * (float)x, 0.25f * (float)y, 51) - 0.5f);
            if (d < rough - 2.2f) p = mix(p, 0x232120, 0.62f + 0.2f * sat(-lit) * d / r);
            else if (d < rough) p = mix(p, lit > 0 ? 0x8E867E : 0x100F0E, 0.35f + 0.45f * std::fabs(lit));
            else if (d < rough + 1.6f) p = mix(p, lit < 0 ? 0x9A928A : 0x1C1A19, 0.2f + 0.35f * std::fabs(lit));
            else if (rays) {
                const float a = std::atan2(dy, dx), w = noise(4.2f * a + 30.f, 1.f, 52) * noise(9.f * a + 60.f, 2.f, 53);
                p = mix(p, 0x8E867E, 1.5f * sat(w - 0.22f) * sat(1.f - (d - r) / 13.f));
            }
        }
    }
    void paintCase(Canvas& c) {
        for (int y = 0; y < CH; ++y) for (int x = 0; x < CW; ++x) {                    // moon dust
            const float n = 0.6f * noise((float)x * 0.035f, (float)y * 0.05f, 41) + 0.4f * noise((float)x * 0.12f, (float)y * 0.14f, 42) - 0.5f;
            const float g = y > 252 ? 0.f : 0.55f * n + 0.10f * (hash1(x, y, 43) - 0.5f);
            c.px[(size_t)(y * CW + x)] = g > 0 ? mix(cCase, 0x7A736C, g) : mix(cCase, 0x141211, -g);
        }
        for (int i = 0; i < 90; ++i) {                                                 // small old craters in the margins
            const int x = 5 + (int)(hash1(i, 61) * 390), y = 5 + (int)(hash1(i, 62) * 244), r = hash(i, 63) % 7 == 0 ? 3 : (int)(hash(i, 63) % 2) + 1;
            if (kBez.contains(x, y) || (y > kSepY - 4 && y < kSepY + 12)) continue;
            for (int b = -r; b <= r; ++b) for (int a = -r; a <= r; ++a) {
                const int q = a * a + b * b;
                if (q > r * r + 1) continue;
                uint32_t& p = c.px[(size_t)((y + b) * CW + x + a)];
                p = q >= r * r - r + 1 ? mix(p, a + b > 0 ? 0x8A827B : 0x151312, 0.42f) : mix(p, 0x201D1C, 0.5f);
            }
        }
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, 0x544F4B, cCaseLo);
        // ---- the screen's frame
        c.fill(kBez.x0, kBez.y0, kBez.x1 - kBez.x0 + 1, kBez.y1 - kBez.y0 + 1, cBezel);
        c.bevel(kBez.x0, kBez.y0, kBez.x1 - kBez.x0 + 1, kBez.y1 - kBez.y0 + 1, cBezelLo, cBezelHi);
        for (int x : {kBez.x0, kBez.x1}) for (int y : {kBez.y0, kBez.y1}) c.put(x, y, cCase);
        c.fill(kScr.x0, kScr.y0, kScr.x1 - kScr.x0 + 1, kScr.y1 - kScr.y0 + 1, cScreen);
        c.bevel(kScr.x0 - 1, kScr.y0 - 1, kScr.x1 - kScr.x0 + 3, kScr.y1 - kScr.y0 + 3, 0x000000, cBezelHi);
        c.hline(28, 371, L::kHeaderDivY, cDim, 2);
        c.vline(kSplitX, 47, 108, cDim, 2);
        // ---- wells and sections
        static const int heroes[2][2] = {{kHero1, kHeroY}, {kHero2, kHeroY}};
        craterWell(c, heroes, 2, 30.6f, true);
        for (int x : {kColA, kColB, kColC, kColD, kColE}) for (int y : {kTopY, kBotY}) {
            bool button = false;
            for (const Knob& k : knobs_) button = button || (k.cx == x && k.cy == y && k.size == gui::KnobSize::Button);
            const int o[1][2] = {{x, y}};
            if (!button) craterWell(c, o, 1, 18.6f, false);
        }
        gui::drawSeparator(c, kSepY, panel_);
        for (const Sect& s : kSects) {
            const int w = Canvas::textW(s.title), tl = (s.x0 + s.x1 + 1) / 2 - w / 2, tr = tl + w - 1, by = kTitleY + 3;
            c.hline(s.x0 + 2, tl - 4, by, panel_.bracket); c.hline(tr + 4, s.x1 - 2, by, panel_.bracket);
            c.vline(s.x0 + 2, by, by + 3, panel_.bracket); c.vline(s.x1 - 2, by, by + 3, panel_.bracket);
            c.text(tl + 1, kTitleY + 1, s.title, panel_.inkHi); c.text(tl, kTitleY, s.title, panel_.ink);
            if (s.x0 > 20) { c.vline(s.x0 - 3, kSepY + 13, 248, panel_.grooveLo); c.vline(s.x0 - 2, kSepY + 13, 248, panel_.grooveHi); }
        }
    }

    // ---------------------------------------------------------------- the key map
    void drawMap(Canvas& c) {
        const int hov = hoverNote();
        for (int row = 0; row < kSections; ++row) {
            const int y = kMapY + (4 - row) * kPitchY;
            const uint32_t col = kSec[row];
            float lit = hov >= 0 && (hov - kFirstNote) / 12 == row ? 0.5f : 0.f;
            for (int i = 0; i < numSounds(); ++i) if (sound(i).section == row) lit = std::max(lit, flash_[(size_t)i]);
            c.text(28, y + 2, kRowName[row], mix(mix(cScreen, col, 0.68f), mix(col, cHot, 0.4f), lit));
            for (int k = 0; k < 12; ++k) cell(c, kFirstNote + 12 * row + k, kMapX + k * kPitchX, y, col, hov);
        }
        // one octave of piano keys: which column is which note
        const int last = st_.last >= 0 ? sound(st_.last).note % 12 : -1;
        for (int k = 0; k < 12; ++k) {
            const int x = kMapX + k * kPitchX;
            const bool on = hov >= 0 ? hov % 12 == k : k == last && flash_[(size_t)st_.last] > 0.05f;
            if (blackKey(k)) { c.fill(x, kKeysY, kCellW, 5, on ? cBright : 0x2A1610); c.fill(x + 1, kKeysY + 3, kCellW - 2, 1, on ? cHot : 0x3D2218); }
            else c.fill(x, kKeysY, kCellW, 5, on ? cBright : 0x8A6F60);
        }
    }
    void cell(Canvas& c, int note, int x, int y, uint32_t col, int hov) {
        const int i = soundForNote(note);
        const bool black = blackKey(note % 12);
        if (i < 0) {                                         // a free key: an unlit outline
            const uint32_t o = note == hov ? cDim : 0x24130E;
            c.bevel(x, y, kCellW, kCellH, o, o);
            return;
        }
        const size_t q = (size_t)i;
        const GuiState::Sound& s = st_.s[q];
        const float f = flash_[q];
        const bool busy = s.status == SoundStatus::Rendering, press = press_ == note && pressAge_ < 4;
        const float strength = s.status == SoundStatus::Ready ? 0.88f : s.status == SoundStatus::OnDemand ? 0.72f
                             : 0.34f + 0.2f * (float)std::fabs(std::sin(0.1 * (double)frame_));      // rendering: it breathes
        uint32_t bg = mix(cScreen, col, black ? 0.10f : 0.20f);
        bg = mix(bg, col, 0.9f * f);
        c.fill(x, y, kCellW, kCellH, bg);
        if (black) c.hline(x, x + kCellW - 1, y, mix(cScreen, bg, 0.4f));
        const char* g = glyphFor(note);
        const uint32_t ink = f > 0.55f ? 0x1A0D09 : f > 0.12f ? cHot : mix(cScreen, mix(col, cHot, note == hov ? 0.6f : 0.f), note == hov ? 1.f : strength);
        for (int r = 0; g && *g; ++g) {
            int k = 0;
            for (; *g && *g != '/'; ++g, ++k) if (*g == '#') c.put(x + 2 + k, y + 1 + r + (press ? 1 : 0), ink);
            ++r;
            if (!*g) break;
        }
        if (busy) {                                          // a light runs along the bottom while it is made
            const int p = (int)((frame_ / 2 + (unsigned)note * 5) % (unsigned)kCellW);
            for (int k = 0; k < 3; ++k) c.put(x + (p + kCellW - k) % kCellW, y + kCellH - 1, mix(bg, cHot, 0.8f - 0.25f * (float)k));
        } else if (i == st_.last && f < 0.3f) c.hline(x + 3, x + 8, y + kCellH - 1, mix(cScreen, col, 0.9f));   // the last one played
        if (note == hov) c.bevel(x, y, kCellW, kCellH, mix(col, cHot, 0.35f), mix(col, cHot, 0.35f));
        if (s.landing >= 0) {                                // on its way: the frame closes clockwise
            constexpr int n = 2 * (kCellW + kCellH) - 4;
            const int lit = std::max(1, (int)(s.landing * (float)n + 0.5f));
            for (int k = 0; k < n; ++k) {
                int px, py, j = k;
                if (j < kCellW) { px = j; py = 0; } else if ((j -= kCellW) < kCellH - 1) { px = kCellW - 1; py = j + 1; }
                else if ((j -= kCellH - 1) < kCellW - 1) { px = kCellW - 2 - j; py = kCellH - 1; } else { j -= kCellW - 1; px = 0; py = kCellH - 2 - j; }
                c.put(x + px, y + py, k < lit ? (k == lit - 1 ? cHot : col) : mix(cScreen, col, 0.3f));
            }
        }
    }

    // ---------------------------------------------------------------- the readout under the moon
    static void meter(Canvas& c, const char* label, float v, uint32_t on) {
        int x = kInfo.x0;
        if (label) { c.text(x, 102, label, cDim); x += 6 * (int)std::max<size_t>(4, std::strlen(label) + 1); }
        const int n = (kInfo.x1 - x + 2) / 6, lit = (int)std::lround(sat(v) * (float)n);
        for (int k = 0; k < n; ++k) c.fill(x + 6 * k, 103, 5, 5, k < lit ? on : cFaint);
    }
    void drawInfo(Canvas& c) {
        const int X = kInfo.x0, R = kInfo.x1, hov = hoverNote(), p = hov >= 0 ? -1 : readoutParam();
        if (p >= 0 && p < core_->numParams()) {              // a knob
            char nm[32], val[32];
            std::snprintf(nm, sizeof nm, "%s", core_->info(p).name); upper(nm);
            core_->displayText(p, val, sizeof val);
            c.text(X, 84, nm, cMid);
            const int sc = Canvas::textW(val, 2) <= R - X - Canvas::textW(nm) - 6 ? 2 : 1;
            putText(c, R + 1 - Canvas::textW(val, sc), 84, val, cBright, sc);
            meter(c, nullptr, core_->param(p), cBright);
            return;
        }
        if (hov >= 0 && soundForNote(hov) < 0) {
            char nn[16]; noteName(hov, nn, sizeof nn);
            std::snprintf(nn + std::strlen(nn), sizeof nn - std::strlen(nn), " %d", hov);
            c.text(X, 84, "FREE KEY", cDim);
            putText(c, R + 1 - 6 * (int)std::strlen(nn) + 1, 84, nn, cDim);
            meter(c, "OUT", level_, cBright);
            return;
        }
        int next = -1;                                       // the one that lands soonest
        for (int i = 0; i < numSounds(); ++i) if (st_.s[(size_t)i].landing >= 0 && (next < 0 || st_.s[(size_t)i].landing > st_.s[(size_t)next].landing)) next = i;
        const int i = hov >= 0 ? soundForNote(hov) : next >= 0 ? next : st_.last;
        char line[40] = "";
        uint32_t col = cMid;
        if (i >= 0) {
            const SoundDef& d = sound(i);
            char nm[24], nn[16];
            std::snprintf(nm, sizeof nm, "%s", d.name); upper(nm);
            noteName(d.note, nn, sizeof nn);
            std::snprintf(nn + std::strlen(nn), sizeof nn - std::strlen(nn), " %d", d.note);
            c.text(X, 84, nm, mix(kSec[d.section], cHot, 0.25f));
            putText(c, R + 2 - 6 * (int)std::strlen(nn), 84, nn, mix(cScreen, kSec[d.section], 0.7f));
            status(i, line, sizeof line, col);
        } else {
            std::snprintf(line, sizeof line, "%d", numSounds());
            c.text(X, 84, line, cBright);
            c.text(X + 6 * (int)std::strlen(line) + 6, 84, "DARK HITS", cBright);
            putText(c, R + 2 - 30, 84, "C1-B5", cDim);
            snareLine(line, sizeof line, col);
        }
        if (noteAge_ < 75) { std::snprintf(line, sizeof line, "%s", note_); col = cHot; }
        c.text(X, 93, line, col);
        if (i >= 0 && st_.s[(size_t)i].landing >= 0) meter(c, "BAR", st_.s[(size_t)i].landing, kSec[sound(i).section]);
        else if (st_.pending > 0 && most_ > 0) meter(c, "LOAD", 1.f - (float)st_.pending / (float)(most_ + 1), kSec[S_RISERS]);
        else meter(c, "OUT", level_, cBright);
    }
    void snareLine(char* b, size_t n, uint32_t& col) const {
        const bool yours = core_->param(P_SNARE) >= 0.5f;
        if (st_.snare == SnareStatus::Missing && yours) { std::snprintf(b, n, "SNARE MISSING"); col = 0xFF4A3A; }
        else if (st_.snare == SnareStatus::Loading) std::snprintf(b, n, "LOADING SNARE");
        else if (yours && st_.snare == SnareStatus::Synth) std::snprintf(b, n, "NO SNARE: DROP A WAV");
        else if (yours && !snareName_.empty()) { std::snprintf(b, n, "%.*s", 23, snareName_.c_str()); upper(b); }
        else std::snprintf(b, n, "SNARE: %s", yours ? "YOURS" : "SYNTH");
    }
    void status(int i, char* b, size_t n, uint32_t& col) const {
        const SoundDef& d = sound(i);
        const GuiState::Sound& s = st_.s[(size_t)i];
        if (s.landing >= 0) {
            if (s.bar > 0) std::snprintf(b, n, "LANDS BAR %d", s.bar); else std::snprintf(b, n, "ON ITS WAY");
            col = cHot;
        } else if (s.status == SoundStatus::Rendering) { std::snprintf(b, n, st_.pending > 1 ? "RENDERING, %d TO GO" : "RENDERING", st_.pending); col = kSec[S_RISERS]; }
        else if ((d.deps & D_SNARE) && core_->param(P_SNARE) >= 0.5f && st_.snare != SnareStatus::Yours) snareLine(b, n, col);
        else if (d.partner) { std::snprintf(b, n, "THEN %s", soundForNote(d.partner) >= 0 ? sound(soundForNote(d.partner)).name : ""); upper(b); }
        else if (d.kind == K_RISER) { const int bars = 1 << (int)std::lround(core_->param(P_LENGTH) * 3.f); std::snprintf(b, n, bars > 1 ? "LANDS %d BARS LATER" : "LANDS %d BAR LATER", bars); }
        else if (d.deps & D_SNARE) snareLine(b, n, col);
        else if (d.deps & D_KEY) { char k[8]; core_->displayText(P_KEY, k, sizeof k); std::snprintf(b, n, "TUNED TO %s", k); if (char* q = std::strchr(b, '#')) std::snprintf(q, n - (size_t)(q - b), " SHARP"); }
        else if (d.deps & D_TEMPO) std::snprintf(b, n, "FOLLOWS THE TEMPO");
        else std::snprintf(b, n, "%s", kRowName[d.section]);
    }
};
} // namespace

GuiState readGuiState(Engine& e) {
    GuiState g;
    for (int i = 0; i < numSounds(); ++i) {
        GuiState::Sound& s = g.s[(size_t)i];
        s.hits = e.hits[(size_t)i].load(std::memory_order_relaxed);
        s.status = e.status(i);
        const uint32_t l = e.landing[(size_t)i].load(std::memory_order_relaxed);
        if (l) { s.landing = (float)((l & 4095) - 1) / 4000.f; s.bar = (int)(l >> 12); }
    }
    g.last = e.lastSound.load(std::memory_order_relaxed);
    g.pending = e.rendersPending();
    g.snare = e.snareStatus();
    g.peak = e.outPeak.exchange(0.f, std::memory_order_relaxed);
    return g;
}
CraterEditorBase* createCraterEditor(CraterCore* core) { return new CraterEditor(core); }
void craterEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
Rect mapCell(int note) {
    const int k = note - kFirstNote, x = kMapX + (k % 12) * kPitchX, y = kMapY + (4 - k / 12) * kPitchY;
    return {x, y, x + kCellW - 1, y + kCellH - 1};
}

} // namespace crater
