// Bigfoot editor: walnut end-cheeks with glowing tube vents, brushed black panel, cream knob caps with orange LED
// rings, warm amber CRT. The display is a trail through the filter: see drawTrail(). Layout: one CUTOFF hero, the
// knobs of 1.0 around it and SUB / EDGE / WALK beside their relatives.
#include "bigfoot_editor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "bigfoot_engine.h"
#include "dsp/fft.h"

namespace {

using gui::Canvas;
using gui::KnobSize;
using gui::Rect;
using namespace bigfoot;
namespace L = gui::layout;

const int CW = 400, CH = 270;
// walnut
const uint32_t cWood = 0x5C3A22, cWoodDark = 0x3A2314, cWoodLight = 0x7A4E2E, cWoodHi = 0x946240;
const uint32_t cMoss = 0x5E7030, cMossDark = 0x38461E;
// panel
const uint32_t cPanel = 0x161514, cPanelHi = 0x34312D, cPanelLo = 0x0A0909, cInk = 0xE9DDBF;
// CRT
const uint32_t cBezel = 0x0E0D0C, cBezelHi = 0x3A3530, cBezelLo = 0x050505;
const uint32_t cScreen = 0x150B03, cAmb = 0xFFAE45, cAmbMid = 0xD17E26, cAmbDim = 0x7A4512, cAmbFaint = 0x351D07;
const uint32_t cOrange = 0xFF7A1C, cRed = 0xFF3A1C;
const uint32_t cBrass = 0xB08A3E, cBrassHi = 0xE8C878, cBrassLo = 0x5A4318;

// ---- columns: x centre, and the section they belong to
const int kColHero = 43, kColStd = 102, kColGrit = 157, kColEnv = 208, kColOsc = 259, kColPlay = 310, kColOut = 361;
struct Sec { const char* title; int x0, x1; };
const Sec kSecs[] = {{"FILTER", 14, 131}, {"GRIT", 132, 182}, {"ENV", 183, 233}, {"OSC", 234, 284}, {"PLAY", 285, 335}, {"OUTPUT", 336, 386}};

// strip: the CLASSIC lamp is a switch
const Rect kClassicHit{247, 254, 301, 267}, kLimitHit{303, 254, 343, 267}, kMidiHit{345, 254, 379, 267};
const int kCheekVentY = 128, kCheekVents = 7, kCheekVentStep = 9;

// ---------------------------------------------------------------- sprites ('#' body, '+' shaded fur, 'f' face, 'o' eyes and mouth, rest clear)
// feet stand on the last row; all face right
const char* const kFootRows[13] = {
    "##.........", "##.##......", "...##.##...", "......##.#.", ".####....#.", "#######....", "########.#.",
    "########...", ".#######...", "..######...", "..#####....", ".#####.....", "..###......",
};
struct Pose { const char* const* rows; int w, h; };

const char* const kStandRows[20] = {
    "......###.......", ".....#####......", "....###fff......", "....##fofof.....", "....###fff#.....", "...+###fof#.....",
    "..+#########....", ".+###########...", ".+############..", ".+############..", "++#+########+##.", "++.+########.##.",
    "++.+########.##.", "++.+########..#.", "+#.+########.##.", "...+###.####....", "...+##...###....", "...+##...###....",
    "...+##...###....", "...+###..####...",
};
const char* const kStepARows[20] = {
    ".......###......", "......#####.....", ".....###fff.....", ".....##fofof....", "....+###fff#....", "...+####fof.....",
    "..+#########....", ".+###########...", ".+##########.#..", "++#+#######+.##.", "++.+#######..##.", "++.+#######...##",
    "++.+#######...##", "++..+######.....", "....+#######....", "...+##..####....", "..+##....###....", ".+##......##....",
    "+##.......##....", ".##.......####..",
};
const char* const kStepBRows[20] = {
    ".......###......", "......#####.....", ".....###fff.....", ".....##fofof....", "....+###fff#....", "...+####fof.....",
    "...+########....", "...+########....", "...++#######....", "...+++######....", "...+++######....", "...+++######....",
    "....++######....", "....+#######....", ".....######.....", ".....+####......", ".....+###.......", ".....++##.......",
    "......+##.......", "......+####.....",
};
const char* const kRoarRows[20] = {
    "##.....###....##", "+##...#####..##.", ".+#..##fff##.##.", ".+##.#fofof#.##.", "..+##.#fff#####.", "..+###foof####..",
    "...+##foof###...", "...+########....", "...+########....", "...+########....", "...+########....", "...+########....",
    "...+########....", "...+########....", "...+########....", "...+###.####....", "..+###...###....", "..+##.....###...",
    ".+##......###...", ".+###.....####..",
};
const char* const kScratchRows[20] = {
    "......###.##....", ".....#######....", "....###fff.##...", "....##fofof.##..", "....###fff#.##..", "...+###fof#.##..",
    "..+###########..", ".+###########...", ".+##########....", ".+##########....", "++#+########....", "++.+########....",
    "++.+########....", "++.+########....", "+#.+########....", "...+###.####....", "...+##...###....", "...+##...###....",
    "...+##...###....", "...+###..####...",
};
// the famous frame: mid-stride, looking back over the shoulder
const char* const kLookRows[20] = {
    ".......###......", "......#####.....", ".....fff###.....", "....fofof##.....", "....+fff###.....", "...+#fof###.....",
    "..+#########....", ".+###########...", ".+##########.#..", "++#+#######+.##.", "++.+#######..##.", "++.+#######...##",
    "++.+#######...##", "++..+######.....", "....+#######....", "...+##..####....", "..+##....###....", ".+##......##....",
    "+##.......##....", ".##.......####..",
};
const char* const kSitRows[14] = {
    "......###.......", ".....#####......", "....###fff......", "....##fofof.....", "....###fff#.....", "...+###fof#.....",
    "..+#########....", ".+##########....", ".+##########....", "++#+#######+#...", "++.+#######.##..", "+++########.###.",
    ".+##############", ".++#############",
};
const char* const kKidARows[10] = {
    "..###...", ".##ff...", ".##fof..", ".####...", "+#####..", "+.###.#.",
    "+.###.#.", "..###...", ".+#.##..", "+#...##.",
};
const char* const kKidBRows[10] = {
    "..###...", ".##ff...", ".##fof..", ".####...", "+####...", "+####...",
    ".+###...", "..###...", "..+#....", "..+##...",
};
const Pose kStand{kStandRows, 16, 20}, kStepA{kStepARows, 16, 20}, kStepB{kStepBRows, 16, 20}, kRoar{kRoarRows, 16, 20},
    kScratch{kScratchRows, 16, 20}, kLook{kLookRows, 16, 20}, kSit{kSitRows, 16, 14}, kKidA{kKidARows, 8, 10}, kKidB{kKidBRows, 8, 10};

uint32_t hash(uint32_t x) {
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return x;
}

// what the mod wheel does on this patch
const char* wheelName(const Patch& P) {
    switch (P.mwDest) {
    case MW_CUTOFF: return "CUTOFF";
    case MW_PREDRIVE: return "DRIVE";
    case MW_FENVDECAY: return "ENV TIME";
    case MW_RESO: return "RESO";
    case MW_SYNC: return "SYNC";
    case MW_DECAY: return "DECAY";
    case MW_PENVTIME: return "ZAP TIME";
    case MW_GROWL: return "GROWL";
    case MW_LFO:
        switch (P.lfoDest) {
        case LD_PITCH: return "VIBRATO";
        case LD_CUTOFF: return P.lfoShape == LS_SQUARE ? "GATE" : "WOBBLE";
        case LD_AMP: return "TREMOLO";
        case LD_PAN: return "PAN";
        default: return "";
        }
    default: return "";
    }
}

// one line per patch for the browser's footer
const char* const kUse[kNumPatches] = {
    "THREE OSCILLATORS, THE ALL-ROUND BASS", "CLEAN SUB UNDER GUITARS", "DRIVEN, DOUBLES RIFFS", "ORGAN PEDAL, LOWEST NOTE WINS",
    "SHORT AND RUBBERY", "ROLLING BASS WITH AN ECHO", "SQUELCH, SLIDES WHEN NOTES OVERLAP",
    "CLASSIC WIDE SOLO LEAD", "HARD SYNC, TEARS AND SCREAMS", "SINGING LEAD WITH AN ECHO", "ONE KEY PLAYS A FIFTH",
    "NEARLY A PURE TONE", "DARK, HEAVY LEAD OR BASS",
    "SLOW SWELLING BRASS CHORDS", "SHORT BRASS HITS", "SOFT ELECTRIC KEYS", "DRAWBAR-LIKE, NO DECAY", "PERCUSSIVE, FOR SIXTEENTHS",
    "SOFT AND WIDE", "DEEP ENSEMBLE STRINGS", "THE FILTER OPENS OVER SECONDS",
    "SEQUENCES AND ARPS", "FALLING ZAPS, STACKABLE", "NOISE THAT RISES WHILE HELD",
    "PICKED, FOR DOWN-TUNED GUITARS", "SLOW BEATING SAWS, TWO-BAR SWEEP", "LONG 808 HIT WITH A DROP", "THREE DETUNED VOICES, MONO FLOOR",
    "HOLD A KEY: IT PLAYS A LINE", "SOFT LEAD, VIBRATO GROWS IN", "SATURATED SOLO LEAD", "BREATHY HOOTS",
    "FIFTHS AND OCTAVES, DRIVEN", "COLD PAD, CHORDS OVERLAP", "BRIGHT PLUCK, CUTS THROUGH", "RISES FOR 16 BEATS, THEN HOLDS",
};

class BigfootEditor : public gui::Editor {
public:
    BigfootEditor(PluginCore* core, Engine* eng) : Editor(core, CW, CH, 2), eng_(eng) {
        addKnob(mCutoff, kColHero, L::kHeroY, KnobSize::Hero);
        addKnob(mReso, kColStd, L::kRowTop);
        addKnob(mEnvAmt, kColStd, L::kRowBottom);
        auto pair = [this](int x, int top, int bottom) {
            addKnob(top, x, L::kSmallTop, KnobSize::Small);
            addKnob(bottom, x, L::kSmallBottom, KnobSize::Small);
        };
        pair(kColGrit, mDrive, pEdge);
        pair(kColEnv, mAttack, mDecay);
        pair(kColOsc, mDetune, pSub);
        pair(kColPlay, mGlide, pWalk);
        pair(kColOut, mSpace, mVolume);
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = 0x000000;
        style_.ringOn = cOrange;
        style_.ringGlow = 0x8A3A10;
        style_.ringOff = 0x3E3027;
        style_.shadow = 0x0B0A09;
        style_.lcdBg = cScreen;
        style_.lcdText = cAmbMid;
        style_.lcdActive = cAmb;
        style_.lcdLo = cPanelLo;
        style_.lcdHi = cPanelHi;
        style_.pointer = 0x3A3A3A;          // hidden under the cream caps
        style_.activeLabelBg = cOrange;
        style_.activeLabel = 0x140C06;

        crtStyle_.screen = cScreen;
        crtStyle_.bright = cAmb;
        crtStyle_.mid = cAmbMid;
        crtStyle_.dim = cAmbDim;
        crtStyle_.faint = cAmbFaint;
        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;

        panel_.ink = cInk;
        panel_.inkHi = 0x000000;            // engraving shadow on the dark panel
        panel_.bracket = 0x6A6354;          // ink at ~45 % over the brushed black
        panel_.grooveLo = cPanelLo;
        panel_.grooveHi = cPanelHi;
        panel_.shadow = 0x000000;
        panel_.accent = cOrange;

        presetTip_[0] = "Step back to the previous patch (the knobs reset to its sound).";
        presetTip_[1] = "Click for the list of all patches, grouped by type. The knobs reset to the patch's sound. "
                        "A * after the number means a knob was turned since the patch was loaded.";
        presetTip_[2] = "Step forward to the next patch (the knobs reset to its sound).";
        buildCaps();
        scope_.resize(kW, kH);
        fftA_.init(kFft / 2);
        fftB_.init(kFft / 4);
        fftBuf_.assign(kFft / 2, dsp::Cf{0, 0});
        win_.resize(kFft);
        for (int i = 0; i < kFft; ++i) win_[(size_t)i] = 0.5f - 0.5f * std::cos(6.2831853f * (float)i / (float)kFft);
        power_.assign(kFft / 2, 0.0f);
        twR_.resize(kFft / 2);
        twI_.resize(kFft / 2);
        for (int i = 0; i < kFft / 2; ++i) {
            const float a = -6.2831853f * (float)i / (float)kFft;
            twR_[(size_t)i] = std::cos(a);
            twI_[(size_t)i] = std::sin(a);
        }
        lastNotes_ = eng_->noteCounter.load(std::memory_order_relaxed);
        lastLimit_ = eng_->limitCounter.load(std::memory_order_relaxed);
        bx_ = tx_ = restX();
    }

protected:
    // ------------------------------------------------------------------------------------------------ frame
    void paint(Canvas& c) override {
        const Patch& P = patch(core_->currentProgram());
        const int adv = (int)std::min(8u, frame_ - lastFrame_);   // 0 when painted twice within a frame
        lastFrame_ = frame_;
        if (first_) { first_ = false; readEngine(P, 1); }
        else if (adv > 0) readEngine(P, adv);

        background(c, [this](Canvas& b) { drawCase(b); });
        drawTubes(c);
        c.text(28, 18, "BIGFOOT", cAmb, 2);
        c.text(28, 34, "LADDER SYNTH", cAmbDim);
        drawFoot(c);
        drawPresets(c, crtStyle_);
        if (eng_->guiView.load(std::memory_order_relaxed) == 0) drawTrail(c, P);
        else drawScope(c);
        drawStatus(c, P);
        drawKnobs(style_);

        const bool classic = core_->param(pResponse) < 0.5f;
        const gui::StripLed leds[3] = {{"CLASSIC", cOrange, classic}, {"LIMIT", cRed, limit_ > 0}, {"MIDI", cOrange, flash_ > 0}};
        gui::drawBottomStrip(c, "BIGFOOT", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            static const uint32_t stripes[4] = {0xFFB040, 0xFF7A1C, 0xC0461A, 0x7A2A14};
            for (int k = 0; k < 4; ++k) cv.fill(x + k * 5, y, 4, 9, stripes[k]);
        }, leds, 3, panel_);
        int mx, my;
        if (mouseAt(mx, my) && kClassicHit.contains(mx, my))   // it can be pressed
            c.hline(kClassicHit.x0 + 4, kClassicHit.x1 - 11, 265, cOrange);
    }

    // everything that moves is advanced here, once per frame, from what the engine published
    void readEngine(const Patch& P, int adv) {
        const bool move = animated();
        auto rd = [](const std::atomic<float>& a) { return a.load(std::memory_order_relaxed); };
        // ---- level, lamps
        const float peak = rd(eng_->outPeak);
        level_ = gui::clamp01(1.0f + 20.0f * std::log10(std::max(peak, 1e-6f)) / 48.0f);   // -48..0 dBFS
        flash_ = std::max(0, flash_ - adv);
        limit_ = std::max(0, limit_ - adv);
        stomp_ = std::max(0, stomp_ - adv);
        shake_ = std::max(0, shake_ - adv);
        roar_ = std::max(0, roar_ - adv);
        film_ = std::max(0, film_ - adv);
        const int lim = eng_->limitCounter.load(std::memory_order_relaxed);
        if (lim != lastLimit_) { lastLimit_ = lim; limit_ = 14; }
        // ---- the filter as it is right now; at rest: where the knobs put it
        float m[10];
        for (int i = 0; i < 10; ++i) m[i] = core_->param(i);
        MacroValues mv;
        computeMacros(P, m, core_->param(pResponse) >= 0.5f, mv);
        cho_ = P.chorus * mv.chorusMul > 0.002f;   // the effects that can be heard as SPACE stands
        dly_ = mv.dlySend + mv.dlyFallback > 0.002f;
        rev_ = mv.revSend + mv.revFallback > 0.002f;
        const float hz = std::min(4000.0f, std::max(20.0f, rd(eng_->scopeHz)));
        const float rest = P.fc * std::exp2(mv.cutOct + P.kt * (std::log2(hz / 261.63f)));
        const float now = rd(eng_->cutoffNow);
        const float cut = now > 0 ? now : rest * std::exp2(P.env != 0 ? mv.envOct * P.fsus : 0.0f);
        const float k = now > 0 ? rd(eng_->feedbackNow) : mv.k * (P.lp12 ? 0.5f : 1.0f);
        const float tgt = std::log2(std::min(20000.0f, std::max(16.0f, cut)));
        cutOct_ = first1_ ? tgt : gui::approach(cutOct_, tgt, 1.0f - std::pow(0.35f, (float)adv));
        res_ = first1_ ? k : gui::approach(res_, k, 1.0f - std::pow(0.5f, (float)adv));
        topOct_ = std::log2(std::min(20000.0f, std::max(16.0f, rest * std::exp2(std::max(0.0f, mv.envOct)))));
        // ---- tube heat: the drive that is really applied, times the level; warms up and cools down slowly
        const float drv = gui::clamp01(0.25f + (mv.preDb + mv.postDb) / 36.0f + 0.3f * core_->param(pEdge));
        const float want = drv * gui::clamp01(1.25f * level_);
        heat_ = first1_ ? want : gui::approach(heat_, want, (want > heat_ ? 0.16f : 0.05f) * (float)adv);
        first1_ = false;
        // ---- voices
        lead_ = -1;
        float loHz = 1e9f;
        for (int s = 0; s < kLogical; ++s) {
            vHz_[s] = rd(eng_->voiceHz[s]);
            vLev_[s] = rd(eng_->voiceLevel[s]);
            if (vLev_[s] > 0.02f && vHz_[s] < loHz) { loHz = vHz_[s]; lead_ = s; }
        }
        ground(P, core_->param(pEdge));
        if (eng_->guiView.load(std::memory_order_relaxed) == 0) spectrum(adv);
        // ---- his place: the lowest held note
        const float tx = std::min((float)(kW - 7), std::max(7.0f, xOf(hz)));
        const bool sounding = lead_ >= 0;
        if (sounding || notesSeen_) tx_ = tx;
        const int notes = eng_->noteCounter.load(std::memory_order_relaxed);
        if (notes != lastNotes_) {
            lastNotes_ = notes;
            notesSeen_ = true;
            tx_ = tx;
            const int vel = eng_->lastVelocity.load(std::memory_order_relaxed);
            flash_ = 4;
            stomp_ = 3;
            still_ = 0;
            foot_ = !foot_;
            const float dist = std::fabs(tx_ - bx_);
            hop_ = move && dist > 3.0f ? 3 : 0;
            hopH_ = 2.0f + std::min(7.0f, dist * 0.14f);
            prints_[printAt_] = {(int)tx_, 60, foot_};
            printAt_ = (printAt_ + 1) % kPrints;
            if (vel > 115) roar_ = 9;
            if (move) {
                if (vel > 100) shake_ = 3;
                const int n = 2 + vel / 12;
                for (int i = 0; i < n; ++i)
                    dust_.spawn({tx_ + rng_.bi() * 5.0f, gy(tx_) - 1.0f, rng_.bi() * (0.4f + 0.008f * (float)vel), -rng_.range(0.2f, 0.4f + 0.008f * (float)vel),
                                 rng_.range(6, 14)});
            }
        } else if (still_ < 100000) still_ = sounding ? 0 : still_ + adv;
        if (std::fabs(tx_ - bx_) > 1.0f) left_ = tx_ < bx_;
        for (int i = 0; i < adv; ++i) {
            bx_ = move ? gui::approach(bx_, tx_, 0.55f, 0.4f) : tx_;
            if (hop_ > 0) --hop_;
            dust_.step(0.09f, 0.96f);
        }
        if (!move) dust_.clear();
        for (Print& q : prints_) q.life = std::max(0, q.life - adv);
        for (int i = 0; i < kLogical; ++i) {   // the kids hop when their voice starts or moves on
            const float at = vLev_[i] > 0.02f ? vHz_[i] : 0.0f;
            kidHop_[i] = std::max(0, kidHop_[i] - adv);
            if (at > 0 && std::fabs(at - kidHz_[i]) > 0.01f * at && kidHz_[i] <= 0) kidHop_[i] = 3;
            kidHz_[i] = at;
        }
        traceScope(adv);
    }

    // ------------------------------------------------------------------------------------------------ mouse, help
    // resetValue: the factory position under the knob response in use (old sessions keep the old one)
    bool presetModified() const override {
        for (int i = 0; i < pResponse; ++i)
            if (i != pPatch && std::fabs(core_->param(i) - core_->resetValue(i)) > 0.002f) return true;
        return false;
    }
    const char* presetInfo(int p) const override {
        const char* w = wheelName(patch(p));
        if (w[0]) std::snprintf(info_, sizeof info_, "%s. WHEEL: %s", kUse[p], w);
        else std::snprintf(info_, sizeof info_, "%s", kUse[p]);
        return info_;
    }

    bool clickableAt(int x, int y) override { return L::kDisplay.contains(x, y) || kClassicHit.contains(x, y); }

    bool onClick(int x, int y, bool doubleClick) override {
        if (kClassicHit.contains(x, y)) {
            if (!doubleClick) toggleResponse();
            return true;
        }
        if (!L::kDisplay.contains(x, y)) return false;
        const int view = eng_->guiView.load(std::memory_order_relaxed);
        const int hx = L::kDisplay.x0 + (int)bx_, hy = L::kDisplay.y0 + (int)gy(bx_);
        if (view == 0 && Rect{hx - 8, hy - 20, hx + 8, hy}.contains(x, y)) { film_ = 48; return true; }   // caught on film
        eng_->guiView.store(view ? 0 : 1, std::memory_order_relaxed);
        return true;
    }

    // Knobs that stand where the patch put them move to the position that gives the same sound under the other response.
    void toggleResponse() {
        bool factory[10];
        for (int i = 0; i < 10; ++i) factory[i] = std::fabs(core_->param(i) - core_->resetValue(i)) < 0.002f;
        auto set = [this](int i, float v) { core_->guiBegin(i); core_->guiSet(i, v); core_->guiEnd(i); };
        set(pResponse, core_->param(pResponse) >= 0.5f ? 0.0f : 1.0f);
        for (int i = 0; i < 10; ++i)
            if (factory[i] && std::fabs(core_->param(i) - core_->resetValue(i)) > 1e-4f) set(i, core_->resetValue(i));
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        auto tip = [&](const Rect& r, const char* t, const char* s) {
            if (!r.contains(x, y)) return false;
            title = t;
            text = s;
            return true;
        };
        if (eng_->guiView.load(std::memory_order_relaxed) == 0) {
            if (tip(L::kDisplay, "Trail",
                    "Bigfoot stands on the lowest note you play (low notes left), one smaller one per chord note. The ground is the "
                    "filter: CUTOFF moves the cliff, RESO raises the peak, dots show how far ENV AMT opens it. The trees are "
                    "the spectrum, the stars are SPACE. Click: scope.")) return true;
        } else if (tip(L::kDisplay, "Scope", "The synth's output, locked to the lowest note you are playing. Click: trail.")) return true;
        if (readoutParam() < 0) {
            if (y < 78 && tip(L::kReadout, "Status",
                    walkFromParam(core_->param(pWalk)) ? "Voice mode, the patch's effects and the WALK riff: one bar per step, taller = higher note, brighter = accent, a dot = rest."
                                                       : "Voice mode, the patch's effects and what the mod wheel does on this patch.")) return true;
            if (tip(L::kReadout, "Out", "Output level from -48 to 0 dBFS with peak hold.")) return true;
        }
        if (tip(kClassicHit, "Classic knobs",
                "Lit: the knobs respond as in version 1.0 (sessions saved with it open this way). Dark: every knob works over its "
                "whole travel, CC11 and CC74 are active. Click to switch; knobs you did not turn keep the patch's sound.")) return true;
        if (tip(kLimitHit, "Limit", "Lights when the output is louder than -1 dBFS and gets rounded off. Turn VOLUME down.")) return true;
        if (tip(kMidiHit, "MIDI", "Flashes on every note, also on the ones WALK plays.")) return true;
        if ((x < 12 || x >= CW - 12) && y >= kCheekVentY - 4 && y <= kCheekVentY + kCheekVents * kCheekVentStep) {
            title = "Tubes";
            text = "They glow with the drive that is applied (DRIVE and EDGE) and how loud you play.";
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }

private:
    static constexpr int kW = L::kDisplay.x1 - L::kDisplay.x0 + 1, kH = L::kDisplay.y1 - L::kDisplay.y0 + 1;
    static constexpr int kFft = kScopeSize, kTreeStep = 5, kTrees = kW / kTreeStep, kPrints = 12;
    static constexpr float kPxOct = 25.2f, kLowHz = 22.0f;   // the trail: 22 Hz .. 14 kHz

    Engine* eng_;
    gui::KnobStyle style_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    std::vector<uint32_t> cap_[4];
    gui::Phosphor scope_;
    gui::Particles dust_{40};
    gui::Rng rng_{0xB16F007u};
    dsp::FFT fftA_, fftB_;
    std::vector<dsp::Cf> fftBuf_;
    std::vector<float> win_, power_, twR_, twI_;
    mutable char info_[80] = {};

    unsigned lastFrame_ = 0;
    bool cho_ = false, dly_ = false, rev_ = false;
    bool first_ = true, first1_ = true, notesSeen_ = false, foot_ = false, left_ = false;
    int lastNotes_ = 0, lastLimit_ = 0, flash_ = 0, limit_ = 0, stomp_ = 0, shake_ = 0, roar_ = 0, film_ = 0, still_ = 0, hop_ = 0;
    float level_ = 0, heat_ = 0, gain_ = 2.0f, hopH_ = 0;
    float cutOct_ = 9, topOct_ = 9, res_ = 0, bx_ = 40, tx_ = 40;
    float gy_[kW] = {}, top_[kW] = {}, tree_[kTrees] = {};
    int lead_ = -1;
    float vHz_[kLogical] = {}, vLev_[kLogical] = {}, kidHz_[kLogical] = {};
    int kidHop_[kLogical] = {};
    struct Print { int x = 0, life = 0; bool side = false; };
    Print prints_[kPrints];
    int printAt_ = 0;

    static float xOf(float hz) { return kPxOct * std::log2(hz / kLowHz); }
    static float hzOf(float x) { return kLowHz * std::exp2(x / kPxOct); }
    float restX() const { return std::min((float)(kW - 7), std::max(7.0f, xOf(eng_->scopeHz.load(std::memory_order_relaxed)))); }
    float gy(float x) const { return gy_[std::min(kW - 1, std::max(0, (int)std::lround(x)))]; }

    // ------------------------------------------------------------------------------------------------ display: trail
    // height of the ladder's response at every column, in display rows (small = up)
    static void response(const Patch& P, float fc, float k, float* y) {
        const float comp = 1.0f + P.bassComp * k;
        for (int x = 0; x < kW; ++x) {
            const float f = hzOf((float)x), w = f / fc;
            const float ar = 1.0f - w * w, ai = 2.0f * w;                 // (1 + jw)^2
            const float re = ar * ar - ai * ai + k, im = 2.0f * ar * ai;   // ^4 + k
            float p = comp * comp * (P.lp12 ? ar * ar + ai * ai : 1.0f) / std::max(1e-9f, re * re + im * im);
            if (P.hpHz > 0) { const float h = f / P.hpHz; p *= h * h / (1.0f + h * h); }
            const float db = 10.0f * std::log10(std::max(p, 1e-9f));
            y[x] = std::min(37.0f, std::max(11.0f, 28.0f - 0.68f * db));
        }
    }
    void ground(const Patch& P, float edge) {
        response(P, std::exp2(cutOct_), res_, gy_);
        response(P, std::exp2(topOct_), res_, top_);
        if (edge > 0.01f)   // EDGE: rocks from 250 Hz to 6 kHz
            for (int x = 88; x < 204; ++x) {
                const float w = std::min(1.0f, std::min((float)(x - 88) / 14.0f, (float)(204 - x) / 14.0f));
                static const float rock[7] = {0, 0.55f, 1.0f, 0.4f, 0.75f, 0.2f, 0.5f};
                gy_[x] = std::max(9.0f, gy_[x] - 5.5f * edge * w * rock[(x + (int)(hash((uint32_t)x / 7) & 3)) % 7]);
            }
    }
    // the treeline: peak of the real output spectrum per fifth of an octave
    void spectrum(int adv) {
        const float fall = std::pow(0.78f, (float)adv);
        for (float& t : tree_) t *= fall;
        if (eng_->outPeak.load(std::memory_order_relaxed) < 3e-4f) return;
        const float fs = (float)eng_->sampleRate();
        // the last 8192 samples tell low notes apart, the last 4096 follow quicker: used above 200 Hz
        for (int pass = 0; pass < 2; ++pass) {
            const int n = pass ? kFft / 2 : kFft;
            powerSpectrum(pass ? fftB_ : fftA_, n);
            const float perHz = (float)n / fs;
            auto mag2 = [&](int b) { return power_[(size_t)std::min(b, n / 2 - 1)]; };
            for (int t = 0; t < kTrees; ++t) {
                const float h0 = hzOf((float)(t * kTreeStep)), b0 = h0 * perHz, b1 = hzOf((float)((t + 1) * kTreeStep)) * perHz;
                if ((h0 >= 200.0f) != (pass == 1)) continue;
                float p = 0;
                if (b1 - b0 < 1.0f) {   // less than a bin wide: in between
                    const float b = 0.5f * (b0 + b1), fr = b - std::floor(b);
                    p = mag2((int)b) * (1.0f - fr) + mag2((int)b + 1) * fr;
                } else
                    for (int b = (int)std::ceil(b0); b <= (int)b1; ++b) p = std::max(p, mag2(b));
                const float db = 10.0f * std::log10(p * (16.0f / ((float)n * (float)n)) + 1e-12f);   // 0 dB = full-scale sine
                tree_[t] = std::max(tree_[t], gui::clamp01((db + 66.0f) / 60.0f));
            }
        }
    }
    // Hann-windowed power of the newest n samples: a real transform in a complex one of half the size
    void powerSpectrum(const dsp::FFT& fft, int n) {
        const int w = eng_->scopeWrite.load(std::memory_order_acquire), h = n / 2, skip = kFft / n;
        auto x = [&](int i) { return eng_->scope[(w - n + i) & (kScopeSize - 1)].load(std::memory_order_relaxed) * win_[(size_t)(i * skip)]; };
        for (int i = 0; i < h; ++i) fftBuf_[(size_t)i] = {x(2 * i), x(2 * i + 1)};
        fft.forward(fftBuf_.data());
        for (int k = 0; k < h; ++k) {
            const dsp::Cf a = fftBuf_[(size_t)k], b = fftBuf_[(size_t)((h - k) & (h - 1))];
            const float er = 0.5f * (a.r + b.r), ei = 0.5f * (a.i - b.i), qr = 0.5f * (a.i + b.i), qi = -0.5f * (a.r - b.r);
            const float cs = twR_[(size_t)(k * skip)], sn = twI_[(size_t)(k * skip)];   // exp(-2 pi i k / n)
            const float re = er + qr * cs - qi * sn, im = ei + qr * sn + qi * cs;
            power_[(size_t)k] = re * re + im * im;
        }
    }

    static void drawPose(Canvas& c, const Pose& s, int cx, int footY, bool left, uint32_t body, uint32_t shade, uint32_t face, bool blink) {
        const int x0 = cx - s.w / 2, y0 = footY - s.h + 1;
        auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= s.w || y >= s.h ? '.' : s.rows[y][left ? s.w - 1 - x : x]; };
        const Rect& D = L::kDisplay;
        for (int y = -1; y <= s.h; ++y)
            for (int x = -1; x <= s.w; ++x) {
                if (!D.contains(x0 + x, y0 + y)) continue;
                const char p = at(x, y);
                if (p == '.') {   // dark outline, so he stands out against the trees
                    if (at(x - 1, y) != '.' || at(x + 1, y) != '.' || at(x, y - 1) != '.' || (at(x, y + 1) != '.' && y < s.h - 1))
                        c.put(x0 + x, y0 + y, cScreen);
                } else c.put(x0 + x, y0 + y, p == '#' ? body : p == '+' ? shade : p == 'f' || (blink && y == 3) ? face : cScreen);
            }
    }

    void drawTrail(Canvas& c, const Patch& P) {
        const Rect& D = L::kDisplay;
        const int X0 = D.x0, Y0 = D.y0;
        const bool move = animated();
        const int jolt = shake_ == 3 || shake_ == 1 ? 1 : 0;
        // ---- sky: SPACE lights the stars, the moon is always there
        const int stars = cho_ || dly_ || rev_ ? (int)std::lround(core_->param(mSpace) * 34.0f) : 0;
        for (int i = 0; i < stars; ++i) {
            const uint32_t h = hash(0x51u + (uint32_t)i * 77u);
            const int x = (int)(h % (uint32_t)kW), y = (int)((h >> 9) % 17u);
            const bool tw = move && ((frame_ / 5 + (h >> 16)) & 15) == 0;
            c.put(X0 + x, Y0 + y, tw ? cAmb : (h >> 20) & 1 ? cAmbDim : cAmbMid);
        }
        for (int y = -4; y <= 4 && film_ == 0; ++y)
            for (int x = -4; x <= 4; ++x)
                if (x * x + y * y <= 18) c.put(X0 + 219 + x, Y0 + 6 + y, (x + 2) * (x + 2) + (y + 1) * (y + 1) <= 13 ? cScreen : cAmbMid);
        // ---- trees on the ground
        for (int t = 0; t < kTrees; ++t) {
            const uint32_t h = hash((uint32_t)t * 31u + 5u);
            const int tx = t * kTreeStep + 2;
            const float lv = tree_[t];
            const int hgt = std::max(2 + (int)(h & 1), (int)std::lround(lv * 24.0f));
            const int by = (int)std::lround(gy((float)tx)) + jolt;
            for (int k = 0; k <= hgt; ++k) {      // k = rows from the tip
                const int half = k == 0 ? 0 : std::min(2, (k + 1) / 3 + (k % 3 == 2 ? 1 : 0) - (k > 4 && k % 3 == 0 ? 1 : 0));
                const int y = by - hgt + k;
                if (y < 0) continue;
                const float deep = std::min(1.0f, (float)k / 15.0f);   // mist between the trunks: he stands out in front of it
                const uint32_t col = gui::mixColour(cAmbFaint, cAmbDim, (0.35f + 1.3f * lv) * (1.0f - 0.85f * deep));
                const uint32_t edge = gui::mixColour(cAmbFaint, cAmbMid, lv * (1.0f - deep));
                for (int x = -half; x <= half; ++x)
                    if ((unsigned)(tx + x) < (unsigned)kW) c.put(X0 + tx + x, Y0 + y, x == -half ? edge : col);
            }
        }
        // ---- where the envelope opens the filter to
        for (int x = 1; x < kW; x += 3)
            if (top_[x] < gy_[x] - 1.5f) c.put(X0 + x, Y0 + (int)std::lround(top_[x]), cAmbDim);
        // ---- ground
        const float sub = core_->param(pSub);
        const int subX = (int)xOf(130.0f);
        for (int x = 0; x < kW; ++x) {
            const int y0 = (int)std::lround(gy_[x]) + jolt;
            const int prev = x ? (int)std::lround(gy_[x - 1]) + jolt : y0;
            for (int y = y0 + 1; y < kH; ++y) {
                const uint32_t h = hash((uint32_t)(x * 131 + y * 7919));
                c.put(X0 + x, Y0 + y, (h & 15) == 0 ? cAmbFaint : gui::mixColour(cScreen, cAmbFaint, 0.45f));
            }
            // SUB: bedrock under the low end
            const int rock = x < subX ? (int)std::lround(sub * 7.0f * std::min(1.0f, (float)(subX - x) / 16.0f)) : 0;
            for (int k = 0; k < rock; ++k)
                if (kH - 1 - k > y0 + 1) c.put(X0 + x, Y0 + kH - 1 - k, (x + k * 5) % 9 == 0 ? cAmbFaint : lead_ >= 0 ? cAmbMid : cAmbDim);
            for (int y = std::min(y0, prev + 1); y <= std::max(y0, prev - 1); ++y)
                if (y < kH) c.put(X0 + x, Y0 + y, cAmbMid);
        }
        // ---- footprints: the notes of the last two seconds
        for (const Print& q : prints_) {
            if (!q.life) continue;
            const int y = std::min(kH - 2, (int)std::lround(gy((float)q.x)) + 2 + (q.side ? 1 : 0));
            const uint32_t col = gui::mixColour(cAmbFaint, cAmb, (float)q.life / 60.0f);
            c.fill(X0 + q.x - 1, Y0 + y, 3, 1, col);
            c.put(X0 + q.x + 2, Y0 + y - 1 + (q.side ? 0 : 1), col);
        }
        if (film_ == 0) drawViewLabel(c, "TRAIL", 0);   // behind him: low notes stand right under it
        // ---- the family: one per voice of a poly patch, as bright as its envelope
        if (P.mode == POLY)
            for (int s = 0; s < kLogical; ++s) {
                if (s == lead_ || vLev_[s] <= 0.02f) continue;
                const int x = std::min(kW - 5, std::max(4, (int)std::lround(xOf(std::max(20.0f, vHz_[s])))));
                if (std::fabs((float)x - bx_) < 4.0f) continue;
                const float b = 0.25f + 0.75f * gui::clamp01(vLev_[s] * 1.2f);
                const int up = move && kidHop_[s] == 2 ? 3 : move && kidHop_[s] == 1 ? 1 : 0;
                drawPose(c, kidHop_[s] || (move && ((frame_ / 9 + (unsigned)s) & 3) == 0) ? kKidB : kKidA, X0 + x,
                         Y0 + (int)std::lround(gy((float)x)) - 1 - up + jolt, s & 1, gui::mixColour(cAmbDim, cAmb, b), gui::mixColour(cAmbFaint, cAmbMid, b), cAmbDim, false);
            }
        drawBigfoot(c, move, jolt);
        dust_.each([&](const gui::Particle& p) {
            const int x = X0 + (int)p.x, y = Y0 + (int)p.y;
            if (D.contains(x, y)) c.put(x, y, gui::mixColour(cAmb, cAmbDim, p.age / (p.age + p.life)));
        });
        if (film_ > 0) drawFilm(c);
    }

    void drawBigfoot(Canvas& c, bool move, int jolt) {
        const int X0 = L::kDisplay.x0, Y0 = L::kDisplay.y0;
        const bool on = lead_ >= 0;
        const Pose* s = &kStand;
        bool blink = false;
        int up = 0, dx = 0;
        if (film_ > 0) s = &kLook;
        else if (roar_ > 0) s = &kRoar;
        else if (hop_ > 0) { s = hop_ == 2 ? &kStepB : &kStepA; up = (int)std::lround(hopH_ * (hop_ == 2 ? 1.0f : 0.55f)); }
        else if (on) {   // holding a note: the stride alternates from note to note, long notes make him sway
            s = foot_ ? &kStepA : &kStepB;
            if (stomp_ == 0 && move) { s = &kStand; dx = (int)std::lround(1.2f * std::sin((float)frame_ * 0.12f)); }
        } else if (move) {
            const unsigned t = (unsigned)still_;
            blink = t % 97 < 3 || (t % 97 > 6 && t % 97 < 9);
            if (t > 900) { s = &kSit; blink = t > 1500 || blink; }           // half a minute of silence: sits down, then dozes off
            else if (t % 330 > 285) { s = (t / 4) & 1 ? &kScratch : &kStand; if (s == &kStand) dx = 0; }
        }
        const float lv = on ? gui::clamp01(0.45f + 0.75f * vLev_[lead_]) : 0.45f;
        const uint32_t body = film_ > 0 ? cAmb : gui::mixColour(cAmbDim, cAmb, lv + 0.15f), shade = gui::mixColour(cAmbFaint, cAmbMid, 0.35f + 0.4f * lv);
        const int x = (int)std::lround(bx_) + dx, y = (int)std::lround(gy(bx_)) - 1 - up + (up ? 0 : jolt);
        drawPose(c, *s, X0 + x, Y0 + y, left_, body, shade, cAmbDim, blink);
        if (s == &kSit && still_ > 1500) {   // zzz
            const int p = (still_ / 12) % 8;
            static const char* const z[3] = {"###", ".#.", "###"};
            for (int r = 0; r < 3; ++r)
                for (int q = 0; q < 3; ++q)
                    if (z[r][q] == '#') c.put(X0 + x + (left_ ? -10 : 8) + p / 3 + q, Y0 + y - 12 - p + r, gui::mixColour(cAmbMid, cAmbFaint, (float)p / 8.0f));
        }
    }

    // click on him: 1.5 s of shaky evidence
    void drawFilm(Canvas& c) {
        const Rect& D = L::kDisplay;
        const uint32_t seed = frame_ / 2;
        for (int i = 0; i < 90; ++i) {
            const uint32_t h = hash(seed * 977u + (uint32_t)i);
            c.add(D.x0 + (int)(h % (uint32_t)kW), D.y0 + (int)((h >> 10) % (uint32_t)kH), 0x2A1808);
        }
        const int x = D.x0 + (int)bx_, y0 = D.y0 + (int)gy(bx_) - 22;
        const int xa = std::max(D.x0, x - 15), xb = std::min(D.x1, x + 15), ya = std::max(D.y0, y0), yb = std::min(D.y1, y0 + 25);
        for (int k = 0; k < 4; ++k) {
            c.put(xa + k, ya, cAmb); c.put(xb - k, ya, cAmb); c.put(xa + k, yb, cAmb); c.put(xb - k, yb, cAmb);
            c.put(xa, ya + k, cAmb); c.put(xb, ya + k, cAmb); c.put(xa, yb - k, cAmb); c.put(xb, yb - k, cAmb);
        }
        c.textR(D.x1 - 1, D.y0 + 2, "OCT 1967", cAmbMid);
        if ((film_ / 6) & 1) c.fill(D.x0 + 1, D.y0 + 2, 5, 5, cAmb);
    }

    // name of the view plus one dot per view: more behind a click
    void drawViewLabel(Canvas& c, const char* name, int view) {
        int mx, my;
        const bool hot = mouseAt(mx, my) && L::kDisplay.contains(mx, my);
        gui::CrtStyle s = crtStyle_;
        if (hot) s.dim = cAmbMid;
        gui::drawPanelLabel(c, L::kDisplay, name, s);
        const int x = L::kDisplay.x0 + Canvas::textW(name) + 5;
        for (int k = 0; k < 2; ++k) c.fill(x + 4 * k, L::kDisplay.y0 + 3, 2, 2, k == view ? cAmb : cAmbDim);
    }

    // ------------------------------------------------------------------------------------------------ display: scope
    void traceScope(int adv) {
        if (eng_->guiView.load(std::memory_order_relaxed) == 0) return;
        const double fs = eng_->sampleRate();
        const float hz = std::max(20.0f, std::min(2000.0f, eng_->scopeHz.load(std::memory_order_relaxed)));
        const int win = std::max(64, std::min(kScopeSize / 2 - 8, (int)(2.0 * fs / hz)));
        const int w = eng_->scopeWrite.load(std::memory_order_acquire);
        auto at = [&](int i) { return eng_->scope[i & (kScopeSize - 1)].load(std::memory_order_relaxed); };
        // Trigger on the phase of the fundamental (or of the octave below when an oscillator plays it), not on a zero
        // crossing: detuned oscillators and pulses keep moving their crossings, the picture would jump.
        // The window is two periods long, so the octave below fits exactly once and neither leaks into the other.
        auto phaseOf = [&](double f, double& mag) {
            const double dr = std::cos(6.283185307 * f / fs), di = -std::sin(6.283185307 * f / fs);
            double cr = 1, ci = 0, re = 0, im = 0;
            for (int i = 0; i < win; ++i) {
                const double v = at(w - win - 1 + i);
                re += v * cr; im += v * ci;
                const double t = cr * dr - ci * di;
                ci = cr * di + ci * dr;
                cr = t;
            }
            mag = std::sqrt(re * re + im * im);
            return std::atan2(im, re);
        };
        double m1 = 0, m2 = 0;
        const double p1 = phaseOf(hz, m1), p2 = phaseOf(0.5 * hz, m2);
        const bool low = m2 > 0.25 * m1;
        const double f = low ? 0.5 * hz : hz, turn = (low ? p2 : p1) + 1.5707963268;   // a rising sine starts at -90 degrees
        const double back = turn - 6.283185307 * std::floor(turn / 6.283185307);        // go back this far, less than one turn
        const int start = w - win - 1 - std::min(kScopeSize / 2 - win, (int)(back * fs / (6.283185307 * f)));
        // auto gain from the published peak (slow, display only)
        const float pk = eng_->outPeak.load(std::memory_order_relaxed);
        const float want = pk > 1e-3f ? 0.85f / pk : 2.0f;
        gain_ += (std::min(want, 20.0f) - gain_) * std::min(1.0f, 0.2f * (float)adv);
        const int mid = kH / 2;
        const float half = (float)(kH / 2 - 2) * gain_;
        scope_.decay(std::pow(0.5f, (float)adv));
        int prev = -1;
        for (int x = 0; x < kW; ++x) {
            const int i0 = start + (int)((long long)x * win / kW), i1 = start + (int)((long long)(x + 1) * win / kW);
            float lo = at(i0), hi = lo;
            for (int i = i0 + 1; i < i1; ++i) { const float v = at(i); lo = std::min(lo, v); hi = std::max(hi, v); }
            const int ylo = std::max(0, std::min(kH - 1, mid - (int)std::lround(hi * half)));
            const int yhi = std::max(0, std::min(kH - 1, mid - (int)std::lround(lo * half)));
            if (prev >= 0) scope_.vline(x, std::min(ylo, prev), std::max(yhi, prev), 190);
            scope_.vline(x, ylo, yhi, 255);
            prev = (ylo + yhi) / 2;
        }
    }
    void drawScope(Canvas& c) {
        const Rect& D = L::kDisplay;
        for (int k = 0; k <= 4; ++k) c.vline(D.x0 + k * (kW - 1) / 4, D.y0, D.y1, cAmbFaint, 2);
        c.hline(D.x0, D.x1, D.y0 + kH / 2, cAmbFaint, 2);
        c.hline(D.x0, D.x1, D.y0, cAmbFaint, 4);
        c.hline(D.x0, D.x1, D.y1, cAmbFaint, 4);
        scope_.draw(c, D.x0, D.y0, crtStyle_, 40);
        drawViewLabel(c, "SCOPE", 1);
    }

    // ------------------------------------------------------------------------------------------------ status column
    void drawStatus(Canvas& c, const Patch& P) {
        char mode[24], fx[24], wheel[24];
        const char* names[4] = {"POLY", "MONO", "LEGATO", "UNISON"};
        int used = 0;
        for (float l : vLev_) used += l > 0.02f;
        if (P.mode == POLY) std::snprintf(mode, sizeof mode, "POLY %d/%d", std::min(used, P.voices), P.voices);
        else if (P.mode == UNISON) std::snprintf(mode, sizeof mode, "UNISON X%d", P.voices);
        else std::snprintf(mode, sizeof mode, "%s", names[P.mode]);
        std::snprintf(fx, sizeof fx, "%s%s%s", cho_ ? "CHO " : "", dly_ ? "DLY " : "", rev_ ? "REV" : "");
        std::snprintf(wheel, sizeof wheel, "WHEEL %s", wheelName(P));
        const int walk = walkFromParam(core_->param(pWalk));
        const char* idle[3] = {mode, fx[0] ? fx : "DRY", walk || P.mwDest == MW_NONE ? nullptr : wheel};
        drawReadout(c, idle, 3, "OUT", level_, crtStyle_);
        if (walk && readoutParam() < 0) drawWalk(c, walk);
    }
    void drawWalk(Canvas& c, int walk) {
        const WalkPattern& W = walkPattern(walk);
        const int now = eng_->walkStep.load(std::memory_order_relaxed);
        const int cell = std::min(12, 102 / W.len), X = L::kReadout.x0;
        for (int i = 0; i < W.len; ++i) {
            const WalkStep& s = W.s[i];
            const int x = X + i * cell;
            const bool cur = i == now;
            if (s.gate == 0) { c.fill(x, 76, 2, 1, cur ? cAmb : cAmbDim); continue; }
            const int h = 2 + (s.semi + 2) * 6 / 14;
            const int w = s.gate > 100 ? cell : std::max(2, (cell - 1) * s.gate / 100);   // slides touch the next step
            c.fill(x, 77 - h, w, h, cur ? cAmb : s.accent ? cAmbMid : cAmbDim);
        }
    }
    void drawFoot(Canvas& c) {   // stamps on every note
        const int down = stomp_ > 1 ? 1 : 0;
        for (int y = 0; y < 13; ++y)
            for (int x = 0; x < 11; ++x)
                if (kFootRows[y][x] == '#') c.put(116 + x, 18 + down + y, stomp_ ? cAmb : cAmbMid);
    }

    // ------------------------------------------------------------------------------------------------ case
    void drawCase(Canvas& c) {
        buildTextures(c);
        gui::drawCrtScreen(c, crtStyle_);
        c.bevel(19, 9, 362, 88, 0x1A1816, 0x080707);   // inner bezel lip
        gui::drawSeparator(c, L::kSepTop, panel_);
        for (const Sec& s : kSecs) {
            const int tw = Canvas::textW(s.title), cx = (std::max(14, s.x0) + std::min(385, s.x1) + 1) / 2, tl = cx - tw / 2, tr = tl + tw - 1;
            const int xa = s.x0 + 4, xb = s.x1 - 4;
            c.hline(xa, tl - 4, L::kBracketY, panel_.bracket);
            c.hline(tr + 4, xb, L::kBracketY, panel_.bracket);
            c.vline(xa, L::kBracketY, L::kBracketY + 3, panel_.bracket);
            c.vline(xb, L::kBracketY, L::kBracketY + 3, panel_.bracket);
            c.text(tl + 1, L::kTitleY + 1, s.title, panel_.inkHi);
            c.text(tl, L::kTitleY, s.title, panel_.ink);
            if (s.x0 > 14) {
                c.vline(s.x0 - 1, L::kPanelY0, L::kPanelY1, panel_.grooveLo);
                c.vline(s.x0, L::kPanelY0, L::kPanelY1, panel_.grooveHi);
                screw(c, s.x0, L::kPanelY0 + 2);
            }
        }
    }
    // small brass screw head at the top of a section groove (bx = the groove's light line)
    static void screw(Canvas& c, int bx, int y) {
        c.fill(bx - 2, y - 1, 4, 3, cBrass);
        c.hline(bx - 1, bx, y - 2, cBrassHi);
        c.vline(bx - 3, y - 1, y + 1, cBrassHi);
        c.hline(bx - 1, bx, y + 2, cBrassLo);
        c.vline(bx + 2, y - 1, y + 1, cBrassLo);
        c.hline(bx - 2, bx + 1, y, cBrassLo);   // slot
    }

    // walnut grain + brushed metal
    static void buildTextures(Canvas& c) {
        for (int y = 0; y < CH; ++y) {
            const float rowv = (float)((int)(hash((uint32_t)y * 7919u) & 15) - 7) * 0.0045f;
            for (int x = 12; x < CW - 12; ++x) {
                const uint32_t h = hash((uint32_t)(y * 977 + (x / 7) * 13));
                float v = rowv + (float)((int)(h & 7) - 3) * 0.003f;
                if ((hash((uint32_t)(y * 131 + x / 23)) & 31) == 0) v += 0.018f;   // longer streaks
                c.put(x, y, gui::mixColour(cPanel, v > 0 ? 0x3A3631 : 0x000000, std::fabs(v) * 3.0f));
            }
        }
        for (int side = 0; side < 2; ++side) {
            const int x0 = side ? CW - 12 : 0;
            for (int y = 0; y < CH; ++y)
                for (int xx = 0; xx < 12; ++xx) {
                    const float fx = (float)xx + (side ? 37.0f : 0.0f), fy = (float)y;
                    const float wave = std::sin(fy * 0.045f + fx * 0.55f + 2.5f * std::sin(fy * 0.013f + fx * 0.21f));
                    const float ring = std::sin(fx * 1.9f + 6.0f * wave);
                    const float t = 0.5f + 0.35f * ring + 0.15f * (float)((int)(hash((uint32_t)(y * 31 + (int)fx * 7)) & 15) - 7) / 7.0f;
                    uint32_t col = t < 0.5f ? gui::mixColour(cWoodDark, cWood, t * 2.0f) : gui::mixColour(cWood, cWoodLight, (t - 0.5f) * 2.0f);
                    if (xx == (side ? 0 : 11)) col = gui::mixColour(col, 0x000000, 0.55f);          // seam to the panel
                    if (xx == (side ? 11 : 0)) col = gui::mixColour(col, cWoodHi, 0.35f);           // outer edge highlight
                    if (y == 0 || y == CH - 1) col = gui::mixColour(col, 0x000000, 0.4f);
                    // moss creeps up from the floor
                    const int grow = 6 + (int)(hash((uint32_t)(x0 + xx) * 53u) % 13u) + (side ? xx : 11 - xx) / 2;
                    if (CH - 1 - y < grow && (hash((uint32_t)(y * 613 + x0 + xx)) & 7) > (uint32_t)((CH - 1 - y) * 6 / grow))
                        col = hash((uint32_t)(y * 71 + xx * 3)) & 1 ? cMoss : cMossDark;
                    c.put(x0 + xx, y, col);
                }
            for (int k = 0; k < kCheekVents; ++k) {   // slots the tubes shine through
                const int y = kCheekVentY + k * kCheekVentStep;
                c.fill(x0 + 3, y, 6, 3, 0x0C0603);
                c.hline(x0 + 3, x0 + 8, y - 1, cWoodDark);
                c.hline(x0 + 3, x0 + 8, y + 3, cWoodHi);
            }
        }
        for (int x = 12; x < CW - 12; ++x) { c.put(x, 0, cPanelHi); c.put(x, CH - 1, cPanelLo); }
    }

    void drawTubes(Canvas& c) {
        const float t = gui::clamp01(heat_ * 1.3f);
        if (t < 0.01f) return;
        const float mid = (float)kCheekVentY + 0.5f * (float)((kCheekVents - 1) * kCheekVentStep) + 1.0f, half = 46.0f;
        for (int side = 0; side < 2; ++side) {
            const int x0 = side ? CW - 12 : 0;
            for (int y = kCheekVentY - 14; y < kCheekVentY + kCheekVents * kCheekVentStep + 8; ++y) {   // warm wood
                const float d = 1.0f - std::fabs((float)y - mid) / half;
                for (int x = 1; x < 11; ++x) c.blend(x0 + x, y, 0xFF6A18, gui::clamp01(d) * 0.5f * t);
            }
            for (int k = 0; k < kCheekVents; ++k) {
                const int y = kCheekVentY + k * kCheekVentStep;
                const float flick = animated() ? 0.06f * (float)((int)(hash(frame_ / 3 + (unsigned)(k + side * 9)) & 7) - 3) / 3.0f : 0.0f;
                const float g = gui::clamp01(t * (1.0f + flick) * (1.0f - 0.09f * (float)std::abs(k - kCheekVents / 2)));
                for (int x = 0; x < 6; ++x) {
                    const float e = x == 0 || x == 5 ? 0.6f : 1.0f;
                    c.put(x0 + 3 + x, y, gui::mixColour(0x0C0603, 0xE8480C, g * e * 0.75f));
                    c.put(x0 + 3 + x, y + 1, gui::mixColour(0x0C0603, 0xFFC060, g * e));
                    c.put(x0 + 3 + x, y + 2, gui::mixColour(0x0C0603, 0xFF7A1C, g * e * 0.9f));
                }
            }
        }
    }

    // ------------------------------------------------------------------------------------------------ knob caps
    void buildCaps() {   // cream caps, light from the top-left; [3] = WALK, a dark selector cap
        for (int i = 0; i < 4; ++i) {
            const gui::KnobGeom& g = gui::knobGeom(i == 3 ? KnobSize::Small : (KnobSize)i);
            const int R = g.cap;
            cap_[i].assign((size_t)(2 * R + 1) * (2 * R + 1), 0);
            for (int dy = -R; dy <= R; ++dy)
                for (int dx = -R; dx <= R; ++dx) {
                    const int d2 = dx * dx + dy * dy;
                    if (d2 > R * R + R / 2 + 1) continue;
                    const float l = (float)(-dx - dy) / ((float)R * 1.41421356f);
                    uint32_t col = gui::mixColour(0xB8A27A, 0xF6EBD0, 0.5f + 0.5f * l);
                    if (d2 > (R - 1) * (R - 1) + R / 2) col = l > 0 ? 0xFFF6E0 : 0x6E5C40;      // rim
                    else if (g.ridges && d2 <= 3 * 3 + 2) col = gui::mixColour(col, 0xD9C8A2, 0.6f);   // centre dimple
                    if (i == 3) {
                        col = gui::mixColour(0x6A3416, 0xB8622C, 0.5f + 0.5f * l);
                        if (d2 > (R - 1) * (R - 1) + R / 2) col = l > 0 ? 0xE08A4C : 0x3A1C0C;
                    }
                    cap_[i][(size_t)((dy + R) * (2 * R + 1) + dx + R)] = col | 0xFF000000u;
                }
        }
    }
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        const gui::KnobGeom& g = gui::knobGeom(k.size);
        // brass dot on the ring: where the patch itself puts this knob
        const double a = (225.0 - std::lround(gui::clamp01(core_->resetValue(k.param)) * (float)(g.dots - 1)) * 270.0 / (g.dots - 1)) * 3.14159265358979 / 180.0;
        c.fill((int)std::lround(k.cx + g.ring * std::cos(a)) - 1, (int)std::lround(k.cy - g.ring * std::sin(a)) - 1, 2, 2, cBrassHi);
        const bool walk = k.param == pWalk;
        const std::vector<uint32_t>& px = cap_[walk ? 3 : (int)k.size];
        const int R = g.cap, W = 2 * R + 1;
        for (int y = 0; y < W; ++y)
            for (int x = 0; x < W; ++x)
                if (const uint32_t p = px[(size_t)(y * W + x)]) c.put(k.cx - R + x, k.cy - R + y, p & 0xFFFFFF);
        gui::drawKnobPointer(c, k.cx, k.cy, std::max(2.0f, (float)R * 0.36f), (float)R - 1.0f, v, 2.0f, walk ? 0xFFE8C0 : 0x2A1A10);
    }
};

} // namespace

gui::Editor* createBigfootEditor(PluginCore* core, bigfoot::Engine* eng) { return new BigfootEditor(core, eng); }
void bigfootEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
