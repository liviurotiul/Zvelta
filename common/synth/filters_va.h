#pragma once
// synth/filters_va.h - virtual-analog filters (zero-delay-feedback / TPT, after V. Zavalishin,
// "The Art of VA Filter Design", rev. 2.1). All float, allocation-free except CombFilter::prepare.
//
//  LadderFilter : 4-pole transistor ladder. Linear ZDF solution of the global feedback loop
//                 (exact cutoff and self-oscillation frequency thanks to prewarping), with a tanh
//                 on the input-stage summing node (the differential pair at the bottom of the
//                 ladder, the dominant nonlinearity per Huovilainen 2004). The tanh bounds the
//                 self-oscillation amplitude and gives the classic "fat" overdrive.
//                 Modes: LP24, LP12, BP (LP2*HP2), HP (HP2), taps mixed Xpander-style.
//                 Bass compensation feeds the input into the feedback path to restore the
//                 passband level lost at high resonance (0 = vintage, 1 = full).
//  Svf          : Cytomic/Simper TPT state-variable filter (LP/BP/HP/Notch/Peak) with drive.
//  OnePole      : TPT one-pole LP/HP.
//  DcBlocker    : 1st-order DC block (~10 Hz).
//  CombFilter   : fractional-delay feedback comb with damping (Karplus, flanger-ish, metallic FX);
//                 setFrequency() stays in tune at any damping (the loop filter's delay is compensated).
#include <algorithm>
#include <cmath>
#include <vector>
#include "synth/util.h"

namespace synth {

// ------------------------------------------------------------------ ladder
class LadderFilter {
public:
    enum Mode { LP24, LP12, BP, HP };
    void setSampleRate(float fs) { fs_ = fs; piOverFs_ = kPi / fs; setCutoff(fc_); }
    void setMode(Mode m) { mode_ = m; }
    // exact (std::tan) - call per block or when the value changes
    void setCutoff(float hz) { fc_ = hz; setG(std::tan(clampf(hz, 5.0f, fs_ * 0.45f) * piOverFs_)); }
    // fast Pade tan - fine to call per sample for envelope/LFO modulation
    inline void setCutoffFast(float hz) { fc_ = hz; setG(fastTan(clampf(hz, 5.0f, fs_ * 0.45f) * piOverFs_)); }
    // 0..1; ~0.95 starts to self-oscillate, 1 = clear sine at the cutoff
    void setResonance(float r) { k_ = 4.2f * clampf(r, 0.0f, 1.0f); }
    void setFeedbackK(float k) { k_ = k; }  // raw loop gain (4 = edge of oscillation)
    // input drive gain: 0.25 = clean, 1 = analog warmth at full scale, 4+ = saturated.
    // Output level is compensated (1/drive below 1, 1/sqrt(drive) above).
    void setDrive(float d) {
        drive_ = d < 0.05f ? 0.05f : d;
        // below 1 the filter is linear -> full compensation; above, sqrt keeps loudness ~even
        invDrive_ = drive_ <= 1.0f ? 1.0f / drive_ : 1.0f / std::sqrt(drive_);
    }
    void setBassComp(float c) { comp_ = clampf(c, 0.0f, 1.0f); }
    void reset() { s_[0] = s_[1] = s_[2] = s_[3] = 0; }

    inline float process(float x) {
        const float G = G_, G2 = G * G, G4 = G2 * G2, iG = 1.0f - G;   // iG = 1/(1+g)
        const float xin = x * drive_;
        // y4 = G^4 u + sigma (sigma = contribution of the four states)
        const float sigma = iG * (G * (G * (G * s_[0] + s_[1]) + s_[2]) + s_[3]);
        float u = (xin * (1.0f + k_ * comp_) - k_ * sigma) / (1.0f + k_ * G4);
        u = fastTanh(u);
        // four TPT one-poles
        float v = G * (u - s_[0]); const float y1 = v + s_[0]; s_[0] = y1 + v;
        v = G * (y1 - s_[1]); const float y2 = v + s_[1]; s_[1] = y2 + v;
        v = G * (y2 - s_[2]); const float y3 = v + s_[2]; s_[2] = y3 + v;
        v = G * (y3 - s_[3]); const float y4 = v + s_[3]; s_[3] = y4 + v;
        s_[3] = flushDenorm(s_[3]);
        float y;
        switch (mode_) {
        case LP24: y = y4; break;
        case LP12: y = y2; break;
        case BP: y = 4.0f * (y2 - 2.0f * y3 + y4); break;
        default: y = u - 2.0f * y1 + y2; break;
        }
        return y * invDrive_;
    }
    float cutoff() const { return fc_; }

private:
    float fs_ = 48000, piOverFs_ = kPi / 48000.0f, fc_ = 1000;
    float G_ = 0.06f, k_ = 0, comp_ = 0, drive_ = 1, invDrive_ = 1;
    float s_[4] = {0, 0, 0, 0};
    Mode mode_ = LP24;
    inline void setG(float g) { G_ = g / (1.0f + g); }
};

// ------------------------------------------------------------------ SVF
class Svf {
public:
    enum Mode { LP, BP, HP, Notch, Peak };
    void setSampleRate(float fs) { fs_ = fs; piOverFs_ = kPi / fs; update(std::tan(clampf(fc_, 5.0f, fs_ * 0.45f) * piOverFs_)); }
    void setMode(Mode m) { mode_ = m; }
    void setCutoff(float hz) { fc_ = hz; update(std::tan(clampf(hz, 5.0f, fs_ * 0.45f) * piOverFs_)); }
    inline void setCutoffFast(float hz) { fc_ = hz; update(fastTan(clampf(hz, 5.0f, fs_ * 0.45f) * piOverFs_)); }
    // 0..1 -> Q 0.5..~50 (k = 1/Q)
    void setResonance(float r) { r = clampf(r, 0.0f, 1.0f); k_ = 2.0f * std::pow(0.01f, r); update(g_); }
    void setQ(float q) { k_ = 1.0f / (q > 0.1f ? q : 0.1f); update(g_); }
    // 0 = clean, 1 = heavy input saturation (peak level normalised)
    void setDrive(float d) {
        d = clampf(d, 0.0f, 1.0f);
        dg_ = 1.0f + 9.0f * d;
        dnorm_ = d > 0.0f ? 1.0f / fastTanh(dg_) : 1.0f;
        driven_ = d > 0.001f;
    }
    void reset() { ic1_ = ic2_ = 0; }

    // all outputs at once
    inline void processAll(float x, float& lp, float& bp, float& hp) {
        if (driven_) x = fastTanh(x * dg_) * dnorm_;
        const float v3 = x - ic2_;
        const float v1 = a1_ * ic1_ + a2_ * v3;
        const float v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
        ic1_ = flushDenorm(2.0f * v1 - ic1_);
        ic2_ = flushDenorm(2.0f * v2 - ic2_);
        lp = v2; bp = v1; hp = x - k_ * v1 - v2;
    }
    inline float process(float x) {
        float lp, bp, hp;
        processAll(x, lp, bp, hp);
        switch (mode_) {
        case LP: return lp;
        case BP: return bp * k_;          // unity gain at the centre frequency
        case HP: return hp;
        case Notch: return lp + hp;
        default: return lp - hp;          // peak
        }
    }

private:
    float fs_ = 48000, piOverFs_ = kPi / 48000.0f, fc_ = 1000;
    float g_ = 0.066f, k_ = 1.414f, a1_ = 0, a2_ = 0, a3_ = 0;
    float ic1_ = 0, ic2_ = 0, dg_ = 1, dnorm_ = 1;
    bool driven_ = false;
    Mode mode_ = LP;
    inline void update(float g) {
        g_ = g;
        a1_ = 1.0f / (1.0f + g * (g + k_));
        a2_ = g * a1_;
        a3_ = g * a2_;
    }
};

// ------------------------------------------------------------------ one-pole TPT
class OnePole {
public:
    void setCutoff(float hz, float fs) {
        const float g = std::tan(kPi * clampf(hz, 1.0f, fs * 0.45f) / fs);
        G_ = g / (1.0f + g);
    }
    void reset(float v = 0) { s_ = v; }
    inline float lp(float x) {
        const float v = G_ * (x - s_);
        const float y = v + s_;
        s_ = flushDenorm(y + v);
        return y;
    }
    inline float hp(float x) { return x - lp(x); }
private:
    float G_ = 0.5f, s_ = 0;
};

// ------------------------------------------------------------------ DC blocker
class DcBlocker {
public:
    void setSampleRate(float fs, float hz = 10.0f) { R_ = 1.0f - kTwoPi * hz / fs; }
    void reset() { x1_ = y1_ = 0; }
    inline float process(float x) {
        const float y = x - x1_ + R_ * y1_;
        x1_ = x; y1_ = flushDenorm(y);
        return y;
    }
private:
    float R_ = 0.9987f, x1_ = 0, y1_ = 0;
};

// ------------------------------------------------------------------ comb
// y = x + fb * damp(delay(y)). Delay in samples (fractional, 4-point Hermite interpolation), or set
// by frequency for pitched combs. prepare() allocates.
class CombFilter {
public:
    void prepare(float fs, float maxDelaySec) {
        fs_ = fs;
        int n = 4;
        while (n < (int)(fs * maxDelaySec) + 4) n <<= 1;
        buf_.assign((size_t)n, 0.0f);
        mask_ = n - 1;
        w_ = 0;
    }
    void reset() { std::fill(buf_.begin(), buf_.end(), 0.0f); lp_ = 0; }
    void setDelaySamples(float d) { hz_ = 0; d_ = clampf(d, 1.0f, (float)(mask_ - 3)); }
    void setFrequency(float hz) { hz_ = hz > 1.0f ? hz : 1.0f; tune(); }
    void setFeedback(float fb) { fb_ = clampf(fb, -0.995f, 0.995f); }
    void setDamping(float d) { damp_ = clampf(d, 0.0f, 0.99f); if (hz_ > 0) tune(); }   // 0 = bright, ->1 = dark
    inline float process(float x) {
        float rp = (float)w_ - d_;
        if (rp < 0) rp += (float)(mask_ + 1);
        const int i0 = (int)rp;
        const float f = rp - (float)i0;
        const float x0 = buf_[i0 & mask_], x1 = buf_[(i0 + 1) & mask_];
        float del;
        if (d_ >= 2.0f) {
            const float xm = buf_[(i0 - 1) & mask_], x2 = buf_[(i0 + 2) & mask_];
            const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const float c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
            del = ((c3 * f + c2) * f + c1) * f + x0;
        } else {
            del = x0 + (x1 - x0) * f;   // too short for four points
        }
        lp_ = flushDenorm(del + (lp_ - del) * damp_);
        const float y = flushDenorm(x + fb_ * lp_);
        buf_[w_] = y;
        w_ = (w_ + 1) & mask_;
        return y;
    }
private:
    std::vector<float> buf_ = std::vector<float>(4, 0.0f);
    int mask_ = 3, w_ = 0;
    float fs_ = 48000, d_ = 1, fb_ = 0, damp_ = 0, lp_ = 0, hz_ = 0;
    // loop length = delay + phase delay of the damping one-pole at the pitch
    void tune() {
        const float w = kTwoPi * (hz_ < 0.45f * fs_ ? hz_ : 0.45f * fs_) / fs_;
        const float pd = std::atan2(damp_ * std::sin(w), 1.0f - damp_ * std::cos(w)) / w;
        d_ = clampf(fs_ / hz_ - pd, 1.0f, (float)(mask_ - 3));
    }
};

} // namespace synth
