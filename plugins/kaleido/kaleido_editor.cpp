// Kaleido editor: "black opal" case (near-black violet, iridescent kaleidoscope facets in the corners),
// pearl-lilac CRT with a scrolling pitch map and a mirrored kaleidoscope view of the MAGIC loop.
// Shared layout: PITCH hero, MAGIC + MODE sections, OUTPUT column.
//
// Two interaction extras (toolkit hooks):
//  - PITCH clicks into semitones while dragged (within +-0.2 st, dragValue()); Shift-drag stays free.
//  - Shift-click on the momentary HOLD button latches it (a plain click unlatches), like the pedal's
//    tap-to-latch footswitch (addButton(..., momentary, shiftLatch)).
#include "kaleido_editor.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include "kaleido_dsp.h"

namespace {

using gui::Canvas;
namespace L = gui::layout;

const int CW = 400, CH = 270;
const uint32_t cCase = 0x17142A, cCaseHi = 0x2C2748, cCaseLo = 0x0E0C1A, cCaseDark = 0x07060E;
const uint32_t cInk = 0xC9C0E8, cInkHi = 0x07060E;
const uint32_t cBezel = 0x2A2640, cBezelHi = 0x3D3860, cBezelLo = 0x15122A;
const uint32_t cScreen = 0x0B0918, cPh = 0xE6DCFF, cPhMid = 0xA48CE0, cPhDim = 0x5B4A8A, cPhFaint = 0x2A2245;
const uint32_t cTeal = 0x2FD3C4, cBlue = 0x4F7BFF, cViolet = 0x9B5CFF, cMagenta = 0xFF4FB4, cGold = 0xFFC34D;
const uint32_t cVoiceP = 0x46E0D8, cVoiceS = 0xFF5FB8;

// params (persistent indices, see kaleido.cpp)
enum { pPitch, pOctave, pWarble, pMagic, pHold, pTracking, pTone, pLofi, pStereo, pMix, pOut };

const gui::Section kSections[] = {{"PITCH", 1, 2}, {"MAGIC", 3, 4}, {"MODE", 5, 5}, {"OUTPUT", 6, 6}};

// bottom-strip LED groups (drawBottomStrip: POWER LED 372..379, MAGIC LED 327..334)
const gui::Rect kMagicLed{293, 253, 336, 268}, kPowerLed{337, 253, 381, 268};

// a display value of the engine; anything that is no number shows as 0
inline float rd(const std::atomic<float>& v) {
    const float x = v.load(std::memory_order_relaxed);
    return std::isfinite(x) ? x : 0.f;
}

uint32_t lerpCol(uint32_t a, uint32_t b, double t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    auto ch = [&](int s) {
        const double x = ((a >> s) & 255) + (((b >> s) & 255) - (double)((a >> s) & 255)) * t;
        return (uint32_t)std::lround(x) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

// filled triangle, dithered (every other pixel) so the facets read as thin-film shimmer, not paint
void facet(Canvas& c, int x0, int y0, int x1, int y1, int x2, int y2, uint32_t col, int phase) {
    const int minX = std::min({x0, x1, x2}), maxX = std::max({x0, x1, x2});
    const int minY = std::min({y0, y1, y2}), maxY = std::max({y0, y1, y2});
    auto edge = [](int ax, int ay, int bx, int by, int px, int py) { return (bx - ax) * (py - ay) - (by - ay) * (px - ax); };
    const int area = edge(x0, y0, x1, y1, x2, y2);
    if (area == 0) return;
    for (int y = minY; y <= maxY; ++y)
        for (int x = minX; x <= maxX; ++x) {
            const int e0 = edge(x0, y0, x1, y1, x, y), e1 = edge(x1, y1, x2, y2, x, y), e2 = edge(x2, y2, x0, y0, x, y);
            const bool in = area > 0 ? (e0 >= 0 && e1 >= 0 && e2 >= 0) : (e0 <= 0 && e1 <= 0 && e2 <= 0);
            if (in && ((x + y + phase) & 1) == 0) c.put(x, y, col);
        }
}

class KaleidoEditor : public gui::Editor {
public:
    KaleidoEditor(PluginCore* core, kal::Kaleido* dsp) : Editor(core, CW, CH, 2), dsp_(dsp) {
        addHero(pPitch, 1);
        addPair(2, pOctave, pWarble);
        addKnob(pMagic, L::colX(3), L::kRowTop);
        addButton(pHold, L::colX(3), L::kSmallBottom, true, true); // momentary + Shift-latch, a footswitch under its knob
        addPair(4, pTracking, pTone);
        addButton(pLofi, L::colX(5), L::kSmallTop);
        addButton(pStereo, L::colX(5), L::kSmallBottom);
        addSmall(pMix, pOut);
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = cInkHi;
        style_.ringOn = 0xC9A7FF;
        style_.ringGlow = 0x6A4FA0;
        style_.ringOff = 0x3A335E;
        style_.shadow = cCaseDark;
        style_.lcdBg = cScreen;
        style_.lcdText = cPhMid;
        style_.lcdActive = cPh;
        style_.lcdLo = cCaseDark;
        style_.lcdHi = cCaseHi;
        style_.activeLabelBg = 0xC9A7FF;
        style_.activeLabel = cCase;

        crtStyle_.screen = cScreen;
        crtStyle_.bright = cPh;
        crtStyle_.mid = cPhMid;
        crtStyle_.dim = cPhDim;
        crtStyle_.faint = cPhFaint;
        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;
        crtStyle_.corner = cCase;

        panel_.ink = cInk;
        panel_.inkHi = cInkHi;
        panel_.bracket = 0x6F678E; // ink at ~50 % over the case
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = cCaseDark;
        panel_.accent = cGold;

        presetTip_[1] = "Click for the list of all sounds. SPECTRUM: original colours. HAUNTED: dark, broken, "
                        "cheap-digital textures for heavy music.";
        // the pitch map opens already drawn (flat lines at the current voices), then scrolls
        const Col c0 = sample();
        for (Col& k : cols_) k = c0;
    }

protected:
    // PITCH clicks into semitones while dragged (within +-0.2 st); Shift-drag is free
    float dragValue(int param, float v, bool fine) override {
        if (param != pPitch || fine) return v;
        const double st = 24.0 * v - 12.0, r = std::round(st);
        return std::fabs(st - r) < 0.2 ? (float)((r + 12.0) / 24.0) : v;
    }

    // holding HOLD must not mark the preset as modified
    bool presetModified() const override {
        const int p = core_->currentProgram();
        for (int i = 0; i < core_->numParams(); ++i) {
            if (i == pHold) continue;
            const float stored = core_->programValue(p, i);
            if (stored < 0.f) return false;
            const int steps = core_->info(i).stepCount;
            const float q = steps > 0 ? (float)((int)(stored * steps + 0.5f)) / (float)steps : stored;
            if (std::fabs(core_->param(i) - q) > 0.002f) return true;
        }
        return false;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        if (L::kDisplayL.contains(x, y)) {
            title = "Pitch map";
            text = "Live pitch of the shifted voice (cyan), the octave voice (magenta) and the Magic cascade (gold), "
                   "scrolling left. The dim centre line is your dry note; one pixel per semitone.";
            return true;
        }
        if (L::kDisplayR.contains(x, y)) {
            title = "Magic";
            text = "Feedback in action: the shape grows with Magic and turns gold while HOLD is on. It flickers "
                   "when the loop is past self-oscillation.";
            return true;
        }
        if (L::kReadout.contains(x, y)) {
            title = "Readout";
            text = "Shows the control you touch. Otherwise: the voices in semitones (shifted, octave), the real "
                   "delay of the effect, the engine and stereo mode, and the Magic loop level (MAG).";
            return true;
        }
        if (kMagicLed.contains(x, y)) {
            title = "MAGIC";
            text = "Lit while HOLD pushes the loop to the edge; flickers when it self-oscillates.";
            return true;
        }
        if (kPowerLed.contains(x, y)) {
            title = "Power";
            text = "Lit while the plugin is running.";
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }

    void paint(Canvas& c) override {
        const bool step = seen_ != frame_ || !started_; // the pictures move once per frame, however often they are painted
        seen_ = frame_;
        started_ = true;
        // ---- case + iridescent corner facets (outside every fixed rectangle)
        c.fill(0, 0, CW, CH, cCase);
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, cCaseHi, cCaseLo);
        drawFacets(c);

        // ---- CRT
        gui::drawCrtScreen(c, crtStyle_);
        const int sx = gui::drawCrtHeader(c, "KALEIDO", "PITCH MODULATOR", nullptr, crtStyle_);
        if (sx >= 0 && sx + 13 <= L::kTitle.x1) drawStar(c, sx, 18);
        drawPresets(c, crtStyle_);
        drawPitchMap(c, step);
        drawScope(c);
        drawStatus(c);

        // ---- knob panel
        gui::drawSeparator(c, L::kSepTop, panel_);
        gui::drawSections(c, kSections, 4, panel_);
        drawKnobs(style_);

        // ---- bottom strip
        const float g = rd(dsp_->guiLoopGain);
        const bool holdOn = core_->param(pHold) > 0.5f; // HOLD only (the knob alone never lights it)
        const bool magicLit = holdOn && !(g > 1.0f && animated() && frameCount_ % 4 == 3); // flickers past unity
        const gui::StripLed leds[] = {{"MAGIC", cGold, magicLit}, {"POWER", 0xC9A7FF, true}};
        gui::drawBottomStrip(c, "KALEIDO", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            static const uint32_t cols[3] = {cVoiceP, cVoiceS, cGold};
            for (int k = 0; k < 3; ++k) // three tiny facet triangles
                for (int r = 0; r < 8; ++r) cv.hline(x + k * 10 + (k & 1 ? 7 - r : r) / 2, x + k * 10 + 7 - (k & 1 ? 7 - r : r) / 2,
                                                     y + r, cols[k]);
        }, leds, 2, panel_);
        if (step && animated()) ++frameCount_;
    }

private:
    kal::Kaleido* dsp_;
    gui::KnobStyle style_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    unsigned frameCount_ = 0, seen_ = 0;
    bool started_ = false;
    // pitch map history (one column per frame)
    static constexpr int kCols = 116;
    struct Col { float prim = 0, oct = 0, pl = 0, ol = 0, g = 0, loop = 0; bool valid = false; };
    Col cols_[kCols];
    int head_ = 0;

    // one pitch-map column from the DSP's per-block values
    Col sample() const {
        Col nc;
        nc.prim = rd(dsp_->guiPrimarySt);
        nc.oct = rd(dsp_->guiOctaveSt);
        const float in = rd(dsp_->guiInput);
        const float act = 0.25f + 0.75f * std::min(1.f, in * 8.f);
        const float wet = std::min(1.f, 2.f * core_->param(pMix));
        nc.pl = rd(dsp_->guiPrimaryLevel) * act * (0.35f + 0.65f * wet);
        nc.ol = rd(dsp_->guiOctaveLevel) * act * (0.35f + 0.65f * wet);
        nc.g = rd(dsp_->guiLoopGain);
        nc.loop = std::min(1.f, rd(dsp_->guiLoopLevel) * 10.f);
        nc.valid = true;
        return nc;
    }

    void drawFacets(Canvas& c) {
        // kaleidoscope chamber corners: a fan of thin-film triangles, mirrored left/right and top/bottom
        static const uint32_t film[5] = {cTeal, cBlue, cViolet, cMagenta, cGold};
        const int shimmer = (int)(frameCount_ / 24) % 5;
        auto corner = [&](bool right, bool bottom) {
            auto X = [&](int x) { return right ? CW - 1 - x : x; };
            auto Y = [&](int y) { return bottom ? CH - 1 - y : y; };
            // fan around (3,3): 4 slices between the two case edges, sized to stay off the bezel (x 18) / strip
            const int R = 14;
            const int pts[5][2] = {{R, 0}, {R, R / 2}, {R, R}, {R / 2, R}, {0, R}};
            for (int k = 0; k < 4; ++k)
                facet(c, X(3), Y(3), X(3 + pts[k][0]), Y(3 + pts[k][1]), X(3 + pts[k + 1][0]), Y(3 + pts[k + 1][1]),
                      film[(k + shimmer + (right ? 2 : 0) + (bottom ? 1 : 0)) % 5], k);
        };
        corner(false, false);
        corner(true, false);
        corner(false, true);
        corner(true, true);
    }

    // 13 x 13 eight-fold star in the thin-film colours, slowly rotating its colours
    void drawStar(Canvas& c, int x0, int y0) {
        static const uint32_t film[5] = {cTeal, cBlue, cViolet, cMagenta, cGold};
        const int cx = x0 + 6, cy = y0 + 6;
        const int rot = (int)(frameCount_ / 10);
        for (int k = 0; k < 8; ++k) {
            const double a = k * dsp::kPi / 4.0;
            const int len = (k & 1) ? 4 : 6;
            const uint32_t col = film[(k + rot) % 5];
            for (int r = 1; r <= len; ++r)
                c.put(cx + (int)std::lround(r * std::cos(a)), cy - (int)std::lround(r * std::sin(a)), col);
        }
        c.put(cx, cy, cPh);
    }

    // ---- left panel: scrolling pitch map, +-20 st, 1 px / st
    void drawPitchMap(Canvas& c, bool step) {
        const gui::Rect& r = L::kDisplayL;
        const int mid = (r.y0 + r.y1 + 1) / 2;
        if (step) {
            cols_[head_] = sample();
            head_ = (head_ + 1) % kCols;
        }

        for (int st = -20; st <= 20; st += 12) if (st) c.hline(r.x0, r.x1, mid - st, cPhFaint, 4);
        c.hline(r.x0, r.x1, mid, cPhDim, 2); // dry
        auto yOf = [&](double st) {
            st = std::fmod(st + 20.0, 40.0);
            if (st < 0) st += 40.0;
            return mid - (int)std::lround(st - 20.0);
        };
        for (int x = 0; x < kCols; ++x) {
            const Col& k = cols_[(head_ + x) % kCols];
            if (!k.valid) continue;
            const int px = r.x0 + x;
            for (int n = 2; n <= 4 && k.loop > 0.01f; ++n) {
                const double b = std::pow(std::min(1.0f, k.g), (float)(n - 2)) * k.loop; // (loop = after one pass)
                if (b < 0.04) continue;
                const int y = yOf(n * k.prim);
                if (y >= r.y0 && y <= r.y1) c.put(px, y, lerpCol(cScreen, cGold, 0.3 + 0.7 * b));
            }
            if (k.ol > 0.01f) {
                const int y = yOf(k.oct);
                if (y >= r.y0 && y <= r.y1) c.put(px, y, lerpCol(cScreen, cVoiceS, 0.25 + 0.75 * k.ol));
            }
            const int y = yOf(k.prim);
            if (y >= r.y0 && y <= r.y1) {
                const uint32_t col = lerpCol(cScreen, cVoiceP, 0.25 + 0.75 * k.pl);
                c.put(px, y, col);
                if (y + 1 <= r.y1) c.put(px, y + 1, lerpCol(cScreen, col, 0.35));
            }
        }
        c.fill(r.x0 + 1, r.y0 + 1, Canvas::textW("PITCH") + 4, 10, cScreen);
        gui::drawPanelLabel(c, r, "PITCH", crtStyle_);
    }

    // ---- right panel: kaleidoscope of the last 96 wet values, 6 mirrored wedges
    void drawScope(Canvas& c) {
        const gui::Rect& r = L::kDisplayR;
        const int cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1 + 1) / 2;
        const float g = rd(dsp_->guiLoopGain);
        const float loop = rd(dsp_->guiLoopLevel);
        const bool hold = core_->param(pHold) > 0.5f;
        // faint hexagon + spokes
        for (int k = 0; k < 6; ++k) {
            const double a0 = k * dsp::kPi / 3.0, a1 = (k + 1) * dsp::kPi / 3.0;
            c.line(cx + (int)std::lround(18 * std::cos(a0)), cy - (int)std::lround(18 * std::sin(a0)),
                   cx + (int)std::lround(18 * std::cos(a1)), cy - (int)std::lround(18 * std::sin(a1)), cPhFaint);
        }
        float s[96];
        const int w = dsp_->guiHistWrite.load(std::memory_order_relaxed);
        float peak = 0.f;
        for (int j = 0; j < 96; ++j) {
            s[j] = rd(dsp_->guiHist[(w - 96 + j + kal::kHist) & (kal::kHist - 1)]);
            peak = std::max(peak, std::fabs(s[j]));
        }
        const double size = 3.0 + 15.0 * std::min(1.0, std::sqrt((double)loop * 6.0 + (double)peak * 0.8));
        const double rot = rd(dsp_->guiWarblePhase) * 0.15 + frameCount_ * 0.012;
        const double norm = 1.0 / std::max(0.02f, peak);
        uint32_t col = hold ? cGold : cPhMid;
        if (g > 1.0f && animated() && (frameCount_ & 1)) col = lerpCol(cScreen, col, 0.55);
        const uint32_t col2 = lerpCol(cScreen, col, 0.45);
        for (int wdg = 0; wdg < 6; ++wdg) {
            int px = -1, py = -1;
            for (int j = 0; j < 96; ++j) {
                const double t = j / 95.0 * (dsp::kPi / 3.0);
                const double a = rot + wdg * dsp::kPi / 3.0 + ((wdg & 1) ? dsp::kPi / 3.0 - t : t);
                const double rad = size * (0.35 + 0.65 * std::fabs(s[j]) * norm);
                const int x = cx + (int)std::lround(rad * std::cos(a)), y = cy - (int)std::lround(rad * std::sin(a));
                if (px >= 0) c.line(px, py, x, y, j & 1 ? col2 : col);
                px = x;
                py = y;
            }
        }
        c.put(cx, cy, cPh);
        c.fill(r.x0 + 1, r.y0 + 1, Canvas::textW("MAGIC") + 4, 10, cScreen);
        gui::drawPanelLabel(c, r, "MAGIC", crtStyle_);
    }

    void drawStatus(Canvas& c) {
        char l1[24], l2[24], l3[24];
        auto stTxt = [](char* b, size_t n, double st) {
            const double r = std::round(st);
            if (std::fabs(st - r) < 0.05) std::snprintf(b, n, "%+d", (int)r);
            else std::snprintf(b, n, "%+.1f", st);
        };
        const double st = 24.0 * core_->param(pPitch) - 12.0, o = 2.0 * core_->param(pOctave) - 1.0;
        char a[12], b[12];
        stTxt(a, sizeof a, st);
        if (std::fabs(o) >= 0.02) {
            stTxt(b, sizeof b, st + (o > 0 ? 12.0 : -12.0));
            std::snprintf(l1, sizeof l1, "VOX %s %s", a, b);
        } else {
            std::snprintf(l1, sizeof l1, "VOX %s", a);
        }
        const double live = rd(dsp_->guiLagMs); // what it really is, not the knob: low notes need longer grains
        const double lag = live > 0.0 ? live : kal::totalLagMs(core_->param(pTracking));
        if (lag < 20.0) std::snprintf(l2, sizeof l2, "LAG %.1fMS", lag);
        else std::snprintf(l2, sizeof l2, "LAG %.0fMS", lag);
        std::snprintf(l3, sizeof l3, "%s %s", core_->param(pLofi) > 0.5f ? "LO-FI" : "CLEAN",
                      core_->param(pStereo) > 0.5f ? "WIDE" : "MONO");
        const char* idle[3] = {l1, l2, l3};
        const float loop = rd(dsp_->guiLoopLevel);
        const float db = 20.f * std::log10(loop + 1e-6f);
        drawReadout(c, idle, 3, "MAG", (db + 48.f) / 40.f, crtStyle_);
    }
};

} // namespace

gui::Editor* createKaleidoEditor(PluginCore* core, kal::Kaleido* dsp) { return new KaleidoEditor(core, dsp); }
void kaleidoEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
