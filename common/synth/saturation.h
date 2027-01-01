#pragma once
// synth/saturation.h - waveshapers, oversampling, lo-fi and a fixed cabinet voicing.
//
//  Shapers (stateless, float -> float, all bounded):
//    softClip   cubic, linear around 0, exactly +-1 at |x| >= 1.5
//    tanhClip   fastTanh
//    hardClip   clamp to +-1
//    tube       asymmetric (even harmonics), silent at rest: (tanh(x + b) - tanh(b)) / (1 - tanh(b)).
//               The positive side tops out at +1; the negative side is the longer one and reaches
//               -(1 + tanh b) / (1 - tanh b), i.e. -1.8 at the default bias. Makes DC: use a DcBlocker.
//    foldback   triangle wavefolder (period 4). INVERTS the polarity: -x for |x| < 1, folds beyond
//    fuzz       asymmetric exponential fuzz, harder on the negative half
//  Oversampler<F> (F = 2 or 4): polyphase half-band IIR (two all-pass chains, Valimaki /
//    Laurent de Soras "HIIR" design via elliptic parameters). Coefficients are designed at
//    construction. 2x: 8 coefs (transition 0.0406); 4x adds a 6-coef second stage (transition 0.14).
//    Usage per input sample:  os.upsample(x, buf); for k<F: buf[k] = shape(buf[k]); y = os.downsample(buf);
//    Group delay ~2-3 base-rate samples (frequency dependent, IIR).
//  BitCrusher : bit-depth reduction (fractional bits, 1..16) + sample-rate reduction (S&H).
//  CabinetEq  : fixed 4x12-style voicing (HP 80 Hz, low bump, mid scoop, presence, steep LP),
//               with one "tone" control moving the top end. Use on the summed output.
#include <cmath>
#include "synth/util.h"
#include "synth/filters_va.h"

namespace synth {

// ------------------------------------------------------------------ shapers
inline float softClip(float x) {
    if (x >= 1.5f) return 1.0f;
    if (x <= -1.5f) return -1.0f;
    return x - (4.0f / 27.0f) * x * x * x;
}
inline float tanhClip(float x) { return fastTanh(x); }
inline float hardClip(float x) { return x > 1.0f ? 1.0f : (x < -1.0f ? -1.0f : x); }
// bias 0..0.9: amount of asymmetry
inline float tube(float x, float bias = 0.3f) {
    const float tb = fastTanh(bias);
    const float y = fastTanh(x + bias) - tb;
    // normalised so the positive excursion reaches 1
    return y / (1.0f - tb);
}
inline float foldback(float x) {
    // triangle fold with period 4: -x for |x| <= 1, 1..3 folds back, ... (blocks.h has a
    // polarity-true, antialiased AdaaShaper<ShapeFold>)
    const float t = x * 0.25f + 0.25f;
    const float f = t - std::floor(t);
    return 4.0f * std::fabs(f - 0.5f) - 1.0f;   // -1..1
}
// amount 0..1 (gain 1..40 internally)
inline float fuzz(float x, float amount = 0.5f) {
    const float g = 1.0f + 39.0f * clampf(amount, 0.0f, 1.0f);
    const float v = x * g;
    // positive: soft exponential, negative: harder & lower ceiling (like a transistor fuzz)
    const float y = v >= 0.0f ? 1.0f - std::exp(-v) : -0.85f * (1.0f - std::exp(1.6f * v));
    return y;
}

// ------------------------------------------------------------------ half-band IIR design
// Polyphase IIR half-band coefficients (port of the classic elliptic design used in HIIR by
// Laurent de Soras, WTFPL). transition = normalised transition bandwidth (relative to the
// high sample rate), e.g. 0.04 -> passband to ~0.23 fs_high. nbrCoefs >= 1.
inline void designHalfband(double* coef, int nbrCoefs, double transition) {
    const double pi = 3.14159265358979323846;
    double k = std::tan((1.0 - transition * 2.0) * pi / 4.0);
    k *= k;
    const double kksqrt = std::pow(1.0 - k * k, 0.25);
    const double e = 0.5 * (1.0 - kksqrt) / (1.0 + kksqrt);
    const double e2 = e * e, e4 = e2 * e2;
    const double q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));
    const int order = nbrCoefs * 2 + 1;
    for (int index = 0; index < nbrCoefs; ++index) {
        const int c = index + 1;
        double num = 0, den = 0;
        {
            int i = 0, j = 1;
            double t;
            do {
                t = std::pow(q, (double)(i * (i + 1))) * std::sin((i * 2 + 1) * c * pi / order) * j;
                num += t; j = -j; ++i;
            } while (std::fabs(t) > 1e-100 && i < 100);
        }
        {
            int i = 1, j = -1;
            double t;
            do {
                t = std::pow(q, (double)(i * i)) * std::cos(i * 2 * c * pi / order) * j;
                den += t; j = -j; ++i;
            } while (std::fabs(t) > 1e-100 && i < 100);
        }
        num *= std::pow(q, 0.25);
        den += 0.5;
        const double ww = num / den, wwsq = ww * ww;
        const double x = std::sqrt((1.0 - wwsq * k) * (1.0 - wwsq / k)) / (1.0 + wwsq);
        coef[index] = (1.0 - x) / (1.0 + x);
    }
}

// One 2x stage: two chains of first-order all-passes in z^-2 (run at the low rate).
template <int NC> class Halfband2x {
public:
    explicit Halfband2x(double transition) {
        double c[NC];
        designHalfband(c, NC, transition);
        for (int i = 0; i < NC; ++i) c_[i] = (float)c[i];
        reset();
    }
    void reset() { for (int i = 0; i < NC; ++i) { xu_[i] = yu_[i] = xd_[i] = yd_[i] = 0; } }
    // 1 sample in -> 2 samples out (gain 1)
    inline void up(float in, float& o0, float& o1) {
        float s0 = in, s1 = in;
        run(s0, s1, xu_, yu_);
        o0 = s0; o1 = s1;
    }
    // 2 samples in (in0 earlier) -> 1 sample out
    inline float down(float in0, float in1) {
        float s0 = in1, s1 = in0;
        run(s0, s1, xd_, yd_);
        return 0.5f * (s0 + s1);
    }
private:
    float c_[NC];
    float xu_[NC], yu_[NC], xd_[NC], yd_[NC];
    // even coefficients on path 0, odd on path 1:  y = c (x - y1) + x1
    inline void run(float& s0, float& s1, float* x, float* y) {
        for (int i = 0; i < NC; i += 2) {
            const float t0 = x[i];
            x[i] = s0;
            s0 = (s0 - y[i]) * c_[i] + t0;
            y[i] = s0 = flushDenorm(s0);
            if (i + 1 < NC) {
                const float t1 = x[i + 1];
                x[i + 1] = s1;
                s1 = (s1 - y[i + 1]) * c_[i + 1] + t1;
                y[i + 1] = s1 = flushDenorm(s1);
            }
        }
    }
};

// Oversampler<2> or Oversampler<4>. Mono; use one per channel / per voice.
template <int F> class Oversampler {
    static_assert(F == 2 || F == 4, "Oversampler: factor must be 2 or 4");
public:
    static constexpr int kFactor = F;
    void reset() { s1_.reset(); s1d_.reset(); s2_.reset(); s2d_.reset(); }
    inline void upsample(float x, float* out) {
        if (F == 2) { s1_.up(x, out[0], out[1]); return; }
        float a, b;
        s1_.up(x, a, b);
        s2_.up(a, out[0], out[1]);   // a, b are consecutive samples of the 2x stream
        s2_.up(b, out[2], out[3]);
    }
    inline float downsample(const float* in) {
        if (F == 2) return s1d_.down(in[0], in[1]);
        const float a = s2d_.down(in[0], in[1]);
        const float b = s2d_.down(in[2], in[3]);
        return s1d_.down(a, b);
    }
private:
    // stage 1 (base <-> 2x): steep, passband to ~20 kHz at 48k. Stage 2 (2x <-> 4x): only has to
    // keep 0..24 kHz and reject from 72 kHz, so a wide transition (0.14) and 6 coefficients suffice.
    Halfband2x<8> s1_{0.0406}, s1d_{0.0406};
    Halfband2x<6> s2_{0.14}, s2d_{0.14};
};

// ------------------------------------------------------------------ bitcrusher
class BitCrusher {
public:
    void setSampleRate(float fs) { fs_ = fs; if (hz_ > 0) setRate(hz_); }
    // bits 1..16 (fractional ok)
    void setBits(float bits) { bits = clampf(bits, 1.0f, 16.0f); levels_ = std::exp2(bits - 1.0f); }
    // target sample rate in Hz (>= fs = off)
    void setRate(float hz) { hz_ = hz; step_ = clampf(hz / fs_, 0.0f, 1.0f); }
    void reset() { acc_ = 1.0f; held_ = 0; }
    inline float process(float x) {
        acc_ += step_;
        if (acc_ >= 1.0f) { acc_ -= 1.0f; held_ = std::round(x * levels_) / levels_; }
        return held_;
    }
private:
    float fs_ = 48000, levels_ = 32768, step_ = 1, acc_ = 1, held_ = 0, hz_ = 0;
};

// ------------------------------------------------------------------ cabinet voicing
class CabinetEq {
public:
    void setSampleRate(float fs) {
        fs_ = fs;
        hp_.setSampleRate(fs); hp_.setMode(Svf::HP); hp_.setQ(0.707f); hp_.setCutoff(80.0f);
        low_.setSampleRate(fs); low_.setCutoff(120.0f); low_.setQ(1.0f); low_.setMode(Svf::BP);
        mid_.setSampleRate(fs); mid_.setCutoff(450.0f); mid_.setQ(0.9f); mid_.setMode(Svf::BP);
        pres_.setSampleRate(fs); pres_.setCutoff(2600.0f); pres_.setQ(1.2f); pres_.setMode(Svf::BP);
        lp1_.setSampleRate(fs); lp1_.setMode(Svf::LP); lp1_.setQ(0.54f);
        lp2_.setSampleRate(fs); lp2_.setMode(Svf::LP); lp2_.setQ(1.3f);
        setTone(tone_);
    }
    // 0 = dark (LP ~3.5 kHz), 0.5 = classic (~5.5 kHz), 1 = open (~9 kHz)
    void setTone(float t) {
        tone_ = clampf(t, 0.0f, 1.0f);
        const float f = mapExp(tone_, 3500.0f, 9000.0f);
        lp1_.setCutoff(f); lp2_.setCutoff(f * 1.1f);
    }
    void reset() { hp_.reset(); low_.reset(); mid_.reset(); pres_.reset(); lp1_.reset(); lp2_.reset(); }
    inline float process(float x) {
        float y = hp_.process(x);
        y += 0.41f * low_.process(y);   // +3 dB bump at 120 Hz
        y -= 0.37f * mid_.process(y);   // -4 dB scoop at 450 Hz
        y += 0.58f * pres_.process(y);  // +4 dB presence at 2.6 kHz
        return lp2_.process(lp1_.process(y));
    }
private:
    float fs_ = 48000, tone_ = 0.5f;
    Svf hp_, low_, mid_, pres_, lp1_, lp2_;
};

} // namespace synth
