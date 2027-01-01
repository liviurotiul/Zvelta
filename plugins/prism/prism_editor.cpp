// Prism editor: an optical bench. The sound leaves the voices as white light (the live waveform), runs into a
// cut gem and comes out as twelve rays, one per band of the output spectrum. Everything on the bench is a
// reading. Case: dark graphite with a row of small glass facets below the screen.
// Shared layout: toolkit CRT template, sectioned 6-column knob panel, bottom strip.
#include "prism_editor.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "dsp/fft.h"
#include "prism_engine.h"
#include "prism_tables.h"

namespace {

using gui::Canvas;
using gui::KnobSize;
using gui::clamp01;
using gui::mixColour;
namespace L = gui::layout;
using namespace prism;

const int CW = 400, CH = 270;
const uint32_t cCaseTop = 0x252C3D, cCaseBot = 0x171C28, cCaseHi = 0x3C465C, cCaseLo = 0x10141C, cCaseDark = 0x080B10;
const uint32_t cInk = 0xC9D4E8;
const uint32_t cBezel = 0x0C0F16, cBezelHi = 0x2C3446, cBezelLo = 0x05070B;
const uint32_t cScreen = 0x03131A;
const uint32_t cCyan = 0x74F5FF, cCyanMid = 0x2CB8CE, cCyanDim = 0x157080, cCyanFaint = 0x0A3842;
const uint32_t cViolet = 0xB08AFF, cVioletDim = 0x3E2E70;
const uint32_t cWhite = 0xEFFFFF, cHot = 0xFF5A7A;

const gui::Section kSections[] = {{"TIMBRE", 1, 2}, {"ENV", 3, 3}, {"MOVE", 4, 4}, {"FX", 5, 5}, {"MIX", 6, 6}};

// ---------------------------------------------------------------- the spectrum
constexpr int kBands = 12;
constexpr float kLowHz = 40.0f, kHighHz = 16000.0f;
constexpr int kFft = kScopeSize;
constexpr int kWave = 128;             // points of the patch's own wave (two cycles), shown in silence
const uint32_t kRay[kBands] = {0xFF4058, 0xFF7838, 0xFFB840, 0xD8F050, 0x6CF078, 0x40F0C0,
                               0x48DCFF, 0x48A0FF, 0x6078FF, 0x8860FF, 0xB458FF, 0xF058F0};
float bandHz(float b) { return kLowHz * std::pow(kHighHz / kLowHz, b / (float)kBands); }
uint32_t dim(uint32_t c, float k) { return mixColour(0, c, k); }

// ---------------------------------------------------------------- the bench (canvas pixels)
constexpr int kBeamX = L::kDisplay.x0, kGemX = 113, kGemY = 67, kGemR = 18;
constexpr int kFanX = kGemX + 6, kFanW = L::kDisplay.x1 - kFanX + 1, kFanH = L::kDisplay.y1 - L::kDisplay.y0 + 1;
constexpr float kLead = 26.0f;          // the rays meet this far left of the fan
constexpr gui::Rect kGemBox{kGemX - kGemR, L::kDisplay.y0, kGemX + kGemR, L::kDisplay.y1};
constexpr gui::Rect kFanBox{kGemX + kGemR + 1, L::kDisplay.y0, L::kDisplay.x1, L::kDisplay.y1};
constexpr int kLaneX = L::kDisplay.x0, kLaneY = 87, kLaneW = 64;     // 16 steps of 4 px, drawn upwards from kLaneY
constexpr gui::Rect kLaneBox{kLaneX, 82, kLaneX + kLaneW - 1, 88};
constexpr gui::Rect kFacetBox{18, 98, 381, 100};

// ---------------------------------------------------------------- gems: one cut per patch category
struct V3 { float x, y, z; };
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

struct Gem {
    V3 v[64];
    uint8_t f[64][8];       // corner indices
    uint8_t n[64];          // corners of each face
    int nv = 0, nf = 0;
    uint32_t tint = cCyan;
    bool sway = false;      // swings instead of turning (the classic prism keeps its triangle in view)
    float size = 1;
    int vert(float x, float y, float z) { v[nv] = {x, y, z}; return nv++; }
    void face(std::initializer_list<int> c) {
        int k = 0;
        for (int i : c) f[nf][k++] = (uint8_t)i;
        n[nf++] = (uint8_t)k;
    }
    int ring(int count, float r, float y, float turn = 0) {
        const int first = nv;
        for (int i = 0; i < count; ++i) {
            const float a = 6.2831853f * ((float)i + turn) / (float)count;
            vert(r * std::cos(a), y, r * std::sin(a));
        }
        return first;
    }
    void band(int a, int b, int count) { for (int i = 0; i < count; ++i) { const int j = (i + 1) % count; face({a + i, a + j, b + j, b + i}); } }
    void cone(int a, int tip, int count) { for (int i = 0; i < count; ++i) face({a + i, a + (i + 1) % count, tip}); }
};

enum GemId { G_PRISM, G_SHARD, G_BRILLIANT, G_ICO, G_CUBE, G_STAR, G_BALL, kNumGems };
struct GemSet {
    Gem g[kNumGems];
    GemSet() {
        {   // LEAD: the prism
            Gem& m = g[G_PRISM];
            m.tint = 0x6CE8FF; m.sway = true; m.size = 1.08f;
            for (int s = 0; s < 2; ++s) { const float z = s ? 0.5f : -0.5f; m.vert(0, -0.95f, z); m.vert(0.95f, 0.72f, z); m.vert(-0.95f, 0.72f, z); }
            m.face({0, 1, 2}); m.face({3, 4, 5});
            m.face({0, 1, 4, 3}); m.face({1, 2, 5, 4}); m.face({2, 0, 3, 5});
        }
        {   // PLUCK: a rock crystal with two points
            Gem& m = g[G_SHARD];
            m.tint = 0x9CFFE0; m.size = 1.05f;
            const int a = m.ring(6, 0.56f, -0.42f), b = m.ring(6, 0.56f, 0.42f);
            const int t = m.vert(0, -1.0f, 0), u = m.vert(0, 1.0f, 0);
            m.band(a, b, 6); m.cone(a, t, 6); m.cone(b, u, 6);
        }
        {   // KEYS: a brilliant
            Gem& m = g[G_BRILLIANT];
            m.tint = 0xD8ECFF; m.size = 1.0f;
            const int a = m.ring(8, 0.62f, -0.62f), b = m.ring(8, 1.0f, -0.22f), t = m.vert(0, 0.9f, 0);
            m.face({a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7});
            m.band(a, b, 8); m.cone(b, t, 8);
        }
        {   // PAD: an icosahedron, close to a sphere
            Gem& m = g[G_ICO];
            m.tint = 0x78A0FF; m.size = 0.98f;
            const int t = m.vert(0, -1, 0), a = m.ring(5, 0.894f, -0.447f), b = m.ring(5, 0.894f, 0.447f, 0.5f), u = m.vert(0, 1, 0);
            m.cone(a, t, 5); m.cone(b, u, 5);
            for (int i = 0; i < 5; ++i) { const int j = (i + 1) % 5; m.face({a + i, a + j, b + i}); m.face({b + i, b + j, a + j}); }
        }
        {   // BASS: a heavy block
            Gem& m = g[G_CUBE];
            m.tint = 0x9868FF; m.size = 1.05f;
            const int a = m.ring(4, 0.92f, -0.62f), b = m.ring(4, 0.92f, 0.62f);
            m.face({a, a + 1, a + 2, a + 3}); m.face({b, b + 1, b + 2, b + 3}); m.band(a, b, 4);
        }
        {   // FX: a star with eight points
            Gem& m = g[G_STAR];
            m.tint = 0xFF8A58; m.size = 1.12f;
            const int c[6] = {m.vert(0.56f, 0, 0), m.vert(-0.56f, 0, 0), m.vert(0, 0.56f, 0), m.vert(0, -0.56f, 0), m.vert(0, 0, 0.56f), m.vert(0, 0, -0.56f)};
            for (int i = 0; i < 8; ++i) {
                const float s = 0.58f;
                const int p = m.vert(i & 1 ? -s : s, i & 2 ? -s : s, i & 4 ? -s : s);
                const int x = c[i & 1 ? 1 : 0], y = c[i & 2 ? 3 : 2], z = c[i & 4 ? 5 : 4];
                m.face({x, y, p}); m.face({y, z, p}); m.face({z, x, p});
            }
        }
        {   // CITY POP: the mirror ball
            Gem& m = g[G_BALL];
            m.tint = 0xFF90D0; m.size = 0.95f;
            int prev = -1;
            const int t = m.vert(0, -1, 0);
            for (int k = 1; k <= 5; ++k) {
                const float a = 3.1415927f * (float)k / 6.0f;
                const int r = m.ring(10, std::sin(a), -std::cos(a));
                if (k == 1) m.cone(r, t, 10); else m.band(prev, r, 10);
                prev = r;
            }
            const int u = m.vert(0, 1, 0);
            m.cone(prev, u, 10);
        }
    }
};
const Gem& gem(int i) { static const GemSet s; return s.g[i]; }
int gemOf(const char* cat) {
    static const char* const names[kNumGems] = {"LEAD", "PLUCK", "KEYS", "PAD", "BASS", "FX", "CITY POP"};
    for (int i = 0; i < kNumGems; ++i) if (!std::strcmp(cat, names[i])) return i;
    return G_PRISM;
}

// ---------------------------------------------------------------- what the macros do on a patch
struct Word { const char* shortName; const char* longName; };
Word morphWord(const Patch& p) {
    switch (p.morph) {
    case MO_BLEND:  return {"LAYERS", "blends the second layer in"};
    case MO_WTPOS:  return {"WAVE", "moves through the wavetable"};
    case MO_FMIDX:  return {"FM", "sets how bright the FM tone is"};
    case MO_PWM:    return {"PULSE", "changes the pulse width"};
    case MO_NOTCH:  return {"NOTCHES", "deepens the moving notches"};
    case MO_ALEVEL: return {"GRIT", "turns up the layer above the sub"};
    case MO_NOISE:  return {"NOISE", "goes from tone to noise"};
    }
    return {"TIMBRE", "changes the timbre"};
}
const char* destWord(Dest d) {
    switch (d) {
    case D_PITCH: return "PITCH";
    case D_VIB: return "VIBRATO";
    case D_CUTOFF: return "FILTER";
    case D_WTPOS: return "WAVE";
    case D_FMIDX: return "FM";
    case D_PWM: return "PULSE";
    case D_AMP: return "TREMOLO";
    case D_PAN: return "PANNING";
    case D_ALEVEL: return "GRIT";
    case D_RES: return "RESONANCE";
    case D_NOTCH: return "NOTCHES";
    case D_LFORATE: return "LFO SPEED";
    case D_LFODEPTH: return "MOVEMENT";
    case D_ENVAMT: return "SWEEP";
    case D_ARPOCT: return "OCTAVES";
    case D_LFODIV: return "FASTER";
    case D_PEDEPTH: return "DIVE";
    case D_NONE: break;
    }
    return nullptr;
}
const char* wheelWord(const Patch& p) {
    const char* w = destWord(p.mw.dest[0]);
    return w ? w : p.mwArpOct ? "OCTAVES" : "-";
}
const char* moveWord(const Patch& p) {
    if (p.arpGateMotion) return "NOTE LENGTH";
    const char* w = p.l1.amt[0] != 0 ? destWord(p.l1.dest[0]) : nullptr;
    return w ? w : "-";
}
// "1/8", "1/16 T", "1/4 D" for a length in quarter notes
void noteText(float beats, char* b, size_t n) {
    static const struct { float beats; const char* t; } k[] = {
        {8, "2 BARS"}, {6, "1/1 D"}, {4, "1 BAR"}, {3, "1/2 D"}, {8.f / 3, "1/1 T"}, {2, "1/2"}, {1.5f, "1/4 D"}, {4.f / 3, "1/2 T"}, {1, "1/4"},
        {0.75f, "1/8 D"}, {2.f / 3, "1/4 T"}, {0.5f, "1/8"}, {0.375f, "1/16 D"}, {1.f / 3, "1/8 T"}, {0.25f, "1/16"},
        {1.f / 6, "1/16 T"}, {0.125f, "1/32"}};
    for (const auto& e : k) if (std::fabs(beats - e.beats) < e.beats * 0.02f) { std::snprintf(b, n, "%s", e.t); return; }
    std::snprintf(b, n, "%.2f BEATS", beats);
}

class PrismEditor : public gui::Editor {
public:
    PrismEditor(PluginCore* core, const Engine* eng) : Editor(core, CW, CH, 2), eng_(eng) {
        addPair(1, kMorph, kSpread);
        addPair(2, kBright, kTouch);
        addPair(3, kAttack, kLength);
        addPair(4, kMotion, kRate);
        addPair(5, kDrive, kPump);
        addSmall(kSpace, kVolume);
        crt_ = L::kScreen;

        // ring colour shades from cyan (left) to violet (MIX column), a little more violet per row
        for (size_t i = 0; i < knobs_.size() && i < kKnobs; ++i) {
            const Knob& k = knobs_[i];
            const float t = (float)(k.cx - L::colX(1)) / (float)(L::colX(6) - L::colX(1)) * 0.8f +
                            (float)(k.cy - L::kSmallTop) / (float)(L::kRowBottom - L::kSmallTop) * 0.2f;
            gui::KnobStyle& s = style_[i];
            s.ink = cInk;
            s.inkHi = 0x0B0E14;
            s.ringOn = mixColour(0x4FE6FF, 0xA678FF, t);
            s.ringGlow = mixColour(0x1C5C70, 0x4A2F80, t);
            s.ringOff = 0x2E3546;
            s.shadow = 0x0E1219;
            s.lcdBg = cScreen;
            s.lcdText = cCyanMid;
            s.lcdActive = cCyan;
            s.lcdLo = cCaseDark;
            s.lcdHi = cCaseHi;
            s.pointer = 0xEAF6FF;
            s.activeLabelBg = s.ringOn;
            s.activeLabel = 0x0C1018;
        }

        crt_s_.screen = cScreen;
        crt_s_.bright = cCyan;
        crt_s_.mid = cCyanMid;
        crt_s_.dim = cCyanDim;
        crt_s_.faint = cCyanFaint;
        crt_s_.bezel = cBezel;
        crt_s_.bezelHi = cBezelHi;
        crt_s_.bezelLo = cBezelLo;

        panel_.ink = cInk;
        panel_.inkHi = 0x0B0E14;                              // engraving: dark line under the light ink
        panel_.bracket = mixColour(cInk, mixColour(cCaseTop, cCaseBot, 0.4f), 0.55f);
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = cCaseDark;
        panel_.accent = cViolet;

        fft_.init(kFft);
        window_.resize(kFft);
        for (int i = 0; i < kFft; ++i) window_[(size_t)i] = 0.5f - 0.5f * std::cos(6.2831853f * (float)i / (float)kFft);
        spec_.resize(kFft);
        ring_.resize(kScopeSize);
        fan_.assign((size_t)(kFanW * kFanH), 0);
        for (int i = 0; i <= kBands; ++i) edge_[i] = bandHz((float)i);
        gem(0);
    }

protected:
    void paint(Canvas& c) override {
        background(c, [](Canvas& b) { paintCase(b); });
        const Patch& p = shownPatch();
        if (frame_ != lastFrame_) { step(p); lastFrame_ = frame_; }

        // ---- CRT: header, patch selector, bench, readout
        gui::drawCrtScreen(c, crt_s_);
        const gui::Rect& b = L::kBezel;
        for (int k = 0; k < 4; ++k) c.put(k & 1 ? b.x1 : b.x0, k & 2 ? b.y1 : b.y0, caseColour(k & 2 ? b.y1 : b.y0));
        drawName(c);
        drawPresets(c, crt_s_, p.cat);
        drawFan(c);
        drawWave(c);
        drawGem(c, p);
        drawLane(c, p);
        drawStatus(c, p);
        drawFacets(c);

        // ---- knob panel
        char label[48], value[48];
        for (size_t i = 0; i < knobs_.size() && i < kKnobs; ++i) {
            const Knob& k = knobs_[i];
            std::snprintf(label, sizeof label, "%s", core_->info(k.param).name);
            for (char* q = label; *q; ++q) *q = (char)std::toupper((unsigned char)*q);
            core_->displayText(k.param, value, sizeof value);
            gui::KnobStyle s = knobStyle(i, style_[i]);
            if (k.param == kRate && !usesRate(p)) {      // nothing on this patch follows RATE right now
                s.ringOn = mixColour(s.ringOff, s.ringOn, 0.3f);
                s.ringGlow = s.ringOff;
                s.lcdText = mixColour(cScreen, s.lcdText, 0.55f);
            }
            const float v = knobValue(i);
            gui::drawKnob(c, k.cx, k.cy, k.size, v, label, value, knobActive((int)i), s);
            drawCap(c, k, v, s);
        }

        // ---- bottom strip
        const gui::StripLed leds[] = {{"NOTE", cCyan, voices_ > 0}, {"LIMIT", cHot, limitHold_ > 0}, {"POWER", cViolet, true}};
        gui::drawBottomStrip(c, "PRISM", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            for (int k = 0; k < 28; ++k) cv.fill(x + k, y + 1, 1, 7, mixColour(kRay[k * 11 / 27], cCaseTop, 0.25f));
        }, leds, 3, panel_);
    }

private:
    static constexpr size_t kKnobs = 12;
    const Engine* eng_;
    gui::KnobStyle style_[kKnobs];
    gui::CrtStyle crt_s_;
    gui::PanelStyle panel_;

    // ---- state of the bench, advanced once per frame
    unsigned lastFrame_ = ~0u;
    dsp::FFT fft_;
    std::vector<float> window_, ring_;
    std::vector<dsp::Cf> spec_;
    std::vector<uint32_t> fan_;                  // light on the right half, fades like the reverb
    float edge_[kBands + 1] = {};
    float level_[kBands] = {}, peak_[kBands] = {}, db_[kBands] = {};
    int hold_[kBands] = {};
    float beam_[kGemX - kBeamX] = {};            // the wave, -1..1
    bool live_ = false;
    float loud_ = 0, pump_ = 1, flash_ = 0, glow_ = 0;
    int voices_ = 0, limitHold_ = 0;
    int voice_[kMaxVoices] = {};
    struct Pulse { float x = 1e6f, size = 0; } pulse_[4];
    int nextPulse_ = 0;
    gui::Particles dust_{40};
    gui::Rng rng_{0x50524953u};
    int gem_ = -1, grow_ = 99;
    float turn_ = 0.6f, spin_ = 0, spinV_ = 0;
    int party_ = 0;                              // frames of full spectrum left (spin the gem hard)
    mutable char tip_[kKnobs + 1][400] = {};
    mutable char info_[64] = {};

    bool full() const { return core_->param(kResponse) >= 0.5f; }
    int patchIndex() const { return core_->currentProgram(); }    // follows the Patch parameter, which can be automated on its own
    const Patch& shownPatch() const { return patch(patchIndex(), full()); }
    static uint32_t caseColour(int y) { return mixColour(cCaseTop, cCaseBot, (float)y / CH); }

    // ---------------------------------------------------------------- presets
    // '*' when a knob differs from the shown patch's stored values (a v1.1 session: from the values v1.1 stored)
    bool presetModified() const override {
        const int pidx = patchIndex();
        for (int i = 0; i < kNumParams; ++i) {
            if (i == kPatch || i == kPatchMap || i == kResponse) continue;   // format markers, not sound settings
            if (std::fabs(core_->param(i) - patchDefault(pidx, i, full())) > 0.002f) return true;
        }
        return false;
    }
    // RESET in a session from v1.1 goes back to that patch as v1.1 had it; choosing it in the list loads today's
    void resetToPreset() override {
        if (full()) { loadPreset(currentPreset()); return; }
        const int pidx = patchIndex();
        for (int i = 0; i < kNumParams; ++i) {
            const float v = patchDefault(pidx, i, false);
            if (i == kPatch || i == kPatchMap || i == kResponse || core_->param(i) == v) continue;
            core_->guiBegin(i);
            core_->guiSet(i, v);
            core_->guiEnd(i);
        }
    }
    const char* presetInfo(int i) const override {
        const Patch& p = patch(i);
        const char* mode = p.arp != A_OFF ? "ARP" : p.vmode == V_POLY ? "POLY" : p.vmode == V_LEGATO ? "LEGATO" : "MONO";
        std::snprintf(info_, sizeof info_, "%s   MORPH: %s   WHEEL: %s", mode, morphWord(p).shortName, wheelWord(p));
        return info_;
    }
    bool randomizable(int param) const override { return param != kPump && param != kRate && Editor::randomizable(param); }

    // ---------------------------------------------------------------- what runs on the tempo
    enum LaneKind { LANE_NONE, LANE_ARP, LANE_GATE, LANE_PUMP, LANE_LFO };
    LaneKind lane(const Patch& p) const {
        if (p.arp != A_OFF) return LANE_ARP;
        if (core_->param(kPump) > 0.005f) return p.pump == P_GATE ? LANE_GATE : LANE_PUMP;
        if (p.l1.beats > 0 && core_->param(kMotion) > 0.005f) return LANE_LFO;
        return LANE_NONE;
    }
    bool usesRate(const Patch& p) const { return lane(p) != LANE_NONE; }
    float laneBeats(const Patch& p, LaneKind k) const {       // length of one step (or one dip / wave)
        const float r = rateFactor(rateIndexOf(core_->param(kRate)));
        return (k == LANE_ARP ? p.arpBeats : k == LANE_GATE ? 0.25f : k == LANE_PUMP ? (p.pump == P_DUCK8 ? 0.5f : 1.0f) : p.l1.beats) / r;
    }

    // ---------------------------------------------------------------- one frame of everything that moves
    void step(const Patch& p) {
        const auto rl = std::memory_order_relaxed;
        const bool anim = animated();
        pump_ = clamp01(eng_->uiPump.load(rl));
        if (eng_->uiLimit.load(rl) > 0.3f) limitHold_ = 12; else if (limitHold_ > 0) --limitHold_;
        const float pk = eng_->outPeak.load(rl);
        loud_ = clamp01((20.0f * std::log10(std::max(pk, 1e-6f)) + 48.0f) / 48.0f);

        // ---- voices: a note that starts (or jumps up again) sends a pulse down the beam
        voices_ = 0;
        float hit = 0;
        for (int i = 0; i < kMaxVoices; ++i) {
            const int v = eng_->uiVoice[i].load(rl);
            if (v) {
                ++voices_;
                if ((v >> 8) != (voice_[i] >> 8) || (v & 255) > (voice_[i] & 255) + 60) hit = std::max(hit, 0.35f + 0.65f * (float)(v & 255) / 255.0f);
            }
            voice_[i] = v;
        }
        for (Pulse& u : pulse_) u.x += 24.0f;
        if (hit > 0) {
            pulse_[nextPulse_] = {(float)kBeamX, hit};
            nextPulse_ = (nextPulse_ + 1) & 3;
            flash_ = std::max(flash_, hit);
            if (anim) spinV_ = std::min(0.9f, spinV_ + 0.05f * hit);
        }

        analyse(p);

        // ---- the gem
        const int g = gemOf(p.cat);
        if (g != gem_) { grow_ = gem_ < 0 || !anim ? 99 : 0; gem_ = g; }
        else if (grow_ < 99) ++grow_;
        if (anim) {
            turn_ += 0.012f + 0.05f * core_->param(kMotion);
            if (turn_ > 6.2831853f) turn_ -= 6.2831853f;
            spin_ += spinV_;
            spinV_ *= 0.94f;
            if (spinV_ < 0.02f) spin_ = gui::approach(spin_, 6.2831853f * std::round(spin_ / 6.2831853f), 0.06f);
        }
        if (party_ > 0) --party_;
        flash_ *= 0.78f;
        glow_ = gui::approach(glow_, live_ ? loud_ : 0.0f, 0.35f);

        // ---- dust in the light: thrown off the ray tips, more of it with SPACE
        if (anim) {
            dust_.step(-0.004f, 0.985f);
            const float space = core_->param(kSpace);
            if (live_ && rng_.uni() < 0.15f + 0.75f * space) {
                const int k = (int)(rng_.uni() * (float)kBands) % kBands;
                if (level_[k] > 0.2f) {
                    const float x = std::min((float)kFanW - 4.0f, level_[k] * (float)kFanW);
                    dust_.spawn({(float)kFanX + x, rayY(k, x), rng_.range(0.1f, 0.6f), rng_.bi() * 0.12f, 14.0f + 40.0f * space, 0});
                }
            } else if (!live_ && frame_ % 40 == 0) {
                dust_.spawn({(float)kFanX + rng_.range(10, 100), (float)kGemY + rng_.bi() * 14.0f, 0.12f, rng_.bi() * 0.05f, 90, 0});
            }
        } else dust_.clear();

        paintFan();
    }

    float spreadPx() const { return 11.0f + 17.0f * core_->param(kSpread); }   // half height of the fan at the far end
    float rayY(int k, float x) const { return (float)kGemY + spreadPx() * (1.0f - 2.0f * ((float)k + 0.5f) / (float)kBands) * (x + kLead) / (kFanW - 1 + kLead); }

    // the last 2048 output samples: stable picture of the wave and level of the twelve bands
    void analyse(const Patch& p) {
        const int pos = eng_->scopePos.load(std::memory_order_acquire);
        float pk = 0;
        for (int i = 0; i < kScopeSize; ++i) {
            const float v = eng_->scope[(pos + i) & (kScopeSize - 1)].load(std::memory_order_relaxed);
            ring_[(size_t)i] = v;
            if (i >= kScopeSize / 2) pk = std::max(pk, std::fabs(v));
        }
        live_ = pk > 2e-4f;
        const int W = kGemX - kBeamX;
        float now[kBands];
        if (live_) {
            const double fs = eng_->sampleRate();
            // two cycles of the lowest note that sounds
            int low = 999;
            for (int v : voice_) if (v) low = std::min(low, (v >> 8) - 1);
            const double period = low < 999 ? fs / (440.0 * std::exp2((low - 69) / 12.0)) : fs * 0.004;
            const int span = (int)std::max(24.0, std::min((double)kScopeSize * 0.45, period * 2.0));
            const int search = (int)std::max(8.0, std::min((double)(kScopeSize - span - 4), period * 1.05));
            // trigger: the rising zero crossing followed by the largest swing
            int trig = kScopeSize - span - 2;
            float best = -1;
            const int look = std::max(3, span / 12);
            for (int i = kScopeSize - span - 2; i > kScopeSize - span - 2 - search && i > 0; --i) {
                if (!(ring_[(size_t)i] <= 0.0f && ring_[(size_t)i + 1] > 0.0f)) continue;
                float m = 0;
                for (int k = 1; k <= look; ++k) m += std::max(0.0f, ring_[(size_t)(i + k)]);
                if (m > best * 1.05f) { best = m; trig = i; }
            }
            const float height = 0.25f + 0.75f * clamp01((20.0f * std::log10(pk) + 50.0f) / 44.0f);
            for (int x = 0; x < W; ++x) beam_[x] = ring_[(size_t)std::min(kScopeSize - 1, trig + x * span / W)] / pk * height;

            for (int i = 0; i < kFft; ++i) spec_[(size_t)i] = {ring_[(size_t)i] * window_[(size_t)i], 0.0f};
            fft_.forward(spec_.data());
            const float hz = (float)fs / (float)kFft, norm = 4.0f / (float)kFft;   // a full-scale sine reads 0 dB
            for (int b = 0; b < kBands; ++b) {
                const int i0 = std::max(1, (int)std::lround(edge_[b] / hz)), i1 = std::min(kFft / 2, std::max(i0 + 1, (int)std::lround(edge_[b + 1] / hz)));
                float e = 0;
                for (int i = i0; i < i1; ++i) e += spec_[(size_t)i].r * spec_[(size_t)i].r + spec_[(size_t)i].i * spec_[(size_t)i].i;
                db_[b] = 10.0f * std::log10(e * norm * norm * (2.0f / 3.0f) + 1e-12f);
                now[b] = clamp01((db_[b] + 2.2f * (float)(b - 3) + 58.0f) / 50.0f);   // +3 dB per octave, as ears do
                now[b] *= 0.35f + 0.65f * now[b];
            }
        } else {
            // silence: the patch's own wave, and its first twelve harmonics as faint short rays
            float ys[kWave];
            wavePreview(p, ys, kWave);
            for (int x = 0; x < W; ++x) beam_[x] = ys[x * kWave / W] * 0.8f;
            const float fc = p.fmode == F_OFF ? 20000.0f : Engine::cutoffAtC4(p, core_->param(kBright));
            for (int b = 0; b < kBands; ++b) {
                float re = 0, im = 0;
                for (int i = 0; i < kWave; ++i) {
                    const float a = 6.2831853f * 2.0f * (float)((b + 1) * i) / (float)kWave;
                    re += ys[i] * std::cos(a); im += ys[i] * std::sin(a);
                }
                const float q = 261.6f * (float)(b + 1) / fc;
                const float m = std::sqrt(re * re + im * im) * 2.0f / (float)kWave / std::sqrt(1.0f + q * q * q * q);
                db_[b] = -120.0f;
                now[b] = 0.55f * clamp01((20.0f * std::log10(m + 1e-5f) + 40.0f) / 40.0f);
            }
        }
        if (party_ > 0) for (int b = 0; b < kBands; ++b) now[b] = std::max(now[b], 0.8f + 0.2f * std::sin((float)frame_ * 0.3f - (float)b * 0.6f));
        for (int b = 0; b < kBands; ++b) {
            level_[b] = now[b] > level_[b] ? now[b] : level_[b] + (now[b] - level_[b]) * 0.3f;
            if (level_[b] >= peak_[b]) { peak_[b] = level_[b]; hold_[b] = 18; }
            else if (hold_[b] > 0) --hold_[b];
            else peak_[b] = std::max(level_[b], peak_[b] - 0.025f);
        }
    }

    // ---------------------------------------------------------------- light after the gem
    void paintFan() {
        const float keep = live_ ? 0.45f + 0.45f * core_->param(kSpace) : 0.6f;
        for (uint32_t& q : fan_) q = dim(q, keep);
        static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        const float bright = live_ || party_ > 0 ? 1.0f : 0.5f, jag = core_->param(kDrive) * 1.8f;
        const float half = spreadPx();
        uint32_t ink[kBands];
        for (int b = 0; b < kBands; ++b) ink[b] = dim(kRay[b], bright * (0.35f + 0.65f * level_[b]));
        for (int x = 0; x < kFanW; ++x) {
            const float h = half * ((float)x + kLead) / (kFanW - 1 + kLead), at = (float)x / (float)kFanW;
            const float gap = 0.6f * clamp01((h * 2.0f / (float)kBands - 1.4f) * 0.8f);   // dark gaps where the rays are wide enough
            // DRIVE makes the rays ragged
            float off = 0;
            if (jag > 0.05f) { const int q = (x * 7 + (int)(live_ ? frame_ * 5 : 0)) % 12; off = jag * ((float)(q < 6 ? q : 12 - q) / 3.0f - 1.0f) * at; }
            const int y0 = std::max(0, (int)std::ceil((float)(kGemY - L::kDisplay.y0) - h - jag)), y1 = std::min(kFanH - 1, (int)std::floor((float)(kGemY - L::kDisplay.y0) + h + jag));
            for (int y = y0; y <= y1; ++y) {
                const float u = ((float)(y + L::kDisplay.y0 - kGemY) + off) / h;
                if (u <= -1.0f || u >= 1.0f) continue;
                const float f = (1.0f - u) * 0.5f * (float)kBands;
                const int b = std::min(kBands - 1, (int)f);
                const float cover = (level_[b] - at) * 7.0f + 1.0f;       // solid, then a dithered tip
                if (cover * 16.0f <= (float)bayer[y & 3][x & 3] + 0.5f) continue;
                uint32_t col = ink[b];
                if (gap > 0.0f && f - (float)b < 0.34f) col = dim(col, 1.0f - gap);
                uint32_t& q = fan_[(size_t)(y * kFanW + x)];
                q = std::max(q & 0xFF0000u, col & 0xFF0000u) | std::max(q & 0xFF00u, col & 0xFF00u) | std::max(q & 0xFFu, col & 0xFFu);
            }
        }
    }

    void drawFan(Canvas& c) {
        for (int y = 0; y < kFanH; ++y)
            for (int x = 0; x < kFanW; ++x) {
                const uint32_t q = fan_[(size_t)(y * kFanW + x)];
                if (q & 0xF0F0F0u) c.add(kFanX + x, L::kDisplay.y0 + y, q);
            }
        if (live_)
            for (int b = 0; b < kBands; ++b) {
                if (peak_[b] < 0.05f || peak_[b] < level_[b] + 0.02f) continue;
                const float x = std::min((float)kFanW - 1.0f, peak_[b] * (float)kFanW + 3.0f);
                c.put(kFanX + (int)x, (int)std::lround(rayY(b, x)), mixColour(kRay[b], cWhite, 0.5f));
            }
        dust_.each([&](const gui::Particle& q) {
            const int x = (int)q.x, y = (int)std::lround(q.y);
            if (!L::kDisplay.contains(x, y)) return;
            const float u = (q.y - (float)kGemY) / std::max(1.0f, spreadPx());
            const int b = std::max(0, std::min(kBands - 1, (int)((1.0f - u) * 0.5f * (float)kBands)));
            c.blend(x, y, mixColour(kRay[b], cWhite, 0.45f), (live_ ? 0.9f : 0.5f) * std::min(1.0f, q.life / 14.0f));
        });
    }

    // ---------------------------------------------------------------- light before the gem: the wave, focused to a point
    void drawWave(Canvas& c) {
        const int W = kGemX - 10 - kBeamX;
        int prev = -999;
        for (int x = 0; x < W; ++x) {
            const float t = clamp01(((float)x / (float)W - 0.5f) * 2.0f);
            const float env = 1.0f - gui::easeInOut(t);
            const int y = kGemY - 1 - (int)std::lround(beam_[x] * env * 14.0f);
            float glint = 0;
            for (const Pulse& u : pulse_) glint = std::max(glint, u.size * clamp01(1.0f - std::fabs((float)(kBeamX + x) - u.x) / (6.0f + 12.0f * u.size)));
            const uint32_t ink = live_ ? mixColour(mixColour(cCyanDim, 0xB8F8FF, 0.35f + 0.65f * pump_), 0xFFFFFF, glint) : cCyanMid;
            const uint32_t under = live_ ? mixColour(cCyanFaint, cCyanDim, glint) : cCyanFaint;
            const int a = prev == -999 ? y : std::min(prev, y), b = prev == -999 ? y : std::max(prev, y);
            c.vline(kBeamX + x, a, b, ink);
            c.put(kBeamX + x, b + 1, under);
            if (glint > 0.4f) c.put(kBeamX + x, a - 1, mixColour(cCyanFaint, cCyanMid, glint));
            prev = y;
        }
    }

    // ---------------------------------------------------------------- the gem
    void drawGem(Canvas& c, const Patch& p) {
        (void)p;
        const Gem& m = gem(std::max(0, gem_));
        const float grow = grow_ >= 10 ? 1.0f : std::max(0.05f, gui::easeOutBack((float)grow_ / 10.0f));
        const float R = (float)(kGemR - 1) * m.size * grow * (0.88f + 0.12f * pump_) * (1.0f + 0.05f * flash_);
        const float yaw = (m.sway ? 0.42f * std::sin(turn_) : turn_) + spin_, pitch = m.sway ? 0.22f : 0.42f;
        const float roll = (core_->param(kMorph) - 0.5f) * 1.3f;        // MORPH tilts it
        const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch), cr = std::cos(roll), sr = std::sin(roll);
        V3 q[64];
        for (int i = 0; i < m.nv; ++i) {
            const V3 a = m.v[i];
            const V3 b{a.x * cy + a.z * sy, a.y, a.z * cy - a.x * sy};
            const V3 d{b.x, b.y * cp - b.z * sp, b.z * cp + b.y * sp};
            q[i] = {(d.x * cr - d.y * sr) * R, (d.x * sr + d.y * cr) * R, d.z * R};
        }
        struct Face { int f; float z; V3 n; } face[64];
        int nf = 0;
        for (int i = 0; i < m.nf; ++i) {
            const uint8_t* k = m.f[i];
            V3 mid{0, 0, 0};
            for (int j = 0; j < m.n[i]; ++j) { mid.x += q[k[j]].x; mid.y += q[k[j]].y; mid.z += q[k[j]].z; }
            const float inv = 1.0f / (float)m.n[i];
            mid = {mid.x * inv, mid.y * inv, mid.z * inv};
            const V3 a = q[k[0]], b = q[k[1]], d = q[k[2]];
            V3 n = cross({b.x - a.x, b.y - a.y, b.z - a.z}, {d.x - a.x, d.y - a.y, d.z - a.z});
            const float l = std::sqrt(dot(n, n));
            if (l < 1e-4f) continue;
            const float s = (dot(n, mid) < 0 ? -1.0f : 1.0f) / l;
            n = {n.x * s, n.y * s, n.z * s};
            face[nf++] = {i, mid.z, n};
        }
        // viewer on the -z side: far faces first
        std::sort(face, face + nf, [](const Face& a, const Face& b) { return a.z > b.z; });
        const float cx = (float)kGemX, cyy = (float)kGemY;
        const float light = live_ || party_ > 0 ? 0.3f + 0.7f * glow_ : 0.16f;
        for (int i = 0; i < nf; ++i) {
            const Face& f = face[i];
            const uint8_t* k = m.f[f.f];
            const int n = m.n[f.f];
            const bool front = f.n.z < 0;
            if (!front) {
                if (gem_ == G_BALL || gem_ == G_STAR) continue;
                for (int j = 0; j < n; ++j) edge(c, q[k[j]], q[k[(j + 1) % n]], mixColour(cScreen, m.tint, 0.3f), 0.8f);   // seen through the glass
                continue;
            }
            const V3 L0{-0.48f, -0.62f, -0.62f};
            const float d = std::max(0.0f, dot(f.n, L0)), spec = std::pow(d, 10.0f);
            uint32_t col = mixColour(mixColour(cScreen, m.tint, 0.1f), m.tint, 0.1f + 0.5f * d);
            col = mixColour(col, kRay[(f.f * 5 + 6) % kBands], 0.5f * light * (0.35f + 0.65f * d));
            col = mixColour(col, 0xFFFFFF, std::min(0.85f, 0.45f * spec + 0.5f * flash_ * d));
            fillFace(c, q, k, n, col, gem_ == G_BALL || gem_ == G_STAR ? 1.0f : 0.72f);
            if (gem_ == G_BALL) { for (int j = 0; j < n; ++j) edge(c, q[k[j]], q[k[(j + 1) % n]], 0x1A0C1C, 0.7f); }
            else for (int j = 0; j < n; ++j) edge(c, q[k[j]], q[k[(j + 1) % n]], mixColour(m.tint, 0xFFFFFF, 0.35f + 0.4f * flash_), 0.9f);
        }
        // the beam inside the glass, and the point where the rays leave
        if (light > 0.2f && gem_ != G_BALL)
            for (int x = -9; x <= 8; ++x) c.blend((int)cx + x, (int)cyy - 1, 0xFFFFFF, light * 0.75f * (1.0f - 0.07f * (float)std::abs(x)));
        // a glint crosses it now and then
        const unsigned g = frame_ % 170;
        if (animated() && g < 9) {
            const int x = (int)cx - 5 + (int)g, y = (int)cyy - 11 + (int)g / 2, a = g < 5 ? (int)g : 8 - (int)g;
            c.put(x, y, 0xFFFFFF);
            for (int k = 1; k <= a; ++k) { const float t = 0.8f - 0.16f * (float)k; c.blend(x - k, y, 0xFFFFFF, t); c.blend(x + k, y, 0xFFFFFF, t); c.blend(x, y - k, 0xFFFFFF, t); c.blend(x, y + k, 0xFFFFFF, t); }
        }
    }
    static void edge(Canvas& c, V3 a, V3 b, uint32_t col, float alpha) {
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::max(std::fabs(dx), std::fabs(dy));
        const int n = std::max(1, (int)std::lround(len));
        for (int i = 0; i <= n; ++i) {
            const float t = (float)i / (float)n;
            const int x = kGemX + (int)std::lround(a.x + dx * t), y = kGemY + (int)std::lround(a.y + dy * t);
            if (L::kDisplay.contains(x, y)) c.blend(x, y, col, alpha);
        }
    }
    static void fillFace(Canvas& c, const V3* q, const uint8_t* k, int n, uint32_t col, float alpha) {
        float y0 = 1e9f, y1 = -1e9f;
        for (int j = 0; j < n; ++j) { y0 = std::min(y0, q[k[j]].y); y1 = std::max(y1, q[k[j]].y); }
        for (int y = (int)std::ceil(y0); y <= (int)std::floor(y1); ++y) {
            float a = 1e9f, b = -1e9f;
            for (int j = 0; j < n; ++j) {
                const V3 &u = q[k[j]], &v = q[k[(j + 1) % n]];
                const float lo = std::min(u.y, v.y), hi = std::max(u.y, v.y);
                if ((float)y < lo || (float)y > hi || hi - lo < 1e-5f) continue;
                const float x = u.x + (v.x - u.x) * ((float)y - u.y) / (v.y - u.y);
                a = std::min(a, x); b = std::max(b, x);
            }
            if (kGemY + y < L::kDisplay.y0 || kGemY + y > L::kDisplay.y1) continue;
            for (int x = (int)std::ceil(a - 0.5f); x <= (int)std::floor(b + 0.5f); ++x) c.blend(kGemX + x, kGemY + y, col, alpha);
        }
    }

    // ---------------------------------------------------------------- the clock under the beam
    static float lfoShape(LfoShape s, float t, int cycle) {     // as the engine runs it: -1..1 over t = 0..1
        switch (s) {
        case L_TRI: return t < 0.25f ? 4.0f * t : t < 0.75f ? 2.0f - 4.0f * t : 4.0f * t - 4.0f;
        case L_SAWUP: return 2.0f * t - 1.0f;
        case L_SAWDN: return 1.0f - 2.0f * t;
        case L_SQUARE: return t < 0.5f ? 1.0f : -1.0f;
        case L_SH: { static const float step[4] = {0.2f, -0.9f, 1.0f, -0.3f}; return step[cycle & 3]; }
        default: return std::sin(6.2831853f * t);
        }
    }
    void drawLane(Canvas& c, const Patch& p) {
        const LaneKind k = lane(p);
        if (k == LANE_NONE) return;
        const float beat = eng_->uiBeat.load(std::memory_order_relaxed), len = laneBeats(p, k);
        const bool run = voices_ > 0;
        const uint32_t off = cCyanFaint, on = cCyanDim;
        if (k == LANE_ARP || k == LANE_GATE) {
            const int at = (int)((long long)std::floor(beat / len + 1e-4f) % 16);
            for (int i = 0; i < 16; ++i) {
                const bool open = k == LANE_ARP || ((p.gatePattern >> (15 - i)) & 1);
                const bool now = run && i == at;
                const int h = open ? 3 : 1;
                c.fill(kLaneX + i * 4, kLaneY - h + 1, 3, h, now ? cWhite : open ? (i % 4 == 0 ? cCyanMid : on) : off);
            }
        } else {
            // four dips of the pump, or four waves of the LFO. An LFO that starts again with every note runs by the note,
            // everything else by the song position.
            const bool lfo = k == LANE_LFO;
            const float depth = lfo ? core_->param(kMotion) : core_->param(kPump);
            const float ph = lfo && !p.l1.ppqLock ? eng_->uiLfo.load(std::memory_order_relaxed) : beat / len;
            const int at = (int)((ph / 4.0f - std::floor(ph / 4.0f)) * (float)kLaneW);
            for (int x = 0; x < kLaneW; ++x) {
                const float t = (float)(x % 16) / 16.0f;
                const float v = lfo ? 0.5f + (0.25f + 0.25f * depth) * lfoShape(p.l1.shape, t, x / 16)
                                    : 1.0f - (0.35f + 0.65f * depth) * (1.0f - gui::easeInOut(clamp01(t / 0.7f)));
                const int h = 1 + (int)std::lround(v * 3.0f);
                c.vline(kLaneX + x, kLaneY - h + 1, kLaneY, run && x == at ? cWhite : on);
            }
        }
    }

    // ---------------------------------------------------------------- name, readout, facets, caps
    // the name is split like light at the edge of a lens; louder = further apart
    void drawName(Canvas& c) {
        const int d = glow_ > 0.72f ? 2 : 1;
        c.text(28 - d, 18, "PRISM", mixColour(cScreen, 0xFF3C64, 0.75f), 2);
        c.text(28 + d, 18, "PRISM", mixColour(cScreen, 0x7048FF, 0.9f), 2);
        const int gx = gui::drawCrtHeader(c, "PRISM", full() ? "DIGITAL SYNTH" : "V1.1 SOUND", nullptr, crt_s_);
        if (party_ > 0)
            for (int i = 0; i < 5; ++i) { const char s[2] = {"PRISM"[i], 0}; c.text(28 + 12 * i, 18, s, kRay[((unsigned)(i * 2) + frame_ / 3) % kBands], 2); }
        if (gx < 0) return;
        const int x = gx + 3, y = 18;
        for (int i = 0; i <= 13; ++i) { c.put(x + 7 - i / 2, y + i, cCyanMid); c.put(x + 7 + i / 2, y + i, cCyanMid); }
        c.hline(x + 1, x + 13, y + 13, cCyanMid);
        c.line(x - 1, y + 9, x + 5, y + 7, mixColour(cCyanDim, cWhite, 0.4f + 0.6f * std::max(glow_, flash_)));
        for (int k = 0; k < 5; ++k) {   // from low (bottom) to high (top)
            const float v = std::max({level_[k * 2], level_[k * 2 + 1], k == 4 ? level_[11] : 0.0f});
            c.line(x + 10, y + 7, x + 23, y + 13 - k * 3, dim(kRay[1 + k * 2 + (k > 1)], 0.45f + 0.55f * v));
        }
    }

    void drawStatus(Canvas& c, const Patch& p) {
        const float pk = eng_->outPeak.load(std::memory_order_relaxed);
        const float db = 20.0f * std::log10(std::max(pk, 1e-6f));
        char l1[24], l2[32], l3[32];
        const bool poly = p.vmode == V_POLY;
        std::snprintf(l1, sizeof l1, "%s", p.arp != A_OFF ? "ARP" : poly ? "POLY" : p.vmode == V_LEGATO ? "LEGATO" : "MONO");
        int mx, my;
        const int ray = mouseAt(mx, my) && kFanBox.contains(mx, my) ? rayAt(mx, my) : -1;
        if (ray >= 0) {          // point at a ray to read it
            const float hz = edge_[ray] * 1.28f;
            if (hz >= 1000.0f) std::snprintf(l2, sizeof l2, "RAY %.1f KHZ", hz * 0.001f);
            else std::snprintf(l2, sizeof l2, "RAY %.0f HZ", hz);
            if (db_[ray] > -90.0f) std::snprintf(l3, sizeof l3, "%.0f DB", db_[ray]);
            else std::snprintf(l3, sizeof l3, "SILENT");
        } else {
            std::snprintf(l2, sizeof l2, "MORPH %s", morphWord(p).shortName);
            std::snprintf(l3, sizeof l3, "WHEEL %s", wheelWord(p));
        }
        const char* idle[3] = {l1, l2, l3};
        gui::CrtStyle rs = crt_s_;
        if (readoutParam() >= 0) rs.mid = cViolet;
        drawReadout(c, idle, 3, "OUT", (db + 48.0f) / 48.0f, rs);
        if (readoutParam() >= 0) return;
        const int right = L::kReadout.x1;
        if (ray >= 0) c.fill(right - 5, 60, 6, 6, kRay[ray]);
        if (poly) {              // one small prism per voice, coloured by the note's pitch class
            const int n = std::min(p.poly, (int)kMaxVoices);
            for (int i = 0; i < n; ++i) {
                const int x = right - 5 * n + i * 5 + 1, v = i < kMaxVoices ? voice_[i] : 0;
                const uint32_t col = v ? dim(kRay[((v >> 8) - 1) % 12], 0.35f + 0.65f * (float)(v & 255) / 255.0f) : cCyanFaint;
                c.put(x + 2, 50, col); c.hline(x + 1, x + 3, 51, col); c.hline(x + 1, x + 3, 52, col); c.hline(x, x + 4, 53, col); c.hline(x, x + 4, 54, col);
            }
        } else {
            for (int v : voice_) if (v) {
                static const char* const nn[12] = {"C", "C\x01", "D", "D\x01", "E", "F", "F\x01", "G", "G\x01", "A", "A\x01", "B"};
                const int note = (v >> 8) - 1;
                char t[8];
                std::snprintf(t, sizeof t, "%s%d", nn[note % 12], note / 12 - 1);
                c.textR(right, 49, t, mixColour(kRay[note % 12], cWhite, 0.3f));
                break;
            }
        }
        if (limitHold_ > 0) c.fill(L::kReadout.x0 + 22 + 6 * 12, 80, 5, 5, cHot);   // the limiter works
    }
    int rayAt(int mx, int my) const {
        const float h = spreadPx() * ((float)(mx - kFanX) + kLead) / (kFanW - 1 + kLead), u = (float)(my - kGemY) / h;
        return u <= -1.0f || u >= 1.0f ? -1 : std::min(kBands - 1, (int)((1.0f - u) * 0.5f * (float)kBands));
    }

    // a row of cut glass below the screen: the same spectrum, low notes left
    void drawFacets(Canvas& c) {
        for (int y = 0; y < 3; ++y)
            for (int x = kFacetBox.x0; x <= kFacetBox.x1; ++x) {
                const int i = x - kFacetBox.x0, cell = i / 6, k = i % 6;
                // triangles up and down in turn: 1, 3, 5 px / 5, 3, 1 px
                const bool up = k >= 2 - y && k <= 2 + y;
                const float f = ((float)(cell * 2 + (up ? 0 : 1)) + 0.5f) / 122.0f * (float)kBands - 0.5f;
                const int b = std::max(0, std::min(kBands - 2, (int)std::floor(f)));
                const float t = clamp01(f - (float)b);
                const float v = (level_[b] * (1.0f - t) + level_[b + 1] * t) * (live_ || party_ > 0 ? 1.0f : 0.35f);
                const uint32_t hue = mixColour(kRay[b], kRay[b + 1], t);
                c.put(x, kFacetBox.y0 + y, mixColour(mixColour(up ? 0x141A26 : 0x0A0D14, hue, up ? 0.16f : 0.08f), hue, std::min(1.0f, v * (up ? 1.35f : 0.6f))));
            }
    }

    // knob caps cut in six facets that turn with the value; MORPH and BRIGHT are coloured glass
    void drawCap(Canvas& c, const Knob& k, float v, const gui::KnobStyle& s) {
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        const bool glass = k.param == kMorph || k.param == kBright;
        const float R = (float)g.cap - 0.5f, a0 = (225.0f - clamp01(v) * 270.0f) * 0.017453293f;
        float nx[6], ny[6], lit[6];
        for (int i = 0; i < 6; ++i) {
            const float a = a0 + ((float)i + 0.5f) * 1.0471976f;
            nx[i] = std::cos(a); ny[i] = -std::sin(a);
            lit[i] = 0.5f + 0.5f * (-nx[i] * 0.6f - ny[i] * 0.8f);
        }
        const uint32_t dark = glass ? mixColour(0x101828, s.ringOn, 0.22f) : 0x232A3A, hi = glass ? mixColour(s.ringOn, 0xFFFFFF, 0.25f) : 0x78859E;
        for (int y = -g.cap; y <= g.cap; ++y)
            for (int x = -g.cap; x <= g.cap; ++x) {
                int best = 0;
                float m = -1e9f;
                for (int i = 0; i < 6; ++i) { const float d = (float)x * nx[i] + (float)y * ny[i]; if (d > m) { m = d; best = i; } }
                if (m > R * 0.9f) continue;
                float t = lit[best] * (glass ? 0.85f : 0.62f);
                if (m < R * 0.48f) t = glass ? 0.34f : 0.3f;              // the flat table in the middle
                else if (m > R * 0.9f - 1.0f) t = std::min(1.0f, t + 0.22f);
                c.put(k.cx + x, k.cy + y, mixColour(dark, hi, t));
            }
        gui::drawKnobPointer(c, k.cx, k.cy, g.ptr0, g.ptr1, v, 2.0f, s.pointer);
    }

    // everything that never changes
    static void paintCase(Canvas& c) {
        for (int y = 0; y < CH; ++y) c.fill(0, y, CW, 1, caseColour(y));
        // a spectrum falls across the metal
        for (int y = L::kSepTop + 2; y < L::kSepBottom; ++y)
            for (int x = 2; x < CW - 2; ++x) {
                const float u = ((float)x + (float)(y - 100) * 0.9f - 60.0f) / 400.0f;
                if (u <= 0.0f || u >= 1.0f) continue;
                const int b = std::min(kBands - 1, (int)(u * (float)kBands));
                const float a = 0.055f * std::sin(u * 3.1415927f);
                c.blend(x, y, kRay[b], a);
            }
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, mixColour(cCaseHi, cCaseTop, 0.5f), cCaseLo);
        gui::PanelStyle ps;
        ps.ink = cInk; ps.inkHi = 0x0B0E14;
        ps.bracket = mixColour(cInk, mixColour(cCaseTop, cCaseBot, 0.4f), 0.55f);
        ps.grooveLo = cCaseDark; ps.grooveHi = cCaseHi; ps.shadow = cCaseDark; ps.accent = cViolet;
        gui::drawSeparator(c, L::kSepTop, ps);
        gui::drawSections(c, kSections, 5, ps);
    }

    // two cycles of the patch's raw oscillators (layers + sub), normalised
    void wavePreview(const Patch& p, float* ys, int W) {
        const float morph = core_->param(kMorph);
        synth::Fm4 fm;
        bool fmUsed = p.a.type == O_FM || p.b.type == O_FM;
        if (fmUsed) {
            fm.setSampleRate(48000.0f);
            fm.setAlgorithm(p.fm.alg);
            for (int i = 0; i < 4; ++i) fm.setRatio(i, p.fm.op[i].ratio);
            fm.setFeedback(p.fm.fbRad / 6.2831853f);
        }
        float lev[4];
        for (int i = 0; i < 4; ++i) {
            lev[i] = synth::Fm4::isCarrier(p.fm.alg, i) ? p.fm.op[i].level : p.fm.op[i].level / 6.2831853f;
            if (!synth::Fm4::isCarrier(p.fm.alg, i) && (p.fm.morphMask & (1 << i))) lev[i] *= std::exp2((morph - 0.5f) * 3.0f);
        }
        auto layer = [&](const Osc& o, float ph, float fmv) -> float {
            ph -= std::floor(ph);
            switch (o.type) {
            case O_SAW: return 2.0f * ph - 1.0f;
            case O_PULSE: {
                const float w = std::max(0.05f, std::min(0.95f, o.pw + (p.morph == MO_PWM ? (morph - 0.5f) * 0.8f : 0.0f)));
                return ph < w ? 1.0f : -1.0f;
            }
            case O_WT: {
                const synth::WavetableBank& b = wavetable(o.table);
                float pos = o.pos + (p.morph == MO_WTPOS ? (morph - 0.5f) * p.morphRange : 0.0f);
                pos = std::max(0.0f, std::min(1.0f, pos)) * (b.numFrames() - 1);
                int f0 = std::min(b.numFrames() - 2, (int)pos);
                const float ff = pos - f0;
                const int i = (int)(ph * synth::WavetableBank::kSize);
                const float a = b.table(f0, 2)[i], c2 = b.table(f0 + 1, 2)[i];
                return a + (c2 - a) * ff;
            }
            case O_FM: return fmv;
            default: return 0.0f;
            }
        };
        float buf[2 * kWave];
        const int N = 2 * W;   // run 4 cycles worth of FM, keep the last two (W <= kWave)
        float pk = 1e-6f;
        for (int x = 0; x < N; ++x) {
            const float t = 2.0f * (float)x / (float)W;   // cycles of the base pitch
            float fmv = 0;
            if (fmUsed) fmv = fm.process(2.0f / (float)W, lev) * 1.6f;
            float y = 0;
            if (p.a.type != O_OFF) y += layer(p.a, t * std::exp2(p.a.semi / 12.0f), fmv) * p.a.level * (p.morph == MO_ALEVEL ? 2.0f * morph : 1.0f);
            if (p.b.type != O_OFF) y += layer(p.b, t * std::exp2(p.b.semi / 12.0f), fmv) * p.b.level * (p.morph == MO_BLEND ? 2.0f * morph : 1.0f);
            if (p.subLevel > 0) y += p.subLevel * std::sin(6.2831853f * t * std::exp2(p.subSemi / 12.0f));
            buf[x] = y;
            if (x >= W) pk = std::max(pk, std::fabs(y));
        }
        for (int x = 0; x < W; ++x) ys[x] = buf[W + x] * 0.9f / pk;
    }

    // ---------------------------------------------------------------- mouse and help
    bool clickableAt(int x, int y) override { return kGemBox.contains(x, y); }
    bool onClick(int x, int y, bool doubleClick) override {
        (void)doubleClick;
        if (!kGemBox.contains(x, y)) return false;
        spinV_ = std::min(1.4f, spinV_ + 0.45f);
        flash_ = 1.0f;
        if (spinV_ > 1.2f) { party_ = 300; spinV_ = 0.9f; }
        return true;
    }
    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        const Patch& p = shownPatch();
        const int k = hitKnob(x, y);
        if (k >= 0 && k < (int)kKnobs) {
            const int param = knobs_[(size_t)k].param;
            char extra[200] = "", nt[16];
            switch (param) {
            case kMorph: std::snprintf(extra, sizeof extra, " On %s it %s.", p.name, morphWord(p).longName); break;
            case kMotion:
                if (std::strcmp(moveWord(p), "-")) std::snprintf(extra, sizeof extra, " On %s: %s.", p.name, moveWord(p));
                break;
            case kRate: {
                const LaneKind l = lane(p);
                static const char* const what[5] = {"", "the arpeggio", "the gate", "the pump", "the wobble"};
                if (l == LANE_NONE) std::snprintf(extra, sizeof extra, " Nothing on %s follows it right now; turn up PUMP and it will.", p.name);
                else { noteText(laneBeats(p, l), nt, sizeof nt); std::snprintf(extra, sizeof extra, " Now: %s at %s.", what[l], nt); }
                break;
            }
            case kPump: std::snprintf(extra, sizeof extra, p.pump == P_GATE ? " On %s it is the gate." : "", p.name); break;
            default: break;
            }
            title = core_->info(param).name;
            std::snprintf(tip_[k], sizeof tip_[k], "%s%s", core_->info(param).help, extra);
            text = tip_[k];
            return true;
        }
        if (gui::hitPresetSelector(x, y) == 2) {
            title = "Patches";
            text = full() ? "Click to open the patch list, grouped by category. Choosing a patch also sets the knobs. A * after the number means a knob was changed since."
                          : "This project was made with Prism 1.1 and keeps that sound. Choosing a patch in the list, even the same one, loads the version of today.";
            return true;
        }
        static const struct { gui::Rect r; const char* title; const char* text; } areas[] = {
            {{28, 34, 163, 41}, "Version", nullptr},
            {kLaneBox, "Clock", nullptr},
            {{kBeamX, L::kDisplay.y0, kGemX - kGemR - 1, 81}, "Light in", "The live waveform, two cycles of the lowest note. PUMP dims it. In silence: the patch's own wave at this MORPH."},
            {kGemBox, "The gem", "Every patch category has its own cut. MORPH tilts it, MOTION turns it, notes make it flash. Give it a push."},
            {kFanBox, "Light out", "The spectrum of the output: low notes red at the bottom, highs violet at the top. Longer ray = louder. SPREAD opens the fan, DRIVE roughens it. Point at a ray to read it."},
            {{270, 48, 371, 56}, "Voices", "How the patch plays, and one small prism per voice. Each note of the scale has its own colour. Patches with one voice show the note."},
            {{270, 57, 371, 77}, "On this patch", "What the MORPH knob and the modulation wheel do here. Touch a knob to see its value instead."},
            {{270, 78, 371, 87}, "Output", "Output level, -48 to 0 dB. The last cell turns red while the limiter works."},
            {{286, 254, 334, 267}, "Limit", "Lights while the output limiter holds the peaks back. Turn VOLUME down or play fewer notes if it stays on."},
        };
        for (const auto& a : areas) {
            if (!a.r.contains(x, y)) continue;
            title = a.title;
            text = a.text;
            if (!std::strcmp(a.title, "Version")) {
                if (full()) return false;
                text = "This project was made with Prism 1.1 and keeps that sound: 26 patches, its knob ranges and its response to velocity. Choose a patch in the list to move on.";
            } else if (!std::strcmp(a.title, "Clock")) {
                const LaneKind l = lane(p);
                if (l == LANE_NONE) continue;
                static const char* const what[5] = {"", "The steps of the arpeggio", "The pattern of the gate", "The dips of the pump", "The waves of the wobble"};
                char nt[16];
                noteText(laneBeats(p, l), nt, sizeof nt);
                std::snprintf(tip_[kKnobs], sizeof tip_[kKnobs], "%s, each %s long. RATE changes the speed.", what[l], nt);
                text = tip_[kKnobs];
            }
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }
};

} // namespace

gui::Editor* createPrismEditor(PluginCore* core, const prism::Engine* eng) { return new PrismEditor(core, eng); }
void prismEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
