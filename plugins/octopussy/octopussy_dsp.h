#pragma once
// Octopussy DSP: polyphonic octave-down (-1 / -2) with a fixed lookahead.
//
//  input -> mid (and side with STEREO) -> [decimate above 80 kHz] -> history ring -+
//    |                                    |                                         |
//    |                                    +-> onset detector (octopussy_onset.h):   |
//    +-> gate envelope                        knows every attack before it is output|
//                                                                                   v
//  frames (100 ms Hann, onset-segmented) -> FFT (+derivative window FFT) -> peaks + exact
//  instantaneous frequency -> per-peak region shift down by DROP (octave: f/2) and an octave more with identity phase locking
//  -> formant correction -> IFFT -> overlap-add (weight normalised)
//    -> [interpolate] -> attack fade / pre-onset cut / gate / low cut / GRIT / tone LP
//    -> + dry(delayed) + pick transient
//
// Two clocks: the host sample counter t_ (dry path, gate, output stage) and the engine counter tb_ (analysis, frames,
// onsets). They are the same up to 80 kHz; above, the engine runs at a half / quarter / eighth of the host rate.
// Latency is fixed (150 ms) and identical in every quality mode and at every rate.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "dsp/fft.h"
#include "dsp/filters.h"
#include "octopussy_blocks.h"
#include "octopussy_onset.h"

namespace octo {

constexpr int kSpecCols = 160;          // GUI spectrum: 16 columns per octave from 20 Hz to 20 kHz
constexpr double kLatencySec = 0.150;

// Pitch ratio of the first voice; exactly 0.5 for an octave, the sound of v1.1.
inline double dropRatio(int semis) { return semis == 12 ? 0.5 : std::exp2(-semis / 12.0); }

struct Settings {
    float dry = 0.f, oct1 = 1.f, oct2 = 0.f; // linear gains
    float toneHz = 0.f;                      // <= 0: open
    float formant = 0.6f;                    // 0..1
    float attack = 0.3f;                     // 0..1
    float glide = 0.1f;                      // 0..1
    float gateDb = -70.f;                    // <= -90: off
    bool hq = false;                         // resolved quality (auto already applied)
    float outGain = 1.f;
    // v1.2; the defaults are the sound of v1.1
    float grit = 0.f;                        // 0..1, distortion of the two voices
    float lowCutHz = 15.f;                   // high-pass on the two voices
    bool stereo = false;                     // octave of the side signal too (same shifts as the mid)
    int drop = 12;                           // semitones from the input to the first voice, 1..12; the second is an octave lower
};

// One analysis/synthesis configuration (Mix or HQ).
struct EngineConfig {
    double windowSec;
    int overlap;
    int zeroPad;      // FFT size = nextpow2(window) * zeroPad
    bool refined;     // valley region bounds + stricter peak matching
};

class Octopussy {
public:
    void prepare(double fs, int maxBlock);
    void reset();
    int latency() const { return L_; }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s);

    // ---- GUI feed (written by audio thread)
    std::atomic<float> spectrum[kSpecCols]; // input spectrum, dBFS-ish (-180 = silence)
    std::atomic<int> specSeq{0};        // counts spectrum updates: unchanged = no audio is running
    std::atomic<int> onsetCounter{0};
    std::atomic<bool> runningHQ{false};
    std::atomic<float> gateOpen{1.f};   // 0 = the gate mutes the octave .. 1
    std::atomic<float> strongestHz{0.f};// strongest partial of the input (0 = silence)
    std::atomic<float> octavePeak{0.f}; // peak of the two voices at the output in the last block (linear)
    std::atomic<float> inLevel{0.f};    // input peak envelope, the one the gate listens to (linear, 60 ms release)
    std::atomic<float> outLevel{0.f};   // output peak, falls over 100 ms (linear)
    std::atomic<int> overs{0};          // blocks whose output went over 0 dBFS

    Octopussy() { for (auto& v : spectrum) v.store(-180.f, std::memory_order_relaxed); }

    // ---- test hooks
    double ratioOverride = 0.0; // >0: octave -1 uses this ratio (1.0 = identity / null test)
    bool lockPhaseToAnalysis = false; // th = analysis phase (null test of OLA/segmentation)
    double percAccent = 0.7;           // how much harder a short hit starts (0 = like any note), see process()
    double debugPeakW = 0.0;           // frequency of the strongest peak in the last frame
    double debugPhaseErr = 0.0;        // (propagated - analysis) phase of strongest peak, octave 1
    int debugTransforms = 0;           // FFTs run so far
    int onsetsDetected() const { return onsetTotal_; }
    int onsetCount() const { return onsetWrite_; }               // since the last reset()
    int64_t onsetTime(int j) const { return onsets_[j % kOnsetRing] * D_; } // input sample index

private:
    struct Peak {
        int k, lo, hi;
        double w;          // source instantaneous freq (rad/sample)
        double th[2];      // output phase per octave
        double wt[2];      // output freq per octave
        int ref;           // phase reference: 0 mid, 1 side
    };
    struct Move {          // one peak region on its way to an octave
        int lo, hi, shift, octave;
        double c, s;       // rotation x formant gain
    };
    struct Engine {
        EngineConfig cfg;
        int Nw = 0, hop = 0, nfft = 0, half = 0;
        dsp::FFT fft;
        std::vector<float> win, dwin, wm, dwm;
        std::vector<dsp::Cf> buf;
        std::vector<dsp::Cf> A, S;       // spectra of mid and side
        std::vector<float> mag, ifr, env;
        std::vector<double> prefix;
        std::vector<Peak> cur, prev;
        std::vector<Move> rot;
        int col[kSpecCols + 1] = {};         // first FFT bin of each display column
        std::vector<float> acc1, acc2, wsum; // rings indexed by engine sample time
        std::vector<float> sacc1, sacc2;     // the same for the side signal
        int64_t prevSeg = INT64_MIN;
        double nominalW = 1.0;
        // frame scheduling: frame centres follow a hop grid that is re-anchored 2 ms after every
        // onset, so each attack is analysed the same way wherever it falls (spacing may be irregular)
        int64_t nextCentre = 0;               // centre of the next frame to analyse
        int64_t lastCentre = INT64_MIN / 2;   // centre of the frame whose peaks are in prev (phase)
        int64_t lastAnalysed = INT64_MIN / 2; // centre of the newest analysed frame
        // one frame is spread over stages to avoid CPU spikes: analysis / synthesis / IFFT + OLA, and with STEREO
        // the transforms of the side signal in stages of their own
        enum Stage { Idle, SideAnalysed, Analysed, Synthesised, MidDone };
        Stage stage = Idle;                   // what has been done
        int64_t stageDue = 0, fT0 = 0, fCenter = 0, fStart = 0;
        bool fSegmented = false, fFormant = false, fPhaseReset = false, fSide = false, fSilent = false;
    };

    double fs_ = 48000.0;          // host rate
    int L_ = 7200;                 // latency in host samples
    int D_ = 1;                    // host rate / engine rate
    double fb_ = 48000.0;          // engine rate
    int wait_ = 1344;              // engine samples between the end of a frame and its analysis
    int Lb_ = 7200;                // engine sample read out = newest engine sample - Lb_
    int ringSize_ = 0, ringMask_ = 0; // engine rings
    int hostMask_ = 0;             // host-rate rings
    int64_t t_ = 0;                // host sample counter
    int64_t tb_ = 0;               // engine sample counter
    Engine mix_, hq_;
    Engine* active_ = nullptr;

    std::vector<float> hist_, histS_; // analysis input: mid, side
    int64_t lastLoud_ = 0, lastLoudS_ = 0; // newest engine sample that is not silence
    std::vector<uint8_t> dropHist_;   // DROP when each engine sample came in: a new value starts with the note it was set for
    std::vector<double> energyHist_;  // running sum of the input energy, see percussive()
    double energy_ = 0;
    std::vector<float> dryL_, dryR_;
    std::vector<float> gateEnv_;

    // rate conversion (D_ > 1)
    int decHalf_ = 0, upHalf_ = 0; // host samples / engine samples on each side of the filter centre
    Decimator decM_, decS_;
    std::vector<float> upTaps_;    // interpolator, host rate
    static constexpr int kUpRing = 64;
    float up_[4][kUpRing] = {};    // engine output: mid -1, mid -2, side -1, side -2

    // onsets (sorted, absolute times)
    static constexpr int kOnsetRing = 512;
    int64_t onsets_[kOnsetRing];
    float ringing_[kOnsetRing];    // 0..1: how loud the note before still was
    int onsetWrite_ = 0;           // total written
    int onsetRead_ = 0;            // first onset > output time
    int onsetTotal_ = 0;
    uint8_t second_[kOnsetRing];   // 1: v1.1 did not find this start, see settleOnsets()
    int onsetSettled_ = 0;

    OnsetDetector detector_;
    LevelStarts levelStarts_;      // the starts v1.1 would have found
    dsp::SVF inHp_, inHpS_;
    double gEnv_ = 0;
    float outEnv_ = 0;             // for outLevel

    // output stage
    dsp::SVF toneLp_, subHp_, trHpL_, trHpR_;
    dsp::SVF toneLpS_, subHpS_, sideHp_; // side signal
    OctaveGrit gritL_, gritR_;
    double gritAmt_ = 0, cutLog_ = 0;
    int sideHold_ = 0;             // host samples for which the side path keeps running
    bool sideOn_ = false;
    double toneLog_ = 0;           // smoothed log cutoff of the Tone low-pass
    bool toneWarm_ = false;        // tone low-pass running since the last reset (also while OPEN)
    int toneTick_ = 0;
    bool needReset_ = false;       // non-finite output: reset at the end of the block
    double gateGain_ = 0;
    // the fade-in that runs: of the newest start, or of the one before it when the newest is a second start
    int64_t noteStart_ = 0;        // host samples
    double noteRinging_ = 0, notePerc_ = 0; // perc: 0..1, it is a short hit
    dsp::Smoothed sDry_, sO1_, sO2_, sOut_;
    double smoothC_ = 0;
    bool firstBlock_ = true;
    Settings cur_;

    void setupEngine(Engine& e, const EngineConfig& c);
    void resetEngine(Engine& e);
    void beginFrame(Engine& e, int64_t tEnd);
    void transform(Engine& e, const std::vector<float>& h);
    void analyseSide(Engine& e);
    void analyseFrame(Engine& e);
    void synthFrame(Engine& e);
    void applyMoves(Engine& e, const dsp::Cf* spec);
    void olaFrame(Engine& e);
    void olaSide(Engine& e);
    void nextStage(Engine& e);
    void finishFrame(Engine& e);                // run any pending stages now
    void alignFrames(Engine& e);
    void switchEngine(Engine& to);
    void engineTick(double mid, double side, double* out); // one engine sample in, one (4 voices) out
    int64_t lastOnsetAtOrBefore(int64_t t) const;
    double percussive(int j) const;
    void settleOnsets();
    void publishSpectrum(const Engine& e);
};

} // namespace octo
