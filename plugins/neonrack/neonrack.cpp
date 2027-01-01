// NEON RACK - city-pop / 80s Tokyo-studio clean-guitar rack: comp, glass EQ, chorus, synced echo, plate.
// Zero latency.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "core/plugin_core.h"
#include "neonrack_dsp.h"
#include "neonrack_editor.h"

namespace {

enum { pSquash, pChorus, pSpace, pGlass, pEcho, pLine, pOutput, pStyle, pTime, pMode, pBloom, pRepeats, kNumParams };

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Squash", "%", 0.65f, 0,
     "Studio compression: evens out your strumming and adds sustain, while the pick attack still cuts through. Up for "
     "funk cutting, down for open arpeggios; it behaves the same at any input level."},
    {"Chorus", "%", 0.35f, 0,
     "The 80s chorus. Your dry guitar stays on the left and the chorused copy moves in on the right, like a stereo "
     "two-speaker chorus amp; in mono it turns into a normal chorus."},
    {"Space", "%", 0.20f, 0,
     "How much echo and plate reverb. The style sets their balance; with ECHO off you get only the plate."},
    {"Glass", "%", 0.675f, 0,
     "Right = thinner and glassier: less low end and more sparkle, moving a humbucker toward a single-coil sound. "
     "Left = warmer and rounder."},
    {"Echo", "", 0.0f, 1, "Turns the tempo-synced echo on or off. The plate reverb stays."},
    {"Line", "", 0.0f, 1,
     "Turn on when you play straight from the DI with no amp sim: a gentle amp-like voicing that also tames the harsh "
     "top. Leave it off after a clean amp sim."},
    {"Output", "dB", 0.5f, 0, "Final output level. The styles are already level-matched, so use it only to taste."},
    {"Style", "", 0.0f, 7,
     "The studio voicing: chorus type and speed, compressor feel, echo colour and plate size. Turning it keeps your "
     "knob settings; picking a preset on the screen loads everything."},
    {"Time", "", 4.0f / 7.0f, 7,
     "Echo time in note values, locked to the song tempo (120 BPM when the host sends none). D = dotted, T = triplet. "
     "Longer than 1.5 s it is halved (1/2 below 80 BPM, 1/4 D below 60): the screen shows the real time."},
    {"Mode", "", 0.0f, neon::kNumModes - 1,
     "The kind of chorus. Style: what the STYLE knob brings. Duo: wide and calm, almost no wobble. Trio: three rich "
     "80s voices. Rotor: a turning speaker, slow below half CHORUS and fast above."},
    {"Bloom", "%", 0.0f, 0,
     "Adds a long, thick reverb with a soft octave shimmer that rises out of your notes. Works even with SPACE at 0. "
     "For intros, swells and big clean parts."},
    {"Repeats", "%", 0.0f, 0,
     "More echo: louder, more repeats and a slight tape-like drift, on top of what SPACE gives. Needs ECHO on. With "
     "SPACE at 0 you get echo without reverb."},
};

const int kNumPrograms = 21;
const char* const kProgramNames[kNumPrograms] = {
    "Cutting",    "Night Drive",  "Ballad Clean", "Split Chorus", "Line Cutting", "Fusion Lead",
    "Fusion Chords", "Anime Bridge", "Math Clean", "Sparkle Arps", "Bass Sheen", "Fretless Chorus",
    "Djent Clean", "Post Bloom", "Intro Fog", "Tapping Glass", "Tri Stack", "Quiet Pad", "Organ Spin", "Low Tuned Wide",
    "Glass Cascade"};

// Glass = (g+1)/2, Style = s/7, Time = idx/7. OUTPUT 0 dB everywhere (style trims level-match).
#define S(i) ((float)(i) / 7.0f)
#define M(i) ((float)(i) / (float)(neon::kNumModes - 1))
//                         Squash Chorus Space  Glass  Echo Line  Out   Style  Time  Mode Bloom Repeats
const float kPrograms[kNumPrograms * kNumParams] = {
    /*  0 Cutting        */ 0.65f, 0.35f, 0.20f, 0.675f, 0, 0, 0.5f, S(0), S(4), 0, 0, 0,
    /*  1 Night Drive    */ 0.40f, 0.60f, 0.45f, 0.575f, 1, 0, 0.5f, S(1), S(4), 0, 0, 0,
    /*  2 Ballad Clean   */ 0.30f, 0.50f, 0.50f, 0.500f, 1, 0, 0.5f, S(2), S(5), 0, 0, 0,
    /*  3 Split Chorus   */ 0.20f, 0.85f, 0.15f, 0.550f, 0, 0, 0.5f, S(3), S(5), 0, 0, 0,
    /*  4 Line Cutting   */ 0.70f, 0.30f, 0.15f, 0.600f, 0, 1, 0.5f, S(0), S(4), 0, 0, 0,
    /*  5 Fusion Lead    */ 0.60f, 0.35f, 0.40f, 0.450f, 1, 0, 0.5f, S(4), S(5), 0, 0, 0,
    /*  6 Fusion Chords  */ 0.55f, 0.45f, 0.25f, 0.625f, 1, 0, 0.5f, S(4), S(2), 0, 0, 0,
    /*  7 Anime Bridge   */ 0.35f, 0.70f, 0.55f, 0.550f, 1, 0, 0.5f, S(5), S(6), 0, 0, 0,
    /*  8 Math Clean     */ 0.25f, 0.20f, 0.30f, 0.650f, 1, 0, 0.5f, S(6), S(2), 0, 0, 0,
    /*  9 Sparkle Arps   */ 0.30f, 0.35f, 0.45f, 0.600f, 1, 0, 0.5f, S(6), S(4), 0, 0, 0,
    /* 10 Bass Sheen     */ 0.45f, 0.15f, 0.10f, 0.700f, 0, 0, 0.5f, S(7), S(2), 0, 0, 0,
    /* 11 Fretless Chorus*/ 0.45f, 0.55f, 0.25f, 0.400f, 0, 0, 0.5f, S(7), S(5), 0, 0, 0,
    // since 1.1
    /* 12 Djent Clean    */ 0.45f, 0.35f, 0.35f, 0.650f, 1, 0, 0.50f, S(6), S(4), M(1), 0.00f, 0.14f,
    /* 13 Post Bloom     */ 0.40f, 0.35f, 0.45f, 0.550f, 1, 0, 0.460f, S(2), S(4), M(0), 0.33f, 0.22f,
    /* 14 Intro Fog      */ 0.45f, 0.45f, 0.60f, 0.450f, 0, 0, 0.41f, S(5), S(7), M(1), 0.58f, 0.00f,
    /* 15 Tapping Glass  */ 0.60f, 0.25f, 0.30f, 0.700f, 1, 0, 0.49f, S(6), S(2), M(2), 0.02f, 0.18f,
    /* 16 Tri Stack      */ 0.45f, 0.80f, 0.35f, 0.575f, 1, 0, 0.5f, S(2), S(5), M(2), 0.00f, 0.08f,
    /* 17 Quiet Pad      */ 0.20f, 0.70f, 0.60f, 0.500f, 0, 0, 0.5f, S(2), S(5), M(1), 0.10f, 0.00f,
    /* 18 Organ Spin     */ 0.45f, 0.85f, 0.35f, 0.450f, 0, 0, 0.5f, S(4), S(5), M(3), 0.00f, 0.00f,
    /* 19 Low Tuned Wide */ 0.50f, 0.45f, 0.15f, 0.550f, 0, 0, 0.47f, S(7), S(2), M(1), 0.00f, 0.00f,
    /* 20 Glass Cascade  */ 0.35f, 0.60f, 0.50f, 0.725f, 1, 0, 0.50f, S(6), S(4), M(0), 0.00f, 0.12f,
};
#undef S
#undef M

class NeonRackCore : public PluginCore {
public:
    NeonRackCore() : PluginCore(kNumParams, kParams, kNumPrograms, kProgramNames, kPrograms) {}

    static int styleIndex(float v) { return std::min(neon::kNumStyles - 1, std::max(0, (int)std::lround(v * 7.0f))); }
    static int timeIndex(float v) { return std::min(neon::kNumTimes - 1, std::max(0, (int)std::lround(v * 7.0f))); }
    static int modeIndex(float v) { return std::min(neon::kNumModes - 1, std::max(0, (int)std::lround(v * (neon::kNumModes - 1)))); }
    static double outDb(float v) { return -12.0 + 24.0 * v; }

    const char* programCategory(int p) const override {
        if (p <= 4) return "CITY POP";
        if (p <= 6) return "FUSION";
        if (p == 7) return "ANIME";
        if (p <= 9) return "MODERN";
        if (p <= 11) return "BASS";
        if (p <= 15) return "METAL";
        return "WIDE";
    }
    // sessions from before 1.1 have neither MODE, BLOOM nor REPEATS: all off
    float legacyValue(int i) const override { return i >= pMode ? 0.f : PluginCore::legacyValue(i); }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        switch (i) {
        case pGlass: {
            const int g = (int)std::lround((2.0 * v - 1.0) * 100.0);
            if (g == 0) std::snprintf(buf, n, "0");
            else std::snprintf(buf, n, "%+d", g);
            break;
        }
        case pEcho:
        case pLine: std::snprintf(buf, n, "%s", v > 0.5f ? "On" : "Off"); break;
        case pOutput: std::snprintf(buf, n, "%+.1f", outDb(v)); break;
        case pStyle: std::snprintf(buf, n, "%s", neon::kStyles[styleIndex(v)].name); break;
        case pTime: std::snprintf(buf, n, "%s", neon::kTimeNames[timeIndex(v)]); break;
        case pMode: std::snprintf(buf, n, "%s", neon::kModeNames[modeIndex(v)]); break;
        default: std::snprintf(buf, n, "%.0f", v * 100.0); break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override { rack_.prepare(sampleRate, maxBlock); }
    void reset() override { rack_.reset(); }
    int latencySamples() const override { return 0; }
    int tailSamples() const override { return rack_.tailSamples(); }

    void process(const float* const* in, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        neon::Settings s;
        s.squash = param(pSquash);
        s.chorus = param(pChorus);
        s.space = param(pSpace);
        s.glass = 2.f * param(pGlass) - 1.f;
        s.echo = param(pEcho) > 0.5f;
        s.line = param(pLine) > 0.5f;
        s.outDb = (float)outDb(param(pOutput));
        s.style = styleIndex(param(pStyle));
        s.time = timeIndex(param(pTime));
        s.mode = modeIndex(param(pMode));
        s.bloom = param(pBloom);
        s.repeats = param(pRepeats);
        rack_.process(in[0], in[1], out[0], out[1], n, s, transport());
    }

    gui::Editor* createEditor() override { return createNeonRackEditor(this, &rack_); }
    void editorSize(int& w, int& h) const override { neonRackEditorSize(w, h); }

    neon::Rack& rack() { return rack_; }

private:
    neon::Rack rack_;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Neon Rack", PLUGIN_VENDOR, PLUGIN_URL, "1.1.0", 1100,
        ('L' << 24) | ('v' << 16) | ('N' << 8) | 'r',
        {0x1552D565, 0x8EED4351, 0xB8A295A8, 0x615A44A7},
        "Fx|Modulation",
    };
    return d;
}

PluginCore* createPluginCore() { return new NeonRackCore(); }

// test access to the engine
neon::Rack* neonRackEngine(PluginCore* c) { return &static_cast<NeonRackCore*>(c)->rack(); }
