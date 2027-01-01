// Bigfoot - classic American ladder-filter analog synth. Preset-first: curated patches, 10 macro knobs that tweak
// the current patch, SUB / EDGE / WALK on top of any patch, hidden stepped Patch param.
#include <cmath>
#include <cstdio>
#include "core/plugin_core.h"
#include "bigfoot_engine.h"
#include "bigfoot_editor.h"

using namespace bigfoot;

namespace {

// Order = persistent IDs. Append only. formatParam returns the number; fixed units live in ParamInfo::unit
// (ms/s and Hz/kHz switch with the value, so those texts carry their own unit).
const ParamInfo kParams[kNumParams] = {
    {"Cutoff", "", 0.5f, 0,
     "Brightness: moves the ladder filter up to 3 octaves around the patch's setting. Down = darker and rounder, up = brighter and buzzier."},
    {"Reso", "%", 0.5f, 0,
     "Filter resonance. Up = squelchier and more vocal (some patches whistle); down = smoother. Very high settings thin the lows: add SUB."},
    {"Env Amt", "oct", 0.5f, 0,
     "How far the filter envelope opens the filter on every note. More = a bigger pluck or 'wow' at the start of each note."},
    {"Drive", "dB", 0.5f, 0,
     "Overdrive into and after the filter. Up = more grit, growl and compression; down = cleaner. The loudness stays about the same."},
    {"Glide", "", 0.0f, 0,
     "Time to slide from note to note, also from one still ringing (OFF at the bottom). On poly patches chords slide to the next chord."},
    {"Attack", "", 0.5f, 0,
     "How fast notes start. Up = a slow swell, several seconds on pads. Down = snappier; fast patches also get a pick-like click."},
    {"Decay", "", 0.5f, 0,
     "Length of the envelope decay and release. Down = short and tight (fast riffs), up = long ringing notes and tails."},
    {"Detune", "%", 0.5f, 0,
     "Oscillator detune and analog drift. 0 = dead-tight, every note starts in phase (tight riffs); up = wider, fatter, more beating."},
    {"Space", "%", 0.5f, 0,
     "Amount of the patch's delay, reverb and chorus. 0 = completely dry; patches without effects get a delay and reverb of their own."},
    {"Volume", "", 0.5f, 0,
     "Output level: +6 dB at the top, 0 dB in the middle, -12 dB at a quarter, silent at the bottom."},
    {"Patch", "", 0.0f, kPatchSteps,
     "The selected patch (automatable). Picking a patch from the list also resets the knobs to its sound."},
    {"Sub", "%", 0.0f, 0,
     "Clean, steady sine under the lowest note (an octave down above C2). Keeps the floor solid when CUTOFF, RESO or DRIVE thin it."},
    {"Edge", "%", 0.0f, 0,
     "Adds distorted mids and highs, the lows stay clean. Turn up when a bass or lead drowns behind guitars or on small speakers."},
    {"Walk", "", 0.0f, kNumWalks - 1,
     "Hold a key and Bigfoot walks: a riff in time with the song. Chords walk along on poly patches; the pedal keeps it going."},
    {"Response", "", 1.0f, 1,
     "FULL: every knob works over its whole travel; expression (CC11) and brightness (CC74) are active. CLASSIC: as in version 1.0."},
};

struct Programs {
    const char* names[kNumPatches];
    float table[kNumPatches * kNumParams];
    Programs() {
        for (int p = 0; p < kNumPatches; ++p) {
            const Patch& P = patch(p);
            names[p] = P.name;
            float* row = table + p * kNumParams;
            for (int i = 0; i < 10; ++i) row[i] = factoryKnob(P, i, true);
            row[pPatch] = patchToParam(p);
            row[pSub] = P.sub;
            row[pEdge] = P.edge;
            row[pWalk] = (float)P.walk / (float)(kNumWalks - 1);
            row[pResponse] = 1.0f;
        }
    }
};
const Programs& programs() { static const Programs p; return p; }

void fmtHz(char* buf, size_t n, float hz) {
    if (hz >= 10000.0f) std::snprintf(buf, n, "%.1f kHz", hz / 1000.0f);
    else if (hz >= 1000.0f) std::snprintf(buf, n, "%.2f kHz", hz / 1000.0f);
    else std::snprintf(buf, n, "%.0f Hz", hz);
}
void fmtMs(char* buf, size_t n, float ms) {
    if (ms >= 10000.0f) std::snprintf(buf, n, "%.1f s", ms / 1000.0f);
    else if (ms >= 1000.0f) std::snprintf(buf, n, "%.2f s", ms / 1000.0f);
    else if (ms >= 10.0f) std::snprintf(buf, n, "%.0f ms", ms);
    else std::snprintf(buf, n, "%.1f ms", ms);
}

class BigfootCore : public PluginCore {
public:
    BigfootCore() : PluginCore(kNumParams, kParams, kNumPatches, programs().names, programs().table) {
        setPresetParam(pPatch); // "Patch" selects the program
    }
    // the Patch steps are finer than the programs (see kPatchSteps)
    int currentProgram() const override { return patchIndexFromParam(param(pPatch)); }
    // sessions saved with version 1.0: no SUB / EDGE / WALK, the old knob curves
    float legacyValue(int i) const override { return i > pPatch ? 0.0f : PluginCore::legacyValue(i); }

    const char* programCategory(int p) const override { return patch(p).cat; }

    // double-click returns a knob to the *current patch's* default (e.g. its own glide time / drive)
    float resetValue(int i) const override {
        if (i < 0 || i >= kNumParams || i == pPatch || i == pResponse) return PluginCore::resetValue(i);
        const int p = currentProgram();
        if (i < pPatch) return factoryKnob(patch(p), i, param(pResponse) >= 0.5f);
        return programs().table[p * kNumParams + i];
    }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        const Patch& P = patch(patchIndexFromParam(param(pPatch)));
        float m[10];
        for (int k = 0; k < 10; ++k) m[k] = param(k);
        if (i < 10) m[i] = v;
        MacroValues mv;
        computeMacros(P, m, param(pResponse) >= 0.5f, mv);
        switch (i) {
        case mCutoff: fmtHz(buf, n, P.fc * std::exp2(mv.cutOct)); break;
        case mReso: std::snprintf(buf, n, "%.0f", mv.k / 4.0f * 100.0f); break;
        case mEnvAmt: std::snprintf(buf, n, "%+.1f", mv.envOct); break;
        case mDrive: {   // total pre + post gain; whole dB from 10 up, so that the unit fits in the value box
            const float db = mv.preDb + mv.postDb;
            std::snprintf(buf, n, db > 9.94f ? "%+.0f" : "%+.1f", db);
            break;
        }
        case mGlide:
            if (mv.glideMs <= 0) std::snprintf(buf, n, "OFF");
            else fmtMs(buf, n, mv.glideMs);
            break;
        case mAttack:
            if (P.riseBeats > 0) std::snprintf(buf, n, "%.0f BEAT", mv.riseBeats);
            else fmtMs(buf, n, std::fmin(10000.0f, std::fmax(0.5f, P.aa * mv.attMul + mv.attAdd)));
            break;
        case mDecay: {
            const float base = P.env != 0 ? P.fd : P.ar;
            fmtMs(buf, n, std::fmin(30000.0f, std::fmax(4.0f, base * mv.decMul)));
            break;
        }
        case mDetune: std::snprintf(buf, n, "%.0f", param(pResponse) >= 0.5f && P.locked() ? v * 100.0f : mv.detMul * 100.0f); break;
        case mSpace: std::snprintf(buf, n, "%.0f", v * 100.0f); break;
        case mVolume:   // unit inline so "-INF" stays a word
            if (v <= 0.0005f) std::snprintf(buf, n, "-INF");
            else std::snprintf(buf, n, "%+.1f dB", 20.0f * std::log10(mv.volGain));
            break;
        case pSub: case pEdge: std::snprintf(buf, n, "%.0f", v * 100.0f); break;
        case pWalk: std::snprintf(buf, n, "%s", walkPattern(walkFromParam(v)).name); break;
        case pResponse: std::snprintf(buf, n, "%s", v >= 0.5f ? "FULL" : "CLASSIC"); break;
        case pPatch: {
            const int p = patchIndexFromParam(v);
            std::snprintf(buf, n, "%s", patch(p).name);
            break;
        }
        default: std::snprintf(buf, n, "%.2f", v); break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override { eng_.prepare(sampleRate, maxBlock); }
    void reset() override { eng_.reset(); }
    // release plus effect tails of the sound as it is set (at least 6 s, at most 30 s)
    int tailSamples() const override {
        const Patch& P = patch(currentProgram());
        float m[10];
        for (int k = 0; k < 10; ++k) m[k] = param(k);
        MacroValues mv;
        computeMacros(P, m, param(pResponse) >= 0.5f, mv);
        const float rev = mv.revSend > 0 ? P.revDecay : (mv.revFallback > 0 ? 2.2f : 0.0f);
        const float rel = std::fmin(30.0f, P.ar * mv.decMul * 1.03f * 0.001f);
        const float sec = std::fmin(30.0f, std::fmax(6.0f, rel + 1.2f * rev + (mv.dlySend + mv.dlyFallback > 0 ? 2.0f : 0.5f)));
        return (int)(eng_.sampleRate() * (double)sec);
    }

    void process(const float* const* in, float* const* out, int n) override {
        (void)in;
        ScopedFlushDenormals ftz;
        float p[kNumParams];
        for (int i = 0; i < kNumParams; ++i) p[i] = param(i);
        eng_.process(out[0], out[1], n, midiEvents(), numMidiEvents(), transport(), p);
    }

    gui::Editor* createEditor() override { return createBigfootEditor(this, &eng_); }
    void editorSize(int& w, int& h) const override { bigfootEditorSize(w, h); }

    Engine& engine() { return eng_; }

private:
    Engine eng_;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Bigfoot", PLUGIN_VENDOR, PLUGIN_URL, "1.1.0", 1100,
        ('L' << 24) | ('v' << 16) | ('B' << 8) | 'f',
        {0x6D65AC4F, 0x35784E13, 0x80D575ED, 0x894028B0},
        "Instrument|Synth",
        true,
    };
    return d;
}

PluginCore* createPluginCore() { return new BigfootCore(); }

// test access to the engine
bigfoot::Engine* bigfootEngine(PluginCore* c) { return &static_cast<BigfootCore*>(c)->engine(); }
