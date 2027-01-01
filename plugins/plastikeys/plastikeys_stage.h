#pragma once
// What lives on the Plastikeys LCD: a keyboard with the keys that sound, and a small robot that runs along it to the
// newest note. Above him the waveform or the scope, behind it a prop that goes with the kind of patch.
// Costumes: METAL long hair and horns, NEON / CITY POP sunglasses, BASS headphones, LEAD headband, KEYS bow tie,
// POCKET pocket size; Ghost Choir is a ghost, Glass Rain brings an umbrella, Dead Battery is tired.
// Everything moves per frame (LcdStage::step), never by a clock.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "gui/pixel_gui.h"
#include "plastikeys_engine.h"

namespace pk {

using gui::Canvas;
using gui::mixColour;

// LCD colours and the coloured foil glued on it
constexpr uint32_t cLcd = 0x03192B, cSeg = 0x63F0FF, cSegMid = 0x2EA9CF, cSegDim = 0x135A78, cGhost = 0x0A2C44;
constexpr uint32_t cRed = 0xE2382C, cOrange = 0xF58A1F, cYellow = 0xF5CE2E;

// ---------------------------------------------------------------- the LCD keyboard: C1 .. F6, 39 white keys of 6 px
struct LcdKeys {
    static constexpr int kX = 28, kY = 77, kBottom = 87, kLow = 24, kHigh = 89, kWhites = 39;
    static bool black(int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
    static int fold(int n) { while (n < kLow) n += 12; while (n > kHigh) n -= 12; return n; }
    static int whiteIndex(int n) {   // of the key itself, or of the white key left of a black one
        static const int w[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
        return (n / 12 - kLow / 12) * 7 + w[n % 12];
    }
    static int centre(int n) { n = fold(n); return kX + 6 * whiteIndex(n) + (black(n) ? 5 : 2); }
    static int at(int x, int y) {    // key under a point, -1 = none
        if (y < kY || y > kBottom || x < kX || x >= kX + 6 * kWhites) return -1;
        if (y < kY + 6) for (int n = kLow; n <= kHigh; ++n) if (black(n) && std::abs(x - centre(n)) <= 1) return n;
        for (int n = kLow; n <= kHigh; ++n) if (!black(n) && whiteIndex(n) == (x - kX) / 6) return n;
        return -1;
    }
};
inline uint32_t velocityColour(float v) { return v < 0.6f ? mixColour(cYellow, cOrange, v / 0.6f) : mixColour(cOrange, cRed, (v - 0.6f) / 0.4f); }

enum class Mood : uint8_t { Plain, Bass, Lead, Keys, Pad, Bell, Fx, City, Metal, Neon, Pocket };
inline Mood moodOf(const PatchDef& P) {
    static const struct { const char* cat; Mood m; } t[] = {
        {"BASS", Mood::Bass}, {"LEAD", Mood::Lead}, {"KEYS", Mood::Keys}, {"PAD/BRASS", Mood::Pad}, {"PLUCK/BELL", Mood::Bell},
        {"FX", Mood::Fx}, {"CITY POP", Mood::City}, {"METAL", Mood::Metal}, {"NEON", Mood::Neon}, {"POCKET", Mood::Pocket}};
    for (const auto& e : t) if (!std::strcmp(P.cat, e.cat)) return e.m;
    return Mood::Plain;
}

class LcdStage {
public:
    static constexpr int kX0 = 28, kX1 = 263, kTop = 48, kFloor = 75;   // the robot's feet stand on row kFloor

    // ---- one frame. motion = false: no walking, blinking or flying notes, the keys still light
    void step(const GuiFeed& f, const PatchDef& P, bool motion) {
        ++t_;
        const bool first = !seen_;
        seen_ = true;
        level_ = gui::approach(level_, std::max(f.levL.load(std::memory_order_relaxed), f.levR.load(std::memory_order_relaxed)), 0.5f);
        low_ = gui::approach(low_, f.low.load(std::memory_order_relaxed), 0.6f);
        bend_ = f.bend.load(std::memory_order_relaxed);
        wheel_ = f.wheel.load(std::memory_order_relaxed);
        beat_ = f.beat.load(std::memory_order_relaxed);
        voices_ = f.voices.load(std::memory_order_relaxed);
        dcw_ = f.dcw.load(std::memory_order_relaxed);
        for (float& l : lit_) l = l > 0.04f ? l * 0.72f : 0.0f;
        for (int i = 0; i < GuiFeed::kVoiceSlots; ++i) {
            const uint32_t w = f.voice[i].load(std::memory_order_relaxed);
            const int on = w ? (int)(w >> 23) : -1;
            if (w) {
                const int key = LcdKeys::fold((int)(w & 127));
                const float lvl = (float)(w >> 15 & 255) / 255.0f, vel = (float)(w >> 7 & 127) / 127.0f;
                const float want = w & (1u << 14) ? 0.65f + 0.35f * lvl : 0.75f * lvl;
                if (want >= lit_[key]) { lit_[key] = want; vel_[key] = vel; }
                if (on != age_[i] && !first && motion) {
                    spawn(LcdKeys::centre(key), vel);
                    if (vel > 0.85f) flash_ = 5;
                }
            }
            age_[i] = on;
        }
        const int notes = f.notes.load(std::memory_order_relaxed);
        if (first) {   // where the last note was, or on middle C
            const int key = f.lastKey.load(std::memory_order_relaxed);
            notes0_ = notes_ = notes;
            x_ = from_ = to_ = (float)LcdKeys::centre(key >= 0 ? key : 60);
        }
        if (notes != notes_) {
            const int before = (notes_ - notes0_) / 100, now = (notes - notes0_) / 100;
            notes_ = notes;
            idle_ = 0;
            bang_ = 5;
            jumpTo((float)LcdKeys::centre(std::max(0, f.lastKey.load(std::memory_order_relaxed))), motion);
            if (now > before && motion) { cheer_ = 45; std::snprintf(shout_, sizeof shout_, "%d!", now * 100); burst(); }
        } else if (voices_ == 0) ++idle_;
        if (air_ < 1.0f) {
            air_ = std::min(1.0f, air_ + 1.0f / dur_);
            x_ = from_ + (to_ - from_) * air_;
            if (air_ >= 1.0f) squash_ = 2;
        } else if (squash_ > 0) --squash_;
        if (bang_ > 0) --bang_;
        if (flash_ > 0) --flash_;
        if (cheer_ > 0 && --cheer_ == 0) shout_[0] = 0;
        if (motion && asleep() && t_ % 50 == 0) fly_[slot_++ % kFly] = {x_ + 8.0f, (float)kFloor - 14.0f, 0.0f, 0, 2};
        for (Flying& n : fly_) if (n.kind >= 0 && ++n.age > 28) n.kind = -1;
        sparks_.step(0.10f, 0.97f);
        if (!motion) { for (Flying& n : fly_) n.kind = -1; sparks_.clear(); }
        (void)P;
    }

    void poke() { cheer_ = 24; idle_ = 0; std::snprintf(shout_, sizeof shout_, "HI!"); jumpTo(x_, true); }
    bool hitRobot(int x, int y) const { return std::abs((float)x - x_) <= 8.0f && y >= kFloor - 17 && y <= kFloor; }
    bool asleep() const { return idle_ > 900; }   // half a minute without a note
    int notesPlayed() const { return notes_ - notes0_; }
    float level() const { return level_; }

    // ---- behind the trace
    void drawBack(Canvas& c, const PatchDef& P) const {
        const Mood m = moodOf(P);
        const float on = gui::clamp01(level_ * 2.5f);
        switch (m) {
        case Mood::Neon: case Mood::City: sun(c, 232, 63, m == Mood::City); break;
        case Mood::Bass: speaker(c, 236, 61, gui::clamp01(low_ * 3.0f)); break;
        case Mood::Metal: amp(c, 226, on); break;
        case Mood::Keys: cassette(c, 226, 53, on); break;
        case Mood::Pad: moon(c, 240, 57); break;
        case Mood::Bell: bell(c, 238, 52, on); break;
        case Mood::Fx: saucer(c, 232, 54, on); break;
        case Mood::Pocket: battery(c, 232, 52, P, on); break;
        case Mood::Lead: beam(c, on); break;
        default: break;
        }
        if (is(P, "Glass Rain"))
            for (int i = 0; i < 26; ++i) {
                const int x = kX0 + (i * 53 + 7) % 234, y = kTop + (int)((i * 37 + t_ * (2 + i % 2)) % 28);
                if (on > 0.03f) { c.blend(x, y, cSegMid, 0.7f); if (y > kTop) c.blend(x, y - 1, cSegDim, 0.7f); }
            }
        if (m == Mood::Metal && flash_ > 0) {   // lightning on hard hits
            int x = 196 + (int)((unsigned)notes_ * 7919u % 20u);
            for (int y = kTop; y <= kFloor - 2; ++y) {
                x += (y / 4 + notes_) % 2 ? 1 : -1;
                c.blend(x, y, cYellow, 0.2f * (float)flash_);
                c.blend(x + 1, y, cSeg, 0.15f * (float)flash_);
            }
        }
    }

    // ---- in front of it
    void drawFront(Canvas& c, const PatchDef& P, int lookX) const {
        for (const Flying& n : fly_) if (n.kind >= 0) flying(c, n);
        drawKeys(c);
        if (is(P, "Ghost Choir")) ghost(c, lookX);
        else if (moodOf(P) == Mood::Pocket) pocketRobot(c, P, lookX);
        else robot(c, P, lookX);
        sparks_.draw(c, gui::Rect{kX0, kTop, kX1, kFloor}, cYellow, cRed);
        if (shout_[0]) {
            const int w = Canvas::textW(shout_), x = std::min(kX1 - w, (int)x_ + 10);
            c.fill(x - 1, 49, w + 2, 9, cLcd);
            c.text(x, 50, shout_, cYellow);
        }
    }

private:
    struct Flying { float x = 0, y = 0, vel = 0; int age = 0, kind = -1; };   // kind 0, 1 = notes, 2 = Z
    static constexpr int kFly = 24;
    float lit_[128] = {}, vel_[128] = {};
    int age_[GuiFeed::kVoiceSlots] = {};
    Flying fly_[kFly];
    gui::Particles sparks_{24};
    int slot_ = 0, notes_ = 0, notes0_ = 0, idle_ = 0, bang_ = 0, squash_ = 0, cheer_ = 0, flash_ = 0, voices_ = 0;
    unsigned t_ = 0;
    bool seen_ = false;
    float x_ = 148, from_ = 148, to_ = 148, air_ = 1, dur_ = 5, hop_ = 3;
    float level_ = 0, low_ = 0, bend_ = 0, wheel_ = 0, beat_ = -1, dcw_ = 0;
    char shout_[16] = "";

    static bool is(const PatchDef& P, const char* name) { return !std::strcmp(P.name, name); }
    void spawn(int x, float vel) { fly_[slot_ % kFly] = {(float)x, 70.0f, vel, 0, slot_ & 1}; ++slot_; }
    void burst() {
        for (int i = 0; i < 18; ++i) {
            const float a = (float)i * 0.349f;
            sparks_.spawn({x_, (float)kFloor - 12.0f, std::cos(a) * (1.0f + 0.3f * (float)(i % 3)), std::sin(a) * 1.1f - 0.5f, 22.0f, 0});
        }
    }
    void jumpTo(float x, bool motion) {
        from_ = x_;
        to_ = x;
        if (!motion) { x_ = x; air_ = 1; return; }
        const float d = std::fabs(to_ - from_);
        dur_ = 4.0f + std::min(4.0f, d / 30.0f);
        hop_ = 3.0f + std::min(6.0f, d / 10.0f);
        air_ = 0;
    }
    int footY() const { return kFloor - (int)std::lround(air_ < 1.0f ? 4.0f * hop_ * air_ * (1.0f - air_) : 0.0f); }
    bool blinking() const { return t_ % 127 < 4 || (t_ / 127 % 3 == 1 && t_ % 127 >= 9 && t_ % 127 < 12); }

    // ---------------------------------------------------------------- keys
    void drawKeys(Canvas& c) const {
        const uint32_t white = 0x195A7A, back = 0x04121F;
        c.fill(LcdKeys::kX, LcdKeys::kY, 236, 11, back);
        for (int n = LcdKeys::kLow; n <= LcdKeys::kHigh; ++n) {
            if (LcdKeys::black(n)) continue;
            const int x = LcdKeys::kX + 6 * LcdKeys::whiteIndex(n);
            const uint32_t col = mixColour(white, velocityColour(vel_[n]), lit_[n]);
            c.fill(x, LcdKeys::kY, 5, 11, col);
            c.hline(x, x + 4, LcdKeys::kBottom, mixColour(col, back, 0.35f));
            if (n % 12 == 0 && lit_[n] < 0.1f) c.put(x + 2, LcdKeys::kBottom - 2, n == 60 ? cSeg : cSegMid);   // C, middle C bright
        }
        for (int n = LcdKeys::kLow; n <= LcdKeys::kHigh; ++n) {
            if (!LcdKeys::black(n)) continue;
            const int x = LcdKeys::centre(n) - 1;
            c.fill(x, LcdKeys::kY, 3, 7, back);
            if (lit_[n] > 0) c.fill(x, LcdKeys::kY, 3, 6, mixColour(back, velocityColour(vel_[n]), lit_[n]));
        }
    }
    void flying(Canvas& c, const Flying& n) const {
        static const char* const g[3][6] = {{"..##", "..#.", "..#.", "###.", "###.", nullptr}, {".####", ".#..#", ".#..#", "##.##", "##.##", nullptr},
                                            {"####", "..#.", ".#..", "####", nullptr, nullptr}};
        const float a = (float)n.age / 28.0f;
        const int x = (int)std::lround(n.x - 2.0f + 2.0f * std::sin((float)n.age * 0.28f)), y = (int)std::lround(n.y - 24.0f * gui::easeOutCubic(a));
        const uint32_t col = n.kind == 2 ? cSegMid : velocityColour(n.vel);
        const float k = 1.0f - a * a;
        for (int j = 0; j < 6 && g[n.kind][j]; ++j)
            for (int i = 0; g[n.kind][j][i]; ++i)
                if (g[n.kind][j][i] == '#' && y + j >= kTop && x + i >= kX0 && x + i <= kX1) c.blend(x + i, y + j, col, k);
    }

    // ---------------------------------------------------------------- the robot
    // boxes drawn twice: first one pixel larger in the background colour, so he stands out from the trace
    struct Box { int x, y, w, h; uint32_t c; };
    struct Boxes {
        Box b[48]; int n = 0;
        void add(int x, int y, int w, int h, uint32_t c) { if (n < 48) b[n++] = {x, y, w, h, c}; }
        void draw(Canvas& cv) const {
            auto clip = [&](int x, int y, int w, int h, uint32_t c) {
                const int x0 = std::max(x, kX0), y0 = std::max(y, kTop), x1 = std::min(x + w - 1, kX1), y1 = std::min(y + h - 1, kFloor);
                if (x1 >= x0 && y1 >= y0) cv.fill(x0, y0, x1 - x0 + 1, y1 - y0 + 1, c);
            };
            for (int i = 0; i < n; ++i) clip(b[i].x - 1, b[i].y - 1, b[i].w + 2, b[i].h + 2, cLcd);
            for (int i = 0; i < n; ++i) clip(b[i].x, b[i].y, b[i].w, b[i].h, b[i].c);
        }
    };
    int look(int lookX) const {
        if (lookX >= 0) return lookX < (int)x_ - 10 ? -1 : lookX > (int)x_ + 10 ? 1 : 0;   // he watches the mouse
        return air_ < 1.0f ? (to_ > from_ + 2 ? 1 : to_ < from_ - 2 ? -1 : 0) : 0;
    }
    void robot(Canvas& c, const PatchDef& P, int lookX) const {
        const Mood m = moodOf(P);
        const bool air = air_ < 1.0f, sleep = asleep();
        const int cx = (int)std::lround(x_), fy = footY();
        int bob = squash_ > 0 ? 1 : 0;
        if (!air && voices_ == 0 && beat_ >= 0.0f && beat_ - std::floor(beat_) < 0.25f) bob = 1;   // taps along with the host
        if (sleep) bob = 2;
        int hy = fy - 14 + bob, hx = cx;
        if (m == Mood::Metal && bang_ > 1) { hy += 2; hx += notes_ & 1 ? 1 : -1; }   // headbanging
        Boxes b;
        // legs and arms
        const int run = air && std::fabs(to_ - from_) > 8 ? (int)(t_ / 2 % 2) : -1;
        const int legs = 3 - bob;
        b.add(cx - 3 - (run == 0), fy - legs + 1 - (run == 1), 2, legs, cSegMid);
        b.add(cx + 2 + (run == 1), fy - legs + 1 - (run == 0), 2, legs, cSegMid);
        const bool up = cheer_ > 0 || voices_ >= 3;
        const int wave = cheer_ > 0 && cheer_ / 4 % 2 ? 1 : 0;
        for (int s : {-1, 1}) {
            if (up) { b.add(s < 0 ? cx - 7 : cx + 5, fy - 6 + bob, 3, 1, cSegMid); b.add(cx + 7 * s + s * wave, fy - 10 + bob, 1, 4, cSegMid); }
            else b.add(cx + 5 * s, fy - 6 + bob + (air ? -1 : 0), 1, 3, cSegMid);
        }
        // body (the keys on it are drawn below)
        b.add(cx - 3, fy - 6 + bob, 7, 4, cSeg);
        // long hair swings behind the head
        if (m == Mood::Metal) {
            const int lag = bang_ > 1 ? -2 : bang_ == 1 ? 1 : 0;
            b.add(hx - 7, hy + 1 + lag, 2, 9, cSegMid);
            b.add(hx + 6, hy + 1 + lag, 2, 9, cSegMid);
            b.add(hx - 5, hy - 3, 1, 3, cRed);
            b.add(hx + 5, hy - 3, 1, 3, cRed);
        }
        if (m == Mood::Bass) { b.add(hx - 4, hy - 1, 9, 1, cSegMid); b.add(hx - 7, hy + 2, 2, 4, cOrange); b.add(hx + 6, hy + 2, 2, 4, cOrange); }
        // antenna: leans with the pitch wheel, glows with the mod wheel
        const int lean = (int)std::lround(bend_ * 3.0f);
        if (m != Mood::Metal) { b.add(hx + lean / 2, hy - 1 - (m == Mood::Bass), 1, 1, cSegMid); b.add(hx + lean, hy - 2 - (m == Mood::Bass), 1, 1, mixColour(cSeg, cRed, wheel_ > 0.02f ? 0.35f + 0.65f * wheel_ : 0.0f)); }
        // head
        b.add(hx - 4, hy, 9, 8, cSeg);
        b.add(hx - 5, hy + 1, 11, 6, cSeg);
        b.draw(c);
        for (int i = 0; i < 3; ++i) c.fill(cx - 2 + 2 * i, fy - 5 + bob, 1, 2, 0x0A3A56);
        face(c, hx, hy, m, sleep, lookX);
        if (m == Mood::Keys) { c.fill(cx - 2, fy - 6 + bob, 5, 1, cRed); c.put(cx - 2, fy - 5 + bob, cRed); c.put(cx + 2, fy - 5 + bob, cRed); }
        if (m == Mood::Lead) {
            c.hline(hx - 5, hx + 5, hy + 1, cRed);
            const int f = (int)(t_ / 4 % 2);
            c.put(hx - 6, hy + 2, cRed); c.put(hx - 7, hy + 2 + f, cRed); c.put(hx - 8, hy + 3 - f, cRed);
        }
        if (is(P, "Glass Rain")) {   // umbrella
            for (int k = 0; k < 4; ++k) c.hline(std::max(kX0, hx - 3 - 2 * k), std::min(kX1, hx + 3 + 2 * k), std::max(kTop, hy - 7 + k), k == 3 ? cOrange : cRed);
            c.vline(hx, hy - 3, hy - 1, cSegMid);
        }
    }
    void face(Canvas& c, int hx, int hy, Mood m, bool sleep, int lookX) const {
        c.fill(hx - 4, hy + 2, 9, 3, cLcd);
        const int l = look(lookX);
        if (m == Mood::Neon || m == Mood::City) {
            c.hline(hx - 4, hx + 4, hy + 2, cOrange);
            c.fill(hx - 4, hy + 2, 4, 3, cOrange); c.fill(hx + 1, hy + 2, 4, 3, cOrange);
            c.put(hx - 4, hy + 4, cLcd); c.put(hx + 4, hy + 4, cLcd);
            c.put(hx - 3, hy + 2, cYellow); c.put(hx + 2, hy + 2, cYellow);
        } else if (sleep || blinking()) {
            c.hline(hx - 3, hx - 2, hy + 4, cSegMid); c.hline(hx + 2, hx + 3, hy + 4, cSegMid);
        } else {
            c.fill(hx - 3 + l, hy + 2, 2, 3, cSeg); c.fill(hx + 2 + l, hy + 2, 2, 3, cSeg);
        }
        const int open = voices_ > 0 ? (int)std::lround(gui::clamp01(dcw_) * 3.0f) : 0;   // he sings as bright as the patch
        c.hline(hx - open, hx + open, hy + 6, cLcd);
    }
    void pocketRobot(Canvas& c, const PatchDef& P, int lookX) const {
        const int cx = (int)std::lround(x_), fy = footY(), bob = squash_ > 0 || asleep() ? 1 : 0;
        const bool tired = is(P, "Dead Battery");
        const uint32_t body = tired && t_ % 46 < 9 ? cSegDim : cSeg;   // flickers
        Boxes b;
        b.add(cx - 2, fy - 1 + bob, 1, 2 - bob, cSegMid);
        b.add(cx + 2, fy - 1 + bob, 1, 2 - bob, cSegMid);
        b.add(cx - 2, fy - 3 + bob, 5, 2, body);
        b.add(cx - 3, fy - 8 + bob, 7, 5, body);
        b.add(cx + (int)std::lround(bend_ * 2.0f), fy - 9 + bob, 1, 1, wheel_ > 0.02f ? cRed : cSeg);
        b.draw(c);
        c.fill(cx - 2, fy - 7 + bob, 5, 2, cLcd);
        if (!(tired || asleep() || blinking())) { c.fill(cx - 1 + look(lookX), fy - 7 + bob, 1, 2, cSeg); c.fill(cx + 1 + look(lookX), fy - 7 + bob, 1, 2, cSeg); }
        else { c.put(cx - 1, fy - 6 + bob, cSegMid); c.put(cx + 1, fy - 6 + bob, cSegMid); }
        if (voices_ > 0) c.put(cx, fy - 4 + bob, cLcd);
    }
    void ghost(Canvas& c, int lookX) const {
        const int cx = (int)std::lround(x_), y = footY() - 15 + (int)std::lround(1.5f * std::sin((float)t_ * 0.11f));
        static const int half[13] = {2, 4, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6};
        for (int pass = 0; pass < 2; ++pass)
            for (int j = 0; j < 13; ++j)
                for (int x = cx - half[j] - !pass; x <= cx + half[j] + !pass; ++x) {
                    if (j > 10 && ((x + (int)(t_ / 5)) % 4 + 4) % 4 < j - 10) continue;   // wavy hem
                    if (x >= kX0 && x <= kX1 && y + j >= kTop) c.put(x, y + j, pass ? mixColour(cSeg, cSegMid, (float)j / 13.0f) : cLcd);
                }
        const int l = look(lookX);
        if (blinking() || asleep()) { c.hline(cx - 3, cx - 2, y + 5, cLcd); c.hline(cx + 2, cx + 3, y + 5, cLcd); }
        else { c.fill(cx - 3 + l, y + 3, 2, 3, cLcd); c.fill(cx + 2 + l, y + 3, 2, 3, cLcd); }
        const int open = voices_ > 0 ? 1 + (int)std::lround(gui::clamp01(dcw_) * 2.0f) : 0;
        if (open) c.fill(cx, y + 7, 1 + (open > 2), open, cLcd); else c.hline(cx - 1, cx + 1, y + 7, cLcd);
    }

    // ---------------------------------------------------------------- props (right end of the stage)
    void sun(Canvas& c, int cx, int cy, bool palm) const {
        for (int dy = -12; dy <= 12; ++dy) {
            const int y = cy + dy;
            if (y < kTop || y > kFloor || (dy > 0 && dy % 4 >= 4 - (dy + 4) / 5)) continue;   // the slits grow downwards
            const int hw = (int)std::sqrt(150.0f - (float)(dy * dy));
            const uint32_t col = dy < -2 ? mixColour(cYellow, cOrange, (float)(dy + 12) / 10.0f) : mixColour(cOrange, cRed, (float)(dy + 2) / 14.0f);
            for (int x = cx - hw; x <= cx + hw; ++x) c.blend(x, y, col, 0.52f + 0.35f * gui::clamp01(level_ * 2.0f));
        }
        if (!palm) return;
        for (int y = 57; y <= kFloor; ++y) c.fill(254 - (kFloor - y) / 6, y, 2, 1, 0x0B4562);
        static const signed char leaf[][2] = {{-1, 0}, {-2, -1}, {-3, -2}, {-4, -2}, {-5, -1}, {-6, 0}, {-7, 2}, {1, -1}, {2, -2}, {3, -2}, {4, -1}, {5, 0}, {6, 2},
                                              {-2, 1}, {-3, 2}, {-4, 4}, {2, 1}, {3, 3}, {0, -1}, {0, -2}, {-1, -3}, {1, -3}, {-2, -4}};
        for (const auto& l : leaf) c.fill(251 + l[0], 56 + l[1], 2, 1, 0x0F5A7E);
    }
    void speaker(Canvas& c, int cx, int cy, float push) const {
        c.disc(cx, cy, 13, cGhost);
        c.disc(cx, cy, 11, 0x06223A);
        c.disc(cx, cy, 7 + (int)std::lround(3.0f * push), mixColour(cGhost, cSegDim, 0.5f + 0.5f * push));
        c.disc(cx, cy, 3 + (int)std::lround(1.5f * push), mixColour(cSegDim, cOrange, 0.25f + 0.75f * push));
    }
    void amp(Canvas& c, int x, float on) const {
        for (int k = 0; k < 2; ++k) {
            const int y = 54 + 11 * k;
            c.fill(x, y, 26, 10, 0x08263C);
            c.bevel(x, y, 26, 10, cSegDim, cSegDim);
            for (int j = 0; j < 3; ++j) for (int i = 0; i < 11; ++i) c.put(x + 3 + 2 * i, y + 2 + 2 * j + (k ? 1 : 0), mixColour(cSegDim, cOrange, on * (((i * 7 + j * 5 + (int)t_) % 5) < 3 ? 0.8f : 0.35f)));
        }
        c.fill(x + 2, 51, 22, 3, 0x08263C);
        for (int i = 0; i < 6; ++i) c.put(x + 4 + 2 * i, 52, cSegDim);
        c.fill(x + 20, 52, 2, 1, cRed);
    }
    void cassette(Canvas& c, int x, int y, float on) const {
        c.fill(x, y, 30, 19, 0x08263C);
        c.bevel(x, y, 30, 19, cSegDim, cSegDim);
        c.fill(x + 3, y + 2, 24, 4, cOrange); c.hline(x + 3, x + 26, y + 3, cRed); c.hline(x + 3, x + 26, y + 5, cYellow);
        for (int y2 = y + 2; y2 < y + 6; ++y2) for (int x2 = x + 3; x2 < x + 27; ++x2) c.blend(x2, y2, cLcd, 0.45f);
        c.fill(x + 5, y + 8, 20, 6, cGhost);
        for (int s = 0; s < 2; ++s) {
            const int cx = x + 9 + 12 * s, cy = y + 10;
            c.disc(cx, cy, 2, cSegMid);
            const unsigned r = on > 0.03f ? t_ / 4 % 4 : 0;
            c.put(cx, cy, cLcd);
            c.put(cx + (r == 0) - (r == 2), cy + (r == 1) - (r == 3), cLcd);
        }
        c.hline(x + 7, x + 22, y + 16, cSegDim);
    }
    void moon(Canvas& c, int cx, int cy) const {
        for (int dy = -8; dy <= 8; ++dy)
            for (int dx = -8; dx <= 8; ++dx)
                if (dx * dx + dy * dy <= 66 && (dx + 4) * (dx + 4) + (dy + 2) * (dy + 2) > 50) c.blend(cx + dx, cy + dy, cYellow, 0.72f);
        static const short s[][2] = {{205, 53}, {214, 61}, {223, 51}, {252, 64}, {258, 51}, {190, 50}, {228, 67}, {176, 58}};
        for (int i = 0; i < 8; ++i) {
            const float tw = 0.5f + 0.5f * std::sin((float)t_ * 0.09f + (float)i * 2.1f);
            c.blend(s[i][0], s[i][1], cSeg, 0.35f + 0.6f * tw);
            if (tw > 0.85f) for (int k : {-1, 1}) { c.blend(s[i][0] + k, s[i][1], cSegMid, 0.6f); c.blend(s[i][0], s[i][1] + k, cSegMid, 0.6f); }
        }
    }
    void bell(Canvas& c, int cx, int y, float on) const {
        static const int half[11] = {1, 2, 3, 4, 4, 4, 5, 5, 5, 6, 8};
        const int sw = on > 0.02f ? (int)std::lround(2.4f * std::sin((float)t_ * 0.45f) * std::min(1.0f, on * 2.0f)) : 0;
        for (int j = 0; j < 11; ++j) {
            const int x = cx + sw * j / 10;
            for (int i = -half[j]; i <= half[j]; ++i) c.blend(x + i, y + j + 2, i < -half[j] / 3 ? cYellow : cOrange, 0.72f);
        }
        c.fill(cx - 1, y, 3, 2, cSegDim);
        c.fill(cx - 1 + sw / 2, y + 13, 3, 2, cRed);
        if (std::abs(sw) > 1) for (int k = 0; k < 2; ++k) { const int d = 11 + 4 * k; c.vline(cx - d, y + 4 - k, y + 9 + k, cSegDim); c.vline(cx + d, y + 4 - k, y + 9 + k, cSegDim); }
    }
    void saucer(Canvas& c, int cx, int y, float on) const {
        y += (int)std::lround(1.4f * std::sin((float)t_ * 0.08f));
        cx += (int)std::lround(5.0f * std::sin((float)t_ * 0.031f));
        if (on > 0.02f) for (int j = 0; j < 16; ++j) for (int i = -3 - j / 2; i <= 3 + j / 2; ++i) if (y + 7 + j <= kFloor) c.blend(cx + i, y + 7 + j, cYellow, 0.30f * std::min(1.0f, on * 2.0f));
        c.fill(cx - 3, y - 1, 7, 1, cSegMid); c.fill(cx - 4, y, 9, 3, cSegDim);
        c.hline(cx - 10, cx + 10, y + 4, cSegMid); c.hline(cx - 12, cx + 12, y + 3, cSegMid); c.hline(cx - 6, cx + 6, y + 5, cSegDim);
        for (int i = -2; i <= 2; ++i) c.fill(cx + 4 * i, y + 3, 2, 1, ((int)(t_ / 5) + i + 2) % 3 ? cOrange : cRed);
    }
    void battery(Canvas& c, int x, int y, const PatchDef& P, float on) const {
        const bool dead = is(P, "Dead Battery");
        c.bevel(x, y, 24, 13, cSegMid, cSegMid);
        c.fill(x + 24, y + 4, 2, 5, cSegMid);
        const int bars = dead ? (t_ % 30 < 18 ? 1 : 0) : 1 + (int)std::lround(3.0f * std::min(1.0f, on));
        for (int k = 0; k < 4; ++k) c.fill(x + 3 + 5 * k, y + 3, 4, 7, k < bars ? (dead ? cRed : cOrange) : cGhost);
    }
    void beam(Canvas& c, float on) const {   // a spotlight that follows the player
        const float a = 0.05f + 0.16f * std::min(1.0f, on * 1.5f);
        for (int y = kTop; y <= kFloor; ++y) {
            const float k = (float)(y - kTop) / (float)(kFloor - kTop), mid = 244.0f + (x_ - 244.0f) * k, hw = 1.5f + 12.0f * k;
            for (int x = std::max(kX0, (int)(mid - hw)); x <= std::min(kX1, (int)(mid + hw)); ++x) c.blend(x, y, cYellow, a);
        }
        c.fill(241, kTop, 7, 3, cSegDim);
    }
};

} // namespace pk
