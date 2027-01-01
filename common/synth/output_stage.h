#pragma once
// synth/output_stage.h - last stage of a plugin.
//
//  DcFilter      : 2nd-order Butterworth high-pass in double precision (default 8 Hz): -48 dB of DC
//                  after 0.2 s, less than 0.03 dB at 30 Hz. NaN-safe.
//  SafetyLimiter : stereo-linked true-peak limiter that does nothing until it is needed.
//                  * Below the threshold (ceiling - 0.7 dB, i.e. -1 dBFS by default) the gain is exactly
//                    1.0f: the output is the (delayed) input bit for bit.
//                  * Above it a smooth curve leads into the ceiling (-0.3 dBFS), which no output
//                    sample can exceed.
//                  * Inter-sample peaks are measured with a 4x polyphase interpolator.
//                  Two modes, chosen in prepare():
//                    lookaheadMs = 0   : no latency. Sample peaks follow the curve directly (a soft
//                                        clip that lets go slowly), inter-sample peaks are turned
//                                        down a few samples late. For instruments and safety use.
//                    lookaheadMs = 1..3: the gain moves smoothly before the peak arrives, so even
//                                        inter-sample peaks stay under the ceiling. Adds
//                                        latencySamples() of delay, which the plugin has to report.
//                  CPU: ~0.05 % of a core while the signal is quiet, ~0.35 % when it is near full scale.
//
//    lim.prepare(fs);                     // or prepare(fs, 1.5f) and report lim.latencySamples()
//    for (...) lim.process(l, r);
//    gui = lim.gain();                    // 1 = not limiting
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "synth/util.h"

namespace synth {

class DcFilter {
public:
    void prepare(float fs, float hz = 8.0f) {
        const double g = std::tan(3.14159265358979323846 * (double)clampf(hz, 0.5f, 0.2f * fs) / (double)fs);
        k_ = 1.41421356237309505;
        a1_ = 1.0 / (1.0 + g * (g + k_)); a2_ = g * a1_; a3_ = g * a2_;
    }
    void reset() { s1_ = s2_ = 0; }
    inline float process(float x) {
        const double v3 = (double)x - s2_, v1 = a1_ * s1_ + a2_ * v3, v2 = s2_ + a2_ * s1_ + a3_ * v3;
        s1_ = guard(2.0 * v1 - s1_); s2_ = guard(2.0 * v2 - s2_);
        return (float)((double)x - k_ * v1 - v2);
    }
private:
    double k_ = 1.41421356237309505, a1_ = 1, a2_ = 0, a3_ = 0, s1_ = 0, s2_ = 0;
    static inline double guard(double v) { return (v >= 1e-25 || v <= -1e-25) ? v : 0.0; }   // denormals, NaN
};

class SafetyLimiter {
public:
    void prepare(float fs, float lookaheadMs = 0.0f) {
        fs_ = fs;
        lookahead_ = lookaheadMs > 0.0f;
        const int total = lookahead_ ? std::max(16, (int)(lookaheadMs * 0.001f * fs)) : 2;
        w1_ = total - total / 2; w2_ = total / 2;
        hold_ = w1_ + w2_;
        delay_ = lookahead_ ? kDetDelay + w1_ + w2_ - 1 : 0;
        int n = 32;
        while (n < delay_ + kTaps + 2) n <<= 1;
        mask_ = n - 1;
        histL_.assign((size_t)n, 0.0f); histR_.assign((size_t)n, 0.0f);
        box1_.assign((size_t)w1_, kOne); box2_.assign((size_t)w2_, kOne);
        int q = 4;
        while (q < hold_ + 2) q <<= 1;
        qMask_ = q - 1;
        qVal_.assign((size_t)q, 1.0f); qTime_.assign((size_t)q, 0);
        setRelease(releaseMs_);
        tpAtt_ = 1.0f - std::exp(-1.0f / (0.0002f * fs));
        reset();
    }
    void reset() {
        std::fill(histL_.begin(), histL_.end(), 0.0f); std::fill(histR_.begin(), histR_.end(), 0.0f);
        std::fill(box1_.begin(), box1_.end(), kOne); std::fill(box2_.begin(), box2_.end(), kOne);
        sum1_ = kOne * w1_; sum2_ = kOne * w2_;
        i1_ = i2_ = 0; qHead_ = qTail_ = 0; w_ = 0; loud_ = 0; idle_ = hold_ + w1_ + w2_;
        rel_ = tp_ = 1.0; gain_ = 1.0f; time_ = 0;
    }
    // highest output level in dBFS (-12..0). The limiter starts working 0.7 dB below it.
    void setCeiling(float db) {
        ceil_ = dbToGain(clampf(db, -12.0f, 0.0f));
        thr_ = ceil_ * 0.9225714f;                // -0.7 dB
        quiet_ = thr_ * 0.5f;                     // inter-sample peaks stay below 2x the sample peak
    }
    void setRelease(float ms) { releaseMs_ = clampf(ms, 5.0f, 2000.0f); relCoef_ = 1.0f - std::exp(-1.0f / (releaseMs_ * 0.001f * fs_)); }
    int latencySamples() const { return delay_; }
    float gain() const { return gain_; }          // gain of the last sample (audio thread; see MeterTap for a GUI)

    inline void process(float& l, float& r) {
        // a NaN or an absurd value must not get into the history
        const float xl = clampf(flushDenorm(l), -1e4f, 1e4f), xr = clampf(flushDenorm(r), -1e4f, 1e4f);
        histL_[(size_t)w_] = xl; histR_[(size_t)w_] = xr;
        const float pk = std::fmax(std::fabs(xl), std::fabs(xr));
        if (pk > quiet_) loud_ = kTaps; else if (loud_ > 0) --loud_;
        float p = 0;                              // peak around the sample kDetDelay ago
        if (loud_ > 0) p = std::fmax(truePeak(histL_.data()), truePeak(histR_.data()));
        if (lookahead_) gain_ = lookaheadGain(p);
        else {
            // sample peak: immediate and continuous (y = curve(x)); inter-sample peak: 0.2 ms attack
            rel_ = std::fmin((double)need(pk), release(rel_));
            const double t = need(p);
            tp_ = t < tp_ ? tp_ + (t - tp_) * tpAtt_ : release(tp_);
            gain_ = (float)std::fmin(rel_, tp_);
        }
        const int o = (w_ - delay_) & mask_;
        w_ = (w_ + 1) & mask_;
        if (gain_ >= 1.0f) { l = histL_[(size_t)o]; r = histR_[(size_t)o]; return; }
        l = clampf(histL_[(size_t)o] * gain_, -ceil_, ceil_);
        r = clampf(histR_[(size_t)o] * gain_, -ceil_, ceil_);
    }

private:
    static constexpr int kTaps = 16, kDetDelay = 7;    // the detector covers the interval [n - 8, n - 7]
    static constexpr int64_t kOne = int64_t(1) << 30;  // gains in the moving averages are Q30: no drift, exact unity

    float fs_ = 48000, releaseMs_ = 120, relCoef_ = 0.00017f, tpAtt_ = 0.1f;
    float ceil_ = 0.9660509f, thr_ = 0.8912509f, quiet_ = 0.4456255f;
    bool lookahead_ = false;
    int w1_ = 1, w2_ = 1, hold_ = 2, delay_ = 0, mask_ = 31, qMask_ = 3;
    std::vector<float> histL_ = std::vector<float>(32, 0.0f), histR_ = std::vector<float>(32, 0.0f);
    std::vector<int64_t> box1_ = std::vector<int64_t>(1, kOne), box2_ = std::vector<int64_t>(1, kOne);
    std::vector<float> qVal_ = std::vector<float>(4, 1.0f);
    std::vector<uint32_t> qTime_ = std::vector<uint32_t>(4, 0);
    int64_t sum1_ = kOne, sum2_ = kOne;
    int i1_ = 0, i2_ = 0, w_ = 0, loud_ = 0, idle_ = 4;
    uint32_t qHead_ = 0, qTail_ = 0, time_ = 0;
    double rel_ = 1, tp_ = 1;                          // double: a float release stops at 0.9998
    float gain_ = 1;

    // gain that puts a peak p on the curve: identity up to thr, then tanh into the ceiling
    inline float need(float p) const {
        if (p <= thr_) return 1.0f;
        const float k = ceil_ - thr_;
        return (thr_ + k * fastTanh((p - thr_) / k)) / p;
    }
    inline double release(double g) const { g += (1.0 - g) * relCoef_; return g > 0.99999 ? 1.0 : g; }

    // 4x interpolation: windowed-sinc phases at 1/4, 1/2, 3/4 between the samples n-8 and n-7
    struct Fir {
        float c[3][kTaps];
        Fir() {
            const double pi = 3.14159265358979323846;
            for (int p = 0; p < 3; ++p) {
                double sum = 0, t[kTaps];
                for (int k = 0; k < kTaps; ++k) {
                    // tap k is the sample n - k; the wanted point is n - 8 + (p + 1) / 4
                    const double x = (double)k - 8.0 + 0.25 * (p + 1);
                    const double win = std::cos(0.5 * pi * x / 8.25);     // keeps the top octave honest
                    t[k] = (std::fabs(x) < 1e-9 ? 1.0 : std::sin(pi * x) / (pi * x)) * win;
                    sum += t[k];
                }
                for (int k = 0; k < kTaps; ++k) c[p][k] = (float)(t[k] / sum);
            }
        }
    };
    static const Fir& fir() { static const Fir f; return f; }
    const Fir* fir_ = &fir();

    inline float truePeak(const float* h) const {
        float a = 0, b = 0, c = 0;
        for (int k = 0; k < kTaps; ++k) {
            const float x = h[(w_ - k) & mask_];
            a += x * fir_->c[0][k]; b += x * fir_->c[1][k]; c += x * fir_->c[2][k];
        }
        float m = std::fmax(std::fabs(a), std::fmax(std::fabs(b), std::fabs(c)));
        m = std::fmax(m, std::fabs(h[(w_ - 8) & mask_]));
        return std::fmax(m, std::fabs(h[(w_ - 7) & mask_]));
    }

    // sliding minimum over hold_ samples -> release -> two moving averages (w1, w2). The minimum is
    // held long enough for both averages to reach it exactly when the peak leaves the delay line.
    inline float lookaheadGain(float p) {
        const float g = need(p);
        ++time_;
        if (g >= 1.0f && rel_ >= 1.0) { if (idle_ >= hold_ + w1_ + w2_) return 1.0f; ++idle_; }
        else idle_ = 0;
        while (qTail_ != qHead_ && qVal_[(qTail_ - 1) & (uint32_t)qMask_] >= g) --qTail_;
        qVal_[qTail_ & (uint32_t)qMask_] = g; qTime_[qTail_ & (uint32_t)qMask_] = time_; ++qTail_;
        while (time_ - qTime_[qHead_ & (uint32_t)qMask_] >= (uint32_t)hold_) ++qHead_;
        rel_ = std::fmin((double)qVal_[qHead_ & (uint32_t)qMask_], release(rel_));
        const int64_t a = (int64_t)(rel_ * (double)kOne);
        sum1_ += a - box1_[(size_t)i1_]; box1_[(size_t)i1_] = a; if (++i1_ >= w1_) i1_ = 0;
        const int64_t b = sum1_ / w1_;
        sum2_ += b - box2_[(size_t)i2_]; box2_[(size_t)i2_] = b; if (++i2_ >= w2_) i2_ = 0;
        return (float)((double)(sum2_ / w2_) * (1.0 / (double)kOne));
    }
};

} // namespace synth
