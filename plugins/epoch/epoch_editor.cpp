// Epoch editor: case of polished layered stone, gold LED rings, ice-blue CRT with a small planet under a sun that the
// sound moves (epoch_scene.h). Layout: hero TONE with the ERA switch under it, then six columns of
// small knobs; the field under ECHO picks its note value.
#include "epoch_editor.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "epoch_engine.h"
#include "epoch_scene.h"

namespace {

using gui::Canvas;
using gui::mixColour;
namespace L = gui::layout;
int gTestShowKnob = -1;

const int CW = 400, CH = 270;
const uint32_t cCase = 0x1B2D32, cCaseHi = 0x3A5A64, cCaseLo = 0x13222A, cCaseDark = 0x081215, cInk = 0xCFE2E2;
const uint32_t cBezel = 0x0E191D, cBezelHi = 0x2C434B, cBezelLo = 0x04080A;
const uint32_t cGold = 0xE9B95C, cGoldDim = 0x7C5E2A;

// params (persistent indices, see epoch.cpp); pPatch = the preset selector
enum { pTone, pMotion, pAttack, pRelease, pDrive, pSub, pShimmer, pEcho, pSpace, pVolume, pPatch, pEra, pAir, pWidth, pDuck, pEchoTime };

// ---- layout: hero column, then six columns of small knobs
constexpr int kHeroX = 47, kHeroY = 168, kTopY = 141, kBottomY = 214;
constexpr int smallX(int col) { return 104 + 51 * col; }   // 0..5
constexpr gui::Rect kEra{20, 223, 74, 246};                 // two rows: CLASSIC, MODERN
constexpr int kEraSplit = 235;
constexpr gui::Rect kEchoTime{smallX(4) - 23, kTopY + 32, smallX(4) + 23, kTopY + 43};   // under the value of ECHO
constexpr gui::Rect kFossil{151, 254, 164, 266};

struct Group { const char* title; int x0, x1; };
const Group kGroups[] = {{"SOUND", 16, 180}, {"ENV", 181, 231}, {"SPACE", 232, 333}, {"OUTPUT", 334, 384}};

const epoch::ScenePalette kIce = {{0x030A12, 0x15334A, 0x3F7C9C, 0x86C8E4, 0xD2F4FF}, {0x030A12, 0x3A2A12, 0x8A6226, 0xE9B95C, 0xFFF0C4}, 0};
const epoch::ScenePalette kAmber = {{0x0C0602, 0x3C220A, 0x93601E, 0xDE9A3C, 0xFFE0A0}, {0x0C0602, 0x4A200A, 0xA8501C, 0xF28A3A, 0xFFF2D0}, 0};

// "VIBRATO + OPEN" -> "VIBRATO+OPEN"
void compact(char* d, size_t n, const char* s) {
    size_t k = 0;
    for (const char* p = s; *p && k + 1 < n; ++p) {
        if (*p == ' ' && (p[1] == '+' || (p > s && p[-1] == '+'))) continue;
        d[k++] = (char)std::toupper((unsigned char)*p);
    }
    d[k] = 0;
}

const char* landmarkTip(epoch::Landmark l) {
    using epoch::Landmark;
    switch (l) {
    case Landmark::Tree: return "The tree sways with MOTION.";
    case Landmark::Cathedral: return "One lit window per voice.";
    case Landmark::Bridge: return "The cables swing with the sound.";
    case Landmark::Ship: return "One lit cabin per voice, steam on every note.";
    case Landmark::Crater: return "Every hit lands here.";
    case Landmark::Rocket: return "The rocket leaves when the riser peaks.";
    case Landmark::Stairs: return "Climbs as long as you hold the note.";
    case Landmark::Monolith: return "Something in there is listening.";
    case Landmark::Dish: return "Dust falls with the highs.";
    case Landmark::Henge: return "Each stone is a step: its height is the accent, gold is now.";
    case Landmark::Clock: return "Every note moves the clock on.";
    default: return "The capstone floats on the bass.";
    }
}

class EpochEditor : public gui::Editor {
public:
    EpochEditor(PluginCore* core, epoch::Engine* eng) : Editor(core, CW, CH, 2), eng_(eng) {
        addKnob(pTone, kHeroX, kHeroY, gui::KnobSize::Hero);
        const int grid[6][2] = {{pDrive, pAir}, {pMotion, pSub}, {pAttack, pRelease}, {pShimmer, pSpace}, {pEcho, pDuck}, {pWidth, pVolume}};
        for (int c = 0; c < 6; ++c) {
            addKnob(grid[c][0], smallX(c), kTopY, gui::KnobSize::Small);
            addKnob(grid[c][1], smallX(c), kBottomY, gui::KnobSize::Small);
        }
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = 0x0A1416;
        style_.ringOn = cGold;
        style_.ringGlow = cGoldDim;
        style_.ringOff = 0x38545A;
        style_.shadow = 0x0F1C20;
        style_.lcdLo = cCaseLo;
        style_.lcdHi = cCaseHi;
        style_.pointer = 0xF4E8CC;
        style_.activeLabelBg = cGold;
        style_.activeLabel = 0x10181A;

        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;
        crtStyle_.corner = cCase;

        panel_.ink = cInk;
        panel_.inkHi = 0x0A1416;
        panel_.bracket = mixColour(cInk, cCase, 0.55f);
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = cCaseDark;
        panel_.accent = cGold;
        setPhosphor(false);

        scope_.resize(VW, VH);
        presetTip_[0] = "Loads the previous patch together with its knob settings.";
        presetTip_[1] = nameTip_;
        presetTip_[2] = "Loads the next patch together with its knob settings.";

        // test hook: show param k's readout (hover_ is a knob index, not a param)
        if (gTestShowKnob >= 0)
            for (size_t i = 0; i < knobs_.size(); ++i)
                if (knobs_[i].param == gTestShowKnob) { hover_ = (int)i; shown_ = gTestShowKnob; drag_ = -1; }
    }

protected:
    void paint(Canvas& c) override {
        const int pi = currentPreset();
        const bool modern = core_->param(pEra) >= 0.5f;
        const epoch::Patch& p = epoch::patch(pi, modern);
        if (!stepped_ || frame_ != lastFrame_) step(p, pi, modern);

        background(c, [this](Canvas& b) { drawCase(b); }, amber_ ? 1u : 0u);

        // ---- CRT
        drawHourglass(c);
        describePatch(p);
        drawPresets(c, crtStyle_);
        if (showScope_) drawScope(c);
        else scene_.draw(c, tap_, pal());
        drawStatus(c, p);

        // ---- panel
        drawKnobs(style_);
        drawEra(c, modern);
        drawEchoTime(c);

        // ---- bottom strip (the static part is in the background)
        const bool limiting = tap_.live && eng_->limitShown.load(std::memory_order_relaxed) < 0.97f;
        const gui::StripLed leds[] = {{"VOICE", pal().ice[4], voices_ > 0}, {"LIMIT", cGold, limiting}};
        gui::drawBottomStrip(c, "EPOCH", pluginDescriptor().version, nullptr, leds, 2, panel_);
    }

    const char* presetInfo(int p) const override {
        const epoch::Patch& q = epoch::patch(p);
        char w[32];
        compact(w, sizeof w, q.mwText);
        std::snprintf(info_, sizeof info_, "%s   WHEEL: %s", q.hint, w);
        return info_;
    }

    // fixed hour marks on the hero, and a gold mark outside every ring where the patch had the knob
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        const auto at = [&](float val, float r, int& x, int& y) {
            const float a = (225.0f - val * 270.0f) * 0.0174532925f;
            x = k.cx + (int)std::lround(r * std::cos(a)); y = k.cy - (int)std::lround(r * std::sin(a));
        };
        int x, y;
        if (k.size == gui::KnobSize::Hero) {
            for (int h = 0; h < 12; ++h) {
                const float a = (float)h * 0.5235988f;
                c.put(k.cx + (int)std::lround(12.5f * std::sin(a)), k.cy - (int)std::lround(12.5f * std::cos(a)), h % 3 ? cGoldDim : cGold);
            }
            gui::drawKnobPointer(c, k.cx, k.cy, g.ptr0, g.ptr1, v, 2.0f, style_.pointer);
        }
        at(core_->resetValue(k.param), (float)g.ring + 2.0f, x, y);
        c.put(x, y, 0xFFE9B8);
    }

private:
    static constexpr int VW = L::kDisplay.x1 - L::kDisplay.x0 + 1, VH = L::kDisplay.y1 - L::kDisplay.y0 + 1;

    epoch::Engine* eng_;
    gui::KnobStyle style_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    epoch::ScopeTap tap_;
    epoch::Scene scene_;
    gui::Phosphor scope_;
    bool stepped_ = false, showScope_ = false, amber_ = false;
    unsigned lastFrame_ = 0, glass_ = 0;
    int voices_ = 0, turn_ = 0;
    float scopePeak_ = 0, corr_ = 1;
    char nameTip_[256] = "", sceneTip_[320] = "", timeTip_[256] = "";
    mutable char info_[64] = "";

    const epoch::ScenePalette& pal() const { return amber_ ? kAmber : kIce; }

    void setPhosphor(bool amber) {
        amber_ = amber;
        const epoch::ScenePalette& p = pal();
        crtStyle_.screen = style_.lcdBg = p.ice[0];
        crtStyle_.faint = p.ice[1];
        crtStyle_.dim = p.ice[2];
        crtStyle_.mid = style_.lcdText = p.ice[3];
        crtStyle_.bright = style_.lcdActive = p.ice[4];
    }

    // ---------------------------------------------------------------- once per frame
    void step(const epoch::Patch& p, int index, bool modern) {
        tap_.step(*eng_, !stepped_);
        voices_ = eng_->voicesActive.load(std::memory_order_relaxed);
        epoch::Scene::In in;
        in.eng = eng_; in.patch = &p; in.index = index; in.frame = frame_; in.modern = modern; in.animated = animated();
        in.motion = core_->param(pMotion); in.shimmer = core_->param(pShimmer); in.echo = core_->param(pEcho); in.space = core_->param(pSpace);
        int mx, my;
        if (mouseAt(mx, my)) in.mouseX = (float)(mx - L::kDisplay.x0);
        scene_.step(in, tap_);
        stepScope();
        // the hourglass: on risers it is empty exactly at the peak, otherwise it runs for 20 s while something sounds
        if (turn_ > 0) --turn_;
        else if (voices_ > 0 && tap_.live && ++glass_ >= 600) { glass_ = 0; turn_ = animated() ? 5 : 0; }
        stepped_ = true;
        lastFrame_ = frame_;
    }

    void stepScope() {
        scope_.decay(0.84f);
        float pk = 0, lr = 0, ll = 1e-9f, rr = 1e-9f;
        const int from = epoch::ScopeTap::kFft - tap_.fresh;
        for (int i = from; i < epoch::ScopeTap::kFft; ++i) {
            const float l = tap_.l[i], r = tap_.r[i];
            pk = std::max(pk, std::max(std::fabs(l), std::fabs(r)));
            lr += l * r; ll += l * l; rr += r * r;
        }
        scopePeak_ = std::max(pk, scopePeak_ * 0.97f);
        if (pk > 1e-4f) corr_ = gui::approach(corr_, lr / std::sqrt(ll * rr), stepped_ ? 0.2f : 1.0f);
        const float gain = 0.62f / std::max(scopePeak_, 0.03f);
        for (int i = from; i < epoch::ScopeTap::kFft; ++i) {
            const float s = (tap_.r[i] - tap_.l[i]) * gain, m = (tap_.l[i] + tap_.r[i]) * gain;
            // the side axis is drawn three times as long as the mid axis, but the same for every patch, so widths compare
            const int x = VW / 2 + (int)std::lround(s * 45.0f), y = VH / 2 - (int)std::lround(m * 15.0f);
            if (y > 0 && y < VH - 1) scope_.plot(x, y, 150 + (i - from) * 100 / std::max(1, tap_.fresh));
        }
    }

    // ---------------------------------------------------------------- case
    void drawCase(Canvas& c) {
        // layered rock, one epoch on top of the other: every layer has its own shade and grain (plain, dots, dashes), and two
        // faults have shifted them against each other
        gui::Rng grain(0x57A7Au);
        for (int y = 0; y < CH; ++y)
            for (int x = 0; x < CW; ++x) {
                const float fx = (float)x, fy = (float)y;
                const int fault = (fx > 142.0f + fy * 0.35f ? 1 : 0) + (fx > 352.0f - fy * 0.28f ? 1 : 0);
                const bool crack = std::fabs(fx - 142.0f - fy * 0.35f) < 0.6f || std::fabs(fx - 352.0f + fy * 0.28f) < 0.6f;
                const float bend = fault == 1 ? 7.0f : fault == 2 ? -4.0f : 0.0f;
                const float v = (fy + bend + 0.07f * fx + 5.0f * std::sin(fx * 0.011f + 0.6f)) / 9.0f;
                const float w = v + 0.28f * std::sin(v * 2.1f);   // thick and thin layers
                const int layer = (int)std::floor(w);
                const float in = w - (float)layer;
                const uint32_t h = (uint32_t)(layer + 9) * 2654435761u;
                float a = ((float)((h >> 20) & 15u) / 15.0f - 0.5f) * 0.9f;
                if (in < 0.12f) a -= 0.30f;
                const int kind = (int)((h >> 9) % 4u), row = (int)(in * 9.0f);
                if (kind == 1 && row % 3 == 1 && (x + row * 2) % 5 == 0) a += 0.30f;
                if (kind == 2 && row == 4 && (x + layer * 3) % 9 < 5) a -= 0.28f;
                if (crack) a -= 0.35f;
                a += grain.bi() * 0.09f;
                c.put(x, y, a < 0 ? mixColour(cCase, cCaseLo, -a * 1.5f) : mixColour(cCase, cCaseHi, a * 0.55f));
            }
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, cCaseHi, cCaseLo);
        for (int k = 0; k < 4; ++k) screw(c, k & 1 ? 391 : 8, k & 2 ? 261 : 9, k);

        gui::drawCrtScreen(c, crtStyle_);
        gui::drawCrtHeader(c, "EPOCH", "CINEMATIC SYNTH", nullptr, crtStyle_);

        gui::drawSeparator(c, L::kSepTop, panel_);
        for (int i = 0; i < 4; ++i) {   // as gui::drawSections(), on the columns of this panel
            const Group& g = kGroups[i];
            const int cx = (g.x0 + g.x1 + 1) / 2, tw = Canvas::textW(g.title), tl = cx - tw / 2, tr = tl + tw - 1, y = L::kBracketY;
            if (tl - 4 > g.x0 + 3) { c.hline(g.x0 + 3, tl - 4, y, panel_.bracket); c.hline(tr + 4, g.x1 - 3, y, panel_.bracket); }
            c.vline(g.x0 + 3, y, y + 3, panel_.bracket);
            c.vline(g.x1 - 3, y, y + 3, panel_.bracket);
            c.text(tl + 1, L::kTitleY + 1, g.title, panel_.inkHi);
            c.text(tl, L::kTitleY, g.title, panel_.ink);
            if (i) { c.vline(g.x0 - 1, L::kPanelY0, L::kPanelY1, panel_.grooveLo); c.vline(g.x0, L::kPanelY0, L::kPanelY1, panel_.grooveHi); }
        }
        c.textEngraved((kEra.x0 + kEra.x1) / 2, kEra.y0 - 8, "ERA", style_.ink, style_.inkHi);
        drawFossil(c);
    }

    static void screw(Canvas& c, int x, int y, int turn) {
        c.disc(x, y, 4, 0x0A1416);
        c.disc(x, y, 3, 0x8A6C34);
        c.put(x - 1, y - 2, 0xF2D08A); c.put(x - 2, y - 1, 0xF2D08A); c.put(x, y - 3, 0xC79A4C);
        for (int k = -2; k <= 2; ++k) c.put(x + (turn == 1 ? k : turn == 2 ? 0 : k), y + (turn == 1 ? -k : turn == 2 ? k : turn ? k : 0), 0x2A1F0C);
    }

    // an ammonite in the stone
    void drawFossil(Canvas& c) const {
        static const char* const t[] = {"....-++++-....", "..-+#-##-#+-..", ".-+#-####-#+-.", ".+#-#+--+##-+.", "-+##+-++-+#++-", "-#-#-+##+-##-+", "-+##-+#-+-+#+-",
                                        ".+#-+--+--#-+.", ".-+##+--+##+-.", "..-+#-##-#+-.+", "....-+++++++-."};
        for (int j = 0; j < 11; ++j)
            for (int i = 0; t[j][i]; ++i) {
                const char ch = t[j][i];
                if (ch != '.') c.put(kFossil.x0 + i, kFossil.y0 + 1 + j, ch == '#' ? (amber_ ? 0xFFC978 : 0xB9A27A) : ch == '+' ? 0x75694F : 0x2C3634);
            }
    }

    // ---------------------------------------------------------------- CRT parts
    void describePatch(const epoch::Patch& p) {
        std::snprintf(nameTip_, sizeof nameTip_, "Click for the list of all patches, grouped by type. Loading one also sets its knobs; ERA stays. "
                      "A * after the number means something was changed. How to play this one: %s", p.hint);
    }

    void drawHourglass(Canvas& c) const {
        const int x = 94, y = 18, n = 5;   // 9 x 13, next to the name
        const uint32_t frame = crtStyle_.mid, sand = pal().gold[3];
        if (turn_ > 0) {                   // on its side while it is turned over
            c.vline(x - 2, y + 2, y + 10, frame); c.vline(x + 10, y + 2, y + 10, frame);
            for (int k = 0; k < 6; ++k) { const int h = 4 - std::min(k, 4); for (int s = -1; s <= 1; s += 2) { c.put(x - 1 + k, y + 6 + s * h, frame); c.put(x + 9 - k, y + 6 + s * h, frame); } }
            return;
        }
        const float r = scene_.riser();
        const float t = r >= 0 ? r : (float)glass_ / 600.0f;
        c.hline(x, x + 8, y, frame); c.hline(x, x + 8, y + 12, frame);
        for (int k = 0; k < n; ++k) {
            const int in = k;              // distance of the glass from the outer edge
            c.put(x + in, y + 1 + k, frame); c.put(x + 8 - in, y + 1 + k, frame);
            c.put(x + in, y + 11 - k, frame); c.put(x + 8 - in, y + 11 - k, frame);
            if ((float)k >= t * 4.4f && k < 4) c.hline(x + in + 1, x + 7 - in, y + 1 + k, sand);
            if ((float)k < t * 4.4f && k < 4) c.hline(x + in + 1, x + 7 - in, y + 11 - k, sand);
        }
        const bool runs = tap_.live && voices_ > 0 && t < 0.99f;
        c.put(x + 4, y + 6, runs && (frame_ % 4 < 2 || !animated()) ? pal().gold[4] : frame);
        if (runs) c.put(x + 4, y + 7 + (animated() ? (int)(frame_ / 2 % 3) : 0), sand);
    }

    void drawScope(Canvas& c) {
        const gui::Rect& r = L::kDisplay;
        const int cx = r.x0 + VW / 2, cy = r.y0 + VH / 2;
        for (int k = -56; k <= 56; k += 4) { const int q = (k < 0 ? -k : k) * 15 / 56; c.put(cx + k, cy - 15 + q, crtStyle_.faint); c.put(cx + k, cy + 15 - q, crtStyle_.faint); }
        c.vline(cx, r.y0 + 2, r.y1 - 6, crtStyle_.faint, 3);
        scope_.draw(c, r.x0, r.y0, crtStyle_);
        c.text(r.x0 + 1, r.y0 + 1, "L", crtStyle_.dim);
        c.textR(r.x1 - 1, r.y0 + 1, "R", crtStyle_.dim);
        // correlation: -1 (sides only) .. +1 (mono)
        c.hline(cx - 30, cx + 30, r.y1 - 1, crtStyle_.faint);
        for (int k = -1; k <= 1; ++k) c.vline(cx + 30 * k, r.y1 - 3, r.y1, crtStyle_.dim);
        const int at = cx + (int)std::lround(30.0f * std::max(-1.0f, std::min(1.0f, corr_)));
        c.fill(at - 1, r.y1 - 3, 3, 4, corr_ < -0.05f ? pal().gold[3] : crtStyle_.bright);
        c.textR(cx - 34, r.y1 - 6, "SIDE", crtStyle_.dim);
        c.text(cx + 35, r.y1 - 6, "MONO", crtStyle_.dim);
    }

    void drawStatus(Canvas& c, const epoch::Patch& p) {
        char hint[24], wheel[32], w[24], voices[24];
        std::snprintf(hint, sizeof hint, " %s", p.hint);
        compact(w, sizeof w, p.mwText);
        std::snprintf(wheel, sizeof wheel, " %s", w);
        std::snprintf(voices, sizeof voices, voices_ == 1 ? " %d VOICE" : " %d VOICES", voices_);
        const char* idle[3] = {hint, wheel, voices};
        const float db = 20.0f * std::log10((tap_.live ? eng_->outPeak.load(std::memory_order_relaxed) : 0.0f) + 1e-6f);
        drawReadout(c, idle, 3, "OUT", (db + 48.0f) / 48.0f, crtStyle_);
        if (readoutParam() >= 0) return;
        const int x = L::kReadout.x0 - 1;   // icons, 4 px wide
        const uint32_t d = crtStyle_.dim, b = pal().gold[3];
        // keys
        for (int k = 0; k < 2; ++k) { c.vline(x + 3 * k, 49, 55, d); c.vline(x + 3 * k + 1, 49, 55, k ? d : b); }
        // mod wheel
        c.vline(x, 60, 64, d); c.vline(x + 3, 60, 64, d); c.hline(x + 1, x + 2, 59, d); c.hline(x + 1, x + 2, 65, d); c.hline(x + 1, x + 2, 61, b);
        // voices: a stack of three, lit with them
        for (int k = 0; k < 3; ++k) c.hline(x, x + 3, 74 - 2 * k, voices_ > k * 2 ? b : d);
    }

    // ---------------------------------------------------------------- panel parts
    void drawEra(Canvas& c, bool modern) {
        int mx = -1, my = -1;
        const bool hot = drag_ < 0 && mouseAt(mx, my) && kEra.contains(mx, my);
        c.fill(kEra.x0, kEra.y0, kEra.x1 - kEra.x0 + 1, kEra.y1 - kEra.y0 + 1, pal().ice[0]);
        c.bevel(kEra.x0, kEra.y0, kEra.x1 - kEra.x0 + 1, kEra.y1 - kEra.y0 + 1, cCaseLo, cCaseHi);
        for (int k = 0; k < 2; ++k) {
            const bool on = modern == (k == 1), over = hot && (my >= kEraSplit) == (k == 1);
            const int y = k ? kEraSplit : kEra.y0 + 1;
            if (on) { c.fill(kEra.x0 + 1, y, kEra.x1 - kEra.x0 - 1, 11, cGold); c.hline(kEra.x0 + 1, kEra.x1 - 1, y, 0xFFE0A0); c.hline(kEra.x0 + 1, kEra.x1 - 1, y + 10, 0xA87F38); }
            c.textC((kEra.x0 + kEra.x1 + 1) / 2, y + 2, k ? "MODERN" : "CLASSIC", on ? 0x14181A : over ? crtStyle_.bright : crtStyle_.dim);
        }
    }

    void drawEchoTime(Canvas& c) {
        const gui::Rect& r = kEchoTime;
        int mx = -1, my = -1;
        const bool hot = drag_ < 0 && mouseAt(mx, my) && r.contains(mx, my);
        c.fill(r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, crtStyle_.screen);
        c.bevel(r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, cCaseLo, cCaseHi);
        char t[24];
        core_->formatParam(pEchoTime, core_->param(pEchoTime), t, sizeof t);
        c.textC((r.x0 + r.x1 + 1) / 2, r.y0 + 3, t, hot ? crtStyle_.bright : timeIndex() ? cGold : crtStyle_.dim);
        for (int s = 0; s < 2; ++s)
            for (int k = 0; k < 3; ++k) {
                const int x = s ? r.x1 - 3 - k : r.x0 + 3 + k;
                c.vline(x, r.y0 + 6 - k, r.y0 + 6 + k, hot && (mx > (r.x0 + r.x1) / 2) == (s == 1) ? cGold : crtStyle_.dim);
            }
    }

    int timeIndex() const { return (int)std::lround(core_->param(pEchoTime) * (float)(epoch::kNumEchoTimes - 1)); }

    void setParam(int i, float v) { core_->guiBegin(i); core_->guiSet(i, v); core_->guiEnd(i); }

    // ---------------------------------------------------------------- mouse
    bool clickableAt(int x, int y) override {
        return kEra.contains(x, y) || kEchoTime.contains(x, y) || L::kDisplay.contains(x, y) || kFossil.contains(x, y);
    }
    int controlAt(int x, int y) override { return kEra.contains(x, y) ? pEra : kEchoTime.contains(x, y) ? pEchoTime : -1; }
    // ERA: CLASSIC is the upper half, so the wheel goes up to it
    int entries(int param) const override { return param == pEra ? 2 : 0; }
    int entryOf(int param, float v) const override { return param == pEra ? (v < 0.5f ? 1 : 0) : Editor::entryOf(param, v); }
    float entryValue(int param, int entry) const override { return param == pEra ? (entry ? 0.0f : 1.0f) : Editor::entryValue(param, entry); }
    bool onClick(int x, int y, bool) override {
        if (kEra.contains(x, y)) {
            const float v = y >= kEraSplit ? 1.0f : 0.0f;
            if (v != (core_->param(pEra) >= 0.5f ? 1.0f : 0.0f)) setParam(pEra, v);
            return true;
        }
        if (kEchoTime.contains(x, y)) {
            const int n = epoch::kNumEchoTimes, k = (timeIndex() + (x > (kEchoTime.x0 + kEchoTime.x1) / 2 ? 1 : n - 1)) % n;
            setParam(pEchoTime, (float)k / (float)(n - 1));
            return true;
        }
        if (L::kDisplay.contains(x, y)) { showScope_ = !showScope_; return true; }
        if (kFossil.contains(x, y)) { setPhosphor(!amber_); return true; }
        return false;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        if (L::kDisplay.contains(x, y)) {
            if (showScope_) {
                title = "Stereo scope";
                text = "Mid goes up, the sides go left and right: a line is mono, a cloud is wide. The mark below is the correlation; left of the middle it gets thin in mono. Click for the planet.";
                return true;
            }
            title = "Planet";
            std::snprintf(sceneTip_, sizeof sceneTip_, "Sun: %s. Aurora: spectrum, left and right channel, bass in the middle. Moon: the limiter works. "
                          "Waves on the ground: notes and their echoes. %s Click for the stereo scope.",
                          scene_.riser() >= 0 ? "how far the riser is" : "level", landmarkTip(scene_.landmark()));
            text = sceneTip_;
            return true;
        }
        if (kEra.contains(x, y)) { title = "Era"; text = core_->info(pEra).help; return true; }
        if (kEchoTime.contains(x, y)) {
            title = "Echo time";
            const epoch::Patch& p = epoch::patch(currentPreset());
            const char* own = "its own time";
            for (int i = 1; i < epoch::kNumEchoTimes; ++i) if (std::fabs(epoch::echoTime(i).beats - p.echoBeats) < 0.01f) own = epoch::echoTime(i).name;
            const float sec = eng_->echoShownSec.load(std::memory_order_relaxed);
            const int n = std::snprintf(timeTip_, sizeof timeTip_, "Note value of the echo. Click right for the next one, left for the one before. PATCH = as designed, here %s.", own);
            if (sec > 0.001f && n > 0 && n < (int)sizeof timeTip_) std::snprintf(timeTip_ + n, sizeof timeTip_ - (size_t)n, " Now %.0f ms.", sec * 1000.0f);
            text = timeTip_;
            return true;
        }
        if (L::kReadout.contains(x, y)) {
            title = "Readout";
            text = "The knob you touch. Otherwise: how to play this patch, what the mod wheel does, voices, and the output level.";
            return true;
        }
        if (x >= 90 && x <= 106 && y >= 16 && y <= 32) {
            title = "Hourglass";
            text = "Runs while something sounds. On risers and swells it is empty exactly at the peak.";
            return true;
        }
        if (kFossil.contains(x, y)) { title = "Fossil"; text = "Very old. Older than blue screens."; return true; }
        if (y >= 254 && y <= 267) {
            if (x >= 288 && x <= 331) { title = "Voice"; text = "Lights while notes or their releases are sounding."; return true; }
            if (x >= 332 && x <= 382) { title = "Limit"; text = "Lights while the output limiter holds peaks under -0.5 dBFS. Turn VOLUME down if it stays on."; return true; }
        }
        return Editor::tooltipAt(x, y, title, text);
    }
};

} // namespace

gui::Editor* createEpochEditor(PluginCore* core, epoch::Engine* eng) { return new EpochEditor(core, eng); }
void epochEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
void epochEditorTestShowKnob(int k) { gTestShowKnob = k; }
