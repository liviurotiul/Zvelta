// Plastikeys editor: 80s home-keyboard plastic. Silver case with a speaker grille at each end, coloured knob caps, and
// a blue segment LCD with coloured foil on it. The LCD is one scene (plastikeys_stage.h): the waveform or the scope, a
// keyboard that lights the keys that sound, and a robot that runs on it.
// What is live on the case: the grilles (left and right level) and the red, orange and yellow stripe (output level).
// The shared layout, except that BRIGHT sits 14 px higher to make room for a small function display with
// the three settings that are not sound knobs: OCTAVE, TOUCH and SPEAKER.
#include "plastikeys_editor.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "plastikeys_engine.h"
#include "plastikeys_stage.h"

namespace {

using gui::Canvas;
using gui::KnobSize;
using gui::mixColour;
using namespace pk;
namespace L = gui::layout;

const int CW = 400, CH = 270;
// case
const uint32_t cCase = 0xC4C7CA, cCaseHi = 0xE9EBED, cCaseLo = 0x9A9EA3, cCaseDark = 0x6A6E74, cInk = 0x26292E;
const uint32_t cBezel = 0x1E2126, cBezelHi = 0x4A4F57, cBezelLo = 0x0C0D10;

// params (persistent indices, see plastikeys.cpp)
enum { pBright, pSweep, pAttack, pDecay, pRelease, pDetune, pChorus, pCrunch, pSpace, pVolume, pPatch, pPatchMap,
       pBite, pSpeaker, pOctave, pTouch, pResponse };

// knob panel: every section has the colour of its tab, its knob caps and its rings
struct PanelSection { const char* title; int col0, col1; uint32_t tab, ink, cap, ring; };
const PanelSection kSections[] = {
    {"TONE", 1, 2, cRed, 0xFFFFFF, 0xD8382E, 0xE2382C},
    {"ENVELOPE", 3, 4, cOrange, cInk, 0xEE8A26, 0xF0780A},
    {"CHORUS", 5, 5, cYellow, cInk, 0xF0CB35, 0xE0A400},
    {"OUTPUT", 6, 6, 0x2A86A8, 0xFFFFFF, 0x2F93B6, 0x1E8FB4},
};
int sectionOf(int cx) {
    const int col = (cx - 20) / 60 + 1;
    for (int i = 0; i < 4; ++i) if (col >= kSections[i].col0 && col <= kSections[i].col1) return i;
    return 0;
}

// function display under BRIGHT: one line per setting, left part = less, right part = more, middle = back to the patch
const gui::Rect kFunc{22, 214, 78, 248};
struct Func { int param; const char* label; const char* title; };
const Func kFuncs[3] = {{pOctave, "OCT", "Octave"}, {pTouch, "TOUCH", "Touch"}, {pSpeaker, "SPKR", "Speaker"}};
gui::Rect funcRow(int i) { return {kFunc.x0 + 1, kFunc.y0 + 1 + 11 * i, kFunc.x1 - 1, kFunc.y0 + 11 + 11 * i}; }

const gui::Rect kFullLed{261, 253, 296, 268}, kMidiLed{297, 253, 335, 268}, kPowerLed{336, 253, 381, 268};
const gui::Rect kGrilleL{3, 106, 12, 247}, kGrilleR{387, 106, 396, 247};
const int kTraceW = 236, kTraceH = 28;

const char* waveName(Wave w) {
    static const char* n[NumWaves] = {"SAW", "SQUARE", "PULSE", "DSINE", "SAWPULSE", "RESO 1", "RESO 2", "RESO 3", "ORGAN", "CHOIR"};
    return w < NumWaves ? n[w] : "";
}

const char* modeText(const PatchDef& P) { return P.vmode == VMode::Poly ? "POLY" : (P.vmode == VMode::Mono ? "MONO" : "LEGATO"); }

// speaker holes: 2x2 px on a staggered grid, f(x, y, distance from the centre 0..1)
template <class F> void eachHole(const gui::Rect& r, F f) {
    const float my = 0.5f * (float)(r.y0 + r.y1), hy = 0.5f * (float)(r.y1 - r.y0);
    for (int row = 0, y = r.y0; y + 1 <= r.y1; y += 4, ++row)
        for (int x = r.x0 + (row & 1 ? 2 : 0); x + 1 <= r.x1; x += 4) f(x, y, std::fabs((float)y - my) / hy);
}

class PlastikeysEditor : public gui::Editor {
public:
    PlastikeysEditor(PluginCore* core, PatchLink* link, const Engine* eng, std::atomic<uint32_t>* click)
        : Editor(core, CW, CH, 2), link_(link), eng_(eng), click_(click) {
        addKnob(pBright, L::colX(1), 168, KnobSize::Hero);
        addPair(2, pBite, pCrunch);
        addPair(3, pAttack, pSweep);
        addPair(4, pDecay, pRelease);
        addPair(5, pDetune, pChorus);
        addSmall(pSpace, pVolume);
        crt_ = L::kScreen;
        trace_.resize(kTraceW, kTraceH);
        presetTip_[0] = presetTip_[2] = "Steps through the patches. VOLUME stays where it is, the other knobs go to the settings of the patch.";
        presetTip_[1] = "Click for the list of all patches, grouped by kind. A * after the number: knobs were moved since the patch was chosen.";

        gui::KnobStyle s;
        s.ink = cInk;
        s.inkHi = 0xF4F5F6;
        s.ringOff = 0x92969B;
        s.shadow = 0x8E9297;
        s.lcdBg = cLcd;
        s.lcdText = 0x45C4E4;
        s.lcdActive = cSeg;
        s.lcdLo = cCaseDark;
        s.lcdHi = cCaseHi;
        s.activeLabel = 0xFFFFFF;
        for (int i = 0; i < 4; ++i) {
            style_[i] = s;
            style_[i].ringOn = kSections[i].ring;
            style_[i].ringGlow = mixColour(kSections[i].ring, cCase, 0.55f);
            style_[i].activeLabelBg = kSections[i].tab;
            style_[i].activeLabel = kSections[i].ink;
        }

        crtStyle_.screen = cLcd;
        crtStyle_.bright = cSeg;
        crtStyle_.mid = cSegMid;
        crtStyle_.dim = cSegDim;
        crtStyle_.faint = cGhost;
        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;
        crtStyle_.corner = cCase;

        panel_.ink = cInk;
        panel_.inkHi = 0xF4F5F6;
        panel_.bracket = 0x75787C;
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = cCaseLo;
        panel_.accent = cRed;
        panel_.brand = cRed;
    }

protected:
    void paint(Canvas& c) override {
        background(c, [this](Canvas& b) { drawCase(b); });
        const int pi = patchIdx();
        const PatchDef& P = patch(pi);
        if (frame_ != stepped_) {   // paint() may run more often than the frame clock
            const unsigned n = stepped_ == ~0u ? 1u : std::min(4u, frame_ - stepped_);
            stepped_ = frame_;
            for (unsigned i = 0; i < n; ++i) advance(P);
        }
        int mx = -1, my = -1;
        if (!mouseAt(mx, my)) mx = my = -1;
        else link_->settle();   // somebody may grab a knob: it has to start where it is drawn

        // a line of the function display under the mouse: its name and full value go to the readout for a moment
        const int hotFunc = funcAt(mx, my);
        if (hotFunc != hotFunc_) { hotFunc_ = hotFunc; if (hotFunc >= 0) shown_ = kFuncs[hotFunc].param; }

        // ---- LCD
        drawPresets(c, crtStyle_, P.cat);
        stage_.drawBack(c, P);
        trace_.draw(c, L::kDisplay.x0, L::kDisplay.y0, crtStyle_, 60);
        const char* line = P.lines == LineMode::Ring ? "RING" : P.lines == LineMode::Dual ? "1+2" : P.lines == LineMode::Double ? "1+1" : "1";
        char label[16];
        if (scope_) std::snprintf(label, sizeof label, "SCOPE");
        else std::snprintf(label, sizeof label, "WAVE %s", line);
        // the label makes room for the wave while notes sound, and comes back under the mouse
        const bool hot = L::kDisplay.contains(mx, my) && traceAt(mx, my);
        if (hot || eng_->feed.voices.load(std::memory_order_relaxed) == 0) {
            c.fill(27, 48, Canvas::textW(label) + 5, 10, cLcd);
            c.text(29, 49, label, hot ? cSeg : cSegMid);
        }
        stage_.drawFront(c, P, L::kScreen.contains(mx, my) ? mx : -1);

        const char* wt = plastikeysWheelText(P);
        const char* idle[3] = {modeText(P), wheel_, nullptr};
        if (std::strlen(wt) <= 9) std::snprintf(wheel_, sizeof wheel_, "WHEEL: %s", wt);
        else { std::snprintf(wheel_, sizeof wheel_, "WHEEL:"); idle[2] = wt; }
        drawReadout(c, idle, 3, "VOX", (float)eng_->feed.voices.load(std::memory_order_relaxed) / (float)Engine::kVoices, crtStyle_);

        // ---- case
        drawStripe(c);
        drawGrille(c, kGrilleL, glowL_);
        drawGrille(c, kGrilleR, glowR_);
        drawPanel(c, mx, my);

        const bool full = core_->param(pResponse) >= 0.5f;
        const gui::StripLed leds[] = {{"FULL", cOrange, full}, {"MIDI", 0x35C8F0, midiFlash_ > 0}, {"POWER", cRed, true}};
        gui::drawBottomStrip(c, "PLASTIKEYS", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            static const uint32_t stripes[3] = {cRed, cOrange, cYellow};
            for (int k = 0; k < 3; ++k)
                for (int r = 0; r < 9; ++r) cv.hline(x + 4 + k * 9 - r / 2, x + 10 + k * 9 - r / 2, y + r, stripes[k]);
        }, leds, 3, panel_);
    }

    // section colours on the caps, and a notch where the patch has the knob
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        const uint32_t base = kSections[sectionOf(k.cx)].cap;
        const int R = g.cap;
        for (int dy = -R; dy <= R; ++dy)
            for (int dx = -R; dx <= R; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > R * R + R / 2) continue;
                const int l = -dx - dy;   // light from the upper left, in three steps like moulded plastic
                uint32_t col = l > R * 3 / 4 ? mixColour(base, 0xFFFFFF, 0.30f) : l < -R * 3 / 4 ? mixColour(base, 0x000000, 0.22f) : base;
                if (d2 > (R - 1) * (R - 1) + R / 3) col = l > 0 ? mixColour(base, 0xFFFFFF, 0.55f) : mixColour(base, 0x000000, 0.45f);
                c.put(k.cx + dx, k.cy + dy, col);
            }
        gui::drawKnobPointer(c, k.cx, k.cy, 1.5f, (float)R - 0.5f, v, 2.0f, kSections[sectionOf(k.cx)].ink == cInk ? cInk : 0xFFFFFF);
        const float a = (225.0f - gui::clamp01(core_->resetValue(k.param)) * 270.0f) * 3.14159265f / 180.0f;
        const float r0 = (float)g.body + 1.6f, r1 = (float)g.ring - 1.6f;
        c.lineAA((float)k.cx + r0 * std::cos(a), (float)k.cy - r0 * std::sin(a), (float)k.cx + r1 * std::cos(a), (float)k.cy - r1 * std::sin(a), 1.5f, cInk);
    }

    void loadPreset(int p) override { link_->chosenFromList(); Editor::loadPreset(p); }   // VOLUME stays: presetKeeps()
    const char* presetInfo(int p) const override {
        const PatchDef& P = patch(p);
        std::snprintf(info_, sizeof info_, "%s   WHEEL: %s", modeText(P), plastikeysWheelText(P));
        return info_;
    }
    bool presetModified() const override {   // VOLUME and RESPONSE are no part of a patch
        for (int i = 0; i < core_->numParams(); ++i) {
            if (i == pVolume || i == pPatch || i == pPatchMap || i == pResponse) continue;
            if (std::fabs(link_->meaning(i) - core_->resetValue(i)) > 0.002f) return true;
        }
        return false;
    }

private:
    PatchLink* link_;
    const Engine* eng_;
    std::atomic<uint32_t>* click_;
    gui::KnobStyle style_[4];
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    LcdStage stage_;
    gui::Phosphor trace_;
    gui::LevelMeter stripe_;
    unsigned stepped_ = ~0u;
    int lastNotes_ = -1, midiFlash_ = 0, clickAge_ = 0, hotFunc_ = -1;
    float glowL_ = 0, glowR_ = 0, scopeGain_ = 1.0f;
    bool scope_ = false;
    char wheel_[32] = "";
    mutable char info_[64] = "";
    char tip_[256] = "";

    int patchIdx() const { return core_->currentProgram(); }

    // ---------------------------------------------------------------- per frame
    void advance(const PatchDef& P) {
        const GuiFeed& f = eng_->feed;
        const int nn = f.notes.load(std::memory_order_relaxed);
        if (lastNotes_ >= 0 && nn != lastNotes_) midiFlash_ = 4;
        else if (midiFlash_ > 0) --midiFlash_;
        lastNotes_ = nn;
        stage_.step(f, P, animated());
        const float l = f.levL.load(std::memory_order_relaxed), r = f.levR.load(std::memory_order_relaxed);
        glowL_ = gui::approach(glowL_, gui::clamp01(l * 1.6f), 0.5f);
        glowR_ = gui::approach(glowR_, gui::clamp01(r * 1.6f), 0.5f);
        const float db = 20.0f * std::log10(std::max(1e-5f, std::max(l, r)));
        stripe_.push((db + 42.0f) / 42.0f);
        trace_.decay(0.55f);   // an LCD is slow
        if (scope_) traceScope();
        else traceWave(P);
        // a click nobody took (the host does not process) is forgotten, so it cannot sound later
        if (click_->load(std::memory_order_relaxed) == 0) clickAge_ = 0;
        else if (++clickAge_ > 8) { click_->store(0, std::memory_order_relaxed); clickAge_ = 0; }
    }

    // ---------------------------------------------------------------- traces
    // DCW: live from the newest voice, else the patch's resting value
    float currentDcw(const PatchDef& P, int line) const {
        const GuiFeed& f = eng_->feed;
        if (f.voices.load(std::memory_order_relaxed) > 0) return (line ? f.dcw2 : f.dcw).load(std::memory_order_relaxed);
        const EnvDef& e = line ? P.l2.dcw : P.l1.dcw;
        const float rest = e.sus >= 0 ? e.st[e.sus].tgt : (e.n > 0 ? std::max(e.start, e.st[0].tgt) : e.start);
        return macro::bright(std::min(1.0f, std::max(0.0f, rest)), link_->meaning(pBright));
    }
    static float waveAt(const LineDef& l, double cycles, float d) {
        const double whole = std::floor(cycles);
        const float p = std::min(0.9999f, (float)(cycles - whole));
        const Wave w = (long)whole & 1 ? l.b : l.a;
        const float y = w >= Organ ? PdLine::romDisplay(w, p, d, 60.0f) : PdLine::shape(w, p, 1.0f / 1024.0f, d);
        return std::max(-1.1f, std::min(1.1f, y));
    }
    void column(int x, float& prev, float y, int i) {
        const float yy = 14.5f - y * 11.0f;
        const int a = (int)std::lround(prev < -50.0f ? yy : prev), b = (int)std::lround(yy);
        trace_.vline(x, a, b, i);
        trace_.plot(x, b + 1, i);
        prev = yy;
    }
    void traceWave(const PatchDef& P) {
        const bool on = eng_->feed.voices.load(std::memory_order_relaxed) > 0;
        const float d1 = currentDcw(P, 0), d2 = currentDcw(P, 1);
        const bool two = P.lines == LineMode::Dual || P.lines == LineMode::Ring;
        const double ratio = std::exp2((double)(P.l2.semis - P.l1.semis) / 12.0);
        float prev1 = -99, prev2 = -99;
        for (int x = 0; x < kTraceW; ++x) {
            const double t = 4.0 * x / kTraceW;   // four cycles of line 1
            if (two) column(x, prev2, 0.7f * waveAt(P.l2, t * ratio, d2), on ? 120 : 90);
            column(x, prev1, waveAt(P.l1, t, d1), on ? 245 : 185);
        }
    }
    float scopeAt(int i) const { return eng_->feed.scope[(i + GuiFeed::kScope) & (GuiFeed::kScope - 1)].load(std::memory_order_relaxed); }
    void traceScope() {
        if (eng_->feed.idle.load(std::memory_order_relaxed)) {
            for (int x = 0; x < kTraceW; ++x) trace_.plot(x, 14, 170);
            return;
        }
        const int pos = eng_->feed.scopePos.load(std::memory_order_relaxed);
        // span: about four periods of what is playing (rising zero crossings), 7 .. 60 ms at 24000 points/s
        int span = 480, zc[5], nz = 0;
        for (int k = 1; k < 1500 && nz < 5; ++k)
            if (scopeAt(pos - k - 1) <= 0.0f && scopeAt(pos - k) > 0.0f) zc[nz++] = pos - k - 1;
        if (nz == 5) span = std::max(160, std::min(1450, zc[0] - zc[4]));
        int start = pos - span - 2;
        for (int k = 0; k < 900; ++k)
            if (scopeAt(start - k) <= 0.0f && scopeAt(start - k + 1) > 0.0f) { start -= k; break; }
        float pk = 0;
        for (int k = 0; k < span; ++k) pk = std::max(pk, std::fabs(scopeAt(start + k)));
        scopeGain_ += (0.95f / std::max(pk, 0.02f) - scopeGain_) * 0.3f;
        float prev = -99;
        for (int x = 0; x < kTraceW; ++x) {
            const float a = (float)(x * span) / (float)kTraceW, b = (float)((x + 1) * span) / (float)kTraceW;
            const int i = (int)a;
            float y = scopeAt(start + i);
            y += (scopeAt(start + i + 1) - y) * (a - (float)i);
            for (int k = i + 1; (float)k < b; ++k) column(x, prev, std::max(-1.1f, std::min(1.1f, scopeAt(start + k) * scopeGain_)), 245);
            column(x, prev, std::max(-1.1f, std::min(1.1f, y * scopeGain_)), 245);
        }
    }
    bool traceAt(int x, int y) const { return L::kDisplay.contains(x, y) && y < LcdKeys::kY - 1 && !stage_.hitRobot(x, y); }

    // ---------------------------------------------------------------- case
    void drawCase(Canvas& c) {
        for (int y = 0; y < CH; ++y)
            for (int x = 0; x < CW; ++x) {   // brushed silver; the right end has seen more sun
                const float sun = gui::clamp01((float)(x - 120) / 280.0f);
                uint32_t col = mixColour(cCase, 0xCFC7AE, 0.55f * sun * sun);
                col = mixColour(col, 0xFFFFFF, 0.10f * (1.0f - (float)y / (float)CH));
                c.put(x, y, y % 3 == 2 ? mixColour(col, 0x8A8E92, 0.13f) : col);
            }
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, cCaseHi, cCaseLo);
        gui::drawCrtScreen(c, crtStyle_);
        for (int i = 0; i < 10; ++i) c.text(28 + i * 12, 18, "#", cGhost, 2);   // unlit segments behind the title
        gui::drawCrtHeader(c, "PLASTIKEYS", "PHASE DISTORTION", nullptr, crtStyle_);
        for (int y = L::kDisplay.y0 + 2; y < LcdKeys::kY - 2; y += 3)            // unlit dot matrix
            for (int x = L::kDisplay.x0 + 1; x <= L::kDisplay.x1; x += 3) c.put(x, y, 0x072339);
        // speaker grilles: a shallow recess with holes
        for (const gui::Rect* r : {&kGrilleL, &kGrilleR})
            eachHole(*r, [&](int x, int y, float) { c.fill(x, y, 2, 2, 0x3A3E44); c.hline(x, x + 1, y + 2, cCaseHi); });
        gui::drawSeparator(c, L::kSepTop, panel_);
        // section tabs, printed in the colours of the stripe
        for (const PanelSection& s : kSections) {
            const int x0 = L::colLeft(s.col0) + 2, x1 = L::colRight(s.col1) - 2;
            c.fill(x0, 104, x1 - x0 + 1, 9, s.tab);
            c.hline(x0, x1, 113, cCaseHi);
            c.textC((x0 + x1 + 1) / 2, 105, s.title, s.ink);
            if (s.col1 < 6) {
                const int b = L::colRight(s.col1);
                c.vline(b, L::kPanelY0, L::kPanelY1, cCaseLo);
                c.vline(b + 1, L::kPanelY0, L::kPanelY1, cCaseHi);
            }
        }
        c.fill(kFunc.x0, kFunc.y0, kFunc.x1 - kFunc.x0 + 1, kFunc.y1 - kFunc.y0 + 1, cLcd);
        c.bevel(kFunc.x0, kFunc.y0, kFunc.x1 - kFunc.x0 + 1, kFunc.y1 - kFunc.y0 + 1, cCaseDark, cCaseHi);
    }

    // the printed stripe brightens from the left with the output level (-42 .. 0 dB)
    void drawStripe(Canvas& c) {
        static const uint32_t col[3] = {cRed, cOrange, cYellow};
        const int w = CW - 16, lit = (int)std::lround(stripe_.level * (float)w), pk = (int)std::lround(stripe_.peak * (float)w);
        for (int k = 0; k < 3; ++k) {
            c.hline(8, CW - 9, 98 + k, mixColour(col[k], 0x6A6E74, 0.38f));
            if (lit > 0) c.hline(8, 7 + lit, 98 + k, mixColour(col[k], 0xFFFFFF, 0.12f));
            for (int i = 0; i < 10 && i < lit; ++i) c.put(7 + lit - i, 98 + k, mixColour(col[k], 0xFFFFFF, 0.7f - 0.06f * (float)i));
            if (pk > lit + 1) c.hline(6 + pk, 7 + pk, 98 + k, mixColour(col[k], 0xFFFFFF, 0.5f));
        }
    }
    // light behind the holes grows from the middle with the level of that side
    void drawGrille(Canvas& c, const gui::Rect& r, float glow) {
        if (glow < 0.02f) return;
        eachHole(r, [&](int x, int y, float d) {
            const float k = gui::clamp01(1.35f * glow - d + 0.15f);
            if (k > 0.0f) c.fill(x, y, 2, 2, mixColour(0x3A3E44, mixColour(cRed, cYellow, k), std::min(1.0f, k * 1.8f)));
        });
    }

    static void upper(char* d, size_t n, const char* s) {
        size_t i = 0;
        for (; s[i] && i + 1 < n; ++i) d[i] = (char)std::toupper((unsigned char)s[i]);
        d[i] = 0;
    }
    void drawPanel(Canvas& c, int mx, int my) {
        char label[48], value[48];
        for (size_t i = 0; i < knobs_.size(); ++i) {
            const Knob& k = knobs_[i];
            upper(label, sizeof label, core_->info(k.param).name);
            core_->displayText(k.param, value, sizeof value);
            const float raw = core_->param(k.param), now = link_->meaning(k.param);
            const float v = now == raw ? knobValue(i) : now;
            gui::drawKnob(c, k.cx, k.cy, k.size, v, label, value, knobActive((int)i), knobStyle(i, style_[sectionOf(k.cx)]));
            drawKnobCap(c, k, v);
        }
        for (int i = 0; i < 3; ++i) {
            const gui::Rect r = funcRow(i);
            const bool hot = r.contains(mx, my);
            shortValue(kFuncs[i].param, value, sizeof value);
            if (hot) {
                c.fill(r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, cSegDim);
                const float v = core_->param(kFuncs[i].param);
                c.text(r.x0 + 2, r.y0 + 2, "<", v > 0.0f ? cSeg : cSegMid);
                c.textR(r.x1 - 1, r.y0 + 2, ">", v < 1.0f ? cSeg : cSegMid);
                c.textC((r.x0 + r.x1 + 1) / 2, r.y0 + 2, value, cSeg);
            } else {
                const bool moved = std::fabs(link_->meaning(kFuncs[i].param) - (i == 2 ? 0.0f : 0.5f)) > 0.002f;
                c.text(r.x0 + 1, r.y0 + 2, kFuncs[i].label, cSegMid);
                c.textR(r.x1, r.y0 + 2, value, moved ? cSeg : cSegMid);
            }
        }
    }
    void shortValue(int p, char* b, size_t n) const {   // at most 3 characters
        const float v = link_->meaning(p);
        if (p == pOctave) { const int o = (int)(v * 4.0f + 0.5f) - 2; std::snprintf(b, n, o ? "%+d" : "%d", o); }
        else if (p == pSpeaker && v <= 0.0f) std::snprintf(b, n, "OFF");
        else std::snprintf(b, n, "%.0f", v * (p == pTouch ? 200.0f : 100.0f));
    }

    // ---------------------------------------------------------------- mouse
    int funcAt(int x, int y) const { for (int i = 0; i < 3; ++i) if (funcRow(i).contains(x, y)) return i; return -1; }
    void put(int p, float v) { core_->guiBegin(p); core_->guiSet(p, gui::clamp01(v)); core_->guiEnd(p); shown_ = p; }

    bool clickableAt(int x, int y) override { return funcAt(x, y) >= 0 || kFullLed.contains(x, y) || L::kDisplay.contains(x, y); }
    int controlAt(int x, int y) override { const int f = funcAt(x, y); return f >= 0 ? kFuncs[f].param : -1; }
    bool onClick(int x, int y, bool) override {
        const int f = funcAt(x, y);
        if (f >= 0) {
            const int p = kFuncs[f].param;
            const float v = core_->param(p);
            if (x < 40) put(p, (std::ceil(v * 4.0f - 0.01f) - 1.0f) * 0.25f);
            else if (x > 60) put(p, (std::floor(v * 4.0f + 0.01f) + 1.0f) * 0.25f);
            else put(p, core_->resetValue(p));
            return true;
        }
        if (kFullLed.contains(x, y)) { link_->switchResponse(); shown_ = pResponse; return true; }
        const int key = LcdKeys::at(x, y);
        if (key >= 0) {   // nearer to the front edge = harder, as on most key displays
            const int vel = LcdKeys::black(key) ? 60 + 10 * (y - LcdKeys::kY) : 50 + 7 * (y - LcdKeys::kY);
            click_->store((uint32_t)key | (uint32_t)std::min(127, vel) << 8, std::memory_order_relaxed);
            clickAge_ = 0;
            return true;
        }
        if (stage_.hitRobot(x, y)) { stage_.poke(); return true; }
        if (traceAt(x, y)) { scope_ = !scope_; trace_.clear(); return true; }
        return false;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        const PatchDef& P = patch(patchIdx());
        const int f = funcAt(x, y);
        if (f >= 0) {
            title = kFuncs[f].title;
            std::snprintf(tip_, sizeof tip_, "%s Click left or right to change it, the middle to go back.", core_->info(kFuncs[f].param).help);
            text = tip_;
            return true;
        }
        if (LcdKeys::at(x, y) >= 0) {
            title = "Keyboard";
            text = "Lights every key that sounds, from yellow (soft) to red (hard). Keys outside the picture show an octave nearer. Click a key to hear the patch; lower on the key is louder.";
            return true;
        }
        if (stage_.hitRobot(x, y)) {
            title = "The player";
            std::snprintf(tip_, sizeof tip_, "Runs to the newest note. His antenna follows the pitch wheel, his mouth the brightness. %d notes so far.", stage_.notesPlayed());
            text = tip_;
            return true;
        }
        if (traceAt(x, y)) {
            if (scope_) { title = "Scope"; text = "The output signal, scaled to fill the picture, about four cycles wide. Click for the waveform."; return true; }
            char w[40];
            if (P.l1.a != P.l1.b) std::snprintf(w, sizeof w, "%s / %s", waveName(P.l1.a), waveName(P.l1.b));
            else std::snprintf(w, sizeof w, "%s", waveName(P.l1.a));
            const bool two = P.lines == LineMode::Dual || P.lines == LineMode::Ring;
            std::snprintf(tip_, sizeof tip_, "The oscillator at its present brightness: %s at %.0f %%.%s%s%s Click for the scope.", w, currentDcw(P, 0) * 100.0f,
                          two ? " Dimmer: line 2, " : "", two ? waveName(P.l2.a) : "", two ? (P.lines == LineMode::Ring ? ", ring modulated." : ", added.") : "");
            title = "Wave";
            text = tip_;
            return true;
        }
        if (L::kReadout.contains(x, y)) {
            title = "Readout";
            text = "The knob you touch and its value. Otherwise: how the patch plays (POLY, MONO, LEGATO), what the mod wheel does, and VOX, the voices that sound.";
            return true;
        }
        if (kFullLed.contains(x, y)) {
            title = "Full response";
            text = "Lit: every knob works over its whole travel and the patches are equally loud. Dark: as in version 1.1, where its projects open. A click moves the knobs along, so the tone stays; the level changes.";
            return true;
        }
        if (kMidiLed.contains(x, y)) { title = "MIDI"; text = "Flashes on every incoming note."; return true; }
        if (kPowerLed.contains(x, y)) { title = "Power"; text = "Plastikeys is on. No batteries needed."; return true; }
        if (y >= 97 && y <= 101 && x >= 8 && x < CW - 8) { title = "Level"; text = "The stripe is the output meter, from -42 dB on the left to 0 dB on the right."; return true; }
        return Editor::tooltipAt(x, y, title, text);
    }
};

} // namespace

// what the mod wheel does on a patch (short, for the LCD)
const char* plastikeysWheelText(const PatchDef& P) {
    const ModDef& m = P.mod;
    if (m.gateSwitch) return "1/32 GATE";
    if (m.noise > 0) return "NOISE+VIBRATO";
    if (m.l2Floor > 0) return "GROWL";
    if (m.l2Pitch > 0) return "RING PITCH";
    if (m.lfoDcw > 0 && m.vib > 0) return "VIBRATO+WAH";
    if (m.lfoDcw > 0) return "AUTO-WAH";
    if (m.l2Level > 0) return P.l2.semis > P.l1.semis ? "BRIGHT+OCT" : "BRIGHT+SUB";
    if (m.trem > 0 && m.vib > 0) return "ROTARY";
    if (m.trem > 0) return "TREMOLO";
    if (m.dcw > 0 && m.vib > 0) return "BRIGHT+VIBRATO";
    if (m.dcw > 0) return "BRIGHTER";
    if (m.vib > 0) return "VIBRATO";
    return "-";
}

gui::Editor* createPlastikeysEditor(PluginCore* core, PatchLink* link, const Engine* eng, std::atomic<uint32_t>* click) { return new PlastikeysEditor(core, link, eng, click); }
void plastikeysEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
