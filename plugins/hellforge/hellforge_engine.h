#pragma once
// Hellforge engine: per-voice sources + filter, then a global "pedal board" chain
// (crusher PRE or POST with the ROT table shaper, two parallel 4x-oversampled distortion lanes,
// phaser, feedback resonator (comb / howl), cab, compressor that lifts the tails, EQ, chop gate,
// buffer-repeat stutter, tape echo, spring + plate reverb).
// Everything is allocated in prepare(); process() is
// allocation- and lock-free.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <vector>
#include "core/plugin_core.h"
#include "synth/synth.h"
#include "hellforge_patches.h"

namespace hf {

// ---------------------------------------------------------------- small local DSP blocks
inline float tanhR(float x) {   // rational tanh, exactly +-1 beyond |x| = 3
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

struct Biquad {   // RBJ cookbook, transposed direct form II
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void reset() { z1 = z2 = 0; }
    inline float process(float x) {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void identity() { b0 = 1; b1 = b2 = a1 = a2 = 0; }
    void lowpass(double fs, double f, double q);
    void highpass(double fs, double f, double q);
    void lowpass1(double fs, double f);
    void highpass1(double fs, double f);
    void peak(double fs, double f, double q, double db);
    void highShelf(double fs, double f, double db);
    void lowShelf(double fs, double f, double db);
};

// Nonlinear TPT state-variable filter (Zavalishin), with the "SNARL" state clamps.
struct NlSvf {
    float s1 = 0, s2 = 0;
    void reset() { s1 = s2 = 0; }
    inline void tick(float x, float g, float k, float d, int snarl, float& lp, float& bp, float& hp) {
        hp = (x - (k + g) * s1 - s2) * d;
        const float v1 = g * hp;
        bp = v1 + s1;
        s1 = bp + v1;
        const float v2 = g * bp;
        lp = v2 + s2;
        s2 = lp + v2;
        if (snarl == SN_SOFT) s1 = 1.3f * tanhR(s1 * (1.0f / 1.3f));
        else if (snarl == SN_HARD) s1 = s1 > 0.9f ? 0.9f : (s1 < -0.9f ? -0.9f : s1);
    }
};

// first-order ADAA of tanhR (the rational tanh above), used inside the 4x distortion lanes and for
// the per-voice pre-drive (Parker et al. 2016; the exact-tanh version needed exp + log1p in double
// per sample and cost ~3.5 % CPU on an 8-voice pad with stolen tails)
// F(x) = (x^2/2 + 12 ln(x^2 + 3)) / 9 for |x| <= 3, linear beyond (tanhR = +-1 there).
// The logarithm ran up to 20 times per sample and channel, so F is a table: 256 cubic pieces with the exact value and
// slope at every node (error below 1e-10).
struct AdaaTable {
    static constexpr int kN = 256;
    double c[kN][4];
    AdaaTable();
};
extern const AdaaTable kAdaaTable;

struct AdaaTanhR {
    double x1 = 0, f1 = 0;
    bool primed = false;                 // the first sample after a reset starts the history (no transient)
    void reset() { primed = false; }
    static inline double F(double x) {
        const double a = x < 0 ? -x : x;
        if (!(a < 3.0)) return (4.5 + 12.0 * 2.4849066497880004) / 9.0 + (a - 3.0);   // F(3) = (4.5 + 12 ln 12) / 9 (NaN passes through)
        const double t = a * ((double)AdaaTable::kN / 3.0);
        const int i = std::min((int)t, AdaaTable::kN - 1);
        const double u = t - (double)i;
        const double* c = kAdaaTable.c[i];
        return c[0] + u * (c[1] + u * (c[2] + u * c[3]));
    }
    inline float process(float xf) {
        const double x = xf;
        const double fx = F(x);
        if (!primed) { primed = true; x1 = x; f1 = fx; return tanhR(xf); }
        const double d = x - x1;
        const float y = (d > 1e-4 || d < -1e-4) ? (float)((fx - f1) / d) : tanhR((float)(0.5 * (x + x1)));
        x1 = x; f1 = fx;
        return y;
    }
};

// first-order ADAA of the full-wave octave branch tanhR(a |x| + b) (RECT lane). The rectifier kink
// is inside the antiderivative: G(x) = sign(x) (F(a|x| + b) - F(b)) / a, F = AdaaTanhR::F.
struct AdaaRect {
    double x1 = 0, g1 = 0, a1 = -1, b1 = 0;
    bool primed = false;
    void reset() { primed = false; }
    static inline double G(double x, double a, double b) {
        const double ax = x < 0 ? -x : x;
        const double v = (AdaaTanhR::F(a * ax + b) - AdaaTanhR::F(b)) / a;
        return x < 0 ? -v : v;
    }
    inline float process(float xf, float af, float bf) {
        const double x = xf, a = af, b = bf;
        if (!primed || a != a1 || b != b1) {   // parameters move per chunk: re-anchor the history
            if (!primed) x1 = x;
            g1 = G(x1, a, b); a1 = a; b1 = b; primed = true;
        }
        const double gx = G(x, a, b), d = x - x1;
        const double xm = 0.5 * (x + x1);
        const float y = (d > 1e-5 || d < -1e-5) ? (float)((gx - g1) / d) : tanhR((float)(a * (xm < 0 ? -xm : xm) + b));
        x1 = x; g1 = gx;
        return y;
    }
};

// first-order ADAA of the STARVE shaper tanhR(G dz(x) + 0.25), dz = dead zone of half-width t.
// The dead-zone kinks are inside the antiderivative (they sit where the fuzz has the most gain).
struct AdaaDeadFuzz {
    double x1 = 0, h1 = 0, G1 = -1, t1 = -1;
    bool primed = false;
    void reset() { primed = false; }
    static inline double H(double x, double G, double t) {
        const double c0 = (double)tanhR(0.25f);   // exactly the fuzz bias, so the dead zone is silent
        const double F0 = AdaaTanhR::F(0.25);
        if (x > t) return c0 * t + (AdaaTanhR::F(G * (x - t) + 0.25) - F0) / G;
        if (x < -t) return -c0 * t + (AdaaTanhR::F(G * (x + t) + 0.25) - F0) / G;
        return c0 * x;
    }
    inline float process(float xf, float Gf, float tf) {
        const double x = xf, G = Gf, t = tf;
        if (!primed || G != G1 || t != t1) { if (!primed) x1 = x; h1 = H(x1, G, t); G1 = G; t1 = t; primed = true; }
        const double hx = H(x, G, t), d = x - x1;
        float y;
        if (d > 1e-5 || d < -1e-5) y = (float)((hx - h1) / d);
        else { const double xm = 0.5 * (x + x1); const double dz = xm > t ? xm - t : (xm < -t ? xm + t : 0.0); y = tanhR((float)(G * dz + 0.25)); }
        x1 = x; h1 = hx;
        return y;
    }
};

// first-order ADAA of the period-4 triangle fold T(u) (T(u) = u for |u| <= 1)
struct AdaaFold {
    double x1 = 0, f1 = 0;
    bool primed = false;
    void reset() { primed = false; }
    static inline double T(double u) {
        double w = std::fmod(u + 1.0, 4.0); if (w < 0) w += 4.0;
        return 1.0 - std::fabs(w - 2.0);
    }
    static inline double F(double u) {   // antiderivative, periodic and continuous
        double w = std::fmod(u + 1.0, 4.0); if (w < 0) w += 4.0;
        return w < 2.0 ? 0.5 * w * w - w : 3.0 * w - 0.5 * w * w - 4.0;
    }
    inline float process(float xf) {
        const double x = xf, fx = F(x);
        if (!primed) { primed = true; x1 = x; f1 = fx; return (float)T(x); }
        const double d = x - x1;
        const float y = (d > 1e-5 || d < -1e-5) ? (float)((fx - f1) / d) : (float)T(0.5 * (x + x1));
        x1 = x; f1 = fx;
        return y;
    }
};

// 6-stage phaser (one channel)
struct Phaser {
    float x1[6] = {}, y1[6] = {}, last = 0;
    void reset() { for (int i = 0; i < 6; ++i) x1[i] = y1[i] = 0; last = 0; }
    inline float process(float x, float a, float fb) {
        float v = x + fb * last;
        for (int i = 0; i < 6; ++i) {
            const float y = a * v + x1[i] - a * y1[i];
            x1[i] = v; y1[i] = synth::flushDenorm(y);
            v = y;
        }
        last = v;
        return 0.5f * (x + v);
    }
};

// Dispersion: a chain of first-order allpasses (speaker-like group delay). A steep low cut turns
// a fuzzed near-square into one spike per cycle; this smears the spike into a short chirp, which
// lowers the crest factor without touching the magnitude spectrum.
struct Disperser {
    static constexpr int kN = 12;        // 4 sections each at three break frequencies (a chirp)
    float x1[kN] = {}, y1[kN] = {};
    float a[kN] = {};
    void reset() { for (int i = 0; i < kN; ++i) x1[i] = y1[i] = 0; }
    inline float process(float x) {
        for (int i = 0; i < kN; ++i) {
            const float y = a[i] * x + x1[i] - a[i] * y1[i];
            x1[i] = x; y1[i] = synth::flushDenorm(y);
            x = y;
        }
        return x;
    }
};

// Spring tank: cascade of stretched first-order allpasses (Valimaki/Parker/Abel) inside a
// delay loop with damping. The dispersion gives the "boing" chirp.
class SpringTank {
public:
    static constexpr int kSections = 60;
    void prepare(double fs, float loopMs);
    void reset();
    inline float process(float x);
private:
    int K_ = 5, pos_ = 0;
    std::vector<float> ap_;   // kSections * K_
    synth::DelayLine loop_;
    int loopLen_ = 1600;
    synth::OnePole lp_, hp_, hp2_;
    float fbState_ = 0;
};

// Pulser: a monostable retriggered by the input waveform (fixed-width pulse, band-limited edges),
// run inside the 4x section. Output is delayed by one (oversampled) sample for the 2-point BLEP.
struct Pulser {
    float xPrev = 0, env = 0;
    bool high = false;
    double tHigh = 0;            // samples left in the high state (fractional)
    float naivePrev = -1, corrPrev = 0;
    void reset() { xPrev = 0; env = 0; high = false; tHigh = 0; naivePrev = -1; corrPrev = 0; }
};

// The per-voice pre-drive: ADAA tanh at 2x. (At 1x it was the plugin's main source of aliasing:
// up to 18 dB into a tanh, before 40 dB of fuzz lifts whatever folded back.)
struct PreDrive {
    synth::Halfband2x<6> up{0.06}, down{0.06};
    AdaaTanhR sat;
    void reset() { up.reset(); down.reset(); sat.reset(); }
    inline float process(float x) {
        float a, b;
        up.up(x, a, b);
        a = sat.process(a); b = sat.process(b);
        return down.down(a, b);
    }
};

// ---------------------------------------------------------------- voice
struct OscState {
    synth::BlepOsc blep;
    float ph = 0, mph = 0, y1 = 0, y2 = 0;
};

// control values of one voice for the current 16-sample chunk (a chunk may be rendered in several
// parts when the host's blocks end inside it, so everything it needs is kept here)
struct VoiceCtl {
    float lv = 0, lm = 1, f = 130.8f, fenvL = 0;
    int nu = 1, nu2 = 1;
    float dt1[2][7] = {}, pan1L[7] = {}, pan1R[7] = {}, dt2[2][3] = {}, pan2L[3] = {}, pan2R[3] = {};   // [take]
    float g1 = 1, g2 = 0, dblW = 0;
    float shW[8] = {}, shD[8] = {}, shB = 1;   // SHEPARD partial weights, increments, tuning of the second take
    float preG = 0, preMk = 1;
    float gs = 0, ks = 0;                // filter coefficient ramps
    float ga = 0, gb = 0, gc = 0, gl = 0, k = 1, da = 1, db = 1, dc = 1, dl = 1, gn = 1;   // FORMANT
    float sa = 0, sb = 0, subG = 0, dSub = 0, vg = 0;
};

struct Voice {
    bool active = false;
    int note = 60;
    float vel = 0.8f, velGain = 1.0f;
    float pitch = 60, target = 60;   // semitones (glide)
    bool glide = false;
    float age = 0;                    // seconds since note start (pitch env, lfo fade)
    float penvProg = 0;               // pitch envelope progress 0..1 (after the hold)
    synth::Adsr aenv, fenv;
    OscState o1[7], o2[3];
    OscState o1b[7], o2b[3];          // DOUBLE: the second take (right side)
    bool dblOn = false;
    bool fresh = false;               // started since the last chunk
    VoiceCtl k;
    float shep[8] = {}, shepB[8] = {};   // Shepard partials (B: the second take of DOUBLE)
    float subPh = 0;
    NlSvf fl[2], fl2[2], fmA[2], fmB[2], fmC[2], fmLp[2];
    synth::OnePole post[2];
    NlSvf nzF[2], nzFb[2];
    float gatePh[2] = {0, 0}, gateV[2] = {0, 0};
    PreDrive pre[2];
    synth::Lfo lfo;
    float lfoMul = 1;                 // velocity -> LFO rate
    float stepV = 0;                  // STEP16 value (slewed)
    float lastLfo = 0;                // LFO1 value of the last chunk (global destinations)
    float fCur = 130.8f;              // current pitch in Hz (feedback resonator tuning)
    synth::AnalogDrift drift, drift2;   // drift2: second take of DOUBLE
    synth::Rng rng;
    float gPrev = 0.1f, kPrev = 1.0f;   // interpolated filter coefficients
    bool gInit = false;
    float env1 = 0, env2 = 0;            // declicked amp envelope
    float tone[2] = {0, 0};              // TONE tilt state (filterless patches)
    float blendBias = 0.5f;
    float level = 0;
    float envOff = 1;                    // declicked envelope level at note-off (post-chain release VCA)
    float velPost = 1;                   // post-chain velocity gain (0 dB at velocity 100)
};

// macro values (normalized 0..1), index = parameter index
enum Knob { K_TONE, K_DRIVE, K_GRIT, K_MOTION, K_SUB, K_ATTACK, K_RELEASE, K_CHOP, K_SPACE, K_VOLUME, K_PATCH,
            K_DOUBLE, K_PUNCH, K_CAB, kNumKnobs };

// shared knob mappings (used by the engine and by the parameter display)
float attackSec(const Patch& p, float v);
float releaseSec(const Patch& p, float v);
float laneDriveDb(float patchDb, float v);
int chopIndex(float v);              // 0 = off .. 7
float chopBeats(int idx);            // step length in quarter notes
float volumeGain(float v);
float subDbFor(const Patch& p, float v, bool& on);
float spaceScale(const Patch& p, float v);   // send multiplier (1 at the patch default)
bool isStutterPatch(const Patch& p);
int patchForParam(float v);          // Patch parameter (0..1) -> patch index
float paramForPatch(int idx);        // and back
enum CabType { CAB_PATCH, CAB_OFF, CAB_MODERN, CAB_DARK, CAB_OPEN, CAB_BASS, CAB_RADIO, kNumCabs };
int cabIndex(float v);               // Cab parameter -> CabType
bool hasOwnFx(const Patch& p);       // the patch has echo / reverb of its own (SPACE scales it)
bool hasMotion(const Patch& p);      // something for MOTION to scale below its centre
float rotTableValue(int table, int code);    // ROT table shaper (code 0..255) -> -1..1

// A miked speaker cabinet: broad resonances plus the break-up peaks and notches of the cones.
struct CabModel {
    static constexpr int kMax = 10;
    int type = CAB_PATCH, n = 0;
    float gain = 1;
    Biquad bq[2][kMax];
    void set(int type, double fs);
    void reset() { for (auto& c : bq) for (auto& b : c) b.reset(); }
    inline float process(int ch, float x) { for (int i = 0; i < n; ++i) x = bq[ch][i].process(x); return x * gain; }
};

class Engine {
public:
    static constexpr int kVoices = 8;
    static constexpr int kChunk = 16;
    static constexpr int kTails = 8;     // spare slots that fade out stolen voices (a full chord can be stolen at once)
    static constexpr int kUniBudget = 24;   // unison copies x voices

    Engine();
    void prepare(double fs, int maxBlock);
    void reset();
    // apply the given parameter values immediately (patch switch without fade, smoothers snapped);
    // used on reset/prepare when nothing is sounding
    void sync(const float* macros);
    // macros = the parameter values. Output is written to L/R (stereo).
    void process(float* L, float* R, int n, const MidiEvent* ev, int numEv, const Transport& tr, const float* macros);
    double sampleRate() const { return fs_; }

    // ---- GUI feed (lock-free; written by the audio thread)
    static constexpr int kScope = 4096;
    std::atomic<float> scope[kScope] = {};   // mono output, decimated to scopeRate()
    std::atomic<int> scopePos{0};
    double scopeRate() const { return fs_ / (double)scopeDiv_; }   // 44.1 .. 88.2 kHz whatever the host rate
    std::atomic<int> voicesActive{0};
    std::atomic<float> compDb{0}, outPeak{0}, chopGate{1};
    std::atomic<int> enginePatch{0};
    std::atomic<int> noteCount{0};           // note-ons so far; noteVel / noteHz belong to the newest
    std::atomic<float> noteVel{0}, noteHz{110}, wheel{0};
    std::atomic<float> howlPeak{0}, limitDb{0};   // feedback at the output, limiter gain reduction: peaks that fall within ~0.1 s
    std::atomic<int> stepChop{0}, stepStutter{0}, stepPedal{0}, stepVowel{0};   // where the 16-step patterns are

    // ---- test hooks
    bool testNoDrift = false;     // disable analog drift + unison detune (pitch tests)
    float testShaperPeak = 0;     // max |x| at the shaper input (after trim, pre-HPF and hump)
    float testHowlPeak = 0;       // max |howl loop state|
    float testHowlGain = 0;       // current howl loop gain
    double testStutterMaxBack = 0;   // furthest stutter read position behind the write head (samples)
    int testStutterSeams = 0;     // stutter crossfades started
    double testStagePk[5] = {}, testStageSq[5] = {}; long long testStageN = 0;   // crest probes
    double testLimGrSum = 0; long long testLimN = 0; float testLimGrMax = 0;   // output limiter gain reduction (dB)
    void forcePatch(int idx);     // immediately switch (tests; idx may be the hidden debug patch)
    void testSetPatch(const Patch& p);   // run an arbitrary patch (tests: single engine blocks)
    int currentPatch() const { return patchIdx_; }
    float lastBlend() const { return blend_.cur; }
    int unisonFor(const Patch& p, int osc) const;   // effective unison copies (budget rule applied)

private:
    double fs_ = 48000;
    float invFs_ = 1.0f / 48000.0f;
    int patchIdx_ = 0;
    const Patch* P_ = nullptr;
    Patch testPatch_;
    Voice v_[kVoices + kTails];
    synth::VoiceAllocator<kVoices> alloc_;
    synth::VoiceEvent evBuf_[kVoices * 2];

    // performance state
    float bend_ = 0, bendTarget_ = 0, mw_ = 0, mwTarget_ = 0;
    int lastNote_ = 48;
    float lastNoteHz_ = 130.8f, lastVel_ = 0.79f, keyHz_ = 130.8f;
    bool pedal_ = false;
    int evPos_ = 0;                      // position of the event being handled in the block

    // 16-sample control chunks. They restart at every event and otherwise run on across the host's
    // blocks, so the block size does not change the sound.
    int chunkPos_ = 0;                   // samples of the current chunk rendered so far
    int prevLen_ = kChunk;               // rendered length of the chunk before (= how far the controls advance)
    bool chunkIdle_ = false;
    int active_ = 0;

    // tempo
    double ppq_ = 0, ppqChunk_ = 0, bpm_ = 120;
    bool playing_ = false;
    float shepPhase_ = 0, phPhase_ = 0;

    // knobs
    // (DOUBLE: its amount, see doubleAmount)
    float knobRaw_[kNumKnobs] = {0.5f, 0.5f, 0.5f, 0.5f, 0.0f, 0.5f, 0.5f, 0.0f, 0.35f, 0.75f, 0.0f, 0.0f, 0.0f, 0.0f};
    synth::Smoother knob_[kNumKnobs];    // (CHOP, PATCH and CAB are stepped and not smoothed)
    synth::Smoother volume_, blend_;
    float blendBase_ = 0.5f;             // voice-weighted lane blend before the mod wheel
    float post_ = 1, postTarget_ = 1, postCoef_ = 0.02f;   // post-chain VCA (velocity + release)
    float amLfo_ = 1, amCur_ = 1;        // global LFO1 amplitude modulation (post-chain): target, running value
    float lfoGlobal_ = 0;                // LFO1 value of the newest voice (global destinations)
    AdaaTanhR adA_[2], adB_[2];
    AdaaRect adR_[2];
    AdaaDeadFuzz adS_[2];
    AdaaFold adF_[2];
    Pulser puls_[2];
    float starveN_ = 0, starveNs_ = 0;   // 60 Hz low-passed noise (STARVE threshold jitter)
    float starveMk_ = 1;                 // its make-up (same depth at every sample rate)
    synth::Rng starveRng_{0x57A2Eu};
    float laneEnv_[2] = {0, 0};          // input envelope inside the 4x section (STARVE / PULSER)
    synth::OnePole crushLp_[2], crush2Lp_[2];   // tame the crusher images (wet path only)
    float crushLpHz_ = -1, crush2LpHz_ = -1;
    float rotPos_ = 0;                   // ROT morph position (smoothed)
    float limEnv_ = 0, limAtk_ = 0.1f, limRel_ = 0.0003f;   // output peak limiter
    float lastAtk_ = -1, lastRel_ = -1, lastFdec_ = -1;
    float lfoBeatsCur_ = 0, lfoHzCur_ = 1, rt60Cur_ = 2;
    bool hasPmod_ = false;
    float pmSmooth_ = 0;                 // slewed PMOD value (SEQ steps)
    float rampT_ = 0; bool rampRun_ = false;   // PMOD RAMP (one-shot riser)

    // global modulation + hum generator
    synth::Lfo pmod_;
    synth::Rng nzRng_{0x51ED27u};
    float humPh_ = 0, humGate_ = 0.5f, humGateT_ = 0.5f, crackleHp_ = 0, crackleX1_ = 0;
    int humGateCnt_ = 0;
    float humGateK_ = 0.004f, crackleK_ = 0.77f;
    synth::Svf humBp_;
    synth::Noise humPink_;
    float hum_[kChunk] = {};

    // chain
    Biquad preHp_[2], hump_[2], eqHp_[2], eqDip_[2], eqShelf_[2], lowShelf_[2], postHp_[2], postHp2_[2], sideHp_, sideHp2_, wah_[2], plateHp_[2], toneShelf_[2];
    Biquad dblLow_[2], dblHigh_[2][2];   // DOUBLE: 3rd-order split at 280 Hz (low end = first take)
    bool dblSplit_ = false;
    synth::OnePole warmB_[2];
    float declickCoef_ = 0.08f;
    float shelfDbCur_ = -99;
    synth::Oversampler<4> osUp_[2], osA_[2], osB_[2];
    synth::DcBlocker dcA_[2], dcB_[2], dcOut_[2];
    synth::BitCrusher crush_[2], crush2_[2];
    Phaser phaser_[2];
    Disperser disp_[2];
    AdaaTanhR ampSat_[2];               // "power amp" soft clip after the post-HPF (rounds the edge spikes)
    synth::CabinetEq cab_[2];
    float compDet_ = 0, compGainDb_ = 0, compGain_ = 1, compQuietT_ = 1;   // compGain_: running gain
    float chopGate_ = 1;
    synth::StereoDelay echo_;
    synth::OnePole echoLp_[2], echoHp_[2];
    SpringTank spring_[2];
    synth::Reverb plate_;
    float wowPh_ = 0;
    // The effects are switched by their input: while a line may still hold audio it keeps running, so
    // SPACE going down lets the tail ring out and SPACE coming back never replays old audio.
    float echoS_ = -1, springS_ = -1, plateS_ = -1;   // smoothed sends (-1: snap to the target)
    int echoHold_ = 0, springHold_ = 0, plateHold_ = 0;   // samples until the line has decayed below -120 dB
    int echoTail_ = 0, springTail_ = 0, plateTail_ = 0;   // full length of that decay
    float echoSec_ = 0.3f, echoBeatsCur_ = 0.75f;
    int scopeW_ = 0, scopeDiv_ = 1, scopeN_ = 0;
    float scopeAcc_ = 0;
    bool nanFlag_ = false;
    float tapHowl_ = 0, tapLim_ = 0;     // GUI peaks, see howlPeak / limitDb
    // set once a large buffer has been written since the last clearFx(): a patch switch only clears
    // what was used (zeroing the echo / plate / feedback lines every time overran the block at 192 kHz)
    bool echoDirty_ = true, springDirty_ = true, plateDirty_ = true, fbrDirty_ = true;

    // feedback resonator (comb insert / howl loop)
    std::vector<float> fbrBuf_[2];
    int fbrMask_ = 0, fbrW_ = 0;         // fbrW_ stays in [0, fbrMask_]
    float fbrDelay_[2] = {100, 100};     // current (slewed) delay in samples
    float fbrEnv_ = 0;                   // input peak follower
    synth::OnePole fbrLp_[2];
    NlSvf howlBp_[2];
    float howlState_[2] = {0, 0};
    float howlGate_ = 1;                 // safety: ramps to 0 after long idle
    float idleSec_ = 0;                  // seconds since the last voice stopped
    float fbrHzCur_ = 130.8f;            // smoothed tuning
    float fbrDampCur_ = -1;

    // stutter
    std::vector<float> stBuf_[2];
    int stMask_ = 0, stW_ = 0;           // write index (monotonic counter masked on access)
    long long stWrite_ = 0;              // never rewound: clearFx() moves stValidFrom_ instead of zeroing the ring
    long long stValidFrom_ = 0;          // ring slots written before this count read as silence
    long long stSoundFrom_ = 0;          // write count at the last note that started from silence
    int stStep_ = -1;
    struct StReader { double pos = 0; double start = 0; float rate = 1; bool rev = false; bool on = false; double len = 0; double ph = 0; };
    StReader stCur_, stOld_;
    int stRep_ = 0;                      // repeat index within a step
    float stXf_ = 1, stXfStep_ = 0.02f;  // crossfade old -> current
    bool stActive_ = false;              // current step repeats
    synth::Rng stRng_{0x5713u};

    // switching (patch change / CC120)
    enum class Fade { None, Out, In };
    Fade fade_ = Fade::None;
    float fadeGain_ = 1, fadeStep_ = 0;
    int pendingPatch_ = -1;
    bool pendingPanic_ = false;
    int quietCount_ = 0;
    bool idle_ = false;

    // PUNCH: transient lift after the comp (triggered by the note) + a pick click into the lanes
    float punchEnv_ = 0, punchCur_ = 0, punchDec_ = 0.99f, punchAtk_ = 0.1f;
    float clickEnv_ = 0, clickPh_ = 0, clickDec_ = 0.98f, clickInc_ = 0;
    float clickEnvB_ = 0, clickPhB_ = 0;   // the second take's pick (DOUBLE): a little later and brighter
    int clickWaitB_ = 0;
    synth::Rng clickRng_{0xC11Cu};
    float clickHp_ = 0, clickX1_ = 0;

    // CAB: the model playing and the one fading out after a change
    CabModel cabM_[2];
    int cabCur_ = 0;
    float cabXf_ = 1;

    // per-sample coefficients that only depend on the sample rate
    float detCoef_ = 0.002f, envAtk_ = 0.02f, envRel_ = 0.0003f, sendK_ = 0.001f, laneAtk_ = 0.01f, laneRel_ = 0.0002f;

    // per-chunk derived control values
    struct Ctl {
        float motion = 1, toneOct = 0, toneFm = 1, toneFold = 1, toneFormant = 1, pmodVal = 0, cutMod = 0;
        float driveA = 1, driveB = 1, mkA = 1, mkB = 1, preGain = 0, preMk = 1, octMix = 0;
        float crushWet = 0, crushBits = 12, crushRate = 48000, addCrushWet = 0, addCrushBits = 10, addCrushRate = 4000;
        float noiseGain[2] = {0, 0}, snarlRes = 0;
        bool subOn = false; float subGain = 0;
        float phA[2] = {0, 0}, phFb = 0;
        float echoSend = 0, springSend = 0, plateSend = 0, echoSat = 1;
        int chopIdx = 0;
        float wahAmt = 0, toneMk = 1;
        // v2 blocks
        float inTrim = 1, driveMk = 1;
        float foldG = 4, starveS = 0, starveJit = 1, pulserMix = 0, pulserSamples = 150;
        float rotTarget = 0, rotMix = 0;
        float combFb = 0, combIe = 0, combMix = 0, combRatio = 1;
        float howlGmax = 1, howlH = 3, howlLevel = 0;
        float morphAdd = 0, demonAdd = 0, fmIdxAdd = 0;
        float stSliceBeats = 0.125f, stRevProb = 0, stStepBeats = 0.25f; bool stOn = false;
        float dbl = 0, dblMk = 1, dblSide = 1, punch = 0;
    } c_;
    // chain values of the current chunk
    struct Chain {
        float gStep = 0, amStep = 0, trim = 1, stepBeats = 0.25f;
        float fbrD[2] = {100, 100}, howlG = 0, howlGb = 0, howlKb = 1, howlDb = 1;
        bool gateOn = false, hasAm = false;
    } q_;

    void takeKnobs(const float* macros);
    void applyPatch(int idx);
    void setupPatch();
    void handleEvent(const MidiEvent& e);
    void applyVoiceEvents(int n);
    void startVoice(int vi, int note, float vel, bool legato);
    void controlUpdate(int adv);
    void voiceControl(Voice& v, int adv);
    void voiceAudio(Voice& v, int len, float* bL, float* bR, float* sub);
    void beginChunk();
    void renderPart(float* L, float* R, int len);
    void endChunk();
    void cutChunk() { if (chunkPos_ > 0) endChunk(); }
    inline float cabStage(int ch, float y);
    inline void scopePush(float y);
    void humChunk(int len);
    void clearFx();
    void killAllVoices();
    void retriggerHeld(const int* notes, const float* vels, int n);
    inline float laneA(int ch, const float* up, float* out4);
    inline float crushStage(int ch, float x, float kin);
    inline void stutter(float& l, float& r, double ppq, bool playing);
    inline float rot(float q) const;
};

} // namespace hf
