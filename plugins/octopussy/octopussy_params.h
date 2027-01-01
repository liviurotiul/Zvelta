#pragma once
// Octopussy parameters (persistent indices) and the panel "views" added in v1.1.
//
// v1.0 had 10 knobs. v1.1 keeps all 10 parameters exactly as they were (index, range, DSP), so old
// sets and old automation behave identically, and adds 4 parameters at the end that the panel shows
// instead of the raw ones:
//
//   view          raw (engine)   mapping
//   10 Punch   <-> 5 Attack      Attack = 0.5 * (1 - Punch)   (only the monotonic part of Attack)
//   11 Gate    <-> 7 Gate (old)  Off, -80..-60 dB in the first 15 %, then -60..-30 dB
//   12 Legato  <-> 6 Glide       off = 0.10, on = 0.75 (the audible switch is at 0.5)
//   13 HQ      <-> 8 Quality     off = Auto, on = HQ
//
// The engine only ever reads the raw parameters. The core keeps each pair in step (syncViews):
// a changed view writes its raw parameter, a changed raw parameter (old automation, old state,
// VST2 per-parameter restore) re-derives the view. Raw values the panel cannot show are kept
// untouched until the view is moved; the ADV LED shows that something hidden is non-standard.
//
// v1.2 adds Grit, Low Cut and Stereo at the end. Their default 0 is the sound of v1.1, also for hosts that restore a
// set value by value and never send the new ones. Drop is the last one; its old sound is 1, an octave.
#include <cmath>

namespace octo {

enum Param {
    pDry, pOct1, pOct2, pTone, pFormant, pAttack, pGlide, pGate, pQuality, pOut, // v1.0 (raw)
    pPunch, pGateView, pLegato, pHq,                                             // v1.1 (panel views)
    pGrit, pLowCut, pStereo, pDrop,                                              // v1.2
    kNumParams
};

struct ViewLink { int view, raw; };
constexpr ViewLink kLinks[4] = {{pPunch, pAttack}, {pGateView, pGate}, {pLegato, pGlide}, {pHq, pQuality}};
constexpr int kNumLinks = 4;

constexpr float kPunchAttackMax = 0.5f; // Attack above 0.5 makes attacks softer AND louder again (non-monotonic)
constexpr float kGlideOff = 0.10f, kGlideOn = 0.75f;

// Tone: 150 Hz .. 12 kHz, 0 = open
inline double toneHz(float v) { return v >= 0.98f ? 0.0 : 150.0 * std::pow(12000.0 / 150.0, v / 0.98); }

// Low Cut: 0 = the fixed 15 Hz of v1.1 (shown as Off) .. 250 Hz
inline double lowCutHz(float v) { return 15.0 * std::pow(250.0 / 15.0, (double)v); }

// Drop: 1 .. 12 semitones in 12 steps
inline int dropSemis(float v) { return 1 + (int)(v * 11.f + 0.5f); }
inline float dropValue(int semis) { return (float)(semis - 1) / 11.f; }

inline float clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

// ---- raw Gate (v1.0 mapping, unchanged): dB = -90 + 60 v, the engine treats <= -89.5 dB as off
inline bool rawGateOff(float v) { return -90.0 + 60.0 * v <= -89.5; }
inline double rawGateDb(float v) { return v <= 0.001f ? -100.0 : -90.0 + 60.0 * v; }

// ---- Gate view: [0, .02) Off | [.02, .15) -80..-60 dB | [.15, 1] -60..-30 dB
inline bool gateViewOff(float u) { return u < 0.02f; }
inline double gateViewDb(float u) {
    return u < 0.15f ? -80.0 + 20.0 * (u - 0.02) / 0.13 : -60.0 + 30.0 * (u - 0.15) / 0.85;
}

// view value -> raw value written into the engine parameter
inline float viewToRaw(int view, float u) {
    switch (view) {
    case pPunch: return kPunchAttackMax * (1.f - clamp01(u));
    case pGateView: return gateViewOff(u) ? 0.f : (float)((gateViewDb(u) + 90.0) / 60.0);
    case pLegato: return u > 0.5f ? kGlideOn : kGlideOff;
    case pHq: return u > 0.5f ? 1.f : 0.f;
    }
    return u;
}

// raw value -> the view position that shows it (clamped when the view cannot reach it)
inline float rawToView(int view, float r) {
    switch (view) {
    case pPunch: return clamp01(1.f - r / kPunchAttackMax);
    case pGateView: {
        if (rawGateOff(r)) return 0.f;
        const double db = -90.0 + 60.0 * r;
        if (db < -80.0) return 0.02f;
        if (db < -60.0) return (float)(0.02 + 0.13 * (db + 80.0) / 20.0);
        return clamp01((float)(0.15 + 0.85 * (db + 60.0) / 30.0));
    }
    case pLegato: return r >= 0.5f ? 1.f : 0.f;
    case pHq: return r > 0.75f ? 1.f : 0.f; // Quality: 0 Auto, 0.5 Mix, 1 HQ
    }
    return r;
}

} // namespace octo
