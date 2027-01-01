#pragma once
// The device window: one small picture per device, moved by what the engine does.
#include <cstdint>
#include "gui/gui_fx.h"

namespace pat {

// 116 x 40 brightness picture, 0 = screen, 64 faint, 128 dim, 191 mid, 255 bright
struct Pic {
    static constexpr int W = 116, H = 40;
    uint8_t v[W * H];
    int cx0 = 0, cy0 = 0, cx1 = W - 1, cy1 = H - 1; // clip

    void clear() { for (uint8_t& p : v) p = 0; }
    void clip(int x0, int y0, int x1, int y1);
    void noClip() { cx0 = cy0 = 0; cx1 = W - 1; cy1 = H - 1; }
    void set(int x, int y, int i) { if (x >= cx0 && x <= cx1 && y >= cy0 && y <= cy1) v[y * W + x] = (uint8_t)i; }
    void mix(int x, int y, float i, float a);
    void fill(int x0, int y0, int x1, int y1, int i);
    void box(int x0, int y0, int x1, int y1, int line, int inside, int round = 0); // inside < 0: outline only
    void hl(int x0, int x1, int y, int i, int step = 1) { for (int x = x0; x <= x1; x += step) set(x, y, i); }
    void vl(int x, int y0, int y1, int i, int step = 1) { for (int y = y0; y <= y1; y += step) set(x, y, i); }
    void line(float x0, float y0, float x1, float y1, float i, float w = 1.f);
    void disc(float cx, float cy, float rx, float ry, float i);
    void ring(float cx, float cy, float rx, float ry, float i, float w = 1.f, float a0 = 0.f, float a1 = 6.2832f);
    void digit(int x, int y, int d, int i);  // 3 x 5
};

// what the picture is driven by; everything comes from the engine or the last samples it wrote
struct SceneIn {
    int device = 0;
    bool run = false;          // tape runs, record turns (transport playing or sound passing)
    bool sideB = false;
    float a = 1.f;             // MIX amount
    float lvl = 0.f;           // output level 0..1 (-42 .. 0 dBFS)
    float pitch = 0.f, drop = 0.f, gr = 0.f, fade = 0.f, pump = 0.f, noise = 0.f, beat = 0.f;
    float wave[64] = {};       // the last samples of the output, scaled to +-1
};

class Scenes {
public:
    // one frame (~30 Hz) further: hits = loud attacks since the last call, crackles = clicks since then.
    // moving = false (MOTION off): only what measures the sound goes on, the rest stands still
    void step(const SceneIn& s, int hits, int crackles, bool moving);
    void draw(Pic& p, const SceneIn& s) const;
    float turn() const { return turn_; }        // how far the reels have turned
    int dust() const { return dust_; }          // > 0: a click was just heard
    int dustCount() const { return dustN_; }

private:
    unsigned t_ = 0;
    float speed_ = 0.f, turn_ = 0.f, tape_ = 0.22f, hit_ = 0.f, swing_ = 0.f, swingV_ = 0.f, sway_ = 0.f, needle_ = 0.f, fade_ = 0.f;
    int tapeDir_ = 1, hitN_ = 0, dust_ = 0, dustN_ = 0;
    float pad_[16] = {};
    float jumpY_ = 0.f, jumpV_ = 0.f, ground_ = 0.f; int bump_ = 0, coins_ = 0;
    float echo_[4] = {-1.f, -1.f, -1.f, -1.f};
    int echoAt_ = 0;
    void strike(int hits);
    gui::Particles motes_{24};
    gui::Rng rng_{0x7A71u};

    void hubs(Pic& p, float x, float y, float r, float ang, int i) const;
    void cassette(Pic& p, const SceneIn& s) const;
    void pocket(Pic& p, const SceneIn& s) const;
    void car(Pic& p, const SceneIn& s) const;
    void stretched(Pic& p, const SceneIn& s) const;
    void video(Pic& p, const SceneIn& s) const;
    void memo(Pic& p, const SceneIn& s) const;
    void vinyl(Pic& p, const SceneIn& s) const;
    void shellac(Pic& p, const SceneIn& s) const;
    void amRadio(Pic& p, const SceneIn& s) const;
    void fmRadio(Pic& p, const SceneIn& s) const;
    void nextRoom(Pic& p, const SceneIn& s) const;
    void call(Pic& p, const SceneIn& s) const;
    void phone(Pic& p, const SceneIn& s) const;
    void sampler(Pic& p, const SceneIn& s) const;
    void dusty(Pic& p, const SceneIn& s) const;
    void disco(Pic& p, const SceneIn& s) const;
    void handheld(Pic& p, const SceneIn& s) const;
    void arena(Pic& p, const SceneIn& s) const;
};

} // namespace pat
