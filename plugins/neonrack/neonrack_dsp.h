#pragma once
// NEON RACK DSP: LINE voicing -> comp (auto reference) -> GLASS EQ ->
// BBD-style chorus (split, duo, trio or rotor) -> tempo-synced ducked echo -> Dattorro plate -> output + safety ceiling.
// Latency 0. Works in place. Allocation only in prepare().
#include <atomic>
#include <cstdint>
#include "core/plugin_core.h"
#include "dsp/filters.h"
#include "neonrack_plate.h"

namespace neon {

// ---- style table. Every internal value of a voicing lives here.
struct Style {
    const char* name;      // GUI / host text
    // compressor
    float atkMs, relFastMs, relSlowMs;
    // chorus
    float rateHz;
    bool sine;             // true = sine LFO (fast shimmer), false = rounded triangle
    float baseMs, swingMs, bleed, wetLP, wetHP;
    // echo
    bool ping;
    float fb, echoLP, duckDb, echoMax;
    // plate
    float rt60, preMs, plateLP, plateMax;
    // GLASS high-pass range
    float hpLo, hpHi;
    // fixed level trim (dB), calibrated by the preset level test
    float trimDb;
    // share of the measured gain reduction that the compressor gives back as makeup
    float makeK;
};
constexpr int kNumStyles = 8;
extern const Style kStyles[kNumStyles];

constexpr int kNumTimes = 8;
extern const float kTimeBeats[kNumTimes];
extern const char* const kTimeNames[kNumTimes];

// chorus mode name for the CRT: rate > 3 Hz -> SHIMMER; bleed 0 -> SPLIT; else WIDE
const char* chorusModeName(int style);

// MODE: the chorus topology. Style = the chorus of the STYLE table (all sessions from before 1.1).
enum ChorusMode { kModeStyle, kModeDuo, kModeTrio, kModeRotor, kNumModes };
extern const char* const kModeNames[kNumModes];

struct Settings {
    float squash = 0.65f, chorus = 0.35f, space = 0.2f, glass = 0.35f; // glass bipolar -1..+1
    bool echo = false, line = false;
    float outDb = 0.f;
    int style = 0, time = 4;
    int mode = kModeStyle;
    float bloom = 0.f, repeats = 0.f; // knob 0..1; both add to what SPACE gives; 0 = not there
};

class Rack {
public:
    void prepare(double fs, int maxBlock);
    void reset();
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s,
                 const Transport& t);
    int tailSamples() const { return tail_.load(std::memory_order_relaxed); } // any thread
    double sampleRate() const { return fs_; }

    // ---- test hooks (never set by the plugin)
    bool testMutePlate = false, testMuteEcho = false;
    bool testWetOnly = false;     // chorus stage outputs the wet copies only (R = v, L = v'), for pitch tracking
    float lastGrDb() const { return grDb_; }
    float lastDuck() const { return duckSm_.cur; }
    float lastLref() const { return lref_; }
    float lastMakeupDb() const { return makeApplied_; }
    long long capCount_ = 0;      // samples the onset cap held down by more than 0.1 dB (test statistics)
    int echoDelaySamples() const { return curT_; }

    // ---- GUI (written by the audio thread, read by the editor)
    // guiGr, guiPeakL, guiPeakR, guiInPeak and guiWetPeak hold the largest value since the reader last took it with
    // exchange(0), so a display that polls slower than the host's blocks misses nothing.
    std::atomic<float> guiGr{0.f}, guiDuck{1.f}, guiEchoMs{375.f}, guiBpm{120.f}, guiFb{0.15f}, guiEchoLevel{0.f};
    std::atomic<float> guiPpq{0.f} /* song position, 0..4 beats */, guiPeakL{0.f}, guiPeakR{0.f}, guiEchoPhase{0.f};
    std::atomic<int> guiHostTempo{0}, guiPlaying{0};
    std::atomic<int> guiEchoHalved{0};      // how often the echo time had to be halved to fit (slow tempo, long TIME)
    std::atomic<float> guiChorusLfo{0.f};   // -1..+1, position of the running chorus LFO
    std::atomic<float> guiInPeak{0.f}, guiWetPeak{0.f}; // input, and what the plate adds to the output
    std::atomic<uint32_t> guiClockMs{0};    // audio processed so far, in ms (wraps): times hits against their echoes
    std::atomic<float> guiHistRate{24000.f}; // sample rate of the history below (about 24 kHz at any host rate)
    std::atomic<int> guiCity{1};            // display choice, only used by the editor: survives closing the window
    static constexpr int kHist = 1024;
    std::atomic<float> histL[kHist], histR[kHist];
    std::atomic<int> histW{0};

private:
    double fs_ = 48000.0;
    static constexpr int kChunk = 32; // control grid: continuous across process() calls (block-size independent)

    // ---- smoothed controls
    dsp::Smoothed squashSm_, spaceSm_, lineSm_, outSm_, trimSm_, bloomSm_, repSm_, repGain_, bloomGain_;
    dsp::Smoothed glassSm_, hpLoSm_, hpHiSm_;          // control rate
    dsp::Smoothed fbSm_, echoMaxSm_, plateMaxSm_, duckSm_;
    double outG_ = 1.0;
    double cSq_ = 0, cCh_ = 0, cOut_ = 0, cLine_ = 0, cTrim_ = 0, cDuck_ = 0;
    // control-rate coefficients (one step per kChunk samples), computed in prepare() / on style change
    double cN30_ = 0, cN50_ = 0, cN100_ = 0, cE20_ = 0, cUp_ = 0, cHist_ = 0, cGateDn_ = 0;
    double cAtk_ = 0, cRelF_ = 0, cAtkS_ = 0, cRelS_ = 0;
    std::atomic<int> tail_{0};
    float fallPerChunk_ = 0.f, echoStep_ = 0.f, modeStepC_ = 0.f, cCapRel_ = 0.f;
    int holdChunks_ = 0;
    int style_ = -1;
    bool first_ = true;
    int ctlPos_ = 0;           // position inside the current control chunk

    // ---- LINE voicing (per channel)
    dsp::SVF lnShelf_[2], lnPeak_[2], lnLp_[2], lnLp2_[2];
    double lnHp_[2] = {0, 0}, lnDc_[2] = {0, 0};
    double lnHpC_ = 0, lnDcC_ = 0;
    bool lineRunning_ = false;

    // ---- compressor
    float lref_ = -50.f, lrefMax_ = -50.f, mkRef_ = -50.f, grFast_ = 0.f, grSlow_ = 0.f, grDb_ = 0.f, makeSm_ = 0.f, makeGate_ = 0.f;
    int holdLeft_ = 0, holdMaxLeft_ = 0;
    bool primed_ = false, locked_ = false;
    static constexpr int kRing = 80;
    float ring_[kRing] = {};   // chunk peaks of the last 10 ms
    int ringN_ = 1, ringW_ = 0;
    float compPk_ = 0.f;       // detector peak of the running chunk
    double compE_ = 0.0, compEo_ = 0.0; // energy of the running chunk at the comp input / output
    double aMod_ = 0.0, aAct_ = 0.0;    // model vs applied output energy (learned makeup correction)
    float makeApplied_ = 0.f;           // makeup (dB) inside the gain of the running chunk
    float gCur_ = 1.f, gStep_ = 0.f; // per-sample gain ramp
    bool compBypass_ = true;
    float capLin_ = 1.f, capG_ = 1.f; // onset cap (output peak <= loudest input peak + kCapDb)
    // what was played lately, by chunk peak level: 0.5 dB bins from kBin0 dBFS; seconds and energy, both fading with
    // 3 s of playing. Weights grow instead of the bins shrinking (cheap), so everything is relative to wNow_.
    static constexpr int kBins = 160, kTab = 40;
    static constexpr double kBin0 = -66.0;
    double tHist_[kBins] = {}, eHist_[kBins] = {}, tSum_ = 0.0, wNow_ = 1.0;
    double grTab_[kTab + 1] = {}, tabSq_ = -1.0; // power gain of the gain curve, -12..+8 dB re the reference
    double corrN_ = 0.0;                         // chunks seen by the learned correction
    void compressor(const Style& st, const Settings& s);

    // ---- GLASS EQ
    dsp::SVF eqHp_[2], eqLow_[2], eqPres_[2], eqAir_[2];
    double glassLast_ = 1e9, hpLoLast_ = 0, hpHiLast_ = 0;
    void setGlass(double g, double lo, double hi);

    // ---- chorus
    DBuf chLine_;
    dsp::SVF chPre_, chPostA_, chPostB_, chPostC_;
    dsp::SVF xoLp1_[2], xoLp2_[2], xoHp1_[2], xoHp2_[2]; // LR4 split at wetHP: the low band stays dry, in phase L/R
    dsp::SVF rotHp_[2], rotLp_;
    dsp::Smoothed engageSm_, wetHPSm_;
    dsp::Smoothed chW1_, chW2_;    // chW2_ = sqrt(CHORUS) through two one-poles = the wet gain
    double wetHPLast_ = 0;
    int chStyle_ = 0, chMode_ = 0, chStyleNew_ = 0, chModeNew_ = 0; // running voice / wanted voice
    int dipStep_ = 0;              // a new voice comes in through a short dip to dry: -1 going down, +1 coming back
    double dip_ = 1.0, cDip_ = 0;
    bool chStale_ = false;
    double lfoPh_ = 0, lfoTri_ = 0, lfoTriC_ = 0, lfoInc_ = 0;
    // DUO, TRIO, ROTOR: delays (ms) and gains move in straight lines between control steps
    double ph1_ = 0, ph2_ = 0, rotHz_ = 0.8, rotHz2_ = 0.7, cN500_ = 0, cN1000_ = 0;
    double mv_[7] = {}, mvStep_[7] = {};
    void setChorusVoice();
    void modeLfo(bool jump);
    void clearChorus();

    // ---- echo
    DBuf eL_, eR_;
    int curT_ = 18000, newT_ = 18000, xf_ = 0, xfLen_ = 1920;
    double eLpL_ = 0, eLpR_ = 0, eHpL_ = 0, eHpR_ = 0, eLpC_ = 0.5, eHpC_ = 0.02;
    double env_ = 0, lrefE_ = -50.0, envA_ = 0, envR_ = 0;
    float duckPk_ = 0.f;       // ducking detector peak of the running chunk
    bool ping_ = false, pingTarget_ = false;
    float echoGain_ = 0.f;     // ECHO button: linear 30 ms fade
    float modeGain_ = 1.f;     // 15 ms dip on CENTRE/PING switches
    int modeStep_ = 0;          // -1 fading out, +1 fading in, 0 steady
    long long echoOffSamples_ = 0;
    bool echoStale_ = false, echoOnTail_ = false;
    long long written_ = 0;    // samples written since the last O(1) clear (reads beyond it are silence)
    float echoPhase_ = 0.f;
    double driftPh_ = 0, drift_ = 0, driftStep_ = 0; // REPEATS: slow delay drift, samples
    int computeDelay(const Settings& s, const Transport& t, double& bpm, bool& host, int& halved) const;

    // ---- plate
    Plate plate_;

    // ---- output / gui
    int histDec_ = 0, histN_ = 2;
    float wetPk_ = 0.f;
    double clockMs_ = 0.0;
    void storeTail();

    void control(const Settings& s);
    void segment(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s);
};

} // namespace neon
