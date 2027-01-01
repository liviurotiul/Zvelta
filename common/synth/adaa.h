#pragma once
// synth/adaa.h - waveshapers with first-order antiderivative antialiasing (Parker et al. 2016):
// instead of f(x) they output the average of f over the straight line between two samples,
// (F(x) - F(x1)) / (x - x1). That removes 15-30 dB of alias energy at the base rate for the price of
// one antiderivative per sample.
//
//  Shapes (f and its antiderivative F, unity slope at 0, polarity preserved):
//    ShapeTanh      exact tanh (exp + log per sample)
//    ShapeTanhR     rational tanh, x (27 + x^2) / (27 + 9 x^2), +-1 from |x| = 3 (one log, ~40 % cheaper)
//    ShapeHardClip  clamp to +-1
//    ShapeFold      triangle wavefolder, period 4 (x for |x| <= 1)
//    ShapeSineFold  sin(pi/2 x) * 2/pi: soft folder
//    ShapeTube      tanh around a bias point: even harmonics (setBias 0..0.9)
//  AdaaShaper<Shape> : base-rate shaper. Averaging two samples also costs treble (-2 dB at 10 kHz,
//                  -12 dB at 20 kHz at 48 kHz) and half a sample of delay; fine for a dirt lane.
//  AdaaDrive<Shape, F> : ADAA inside F = 2 (default) or 4 times oversampling, plus a filter that restores
//                  the treble. Flat within 0.1 dB up to 20 kHz.
//  AdaaTube      : AdaaDrive<ShapeTube> with a DC blocker behind it.
//
// Total alias energy of a 5 kHz sine at 48 kHz, 20 Hz..20 kHz, relative to the fundamental:
//                      plain    AdaaShaper  AdaaDrive 2x  Oversampler<4> plain  AdaaDrive 4x
//    hard clip x4      -21 dB     -33          -54            -51                  -74
//    fold x3           -12        -23          -44            -38                  -62
//    tanh x6           -19        -31          -62            -83                  -99
// So: shapes with corners (clip, fold) gain most from ADAA; for a smooth tanh a plain Oversampler<4>
// with fastTanh is better and cheaper than AdaaDrive 2x.
//
//    AdaaDrive<ShapeFold> d;                   // construct outside process(): it designs its filters
//    y = d.process(x * gain) * level;
#include <cmath>
#include "synth/util.h"
#include "synth/saturation.h"
#include "synth/output_stage.h"

namespace synth {

struct ShapeTanh {
    double f(double x) const { return std::tanh(x); }
    double F(double x) const { const double a = std::fabs(x); return a + std::log(1.0 + std::exp(-2.0 * a)); }   // ln(2 cosh x)
};
struct ShapeTanhR {
    double f(double x) const { return x > 3.0 ? 1.0 : (x < -3.0 ? -1.0 : x * (27.0 + x * x) / (27.0 + 9.0 * x * x)); }
    double F(double x) const {
        const double a = std::fabs(x);
        if (a > 3.0) return 3.8132088663840005 + (a - 3.0);   // F(3) = (4.5 + 12 ln 12) / 9
        return (0.5 * a * a + 12.0 * std::log(a * a + 3.0)) * (1.0 / 9.0);
    }
};
struct ShapeHardClip {
    double f(double x) const { return x > 1.0 ? 1.0 : (x < -1.0 ? -1.0 : x); }
    double F(double x) const { const double a = std::fabs(x); return a <= 1.0 ? 0.5 * x * x : a - 0.5; }
};
struct ShapeFold {
    static double wrap(double x) { const double u = (x + 1.0) * 0.25; return 4.0 * (u - std::floor(u)); }   // 0..4
    double f(double x) const { return 1.0 - std::fabs(wrap(x) - 2.0); }
    double F(double x) const { const double w = wrap(x); return w < 2.0 ? 0.5 * w * w - w : 3.0 * w - 0.5 * w * w - 4.0; }
};
struct ShapeSineFold {
    static constexpr double kA = 1.57079632679489661923;
    double f(double x) const { return std::sin(kA * x) / kA; }
    double F(double x) const { return -std::cos(kA * x) / (kA * kA); }
};
struct ShapeTube {
    void setBias(float b) {
        b_ = (double)clampf(b, 0.0f, 0.9f);
        t_ = std::tanh(b_);
        n_ = 1.0 / (1.0 - t_ * t_);          // unity slope at 0
    }
    double f(double x) const { return (std::tanh(x + b_) - t_) * n_; }
    double F(double x) const { const double a = std::fabs(x + b_); return (a + std::log(1.0 + std::exp(-2.0 * a)) - t_ * x) * n_; }
private:
    double b_ = 0, t_ = 0, n_ = 1;
};

template <class Shape> class AdaaShaper {
public:
    Shape shape;
    void reset() { primed_ = false; }
    // call after changing the shape's parameters while running (re-anchors the history)
    void shapeChanged() { if (primed_) F1_ = shape.F(x1_); }
    inline float process(float in) {
        const double x = (double)clampf(in, -1e6f, 1e6f), F = shape.F(x);
        if (!primed_) { primed_ = true; x1_ = x; F1_ = F; return (float)shape.f(x); }
        const double d = x - x1_;
        const double y = (d > 1e-5 || d < -1e-5) ? (F - F1_) / d : shape.f(0.5 * (x + x1_));
        x1_ = x; F1_ = F;
        return (float)y;
    }
private:
    double x1_ = 0, F1_ = 0;
    bool primed_ = false;
};

template <class Shape, int F = 2> class AdaaDrive {
public:
    AdaaShaper<Shape> adaa;                   // adaa.shape holds the parameters
    void reset() { os_.reset(); adaa.reset(); eq_ = 0; }
    inline float process(float x) {
        float b[F];
        os_.upsample(flushDenorm(x), b);
        for (int i = 0; i < F; ++i) b[i] = restore(adaa.process(b[i]));
        return os_.downsample(b);
    }
private:
    Oversampler<F> os_;
    float eq_ = 0;
    // 1.7 / (1 + 0.7 z^-1): inverse of the two-sample average up to 20 kHz (2x or 4x of 44.1 / 48 kHz)
    inline float restore(float x) { eq_ = flushDenorm(1.7f * x - 0.7f * eq_); return eq_; }
};

class AdaaTube {
public:
    void prepare(float fs, float dcHz = 8.0f) { dc_.prepare(fs, dcHz); reset(); }
    void reset() { d_.reset(); dc_.reset(); }
    void setBias(float b) { if (b != bias_) { bias_ = b; d_.adaa.shape.setBias(b); d_.adaa.shapeChanged(); } }
    inline float process(float x) { return dc_.process(d_.process(x)); }
private:
    AdaaDrive<ShapeTube> d_;
    DcFilter dc_;
    float bias_ = 0;
};

} // namespace synth
