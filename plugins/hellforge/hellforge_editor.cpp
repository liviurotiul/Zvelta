// Hellforge editor: scorched black iron, a blood-red CRT and one molten knob. The screen is a forge at work
// (hellforge_forge.h): a furnace whose fire is the output spectrum, and a blade under a power hammer that is the
// output waveform. DRIVE is the hearth of the panel: its cap is cooling lava, and the cracks around it glow with the
// knob and with the level. 13 knobs, so narrower columns than the usual grid.
#include "hellforge_editor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "dsp/fft.h"
#include "hellforge_engine.h"
#include "hellforge_forge.h"

namespace {

using gui::Canvas;
using hf::Forge;
using hf::heatColour;
namespace L = gui::layout;

const int CW = 400, CH = 270;
const uint32_t cInk = 0xCFC6BC;
const uint32_t cBezel = 0x0E0D0D, cBezelHi = 0x3C3836, cBezelLo = 0x050404;
const uint32_t cScreen = 0x0C0302;
const uint32_t cRed = 0xFF3A26, cRedMid = 0xD02A1A, cRedDim = 0xB83020, cRedBar = 0x8C1A10, cRedFaint = 0x3A0A06;
const uint32_t cYellow = 0xE8B020;
const uint32_t cGrooveLo = 0x050404, cGrooveHi = 0x3A3634;

// ---------------------------------------------------------------- layout: one hero, six columns of two
const int kHeroX = 43;
const int kStdTop = L::kRowTop, kStdBottom = L::kRowBottom;           // standard knobs
const int kSmTop = L::kRowTop + 3, kSmBottom = L::kRowBottom + 3;     // small ones: their value windows line up with the others
struct Title { const char* text; int x0, x1; };
const Title kTitles[] = {{"DRIVE", 14, 129}, {"BODY", 131, 228}, {"ENV", 230, 286}, {"RHYTHM", 288, 336}, {"OUTPUT", 337, 385}};
const int kSeams[] = {130, 229, 287, 337};

const gui::Rect kVoiceLed{298, 253, 339, 268}, kLimitLed{340, 253, 381, 268};   // bottom strip, right-aligned by the toolkit

uint32_t rgb(int r, int g, int b) {
    r = std::max(0, std::min(255, r)); g = std::max(0, std::min(255, g)); b = std::max(0, std::min(255, b));
    return (uint32_t)(r << 16 | g << 8 | b);
}
uint32_t hash(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

void hazard(Canvas& c, int x0, int y0, int w, int h) {
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            c.put(x0 + x, y0 + y, (((x + y) / 4) & 1) ? 0x141210 : cYellow);
    c.bevel(x0 - 1, y0 - 1, w + 2, h + 2, 0x050505, 0x4A4642);
}

// what the mod wheel does on a patch, the most audible job first; returns the number of jobs
int wheelJobs(const hf::Patch& p, const char* (&out)[4]) {
    const hf::ModWheel& m = p.mw;
    int n = 0;
    auto add = [&](bool on, const char* name) {
        if (!on || n >= 4) return;
        for (int i = 0; i < n; ++i) if (!std::strcmp(out[i], name)) return;
        out[n++] = name;
    };
    add(m.lfoSteps, "WOBBLE");
    add(m.chopX2, "GATE X2");
    add(m.pmDivHalf, "PEDAL X2");
    add(m.sliceMul != 1, "SLICES");
    add(m.revProbTo >= 0, "REVERSE");
    add(m.starveTo >= 0, "SPUTTER");
    add(m.howlHTo > 0 || m.howlG != 0, "HOWL");
    add(m.octMixTo > 0, "OCTAVE");
    add(m.rotTo >= 0, "BIT TABLE");
    add(m.bits != 0 || m.crushKeyTo > 0 || m.crushMix != 0, "CRUSHER");
    add(m.pulserMsTo > 0, "THIN PULSE");
    add(m.penvSt != 0, "DIVE");
    add(m.riseMul != 1, "RISE");
    add(m.o2St != 0, "OSC PITCH");
    add(m.vowel != 0, "VOWEL");
    add(m.demon != 0, "DEEP VOICE");
    add(m.nzRateMul != 1, "BUZZ");
    add(m.fmIndex != 0, "FM");
    add(m.combMix != 0 || m.combFbTo != 0, "COMB");
    add(m.lfoCut != 0, "WAH");
    add(m.lfoAmp != 0, "TREMOLO");
    add(m.vibCents != 0, "VIBRATO");
    add(m.envOct != 0 || m.fdecMul != 1, "SNAP");
    add(m.driveDb != 0 || m.preDb != 0, "DRIVE");
    add(m.cutOct != 0, "FILTER");
    add(m.phDepth != 0 || m.phRateMul != 1, "PHASER");
    add(m.lfoRateMul != 1, "LFO SPEED");
    add(m.humDb != 0, "HUM");
    add(m.wowMul != 1, "TAPE WOW");
    add(m.revMul != 1, "REVERB");
    add(m.res != 0, "RESONANCE");
    return n;
}

class HellforgeEditor : public gui::Editor {
public:
    HellforgeEditor(PluginCore* core, const hf::Engine* eng) : Editor(core, CW, CH, 2), eng_(eng) {
        using gui::KnobSize;
        addKnob(hf::K_DRIVE, kHeroX, L::kHeroY, KnobSize::Hero);
        auto pair = [this](int cx, int top, int bottom, bool std_) {
            addKnob(top, cx, std_ ? kStdTop : kSmTop, std_ ? KnobSize::Standard : KnobSize::Small);
            addKnob(bottom, cx, std_ ? kStdBottom : kSmBottom, std_ ? KnobSize::Standard : KnobSize::Small);
        };
        pair(101, hf::K_TONE, hf::K_GRIT, true);
        pair(155, hf::K_SUB, hf::K_PUNCH, false);
        pair(204, hf::K_DOUBLE, hf::K_CAB, false);
        pair(258, hf::K_ATTACK, hf::K_RELEASE, true);
        pair(312, hf::K_MOTION, hf::K_CHOP, false);
        pair(361, hf::K_SPACE, hf::K_VOLUME, false);
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = 0x000000;
        style_.ringOn = cRed;
        style_.ringGlow = 0x7A140A;
        style_.ringOff = 0x3A2622;
        style_.shadow = 0x080707;
        style_.lcdBg = cScreen;
        style_.lcdText = cRedMid;
        style_.lcdActive = 0xFF6A50;
        style_.lcdLo = 0x050404;
        style_.lcdHi = 0x3A3533;
        style_.pointer = 0xF2E6DC;
        style_.activeLabelBg = cRed;
        style_.activeLabel = 0x120404;

        crtStyle_.screen = cScreen;
        crtStyle_.bright = cRed;
        crtStyle_.mid = cRedMid;
        crtStyle_.dim = cRedDim;
        crtStyle_.bar = cRedBar;     // the text colour `dim` is too bright behind the selected category
        crtStyle_.faint = cRedFaint;
        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;

        panel_.ink = cInk;
        panel_.inkHi = 0x000000;     // engraving shadow on the black metal
        panel_.bracket = 0x6E6660;   // ink at ~50 % over the scorched case
        panel_.grooveLo = cGrooveLo;
        panel_.grooveHi = cGrooveHi;
        panel_.shadow = 0x000000;
        panel_.accent = cRed;

        presetTip_[0] = "Loads the previous patch with its knob settings.";
        presetTip_[2] = "Loads the next patch with its knob settings.";

        fft_.init(kFft);
        buf_.resize(kFft);
        for (int i = 0; i < kFft; ++i) window_[(size_t)i] = 0.5f - 0.5f * std::cos(2.0f * 3.14159265f * (float)i / (float)(kFft - 1));
        for (float& h : hold_) h = -100.f;
        lastNote_ = eng_->noteCount.load(std::memory_order_acquire);   // no blow just for opening the window
        buildLava();
        buildCracks();
    }

protected:
    void paint(Canvas& c) override {
        const bool first = !painted_;
        if (first || frame_ != lastFrame_) {   // while a knob is dragged there are more paints than frames
            advance(first);
            lastFrame_ = frame_;
            painted_ = true;
        }
        background(c, [this](Canvas& b) { drawCase(b); });
        drawCracks(c);

        gui::drawCrtHeader(c, "HELLFORGE", "DISTORTION SYNTH", nullptr, crtStyle_);
        drawPresets(c, crtStyle_);
        forge_.draw(c, crtStyle_);
        drawStatus(c);
        drawKnobs(style_);

        const gui::StripLed leds[2] = {{"VOICE", cRed, eng_->voicesActive.load(std::memory_order_relaxed) > 0 && stale_ <= 5},
                                       {"LIMIT", cYellow, limit_ > 1.0f}};
        gui::drawBottomStrip(c, "HELLFORGE", pluginDescriptor().version,
                             [](Canvas& cv, int x, int y) { hazard(cv, x, y, 28, 9); }, leds, 2, panel_);
    }

    // the cap of DRIVE: a crust over lava. It turns with the knob; the cracks glow with the setting and the level.
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        if (k.size != gui::KnobSize::Hero) return;
        const float a = (v - 0.5f) * 4.712389f, ca = std::cos(a), sa = std::sin(a), t = lavaHeat(v);
        for (int y = -14; y <= 14; ++y)
            for (int x = -14; x <= 14; ++x) {
                const int d2 = x * x + y * y;
                if (d2 > 14 * 14 + 2) continue;
                const int u = kLava / 2 + (int)std::lround((float)x * ca + (float)y * sa), w = kLava / 2 + (int)std::lround((float)y * ca - (float)x * sa);
                const float crack = lava_[w][u], light = 0.5f - (float)(x + y) / 44.0f;
                const uint32_t crust = gui::mixColour(0x16100E, 0x5A4A44, gui::clamp01(light * (0.75f + 0.25f * crack)));
                const float glow = crack * (0.25f + 0.85f * t);
                c.put(k.cx + x, k.cy + y, crack > 0.25f ? gui::mixColour(crust, heatColour(0.25f + 0.75f * glow), gui::clamp01(crack * 1.3f)) : gui::addColour(crust, gui::mixColour(0, 0x5A1608, t * 0.6f)));
            }
        gui::drawKnobPointer(c, k.cx, k.cy, 4.f, 17.f, v, 3.6f, 0x120806);
        gui::drawKnobPointer(c, k.cx, k.cy, 4.f, 17.f, v, 2.0f, style_.pointer);
    }

    bool clickableAt(int x, int y) override { return Forge::furnace().contains(x, y); }
    bool onClick(int x, int y, bool) override {
        if (!Forge::furnace().contains(x, y)) return false;
        forge_.poke();
        return true;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        const hf::Patch& p = hf::patch(patchIndex());
        switch (gui::hitPresetSelector(x, y)) {
        case 1: title = "Previous patch"; text = presetTip_[0]; return true;
        case 2:
            std::snprintf(tip_, sizeof tip_, "%s.\nClick for the list of patches. A * after the number means a knob was turned since the patch was loaded.", p.tag);
            title = p.name; text = tip_;
            return true;
        case 3: title = "Next patch"; text = presetTip_[2]; return true;
        default: break;
        }
        if (Forge::furnace().contains(x, y)) {
            const float at = gui::clamp01(((float)(x - Forge::mouth().x0) + 0.5f) / (float)(Forge::mouth().x1 - Forge::mouth().x0 + 1));
            const float hz = 40.0f * std::pow(400.0f, at);
            if (hz < 1000.0f) std::snprintf(tipTitle_, sizeof tipTitle_, "Furnace: spectrum, %.0f Hz here", hz);
            else std::snprintf(tipTitle_, sizeof tipTitle_, "Furnace: spectrum, %.1f kHz here", hz * 0.001f);
            title = tipTitle_;
            text = "The fire is the output spectrum: 40 Hz at the left, 16 kHz at the right, 60 dB high, the loudest band reaches the top. "
                   "The jaws bite when CHOP or a stutter cuts the sound. The eyes flare when the patch feeds back.";
            return true;
        }
        if (Forge::marks().contains(x, y) && pattern_ != Forge::PT_NONE) {
            static const char* const kText[5] = {"", "The rhythm of the CHOP gate: a mark is a step that sounds. The bright one is playing.",
                                                 "The stutter: a mark is a step that repeats what was just played. The bright one is playing. CHOP sets the step length.",
                                                 "The patch turns its own pedal knobs, one setting per step: high marks are hot settings. MOTION sets how far.",
                                                 "The vowel of each step, from A (low) to I (high). MOTION sets how far the mouth moves."};
            static const char* const kName[5] = {"", "Pattern: chop", "Pattern: stutter", "Pattern: pedal moves", "Pattern: vowels"};
            title = kName[pattern_]; text = kText[pattern_];
            return true;
        }
        if (L::kDisplay.contains(x, y)) {
            title = "Blade: waveform";
            text = "The blade is the output waveform, about three periods of the last note, always drawn at full height. Its colour is the level: "
                   "red is quiet, yellow is loud. The hammer falls with every note, harder with velocity.";
            return true;
        }
        if (L::kReadout.contains(x, y)) {
            const char* job[4];
            const int n = wheelJobs(p, job);
            int at = std::snprintf(tip_, sizeof tip_, "How the patch plays, what the mod wheel does (here: ");
            for (int i = 0; i < n && at < (int)sizeof tip_ - 1; ++i) at += std::snprintf(tip_ + at, sizeof tip_ - (size_t)at, "%s%s", i ? ", " : "", job[i]);
            if (at < (int)sizeof tip_ - 1)
                std::snprintf(tip_ + at, sizeof tip_ - (size_t)at, "%s), the gain of the compressor (+ lifts quiet parts), and the output level from -48 to 0 dB.", n ? "" : "nothing");
            title = "Readout"; text = tip_;
            return true;
        }
        if (kVoiceLed.contains(x, y)) { title = "VOICE"; text = "Lit while a note is sounding."; return true; }
        if (kLimitLed.contains(x, y)) {
            title = "LIMIT";
            text = "Lit when the output limiter takes off more than 1 dB. Louder is not possible from here: turn VOLUME or SUB down for more punch.";
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }

    const char* presetInfo(int i) const override {
        const hf::Patch& p = hf::patch(i);
        const char* job[4];
        if (wheelJobs(p, job) > 0) std::snprintf(info_, sizeof info_, "%s / WHEEL: %s", p.tag, job[0]);
        else std::snprintf(info_, sizeof info_, "%s", p.tag);
        return info_;
    }

private:
    static constexpr int kFft = 2048, kLava = 45;
    const hf::Engine* eng_;
    gui::KnobStyle style_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    Forge forge_;
    bool painted_ = false;
    unsigned lastFrame_ = 0;
    int lastNote_ = 0, lastPos_ = -1, stale_ = 0, pattern_ = 0;
    dsp::FFT fft_;
    std::vector<dsp::Cf> buf_;
    float window_[kFft];
    float hold_[Forge::kBands], ref_ = -100.f;
    float scope_[hf::Engine::kScope] = {}, shown_[Forge::kWave] = {};
    float out_ = 0, limit_ = 0;
    float lava_[kLava][kLava] = {};
    struct Crack { int16_t x, y; float dist, seed; };
    std::vector<Crack> cracks_;
    char tip_[420] = {}, tipTitle_[48] = {};
    mutable char info_[80] = {};

    int patchIndex() const { return core_->currentProgram(); }
    // DRIVE in dB (what its value shows, 42 = the most), hotter while something plays
    float lavaHeat(float knob) const {
        const hf::Patch& p = hf::patch(patchIndex());
        const bool fuzz = p.blend > 0 || p.velBlend > 0;
        const float db = p.chainOn ? std::max(fuzz ? hf::laneDriveDb(p.fuzzDb, knob) : 0.0f, p.blend < 1 ? hf::laneDriveDb(p.tubeDb, knob) : 0.0f) : 0.0f;
        return gui::clamp01(db / 42.0f * (0.36f + 0.60f * forge_.heat()));
    }

    // ---------------------------------------------------------------- once per frame
    void advance(bool first) {
        const int M = hf::Engine::kScope, pos = eng_->scopePos.load(std::memory_order_acquire);
        // nothing new for a while: the host has stopped the plugin, so let the picture settle
        if (pos != lastPos_ || first) { lastPos_ = pos; stale_ = 0; }
        else if (stale_ < 1000) ++stale_;
        const bool live = stale_ <= 5;
        for (int i = 0; i < M; ++i) scope_[i] = live ? eng_->scope[(pos + i) & (M - 1)].load(std::memory_order_relaxed) : 0.0f;

        Forge::In in;
        double sum = 0;
        float pk = 0;
        for (int i = M - 2048; i < M; ++i) { sum += (double)scope_[i] * scope_[i]; pk = std::max(pk, std::fabs(scope_[i])); }
        const float rms = 10.0f * (float)std::log10(sum / 2048.0 + 1e-12);
        in.level = gui::clamp01((rms + 50.0f) / 42.0f);
        out_ = gui::clamp01((20.0f * std::log10(pk + 1e-6f) + 48.0f) / 48.0f);
        limit_ = live ? eng_->limitDb.load(std::memory_order_relaxed) : 0.0f;
        spectrum(in);
        waveform(in, first);

        const int notes = eng_->noteCount.load(std::memory_order_acquire);
        if (notes != lastNote_) { lastNote_ = notes; in.hit = std::max(0.05f, eng_->noteVel.load(std::memory_order_relaxed)); }
        const bool sounding = live && eng_->voicesActive.load(std::memory_order_relaxed) > 0;
        in.gate = live ? gui::clamp01(eng_->chopGate.load(std::memory_order_relaxed)) : 1.0f;
        in.howl = live ? gui::clamp01(eng_->howlPeak.load(std::memory_order_relaxed) * 5.0f) : 0.0f;
        in.motion = animated();
        pattern(in, sounding);
        pattern_ = in.pattern;
        forge_.step(in, first);
    }

    void spectrum(Forge::In& in) {
        const float* s = scope_ + hf::Engine::kScope - kFft;
        for (int i = 0; i < kFft; ++i) buf_[(size_t)i] = {s[i] * window_[i], 0.0f};
        fft_.forward(buf_.data());
        const double bin = eng_->scopeRate() / kFft;
        auto power = [&](int k) { const dsp::Cf& b = buf_[(size_t)k]; return b.r * b.r + b.i * b.i; };
        float top = -100.f;
        for (int b = 0; b < Forge::kBands; ++b) {
            const double f0 = 40.0 * std::pow(400.0, (double)b / Forge::kBands) / bin, f1 = 40.0 * std::pow(400.0, (double)(b + 1) / Forge::kBands) / bin;
            float m = 0;
            if (f1 - f0 < 1.5) {   // narrower than a bin: read between two
                const double f = std::max(1.0, 0.5 * (f0 + f1));
                const int k = (int)f;
                const float t = (float)(f - k);
                m = power(k) * (1.0f - t) + power(k + 1) * t;
            } else
                for (int k = std::max(1, (int)f0); k <= std::min(kFft / 2 - 1, (int)f1); ++k) m = std::max(m, power(k));
            const float db = 10.0f * std::log10(m + 1e-12f) - 62.0f + 2.5f * std::log2(0.8f * (float)b + 2.0f);   // tilt: pink looks flat
            hold_[b] = std::max(-100.f, db > hold_[b] ? db : hold_[b] - 3.0f);
            top = std::max(top, hold_[b]);
        }
        // auto-range: the loudest band sits near the top, 60 dB below it are shown. The reference jumps up at once and
        // falls slowly, and never below -36 dB, so noise is not blown up.
        ref_ = top > ref_ ? top : std::max(top, ref_ - 0.4f);
        const float hi = std::max(-36.0f, ref_) + 1.0f;
        for (int b = 0; b < Forge::kBands; ++b) in.band[b] = gui::clamp01((hold_[b] - hi + 60.0f) / 60.0f);
    }

    // about three periods of the newest note, started where the picture changes least
    void waveform(Forge::In& in, bool first) {
        const int M = hf::Engine::kScope, W = Forge::kWave;
        const float period = (float)eng_->scopeRate() / std::max(20.0f, eng_->noteHz.load(std::memory_order_relaxed));
        const int span = std::max(W, std::min(2900, (int)(3.0f * period)));
        const float step = (float)span / (float)W;
        float pk = 1e-3f;
        for (int i = M - 2048; i < M; ++i) pk = std::max(pk, std::fabs(scope_[i]));
        const float scale = std::min(40.0f, 1.0f / pk);   // full height, but silence is not blown up
        const int last = M - span - 2, from = std::max(1, last - std::max(64, std::min((int)(1.2f * period), 1100)));
        int best = last, tried = 0;
        float bestErr = 1e9f;
        for (int i = last; i > from && tried < 48; --i) {
            if (!(scope_[i - 1] < 0.0f && scope_[i] >= 0.0f)) continue;
            ++tried;
            if (first) { best = i; break; }
            float err = 0;
            for (int x = 0; x < W; x += 2) err += std::fabs(scope_[i + (int)((float)x * step)] * scale - shown_[x]);
            if (err < bestErr) { bestErr = err; best = i; }
        }
        for (int x = 0; x < W; ++x) {   // the largest sample of each column, so no edge gets lost
            const int a = best + (int)((float)x * step), b = std::max(a + 1, best + (int)((float)(x + 1) * step));
            float v = scope_[a];
            for (int i = a + 1; i < b && i < M; ++i) if (std::fabs(scope_[i]) > std::fabs(v)) v = scope_[i];
            shown_[x] = in.wave[x] = v * scale;
        }
    }

    // the 16 steps that shape the sound right now
    void pattern(Forge::In& in, bool sounding) const {
        const hf::Patch& p = hf::patch(patchIndex());
        const int chop = hf::chopIndex(core_->param(hf::K_CHOP));
        const bool stutter = hf::isStutterPatch(p) && (chop > 0 || p.stAlways);
        auto load = [](const std::atomic<int>& a) { return a.load(std::memory_order_relaxed) & 15; };
        if (stutter) {
            in.pattern = Forge::PT_STUTTER; in.step = load(eng_->stepStutter);
            for (int i = 0; i < 16; ++i) in.mark[i] = (p.stMask >> i) & 1 ? 1.0f : 0.0f;
            if (sounding && in.mark[in.step] > 0) in.gate = std::min(in.gate, 0.35f);   // it chews on the repeats
        } else if (chop > 0 && !hf::isStutterPatch(p)) {
            in.pattern = Forge::PT_CHOP; in.step = load(eng_->stepChop);
            for (int i = 0; i < 16; ++i) in.mark[i] = (p.chopPattern >> i) & 1 ? 1.0f : 1.0f - p.chopDepth;
        } else if (p.pmShape == hf::SHP_SEQ && hf::hasMotion(p)) {
            in.pattern = Forge::PT_PEDAL; in.step = load(eng_->stepPedal);
            const float depth = std::min(1.0f, 2.0f * core_->param(hf::K_MOTION));
            for (int i = 0; i < 16; ++i) in.mark[i] = 0.5f + 0.5f * p.pmSeq[i] * depth;
        } else if (p.lfoShape == hf::SHP_STEP16) {
            in.pattern = Forge::PT_VOWEL; in.step = load(eng_->stepVowel);
            const float depth = std::min(1.0f, 2.0f * core_->param(hf::K_MOTION));
            for (int i = 0; i < 16; ++i) in.mark[i] = 0.25f + 0.1875f * p.step16[i] * depth;
        }
        if (!sounding) in.step = -1;
    }

    void drawStatus(Canvas& c) {
        const hf::Patch& p = hf::patch(patchIndex());
        const int vox = stale_ <= 5 ? eng_->voicesActive.load(std::memory_order_relaxed) : 0;
        char mode[32], wheel[32], comp[32];
        if (p.vmode == hf::VM_POLY) std::snprintf(mode, sizeof mode, "POLY %d/%d", vox, p.voices);
        else std::snprintf(mode, sizeof mode, "MONO %s", p.vmode == hf::VM_LEGATO ? "LEGATO" : "RETRIG");
        const char* job[4];
        std::snprintf(wheel, sizeof wheel, "WHEEL %s", wheelJobs(p, job) > 0 ? job[0] : "--");
        if (p.comp > 0) std::snprintf(comp, sizeof comp, "COMP %+.0f dB", eng_->compDb.load(std::memory_order_relaxed));
        else std::snprintf(comp, sizeof comp, "COMP OFF");
        const char* idle[3] = {mode, wheel, comp};
        drawReadout(c, idle, 3, "OUT", out_, crtStyle_);
        // the wheel line lights up while the wheel is up
        if (readoutParam() < 0 && eng_->wheel.load(std::memory_order_relaxed) > 0.01f) c.text(L::kReadout.x0, 59, wheel, cRed);
    }

    // ---------------------------------------------------------------- lava
    void buildLava() {   // distance to the nearest border between two crust plates
        gui::Rng rng(13);
        float px[15], py[15];
        for (int i = 0; i < 15; ++i) { px[i] = rng.uni() * (float)kLava; py[i] = rng.uni() * (float)kLava; }
        for (int y = 0; y < kLava; ++y)
            for (int x = 0; x < kLava; ++x) {
                float a = 1e9f, b = 1e9f;
                for (int i = 0; i < 15; ++i) {
                    const float d = std::hypot((float)x - px[i], (float)y - py[i]);
                    if (d < a) { b = a; a = d; } else if (d < b) b = d;
                }
                lava_[y][x] = gui::clamp01(1.15f - (b - a) * 0.55f);
            }
    }
    // cracks in the panel, running out from under DRIVE, clear of its label and of the other controls
    void buildCracks() {
        struct Line { int8_t from; uint8_t n; uint8_t xy[6][2]; };   // from: distance from DRIVE at the first point
        static const Line kLines[] = {
            {0, 5, {{21, 160}, {15, 151}, {18, 141}, {12, 131}, {15, 118}}}, {20, 3, {{18, 141}, {24, 135}, {22, 129}}}, {31, 2, {{12, 131}, {8, 124}}},
            {0, 5, {{62, 159}, {67, 149}, {64, 138}, {58, 129}, {61, 118}}}, {11, 3, {{67, 149}, {71, 145}, {72, 141}}}, {23, 3, {{64, 138}, {70, 132}, {69, 125}}},
            {8, 4, {{27, 226}, {31, 233}, {25, 239}, {27, 247}}}, {16, 4, {{31, 233}, {38, 235}, {41, 242}, {48, 246}}},
            {8, 4, {{57, 226}, {60, 233}, {66, 237}, {69, 246}}}, {16, 3, {{60, 233}, {54, 238}, {55, 243}}},
            {2, 4, {{12, 190}, {9, 199}, {12, 207}, {9, 217}}},
        };
        gui::Rng rng(13);
        for (const Line& l : kLines) {
            float dist = (float)l.from;
            for (int i = 0; i + 1 < l.n; ++i) {
                const float x0 = l.xy[i][0], y0 = l.xy[i][1], dx = l.xy[i + 1][0] - x0, dy = l.xy[i + 1][1] - y0;
                const int n = (int)std::max(std::fabs(dx), std::fabs(dy));
                float off = 0;
                for (int k = 0; k < n; ++k) {   // ragged between the points, never a gap
                    if (k % 2 == 0) off = k + 2 >= n || k == 0 ? 0.0f : std::max(-1.0f, std::min(1.0f, off + (float)((int)(rng.uni() * 3.0f) - 1)));
                    const float t = (float)k / (float)n;
                    const bool steep = std::fabs(dy) >= std::fabs(dx);
                    cracks_.push_back({(int16_t)std::lround(x0 + dx * t + (steep ? off : 0.0f)), (int16_t)std::lround(y0 + dy * t + (steep ? 0.0f : off)), dist, rng.uni() * 6.28f});
                    dist += 1.0f;
                }
            }
        }
    }
    void drawCracks(Canvas& c) const {
        const float t = lavaHeat(core_->param(hf::K_DRIVE)), now = animated() ? (float)frame_ * 0.06f : 0.0f;
        for (const Crack& k : cracks_) {
            const float v = std::min(0.82f, 1.25f * t * (1.0f + 0.10f * std::sin(now + k.seed)) - k.dist * 0.012f);
            if (v < 0.12f) continue;
            c.put(k.x, k.y, heatColour(v));
            if (v > 0.3f) for (int d : {-1, 1}) { c.blend(k.x + d, k.y, 0xFF4A20, 0.16f * v); c.blend(k.x, k.y + d, 0xFF4A20, 0.16f * v); }
        }
    }

    // ---------------------------------------------------------------- static case
    static void rivet(Canvas& c, int x, int y) {
        c.disc(x + 1, y + 1, 2, 0x050505);
        c.disc(x, y, 2, 0x4A4642);
        c.put(x - 1, y - 1, 0x9A948E);
        c.put(x, y - 1, 0x6E6862);
        c.put(x + 1, y + 1, 0x2A2725);
    }
    void sectionTitles(Canvas& c) const {   // like gui::drawSections(), for columns of our own width
        for (const Title& s : kTitles) {
            const int tw = Canvas::textW(s.text), tl = (s.x0 + s.x1 + 1) / 2 - tw / 2, tr = tl + tw - 1, in = s.x1 - s.x0 < 60 ? 1 : 3;
            if (tl - 4 > s.x0 + in) c.hline(s.x0 + in, tl - 4, L::kBracketY, panel_.bracket);
            if (s.x1 - in > tr + 4) c.hline(tr + 4, s.x1 - in, L::kBracketY, panel_.bracket);
            c.vline(s.x0 + in, L::kBracketY, L::kBracketY + 3, panel_.bracket);
            c.vline(s.x1 - in, L::kBracketY, L::kBracketY + 3, panel_.bracket);
            c.text(tl + 1, L::kTitleY + 1, s.text, panel_.inkHi);
            c.text(tl, L::kTitleY, s.text, panel_.ink);
        }
    }
    void drawCase(Canvas& c) {
        // scorched black metal: brushed noise, darker towards the edges, heat tint at the bottom
        for (int y = 0; y < CH; ++y)
            for (int x = 0; x < CW; ++x) {
                const uint32_t h = hash(x, y), h2 = hash(x / 3, y * 7 + 11);
                int base = 26 + (int)(h % 7) - 3 + (int)(h2 % 5) - 2;
                const float ex = std::min(x, CW - 1 - x) / 40.0f, ey = std::min(y, CH - 1 - y) / 30.0f;
                const float edge = std::min(1.0f, std::min(ex, ey));
                base = (int)(base * (0.65f + 0.35f * edge));
                // burn marks: low-frequency blotches with a red/brown tint
                const float bx = std::sin(x * 0.031f + 1.3f) * std::sin(y * 0.047f + 0.4f) + 0.6f * std::sin(x * 0.011f - y * 0.02f);
                const float burn = std::max(0.0f, bx - 0.55f) * 1.4f + std::max(0.0f, (float)(y - 180) / 90.0f) * 0.5f;
                const int r = base + (int)(burn * 22), g = base + (int)(burn * 6) - 1, b = base - (int)(burn * 4) - 1;
                c.put(x, y, rgb(r, g, b));
            }
        c.bevel(0, 0, CW, CH, 0x4A4642, 0x050404);
        c.bevel(1, 1, CW - 2, CH - 2, 0x2E2B29, 0x0A0909);

        // CRT bezel + screen (toolkit), inner bezel lip, faint glow on the empty screen
        gui::drawCrtScreen(c, crtStyle_);
        c.bevel(L::kBezel.x0 + 1, L::kBezel.y0 + 1, L::kBezel.x1 - L::kBezel.x0 - 1, L::kBezel.y1 - L::kBezel.y0 - 1,
                0x000000, 0x24201F);
        const gui::Rect& s = L::kScreen;
        const float mx = (s.x0 + s.x1) * 0.5f, my = (s.y0 + s.y1) * 0.5f;
        const float hx = (s.x1 - s.x0) * 0.5f, hy = (s.y1 - s.y0) * 0.5f + 1.0f;
        for (int y = s.y0; y <= s.y1; ++y)
            for (int x = s.x0; x <= s.x1; ++x) {
                uint32_t& p = c.px[(size_t)y * CW + x];
                if (p != cScreen) continue;   // keep the toolkit's divider lines
                const float dx = (x - mx) / hx, dy = (y - my) / hy;
                const float d = std::max(0.0f, 1.0f - (dx * dx + dy * dy));
                p = rgb(12 + (int)(d * 9), 3 + (int)(d * 1), 2);
            }
        // hazard corners on the bezel, under the screen (24 px = three whole stripes)
        hazard(c, s.x0 + 1, 94, 24, 2);
        hazard(c, s.x1 - 24, 94, 24, 2);

        // recessed wells behind the knobs, each pixel darkened once
        std::vector<uint8_t> well((size_t)CW * CH, 0);
        for (const Knob& k : knobs_) {
            const int r = gui::knobGeom(k.size).well;
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    const int x = k.cx + dx, y = k.cy + dy;
                    if (dx * dx + dy * dy <= r * r && x >= 0 && x < CW && y >= 0 && y < CH) well[(size_t)y * CW + x] = 1;
                }
        }
        for (size_t i = 0; i < well.size(); ++i)
            if (well[i]) { const uint32_t p = c.px[i]; c.px[i] = ((p >> 1) & 0x7F7F7F) + ((p >> 2) & 0x3F3F3F); }

        for (const Crack& k : cracks_) { c.put(k.x, k.y, 0x060302); c.blend(k.x + 1, k.y + 1, 0x6A5A52, 0.30f); }

        gui::drawSeparator(c, L::kSepTop, panel_);
        gui::drawSeparator(c, L::kSepBottom, panel_);
        sectionTitles(c);
        for (int x : kSeams) {   // weld seams between the sections
            c.vline(x - 1, L::kPanelY0, L::kPanelY1, cGrooveLo);
            c.vline(x, L::kPanelY0, L::kPanelY1, cGrooveHi);
        }
        for (int x : {6, 393}) for (int y : {6, 106, 246, 263}) rivet(c, x, y);
    }
};

} // namespace

gui::Editor* createHellforgeEditor(PluginCore* core, const hf::Engine* engine) { return new HellforgeEditor(core, engine); }
void hellforgeEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
