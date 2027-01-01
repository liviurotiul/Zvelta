#pragma once
// Patina DSP: one fixed lo-fi chain whose every stage is set by a device row.
// MIX is an amount morph: each stage moves from identity (a = 0) toward the device (a = 1), so a
// half setting never comb-filters. a = 0 is a bit-exact copy of the input.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "core/plugin_core.h"
#include "synth/effects.h"
#include "synth/saturation.h"
#include "synth/util.h"

namespace pat {

constexpr int kNumDevices = 18;    // the first 16 are the v1.0 devices, in their v1.0 order
constexpr int kNumV10Devices = 16;
constexpr int kNumVoicings = 2;    // 0 = as in v1.0 (old sessions), 1 = v1.1
constexpr int kNumRows = kNumDevices * kNumVoicings; // device rows: row = voicing * kNumDevices + device

// The Device parameter is stored as step / kDeviceSteps. The grid is 13 times finer than the v1.0 one (15 steps):
// every v1.0 step, every MIDI CC value and every whole percent still selects the device it did; the devices added later
// sit on two of the steps in between and take 1 % of the range. 195 is the smallest multiple of 15 that allows this.
constexpr int kDeviceSteps = 195;
float deviceValue(int device);     // normalized parameter value of a device
int deviceIndex(float value);      // the device a parameter value selects

enum Cat { CatTape, CatDisc, CatRadio, CatRoom, CatPhone, CatBeat, kNumCats };
const char* catName(int c);

enum SatType : uint8_t { SatNone, SatTape, SatSpeaker };
enum HissType : uint8_t { HissNone, HissTape, HissFlat, HissSurface };

struct Bell { float f, db, q; };                 // db == 0: off
struct CompSpec { float thr, ratio, attMs, relMs; }; // ratio == 0: off
constexpr int kMaxBody = 6;
struct ModSpec { float pct, hz; };               // % peak pitch deviation at hz; pct == 0: off

struct Device {
    const char* name;      // program name (CRT, <= 14 chars)
    const char* shortName; // Device value / legend (<= 8 chars)
    int cat;
    const char* desc;      // legend tooltip
    // 1-2 width + record EQ
    float mono, bassMono;
    float hp; int hpOrd;   // hp == 0: off
    float lp; int lpOrd;   // lp == 0: off
    Bell p1, p2;
    // 3 saturation
    uint8_t sat; float drive, emph;
    // 4 dynamics
    CompSpec comp, hfComp;
    float fadeDb, fadeHz;  // AM fade (0 = off)
    float pumpDb;          // quarter-note pump depth (0 = off)
    // 5 digital
    float rate; int bits; bool mulaw; // rate == 0: off
    // 6 transport
    ModSpec wow, drift, flutter;
    // 7 dropouts
    float dropRate, dropDb; // per minute, dB
    // 8 playback
    float azUs;
    float postLp; int postOrd;
    // 9 space
    float roomDb;          // wet level dB (0 = off)
    // 11 noise beds (dBFS RMS; crackle/pops: rate per second @ dBFS peak); 0 = off
    uint8_t hiss; float hissDb;
    float crackleRate, crackleDb, popRate, popDb, rumbleDb, humDb, staticDb;
    // 10 loudness offset (dB re the input, scaled by Mix); 0 = loudness-matched. The make-up itself is
    // automatic: static EQ compensation x compressor make-up x adaptive loudness residual.
    float trim;
    // morph exponent for the frequency corners (a^k); 1 = the plain log morph
    float k;
    // ---- used by the v1.1 voicing and the devices added in v1.1 (all 0 in the v1.0 rows)
    Bell body[kMaxBody];   // resonances of the box, horn or room the sound comes out of (after the playback filter)
    float grainDb;         // tape modulation noise, dB re the signal
    float wowJit;          // 0..1: the wow rate wanders and a scrape component joins the flutter
    float revPart;         // share of the crackle that sits at fixed places of the record and returns every turn
    float notchDb, whistleDb; // AM: selective fading (a slow moving notch) and a heterodyne whistle (dBFS)
    float sideFade;        // FM: how far weak reception narrows the stereo image
    float leakDb;          // Next Room: what comes through the gap under the door (1.2-3 kHz)
    float slapMs[2], slapDb; // echoes from the far walls, left / right
    float hallSec, hallPre;  // > 0: the room is a big hall with this decay and pre-delay (s)
    float clockHz;         // the converter's clock runs on this coarser grid (jitter = its grit); 0 = an exact clock
    float ceilDb;          // the ceiling sits this far below -1 dBFS: room for the peaks between the samples of a bright, dense device
};

// voicing 1 is what a new instance plays; row() takes the combined index the engine works with
const Device& device(int i, int voicing = 1);
const Device& row(int r);

// The record EQ + post LP corners at amount a (also used by the GUI band display and readout).
struct EqAt { double hp, lp, post, p1db, p2db, a; };
EqAt eqAt(const Device& d, double a, double fs);
// magnitude (dB) of record EQ + post LP + body at f (analog prototypes)
double bandDb(const Device& d, const EqAt& e, double f);
// sum of the peak transport deviations (%)
double wowPeakPct(const Device& d);

// GUI-facing state, written once per block by the audio thread
struct GuiState {
    std::atomic<float> a{0.f};          // current (smoothed) amount
    std::atomic<int> device{0};         // device the chain runs now
    std::atomic<float> pitch{0.f};      // current transport pitch deviation (fraction)
    std::atomic<float> drop{0.f};       // current dropout dip 0..1
    std::atomic<float> gr{0.f};         // dynamics gain reduction (dB, >= 0), incl. AM fade
    std::atomic<float> fade{0.f};       // AM fading alone (dB, >= 0)
    std::atomic<float> pump{0.f};       // pump duck 0..1 (1 = deepest)
    std::atomic<float> out{0.f};        // output peak of the last block
    std::atomic<float> noise{0.f};      // noise bed level 0..1 (gate * a^2), 0 if the device has no bed
    std::atomic<int> crackles{0};       // crackle/pop event counter
    std::atomic<float> beat{0.f};       // song position in quarter notes (wrapped to 4 bars)
    std::atomic<int> active{0};         // 0 bypass (exact copy), 1 running
    std::atomic<int> playing{1};        // host transport: 0 stopped, 1 playing or unknown (written by Chain only)
    void copyFrom(const GuiState& o) {
        auto cp = [](auto& d, const auto& s) { d.store(s.load(std::memory_order_relaxed), std::memory_order_relaxed); };
        cp(a, o.a); cp(device, o.device); cp(pitch, o.pitch); cp(drop, o.drop); cp(gr, o.gr); cp(fade, o.fade); cp(pump, o.pump);
        cp(out, o.out); cp(noise, o.noise); cp(crackles, o.crackles); cp(beat, o.beat); cp(active, o.active);
    }
};

// The last samples of the input and the output for the displays: a lock-free ring, one writer (audio), any reader.
// Costs nothing while no window is open. Above 64 kHz two or four samples are averaged into one.
class ScopeTap {
public:
    static constexpr int kLen = 4096;                       // readers take at most half of it
    void setRate(double fs) { div_ = fs > 128000.0 ? 4 : fs > 64000.0 ? 2 : 1; rate_.store((float)(fs / div_), std::memory_order_relaxed); }
    void open() { users_.fetch_add(1, std::memory_order_relaxed); }
    void close() { users_.fetch_sub(1, std::memory_order_relaxed); }
    float rate() const { return rate_.load(std::memory_order_relaxed); }
    uint32_t written() const { return w_.load(std::memory_order_acquire); } // counts up; standing still = no audio is running
    // the newest n samples (mono), oldest first
    void read(float* in, float* out, int n) const {
        const uint32_t w = written();
        for (int i = 0; i < n; ++i) {
            const uint32_t at = (w - (uint32_t)n + (uint32_t)i) & (kLen - 1);
            in[i] = in_[at].load(std::memory_order_relaxed);
            out[i] = out_[at].load(std::memory_order_relaxed);
        }
    }
    void push(const float* il, const float* ir, const float* ol, const float* orr, int n) { // audio thread
        if (users_.load(std::memory_order_relaxed) <= 0) return;
        uint32_t w = w_.load(std::memory_order_relaxed);
        const float g = 0.5f / (float)div_;
        for (int i = 0; i < n; ++i) {
            accIn_ += il[i] + ir[i];
            accOut_ += ol[i] + orr[i];
            if (++fill_ < div_) continue;
            in_[w & (kLen - 1)].store(g * accIn_, std::memory_order_relaxed);
            out_[w & (kLen - 1)].store(g * accOut_, std::memory_order_relaxed);
            ++w;
            accIn_ = accOut_ = 0.f;
            fill_ = 0;
        }
        w_.store(w, std::memory_order_release);
    }

private:
    std::atomic<float> in_[kLen] = {}, out_[kLen] = {};
    std::atomic<uint32_t> w_{0};
    std::atomic<int> users_{0};
    std::atomic<float> rate_{48000.f};
    int div_ = 1, fill_ = 0;
    float accIn_ = 0.f, accOut_ = 0.f;
};

// Two cascaded shelves and high-passes of ITU-R BS.1770 and everything else here use this state variable filter.
struct Svf {
    float a1 = 0, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0, ic1 = 0, ic2 = 0;
    void set(double g, double k, double M0, double M1, double M2) {
        const double A1 = 1.0 / (1.0 + g * (g + k));
        a1 = (float)A1; a2 = (float)(g * A1); a3 = (float)(g * g * A1);
        m0 = (float)M0; m1 = (float)M1; m2 = (float)M2;
    }
    static double tanw(double f, double fs) { if (f > 0.45 * fs) f = 0.45 * fs; return std::tan(3.14159265358979 * f / fs); }
    void lp(double f, double q, double fs) { set(tanw(f, fs), 1.0 / q, 0, 0, 1); }
    void hp(double f, double q, double fs) { const double k = 1.0 / q; set(tanw(f, fs), k, 1, -k, -1); }
    void bp(double f, double q, double fs) { const double k = 1.0 / q; set(tanw(f, fs), k, 0, k, 0); }
    void bell(double f, double q, double db, double fs) {
        const double A = std::pow(10.0, db / 40.0), k = 1.0 / (q * A);
        set(tanw(f, fs), k, 1, k * (A * A - 1.0), 0);
    }
    void highShelf(double f, double q, double db, double fs) {
        const double A = std::pow(10.0, db / 40.0), k = 1.0 / q;
        set(tanw(f, fs) * std::sqrt(A), k, A * A, k * (1.0 - A) * A, 1.0 - A * A);
    }
    void copyCoefs(const Svf& o) { a1 = o.a1; a2 = o.a2; a3 = o.a3; m0 = o.m0; m1 = o.m1; m2 = o.m2; }
    void reset() { ic1 = ic2 = 0; }
    inline float tick(float v0) {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.f * v1 - ic1;
        ic2 = 2.f * v2 - ic2;
        return m0 * v0 + m1 * v1 + m2 * v2;
    }
};

// How loud the input is right now, from the input alone. It replaces what v1.0 learnt and then kept: whatever was
// played before is forgotten within a few seconds, so the same bars get the same level in the loop, in the export
// and after a loud accident. It runs all the time, also at MIX 0, so a device knows its level when it comes in.
//   slow: mean of the last second of signal without its loudest 200 ms (a pop or a single hit does not count).
//         Follows a louder part within a few hits, sinks at most 4 dB/s, holds in pauses
//   hold: slow, but sinks only 1.2 dB/s: what counts as a new part has to stand out from the last seconds
//   fast: 6 ms level minus a crest allowance, held up by the last 100 ms when they are far above hold: catches the
//         first hits of a louder part at once and forgets a single hit as fast
class LevelTracker {
public:
    static constexpr float kDefaultDb = -14.f, kGateDb = -55.f, kUnknown = -150.f;
    void prepare(double fs);
    void reset();
    bool restart();                   // at a transport start; true = nothing was sounding
    // one input sample pair; returns its K-weighted energy
    inline float tick(float l, float r) {
        const float a = k2_[0].tick(k1_[0].tick(l)), b = k2_[1].tick(k1_[1].tick(r));
        const float e = a * a + b * b;
        acc_ += e;
        return e;
    }
    void step(int samples);            // after every kSub samples
    float level() const { return level_; }     // LUFS, for the gains
    float slow() const { return valid_ ? slow_ : 2.f * kUnknown; } // LUFS
    // what the calibration has to know about the music
    enum : uint8_t { Settled = 1,  // the level is not on its way to a new part: it may measure
                     Rising = 2,   // the last 100 ms are far above the level so far: a new part, or a hit
                     Parts = 4 };  // turns over with every new part
    uint8_t flags() const { return (uint8_t)((settled_ && fast_ - slow_ < 10.f ? Settled : 0) | (rising_ ? Rising : 0) | (part_ ? Parts : 0)); }
    float noiseDb() const { return noiseDb_; } // level of the noise beds re their table value

private:
    static constexpr int kWins = 20, kDrop = 4, kRecent = 8, kRecentDrop = 3; // windows of 50 ms
    Svf k1_[2], k2_[2];
    double fs_ = 48000.0, acc_ = 0.0, winAcc_ = 0.0, fastE_ = 0.0;
    int winFill_ = 0, winLen_ = 2400, seen_ = 0, run_ = 0;
    float ring_[kWins] = {};
    int ringN_ = 0, ringAt_ = 0;
    bool valid_ = false, settled_ = false, rising_ = false, part_ = false;
    float slow_ = kDefaultDb, hold_ = kDefaultDb, fast_ = -120.f, level_ = kDefaultDb, noiseDb_ = 0.f;
};

// what is left of the level difference for one device after the calibrated make-up: depends on the material, so it is
// measured while the device plays (5 s memory). Kept per device by Chain, so a device that comes back is right at once.
struct Cal { double in = 0.0, out = 0.0; int n = 0; float a = 1.f; };

// constants that need a measurement, shared by the three Units
struct Tables {
    float eqComp[kNumRows][33];   // loudness compensation of the EQ over the amount
    float hissNorm[kNumRows];
    float rumbleNorm = 1.f, staticNorm = 1.f, popNorm = 1.f;
};

// what Chain prepares for the Units for one stretch of samples
struct Block {
    const float *srcL, *srcR;     // the input
    const float *inL, *inR;       // the same, kept within +-16 for the chain
    const float* kin;             // K-weighted energy per sample
    const float *level, *slow, *noise; // LevelTracker level(), slow(), noise bed gain at every sub-block start
    const uint8_t* flags;              // LevelTracker flags(), the same
    int pos;                      // position in the running sub-block at the first sample
    const Transport* tr;
};

// One complete device chain. Chain (below) runs up to three of them so that a device switch crossfades device
// to device and never passes through the dry signal.
class Unit {
public:
    Unit();
    void prepare(double fs, const Tables* tables, Cal* cals);
    void buildTables(double fs, Tables& t);   // measures the tables (not real-time); needs a prepare() afterwards
    void reset();
    // mixTarget = Mix param (0..1), row = device row
    void process(const Block& b, float* outL, float* outR, int n, float mixTarget, int row);
    // restart as the incoming unit of a device switch: warms up unheard, then runs at full gain at once.
    void startWarm();
    // the sub-block grid restarts at sample `pos` of the running sub-block
    void rebase(int pos);
    void snapLevel() { snapLevel_ = true; primed_ = false; } // nothing sounds: take the next level without a glide
    // the chain's own sound is in the output (not bypassed, not warming up)
    bool wet() const { return state_ == FadeIn || state_ == Active || (state_ == FadeOut && !switching_); }

    GuiState gui;

    bool bypassed() const { return state_ == Bypass; }
    bool running() const { return state_ == Active; }
    float amount() const { return a_; }
    int loadedDevice() const { return dev_ % kNumDevices; }
    int loadedRow() const { return dev_; }
    double sampleRate() const { return fs_; }
    // EQ loudness compensation (dB) the chain applies at amount a for device d
    double eqCompDb(int row, double a) const;
    float biasDb() const { return biasDb_; }            // the measured part of the level match
    float makeupDb() const { return comp_.on ? comp_.mkDb : 0.f; }
    float compNorm() const { return comp_.on && comp_.slope < -0.02f ? comp_.env / comp_.slope : 0.f; } // for tuning
    float hfNorm() const { return hf_.on && hf_.slope < -0.02f ? hf_.env / hf_.slope : 0.f; }

private:
    enum State { Bypass, Warmup, FadeIn, Active, FadeOut };
    static constexpr int kSub = 16;

    // --------------------------------------------------------------- small blocks
    struct OnePole { // y += c (x - y)
        float c = 0, y = 0;
        void setHz(double f, double fs) { c = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * f / fs)); }
        void reset() { y = 0; }
        inline float lp(float x) { y += c * (x - y); return y; }
        inline float hp(float x) { y += c * (x - y); return x - y; }
    };
    // value noise: random points every `seg` seconds, cosine-interpolated; output in [lo, hi]
    struct ValueNoise {
        float from = 0, to = 0, t = 0, inc = 0;
        void setRate(double segSec, double sampleSec) { inc = (float)(sampleSec / segSec); } // inc per sample
        void reset(synth::Rng& r, bool unipolar) { from = unipolar ? r.uniform() : r.bipolar(); to = unipolar ? r.uniform() : r.bipolar(); t = 0; }
        inline float value() const { const float w = 0.5f - 0.5f * std::cos(3.14159265f * t); return from + (to - from) * w; }
        inline float next(synth::Rng& r, bool unipolar, int samples) {
            t += inc * (float)samples;
            while (t >= 1.f) { t -= 1.f; from = to; to = unipolar ? r.uniform() : r.bipolar(); }
            return value();
        }
    };
    // Feed-forward compressor (log domain, 6 dB soft knee). The make-up is not learnt: it is the average gain
    // reduction this compressor has on music of the current input loudness (patina_seeds.inc), so it needs no history.
    struct Comp {
        float thr = 0, slope = 0, att = 0, rel = 0, env = 0; // env = gain reduction dB (<= 0)
        float mkDb = 0, mk0 = 1, mk1 = 1;                    // make-up: now, and at the start / end of the sub-block
        bool on = false;
        inline float gain(float det) {
            const float lvl = 20.f * std::log10(det + 1e-9f);
            const float over = lvl - thr;
            float gr;
            if (over <= -3.f) gr = 0.f;
            else if (over < 3.f) gr = slope * (over + 3.f) * (over + 3.f) * (1.f / 12.f);
            else gr = slope * over;
            env += (gr - env) * (gr < env ? att : rel);
            return synth::fastExp2(env * 0.16609640474f);
        }
    };
    // Sample & hold at the exact (fractional) instants of the device's clock, with band-limited steps: the wanted
    // aliasing is all there, the jitter of rounding the clock to host samples is not. Delay: kDelay samples (3 of the steps + 1 of the treble correction).
    struct Hold {
        static constexpr int kDelay = 4;
        float x[4] = {}, y[4] = {}, h = 0, dryOut = 0, z1 = 0, z2 = 0;
        void reset() { *this = Hold{}; }
        inline void push(float v) { dryOut = x[0]; x[0] = x[1]; x[1] = x[2]; x[2] = x[3]; x[3] = v; }
        inline float dry() const { return dryOut; }
        // input `back` samples (0..1) before x[2], cubic
        inline float at(float back) const {
            const float f = 1.f - back;
            return x[1] + f * (0.5f * (x[2] - x[0]) + f * (x[0] - 2.5f * x[1] + 2.f * x[2] - 0.5f * x[3] +
                               f * (0.5f * (x[3] - x[0]) + 1.5f * (x[1] - x[2]))));
        }
        inline void step(float v, float back) {
            const float f = 1.f - back, s = v - h;
            h = v;
            // integrated cubic B-spline minus the ideal step, at -1-f, -f, 1-f, 2-f samples from the step
            auto outer = [](float a) { a = 2.f - a; a *= a; return a * a * (1.f / 24.f); };                    // 1 <= a <= 2
            auto inner = [](float a) { const float q = a * a; return 0.5f - (2.f / 3.f) * a + q * a * (1.f / 3.f) - q * q * 0.125f; };
            y[0] += s * outer(1.f + f);
            y[1] += s * inner(f);
            y[2] -= s * inner(1.f - f);
            y[3] -= s * outer(2.f - f);
        }
        inline float out() {
            y[2] += h;
            const float v = y[0];
            y[0] = y[1]; y[1] = y[2]; y[2] = y[3]; y[3] = 0.f;
            const float o = 1.5f * z1 - 0.25f * (v + z2); // makes up for the treble the smooth steps lose
            z2 = z1; z1 = v;
            return o;
        }
    };
    struct Resonator { // decaying sine burst (crackle tick)
        float c1 = 0, c2 = 0, y1 = 0, y2 = 0, panL = 1, panR = 1;
        inline float tick() { const float y = c1 * y1 - c2 * y2; y2 = y1; y1 = y; return y; }
    };
    struct Drop { int delay = 0, t = -1, len = 0; float depth = 0, outFrom = 0; bool out = false; }; // samples, depth 0..1 x dropDb; out: ramping out from outFrom

    // --------------------------------------------------------------- state
    double fs_ = 48000.0;
    const Tables* tab_ = nullptr;
    Cal* cals_ = nullptr;
    float wetL_[kSub] = {}, wetR_[kSub] = {};
    State state_ = Bypass;
    int dev_ = 0, pending_ = 0;
    bool switching_ = false;
    float aT_ = 1.f, a_ = 0.f, aCoef_ = -1.f, cA16_ = 0.f;
    float g_ = 0.f, gStep_ = 0.f; // dry -> chain crossfade gain
    int warm_ = 0, warmMin_ = 0;
    // EQ
    Svf eq_[2][6]; int eqN_ = 0;    // per channel: hpA hpB lpA lpB p1 p2 (only the active ones)
    Svf post_[2][2]; int postN_ = 0;
    // width
    float side_ = 1.f, bmAmt_ = 0.f; Svf bm_;
    bool width_ = false;
    // saturation
    Svf emph_[2], deemph_[2];
    synth::Oversampler<2> os_[2];
    OnePole dc_[2];
    float satG_ = 1.f, satA_ = 0.f;
    // dynamics
    Comp comp_, hf_;
    OnePole hfLo_[2];
    ValueNoise fadeN_;
    float fadeG0_ = 1.f, fadeG1_ = 1.f, fadeDbNow_ = 0.f;
    double pumpPhase_ = 0.0, pumpInc_ = 0.0, beatFree_ = 0.0;
    float pumpEnvNow_ = 0.f;
    // digital
    double tick_ = 0.0, tickLen_ = 0.0;         // samples until the next clock tick, samples per tick (0 = off)
    double gridAt_ = 0.0, gridLen_ = 0.0;       // clockHz: position of the ideal clock on the grid, grid steps per tick
    Hold hold_[2];
    float levels_ = 1.f;
    // transport
    synth::DelayLine dl_[2];
    bool transport_ = false;
    double Dw_ = 0, Dd_ = 0, Df_ = 0, Dc_ = 0; // samples
    double wowPh_ = 0, wowInc_ = 0, flPh_ = 0, flInc_ = 0;
    ValueNoise driftN_, jitN_;
    float M0_ = 0.f, M1_ = 0.f;     // modulation (samples) at sub-block start / end
    float s_ = 0.f, sOld_ = 0.f, slewPerSample_ = 0.f;
    int splice_ = 0, spliceLen_ = 1;
    float az0_ = 0.f, az1_ = 0.f;   // R offset (samples)
    float lastD_ = 0.f;
    // dropouts
    Drop drop_[2];
    OnePole dropLp_[2];
    float dropG0_[2] = {1.f, 1.f}, dropG1_[2] = {1.f, 1.f}, dropF0_[2] = {0, 0}, dropF1_[2] = {0, 0};
    // room
    synth::Reverb room_;
    float roomG_ = 0.f;
    // output trim (interpolated): static EQ compensation x level match (calibrated part + measured part)
    float trim0_ = 1.f, trim1_ = 1.f, res0_ = 1.f, res1_ = 1.f;
    float ceil0_ = 0.f, ceil1_ = 0.f;                 // how far the ceiling has come down (0 = 0 dBFS, 1 = -1 dBFS)
    float clip0_ = 0.f, clip1_ = 0.f;                 // blend of the ceiling
    float ceilRoom_ = 0.f;                            // Device::ceilDb, linear
    Svf kOut1_[2], kOut2_[2];                         // K-weighting of the output (without the noise beds)
    double eInBlk_ = 0, eOutBlk_ = 0;                 // K-weighted energies of the current 50 ms window
    int winFill_ = 0, winLen_ = 2400, winSkip_ = 0, skipLen_ = 2;
    double gainWinSum_ = 0.0;                         // biasDb_ + AM fade during the current window (dB x samples)
    float biasDb_ = 0.f;
    bool snapLevel_ = false, primed_ = false, levelKnown_ = false;
    uint8_t part_ = 0;                                // LevelTracker::Parts as last seen
    // v1.1 colour
    Svf body_[2][kMaxBody]; int bodyN_ = 0;
    Svf grainLp_; float grain_ = 0.f;
    ValueNoise wowRateN_, scrapeN_, notchN_, notchF_, whistleN_, sideN_;
    Svf notch_[2]; float sideG_ = 1.f;
    double whPh_ = 0.0, whInc_ = 0.0; float whG_ = 0.f;
    Svf leakHp_, leakLp_; float leakG_ = 0.f;
    synth::DelayLine slap_; int slapN_[2] = {0, 0}; float slapG_ = 0.f; OnePole slapLp_;
    static constexpr int kRevClicks = 8;
    double revPh_ = 0.0, revInc_ = 0.0;
    int revN_ = 0, revAt_ = 0;
    float revAng_[kRevClicks] = {}, revAmp_[kRevClicks] = {};
    // noise beds
    synth::Rng rng_, rngN_[2];
    Svf hissHp_[2], hissLp_[2], hissLp2_[2];
    Svf rumble_[2];
    Svf statBp1_, statBp2_;
    ValueNoise staticEnv_;
    double humPh_ = 0, humInc_ = 0;
    Resonator crk_[6]; int crkNext_ = 0;
    double nextCrackle_ = 0, nextPop_ = 0, nextStatic_ = 0; // samples until the next event
    Svf pop_[2];
    float noise0_ = 0.f, noise1_ = 0.f, gate_ = 1.f, gateStep_ = 0.f, gateTarget_ = 1.f;
    float hissG_ = 0.f, rumbleG_ = 0.f, humG_ = 0.f, staticG_ = 0.f, crackleAmp_ = 0.f, popAmp_ = 0.f, staticCrackleAmp_ = 0.f;
    float popKickL_ = 0.f, popKickR_ = 0.f;
    bool hasNoise_ = false, monoNoise_ = false;
    bool fresh_ = true;
    bool incoming_ = false, snapA_ = false, gateInit_ = false; // startWarm(): Warmup -> Active, a = target, gate = transport
    // play-start reseed while running: the old read offset (frozen) is crossfaded out over spliceLen_
    float frozenOff_ = 0.f;
    int modSplice_ = 0;
    double pumpOld_ = 0.0; // pump phase before a re-lock, crossfaded out over spliceLen_
    int pumpXf_ = 0;
    float nOff0_ = 1.f, nOff1_ = 1.f;  // noise beds follow the input loudness
    float prevGuiD_ = 0.f;
    bool wasPlaying_ = false;
    int crackCount_ = 0;

    void loadDevice(int row);
    void resetStates(bool prime);
    void reseed(uint32_t seed, bool live = false);
    void updateCoefs(float a);
    void control(const Block& b, int k);
    void levelMatch(float level, float slow, uint8_t flags);
    double calDb(const Cal& c) const;
    float calTrust(const Cal& c) const;
    void runChain(const float* inL, const float* inR, const float* kin, float* oL, float* oR, int n, int pos);
    float noiseSample(float& outR);
    void spawnCrackle(float amp, bool mono);
    float modValue() const;
    void scheduleEvents();
    float trimGain(float a) const;
};

// The engine: one Unit plays. A device switch warms a second Unit up unheard and then crossfades device to
// device (20 ms), so a switch never flashes the full-range dry signal. Only MIX -> 0 fades to dry.
class Chain {
public:
    void prepare(double fs, int maxBlock);
    void reset();
    // mixTarget = Mix param (0..1), dev = Device index, voicing 0..1. In-place safe.
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, float mixTarget, int dev,
                 int voicing, const Transport& tr);

    GuiState gui;
    ScopeTap scope;

    // test access
    bool bypassed() const { return !xfading_ && u_[cur_].bypassed(); }
    bool running() const { return !xfading_ && warm_ < 0 && u_[cur_].running(); }
    bool switching() const { return xfading_ || warm_ >= 0; }
    float amount() const { return u_[cur_].amount(); }
    int loadedDevice() const { return u_[cur_].loadedDevice(); }
    double sampleRate() const { return u_[0].sampleRate(); }
    // EQ loudness compensation (dB) the chain applies at amount a for device d
    double eqCompDb(int row, double a) const { return u_[0].eqCompDb(row, a); }
    const Unit& current() const { return u_[cur_]; }
    const LevelTracker& tracker() const { return level_; }

private:
    static constexpr int kUnits = 3, kSub = 16;
    static constexpr int kSwitchChunk = 64;  // a switch is decided and faded on this grid, whatever the host block
    Tables tab_;
    Cal cal_[kNumRows];
    LevelTracker level_;
    int pos_ = 0;         // position in the running sub-block
    bool wasPlaying_ = false;
    std::vector<float> srcL_, srcR_, inL_, inR_, kin_, lev_, slow_, noise_;
    std::vector<uint8_t> flags_;
    Unit u_[kUnits];
    int devArg_[kUnits] = {0, 0, 0};
    float gain_[kUnits] = {1.f, 0.f, 0.f}, g0_[kUnits] = {1.f, 0.f, 0.f};
    int cur_ = 0;    // the unit heard (the one fading in during a crossfade)
    int warm_ = -1;  // unit warming up for the next device, or -1
    bool xfading_ = false;
    float xf_ = 0.f, xfStep_ = 0.f;
    int maxBlock_ = 16;
    std::vector<float> bufL_[kUnits], bufR_[kUnits];
};

} // namespace pat
