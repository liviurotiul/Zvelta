#pragma once
// Bigfoot engine: classic American ladder-filter analog synth.
//
// Per voice (runs at fsOS = 2x fs below 64 kHz, 1x above):
//   3 VCOs (saw-core shapes, one shared BLEP/BLAMP corrector, hard sync osc1 <- osc2) + noise
//   -> mixer (+ post-VCA overload feedback) -> pre saturation -> HP -> transistor ladder
//   (ZDF, tanh input pair, 24/12 dB) -> post drive -> VCA -> pan -> stereo bus
//   A clean sub sine (SUB) and an attack transient (snap) join after the voice's own drives.
// Global: patch gain -> EDGE (upper-band drive, at fsOS) -> half-band decimation -> DC block -> chorus
//   -> delay send -> reverb send -> mono maker -> volume -> safety soft clip (at fs).
// WALK (a tempo-synced riff pattern) sits between the keys and the voice allocator.
// Everything is allocated in the constructor / prepare(); process() never allocates.
#include <atomic>
#include <cstdint>
#include "core/plugin_core.h"
#include "synth/synth.h"

namespace bigfoot {

// ------------------------------------------------------------------ patch description
enum Shape { OFF = -1, SAW, RSAW, SQR, P30, P15, TRI, SHARK };
enum VoiceMode { POLY, MONO, LEGATO, UNISON };
enum LfoDest { LD_NONE, LD_PITCH, LD_CUTOFF, LD_AMP, LD_PAN };
enum LfoShape { LS_SINE, LS_TRI, LS_SQUARE, LS_SH, LS_SAWDOWN };
enum MwDest { MW_NONE, MW_CUTOFF, MW_PREDRIVE, MW_FENVDECAY, MW_RESO, MW_SYNC, MW_DECAY, MW_PENVTIME, MW_LFO, MW_GROWL };   // GROWL: post drive + cutoff

struct OscDef {
    int shape = OFF;
    float oct = 0, semi = 0, cents = 0, level = 0;
};

struct Patch {
    const char* name = "";
    const char* cat = "";
    OscDef o[3];
    float noise = 0;              // pink noise level
    bool sync = false;            // osc1 hard-synced to osc2
    float syncSemi = 0;           // osc1 offset above osc2 when synced
    float fb = 0, hpHz = 0;       // overload feedback 0..0.4, pre-ladder high-pass (0 = off)
    float preDb = 0, postDb = 0, asym = 0;
    float fc = 1000, k = 0, kt = 0.5f, env = 0;   // cutoff at note 60, feedback k, keytrack, env amount (oct)
    bool lp12 = false;
    float fa = 1, fd = 300, fsus = 0, fr = 200;   // filter env (ms, 0..1)
    float aa = 1, ad = 1000, as = 1, ar = 200;    // amp env
    float drift = 0.3f, bassComp = 0, velAmp = 0.3f, velF = 0.3f, kMax = 4.0f;
    int mode = MONO;
    int voices = 1;               // poly voices or unison count
    float uniCents = 0, uniSpread = 0, polySpread = 0.5f;
    float glideMs = 0;
    bool glideLegato = false;     // glide only between overlapping notes
    bool phaseReset = false;
    // fixed start phases [unison voice][oscillator] instead of random ones, or null: every hit of a unison stack is the
    // same, but the voices do not start in step (phaseReset would pile them up: +4 LU and 8 dB less mids on Sasquatch)
    const float (*startPhases)[3] = nullptr;
    float penvSt = 0, penvMs = 100;   // pitch envelope on osc 1
    float envPitch = 0;               // ENV AMT also drives a pitch "thump" on all oscillators (st at 0.5)
    float detSpread = 6;              // cents osc 2 / 3 spread apart at full DETUNE
    bool lowPriority = false;         // mono: low-note priority
    bool polyNorm = false;            // poly: bus gain 1/(sounding notes), so stacked zaps do not pile up
    float bendUp = 2, bendDown = 2;
    int lfoShape = LS_SINE;
    float lfoHz = 5, lfoBeats = 0;    // lfoBeats > 0: tempo synced (global LFO)
    float lfoFade = 0, lfoDelay = 0;  // s
    int lfoDest = LD_NONE;
    float lfoDepth = 0, lfoMw = 0;    // depth at wheel 0 + extra at full wheel (cents / oct / 0..1)
    bool lfoUnipolar = false;
    int mwDest = MW_NONE;
    float mwAmt = 0;
    float chorus = 0, chorusHz = 0.5f, chorusMs = 2.0f;
    float dlySend = 0, dlyBeats = 0.5f, dlyFb = 0.3f;
    bool ping = false;
    float revSend = 0, revDecay = 2.0f;
    float gainDb = 0;             // loudness normalisation
    bool accent = false;          // velocity > 100: env x accEnv, filter decay x accDec, level + accDb
    float accEnv = 1.4f, accDec = 0.6f, accDb = 0;
    float driveDefault = 0.5f;    // DRIVE macro position (classic response) that gives the designed sound
    bool os4 = false;             // heavy drive: voices run at 4x (instead of 2x) to keep the saturators clean
    float snap = 0;               // attack transient 0..1 (pitch chirp + pick noise); ATTACK's lower half adds to it
    float duck = 0;               // dB the delay / reverb returns step back while the dry sound plays
    float riseBeats = 0;          // > 0: the note rises for this many beats (tempo-synced attacks), then holds
    float riseSt = 0;             // pitch climb over that rise (st)
    float sub = 0, edge = 0;      // factory settings of SUB / EDGE / WALK (written into the program table)
    int walk = 0;
    // one voice, oscillators exactly in tune and in phase: below its designed setting DETUNE has nothing to take away
    bool locked() const {
        if (o[0].shape == OFF || mode == UNISON || mode == POLY) return false;
        bool alone = true;
        for (const OscDef& d : o) {
            if (d.shape != OFF && d.cents != 0) return false;
            if (&d != &o[0] && d.shape != OFF) alone = false;
        }
        return alone || phaseReset;
    }
    // every note starts with the same phases, so a repeat needs a fresh voice
    bool coherent(bool tight) const { return phaseReset || startPhases || tight; }
};

// Patches are appended here. The Patch parameter is stored as step / kPatchSteps: version 1.0 had 24 patches on
// 23 steps, so patch p keeps its value p/23 at step 4p of the finer grid; newer patches sit half-way between two
// old ones (step 4k + 2), every other step falls to the nearest old patch.
constexpr int kNumOldPatches = 24;
constexpr int kNumPatches = 36;
constexpr int kPatchSteps = 92;            // never change
// level-neutral drive normalisation: A / sat(g * A). Unity while the saturator is linear, constant
// output once it is saturated, so DRIVE changes the timbre far more than the loudness.
float driveNorm(float g, float A = 0.5f);
const Patch& patch(int i);
int patchIndexFromParam(float v);          // param 10 (0..1) -> patch index
float patchToParam(int p);                 // patch index -> param 10
float glideMsToKnob(float ms);             // GLIDE macro value for a glide time (0 = off)
float glideKnobToMs(float v);              // 0 = off

// macro indices (= parameter indices)
enum { mCutoff, mReso, mEnvAmt, mDrive, mGlide, mAttack, mDecay, mDetune, mSpace, mVolume, pPatch,
       pSub, pEdge, pWalk, pResponse, kNumParams };   // since 1.1 (old sessions: all 0)

// ---- WALK patterns: what a held key plays, step by step
struct WalkStep { int8_t semi; uint8_t gate; uint8_t accent; };   // gate in % of a step: 0 = rest, > 100 = slides into the next
struct WalkPattern {
    const char* name;
    float stepBeats;
    int len;
    WalkStep s[16];
};
constexpr int kNumWalks = 9;               // including OFF
const WalkPattern& walkPattern(int i);
int walkFromParam(float v);

// ------------------------------------------------------------------ derived macro values
struct MacroValues {
    float cutOct = 0;        // +-3 oct
    float k = 0;             // ladder feedback after RESO
    float envOct = 0;        // filter env amount (oct)
    float preDb = 0, gPre = 1, preNorm = 1;
    float postDb = 0, gPost = 1, postNorm = 1;
    float glideMs = 0;
    float riseBeats = 0;     // length of a tempo-synced rise after ATTACK (whole octaves)
    float envPitchSt = 0;    // pitch thump (st) from ENV AMT
    float asym = 0;          // post-drive asymmetry
    float agc = 0;           // 0..1: how much the post stage's level is auto-compensated (DRIVE top half)
    float attMul = 1, decMul = 1;
    float attAdd = 0;        // ms added to the attacks in the top half of ATTACK (slow swell)
    float detMul = 1;
    bool tight = false;      // DETUNE at zero: every note starts in phase
    float revSend = 0, dlySend = 0, revFallback = 0, dlyFallback = 0;
    float volGain = 1;
    float snap = 0;          // attack transient 0..1
    float chorusMul = 1;
};
// map the 10 macro knobs onto engine values for patch P (also used for the display texts).
// full = false: the knob curves of version 1.0, kept for sessions saved with it. full = true: the same sound at the
// factory position (factoryKnob), but without dead travel: the factory position of DRIVE, RESO and SPACE moves to
// where the patch really is, DRIVE is spread evenly, ATTACK's lower half adds snap, SPACE also scales the chorus.
void computeMacros(const Patch& P, const float* m, bool full, MacroValues& out);
float factoryKnob(const Patch& P, int macro, bool full);

constexpr int kScopeSize = 8192;
constexpr int kCtl = 16;           // control-rate period (OS samples)
constexpr int kMaxVoices = 20;     // physical voices (12 playing + fade slots)
constexpr int kLogical = 12;       // most patches play 8 of them (Patch::voices)

struct Ctx;

// ------------------------------------------------------------------ voice
struct Vco {
    float phase = 0, dt = 0, dtStep = 0, gain = 0, gainStep = 0;
    int shape = OFF;
    float pw = 0.5f;
};

class Voice {
public:
    void init(int index, float fsOS);
    void seed(uint32_t s);
    void start(const Ctx& c, const Patch& P, int note, float vel, int uni, int uniCount, float fromPitch, bool glide,
               int panSlot, bool panFlip);
    void swellFrom(const Ctx& c, const Patch& P, const Voice& old, float sec);   // right after start(): go on from the level of the voice it replaces
    void legato(const Ctx& c, int note, bool glide);
    void release();
    void kill(float sec);         // fast linear fade (steal / all sound off)
    void hardReset();
    // sub: 0 none, 1 this voice carries the SUB sine (the lowest sounding note), 2 it only makes room (rest of its
    // unison stack)
    void render(const Ctx& c, const Patch& P, int sub, float* L, float* R, int n);

    bool active = false;
    int slot = -1;                // allocator slot, -1 = detached (fading)
    int note = -1;
    int panSlot = -1;             // poly: stereo position in use
    float level() const { return amp_.level(); }
    float curPitch() const { return pitch_; }
    int subRole() const { return subG_ > 0 ? subRole_ : 0; }
    int unisonCount() const { return uniCount_; }
    bool isReleasing() const { return amp_.isReleasing(); }
    float cutoffNow() const { return cutNow_; }   // display: filter cutoff (Hz) and feedback at the last control tick
    float feedbackNow() const { return kNow_; }

private:
    void control(const Ctx& c, const Patch& P);
    void updateEnvParams(const Ctx& c, const Patch& P);

    int index_ = 0;
    float fsOS_ = 96000;
    Vco o_[3];
    synth::BlepBuffer blep_;
    synth::LadderFilter lad_;
    synth::Adsr fenv_, amp_;
    synth::OnePole hp_;
    synth::OnePole preLp1_, preLp2_;   // 18 kHz in front of the mixer saturator (anti-alias)
    synth::AnalogDrift drift_[3];
    synth::Lfo lfo_;
    synth::Noise noise_;
    synth::Rng rng_;
    uint32_t dither_ = 1;

    float vel_ = 0.8f, velGain_ = 1, velF_ = 1;
    bool accent_ = false;
    float pitch_ = 60, target_ = 60;
    float tolPitch_ = 0, tolCutOct_ = 0, tolEnv_ = 1;
    float uniPos_ = 0, panPos_ = 0;   // -1..1 positions
    int uniCount_ = 1;
    float penv_ = 0, penvAll_ = 0;
    synth::OnePole noiseHp_;          // 30 Hz: no sub-audio rumble from the pink noise
    synth::OnePole postHp_[2];        // noise-only patches: 30 Hz after the (asymmetric) post drive
    float lfoSlew_ = 0, lfoAge_ = 0;
    float ctlOct_ = 10, ctlOctStep_ = 0, envOctV_ = 0;
    float ampMod_ = 1, ampModStep_ = 0, ampSm_ = 0;
    float join_ = 1, joinStep_ = 0;   // swellFrom(): fade-in while the old voice fades out
    float panL_ = 0.707f, panR_ = 0.707f, panLStep_ = 0, panRStep_ = 0;
    float fbState_ = 0;
    float pIn_ = 0, pOut_ = 0, agc_ = 1, agcT_ = 1;   // post-drive level compensation (power followers)
    float cutNow_ = 0, kNow_ = 0;
    float ghost_ = 0;                 // level of the DETUNE "ghost" copy of osc 1
    float noiseGain_ = 0;
    int ctlLeft_ = 0;
    bool first_ = true;
    // SUB: clean sine at the note (an octave down above C2); the voice's own lowest partial makes room for it
    int subRole_ = 0;
    float subPh_ = 0, subDt_ = 0, subG_ = 0, subIc1_ = 0, subIc2_ = 0, subA1_ = 0, subA2_ = 0, subA3_ = 0;
    // attack transient: pitch chirp (st) and band-passed noise tick
    float snap_ = 0, snapSt_ = 0, tick_ = 0, riseV_ = 0;
    synth::OnePole tickHp_, tickLp_;
    // last applied envelope scaling (recompute only on change)
    float envKey_[4] = {-1, -1, -1, -1};
};

// shared per-chunk context for the voices
struct Ctx {
    float fsOS = 96000;
    // per-rate constants (per instance: every instance can run at its own rate)
    float smC = 0.03f, fbC = 0.3f, slewC = 0.5f, agcC = 0.001f, subC = 0.001f, subLock = 0.01f, tickC = 0.99f, snapC = 0.99f;
    void setRate(float f);
    float bendSt = 0, mw = 0, cc74Oct = 0;
    float subGain = 0;            // SUB amplitude at the voice output (patch gain already divided out)
    float subNorm = 1;            // subGain -> 0..1
    float invGain = 1;            // 1 / patch gain
    float bpm = 120;
    MacroValues mv;
    float glideCoef = 1;
    bool glideOn = false;
    float lfoGlobal = 0;
    float ladderIn = 0.7f;
    float makeup = 1;
    MacroValues prev;             // mv of the previous chunk: render() ramps the drive gains from it
    float invN = 0;               // 1 / OS samples of this chunk
    bool ramp = false;
};

// ------------------------------------------------------------------ EDGE
// Adds a driven copy of what is above ~250 Hz: out = x + amount * drive(high-passed x). Nothing is taken away and the lows
// stay as they are, so a bass keeps its weight and gets a midrange that is heard behind guitars. Runs on the oversampled bus.
class EdgeDrive {
public:
    void setSampleRate(float fsOS);
    void reset();
    void process(float* L, float* R, int n, float a0, float a1);   // amount ramps from a0 to a1
private:
    struct Ch { float ic[4] = {}, lp[2] = {}, hp = 0; };
    Ch c_[2];
    float a1_ = 0, a2_ = 0, a3_ = 0, lpC_ = 0.3f, hpC_ = 0.01f, dc_ = 0;
};

// ------------------------------------------------------------------ engine
class Engine {
public:
    Engine();
    void prepare(double fs, int maxBlock);
    void reset();
    // params: kNumParams normalized values
    void process(float* outL, float* outR, int n, const MidiEvent* ev, int numEv, const Transport& tr,
                 const float* params);

    int currentPatch() const { return cur_; }
    double sampleRate() const { return fs_; }
    int oversampling() const { return os_; }

    // ---- GUI feed (written by the audio thread, read lock-free by the editor)
    std::atomic<float> scope[kScopeSize];
    std::atomic<int> scopeWrite{0};
    std::atomic<float> scopeHz{110.0f};
    std::atomic<int> voicesActive{0};
    std::atomic<int> noteCounter{0};
    std::atomic<float> outPeak{0.0f};
    std::atomic<int> walkStep{-1};           // step WALK plays right now, -1 = not running
    std::atomic<int> lastVelocity{0};        // of the newest note
    std::atomic<int> limitCounter{0};        // blocks in which the safety clipper had to work
    std::atomic<float> cutoffNow{0.0f};      // filter of the newest sounding voice (Hz, envelope and wheel included); 0 = silent
    std::atomic<float> feedbackNow{0.0f};
    std::atomic<float> voiceHz[kLogical];    // every voice in use: pitch and envelope level (level 0 = free)
    std::atomic<float> voiceLevel[kLogical];
    std::atomic<int> guiView{0};             // which display the editor shows; lives here so it survives closing the window

    // ---- test hooks
    int activeVoiceCount() const;
    bool switching() const { return switchState_ != 0; }

private:
    void applyPatch(int idx);
    void handleEvent(const MidiEvent& e);
    // keys -> (WALK) -> note priority -> allocator
    void keyOn(int note, int vel);
    void keyOff(int note);
    void keysPedal(bool down);
    void clearKeys();
    void noteOn(int note, int vel);
    void noteOff(int note);
    void walkSet(int pattern);
    void walkSync(const Transport& tr);
    void walkFire(int64_t step);
    void walkRelease(int keep = -1);
    void walkRun();
    int walkSamples(int n) const;
    void allocOn(int note, int vel);
    void allocOff(int note);
    void applyVoiceEvents(const synth::VoiceEvent* ev, int n, bool wasHeld);
    int freeVoice();
    void killAll(bool hard);
    void switchPatch();
    void renderChunk(float* L, float* R, int n);
    void updateMacros(int n);
    void publish();                    // GUI feed, once per process()

    double fs_ = 48000;
    int os_ = 2;
    float fsOS_ = 96000;
    int cur_ = 0;
    const Patch* P_ = nullptr;

    Voice voices_[kMaxVoices];
    int phys_[kLogical];
    synth::VoiceAllocator<kLogical> alloc_;
    synth::VoiceEvent evBuf_[kLogical * 2];
    int lastNote_ = -1;
    bool pedal_ = false;
    // physical keys, for WALK (kept up to date while it is off, so it can be switched in on a held note)
    struct Key { bool down = false, pedal = false; uint8_t vel = 0; uint32_t order = 0; };
    Key keys_[128];
    int keyCount_ = 0;                 // keys down or held by the pedal
    uint32_t keyOrder_ = 0;
    int walk_ = 0;
    double walkPpq_ = -1e30;           // song position the host gave for the block before
    double walkBeat_ = 0, walkGateOff_ = 0;   // song position (beats) of the current sample; where the playing step ends
    int64_t walkNext_ = 0;             // next step to fire (absolute, counted from song position 0)
    int64_t walkBase_ = 0;             // step that plays entry 0 of the pattern
    bool walkPlaying_ = false;         // locked to the host's song position
    int walkNotes_[kLogical];
    int walkN_ = 0;
    // low-note priority (mono patches with lowPriority): keys held + velocity, note given to the allocator
    bool held_[128] = {};
    uint8_t heldVel_[128] = {};
    int lowCur_ = -1;

    // controllers
    float mwRaw_ = 0, pressRaw_ = 0, bendRaw_ = 0;
    float exprRaw_ = 1, cc74Raw_ = 0;
    synth::Smoother mwSm_, bendSm_, exprSm_, cc74Sm_;

    // macros
    float params_[kNumParams] = {};
    synth::Smoother macroSm_[10], subSm_, edgeSm_;
    bool full_ = true, wasFull_ = true;   // knob response (pResponse)
    bool edgeOn_ = false;
    Ctx ctx_;
    float lastBpm_ = 120;

    synth::Lfo globalLfo_;

    // bus at fsOS
    static constexpr int kChunk = 32;
    float busL_[kChunk * 4], busR_[kChunk * 4];
    synth::Oversampler<2> decL_, decR_;
    synth::Oversampler<4> dec4L_, dec4R_;
    int baseOs_ = 2;
    synth::LinearRamp busRamp_;
    int switchState_ = 0;              // 0 idle, 1 fading out, 2 fading in
    int pendingPatch_ = 0;
    static constexpr int kQueue = 1024;
    MidiEvent queue_[kQueue];
    int queueN_ = 0;
    void enqueue(const MidiEvent& e);
    int fxHold() const;                // silent samples before the effects may sleep: longer than one echo
    void clearFx();
    bool panFlip_ = false;             // poly: the image of a note that starts from silence alternates
    // poly glide: the notes of the chord before this one (chord = notes within 30 ms)
    int chord_[kLogical], chordN_ = 0, lastChord_[kLogical], lastChordN_ = 0;
    int64_t chordAt_ = -1000000, now_ = 0;

    // FX
    synth::DcBlocker dcL_, dcR_;
    synth::Chorus chorus_;
    synth::StereoDelay delay_;
    synth::Reverb reverb_;
    EdgeDrive edge_;
    synth::OnePole revHpL_, revHpR_;
    synth::Smoother chorusMix_, dlyGain_, revGain_, volSm_;
    synth::LinearRamp dlyFade_;
    synth::LinearRamp fxKillFade_;     // CC120: fade the effect returns, clear them, fade back
    bool fxKillPending_ = false;
    int fxKillHold_ = 0;               // samples the returns stay muted (the dry voice tails die first)
    // mono maker at the output: Linkwitz-Riley high-pass (280 Hz) on the side signal of effects and unison stacks.
    // The side of panned poly voices goes through a one-pole high-pass instead: the phase of the steep one would put a
    // note on the opposite side below 400 Hz.
    synth::Svf sideHp_[2];
    synth::OnePole panHp_;
    synth::Smoother panW_;             // 1 on poly patches
    float duckEnv_ = 0, duckAtk_ = 0.01f, duckRel_ = 0.0001f, duckAmt_ = 0, duckDepth_ = 0;
    float dlyBeats_ = 0.5f, dlyFb_ = 0.3f;
    bool dlyPendingClear_ = false;
    float curDlyBeats_ = -1;
    int fxSilent_ = 0;
    float patchGain_ = 1;
    synth::LinearRamp polyG_;          // polyNorm gain
    bool fresh_ = true, macroDirty_ = true;
    float m_[10] = {};
};

} // namespace bigfoot
