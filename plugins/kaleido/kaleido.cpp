// Kaleido - polyphonic pitch-shifting modulator with regeneration (MAGIC), zero latency.
// Six sound knobs, MIX/OUTPUT and three buttons.
#include <cmath>
#include <cstdio>
#include "core/plugin_core.h"
#include "kaleido_dsp.h"
#include "kaleido_editor.h"

namespace {

enum { pPitch, pOctave, pWarble, pMagic, pHold, pTracking, pTone, pLofi, pStereo, pMix, pOut, kNumParams };

// Order = persistent IDs. Append only.
const ParamInfo kParams[kNumParams] = {
    {"Pitch", "st", 0.475f, 0,
     "Pitch of the shifted voice, -12 to +12 semitones; the middle is unison (a chorus). Between the notes it is "
     "deliberately atonal. Dragging clicks into semitones, hold Shift for free tuning."},
    {"Octave", "", 0.5f, 0,
     "Blends in a voice one octave below (left) or above (right) the shifted voice. Middle = off, full turn = "
     "the octave voice only."},
    {"Warble", "%", 0.25f, 0,
     "Slow, wobbly pitch drift on the effect. Low = tape chorus, high = seasick vibrato."},
    {"Magic", "%", 0.30f, 0,
     "Feeds the shifted sound back into itself, so every repeat is shifted again: repeats, then rising or falling "
     "cascades, then metallic flanging. Trails climb when Pitch is up and fall when it is down."},
    {"Hold", "", 0.0f, 1,
     "MAGIC HOLD: hold for more Magic. The trails ring on; near unison and with Magic well up they feed themselves until you "
     "let go. With a bigger Pitch they climb or fall away. Shift-click latches it."},
    {"Tracking", "ms", 0.60f, 0,
     "Delay between your note and the shifted voice. High = tight and glitchy, low = slapback echoes and "
     "ambience; also sets the repeat time of Magic. Low notes need longer grains: the screen shows the real delay."},
    {"Tone", "Hz", 0.20f, 0,
     "Treble roll-off on the effect only (your dry signal is never filtered). Dark = vintage and smooth, "
     "bright = flange-like and glassy."},
    {"Lo-Fi", "", 1.0f, 1,
     "ON = cheap, broken vintage-digital character: grainy, band-limited, with aliasing in the feedback. "
     "OFF = clean modern shifting that tracks chords better."},
    {"Stereo", "", 1.0f, 1,
     "MONO = one effect voice in both speakers (best before an amp sim). WIDE = two detuned copies left and "
     "right: a real stereo image that stays mono-safe."},
    {"Mix", "%", 0.50f, 0,
     "0 = dry only. 50 % = dry and effect both at full level (the classic pedal balance). 100 % = effect only."},
    {"Output", "dB", 0.50f, 0,
     "Final output level, -12 to +12 dB."},
};

const int kNumPrograms = 19;
const char* const kProgramNames[kNumPrograms] = {
    // SPECTRUM (originals)
    "Star Fall", "Chorus Wall", "Seasick", "Fifth Lead", "Octave Halo", "Pixie Glitch", "Endless Jet",
    "Doom Wobble", "Ascension", "Whale Song",
    // HAUNTED (dark, broken, cheap-digital textures)
    "Low Tide", "Dread Sink", "Melt", "Glass Stair", "Bloom", "Twin Ghost", "Worn Tape", "Broken Signal",
    "Velvet Ghost"};

// Pitch v = 0.5 + st/24, Octave v = 0.5 + o/2. Hold is 0 in every preset (it is a performance button).
//                           Pitch    Oct    Warb   Magic Hold Track  Tone   LoFi Ster  Mix    Out
const float kPrograms[kNumPrograms * kNumParams] = {
    /*  0 Star Fall     */ 0.4750f, 0.500f, 0.25f, 0.30f, 0, 0.60f, 0.20f, 1, 1, 0.50f, 0.50f,
    /*  1 Chorus Wall   */ 0.5042f, 0.500f, 0.30f, 0.00f, 0, 0.80f, 0.75f, 0, 1, 0.50f, 0.50f,
    /*  2 Seasick       */ 0.5000f, 0.500f, 0.85f, 0.00f, 0, 0.85f, 0.60f, 1, 0, 1.00f, 0.50f,
    /*  3 Fifth Lead    */ 0.7917f, 0.500f, 0.05f, 0.00f, 0, 0.90f, 0.80f, 0, 0, 0.45f, 0.50f,
    /*  4 Octave Halo   */ 1.0000f, 0.600f, 0.15f, 0.55f, 0, 0.35f, 0.55f, 0, 1, 0.40f, 0.50f,
    /*  5 Pixie Glitch  */ 0.7917f, 0.500f, 0.10f, 0.70f, 0, 0.75f, 0.70f, 1, 1, 0.45f, 0.50f,
    /*  6 Endless Jet   */ 0.5125f, 0.500f, 0.10f, 0.95f, 0, 1.00f, 0.90f, 0, 1, 0.50f, 0.50f,
    /*  7 Doom Wobble   */ 0.5000f, 0.125f, 0.55f, 0.20f, 0, 0.55f, 0.25f, 1, 0, 0.50f, 0.50f,
    /*  8 Ascension     */ 0.5833f, 0.500f, 0.20f, 0.85f, 0, 0.10f, 0.50f, 0, 1, 0.60f, 0.48f,
    /*  9 Whale Song    */ 0.4792f, 0.450f, 0.30f, 1.00f, 0, 0.60f, 0.45f, 0, 1, 0.40f, 0.42f,
    /* 10 Low Tide      */ 0.4875f, 0.500f, 0.40f, 0.15f, 0, 0.70f, 0.40f, 1, 1, 0.45f, 0.50f,
    /* 11 Dread Sink    */ 0.3958f, 0.375f, 0.15f, 0.45f, 0, 0.30f, 0.35f, 1, 0, 0.40f, 0.50f,
    /* 12 Melt          */ 0.4375f, 0.500f, 0.20f, 0.75f, 0, 0.20f, 0.40f, 1, 1, 0.45f, 0.48f,
    /* 13 Glass Stair   */ 0.6667f, 0.750f, 0.10f, 0.55f, 0, 0.55f, 0.70f, 0, 1, 0.35f, 0.50f,
    /* 14 Bloom         */ 0.5167f, 0.650f, 0.10f, 0.75f, 0, 0.60f, 0.55f, 1, 0, 0.50f, 0.50f,
    /* 15 Twin Ghost    */ 0.2917f, 0.500f, 0.05f, 0.00f, 0, 0.90f, 0.55f, 1, 0, 0.45f, 0.50f,
    /* 16 Worn Tape     */ 0.5063f, 0.500f, 0.35f, 0.35f, 0, 0.10f, 0.30f, 1, 1, 0.40f, 0.50f,
    /* 17 Broken Signal */ 0.5250f, 0.750f, 0.20f, 0.70f, 0, 0.35f, 0.80f, 1, 0, 0.50f, 0.50f,
    /* 18 Velvet Ghost  */ 0.5000f, 0.700f, 0.25f, 0.10f, 0, 0.80f, 0.65f, 0, 1, 0.45f, 0.50f,
};

class KaleidoCore : public PluginCore {
public:
    KaleidoCore() : PluginCore(kNumParams, kParams, kNumPrograms, kProgramNames, kPrograms) {}

    static double pitchSt(float v) { return 24.0 * v - 12.0; }
    static double octave(float v) { return 2.0 * v - 1.0; }
    static double toneHz(float v) { return v >= 0.97f ? 0.0 : 1200.0 * std::pow(15.0, (double)v); }
    static double outDb(float v) { return -12.0 + 24.0 * v; }

    const char* programCategory(int p) const override { return p < 10 ? "SPECTRUM" : "HAUNTED"; }

    void formatParam(int i, float v, char* buf, size_t n) const override {
        switch (i) {
        case pPitch: {
            const double st = pitchSt(v);
            if (std::fabs(st) < 0.05) std::snprintf(buf, n, "Unison");
            else std::snprintf(buf, n, "%+.1f", st);
            break;
        }
        case pOctave: {
            const double o = octave(v);
            const int pc = (int)std::lround(std::fabs(o) * 100.0);
            if (std::fabs(o) < 0.02) std::snprintf(buf, n, "Off");
            else std::snprintf(buf, n, "%s %d", o < 0 ? "Dn" : "Up", pc);
            break;
        }
        case pHold: std::snprintf(buf, n, "%s", v > 0.5f ? "Hold" : "Off"); break;
        case pLofi: std::snprintf(buf, n, "%s", v > 0.5f ? "On" : "Off"); break;
        case pStereo: std::snprintf(buf, n, "%s", v > 0.5f ? "Wide" : "Mono"); break;
        case pTracking: {
            const double ms = kal::totalLagMs(v);
            if (ms < 20.0) std::snprintf(buf, n, "%.1f", ms);
            else std::snprintf(buf, n, "%.0f", ms);
            break;
        }
        case pTone: {
            const double f = toneHz(v);
            if (f <= 0) std::snprintf(buf, n, "Open");
            else if (f >= 1000) std::snprintf(buf, n, "%.1fk", f / 1000.0);
            else std::snprintf(buf, n, "%.0f", f);
            break;
        }
        case pOut: std::snprintf(buf, n, "%+.1f", outDb(v)); break;
        default: std::snprintf(buf, n, "%.0f", v * 100.0); break;
        }
    }

    void prepare(double sampleRate, int maxBlock) override { dsp_.prepare(sampleRate, maxBlock); }
    void reset() override { dsp_.reset(); }
    int latencySamples() const override { return 0; }
    int tailSamples() const override { return dsp_.tailSamples(); }

    void process(const float* const* in, float* const* out, int n) override {
        ScopedFlushDenormals ftz;
        kal::Settings s;
        s.pitchSt = (float)pitchSt(param(pPitch));
        s.octave = (float)octave(param(pOctave));
        s.warble = param(pWarble);
        s.magic = param(pMagic);
        s.hold = param(pHold) > 0.5f;
        s.tracking = param(pTracking);
        s.toneHz = (float)toneHz(param(pTone));
        s.lofi = param(pLofi) > 0.5f;
        s.wide = param(pStereo) > 0.5f;
        s.mix = param(pMix);
        s.outGain = (float)std::pow(10.0, outDb(param(pOut)) / 20.0);
        dsp_.process(in[0], in[1], out[0], out[1], n, s);
    }

    gui::Editor* createEditor() override { return createKaleidoEditor(this, &dsp_); }
    void editorSize(int& w, int& h) const override { kaleidoEditorSize(w, h); }

    kal::Kaleido& dsp() { return dsp_; }

private:
    kal::Kaleido dsp_;
};

} // namespace

const PluginDescriptor& pluginDescriptor() {
    static const PluginDescriptor d = {
        "Kaleido", PLUGIN_VENDOR, PLUGIN_URL, "1.0.1", 1010,
        ('L' << 24) | ('v' << 16) | ('K' << 8) | 'd',
        {0x72728CF3, 0xF5FA4BC3, 0x914AAC82, 0x41504F2A},
        "Fx|Pitch Shift",
    };
    return d;
}

PluginCore* createPluginCore() { return new KaleidoCore(); }

// test access to the engine
kal::Kaleido* kaleidoEngine(PluginCore* c) { return &static_cast<KaleidoCore*>(c)->dsp(); }
