#pragma once
// SCALPEL engine: tuning-aware tightening boost (goes before the amp sim). Zero latency.
// Signal flow per channel:
//   in -> HP2 @0.6 .. 4 f0 (LOW CUT) -> [4x: clean u + Gp * trim * clip(gD * HP1(u, fc))] * N2k * B / (1+Gp) -> DC block
//      -> MID bell -> tone (BRIGHT off/on crossfade) -> gate gain (keyed from the clean input, L/R linked)
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "dsp/filters.h"
#include "synth/saturation.h"

namespace scl {

constexpr int kNumTunings = 15;            // E2 ... D1
constexpr double kE2 = 82.4069;
constexpr double kTrackExp = 0.7;          // how far the TIGHT corner follows the tuning (octaves per octave)
constexpr double kSubHpRatio = 0.6;        // LOW CUT at 0: the high-pass sits at 0.6 x f0, below the lowest note
constexpr double kCutMaxRatio = 4.0;       // LOW CUT at 1: 4 x f0
constexpr double kMidHz = 800.0, kMidQ = 0.8, kMidRangeDb = 10.0;
constexpr float kInputLimit = 100.f;       // +40 dBFS: a sample above it (or NaN) is not audio and counts as silence
constexpr float kGateOffBelow = 0.02f;

inline double tuningHz(int n) { return kE2 * std::pow(2.0, -n / 12.0); }
inline int tuningIndex(float v) { int n = (int)(v * 14.0f + 0.5f); return n < 0 ? 0 : n > 14 ? 14 : n; }
const char* tuningName(int n);             // "E2", "D#2", ... "D1"

// ---- parameter mappings (normalized -> physical)
inline double lowCutRatio(double v) {      // of f0; the skewed travel keeps the first quarter from being below the string
    return v <= 0.0 ? kSubHpRatio : kSubHpRatio * std::pow(kCutMaxRatio / kSubHpRatio, std::pow(v, 0.7));
}
inline double lowCutHz(double v, double f0) { return lowCutRatio(v) * f0; }
inline double midDb(double v) {            // 0.5 = exactly 0 dB (with a tiny dead zone, so automation finds it)
    const double x = 2.0 * v - 1.0;
    return x > -0.004 && x < 0.004 ? 0.0 : kMidRangeDb * x;
}
inline double cornerE2(double t) {         // push corner at E standard, Hz
    return t < 0.5 ? 100.0 * std::pow(7.2, 2.0 * t) : 720.0 * std::pow(1400.0 / 720.0, 2.0 * t - 1.0);
}
inline double cornerHz(double t, double f0) { return cornerE2(t) * std::pow(f0 / kE2, kTrackExp); }
inline double pushAmount(double t) { return 0.5 + 5.5 * t; }
inline double boostDb(double b) { return 18.0 * b; }
constexpr double kDriveRangeDb = 48.0;     // was 24 dB with a gD^-0.85 trim, which was nearly inaudible
inline double driveDb(double d) { return kDriveRangeDb * d * (2.0 - d); }   // fast start, so the whole travel works
inline bool gateOn(double v) { return v >= kGateOffBelow; }
inline double gateU(double v) { return (v - kGateOffBelow) / (1.0 - kGateOffBelow); }
inline double gateThresholdDb(double v) { return -78.0 + 42.0 * gateU(v); }
inline double gateReleaseMs(double v, double f0) {
    const double r = 150.0 * std::pow(6.0, -gateU(v));
    const double floorMs = 1500.0 / f0;
    return r > floorMs ? r : floorMs;
}
constexpr double kGateHystDb = 6.0, kGateHoldMs = 5.0, kGateAttackMs = 0.7, kGateFloorDb = -80.0;
// level-compensated drive: the push-path trim keeps a sine of this peak (-27 dBFS) at the same RMS through the
// clipper, so DRIVE adds compression / sustain instead of loudness (pedal out drift <= 1.5 dB)
constexpr double kTrimRefPeak = 0.045;

double driveTrim(double gD);              // push-path trim for drive gain gD (table, first call builds it)

struct Settings {
    float tight = 0.5f, boost = 0.6667f, drive = 0.f, gate = 0.f;
    bool bright = false;
    int tuning = 2;
    float mid = 0.5f, lowCut = 0.f;
};

// Small-signal magnitude response of the whole pedal (DRIVE 0, gate open) in dB at frequency f.
// Used by the display and by the filter-math test.
double responseDb(const Settings& s, double f, double fs);

// LEARN: nearest TUNING step of an open low string in x (mono, any rate; 0.15 s or more), kBelowTunings for a string
// below D1 (down to about A0), or -1 when there is no steady single note in the range (power chords included). hz (optional): the measured pitch.
// Not for the audio thread.
constexpr int kBelowTunings = -2;
int detectTuning(const float* x, int n, double fs, double* hz = nullptr);

// ---- RBJ biquad (transposed DF II), float state
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void reset() { z1 = z2 = 0; }
    inline float process(float x) {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void lowpass(double fs, double f, double q);
    void highShelf(double fs, double f, double db);   // RBJ, S = 1
    double magDb(double f, double fs) const;
    void scale(double g) { b0 = (float)(b0 * g); b1 = (float)(b1 * g); b2 = (float)(b2 * g); }
};

// BRIGHT stage: OFF = 2nd-order low-pass; ON = high shelf + gentle low-pass. Both chains are
// normalised to 0 dB at 2 kHz, so BOOST stays the 2 kHz gain and BRIGHT is a tilt around the pick range.
void designTone(double fs, Biquad& lpOff, Biquad& lpOn, Biquad& shelfOn);

// Asymmetric soft clipper c(x) = (T(x + b) - T(b)) / T'(b), T = rational tanh (exactly +-1 beyond |x| = 3),
// small-signal slope exactly 1, with first-order antiderivative anti-aliasing.
// (The rational tanh and its antiderivative follow Hellforge's AdaaTanhR; the divided difference is
// rewritten so it has no cancellation inside |x| <= 3 and needs no fallback there.)
struct AdaaClip {
    static constexpr float kBias = 0.1f;
    static float T(float x) {
        if (x > 3.0f) return 1.0f;
        if (x < -3.0f) return -1.0f;
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }
    static double F(double x) {            // antiderivative of T
        const double a = x < 0 ? -x : x;
        if (a > 3.0) return (4.5 + 12.0 * 2.4849066497880004) / 9.0 + (a - 3.0);
        return (0.5 * a * a + 12.0 * std::log(a * a + 3.0)) * (1.0 / 9.0);
    }
    static float Tb() { return T(kBias); }
    static float invSlope();               // 1 / T'(kBias)
    float xp = 0;
    bool primed = false;
    void reset() { primed = false; xp = 0; }
    // static (no-memory) value, for reference
    static float shape(float x) { return (T(x + kBias) - Tb()) * invSlope(); }
    inline float process(float x, float tb, float inv) {
        const float a = x + kBias;
        if (!primed) { primed = true; xp = a; return (T(a) - tb) * inv; }
        const float b = xp;
        xp = a;
        float m;
        if (a <= 3.0f && a >= -3.0f && b <= 3.0f && b >= -3.0f) {
            const float s = a + b, den = b * b + 3.0f;
            const float q = (a - b) * s / den;
            float g;
            if (q < 0.125f && q > -0.125f)
                g = 1.0f + q * (-0.5f + q * (1.0f / 3.0f + q * (-0.25f + q * (0.2f + q * (-1.0f / 6.0f + q * (1.0f / 7.0f))))));
            else
                g = std::log1p(q) / q;
            m = (0.5f * s + 12.0f * s / den * g) * (1.0f / 9.0f);
        } else {
            const double d = (double)a - (double)b;
            m = (d > 1e-5 || d < -1e-5) ? (float)((F(a) - F(b)) / d) : T(0.5f * (a + b));
        }
        return (m - tb) * inv;
    }
};

class Engine {
public:
    void prepare(double fs, int maxBlock);
    void reset();
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s);

    // ---- GUI read-outs (audio thread writes, GUI reads)
    std::atomic<float> guiInPeak{0.f};     // input peak (linear), falls 60 dB in 2 s while audio runs
    std::atomic<float> guiOutPeak{0.f};    // same for the output
    std::atomic<float> guiClip{0.f};       // 0..1: how much the DRIVE stage squeezes right now (0 = linear)
    std::atomic<float> guiGateGain{1.f};   // 0..1
    std::atomic<bool> guiMuting{false};    // gate is closed / closing

    // ---- display tap (audio thread writes, GUI reads, neither waits): the output samples for the spectrum, and one slice
    // per 5 ms with the extremes of the clean input per side (what the gate compares) and the output peak.
    struct Slice { float lo[2], hi[2], out; };
    static constexpr int kSlices = 512, kTapSize = 8192;
    static constexpr double kSliceSeconds = 0.005;
    uint32_t slicePos() const { return slicePos_.load(std::memory_order_acquire); }   // slices written so far
    Slice slice(uint32_t i) const;         // i = slicePos() - kSlices + 1 .. slicePos() - 1
    double tapRate() const { return tapRate_.load(std::memory_order_relaxed); }       // 40 .. 60 kHz at the usual rates
    uint32_t tapPos() const { return tapPos_.load(std::memory_order_acquire); }       // output samples written so far
    void tapRead(float* out, int n) const; // the newest n (at most kTapSize / 2) output samples, L + R averaged

    // ---- LEARN (GUI thread): learnStart(), then poll learnRead() while the player lets the low string ring, and hand
    // the samples to detectTuning(). The audio thread only records while learning. Capacity 0.33 s, newest samples last.
    void learnStart() { learnPos_.store(0, std::memory_order_relaxed); learnOn_.store(true, std::memory_order_release); }
    void learnStop() { learnOn_.store(false, std::memory_order_release); }
    bool learning() const { return learnOn_.load(std::memory_order_relaxed); }
    double learnRate() const { return learnRate_.load(std::memory_order_relaxed); }
    static constexpr int kLearnSize = 2048;
    int learnRead(float* out) const;       // out[kLearnSize]; returns the number of samples since learnStart (at most kLearnSize)
    // ---- test access
    float lastGateGain() const { return gate_.g; }

private:
    static constexpr int kSub = 8;         // coefficient update interval (base-rate samples)
    static constexpr int kChunk = 64;

    struct Channel {
        dsp::SVF subHp, mid;
        synth::Oversampler<4> os;
        float hpS = 0;                     // HP1 (TPT one-pole) state at 4x
        AdaaClip clip;
        float dcX = 0, dcY = 0;
        Biquad lpOff, lpOn, shelfOn;
        void reset();
    };
    // sliding max (or min, with negated input) over the last W samples: monotonic deque in a ring buffer
    struct SlidingMax {
        std::vector<uint32_t> qi;
        void copyFrom(const SlidingMax& o) {   // same capacity (both init()ed together): no allocation
            std::copy(o.qi.begin(), o.qi.end(), qi.begin());
            std::copy(o.qv.begin(), o.qv.end(), qv.begin());
            head = o.head; tail = o.tail;
        }
        std::vector<float> qv;
        int head = 0, tail = 0, cap = 0;
        void init(int c) { cap = c; qi.assign((size_t)c, 0); qv.assign((size_t)c, 0.f); head = tail = 0; }
        void clear() { head = tail = 0; }
        inline float push(float v, uint32_t t, uint32_t window) {
            while (head != tail) {                     // drop smaller-or-equal values at the back
                const int b = tail == 0 ? cap - 1 : tail - 1;
                if (qv[(size_t)b] > v) break;
                tail = b;
            }
            qi[(size_t)tail] = t; qv[(size_t)tail] = v; tail = tail + 1 == cap ? 0 : tail + 1;
            while (t - qi[(size_t)head] >= window) head = head + 1 == cap ? 0 : head + 1;
            return qv[(size_t)head];
        }
    };
    struct Gate {
        bool open = true;
        float g = 1.f, g0 = 1.f, phase = 1.f;
        int hold = 0;
        uint32_t t = 0;
        SlidingMax mx[2], mn[2];                   // per channel: max and -min of the clean input
        void reset() { open = true; g = g0 = phase = 1.f; hold = 0; t = 0; for (int c = 0; c < 2; ++c) { mx[c].clear(); mn[c].clear(); } }
    };
    double fs_ = 48000.0;
    Channel ch_[2];
    Gate gate_;
    bool wasMono_ = true;
    int monoRun_ = 0;                      // samples of identical input with bit-identical L/R output (stereo path)
    // smoothed control values
    double logFc_ = 0, gp_ = 0, logF0_ = 0, logCut_ = 0, midDb_ = 0;   // 30 ms, one step per kSub samples
    int subPhase_ = 0;                     // position in the kSub grid, which runs on across process() calls
    double boost_ = 1, drive_ = 1;              // 20 ms per sample
    double cSub_ = 0, cGain_ = 0;
    bool snap_ = true;
    float tonePos_ = 0.f, toneStep_ = 0.f;      // 0 = OFF chain, 1 = ON chain
    bool brightTarget_ = false;
    // gate coefficients
    float decay_ = 0.999f, attackInc_ = 0.1f, floor_ = 1e-4f;
    int holdN_ = 240;
    float key_[kChunk];                    // gate key: half the peak-to-peak of the clean input over one period
    float hot_ = 0;                        // largest clipper input of this process() call
    float tb_ = 0, inv_ = 1, dcR_ = 0.9993f;
    // cached coefficients (recomputed only while TIGHT / TUNING glide) and drive trim
    bool coefValid_ = false;
    float G1_ = 0, norm_ = 1, gpf_ = 0, trim_ = 1;
    bool midOn_ = false;
    double midNorm_ = 1, trimFor_ = -1.0;
    // LEARN recorder: low-passed mono input at about 6 kHz
    std::atomic<bool> learnOn_{false};
    std::atomic<double> learnRate_{6000.0};
    std::atomic<uint32_t> learnPos_{0};
    std::atomic<float> learnBuf_[kLearnSize] = {};
    bool learnWas_ = false;
    int learnDiv_ = 8, learnCount_ = 0;
    dsp::SVF learnLp_;

    // display tap
    std::atomic<float> tapBuf_[kTapSize] = {};
    std::atomic<uint32_t> tapPos_{0};
    std::atomic<double> tapRate_{48000.0};
    int tapDiv_ = 1, tapCount_ = 0;
    float tapAcc_ = 0.f;
    struct AtomicSlice { std::atomic<float> v[5] = {}; };
    AtomicSlice slices_[kSlices];
    std::atomic<uint32_t> slicePos_{0};
    Slice now_{{1e9f, 1e9f}, {-1e9f, -1e9f}, 0.f};   // no sample seen yet
    int sliceN_ = 240, sliceCount_ = 0;
    void tapInput(const float* l, const float* r, int n);      // before the output overwrites an in-place buffer
    void tapOutput(const float* l, const float* r, int n);

    struct Targets { double f0, logFc, gp, logF0, logCut, midDb, boost, drive; };
    void processChunk(const float* inL, const float* inR, float* outL, float* outR, int n, bool mono,
                      const Settings& s, const Targets& t);
    void updateCoefs(const Targets& t);
    void record(const float* inL, const float* inR, int n);
};

} // namespace scl
