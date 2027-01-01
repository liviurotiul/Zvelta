#pragma once
// Kaleido DSP: zero-latency polyphonic pitch-shifting modulator with regeneration.
//
//  in L/R -- dry (untouched) ----------------------------------------------- x dry ---+
//    mono -- + fb -- [LO-FI 12-bit] -- RING -- voice P / voice S (2 grains each) ----  |
//            wet copy (L, + R when WIDE) -- [LO-FI S&H 32 kHz] -- band-limit -- TONE   |
//            -- HP 35 -- ceiling -- x wet ------------------------------------------- + -- x out
//    fb = g * clip( HP90( loopLP( wet L, pre-ceiling ) ) )
//
// Every engine / stereo switch is a short continuous crossfade, every ratio change only changes a
// phasor rate (never a read position), so nothing clicks. Latency 0: the dry path is bit-exact.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "dsp/filters.h"

namespace kal {

struct Settings {
    float pitchSt = -0.6f;   // shifted voice, semitones -12..+12
    float octave = 0.f;      // -1 (octave down only) .. 0 (off) .. +1 (octave up only)
    float warble = 0.25f;    // 0..1
    float magic = 0.1f;      // 0..1 (knob)
    bool hold = false;       // Magic Hold button
    float tracking = 0.6f;   // 0..1
    float toneHz = 1570.f;   // wet low-pass, <= 0 = open
    bool lofi = true;
    bool wide = true;
    float mix = 0.5f;        // 0..1
    float outGain = 1.f;     // linear
};

// pure mappings (shared by the core's display and the DSP)
double grainMs(double tracking);                 // W = 240 * (18/240)^t
double preLagMs(double tracking);                // 200 * (1-t)^2
double totalLagMs(double tracking);              // D0 + Lag + W/2 (what TRACKING shows)
void octaveGains(double o, double& P, double& S); // balance law (constant power applied separately)
double loopGain(double magic, double hold);      // g_off + hold * (g_on - g_off)

constexpr double kD0Ms = 1.5;
constexpr int kHist = 256;   // wet history for the GUI (decimated)

class Kaleido {
public:
    Kaleido() { for (auto& h : guiHist) h.store(0.f, std::memory_order_relaxed); }
    void prepare(double fs, int maxBlock);
    void reset();
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s);
    int tailSamples() const;
    double sampleRate() const { return fs_; }
    size_t ringSize() const { return ring_.size(); }

    // ---- GUI (written once per block, read by the editor; never blocks)
    std::atomic<float> guiPrimarySt{0.f};   // primary voice incl. warble, semitones re dry
    std::atomic<float> guiOctaveSt{0.f};    // octave voice (re dry); meaningful if guiOctaveLevel > 0
    std::atomic<float> guiPrimaryLevel{1.f}, guiOctaveLevel{0.f}; // balance gains 0..1
    std::atomic<float> guiInput{0.f};       // input RMS (linear)
    std::atomic<float> guiLoopGain{0.f};    // g
    std::atomic<float> guiLoopLevel{0.f};   // what the loop feeds back, RMS (linear)
    std::atomic<float> guiLagMs{0.f};       // real mean delay of the effect (low notes need longer grains)
    std::atomic<float> guiWarblePhase{0.f}; // radians
    std::atomic<int> guiHistWrite{0};
    std::atomic<float> guiHist[kHist];      // wet L, one value per 8 samples

    // ---- test hooks
    double loopPeak = 0.0;      // max |clipped loop signal| since the last reset (before x g)
    int resets = 0;             // NaN/Inf recoveries
    int reseats = 0;            // geometry crossfades (big TRACKING / grain-floor jumps)
    bool forceNoAlign = false;  // disable splice alignment (A/B tests)
    double inputPeriodMs() const { return perHold_ / fs_ * 1000.0; } // held low-note period (0 = none)
    void poisonForTest() { post_[0].tone.ic1 = NAN; } // drives the internal NaN recovery path

    static constexpr int kBlep = 8;         // LO-FI away from 48 kHz: band-limited steps of the 32 kHz sample-and-hold

private:
    struct Shifter {
        double phi = 0.0;        // grain phasor 0..1
        double delta[2] = {0, 0};// per-grain splice offset (samples), chosen at the grain's wrap
        double W = 0.0;          // smoothed grain length (samples)
        double extra = 0.0;      // fixed extra delay (samples): WIDE side copy +7 ms
        double c01 = 0, e0 = 0, e1 = 0; // smoothed grain cross / self products (crossfade coherence)
        double comp = 1.0;       // 1 / sqrt(crossfade power gain): restores the level the splice loses
        void clear() { phi = 0.0; delta[0] = delta[1] = 0.0; c01 = e0 = e1 = 0.0; comp = 1.0; }
    };
    struct Post {                // wet post chain for one voice copy
        double hold = 0.0;       // S&H value
        double x[kBlep] = {};    // recent input (to read it at the exact tick)
        double corr[16] = {};    // pending band-limited step corrections
        double held[kBlep] = {}; // held values on their way out (the correction needs the future)
        dsp::SVF blA;            // clean band-limit: 2-pole 16 kHz
        dsp::SVF blB[4];         // lo-fi band-limit: 8-pole Butterworth 11 kHz
        dsp::SVF tone, hp;
        bool aOn = true, bOn = true;
        void reset() {
            hold = 0;
            for (double& v : x) v = 0;
            for (double& v : corr) v = 0;
            for (double& v : held) v = 0;
            blA.reset();
            for (auto& f : blB) f.reset();
            tone.reset(); hp.reset();
        }
    };

    double fs_ = 48000.0;
    bool native_ = true;         // 48 kHz: the sample-and-hold runs on the sample grid, as in 1.0.0
    std::vector<float> ring_, dring_;
    uint32_t mask_ = 0, dmask_ = 0;
    uint32_t w_ = 0, dw_ = 0;    // write indices (wrap via masks)
    float dacc_ = 0.f;
    int dec_ = 4;                // decimation of the splice-search ring (~12 kHz)
    int dcount_ = 0;
    double maxDelay_ = 0.0, minDelay_ = 0.0;

    Shifter sh_[4];              // 0 P-M, 1 S-M, 2 P-side, 3 S-side
    Shifter old_[4];             // previous geometry while a re-seat crossfade runs
    double oldBase_ = 0.0, xf_ = 1.0, xfStep_ = 0.0; // re-seat crossfade (xf_ 0 -> 1)
    Post post_[2];               // 0 main copy, 1 side copy
    // low-note period tracker (input, ~4 kHz): grains never get shorter than a few periods
    dsp::SVF pdA_, pdB_;
    float pbuf_[512] = {};
    uint32_t pw_ = 0;
    int pdec_ = 12, pcount_ = 0, phop_ = 0;
    double perHold_ = 0.0, perRel_ = 0.0; // held period (samples at fs), release per hop
    double wMax_ = 0.0, cRho_ = 0.0;
    double lastTone_ = -1, lastLam_ = -1, lastH_ = -1; // coefficients only when these move
    dsp::SVF loopLP_, loopHP_;
    double dcX_ = 0, dcY_ = 0, dcA_ = 0;
    double sah_ = 0.0;           // S&H phase accumulator (shared)
    double sahT_[2] = {0, 0};    // away from 48 kHz: times since this sample's ticks
    int sahN_ = 0, blepPos_ = 0;

    // smoothed controls
    double st_ = 0, oct_ = 0, dryG_ = 1, wetG_ = 0, outG_ = 1, lag_ = 0, h_ = 0, k_ = 0, lam_ = 0, sig_ = 0;
    double tone_ = 18000, warb_ = 0;
    double cSt_ = 0, cFast_ = 0, cW_ = 0, cLag_ = 0, cH_ = 0, cTone_ = 0, cK_ = 0;
    bool first_ = true;
    int rOffCount_ = 0;          // samples the side copies keep running after WIDE went off
    int coefCount_ = 0;
    double env2_ = 0, envA_ = 0, envR_ = 0;
    double lagSeen_ = -1;        // mean delay (samples), for the display
    // warble: quadrature oscillator + smoothed value noise; unison chorus oscillator
    double wc_ = 1, ws_ = 0, nPhase_ = 0, nA_ = 0, nB_ = 0;
    double cc_ = 1, cs_ = 0;
    uint32_t rng_ = 0x9E3779B9u;
    double rBaseSt_ = 1e9, rBase_ = 1.0; // cached 2^(st/12)
    double sideNormSig_ = -1, sideNorm_ = 1;
    int histCount_ = 0;
    float histAcc_ = 0.f;
    std::atomic<int> tail_{48000}; // samples, recomputed every block (read by the host thread)

    double readHermite(double pos) const;
    double readLinear(double pos) const;
    double tickShifter(Shifter& s, double r, double Wtarget, double base, double lam, int align);
    void detectPeriod();
    double alignGrain(const Shifter& s, int k, double base, int step);
    double grainDelay(const Shifter& s, int k, double base) const;
    double runPost(Post& p, double x, bool sahTick, double lam);
    double holdExact(Post& p, double x);
    void updateCoefs(double h);
    float nextRand();
};

} // namespace kal
