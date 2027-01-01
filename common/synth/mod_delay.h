#pragma once
// synth/mod_delay.h - ModDelay: one fractional delay tap for chorus, flanger, vibrato, tape echo,
// Haas and physical models. prepare() allocates.
//
//  * 4-point Hermite reads (default) or 6-point Lagrange (setQuality(HQ)): for feedback loops, where
//    interpolation loss adds up. Loss at 10 kHz / 48 kHz, worst case: linear 2.0 dB, Hermite 0.5 dB,
//    Lagrange 0.2 dB.
//  * Read position in double, so 4 s at 192 kHz still has sub-sample resolution.
//  * Two ways to change the time while running:
//      setDelayMs(ms)  glides (tape-style pitch bend, setGlide() sets the time constant)
//      jumpToMs(ms)    crossfades in 15 ms (no pitch bend: tempo changes, patch changes)
//
//    d.prepare(fs, 50.0f);  d.setDelayMs(7.0f);  d.snap();
//    wet = d.process(x, lfo * depthSamples);          // modulation offset in samples (delay >= 2)
//    with feedback:  wet = d.read(mod); d.write(x + fb * wet);
#include <algorithm>
#include <cmath>
#include "synth/util.h"
#include "synth/effects.h"

namespace synth {

class ModDelay {
public:
    enum Quality { Normal, HQ };
    void prepare(float fs, float maxMs) {
        fs_ = fs;
        line_.prepare((int)(maxMs * 0.001f * fs) + 16);
        max_ = (double)line_.maxDelay() - 4.0;
        fadeStep_ = 1.0f / (0.015f * fs);
        setGlide(glideMs_);
        setDelayMs(ms_);
        reset();
    }
    void reset() { line_.clear(); snap(); }
    void setQuality(Quality q) { q_ = q; }
    void setGlide(float ms) { glideMs_ = ms; glide_ = ms > 0 ? 1.0 - std::exp(-1.0 / (0.001 * (double)ms * (double)fs_)) : 1.0; }
    void setDelayMs(float ms) { ms_ = ms; target_ = limit((double)ms * 0.001 * (double)fs_); }
    void setDelaySamples(double d) { target_ = limit(d); ms_ = (float)(target_ * 1000.0 / (double)fs_); }
    // crossfade to a new time. A jump during a running crossfade waits for it to finish.
    void jumpToMs(float ms) { setDelayMs(ms); jump_ = true; }
    void snap() { pos_ = target_; old_ = target_; fade_ = 1.0f; jump_ = false; }
    double delaySamples() const { return pos_; }

    // delay d >= 1 sample counted from the next write: with d = 1, read() returns the sample
    // written last. mod is added to the (glided) delay time.
    inline float read(float mod = 0.0f) {
        if (jump_ && fade_ >= 1.0f) { old_ = pos_; pos_ = target_; fade_ = 0.0f; jump_ = false; }
        else if (!jump_) pos_ += (target_ - pos_) * glide_;
        float y = tap(pos_ + (double)mod);
        if (fade_ < 1.0f) {
            const float o = tap(old_ + (double)mod);
            y = o + (y - o) * fade_;
            fade_ += fadeStep_;
        }
        return y;
    }
    inline void write(float x) { line_.write(flushDenorm(x)); }
    // extra tap at any delay in samples (multi-tap effects)
    inline float tap(double d) const {
        d = limit(d);
        const int i = (int)d;
        const float f = (float)(d - (double)i);
        return q_ == HQ ? line_.readLagrange6(i, f) : line_.readHermite(i, f);
    }
    // no feedback: delay counted from the current sample
    inline float process(float x, float mod = 0.0f) { write(x); return read(mod + 1.0f); }

private:
    DelayLine line_;
    float fs_ = 48000, ms_ = 5.0f, glideMs_ = 50.0f, fadeStep_ = 0.001f, fade_ = 1.0f;
    double max_ = 1, target_ = 1, pos_ = 1, old_ = 1, glide_ = 0.0004;
    Quality q_ = Normal;
    bool jump_ = false;
    // the interpolators need 3 samples on the near side
    inline double limit(double d) const { return d > 3.0 ? (d < max_ ? d : max_) : 3.0; }
};

} // namespace synth
