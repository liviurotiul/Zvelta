#pragma once
// Prism engine: 12-voice dual-layer synth (unison saw/pulse, wavetable, 4-op FM at 2x) with a
// clean sub, pre-drive, SVF filter, envelopes, LFO, arpeggiator and a global FX chain
// (oversampled ADAA drive, pump/gate, chorus, ping-pong delay, plate reverb, EQ, limiter).
// All memory is allocated in the constructor / prepare(); process() is allocation- and lock-free.
#include <atomic>
#include <cstdint>
#include "core/plugin_core.h"
#include "synth/synth.h"
#include "prism_patches.h"

namespace prism {

constexpr int kMaxVoices = 12;
constexpr int kCtl = 8;          // control-rate block (samples)
constexpr int kScopeSize = 2048;

// kPatchMap ("Compat", v1.1) selects the grid Patch is read on: 1 = the fixed 64-slot grid, 0 = the
// v1.0 24-patch grid (set when a v1.0 project is opened; see patchIndexOf() and prism.cpp).
enum Param { kMorph, kBright, kSpread, kMotion, kDrive, kAttack, kLength, kPump, kSpace, kVolume, kPatch, kPatchMap,
             kTouch, kRate, kResponse /* v1.2 */, kNumParams };

// RATE: speed of everything that is locked to the tempo (arp, gate, pump, synced LFO)
constexpr int kNumRates = 5;
inline int rateIndexOf(float v) { const int i = (int)(v * (float)(kNumRates - 1) + 0.5f); return i < 0 ? 0 : (i >= kNumRates ? kNumRates - 1 : i); }
inline float rateFactor(int i) { static constexpr float f[kNumRates] = {0.5f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f}; return f[i]; }

// ------------------------------------------------------------------ small DSP helpers
struct SvfC {
    float a1 = 1, a2 = 0, a3 = 0, k = 1.414f;
    inline void set(float g, float kk) { k = kk; a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2; }
};
struct SvfS {
    float ic1 = 0, ic2 = 0;
    void reset() { ic1 = ic2 = 0; }
    inline void tick(const SvfC& c, float x, float& lp, float& bp) {
        const float v3 = x - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        lp = v2; bp = v1;
    }
};

// unison saw / pulse (up to 7), stereo, BLEP corrected (8 samples latency)
struct UniOsc {
    static constexpr int kMax = 7;
    int n = 1;
    bool pulse = false;
    float ph[kMax] = {}, gl[kMax] = {}, gr[kMax] = {}, off[kMax] = {}, ratio[kMax] = {};
    bool hi[kMax] = {};
    synth::BlepBuffer bl, br;
    void render(float dt, float pw, float* L, float* R, int ns);
};
// unison wavetable (up to 5), stereo
struct UniWt {
    static constexpr int kMax = 5;
    int n = 1;
    synth::WavetableOsc o[kMax];
    float gl[kMax] = {}, gr[kMax] = {}, off[kMax] = {}, ratio[kMax] = {};
    void render(float dt, float pos, float* L, float* R, int ns);
};

struct Voice {
    bool on = false;
    int note = 60;
    float vel = 0.8f, velGain = 1;
    float noteCur = 60, noteTgt = 60;
    synth::Adsr amp, mod, opEnv[4];
    float peT = 0;
    synth::Lfo lfo, vib;
    float lfoVal = 0;
    int lfoTurn = 0;      // cycles of the LFO since the note started, modulo 4 (display)
    UniOsc sa, sb;
    UniWt wa, wb;
    synth::Fm4 fm;
    synth::Halfband2x<8> fmDn{0.0406};
    float opVel[4] = {1, 1, 1, 1}, opKs[4] = {1, 1, 1, 1};
    float opGain[4] = {1, 1, 1, 1};   // opVel * opKs, slewed: a re-struck note must not jump
    float opVelNow[4] = {-1, -1, -1, -1};   // share of playing strength in the index, one block before (< 0: a new note)
    float velCur = 0.8f, gCur = -1;   // velocity and VCA gain, slewed (gCur < 0: take the target at once)
    float ampOut = 0, ampFrom = 0;    // gain applied last, and the one a re-struck note comes from
    int fromLeft = 0, fromLen = 1;    // > 0: samples until it has crossed over to the new attack
    float age = 0;                    // seconds since the note started
    float subTouch = 0;               // drive of the sub that playing strength, BRIGHT and MORPH add (dB)
    synth::Oversampler<2> preOs[2];   // around the pre-filter drive
    float subPh = 0;
    synth::Rng rng, rngR;
    float nLpS[2] = {0, 0}, nLpS2[2] = {0, 0}, nEnv = 1;
    SvfS f1[2], f2[2], hpA[2], hpB[2], nt[3][2];
    SvfC fc1, fc2, hcA, hcB, ncC[3];
    float panL = 1, panR = 1;
    // steal fade
    int fade = 0;
    bool pending = false, pendingRelease = false, killed = false;
    int late = 0;                     // samples a note had to wait for the steal fade: it is released later by as much
    int heldFor = 0;                  // length of a note that was over before it could start
    int relLeft = 0;                  // > 0: samples until the delayed release
    int pNote = 60;
    float pVel = 0.8f;
    float lastWidthA = -1, lastWidthB = -1;
    float envKey[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    float opKey[4][3] = {};
    uint32_t serial = 0;
};

// stereo chorus (two modulated taps per side, quadrature L/R, wet HP 150 Hz)
struct StereoChorus {
    synth::DelayLine l, r;
    synth::OnePole hpL, hpR;
    float fs = 48000, p1 = 0, p2 = 0.37f, rateMul = 1;
    void prepare(float sampleRate);
    void reset();
    inline void process(float& L, float& R, float mix);
};

// global drive: 2x oversampled biased tanh with first-order ADAA, DC block, 9 kHz LP
struct DriveFx {
    synth::Oversampler<2> os[2];
    double u1[2] = {0, 0}, F1[2] = {0, 0};
    synth::DcBlocker dc[2];
    synth::OnePole lp[2];
    void prepare(float fs);
    void reset();
    inline float shape(int ch, float x, float g);
};

struct Arp {
    int held[16];
    float heldVel[16];
    bool heldSus[16];
    int nHeld = 0;
    int seq[64];
    float seqVel[64];
    int seqLen = 0, pos = 0;
    int sounding = -1;
    double toStep = 0;      // samples until the next step
    double toOff = -1;      // samples until the sounding note ends
    double late = 0;        // the coming step starts this many samples after its grid line
    long long stepIdx = kNoStep;   // grid step that was fired last
    static constexpr long long kNoStep = -(1LL << 60);
    bool offPending = false;
    int octs = 1;
    bool running = false;
};

// position of a knob when patch p is loaded (full = false: the positions of v1.1)
float patchDefault(int p, int param, bool full);

class Engine {
public:
    Engine();
    void prepare(double fs, int maxBlock);
    void reset();
    // params: kNumParams normalised values
    void process(float* outL, float* outR, int n, const MidiEvent* ev, int numEv, const Transport& tr, const float* params);

    int currentPatch() const { return patchIdx_; }
    bool fullResponse() const { return patchFull_; }
    double sampleRate() const { return uiFs_.load(std::memory_order_relaxed); }   // any thread

    // ---- GUI feeds (written by the audio thread, read lock-free)
    std::atomic<float> scope[kScopeSize] = {};
    std::atomic<int> scopePos{0};
    std::atomic<int> activeVoices{0};
    std::atomic<int> midiCounter{0};
    std::atomic<float> outPeak{0};
    std::atomic<float> uiBeat{0};        // song position modulo 24 quarter notes (every RATE fits)
    std::atomic<float> uiLfo{0};         // LFO of the newest voice: cycle 0..3 + phase
    std::atomic<float> uiPump{1};        // gain of the pump or gate right now
    std::atomic<float> uiLimit{0};       // limiter gain reduction in the last block (dB)
    // per voice: 0 = silent, else (note + 1) * 256 + level 0..255
    std::atomic<int> uiVoice[kMaxVoices] = {};

    // ---- test hooks
    float lastDetuneEffA = 0;     // effective Szabo detune of layer A
    float lastOuterCentsA = 0;    // outer unison offset in cents (layer A)
    float lastAttackSec = 0, lastReleaseSec = 0, lastDecaySec = 0, lastRiseSec = 0;
    bool testNoDelay = false;   // test hook: bypass the echo (isolates it by subtraction)
    int stealFadeSamples() const { return stealLen_; }
    long long arpLog[256] = {};   // absolute sample positions of arp note-ons (test hook)
    int arpLogCount = 0;
    long long sampleClock = 0;
    int voicesSounding() const;

    // macro display helpers (used by formatParam)
    static float attackFor(const Patch& p, float a0, float m, double bpm, bool rise);
    static float snapFor(const Patch& p, float m);      // 0..1: extra transient below the centre of ATTACK
    static float driveDbFor(const Patch& p, float m);   // drive that really acts (dB)
    static float lengthFactor(float m);
    static float cutoffAtC4(const Patch& p, float m);
    static float outerCents(const Patch& p, const Osc& o, float m);

private:
    double fs_ = 48000;
    std::atomic<double> uiFs_{48000.0};
    float invFs_ = 1.0f / 48000.0f;
    int patchIdx_ = 0, wantPatch_ = 0;
    bool patchFull_ = true, wantFull_ = true;
    const Patch* P_ = nullptr;

    Voice v_[kMaxVoices];
    synth::VoiceAllocator<kMaxVoices> alloc_;
    synth::VoiceEvent vev_[kMaxVoices * 2];
    uint32_t serial_ = 0;
    int lastNote_ = -1;

    // MIDI state
    float bend_ = 0, bendSm_ = 0, mw_ = 0, mwSm_ = 0;
    float press_ = 0;                     // channel pressure 0..1
    float expr_ = 1, exprSm_ = 1;         // CC11 gain
    float cc74_ = 0;                      // -1..1, 0 until the first message
    bool pedal_ = false;
    synth::Lfo glfo_;        // global LFO1 (patches with l1.global)
    float glfoVal_ = 0;

    // macro smoothing
    synth::Smoother sm_[kNumParams];
    float m_[kNumParams] = {};

    // control values (per control block)
    struct Ctl {
        float cutSt = 0, fmBright = 1, shelfDb = 0;
        float dEffA = 0, dEffB = 0, widthA = 0.8f, widthB = 0.8f, fixedScale = 1;
        float chorusMix = 0, motion = 0, preG = 1, preComp = 1, fxDb = 0, fxWet = 0, fxComp = 1;
        float atk = 0.001f, matk = 0.001f, decF = 1, relF = 1, rise = 0;
        float revMix = 0, dlyMix = 0, revDecay = 2, dryG = 1;
        float morph = 0.5f, panSpread = 0, gate = 0.55f, glideC = 1;
        float bendSt = 0, mw = 0;
        float snap = 0, touch = 0, rate = 1;
        float subG = 1, subMix = 0, subG0 = 1, subMix0 = 0;   // drive of the sub, now and one block before
        double bpm = 120, ppq = 0;
        bool playing = false;
    } c_;

    // FX
    DriveFx drive_;
    float driveMix_ = 0;
    StereoChorus chorus_;
    synth::StereoDelay delay_;
    synth::Reverb reverb_;
    float revDecaySet_ = -1;
    SvfC lcC_, msC_, rvC_;
    SvfS lcS_[2], msS_, rvS_[2];
    synth::OnePole shelfHp_[2];
    float pumpG_ = 1, gateG_ = 1;
    float agIn_ = 0, agIn1_ = 0, ag_ = 1;   // drive level matching
    float agOn_ = 0;              // up to 1 at a note start, 0 after 30 ms: the level follower is fast in between
    double freeBeats_ = 0;        // free-running beat clock when the transport is stopped
    float outGain_ = 1;
    float preCompTab_[19] = {}, fxCompTab_[101] = {}, subCompTab_[37] = {};

    // patch switching
    int swState_ = 0;             // 0 idle, 1 fading out, 2 fading in
    float swGain_ = 1, swStep_ = 0;
    float limEnv_ = 0;   // output peak limiter envelope (instant attack, 60 ms release)
  public:
    float limMaxGrDb = 0;   // test: largest gain reduction since reset
  private:
    MidiEvent deferred_[256];
    int numDeferred_ = 0;
    float quiet_ = 0;             // recent output peak (for instant switching when silent)
    float limGrMin_ = 1;          // since the last publish()
    int stealLen_ = 96;
    bool needSnap_ = true;
    long long silentSamples_ = 0;
    // samples since the reverb / echo got input (they ring out with silence at the input when SPACE is 0)
    long long revIdle_ = 1LL << 40, dlyIdle_ = 1LL << 40;
    bool wasPlaying_ = false;
    double expectPpq_ = 0;        // where the song position has to be if the host did not jump

    Arp arp_;

    // ---- internals
    void applyPatch(int idx, bool full);
    void computeCtl(const Transport& tr, int offset, int n);
    void handleEvent(const MidiEvent& e);
    void noteOn(int note, float vel);
    void noteOff(int note);
    void voiceNoteOn(int note, float vel);
    void voiceNoteOff(int note);
    void applyVoiceEvents(int n, bool newKey = false);
    void smoothRestrike(Voice& v);
    void restrike(Voice& v, float vel);
    void driveOnset(const Voice& nv);
    float subTouchDb(float vel) const;
    void startVoice(Voice& v, int note, float vel, bool fresh, int prevNote);
    void softRetrigger(Voice& v, int note, float vel);
    void releaseVoice(Voice& v);
    void allNotesOff(bool hard);
    void updateVoiceParams(Voice& v);
    void renderVoice(Voice& v, int vi, float* L, float* R, float* S, int n);
    void renderChunk(float* L, float* R, int n);
    // arp
    double arpStepSamples() const { return P_->arpBeats / (double)c_.rate * 60.0 / c_.bpm * fs_; }
    void balancePhases(UniOsc& u, float f0, synth::Rng& rng);
    void arpNoteOn(int note, float vel);
    void arpNoteOff(int note);
    void arpPedalUp();
    void arpRebuild();
    void arpClear();
    double arpNextEvent() const;
    void arpAdvance(int n);
    bool arpFire();
    void measureCompTables();
    float wheel() const;          // mod wheel, or channel pressure where that is higher (FULL)
    void publish();
};

} // namespace prism
