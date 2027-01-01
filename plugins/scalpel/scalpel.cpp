// SCALPEL - tuning-aware tightening boost for metal guitar, goes before the amp sim. Zero latency.
// TIGHT, LOW CUT, MID, BOOST, DRIVE, BRIGHT, GATE, TUNING.
#include <cmath>
#include <cstdio>
#include "core/plugin_core.h"
#include "scalpel_dsp.h"
#include "scalpel_editor.h"

namespace {

enum { pTight, pBoost, pDrive, pGate, pBright, pTuning, pMid, pLowCut, kNumParams };
const float kTuningDefault = 2.0f / 14.0f; // D2

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Tight", "", 0.50f, 0,
     "Where the boost starts: lows below it stay up to 17 dB under the pick range, so the amp distorts your pick attack "
     "instead of the boom. Left = thick, right = surgical; the value is the corner for your tuning."},
    {"Boost", "dB", 0.6667f, 0,
     "How hard the pick range (2 kHz) hits your amp, 0 to +18 dB: the main djent control. Lower the amp's own "
     "gain a little as you turn this up."},
    {"Drive", "dB", 0.0f, 0,
     "The pedal's own saturation before the amp: it squeezes your picking so notes sustain longer and chugs hit evenly. "
     "0 = clean boost, grit starts near +20. Level-matched for peaks near -12 dB on the IN meter; quieter guitars get louder."},
    {"Gate", "dB", 0.0f, 0,
     "Noise gate keyed from your clean guitar, so it follows your picking, not the distortion. Right = higher "
     "threshold and faster close; use this gate or your amp's gate, not both. LEARN sets it for you."},
    {"Bright", "", 0.0f, 1,
     "ON lets more presence and pick attack into the amp, for dark amps or cabs. OFF keeps fizz out, for bright "
     "amp sims and very low tunings."},
    {"Tuning", "", kTuningDefault, 14,
     "Your lowest string: E2 = E standard, D2 = D standard or drop D, B1 = 7-string, A1 = drop A, F#1 = 8-string, "
     "D1 = an octave below D standard and anything lower (flats: D# = Eb, A# = Bb). Tight, Low Cut and the gate adapt to it; "
     "presets never change it. LEARN hears it for you."},
    {"Mid", "dB", 0.5f, 0,
     "Mids into the amp, +-10 dB around 800 Hz. Left = scooped and modern, right = vocal: thrash bite, leads that cut. "
     "This changes how the amp distorts, so it works where the amp's own mid knob cannot."},
    {"Low Cut", "", 0.0f, 0,
     "Removes the lowest notes' boom before the amp: a steep cut that TIGHT cannot do. Fully left it only takes rumble "
     "below your lowest string; halfway chugs turn dry and percussive, right is a thin, clicky machine sound."},
};

const int kNumPrograms = 14;
const char* const kProgramNames[kNumPrograms] = {
    "Modern Tight", "Surgical", "Thrash Push", "Thick Doom", "Lead Sustain", "Funk Cutting",
    // since 1.1
    "Djent Click", "Swedish Saw", "Scooped 84", "Low Tuned Wall", "Endless Lead", "Cutting Lead", "Bass Bite", "On The Edge"};
const char* const kProgramCategories[kNumPrograms] = {
    "RHYTHM", "RHYTHM", "RHYTHM", "RHYTHM", "LEAD", "CLEAN", "RHYTHM", "RHYTHM", "RHYTHM", "RHYTHM", "LEAD", "LEAD", "BASS", "CLEAN"};
// Boost v = dB/18, Drive v = 1 - sqrt(1 - dB/48), Gate v = 0.02 + 0.98 (T + 78)/42, Mid v = 0.5 + dB/20.
// Tuning is only what a new instance starts with: choosing a preset keeps it (presetKeeps).
//                         Tight  Boost    Drive    Gate   Bright Tuning     Mid    LowCut
const float kPrograms[kNumPrograms * kNumParams] = {
    /* 0  Modern Tight   */ 0.50f, 0.6667f, 0.0000f, 0.00f, 0, kTuningDefault, 0.50f, 0.00f,
    /* 1  Surgical       */ 0.60f, 0.7778f, 0.0000f, 0.72f, 1, kTuningDefault, 0.50f, 0.00f,
    /* 2  Thrash Push    */ 0.25f, 0.6111f, 0.2640f, 0.58f, 1, kTuningDefault, 0.80f, 0.00f,
    /* 3  Thick Doom     */ 0.15f, 0.4444f, 0.2362f, 0.00f, 0, kTuningDefault, 0.50f, 0.00f,
    /* 4  Lead Sustain   */ 0.35f, 0.7778f, 0.6464f, 0.44f, 1, kTuningDefault, 0.65f, 0.00f,
    /* 5  Funk Cutting   */ 0.40f, 0.4444f, 0.0000f, 0.58f, 1, kTuningDefault, 0.40f, 0.00f,
    /* 6  Djent Click    */ 0.65f, 0.8333f, 0.0000f, 0.72f, 1, kTuningDefault, 0.40f, 0.60f,
    /* 7  Swedish Saw    */ 0.35f, 0.7222f, 0.5000f, 0.58f, 1, kTuningDefault, 0.95f, 0.00f,
    /* 8  Scooped 84     */ 0.35f, 0.7222f, 0.2362f, 0.58f, 1, kTuningDefault, 0.00f, 0.20f,
    /* 9  Low Tuned Wall */ 0.35f, 0.6111f, 0.1584f, 0.51f, 0, kTuningDefault, 0.60f, 0.45f,
    /* 10 Endless Lead   */ 0.40f, 0.7778f, 0.7959f, 0.51f, 1, kTuningDefault, 0.80f, 0.35f,
    /* 11 Cutting Lead   */ 0.55f, 0.8889f, 0.3876f, 0.37f, 1, kTuningDefault, 1.00f, 0.50f,
    /* 12 Bass Bite      */ 0.00f, 0.5278f, 0.5918f, 0.00f, 1, kTuningDefault, 0.80f, 0.00f,
    /* 13 On The Edge    */ 0.35f, 0.5000f, 0.3876f, 0.30f, 1, kTuningDefault, 0.40f, 0.15f,
};

class ScalpelCore : public PluginCore {
public:
    ScalpelCore() : PluginCore(kNumParams, kParams, kNumPrograms, kProgramNames, kPrograms) {}

    const char* programCategory(int p) const override { return p >= 0 && p < kNumPrograms ? kProgramCategories[p] : nullptr; }

    bool presetKeeps(int i) const override { return i == pTuning; }   // it belongs to the guitar

    void formatParam(int i, float v, char* buf, size_t n) const override {
        switch (i) {
        case pTight: {
            const double fc = scl::cornerHz(v, scl::tuningHz(scl::tuningIndex(param(pTuning))));
            if (fc < 999.5) std::snprintf(buf, n, "%.0f Hz", fc);
            else std::snprintf(buf, n, "%.1f kHz", fc / 1000.0);
            break;
        }
        case pBoost: std::snprintf(buf, n, "%+.1f", scl::boostDb(v)); break;
        case pDrive: {
            const double db = scl::driveDb(v);
            if (db < 0.5) std::snprintf(buf, n, "0");
            else std::snprintf(buf, n, "%+.0f", db);
            break;
        }
        case pMid: {
            const double db = scl::midDb(v);
            if (std::fabs(db) < 0.05) std::snprintf(buf, n, "0.0");
            else std::snprintf(buf, n, "%+.1f", db);
            break;
        }
        case pLowCut:
            std::snprintf(buf, n, "%.0f Hz", scl::lowCutHz(v, scl::tuningHz(scl::tuningIndex(param(pTuning)))));
            break;
        case pGate:
            if (!scl::gateOn(v)) std::snprintf(buf, n, "Off");
            else std::snprintf(buf, n, "%.0f", scl::gateThresholdDb(v));
            break;
        case pBright: std::snprintf(buf, n, "%s", v > 0.5f ? "On" : "Off"); break;
        case pTuning: std::snprintf(buf, n, "%s", scl::tuningName(scl::tuningIndex(v))); break;
        default: std::snprintf(buf, n, "%.2f", v); break;
        }
    }

    scl::Settings settings() const {
        scl::Settings s;
        s.tight = param(pTight);
        s.boost = param(pBoost);
        s.drive = param(pDrive);
        s.gate = param(pGate);
        s.bright = param(pBright) > 0.5f;
        s.tuning = scl::tuningIndex(param(pTuning));
        s.mid = param(pMid);
        s.lowCut = param(pLowCut);
        return s;
    }

    // sessions from before MID and LOW CUT existed: both neutral (bit-identical signal path)
    float legacyValue(int i) const override { return i == pMid ? 0.5f : i == pLowCut ? 0.0f : PluginCore::legacyValue(i); }

    void prepare(double sampleRate, int maxBlock) override {
        fs_ = sampleRate;
        dsp_.prepare(sampleRate, maxBlock);
    }
    void reset() override { dsp_.reset(); }
    int latencySamples() const override { return 0; }
    int tailSamples() const override { return (int)(0.25 * fs_); }   // the low cut and the DC block ring out

    void process(const float* const* in, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        dsp_.process(in[0], in[1], out[0], out[1], n, settings());
    }

    gui::Editor* createEditor() override { return createScalpelEditor(this, &dsp_); }
    void editorSize(int& w, int& h) const override { scalpelEditorSize(w, h); }

    scl::Engine& dsp() { return dsp_; }

private:
    scl::Engine dsp_;
    double fs_ = 48000.0;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Scalpel", PLUGIN_VENDOR, PLUGIN_URL, "1.1.0", 1100,
        ('L' << 24) | ('v' << 16) | ('S' << 8) | 'c',
        {0xB92EAE5E, 0x80B544C7, 0xBC39800A, 0xB10AA8A3},
        "Fx|Distortion",
    };
    return d;
}

PluginCore* createPluginCore() { return new ScalpelCore(); }

// editor + test access
scl::Engine* scalpelEngine(PluginCore* c) { return &static_cast<ScalpelCore*>(c)->dsp(); }
scl::Settings scalpelSettings(const PluginCore* c) { return static_cast<const ScalpelCore*>(c)->settings(); }
