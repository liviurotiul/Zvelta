#pragma once
// Prism patch definitions. A patch is a fixed engine setting (layers, filter, envelopes, LFO,
// FX amounts, trims) chosen in code; the 10 macro knobs then tweak it (see prism_engine.cpp).
#include <cstdint>

namespace prism {

enum OscType : uint8_t { O_OFF, O_SAW, O_PULSE, O_WT, O_FM };
enum FiltMode : uint8_t { F_OFF, F_LP12, F_LP24, F_BP, F_HP, F_LPBP };
enum VoiceMode : uint8_t { V_POLY, V_MONO, V_LEGATO };          // MONO = mono-retrig
enum LenMode : uint8_t { LEN_D = 1, LEN_R = 2, LEN_DR = 3 };    // what LENGTH scales
enum MorphTarget : uint8_t { MO_BLEND, MO_WTPOS, MO_FMIDX, MO_PWM, MO_NOTCH, MO_ALEVEL, MO_NOISE };
// modulation destinations (LFO1 and mod wheel)
enum Dest : uint8_t {
    D_NONE,
    D_PITCH,    // semitones
    D_VIB,      // cents of vibrato (separate 5.5 Hz vibrato LFO, MW only)
    D_CUTOFF,   // semitones
    D_WTPOS,    // table position
    D_FMIDX,    // fraction of the modulator index (+1 = double)
    D_PWM,      // pulse width
    D_AMP,      // tremolo / stutter depth 0..1
    D_PAN,      // auto-pan depth 0..1
    D_ALEVEL,   // layer A level (fraction)
    D_RES,      // resonance add
    D_NOTCH,    // notch depth add
    D_LFORATE,  // LFO1 rate x (1 + amt * v)
    D_LFODEPTH, // LFO1 depth add (MW "adds the LFO")
    D_ENVAMT,   // filter env amount (semitones)
    D_ARPOCT,   // arp: +octaves (stepped)
    D_LFODIV,   // LFO1 sync division steps faster (1/8 -> 1/8T -> 1/16 -> 1/32)
    D_PEDEPTH,  // pitch env target (semitones)
};
enum PumpMode : uint8_t { P_DUCK4, P_DUCK8, P_GATE };
enum ArpMode : uint8_t { A_OFF, A_UP, A_UPDOWN };
enum LfoShape : uint8_t { L_SINE, L_TRI, L_SAWUP, L_SAWDN, L_SQUARE, L_SH, L_SMOOTH };

enum TableId { T_BASIC, T_VOCAL, T_GLASS, T_DIGI, T_GROWL, T_SYNC, T_HARM, kNumTables };

struct Osc {
    OscType type = O_OFF;
    int n = 1;              // unison voices (SAW/PULSE 1..7, WT 1..5)
    float detune = 0;       // Szabo detune 0..0.85
    float fixedCt = 0;      // > 0: fixed detune, outer offset in cents (reese)
    float mix = 0.6f;       // centre/side balance (Szabo mix)
    float width = 0.8f;     // stereo spread of the unison sides
    float semi = 0;         // transpose
    float level = 1;
    float pw = 0.5f;        // pulse width
    int table = 0;          // WT table
    float pos = 0;          // WT position 0..1
    float hpRatio = 0;      // layer HP at hpRatio * f0
    float hpHz = 0;         // ... or at least hpHz
    bool phaseReset = false;
    bool sideOnly = false;  // unison without its centre voice (a second stack that only adds width)
};

struct FmOpP {
    float ratio = 1;
    float level = 0;        // modulators: peak index in radians; carriers: amplitude
    float a = 0, d = 0, s = 1, r = 0.3f;   // op envelope (seconds)
    float vsDb = 0;         // velocity sensitivity (dB at velocity 0)
    float ksDb = 0;         // keyscale dB/oct above C4 (negative = quieter up the keys)
    float detCt = 0;
};
// Operators use the synth::Fm4 numbering: op 0 = design op1 (carrier), op 3 has feedback.
struct FmP {
    int alg = 0;            // synth::Fm4 algorithm
    FmOpP op[4];
    float fbRad = 0;
    float rs = 0;           // rate scaling
    uint8_t morphMask = 0;  // modulators scaled by MORPH (bit i = op i)
    uint8_t brightMask = 0; // modulators scaled by BRIGHT on filterless FM patches
    uint8_t lfoMask = 0;    // modulators scaled by LFO / MW D_FMIDX
    float maxT = 12;        // ceiling for the operator decay / release times after rate scaling and LENGTH (s)
};

struct Env { float a = 0.001f, d = 0.3f, s = 1.0f, r = 0.3f; };

struct PitchEnvP {
    float from = 0, to = 0, time = 0;  // semitones, seconds
    bool exp = true;
    bool rise = false;                  // time = rise length (FX patches)
    bool lengthScales = false;          // LENGTH scales the time
};

struct LfoP {
    LfoShape shape = L_SINE;
    float hz = 1.0f;
    float beats = 0;        // > 0: tempo synced, cycle length in quarter notes
    bool ppqLock = false;   // synced + phase locked to the song position (else note-retriggered)
    bool global = false;    // free-running and shared by all voices (no retrigger)
    float fade = 0;         // fade-in seconds
    bool unipolar = false;
    float rateEnv = 0;      // rate x (1 + rateEnv * modEnv)  (riser auto-pan speeds up)
    Dest dest[2] = {D_NONE, D_NONE};
    float amt[2] = {0, 0};  // at MOTION = 1
};

struct ModP { Dest dest[2] = {D_NONE, D_NONE}; float amt[2] = {0, 0}; };

struct Patch {
    const char* name = "";      // upper case, <= 12 chars (GUI)
    const char* hostName = "";  // program name for the host
    const char* cat = "";
    Osc a, b;
    FmP fm;
    float subSemi = -12, subLevel = 0;
    float noiseLevel = 0, noiseLp = 12000, noiseDecay = 0;   // decay 0 = follows the amp env
    FiltMode fmode = F_OFF;
    float cutoff = 20000, res = 0, kt = 0, envSt = 0, velSt = 0;
    Env amp, mod;
    uint8_t lenMode = LEN_R;
    float meWt = 0, mePwm = 0;  // mod env -> WT position / pulse width
    float meAmp = 0;            // mod env -> level swell (riser build-up)
    PitchEnvP pe;
    LfoP l1;
    ModP mw;
    VoiceMode vmode = V_POLY;
    int poly = 12;
    float glide = 0;            // seconds (95 % of the interval)
    float bend = 2;
    float velSens = 0.5f;
    MorphTarget morph = MO_BLEND;
    float morphRange = 0.6f;
    float preShare = 0;         // share of DRIVE that goes to the pre-filter drive
    float defMotion = 0, defDrive = 0, defPump = 0, defSpace = 0;
    PumpMode pump = P_DUCK4;
    uint16_t gatePattern = 0xFFFF;   // bit 15 = first 1/16
    float chorus = 0;
    float dlyBeats = 0.75f, dlyFb = 0.35f, dlyRatio = 0;
    float revDecay = 2.5f, revSize = 0.8f, revPre = 0.02f, revDamp = 0.35f;
    float lowCut = 20, shelfDb = 0;
    bool monoBass = false;
    float trimDb = 0;
    ArpMode arp = A_OFF;
    int arpOct = 1;
    float arpBeats = 0.25f;
    float arpGate = 0.7f;
    bool arpGateMotion = false; // MOTION = arp gate 10..100 %
    bool riseBars = false;      // ATTACK = rise length in bars (1/2/4/8)
    bool mwArpOct = false;

    // a note struck again crosses over from the old level to the new attack in this time (s): for basses with few
    // highs of their own, where the step is a click. Elsewhere it would only cost attack in quick repeats. A repair, so CLASSIC has it too.
    float restrikeTime = 0;

    // ---- since v1.2. Everything below is neutral in the CLASSIC versions of the first 26 patches.
    bool full = false;          // RESPONSE FULL: knobs without dead ranges, expression / CC74 / pressure, late arp chords
    float defMorph = 0.5f, defSpread = 0.5f, defTouch = 0.5f;
    float touchSt = 18;         // TOUCH 1: semitones of cutoff between velocity 0 and 127 (velocity 100 = unchanged)
    float morphMix = 0;         // MORPH also moves the centre / side balance of the unison layers by +- this / 2
    float morphFade = 0;        // MO_BLEND: upper half of MORPH lifts layer B (up to +6 dB) and lowers layer A (down to -8 dB) by this share
    float morphLevelDb = 0;     // level tilt over MORPH (dB down at 1, up at 0) where the table frames differ in loudness
    float morphCutSt = 0;       // MORPH also moves the cutoff by +- this (semitones)
    bool morphEven = false;     // MO_BLEND: the crossfade keeps the power of both layers together
    bool spreadFromZero = false;// SPREAD 0 = as designed (mono patches), the whole travel adds width
    bool notchStack = false;    // MO_NOTCH: upper half of MORPH adds two more notches (phaser)
    bool noiseStereo = false;   // independent noise left and right
    float pumpWet = 0;          // share of the pump that also ducks reverb and echo
    float subDrive = 0;         // share of DRIVE (dB) for the sub sine: harmonics that small speakers can play
    // start phases of the saw stack for each of the 128 keys (a seed each), or null. Picked by rendering every key with
    // 256 seeds: both sides equally loud in the first 120 ms, an even level from key to key, low peaks.
    const uint8_t* keySeeds = nullptr;
    float subMorphDb = 0;       // MORPH moves that drive by +- this
    float peFloorHz = 0;        // the pitch envelope never ends below this frequency
    float meFall = 0;           // mod env -> level fall (downlifter)
};

constexpr int kV11Patches = 26;     // v1.0 / v1.1 ended here
int numPatches();
// full = false: the first 26 patches exactly as v1.1 played them (RESPONSE CLASSIC, old sessions)
const Patch& patch(int i, bool full = true);

// ---- Patch parameter grid (persistent format)
// Since v1.1 the stepped Patch parameter has a fixed 64-slot grid: patch i is stored as i / 63, so
// appending patches never moves a saved value or an automation point again. Slots past the last patch
// play the last patch. v1.0 used the 24-patch grid i / 23. A project saved by v1.0 has no Compat
// parameter; it loads with Compat = 0 ("V1.0 list"), which keeps reading Patch - including Patch
// automation recorded in that project - on the old grid, until a patch is chosen in the editor.
constexpr int kPatchSteps = 63;      // Patch stepCount (64 slots)
constexpr int kV10PatchSteps = 23;   // v1.0: 24 patches
inline float patchValue(int i) { return (float)i / (float)kPatchSteps; }
// Sessions from before v1.2 run with RESPONSE CLASSIC: there the slots past patch 26 keep playing patch 26,
// so that recorded Patch automation never lands on a patch that did not exist when it was written.
inline int patchIndexOf(float patchV, float compatV, float responseV) {
    const int steps = compatV >= 0.5f ? kPatchSteps : kV10PatchSteps;
    const int i = (int)(patchV * (float)steps + 0.5f);
    const int n = responseV >= 0.5f ? numPatches() : kV11Patches;
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

} // namespace prism
