#pragma once
// Epoch engine: 12 poly voices + 12 steal fade slots, gate/arp step clock, riser, global FX bus.
// process() never allocates; wavetables are built once in the constructor, buffers in prepare().
#include <atomic>
#include <cstdint>
#include "core/plugin_core.h"
#include "synth/synth.h"
#include "epoch_patches.h"
#include "epoch_fx.h"

namespace epoch {

enum Macro { M_TONE = 0, M_MOTION, M_ATTACK, M_RELEASE, M_DRIVE, M_SUB, M_SHIMMER, M_ECHO, M_SPACE, M_VOLUME,
             M_AIR, M_WIDTH, M_DUCK, kNumMacros };
constexpr int kNumKnobs = M_VOLUME + 1;   // the ten knobs of version 1.0 (parameters 0..9)

// ECHO TIME: 0 = the patch's own time, else a note value in quarter notes
constexpr int kNumEchoTimes = 8;
struct EchoTime { const char* name; float beats; };
inline const EchoTime& echoTime(int i) {
    static const EchoTime t[kNumEchoTimes] = {{"PATCH", 0}, {"1/16", 0.25f}, {"1/8 T", 1.0f / 3.0f}, {"1/8", 0.5f},
                                              {"1/8 D", 0.75f}, {"1/4", 1.0f}, {"1/4 D", 1.5f}, {"1/2", 2.0f}};
    return t[i < 0 ? 0 : (i >= kNumEchoTimes ? kNumEchoTimes - 1 : i)];
}

// macro knob value (0..1) -> engine values. Shared by the DSP and the parameter display.
struct MacroMap {
    static float toneSt(float x) { return (x - 0.5f) * 48.0f; }
    static float motion(float x) { return 2.0f * x; }
    // ERA = MODERN: the same up to the middle, twice the range above it
    static float motionModern(float x) { return x <= 0.5f ? 2.0f * x : 4.0f * x - 1.0f; }
    static float timeMul(float x) { return std::pow(8.0f, 2.0f * x - 1.0f); }
    static float timeAdd(float x, float amt) { const float u = std::fmax(0.0f, 2.0f * x - 1.0f); return amt * u * u; }
    static int riserZone(float x) { int z = (int)(x * 5.0f); return z < 0 ? 0 : (z > 4 ? 4 : z); }
    static float riserBars(float x, float patchBars) { static const float m[5] = {0.25f, 0.5f, 1, 2, 4}; return patchBars * m[riserZone(x)]; }
    static float heatDb(float x) { return x < 0.02f ? 0.0f : 36.0f * x * x; }
    static bool subOn(float x) { return x >= 0.02f; }
    static float subDb(float x) { return -30.0f + 30.0f * std::pow(x, 0.7f); }
    static float shimM(float x) { return 0.45f * x; }
    static bool echoOn(float x) { return x >= 0.02f; }
    static float echoWet(float x) { return 0.6f * x; }
    static float echoWetModern(float x) { return 1.1f * std::pow(x, 0.75f); }
    static float echoFb(float x) { return std::fmin(0.85f, 0.2f + 0.6f * x); }
    static float spaceWet(float x, float p) { return x <= 0.5f ? p * (x / 0.5f) : p + (0.7f - p) * ((x - 0.5f) / 0.5f); }
    static float spaceRt(float x, float p) { return synth::clampf(p * std::pow(2.0f, 2.0f * x - 1.0f), 0.8f, 24.0f); }
    static float volDb(float x) { return (x - 0.75f) * 48.0f; }
    static float volGain(float x) {
        const float g = synth::dbToGain(volDb(std::fmax(x, 0.05f)));
        return x < 0.05f ? g * (x / 0.05f) : g;
    }
};

// stereo supersaw: 7 saws, sides 1/3/5 lean left and 2/4/6 lean right by 'spread'
class StereoSupersaw {
public:
    void reset(synth::Rng& rng) { for (int i = 0; i < 7; ++i) ph_[i] = rng.uniform(); bl_.clear(); br_.clear(); }
    void set(float detuneKnob, float mixKnob, float spread);
    inline void process(float dt, float& l, float& r) {
        float nl = 0, nr = 0;
        for (int i = 0; i < 7; ++i) {
            const float d = synth::clampf(dt * (1.0f + kOff[i] * detune_), 0.0f, 0.45f);
            float p = ph_[i] + d;
            if (p >= 1.0f) {
                p -= 1.0f;
                const float tau = p / (d > 0 ? d : 1.0f);
                bl_.addStep(tau, -2.0f * gl_[i]);
                br_.addStep(tau, -2.0f * gr_[i]);
            }
            ph_[i] = p;
            const float s = 2.0f * p - 1.0f;
            nl += gl_[i] * s; nr += gr_[i] * s;
        }
        l = bl_.process(nl);
        r = br_.process(nr);
    }

private:
    static constexpr float kOff[7] = {-0.11002313f, -0.06288439f, -0.01952356f, 0.0f, 0.01991221f, 0.06216538f, 0.10745242f};
    synth::BlepBuffer bl_, br_;
    float ph_[7] = {};
    float gl_[7] = {}, gr_[7] = {};
    float detune_ = 0.2f;
};

typedef float V4 __attribute__((vector_size(16)));

// tanh voice drive at twice the sample rate, both sides at once (ERA = MODERN). The patch filter comes after it, so a
// gentle 4-coefficient half-band (as in synth::Halfband2x) is enough
class StereoDrive2x {
public:
    StereoDrive2x() {
        double c[4];
        synth::designHalfband(c, 4, 0.1);
        for (int s = 0; s < 2; ++s) c_[s] = V4{(float)c[2 * s], (float)c[2 * s + 1], (float)c[2 * s], (float)c[2 * s + 1]};
        reset();
    }
    void reset() { for (int s = 0; s < 2; ++s) xu_[s] = yu_[s] = xd_[s] = yd_[s] = V4{}; }
    inline void process(float& l, float& r, float gain, float norm) {
        V4 v = {l, l, r, r};
        run(v, xu_, yu_);                                  // {l at 0, l at 1/2, r at 0, r at 1/2}
        v = tanh4(gain * v);
        v = V4{v[1], v[0], v[3], v[2]};
        run(v, xd_, yd_);
        l = 0.5f * norm * (v[0] + v[1]);
        r = 0.5f * norm * (v[2] + v[3]);
    }
private:
    static inline V4 tanh4(V4 x) {                         // synth::fastTanh
        const V4 hi = {4.97f, 4.97f, 4.97f, 4.97f};
        x = x <= hi ? x : hi;
        x = x >= -hi ? x : -hi;
        const V4 x2 = x * x;
        return x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2))) / (135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f)));
    }
    V4 c_[2], xu_[2], yu_[2], xd_[2], yd_[2];
    inline void run(V4& s, V4* x, V4* y) {
        for (int i = 0; i < 2; ++i) {
            const V4 t = x[i];
            x[i] = s;
            s = (s - y[i]) * c_[i] + t;
            y[i] = s;
        }
    }
};

// the vowel filter of one side: three band-passes (unity gain at the centre) and a low-pass in parallel, as in
// synth::Svf, computed side by side
class FormantBank {
public:
    void prepare(float fs, const float* q, const float* gain) {
        fs_ = fs;
        for (int k = 0; k < 3; ++k) { k_[k] = 1.0f / q[k]; mBp_[k] = gain[k] * k_[k]; mLp_[k] = 0; }
        k_[3] = 1.0f / 0.707f; mBp_[3] = 0; mLp_[3] = 0.15f;
        for (int k = 0; k < 3; ++k) setCutoff(k, 1000.0f);
        setCutoff(3, 4500.0f);
        ic1_ = ic2_ = V4{};
    }
    inline void setCutoff(int k, float hz) {
        const float g = synth::fastTan(synth::clampf(hz, 5.0f, fs_ * 0.45f) * synth::kPi / fs_);
        const float a1 = 1.0f / (1.0f + g * (g + k_[k]));
        a1_[k] = a1; a2_[k] = g * a1; a3_[k] = g * g * a1;
    }
    inline float process(float in) {
        const V4 x = {in, in, in, in};
        const V4 v3 = x - ic2_;
        const V4 v1 = a1_ * ic1_ + a2_ * v3;
        const V4 v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
        ic1_ = v1 + v1 - ic1_;
        ic2_ = v2 + v2 - ic2_;
        const V4 y = mBp_ * v1 + mLp_ * v2;
        return y[0] + y[1] + y[2] + y[3];
    }
private:
    V4 a1_{}, a2_{}, a3_{}, k_{}, mBp_{}, mLp_{}, ic1_{}, ic2_{};
    float fs_ = 48000;
};

struct VoiceCtx;

struct Voice {
    // identity
    bool active = false, gateOn = false;
    int note = 60, slot = 0;
    float vel = 0.8f, velGain = 1;
    // pitch
    float pitch = 60, pitchTarget = 60, scoop0 = 0;
    // oscillators
    synth::BlepOsc a1, a2, b1;
    synth::Supersaw ssMono;
    StereoSupersaw ssSt;
    synth::WavetableOsc wtA, wtB;
    synth::FmOp fmCar, fmMod;
    float sinA = 0, sinB = 0, subPh = 0;
    float shepPh[8] = {}, shepPhase = 0;
    synth::OnePole hpF0[2];
    // noise (right channel: only with Patch::noiseWide)
    synth::Noise noise, noiseR;
    synth::Svf nFilt, nFiltR;
    float nEnv = 0, nDec = 0, nAtt = 0;
    int nStage = 0;
    // filter
    synth::LadderFilter lad[2];
    synth::Svf svf[2];
    FormantBank fmt[2];
    StereoDrive2x drv2;
    synth::OnePole hp1[2];
    // envelopes
    synth::Adsr amp, fenv;
    // swell (Fury Swell)
    int swStage = 0;
    float swLevel = 0;
    // modulators
    synth::Lfo lfo, vib;
    synth::AnalogDrift drift;
    float driftStatic = 0, cutStatic = 0, pwmPh = 0, growlPh = 0, tremPh = 0;
    int tremDiv = 0, tremPending = 0;
    double tSamples = 0;
    float pan = 0;
    // interpolation (previous chunk values)
    float dtA = 0, dtB = 0, dtS = 0, cutHz = 1000, gainPrev = 0, fmIPrev = 0;
    bool first = true;
    float atkSec = 0.005f, riserP = 0;
    // riser progress 0..1, integrated (a length change only changes the speed from the current point)
    double riserPos = 0, swPos = 0;
    float riserLenMul = 1;       // ERA = MODERN: stretches a riser a little so that it lands on the beat
    float detDn = 1, detUp = 1;
    float inGain = 1, inStep = 0;   // fade-in of a voice that goes on from a copy of itself (the copy fades out)

    void start(const VoiceCtx& c, int note, float vel, bool fresh, synth::Rng& rng, int hit);
    void setPhases(const Patch& p, synth::Rng& ph);  // start phases of the oscillators
    void goOn(const Patch& p, int hit);              // a copy of this voice fades out (kHandOver), this one goes on and fades in
    void legato(const VoiceCtx& c, int note);
    void release(const VoiceCtx& c);
    void kill(float sec);
    void updateEnvelopes(const VoiceCtx& c);
    // renders m samples, ADDING into L/R; returns false when the voice finished
    bool render(const VoiceCtx& c, float* L, float* R, int m);
    float level() const { return swStage > 0 ? swLevel : amp.level(); }

private:
    float fs_ = 48000, killStep_ = 0;
};

// everything a voice needs per chunk (filled by the engine)
struct VoiceCtx {
    const Patch* p = nullptr;
    float fs = 48000, bpm = 120;
    float cutBaseNote = 60;      // hzToMidi(p->cut)
    // macros (derived)
    bool modern = false;
    float snap = 0, life = 0;    // ERA = MODERN: ATTACK below the middle on struck patches, MOTION above the middle
    float stepSec = 1e6f;        // time since the last gate step that sounds
    float barQuarters = 4;       // quarter notes per bar
    float toneSt = 0, fmMul = 1, motion = 1, atkMul = 1, atkAdd = 0, relMul = 1, relAdd = 0;
    float riserBars = 4, subGain = 0, voiceDrive = 1, voiceDriveNorm = 1;
    // controllers
    float mw = 0, bendSt = 0;
    // gate (global)
    const float* gateAmp = nullptr;   // per-sample amp multiplier for this chunk (nullptr = 1)
    float gateCut = 0;                // 0..1 gate cutoff envelope at chunk start
    // riser manual scrub
    float riserManualW = 0, riserManualP = 0;
    // test hooks
    bool driftOff = false, soloOscA = false;
    const synth::WavetableBank* banks[WT_COUNT] = {};
};

class Engine {
public:
    static constexpr int kVoices = 12, kFade = 12, kChunk = 32;
    Engine();
    void prepare(double fs);
    void reset();
    struct Setup { int patch = 0; bool modern = true; int echoTime = 0; };
    void process(const MidiEvent* ev, int numEv, const Transport& tr, const float* macros, const Setup& su,
                 float* outL, float* outR, int n);

    // ---- test hooks
    bool fxBypass = false, driftOff = false, echoMod = true, echoDuck = true, soloOscA = false;
    bool testPatches = false;             // Patch index i selects testPatch(i % TP_COUNT)
    int gateTrigLog[64] = {};             // sample positions (absolute) of gate triggers
    int gateTrigCount = 0;
    int arpLog[64] = {};                  // notes played by the arp
    int arpCount = 0;
    long long samplePos = 0;              // absolute sample counter since reset
    float cloudMinLagMs() { return cloud_.takeMinLag() * 1000.0f / fs_; }
    float psPeak() { return std::fmax(rev_.takePsPeak(), hall_.takePsPeak()); }   // largest in-loop pitch-shifter level since the last call
    Heat& heat() { return heat_; }
    int currentPatch() const { return cur_; }
    bool currentModern() const { return modern_; }
    void testPoison() { poison_ = true; }          // one NaN into the bus (tests the recovery)
    bool switching() const { return swState_ != 0; }

    // ---- GUI feed (lock-free, written by the audio thread)
    static constexpr int kScope = 2048;
    std::atomic<float> scopeL[kScope] = {}, scopeR[kScope] = {};
    std::atomic<int> scopeWrite{0};
    std::atomic<float> scopeRate{24000};  // samples per second in the scope (every other one of the output)
    std::atomic<int> voicesActive{0};
    std::atomic<float> outPeak{0};
    std::atomic<int> patchShown{0};
    std::atomic<float> riserShown{-1};    // riser / swell position 0..1 of the furthest held voice, -1 = none
    std::atomic<float> riserBarsShown{0}; // its length in bars
    std::atomic<int> stepShown{-1};       // gate / arp step 0..15 of the bar, -1 = not running
    std::atomic<float> gateShown{0};      // gate level 0..1
    std::atomic<int> arpNoteShown{-1};    // note the arp plays now, -1 = none
    std::atomic<float> limitShown{1};     // limiter gain (1 = not working)
    std::atomic<float> heatShown{0};      // drive in dB, with mod wheel and riser
    std::atomic<float> echoShownSec{0};   // echo time in seconds at the tempo of the host

private:
    double fs_ = 48000;
    const Patch* p_ = nullptr;
    int cur_ = 0;
    bool modern_ = true;
    Setup req_;
    bool poison_ = false;
    // voices
    Voice v_[kVoices + kFade];
    synth::VoiceAllocator<kVoices> alloc_;
    synth::Rng rng_;
    int hit_ = -1;                        // counts the hits of a strike() patch (one chord = one hit)
    long long hitAt_ = 0;                 // when the last one started (samples)
    VoiceCtx ctx_;
    synth::WavetableBank bank_[WT_COUNT];
    // keys (for retrigger after a patch switch) and arp
    bool keyDown_[128] = {};
    float keyVel_[128] = {};
    uint32_t keyAge_[128] = {}, keyClock_ = 0;   // order in which the keys went down
    int arpNotes_[32] = {};
    float arpVel_ = 0.8f;
    int arpN_ = 0, arpIdx_ = 0, arpPlaying_ = -1, arpLast_ = -1;
    synth::Rng arpRng_;                   // E1 Random mode (own stream: deterministic per reset)
    bool pedal_ = false;
    bool arpLate_ = false;                // first key of an empty arp while the host plays: it may start in the running step
    // controllers
    float mwRaw_ = 0, atRaw_ = 0, bendRaw_ = 0, breathRaw_ = 0, exprRaw_ = 1;
    bool exprSeen_ = false;
    synth::Smoother mw_, bend_, expr_;
    // macros
    synth::Smoother mac_[kNumMacros];
    float derivedKey_[kNumMacros + 2] = {};
    // gate clock
    double freePos_ = 0;
    long long lastStep_ = -1000000;
    bool clockRunning_ = false;
    float gEnv_ = 0, gSm_ = 0, gCut_ = 0, gDec_ = 1, gCutDec_ = 1, gSmCoef_ = 1;
    float gateBuf_[kChunk] = {};
    // riser manual (mod wheel)
    float riserW_ = 0, riserMwP_ = 0;
    // patch switch
    int swState_ = 0;   // 0 normal, 1 fading out
    float swGain_ = 1, swStep_ = 0;
    // fx
    Heat heat_;
    synth::Ensemble ens_;
    Cloud cloud_;
    EchoDelay echo_;
    ShimmerVerb rev_;
    HallVerb hall_;                       // ERA = MODERN
    AirBand air_;
    synth::StereoWidener wide_;
    Limiter lim_;
    synth::DcBlocker dcL_, dcR_;
    synth::OnePole tiltL_, tiltR_;
    float heatG_ = 1, heatMk_ = 1, heatMix_ = 0;
    float busTrim_ = 1;                       // patch trim, applied BEFORE the FX (level-normalised bus)
    float motionPh_ = 0, growlPh_ = 0;        // engine LFOs: HEAT tone motion, post-HEAT growl
    synth::Svf growlBp_[2], monoHp_;          // growl band-pass, bass mono-maker (side HP 160 Hz)
    float echoWet_ = 0, echoFbCur_ = 0, revWet_ = 0, dry_ = 1, cloudAmt_ = 0, outGain_ = 1, tiltHi_ = 1, tiltLo_ = 1;
    float duckEnv_ = 0, duckA_ = 0, duckR_ = 0, echoModPh_ = 0;
    float airAmt_ = 0, airAmtT_ = 0, width_ = 0.5f, duck_ = 0, duckT_ = 0, wetDuckEnv_ = 0;
    float riserFx_ = 0;                       // riser progress as HEAT and SPACE follow it (falls slowly after key-up)
    float echoIn_ = 1, revIn_ = 1, fxInStep_ = 1;   // fade of the FX inputs when an FX is switched on under a held sound
    int prevAct_ = 0;
    float revRtSet_ = -1, shimSet_ = -1, echoFbSet_ = -1;
    // per-chunk targets (ramped per sample)
    float heatGT_ = 1, heatMkT_ = 1, heatMixT_ = 0, echoWetT_ = 0, revWetT_ = 0, dryT_ = 1, outGainT_ = 1, cloudAmtT_ = 0;
    float shimT_ = 0, echoFbT_ = 0.3f, revRtT_ = 3, envMw_ = 0;
    double ppqNow_ = 0;
    long long stepPos_ = -(1LL << 40);   // samplePos of the last gate step that sounds
    bool playing_ = false, nanFlag_ = false, snapMacros_ = true;
    bool echoLive_ = false, revLive_ = false;
    double idleSamples_ = 0;
    float echoEt_ = 0;   // current echo time (s): the silence gate waits for the first tap
    bool idle_ = true;
    int scopeDecim_ = 0;
    float peakHold_ = 0;

    const Patch& patchFor(int idx, bool modern) const;
    void applyPatch(const Setup& su);
    void resetFx();
    void handleMidi(const MidiEvent& e);
    void applyEvents(const synth::VoiceEvent* ev, int n);
    void noteOnInternal(int note, float vel);
    void noteOffInternal(int note);
    void allSoundOff(bool hard);
    void updateDerived(int m);
    void renderChunk(float* L, float* R, int m);
    void gateTrigger(long long step);
    void publish(int nAct);
    void arpStep();
    int freeFadeSlot();
};

} // namespace epoch
