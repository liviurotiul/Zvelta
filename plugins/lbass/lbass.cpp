// LBass - modern metal bass enhancer.
// Psychoacoustic low-end harmonics (MaxxBass/RBass style) + low-band tightening,
// mud cut, mid growl and upper-mid clank. Zero latency, IIR only, low CPU.
// v1.3: smaller panel (HARMONICS, GROWL, CLANK, GRIT, SUB, TIGHT, LEVEL SAFE, OUTPUT), level-independent Tighten.
// v1.4: VOICE (CLASSIC = the engine of 1.2 / 1.3, MODERN = a second engine tuned on real bass DIs), PUNCH, CAB.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "core/plugin_core.h"
#include "dsp/filters.h"
#include "lbass_editor.h"

using namespace dsp;

namespace {

// Params 0..9 are the v1.2 set (persistent IDs, same ranges and DSP). 10..13 were added in v1.3.
// Panel (v1.3): HARMONICS(10) GROWL(6) CLANK(7) GRIT(12) SUB(3) TIGHT(11) LVL SAFE(13) OUTPUT(9).
// Off the panel, still automatable: Freq(0), Harm Trim(1), Character(2), Tighten(4), Mud Cut(5), Mix(8).
//
// Source of truth: the DSP reads every parameter through one fixed formula, nothing ever writes another
// parameter, so host automation of an old and a new parameter can never fight:
//   harmonics gain = 2*HARMONICS + (2*HarmTrim^2 - 0.5)            (v1.2: 2*Harmonics^2)
//   character      = Character + (GRIT ? 0.6 : 0)                   (v1.2: Character)
//   tighten amount = Tighten + (TIGHT - 0.3)                        (v1.2: Tighten)
//   mud cut        = Mud Cut + (mudCurve(TIGHT) - mudCurve(0.3))    (v1.2: Mud Cut)
// i.e. the hidden v1.2 parameters are trims that do nothing at their defaults, and an old state
// (new params at their legacy values HARMONICS .25, TIGHT .3, GRIT off, LVL SAFE off) computes
// exactly the v1.2 values, bit for bit.
//
// 14..16 were added in v1.4: VOICE, PUNCH, CAB. Their defaults and their values in presets 1-6 are CLASSIC / 0 / off,
// not only their legacy values: a VST2 host stores one value per parameter and no version, so in an old VST2 set a new
// parameter comes up as in a fresh insert or in the selected factory preset. MODERN is chosen by presets 7+ or by hand.
enum { pFreq, pHarm, pChar, pSub, pTight, pMud, pGrowl, pClank, pMix, pOut,
       pHarmN, pTightM, pGrit, pSafe, pVoice, pPunch, pCab, kNumParams };

const float kHarmTrimDef = 0.50f, kCharDef = 0.20f, kTightDef = 0.30f, kMudDef = 0.25f;
const float kHarmNDef = 0.25f, kTightMDef = 0.30f;

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Freq", "Hz", 0.50f, 0,
     "Crossover between the low end and the rest (40-160 Hz). Not on the panel (80 Hz suits almost every bass); kept for old sets and automation."},
    {"Harm Trim", "%", kHarmTrimDef, 0,
     "The v1.2 Harmonics knob, kept for old sets and automation. Not on the panel: at 50 it does nothing, otherwise it adds to or takes from HARMONICS."},
    {"Character", "%", kCharDef, 0,
     "Harmonic colour, 0 = even/warm, 100 = odd/aggressive. Not on the panel: GRIT adds 60 to it. Kept for old sets and automation."},
    {"Sub Level", "dB", 0.667f, 0,
     "Level of the original low end below 80 Hz. Turn down to make room for the kick, up for more weight."},
    {"Tighten", "%", kTightDef, 0,
     "The v1.2 Tighten knob, kept for old sets and automation. Not on the panel: at 30 it does nothing, otherwise it adds to or takes from TIGHT."},
    {"Mud Cut", "dB", kMudDef, 0,
     "The v1.2 Mud Cut knob, kept for old sets and automation. Not on the panel: TIGHT sets the 300 Hz cut, this adds to it (no change at -3.0)."},
    {"Growl", "%", 0.25f, 0,
     "Adds midrange grind (about 500 Hz - 1.5 kHz), the snarl that makes the bass audible under heavy guitars. In the MODERN voice it distorts any bass equally, dark or bright, and GRIT turns it into fuzz."},
    {"Clank", "%", 0.20f, 0,
     "Adds top-end pick and string attack (2-5 kHz) for that modern metal clank. MODERN lifts all of it and favours the pick; CLASSIC is scooped around 2 kHz."},
    {"Mix", "%", 1.0f, 0,
     "Blend between the clean, phase-aligned signal (0) and the enhanced signal (100). Not on the panel; use the device on/off to compare."},
    {"Output", "dB", 0.630f, 0,
     "Final output level. Match the bypassed loudness so you judge the tone, not the volume: MATCH in the display does it for you."},
    {"Harmonics", "%", kHarmNDef, 0,
     "Adds upper harmonics of the low notes so the bass is heard on small speakers and through dense guitars, without more sub. 25 is subtle, 50 clear, 100 a lot. CLASSIC only hears notes below 80 Hz: use MODERN on a normal bass."},
    {"Tight", "%", kTightMDef, 0,
     "Evens out the low end: every note gets the same weight and long notes stop booming. Also cuts the boxy 300 Hz mud as you turn it up (0 to -7 dB)."},
    {"Grit", "", 0.f, 1,
     "Colour of the distortion. Off (EVEN) = warm, round, tube-like. On (ODD) = hollow, gritty, more aggressive. CLASSIC: HARMONICS only. MODERN: HARMONICS and GROWL."},
    {"Lvl Safe", "", 1.f, 1,
     "LEVEL SAFE: TIGHT works the same at any input level and keeps the loudness. Off = the v1.2 Tighten, which depends on how hot the bass comes in and can be much louder (older sets load with it off)."},
    {"Voice", "", 0.f, 1,
     "CLASSIC = the sound of LBass up to 1.3; older sets load with it. MODERN = tighter up to 160 Hz, HARMONICS that work on every bass, more grind and pick, no hole at 2 kHz. MODERN is stronger: click MATCH in the display when you compare."},
    {"Punch", "%", 0.f, 0,
     "Lifts the front of the picked notes over their body, also in a fast riff: up to 6 dB for about 30 ms, soft picks less. Use it to get back the attack that TIGHT flattens. Works the same at any input level and keeps the loudness."},
    {"Cab", "", 0.f, 1,
     "Bass cabinet for a plain DI: rolls off the fizz above 4.6 kHz, thins 400 Hz, adds some 2 kHz bite. Leave it off when the bass already runs through an amp or cabinet."},
};

const int kNumPrograms = 15;
const char* const kProgramNames[kNumPrograms] = {
    "Default", "Modern Tight", "Djent Clank", "Sub Monster", "Filthy Growl", "Subtle Polish",
    "Everyday Metal", "Drop Tuned Wall", "Pick Attack", "Amped Grind", "Warm Cabinet", "Phone Speaker", "Kick Pocket", "Synth Sub Lift", "Dirty Octaves"};
const char* const kProgramCategory[kNumPrograms] = { // the first six are the CLASSIC voice, all others MODERN
    "Classic", "Classic", "Classic", "Classic", "Classic", "Classic",
    "Metal", "Metal", "Metal", "Amp", "Amp", "Mix", "Mix", "Synth", "Synth"};
// Factory presets keep the hidden v1.2 params at their (neutral) defaults and use the panel controls.
// OUTPUT is matched to the bypassed loudness (K-weighted, gated) as the median over real bass DIs (1-6: eight cuts, 7-15: 29). Test riffs
// made of sines have 6-8 dB more sub than a real DI and gave 1-4 dB too little for the presets of 1.3.
// Presets 1-6 stay in the CLASSIC voice (see the note on VST2 sets at the top). Never change their params 10..13: a
// VST2 host restores a v1.2 set as "select the program, then set params 0..9", so those come from here.
//                         Freq   HTrim  Char   Sub     Tight  Mud    Growl  Clank  Mix   Out    HARM   TIGHT  GRIT  SAFE  VOICE PUNCH  CAB
const float kPrograms[kNumPrograms * kNumParams] = {
    /* Default         */ 0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.25f, 0.20f, 1.0f, 0.630f, 0.25f, 0.30f, 0.f, 1.f, 0.f, 0.00f, 0.f,
    /* Modern Tight    */ 0.50f, 0.50f, 0.20f, 0.540f, 0.30f, 0.25f, 0.50f, 0.38f, 1.0f, 0.634f, 0.30f, 0.60f, 0.f, 1.f, 0.f, 0.00f, 0.f,
    /* Djent Clank     */ 0.50f, 0.50f, 0.20f, 0.610f, 0.30f, 0.25f, 0.42f, 0.70f, 1.0f, 0.649f, 0.16f, 0.70f, 1.f, 1.f, 0.f, 0.00f, 0.f,
    /* Sub Monster     */ 0.50f, 0.50f, 0.20f, 0.900f, 0.30f, 0.25f, 0.15f, 0.10f, 1.0f, 0.630f, 0.35f, 0.40f, 0.f, 1.f, 0.f, 0.00f, 0.f,
    /* Filthy Growl    */ 0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.70f, 0.40f, 1.0f, 0.589f, 0.30f, 0.50f, 1.f, 1.f, 0.f, 0.00f, 0.f,
    /* Subtle Polish   */ 0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.10f, 0.10f, 1.0f, 0.626f, 0.06f, 0.15f, 0.f, 1.f, 0.f, 0.00f, 0.f,
    /* Everyday Metal  */ 0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.28f, 0.30f, 1.0f, 0.612f, 0.25f, 0.50f, 0.f, 1.f, 1.f, 0.30f, 0.f,
    /* Drop Tuned Wall */ 0.50f, 0.50f, 0.20f, 0.620f, 0.30f, 0.25f, 0.50f, 0.40f, 1.0f, 0.553f, 0.45f, 0.75f, 1.f, 1.f, 1.f, 0.40f, 0.f,
    /* Pick Attack     */ 0.50f, 0.50f, 0.20f, 0.620f, 0.30f, 0.25f, 0.20f, 0.80f, 1.0f, 0.612f, 0.15f, 0.55f, 0.f, 1.f, 1.f, 0.50f, 0.f,
    /* Amped Grind     */ 0.50f, 0.50f, 0.20f, 0.620f, 0.30f, 0.25f, 0.85f, 0.45f, 1.0f, 0.542f, 0.35f, 0.60f, 1.f, 1.f, 1.f, 0.30f, 1.f,
    /* Warm Cabinet    */ 0.50f, 0.50f, 0.20f, 0.720f, 0.30f, 0.25f, 0.18f, 0.05f, 1.0f, 0.609f, 0.30f, 0.40f, 0.f, 1.f, 1.f, 0.15f, 1.f,
    /* Phone Speaker   */ 0.50f, 0.50f, 0.20f, 0.500f, 0.30f, 0.25f, 0.28f, 0.15f, 1.0f, 0.499f, 0.90f, 0.45f, 0.f, 1.f, 1.f, 0.00f, 0.f,
    /* Kick Pocket     */ 0.50f, 0.50f, 0.20f, 0.220f, 0.30f, 0.25f, 0.22f, 0.45f, 1.0f, 0.634f, 0.30f, 0.90f, 0.f, 1.f, 1.f, 0.40f, 0.f,
    /* Synth Sub Lift  */ 0.50f, 0.50f, 0.20f, 0.780f, 0.30f, 0.25f, 0.10f, 0.00f, 1.0f, 0.553f, 0.60f, 0.20f, 0.f, 1.f, 1.f, 0.00f, 0.f,
    /* Dirty Octaves   */ 0.50f, 0.50f, 0.20f, 0.600f, 0.30f, 0.25f, 0.95f, 0.60f, 1.0f, 0.444f, 0.85f, 0.65f, 1.f, 1.f, 1.f, 0.35f, 0.f,
};

const double kMudFreq = 300.0;
// mud cut (normalised, as the Mud Cut param) that TIGHT brings along: 0 at TIGHT 0, 0.25 (-3 dB) at the
// default 0.3, 0.6 (-7.2 dB) at 1. Fitted to the v1.2 presets (Mud ~ follows Tighten).
inline double mudCurve(double t) { return t > 0.0 ? 0.6 * std::pow(t, 0.72715) : 0.0; }
// average gain reduction (dB) of the LEVEL SAFE curve at amount t on typical riffs (measured); applied
// feed-forward so moving TIGHT does not change the loudness while the slow makeup catches up
inline double mkStatic(double mk100, double t) { return mk100 * t * t * std::sqrt(t); }
const double LN10_20 = 2.302585092994046 / 20.0;
// LEVEL SAFE gain change (dB, <= 0) for a level `over` dB above the threshold: 6 dB soft knee
inline double safeCurve(double over, double slope) {
    const double kneeW = 6.0;
    if (over >= kneeW * 0.5) return -over * slope;
    if (over > -kneeW * 0.5) { const double q = over + kneeW * 0.5; return -slope * q * q / (2.0 * kneeW); }
    return 0.0;
}
// GRIT (ODD) puts more harmonic energy above the 80 Hz crossover than EVEN (the 2nd harmonic of a B0-E1 note
// is mostly under it), so ODD is trimmed to the same loudness: the button changes the colour, not the level.
// Only the GRIT button is compensated (Character is not), so v1.2 states stay bit-identical.
const double kGritTrim = 0.75857757502918; // -2.4 dB: ODD within 0.1 dB of EVEN at HARMONICS 25/50/100 %
// LEVEL SAFE cold start (first note after a reset): the reference is seeded at kSeed x the note's own envelope
// and the makeup residual starts at kColdMk x the static gain reduction at the threshold. Tuned on stop-start
// riffs so the first hit lands within 1 dB of the following ones (it was 3.5-12 dB quieter in the first build).
const double kSeed = 1.25, kColdMk = 0.3;
// ---- MODERN voice constants (tuned on bass DIs)
struct TightCurve { double thr100, slope100, mk100; }; // the TIGHT 100 curve and its average gain reduction on riffs (dB)
const TightCurve kCurveClassic = {-10.0, 0.8, 5.8}, kCurveModern = {-14.0, 0.85, 8.5};
const double kTopUpM = 2.3, kAttR = 60.0, kAttRM = 250.0, kRelRM = 2000.0, kAttM = 4.0, kRelM = 100.0, kSubShelf = 1.0;
const double kGrowlHz = 1000.0, kGrowlQ = 0.7, kGrowlHpHz = 150.0, kGrowlLpHz = 12000.0, kGrowlGainM = 2.0, kGrowlDriveM = 8.0;
const double kClankHz = 3200.0, kClankQ = 0.7, kClankHpHz = 900.0, kClankLpHz = 11000.0, kClankGainM = 2.6, kClankDriveM = 5.0;
const double kHarmGainM = 2.2, kHarmHpM = 1.3, kGritTrimM = 0.76, kGritGrowlTrim = 0.92, kLayerGate = 0.1, kLayerHold = 0.35, kTopHz = 2500.0, kTopGrowl = 6.0, kTopClank = 4.0, kClankAttack = 0.9;
const double kPunchDb = 6.0; // lift of a strong pick at PUNCH 100
inline double clamp01(double v) { return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v; }

// Antialiased (1st-order ADAA) waveshaper for the growl/clank stages:
// shape(x) = softclip(x) + q * softclip(x)^2, softclip(x) = x - a x^3 for |x| < 1.5, +-1 beyond.
const double kClipA = 4.0 / 27.0;
inline double clipF1(double x) { // antiderivative of softclip (even)
    const double ax = std::fabs(x);
    if (ax >= 1.5) return 0.9375 + (ax - 1.5);
    const double x2 = x * x;
    return 0.5 * x2 - (kClipA * 0.25) * x2 * x2;
}
inline double clipF2(double x) { // antiderivative of softclip^2 (odd)
    const double ax = std::fabs(x);
    double r;
    if (ax >= 1.5) {
        const double b2 = 1.5 * 1.5;
        r = 1.5 * b2 * (1.0 / 3.0 - b2 * (2.0 * kClipA / 5.0 - b2 * kClipA * kClipA / 7.0)) + (ax - 1.5);
    } else {
        const double x2 = ax * ax;
        r = ax * x2 * (1.0 / 3.0 - x2 * (2.0 * kClipA / 5.0 - x2 * kClipA * kClipA / 7.0));
    }
    return x < 0 ? -r : r;
}
struct AdaaShaper {
    double x1 = 0, F1 = 0, y1 = 0; // previous input, antiderivative, ADAA output
    double q = 0;                  // weight of the squared term
    void reset() { x1 = 0; F1 = 0; y1 = 0; }
    double F(double x) const { return q != 0.0 ? clipF1(x) + q * clipF2(x) : clipF1(x); }
    double direct(double x) const { const double s = softclip(x); return s + q * s * s; }
    inline double tick(double x) {
        const double Fx = F(x), d = x - x1;
        const double y = std::fabs(d) > 1e-5 ? (Fx - F1) / d : direct(0.5 * (x + x1));
        x1 = x; F1 = Fx;
        // ADAA acts like a 2-tap average on the linear part; this short zero-latency FIR
        // restores the top end (flat within ~0.5 dB up to 0.2*fs) so the tone stays the same.
        const double o = 1.25 * y - 0.25 * y1;
        y1 = y;
        return o;
    }
};

// second antiderivatives: of softclip (odd) and of softclip^2 (even)
inline double clipG1(double x) {
    const double ax = std::fabs(x);
    double r;
    if (ax >= 1.5) {
        const double d = ax - 1.5;
        r = 1.5 * 2.25 * (1.0 / 6.0 - 2.25 * kClipA / 20.0) + d * (0.9375 + 0.5 * d);
    } else {
        const double x2 = ax * ax;
        r = ax * x2 * (1.0 / 6.0 - x2 * kClipA / 20.0);
    }
    return x < 0 ? -r : r;
}
inline double clipG2(double x) {
    const double ax = std::fabs(x);
    if (ax >= 1.5) {
        const double b2 = 2.25, d = ax - 1.5;
        const double g = b2 * b2 * (1.0 / 12.0 - b2 * (kClipA / 15.0 - b2 * kClipA * kClipA / 56.0));
        const double f = 1.5 * b2 * (1.0 / 3.0 - b2 * (2.0 * kClipA / 5.0 - b2 * kClipA * kClipA / 7.0));
        return g + d * (f + 0.5 * d);
    }
    const double x2 = x * x;
    return x2 * x2 * (1.0 / 12.0 - x2 * (kClipA / 15.0 - x2 * kClipA * kClipA / 56.0));
}
// The same shape, 2nd-order antialiasing: folded harmonics are 10-25 dB lower. A FIR (least-squares fit) gives the linear
// part the magnitude (+-0.15 dB) and phase (+-6 degrees up to 10 kHz at 48 kHz) of AdaaShaper, so the way the layer adds
// to the dry signal does not change. The odd and the even part are kept apart: their weight q may move.
struct Adaa2Shaper {
    double x1 = 0, x2 = 0, a1 = 0, b1 = 0, da = 0, db = 0; // two inputs, G1 / G2 at x1, last divided differences
    double y1 = 0, y2 = 0;
    void reset() { x1 = x2 = a1 = b1 = da = db = y1 = y2 = 0; }
    inline double tick(double x, double q) {
        const double y = raw(x, q);
        const double o = 2.123881 * y - 1.526743 * y1 + 0.402862 * y2;
        y2 = y1; y1 = y;
        return o;
    }
    inline double raw(double x, double q) { // without the FIR
        const double a0 = clipG1(x), b0 = clipG2(x), d = x - x1, e = x - x2;
        double na, nb;
        if (std::fabs(d) > 1e-4) { const double r = 1.0 / d; na = (a0 - a1) * r; nb = (b0 - b1) * r; }
        else { const double m = 0.5 * (x + x1); na = clipF1(m); nb = clipF2(m); }
        double y;
        if (std::fabs(e) > 1e-3) y = 2.0 * ((na - da) + q * (nb - db)) / e;
        else {
            const double xb = 0.5 * (x + x2), dd = xb - x1;
            if (std::fabs(dd) > 1e-4) {
                const double r = 1.0 / dd;
                y = 2.0 * r * (clipF1(xb) + (a1 - clipG1(xb)) * r + q * (clipF2(xb) + (b1 - clipG2(xb)) * r));
            } else { const double v = softclip(0.5 * (xb + x1)); y = v + q * v * v; }
        }
        x2 = x1; x1 = x; a1 = a0; b1 = b0; da = na; db = nb;
        return y;
    }
};
// For CLASSIC, which has to keep the treble of 1.3. Antialiasing dulls what passes straight through more than the harmonics
// the curve creates, and the two orders differ in both, so one FIR cannot fit both: fitted to the linear part (above), the
// harmonics came out 1.4 dB too loud at 6-9 kHz and 3 dB at 9-14 kHz. Here the FIR fits the harmonics, and the linear part,
// with its running gain g, gets the difference between the two FIRs.
struct ClassicShaper {
    Adaa2Shaper sh;
    double y1 = 0, y2 = 0, l1 = 0, l2 = 0, sxy = 0, sxx = 0;
    void reset() { sh.reset(); y1 = y2 = l1 = l2 = sxy = sxx = 0; }
    inline double tick(double x, double q, double cAvg) {
        const double l = (x + sh.x1 + sh.x2) / 3.0; // what the shaper does to a straight line
        const double y = sh.raw(x, q);
        sxy += (x * y - sxy) * cAvg;
        sxx += (x * x - sxx) * cAvg;
        const double g = sxy / (sxx + 1e-12);
        const double o = 1.473517 * y - 0.569298 * y1 + 0.095781 * y2 + g * (0.650364 * l - 0.957445 * l1 + 0.307081 * l2);
        y2 = y1; y1 = y; l2 = l1; l1 = l;
        return o;
    }
};

// ---------------------------------------------------------------- shared level tracking
struct TrackCoefs {
    double attR = 0, relR = 0, mkC = 0, onC = 0;
    int winN = 1;
};

// LEVEL SAFE: note-level reference (linear), slow makeup factor on the static feed-forward makeup (1 = as tabulated),
// "no note seen since reset", and a note-onset detector (slow envelope, peak of the note being measured, samples left
// in its window, number of consecutive notes far under the reference). One per engine, fed with the louder channel.
struct LevelTracker {
    double ref = 0, mk = 1.0, slow = 0, pk = 0;
    int win = 0, qn = 0;
    bool cold = true;
    void reset() { *this = LevelTracker(); }

    // e = envelope of the low band. Returns the gain in dB: threshold relative to the running note level, makeup = the
    // average gain reduction, so it tightens the same and keeps the loudness at any input level.
    inline double tick(double e, const TrackCoefs& k, const TightCurve& cv, double thr, double slope, double mkF, double mkS) {
        if (e > 1e-7) {
            if (cold) { // first note after a reset: no reference yet, so the note itself is the reference
                if (kSeed * e >= ref) ref = kSeed * e;
                else if (ref > 1e-4 && e < 0.7 * ref) cold = false;
            } else if (e > 2.0 * ref && e > 1e-4) {
                // Far over the reference: hum, rumble or a quiet verse set it. Same case as the first note after a
                // reset; chasing it with attR would duck the first hit by up to 10 dB.
                cold = true;
                ref = kSeed * e;
            } else if (e > ref) {
                ref += (e - ref) * k.attR;
            } else if (e > 0.05 * ref) {
                ref += (e - ref) * k.relR;
            } // further down: decays and rests, the reference holds
        }
        // A much quieter section (no note within 12 dB of the reference) is told apart from rests and
        // decays by its note onsets: from the 4th such note on, each one pulls the reference half way
        // (in dB) to its own level. Under -50 dB re the reference it counts as silence.
        slow += (e - slow) * k.onC;
        if (win > 0) {
            if (e > pk) pk = e;
            if (--win == 0) {
                if (pk > 0.25 * ref) qn = 0;
                else if (pk > 0.003 * ref && ++qn >= 4) { qn = 4; ref = std::sqrt(ref * pk); }
            }
        } else if (!cold && e > 1.3 * slow && e > 1e-6) {
            win = k.winN;
            pk = e;
        }
        double gr = 0.0, grRef = 0.0; // gain change in dB (<= 0); the same for the TIGHT 100 curve
        if (e > 1e-7 && ref > 1e-9) {
            const double lv = std::log(e / ref) * (1.0 / LN10_20);
            if (slope > 1e-9) gr = safeCurve(lv - thr, slope);
            grRef = safeCurve(lv - cv.thr100, cv.slope100);
        }
        // makeup = static feed-forward part for this TIGHT x a slowly adapting factor for the material
        // + the RMS top-up. The factor (the material's average gain reduction / the tabulated one) is
        // learnt on the TIGHT 100 curve from the note bodies only (not from decays and rests), at any
        // TIGHT, so it is ready when the knob moves: moving TIGHT does not swell. On the first note it
        // moves part of the way to the gain reduction at the reference level.
        if (cold) mk = mkF > 0.05 ? 1.0 + kColdMk * (-safeCurve(-thr, slope) / mkF - 1.0) : 1.0;
        else if (e > 0.25 * ref) {
            mk += (-grRef / cv.mk100 - mk) * k.mkC;
            mk = mk < 0.25 ? 0.25 : mk > 2.5 ? 2.5 : mk;
        }
        return gr + mk * mkF + mkS;
    }
};

// PUNCH: finds the picks and gives the gain that lifts their fronts. One for both voices, it hears the input.
// In a dense riff the level hardly changes from note to note: the last note still rings under the next pick. What does change are
// the overtones. So the picks are looked for in seven narrow bands between 850 Hz and 3.6 kHz and in one band for the lows. A band
// reports how far it rises above its own peak of the last 30 ms. That is about one period of a very low string, so the pulses
// of a ringing note do not count. A strong jump of the lows alone counts, too: a programmed sub has no overtones.
// A ringing chord is harder. A low fifth beats every 50 to 90 ms, through distortion by several dB. Each beat rises over the last
// 30 ms, but hardly over the last 75 ms. A rise that does not do that has to be three times as high, unless a riff is running: then weak
// picks get through. And the beats that are turned down raise the bar a little for the next ones.
// A finger slide also has highs, but it leaves the string's low overtones alone. So four bands between 180 and 370 Hz have to
// move as well.
struct PickDetector {
    static const int kUp = 8, kMid = 4, kBands = kUp + kMid; // 0 = lows, 1..7 = highs, 8..11 = low overtones
    static const int kWin = 60, kLong = 150;                 // 30 and 75 ms in steps of 0.5 ms
    double a1[kBands] = {}, a2[kBands] = {}, a3[kBands] = {}, gain[kBands] = {}, s1[kBands] = {}, s2[kBands] = {}; // SVF band-passes side by side
    double weight[kUp] = {}, weightSum = 1;
    struct Rise { double peak = -120, ref = -120, lag = -120; }; // over the peak of one window
    Rise brief[kBands], wide[kBands];
    double pk[kBands] = {}, mem[kBands] = {}, old[kBands] = {}, ring[kBands][kLong] = {};
    double target = 0, shape1 = 0, shape2 = 0; // 0..1: strength of the pick, its smoothed shape
    double aim = 1, low1 = 1, high1 = 1;       // gain the two smoothers go to, their first stages
    double share = kShare, power = 0, settle = 1, prevRise = 0, beats = 0, riff = 0;
    int step = 24, count = 0, pos = 0, hold = 0, since = 0, quiet = 0;
    bool armed = true, idle = false, counted = true;
    double cLow = 1, cHigh = 1, cPower = 0, cShare = 0, cLo = 0, cHi = 0, kLo[2] = {}, kHi[2] = {};
    double lowGain = 1, highGain = 1; // results
    static constexpr double kShare = 0.17; // typical share of lifted energy, until the real one is known

    void prepare(double fs) {
        step = std::max(1, (int)(fs / 2000.0 + 0.5));
        weightSum = 0;
        for (int b = 0; b < kBands; ++b) {
            const double k = b < kUp ? (b - 1) / (kUp - 2.0) : (b - kUp) / (kMid - 1.0);
            const double hz = b == 0 ? 100.0 : b < kUp ? 850.0 * std::pow(3600.0 / 850.0, k) : 180.0 * std::pow(370.0 / 180.0, k);
            SVF f;
            f.bp(hz, b == 0 ? 0.8 : b < kUp ? 6.0 : 5.7, fs);
            a1[b] = f.a1; a2[b] = f.a2; a3[b] = f.a3; gain[b] = f.m1;
            if (b >= kUp) continue;
            weight[b] = b ? std::exp(-0.5 * (k - 0.5)) : 0.4;
            weightSum += weight[b];
        }
        cLow = coefMs(3.0, fs);
        cHigh = coefMs(1.0, fs);
        cPower = coefMs(1000.0, fs);
        cShare = coefMs(600.0, fs);
        cLo = 1.0 - std::exp(-2.0 * kPi * 60.0 / fs);
        cHi = 1.0 - std::exp(-2.0 * kPi * 1500.0 / fs);
        reset();
    }
    void reset() {
        for (int b = 0; b < kBands; ++b) {
            pk[b] = s1[b] = s2[b] = 0;
            mem[b] = old[b] = -120.0;
            brief[b] = wide[b] = Rise();
            for (double& v : ring[b]) v = -120.0;
        }
        target = shape1 = shape2 = power = prevRise = beats = riff = 0;
        aim = low1 = high1 = 1;
        kLo[0] = kLo[1] = kHi[0] = kHi[1] = 0;
        share = kShare;
        settle = 1;
        count = pos = hold = quiet = 0;
        since = 1 << 20;
        armed = counted = true;
        idle = false;
        lowGain = highGain = 1;
    }
    // x = input of both sides, punch > 0
    void tick(const double* x, double punch) {
        if (idle) { reset(); quiet = 80; } // the knob left 0 during a note: no pick for 40 ms, the bands have to fill first
        const double in = x[0] + 0.7 * x[1]; // not the plain sum: sides in opposite phase must not cancel
        for (int b = 0; b < kBands; ++b) {
            const double v3 = in - s2[b], v1 = a1[b] * s1[b] + a2[b] * v3, v2 = s2[b] + a2[b] * s1[b] + a3[b] * v3;
            s1[b] = 2.0 * v1 - s1[b];
            s2[b] = 2.0 * v2 - s2[b];
            const double y = std::fabs(gain[b] * v1);
            pk[b] = y > pk[b] ? y : pk[b];
        }
        if (++count >= step) { count = 0; control(punch * kPunchDb * LN10_20); }
        low1 += (aim - low1) * cLow; lowGain += (low1 - lowGain) * cLow;
        high1 += (aim - high1) * cHigh; highGain += (high1 - highGain) * cHigh;
        shape1 += (target - shape1) * cHigh; shape2 += (shape1 - shape2) * cHigh;
        // The energy the lift adds is taken back from the whole signal. `share` is its running average, weighted with the
        // energy of the bass: rests do not count.
        double e = 0;
        for (int c = 0; c < 2; ++c) { // roughly as loud as the ear hears it: less below 60 Hz, 4 dB more above 1.5 kHz
            const double y = x[c] - kLo[c];
            kLo[c] += y * cLo;
            kHi[c] += (y - kHi[c]) * cHi;
            const double v = 1.58 * y - 0.58 * kHi[c];
            e += v * v;
        }
        if (e > 1e-8 && settle > cPower) settle = settle / (1.0 + settle); // starts as a plain average: 1, 1/2, 1/3 ...
        power += (e - power) * settle;
        const double w = e < 20.0 * power ? e / (power + 1e-12) : 20.0;
        share += (1.04 * shape2 * shape2 - share) * w * cShare; // 1.04: a loudness meter leaves out the quiet parts
    }

private:
    static double larger(double a, double b) { return a > b ? a : b; }
    static double smaller(double a, double b) { return a < b ? a : b; }
    static double toDb(double v) { // 20 log10(v) within 0.001 dB, v > 0: many times faster than the library
        uint64_t u;
        std::memcpy(&u, &v, 8);
        const int e = (int)(u >> 52) - 1023;
        u = (u & 0xFFFFFFFFFFFFFull) | (1023ull << 52);
        double m;
        std::memcpy(&m, &u, 8);
        m -= 1.0;
        return 6.020599913279624 * (e + (0.000031807 + m * (1.441268939 + m * (-0.705710979 + m * (0.408734172 + m * (-0.187732144 + m * 0.043431324))))));
    }
    // takes the new level into a window of n steps
    void look(Rise& r, const double* line, int n, double level) const {
        const double gone = line[pos >= n ? pos - n : pos - n + kLong];
        if (level >= r.peak) r.peak = level;
        else if (gone >= r.peak) { // the peak has left the window
            r.peak = level;
            for (int i = 1, k = pos; i < n; ++i) {
                k = k ? k - 1 : kLong - 1;
                if (line[k] > r.peak) r.peak = line[k];
            }
        }
    }
    // how far the newest level is over the peak of the window before it. Nothing below `floor` counts (dB)
    static double riseOf(Rise& r, double floor) {
        r.ref = larger(larger(floor, r.peak), r.ref - 0.25);
        if (r.lag < -119.0) r.lag = r.ref;
        const double d = r.ref - r.lag;
        r.lag = d > 0.0 ? r.lag + d * 0.0206 : r.ref; // 24 ms
        return d;
    }
    void control(double k) { // every 0.5 ms, all levels in dB. k = lift of a strong pick, natural log
        double loudest = -120.0;
        for (int b = 0; b < kBands; ++b) {
            const double level = toDb(pk[b] + 1e-6);
            pk[b] = 0;
            look(brief[b], ring[b], kWin, level);
            look(wide[b], ring[b], kLong, level);
            ring[b][pos] = level;
            mem[b] = larger(level, mem[b] - 0.0075);  // loudest of late, falls by 15 dB per second: a soft part after a loud one gets its lift soon
            old[b] = larger(level, old[b] - 0.00097); // falls by 2 dB per second: a slide or a click long after a note is still far under it
            if (b < kUp) loudest = larger(loudest, mem[b]);
        }
        if (++pos >= kLong) pos = 0;
        static const double lowFirst[kMid] = {0.4125, 0.3042, 0.1958, 0.0875}; // the upper ones hear some of a slide
        double rise = 0, rise2 = 0, low = 0, low2 = 0, body = 0, top = -120.0; // 2 = over the long window
        for (int b = 0; b < kBands; ++b) {
            const double floor = b < kUp ? larger(larger(mem[b] - 25.0, loudest - 31.0), old[b] - 30.0)
                                         : larger(larger(mem[b] - 14.0, brief[0].peak - 14.0), old[b] - 22.5);
            const double d = riseOf(brief[b], floor);
            if (b < kUp) {
                const double d2 = riseOf(wide[b], floor);
                rise += weight[b] * smaller(11.0, larger(0.0, d - 0.37));
                rise2 += weight[b] * smaller(11.0, larger(0.0, d2 - 0.37));
                top = larger(top, brief[b].ref - loudest);
                if (b == 0) { low = smaller(5.0, 0.5 * (d - 3.5)); low2 = smaller(5.0, 0.5 * (d2 - 3.5)); }
            } else body += lowFirst[b - kUp] * smaller(6.0, larger(0.0, d - 0.2));
        }
        const double gate = clamp01((body - 0.09) / 0.3);
        rise = larger(rise / weightSum, low) * gate;
        rise2 = larger(rise2 / weightSum, low2) * gate;
        riff *= 0.999; // clear picks of the last 0.5 s. From the second one on a riff is running
        const double fire = 0.75 + 1.85 * clamp01(1.0 - rise2 / 1.4) * clamp01(2.0 - riff) + 0.2 * beats;
        if (since < 1 << 20) ++since;
        if (rise <= fire && since > 60 && rise > beats) beats = rise; // not in the 30 ms after a pick, that is its own echo
        beats *= 0.999375; // 0.8 s
        if (quiet > 0) --quiet;
        else {
            if (!armed && since > 90 && rise < 0.45) armed = true; // one pick per 45 ms
            if (armed && rise > fire) { armed = counted = false; since = 0; }
            if (rise > fire && !counted && since < 40 && rise2 > 1.5) { counted = true; riff += 1.0; }
            if (rise > fire && rise > prevRise && since < 80) { // the note may come up to 40 ms after the scratch of the pick
                const double s = clamp01((rise - fire) / 2.0 + 0.42) * clamp01((top + 24.0) / 12.0); // weak picks get less
                if (s > target) { target = s; hold = 26; }
            }
        }
        prevRise = rise;
        if (hold > 0) --hold;
        else target *= 0.9726; // 18 ms
        aim = std::exp(k * target) / std::sqrt(1.0 + share * (std::exp(2.0 * k) - 1.0)); // lift, and the trim for the loudness
    }
};

struct OnePole { // low-pass y, high-pass x - y
    double z = 0;
    inline double lp(double x, double c) { z += (x - z) * c; return z; }
};

// ---------------------------------------------------------------- CLASSIC voice (the engine of 1.2 / 1.3), per channel
struct ClassicCh {
    SVF xLp1, xLp2, xHp1, xHp2, harmHp, harmLp, mud, growlBp, growlLp, clankHp, clankPost, clankLp;
    AdaaShaper growlSh, clankSh;     // LEVEL SAFE off: bit-identical to 1.2
    ClassicShaper growlSh2, clankSh2; // LEVEL SAFE on: same tone, less aliasing
    double envH = 0, envC = 0, msq = 0;
    double low = 0, high = 0;
    void reset() {
        SVF* f[] = {&xLp1, &xLp2, &xHp1, &xHp2, &harmHp, &harmLp, &mud, &growlBp, &growlLp, &clankHp, &clankPost, &clankLp};
        for (SVF* s : f) s->reset();
        growlSh.reset(); clankSh.reset(); growlSh2.reset(); clankSh2.reset();
        envH = envC = msq = low = high = 0;
    }
};

// ---------------------------------------------------------------- MODERN voice, per channel
// Level of one layer's own band. The shaper is driven relative to it, so the amount of distortion does not depend on
// how loud or how dark the bass is. `top`, the part above 2.5 kHz, counts several times for the drive (not for
// the output level), so the highest strings and slap tops are distorted less and do not fold back.
struct BandLevel {
    double msq = 0, pk = 0, msqD = 0, pkD = 0, hold = 0;
    double drive = 1.0, level = 0, gate = 1.0, attack = 0; // results: shaper input factor, output scale, 0..1, 0..1
    void reset() { *this = BandLevel(); }
    static double follow(double& m, double& p, double x, double cRms, double cPk) {
        const double a = std::fabs(x);
        m += (x * x - m) * cRms;
        p += (a - p) * (a > p ? cPk : cRms);
        const double r = std::sqrt(m);
        return 0.6 * p > r ? 0.6 * p : r; // a pick attack must not hit the rail of a level still at the last note
    }
    // top = the part above 2.5 kHz x its weight
    inline void tick(double b, double top, double cRms, double cPk, double cHold) {
        double n = follow(msq, pk, b, cRms, cPk), d = follow(msqD, pkD, b + top, cRms, cPk);
        hold = n > hold ? n : hold + (n - hold) * cHold;
        // far under the last notes (fret noise, hiss, hum in rests) the layer closes, 2:1
        const double open = kLayerGate * hold + 1e-6;
        gate = n < open ? n / open : 1.0;
        const double floor_ = kLayerHold * hold + 2e-5; // decays clean up
        level = n > floor_ ? n : floor_;
        drive = 1.0 / (d > floor_ ? d : floor_);
        const double r = std::sqrt(msq) + 1e-5; // about 1.5 while a note rings, over 4 at a pick attack
        attack = pk > 2.0 * r ? (pk < 4.0 * r ? 0.5 * pk / r - 1.0 : 1.0) : 0.0;
    }
};
struct ModernCh {
    SVF xLp1, xLp2, xHp1, xHp2, sub, harmHp, harmLp, mud, growlBp, clankBp, topHp;
    OnePole growlHp, growlLp, clankHp, clankLp;
    Adaa2Shaper growlSh, clankSh;
    BandLevel growlLv, clankLv;
    double envH = 0, growlY1 = 0, growlY2 = 0;
    double low = 0, high = 0;
    void reset() {
        SVF* f[] = {&xLp1, &xLp2, &xHp1, &xHp2, &sub, &harmHp, &harmLp, &mud, &growlBp, &clankBp, &topHp};
        for (SVF* s : f) s->reset();
        growlHp.z = growlLp.z = clankHp.z = clankLp.z = 0;
        growlSh.reset(); clankSh.reset();
        growlLv.reset(); clankLv.reset();
        envH = growlY1 = growlY2 = low = high = 0;
    }
};
struct CabCh {
    SVF f[6];
    void reset() { for (SVF& s : f) s.reset(); }
    inline double tick(double x) { for (SVF& s : f) x = s.tick(x); return x; }
};

class LBassCore : public PluginCore, public LBassScopeSource {
public:
    LBassCore() : PluginCore(kNumParams, kParams, kNumPrograms, kProgramNames, kPrograms) {}

    double freqHz(float v) const { return 40.0 * std::pow(4.0, (double)v); }
    double subDb(float v) const { return -12.0 + 18.0 * v; }
    double mudDb(float v) const { return -12.0 * v; }
    double outDb(float v) const { return -18.0 + 30.0 * v; }

    static double noMinusZero(double d) { return std::fabs(d) < 0.05 ? 0.0 : d; }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        switch (i) {
        case pFreq: std::snprintf(buf, n, "%.0f", freqHz(v)); break;
        case pSub: std::snprintf(buf, n, "%+.1f", noMinusZero(subDb(v))); break;
        case pMud: { const double d = mudDb(v); std::snprintf(buf, n, "%.1f", d > -0.05 ? 0.0 : d); } break;
        case pOut: std::snprintf(buf, n, "%+.1f", noMinusZero(outDb(v))); break;
        case pChar:
            if (v < 0.02f) std::snprintf(buf, n, "Even");
            else if (v > 0.98f) std::snprintf(buf, n, "Odd");
            else std::snprintf(buf, n, "%.0f", v * 100.0);
            break;
        case pGrit: std::snprintf(buf, n, "%s", v > 0.5f ? "Odd" : "Even"); break;
        case pSafe: case pCab: std::snprintf(buf, n, "%s", v > 0.5f ? "On" : "Off"); break;
        case pVoice: std::snprintf(buf, n, "%s", v > 0.5f ? "Modern" : "Classic"); break;
        default: std::snprintf(buf, n, "%.0f", v * 100.0); break;
        }
    }

    // A state saved by v1.2 (10 params) has none of the v1.3 params. These values make the v1.3 formulas
    // reproduce the v1.2 sound exactly: panel controls at their neutral point, LEVEL SAFE off (v1.2 Tighten).
    // Fresh inserts and factory presets use the defaults instead (LEVEL SAFE on).
    float legacyValue(int i) const override {
        switch (i) {
        case pHarmN: return kHarmNDef;
        case pTightM: return kTightMDef;
        case pGrit: return 0.f;
        case pSafe: return 0.f;
        case pVoice: case pPunch: case pCab: return 0.f; // CLASSIC, off, off: the sound of 1.3
        default: return PluginCore::legacyValue(i);
        }
    }

    const char* programCategory(int p) const override { return p >= 0 && p < kNumPrograms ? kProgramCategory[p] : nullptr; }

    void prepare(double sampleRate, int) override {
        fs_ = sampleRate > 0 ? sampleRate : 44100.0;
        fixedCoefs();
        reset();
    }
    void reset() override {
        for (SVF& f : dcHp_) f.reset();
        resetClassic();
        resetModern();
        for (CabCh& c : cab_) c.reset();
        punch_.reset();
        warm_ = 0;
        for (auto& m : meters_) m.store(0.f, std::memory_order_relaxed);
        first_ = true;
        markDirty();
    }
    // the 18..80 Hz filters ring for about this long
    int tailSamples() const override { return (int)(0.1 * fs_); }

    void process(const float* const* in, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        if (consumeDirty()) updateCoefs();
        BlockMeter bm;

        for (int i = 0; i < n; ++i) {
            if (coefMoving_ && --coefCount_ <= 0) stepCoefSmoothers();
            if (subMoving_ && --subCount_ <= 0) stepSub();
            SampleParams p;
            p.sub = sSub_.next(smoothC_); p.harm = sHarm_.next(smoothC_); p.growl = sGrowl_.next(smoothC_);
            p.clank = sClank_.next(smoothC_);
            const double mix = sMix_.next(smoothC_), outG = sOut_.next(smoothC_), outM = sOutM_.next(smoothC_);
            p.makeup = sMakeup_.next(smoothC_); p.thrDb = sThr_.next(smoothC_); p.slope = sSlope_.next(smoothC_);
            p.w2 = sW2_.next(smoothC_); p.w3 = sW3_.next(smoothC_); p.w4 = sW4_.next(smoothC_);
            p.growlDrive = sGrowlDrive_.next(smoothC_); p.clankDrive = sClankDrive_.next(smoothC_);
            p.safe = sSafe_.next(smoothC_);
            if (p.safe < 1e-9) p.safe = 0.0; else if (p.safe > 1.0 - 1e-9) p.safe = 1.0;
            p.thr2 = sThr2_.next(smoothC_); p.slope2 = sSlope2_.next(smoothC_); p.mkS = sMkS_.next(smoothC_);
            p.mkF = sMkF_.next(smoothC_);
            const double punch = glide(sPunch_), cab = glide(sCab_);

            const double x[2] = {dcHp_[0].tick((double)in[0][i]), dcHp_[1].tick((double)in[1][i])};
            double pLow = 1.0, pHigh = 1.0;
            if (punch > 0.0) { punch_.tick(x, punch); pLow = punch_.lowGain; pHigh = punch_.highGain; }
            else punch_.idle = true;
            stepVoice();
            double dry[2] = {}, wet[2] = {};
            if (runC_) classicTick(x, p, pLow, pHigh, dry, wet, bm);
            if (runM_) {
                double d[2], w[2];
                modernTick(x, p, pLow, pHigh, d, w, bm);
                if (outM != outG) { // fading out after a preset change: still at its own OUTPUT
                    const double q = outM / outG;
                    for (int c = 0; c < 2; ++c) { d[c] *= q; w[c] *= q; }
                }
                for (int c = 0; c < 2; ++c) {
                    dry[c] = voice_ >= 1.0 ? d[c] : dry[c] + (d[c] - dry[c]) * voice_;
                    wet[c] = voice_ >= 1.0 ? w[c] : wet[c] + (w[c] - wet[c]) * voice_;
                }
            }
            if (cab > 0.0) {
                if (!cabOn_) { for (CabCh& c : cab_) c.reset(); cabOn_ = true; }
                for (int c = 0; c < 2; ++c) wet[c] += (cab_[c].tick(wet[c]) - wet[c]) * cab;
            } else cabOn_ = false;

            float o[2];
            for (int c = 0; c < 2; ++c) {
                double y = (dry[c] + (wet[c] - dry[c]) * mix) * outG;
                if (!(y == y) || std::fabs(y) > 1e6) { resetAudio(); y = 0.0; }
                o[c] = (float)y;
            }
            pushDisplay(in[0][i], in[1][i], o[0], o[1], bm); // reads the input before an in-place output overwrites it
            out[0][i] = o[0];
            out[1][i] = o[1];
        }
        publishMeters(bm, n);
    }

    gui::Editor* createEditor() override { return createLBassEditor(this, this); }
    void editorSize(int& w, int& h) const override { lbassEditorSize(w, h); }

    // LBassScopeSource
    int scopeWrite() const override { return scopeW_.load(std::memory_order_acquire); }
    float scopeSample(int i) const override { return scopeBuf_[i & (kScope - 1)].load(std::memory_order_relaxed); }
    int specWrite() const override { return specW_.load(std::memory_order_acquire); }
    float specIn(int i) const override { return specInBuf_[i & (kSpec - 1)].load(std::memory_order_relaxed); }
    float specOut(int i) const override { return specOutBuf_[i & (kSpec - 1)].load(std::memory_order_relaxed); }
    float specRate() const override { return specRate_.load(std::memory_order_relaxed); }
    std::atomic<int>& displayView() const override { return view_; }
    float meter(Meter m) const override { return meters_[m].load(std::memory_order_relaxed); }
    // ADV click ("fold in"): an old set's v1.2 Tighten / Harm Trim move into TIGHT / HARMONICS so the panel
    // knobs control all of it again. The effective values stay the same (Tighten, Harmonics exactly; the
    // 300 Hz cut too, Mud Cut is re-trimmed for TIGHT's new mud curve and snapped to its default when within
    // 0.25 dB). Character, Freq and Mix have no panel equivalent and stay as they are. Only on a click, as
    // host edits, so it can be undone and automation is never touched.
    int foldPlan(int* p, float* v) const override {
        int n = 0;
        const double tighten = param(pTight), tightM = param(pTightM);
        if (std::fabs(tighten - kTightDef) > 1e-6) {
            const double t = clamp01(tighten + tightM - kTightMDef);
            double mud = clamp01(param(pMud) + mudCurve(tightM) - mudCurve(t));
            if (std::fabs(mud - kMudDef) < 0.02) mud = kMudDef;
            p[n] = pTightM; v[n++] = (float)t;
            p[n] = pTight; v[n++] = kTightDef;
            if (std::fabs(mud - param(pMud)) > 1e-6) { p[n] = pMud; v[n++] = (float)mud; }
        }
        const double h = param(pHarm);
        if (std::fabs(h - kHarmTrimDef) > 1e-6) {
            double hg = 2.0 * h * h + 2.0 * (double)param(pHarmN) - 2.0 * (double)kHarmNDef;
            hg = hg < 0.0 ? 0.0 : hg > 2.0 ? 2.0 : hg;
            p[n] = pHarmN; v[n++] = (float)(0.5 * hg);
            p[n] = pHarm; v[n++] = kHarmTrimDef;
        }
        return n;
    }

private:
    struct SampleParams {
        double sub, harm, growl, clank, makeup, thrDb, slope, w2, w3, w4, growlDrive, clankDrive, safe;
        double thr2, slope2, mkS, mkF;
    };
    struct BlockMeter { double out = 0, harm = 0, growl = 0, clank = 0, low = 0, tight = 0; };

    // ------------------------------------------------------------ CLASSIC
    void classicTick(const double* x, const SampleParams& p, double pLow, double pHigh, double* dry, double* wet, BlockMeter& bm) {
        for (int c = 0; c < 2; ++c) {
            ClassicCh& s = cl_[c];
            s.low = s.xLp2.tick(s.xLp1.tick(x[c]));
            s.high = s.xHp2.tick(s.xHp1.tick(x[c]));
            const double al = std::fabs(s.low);
            s.envC += (al - s.envC) * (al > s.envC ? attC_ : relC_);
        }
        // LEVEL SAFE: one detector (the louder side) and one gain for both sides, so the image does not move.
        // The state always runs, so switching LEVEL SAFE on mid-song is seamless.
        const double tightDb = trC_.tick(std::fmax(cl_[0].envC, cl_[1].envC), tc_, kCurveClassic, p.thr2, p.slope2, p.mkF, p.mkS);
        const double gSafe = p.safe > 0.0 ? std::exp(tightDb * LN10_20) : 1.0;
        double over12 = 0.0; // v1.2 Tighten: dB over the threshold, louder side
        for (int c = 0; c < 2; ++c) {
            ClassicCh& s = cl_[c];
            const double low = s.low, high = s.high;
            dry[c] = low + high;
            s.msq += (x[c] * x[c] - s.msq) * coefN_;
            const double envN = std::sqrt(s.msq) + 1e-4;

            // low band: tighten (compressor)
            double lowC = low;
            if (p.safe < 1.0) { // v1.2 Tighten (absolute threshold, fixed makeup), bit-identical to v1.2
                if (p.slope > 1e-12 && s.envC > 1e-6) {
                    const double over = std::log(s.envC) / LN10_20 - p.thrDb;
                    if (over > 0.0) lowC *= std::exp(-over * p.slope * LN10_20);
                    over12 = std::fmax(over12, over);
                }
                lowC *= p.makeup; // exactly 1 at Tighten 0
            }
            if (p.safe > 0.0) lowC = p.safe >= 1.0 ? low * gSafe : lowC + (low * gSafe - lowC) * p.safe;
            lowC *= pLow; // PUNCH: exactly 1 at 0

            // psychoacoustic harmonics: Chebyshev polynomials on the level-normalised low band
            double hOut = 0.0;
            if (p.harm > 1e-6) {
                const double a = std::fabs(lowC);
                s.envH = a > s.envH ? a : s.envH * relH_;
                const double e = s.envH + 1e-9;
                double xn = lowC / e;
                if (xn > 1.0) xn = 1.0; else if (xn < -1.0) xn = -1.0;
                const double x2 = xn * xn;
                const double t2 = 2.0 * x2 - 1.0, t3 = xn * (4.0 * x2 - 3.0), t4 = 8.0 * x2 * x2 - 8.0 * x2 + 1.0;
                hOut = s.harmLp.tick(s.harmHp.tick((p.w2 * t2 + p.w3 * t3 + p.w4 * t4) * e)) * p.harm;
            }

            const double hiM = s.mud.tick(high) * pHigh;
            double gOut = 0.0;
            if (p.growl > 1e-6) {
                const double v = s.growlBp.tick(high) / envN * p.growlDrive;
                double y = 0.0;
                if (p.safe < 1.0) y = s.growlSh.tick(v);
                if (p.safe > 0.0) { const double y2 = s.growlSh2.tick(v, 0.0, coefN_); y = p.safe >= 1.0 ? y2 : y + (y2 - y) * p.safe; }
                gOut = s.growlLp.tick(y * envN) * p.growl * pHigh;
            }
            double cOut = 0.0;
            if (p.clank > 1e-6) {
                const double v = s.clankHp.tick(high) / envN * p.clankDrive; // incl. 0.35*y^2
                double y = 0.0;
                if (p.safe < 1.0) y = s.clankSh.tick(v);
                if (p.safe > 0.0) { const double y2 = s.clankSh2.tick(v, 0.35, coefN_); y = p.safe >= 1.0 ? y2 : y + (y2 - y) * p.safe; }
                cOut = s.clankLp.tick(s.clankPost.tick(y * envN)) * p.clank * pHigh;
            }
            wet[c] = lowC * p.sub + hOut + hiM + gOut + cOut;
            meter(bm, low, hOut, gOut, cOut);
        }
        const double db12 = -(over12 + 0.5 * p.thrDb) * p.slope; // v1.2: reduction and fixed makeup
        bm.tight = p.safe >= 1.0 ? tightDb : db12 + (tightDb - db12) * p.safe;
    }

    // ------------------------------------------------------------ MODERN
    // Differences to CLASSIC, all of them measured on bass DIs:
    //  - the low band reaches one octave higher (160 Hz), so TIGHT and HARMONICS work on the notes a bass really plays
    //    and on basses with little below 80 Hz; SUB LEVEL is a shelf at 80 Hz inside it
    //  - GROWL and CLANK use band-passes and gentle one-pole post filters: the layers stay within about 90 degrees of the
    //    dry signal and only add (CLASSIC cuts a notch at 1.7-2.2 kHz / 5 kHz)
    //  - each layer is driven relative to its own band and follows pick attacks; it closes in rests
    //  - GRIT also changes GROWL, from tube-like to fuzz-like
    void modernTick(const double* x, const SampleParams& p, double pLow, double pHigh, double* dry, double* wet, BlockMeter& bm) {
        double low = 0;
        for (int c = 0; c < 2; ++c) {
            ModernCh& s = mo_[c];
            s.low = s.xLp2.tick(s.xLp1.tick(x[c]));
            s.high = s.xHp2.tick(s.xHp1.tick(x[c]));
            low = std::fmax(low, std::fabs(s.low));
        }
        envM_ += (low - envM_) * (low > envM_ ? attM_ : relM_);
        double db = trM_.tick(envM_, tcM_, kCurveModern, sThrM_.next(smoothC_), sSlopeM_.next(smoothC_), sMkFM_.next(smoothC_), sMkSM_.next(smoothC_));
        if (p.safe < 1.0) { // LEVEL SAFE off: absolute threshold and fixed makeup, as in CLASSIC
            const double over = envM_ > 1e-6 ? std::log(envM_) / LN10_20 - p.thrDb : 0.0;
            const double fixed = (over > 0.0 ? -over * p.slope : 0.0) - p.thrDb * p.slope * 0.5;
            db = fixed + (db - fixed) * p.safe;
        }
        const double g = std::exp(db * LN10_20);
        const double gLow = g * pLow;
        const double hg = glide(sHarmM_), w2 = glide(sW2M_), w3 = glide(sW3M_), w4 = glide(sW4M_), w5 = glide(sW5M_);
        const double gg = glide(sGrowlM_), gd = glide(sGrowlDriveM_), gq = glide(sGrowlQM_);
        const double cg = glide(sClankM_), cd = glide(sClankDriveM_);
        for (int c = 0; c < 2; ++c) {
            ModernCh& s = mo_[c];
            dry[c] = s.low + s.high;
            const double lowC = s.low * gLow;

            double hOut = 0.0;
            if (hg > 0.0) {
                const double a = std::fabs(lowC);
                s.envH = a > s.envH ? a : s.envH * relH_;
                const double e = s.envH + 1e-9;
                double t = lowC / e;
                if (t > 1.0) t = 1.0; else if (t < -1.0) t = -1.0;
                const double q = t * t;
                // signs + - - +: the partials do not all peak together with the note, 2-5 dB less peak level
                const double y = w2 * (2.0 * q - 1.0) - w3 * t * (4.0 * q - 3.0) - w4 * (8.0 * q * (q - 1.0) + 1.0)
                               + w5 * t * (q * (16.0 * q - 20.0) + 5.0);
                hOut = s.harmLp.tick(s.harmHp.tick(y * e)) * hg;
            }
            const double hiM = s.mud.tick(s.high) * pHigh;
            const double top = gg > 0.0 || cg > 0.0 ? s.topHp.tick(s.high) : 0.0;
            double gOut = 0.0;
            if (gg > 0.0) {
                const double b = s.growlBp.tick(s.high);
                s.growlLv.tick(b, kTopGrowl * top, coefN_, cPk_, cHold_);
                const double y0 = s.growlSh.tick(b * s.growlLv.drive * gd, gq) * s.growlLv.level;
                // two zeros at fs / 2: nearly all of what folds back from the fuzz sits above 15 kHz
                const double y = 0.25 * (y0 + 2.0 * s.growlY1 + s.growlY2);
                s.growlY2 = s.growlY1; s.growlY1 = y0;
                const double y1 = y - s.growlHp.lp(y, cGrowlHp_); // DC and envelope thump of the even part
                gOut = s.growlLp.lp(y1, cGrowlLp_) * gg * s.growlLv.gate * pHigh;
            }
            double cOut = 0.0;
            if (cg > 0.0) {
                const double b = s.clankBp.tick(s.high);
                s.clankLv.tick(b, kTopClank * top, coefN_, cPk_, cHold_);
                const double y = s.clankSh.tick(b * s.clankLv.drive * cd, 0.35) * s.clankLv.level;
                const double y1 = y - s.clankHp.lp(y, cClankHp_);
                cOut = s.clankLp.lp(y1, cClankLp_) * cg * s.clankLv.gate * (1.0 + kClankAttack * s.clankLv.attack) * pHigh;
            }
            wet[c] = s.sub.tick(lowC) + hOut + hiM + gOut + cOut;
            meter(bm, s.low, hOut, gOut, cOut);
        }
        bm.tight = db;
    }

    // VOICE switch: the engine that comes in runs silently for 60 ms (its filters start from zero), then both are
    // crossfaded in 20 ms and the other one stops. Settled: only one of them costs CPU. MODERN keeps its values and its
    // OUTPUT while it fades out (see updateCoefs): with those of a CLASSIC preset it would be up to 12 dB too loud.
    void stepVoice() {
        if (voice_ == voiceT_) {
            if (runC_ && runM_) { runC_ = voiceT_ < 0.5; runM_ = !runC_; } // switched back during the 60 ms
            return;
        }
        if (!runM_) { resetModern(); runM_ = true; warm_ = warmN_; }
        if (!runC_) { resetClassic(); runC_ = true; warm_ = warmN_; }
        if (warm_ > 0) { --warm_; return; }
        voice_ += voiceT_ > voice_ ? voiceStep_ : -voiceStep_;
        if (std::fabs(voice_ - voiceT_) < 0.75 * voiceStep_) {
            voice_ = voiceT_;
            runC_ = voiceT_ < 0.5; runM_ = !runC_;
        }
    }
    void resetClassic() { for (ClassicCh& c : cl_) c.reset(); trC_.reset(); }
    void resetModern() { for (ModernCh& c : mo_) c.reset(); trM_.reset(); envM_ = 0; }
    void resetAudio() { // bad sample: filters and followers start again, parameters stay
        for (SVF& f : dcHp_) f.reset();
        resetClassic(); resetModern();
        for (CabCh& c : cab_) c.reset();
        punch_.reset();
    }

    // one-pole glide that lands exactly (settled parameters cost one compare)
    double glide(Smoothed& s) const {
        if (s.cur == s.target) return s.cur;
        s.cur += (s.target - s.cur) * smoothC_;
        if (std::fabs(s.target - s.cur) < 1e-5) s.cur = s.target;
        return s.cur;
    }

    // ------------------------------------------------------------ display data (relaxed atomics, read by the editor)
    static void meter(BlockMeter& b, double low, double h, double g, double c) {
        b.low = std::fmax(b.low, std::fabs(low)); b.harm = std::fmax(b.harm, std::fabs(h));
        b.growl = std::fmax(b.growl, std::fabs(g)); b.clank = std::fmax(b.clank, std::fabs(c));
    }
    void pushDisplay(float il, float ir, float ol, float r, BlockMeter& bm) {
        const float m = 0.5f * (ol + r);
        bm.out = std::fmax(bm.out, (double)std::fmax(std::fabs(ol), std::fabs(r)));
        if (++scopeCount_ >= scopeDecim_) {
            scopeCount_ = 0;
            const int w = scopeW_.load(std::memory_order_relaxed);
            scopeBuf_[w & (kScope - 1)].store(m, std::memory_order_relaxed);
            scopeW_.store((w + 1) & 0x3FFFFFFF, std::memory_order_release);
        }
        specInSum_ += 0.5f * (il + ir);
        specOutSum_ += m;
        if (++specCount_ >= specDecim_) {
            const float k = 1.f / (float)specDecim_;
            const int w = specW_.load(std::memory_order_relaxed);
            specInBuf_[w & (kSpec - 1)].store(specInSum_ * k, std::memory_order_relaxed);
            specOutBuf_[w & (kSpec - 1)].store(specOutSum_ * k, std::memory_order_relaxed);
            specW_.store((w + 1) & 0x3FFFFFFF, std::memory_order_release);
            specCount_ = 0;
            specInSum_ = specOutSum_ = 0.f;
        }
    }
    void publishMeters(const BlockMeter& b, int n) {
        const float rel = (float)std::exp(-(double)n / (0.25 * fs_)); // peak hold that falls 35 dB/s
        const double v[] = {b.out, b.low, b.harm * sOut_.cur, b.growl * sOut_.cur, b.clank * sOut_.cur};
        for (int k = 0; k < 5; ++k) {
            const float old = meters_[k].load(std::memory_order_relaxed) * rel;
            meters_[k].store((float)v[k] > old ? (float)v[k] : old, std::memory_order_relaxed);
        }
        meters_[kTightDb].store((float)b.tight, std::memory_order_relaxed);
    }

    double fs_ = 44100.0;
    SVF dcHp_[2];
    ClassicCh cl_[2];
    ModernCh mo_[2];
    CabCh cab_[2];
    LevelTracker trC_, trM_;
    TrackCoefs tc_, tcM_;
    PickDetector punch_;
    double envM_ = 0;
    bool first_ = true, cabOn_ = false;
    bool runC_ = true, runM_ = false;
    double voice_ = 0, voiceT_ = 0, voiceStep_ = 1e-3; // 0 = CLASSIC, 1 = MODERN
    int warm_ = 0, warmN_ = 1;
    double relH_ = 0, attC_ = 0, relC_ = 0, attM_ = 0, relM_ = 0, coefN_ = 0, smoothC_ = 0;
    double cPk_ = 0, cHold_ = 0;
    double cGrowlHp_ = 0, cGrowlLp_ = 0, cClankHp_ = 0, cClankLp_ = 0;
    Smoothed sSub_, sHarm_, sGrowl_, sClank_, sMix_, sOut_, sOutM_, sMakeup_, sThr_, sSlope_;
    Smoothed sSafe_, sThr2_, sSlope2_, sMkS_, sMkF_;
    Smoothed sW2_, sW3_, sW4_, sGrowlDrive_, sClankDrive_;
    Smoothed sPunch_, sCab_;
    Smoothed sThrM_, sSlopeM_, sMkFM_, sMkSM_, sHarmM_, sW2M_, sW3M_, sW4M_, sW5M_;
    Smoothed sGrowlM_, sGrowlDriveM_, sGrowlQM_, sClankM_, sClankDriveM_;
    // Freq (normalised, log-frequency), Mud and MODERN's sub shelf glide; their SVF coefficients are recomputed
    // every kCoefStep (sub: kSubStep) samples while moving and land exactly on the target when settled.
    static const int kCoefStep = 16, kSubStep = 2;
    Smoothed sFreqV_, sMudDb_, sSubDb_;
    double coefStepC_ = 0, subStepC_ = 0;
    bool coefMoving_ = false, subMoving_ = false;
    int coefCount_ = 0, subCount_ = 0;

    // coefficients of src with the state of dst
    static void copyCoefs(SVF& dst, const SVF& src) {
        const double i1 = dst.ic1, i2 = dst.ic2;
        dst = src;
        dst.ic1 = i1; dst.ic2 = i2;
    }
    static void lowShelf(SVF& s, double fc, double db, double fs) {
        const double A = std::pow(10.0, db / 40.0), k = 1.41421356237309505;
        s.core(SVF::prewarp(fc, fs) / std::sqrt(A), k);
        s.m0 = 1.0; s.m1 = k * (A - 1.0); s.m2 = A * A - 1.0;
    }
    void setXoverCoefs(double v) {
        const double f = freqHz((float)v);
        const double bw = 0.70710678118654752;
        ClassicCh& a = cl_[0];
        a.xLp1.lp(f, bw, fs_); copyCoefs(a.xLp2, a.xLp1);
        a.xHp1.hp(f, bw, fs_); copyCoefs(a.xHp2, a.xHp1); copyCoefs(a.harmHp, a.xHp1);
        a.harmLp.lp(f * 6.0 > 700.0 ? f * 6.0 : 700.0, bw, fs_);
        ClassicCh& b = cl_[1];
        copyCoefs(b.xLp1, a.xLp1); copyCoefs(b.xLp2, a.xLp1);
        copyCoefs(b.xHp1, a.xHp1); copyCoefs(b.xHp2, a.xHp1); copyCoefs(b.harmHp, a.xHp1);
        copyCoefs(b.harmLp, a.harmLp);
        SVF lp, hp, hh;
        lp.lp(2.0 * f, bw, fs_); hp.hp(2.0 * f, bw, fs_); hh.hp(kHarmHpM * f, bw, fs_);
        for (ModernCh& m : mo_) {
            copyCoefs(m.xLp1, lp); copyCoefs(m.xLp2, lp);
            copyCoefs(m.xHp1, hp); copyCoefs(m.xHp2, hp);
            copyCoefs(m.harmHp, hh);
        }
    }
    void setMudCoefs(double db) {
        SVF m;
        m.bell(kMudFreq, 0.9, db, fs_);
        for (ClassicCh& c : cl_) copyCoefs(c.mud, m);
        for (ModernCh& c : mo_) copyCoefs(c.mud, m);
    }
    void setSubCoefs() {
        SVF m;
        lowShelf(m, freqHz((float)sFreqV_.cur) * kSubShelf, sSubDb_.cur, fs_);
        for (ModernCh& c : mo_) copyCoefs(c.sub, m);
    }
    void stepCoefSmoothers() {
        coefCount_ = kCoefStep;
        bool moving = false;
        if (sFreqV_.cur != sFreqV_.target) {
            sFreqV_.next(coefStepC_);
            if (std::fabs(sFreqV_.target - sFreqV_.cur) < 2e-4) sFreqV_.snap(); else moving = true;
            setXoverCoefs(sFreqV_.cur);
            setSubCoefs();
        }
        if (sMudDb_.cur != sMudDb_.target) {
            sMudDb_.next(coefStepC_);
            if (std::fabs(sMudDb_.target - sMudDb_.cur) < 0.005) sMudDb_.snap(); else moving = true;
            setMudCoefs(sMudDb_.cur);
        }
        coefMoving_ = moving;
    }
    void stepSub() { // MODERN's sub shelf carries the loudest part of the signal: finer steps, or it crackles when moved
        subCount_ = kSubStep;
        sSubDb_.next(subStepC_);
        if (std::fabs(sSubDb_.target - sSubDb_.cur) < 0.005) { sSubDb_.snap(); subMoving_ = false; }
        setSubCoefs();
    }

    // ring buffers for the editor: output waveform (about 6 kHz) and input / output for a spectrum (22-24 kHz)
    static const int kScope = 1024, kSpec = 4096;
    std::atomic<float> scopeBuf_[kScope] = {}, specInBuf_[kSpec] = {}, specOutBuf_[kSpec] = {};
    std::atomic<int> scopeW_{0}, specW_{0};
    mutable std::atomic<int> view_{0};
    std::atomic<float> specRate_{24000.f}, meters_[kNumMeters] = {};
    int scopeDecim_ = 8, scopeCount_ = 0, specDecim_ = 2, specCount_ = 0;
    float specInSum_ = 0, specOutSum_ = 0;

    // everything that depends on the sample rate only
    void fixedCoefs() {
        const double bw = 0.70710678118654752;
        for (SVF& f : dcHp_) f.hp(18.0, bw, fs_);
        for (ClassicCh& c : cl_) {
            c.clankSh.q = 0.35;
            c.growlBp.bp(1000.0, 0.7, fs_);
            c.growlLp.lp(5500.0, bw, fs_);
            c.clankHp.hp(2200.0, bw, fs_);
            c.clankPost.hp(1800.0, bw, fs_);
            c.clankLp.lp(9000.0, bw, fs_);
        }
        for (ModernCh& c : mo_) {
            c.growlBp.bp(kGrowlHz, kGrowlQ, fs_);
            c.clankBp.bp(kClankHz, kClankQ, fs_);
            c.topHp.hp(kTopHz, bw, fs_);
        }
        auto pole = [this](double hz) { return 1.0 - std::exp(-2.0 * kPi * hz / fs_); };
        cGrowlHp_ = pole(kGrowlHpHz); cGrowlLp_ = pole(kGrowlLpHz);
        cClankHp_ = pole(kClankHpHz); cClankLp_ = pole(kClankLpHz);
        for (CabCh& c : cab_) {
            c.f[0].hp(45.0, 0.9, fs_);
            c.f[1].bell(95.0, 1.1, 2.5, fs_);
            c.f[2].bell(420.0, 0.8, -3.5, fs_);
            c.f[3].bell(2200.0, 1.1, 4.0, fs_);
            c.f[4].lp(4600.0, 0.541, fs_);
            c.f[5].lp(4600.0, 1.307, fs_);
        }
        relH_ = std::exp(-1.0 / (0.050 * fs_));
        attC_ = coefMs(4.0, fs_);
        relC_ = coefMs(120.0, fs_);
        attM_ = coefMs(kAttM, fs_);
        relM_ = coefMs(kRelM, fs_);
        coefN_ = coefMs(80.0, fs_);
        smoothC_ = coefMs(15.0, fs_);
        coefStepC_ = 1.0 - std::pow(1.0 - smoothC_, (double)kCoefStep);
        subStepC_ = 1.0 - std::pow(1.0 - smoothC_, (double)kSubStep);
        punch_.prepare(fs_);
        cPk_ = coefMs(1.0, fs_);
        cHold_ = coefMs(1200.0, fs_);
        tc_.attR = coefMs(kAttR, fs_);
        tc_.relR = coefMs(2000.0, fs_);
        tc_.mkC = coefMs(800.0, fs_);
        tc_.onC = coefMs(100.0, fs_);
        tc_.winN = (int)(0.05 * fs_);
        tcM_ = tc_;
        tcM_.attR = coefMs(kAttRM, fs_);
        tcM_.relR = coefMs(kRelRM, fs_);
        warmN_ = (int)(0.06 * fs_);
        voiceStep_ = 1.0 / (0.02 * fs_);
        scopeDecim_ = std::max(1, (int)(fs_ / 6000.0 + 0.5));
        specDecim_ = std::max(1, (int)(fs_ / 22050.0));
        specRate_.store((float)(fs_ / specDecim_), std::memory_order_relaxed);
    }

    void updateCoefs() {
        // effective values (see the formulas at the top). Every "+ (new - neutral)" term is exactly 0 for an
        // old state, so v1.2 states compute bit-identical values.
        const double tightM = (double)param(pTightM) - (double)kTightMDef;
        const double t = clamp01((double)param(pTight) + tightM);
        const double thrDb = -30.0 * t;
        const double slope = 1.0 - 1.0 / (1.0 + 5.0 * t);
        sThr_.target = thrDb;
        sSlope_.target = slope;
        sMakeup_.target = dbToLin(-thrDb * slope * 0.5);
        // LEVEL SAFE curve: threshold 0..-10 dB under the note level, ratio 1:1..5:1
        sThr2_.target = kCurveClassic.thr100 * t;
        sSlope2_.target = kCurveClassic.slope100 * t;
        sMkS_.target = 0.9 * t; // the average-GR makeup is a log mean; this tops up the RMS loss of the peaks
        sMkF_.target = mkStatic(kCurveClassic.mk100, t);
        sSafe_.target = param(pSafe) > 0.5f ? 1.0 : 0.0;

        const bool grit = param(pGrit) > 0.5f;
        const double c = clamp01((double)param(pChar) + (grit ? 0.6 : 0.0));
        sW2_.target = 1.0 - c;
        sW3_.target = c;
        sW4_.target = 0.25 + 0.15 * c;

        const double h = param(pHarm);
        const double harmN = 2.0 * (double)param(pHarmN) - 2.0 * (double)kHarmNDef;
        double hg = 2.0 * h * h + harmN;
        hg = hg < 0.0 ? 0.0 : hg > 2.0 ? 2.0 : hg;
        const double hgM = 0.5 * hg;       // MODERN has its own levels
        if (grit) hg *= kGritTrim;         // level-match ODD to EVEN (see kGritTrim)
        sHarm_.target = hg;
        sSub_.target = dbToLin(subDb(param(pSub)));
        const double g = param(pGrowl);
        sGrowlDrive_.target = 1.5 + 6.0 * g;
        sGrowl_.target = 0.9 * g;
        const double k = param(pClank);
        sClankDrive_.target = 2.0 + 8.0 * k;
        sClank_.target = 0.6 * k;
        sMix_.target = param(pMix);
        sOut_.target = dbToLin(outDb(param(pOut)));
        sPunch_.target = param(pPunch);
        sCab_.target = param(pCab) > 0.5f ? 1.0 : 0.0;
        voiceT_ = param(pVoice) > 0.5f ? 1.0 : 0.0;

        // MODERN, except while it fades out: then it keeps the values it was playing with
        if (first_ || !runM_ || voiceT_ > 0.5) {
            sThrM_.target = kCurveModern.thr100 * t;
            sSlopeM_.target = kCurveModern.slope100 * t;
            sMkSM_.target = kTopUpM * t;
            sMkFM_.target = mkStatic(kCurveModern.mk100, t);
            sSubDb_.target = subDb(param(pSub));
            sHarmM_.target = kHarmGainM * hgM * (1.0 + (kGritTrimM - 1.0) * (c < 0.2 ? 0.0 : (c - 0.2) / 0.8));
            sW2M_.target = 0.90 * (1.0 - c) + 0.10;
            sW3M_.target = 0.15 + 0.85 * c;
            sW4M_.target = 0.55 * (1.0 - c) + 0.10;
            sW5M_.target = 0.95 * c;
            SVF lp;
            lp.lp(700.0 + 1600.0 * c, 0.70710678118654752, fs_);
            for (ModernCh& m : mo_) copyCoefs(m.harmLp, lp);
            sGrowlM_.target = kGrowlGainM * g * (grit ? kGritGrowlTrim : 1.0);
            sGrowlDriveM_.target = (1.2 + kGrowlDriveM * g) * (grit ? 2.6 : 1.0);
            sGrowlQM_.target = grit ? 0.0 : 0.45;
            sClankM_.target = kClankGainM * k * (1.4 - 0.4 * k);
            sClankDriveM_.target = 1.0 + kClankDriveM * k;
            sOutM_.target = sOut_.target;
        }

        sFreqV_.target = param(pFreq);
        const double mudM = mudCurve(param(pTightM)) - mudCurve(kTightMDef); // exactly 0 at TIGHT's neutral 0.3
        sMudDb_.target = -12.0 * clamp01((double)param(pMud) + mudM);   // = mudDb(Mud Cut) for v1.2 states

        if (first_) {
            Smoothed* s[] = {&sSub_, &sHarm_, &sGrowl_, &sClank_, &sMix_, &sOut_, &sOutM_, &sMakeup_, &sThr_, &sSlope_,
                             &sW2_, &sW3_, &sW4_, &sGrowlDrive_, &sClankDrive_, &sFreqV_, &sMudDb_, &sSubDb_,
                             &sSafe_, &sThr2_, &sSlope2_, &sMkS_, &sMkF_, &sPunch_, &sCab_,
                             &sThrM_, &sSlopeM_, &sMkFM_, &sMkSM_, &sHarmM_, &sW2M_, &sW3M_, &sW4M_, &sW5M_,
                             &sGrowlM_, &sGrowlDriveM_, &sGrowlQM_, &sClankM_, &sClankDriveM_};
            for (Smoothed* x : s) x->snap();
            setXoverCoefs(sFreqV_.cur);
            setMudCoefs(sMudDb_.cur);
            setSubCoefs();
            coefMoving_ = subMoving_ = false;
            coefCount_ = subCount_ = 0;
            voice_ = voiceT_;
            runM_ = voiceT_ > 0.5; runC_ = !runM_;
            first_ = false;
        } else {
            if (sFreqV_.cur != sFreqV_.target || sMudDb_.cur != sMudDb_.target) {
                if (!coefMoving_) coefCount_ = 1; // start gliding on the next sample
                coefMoving_ = true;
            }
            if (sSubDb_.cur != sSubDb_.target) {
                if (!subMoving_) subCount_ = 1;
                subMoving_ = true;
            }
        }
    }
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "LBass", PLUGIN_VENDOR, PLUGIN_URL, "1.4.0", 1400,
        ('L' << 24) | ('b' << 16) | ('M' << 8) | 'e', // VST2 ID - unchanged since v1.0 (keeps old sets loading)
        {0x8D065637, 0x44014027, 0x8ACA1EFB, 0xD127D9DD},
        "Fx|Distortion",
    };
    return d;
}

PluginCore* createPluginCore() { return new LBassCore(); }
