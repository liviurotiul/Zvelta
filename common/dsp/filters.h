#pragma once
// Shared DSP building blocks (header-only, allocation-free).
#include <cmath>

namespace dsp {

constexpr double kPi = 3.14159265358979323846;

// Cytomic TPT state-variable filter: stable under modulation, good at low frequencies.
struct SVF {
    double a1 = 0, a2 = 0, a3 = 0, m0 = 0, m1 = 0, m2 = 0;
    double ic1 = 0, ic2 = 0;

    static double prewarp(double fc, double fs) {
        if (fc > fs * 0.45) fc = fs * 0.45;
        if (!(fc > 1e-3)) fc = 1e-3;          // zero, negative or NaN would freeze or blow up the filter
        return std::tan(kPi * fc / fs);
    }
    void core(double g, double k) {
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    static double damping(double q) { return 1.0 / (q > 1e-3 ? q : 1e-3); }
    void lp(double fc, double q, double fs) { core(prewarp(fc, fs), damping(q)); m0 = 0; m1 = 0; m2 = 1; }
    void hp(double fc, double q, double fs) { double k = damping(q); core(prewarp(fc, fs), k); m0 = 1; m1 = -k; m2 = -1; }
    void bp(double fc, double q, double fs) { double k = damping(q); core(prewarp(fc, fs), k); m0 = 0; m1 = k; m2 = 0; }
    void bell(double fc, double q, double db, double fs) {
        double A = std::pow(10.0, db / 40.0);
        double k = damping(q * A);
        core(prewarp(fc, fs), k);
        m0 = 1; m1 = k * (A * A - 1.0); m2 = 0;
    }
    void reset() { ic1 = ic2 = 0; }
    inline double tick(double v0) {
        double v3 = v0 - ic2;
        double v1 = a1 * ic1 + a2 * v3;
        double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        return m0 * v0 + m1 * v1 + m2 * v2;
    }
};

// Smooth cubic saturator: linear near 0, reaches exactly +-1 at |x| = 1.5 with zero slope.
inline double softclip(double x) {
    if (x >= 1.5) return 1.0;
    if (x <= -1.5) return -1.0;
    return x - (4.0 / 27.0) * x * x * x;
}

// One-pole parameter smoother.
struct Smoothed {
    double cur = 0, target = 0;
    inline double next(double c) { cur += (target - cur) * c; return cur; }
    void snap() { cur = target; }
};

inline double dbToLin(double db) { return std::pow(10.0, db / 20.0); }
inline double coefMs(double ms, double fs) { return 1.0 - std::exp(-1.0 / (ms * 0.001 * fs)); }

} // namespace dsp
