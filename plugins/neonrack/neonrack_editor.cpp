// NEON RACK editor: "Tokyo night rack". Black anodised case with silver rack ears, every section drawn as its own
// rack module (faceplate, seams, screws), cyan LED rings and LCDs, a pink neon tube under the CRT.
// The CRT is a window on a city at night, and everything in it is a reading:
//   skyline   = spectrum of the output, one building per band, louder = more lit windows
//   moon      = stereo width, thin crescent = mono, full = wide
//   billboard = the STYLE on air
//   signs     = the echoes on the beat; each one lights up when the echo of a note arrives
//   street    = the plate: dry road without reverb, reflections as long as the reverb rings
//   car       = song position
// A click on the skyline swaps it for the vector scope. All motion comes from the audio or from frame_.
#include "neonrack_editor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "dsp/fft.h"
#include "neonrack_dsp.h"

namespace {

using gui::Canvas;
using gui::addColour;
using gui::approach;
using gui::clamp01;
using gui::mixColour;
namespace L = gui::layout;

const int CW = 400, CH = 270;
// palette
const uint32_t cCase = 0x1B1C21, cCaseHi = 0x26272E, cCaseLo = 0x121317, cCaseDark = 0x0A0A0D;
const uint32_t cFace = 0x202128, cSeamHi = 0x34353E, cSeamLo = 0x0C0C10;
const uint32_t cEar = 0xB8BCC4, cEarHi = 0xE2E5EA, cEarLo = 0x80848C, cSlot = 0x2A2C31;
const uint32_t cInk = 0xE9E6EE, cBracket = 0x7E7C86;
const uint32_t cNeon = 0xFF4FA3, cHalo = 0x6A1F48;
const uint32_t cPh = 0xFF8AD0, cPhMid = 0xD9539F, cPhDim = 0x7A2B5C, cPhFaint = 0x351428, cScreen = 0x0B0710;
const uint32_t cCyan = 0x48E3F0, cCyanHi = 0xA8F6FF, cCyanGlow = 0x1C6A73, cRingOff = 0x3A3D47;
const uint32_t cAmber = 0xFFB84A, cRed = 0xFF3B3B;
const uint32_t cCap = 0xC9CDD4, cCapHi = 0xE8EBEF, cCapLo = 0x8E929A, cCapEdge = 0x5C6068;
// the city
const uint32_t cFar = 0x190E22, cWall = 0x1C0F22, cWallHi = 0x2E1834, cRoad = 0x0F0914;

enum { pSquash, pChorus, pSpace, pGlass, pEcho, pLine, pOutput, pStyle, pTime, pMode, pBloom, pRepeats };

const gui::Section kSections[] = {
    {"CHORUS", 1, 1}, {"TONE", 2, 2}, {"VOICE", 3, 3}, {"ECHO + REVERB", 4, 6}};
constexpr int kNumSections = 4;
constexpr int kOutPlateY = 177; // OUTPUT has its own small plate, cut out of the module above it
// bottom-strip LED groups (drawBottomStrip with 3 LEDs)
const gui::Rect kEchoLed{252, 253, 291, 268}, kLimitLed{292, 253, 335, 268}, kPowerLed{336, 253, 381, 268};
const gui::Rect kMeterStrip{327, 241, 373, 247};
const gui::Rect kCity{28, 48, 129, 87}, kBoard{130, 48, 147, 78}, kStreet{148, 48, 263, 87};
constexpr int kGround = 78;                 // kerb line; the road below it is kRoadRows high
constexpr int kRoadRows = 9;
constexpr double kPi = 3.14159265358979;

// ---- skyline: 14 buildings = 14 bands, 50 Hz .. 11 kHz
enum Roof : uint8_t { Flat, Mast, Tank, Step, Slope };
struct Building { int x, w, h; Roof roof; };
constexpr int kBands = 14;
const Building kBuildings[kBands] = {{29, 7, 19, Step},  {37, 7, 22, Mast},  {45, 5, 18, Flat}, {51, 9, 23, Tank}, {61, 7, 20, Flat},
                                     {69, 5, 24, Mast},  {75, 7, 19, Slope}, {83, 9, 21, Flat}, {93, 5, 17, Flat}, {99, 7, 15, Tank},
                                     {107, 5, 13, Flat}, {113, 5, 15, Step}, {119, 5, 12, Flat}, {125, 5, 10, Flat}};
constexpr int kMoonX = 116, kMoonY = 55, kMoonR = 5;

// ---- billboard icons, 13 x 9, one per STYLE: '#' pink, '+' cyan, '-' dim
const char* const kIcons[neon::kNumStyles][9] = {
    {".##.......##.", "#..#.....##..", "#..#...##....", ".####.##.....", "....+++......", ".####.##.....", "#..#...##....", "#..#.....##..", ".##.......##."}, // scissors
    {"....###......", "..###........", ".###......+..", ".##......+++.", ".##.......+..", ".###.....#...", ".####...##...", "..#######....", "....###......"}, // moon + star
    {"..##...##....", ".####.####...", ".#########.+.", ".#########+..", ".#########...", "..#######..+.", "...#####..+..", "....###......", ".....#......."}, // heart
    {"#####...+++++", "#...#...+...+", "#.#.#...+.+.+", "#...#...+...+", "#####...+++++", "#.#.#...+.+.+", "##.##...++.++", "#.#.#...+.+.+", "#####...+++++"}, // two speakers
    {"...###.+++...", "..#..++..+...", ".#...+.#..+..", ".#..+...#.+..", ".#..+...#.+..", ".#..+...#.+..", ".#...+.#..+..", "..#..++..+...", "...###.+++..."}, // two rings
    {".....#.......", ".....#.....+.", "....###...+++", "..#######..+.", "#############", "..#######....", ".+..###......", "+++..#.......", ".+...#......."}, // sparkle
    {".............", ".###########.", "############.", "#..##..##....", "...##..##....", "...##..##....", "..##...##..+.", "..##...###+..", ".##.....##..."}, // pi
    {"...#####.....", "..#.....#.+..", ".##.....##...", ".##.....##+..", "........##...", ".......##....", "......##.....", "....##.......", "..##........."}, // bass clef
};
struct StyleTip { const char* title; const char* text; };
const StyleTip kStyleTips[neon::kNumStyles] = {
    {"Style: Cutting", "On air: tight levelling that lets the pick through, a split chorus, a tiny bright room. For muted strums and funk."},
    {"Style: Night", "On air: medium compression, wide chorus, a dark ping-pong echo and a 1.8 s plate. For arpeggios and slow chords."},
    {"Style: Ballad", "On air: soft compression, slow chorus, a centred echo and a 2.4 s plate. For intros and quiet verses."},
    {"Style: Split", "On air: the plain two-speaker chorus, dry left and wet right, with a short plate."},
    {"Style: Fusion", "On air: fast, singing compression and the most echo feedback. For leads and bright chords."},
    {"Style: Anime", "On air: a fast shimmering chorus, ping-pong echo and the longest plate, 2.8 s."},
    {"Style: Math", "On air: light compression, little chorus, a bright modern plate. For tapping and busy arpeggios."},
    {"Style: Bass", "On air: firm compression, chorus only above 250 Hz, a small dark plate. For bass and very low tunings."},
};

constexpr const char* kPresetInfo[] = {
    "TIGHT FUNK STRUMS, LIGHT SPLIT CHORUS, SMALL PLATE",      "ARPEGGIOS AND 9TH CHORDS, WIDE, PING-PONG ECHO",
    "INTROS AND SLOW VERSES, LONG DARK PLATE",                 "THE BARE TWO-SPEAKER CHORUS, BEST ON HEADPHONES",
    "CUTTING FOR A RAW DI: LINE IS ON",                        "SINGLE-NOTE LEADS, SUSTAIN AND QUARTER ECHO",
    "BRIGHT COMPED CHORDS, 8TH-NOTE ECHO KEPT LOW",            "THE BREAK BEFORE THE HEAVY PART, FAST SHIMMER",
    "TAPPING AND BUSY ARPEGGIOS, NEARLY DRY",                  "ARPEGGIOS LIKE MATH CLEAN, WITH MORE DOTTED ECHO",
    "SLAP AND FINGER BASS, LOWS STAY DRY",                     "MELODIC BASS, CHORUS ONLY ABOVE THE LOWS",
    "TIGHT WIDE CLEAN BETWEEN LOW-TUNED RIFFS",                "SWELLING CLEAN WALLS, BLOOM AND REPEATS",
    "ALMOST ONLY SPACE: PLAY SLOW, LET IT RING",               "EVEN, BRIGHT TAPPING WITH A TRIO CHORUS",
    "DEEP THREE-VOICE CHORUS FOR BIG CHORDS",                  "SOFT BACKGROUND CHORDS, NO ECHO",
    "FAST ROTATING SPEAKER, TURN CHORUS DOWN TO SLOW IT",      "LOW TUNINGS: LOWS IN THE MIDDLE, THE REST WIDE",
    "GLASSY ARPEGGIO CASCADES, WIDE, DOTTED ECHO",
};

constexpr bool infoFits() { // the browser shows at most 56 characters
    for (const char* s : kPresetInfo) {
        int n = 0;
        while (s[n]) ++n;
        if (n > 56) return false;
    }
    return true;
}
static_assert(sizeof kPresetInfo / sizeof kPresetInfo[0] == 21 && infoFits(), "one short line per preset");

// ---- the cat on the billboard roof. '#' body, 'o' eye; the tail is drawn apart
const char* const kCatSit[7] = {"#...#", "##.##", "#o#o#", "#####", ".###.", "#####", "#####"};
const char* const kCatSleep[4] = {".#.#.....", ".####.###", "#########", ".########"};

unsigned hash(unsigned x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}
float toDb(float a) { return 20.f * std::log10(std::max(a, 1e-6f)); }
float load(const std::atomic<float>& a) { return a.load(std::memory_order_relaxed); }
float take(std::atomic<float>& a) { const float v = a.exchange(0.f, std::memory_order_relaxed); return std::isfinite(v) ? v : 4.f; }

class NeonRackEditor : public gui::Editor {
public:
    NeonRackEditor(PluginCore* core, neon::Rack* rack) : Editor(core, CW, CH, 2), rack_(rack) {
        addPair(1, pChorus, pMode);
        addPair(2, pSquash, pGlass);
        addKnob(pStyle, L::colX(3), L::kRowTop);
        addButton(pLine, L::colX(3), L::kSmallBottom);
        addKnob(pTime, L::colX(4), L::kRowTop);
        addButton(pEcho, L::colX(4), L::kSmallBottom);
        addPair(5, pRepeats, pBloom);
        addSmall(pSpace, pOutput);
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = cCaseDark;
        style_.ringOn = cCyan;
        style_.ringGlow = cCyanGlow;
        style_.ringOff = cRingOff;
        style_.shadow = cCaseDark;
        style_.lcdBg = 0x070A0E;
        style_.lcdText = cCyan;
        style_.lcdActive = cCyanHi;
        style_.lcdLo = cCaseDark;
        style_.lcdHi = cSeamHi;
        style_.pointer = 0xF4F4F8;
        style_.activeLabelBg = cNeon;
        style_.activeLabel = cCaseDark;
        asleep_ = style_; // a control that has no effect right now: its lights are turned down
        asleep_.ringOn = 0x2A6E78;
        asleep_.ringGlow = 0x26343C;
        asleep_.lcdText = 0x2F8C96;

        crtStyle_.screen = cScreen;
        crtStyle_.bright = cPh;
        crtStyle_.mid = cPhMid;
        crtStyle_.dim = cPhDim;
        crtStyle_.faint = cPhFaint;
        crtStyle_.bezel = 0x111216;
        crtStyle_.bezelHi = 0x2C2D35;
        crtStyle_.bezelLo = 0x060608;
        crtStyle_.corner = cCase;

        panel_.ink = cInk;
        panel_.inkHi = cCaseDark;
        panel_.bracket = cBracket;
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cSeamHi;
        panel_.shadow = cCaseDark;
        panel_.accent = cNeon;

        presetTip_[1] = "Click for the list of all presets: CITY POP, FUSION, ANIME, MODERN (Japanese math/emo clean), "
                        "BASS, METAL and WIDE. Use after a clean amp sim, or on the DI with LINE on.";

        fft_.init(kFft);
        for (int i = 0; i < kFft; ++i) win_[i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * i / kFft)) * (4.f / kFft); // full-scale sine = 1
        scope_.resize(kCity.x1 - kCity.x0 + 1, kCity.y1 - kCity.y0 + 1);
        lastClock_ = rack_->guiClockMs.load(std::memory_order_relaxed);
        // the engine holds its maxima until somebody looks: what was loud while the window was closed is over
        for (std::atomic<float>* a : {&rack_->guiPeakL, &rack_->guiPeakR, &rack_->guiInPeak, &rack_->guiWetPeak, &rack_->guiGr}) take(*a);
    }

protected:
    const char* presetInfo(int p) const override {
        return p >= 0 && p < (int)(sizeof kPresetInfo / sizeof kPresetInfo[0]) ? kPresetInfo[p] : nullptr;
    }

    bool clickableAt(int x, int y) override { return kCity.contains(x, y); }
    bool onClick(int x, int y, bool) override {
        if (!kCity.contains(x, y)) return false;
        rack_->guiCity.store(city() ? 0 : 1, std::memory_order_relaxed);
        scope_.clear();
        return true;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        if (kCity.contains(x, y)) {
            if (city()) {
                title = "Skyline";
                text = "What comes out: each building is a band, lows left, highs right, louder = more lit windows. The moon is "
                       "the stereo width: a thin crescent is mono. Click for the stereo scope.";
            } else {
                title = "L R";
                text = "Stereo picture of the output. A straight vertical line is mono; the chorus opens it. Click to go back "
                       "to the skyline.";
            }
            return true;
        }
        if (kBoard.contains(x, y)) {
            const StyleTip& t = kStyleTips[styleIdx()];
            title = t.title;
            text = t.text;
            return true;
        }
        if (kStreet.contains(x, y)) {
            title = "Echo street";
            text = "Each sign is an echo on the beat (road marks = 1/16) and lights up when it sounds. The road gets wet with "
                   "the reverb. The car is the song position.";
            return true;
        }
        if (L::kReadout.contains(x, y)) {
            title = "Readout";
            text = "Echo time (/2 = halved, longer than 1.5 s does not fit), tempo (NO SYNC = the host sends none), the chorus "
                   "type. GR: how much the compressor holds down, 1 dB per segment.";
            return true;
        }
        if (kMeterStrip.contains(x, y)) {
            title = "Output meter";
            text = "Output level, left on top, right below. 3 dB per segment, the pink ones start at -6 dB.";
            return true;
        }
        if (kEchoLed.contains(x, y)) {
            title = "Echo";
            text = "Flashes at the echo time while an echo can be heard: ECHO on, and SPACE or REPEATS up.";
            return true;
        }
        if (kLimitLed.contains(x, y)) {
            title = "Limit";
            text = "The output went over -1 dB and the safety limiter rounded it off. Turn OUTPUT down if it stays on.";
            return true;
        }
        if (kPowerLed.contains(x, y)) {
            title = "Power";
            text = "Lit while the plugin is running.";
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }

    // brushed silver caps with a dark pointer (white where it runs over the skirt); SQUASH heats up with the compression
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        if (k.size == gui::KnobSize::Button) return;
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        const int R = g.cap;
        const float heat = k.param == pSquash ? clamp01(gr_ / 12.f) : 0.f;
        for (int dy = -R; dy <= R; ++dy) {
            const bool brush = (hash((unsigned)(k.cx * 31 + dy + 1000)) & 7) == 0;
            for (int dx = -R; dx <= R; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > R * R + R / 2) continue;
                const int l = -dx - dy; // light from the top left
                uint32_t col = l > R / 2 ? cCapHi : l < -R / 2 ? cCapLo : cCap;
                if (brush) col = mixColour(col, cCapLo, 0.25f);
                if (heat > 0.f) col = mixColour(col, d2 > R * R / 3 ? 0xFF7A2A : cAmber, heat * (0.25f + 0.5f * (float)d2 / (float)(R * R)));
                if (d2 > (R - 1) * (R - 1) + R / 2) col = heat > 0.f ? mixColour(cCapEdge, 0xC04A18, heat) : cCapEdge;
                c.put(k.cx + dx, k.cy + dy, col);
            }
        }
        gui::drawKnobPointer(c, k.cx, k.cy, g.ptr0, (float)R - 1.f, v, 2.f, 0x15161A);
        gui::drawKnobPointer(c, k.cx, k.cy, (float)R, g.ptr1, v, 2.f, 0xF4F4F8);
    }

    void paint(Canvas& c) override {
        if (!started_ || frame_ != lastFrame_) advance();
        background(c, [this](Canvas& b) {
            drawCase(b);
            gui::drawCrtScreen(b, crtStyle_);
            gui::drawSeparator(b, L::kSepTop, panel_);
            drawModules(b);
        });

        // ---- CRT
        const int sx = gui::drawCrtHeader(c, "NEON RACK", "CLEAN FX RACK", nullptr, crtStyle_);
        if (sx >= 0 && sx + 24 <= L::kTitle.x1) drawSign(c, sx, 18);
        drawPresets(c, crtStyle_);
        drawCity(c);
        drawStatus(c);

        // ---- the tube lights the bezel above and the modules below, so it comes before their print
        drawTube(c);
        gui::drawSections(c, kSections, kNumSections, panel_);
        drawControls(c);
        drawMeterStrip(c);

        const gui::StripLed leds[] = {{"ECHO", cCyan, echoHeard() && load(rack_->guiEchoPhase) < 0.18f},
                                      {"LIMIT", cAmber, limit_ > 0},
                                      {"POWER", cRed, true}};
        gui::drawBottomStrip(c, "NEON RACK", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            // two-tube neon chip: pink over cyan
            cv.fill(x, y, 30, 9, 0x0B0C10);
            cv.bevel(x, y, 30, 9, cSeamHi, cCaseDark);
            cv.hline(x + 3, x + 26, y + 3, cNeon);
            cv.hline(x + 4, x + 25, y + 2, cHalo);
            cv.hline(x + 3, x + 26, y + 6, cCyan);
            cv.hline(x + 4, x + 25, y + 7, cCyanGlow);
        }, leds, 3, panel_);
    }

private:
    static constexpr int kFft = 1024;
    static constexpr int kW = 236;      // width of the picture (x 28..263)
    static constexpr int kHits = 12;
    struct Hit { float t = -1e9f, amp = 0.f; };

    neon::Rack* rack_;
    gui::KnobStyle style_, asleep_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;

    // ---- everything below moves in advance(), once per frame
    bool started_ = false;
    unsigned lastFrame_ = 0;
    uint32_t lastClock_ = 0;
    float now_ = 0.f;                   // ms of audio since the editor opened
    int still_ = 0;                     // frames without audio
    float l_[kFft] = {}, r_[kFft] = {}, win_[kFft];
    dsp::FFT fft_;
    dsp::Cf z_[kFft];
    float band_[kBands] = {}, top_[kBands] = {}; // lit share of each building, and its slowly falling peak
    float width_ = 0.f, loud_ = 0.f, wet_ = 0.f, in_ = 0.f, inEnv_ = 0.f, gr_ = 0.f, outL_ = 0.f, outR_ = 0.f;
    float flash_ = 0.f, startle_ = 0.f, boardGlow_ = 0.f, bright_ = 0.f, lfo_ = 0.f;
    int limit_ = 0, quiet_ = 1000, sinceHit_ = 1000, style0_ = -1, styleSince_ = 1000;
    Hit hits_[kHits];
    int hitW_ = 0;
    uint32_t puddle_[kRoadRows][kW] = {};
    gui::Phosphor scope_;
    gui::Particles lights_{64};
    gui::Rng rng_{0x4E454F4Eu};

    bool city() const { return rack_->guiCity.load(std::memory_order_relaxed) != 0; }
    int step(int p, int n) const { return std::min(n - 1, std::max(0, (int)std::lround(core_->param(p) * (float)(n - 1)))); }
    int styleIdx() const { return step(pStyle, neon::kNumStyles); }
    bool echoOn() const { return core_->param(pEcho) > 0.5f; }
    bool echoHeard() const { return echoOn() && (core_->param(pSpace) > 0.004f || core_->param(pRepeats) > 0.004f); }

    void advance() {
        started_ = true;
        lastFrame_ = frame_;
        // ---- time: the audio clock; without audio the picture keeps its own
        const uint32_t clk = rack_->guiClockMs.load(std::memory_order_relaxed);
        const uint32_t dt = clk - lastClock_;
        lastClock_ = clk;
        if (dt) still_ = 0;
        else ++still_;
        now_ += dt ? (float)std::min<uint32_t>(dt, 500u) : still_ > 8 ? 33.f : 0.f;
        if (now_ > 4e6f) { // float ms: start over before it gets coarse
            now_ -= 4e6f;
            for (Hit& h : hits_) h.t -= 4e6f;
        }

        // ---- levels
        const float pl = take(rack_->guiPeakL), pr = take(rack_->guiPeakR), in = take(rack_->guiInPeak), wet = take(rack_->guiWetPeak);
        auto meter = [](float pk) { return clamp01((toDb(pk) + 48.f) / 48.f); };
        outL_ = std::max(meter(pl), outL_ - 0.04f);
        outR_ = std::max(meter(pr), outR_ - 0.04f);
        gr_ = std::max(take(rack_->guiGr), gr_ * 0.85f);
        limit_ = std::max(pl, pr) > 0.892f ? 30 : std::max(0, limit_ - 1);
        const float lv = clamp01((toDb(std::max(pl, pr)) + 42.f) / 40.f);
        loud_ = lv > loud_ ? lv : approach(loud_, lv, 0.22f);
        const float wv = clamp01((toDb(wet) + 60.f) / 34.f);
        wet_ = approach(wet_, wv, wv > wet_ ? 0.6f : 0.25f);
        lfo_ = load(rack_->guiChorusLfo);

        // ---- notes
        in_ = in;
        ++sinceHit_;
        quiet_ = std::max(in, std::max(pl, pr)) > 0.002f ? 0 : quiet_ + 1;
        startle_ *= 0.72f;
        flash_ *= 0.80f;
        if (in > 0.012f && in > 1.6f * inEnv_ && sinceHit_ >= 3) {
            sinceHit_ = 0;
            hits_[hitW_] = {now_, clamp01((toDb(in) + 40.f) / 34.f)};
            hitW_ = (hitW_ + 1) % kHits;
            startle_ = 1.f;
            if (std::max(pl, pr) > 0.5f && flash_ < 0.1f) flash_ = 1.f; // a hard one lights the sky, never faster than ~3 / s
            // BLOOM: lights rise out of the street with every note
            const float b = core_->param(pBloom);
            if (b > 0.01f)
                for (int i = 0, n = 2 + (int)(b * 8.f); i < n; ++i)
                    lights_.spawn({rng_.range(30.f, 262.f), rng_.range(74.f, 80.f), rng_.bi() * 0.1f, -rng_.range(0.25f, 0.65f), rng_.range(28.f, 60.f)});
        }
        inEnv_ = std::max(in, inEnv_ * 0.80f);
        if (animated()) lights_.step(0.f, 0.998f);
        else lights_.clear();

        // ---- the street remembers the lights above it as long as the reverb rings
        for (auto& row : puddle_)
            for (uint32_t& p : row) p = mixColour(p, 0, 0.12f);

        const int st = styleIdx();
        if (st != style0_) { styleSince_ = style0_ < 0 ? 1000 : 0; style0_ = st; }
        else ++styleSince_;

        readHistory();
    }

    void readHistory() {
        const int N = kFft, w = rack_->histW.load(std::memory_order_relaxed);
        double m2 = 0, s2 = 0;
        for (int j = 0; j < N; ++j) {
            const int i = (w + j) & (neon::Rack::kHist - 1);
            l_[j] = load(rack_->histL[i]);
            r_[j] = load(rack_->histR[i]);
            const float m = 0.5f * (l_[j] + r_[j]), s = 0.5f * (l_[j] - r_[j]);
            m2 += m * m;
            s2 += s * s;
            z_[j] = {m * win_[j], s * win_[j]}; // mid in the real part, side in the imaginary part: one transform for both
        }
        if (m2 + s2 > 1e-5) width_ = approach(width_, clamp01((float)std::sqrt(s2 / (m2 + s2)) * 1.45f), 0.12f);
        bright_ = approach(bright_, m2 + s2 > 1e-5 ? 1.f : 0.f, 0.08f);

        fft_.forward(z_);
        const float hz = load(rack_->guiHistRate) / (float)N;
        const float ratio = std::pow(11000.f / 50.f, 1.f / (float)kBands);
        float f0 = 50.f;
        for (int b = 0; b < kBands; ++b) {
            const float f1 = f0 * ratio;
            int k0 = (int)std::ceil(f0 / hz), k1 = (int)std::floor(f1 / hz);
            if (k1 < k0) k0 = k1 = (int)std::lround(0.5f * (f0 + f1) / hz);
            k1 = std::min(k1, N / 2 - 1);
            float p = 0.f;
            for (int k = std::max(1, k0); k <= k1; ++k) p = std::max(p, 0.5f * (z_[k].r * z_[k].r + z_[k].i * z_[k].i + z_[N - k].r * z_[N - k].r + z_[N - k].i * z_[N - k].i));
            // 3 dB per octave on top above 200 Hz: a guitar falls off, the highs would never light a window
            const float db = 10.f * std::log10(p + 1e-12f) + 3.f * std::max(0.f, std::log2(std::sqrt(f0 * f1) / 200.f));
            const float v = clamp01((db + 64.f) / 50.f);
            band_[b] = v > band_[b] ? approach(band_[b], v, 0.75f) : approach(band_[b], v, 0.22f);
            top_[b] = std::max(band_[b], top_[b] - 0.018f);
            f0 = f1;
        }
        if (!city()) {
            // vector scope: mid vertical, side horizontal, auto-scaled, on phosphor
            float pk = 0.05f;
            for (int j = N / 2; j < N; ++j) pk = std::max(pk, std::max(std::fabs(l_[j]), std::fabs(r_[j])));
            const float k = 18.f / pk;
            const int cx = scope_.w / 2, cy = scope_.h / 2;
            scope_.decay(0.62f);
            int px = -1, py = 0;
            for (int j = N / 2; j < N; ++j) {
                const int x = cx + (int)std::lround((r_[j] - l_[j]) * 0.7f * k), y = cy - (int)std::lround((l_[j] + r_[j]) * 0.5f * k);
                if (px >= 0) scope_.line(px, py, x, y, 60 + 180 * (j - N / 2) / (N / 2));
                px = x;
                py = y;
            }
        }
    }

    // ---------------------------------------------------------------- case
    void drawCase(Canvas& c) {
        // black anodised case, brushed horizontally
        for (int y = 0; y < CH; ++y) {
            const unsigned h = hash((unsigned)y * 2654435761u);
            const uint32_t col = (h % 9 == 0) ? cCaseHi : (h % 7 == 0) ? cCaseLo : cCase;
            c.hline(12, CW - 13, y, col);
        }
        c.hline(12, CW - 13, 0, cCaseHi);
        c.hline(12, CW - 13, CH - 1, cCaseDark);
        // silver rack ears, bolted through oval slots
        for (int side = 0; side < 2; ++side) {
            const int x0 = side ? CW - 12 : 0, x1 = x0 + 11;
            c.fill(x0, 0, 12, CH, cEar);
            for (int y = 0; y < CH; ++y)
                if ((hash((unsigned)y * 7919u + (unsigned)side) & 3) == 0) c.hline(x0 + 1, x1 - 1, y, mixColour(cEar, cEarLo, 0.2f));
            c.vline(x0, 0, CH - 1, side ? cEarLo : cEarHi);
            c.vline(x1, 0, CH - 1, side ? cEarLo : cCaseDark);
            if (side) c.vline(x0, 0, CH - 1, cCaseDark);
            c.hline(x0, x1, 0, cEarHi);
            c.hline(x0, x1, CH - 1, cEarLo);
            for (int sy : {20, 232}) {
                const int sx0 = x0 + 3;
                c.fill(sx0 + 1, sy, 4, 18, cSlot);
                c.vline(sx0, sy + 1, sy + 16, cSlot);
                c.vline(sx0 + 5, sy + 1, sy + 16, cSlot);
                c.hline(sx0 + 1, sx0 + 4, sy, cEarLo);
                c.hline(sx0 + 1, sx0 + 4, sy + 18, cEarHi);
                // bolt head: a 6 px disc with a slot, each turned its own way
                const int by = sy + 6;
                c.fill(sx0, by + 1, 6, 4, 0x9A9EA6);
                c.fill(sx0 + 1, by, 4, 6, 0x9A9EA6);
                c.hline(sx0 + 1, sx0 + 4, by, 0xDFE2E7);
                c.hline(sx0 + 1, sx0 + 4, by + 5, 0x5A5D64);
                if ((side ^ (sy > 100)) != 0) c.line(sx0 + 1, by + 4, sx0 + 4, by + 1, 0x3A3C42);
                else c.hline(sx0 + 1, sx0 + 4, by + 2, 0x3A3C42);
            }
        }
    }

    void drawModules(Canvas& c) {
        auto screw = [&](int x) {
            c.fill(x - 1, 243, 3, 3, 0x8A8D95);
            c.put(x - 1, 243, cSeamLo);
            c.put(x + 1, 245, cSeamLo);
            c.hline(x - 1, x + 1, 244, 0x3A3C42);
        };
        auto plate = [&](int x0, int x1, int y0) {
            const int y1 = 249;
            c.fill(x0, y0, x1 - x0 + 1, y1 - y0 + 1, cFace);
            for (int y = y0 + 1; y < y1; ++y)
                if ((hash((unsigned)y * 40503u + (unsigned)x0) % 6) == 0) c.hline(x0 + 1, x1 - 1, y, mixColour(cFace, cSeamHi, 0.25f));
            c.hline(x0, x1, y0, cSeamHi);
            c.vline(x0, y0, y1, cSeamHi);
            c.hline(x0, x1, y1, cSeamLo);
            c.vline(x1, y0, y1, cSeamLo);
            screw(x0 + 4);
            screw(x1 - 4);
        };
        for (const gui::Section& s : kSections) plate(L::colLeft(s.col0) + 1, L::colRight(s.col1) - 1, 103);
        // OUTPUT is cut out of the ECHO + REVERB module, which keeps SPACE above it
        const int x0 = L::colLeft(L::kOutputCol) + 1, x1 = L::colRight(L::kOutputCol) - 1, y = kOutPlateY;
        c.fill(x0 - 2, y - 2, x1 - x0 + 3, 250 - (y - 2), cCase);
        c.hline(x0 - 3, x1, y - 3, cSeamLo);
        c.vline(x0 - 3, y - 3, 249, cSeamLo);
        screw(x0 - 7);
        plate(x0, x1, y);
    }

    // ---------------------------------------------------------------- neon
    // a spark runs through the tube with every echo: end to end in one echo time, back again, weaker each time
    float sparkAt(int n, float& x) const { // hit n: brightness, position 0..1
        const Hit& h = hits_[n];
        const float age = now_ - h.t, T = std::max(40.f, load(rack_->guiEchoMs));
        if (age < 0.f || age > T * 8.f || h.amp <= 0.f) return 0.f;
        const float turns = age / T;
        const int k = (int)turns;
        x = (k & 1) ? 1.f - (turns - (float)k) : turns - (float)k;
        return h.amp * std::pow(clamp01(load(rack_->guiFb)), 0.45f * turns) * clamp01(load(rack_->guiEchoLevel) * 9.f);
    }

    void drawTube(Canvas& c) {
        const int x0 = 28, x1 = 371;
        const float glow = 0.42f + 0.58f * loud_;
        float add[344];
        for (float& a : add) a = 0.f;
        if (echoOn() && animated())
            for (int n = 0; n < kHits; ++n) {
                float p = 0.f;
                const float a = sparkAt(n, p);
                if (a < 0.04f) continue;
                const float cx = p * 343.f;
                for (int i = std::max(0, (int)cx - 30); i <= std::min(343, (int)cx + 30); ++i) {
                    const float d = 1.f - std::fabs((float)i - cx) / 30.f;
                    if (d > 0.f) add[i] = std::max(add[i], a * d * d);
                }
            }
        const float hot = animated() ? flash_ : 0.f;
        for (int x = x0; x <= x1; ++x) {
            const float e = clamp01((float)std::min(x - x0, x1 - x) / 9.f); // darker near the electrodes
            const float g = glow * (0.6f + 0.4f * e), s = add[x - x0];
            const uint32_t body = mixColour(mixColour(0x7A2450, cNeon, g), cCyan, s * 0.9f);
            c.put(x, 98, mixColour(mixColour(0xB0487E, 0xFFC9E6, g), 0xFFFFFF, std::max(hot * 0.8f, s)));
            c.put(x, 99, body);
            const uint32_t light = mixColour(cNeon, cCyan, s);
            const float li = 0.30f * g + 0.30f * s + 0.12f * hot;
            c.blend(x, 97, light, li + 0.10f);
            c.blend(x, 100, light, li + 0.14f);
            for (int y = 93; y <= 96; ++y) c.blend(x, y, light, li * (0.10f + 0.12f * (float)(y - 92)));
            for (int y = 103; y <= 114; ++y) c.blend(x, y, light, li * 0.055f * (float)(115 - y) / 2.f);
        }
        for (int ex : {24, 372}) { // electrodes
            c.fill(ex, 97, 4, 4, 0x55565E);
            c.hline(ex, ex + 3, 97, 0x8A8C94);
            c.hline(ex, ex + 3, 100, 0x2A2B31);
        }
    }

    // 24 x 12 neon sign next to the name: the dry wave in pink and its chorus copies in cyan, drifting with the real LFO
    void drawSign(Canvas& c, int x0, int y0) {
        const float ch = core_->param(pChorus);
        const int mode = step(pMode, neon::kNumModes);
        const bool flicker = animated() && (frame_ % 97) == 3;
        auto wave = [&](float shift, uint32_t col, uint32_t halo) {
            int py = -1;
            for (int x = 0; x < 24; ++x) {
                const int y = y0 + 5 - (int)std::lround(4.0 * std::sin(((float)x - shift) / 23.0 * 3.0 * kPi));
                if (py >= 0 && std::abs(y - py) > 1) c.vline(x0 + x, std::min(y, py) + 1, std::max(y, py) - 1, col);
                c.put(x0 + x, y, col);
                if (halo && y > y0) c.add(x0 + x, y - 1, halo);
                py = y;
            }
        };
        if (ch > 0.004f) {
            const float amt = 1.5f + 3.5f * std::sqrt(ch), s = lfo_ * amt;
            if (mode == neon::kModeTrio) wave(-s * 0.5f + amt, 0x7A5BD0, 0);
            if (mode == neon::kModeDuo || mode == neon::kModeTrio) wave(-s, mixColour(cCyanGlow, cCyan, 0.35f), 0);
            wave(s, mixColour(cCyanGlow, cCyan, 0.35f + 0.65f * ch), 0);
        }
        wave(0.f, flicker ? cPhDim : cNeon, 0x2A0C1C);
    }

    // ---------------------------------------------------------------- the city
    void drawCity(Canvas& c) {
        drawSky(c);
        if (city()) drawSkyline(c);
        drawStreetSigns(c);
        drawBillboard(c);
        drawRoad(c); // reflects what stands above it
        drawLampLight(c);
        gui::drawPanelLabel(c, kStreet, "ECHO", crtStyle_);
        drawCat(c);
        drawCar(c);
        lights_.each([&](const gui::Particle& p) { // BLOOM: a bright head and a short tail below
            const float a = clamp01(p.life / 18.f);
            const int x = (int)std::floor(p.x), y = (int)std::floor(p.y);
            if (y < 49 || y > 84) return;
            c.blend(x, y, 0xF6E2FF, a);
            c.blend(x, y + 1, 0xB070E8, a * 0.7f);
            c.blend(x, y + 2, 0x7A3AB0, a * 0.4f);
        });
        if (!city()) {
            for (int y = kCity.y0; y <= kCity.y1; ++y) c.hline(kCity.x0, kCity.x1, y, cScreen);
            const int cx = kCity.x0 + scope_.w / 2, cy = kCity.y0 + scope_.h / 2;
            c.vline(cx, kCity.y0 + 2, kCity.y1 - 2, cPhFaint, 2);
            c.hline(cx - 34, cx + 34, cy, cPhFaint, 2);
            scope_.draw(c, kCity.x0, kCity.y0, crtStyle_);
            gui::drawPanelLabel(c, kCity, "L R", crtStyle_);
        }
    }

    // haze over the horizon: brighter with the output level, a hard hit lights it up
    void drawSky(Canvas& c) {
        const float a = 0.10f + 0.30f * loud_ + (animated() ? 0.30f * flash_ : 0.f);
        for (int y = 56; y < kGround; ++y) {
            const float d = (float)(y - 55) / 22.f;
            c.hline(28, 263, y, mixColour(cScreen, 0x6A1F5A, a * d * d));
        }
        if (bright_ < 0.99f) // stars come out when it is quiet
            for (unsigned i = 0; i < 22; ++i) {
                const unsigned h = hash(i * 977u + 5u);
                const float tw = animated() ? 0.5f + 0.5f * std::sin((float)frame_ * 0.05f + (float)i) : 0.7f;
                c.blend(29 + (int)(h % 234u), 49 + (int)((h >> 9) % 18u), 0xB9A6E8, (1.f - bright_) * (0.25f + 0.4f * tw));
            }
    }

    void drawMoon(Canvas& c) {
        const float lit = 0.14f + 0.86f * width_;
        const uint32_t on = mixColour(0x9A6A94, 0xFFE3F2, 0.35f + 0.65f * bright_);
        for (int dy = -kMoonR; dy <= kMoonR; ++dy) {
            const float ch = std::sqrt((float)(kMoonR * kMoonR) + 3.f - (float)(dy * dy));
            const float edge = ch * (1.f - 2.f * lit);
            for (int dx = -(int)ch; dx <= (int)ch; ++dx) {
                const float a = clamp01((float)dx - edge + 0.5f);
                const bool crater = (dx == -2 && dy == -1) || (dx == 1 && dy == 2) || (dx == 2 && dy == -2);
                c.put(kMoonX + dx, kMoonY + dy, mixColour(0x1E1026, crater ? mixColour(on, cPhMid, 0.35f) : on, a));
            }
        }
    }

    void drawSkyline(Canvas& c) {
        drawMoon(c);
        for (int i = 0; i < 17; ++i) { // far blocks
            const int h = 4 + (int)(hash((unsigned)i * 31u + 7u) % 9u);
            c.fill(28 + i * 6, kGround - h, 6, h, cFar);
        }
        for (int b = 0; b < kBands; ++b) {
            const Building& q = kBuildings[b];
            const int y0 = kGround - q.h, x1 = q.x + q.w - 1;
            c.fill(q.x, y0, q.w, q.h, cWall);
            c.vline(q.x, y0, kGround - 1, cWallHi);
            c.hline(q.x, x1, y0, cWallHi);
            switch (q.roof) {
            case Mast:
                c.vline(q.x + q.w / 2, y0 - 4, y0 - 1, cWallHi);
                c.put(q.x + q.w / 2, y0 - 5, !animated() || (frame_ + (unsigned)b * 9u) % 48 < 24 ? 0xE0304A : 0x4A1420); // aircraft light
                break;
            case Tank: c.fill(q.x + 1, y0 - 2, 3, 2, cWallHi); break;
            case Step: c.fill(q.x + 2, y0 - 2, q.w - 4, 2, cWall); c.hline(q.x + 2, x1 - 2, y0 - 2, cWallHi); break;
            case Slope: for (int i = 1; i < q.w; ++i) c.vline(q.x + i, y0 - i / 2, y0, cWall); break;
            default: break;
            }
            // windows: every second pixel, the same level at the same height on every building
            const int cols = (q.w - 1) / 2, rows = (q.h - 1) / 2;
            const float lit = band_[b] * 11.f, pk = top_[b] * 11.f;
            for (int r = 0; r < rows; ++r) {
                const int y = kGround - 2 - 2 * r;
                for (int k = 0; k < cols; ++k) {
                    const int x = q.x + 1 + 2 * k;
                    const unsigned h = hash((unsigned)(b * 64 + r * 8 + k));
                    const float on = clamp01((lit - (float)r) * 1.6f - 0.6f * (float)(h & 3) / 3.f);
                    uint32_t col = 0x2A1530;
                    if (h % 23 == 0) col = 0x8A5A2A;                                    // somebody is always up
                    else if (pk > (float)r + 0.5f) col = 0x4E2147;                      // went out a moment ago
                    if (on > 0.f) col = mixColour(col, h % 7 == 0 ? cAmber : r > 7 ? 0xFFD9EE : r > 3 ? cPh : cPhMid, on);
                    c.put(x, y, col);
                }
            }
        }
    }

    // the landmark in the middle carries the sign of the STYLE
    void drawBillboard(Canvas& c) {
        const int x0 = 130, x1 = 146, y0 = 58;
        c.fill(x0, y0, x1 - x0 + 1, kGround - y0, cWall);
        c.vline(x0, y0, kGround - 1, cWallHi);
        const bool lift = animated() && styleSince_ < 14 && (styleSince_ % 5) < 2; // a new sign stutters on
        const float on = lift ? 0.15f : 1.f, pulse = 0.72f + 0.28f * loud_;
        c.fill(x0, y0, x1 - x0 + 1, 13, 0x08060C);
        const bool touched = readoutParam() == pStyle;
        c.bevel(x0, y0, x1 - x0 + 1, 13, touched ? cCyan : cPhDim, touched ? cCyan : cPhDim);
        const char* const* rows = kIcons[styleIdx()];
        for (int y = 0; y < 9; ++y)
            for (int x = 0; x < 13; ++x) {
                const char k = rows[y][x];
                if (k == '#') c.put(x0 + 2 + x, y0 + 2 + y, mixColour(0x08060C, cPh, on * pulse));
                else if (k == '+') c.put(x0 + 2 + x, y0 + 2 + y, mixColour(0x08060C, cCyan, on * pulse));
            }
        // shop front
        c.fill(x0 + 2, 73, 13, 5, 0x140B18);
        for (int k = 0; k < 4; ++k) c.fill(x0 + 3 + 3 * k, 74, 2, 4, k == 2 ? 0x5A3A1E : mixColour(0x2A1530, cAmber, 0.45f + 0.2f * loud_));
    }

    // two beats of road (four when the echo is longer than 3/4 of a beat); a sign per echo, on the side it comes from
    float beatsShown() const { return echoBeats() > 0.8f ? 4.f : 2.f; }
    float echoBeats() const { return load(rack_->guiEchoMs) * 0.001f * load(rack_->guiBpm) / 60.f; }
    static constexpr int kRoadX0 = 153, kRoadX1 = 261;
    int beatX(float b) const { return kRoadX0 + (int)std::lround(b * (float)(kRoadX1 - kRoadX0) / beatsShown()); }

    void drawStreetSigns(Canvas& c) {
        for (int i = 0; i < 13; ++i) { // the other side of the street
            const unsigned h = hash((unsigned)i * 131u + 3u);
            const int bh = 5 + (int)(h % 8u), x = 148 + i * 9;
            c.fill(x, kGround - bh, i == 12 ? 8 : 9, bh, cFar);
            if (h & 16) c.put(x + 2 + (int)((h >> 5) % 5u), kGround - bh + 2, 0x4A2A30);
            if (h & 64) c.put(x + 2 + (int)((h >> 8) % 5u), kGround - bh + 4, 0x35203C);
        }
        // the tower at the end of the street; its beacon is the limiter
        for (int y = 54; y < kGround; ++y) {
            const int w = y < 60 ? 0 : 1 + (y - 60) * (y - 60) / 52;
            const uint32_t col = (y - 54) % 6 < 3 ? 0x54203F : 0x3A1A34;
            c.put(243 - w, y, col);
            c.put(243 + w, y, col);
            if (y == 62 || y == 69) c.hline(243 - w - 1, 243 + w + 1, y, 0x6A2A50);
            else if (w > 1 && (y & 1)) c.put(243 + ((y & 2) ? w / 2 : -w / 2), y, 0x3A1A34);
        }
        c.put(243, 53, limit_ > 0 ? 0xFF5050 : 0x6A2030);
        if (limit_ > 0) for (int i = -1; i <= 1; i += 2) { c.blend(243 + i, 53, cRed, 0.5f); c.blend(243, 53 + i, cRed, 0.5f); }

        // a street lamp stands for the note itself
        const float dry = lampLight();
        const int lx = kRoadX0;
        c.vline(lx, 65, kGround - 1, cPhDim);
        c.hline(lx, lx + 3, 64, cPhDim);
        c.hline(lx + 2, lx + 4, 65, mixColour(cPhDim, 0xFFF0FA, dry));

        const float beats = echoBeats();
        if (beats > 0.01f) {
            const bool on = echoOn(), ping = neon::kStyles[styleIdx()].ping;
            const float fb = clamp01(load(rack_->guiFb)), lvl = load(rack_->guiEchoLevel), duck = clamp01(load(rack_->guiDuck));
            const float T = load(rack_->guiEchoMs);
            for (int n = 1; n < 17; ++n) {
                const float b = (float)n * beats;
                if (b > beatsShown() + 0.01f) break;
                const float db = toDb((on ? std::max(lvl, 1e-4f) : 0.25f) * std::pow(std::max(fb, 0.01f), (float)(n - 1)));
                const int h = std::min(20, (int)std::lround(21.f * (1.f + (db + 3.f) / 42.f)));
                if (h < 5) break;
                // lit while the n-th echo of a note sounds
                float lit = 0.f;
                if (on)
                    for (const Hit& q : hits_) {
                        const float age = now_ - q.t - (float)n * T;
                        if (age >= 0.f && age < 260.f) lit = std::max(lit, q.amp * (1.f - age / 260.f));
                    }
                drawEchoSign(c, beatX(b), h, ping ? (n & 1 ? -1 : 1) : 0, n, on, clamp01(lit * (0.45f + 0.55f * duck)));
            }
        }
    }

    float lampLight() const { return sinceHit_ < 12 ? 1.f - (float)sinceHit_ / 12.f : 0.f; }
    void drawLampLight(Canvas& c) { // cone and the pool of light on the road
        const float a = lampLight();
        if (a <= 0.f) return;
        const int x0 = kRoadX0 + 3;
        for (int y = 66; y < kGround; ++y) {
            const int w = (y - 63) / 2;
            for (int x = -w; x <= w; ++x) c.blend(x0 + x, y, 0xFFC08A, a * (0.55f - 0.034f * (float)(y - 66)) * (1.f - 0.5f * (float)std::abs(x) / (float)(w + 1)));
        }
        for (int y = 0; y < 3; ++y)
            for (int x = -9 + 2 * y; x <= 9 - 2 * y; ++x) c.blend(x0 + x, kGround + 1 + y, 0xFFC08A, a * (0.34f - 0.08f * (float)y));
    }

    // a vertical shop sign, 5 px wide, on a pole; side -1 / +1 = the echo comes from the left / right
    void drawEchoSign(Canvas& c, int x, int h, int side, int n, bool on, float lit) {
        const int y0 = kGround - h - 1, bh = std::max(3, h - 3);
        int x0 = x - 2;
        if (side < 0) x0 = x - 5;
        if (side > 0) x0 = x + 1;
        x0 = std::min(x0, 259);
        c.vline(x, y0, kGround - 1, on ? cPhDim : cPhFaint);
        if (!on) {
            c.fill(x0, y0, 5, bh, 0x100B16);
            c.bevel(x0, y0, 5, bh, 0x33283E, 0x33283E);
            return;
        }
        const uint32_t frame = mixColour(cCyanGlow, cCyanHi, lit), ink = mixColour(mixColour(cCyanGlow, cCyan, 0.55f), 0xFFFFFF, lit);
        c.fill(x0, y0, 5, bh, mixColour(0x071318, 0x1F8C99, lit * 0.8f));
        c.bevel(x0, y0, 5, bh, frame, frame);
        for (int y = 1; y < bh - 1; ++y) { // lettering nobody can read from here
            const unsigned q = hash((unsigned)(n * 71 + y / 4 * 13));
            if (y % 4 == 0) continue;
            for (int k = 0; k < 3; ++k)
                if ((q >> ((y % 4 - 1) * 3 + k)) & 1u || (y % 4 == 2 && k == 1)) c.put(x0 + 1 + k, y0 + y, ink);
        }
        if (lit > 0.05f)
            for (int y = y0 - 1; y <= y0 + bh; ++y) { c.blend(x0 - 1, y, cCyan, lit * 0.45f); c.blend(x0 + 5, y, cCyan, lit * 0.45f); }
    }

    // asphalt with the beat grid as lane marks; wet with SPACE and BLOOM: the lights above, mirrored, as strong and as long as the plate
    void drawRoad(Canvas& c) {
        c.hline(28, 263, kGround, cPhDim);
        const float swell = animated() ? (float)frame_ * 0.16f : 0.f;
        for (int r = 0; r < kRoadRows; ++r) {
            // each row mirrors three rows of the picture, so no light falls between them
            const int y = kGround + 1 + r, src = kGround - 1 - 3 * r;
            const float k = wet_ * (1.f - 0.055f * (float)r);
            const int shift = (int)std::lround(std::sin(swell + (float)r * 1.3f) * (0.3f + 0.14f * (float)r));
            for (int i = 0; i < kW; ++i) {
                const int sx = 28 + std::min(kW - 1, std::max(0, i + shift));
                uint32_t& p = puddle_[r][i];
                for (int j = 0; j < 3; ++j) {
                    const uint32_t up = c.get(sx, src - j);
                    if (gui::luma(up) > gui::luma(p)) p = up;
                }
                c.put(28 + i, y, mixColour(cRoad, addColour(cRoad, p), k));
            }
        }
        const float n = beatsShown();
        for (int q = 0; q <= (int)n * 4; ++q) { // sixteenths; the beats are longer and brighter
            const int x = beatX((float)q / 4.f);
            if (q % 4 == 0) c.fill(x - 1, kGround + 7, 3, 1, cPhMid);
            else c.put(x, kGround + 7, cPhDim);
        }
    }

    // song position; parked at the corner while the host stands still
    void drawCar(Canvas& c) {
        const bool drive = rack_->guiPlaying.load(std::memory_order_relaxed) != 0;
        const int y = kGround + 1;
        const int x = drive ? beatX((float)std::fmod(load(rack_->guiPpq), beatsShown())) : 136;
        static const char* const kCar[5] = {"..#####...", ".##o#oo#..", "##########", "##########", ".xx....xx."};
        const uint32_t body = drive ? cPh : 0x5A2A4C, low = mixColour(body, cPhDim, 0.55f), glass = drive ? cCyanHi : 0x31505C;
        auto put = [&](int px, int py, uint32_t col, float a) { if (px >= 130 && px <= 263) c.blend(px, py, col, a); };
        for (int r = 0; r < 5; ++r)
            for (int i = 0; i < 10; ++i) {
                const char k = kCar[r][i];
                if (k != '.') put(x - 5 + i, y + r, k == 'o' ? glass : k == 'x' ? 0x050308 : r == 3 ? low : body, 1.f);
            }
        if (!drive) return;
        put(x - 5, y + 2, 0xFF2A3A, 1.f);
        put(x + 4, y + 2, 0xFFF3D0, 1.f);
        for (int i = 5; i < 17; ++i) { // headlights
            const float a = 1.f - (float)(i - 5) / 12.f;
            put(x + i, y + 3, 0xFFE9B8, 0.5f * a);
            if (i > 6) put(x + i, y + 4, 0xFFE9B8, 0.35f * a);
        }
    }

    // sleeps when it is quiet, watches when you play: tail on the beat, ears up on a pick, wide eyes when it gets loud
    void drawCat(Canvas& c) {
        const uint32_t fur = mixColour(cPhMid, cPh, 0.3f);
        const int roof = 57;
        if (quiet_ > 120) {
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 9; ++x)
                    if (kCatSleep[y][x] == '#') c.put(134 + x, roof - 3 + y, cPhMid);
            if (animated()) { // z
                const int t = (int)(frame_ % 90u);
                if (t < 54) {
                    const int zx = 129 - t / 20, zy = 52 - t / 14;
                    const uint32_t z = mixColour(cPhMid, cScreen, (float)t / 70.f);
                    c.hline(zx, zx + 3, zy, z);
                    c.put(zx + 2, zy + 1, z);
                    c.put(zx + 1, zy + 2, z);
                    c.hline(zx, zx + 3, zy + 3, z);
                }
            }
            return;
        }
        const bool move = animated();
        const int hop = move && startle_ > 0.7f ? 1 : 0, x0 = 134, y0 = roof - 6 - hop;
        const bool wide = loud_ > 0.88f, blink = move && !wide && frame_ % 113 < 4;
        for (int y = 0; y < 7; ++y)
            for (int x = 0; x < 5; ++x) {
                const char k = kCatSit[y][x];
                if (k == '#') c.put(x0 + x, y0 + y, fur);
                else if (k == 'o') c.put(x0 + x, y0 + y, blink ? fur : wide ? 0xFFFFFF : cCyan);
            }
        if (hop) c.hline(x0, x0 + 4, roof + 0, cPhDim);
        // tail: one swing per beat with the host, a lazy one without
        const double beat = rack_->guiPlaying.load(std::memory_order_relaxed) ? (double)load(rack_->guiPpq) : frame_ / 45.0;
        const int s = move ? (int)std::lround(1.4 * std::sin(beat * kPi)) : 0;
        c.hline(x0 + 5, x0 + 7, roof, fur);
        c.put(x0 + 8, roof - 1, fur);
        c.put(x0 + 8 + (s > 0), roof - 2, fur);
        c.put(x0 + 8 + s, roof - 3, fur);
    }

    // ---------------------------------------------------------------- readout, controls, meter
    void drawStatus(Canvas& c) {
        char l1[32], l2[32], l3[32];
        if (echoOn() && !echoHeard()) {
            std::snprintf(l1, sizeof l1, "ECHO LEVEL 0");
        } else if (echoOn()) {
            const int h = std::min(4, std::max(0, rack_->guiEchoHalved.load(std::memory_order_relaxed)));
            const int ms = (int)std::lround(std::min(9999.f, load(rack_->guiEchoMs)));
            if (h) std::snprintf(l1, sizeof l1, "ECHO %d MS /%d", ms, 1 << h);
            else std::snprintf(l1, sizeof l1, "ECHO %d MS", ms);
        } else {
            std::snprintf(l1, sizeof l1, "ECHO OFF");
        }
        std::snprintf(l2, sizeof l2, "%s %d BPM", rack_->guiHostTempo.load(std::memory_order_relaxed) ? "HOST" : "NO SYNC",
                      (int)std::lround(std::min(999.f, load(rack_->guiBpm))));
        static const char* const kMode[neon::kNumModes] = {"", "DUO", "TRIO", "ROTOR"};
        const int md = step(pMode, neon::kNumModes);
        std::snprintf(l3, sizeof l3, "CHORUS %s", core_->param(pChorus) < 0.005f ? "OFF" : md ? kMode[md] : neon::chorusModeName(styleIdx()));
        const char* idle[3] = {l1, l2, l3};
        drawReadout(c, idle, 3, "GR", gr_ / 13.f, crtStyle_);
    }

    // like drawKnobs(), but a control that has no effect right now has its lights turned down
    void drawControls(Canvas& c) {
        const bool echo = echoOn(), heard = echoHeard(), chorus = core_->param(pChorus) > 0.004f;
        for (size_t i = 0; i < knobs_.size(); ++i) {
            const Knob& k = knobs_[i];
            const int p = k.param;
            const bool idle = (!heard && p == pTime) || (!echo && p == pRepeats) || (!chorus && p == pMode);
            char label[24], value[48];
            int n = 0;
            for (const char* s = core_->info(p).name; *s && n < 23; ++s) label[n++] = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
            label[n] = 0;
            core_->displayText(p, value, sizeof value);
            const float v = k.size == gui::KnobSize::Button ? core_->param(p) : knobValue(i);
            gui::drawKnob(c, k.cx, k.cy, k.size, v, label, value, knobActive((int)i), knobStyle(i, idle ? asleep_ : style_));
            drawKnobCap(c, k, v);
        }
    }

    void drawMeterStrip(Canvas& c) {
        const int x0 = kMeterStrip.x0, x1 = kMeterStrip.x1;
        c.fill(x0, 241, x1 - x0 + 1, 7, cCaseDark);
        const int segs = 15;
        for (int ch = 0; ch < 2; ++ch) {
            const int lit = (int)std::lround((ch ? outR_ : outL_) * 16.f);
            for (int k = 0; k < segs; ++k) {
                const int x = x0 + 1 + k * 3;
                c.fill(x, 242 + ch * 3, 2, 2, k < lit ? (k >= 14 ? cNeon : cCyan) : cRingOff);
            }
        }
    }
};

} // namespace

gui::Editor* createNeonRackEditor(PluginCore* core, neon::Rack* rack) { return new NeonRackEditor(core, rack); }
void neonRackEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
