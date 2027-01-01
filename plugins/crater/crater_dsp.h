#pragma once
// CRATER offline DSP toolkit: everything a sound recipe is built from. Render threads only (it allocates).
//
// Formulas and random sequences must stay as they are: the sounds were tuned on them. Built for speed: float buffers from a block pool, vector math,
// biquad cascades that run in one pass, control-rate envelopes, partitioned convolution with cached IR spectra.
// Recipes always render at 48 kHz (FS); the playback engine converts to the host rate.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "synth/saturation.h"

namespace crater {

constexpr double kPi = 3.14159265358979323846;
constexpr double FS = 48000.0;

// ================================================================== buffers
// Large buffers come from a small process-wide block pool: a fresh 2 MB allocation costs hundreds of page faults,
// and a bomb uses dozens of them.
void* blockAlloc(size_t bytes);
void blockFree(void* p, size_t bytes);
void blockTrim();              // give the pooled memory back (called when the render pool goes idle)

class Buf {
public:
    Buf() = default;
    explicit Buf(size_t n, float v = 0.f) { alloc(n); fillFrom(0, v); }
    Buf(const Buf& o) { alloc(o.n_); if (n_) std::memcpy(p_, o.p_, n_ * sizeof(float)); }
    Buf(Buf&& o) noexcept : p_(o.p_), n_(o.n_), cap_(o.cap_) { o.p_ = nullptr; o.n_ = o.cap_ = 0; }
    Buf& operator=(const Buf& o) {
        if (this == &o) return *this;
        if (o.n_ > cap_) { release(); alloc(o.n_); }
        n_ = o.n_;
        if (n_) std::memcpy(p_, o.p_, n_ * sizeof(float));
        return *this;
    }
    Buf& operator=(Buf&& o) noexcept { std::swap(p_, o.p_); std::swap(n_, o.n_); std::swap(cap_, o.cap_); return *this; }
    ~Buf() { release(); }
    static Buf raw(size_t n) { Buf b; b.alloc(n); return b; }     // uninitialised
    void resize(size_t n) {                                       // new samples are 0
        const size_t old = n_;
        if (n > cap_) { Buf b; b.alloc(n); if (n_) std::memcpy(b.p_, p_, n_ * sizeof(float)); std::swap(p_, b.p_); std::swap(cap_, b.cap_); std::swap(n_, b.n_); }
        n_ = n;
        if (n > old) fillFrom(old, 0.f);
    }
    size_t size() const { return n_; }
    bool empty() const { return n_ == 0; }
    float* data() { return p_; }
    const float* data() const { return p_; }
    float& operator[](size_t i) { return p_[i]; }
    float operator[](size_t i) const { return p_[i]; }
    float* begin() { return p_; }
    float* end() { return p_ + n_; }
    const float* begin() const { return p_; }
    const float* end() const { return p_ + n_; }
private:
    float* p_ = nullptr;
    size_t n_ = 0, cap_ = 0;
    void alloc(size_t n) { n_ = n; cap_ = n; p_ = n ? (float*)blockAlloc(n * sizeof(float)) : nullptr; }
    void release() { if (p_) blockFree(p_, cap_ * sizeof(float)); p_ = nullptr; n_ = cap_ = 0; }
    void fillFrom(size_t a, float v) { if (v == 0.f) { if (n_ > a) std::memset(p_ + a, 0, (n_ - a) * sizeof(float)); } else for (size_t i = a; i < n_; ++i) p_[i] = v; }
};
struct St {
    Buf L, R;
    St() = default;
    explicit St(size_t n) : L(n), R(n) {}
    size_t size() const { return L.size(); }
    void resize(size_t n) { L.resize(n); R.resize(n); }
};

// ================================================================== scalars
inline size_t secs(double s) { return (size_t)std::max(0.0, std::round(s * FS)); }
inline double dbg(double db) { return std::exp(db * 0.11512925464970229); }                 // dB -> gain
inline double todb(double g) { return 20.0 * std::log10(std::max(g, 1e-30)); }              // gain -> dB
inline double midiHz(double m) { return 440.0 * std::pow(2.0, (m - 69.0) / 12.0); }
inline double clamp01(double x) { return std::min(1.0, std::max(0.0, x)); }
inline double smooth01(double x) { x = clamp01(x); return x * x * (3 - 2 * x); }
inline double rcos01(double x) { x = clamp01(x); return 0.5 - 0.5 * std::cos(kPi * x); }     // raised cosine 0 -> 1
// macro 0..1 -> a (0) .. mid (0.5) .. b (1), geometric on each half
inline double geo3(double v, double a, double mid, double b) { return v <= 0.5 ? a * std::pow(mid / a, v * 2) : mid * std::pow(b / mid, (v - 0.5) * 2); }

// ================================================================== fast float math
// Branch-free and inlined, so plain loops over them vectorise. Errors are around 1e-7 (-140 dB).
inline int32_t f2i(float x) { int32_t i; std::memcpy(&i, &x, 4); return i; }
inline float i2f(int32_t i) { float x; std::memcpy(&x, &i, 4); return x; }
inline float fexp2(float x) {
    x = x < -125.f ? -125.f : x; x = x > 126.f ? 126.f : x;
    const float t = x + 12582912.f, f = x - (t - 12582912.f);
    const float p = 1.f + f * (0.69314718f + f * (0.24022651f + f * (0.055504109f + f * (0.0096181291f + f * (0.0013333558f + f * 0.00015403530f)))));
    return i2f(f2i(p) + (int32_t)((uint32_t)(f2i(t) - 0x4B400000) << 23));
}
inline float fexp(float x) { return fexp2(x * 1.44269504f); }
inline float fdbg(float db) { return fexp2(db * 0.16609640f); }
inline float flog2(float x) {                                    // x > 0, normal
    const int32_t i = f2i(x), e = (i - 0x3F3504F3) >> 23;         // mantissa in [sqrt(1/2), sqrt(2))
    const float m = i2f(i - (int32_t)((uint32_t)e << 23)), z = (m - 1.f) / (m + 1.f), z2 = z * z;
    return (float)e + z * (2.88539008f + z2 * (0.96179669f + z2 * (0.57707802f + z2 * (0.41219859f + z2 * 0.34f))));
}
inline float ftanh(float x) {
    x = x < -9.f ? -9.f : x; x = x > 9.f ? 9.f : x;
    const float e = fexp2(x * 2.88539008f);
    return (e - 1.f) / (e + 1.f);
}
inline float fsin2pi(float p) {                                  // sin(2 pi p), any p (|p| < 4e6)
    float r = p - ((p + 12582912.f) - 12582912.f);                // [-0.5, 0.5]
    const float a = r < 0 ? -r : r, b = 0.5f - a, q = a < b ? a : b;   // fold to [0, 0.25]
    const float s = r < 0 ? -1.f : 1.f, z = q * q;
    return s * q * (6.28318531f + z * (-41.3417022f + z * (81.6052493f + z * (-76.7058597f + z * (42.0586939f + z * -15.0946426f)))));
}
inline float fcos2pi(float p) { return fsin2pi(p + 0.25f); }

// ================================================================== random numbers (xorshift64*)
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed = 0x9E3779B97F4A7C15ull) : s(seed ? seed : 1) {}
    uint64_t next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 2685821657736338717ull; }
    double uni() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
    double bip() { return uni() * 2.0 - 1.0; }
    double gauss() { const double u1 = std::max(uni(), 1e-300), u2 = uni(); return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2); }
};
// n values of the sequence r.gauss(), r.gauss(), ... at about 2 ns each
void fillGauss(Rng& r, float* out, size_t n);
inline Buf gaussBuf(Rng& r, size_t n) { Buf b = Buf::raw(n); fillGauss(r, b.data(), n); return b; }

// ================================================================== basic operations
double peakAbs(const Buf& b);
inline double peakAbs(const St& s) { return std::max(peakAbs(s.L), peakAbs(s.R)); }
double energy(const float* x, size_t n);
double rms(const Buf& b, size_t a = 0, size_t e = (size_t)-1);
void scale(Buf& b, double g);
inline void scale(St& s, double g) { scale(s.L, g); scale(s.R, g); }
inline void normalize(Buf& b, double peak = 1.0) { scale(b, peak / std::max(1e-12, peakAbs(b))); }
inline void normalize(St& s, double peak = 1.0) { scale(s, peak / std::max(1e-12, peakAbs(s))); }
void addTo(Buf& dst, const Buf& src, double g = 1.0, size_t off = 0);       // grows dst if needed
inline void addTo(St& dst, const St& src, double g = 1.0, size_t off = 0) { addTo(dst.L, src.L, g, off); addTo(dst.R, src.R, g, off); }
inline void addTo(St& dst, const Buf& src, double g = 1.0, size_t off = 0) { addTo(dst.L, src, g, off); addTo(dst.R, src, g, off); }   // mono layer
Buf mid(const St& s);
inline St dual(const Buf& m) { St s; s.L = m; s.R = m; return s; }
Buf delayed(const Buf& x, double sec);
St sliceFrom(const St& x, size_t a);
inline void reverseBuf(Buf& x) { std::reverse(x.begin(), x.end()); }

// ------------------------------------------------------------------ envelopes
// envMul evaluates f(t seconds) every kCtl samples and draws a line in between: right for anything slower than about
// 2 ms. envMulX evaluates every sample: for clicks, fast attacks and short fades (it takes an end time to stop early).
constexpr size_t kCtl = 16;
void rampMul(float* x, size_t n, float g0, float g1);
template <class F> inline void envMul(Buf& x, F f) {
    double g0 = f(0.0);
    for (size_t i = 0; i < x.size(); i += kCtl) { const double g1 = f((double)(i + kCtl) / FS); rampMul(x.data() + i, std::min(kCtl, x.size() - i), (float)g0, (float)(g0 + (g1 - g0) * (double)std::min(kCtl, x.size() - i) / kCtl)); g0 = g1; }
}
template <class F> inline void envMul(St& x, F f) {
    double g0 = f(0.0);
    for (size_t i = 0; i < x.size(); i += kCtl) {
        const size_t n = std::min(kCtl, x.size() - i);
        const double g1 = f((double)(i + kCtl) / FS), ge = g0 + (g1 - g0) * (double)n / kCtl;
        rampMul(x.L.data() + i, n, (float)g0, (float)ge); rampMul(x.R.data() + i, n, (float)g0, (float)ge); g0 = g1;
    }
}
template <class F> inline void envMulX(Buf& x, F f, double endSec = 1e9) { const size_t n = std::min(x.size(), endSec > 1e6 ? x.size() : secs(endSec)); for (size_t i = 0; i < n; ++i) x[i] = (float)(x[i] * f((double)i / FS)); }
template <class F> inline void envMulX(St& x, F f, double endSec = 1e9) { const size_t n = std::min(x.size(), endSec > 1e6 ? x.size() : secs(endSec)); for (size_t i = 0; i < n; ++i) { const double g = f((double)i / FS); x.L[i] = (float)(x.L[i] * g); x.R[i] = (float)(x.R[i] * g); } }
void fadeIn(St& x, double sec);                     // raised cosine
void fadeOutAt(St& x, size_t end, double sec);      // raised cosine that reaches 0 on sample end - 1

// Control-rate curve: v[j] is the value at sample j * hop; apply() draws lines.
struct Curve {
    size_t hop = 32;
    std::vector<float> v;
    Curve(size_t n, size_t h, float x = 1.f) : hop(h), v(n / h + 2, x) {}
    void apply(Buf& x) const;
    void apply(St& x) const { apply(x.L); apply(x.R); }
};
// Running-RMS curve of a signal (or of L+R power / 2): window +-half seconds, one value per hop.
Curve rmsCurve(const St& x, size_t n, double half, size_t hop = 32);
void onePole(Curve& c, double tau, bool backward = false);   // smooths v with time constant tau (s)

// ================================================================== filters
struct Biquad {                                     // RBJ designs at 48 kHz
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    static Biquad make(double b0, double b1, double b2, double a0, double a1, double a2) { Biquad q; q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0; q.a1 = a1 / a0; q.a2 = a2 / a0; return q; }
    static double w(double f) { return 2.0 * kPi * std::min(f, FS * 0.49) / FS; }
    static Biquad lp(double f, double Q = 0.7071);
    static Biquad hp(double f, double Q = 0.7071);
    static Biquad bp(double f, double Q);           // 0 dB peak
    static Biquad peak(double f, double Q, double db);
    static Biquad lowShelf(double f, double db, double Q = 0.7071);
    static Biquad highShelf(double f, double db, double Q = 0.7071);
};
// Runs all given filters in ONE pass. Four filters in one call cost little more than one, so collect them:
//   filt(x, {Biquad::hp(40), Biquad::peak(300, 2, -2)});
void filt(Buf& x, const Biquad* q, int n);
void filt(St& x, const Biquad* q, int n);
inline void filt(Buf& x, const Biquad& q) { filt(x, &q, 1); }
inline void filt(St& x, const Biquad& q) { filt(x, &q, 1); }
inline void filt(Buf& x, std::initializer_list<Biquad> q) { filt(x, q.begin(), (int)q.size()); }
inline void filt(St& x, std::initializer_list<Biquad> q) { filt(x, q.begin(), (int)q.size()); }
inline void filt(Buf& x, const std::vector<Biquad>& q) { filt(x, q.data(), (int)q.size()); }
inline void filt(St& x, const std::vector<Biquad>& q) { filt(x, q.data(), (int)q.size()); }
// Butterworth cascades, order 2, 4 or 8; qMul raises the last stage's Q (resonance)
std::vector<Biquad> lpStages(double f, int order, double qMul = 1.0);
std::vector<Biquad> hpStages(double f, int order);
template <class X> inline void lpN(X& x, double f, int order, double qMul = 1.0) { filt(x, lpStages(f, order, qMul)); }
template <class X> inline void hpN(X& x, double f, int order) { filt(x, hpStages(f, order)); }
void hpZero(Buf& x, double f, int order);           // zero phase (forward + backward)
void filtBack(Buf& x, const Biquad* q, int n);      // same as filt, running from the end to the start
// Linkwitz-Riley 4 split: lo + hi is an allpass of x
void lr4Split(const Buf& x, double f, Buf& lo, Buf& hi);
void lr4Split(const St& x, double f, St& lo, St& hi);
void monoBelow(St& s, double f = 250.0);            // removes the side signal below f (zero phase)

// Zavalishin SVF whose cutoff follows fcAt(t seconds), updated every 16 samples. stages: 1 = 12, 2 = 24 dB/oct.
enum SvfMode { SV_LP, SV_BP, SV_HP };               // SV_BP has unity gain at the centre
struct SvfCoef { double a1, a2, a3, k; };
inline SvfCoef svfCoef(double fc, double Q) {
    const double g = std::tan(kPi * std::min(std::max(fc, 5.0), FS * 0.45) / FS), k = 1.0 / Q, a1 = 1.0 / (1.0 + g * (g + k));
    return {a1, g * a1, g * g * a1, k};
}
struct SvfState { double ic[4][4] = {}; };          // [stage][ic1 L, ic1 R, ic2 L, ic2 R]
void svfRun(float* l, float* r, size_t n, const SvfCoef& c, SvfMode m, SvfState& s, int stages);   // r may be null
template <class F> inline void tvFilter(Buf& x, SvfMode m, F fcAt, double Q, int stages = 1) {
    SvfState s;
    for (size_t i = 0; i < x.size(); i += 16) svfRun(x.data() + i, nullptr, std::min<size_t>(16, x.size() - i), svfCoef(fcAt((double)i / FS), Q), m, s, stages);
}
template <class F> inline void tvFilter(St& x, SvfMode m, F fcAt, double Q, int stages = 1) {
    SvfState s;
    for (size_t i = 0; i < x.size(); i += 16) svfRun(x.L.data() + i, x.R.data() + i, std::min<size_t>(16, x.size() - i), svfCoef(fcAt((double)i / FS), Q), m, s, stages);
}

// ================================================================== static nonlinearities
// y = tanh(g x / ref) * ref / tanh(g): peak-preserving for a peak of `ref`. No oversampling: use it on bands below
// about 3 kHz or for drives of a few dB. For hard drive on full-band sources use shape4x.
void tanhDrive(Buf& x, double driveDb, double ref);
inline void tanhDrive(St& x, double driveDb, double ref) { tanhDrive(x.L, driveDb, ref); tanhDrive(x.R, driveDb, ref); }
inline void softClip(St& s, double driveDb) { tanhDrive(s, driveDb, std::max(peakAbs(s), 1e-12)); }
// 4x oversampled shaper with linear-phase filters and NO latency. f: float -> float, best written with ftanh & co. so it
// vectorises. [a, e) limits it to the part of the sound that is loud enough to need it (it joins seamlessly).
Buf up4(const Buf& x, size_t a, size_t e);          // 4 * (e - a + 64) samples, starting 32 samples before a
void down4(const Buf& u, Buf& x, size_t a, size_t e);
template <class F> inline void shape4x(Buf& x, F f, size_t a = 0, size_t e = (size_t)-1) {
    e = std::min(e, x.size());
    if (e <= a) return;
    Buf u = up4(x, a, e);
    float* p = u.data();
    for (size_t i = 0, n = u.size(); i < n; ++i) p[i] = f(p[i]);
    down4(u, x, a, e);
}
template <class F> inline void shape4x(St& x, F f, size_t a = 0, size_t e = (size_t)-1) { shape4x(x.L, f, a, e); shape4x(x.R, f, a, e); }
// A shaper with a few samples of delay (synth::Oversampler). Only for the frozen TECHNO sounds.
template <class F> inline void shape4xFrozen(Buf& x, F f) {
    synth::Oversampler<4> os;
    float up[4];
    for (size_t i = 0; i < x.size(); ++i) {
        os.upsample(x[i], up);
        for (int k = 0; k < 4; ++k) up[k] = (float)f((double)up[k]);
        x[i] = os.downsample(up);
    }
}
inline double asymTanh(double x, double bias) { return (std::tanh(x + bias) - std::tanh(bias)) / (1.0 - std::tanh(bias)); }

// ================================================================== FFT and convolution
// Complex FFT on split arrays, any power of two from 8. inverse is unscaled. work arrays: n floats each.
struct FftPlan;
const FftPlan& fftPlan(size_t n);
void fft(const FftPlan& p, float* re, float* im, float* wre, float* wim);
inline void ifft(const FftPlan& p, float* re, float* im, float* wre, float* wim) { fft(p, im, re, wim, wre); }

// A stereo impulse response as partitioned spectra, ready to convolve.
struct Ir {
    static constexpr size_t kBlock = 16384;         // partition; FFT size 2 * kBlock
    size_t len = 0;                                 // samples
    size_t parts = 0;
    Buf spec;                                       // parts * [LRe LIm RRe RIm] * (kBlock + 1)
    double peak = 0;
    size_t bytes() const { return spec.size() * sizeof(float); }
};
Ir makeIrSpectra(const St& h);

struct Cancel {                                     // thrown out of the heavy blocks when a render is not wanted any more
    const std::atomic<bool>* flag = nullptr;
    void check() const;
};
struct Cancelled {};

// Mono input into a stereo IR. maxOut limits the output length (0 = everything): ask only for what is audible.
St convolve(const Buf& x, const Ir& h, size_t maxOut = 0, const Cancel* cancel = nullptr);
St convolve(const Buf& x, const St& h, size_t maxOut = 0, const Cancel* cancel = nullptr);   // uncached

// ------------------------------------------------------------------ generated reverb IR (frequency-dependent decay)
struct IrSpec {
    double rt100 = 3.0, rt1k = 2.5, rt8k = 0.8;     // RT60 (s) at 100 Hz / 1 kHz / 8 kHz, log-f interpolated
    double lpHz = 8000, hpHz = 40;                  // static tone, 12 dB/oct
    double coherence = 0.4;                         // L/R correlation
    double attackMs = 4;                            // onset build-up
    double modDb = 3.0, modHz = 0.6;                // slow per-band level motion
    double lenSec = 0;                              // 0 = to about -96 dB. A shorter IR has the same start: cut what nobody hears
    uint64_t seed = 1;
    // after generation
    bool regular = false;                           // every band decays on one smooth exponential (bombs, Trailer Hit)
    int er = 0; double erT0 = 0.004, erT1 = 0.065, erDb = -9; uint64_t erSeed = 1;   // sparse early reflections
};
St makeIR(const IrSpec& s, const Cancel* cancel = nullptr);          // the samples themselves
void regularizeIR(St& ir);
// Cached spectra (process-wide, bounded, dropped when idle). This is what recipes use.
std::shared_ptr<const Ir> irFor(const IrSpec& s, const Cancel* cancel = nullptr);
void irCacheTrim(size_t maxBytes);

// ================================================================== resampling
// Windowed sinc, 64 taps. ratio = out rate / in rate; maxOut limits the output (0 = all).
Buf resample(const Buf& x, double ratio, size_t maxOut = 0);
inline St resample(const St& x, double ratio, size_t maxOut = 0) { St y; y.L = resample(x.L, ratio, maxOut); y.R = resample(x.R, ratio, maxOut); return y; }
inline St varispeed(const St& s, double semis) { return resample(s, std::pow(2.0, -semis / 12.0)); }

// ================================================================== measuring
double truePeak(const St& s);                       // linear, 4x interpolated
double maxShortTerm(const St& s);                   // BS.1770 K-weighted, 3 s windows (shorter files count as padded)
double kLevel(const St& s, size_t a, size_t b);     // K-weighted level of samples [a, b)
void kWeight(St& s);                                // K-weighting in place
void trimTail(St& s, double floorDb = -84.0, double fadeMs = 30.0);
// Strongest n spectral peaks (Hz) of the first `win` seconds inside [lo, hi], at least 1/4 octave apart
std::vector<double> tonalPeaks(const Buf& x, double lo, double hi, int n, double win = 0.15);
// Narrow resonances of a tail between a and b seconds (>= 3 dB over their 1/3-octave median, 1/6 octave apart)
std::vector<double> tailResonances(const St& x, double a, double b, double lo, double hi, int n);
// Semitone shift inside [lo, hi] that puts pitch f on the KEY root or fifth, nearest to `prefer`
double shiftToKey(double f, int key, double lo, double hi, double prefer);

// ================================================================== layers
// Sine with a two-stage pitch envelope (semitones above f0), hold, then exponential decay (-40 dB at dec40)
Buf body(double f0, double st1, double tau1, double st2, double tau2, double hold, double dec40, double len, double fadeInMs = 0.0);
// Sub glide fStart -> fEnd (time constant tau), attack, -60 dB at dec60, HP 25 Hz
Buf subLayer(double fStart, double fEnd, double tau, double attackS, double dec60, double len);
Buf crack(Rng& r, double ms, double hpHz, double lpHz);       // click + band-passed noise, peak 1
struct Mode { double f, amp, t60, bloom = 0.0, pan = 0.0, fR = 0.0; };   // fR > 0: the right channel rings at fR
St modal(const std::vector<Mode>& modes, double len, double attackMs = 0.3);   // bank of decaying sines, 4 modes at once
struct Pink {                                                 // Kellett pink noise from white
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    inline double next(double w) {
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        const double p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362;
        b6 = w * 0.115926;
        return p * 0.11;
    }
};
struct Drift {                                                // slow random drift in [-1, 1]
    double f1, f2, p1, p2;
    Drift(Rng& r, double lo, double hi) { f1 = lo + (hi - lo) * r.uni(); f2 = lo + (hi - lo) * r.uni(); p1 = r.uni() * 2 * kPi; p2 = r.uni() * 2 * kPi; }
    double at(double t) const { return 0.5 * (std::sin(2 * kPi * f1 * t + p1) + std::sin(2 * kPi * f2 * t + p2)); }
};
// Slow random level drift in 4 bands (LR4 at 300 / 800 / 2000 Hz), depthDb RMS, L and R separate; fades in 0.12 -> 0.5 s.
// The drift is drawn and normalised over `nominal` samples: when a tail is cut short for speed, pass its full length
// (irSamples helps) and the shorter one drifts in exactly the same way.
void tailDrift(St& x, double depthDb, double fcHz, uint64_t seed, size_t nominal = 0);
inline size_t irSamples(double lenSec) { return secs(lenSec) + 1280; }   // length of makeIR() for this lenSec

} // namespace crater
