#pragma once
// synth/util.h - small shared helpers for the synth library (header-only, allocation-free).
//
// Conventions for everything in common/synth (namespace synth):
//   * float processing, realtime safe: no allocation after prepare(), no locks, no exceptions.
//   * The plugin wraps process() in ScopedFlushDenormals (FTZ/DAZ). Long feedback paths
//     (reverb, delay, comb, ladder) additionally flush their own state, so they stay clean
//     even without it. synth::ScopedFtz below does the same thing for tests/tools.
//   * NaN never sticks: clampf(), flushDenorm() and fastTanh() turn a NaN into a finite value, and
//     every recursive state in the library passes through one of them, so one bad input sample
//     damages one output sample instead of killing the filter / reverb / oscillator for good.
//   * "dt" for oscillators = frequency / sampleRate (phase increment in cycles per sample).
#include <cmath>
#include <cstdint>
#if defined(__SSE__) || defined(_M_X64) || defined(__x86_64__)
#include <xmmintrin.h>
#define SYNTH_HAS_SSE 1
#endif

namespace synth {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kHalfPi = 1.57079632679489661923f;

// ------------------------------------------------------------------ basic math
// NaN -> lo
inline float clampf(float x, float lo, float hi) { return x > lo ? (x < hi ? x : hi) : lo; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float dbToGain(float db) { return std::pow(10.0f, db * 0.05f); }
inline float gainToDb(float g) { return 20.0f * std::log10(g > 1e-12f ? g : 1e-12f); }

// flush tiny values and NaN to zero (cheap guard for feedback state)
inline float flushDenorm(float x) { return (x >= 1e-15f || x <= -1e-15f) ? x : 0.0f; }

// MIDI note (fractional allowed) -> Hz. 69 = A4.
inline float midiToHz(float note, float a4 = 440.0f) { return a4 * std::exp2((note - 69.0f) * (1.0f / 12.0f)); }
inline float hzToMidi(float hz, float a4 = 440.0f) { return 69.0f + 12.0f * std::log2(hz / a4); }
inline float semiToRatio(float st) { return std::exp2(st * (1.0f / 12.0f)); }
inline float centsToRatio(float c) { return std::exp2(c * (1.0f / 1200.0f)); }

// Fast 2^x for per-sample pitch / cutoff modulation (rel err < 4e-6, i.e. < 0.01 cent).
inline float fastExp2(float x) {
    if (!(x >= -126.0f)) return 0.0f;        // also NaN
    if (x > 126.0f) x = 126.0f;
    const float fl = std::floor(x + 0.5f);   // fraction in [-0.5, 0.5): Taylor error < 3e-6
    const float f = x - fl;
    const float p = 1.0f + f * (0.6931471806f + f * (0.2402265070f + f * (0.0555041087f +
                    f * (0.0096181291f + f * 0.0013333558f))));
    union { float f; uint32_t i; } u{p};
    u.i += (uint32_t)(int32_t)fl << 23;     // unsigned: the exponent may be negative
    return u.f;
}
// fast midi->Hz for modulated pitch
inline float fastMidiToHz(float note) { return 440.0f * fastExp2((note - 69.0f) * (1.0f / 12.0f)); }

// Fast tanh: rational (Lambert continued fraction, 7th order), clamped.
// |err| < 2e-4 for |x| < 4.5, exactly +-1 beyond 4.97 (monotonic, odd). NaN -> 1 (finite on purpose).
inline float fastTanh(float x) {
    if (!(x <= 4.97f)) return 1.0f;
    if (x < -4.97f) return -1.0f;
    const float x2 = x * x;
    const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
    return num / den;
}

// tan(x) Pade [5/4], for bilinear prewarping. Rel err < 1e-5 up to x = 1.4 (fc = 0.445 fs).
inline float fastTan(float x) {
    const float x2 = x * x;
    return x * (945.0f + x2 * (-105.0f + x2)) / (945.0f + x2 * (-420.0f + x2 * 15.0f));
}

// sin(2*pi*p) for p in any range, parabolic approximation refined (|err| < 1e-3). Used for LFOs.
inline float fastSin2Pi(float p) {
    p -= std::floor(p);                    // 0..1
    // triangle -1..1 with the same zero crossings/peaks as sin(2 pi p)
    const float x = p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
    // x in [-1,1] -> sin(pi/2 * x): odd Taylor polynomial, |err| < 1.6e-4
    const float x2 = x * x;
    return x * (1.5707963f + x2 * (-0.6459640f + x2 * (0.0796926f + x2 * -0.0046817f)));
}

// ------------------------------------------------------------------ parameter mapping
// All macro knobs are normalized 0..1. These map them to musical ranges.
inline float mapLin(float n, float lo, float hi) { return lo + (hi - lo) * n; }
// exponential (log-taper) range, lo>0: 0 -> lo, 1 -> hi, 0.5 -> sqrt(lo*hi)
inline float mapExp(float n, float lo, float hi) { return lo * std::pow(hi / lo, n); }
inline float unmapExp(float v, float lo, float hi) { return std::log(v / lo) / std::log(hi / lo); }
// power-curve range (skew > 1 gives more resolution at the low end)
inline float mapPow(float n, float lo, float hi, float skew) { return lo + (hi - lo) * std::pow(n, skew); }
// relative macro: 0.5 = patch value, 0 -> value / range, 1 -> value * range (multiplicative)
inline float mapRelMul(float n, float value, float range) { return value * std::pow(range, 2.0f * n - 1.0f); }
// relative macro, additive: 0.5 = patch value, 0/1 -> value -+ span (then clamp to [lo,hi])
inline float mapRelAdd(float n, float value, float span, float lo, float hi) {
    return clampf(value + (2.0f * n - 1.0f) * span, lo, hi);
}
// bipolar -1..1 from 0..1
inline float bipolar(float n) { return 2.0f * n - 1.0f; }

// ------------------------------------------------------------------ smoothing
// One-pole parameter smoother (exponential, ~99% settled after 'timeSec * 4.6').
struct Smoother {
    float cur = 0, target = 0, coef = 1;
    void setTime(float timeSec, float fs) {
        coef = timeSec <= 0 ? 1.0f : 1.0f - std::exp(-1.0f / (timeSec * fs));
    }
    void setTarget(float t) { target = t; }
    void snap(float v) { cur = target = v; }
    void snap() { cur = target; }
    inline float next() { cur += (target - cur) * coef; return cur; }
    // advance n samples at once (for control-rate use)
    inline float next(int n) { cur += (target - cur) * (1.0f - std::pow(1.0f - coef, (float)n)); return cur; }
    // Also true when the next step would no longer change the float: a slow smoother stops up to
    // ~6e-8 / coef short of its target (1.4e-4 for 100 ms at 48 kHz), more than eps.
    bool settled(float eps = 1e-5f) const {
        const float d = target - cur;
        return std::fabs(d) < eps || cur + d * coef == cur;
    }
};

// Linear ramp to a target over a fixed number of samples (exact arrival, used for declicks).
struct LinearRamp {
    float cur = 0, target = 0, step = 0;
    int remaining = 0;
    void snap(float v) { cur = target = v; remaining = 0; step = 0; }
    void rampTo(float t, int samples) {
        target = t;
        if (samples <= 0) { cur = t; remaining = 0; step = 0; return; }
        remaining = samples;
        step = (t - cur) / (float)samples;
    }
    inline float next() {
        if (remaining > 0) { cur += step; if (--remaining == 0) cur = target; }
        return cur;
    }
    bool done() const { return remaining == 0; }
};

// ------------------------------------------------------------------ random
// xorshift32 PRNG: fast, deterministic per seed, good enough for audio noise / modulation.
struct Rng {
    uint32_t s = 0x9E3779B9u;
    explicit Rng(uint32_t seed = 0x9E3779B9u) { setSeed(seed); }
    void setSeed(uint32_t seed) { s = seed ? seed : 0x9E3779B9u; }
    inline uint32_t nextU32() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    inline float uniform() { return (float)(nextU32() >> 8) * (1.0f / 16777216.0f); }      // [0,1)
    inline float bipolar() { return (float)(int32_t)nextU32() * (1.0f / 2147483648.0f); }   // [-1,1)
};

// ------------------------------------------------------------------ denormals
// RAII FTZ+DAZ (same as PluginCore's ScopedFlushDenormals; for tests and standalone tools).
// x86: MXCSR FTZ + DAZ. AArch64: FPCR.FZ. Anything else: no-op (the state flushing above is enough).
struct ScopedFtz {
#if defined(SYNTH_HAS_SSE)
    unsigned int old;
    ScopedFtz() : old(_mm_getcsr()) { _mm_setcsr(old | 0x8040); }
    ~ScopedFtz() { _mm_setcsr(old); }
#elif defined(__aarch64__)
    uint64_t old;
    ScopedFtz() { __asm__ volatile("mrs %0, fpcr" : "=r"(old)); set(old | (uint64_t(1) << 24)); }
    ~ScopedFtz() { set(old); }
    static void set(uint64_t v) { __asm__ volatile("msr fpcr, %0" : : "r"(v)); }
#else
    ScopedFtz() {}
    ~ScopedFtz() {}
#endif
    ScopedFtz(const ScopedFtz&) = delete;
    ScopedFtz& operator=(const ScopedFtz&) = delete;
};

} // namespace synth
