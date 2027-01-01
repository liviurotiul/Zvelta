// Epoch - cinematic synth: curated patches in 11 categories (pads, choirs, strings, brass, hits,
// risers, drones, textures, pulses, keys, bass/lead) and 10 macro knobs. Engine settings are fixed
// per patch; the knobs tweak the current patch. Version 1.1 adds AIR, WIDTH, DUCK, ECHO TIME and ERA
// (CLASSIC = the sound of 1.0, which every old project loads).
#include <cmath>
#include <cstdio>
#include <memory>
#include "core/plugin_core.h"
#include "epoch_engine.h"
#include "epoch_editor.h"

namespace {

using namespace epoch;

enum { pTone, pMotion, pAttack, pRelease, pDrive, pSub, pShimmer, pEcho, pSpace, pVolume, pPatch,
       pEra, pAir, pWidth, pDuck, pEchoTime, kNumParams };   // since 1.1

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Tone", "", 0.5f, 0, "Darker or brighter than the patch was designed (middle = as designed). Moves the filter, the FM bite or the vowel; on sounds without a filter it tilts treble against bass (dB)."},
    {"Motion", "%", 0.5f, 0, "How much the sound moves: LFO, drift, vibrato and the HEAT tone sweep. 0 = patch LFOs off, middle = as designed, right = restless."},
    {"Attack", "", 0.5f, 0, "Slower or faster fade-in (middle = as designed). On hits and plucks the left half sharpens the strike. On risers it sets the length in bars."},
    {"Release", "", 0.5f, 0, "Longer or shorter fade-out after you let go (middle = as designed). On plucks and hits it is the decay."},
    {"Drive", "dB", 0.0f, 0, "HEAT: saturation above the bass, at about the same level. Single low notes stay clean underneath; chords growl at high settings."},
    {"Sub", "dB", 0.55f, 0, "A clean sine under the sound, in the centre, an octave below on most patches. Off at 0."},
    {"Shimmer", "%", 0.29f, 0, "Pitch-shifted bloom inside the reverb tail: an octave up, on dark patches down. Needs SPACE. On texture patches also grain dust."},
    {"Echo", "%", 0.24f, 0, "Tempo-synced ping-pong echo. Turn up for more level and more repeats; ECHO TIME sets the note value."},
    {"Space", "", 0.5f, 0, "Reverb size and amount together (middle = as designed, 0 = dry)."},
    {"Volume", "dB", 0.75f, 0, "Output level. The patches are level-matched at the default, a limiter keeps peaks under -0.5 dBFS."},
    {"Patch", "", 0.0f, kPatchGrid, "The sound. Choosing a preset also sets the knobs; automating Patch alone keeps your knob settings."},
    {"Era", "", 1.0f, 1, "MODERN: smoother and deeper reverb, wider choirs and noise, clearer echo, level-matched patches. CLASSIC: the sound of version 1.0, as in old projects. Choosing a patch keeps it."},
    {"Air", "%", 0.0f, 0, "Lifts the highs above 5 kHz and adds fresh ones that follow the sound. Opens dark brass, pads and risers; a pure sub stays a sub."},
    {"Width", "%", 0.5f, 0, "Stereo width above the bass: 0 = mono, middle = as designed, right = wider, also on mono patches. The bass stays in the centre."},
    {"Duck", "%", 0.0f, 0, "Echo and reverb step back while you play and bloom in the gaps. Keeps fast parts clear in a big space."},
    {"EchoTime", "", 0.0f, kNumEchoTimes - 1, "Note value of the echo. PATCH = the time the patch was designed with."},
};

struct Programs {
    const char* names[kNumPatches];
    float table[kNumPatches * kNumParams];
    Programs() {
        for (int i = 0; i < kNumPatches; ++i) {
            const Patch& p = patch(i);
            names[i] = p.name;
            float* r = table + i * kNumParams;
            r[pTone] = r[pMotion] = r[pAttack] = r[pRelease] = r[pSpace] = 0.5f;
            r[pDrive] = p.kDrv; r[pSub] = p.kSub; r[pShimmer] = p.kShm; r[pEcho] = p.kEch;
            r[pVolume] = 0.75f;
            r[pPatch] = patchToParam(i);
            r[pEra] = 1.0f; r[pAir] = p.kAir; r[pWidth] = p.kWidth; r[pDuck] = p.kDuck; r[pEchoTime] = 0.0f;
        }
    }
};
const Programs& programs() { static const Programs p; return p; }

void fmtTime(char* buf, size_t n, float s) {
    if (s < 0.9995f) std::snprintf(buf, n, "%.0f ms", s * 1000.0f);
    else if (s < 9.95f) std::snprintf(buf, n, "%.2f s", s);
    else std::snprintf(buf, n, "%.1f s", s);
}
void fmtBars(char* buf, size_t n, float bars) {
    if (bars < 0.18f) std::snprintf(buf, n, "1/8 bar");
    else if (bars < 0.3f) std::snprintf(buf, n, "1/4 bar");
    else if (bars < 0.7f) std::snprintf(buf, n, "1/2 bar");
    else if (bars < 1.5f) std::snprintf(buf, n, "1 bar");
    else std::snprintf(buf, n, "%.0f bars", bars);
}

class EpochCore : public PluginCore {
public:
    EpochCore() : PluginCore(kNumParams, kParams, kNumPatches, programs().names, programs().table) {
        setPresetParam(10); // "Patch" selects the program
    }

    int patchIndex() const { return patchFromParam(param(pPatch)); }
    bool modern() const { return param(pEra) >= 0.5f; }
    int currentProgram() const override { return patchIndex(); }
    // a project of version 1.0 has none of the newer parameters: ERA = CLASSIC, AIR, DUCK and ECHO TIME off
    float legacyValue(int i) const override { return i == pEra ? 0.0f : PluginCore::legacyValue(i); }

    // ERA belongs to the project, not to a patch: browsing in an old session stays in CLASSIC
    bool presetKeeps(int i) const override { return i == pEra; }

    const char* programCategory(int p) const override { return patch(p).cat; }

    // double-click returns a macro knob to the CURRENT patch's default (Patch itself to the first patch)
    float resetValue(int i) const override {
        if (i >= 0 && i < kNumParams && i != pPatch) return programs().table[patchIndex() * kNumParams + i];
        return PluginCore::resetValue(i);
    }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        const Patch& p = patch(patchIndex(), modern());
        switch (i) {
        case pTone: {   // octaves the filter really moves; without a filter the treble against the bass
            if (p.filt == Filt::Off) { std::snprintf(buf, n, "%+.0f dB", (v - 0.5f) * (p.toneBody > 0.0f ? 2.0f * p.toneBody : 16.0f)); break; }
            const float scale = p.filt == Filt::SvfBp ? 0.5f : (p.filt == Filt::Formant ? 0.25f : 1.0f);
            std::snprintf(buf, n, "%+.1f oct", scale * MacroMap::toneSt(v) / 12.0f);
            break;
        }
        case pMotion: std::snprintf(buf, n, "%.0f", 100.0f * (modern() ? MacroMap::motionModern(v) : MacroMap::motion(v))); break;
        case pAttack:
            if (modern() && v < 0.495f && p.aA <= 0.003f && p.strike()) std::snprintf(buf, n, v < 0.25f ? "HARD" : "SNAP");
            else if (p.riser != Riser::None) fmtBars(buf, n, MacroMap::riserBars(v, p.riserBars));
            else fmtTime(buf, n, synth::clampf(p.aA * MacroMap::timeMul(v) + MacroMap::timeAdd(v, 0.25f), 0.001f, 20.0f));
            break;
        case pRelease: {
            const float base = p.aS <= 0.001f ? p.aD : p.aR;
            fmtTime(buf, n, synth::clampf(base * MacroMap::timeMul(v) + MacroMap::timeAdd(v, 0.25f), 0.005f, 30.0f));
            break;
        }
        case pDrive:
            if (MacroMap::heatDb(v) <= 0.0f) std::snprintf(buf, n, "OFF");
            else std::snprintf(buf, n, "%.1f", MacroMap::heatDb(v));
            break;
        case pSub:
            if (!MacroMap::subOn(v)) std::snprintf(buf, n, "OFF");
            else std::snprintf(buf, n, "%.1f", MacroMap::subDb(v));
            break;
        case pShimmer: std::snprintf(buf, n, "%.0f", v * 100.0f); break;
        case pEcho:
            if (!MacroMap::echoOn(v)) std::snprintf(buf, n, "OFF");
            else std::snprintf(buf, n, "%.0f", v * 100.0f);
            break;
        case pSpace: {
            const float wet = MacroMap::spaceWet(v, p.revWet);
            if (wet < 0.005f) std::snprintf(buf, n, "DRY");
            else { const float rt = MacroMap::spaceRt(v, p.revRt); std::snprintf(buf, n, rt < 9.95f ? "%.1f s" : "%.0f s", rt); }
            break;
        }
        case pVolume:
            if (v < 0.005f) std::snprintf(buf, n, "-inf");
            else std::snprintf(buf, n, "%+.1f", synth::gainToDb(MacroMap::volGain(v)));
            break;
        case pPatch: std::snprintf(buf, n, "%s", patch(patchFromParam(v)).name); break;
        case pEra: std::snprintf(buf, n, "%s", v >= 0.5f ? "MODERN" : "CLASSIC"); break;
        case pWidth: std::snprintf(buf, n, "%.0f", v * 200.0f); break;
        case pEchoTime: std::snprintf(buf, n, "%s", echoTime((int)std::lround(v * (kNumEchoTimes - 1))).name); break;
        default: std::snprintf(buf, n, "%.0f", v * 100.0f); break;
        }
    }

    void prepare(double sampleRate, int) override { fs_ = sampleRate; engine_.prepare(sampleRate); }
    void reset() override { engine_.reset(); }
    int tailSamples() const override { return (int)(30.0 * fs_); }

    void process(const float* const*, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        float macros[kNumMacros];
        for (int i = 0; i < kNumKnobs; ++i) macros[i] = param(i);
        macros[M_AIR] = param(pAir); macros[M_WIDTH] = param(pWidth); macros[M_DUCK] = param(pDuck);
        Engine::Setup su;
        su.patch = patchIndex();
        su.modern = modern();
        su.echoTime = (int)std::lround(param(pEchoTime) * (kNumEchoTimes - 1));
        engine_.process(midiEvents(), numMidiEvents(), transport(), macros, su, out[0], out[1], n);
    }

    gui::Editor* createEditor() override { return createEpochEditor(this, &engine_); }
    void editorSize(int& w, int& h) const override { epochEditorSize(w, h); }

    Engine& engine() { return engine_; }

private:
    Engine engine_;
    double fs_ = 48000;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Epoch", PLUGIN_VENDOR, PLUGIN_URL, "1.1.0", 1100,
        ('L' << 24) | ('v' << 16) | ('E' << 8) | 'p',
        {0x887EC015, 0x15ED43A9, 0xB3D3A5D4, 0xC52B4076},
        "Instrument|Synth",
        true,
    };
    return d;
}

PluginCore* createPluginCore() { return new EpochCore(); }

// test access to the engine
epoch::Engine* epochEngine(PluginCore* c) { return &static_cast<EpochCore*>(c)->engine(); }
