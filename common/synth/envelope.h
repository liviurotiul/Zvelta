#pragma once
// synth/envelope.h - analog-style ADSR + declick ramp.
//
// Adsr: each segment is an RC (one-pole) curve aimed at a target slightly beyond its end point
// ("overshoot ratio", as in analog envelope generators and Nigel Redmon's EarLevel ADSR), so a
// segment ends after a finite, exactly known time:
//   attack : 0 -> 1 in attackSec           (aims at 1 + attackRatio, gentle convex curve)
//   decay  : 1 -> 0 in decaySec            (aims at sustain - decayRatio; i.e. the time is the
//            full-scale fall time; reaching the sustain level takes proportionally less)
//   release: 1 -> 0 in releaseSec          (same RC rate; from a lower level it is shorter,
//            exactly like an analog EG)
// With the default decay/release ratio (0.001) the curve is ~-60 dB at the end of the time, so
// "time" means "time to silence", matching what players expect from the knob.
// Retrigger (noteOn while still sounding) restarts the attack from the CURRENT level -> no click.
// kill() does a short linear fade to zero for voice stealing.
// The state is double: at 192 kHz a float level moves by only a few ulps per sample, which made
// a 30 s attack 21 % too slow.
#include <cmath>
#include "synth/util.h"

namespace synth {

class Adsr {
public:
    enum Stage { Idle, Attack, Decay, Sustain, Release, Kill };

    void setSampleRate(float fs) { fs_ = fs; sCoef_ = std::fmin(1.0, 48.0 / (double)fs); recalc(); }
    // times in seconds, sustain 0..1
    void setParams(float attackSec, float decaySec, float sustain, float releaseSec) {
        sustain = clampf(sustain, 0.0f, 1.0f);
        if (attackSec == a_ && decaySec == d_ && sustain == s_ && releaseSec == r_) return;
        a_ = attackSec; d_ = decaySec; s_ = sustain; r_ = releaseSec;
        recalc();
    }
    void setAttack(float sec) { a_ = sec; recalc(); }
    void setDecay(float sec) { d_ = sec; recalc(); }
    void setSustain(float s) { s_ = clampf(s, 0.0f, 1.0f); recalc(); }
    void setRelease(float sec) { r_ = sec; recalc(); }
    // curve shape: attackRatio large (e.g. 5) = nearly linear, small (0.01) = very exponential.
    void setCurves(float attackRatio, float decayReleaseRatio) {
        aRatio_ = attackRatio > 1e-4f ? attackRatio : 1e-4f;
        drRatio_ = decayReleaseRatio > 1e-6f ? decayReleaseRatio : 1e-6f;
        aLog_ = std::log((1.0 + aRatio_) / aRatio_);
        drLog_ = std::log((1.0 + drRatio_) / drRatio_);
        recalc();
    }

    // Gate on. hardReset=true starts from 0 (only for a voice that is known silent).
    void noteOn(bool hardReset = false) {
        if (hardReset) level_ = 0.0;
        stage_ = Attack;
    }
    void noteOff() {
        if (stage_ != Idle && stage_ != Kill) stage_ = Release;
    }
    // fast linear fade-out (voice steal / all-sound-off). After it reaches 0 the EG is Idle.
    void kill(float seconds = 0.003f) {
        if (stage_ == Idle) return;
        const double n = (double)seconds * fs_;
        killStep_ = level_ / (n > 1.0 ? n : 1.0);
        stage_ = Kill;
    }
    void reset() { level_ = 0.0; stage_ = Idle; }

    inline float process() {
        switch (stage_) {
        case Idle: return 0.0f;
        case Attack:
            level_ = aBase_ + level_ * aCoef_;
            if (level_ >= 1.0) { level_ = 1.0; stage_ = Decay; }
            break;
        case Decay:
            // already at or below the sustain level (it was raised while decaying): glide up to it in
            // the Sustain stage instead of jumping there
            if (level_ <= s_) { stage_ = Sustain; break; }
            level_ = dBase_ + level_ * dCoef_;
            if (level_ <= s_) { level_ = s_; stage_ = Sustain; }
            break;
        case Sustain:
            // follow sustain changes smoothly (knob moves while holding)
            level_ += (s_ - level_) * sCoef_;       // ~21 ms at any sample rate
            break;
        case Release:
            level_ = rBase_ + level_ * rCoef_;
            if (level_ <= 0.0) { level_ = 0.0; stage_ = Idle; }
            break;
        case Kill:
            level_ -= killStep_;
            if (level_ <= 0.0) { level_ = 0.0; stage_ = Idle; }
            break;
        }
        return (float)level_;
    }
    // fill a block (returns last value)
    float processBlock(float* out, int n) { for (int i = 0; i < n; ++i) out[i] = process(); return (float)level_; }

    bool isActive() const { return stage_ != Idle; }
    bool isReleasing() const { return stage_ == Release || stage_ == Kill; }
    Stage stage() const { return stage_; }
    float level() const { return (float)level_; }

private:
    float fs_ = 48000.0f;
    float a_ = 0.005f, d_ = 0.3f, s_ = 0.7f, r_ = 0.3f;
    float aRatio_ = 0.3f, drRatio_ = 0.001f;
    double aLog_ = 1.466337068793427, drLog_ = 6.908754779315221;   // ln((1 + ratio) / ratio)
    double aCoef_ = 0, aBase_ = 0, dCoef_ = 0, dBase_ = 0, rCoef_ = 0, rBase_ = 0, sCoef_ = 0.001;
    double level_ = 0, killStep_ = 0;
    Stage stage_ = Idle;

public:
    Adsr() { recalc(); }   // usable even if no setter is ever called
private:
    // coefficient so that the curve covers its full span (span+ratio -> ratio) in 'sec'
    static double coefFor(double sec, double logSpan, double fs) {
        const double n = sec * fs;
        return n < 1.0 ? 0.0 : std::exp(-logSpan / n);
    }
    void recalc() {
        // minimum attack 0.5 ms keeps even "instant" attacks click-free on retrigger
        const float a = a_ > 0.0005f ? a_ : 0.0005f;
        aCoef_ = coefFor(a, aLog_, fs_);
        aBase_ = (1.0 + aRatio_) * (1.0 - aCoef_);
        const float d = d_ > 0.0005f ? d_ : 0.0005f;
        dCoef_ = coefFor(d, drLog_, fs_);
        dBase_ = ((double)s_ - drRatio_) * (1.0 - dCoef_);
        const float r = r_ > 0.0005f ? r_ : 0.0005f;
        rCoef_ = coefFor(r, drLog_, fs_);
        rBase_ = -(double)drRatio_ * (1.0 - rCoef_);
    }
};

// Short linear gain ramp used to remove clicks: when a voice is stolen/retriggered with a
// different oscillator phase, or when a patch is switched. start(from, to) then multiply.
class Declick {
public:
    void setSampleRate(float fs, float seconds = 0.002f) { len_ = (int)(fs * seconds) + 1; }
    void start(float from, float to) { ramp_.snap(from); ramp_.rampTo(to, len_); }
    void fadeOut() { ramp_.rampTo(0.0f, len_); }
    void fadeIn() { ramp_.rampTo(1.0f, len_); }
    void set(float v) { ramp_.snap(v); }
    inline float next() { return ramp_.next(); }
    bool done() const { return ramp_.done(); }
    float value() const { return ramp_.cur; }
private:
    LinearRamp ramp_;
    int len_ = 97;
};

} // namespace synth
