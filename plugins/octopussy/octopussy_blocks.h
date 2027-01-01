#pragma once
// Two small blocks around the octave engine (v1.2): sample-rate conversion for sessions above 80 kHz, and GRIT.
#include <algorithm>
#include <cmath>
#include <vector>
#include "dsp/filters.h"
#include "synth/saturation.h"

namespace octo {

// Kaiser-windowed linear-phase low-pass: half samples on each side of the centre, -6 dB at fc (cycles per sample).
inline std::vector<float> designLowpass(int half, double fc, double gain) {
    auto i0 = [](double x) {
        double s = 1, t = 1;
        for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
        return s;
    };
    const double beta = 9.0; // stop band about -90 dB
    std::vector<double> h(2 * half + 1);
    double sum = 0;
    for (int n = -half; n <= half; ++n) {
        const double a = 2.0 * fc * n * dsp::kPi, sinc = n == 0 ? 1.0 : std::sin(a) / a;
        const double r = (double)n / (half + 1);
        h[n + half] = sinc * i0(beta * std::sqrt(1.0 - r * r));
        sum += h[n + half];
    }
    std::vector<float> f(h.size());
    for (size_t i = 0; i < h.size(); ++i) f[i] = (float)(h[i] * gain / sum);
    return f;
}

// Host rate -> engine rate (factor D). push() every sample, value() when an output sample is due; it is the
// filtered input half() samples ago.
class Decimator {
public:
    void prepare(int factor, int halfTaps) {
        half_ = halfTaps;
        h_ = designLowpass(half_, 0.5 / factor, 1.0);
        n_ = (int)h_.size();
        x_.assign(2 * n_, 0.f);
        pos_ = 0;
    }
    void reset() { std::fill(x_.begin(), x_.end(), 0.f); pos_ = 0; }
    void push(float v) {
        x_[pos_] = x_[pos_ + n_] = v; // written twice: the last n_ samples are always in one piece
        if (++pos_ == n_) pos_ = 0;
    }
    float value() const {
        const float* x = &x_[pos_];
        float s = 0.f;
        for (int i = 0; i < n_; ++i) s += x[i] * h_[i];
        return s;
    }
private:
    int half_ = 0, n_ = 0, pos_ = 0;
    std::vector<float> h_, x_;
};

// GRIT: distortion for the octave voice. The lows below about 150 Hz stay clean and in phase, so the sub stays
// tight; everything above gets the harmonics that make the octave audible on small speakers.
// It follows the level of the signal: a quiet and a hot DI get the same amount of dirt and keep their dynamics.
// The clean share is mixed in between the two halves of the oversampler: its filters turn the phase, and mixed with
// the untouched input the first 15 % of the knob were a comb filter that made the octave duller. The clean lows are
// delayed to match (0.1 ms), or the two would add up to a bump at the crossover.
class OctaveGrit {
public:
    void prepare(double fs) {
        fs_ = fs;
        att_ = (float)dsp::coefMs(2.0, fs);
        rel_ = (float)dsp::coefMs(150.0, fs);
        step_ = (float)(1.0 / (0.010 * fs));
        pre_ = (float)(1.0 - std::exp(-2.0 * dsp::kPi * 90.0 / fs));
        low_.lp(150.0, 0.6, fs);
        reset();
        setAmount(0.f);
    }
    void reset() {
        low_.reset();
        post_.reset();
        lp_ = env_ = blend_ = 0.f;
        std::fill(past_, past_ + 8, 0.f);
        n_ = 0;
        fresh_ = true;
        os4_.reset();
        os2_.reset();
    }
    // 0 = off (bit-exact bypass) .. 1
    void setAmount(float a) {
        on_ = a > 0.f;
        if (fresh_) blend_ = on_ ? 1.f : 0.f;       // nothing played yet: no fade
        drive_ = 2.f * std::pow(22.f, a);           // 6 .. 33 dB
        mix_ = 1.f - (1.f - a) * (1.f - a) * (1.f - a);
        makeup_ = kMakeup / std::pow(drive_, 0.14f);
        const double open = std::max(0.0, 1.0 - 4.0 * a); // little dirt needs little smoothing
        post_.lp(7500.0 - 3000.0 * a + 12000.0 * open * open, 0.7071, fs_);
    }
    double process(double in) {
        fresh_ = false;
        if (on_ ? blend_ < 1.f : blend_ > 0.f) blend_ = std::min(1.f, std::max(0.f, blend_ + (on_ ? step_ : -step_)));
        if (blend_ <= 0.f) return in;               // off, and faded out
        const float x = (float)in;
        lp_ += pre_ * (x - lp_);
        const float u = x - 0.45f * lp_;            // less bass into the clipper: chords stay readable
        const float a = std::fabs(u);
        env_ += (a - env_) * (a > env_ ? att_ : rel_);
        const float level = env_ + 1e-6f;
        const float y = fs_ < 80000.0 ? shape<4>(os4_, u, level) : shape<2>(os2_, u, level);
        past_[n_ & 7] = x;
        const double clean = past_[(n_ - (fs_ < 80000.0 ? 5 : 4)) & 7]; // the delay of oversampler and post_ at low frequencies
        ++n_;
        const double diff = post_.tick(y + (1.f - mix_) * 0.45f * lp_) - clean;
        const double b = blend_ * blend_ * (3.f - 2.f * blend_);
        return in + b * (clean + diff - low_.tick(diff) - in);
    }
private:
    static constexpr float kMakeup = 0.98f;
    template <int F> float shape(synth::Oversampler<F>& os, float v, float level) const {
        float b[F];
        os.upsample(v, b);
        const float g = drive_ / level, dirt = mix_ * makeup_ * level, clean = 1.f - mix_;
        for (int i = 0; i < F; ++i) // slightly asymmetric: even harmonics
            b[i] = clean * b[i] + dirt * (synth::fastTanh(b[i] * g + 0.25f) - 0.244919f);
        return os.downsample(b);
    }
    double fs_ = 48000.0;
    bool on_ = false, fresh_ = true;
    float blend_ = 0.f, step_ = 0.f;                // fades the whole effect in and out over 10 ms
    float drive_ = 1.f, mix_ = 0.f, makeup_ = 1.f, att_ = 0.f, rel_ = 0.f, pre_ = 0.f, lp_ = 0.f, env_ = 0.f;
    float past_[8] = {};                            // the last input samples
    unsigned n_ = 0;
    dsp::SVF low_, post_;
    synth::Oversampler<4> os4_;
    synth::Oversampler<2> os2_;
};

} // namespace octo
