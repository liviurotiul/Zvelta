// Prism - modern digital polysynth: supersaws, wavetables, FM keys and bells, reese / neuro
// basses and FX. Preset-first: 37 curated patches + 10 macro knobs.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "core/plugin_core.h"
#include "prism_engine.h"
#include "prism_editor.h"

namespace {

using namespace prism;

constexpr int kNumPatches = 37;
static_assert(kNumPatches <= kPatchSteps + 1, "Patch grid full");
// Patch is a stepped normalized parameter. Its grid is fixed at 64 slots since v1.1 (kPatchSteps, patch
// i = i / 63), so later appends never move a saved value; v1.0 used i / 23 (see prism_patches.h).

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Morph", "%", 0.5f, 0, "Moves the patch's main timbre: wavetable position, layer blend and focus, pulse width, notches or FM brightness, depending on the patch."},
    {"Bright", "", 0.5f, 0, "Darker to brighter: filter cutoff (or FM brightness on filterless patches). Centre = the patch as designed."},
    {"Spread", "", 0.5f, 0, "Unison detune and stereo width. Low = narrow and focused, high = huge and wide. Mono patches start at 0. The low end always stays mono."},
    {"Motion", "%", 0.3f, 0, "Amount of the patch's movement: LFO sweeps, wobble, vibrato or arp gate length. 0 = static."},
    {"Drive", "dB", 0.0f, 0, "Saturation for grit and density. Level-matched, so it changes the tone, not the volume."},
    {"Attack", "", 0.5f, 0, "Centre = the patch's own attack. Right = slower. Left = snappier: fast patches get an extra bright kick at the start. On Riser and Downlifter: length in bars."},
    {"Length", "", 0.5f, 0, "Shorter or longer decay / release. Centre = the patch's own envelope."},
    {"Pump", "%", 0.0f, 0, "Tempo-locked sidechain-style ducking: first deeper, near the top also longer. On gate patches a 16-step trance gate. 0 = off."},
    {"Space", "%", 0.55f, 0, "Reverb and tempo-synced echo amount. Bass patches keep their low end dry."},
    {"Volume", "dB", 0.708f, 0, "Output level. All patches are matched in loudness at the default (0 dB)."},
    {"Patch", "", 0.0f, kPatchSteps, "The sound engine preset. Choosing a program also sets the knobs; automating Patch alone keeps them."},
    {"Compat", "", 1.0f, 1, "Not a sound setting. Set by itself when a project from Prism 1.0 opens, so that project's Patch automation keeps choosing the same patches; choosing a patch on the screen switches back to the current list. Leave it alone."},
    {"Touch", "%", 0.5f, 0, "How much playing harder makes the sound brighter (and softer playing darker). 0 = only what the patch has built in."},
    {"Rate", "", 0.5f, kNumRates - 1, "Speed of everything locked to the tempo: arpeggio, gate, pump and synced wobbles. Half, dotted, normal, triplet or double."},
    {"Response", "", 1.0f, 1, "FULL: every knob works over its whole travel; aftertouch, expression (CC11) and brightness (CC74) are active. CLASSIC: as in version 1.1."},
};

struct Programs {
    const char* names[kNumPatches];
    float table[kNumPatches * kNumParams];
    Programs() {
        for (int i = 0; i < kNumPatches; ++i) {
            const Patch& p = patch(i);
            names[i] = p.hostName;
            float* t = table + i * kNumParams;
            for (int k = 0; k < kNumParams; ++k) t[k] = patchDefault(i, k, true);
        }
    }
};
const Programs& programs() { static const Programs p; return p; }

void fmtTime(char* buf, size_t n, float sec) {
    if (sec < 0.0095f) std::snprintf(buf, n, "%.1f ms", sec * 1000.0f);
    else if (sec < 0.9995f) std::snprintf(buf, n, "%.0f ms", sec * 1000.0f);
    else std::snprintf(buf, n, "%.1f s", sec);
}

class PrismCore : public PluginCore {
public:
    PrismCore() : PluginCore(kNumParams, kParams, kNumPatches, programs().names, programs().table) {
        setPresetParam(10); // "Patch" selects the program
    }

    const char* programCategory(int p) const override { return patch(p).cat; }

    // double-click restores the current patch's own default, not the first patch's
    float resetValue(int i) const override {
        if (i < 0 || i >= kNumParams || i == kPatch || i == kPatchMap || i == kResponse) return PluginCore::resetValue(i);
        return patchDefault(patchIndex(), i, full());
    }

    // Old-project compatibility. loadState() calls legacyValue() only for parameters the state does not
    // contain, right after restoring the saved ones. A state without kPatchMap was saved by v1.0, whose
    // Patch value is index / 23. setParam() has snapped it to the 64-slot grid (k = round(i * 63 / 23),
    // exact and invertible since 63 > 23), and Compat = 0 reads it back on the v1.0 grid: round(k * 23 / 63)
    // = i. Patch automation recorded in that project (values i / 23 again) keeps mapping the same way.
    float legacyValue(int i) const override {
        if (i == kPatchMap) return 0.0f;
        // v1.2 added these: v1.0 / v1.1 sessions keep the knob ranges, the velocity response and the patch settings
        // they were made with
        if (i == kTouch || i == kResponse) return 0.0f;
        return PluginCore::legacyValue(i);
    }

    bool full() const { return param(kResponse) >= 0.5f; }
    int patchIndex() const { return patchIndexOf(param(kPatch), param(kPatchMap), param(kResponse)); }
    int currentProgram() const override { return patchIndex(); }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        const Patch& p = patch(patchIndex(), full());
        switch (i) {
        case kMorph: case kMotion: case kSpace:
            std::snprintf(buf, n, "%.0f", v * 100.0f);
            break;
        case kPump:
            if (v < 0.01f) std::snprintf(buf, n, "Off");
            else std::snprintf(buf, n, "%.0f", v * 100.0f);
            break;
        case kBright:
            if (p.fmode == F_OFF) std::snprintf(buf, n, "%+.0f %%", (std::exp2((v - 0.5f) * 2.0f) - 1.0f) * 100.0f);
            else {
                const float f = Engine::cutoffAtC4(p, v);
                if (f >= 19000.0f) std::snprintf(buf, n, "Open");
                else if (f >= 1000.0f) std::snprintf(buf, n, "%.1f kHz", f / 1000.0f);
                else std::snprintf(buf, n, "%.0f Hz", f);
            }
            break;
        case kSpread: {
            const Osc* o = p.a.n > 1 ? &p.a : (p.b.n > 1 ? &p.b : nullptr);
            if (o) std::snprintf(buf, n, "%.0f ct", Engine::outerCents(p, *o, v));
            else std::snprintf(buf, n, "%.0f %%", v * 100.0f);
            break;
        }
        case kDrive:
            if (v < 0.005f) std::snprintf(buf, n, "Off");
            else std::snprintf(buf, n, "+%.0f", Engine::driveDbFor(p, v));
            break;
        case kAttack:
            if (p.riseBars) {
                static const int bars[4] = {1, 2, 4, 8};
                std::snprintf(buf, n, "%d bar", bars[std::min(3, (int)(v * 4.0f))]);
            } else if (Engine::snapFor(p, v) > 0.005f) std::snprintf(buf, n, "Snap %.0f", Engine::snapFor(p, v) * 100.0f);
            else fmtTime(buf, n, Engine::attackFor(p, p.amp.a, v, 120.0, false));
            break;
        case kLength: {
            const float base = (p.lenMode & LEN_R) ? p.amp.r : p.amp.d;
            fmtTime(buf, n, std::min(12.0f, std::max(0.003f, base * Engine::lengthFactor(v))));
            break;
        }
        case kVolume:
            if (v < 0.005f) std::snprintf(buf, n, "-inf");
            else std::snprintf(buf, n, "%+.1f", 6.0f + 40.0f * std::log10(v));
            break;
        case kPatch:
            std::snprintf(buf, n, "%s", patch(patchIndexOf(v, param(kPatchMap), param(kResponse))).hostName);
            break;
        case kPatchMap:
            std::snprintf(buf, n, "%s", v >= 0.5f ? "Current" : "V1.0 list");
            break;
        case kRate: {
            static const char* const names[kNumRates] = {"Half", "Dotted", "Normal", "Triplet", "Double"};
            std::snprintf(buf, n, "%s", names[rateIndexOf(v)]);
            break;
        }
        case kResponse:
            std::snprintf(buf, n, "%s", v >= 0.5f ? "Full" : "Classic");
            break;
        default:
            std::snprintf(buf, n, "%.0f", v * 100.0f);
            break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override { eng_.prepare(sampleRate, maxBlock); }
    void reset() override { eng_.reset(); }
    // the longest patch at LENGTH 1 (DRIFT PAD) falls by 80 dB in 14 s
    int tailSamples() const override { return (int)(eng_.sampleRate() * 20.0); }

    void process(const float* const* in, float* const* out, int n) override {
        (void)in;
        ScopedFlushDenormals ftz;
        float p[kNumParams];
        for (int i = 0; i < kNumParams; ++i) p[i] = param(i);
        eng_.process(out[0], out[1], n, midiEvents(), numMidiEvents(), transport(), p);
    }

    gui::Editor* createEditor() override { return createPrismEditor(this, &eng_); }
    void editorSize(int& w, int& h) const override { prismEditorSize(w, h); }

    Engine& engine() { return eng_; }

private:
    Engine eng_;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Prism", PLUGIN_VENDOR, PLUGIN_URL, "1.2.0", 1200,
        ('L' << 24) | ('v' << 16) | ('P' << 8) | 'r',
        {0x1E1F70D7, 0xC7FB48ED, 0x8F2C34A2, 0x4D664AE2},
        "Instrument|Synth",
        true,
    };
    return d;
}

PluginCore* createPluginCore() { return new PrismCore(); }

// test access to the engine
prism::Engine* prismEngine(PluginCore* c) { return &static_cast<PrismCore*>(c)->engine(); }
