// SCALPEL editor: "surgical steel" - brushed stainless case, ice-blue phosphor, red accent.
// Pedal-style layout: one row of knobs on the plate, read left to right in signal order:
// CUT (TIGHT hero, LOW CUT over MID) -> PUSH (BOOST hero, DRIVE over BRIGHT) -> GATE -> STRING (TUNING).
// Everything that moves is driven by the engine: the CRT shows what is cut from the live signal and a heart monitor
// that beats with the picking; the tray above the knobs holds one instrument per section (scalpel = TIGHT,
// syringe = BOOST + DRIVE, clamp = gate, string = tuning + input). LEARN sets GATE and TUNING by listening.
#include "scalpel_editor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "dsp/fft.h"
#include "scalpel_dsp.h"

namespace {

using gui::Canvas;
using gui::mixColour;
namespace L = gui::layout;

const int CW = 400, CH = 270;
// palette
const uint32_t cSteel = 0xA9B0B6, cSteelMid = 0x8A9198, cSteelDark = 0x5E656C, cStreak = 0xC3C9CE;
const uint32_t cInk = 0x1E2226, cInkHi = 0xD4D9DD, cBracket = 0x4A5056;
const uint32_t cGrooveLo = 0x4C5258, cGrooveHi = 0xC0C6CB, cStripShadow = 0x3A3F44;
const uint32_t cBolt = 0x6E757C, cBoltSocket = 0x2A2E32;
const uint32_t cCapHi = 0xB8BEC3, cCapLo = 0x7D848A, cPointer = 0xE8ECEF;
const uint32_t cRingOff = 0x2B3238, cRingOn = 0x8FE3FF, cRingGlow = 0x3D7F99;
const uint32_t cLcdBg = 0x0B1418, cLcdText = 0x9FE8FF;
const uint32_t cScreen = 0x050C10, cPh = 0xD6F6FF, cPhMid = 0x86CDE6, cPhDim = 0x3C7488, cPhFaint = 0x173240;
const uint32_t cBezel = 0x3E4348, cBezelHi = 0x5B6167, cBezelLo = 0x25292D;
const uint32_t cAccent = 0xD8322E, cAmber = 0xFFB02E;
const uint32_t cCut = 0xF0504A, cCutMid = 0x8E2A2C, cCutDim = 0x4A181C;   // what is cut away, on dark ground
const uint32_t cTray = 0x12181C, cTrayHi = 0x1B2328;                      // instrument tray
const uint32_t cBronze = 0xD8B26A, cBronzeLo = 0x80602F;                  // wound string

enum { pTight, pBoost, pDrive, pGate, pBright, pTuning, pMid, pLowCut };

const gui::Section kSections[] = {{"CUT", 1, 2}, {"PUSH", 3, 4}, {"GATE", 5, 5}, {"STRING", 6, 6}};
const gui::Rect kGateLed{296, 253, 336, 268}, kAudioLed{337, 253, 381, 268};

// readout column while no knob is touched: heart monitor over the two level rows
const gui::Rect kPulse{L::kReadout.x0, 48, L::kReadout.x1, 70};
const int kPulseW = kPulse.x1 - kPulse.x0 + 1, kPulseBase = 63, kPulseUp = 13, kInY = 73, kOutY = 82;

// instrument tray: one bay above the hero / standard knob of each section
constexpr gui::Rect bay(int col) { return {L::colX(col) - 25, 115, L::colX(col) + 24, 135}; }
constexpr gui::Rect learnButton(int col) { return {L::colX(col) - 22, 222, L::colX(col) + 21, 235}; }
const gui::Rect kBlade = bay(1), kSyringe = bay(3), kClamp = bay(5), kString = bay(6);
const gui::Rect kLearnGate = learnButton(5), kLearnTuning = learnButton(6);

// display mapping: 30 Hz .. 10 kHz (log) across kDisplay, -18 .. +24 dB
const double kFMin = 30.0, kFMax = 10000.0, kDbMin = -18.0, kDbMax = 24.0;
const int kDispW = L::kDisplay.x1 - L::kDisplay.x0 + 1;

// spectrum: 78 bars of 2 px, 1 px apart
const int kFft = 4096, kBars = 78, kBarMax = 33;
const float kBarDbPerPx = 1.6f;

// scalpel in the header: flat handle with grip notches, bolster, blade with a curved belly and a fine point
const char* const kBladeRows[7] = {
    "                  ",
    "           -+##+  ",
    "-+-+-+-+-+######+ ",
    "++++++++++#######-",
    "-+-+-+-+-+######- ",
    "           -++-   ",
    "                  ",
};
const gui::Sprite kBladeSprite{kBladeRows, 18, 7};

// the one that cuts in the display, point at the bottom left
const char* const kTipRows[8] = {
    "       ++#",
    "      +#+-",
    "    .+#+- ",
    "   ##+-.  ",
    "  ###-    ",
    " ###-     ",
    " ##-      ",
    "#-        ",
};
// after a long silence behind a closed gate
const char* const kSkull[9] = {
    "  #####  ",
    " ####### ",
    "#########",
    "#  ###  #",
    "#  ###  #",
    "#### ####",
    " ####### ",
    "  # # #  ",
    "  # # #  ",
};

const char* const kPresetInfo[] = {
    "Clean and tight: the lows stay back, the picks hit hard.",
    "Tighter and brighter, gated: machine-like palm mutes.",
    "Mid push with a little grit for fast thrash rhythm.",
    "Keeps most of the weight. For slow, thick riffs.",
    "Drive squeezes the notes, so they ring on. Mids up.",
    "Light cut and sparkle for clean, percussive chords.",
    "Hard low cut, bright and gated. Thin alone, fits a mix.",
    "Huge mids into heavy drive: buzzsaw death metal.",
    "Mids scooped out, bright top: eighties thrash.",
    "Boom under the low string removed, body stays.",
    "The most drive and sustain of all styles.",
    "Full mids and boost: solos that cut through.",
    "For bass: grit on top, lows kept. Set TUNING to D1.",
    "Light push for an amp that is about to break up.",
};

uint32_t mix(uint32_t a, uint32_t b, double t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    auto ch = [&](int s) {
        const double x = ((a >> s) & 255) + (((b >> s) & 255) - (double)((a >> s) & 255)) * t;
        return (uint32_t)std::lround(x) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

float toDb(float x) { return 20.f * std::log10(x + 1e-9f); }

// cheap deterministic hash for the brushed streaks
uint32_t hash(uint32_t x) {
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return x;
}

class ScalpelEditor : public gui::Editor {
public:
    ScalpelEditor(PluginCore* core, scl::Engine* dsp) : Editor(core, CW, CH, 2), dsp_(dsp) {
        // columns of the shared grid in signal order
        addKnob(pTight, L::colX(1), L::kHeroY, gui::KnobSize::Hero);
        addPair(2, pLowCut, pMid);
        addKnob(pBoost, L::colX(3), L::kHeroY, gui::KnobSize::Hero);
        addPair(4, pDrive, -1);
        addButton(pBright, L::colX(4), L::kRowBottom);
        addKnob(pGate, L::colX(5), L::kHeroY, gui::KnobSize::Standard);
        addKnob(pTuning, L::colX(6), L::kHeroY, gui::KnobSize::Standard);
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = cInkHi;
        style_.ringOn = cRingOn;
        style_.ringGlow = cRingGlow;
        style_.ringOff = cRingOff;
        style_.shadow = cSteelDark;
        style_.lcdBg = cLcdBg;
        style_.lcdText = cLcdText;
        style_.lcdActive = cPh;
        style_.lcdLo = cSteelDark;
        style_.lcdHi = cStreak;
        style_.pointer = cPointer;
        style_.activeLabelBg = cInk;
        style_.activeLabel = cRingOn;

        crt_s_.screen = cScreen;
        crt_s_.bright = cPh;
        crt_s_.mid = cPhMid;
        crt_s_.dim = cPhDim;
        crt_s_.faint = cPhFaint;
        crt_s_.bezel = cBezel;
        crt_s_.bezelHi = cBezelHi;
        crt_s_.bezelLo = cBezelLo;
        crt_s_.corner = cSteel;

        panel_.ink = cInk;
        panel_.inkHi = cInkHi;
        panel_.bracket = cBracket;
        panel_.grooveLo = cGrooveLo;
        panel_.grooveHi = cGrooveHi;
        panel_.shadow = cStripShadow;
        panel_.accent = cAccent;

        presetTip_[1] = "Click for the list of styles. RHYTHM: tight boosts for riffs, LEAD: sustain for solos, "
                        "CLEAN: for clean and barely broken up amps, BASS: bite. Presets never change your Tuning.";

        fft_.init(kFft);
        spec_.resize((size_t)kFft);
        wave_.resize((size_t)kFft);
        window_.resize((size_t)kFft);
        for (int i = 0; i < kFft; ++i) window_[(size_t)i] = 0.5f - 0.5f * (float)std::cos(2.0 * 3.14159265358979 * i / kFft);
        heard_.resize((size_t)scl::Engine::kLearnSize);
        program_ = core->currentProgram();
    }
    ~ScalpelEditor() override { if (learn_ == Learn::Tuning) dsp_->learnStop(); }
    int beats = 0;                             // drawn so far

protected:
    const char* presetInfo(int p) const override {
        return p >= 0 && p < (int)(sizeof kPresetInfo / sizeof *kPresetInfo) ? kPresetInfo[p] : nullptr;
    }

    bool clickableAt(int x, int y) override {
        return kLearnGate.contains(x, y) || kLearnTuning.contains(x, y) || L::kDisplay.contains(x, y);
    }
    bool onClick(int x, int y, bool doubleClick) override {
        if (kLearnTuning.contains(x, y)) { if (!doubleClick) toggleLearn(Learn::Tuning); return true; }
        if (kLearnGate.contains(x, y)) { if (!doubleClick) toggleLearn(Learn::Gate); return true; }
        if (L::kDisplay.contains(x, y)) {      // cut here
            const float v = tightAt(fOfX(x), scl::tuningHz(scl::tuningIndex(core_->param(pTuning))));
            core_->guiBegin(pTight);
            core_->guiSet(pTight, v);
            core_->guiEnd(pTight);
            shown_ = pTight;
            slash_ = kSlashFrames;
            return true;
        }
        return false;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        auto tip = [&](const gui::Rect& r, const char* t, const char* s) {
            if (!r.contains(x, y)) return false;
            title = t;
            text = s;
            return true;
        };
        if (tip(L::kDisplay, "INTO AMP",
                "The line is the tone SCALPEL gives your guitar, the bars are what your amp gets right now. Red = cut away. "
                "The blade is where TIGHT starts to push: click anywhere to cut there. Dotted line: your lowest string.")) return true;
        if (readoutParam() < 0) {
            if (tip({L::kReadout.x0, L::kReadout.y0, L::kReadout.x1, kPulse.y1}, "PULSE",
                    "Heart monitor: a pick is a beat, as high as it hits your amp. Even beats = even picking or more DRIVE. "
                    "A red tip is over 0 dB. Flat and amber: the gate is muting.")) return true;
            if (tip({L::kReadout.x0, kPulse.y1 + 1, L::kReadout.x1, kOutY - 3}, "INPUT",
                    "Your guitar, 6 dB per segment, 0 dB at the right end. The gate opens at the red segment and closes 6 dB lower: "
                    "resting noise has to stay a full segment below the red one.")) return true;
            if (tip({L::kReadout.x0, kOutY - 2, L::kReadout.x1, L::kReadout.y1}, "OUTPUT",
                    "What your amp gets, 6 dB per segment. The last two segments are above 0 dB: more push, and fine for most amp "
                    "plugins. If yours crackles, use less BOOST.")) return true;
        }
        if (tip(kLearnTuning, "LEARN TUNING",
                "Click, mute the strings, then pluck the lowest one open and let it ring for a second: TUNING sets itself. "
                "One string, no chords. Click again to stop.")) return true;
        if (tip(kLearnGate, "LEARN GATE",
                "Click, then keep the strings muted for a moment: GATE is set just above the noise of your guitar. "
                "Click again to stop.")) return true;
        if (tip(kBlade, "SCALPEL", "The cut follows TIGHT. It glows when lows are being cut away.")) return true;
        if (tip(kSyringe, "SYRINGE", "The dose follows BOOST. The fluid turns from blue to amber while DRIVE squeezes your notes.")) return true;
        if (tip(kClamp, "CLAMP", "Open: the gate lets your guitar through. Shut and amber: it is muting. Grey: the gate is off.")) return true;
        if (tip(kString, "LOW STRING", "Your lowest string: it gets thicker with lower TUNING and swings with your playing.")) return true;
        if (tip(kGateLed, "GATE", "Lit while the gate is muting. Dark when the gate is open or off.")) return true;
        if (tip(kAudioLed, "AUDIO", "Lit while audio runs through the plugin. Dark: the host has stopped it.")) return true;
        return Editor::tooltipAt(x, y, title, text);
    }

    // brushed steel cap with a dark engraved pointer (the toolkit's light pointer tip stays on the skirt)
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        if (k.size == gui::KnobSize::Button) return;
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        const int idx = (int)(&k - &knobs_[0]);
        if (k.param == pTuning) {   // LCD text with a real sharp sign
            char t[16];
            tuningText(t, sizeof t);
            const gui::KnobStyle s = knobStyle((size_t)idx, style_);
            c.fill(k.cx - g.lcdW / 2 + 1, k.cy + g.lcdDy + 1, g.lcdW - 2, 11, s.lcdBg);
            c.textC(k.cx, k.cy + g.lcdDy + 3, t, knobActive(idx) ? s.lcdActive : s.lcdText);
        }
        const int R = g.cap - 1;
        for (int dy = -R; dy <= R; ++dy) {
            const uint32_t h = hash((uint32_t)(k.param * 977 + (dy + 40) * 131)) & 7;
            for (int dx = -R; dx <= R; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > R * R + R / 2) continue;
                uint32_t col = mixColour(cCapLo, cCapHi, 0.5f + 0.5f * (float)(-dx - dy) / ((float)R * 1.41421356f));
                if (h == 0) col = mixColour(col, cPointer, 0.35f);
                else if (h == 1) col = mixColour(col, cSteelDark, 0.25f);
                if (d2 > (R - 1) * (R - 1)) col = mixColour(col, cInk, 0.45f);
                c.put(k.cx + dx, k.cy + dy, col);
            }
        }
        gui::drawKnobPointer(c, k.cx, k.cy, 2.f, (float)R - 0.5f, v, 2.2f, cInk);
    }

    void paint(Canvas& c) override {
        const scl::Settings s = scalpelSettings(core_);
        updateCurve(s);
        step(s);
        const bool muting = dsp_->guiMuting.load(std::memory_order_relaxed);

        background(c, [this](Canvas& b) { drawPlate(b); }, s.bright ? 1u : 0u);

        // ---- CRT
        gui::drawCrtScreen(c, crt_s_);
        const int bx = gui::drawCrtHeader(c, "SCALPEL", "TIGHTENING BOOST", &kBladeSprite, crt_s_, 3);
        glint(c, bx);
        drawPresets(c, crt_s_);
        drawResponse(c, s, muting);
        drawStatus(c, s, muting);

        // ---- instrument tray and knobs
        drawScalpel(c);
        drawSyringe(c, s);
        drawClamp(c, s, muting);
        drawString(c, s);
        drawLearnButton(c, kLearnGate, Learn::Gate);
        drawLearnButton(c, kLearnTuning, Learn::Tuning);
        drawKnobs(style_);

        // ---- bottom strip
        const gui::StripLed leds[] = {{"GATE", cAmber, muting}, {"AUDIO", cRingOn, running_}};
        gui::drawBottomStrip(c, "SCALPEL", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            // scalpel glyph: knurled handle, bolster, curved blade with a red edge
            cv.fill(x, y + 3, 14, 3, cSteelDark);
            for (int k = 0; k < 14; k += 2) cv.put(x + k, y + 4, cInk);
            cv.fill(x + 14, y + 2, 2, 5, cInk);
            for (int k = 0; k < 13; ++k) {
                const int top = y + 2 + (k > 7 ? (k - 7) / 2 : 0) - (k < 4 ? 1 : 0);
                const int bot = y + 6 - (k > 9 ? (k - 9) : 0);
                if (bot >= top) cv.vline(x + 16 + k, top, bot, k > 10 ? cInkHi : cStreak);
                if (bot >= top) cv.put(x + 16 + k, bot, cAccent);
            }
        }, leds, 2, panel_);
    }

private:
    enum class Learn : uint8_t { Off, Tuning, Gate };
    static constexpr int kSlashFrames = 8, kHist = 8, kBeatShape = 9;
    static constexpr int kLull = 40, kAttack = 10;          // slices: 200 ms, of which the last 50 ms may be the attack
    static constexpr int kSameTimes = 7;                    // equal answers, 4 frames apart
    static constexpr float kPlayed = 0.004f;                // -48 dBFS: loud enough to be played on purpose

    scl::Engine* dsp_;
    gui::KnobStyle style_;
    gui::CrtStyle crt_s_;
    gui::PanelStyle panel_;

    // response curve, recomputed only when a shaping control changes
    scl::Settings cached_;
    bool haveCurve_ = false;
    float curveDb_[kDispW] = {};
    int curveY_[kDispW] = {};

    // ---- everything below moves in step(), once per frame
    bool started_ = false, running_ = false, fresh_ = false;
    unsigned at_ = 0;                          // frame of the last step
    uint32_t sliceAt_ = 0, tapAt_ = 0;
    int still_ = 1000;                         // frames without new audio
    int program_ = 0, slash_ = 0;
    float bladeX_ = -1.f;
    // levels
    scl::Engine::Slice hist_[kHist] = {};
    unsigned histN_ = 0;
    float inDb_ = -200.f, outDb_ = -200.f, key_ = 0.f, frameKey_ = 0.f;
    gui::LevelMeter inPeak_, outPeak_;
    float gate_ = 1.f, clip_ = 0.f, swing_ = 0.f, cutGlow_ = 0.f;
    // heart monitor: one column per 20 ms of audio
    struct Column { int8_t y0 = 0, y1 = 0; bool hot = false, muted = false; };
    Column pulse_[kPulseW];
    int head_ = 0, sub_ = 0, shape_ = kBeatShape, lastY_ = 0;
    float env_ = 0.f, colPeak_ = 0.f, beat_ = 0.f;  // env_ follows the input, the other two the output
    int sinceBeat_ = 1000, silent_ = 0;
    bool beatNow_ = false;
    // spectrum
    dsp::FFT fft_;
    std::vector<dsp::Cf> spec_;
    std::vector<float> wave_, window_;
    float bar_[kBars] = {}, cut_[kBars] = {};
    gui::Particles chips_{40}, drops_{16};
    gui::Rng rng_{0x5CA1};
    // LEARN
    Learn learn_ = Learn::Off;
    std::vector<float> heard_;
    int learnFrames_ = 0, heardLast_ = -1, heardTimes_ = 0, quietFrames_ = 0;
    float quietLo_ = 0.f, quietHi_ = 0.f;
    float keys_[kLull] = {};                   // key_ of the last 5 ms slices, oldest at keyN_ % kLull
    unsigned keyN_ = 0;
    bool ringing_ = false, heardAny_ = false;  // one note, struck after a rest, that nothing has disturbed yet
    int noteAge_ = 0, hint_ = 0;
    char say_[3][20] = {{0}, {0}, {0}};        // result: title, value (2x), detail
    bool sayBad_ = false;
    int sayFrames_ = 0;

    static int xOfF(double f) {
        const double t = std::log(f / kFMin) / std::log(kFMax / kFMin);
        return L::kDisplay.x0 + (int)std::lround(t * (L::kDisplay.x1 - L::kDisplay.x0));
    }
    static double fOfX(int x) {
        return kFMin * std::pow(kFMax / kFMin, (double)(x - L::kDisplay.x0) / (L::kDisplay.x1 - L::kDisplay.x0));
    }
    static int yOfDb(double db) {
        const double t = (db - kDbMin) / (kDbMax - kDbMin);
        int y = L::kDisplay.y1 - (int)std::lround(t * (L::kDisplay.y1 - L::kDisplay.y0 - 1));
        return std::max(L::kDisplay.y0 + 1, std::min(L::kDisplay.y1, y));
    }
    // inverse of scl::cornerHz()
    static float tightAt(double hz, double f0) {
        const double e = hz / std::pow(f0 / scl::kE2, scl::kTrackExp);
        const double t = e < 720.0 ? 0.5 * std::log(e / 100.0) / std::log(7.2)
                                   : 0.5 + 0.5 * std::log(e / 720.0) / std::log(1400.0 / 720.0);
        return (float)std::max(0.0, std::min(1.0, t));
    }
    void tuningText(char* t, size_t n) const {
        core_->displayText(pTuning, t, n);
        for (char* p = t; *p; ++p) if (*p == '#') *p = gui::kGlyphSharp;
    }

    // ------------------------------------------------------------ static picture
    void drawPlate(Canvas& c) {
        c.fill(0, 0, CW, CH, cSteel);
        // horizontal brushed streaks
        for (int y = 1; y < CH - 1; ++y) {
            const uint32_t h = hash((uint32_t)y * 2654435761u);
            int x = (int)(h % 60);
            while (x < CW) {
                const uint32_t hh = hash((uint32_t)(y * 4099 + x));
                const int len = 8 + (int)(hh % 40);
                const uint32_t col = (hh >> 8) & 1 ? cStreak : mix(cSteel, cSteelMid, 0.6);
                c.hline(x, std::min(CW - 2, x + len), y, col);
                x += len + 12 + (int)((hh >> 12) % 50);
            }
        }
        // BRIGHT is the theatre lamp: its light falls on the plate around the switch
        if (core_->param(pBright) > 0.5f) {
            const int lx = L::colX(4), ly = L::kRowBottom, R = 40;
            for (int y = ly - R; y <= std::min(ly + R, L::kSepBottom - 1); ++y)
                for (int x = L::colLeft(3); x <= L::colRight(4) - 1; ++x) {
                    const float d = std::sqrt((float)((x - lx) * (x - lx) + (y - ly) * (y - ly))) / (float)R;
                    if (d < 1.f) c.blend(x, y, 0xF2FBFF, 0.7f * (1.f - d));
                }
        }
        c.bevel(0, 0, CW, CH, cStreak, cSteelDark);
        c.bevel(1, 1, CW - 2, CH - 2, cStreak, cSteelMid);
        bolt(c, 8, 6);
        bolt(c, 391, 6);
        gui::drawSeparator(c, L::kSepTop, panel_);
        gui::drawSections(c, kSections, 4, panel_);
        for (int col : {1, 3, 5, 6}) {
            const gui::Rect r = bay(col);
            c.fill(r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, cTray);
            c.hline(r.x0 + 1, r.x1 - 1, r.y1 - 1, cTrayHi);
            c.hline(r.x0 + 1, r.x1 - 1, r.y1 - 2, cTrayHi, 2);
            c.bevel(r.x0 - 1, r.y0 - 1, r.x1 - r.x0 + 3, r.y1 - r.y0 + 3, cSteelDark, cStreak);
        }
        bolt(c, 24, 241);
        bolt(c, 375, 243);
    }

    static void bolt(Canvas& c, int cx, int cy) {
        // hexagonal bolt head, radius 4, with a hex socket
        c.disc(cx + 1, cy + 1, 4, cSteelDark);
        for (int dy = -4; dy <= 4; ++dy) {
            const int half = dy == -4 || dy == 4 ? 2 : dy == -3 || dy == 3 ? 3 : 4;
            for (int dx = -half; dx <= half; ++dx) {
                const double l = 0.5 + 0.5 * (-dx - dy) / 5.7;
                c.put(cx + dx, cy + dy, mix(cSteelDark, cStreak, l * 0.9 + 0.1 * (cBolt & 1)));
            }
        }
        c.fill(cx - 1, cy - 1, 3, 3, cBoltSocket);
        c.put(cx, cy - 2, cBoltSocket);
        c.put(cx, cy + 2, cBoltSocket);
    }

    // ------------------------------------------------------------ one frame of motion
    void updateCurve(const scl::Settings& s) {
        if (haveCurve_ && s.tight == cached_.tight && s.boost == cached_.boost && s.bright == cached_.bright &&
            s.tuning == cached_.tuning && s.mid == cached_.mid && s.lowCut == cached_.lowCut) return;
        for (int i = 0; i < kDispW; i += 2) curveDb_[i] = (float)scl::responseDb(s, fOfX(L::kDisplay.x0 + i), 48000.0);
        curveDb_[kDispW - 1] = (float)scl::responseDb(s, kFMax, 48000.0);
        for (int i = 1; i < kDispW - 1; i += 2) curveDb_[i] = 0.5f * (curveDb_[i - 1] + curveDb_[i + 1]);
        for (int i = 0; i < kDispW; ++i) curveY_[i] = yOfDb(curveDb_[i]);
        cached_ = s;
        haveCurve_ = true;
    }

    void step(const scl::Settings& s) {
        if (started_ && at_ == frame_) return;
        const int frames = started_ ? (int)std::min(frame_ - at_, 30u) : 1;
        at_ = frame_;

        // audio since the last frame, in slices of 5 ms; at the start the recent past, so the monitor is not empty
        const uint32_t pos = dsp_->slicePos();
        uint32_t todo = pos - sliceAt_;
        if (!started_ || todo > (uint32_t)scl::Engine::kSlices - 16) todo = std::min(pos, (uint32_t)scl::Engine::kSlices - 16);
        beatNow_ = false;
        frameKey_ = 0.f;
        for (uint32_t i = pos - todo; i != pos; ++i) slice(dsp_->slice(i), s);
        sliceAt_ = pos;
        fresh_ = todo > 0;
        if (fresh_) still_ = 0;
        else still_ += frames;
        running_ = still_ < 15 && pos != 0;
        if (!running_ && pos != 0) {           // the host has stopped: the monitor runs on, flat, and the levels fall
            const scl::Engine::Slice none{{0.f, 0.f}, {0.f, 0.f}, 0.f};
            for (int i = 0; i < 7 * frames; ++i) slice(none, s);
        }
        started_ = true;

        for (int f = 0; f < frames; ++f) {
            inPeak_.push((inDb_ + 78.f) / 78.f);
            outPeak_.push((outDb_ + 66.f) / 78.f);
            chips_.step(0.12f, 0.98f);
            drops_.step(0.05f, 0.99f);
        }
        spectrum(frames);

        // the instruments
        const float in01 = gui::clamp01((inDb_ + 54.f) / 48.f);
        gate_ = gui::approach(gate_, dsp_->guiGateGain.load(std::memory_order_relaxed), 0.5f);
        clip_ = gui::approach(clip_, running_ ? dsp_->guiClip.load(std::memory_order_relaxed) : 0.f, 0.4f);
        swing_ = std::max(in01, swing_ - 0.05f * (float)frames);
        float red = 0.f;
        for (int i = 0; i < kBars / 2; ++i) red = std::max(red, cut_[i]);
        cutGlow_ = gui::approach(cutGlow_, gui::clamp01(red / 8.f), 0.4f);
        const float bx = (float)xOfF(scl::cornerHz(s.tight, scl::tuningHz(s.tuning)));
        bladeX_ = bladeX_ < 0.f || !animated() ? bx : gui::approach(bladeX_, bx, 0.45f, 0.4f);
        slash_ = std::max(0, slash_ - frames);
        if (program_ != core_->currentProgram()) { program_ = core_->currentProgram(); slash_ = kSlashFrames; }
        if (beatNow_ && animated()) react();
        stepLearn(frames);
    }

    // 5 ms of audio: gate key, levels, beats, heart monitor
    void slice(const scl::Engine::Slice& a, const scl::Settings& s) {
        hist_[histN_++ % kHist] = a;
        // what the gate compares: half the peak-to-peak of the input over one period of the low string (a little more here)
        const int W = std::min((int)std::ceil(1.0 / (scl::tuningHz(s.tuning) * scl::Engine::kSliceSeconds)), kHist);
        key_ = 0.f;
        for (int ch = 0; ch < 2; ++ch) {
            float lo = 1e9f, hi = -1e9f;
            for (int i = 1; i <= W; ++i) {
                const scl::Engine::Slice& h = hist_[(histN_ - (unsigned)i) % kHist];
                lo = std::min(lo, h.lo[ch]);
                hi = std::max(hi, h.hi[ch]);
            }
            key_ = std::max(key_, 0.5f * (hi - lo));
        }
        frameKey_ = std::max(frameKey_, key_);
        keys_[keyN_++ % kLull] = key_;
        inDb_ = std::max(toDb(key_), std::max(inDb_ - 0.15f, -200.f));   // 30 dB per second
        outDb_ = std::max(toDb(a.out), std::max(outDb_ - 0.15f, -200.f));

        // a beat = the clean input jumps well above what still rings (DRIVE squeezes that jump out of the output)
        ++sinceBeat_;
        const float pick = std::max(std::max(std::fabs(a.lo[0]), std::fabs(a.hi[0])), std::max(std::fabs(a.lo[1]), std::fabs(a.hi[1])));
        const bool picked = pick > 0.006f + 1.45f * env_ && sinceBeat_ >= 9;   // the offset: hiss jumps too
        env_ = std::max(pick, env_ * 0.93f);
        if (picked) sinceBeat_ = 0;
        if (picked && a.out > 0.003f) { shape_ = 0; beat_ = 0.f; beatNow_ = true; ++beats; }
        if (learn_ == Learn::Tuning) watchNote();
        silent_ = a.out > 0.001f ? 0 : std::min(silent_ + 1, 1 << 20);
        colPeak_ = std::max(colPeak_, a.out);
        if (shape_ < 3) beat_ = std::max(beat_, a.out);
        if (++sub_ < 4) return;
        sub_ = 0;

        // one column: a P-QRS-T complex per beat; a ringing note trembles around the base line
        static const float kShape[kBeatShape] = {-0.14f, 1.f, -0.34f, 0.f, 0.05f, 0.15f, 0.19f, 0.10f, 0.f};
        Column& k = pulse_[head_];
        const float h = 0.2f + 0.8f * gui::clamp01((toDb(beat_) + 42.f) / 42.f);
        const float ring = gui::clamp01((toDb(colPeak_) + 42.f) / 42.f);
        float y = 0.f;
        if (shape_ < kBeatShape) y = kShape[shape_] * h * (float)kPulseUp;
        if (shape_ >= 3) y += (head_ & 1 ? 1.4f : -1.4f) * ring;
        k.y0 = (int8_t)lastY_;
        k.y1 = (int8_t)std::lround(y);
        k.hot = shape_ == 1 && beat_ > 1.f;
        k.muted = dsp_->guiMuting.load(std::memory_order_relaxed) && colPeak_ < 0.001f;
        lastY_ = k.y1;
        if (shape_ < kBeatShape) ++shape_;
        colPeak_ = 0.f;
        head_ = (head_ + 1) % kPulseW;
    }

    // output spectrum in bars; the cut (from the curve) goes on top of what is left
    void spectrum(int frames) {
        const uint32_t pos = dsp_->tapPos();
        const bool fresh = pos != tapAt_ && pos >= (uint32_t)kFft / 4;
        tapAt_ = pos;
        if (fresh) {
            dsp_->tapRead(wave_.data(), kFft);
            for (int i = 0; i < kFft; ++i) spec_[(size_t)i] = {wave_[(size_t)i] * window_[(size_t)i], 0.f};
            fft_.forward(spec_.data());
        }
        const double binHz = dsp_->tapRate() / kFft;
        const float ref = toDb((float)kFft * 0.25f);
        const float flat = (float)scl::boostDb(cached_.boost);
        auto power = [this](int k) { const dsp::Cf& z = spec_[(size_t)k]; return z.r * z.r + z.i * z.i; };
        for (int b = 0; b < kBars; ++b) {
            const int x = b * 3;
            float to = -100.f;
            if (fresh) {
                const double f0 = fOfX(L::kDisplay.x0 + x) / binHz, f1 = fOfX(L::kDisplay.x0 + x + 3) / binHz, m = 0.5 * (f0 + f1);
                const int i = (int)m;
                float p = power(i) + (float)(m - i) * (power(i + 1) - power(i));
                for (int k = (int)std::ceil(f0); k < f1; ++k) p = std::max(p, power(k));
                const float tilt = 1.3f * (float)(x - 118) / 28.f;         // +4.5 dB per octave: a guitar looks level
                to = (10.f * std::log10(p + 1e-20f) - ref + tilt * 1.6f + 55.f) / kBarDbPerPx;
            }
            const float cut = std::max(0.f, flat - curveDb_[std::min(x + 1, kDispW - 1)]) / kBarDbPerPx;
            const float whole = std::max(0.f, std::min((float)kBarMax, to + cut));   // without the cut
            to = std::max(0.f, std::min((float)kBarMax, to));
            const float fall = 1.6f * (float)frames;
            bar_[b] = std::max(to, bar_[b] - fall);
            cut_[b] = std::max(whole - to, std::min(cut_[b], std::max(0.f, cut_[b] - fall)));
        }
    }

    // a hard pick: chips fly off the cut, the syringe sprays
    void react() {
        const float hard = gui::clamp01((outDb_ + 24.f) / 24.f);
        if (hard <= 0.f) return;
        const gui::Rect& r = L::kDisplay;
        int n = (int)(1.f + 7.f * hard);
        for (int k = 0; k < kBars && n > 0; k += 1 + (int)(rng_.uni() * 5.f)) {
            if (cut_[k] < 2.f) continue;
            const float y = (float)r.y1 - bar_[k] - cut_[k];
            chips_.spawn({(float)(r.x0 + k * 3), y, rng_.range(-0.9f, 0.3f), rng_.range(-1.4f, -0.4f), rng_.range(10.f, 22.f), 0.f});
            --n;
        }
        for (int k = 0; k < (int)(4.f * hard); ++k)
            drops_.spawn({(float)kSyringe.x0 + 43.f, 125.f, rng_.range(0.4f, 1.1f), rng_.range(-0.5f, 0.2f), rng_.range(6.f, 12.f), 0.f});
    }

    // ------------------------------------------------------------ CRT
    // a glint runs along the blade in the title now and then
    void glint(Canvas& c, int x0) {
        if (x0 < 0 || !animated()) return;
        const int p = (int)(frame_ % 210u) - 180;
        if (p < 0) return;
        for (int y = 0; y < 7; ++y)
            for (int k = 0; k < 2; ++k) {
                const int x = p + 3 - y / 2 - k;
                if (x >= 0 && x < 18 && kBladeRows[y][x] != ' ') c.put(x0 + x, 21 + y, 0xFFFFFF);
            }
    }

    void drawResponse(Canvas& c, const scl::Settings& s, bool muting) {
        const gui::Rect& r = L::kDisplay;
        // 0 dB reference, decades
        c.hline(r.x0, r.x1, yOfDb(0.0), cPhFaint, 3);
        for (double f : {100.0, 1000.0}) c.vline(xOfF(f), r.y0 + 12, r.y1, cPhFaint, 4);
        // what the curve takes away from a plain boost
        const int flat = yOfDb(scl::boostDb(s.boost)), x2k = xOfF(2000.0);
        for (int x = r.x0; x < x2k; ++x)
            for (int y = flat; y < curveY_[x - r.x0]; ++y)
                if (((x + y) & 3) == 0) c.put(x, y, cCutDim);
        // live output; red = what was cut from it
        for (int b = 0; b < kBars; ++b) {
            const int x = r.x0 + b * 3, h = (int)std::lround(bar_[b]), k = (int)std::lround(cut_[b]);
            for (int i = 0; i < h; ++i) {
                const uint32_t col = i == h - 1 ? mixColour(cPhDim, cPhMid, 0.45f) : mixColour(cPhFaint, cPhDim, 0.3f + 0.6f * (float)i / (float)kBarMax);
                c.fill(x, r.y1 - i, 2, 1, col);
            }
            for (int i = h; i < h + k; ++i) c.fill(x, r.y1 - i, 2, 1, i == h + k - 1 ? cCut : cCutMid);
        }
        // low string
        const double f0 = scl::tuningHz(s.tuning);
        c.vline(xOfF(f0), r.y0 + 11, r.y1, cPhMid, 3);
        // curve
        const uint32_t col = muting ? cPhDim : cPh;
        int py = curveY_[0];
        for (int x = r.x0; x <= r.x1; ++x) {
            const int y = curveY_[x - r.x0];
            c.vline(x, std::min(py, y), std::max(py, y), col);
            py = y;
        }
        // the blade cuts where TIGHT sits
        const int bx = (int)std::lround(bladeX_), by = curveY_[std::max(0, std::min(kDispW - 1, bx - r.x0))];
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 10; ++x) {
                const char ch = kTipRows[y][x];
                const int yy = by - 8 + y;
                if (ch == ' ' || yy < r.y0) continue;
                c.put(bx + x, yy, ch == '#' ? cPh : ch == '+' ? cPhMid : ch == '-' ? cPhDim : cPhFaint);
            }
        c.fill(bx - 1, by - 1, 3, 3, cCut);
        chips_.draw(c, r, cCut, cCutDim);
        // a slash through the picture when a preset or the cut changes
        if (slash_ > 0 && animated()) {
            const float t = 1.f - (float)slash_ / kSlashFrames, fade = (float)slash_ / kSlashFrames;
            const float x1 = (float)r.x0 + 236.f * gui::easeOutCubic(t * 1.6f);
            for (float x = (float)r.x0; x <= std::min(x1, (float)r.x1); x += 1.f) {
                const int y = r.y1 - 2 - (int)((x - (float)r.x0) * 35.f / 236.f);
                c.blend((int)x, y, 0xFFFFFF, fade);
                c.blend((int)x, y + 1, cCut, fade * 0.8f);
            }
        }
        // label; under the mouse it reads the curve
        int mx, my;
        if (mouseAt(mx, my) && r.contains(mx, my)) {
            char t[32];
            const double f = fOfX(mx);
            if (f < 1000.0) std::snprintf(t, sizeof t, "%.0f HZ %+.1f DB", f, curveDb_[mx - r.x0]);
            else std::snprintf(t, sizeof t, "%.1f KHZ %+.1f DB", f / 1000.0, curveDb_[mx - r.x0]);
            c.vline(mx, r.y0 + 1, r.y1, cPhDim, 2);
            c.fill(mx - 1, curveY_[mx - r.x0] - 1, 3, 3, cPhMid);
            gui::drawPanelLabel(c, r, t, crt_s_);
        } else {
            gui::drawPanelLabel(c, r, "INTO AMP", crt_s_);
        }
    }

    void drawStatus(Canvas& c, const scl::Settings& s, bool muting) {
        const int X = L::kReadout.x0;
        if (learn_ != Learn::Off) { drawLearning(c); return; }
        if (sayFrames_ > 0) {
            c.text(X, 49, say_[0], cPhMid);
            if (sayBad_) c.text(X, 62, say_[1], cAmber);
            else c.text(X, 59, say_[1], cPh, 2);
            c.text(X, 79, say_[2], cPhMid);
            return;
        }
        if (readoutParam() >= 0) {
            drawReadout(c, nullptr, 0, nullptr, 0.f, crt_s_);
            if (readoutParam() == pTuning) {   // the toolkit drew the value 2x; redraw it with a sharp sign
                char t[16];
                tuningText(t, sizeof t);
                c.fill(X, 59, L::kReadout.x1 - X + 1, 15, cScreen);
                c.text(X, 59, t, cPh, 2);
            }
            return;
        }
        // ---- heart monitor
        for (int i = 0; i < kPulseW; ++i) {
            const int age = (head_ - 1 - i + 2 * kPulseW) % kPulseW;       // 0 = newest
            if (age > kPulseW - 7) continue;                               // the gap in front of the beam
            const Column& k = pulse_[i];
            const float t = (float)age / (float)(kPulseW - 7);
            const uint32_t young = k.muted ? cAmber : cPh, old = k.muted ? 0x5A3E10 : cPhDim;
            const uint32_t col = mixColour(young, old, std::sqrt(t));
            const int a = kPulseBase - std::max(k.y0, k.y1), b = kPulseBase - std::min(k.y0, k.y1);
            c.vline(kPulse.x0 + i, a, b, col);
            if (k.hot) c.vline(kPulse.x0 + i, a, a + 2, mixColour(0xFF5A50, cCutMid, t));
        }
        const int hx = kPulse.x0 + (head_ + kPulseW - 1) % kPulseW, hy = kPulseBase - lastY_;
        c.fill(hx, hy - 1, 2, 2, muting ? cAmber : 0xFFFFFF);
        // 8 s of silence behind a closed gate
        if (muting && silent_ > 1600) {
            const int sx = (kPulse.x0 + kPulse.x1) / 2 - 4;
            c.fill(sx - 2, 49, 13, 11, cScreen);
            for (int y = 0; y < 9; ++y)
                for (int x = 0; x < 9; ++x) if (kSkull[y][x] == '#') c.put(sx + x, 50 + y, 0x9A6A1C);
        }
        // ---- levels: 13 segments of 6 dB. IN ends at 0 dBFS, OUT at +12
        int thr = -1;
        if (scl::gateOn(s.gate)) thr = std::max(0, std::min(12, (int)std::floor((scl::gateThresholdDb(s.gate) + 78.0) / 6.0)));
        meterRow(c, kInY, "IN", (inDb_ + 78.f) / 6.f, inPeak_.peak, thr, 99);
        meterRow(c, kOutY, "OUT", (outDb_ + 66.f) / 6.f, outPeak_.peak, -1, 11);
    }

    void meterRow(Canvas& c, int y, const char* label, float lit, float peak, int mark, int hot) {
        const int X = L::kReadout.x0, pk = (int)std::ceil(peak * 13.f) - 1;
        c.text(X, y - 1, label, cPhDim);
        for (int k = 0; k < 13; ++k) {
            const bool on = (float)k < lit, isPeak = k == pk;
            uint32_t col = on ? cPh : isPeak ? cPhMid : cPhFaint;
            if (k >= hot) col = on ? cCut : isPeak ? cCutMid : cCutDim;
            if (k == mark) col = on ? 0xFF8A80 : cAccent;
            c.fill(X + 24 + 6 * k, y, 5, 5, col);
        }
    }

    // ------------------------------------------------------------ instruments
    void drawScalpel(Canvas& c) {
        const gui::Rect& r = kBlade;
        const float v = knobValue(0);
        const float tx = (float)r.x0 + 4.f + 20.f * v, ty = 129.f;
        // the skin, the cut so far
        c.hline(r.x0 + 2, r.x1 - 2, 130, 0x2C4550);
        const uint32_t red = mixColour(cCutMid, 0xFF6A60, cutGlow_);
        c.hline(r.x0 + 2, (int)tx, 130, red);
        if (cutGlow_ > 0.05f) c.hline(r.x0 + 3, (int)tx - 1, 131, mixColour(cTray, cCutMid, cutGlow_));
        // blade: widens from the point, curved belly
        for (int i = 0; i <= 11; ++i) {
            const float t = (float)i / 11.f, x = tx + (float)i, y = ty - 5.5f * t, w = 0.6f + 2.4f * (float)std::sqrt(t) - (i > 9 ? 0.8f : 0.f);
            c.lineAA(x, y - w * 0.5f, x, y + w * 0.5f, 1.f, i % 5 == 3 ? 0xFFFFFF : cInkHi);
            c.blend((int)x, (int)std::lround(y + w * 0.5f), cRingOn, 0.35f);
        }
        // handle
        const float hx = tx + 11.f, hy = ty - 5.6f;
        c.lineAA(hx, hy, hx + 12.f, hy - 6.f, 3.f, cCapLo);
        c.lineAA(hx, hy - 1.f, hx + 12.f, hy - 7.f, 1.f, cStreak);
        for (int k = 0; k < 4; ++k) c.put((int)(hx + 3.f + 2.f * (float)k), (int)std::lround(hy - 1.f - (float)k), cInk);
    }

    void drawSyringe(Canvas& c, const scl::Settings& s) {
        const gui::Rect& r = kSyringe;
        const float v = knobValue(3);
        const int bx0 = r.x0 + 13, bx1 = r.x0 + 35, y0 = 120, y1 = 130;
        const int stop = bx0 + 2 + (int)std::lround(v * 15.f), pad = stop - 14;
        // plunger
        c.fill(pad, 124, stop - pad, 3, cCapLo);
        c.hline(pad, stop - 1, 124, cStreak);
        c.vline(pad, 121, 129, cInkHi);
        c.vline(pad - 1, 121, 129, cCapLo);
        // fluid
        const float glow = scl::driveDb(s.drive) > 0.5 ? clip_ : 0.f;
        const uint32_t deep = mixColour(0x1C5C74, 0xA8480C, glow), light = mixColour(0x59BEDC, cAmber, glow);
        for (int x = stop + 2; x < bx1; ++x)
            for (int y = y0 + 1; y < y1; ++y) c.put(x, y, y == y0 + 2 ? light : mixColour(deep, light, y < y0 + 4 ? 0.5f : 0.f));
        if (animated() && swing_ > 0.05f)      // bubbles rise faster the harder it is driven
            for (int k = 0; k < 3; ++k) {
                const int x = stop + 3 + (int)((hash((uint32_t)k * 7u) + frame_ / 9u * 5u) % 23u);
                if (x < bx1 - 1) c.put(x, y1 - 2 - (int)((frame_ / 2u + (unsigned)k * 3u) % 8u), light);
            }
        c.fill(stop, y0 + 1, 2, y1 - y0 - 1, cInk);
        // glass, scale, needle
        c.hline(bx0, bx1, y0, cCapHi);
        c.hline(bx0, bx1, y1, cCapLo);
        c.vline(bx0, y0 - 2, y1 + 2, cCapHi);
        c.vline(bx1, y0, y1, cCapLo);
        for (int x = bx0 + 4; x < bx1; x += 4) c.vline(x, y1 - 2, y1 - 1, cCapLo);
        c.fill(bx1 + 1, 123, 2, 5, cStreak);
        c.hline(bx1 + 3, bx1 + 8, 125, cInkHi);
        drops_.draw(c, r, light, deep);
    }

    void drawClamp(Canvas& c, const scl::Settings& s, bool muting) {
        const gui::Rect& r = kClamp;
        const bool on = scl::gateOn(s.gate);
        const float open = on ? gate_ : 1.f;
        const uint32_t body = on ? cCapHi : 0x5B646B, edge = on ? 0xFFFFFF : 0x7C868D, lo = on ? cCapLo : 0x434B51;
        const float px = (float)r.x0 + 22.f, py = 125.f, j = 5.5f * open, h = 3.f + 2.f * open;
        // the signal between the jaws
        const uint32_t wire = mixColour(0x24404C, cRingOn, muting ? 0.f : swing_);
        c.hline((int)px + 5, r.x1 - 1, 125, muting ? cCutDim : wire);
        if (animated() && !muting && swing_ > 0.1f)
            for (int k = 0; k < 3; ++k) c.put((int)px + 6 + (int)((frame_ + (unsigned)k * 7u) % 20u), 125, 0xFFFFFF);
        for (int side = -1; side <= 1; side += 2) {
            const float d = (float)side;
            // handle with its ring, then the jaw; the two halves cross at the rivet
            c.lineAA((float)r.x0 + 9.f, py - d * h, px, py, 1.6f, lo);
            c.lineAA(px, py, px + 10.f, py + d * (j * 0.75f + 0.8f), 2.2f, body);
            c.lineAA(px + 10.f, py + d * (j * 0.75f + 0.8f), px + 21.f, py + d * (j + 0.8f), 1.5f, muting ? cAmber : body);
            c.put((int)px + 5, (int)std::lround(py + d * (j * 0.4f + 0.8f)), edge);
            const int cx = r.x0 + 6, cy = (int)std::lround(py - d * (h + 1.f));
            for (int y = -3; y <= 3; ++y)
                for (int x = -3; x <= 3; ++x) {
                    const int q = x * x + y * y;
                    if (q <= 11 && q >= 5) c.put(cx + x, cy + y, side < 0 ? lo : body);
                }
        }
        c.fill((int)px - 1, 124, 3, 3, edge);
        c.put((int)px, 125, cInk);
    }

    void drawString(Canvas& c, const scl::Settings& s) {
        const gui::Rect& r = kString;
        const int x0 = r.x0 + 6, x1 = r.x1 - 6, len = x1 - x0;
        const int thick = 1 + s.tuning / 5;    // E2 thin .. D1 fat
        const bool move = animated();
        const float a = 6.5f * swing_ * swing_, ph = (float)frame_;
        const float m1 = a * std::cos(ph * 2.05f), m2 = 0.35f * a * std::cos(ph * 3.4f + 1.f);
        for (int x = x0; x <= x1; ++x) {
            const float t = (float)(x - x0) / (float)len, s1 = std::sin(3.14159265f * t), s2 = std::sin(6.2831853f * t);
            if (a > 0.7f) {                    // the blur of its swing
                const int e = (int)std::lround(a * s1);
                for (int y = -e; y <= e; ++y) c.blend(x, 125 + y, cBronze, y == -e || y == e ? 0.4f : 0.14f);
            }
            const int y = 125 + (move ? (int)std::lround(m1 * s1 + m2 * s2) : 0) - (thick - 1) / 2;
            for (int k = 0; k < thick; ++k) {
                const bool wound = ((x + k) & 1) != 0;
                c.put(x, y + k, wound ? cBronze : mixColour(cBronze, cBronzeLo, thick > 1 ? 0.8f : 0.35f));
            }
        }
        // nut and peg
        c.fill(r.x0 + 3, 121, 3, 9, cCapLo);
        c.vline(r.x0 + 3, 121, 129, cStreak);
        c.fill(r.x1 - 5, 121, 3, 9, cCapLo);
        c.vline(r.x1 - 5, 121, 129, cStreak);
    }

    // ------------------------------------------------------------ LEARN
    void drawLearnButton(Canvas& c, const gui::Rect& r, Learn which) {
        const bool on = learn_ == which;
        int mx, my;
        const bool hot = mouseAt(mx, my) && r.contains(mx, my);
        const int w = r.x1 - r.x0 + 1, h = r.y1 - r.y0 + 1, d = on ? 1 : hot ? -1 : 0;
        c.fill(r.x0, r.y0, w, h, cSteelDark);
        c.bevel(r.x0, r.y0, w, h, cSteelDark, cStreak);
        c.fill(r.x0 + 1, r.y0 + 1 + d, w - 2, h - 3, hot ? 0x34343A : 0x2A2A2E);
        c.bevel(r.x0 + 1, r.y0 + 1 + d, w - 2, h - 3, on ? 0x1A1A1E : 0x5A5A62, on ? 0x4A4A52 : 0x101014);
        const bool lit = on && (frame_ / 8u) % 2u == 0u;
        c.fill(r.x0 + 4, r.y0 + 5 + d, 3, 3, lit ? cAmber : on ? 0x7A5416 : 0x6A4A18);
        c.text(r.x0 + 10, r.y0 + 3 + d, "LEARN", on ? cAmber : hot ? cPh : cLcdText);
    }

    // LEARN TUNING listens to a single note only: struck after a rest and then left alone. A riff would name the wrong string.
    void watchNote() {
        float before = 0.f;
        for (int i = 0; i < kLull - kAttack; ++i) before = std::max(before, keys_[(keyN_ + (unsigned)i) % kLull]);
        ++noteAge_;
        if (key_ > kPlayed && key_ > 6.f * before) {
            ringing_ = true;
            noteAge_ = heardTimes_ = hint_ = 0;
            heardLast_ = -1;
        } else if (key_ < kPlayed || (noteAge_ > kLull && key_ > 1.4f * before)) {
            ringing_ = false;
        }
        if (key_ > kPlayed) heardAny_ = true;
        if (key_ > kPlayed && !ringing_) hint_ = 45;
    }

    void toggleLearn(Learn which) {
        const Learn was = learn_;
        stopLearn();
        sayFrames_ = 0;
        if (was == which) return;
        learn_ = which;
        learnFrames_ = heardTimes_ = quietFrames_ = hint_ = 0;
        ringing_ = heardAny_ = false;
        heardLast_ = -1;
        if (which == Learn::Tuning) dsp_->learnStart();
    }
    void stopLearn() {
        if (learn_ == Learn::Tuning) dsp_->learnStop();
        learn_ = Learn::Off;
    }
    void say(bool bad, const char* title, const char* value, const char* detail) {
        std::snprintf(say_[0], sizeof say_[0], "%s", title);
        std::snprintf(say_[1], sizeof say_[1], "%s", value);
        std::snprintf(say_[2], sizeof say_[2], "%s", detail);
        sayBad_ = bad;
        sayFrames_ = 105;
        shown_ = -1;
        stopLearn();
    }
    // The change comes from a frame, not from a click, so it is entered into the undo list here.
    void learned(int p, float v) {
        gui::EditorSession::Step u;
        const int n = core_->numParams();
        auto all = [&](gui::EditorSession::State& st) {
            st.program = core_->currentProgram();
            st.v.resize((size_t)n);
            for (int i = 0; i < n; ++i) st.v[(size_t)i] = core_->param(i);
        };
        all(u.before);
        core_->guiBegin(p);
        core_->guiSet(p, v);
        core_->guiEnd(p);
        all(u.after);
        if (std::fabs(u.before.v[(size_t)p] - u.after.v[(size_t)p]) < 1e-6f) return;
        u.param = p;
        u.frame = frame_;
        const std::shared_ptr<gui::EditorSession> q = session();
        q->undo.resize(q->pos);
        if (q->undo.size() >= 64) q->undo.erase(q->undo.begin());
        q->undo.push_back(std::move(u));
        q->pos = q->undo.size();
    }

    void stepLearn(int frames) {
        sayFrames_ = std::max(0, sayFrames_ - frames);
        if (learn_ == Learn::Off) return;
        const int before = learnFrames_;
        learnFrames_ += frames;
        const char* title = learn_ == Learn::Tuning ? "LEARN TUNING" : "LEARN GATE";
        if (still_ > 60) { say(true, title, "NO AUDIO RUNNING", "START THE HOST"); return; }
        if (learn_ == Learn::Tuning) {
            if (learnFrames_ > 450) { say(true, title, heardAny_ ? "NO SINGLE NOTE" : "NO STRING HEARD", "TUNING UNCHANGED"); return; }
            hint_ = std::max(0, hint_ - frames);
            if (!ringing_) { heardTimes_ = 0; heardLast_ = -1; return; }
            if (learnFrames_ / 4 == before / 4) return;
            // the same string several times in a row
            const int n = dsp_->learnRead(heard_.data());
            double hz = 0.0;
            const int got = n >= scl::Engine::kLearnSize / 2 ? scl::detectTuning(heard_.data(), n, dsp_->learnRate(), &hz) : -1;
            heardTimes_ = got == -1 ? 0 : got == heardLast_ ? heardTimes_ + 1 : 1;
            heardLast_ = got;
            if (heardTimes_ < kSameTimes) return;
            const bool low = got == scl::kBelowTunings;      // a bass or a very low baritone: the lowest setting is the closest
            const int step = low ? scl::kNumTunings - 1 : got;
            learned(pTuning, (float)step / (float)(scl::kNumTunings - 1));
            char v[20], d[20];
            tuningText(v, sizeof v);
            const int cents = (int)std::lround(1200.0 * std::log2(hz / scl::tuningHz(step)));
            if (low) std::snprintf(d, sizeof d, "%.1f HZ: USE D1", hz);
            else std::snprintf(d, sizeof d, "%.1f HZ %+d CT", hz, std::max(-99, std::min(99, cents)));
            say(false, low ? "LOWER THAN D1" : "TUNING", v, d);
        } else {
            if (learnFrames_ > 300) { say(true, title, "TOO NOISY", "GATE UNCHANGED"); return; }
            if (learnFrames_ < 8) return;      // the click itself may be audible
            // steady noise for 1.2 s; a note that still decays (or a touched string) starts the count again
            const float k = std::max(frameKey_, 1e-6f);
            if (!fresh_) return;                   // no new slice in this frame
            if (quietFrames_ == 0) quietLo_ = quietHi_ = k;
            quietLo_ = std::min(quietLo_, k);
            quietHi_ = std::max(quietHi_, k);
            quietFrames_ += frames;
            const double thr = toDb(quietHi_) + 9.0;                       // closes 6 dB lower: 3 dB above the noise
            if (quietHi_ > 2.8f * quietLo_ || thr > -36.0) { quietFrames_ = 0; return; }
            if (quietFrames_ < 36) return;
            const double u = (std::max(-78.0, thr) + 78.0) / 42.0;
            learned(pGate, (float)(scl::kGateOffBelow + (1.0 - scl::kGateOffBelow) * u + 1e-4));
            char v[20], d[20];
            std::snprintf(v, sizeof v, "%.0f DB", scl::gateThresholdDb(core_->param(pGate)));
            std::snprintf(d, sizeof d, "NOISE %.0f DB", std::max(-99.0, (double)toDb(quietHi_)));
            say(false, "GATE", v, d);
        }
    }

    void drawLearning(Canvas& c) {
        const int X = L::kReadout.x0;
        float done;
        if (learn_ == Learn::Tuning) {
            c.text(X, 49, "LEARN TUNING", cPhMid);
            c.text(X, 59, hint_ > 0 ? "ONE STRING ONLY:" : "PLUCK THE LOWEST", hint_ > 0 ? cAmber : cPh);
            c.text(X, 68, hint_ > 0 ? "MUTE, THEN PLUCK" : "STRING, OPEN", hint_ > 0 ? cAmber : cPh);
            done = (float)heardTimes_ / (float)kSameTimes;
        } else {
            c.text(X, 49, "LEARN GATE", cPhMid);
            c.text(X, 59, "MUTE THE STRINGS", cPh);
            c.text(X, 68, "AND WAIT", cPh);
            done = (float)quietFrames_ / 36.f;
        }
        const int lit = (int)std::lround(gui::clamp01(done) * 17.f);
        for (int k = 0; k < 17; ++k) c.fill(X + 6 * k, 80, 5, 5, k < lit ? cAmber : cPhFaint);
    }
};

} // namespace

gui::Editor* createScalpelEditor(PluginCore* core, scl::Engine* dsp) { return new ScalpelEditor(core, dsp); }
int scalpelBeats(const gui::Editor* e) { return static_cast<const ScalpelEditor*>(e)->beats; }
void scalpelEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
