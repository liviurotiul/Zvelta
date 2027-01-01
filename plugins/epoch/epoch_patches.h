#pragma once
// Epoch patch data model. Every engine setting is fixed per patch (preset-first design); the
// 10 macro knobs only tweak the current patch.
#include <cstdint>

namespace epoch {

enum class Osc : uint8_t { None, Saw, Saw2, SS7, Pulse, Wt, Sine, Fm, Shepard };
enum class Filt : uint8_t { Off, Lad24, Lad12, SvfLp, SvfBp, Formant };
enum class Riser : uint8_t { None, Rise, Fall, Swell, Shepard };
constexpr int kHitVariants = 5;          // phase sets a strike() patch goes through, one per hit
enum Wavetable { WT_ORGAN = 0, WT_HOLLOW, WT_GLASS, WT_SOFTBRASS, WT_COUNT };

struct OscDef {
    Osc type = Osc::None;
    float semi = 0, cents = 0, db = 0;
    float detune = 0;       // SAW2: +-cents, SS7: 0..1 (Szabo knob)
    float mix = 0.5f;       // SS7 side mix
    float spread = 0;       // stereo spread 0..1 (SAW2 / SS7)
    bool hpF0 = false;      // JP-style 1-pole HP at f0 (SS7 pads)
    float pw = 0.5f;        // PULSE width
    int wt = WT_ORGAN;      // WT bank
    float morph = 0;        // WT frame position 0..1
    float fmRatio = 1, fmI0 = 0, fmI1 = 0, fmTau = 1;   // FM: index decays I0 -> I1 (radians), tau s
};

struct Patch {
    const char* name = "";
    const char* cat = "";
    const char* hint = "";     // play hint (CRT, <= 16 chars)
    const char* mwText = "";   // what the mod wheel does (CRT, <= 16 chars)

    OscDef a, b;
    float subOct = -1;         // SUB octave relative to OSC A (0, -1, -2)
    float ring = 0;            // ring-mod amount A*B
    // noise layer
    int noise = 0;             // 0 off, 1 white, 2 pink
    float noiseDb = -60, noiseBp = 0, noiseQ = 1, noiseLp = 0;
    bool noiseAD = false;      // own AD envelope instead of following the VCA
    float noiseA = 0, noiseD = 0.04f;
    float voiceDriveDb = 0;
    // filter
    Filt filt = Filt::Off;
    float cut = 16000, reso = 0, kt = 0, envSt = 0, velSt = 0, hp1 = 0, q = 1.0f;
    float velEnv = 0;          // fraction of the filter env amount that follows velocity
    float vowel = 0;           // formant path position 0..1 (U, O, A, EE)
    float fmtShift = 1.0f;     // E3: formant frequency scale (0.84 = low male chant, 1.22 = soprano)
    // envelopes (seconds / sustain level)
    float aA = 0.005f, aD = 0.3f, aS = 1.0f, aR = 0.3f;
    float fA = 0.005f, fD = 0.3f, fS = 0.0f, fR = 0.3f;
    float velDb = 6;
    // pitch envelope
    float scoopSt = 0, scoopT = 0.05f, sagSt = 0, sagT = 1, velScoop = 0;
    // LFO1 (per voice)
    int lfoShape = 0;          // synth::Lfo::Shape
    float lfoRate = 0.2f, lfoDelay = 0;
    float lfoPitchC = 0, lfoCutSt = 0, lfoMorph = 0, lfoVowel = 0, lfoFm = 0, lfoAmpDb = 0, lfoPan = 0;
    bool lfoPitchBInv = false; // E4: OSC B gets the inverted LFO pitch (the A-B interval swings by 2x the depth)
    float pwmRate = 0, pwmDepth = 0;   // own PWM LFO (sine) on PULSE oscillators
    float driftC = 2;          // drift amount (cents), scaled by MOTION
    // always-on vibrato (delayed)
    float vibRate = 5.5f, vibC = 0, vibDelay = 0;
    float panSpread = 0.25f;
    // voice mode
    bool mono = false;
    float glide = 0;
    // gate / arp
    bool gate = false;
    float gateBeats = 0.25f;
    float acc[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    int accLen = 16;           // steps before the accents repeat (12 for triplets)
    float gateTau = 0.06f, gateDepth = 1, gateCutSt = 0, gateCutTau = 0.05f;
    float gateAtk = 0.001f;    // gate onset smoothing (s)
    bool arp = false;
    int arpOct = 2;
    int arpMode = 0;           // E1: 0 Up, 1 Down, 2 UpDown (end notes not repeated), 3 Random (no immediate repeat)
    // riser / FX shapes (ATTACK = length)
    Riser riser = Riser::None;
    float riserBars = 4, riserPitch = 0, riserCutSt = 0, riserAmp0 = 1, riserAmp1 = 1, riserTrem = 0;
    float riserHeat0 = 0, riserHeat1 = 0, riserWet = 0;
    float shepDir = 1;         // E2: Shepard direction (+1 rises forever, -1 falls forever)
    float bend = 2;
    // global FX
    float ens = 0;
    float echoBeats = 1.5f, echoLp = 4500;      // patches without echo use 1/4D
    float revSize = 1.2f, revRt = 6, revPre = 0.03f, revDamp = 5000, revWet = 0.3f, revLow = 150;
    float shimSt = 12;
    float cloud = 0;                       // patch cloud amount (0 = no cloud by design)
    float cloudPitch[3] = {1, 2, 2};
    int cloudN = 2;
    float heatX = 120, heatTone = 5000;
    // absolute knob defaults
    float kDrv = 0, kSub = 0, kShm = 0, kEch = 0;
    // mod wheel (0 / 1 = none)
    float mwVibC = 0, mwVibRate = 5.5f, mwCutSt = 0, mwHeatDb = 0, mwFenvSt = 0, mwReso = 0;
    float mwMorph = 0, mwVowel = 0, mwLfoRate = 1, mwShim = 0, mwCloud = 0, mwEchoFb = 0;
    float mwFmI = 0, mwOscADb = 0, mwDecMul = 1, mwRelMul = 1, mwSustain = 0, mwScoop = 0;
    float mwGrowlSt = 0, mwGrowlRate = 7, mwSpeed = 1, mwGateTau = 0;
    bool mwRiser = false;
    float trimDb = 0;          // level trim, applied BEFORE the FX (level-normalised bus)
    float toneComp = 0;        // dB of output gain removed per octave of TONE (keeps TONE from acting as a volume knob)

    // ---- since 1.1
    float levelDb = 0;         // output level (after all FX, so it does not touch HEAT): the level match of ERA = MODERN
    float ceilDb = 0;          // moves the ceiling of the output limiter: loud noise peaks between the samples by up to 1.7 dB
    int phaseSeed = 0;         // start phases of a strike() patch (chosen so that the level is the average of random phases)
    uint16_t phaseAlt[kHitVariants - 1] = {};   // the sets the next hits take in turn: as loud as the first, but not copies. 0 = no more
    bool runOn = false;        // a note that is played again while it still sounds (mono patches: any next note) goes on from
                               // where its envelopes are, as in 1.0. Otherwise it starts over from silence
    bool rephase = false;      // with runOn: the oscillators take the start phases of the new hit, they do not run on
    float noiseWide = 0;       // 0 = mono noise, 1 = fully decorrelated left / right
    bool toneTilt = false;     // TONE also tilts the spectrum (the filter is too far above the sound to be heard)
    float toneBody = 0;        // TONE also moves the level of OSC B and the noise, +-dB at its ends (a sine with nothing to filter)
    float kAir = 0, kWidth = 0.5f, kDuck = 0;   // knob defaults of AIR, WIDTH and DUCK

    int hitSeed(int hit) const {
        int n = 1;
        while (n < kHitVariants && phaseAlt[n - 1]) ++n;
        return hit % n ? phaseAlt[hit % n - 1] : phaseSeed;
    }
    bool oscStereo() const { return (a.type == Osc::SS7 || a.type == Osc::Saw2) && a.spread > 0.001f; }
    bool stereo() const { return oscStereo() || (noise != 0 && noiseWide > 0.001f); }
    // patches with a struck or fast attack take the start phases of their oscillators and LFOs from a few sets of equal
    // loudness: identical notes are equally loud, yet no copies of each other. Slow sounds keep random phases
    bool strike() const { return aA <= 0.13f && (riser == Riser::None || riser == Riser::Fall); }
};

constexpr int kNumOldPatches = 52;      // version 1.0
constexpr int kNumPatches = 64;
// Factory patches in selector order, 0..kNumPatches-1. modern = false: the values of version 1.0 for the first 52
// (ERA on CLASSIC, old projects); true: the repaired, level-matched ones.
const Patch& patch(int i, bool modern = true);
// The stored Patch value (0..1) has twice the steps of version 1.0, so old projects and automation keep their sound:
// patch p < 52 sits on step 2p, where 1.0 had it; the newer ones sit on the steps between and need their exact value. Any
// other value (a drawn or ramped automation curve) is rounded to the patches of 1.0, as 1.0 did.
constexpr int kPatchSteps = 2 * (kNumOldPatches - 1);
constexpr int kPatchGrid = 10 * kPatchSteps;   // what the host sees: fine enough to tell a value between the steps from a step
int patchFromParam(float v);
float patchToParam(int p);
// test-only patches (sine voices) used by the click / sync tests
enum { TP_SINE = 0, TP_SINE_GATE, TP_SINE_ARP, TP_SINE_ECHO, TP_ARP_DOWN, TP_ARP_UPDOWN, TP_ARP_RANDOM, TP_FMT, TP_FMT_HI, TP_LFO_INV, TP_COUNT };
const Patch& testPatch(int i);

} // namespace epoch
