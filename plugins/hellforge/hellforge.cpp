// Hellforge - aggressive metal synth: simple sources (sine, saw, pulser, FM, sync, ring) torn apart
// by a crusher, two parallel pedal lanes, a feedback resonator, swelling compression, chop gate,
// stutter, tape echo and spring reverb. Preset-first: curated patches + 10 macro knobs (each patch's
// knob defaults = the sound as designed), DOUBLE, PUNCH and a choice of miked cabinets.
#include <cmath>
#include <cstdio>
#include <vector>
#include "core/plugin_core.h"
#include "hellforge_editor.h"
#include "hellforge_engine.h"

namespace {

using namespace hf;

const int kNumParams = kNumKnobs;     // 10 macros + Patch + Double, Punch, Cab

// Order = persistent IDs. Append only.
// Every macro is relative to the patch: the centre position (double-click) is the sound as designed.
// Value text = "<number> <unit>": formatParam returns the number, the unit comes from here (the core
// adds " unit" only to numeric text). ATTACK / RELEASE switch ms / s, so their text carries the unit.
const ParamInfo kParams[kNumParams] = {
    {"Tone", "oct", 0.5f, 0, "Darker or brighter: moves the filter (or formants / FM brightness) and a tilt after the distortion."},
    {"Drive", "dB", 0.5f, 0, "How hard the sound hits the two pedal lanes. Down = almost clean, up = wall of fuzz. The level is roughly matched."},
    {"Grit", "%", 0.5f, 0, "Nastiness: crusher, bit tables, hum, filter snarl, feedback howl and comb ring. Down = cleaner, up = wrecked."},
    {"Motion", "%", 0.5f, 0, "Depth of the tempo-synced movement (pedal moves, vowel steps, LFOs). 0 = static; above centre a wah sweep fades in."},
    {"Sub", "dB", 0.0f, 0, "Clean mono sub under the distortion. Off on most patches; turn up to add one."},
    {"Attack", "", 0.5f, 0, "Fade-in time (to -1 dB). Centre = the patch's own attack. Many riffs already start at the fastest, 0.5 ms: for more bite use Punch."},
    {"Release", "", 0.5f, 0, "Fade-out after you let go (to -60 dB). Centre = the patch's own release."},
    {"Chop", "", 0.0f, 7, "Tempo-synced gate playing the patch's rhythm; on stutter patches it sets the repeat grid. Tails keep ringing."},
    {"Space", "%", 0.35f, 0, "Tape echo + spring / plate reverb. 0 = dry. Dry patches stay DRY up to 35 %, then get a spring and a slapback."},
    {"Volume", "dB", 0.75f, 0, "Output level. 0 dB at three quarters."},
    {"Patch", "", 0.0f, kPatchGrid, "The current sound. Click its name on the screen for the menu, or use the arrows."},
    {"Double", "%", 0.0f, 0, "Plays the part twice, left and right, like a double-tracked guitar: each side has its own tuning drift, noise and distortion. The low end stays in the middle."},
    {"Punch", "%", 0.0f, 0, "Adds a pick click and lifts the first 15 ms of every note, so riffs cut through a mix."},
    {"Cab", "", 0.0f, kNumCabs - 1, "Speaker cabinet after the distortion. Patch = the sound as designed (NO CAB: this patch has none of its own, the same as Off). The others put a miked cabinet there."},
};

struct Programs {
    std::vector<const char*> names;
    std::vector<float> table;
    Programs() {
        const int n = numPatches();
        for (int p = 0; p < n; ++p) {
            const Patch& pt = patch(p);
            names.push_back(pt.name);
            for (int i = 0; i < kNumParams; ++i) {
                table.push_back(i < K_PATCH ? pt.def[i] : i == K_PATCH ? paramForPatch(p) : pt.defX[i - K_DOUBLE]);
            }
        }
    }
};
const Programs& programs() { static const Programs p; return p; }

void fmtTime(float s, char* buf, size_t n) {
    // the unit changes with the value, so it is part of the text (ParamInfo::unit stays empty)
    if (s < 0.01f) std::snprintf(buf, n, "%.1f ms", s * 1000.0f);
    else if (s < 1.0f) std::snprintf(buf, n, "%.0f ms", s * 1000.0f);
    else std::snprintf(buf, n, "%.2f s", s);
}

class HellforgeCore : public PluginCore {
public:
    HellforgeCore()
        : PluginCore(kNumParams, kParams, numPatches(), programs().names.data(), programs().table.data()) {
        setPresetParam(K_PATCH);
    }

    // program p == patch p, whatever the program number says: follows Patch automation
    int currentProgram() const override { return patchForParam(param(K_PATCH)); }
    const Patch& cur() const { return patch(currentProgram()); }

    const char* programCategory(int p) const override { return patch(p).cat; }
    // double-click returns a knob to the current patch's own default
    float resetValue(int i) const override {
        if (i >= 0 && i < K_PATCH) return cur().def[i];
        if (i >= K_DOUBLE && i < kNumParams) return cur().defX[i - K_DOUBLE];
        return PluginCore::resetValue(i);
    }
    // sessions from before 2.1 have no Double / Punch / Cab: off
    float legacyValue(int i) const override { return i >= K_DOUBLE ? 0.0f : PluginCore::legacyValue(i); }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        const Patch& p = cur();
        switch (i) {
        case K_TONE: std::snprintf(buf, n, "%+.1f", (v - 0.5f) * 5.0f); break;
        case K_DRIVE: {
            const float d = std::max(p.blend > 0 || p.velBlend > 0 ? laneDriveDb(p.fuzzDb, v) : 0.0f,
                                     p.blend < 1 ? laneDriveDb(p.tubeDb, v) : 0.0f);
            const float pre = p.preDb > 0 ? std::min(30.0f, std::max(0.0f, p.preDb + (v - 0.5f) * 24.0f)) : 0.0f;
            const float shown = p.chainOn ? std::max(d, pre) : 0.0f;
            if (shown < 0.5f) std::snprintf(buf, n, "CLEAN");
            else std::snprintf(buf, n, "%.0f", shown);
            break;
        }
        case K_GRIT: case K_MOTION:
            if (i == K_MOTION && v <= 0.5f && !hasMotion(p)) { std::snprintf(buf, n, "STATIC"); break; }   // nothing to scale down
            std::snprintf(buf, n, "%.0f", i == K_GRIT ? v * 100.0f : v * 200.0f);
            break;
        case K_SPACE:   // 100 % = the patch's own amount of echo and reverb
            // (a patch without any: dry up to its default, then spring + slapback fade in)
            if (hasOwnFx(p)) std::snprintf(buf, n, "%.0f", std::min(999.0f, spaceScale(p, v) * 100.0f));
            else if (v <= p.def[K_SPACE] + 0.004f) std::snprintf(buf, n, "DRY");
            else std::snprintf(buf, n, "%.0f", (v - p.def[K_SPACE]) / std::max(0.05f, 1.0f - p.def[K_SPACE]) * 100.0f);
            break;
        case K_SUB: {
            bool on = false;
            const float db = subDbFor(p, v, on);
            if (!on) std::snprintf(buf, n, "OFF");
            else std::snprintf(buf, n, "%+.1f", db);
            break;
        }
        case K_ATTACK: fmtTime(attackSec(p, v), buf, n); break;
        case K_RELEASE: fmtTime(releaseSec(p, v), buf, n); break;
        case K_CHOP: {
            static const char* names[8] = {"OFF", "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64"};
            std::snprintf(buf, n, "%s", names[chopIndex(v)]);
            break;
        }
        case K_VOLUME: {
            const float g = volumeGain(v);
            if (g < 1e-4f) std::snprintf(buf, n, "-INF");
            else std::snprintf(buf, n, "%+.1f", 20.0f * std::log10(g));
            break;
        }
        case K_PATCH: std::snprintf(buf, n, "%s", patch(patchForParam(v)).shortName); break;
        case K_CAB: {
            static const char* names[kNumCabs] = {"PATCH", "OFF", "MODERN", "DARK", "OPEN", "BASS", "RADIO"};
            const int cab = cabIndex(v);
            std::snprintf(buf, n, "%s", cab == CAB_PATCH && !p.cab ? "NO CAB" : names[cab]);   // half of the patches have none of their own
            break;
        }
        default: std::snprintf(buf, n, "%.0f", v * 100.0f); break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override { engine_.prepare(sampleRate, maxBlock); reset(); }
    void reset() override {
        float m[kNumParams];
        for (int i = 0; i < kNumParams; ++i) m[i] = param(i);
        engine_.sync(m);
    }
    int tailSamples() const override { return (int)(engine_.sampleRate() * 8.0); }

    void process(const float* const* in, float* const* out, int n) override {
        (void)in;
        ScopedFlushDenormals ftz;
        float m[kNumParams];
        for (int i = 0; i < kNumParams; ++i) m[i] = param(i);
        engine_.process(out[0], out[1], n, midiEvents(), numMidiEvents(), transport(), m);
    }

    gui::Editor* createEditor() override { return createHellforgeEditor(this, &engine_); }
    void editorSize(int& w, int& h) const override { hellforgeEditorSize(w, h); }

    Engine& engine() { return engine_; }

private:
    Engine engine_;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Hellforge", PLUGIN_VENDOR, PLUGIN_URL, "2.1.0", 2100,
        ('L' << 24) | ('v' << 16) | ('H' << 8) | 'f',
        {0xD3ED8983, 0x32A04442, 0xBD18E677, 0x88A6C79A},
        "Instrument|Synth",
        true,
    };
    return d;
}

PluginCore* createPluginCore() { return new HellforgeCore(); }

// test access to the engine
hf::Engine* hellforgeEngine(PluginCore* c) { return &static_cast<HellforgeCore*>(c)->engine(); }
