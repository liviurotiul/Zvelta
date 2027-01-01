// Octopussy editor: a rubber case with something living behind it, an amber CRT and magenta LED-ring knobs.
// The display is an octopus whose eight arms are the level of the two voices in the eight octaves from 20 Hz to
// 5 kHz (octopussy_creature.h). The shared layout, with DROP and two pads under the heroes.
// Formant, Attack, Glide, the old Gate scale and Quality stay hidden (automatable) parameters; the ADV LED lights
// when one of them holds a value the panel cannot show.
#include "octopussy_editor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "octopussy_creature.h"
#include "octopussy_dsp.h"
#include "octopussy_params.h"

namespace {

using gui::Canvas;
namespace L = gui::layout;
using namespace octo; // parameter indices (octopussy_params.h)

const int CW = 400, CH = 270;
const uint32_t cCase = 0x2F2A36, cCaseHi = 0x4A4354, cCaseLo = 0x1E1A24, cCaseDark = 0x141118, cInk = 0xD9CCEB;
const uint32_t cBezel = 0x17141B, cBezelHi = 0x3A3442, cBezelLo = 0x0B090D;
const uint32_t cScreen = 0x120A02, cAmb = 0xFFB43A, cAmbMid = 0xC07A10, cAmbDim = 0x6A400A, cAmbFaint = 0x2E1C05;
const uint32_t cMagenta = 0xFF4FD8, cRed = 0xFF3A4A;

const gui::Section kSections[] = {{"VOICES", 1, 3}, {"BITE", 4, 4}, {"NOTES", 5, 5}, {"OUTPUT", 6, 6}};

// 16x12 octopus of the logo
const char* const kSprite[12] = {
    ".....######.....", "...##########...", "..############..", "..###..##..###..",
    "..###..##..###..", "..############..", "...##########...", "..#.#.#..#.#.#..",
    ".#..#.#..#.#..#.", ".#.#..#..#..#.#.", "#..#.#....#.#..#", ".#...#....#...#.",
};

const int kHeroCy = 162; // 20 px above the usual hero row: makes room for DROP and the pads
// and 2 px left / 1 px right of their columns: with both levels up the two LED rings ran into one
const int kHeroX1 = L::colX(1) - 2, kHeroX2 = L::colX(2) + 1;

// Push pads for the two switches that are set once: smaller than a toolkit button, same behaviour.
struct Pad { int param; gui::Rect r; const char* label; };
const Pad kPads[2] = {{pStereo, {20, 231, 76, 246}, "STEREO"}, {pHq, {83, 231, 139, 246}, "HQ"}};

// DROP: a guitar neck with twelve frets, one per semitone. Lit up to the value, with the usual inlays.
constexpr gui::Rect kDropRow{20, 210, 139, 225}, kNeck{45, 210, 117, 225}, kDropLcd{119, 211, 139, 224};
constexpr int kFret = 6;
int fretAt(int x, int y) { // 1..12, 0 = not on the neck
    return kNeck.contains(x, y) ? std::min(12, std::max(1, (x - kNeck.x0 - 1) / kFret + 1)) : 0;
}

// bottom strip LEDs, right-aligned by the toolkit (labels of 3, 4, 4, 3 characters)
const gui::Rect kAdvLed{234, 253, 268, 268}, kPickLed{269, 253, 308, 268}, kGateLed{309, 253, 347, 268}, kOutLed{348, 253, 381, 268};

int panelParam(int x, int y) { // pad under the mouse, -1 = none
    for (int i = 0; i < 2; ++i) if (kPads[i].r.contains(x, y)) return i;
    return -1;
}

float toDb(float lin) { return 20.f * std::log10(lin + 1e-6f); }

class OctopussyEditor : public gui::Editor {
public:
    OctopussyEditor(PluginCore* core, const Octopussy* dsp) : Editor(core, CW, CH, 2), dsp_(dsp) {
        addKnob(pOct1, kHeroX1, kHeroCy, gui::KnobSize::Hero);
        addKnob(pOct2, kHeroX2, kHeroCy, gui::KnobSize::Hero);
        addPair(3, pTone, pLowCut);
        addPair(4, pPunch, pGrit);
        addKnob(pGateView, L::colX(5), L::kRowTop);
        addButton(pLegato, L::colX(5), L::kSmallBottom);
        addSmall(pDry, pOut);
        crt_ = L::kScreen;
        for (float& h : hold_) h = -120.f;
        lastOnset_ = dsp_->onsetCounter.load(std::memory_order_relaxed); // no flash just for opening the editor
        lastOvers_ = dsp_->overs.load(std::memory_order_relaxed);
        pet_.place(L::kDisplay);

        style_.ink = cInk;
        style_.inkHi = 0x0E0C11;
        style_.ringOn = cMagenta;
        style_.ringGlow = 0x7A2A6A;
        style_.ringOff = 0x4E4658;
        style_.shadow = 0x1A161E;
        style_.lcdBg = cScreen;
        style_.lcdText = cAmbMid;
        style_.lcdActive = cAmb;
        style_.lcdLo = cCaseLo;
        style_.lcdHi = cCaseHi;
        style_.activeLabelBg = cMagenta;
        style_.activeLabel = 0x1E1A24;

        crtStyle_.screen = cScreen;
        crtStyle_.bright = cAmb;
        crtStyle_.mid = cAmbMid;
        crtStyle_.dim = cAmbDim;
        crtStyle_.faint = cAmbFaint;
        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;
        crtStyle_.corner = cCase;

        panel_.ink = cInk;
        panel_.inkHi = 0x0E0C11;
        panel_.bracket = 0x847B90; // ink at ~50 % over the case
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = cCaseDark;
        panel_.accent = cMagenta;
    }

protected:
    void paint(Canvas& c) override {
        octopussyGuiFrame(core_); // panel views follow host automation of the raw params (and vice versa)
        const bool first = !painted_;
        if (first || frame_ != lastFrame_) { // while a knob is dragged there are more paints than frames
            advance(first);
            lastFrame_ = frame_;
            painted_ = true;
        }
        background(c, [this](Canvas& b) { drawCase(b); });

        const int sx = gui::drawCrtHeader(c, "OCTOPUSSY", drop() == 12 ? "OCTAVE DOWN" : "DROP TUNING", nullptr, crtStyle_);
        if (sx >= 0)
            for (int y = 0; y < 12; ++y)
                for (int x = 0; x < 16; ++x)
                    if (kSprite[y][x] == '#') c.put(sx + x, 19 + y, cAmb);
        drawPresets(c, crtStyle_);
        drawSea(c);
        pet_.draw(c, crtStyle_, cMagenta);
        drawStatus(c);

        drawControls(c);
        drawDrop(c);
        for (int i = 0; i < 2; ++i) drawPad(c, i);

        const bool adv = octopussyHiddenCustom(core_, nullptr, 0) > 0;
        const gui::StripLed leds[] = {{"ADV", cAmb, adv},
                                      {"PICK", cAmb, pick_ > 0},
                                      {"GATE", cAmb, shut_},
                                      {"OUT", over_ > 0 ? cRed : cMagenta, over_ > 0 || out_ > 0.001f}};
        gui::drawBottomStrip(c, "OCTOPUSSY", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            static const uint32_t stripes[4] = {0x7A3CFF, 0xB04CF0, 0xFF4FD8, 0xFF9A3C};
            for (int k = 0; k < 4; ++k) cv.fill(x + k * 5, y, 4, 9, stripes[k]);
        }, leds, 4, panel_);
        drawStowaway(c);
    }

    bool clickableAt(int x, int y) override { return panelParam(x, y) >= 0 || fretAt(x, y) > 0 || pet_.hit(x, y); }
    int controlAt(int x, int y) override { return kDropRow.contains(x, y) ? pDrop : -1; } // wheel and right-click

    bool onClick(int x, int y, bool) override {
        const int i = panelParam(x, y);
        if (i >= 0) {
            const int p = kPads[i].param;
            core_->guiBegin(p);
            core_->guiSet(p, core_->param(p) > 0.5f ? 0.f : 1.f);
            core_->guiEnd(p);
            return true;
        }
        if (const int fret = fretAt(x, y)) {
            core_->guiBegin(pDrop);
            core_->guiSet(pDrop, dropValue(fret));
            core_->guiEnd(pDrop);
            return true;
        }
        if (pet_.hit(x, y)) { pet_.poke(); return true; }
        return false;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        const int pad = panelParam(x, y);
        if (pad >= 0) {
            title = core_->info(kPads[pad].param).name;
            text = core_->info(kPads[pad].param).help;
            return true;
        }
        if (kDropRow.contains(x, y)) {
            title = core_->info(pDrop).name;
            text = core_->info(pDrop).help;
            return true;
        }
        if (L::kDisplay.contains(x, y)) {
            static const char* const kBand[8] = {"Arm 1: 20 to 40 Hz", "Arm 2: 40 to 80 Hz", "Arm 3: 80 to 160 Hz", "Arm 4: 160 to 320 Hz",
                                                 "Arm 5: 320 to 640 Hz", "Arm 6: 640 Hz to 1.3 kHz", "Arm 7: 1.3 to 2.5 kHz", "Arm 8: 2.5 to 5 kHz"};
            title = kBand[std::min(7, (x - L::kDisplay.x0) * 8 / (L::kDisplay.x1 - L::kDisplay.x0 + 1))];
            text = "Eight arms, eight octaves: each arm rises with the two voices in its range, after TONE, LOW CUT, GATE and "
                   "OUTPUT. Amber is the first voice, magenta the one an octave below it. The dots behind are your guitar, brighter with DRY.";
            return true;
        }
        if (L::kReadout.contains(x, y)) {
            title = "Readout";
            std::snprintf(tip_, sizeof tip_, "The strongest note of your guitar and where it goes, the level of both voices and of the input. The "
                          "magenta mark on IN is the GATE level. Engine: %s. Latency: 150 ms, your host evens it out.",
                          dsp_->runningHQ.load(std::memory_order_relaxed) ? "HQ" : "light");
            text = tip_;
            return true;
        }
        if (kAdvLed.contains(x, y)) {
            char list[160];
            if (octopussyHiddenCustom(core_, list, sizeof list) > 0)
                std::snprintf(tip_, sizeof tip_,
                              "Lit: a hidden setting (from an older set, automation or the host's parameter list) "
                              "has a value the panel can't show: %s. Moving the matching panel control, or loading a preset, resets it.", list);
            else
                std::snprintf(tip_, sizeof tip_,
                              "Lights when a hidden setting (Formant, the old Attack/Glide/Gate scales, Quality "
                              "Mix) has a value the panel can't show, e.g. in a set saved with v1.0.");
            title = "ADV";
            text = tip_;
            return true;
        }
        if (kPickLed.contains(x, y)) {
            title = "PICK";
            text = "Flashes with every note start the plugin found. If it misses many, put the plugin before the amp.";
            return true;
        }
        if (kGateLed.contains(x, y)) {
            title = "GATE";
            text = "Lit while the gate mutes the octave. If it goes on during your riffs, turn GATE down.";
            return true;
        }
        if (kOutLed.contains(x, y)) {
            title = "OUT";
            text = "Magenta: sound is going out. Red: the output went over 0 dBFS, turn OUTPUT down.";
            return true;
        }
        if (!Editor::tooltipAt(x, y, title, text)) return false;
        for (int o = 0; o < 2; ++o)
            if (title == core_->info(o ? pOct2 : pOct1).name) { voiceLabel(o, voice_, sizeof voice_); title = voice_; }
        return true;
    }

    const char* presetInfo(int p) const override { return octopussyPresetInfo(p); }

    // a sucker in the middle of the hero caps
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        if (k.size != gui::KnobSize::Hero) return;
        const uint32_t rim = k.param == pOct1 ? cAmb : cMagenta;
        const double a0 = (225.0 - v * 270.0) * 3.14159265 / 180.0;
        for (int i = 1; i < 8; ++i) { // eight suckers, the pointer is one of them
            const double a = a0 + i * 0.7853981634;
            const int x = k.cx + (int)std::lround(11.0 * std::cos(a)), y = k.cy - (int)std::lround(11.0 * std::sin(a));
            c.put(x, y, gui::mixColour(0x3A3A3A, rim, 0.55f));
            c.put(x + 1, y, gui::mixColour(0x2A2A2A, rim, 0.30f));
            c.put(x, y + 1, gui::mixColour(0x2A2A2A, rim, 0.30f));
            c.put(x + 1, y + 1, 0x202020);
        }
    }

private:
    const Octopussy* dsp_;
    gui::KnobStyle style_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    Creature pet_;
    Limb limb_;
    bool painted_ = false;
    unsigned lastFrame_ = 0;
    int lastOnset_ = 0, lastOvers_ = 0, lastSeq_ = 0, stale_ = 0;
    int pick_ = 0, over_ = 0;      // frames left
    bool shut_ = false;
    float in_ = 0, out_ = 0;       // linear levels
    float hold_[kSpecCols];        // input spectrum with a slow fall, dB
    float filter_[128] = {};       // TONE and LOW CUT, dB per display column
    float fTone_ = -1, fCut_ = -1;
    gui::LevelMeter m1_, m2_, mIn_;
    int note_ = -1, noteNew_ = -1, noteAge_ = 0; // MIDI number of the strongest partial
    float tap_ = 0;                // stowaway: taps along with the picks
    char tip_[480] = {}, voice_[24] = {};

    int drop() const { return dropSemis(core_->param(pDrop)); }
    // What a voice is called: by octaves as long as it is one, else by semitones.
    void voiceLabel(int o, char* b, size_t n) const {
        if (drop() == 12) std::snprintf(b, n, o ? "OCT -2" : "OCT -1");
        else std::snprintf(b, n, o ? "SUB -%d" : "DROP -%d", drop() + 12 * o);
    }

    // 0..1 for a level in dB at octave b. Guitars get weaker upwards: 5 dB per octave keep all arms busy.
    static float armLevel(float db, float b) { return gui::clamp01((db + 5.f * (b - 2.5f) + 62.f) / 46.f); }

    // everything that moves, once per frame
    void advance(bool first) {
        // no new spectrum for a while: the host has stopped, let the picture fall instead of freezing
        const int seq = dsp_->specSeq.load(std::memory_order_acquire);
        if (seq != lastSeq_ || first) { lastSeq_ = seq; stale_ = 0; }
        else if (stale_ < 1000) ++stale_;
        const bool live = stale_ <= 5;
        for (int k = 0; k < kSpecCols; ++k) {
            const float v = live ? dsp_->spectrum[k].load(std::memory_order_relaxed) : -120.f;
            hold_[k] = std::max(-120.f, v > hold_[k] ? v : hold_[k] - 1.5f);
        }
        in_ = live ? dsp_->inLevel.load(std::memory_order_relaxed) : in_ * 0.7f;
        out_ = live ? dsp_->outLevel.load(std::memory_order_relaxed) : out_ * 0.7f;

        Creature::In p;
        const float tone = core_->param(pTone), cut = core_->param(pLowCut);
        if (tone != fTone_ || cut != fCut_) { // second-order low-pass and high-pass
            fTone_ = tone;
            fCut_ = cut;
            const double ft = toneHz(tone), fc = lowCutHz(cut);
            for (int k = 0; k < 128; ++k) {
                const double f = 20.0 * std::pow(2.0, (k + 0.5) / 16.0);
                filter_[k] = (float)(-10.0 * std::log10(1.0 + std::pow(fc / f, 4.0)) - (ft > 0 ? 10.0 * std::log10(1.0 + std::pow(f / ft, 4.0)) : 0.0));
            }
        }
        const float gate = live ? dsp_->gateOpen.load(std::memory_order_relaxed) : 1.f;
        const float post = -12.f + 24.f * core_->param(pOut) + toDb(gate);
        const float g1 = toDb(core_->param(pOct1)) + post, g2 = toDb(core_->param(pOct2)) + post;
        float top1 = -200.f, top2 = -200.f;
        // input column (16 per octave) that a voice brings to column k
        const float shift = 16.f * (float)drop() / 12.f;
        const int whole = (int)shift;
        const float part = shift - (float)whole;
        auto moved = [&](int k) { return part > 0.f ? hold_[k + whole] + (hold_[k + whole + 1] - hold_[k + whole]) * part : hold_[k + whole]; };
        for (int b = 0; b < 8; ++b) {
            float v1 = -200.f, v2 = -200.f;
            for (int k = b * 16; k < b * 16 + 16; ++k) {
                v1 = std::max(v1, moved(k) + filter_[k]);
                v2 = std::max(v2, moved(k + 16) + filter_[k]);
            }
            v1 += g1;
            v2 += g2;
            const float p1 = std::pow(10.f, v1 * 0.1f), p2 = std::pow(10.f, v2 * 0.1f);
            p.level[b] = armLevel(10.f * std::log10(p1 + p2 + 1e-20f), (float)b);
            p.share2[b] = p2 / (p1 + p2 + 1e-20f);
            top1 = std::max(top1, v1);
            top2 = std::max(top2, v2);
        }
        m1_.push(meterLevel(top1)); // the scale of IN, without the tilt of the arms
        m2_.push(meterLevel(top2));
        mIn_.push(meterLevel(toDb(in_)));

        const int oc = dsp_->onsetCounter.load(std::memory_order_relaxed), ov = dsp_->overs.load(std::memory_order_relaxed);
        p.heard = oc != lastOnset_;
        lastOnset_ = oc;
        if (over_ > 0) --over_;
        p.over = ov != lastOvers_ && !first;
        if (p.over) over_ = 45;
        lastOvers_ = ov;
        shut_ = live && gate < 0.5f && core_->param(pOct1) + core_->param(pOct2) > 0.f;
        p.sleepy = in_ < 0.0005f;
        p.gate = p.sleepy ? 1.f : gate; // it hides from noise, not from silence
        p.punch = core_->param(pPunch);
        p.grit = core_->param(pGrit);
        p.legato = core_->param(pLegato) > 0.5f;
        p.stereo = core_->param(pStereo) > 0.5f;
        p.motion = animated();
        int mx, my;
        if (mouseAt(mx, my) && mx < CW - 4) { p.look = true; p.lookX = (float)mx; p.lookY = (float)my; }
        pet_.step(p, first);
        if (pick_ > 0) --pick_;
        if (pet_.struck()) { pick_ = 4; tap_ = 1.f; }
        else tap_ *= 0.80f;
        followNote(live ? dsp_->strongestHz.load(std::memory_order_relaxed) : 0.f);
    }

    static float meterLevel(float db) { return gui::clamp01((db + 80.f) / 80.f); }

    // shown once it has been the same for five frames; stays while the note rings out
    void followNote(float hz) {
        int n = -1;
        if (hz > 20.f && in_ > 0.001f) n = (int)std::lround(69.0 + 12.0 * std::log2((double)hz / 440.0));
        if (n != noteNew_) { noteNew_ = n; noteAge_ = 0; }
        else if (noteAge_ < 100) ++noteAge_;
        if (!painted_ || noteAge_ >= (n < 0 ? 12 : 4)) note_ = noteNew_;
    }
    static void pitchName(int n, char* b, size_t size) { // without the octave
        static const char* const kN[12] = {"C", "C\x01", "D", "D\x01", "E", "F", "F\x01", "G", "G\x01", "A", "A\x01", "B"};
        std::snprintf(b, size, "%s", kN[n % 12]);
    }
    static void noteName(int n, char* b, size_t size) {
        char p[4];
        if (n < 0) { std::snprintf(b, size, "--"); return; }
        pitchName(n, p, sizeof p);
        std::snprintf(b, size, "%s%d", p, n / 12 - 1);
    }

    // ---- CRT
    static int freqX(double hz) { return L::kDisplay.x0 + (int)std::lround(std::log2(hz / 20.0) / 8.0 * 236.0); }

    void drawSea(Canvas& c) {
        const gui::Rect& r = L::kDisplay;
        const int W = r.x1 - r.x0 + 1, H = r.y1 - r.y0 + 1;
        // the sea bed, and a little plankton
        for (int x = r.x0; x <= r.x1; ++x) {
            const int h = (int)(1.6 + 0.9 * std::sin(x * 0.11) + 0.6 * std::sin(x * 0.31 + 1.0));
            for (int k = 0; k < h; ++k) if (((x + k) & 1) == 0 || k == 0) c.put(x, r.y1 - k, k ? cAmbFaint : 0x4A2E08);
        }
        const float t = animated() ? (float)frame_ : 0.f;
        for (int i = 0; i < 14; ++i) {
            const float px = std::fmod((float)(i * 83 % 236) + t * (0.03f + 0.012f * (float)(i % 4)), 236.f);
            const float py = 3.f + (float)(i * 47 % 30) + 1.5f * std::sin(t * 0.02f + (float)i);
            c.put(r.x0 + (int)px, r.y0 + (int)py, cAmbFaint);
        }
        // the guitar: dotted columns, as bright as DRY lets it through
        const uint32_t guitar = gui::mixColour(0x6A420C, cAmb, core_->param(pDry) * 0.8f);
        for (int x = 0; x < W; ++x) {
            const float pos = ((float)x + 0.5f) * 128.f / (float)W - 0.5f;
            const int k = std::max(0, std::min(kSpecCols - 2, (int)std::floor(pos)));
            const float f = gui::clamp01(pos - (float)k), db = hold_[k] + (hold_[k + 1] - hold_[k]) * f;
            const int h = (int)std::lround(armLevel(db, pos / 16.f) * (float)(H - 3));
            for (int y = 2; y < h; y += 2) if (((x + (y >> 1)) & 1) == 0) c.put(r.x0 + x, r.y1 - y, guitar);
        }
        // TONE and LOW CUT show where they cut while you turn them
        const int p = readoutParam();
        if (p == pTone || p == pLowCut) {
            const double f = p == pTone ? toneHz(core_->param(pTone)) : lowCutHz(core_->param(pLowCut));
            const bool on = p == pTone ? f > 0 : core_->param(pLowCut) >= 0.005f;
            const int x = on ? freqX(f) : -1;
            if (x >= r.x0 && x <= r.x1) {
                c.vline(x, r.y0, r.y1, cMagenta, 2);
                for (int y = r.y0; y <= r.y1; ++y)
                    for (int xx = p == pTone ? x + 1 : r.x0; xx <= (p == pTone ? r.x1 : x - 1); ++xx)
                        if (((xx + y) & 3) == 0) c.put(xx, y, 0x5A2450);
            }
        }
    }

    void meterRow(Canvas& c, int y, const char* label, const gui::LevelMeter& m, uint32_t on, uint32_t peak, uint32_t off, uint32_t text) {
        c.text(L::kReadout.x0, y, label, text);
        m.draw(c, L::kReadout.x0 + 22, y + 1, 13, 5, 5, 1, on, peak, off);
    }
    void gateMark(Canvas& c, int x0, int w) {
        const float g = core_->param(pGateView);
        if (gateViewOff(g)) return;
        const int x = x0 + (int)std::lround(meterLevel((float)gateViewDb(g)) * (float)w);
        c.vline(x - 1, 79, 85, cScreen);
        c.vline(x + 1, 79, 85, cScreen);
        c.vline(x, 79, 85, cMagenta);
    }

    void drawStatus(Canvas& c) {
        const int X = L::kReadout.x0;
        int mx, my;
        const int pad = mouseAt(mx, my) ? panelParam(mx, my) : -1;
        if (pad >= 0) { // same look as the toolkit's readout of a knob
            char v[32];
            core_->displayText(kPads[pad].param, v, sizeof v);
            c.text(X, 49, kPads[pad].label, cAmbMid);
            c.text(X, 59, v, cAmb, 2);
            return;
        }
        if (mouseAt(mx, my) && drag_ < 0 && kDropRow.contains(mx, my)) { // and where the two usual tunings end up
            char v[32], e[16], d[16], to[48];
            core_->displayText(pDrop, v, sizeof v);
            c.text(X, 49, "DROP", cAmbMid);
            c.text(X, 59, v, cAmb, 2);
            pitchName(40 - drop(), e, sizeof e);
            pitchName(38 - drop(), d, sizeof d);
            std::snprintf(to, sizeof to, "E > %-2s  D > %s", e, d);
            c.text(X, 79, to, cAmbMid);
            return;
        }
        const int p = readoutParam();
        if (p >= 0) {
            drawReadout(c, nullptr, 0, nullptr, 0.f, crtStyle_);
            if (p == pOct1 || p == pOct2) {
                char v[24];
                voiceLabel(p == pOct2, v, sizeof v);
                c.fill(X, 49, 102, 7, cScreen);
                c.text(X, 49, v, cAmbMid);
            }
            if (p == pGateView) { // GATE: set it against the live input level
                c.fill(X, 79, 102, 8, cScreen);
                mIn_.draw(c, X, 80, 17, 5, 5, 1, cAmb, cAmbMid, cAmbFaint);
                gateMark(c, X, 101);
            }
            return;
        }
        // strongest note > where the voices put it
        char from[16], to[16];
        noteName(note_, from, sizeof from);
        c.text(X, 49, from, cAmbMid);
        if (note_ >= 0) {
            int x = X + 23;
            c.text(x, 49, ">", cAmbDim);
            x += 11;
            if (core_->param(pOct1) > 0.01f) { noteName(note_ - drop(), to, sizeof to); c.text(x, 49, to, cAmb); x += 24; }
            if (core_->param(pOct2) > 0.01f) { noteName(note_ - drop() - 12, to, sizeof to); c.text(x, 49, to, cMagenta); }
        }
        const bool octave = drop() == 12;
        meterRow(c, 59, octave ? "-1" : "DRP", m1_, cAmb, cAmbMid, cAmbFaint, cAmb);
        meterRow(c, 69, octave ? "-2" : "SUB", m2_, cMagenta, 0xA0308A, 0x32102C, cMagenta);
        meterRow(c, 79, "IN", mIn_, cAmbMid, cAmb, cAmbFaint, cAmbMid);
        gateMark(c, X + 22, 77);
    }

    // ---- case
    // Editor::drawKnobs() with one difference: the two heroes are named after what their voice does now
    void drawControls(Canvas& c) {
        char label[48], value[48];
        for (size_t i = 0; i < knobs_.size(); ++i) {
            const Knob& k = knobs_[i];
            if (k.param == pOct1 || k.param == pOct2) voiceLabel(k.param == pOct2, label, sizeof label);
            else {
                std::snprintf(label, sizeof label, "%s", core_->info(k.param).name);
                for (char* q = label; *q; ++q) if (*q >= 'a' && *q <= 'z') *q = (char)(*q - 32);
            }
            core_->displayText(k.param, value, sizeof value);
            const float v = k.size == gui::KnobSize::Button ? core_->param(k.param) : knobValue(i);
            gui::drawKnob(c, k.cx, k.cy, k.size, v, label, value, knobActive((int)i), knobStyle(i, style_));
            drawKnobCap(c, k, v);
        }
    }
    void drawDrop(Canvas& c) {
        int mx = -1, my = -1;
        const bool over = mouseAt(mx, my) && drag_ < 0 && kDropRow.contains(mx, my);
        const int n = drop(), hot = over ? fretAt(mx, my) : 0;
        if (over) {
            c.fill(kDropRow.x0 - 1, kDropRow.y0 + 3, 25, 9, style_.activeLabelBg);
            c.text(kDropRow.x0, kDropRow.y0 + 4, "DROP", style_.activeLabel);
        } else c.textEngraved(kDropRow.x0 + 11, kDropRow.y0 + 4, "DROP", cInk, style_.inkHi);
        const int w = kNeck.x1 - kNeck.x0 + 1, h = kNeck.y1 - kNeck.y0 + 1;
        c.fill(kNeck.x0, kNeck.y0, w, h, 0x241620); // rosewood under the shadow of the slot
        c.bevel(kNeck.x0, kNeck.y0, w, h, cCaseLo, cCaseHi);
        for (int f = 1; f <= 12; ++f) {
            const int x = kNeck.x0 + 1 + (f - 1) * kFret;
            const bool on = f <= n;
            const uint32_t led = f == n ? cMagenta : on ? 0x8A3078 : f == hot ? 0x6A5A72 : 0x3E3446;
            c.fill(x + 1, kNeck.y0 + 3, 3, 6, led);
            if (f == n) for (int k = 0; k < 6; ++k) { c.blend(x, kNeck.y0 + 3 + k, cMagenta, 0.35f); c.blend(x + 4, kNeck.y0 + 3 + k, cMagenta, 0.35f); }
            if (f < 12) c.vline(x + 5, kNeck.y0 + 1, kNeck.y1 - 1, 0x6E6474); // fret wire
            const uint32_t inlay = 0xC9BCD8;
            if (f == 3 || f == 5 || f == 7 || f == 9) c.put(x + 2, kNeck.y1 - 3, inlay);
            if (f == 12) { c.put(x + 1, kNeck.y1 - 3, inlay); c.put(x + 3, kNeck.y1 - 3, inlay); }
        }
        c.fill(kDropLcd.x0, kDropLcd.y0, kDropLcd.x1 - kDropLcd.x0 + 1, kDropLcd.y1 - kDropLcd.y0 + 1, cScreen);
        c.bevel(kDropLcd.x0, kDropLcd.y0, kDropLcd.x1 - kDropLcd.x0 + 1, kDropLcd.y1 - kDropLcd.y0 + 1, cCaseLo, cCaseHi);
        char v[16];
        std::snprintf(v, sizeof v, "-%d", n);
        c.textC((kDropLcd.x0 + kDropLcd.x1 + 1) / 2, kDropLcd.y0 + 3, v, over ? cAmb : cAmbMid);
    }
    void drawPad(Canvas& c, int i) {
        const Pad& d = kPads[i];
        int mx, my;
        const bool on = core_->param(d.param) > 0.5f, hot = mouseAt(mx, my) && drag_ < 0 && d.r.contains(mx, my);
        const int w = d.r.x1 - d.r.x0 + 1, h = d.r.y1 - d.r.y0 + 1, dy = on ? 1 : hot ? -1 : 0;
        c.fill(d.r.x0, d.r.y0, w, h, style_.shadow);
        c.bevel(d.r.x0, d.r.y0, w, h, cCaseLo, cCaseHi);
        const int x0 = d.r.x0 + 2, y0 = d.r.y0 + 2 + dy, cw = w - 4, ch = h - 5;
        c.fill(x0, y0, cw, ch, hot && !on ? 0x34343A : 0x2A2A2E);
        c.bevel(x0, y0, cw, ch, on ? 0x1A1A1E : hot ? 0x7C7C86 : 0x5A5A62, on ? 0x4A4A52 : 0x101014);
        const int lw = Canvas::textW(d.label), x = x0 + (cw - lw - 8) / 2;
        c.fill(x, y0 + 3, 4, 5, on ? cMagenta : 0x4E4658);
        if (on) for (int k = 0; k < 5; ++k) { c.blend(x - 1, y0 + 3 + k, cMagenta, 0.35f); c.blend(x + 4, y0 + 3 + k, cMagenta, 0.35f); }
        c.text(x + 8, y0 + 2, d.label, on || hot ? cInk : 0x9A90A8);
    }

    // rubber skin: light from above, pigment spots, and under each knob the rim of a sucker
    void drawCase(Canvas& c) {
        gui::Rng rng(8);
        for (int y = 0; y < CH; ++y)
            for (int x = 0; x < CW; ++x) {
                const float g = 1.f - (float)y / (float)CH;
                c.put(x, y, gui::mixColour(gui::mixColour(0x28232F, 0x37313F, g), 0x000000, rng.uni() * 0.045f));
            }
        for (int i = 0; i < 520; ++i) {
            const int x = (int)(rng.uni() * CW), y = 100 + (int)(rng.uni() * (CH - 100));
            if (y > 250 && x < 84) continue; // the zvelta mark stays on plain rubber
            const uint32_t col = rng.uni() < 0.5f ? 0x4A2E5C : 0x231D2A;
            const float a = 0.25f + 0.35f * rng.uni();
            c.blend(x, y, col, a);
            if (rng.uni() < 0.5f) { c.blend(x + 1, y, col, a); c.blend(x, y + 1, col, a * 0.6f); }
        }
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, cCaseHi, cCaseLo);
        gui::drawCrtScreen(c, crtStyle_);
        gui::drawSeparator(c, L::kSepTop, panel_);
        gui::drawSections(c, kSections, 4, panel_);
        for (const Knob& k : knobs_) {
            if (k.size == gui::KnobSize::Button) continue;
            const gui::KnobGeom& g = gui::knobGeom(k.size);
            const float r0 = (float)g.body, r1 = (float)g.ring - 1.5f;
            for (int y = -g.ring; y <= g.ring; ++y)
                for (int x = -g.ring; x <= g.ring; ++x) {
                    const float d = std::sqrt((float)(x * x + y * y));
                    if (d < r0 || d > r1) continue;
                    const float a = std::atan2((float)y, (float)x), light = 0.5f - 0.5f * ((float)x + (float)y) / (d * 1.4142f);
                    const float fold = std::cos(a * (k.size == gui::KnobSize::Hero ? 24.f : 18.f));
                    const float edge = (d - r0) / (r1 - r0);
                    uint32_t col = gui::mixColour(0x3A2546, 0x7C5590, gui::clamp01(light * 0.75f + 0.12f * fold + 0.1f - 0.25f * std::fabs(edge - 0.4f)));
                    c.blend(k.cx + x, k.cy + y, col, 0.85f);
                }
        }
    }

    // Somebody's arm holds the monitor from behind. It taps along with the picks.
    void drawStowaway(Canvas& c) {
        const float t = animated() ? (float)frame_ * 0.045f : 0.f, tap = animated() ? tap_ : 0.f;
        limb_.clear();
        const int n = 196;
        float x = 401.f, y = 235.f;
        for (int i = 0; i < n; ++i) {
            const float s = (float)i / (float)(n - 1);
            const float a = i < 124 ? 1.5708f + 0.16f * std::sin(s * 13.f + 0.6f) + (i < 14 ? 0.55f * (1.f - (float)i / 14.f) : 0.f) // up the edge
                          : 1.5708f + 1.62f * gui::easeInOut(((float)i - 124.f) / 24.f)                                           // over the bezel
                            + (i > 150 ? (0.10f * std::sin(t - (float)i * 0.12f) - 0.22f * tap) * ((float)i - 150.f) / 46.f : 0.f)
                            - (i > 176 ? ((float)i - 176.f) * 0.21f : 0.f);                                                       // curl
            limb_.add(x, y, 5.6f - 4.7f * std::pow(s, 1.25f));
            x += std::cos(a);
            y -= std::sin(a);
        }
        Limb::Look k;
        k.outline = 0x130E18;
        k.dark = 0x3B2150;
        k.body = 0x6B3F8E;
        k.light = 0xA877CC;
        k.sucker = 0xF0A8DA;
        limb_.paint(c, {0, 0, CW - 1, CH - 1}, k, -1.f);
    }
};

} // namespace

gui::Editor* createOctopussyEditor(PluginCore* core, const octo::Octopussy* dsp) { return new OctopussyEditor(core, dsp); }
void octopussyEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
