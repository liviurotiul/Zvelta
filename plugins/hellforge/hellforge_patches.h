#pragma once
// Hellforge patch description (v2 set). The engine settings of
// every factory patch are fixed in code (hellforge_patches.cpp); the 10 macro knobs tweak them
// (their per-patch defaults = the sound as designed).
#include <cstdint>

namespace hf {

enum Algo : uint8_t { OSC_OFF, OSC_SINE, OSC_SAW, OSC_PULSE, OSC_FM2, OSC_FMFB, OSC_FOLD, OSC_SHEPARD, OSC_PULSR };
enum Flt : uint8_t { FLT_OFF, FLT_LP12, FLT_LP24, FLT_BP, FLT_HP, FLT_FORMANT };
enum Snarl : uint8_t { SN_NONE, SN_SOFT, SN_HARD };
enum NoiseT : uint8_t { NZ_OFF, NZ_WHITE, NZ_HUM, NZ_RING, NZ_GATED };
enum VMode : uint8_t { VM_POLY, VM_MONO, VM_LEGATO };
enum LaneA : uint8_t { LA_FUZZ, LA_RECT, LA_ASYM, LA_FOLD, LA_STARVE, LA_PULSER };
enum PEnv : uint8_t { PE_NONE, PE_DROP, PE_DIVE };   // DROP: start -> 0, DIVE: 0 -> depth (holds)
enum PEnvDest : uint8_t { PD_BOTH, PD_O2 };
enum FbrMode : uint8_t { FBR_NONE, FBR_COMB, FBR_HOWL };
// LFO / PMOD shapes: synth::Lfo::Shape values (Sine=0, Triangle, SawUp, SawDown, Square, SampleHold,
// SmoothRandom) plus the local ones below
enum : uint8_t { SHP_STEP16 = 7, SHP_SEQ = 7, SHP_RAMP = 8 };

struct OscP {
    uint8_t algo = OSC_OFF;
    float semis = 0, cents = 0, db = 0;   // db <= -99: not heard (sync master only)
    float pw = 0.5f;                 // pulse width
    float pulsrMs = 0.6f;            // PULSR: fixed pulse width in ms (pw = clamp(W f0, 0.02, 0.5))
    float ratio = 1, index = 0, fb = 0;   // FM2: modulator ratio, index (rad), modulator feedback; FMFB: fb = beta
    float fold = 1;                  // FOLD gain G
    int uni = 1; float uniCents = 0, spread = 0;   // unison copies (osc 1: 1..7, osc 2: 1..3), detune +-cents, pan spread
    float pan = 0;                   // -1 L .. +1 R
    bool sync = false;               // osc 2 only: hard-synced to osc 1
};

struct NoiseP {
    uint8_t type = NZ_OFF;
    float db = -18;
    float bpHz = 0, hpHz = 0, res = 0.3f;   // optional band-pass / high-pass
    float burstMs = 0;               // > 0: decays to silence over this time after note-on
    float rateHz = 36.7f, rateMul = 0;   // GATED: square-wave gate at rateHz, or rateMul x f0
};

struct EnvP { float a = 0.002f, d = 0.3f, s = 1.0f, r = 0.15f; };

struct ModWheel {                    // per-patch CC1 destinations (amount at MW = 1)
    float cutOct = 0, res = 0, phDepth = 0, crushMix = 0, bits = 0, crushKeyTo = 0;
    float vibCents = 0, foldTo = 0, fmIndex = 0, penvSt = 0, octMixTo = 0, humDb = 0;
    bool lfoSteps = false;           // LFO1 rate 1/8 -> 1/8T -> 1/16 -> 1/32 at quarters of the wheel
    float phRateMul = 1, revMul = 1, lfoRateMul = 1, vowel = 0, preDb = 0, pwmMul = 1, fdecMul = 1;
    float blend = 0;                 // pushes the A:B lane blend toward lane A
    float riseMul = 1;               // pitch-envelope / ramp / Shepard speed
    bool chopX2 = false;             // chop division x2 above half
    float envOct = 0;                // extra filter-envelope amount (oct)
    float rotTo = -1;                // ROT morph target (table position)
    float wowMul = 1;                // echo wow depth multiplier
    float starveTo = -1;             // STARVE amount target
    bool pmDivHalf = false;          // PMOD step division halves above half
    float pulserMsTo = 0;            // PULSER width target (ms)
    float howlHTo = 0, howlG = 0;    // HOWL harmonic target, g_max offset
    float o2St = 0;                  // osc 2 pitch offset (st)
    float demon = 0;                 // formant shift offset
    float combMix = 0, combFbTo = 0; // comb mix offset, comb feedback target (0 = none)
    float nzRateMul = 1;             // GATED noise rate multiplier
    float lfoCut = 0, lfoAmp = 0;    // extra LFO1 depth on cutoff (oct) / amplitude
    float sliceMul = 1, revProbTo = -1;   // STUTTER slice length multiplier (stepped), reverse probability target
    float driveDb = 0;               // extra lane drive
};

struct Patch {
    const char* name = "INIT";
    const char* cat = "RIFF";
    const char* shortName = "";      // <= 7 chars (host parameter display; VST2 shows 7)
    const char* tag = "";            // short description for the CRT tooltip (<= 30 chars)
    // macro defaults (TONE DRIVE GRIT MOTION SUB ATTACK RELEASE CHOP SPACE VOLUME)
    float def[10] = {0.5f, 0.5f, 0.5f, 0.5f, 0.0f, 0.5f, 0.5f, 0.0f, 0.35f, 0.75f};
    // ---- voice
    OscP o1, o2;
    float ring = 0;                  // ring mix (0 = o1 + o2, 1 = 2 o1 o2)
    bool subOn = false; int subOct = -1; float subDb = -6; bool subFollow = false;
    NoiseP nz[2];
    float preDb = 0;                 // per-voice ADAA pre-drive, 0..24 dB
    // filter
    uint8_t flt = FLT_OFF, snarl = SN_NONE;
    float fc = 8000, res = 0, key = 0, envOct = 0, postLpHz = 0;
    float vowel = 0;                 // formant morph position: 0 A, 1 O, 2 U, 3 E, 4 I
    float demon = 1;                 // FORMANT3 shift (0.5..1, lower = bigger mouth, higher Q)
    float fenvDemon = 0;             // filter envelope -> formant shift
    EnvP fenv{0.001f, 0.3f, 0.0f, 0.2f}, aenv;
    // pitch envelope
    uint8_t penv = PE_NONE, penvDest = PD_BOTH;
    float penvSt = 0, penvMs = 0, penvHoldMs = 0, penvCurve = 1, penvBars = 0, penvCutOct = 0;
    // LFO1 (per voice)
    uint8_t lfoShape = 0; float lfoHz = 1, lfoBeats = 0, lfoFadeMs = 0;
    float lfoCut = 0, lfoIndex = 0, lfoMorph = 0, lfoVib = 0, lfoPwm = 0;
    float lfoPitchSt = 0, lfoAmp = 0, lfoO2St = 0, lfoRing = 0, lfoCombSteps = 0;
    bool lfoVelRate = false;         // rate x (0.8 + 0.8 vel)
    bool lfoFixed = false;           // depth not scaled by MOTION below centre
    float step16[16] = {};           // SHP_STEP16 values (lfoBeats = one step)
    // PMOD (global "motorised pedal knobs")
    uint8_t pmShape = 1; float pmBeats = 1, pmHz = 0, pmBars = 0;
    float pmSeq[16] = {};            // SHP_SEQ values, one per pmBeats step
    float pmDriveDb = 0, pmPhOct = 0, pmCrushOct = 0, pmCutOct = 0;
    float pmMorph = 0, pmFmIdx = 0, pmFoldG = 0, pmCombFb = 0, pmHowlG = 0, pmRot = 0, pmCombRatioOct = 0;
    // ---- chain
    bool chainOn = true;
    float inTrimDb = 0;              // voice-sum trim: one note at velocity 100 peaks at -12 dBFS into the shapers
    float hpf = 0, humpDb = 0, humpHz = 900;
    uint8_t laneA = LA_FUZZ; float rectOct = 0;
    float asymR = 0.3f, asymK = 1.0f, foldG = 4, starveS = 0.5f, pulserMs = 0.8f, pulserMix = 0.7f;
    float fuzzDb = 0, tubeDb = 0, blend = 0.5f, velBlend = 0;
    float driveSpan = 48;            // dB the DRIVE knob moves the lanes across its range
    float crushBits = 12, crushHz = 0, crushKey = 0, crushMix = 0;
    bool crushPre = false;           // PRE: crusher at 1x before the lanes (chain-2 order)
    int rotTable = -1; float rotMix = 0;   // ROT table shaper after the crusher
    bool phOn = false; float phHz = 0.2f, phBeats = 0, phDepth = 0.5f, phFb = 0.5f;
    // feedback resonator
    uint8_t fbr = FBR_NONE;
    float fbrRatio = 1, fbrHz = 0, fbrFb = 0, fbrIe = 0, fbrDampHz = 6000, fbrDetune = 4, fbrMix = 0.25f;
    float howlH = 3, howlGmax = 1.1f, howlDb = -12;
    bool cab = false; float postHpf = 0, comp = 0; bool compPost = false;
    float dipDb = 0, shelfDb = 0, lowShelfDb = 0;
    // ---- fx
    float echoBeats = 0, echoFb = 0, echoMix = 0, echoWow = 1, echoSatDb = 0; bool echoPing = false;
    float spring = 0, plate = 0, rt60 = 2;
    uint16_t chopPattern = 0x5555;   // bit i = step i on ("x.x.x.x...")
    float chopDepth = 1;
    bool chopOwn = false;            // patch has its own gate pattern (stutter patches gate only if set)
    // stutter (buffer repeat after the chop gate)
    uint16_t stMask = 0, stRollMask = 0;
    float stSlice = 0.125f, stPitch = 0, stRev = 0; bool stRand = false, stAlways = false;
    // ---- performance
    uint8_t vmode = VM_POLY; int voices = 8;
    float glideMs = 0, pbRange = 2, velAmp = 0.3f, velDrive = 0;
    float velFenvLo = 1, velFenvHi = 1, velPenvLo = 1, velPenvHi = 1, velVowel = 0;
    bool randomPhase = false;
    bool fmIdxEnv = false;           // FM index follows the filter envelope
    float fenvIndex = 0;             // filter envelope -> FM index (added, rad)
    ModWheel mw;
    float trimDb = 0;
    float defX[3] = {0, 0, 0};       // defaults of DOUBLE, PUNCH, CAB
    float doubleSide = 0.5f;         // DOUBLE: share of the side signal at the bottom of the knob (1 at the top)
    float compRestDb = 0;            // calibrated comp make-up of a running riff (the first hit after a rest starts with it)
    float driveLoDb = 0, driveHiDb = 0;   // calibrated makeup at DRIVE 0 / 1 (auto makeup, from the test)
};

int numPatches();                    // factory patches (= programs)
constexpr int kFirstBank = 32;       // the patches of version 2.0 (how the Patch parameter stores them: patchForParam)
constexpr int kPatchStep = 32;       // steps of the Patch parameter from one of them to the next
constexpr int kPatchGrid = 31 * kPatchStep;   // steps of the Patch parameter
const Patch& patch(int i);           // i in [0, numPatches()]; numPatches() = hidden debug sine
inline int debugPatchIndex() { return numPatches(); }
// DOUBLE is on from the first value that reads 1 %; a value below it reads 0 and is off
inline bool doubleOn(float knob) { return knob >= 0.005f; }
// number of sub-focused patches (sub oscillator on, or SUB knob default above 0)
int subFocusedCount();

} // namespace hf
