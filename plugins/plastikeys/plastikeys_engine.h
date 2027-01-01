#pragma once
// Plastikeys engine: 80s home-keyboard / phase-distortion synth.
//
//  MIDI -> VoiceAllocator (12 voices) + 6 steal-fade slots
//  voice: [line 1 PD osc]--DCA1--+--(SINGLE | DOUBLE 1+1' | DUAL 1+2' | RING)--DC block--pan--> bus
//         [line 2 PD osc]--DCA2--+
//         per voice: pitch (note, bend, glide, pitch env, LFO), DCW env x2, DCA env x2, LFO
//  bus -> DRIVE (tanh, 2x oversampled) -> CRUNCH (rate/bit reducer + reconstruction LP)
//      -> TONE (2-pole LP) -> BITE (driven upper band, added) -> GATE (tempo-synced)
//      -> CHORUS (BBD) | ENSEMBLE -> SPEAKER (small keyboard speaker) -> DELAY (ping-pong)
//      -> REVERB (FDN) -> trim * VOLUME -> safety soft clip (CLASSIC) | limiter (FULL)
//
// Everything that allocates (wavetable banks, delay lines) happens in the constructor/prepare().
// process() is allocation- and lock-free; patch switches fade out (8 ms, 3 ms when only tails ring), then switch.
#include <atomic>
#include <cstdint>
#include "core/plugin_core.h"
#include "synth/synth.h"
#include "synth/output_stage.h"

namespace pk {

// ------------------------------------------------------------------ patch description
enum Wave : uint8_t { Saw, Square, Pulse, DSine, SawPulse, Reso1, Reso2, Reso3, Organ, Choir, NumWaves };
enum class VMode : uint8_t { Poly, Mono /* retrigger */, Legato };
enum class LineMode : uint8_t { Single, Double /* 1+1' */, Dual /* 1+2' */, Ring };
enum class ChorusMode : uint8_t { CZ, Ensemble };

struct Stage { float tgt, ms; };
// start level, up to 3 stages (target, time). sus = index of the sustain stage (-1: none; the
// envelope then holds its last target). relMs < 0: DCA uses the patch release, DCW holds.
struct EnvDef {
    float start = 0;
    int n = 0;
    Stage st[3] = {};
    int sus = -1;
    float relTgt = 0, relMs = -1;
};
struct LineDef {
    Wave a = Saw, b = Saw;   // b != a: the two shapes alternate every cycle (sub-octave)
    float semis = 0;         // pitch offset in semitones (octave * 12 + notes + cents / 100)
    float level = 1;
    EnvDef dcw, dca;
    float kfW = 0, kfA = 0;  // key follow 0..9: DCW darker / DCA faster towards the top
    float noise = 0;         // noise modulation of the phase (cycles)
};
struct ModDef {              // mod wheel (CC1) destinations, all scaled by the wheel 0..1
    float dcw = 0;           // line 1 DCW (+ line 2 when it is a copy)
    float dcwL2 = 0;         // line 2 DCW
    float vib = 0;           // vibrato cents
    float trem = 0;          // tremolo depth
    float noise = 0;         // noise modulation
    float l2Pitch = 0;       // line 2 pitch in semitones
    float l2Level = 0;       // line 2 level
    float l2Floor = 0;       // line 2 sustained level (follows line 1's DCA)
    float lfoDcw = 0;        // LFO -> DCW depth (auto-wah)
    bool gateSwitch = false; // >= 0.55: gate 1/32, <= 0.45: patch division
};
struct PatchDef {
    const char* name = "";
    const char* cat = "";
    VMode vmode = VMode::Poly;
    float glideMs = 0;       // per octave, legato notes only
    LineMode lines = LineMode::Single;
    float detune = 0;        // cents, split +-detune/2 between the lines
    float ringMix = 0;
    LineDef l1, l2;
    float relMs = 100;       // default DCA release
    float velAmp = 0.4f, velDcw = 0.15f, velL2 = 0;
    float pitchEnvSt = 0, pitchEnvMs = 0;  // start offset (semitones) ramping to 0
    float lfoHz = 5.5f, lfoDelayMs = 0, lfoFadeMs = 0, lfoVib = 0, lfoDcw = 0, lfoAmp = 0;
    bool lfoRand = false;
    float driveDb = 0, crunch = 0, toneHz = 16000;
    ChorusMode chorusMode = ChorusMode::CZ;
    float chorusMix = 0;
    float delayBeats = 0, delayMix = 0, delayFb = 0;
    float revMix = 0, revRt = 1.6f;
    float gateBeats = 0, gateDepth = 0;
    float trimDb = 0;        // level of v1.0 / v1.1 (RESPONSE = CLASSIC)
    ModDef mod;
    // ---- since v1.2
    bool lowMono = false;    // treat like a BASS patch: no spread, locked fundamental (set for BASS)
    float trimFull = 0;      // level in RESPONSE = FULL: matched in LUFS over a phrase in the patch's range
    float brightDb[4] = {};  // FULL: level correction at BRIGHT 0, 25, 75, 100 % (0 dB at 50 %)
    float bite = 0, speaker = 0;   // factory settings of BITE / SPEAKER
    float speakerDb[3] = {};       // level correction at SPEAKER 50, 75, 100 % (0 dB at 0)
    float lfoVowel = 0;      // LFO -> formants of the CHOIR wave, octaves
};

float speakerLevelDb(const PatchDef& p, float speaker);
int numPatches();
const PatchDef& patch(int i);

// ---- Patch parameter grid (persistent format)
// Since v1.1 the stepped Patch parameter has a fixed 64-slot grid: patch i is stored as i / 63, so
// appending patches never moves a saved value or an automation point again. Slots past the last patch
// play the last patch. v1.0 used the 23-patch grid i / 22. A project saved by v1.0 has no Compat
// parameter; it loads with Compat = 0 ("V1.0 list"), which keeps reading Patch - including Patch
// automation recorded in that project - on the old grid, until a patch is chosen in the editor.
constexpr int kPatchSteps = 63;      // Patch stepCount (64 slots)
constexpr int kV10PatchSteps = 22;   // v1.0: 23 patches
constexpr int kV11Patches = 24;      // v1.1: slots 24 .. 63 played the last one, Fretless
inline float patchValue(int i) { return (float)i / (float)kPatchSteps; }
inline int patchIndexOf(float patchV, float compatV) {
    const int steps = compatV >= 0.5f ? kPatchSteps : kV10PatchSteps;
    const int i = (int)(patchV * (float)steps + 0.5f);
    const int n = numPatches();
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

// ------------------------------------------------------------------ macro knobs (0.5 = as designed)
enum Macro { kBright, kSweep, kAttack, kDecay, kRelease, kDetune, kChorus, kCrunch, kSpace, kVolume, kNumMacros };

namespace macro {
// full = RESPONSE FULL: the same value at the centre, a finer start of the upper half
float attackSec(float a, float sec, bool full = false);   // ATTACK scaling of a rising stage
float decaySec(float d, float sec);    // DECAY scaling of a falling stage
float decaySustainMul(float d);        // DECAY < 0.5 lowers the DCA sustain (level domain)
float releaseSec(float r, float sec, bool full = false);
float detuneCents(float r, float patchCents);
float doubleLevel(const PatchDef& p, float r);  // single-line patches: 1' copy level
float ringFineCents(float r);
float spread(float r);
float chorusMix(const PatchDef& p, float k);
float chorusDepthMul(float k);
float crunchAmount(const PatchDef& p, float k);
float delayMix(const PatchDef& p, float s);
float reverbMix(const PatchDef& p, float s);
float reverbRt(const PatchDef& p, float s);
float volumeGain(float v);
float brightTone(float b);             // TONE cutoff multiplier
float bright(float e, float b);        // DCW level after BRIGHT
float sweepMul(float s);
bool dcwStatic(const EnvDef& e);
float crunchRateHz(float c);           // c 0..1 as in v1.0; FULL goes on to kCrunchTop
float crunchBits(float c);
constexpr float kCrunchTop = 1.6f;     // 3.9 kHz, 5.5 bits
}

// RESPONSE. CLASSIC is the knob behaviour of v1.0 / v1.1: 0.5 = as designed for every knob, so a knob is
// dead on one side when the patch has nothing to take away. FULL starts such a knob at its end instead
// (CRUNCH and CHORUS at the amount of the patch, SPACE on dry patches, DETUNE where there is no detune,
// SWEEP without a sweep at 0; DECAY of a held sound without a decay at 1). factoryKnob() is that start.
float factoryKnob(const PatchDef& p, int macro, bool full);
bool toneStatic(const PatchDef& p);    // no DCW movement at all
bool noDecay(const PatchDef& p);       // nothing falls while a key is held
bool thickable(const PatchDef& p);     // DETUNE adds a detuned copy of line 1
bool isDry(const PatchDef& p);         // no reverb and no echo
// Where a knob has to stand in the other RESPONSE to mean the same: the FULL light moves the knobs with it.
float convertKnob(const PatchDef& p, int macro, float v, bool toFull);

struct MacroVals {                     // what the ten knobs mean for one patch
    bool full = false;
    float bright = 0.5f, sweep = 0.5f, blip = 0;      // blip: note-on tone blip of static patches, 0..1
    float attack = 0.5f, snap = 0;                    // snap: extra pick transient, 0..1
    float decay = 0.5f, susMul = 1, release = 0.5f;
    float detCents = 0, dbl = 0, dblCents = 0, spread = 0.25f;   // dbl: level of the detuned copy
    float chorusMix = 0, chorusDepth = 1, chorusRate = 1;
    float crunch = 0, delayMix = 0, revMix = 0, revRt = 1, volume = 1;
};
MacroVals computeMacros(const PatchDef& p, const float* knobs, bool full);

// everything the plugin passes to the engine per block
struct Controls {
    float knob[kNumMacros] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    float bite = 0, speaker = 0, touch = 0.5f;
    int octave = 0;
    bool full = false;
};

// ------------------------------------------------------------------ ROM waves (organ / choir)
// Additive tables, quantised to 8 bits (periodic grit, not aliasing) and re-band-limited per
// octave by synth::WavetableBank. Choir has one frame per octave of f0 (formants are fixed in Hz).
struct RomBanks {
    synth::WavetableBank organ, choir;
    static constexpr int kChoirFrames = 9;   // f0 centres at MIDI 24, 36, ... 120
    RomBanks();
};
const RomBanks& romBanks();

// ------------------------------------------------------------------ PD oscillator
// Local extension of synth::PdOsc (same shapes and 2x half-band scheme) with: phase-noise
// modulation, analytic DC removal for PULSE / SAWPULSE / DSINE, and the two ROM waves.
class PdLine {
public:
    void setShapes(Wave a, Wave b) { a_ = a; b_ = b; }
    void reset(float phase) { phase_ = phase; odd_ = false; hb_.reset(); }
    void setRomPos(float pos) { romPos_ = pos; }
    // log2(fs / 48000): the PULSE width map is anchored at 48 kHz, so the timbre does not follow the rate
    void setRateOct(float oct) { rateOct_ = oct; }
    float phase() const { return phase_; }
    // dt = f / fs (host rate), amount = DCW 0..1, noiseOff = phase offset (cycles)
    // dt = f / fs, log2dt = log2(dt) (the voice knows it from the pitch: no per-sample log)
    float process(float dt, float log2dt, float amount, float noiseOff) {
        float y0, y1;
        process2x(dt, log2dt, amount, noiseOff, y0, y1);
        return hb_.down(y0, y1);
    }
    // the two 2x-rate samples, not decimated (RING multiplies the lines at the 2x rate)
    void process2x(float dt, float log2dt, float amount, float noiseOff, float& y0, float& y1);
    float down(float y0, float y1) { return hb_.down(y0, y1); }
    // the waveform without band-limiting tricks (GUI display, tests): dt = 2x-rate increment
    static float shape(Wave s, float p, float dt, float d);
    static float mean(Wave s, float dt, float d);
    // fast path: the per-shape parameter (knee / width / resonance multiple) computed once per sample
    static float param(Wave s, float dt, float d);
    static float paramL(Wave s, float h, float log2h, float d, float rateOct = 0.0f);
    static float shapeP(Wave s, float p, float prm, float d);
    static float meanP(Wave s, float prm, float d);
    static float romDisplay(Wave w, float p, float d, float note);

private:
    synth::Halfband2x<8> hb_{0.0406};
    float phase_ = 0, romPos_ = 0, rateOct_ = 0;
    Wave a_ = Saw, b_ = Saw;
    bool odd_ = false;
    static inline float wrap(float p) { return p >= 1.0f ? p - 1.0f : (p < 0.0f ? p + 1.0f : p); }
    inline void step(float h) {
        phase_ += h;
        if (phase_ >= 1.0f) { phase_ -= 1.0f; if (a_ != b_) odd_ = !odd_; }
    }
    static void romTables(Wave w, float dt, float romPos, const float*& t0, const float*& t1, float& ff);
    // 4-point Hermite: linear reads left noise at -52 dB on low notes (256..512 harmonics in 2048 points)
    static inline float romRead(const float* t, int i, float f) {
        constexpr int M = synth::WavetableBank::kSize - 1;
        const float a = t[(i - 1) & M], b = t[i], c = t[i + 1], e = t[(i + 2) & M];
        const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * e, c3 = 0.5f * (e - a) + 1.5f * (b - c);
        return ((c3 * f + c2) * f + c1) * f + b;
    }
    static inline float rom(float p, float d, const float* t0, const float* t1, float ff) {
        p = wrap(p);
        const float x = p * (float)synth::WavetableBank::kSize;
        int i = (int)x;
        if (i >= synth::WavetableBank::kSize) i = synth::WavetableBank::kSize - 1;
        const float fr = x - (float)i;
        float r = romRead(t0, i, fr);
        if (t1) r += ff * (romRead(t1, i, fr) - r);
        const float c = synth::cosLut(synth::sineTable(), p);
        return c + d * (r - c);
    }
};

// ------------------------------------------------------------------ multi-stage envelope
// Linear segments in a "level" domain (CZ-like rates: a stage keeps its slope when it starts
// from a different level). DCA amplitude = level^2.
struct EnvRt {
    float level = 0, target = 0, rate = 0;
    int stage = 0, n = 0, sus = -1;
    bool hold = true, released = false, ended = true;
    float tgt[6] = {}, len[6] = {};   // effective stages (samples)
    float relTgt = 0, relLen = 1;
    float relSec = 0.1f, relKf = 1;   // the patch's release, for a RELEASE knob that moves during the note
    bool relHold = false;

    void begin(int i, float from);
    void start(bool fresh, float startLevel);  // tgt/len/n/sus filled by the caller
    void release();
    inline float next() {
        if (!hold) {
            if (level < target) { level += rate; if (level >= target) arrive(); }
            else { level -= rate; if (level <= target) arrive(); }
        }
        return level;
    }
    void arrive();
    bool silent() const { return ended && level <= 0.0f; }
};

// ------------------------------------------------------------------ crunch (sample-rate / bit reducer)
class Crunch {
public:
    void prepare(float fs);
    void reset();
    void setAmount(float c);    // 0 = bypass (bit exact), 1 = 9.38 kHz / 8-bit linear, up to macro::kCrunchTop
    inline void process(float& l, float& r) {
        const float mixT = amount_ > 0.0f ? 1.0f : 0.0f;
        if (mix_ <= 0.0f && mixT <= 0.0f) return;
        acc_ += ratio_;
        if (acc_ >= 1.0f) { acc_ -= 1.0f; hl_ = quant(l); hr_ = quant(r); ++holds_; }
        const float cl = recL_.process(hl_), cr = recR_.process(hr_);
        mix_ += mixT > mix_ ? mixStep_ : -mixStep_;
        mix_ = synth::clampf(mix_, 0.0f, 1.0f);
        l += (cl - l) * mix_;
        r += (cr - r) * mix_;
    }
    float amount() const { return amount_; }
    float rateHz() const { return fsv_; }
    float stepSize() const { return 1.0f / levels_; }
    long holds() const { return holds_; }
private:
    float fs_ = 48000, amount_ = 0, ratio_ = 1, acc_ = 1, hl_ = 0, hr_ = 0, levels_ = 32768, mu_ = 0, invLogMu_ = 0;
    float mix_ = 0, mixStep_ = 0.002f, fsv_ = 40000;
    long holds_ = 0;
    synth::Svf recL_, recR_;
    float quant(float x) const;
};

// ------------------------------------------------------------------ BITE
// A driven copy of everything above ~200 Hz, added to the signal: mids for small speakers and a dense
// mix. Nothing is removed and the lows stay as they are. norm = the patch level, so that every patch
// drives it alike. The whole signal goes through the oversampler and the band is added there, so both
// share one delay: added at the host rate, the late copy would cut a notch around 5 kHz.
class Bite {
public:
    void prepare(float fs);
    void reset();
    void process(float& l, float& r, float amount, float norm, bool mono, float mix);   // mix: fade against the undelayed input
private:
    struct Ch { synth::Svf h1, lp; synth::OnePole h2; synth::Oversampler<4> os; } c_[2];
    float one(Ch& c, float x, float drive, float out);
    float dc_ = 0;
};

// ------------------------------------------------------------------ SPEAKER
// The little speaker of a home keyboard: the band narrows to 300 Hz .. 4 kHz with a peak near 1.3 kHz,
// the cone distorts softly and the image folds to mono as the amount goes up.
class Speaker {
public:
    void prepare(float fs);
    void reset();
    void setAmount(float s, float levelDb = 0);     // per control tick
    void process(float& l, float& r, float amount, float norm);
private:
    struct Ch { synth::Svf hp, lp, pk; } c_[2];
    float set_ = -1, db_ = 0, gain_ = 1, peak_ = 0, drive_ = 1;
};

// ------------------------------------------------------------------ voice
struct Line {
    PdLine osc;
    EnvRt dcw, dca;
    synth::DcBlocker dc;
    float semis = 0;        // static pitch offset (incl. detune split)
    float dcwStaticLvl = 0; // SWEEP pivot (sustain / final DCW level)
    float kfW = 1;          // DCW key-follow multiplier for this note
    bool dcwStatic = false;
};
struct Voice {
    bool active = false, gate = false, killing = false;
    int note = -1;
    float key = 60;         // note + OCTAVE
    float vel = 0, velAmp = 1, velDcw = 0, velL2 = 1;
    float pitch = 60, pitchTarget = 60, glideStep = 0;
    float pe = 0, peStep = 0;
    int peLeft = 0;
    float lfoPhase = 0, lfoFade = 1, lfoFadeStep = 1;
    int lfoDelay = 0;
    float blip = 0, blipStep = 0, blipAmt = 0;
    float snap = 0, snapAmt = 0;
    float kill = 1, killStep = 0;
    float noiseAcc = 0, noiseVal = 0;
    synth::Rng rng;
    uint32_t age = 0;
    Line l[2];
    PdLine thick;              // FULL: DETUNE's copy of line 1 on two-line patches without a detune
    synth::DcBlocker thickDc;
    synth::Svf lowLock;        // bass: the detuned line only works above the fundamental
    synth::DcBlocker ringDc;   // ring products of harmonic lines carry DC
    synth::Halfband2x<8> ringHb{0.0406};   // the ring product is formed at the 2x rate
};

// ------------------------------------------------------------------ GUI feed (audio thread writes, GUI reads)
struct GuiFeed {
    static constexpr int kScope = 4096;      // about 24000 points per second at every sample rate
    std::atomic<float> scope[kScope];
    std::atomic<int> scopePos{0};
    std::atomic<float> dcw{0.0f};       // DCW level of the newest sounding voice (line 1)
    std::atomic<int> voices{0};
    std::atomic<int> notes{0};          // note-on counter (MIDI LED)
    std::atomic<int> patch{0};          // patch the engine is playing
    std::atomic<bool> idle{true};
    // one word per voice: key | velocity << 7 | key held << 14 | level 0..255 << 15 | note-on number << 23; 0 = silent
    static constexpr int kVoiceSlots = 12;
    std::atomic<uint32_t> voice[kVoiceSlots] = {};
    std::atomic<int> lastKey{-1};       // newest key played
    std::atomic<float> dcw2{0.0f};      // as dcw, line 2
    std::atomic<float> levL{0.0f}, levR{0.0f}, low{0.0f};   // output peaks with a 120 ms fall; low = below 150 Hz
    std::atomic<float> bend{0.0f}, wheel{0.0f};
    std::atomic<float> beat{-1.0f};     // position in the bar of four beats while the host plays, else -1
    GuiFeed() { for (auto& s : scope) s.store(0.0f, std::memory_order_relaxed); }
};

// ------------------------------------------------------------------ engine
class Engine {
public:
    static constexpr int kVoices = 12, kFadeSlots = 2 * 12, kCtl = 32;

    Engine();
    void prepare(double fs, int maxBlock);
    void reset();
    // controls and patch index are read at block start
    void process(const MidiEvent* ev, int nev, const Transport& tr, const Controls& ctl, int patchIdx,
                 float* outL, float* outR, int n);
    int currentPatch() const { return cur_; }
    int activeVoices() const;
    double sampleRate() const { return fs_; }

    GuiFeed feed;

    // ---- test hooks
    bool dbgNoLfo = false, dbgNoPitchEnv = false, dbgFxBypass = false, dbgNoNoise = false;
    float* dbgGate = nullptr;   // per-sample gate gain trace (test)
    size_t dbgGateLen = 0, dbgGatePos = 0;
    const Crunch& crunch() const { return crunch_; }
    float limiterGain() const { return lim_.gain(); }
    float dbgVoicePitch(int i) const { return v_[i].pitch; }
    bool dbgVoiceActive(int i) const { return v_[i].active; }
    float dbgVoiceDcw(int i, int line) const { return v_[i].l[line].dcw.level; }
    int dbgVoiceNote(int i) const { return v_[i].note; }
    float delaySeconds() const { return delaySec_; }

private:
    float fs_ = 48000.0f, log2Ref_ = -6.768184f;   // log2(440 / fs)
    int cur_ = 0;
    const PatchDef* P_ = nullptr;
    bool bass_ = false;          // BASS category or lowMono: no stereo spread, locked fundamental
    synth::VoiceAllocator<kVoices> alloc_;
    Voice v_[kVoices];
    Voice fade_[kFadeSlots];
    uint32_t age_ = 0;
    synth::Rng rng_{0x5EED1234u};
    Controls ctl_;
    MacroVals mv_;
    bool pedal_ = false;
    float press_ = 0, expr_ = 1, tilt_ = 0;   // aftertouch, CC11, CC74 (used in FULL)

    // smoothed controls
    synth::Smoother sBend_, sMod_, sBright_, sSweep_, sDetune_, sChorus_, sDelay_, sRev_, sVol_, sDouble_, sSpread_, sBite_, sSpk_, sRt_;
    float bend_ = 0, mod_ = 0;
    float bendBuf_[kCtl], modBuf_[kCtl];
    float busL_[kCtl], busR_[kCtl];
    uint64_t clock_ = 0;

    // FX
    synth::Oversampler<2> osL_, osR_;
    synth::DcBlocker driveDcL_, driveDcR_;
    Crunch crunch_;
    synth::Svf toneL_, toneR_;
    synth::Svf chHpL_, chHpR_;   // chorus / ensemble work above ~160 Hz: the lows stay dry and mono
    synth::Chorus chL_, chR_;
    synth::Ensemble enL_, enR_;
    Bite bite_;
    Speaker spk_;
    bool spkOn_ = false;
    float biteMix_ = 0;          // 0 = BITE bypassed; a 10 ms fade hides its delay when it is switched
    synth::StereoDelay delay_;
    synth::Reverb reverb_;
    synth::Svf rvHpL_, rvHpR_;   // FULL, dry bass patches: only the band above 150 Hz goes to the room
    synth::SafetyLimiter lim_;
    float trim_ = 1;             // level of the patch (CLASSIC or FULL)
    float driveG_ = 1, driveComp_ = 1;
    float revRtSet_ = -1;
    float brightPrev_ = 0.5f, brightCur_ = 0.5f, sweepPrev_ = 0.5f, sweepCur_ = 0.5f;
    float dblLevel_ = 0, spread_ = 0.25f;
    float lineDet_[2] = {0, 0}, thickDet_ = 0;
    bool thick_ = false, lock_ = false;
    float pkL_ = 0, pkR_ = 0, pkLow_ = 0, lowSt_ = 0;   // GUI meters
    int scDec_ = 2, scCnt_ = 0;
    float scAcc_ = 0;
    int blockPos_ = 0;
    float delaySec_ = 0.5f;
    float gate_ = 1;
    double gateFree_ = 0, gateLastCoarse_ = 0;
    bool gateFastWant_ = false;
    double ppq_ = 0, bpm_ = 120;
    bool playing_ = false;
    bool gateFast_ = false;

    // patch switching
    int pending_ = -1;
    float swGain_ = 1, swStep_ = 0;
    struct PendingNote { int note; float vel; };
    PendingNote pend_[16];      // notes that arrived during a patch fade
    int numPend_ = 0;
    PendingNote held_[16];      // keys physically down, oldest first (replayed on a patch switch)
    int numHeld_ = 0;
    // note-ons per key not yet matched by a note-off. Mono / legato patches skip a note-off while a newer
    // note-on of the same key is still down (on E, on E, off E: the second E keeps sounding).
    uint8_t keyOns_[128] = {};
    void keyDown(int note, float vel);
    void keyUp(int note);

    // idle
    bool idle_ = true;
    int silent_ = 0;

    void applyPatch(int p);
    void setupReverb();
    void updateMacros();
    float modTarget() const;
    float brightTarget() const;
    float volumeTarget() const;
    void snapControls();
    void wake();
    void clearFx();
    void handleEvent(const MidiEvent& e);
    void noteOn(int note, float vel);
    void noteOff(int note);
    void applyVoiceEvents(const synth::VoiceEvent* ev, int n);
    void startVoice(Voice& v, int note, float vel, bool fresh, bool legato);
    void releaseVoice(Voice& v);
    float attackNow() const;
    void killAll(float sec);
    void setupEnvs(Voice& v, bool fresh);
    void controlTick();
    void renderVoice(Voice& v, int n, float* L, float* R);
    void renderSegment(int n, float* outL, float* outR);
    void feedVoices(int n);
    float voiceLevel(const Voice& v) const;
    bool voiceDone(const Voice& v) const;
};

} // namespace pk
