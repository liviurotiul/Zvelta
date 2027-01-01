// Patina editor: aged copper and a sepia window. Family CRT on top (name, descriptor, device selector, a picture of the
// device at work, what it does to the sound, a readout); below it a DEVICE section (mode rotary next to a clickable list
// of all 18 devices, like a multi-mode pedal) and a MIX section with one big knob. MIX ages the whole case.
//
// Device changes from the editor (selector arrows, browser, rotary, list) write only Device: Mix stays.
#include "patina_editor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "dsp/fft.h"
#include "patina_dsp.h"
#include "patina_metal.h"
#include "patina_scenes.h"

namespace {

using gui::Canvas;
using gui::mixColour;
namespace L = gui::layout;

const int CW = 400, CH = 270;
const uint32_t cCaseHi = 0x7A5B3E, cCaseLo = 0x1E1710, cCaseDark = 0x120D08;
const uint32_t cInk = 0xF0E0BC, cInkHi = 0x120D08, cInkBright = 0xFFFFFF, cInkDim = 0xCDB990;
const uint32_t cBezel = 0x231C15, cBezelHi = 0x4A3C2C, cBezelLo = 0x0E0A07;
const uint32_t cScreen = 0x120E09, cPh = 0xF4DDAE, cPhMid = 0xC9A66B, cPhDim = 0x7A6440, cPhFaint = 0x3A3020;
const uint32_t cRingOn = 0x7ED6B4, cRingGlow = 0x3E7A66, cRingOff = 0x2A2219;
const uint32_t cSkirt = 0x1C1712, cBrass = 0xB8935C, cBrassHi = 0xE8C88E, cBrassLo = 0x745832;
const uint32_t cLcdBg = 0x120E09, cLcdText = 0xE8C98A, cLcdActive = 0xFFE6B0;
const uint32_t cRust = 0xB5643C, cCream = 0xE8D5A8, cVerdBadge = 0x5FB89A;
const uint32_t cPlate = 0x1A140E, cDotOff = 0x120D08;

enum { pMix, pDevice, pVoicing };
constexpr int kN = pat::kNumDevices;
constexpr double PI = 3.14159265358979;

// rotary (knob 0) and MIX (knob 1)
constexpr int kRotX = 50, kRotY = 182, kMixX = 320, kMixY = 182;

// The order on the panel. It is also the order of the parameter values, so the list, the rotary and a host's own
// slider all agree (the two devices added in v1.1 sit inside their groups, not at the end).
struct Entry { int dev, x0, y; };
// three columns on one grid of rows; a free row separates the groups
constexpr int kColA = 79, kColB = 139, kColC = 199;
constexpr int rowY(int r) { return 116 + 12 * r; }
const Entry kEntries[kN] = {
    {0, kColA, rowY(1)}, {1, kColA, rowY(2)}, {2, kColA, rowY(3)}, {3, kColA, rowY(4)}, {4, kColA, rowY(5)}, {5, kColA, rowY(6)},
    {6, kColB, rowY(1)}, {7, kColB, rowY(2)}, {8, kColB, rowY(5)}, {9, kColB, rowY(6)}, {10, kColB, rowY(9)}, {17, kColB, rowY(10)},
    {11, kColC, rowY(1)}, {12, kColC, rowY(2)}, {13, kColC, rowY(5)}, {14, kColC, rowY(6)}, {16, kColC, rowY(7)}, {15, kColC, rowY(8)}};
struct Heading { int cat, x0, y; };
const Heading kHeadings[] = {{pat::CatTape, kColA, rowY(0)}, {pat::CatDisc, kColB, rowY(0)}, {pat::CatRadio, kColB, rowY(4)},
                             {pat::CatRoom, kColB, rowY(8)}, {pat::CatPhone, kColC, rowY(0)}, {pat::CatBeat, kColC, rowY(4)}};
gui::Rect entryBox(const Entry& e) { return {e.x0 - 2, e.y - 3, e.x0 + 53, e.y + 9}; }
int rankOf(int dev) { for (int i = 0; i < kN; ++i) if (kEntries[i].dev == dev) return i; return 0; }
double rankAngle(float rank) { return (225.0 - (double)rank * 270.0 / (kN - 1)) * PI / 180.0; }

const gui::Rect kNoiseLed{286, 253, 333, 268}, kAudioLed{335, 253, 381, 268};
const gui::Rect kCleanCap{261, 202, 290, 214}, kFullCap{350, 202, 378, 214};
const gui::Rect kMeterRow{270, 77, 371, 87}, kVoiceRow{270, 67, 371, 76};
const gui::Rect kTitleTape{101, 17, 122, 31};

const char* const kMixHelp =
    "0 = exactly clean, 100 = fully through the device. Morphs every stage instead of blending, so it never "
    "flanges. Slam it to 0 on a downbeat for full fidelity.";

// one line per device for the browser (<= 56 characters)
const char* const kAbout[kN] = {
    "Good home deck: soft top, gentle wobble, a little hiss", "Worn portable: narrow, hissy, pumping top",
    "Side B in the car: dull top, cabin bass", "Warped and dying: seasick wow, dropouts",
    "Old video tape: thin, hissy, fast flutter", "Dictation recorder: mono, narrow, breathing gain",
    "LP: slow wobble, light crackle, mono bass", "78 on a horn: honky, dense crackle, mono",
    "AM: 4.5 kHz, heavy squash, static and fading", "Late-night FM: 15 kHz stereo, loud and boxed",
    "The band behind a wall: only the boom gets through", "Phone line: 300-3,400 Hz, 8 kHz, 8 bit",
    "A phone's own speaker: no bass, edgy mids", "12-bit drum sampler at 26 kHz: hot, gritty",
    "Lo-fi beat loop: saturated, 12 bit, a little crackle", "Bright loop, pumping on every quarter note",
    "4-bit pocket console: crunchy steps, tiny speaker", "Empty arena from the last row: far, wide, late echoes"};

void fmtHz(char* b, size_t n, double f) {
    if (f < 1000.0) std::snprintf(b, n, "%.0f", f);
    else if (f < 9950.0) {
        std::snprintf(b, n, "%.1fK", f / 1000.0);
        char* dot = std::strstr(b, ".0K");
        if (dot) std::memmove(dot, dot + 2, std::strlen(dot + 2) + 1);
    } else std::snprintf(b, n, "%.0fK", f / 1000.0);
}

class PatinaEditor : public gui::Editor {
public:
    PatinaEditor(PluginCore* core, pat::Chain* dsp) : Editor(core, CW, CH, 2), dsp_(dsp) {
        addKnob(pDevice, kRotX, kRotY, gui::KnobSize::Standard);
        addKnob(pMix, kMixX, kMixY, gui::KnobSize::Hero);
        crt_ = L::kScreen;

        style_.ink = cInk;
        style_.inkHi = cInkHi;
        style_.ringOn = cRingOn;
        style_.ringGlow = cRingGlow;
        style_.ringOff = cRingOff;
        style_.shadow = cCaseDark;
        style_.lcdBg = cLcdBg;
        style_.lcdText = cLcdText;
        style_.lcdActive = cLcdActive;
        style_.lcdLo = cCaseDark;
        style_.lcdHi = cCaseHi;
        style_.pointer = cPh;

        crt_s_.screen = cScreen;
        crt_s_.bright = cPh;
        crt_s_.mid = cPhMid;
        crt_s_.dim = cPhDim;
        crt_s_.faint = cPhFaint;
        crt_s_.bezel = cBezel;
        crt_s_.bezelHi = cBezelHi;
        crt_s_.bezelLo = cBezelLo;

        panel_.ink = cInk;
        panel_.inkHi = cInkHi;
        panel_.bracket = 0xB49C74;
        panel_.grooveLo = cCaseDark;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = 0x0E0A06;
        panel_.accent = cRingOn;
        panel_.brand = 0xEBC27A;       // worn gold leaf: reads on copper and on verdigris
        panel_.brandHi = 0xFFF2CC;
        panel_.brandShadow = 0x120C07;
        panel_.brandClear = false;     // the case keeps the mark's place free by itself

        presetTip_[0] = "Previous device. Mix stays where it is.";
        presetTip_[1] = "All 18 devices by group. Click to pick one; Mix stays where it is.";
        presetTip_[2] = "Next device. Mix stays where it is.";

        fft_.init(kFft);
        bins_.resize(kFft);
        tapIn_.resize(kFft);
        tapOut_.resize(kFft);
        for (int i = 0; i < kFft; ++i) window_[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * PI * i / kFft));
        for (float& v : specIn_) v = -120.f;
        for (float& v : specOut_) v = -120.f;
        makeBody(body_[0], 16, 11);
        makeBody(body_[1], 22, 15);
        dsp_->scope.open();
    }
    ~PatinaEditor() override { dsp_->scope.close(); }

protected:
    // ------------------------------------------------------------ presets = devices
    void loadPreset(int p) override { setDevice(p); }               // Mix stays where it is
    int currentPreset() const override { return curDevice(); }
    bool presetModified() const override { return false; }          // Mix is a performance control, never a preset edit
    void resetToPreset() override { setParamNow(pMix, core_->resetValue(pMix)); } // the only thing there is to reset
    const char* presetInfo(int p) const override { return p >= 0 && p < kN ? kAbout[p] : nullptr; }

    // the rotary has 18 places of the same width although the host's grid does not (patina_dsp.h: kDeviceSteps)
    int entries(int param) const override { return param == pDevice ? kN : 0; }
    int entryOf(int param, float v) const override { return param == pDevice ? rankOf(pat::deviceIndex(v)) : Editor::entryOf(param, v); }
    float entryValue(int param, int entry) const override { return param == pDevice ? pat::deviceValue(kEntries[entry].dev) : Editor::entryValue(param, entry); }

    // ------------------------------------------------------------ frame
    void paint(Canvas& c) override {
        const int dev = curDevice();
        advance(dev);
        const float a = amount_;

        background(c, [this](Canvas& b) { drawCase(b); }, metal_.version());
        if (gleam_ > 0) drawGleam(c);

        // ---- CRT
        gui::drawCrtHeader(c, "PATINA", "LO-FI EMULATOR", nullptr, crt_s_);
        drawTitleTape(c);
        drawPresets(c, crt_s_, pat::catName(device(dev).cat));
        const int hov = hoverEntry();
        const int look = hov >= 0 ? kEntries[hov].dev : dev;       // pointing at a device shows it before you pick it
        drawWindow(c, look, look != dev);
        drawBand(c, dev, look, a);
        drawStatus(c, dev, a);

        // ---- panel
        drawList(c, dev, hov);
        drawRotary(c, dev);
        drawMix(c);

        const gui::StripLed leds[] = {{"NOISE", cPhMid, noiseLed_}, {"AUDIO", cRingOn, audioLed_}};
        gui::drawBottomStrip(c, "PATINA", pluginDescriptor().version, [](Canvas& cv, int x, int y) {
            const uint32_t cols[3] = {cRust, cCream, cVerdBadge};
            for (int k = 0; k < 3; ++k) {
                cv.fill(x + k * 10 + 1, y + 2, 8, 7, 0x0E0A06);
                cv.fill(x + k * 10, y + 1, 8, 7, cols[k]);
            }
        }, leds, 2, panel_);
    }

    bool clickableAt(int x, int y) override {
        return hitEntry(x, y) >= 0 || kCleanCap.contains(x, y) || kFullCap.contains(x, y) || kTitleTape.contains(x, y) ||
               (kVoiceRow.contains(x, y) && readoutParam() < 0);
    }

    bool onClick(int x, int y, bool doubleClick) override {
        const int e = hitEntry(x, y);
        if (e >= 0) { setDevice(kEntries[e].dev); return true; }
        if (kCleanCap.contains(x, y)) { setParamNow(pMix, 0.f); return true; }
        if (kFullCap.contains(x, y)) { setParamNow(pMix, 1.f); return true; }
        // it changes the sound of the project and is no control for playing: a stray click must not do it
        if (kVoiceRow.contains(x, y) && readoutParam() < 0) { if (doubleClick) setParamNow(pVoicing, core_->param(pVoicing) >= 0.5f ? 0.f : 1.f); return true; }
        if (kTitleTape.contains(x, y)) { sideB_ = !sideB_; flip_ = animated() ? kFlip : 0; return true; }
        return false;
    }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        const int e = hitEntry(x, y);
        if (e >= 0) {
            const pat::Device& d = device(kEntries[e].dev);
            title = d.name;
            text = d.desc;
            return true;
        }
        if (L::kDisplayL.contains(x, y)) {
            title = "Device";
            text = "The device at work: it moves with the wow, dropouts, gain, pump and level of your sound, and fades as Mix goes "
                   "to 0. Point at a name in the list to look at another one.";
            return true;
        }
        if (L::kDisplayR.contains(x, y)) {
            title = "Band";
            text = "Line: what the device lets through at this Mix. Bars: your sound after it. Dots: before it, so the gap is what got lost.";
            return true;
        }
        if (readoutParam() < 0) {
            if (kMeterRow.contains(x, y)) {
                title = "Out";
                text = "Output level, -48 to 0 dB. The devices are matched to the loudness of the input.";
                return true;
            }
            if (kVoiceRow.contains(x, y)) {
                title = "Voicing";
                text = "Double-click to switch. V1.1: the devices with their boxes, horns and drifting mechanics. V1.0: as in the first "
                       "version; projects saved with it open that way.";
                return true;
            }
            if (L::kReadout.contains(x, y)) {
                title = "Readout";
                text = "The band and the device's main trait at the current Mix.";
                return true;
            }
        }
        if (kNoiseLed.contains(x, y)) {
            title = "Noise";
            text = "Lit while the noise bed (hiss, crackle, hum, static) plays. It follows the host transport: it fades in "
                   "on play and out on stop, so an intro starts with hiss before the music.";
            return true;
        }
        if (kAudioLed.contains(x, y)) { title = "Audio"; text = "Lit while sound comes in from the track."; return true; }
        if (kCleanCap.contains(x, y)) { title = "Clean"; text = "Click: Mix to 0, the untouched sound."; return true; }
        if (kFullCap.contains(x, y)) { title = "Full"; text = "Click: Mix to 100, all the way through the device."; return true; }
        return Editor::tooltipAt(x, y, title, text);
    }

private:
    static constexpr int kFft = 2048, kBands = 38, kFlip = 10, kSwitch = 9;
    pat::Chain* dsp_;
    gui::KnobStyle style_;
    gui::CrtStyle crt_s_;
    gui::PanelStyle panel_;

    pat::Metal metal_;
    pat::Scenes scenes_;
    pat::SceneIn in_;
    pat::Pic pic_;
    unsigned lastFrame_ = 0;
    bool first_ = true;
    float amount_ = 1.f, age_ = 1.f, rank_ = 0.f, out_ = 0.f, slow_ = 0.f;
    int gleam_ = 0, switch_ = 0, shownDev_ = 0, lastCrackles_ = 0, quiet_ = 0, armed_ = 0, flip_ = 0;
    uint32_t lastTap_ = 0;
    bool sideB_ = false, noiseLed_ = false, audioLed_ = false;
    int rubX_ = -1, rubY_ = -1;
    float glow_[kN] = {}; // afterglow of the lamps in the list

    dsp::FFT fft_;
    std::vector<dsp::Cf> bins_;
    std::vector<float> tapIn_, tapOut_;
    float window_[kFft];
    float specIn_[kBands], specOut_[kBands];
    float specRef_ = -60.f;

    struct BodyPx { int8_t x, y; uint8_t cap, band; uint32_t clean, now; };
    std::vector<BodyPx> body_[2];
    int bodyAge_ = -1;

    int curDevice() const { return pat::deviceIndex(core_->param(pDevice)); }
    const pat::Device& device(int d) const { return pat::device(d, core_->param(pVoicing) >= 0.5f ? 1 : 0); }
    // the GUI amount: the DSP's smoothed amount while it runs this device, else the knob
    float curAmount() const {
        const float knob = core_->param(pMix);
        if (quiet_ > 8 || dsp_->gui.device.load(std::memory_order_relaxed) != curDevice()) return knob;
        return dsp_->gui.active.load(std::memory_order_relaxed) ? dsp_->gui.a.load(std::memory_order_relaxed) : knob;
    }

    void setParamNow(int p, float v) {
        core_->guiBegin(p);
        core_->guiSet(p, v);
        core_->guiEnd(p);
    }
    void setDevice(int d) { setParamNow(pDevice, pat::deviceValue(d)); }

    int hitEntry(int x, int y) const {
        for (int i = 0; i < kN; ++i) if (entryBox(kEntries[i]).contains(x, y)) return i;
        return -1;
    }
    int hoverEntry() const { int x, y; return drag_ < 0 && mouseAt(x, y) ? hitEntry(x, y) : -1; }

    // ------------------------------------------------------------ everything that moves, once per frame
    void advance(int dev) {
        const pat::GuiState& g = dsp_->gui;
        auto get = [](const auto& v) { return v.load(std::memory_order_relaxed); };
        if (first_) {
            metal_.build();
            lastCrackles_ = get(g.crackles);
            shownDev_ = dev;
            rank_ = (float)rankOf(dev);
            amount_ = age_ = curAmount();
            lastFrame_ = frame_ - 1;
        }
        const int steps = (int)std::min(3u, frame_ - lastFrame_);
        lastFrame_ = frame_;
        if (steps == 0) { amount_ = curAmount(); if (dev != shownDev_) shownDev_ = dev; return; }
        const bool anim = animated();

        // ---- audio
        const uint32_t tap = dsp_->scope.written();
        const int fresh = first_ ? 0 : (int)std::min<uint32_t>(tap - lastTap_, (uint32_t)kFft);
        quiet_ = tap != lastTap_ || first_ ? 0 : std::min(quiet_ + steps, 1000);
        lastTap_ = tap;
        const bool alive = quiet_ <= 8;              // the host calls us
        amount_ = curAmount();
        float inPk = 0.f, outPk = 0.f;
        if (fresh > 0) {
            dsp_->scope.read(tapIn_.data(), tapOut_.data(), kFft);
            for (int i = kFft - fresh; i < kFft; ++i) {
                inPk = std::max(inPk, std::fabs(tapIn_[(size_t)i]));
                outPk = std::max(outPk, std::fabs(tapOut_[(size_t)i]));
            }
            spectrum();
        } else if (!alive) {
            for (int k = 0; k < kBands; ++k) { specIn_[k] -= 4.f; specOut_[k] -= 4.f; }
        }
        if (alive) outPk = std::max(outPk, get(g.out));
        out_ = std::max(outPk, out_ * 0.85f);
        audioLed_ = inPk > 0.0003f || (audioLed_ && fresh == 0 && alive);
        noiseLed_ = alive && get(g.noise) > 0.001f;

        // ---- an attack: the input stands clearly above what the last few frames were
        int hits = 0;
        if (armed_ > 0) --armed_;
        if (inPk > 0.03f && inPk > 1.25f * slow_ && armed_ == 0) { hits = 1; armed_ = 3; }
        if (fresh > 0) slow_ += (inPk - slow_) * (inPk > slow_ ? 0.45f : 0.12f);

        const int cr = get(g.crackles);
        const int clicks = cr != lastCrackles_ ? 1 : 0;
        lastCrackles_ = cr;

        in_.device = dev;
        in_.run = alive && !first_ && (get(g.playing) != 0 ? true : out_ > 0.002f);
        in_.sideB = sideB_;
        in_.a = amount_;
        in_.lvl = gui::clamp01((20.f * std::log10(out_ + 1e-6f) + 42.f) / 42.f);
        in_.pitch = alive ? get(g.pitch) : 0.f;
        in_.drop = alive ? get(g.drop) : 0.f;
        in_.gr = alive ? std::max(0.f, get(g.gr)) : 0.f;
        in_.fade = alive ? get(g.fade) : 0.f;
        in_.pump = alive ? get(g.pump) : 0.f;
        in_.noise = alive ? get(g.noise) : 0.f;
        in_.beat = get(g.beat);
        float top = 0.02f;
        for (int k = 0; k < 64; ++k) { const float v = tapOut_[(size_t)(kFft - 64 * 6 + k * 6)]; in_.wave[k] = v; top = std::max(top, std::fabs(v)); }
        const float norm = alive ? std::min(1.f, 0.25f + in_.lvl) / top : 0.f;
        for (float& v : in_.wave) v *= norm;
        for (int k = 0; k < steps; ++k) scenes_.step(in_, k ? 0 : hits, k ? 0 : clicks, anim);

        // ---- the case
        const float was = age_;
        age_ = anim && !first_ ? gui::approach(age_, amount_, 0.22f, 0.012f) : amount_;
        metal_.setAge((int)std::lround(age_ * (float)pat::Metal::kAges));
        if (gleam_ > 0) gleam_ = std::max(0, gleam_ - steps);
        if (anim && !first_ && was > 0.f && age_ <= 0.f) gleam_ = kGleam;
        int mx, my;
        const bool on = anim && !first_ && drag_ < 0 && mouseAt(mx, my);
        if (on && (mx != rubX_ || my != rubY_)) {
            if (rubX_ >= 0) metal_.rub(rubX_, rubY_, mx, my);
            rubX_ = mx; rubY_ = my;
        } else if (!on) rubX_ = rubY_ = -1;
        for (int k = 0; k < steps; ++k) metal_.step();

        // ---- small things
        rank_ = anim && !first_ ? gui::approach(rank_, (float)rankOf(dev), 0.38f, 0.01f) : (float)rankOf(dev);
        for (int k = 0; k < kN; ++k) glow_[k] = kEntries[k].dev == dev ? 1.f : anim ? std::max(0.f, glow_[k] - 0.09f * (float)steps) : 0.f;
        if (switch_ > 0) switch_ = std::max(0, switch_ - steps);
        if (dev != shownDev_) { shownDev_ = dev; if (anim && !first_) switch_ = kSwitch; }
        if (flip_ > 0) flip_ = std::max(0, flip_ - steps);
        first_ = false;
    }

    // both spectra with one transform: input in the real part, output in the imaginary part
    void spectrum() {
        for (int i = 0; i < kFft; ++i) bins_[(size_t)i] = {tapIn_[(size_t)i] * window_[i], tapOut_[(size_t)i] * window_[i]};
        fft_.forward(bins_.data());
        const float hz = dsp_->scope.rate() / (float)kFft;
        float best = -90.f;
        for (int b = 0; b < kBands; ++b) {
            const float f0 = 20.f * std::pow(1000.f, (float)b / kBands), f1 = 20.f * std::pow(1000.f, (float)(b + 1) / kBands);
            const int k0 = std::clamp((int)std::lround(f0 / hz), 1, kFft / 2 - 2), k1 = std::clamp((int)std::lround(f1 / hz), k0 + 1, kFft / 2 - 1);
            float ei = 0.f, eo = 0.f;
            for (int k = k0; k < k1; ++k) {
                const dsp::Cf p = bins_[(size_t)k], q = bins_[(size_t)(kFft - k)];
                const float ar = p.r + q.r, ai = p.i - q.i, br = p.i + q.i, bi = q.r - p.r;
                ei += ar * ar + ai * ai;
                eo += br * br + bi * bi;
            }
            const float w = (f1 - f0) / hz / (float)(k1 - k0);   // narrow bands share a bin
            const float di = 10.f * std::log10(ei * w + 1e-9f) - 60.2f, dO = 10.f * std::log10(eo * w + 1e-9f) - 60.2f;
            specIn_[b] += (di - specIn_[b]) * (di > specIn_[b] ? 0.7f : 0.16f);
            specOut_[b] += (dO - specOut_[b]) * (dO > specOut_[b] ? 0.7f : 0.16f);
            best = std::max(best, specIn_[b]);
        }
        specRef_ = std::max(best, specRef_ - 0.12f);             // follows the loudest band of the input, sinks 4 dB/s
        specRef_ = std::max(specRef_, -78.f);
    }

    // ------------------------------------------------------------ case (painted when the metal changes)
    void drawCase(Canvas& b) {
        b.px = metal_.picture();
        const float a = age_;
        b.bevel(0, 0, CW, CH, mixColour(0xC58E5E, cCaseHi, a), cCaseDark);
        b.bevel(1, 1, CW - 2, CH - 2, mixColour(0x93643E, 0x5A4836, a), cCaseLo);
        for (int k = 0; k < 4; ++k) drawScrew(b, k & 1 ? 390 : 9, k & 2 ? 259 : 10, k, a);
        gui::drawCrtScreen(b, crt_s_);
        // the frame round the window: a lit lower edge
        b.hline(19, 380, 98, cCaseHi);
        b.hline(19, 380, 7, cCaseDark);
        gui::drawSeparator(b, L::kSepTop, panel_);
        const gui::Section sections[] = {{"DEVICE", 1, 4}, {"MIX", 5, 6}};
        gui::drawSections(b, sections, 2, panel_);
        for (const Heading& h : kHeadings) {
            b.text(h.x0 + 1, h.y + 1, pat::catName(h.cat), cInkHi);
            b.text(h.x0, h.y, pat::catName(h.cat), cInkDim);
        }
        for (const Entry& e : kEntries) {
            const char* s = device(e.dev).shortName;
            b.text(e.x0 + 7, e.y + 1, s, cInkHi);
            b.text(e.x0 + 6, e.y, s, cInk);
        }
        // the MIX knob sits in a well with five marks
        b.disc(kMixX, kMixY, 34, mixColour(0x2A1A0E, 0x1C1610, a));
        for (int k = 0; k < 220; ++k) {
            const double an = 2.0 * PI * k / 220;
            const int x = kMixX + (int)std::lround(34 * std::cos(an)), y = kMixY + (int)std::lround(34 * std::sin(an));
            b.put(x, y, std::sin(an) < -0.2 ? cCaseDark : (std::sin(an) > 0.2 ? cCaseHi : cCaseLo));
        }
        for (int k = 0; k <= 4; ++k) {
            const double an = (225.0 - k * 67.5) * PI / 180.0;
            for (double rr = 31.0; rr <= 33.0; rr += 0.5)
                b.put((int)std::lround(kMixX + rr * std::cos(an)), (int)std::lround(kMixY - rr * std::sin(an)), cInkDim);
        }
    }

    static void drawScrew(Canvas& b, int cx, int cy, int k, float a) {
        const uint32_t m = mixColour(0xC79A5C, 0x6E6A4C, a), hi = mixColour(0xF4D79A, 0x9BB08C, a), lo = mixColour(0x6B4A26, 0x2C3A30, a);
        b.disc(cx + 1, cy + 1, 4, 0x0E0A06);
        b.disc(cx, cy, 4, lo);
        b.disc(cx, cy, 3, m);
        b.put(cx - 2, cy - 2, hi); b.put(cx - 1, cy - 3, hi); b.put(cx - 3, cy - 1, hi);
        const int s = (k * 5 + 1) % 4; // each slot stands differently
        const int dx = s == 0 ? 2 : s == 2 ? 0 : 2, dy = s == 0 ? 0 : s == 1 ? 1 : s == 2 ? 2 : -2;
        b.line(cx - dx, cy - dy, cx + dx, cy + dy, 0x1A120A);
    }

    // MIX has reached 0: light runs over the polished case once
    static constexpr int kGleam = 16;
    void drawGleam(Canvas& c) {
        const float t = 1.f - (float)gleam_ / (float)kGleam;
        const int at = (int)(-150.f + 700.f * t);
        for (int y = 2; y < CH - 2; ++y)
            for (int q = 0; q < 26; ++q) {
                const int x = at - y * 6 / 10 + q;
                if (x < 2 || x >= CW - 2 || (x >= 18 && x <= 381 && y >= 8 && y <= 97)) continue;
                c.blend(x, y, 0xFFE9BE, 0.42f * (1.f - std::fabs((float)q - 12.5f) / 13.f));
            }
    }

    // ------------------------------------------------------------ CRT: the little cassette next to the name
    void drawTitleTape(Canvas& c) {
        // click it and it turns over; every reel in the window then runs the other way
        const float t = flip_ > 0 ? (float)flip_ / (float)kFlip : 0.f;
        const float sq = std::fabs(std::cos((float)PI * t));
        const int h = std::max(1, (int)std::lround(6.f * sq)), x = 102, y = 25;
        int mx, my;
        const uint32_t col = mouseAt(mx, my) && kTitleTape.contains(mx, my) ? cPh : cPhMid;
        c.bevel(x, y - h, 20, 2 * h, col, col);
        if (h < 5) return;
        c.hline(x + 3, sideB_ ? x + 9 : x + 16, y - 4, cPhDim);
        const float an = tapeAngle();
        for (int k = 0; k < 2; ++k) {
            const int cx = x + 6 + k * 8, cy = y;
            c.put(cx, cy, cPh);
            const int ix = (int)std::lround(2 * std::cos(an + (float)k)), iy = (int)std::lround(2 * std::sin(an + (float)k));
            c.put(cx + ix, cy + iy, col);
            c.put(cx - ix, cy - iy, col);
        }
        c.hline(x + 4, x + 15, y + 4, cPhDim);
    }
    float tapeAngle() const { return scenes_.turn() * 0.2f; }

    // ------------------------------------------------------------ CRT: device window
    void drawWindow(Canvas& c, int look, bool preview) {
        pat::SceneIn s = in_;
        s.device = look;
        if (preview) { s.a = 0.8f; s.drop = 0.f; }
        scenes_.draw(pic_, s);
        const pat::Device& d = device(look);
        const float a = preview ? 0.55f : 0.22f + 0.78f * amount_;
        uint32_t ramp[256];
        for (int i = 0; i < 256; ++i) {
            const float t = (float)i / 255.f * a;
            ramp[i] = t < 0.25f ? mixColour(cScreen, cPhFaint, t * 4.f) : t < 0.5f ? mixColour(cPhFaint, cPhDim, t * 4.f - 1.f)
                    : t < 0.75f ? mixColour(cPhDim, cPhMid, t * 4.f - 2.f) : mixColour(cPhMid, cPh, t * 4.f - 3.f);
        }
        const bool anim = animated();
        gui::Rng rng(frame_ * 2654435761u + 77u);
        // the picture bends with the pitch, a dropout tears it, a new device rolls in
        const float bend = anim && !preview && d.cat == pat::CatTape ? std::clamp(in_.pitch * 170.f, -3.f, 3.f) : 0.f;
        const float drop = preview ? 0.f : in_.drop * amount_;
        const int band = (int)((frame_ * 5u) % 52u) - 6;
        const float sw = switch_ > 0 ? (float)switch_ / (float)kSwitch : 0.f;
        const int roll = (int)std::lround(40.f * sw * sw);
        for (int y = 0; y < pat::Pic::H; ++y) {
            int off = (int)std::lround(bend * std::sin((float)y * 0.21f + (float)frame_ * 0.23f));
            if (drop > 0.15f && std::abs(y - band) < 5) off += (int)std::lround(drop * rng.range(2.f, 11.f));
            if (sw > 0.f && rng.uni() < 0.5f * sw) off += (int)std::lround(rng.range(-9.f, 9.f) * sw);
            const int sy = (y + roll) % (pat::Pic::H + 4);
            for (int x = 0; x < pat::Pic::W; ++x) {
                const int sx = x + off;
                const int i = sy < pat::Pic::H && (unsigned)sx < (unsigned)pat::Pic::W ? pic_.v[sy * pat::Pic::W + sx] : 0;
                if (i) c.put(L::kDisplayL.x0 + x, L::kDisplayL.y0 + y, ramp[i]);
            }
        }
        // the noise bed as snow, clicks as dust on the film
        if (!anim || preview) return;
        float beds = 0.f;
        if (d.hiss) beds = std::max(beds, gui::clamp01((d.hissDb + 76.f) / 26.f));
        if (d.staticDb < 0.f) beds = std::max(beds, 0.7f);
        if (d.humDb < 0.f) beds = std::max(beds, 0.5f);
        const int snow = (int)(in_.noise * beds * 70.f) + (int)(sw * 420.f) + (int)(drop * 60.f);
        for (int k = 0; k < snow; ++k) {
            const int x = L::kDisplayL.x0 + (int)(rng.uni() * 116.f), y = L::kDisplayL.y0 + (int)(rng.uni() * 40.f);
            const uint32_t col = rng.uni() < 0.2f ? cPhDim : cPhFaint;
            if (gui::luma(c.get(x, y)) < gui::luma(col)) c.put(x, y, col);
        }
        if (scenes_.dust() > 0 && amount_ > 0.05f) {
            gui::Rng h((uint32_t)scenes_.dustCount() * 7919u + 3u);
            const int x = L::kDisplayL.x0 + 6 + (int)(h.uni() * 100.f), y = L::kDisplayL.y0 + 4 + (int)(h.uni() * 30.f);
            const int dx = (int)(h.bi() * 5.f), dy = (int)(h.bi() * 4.f);
            c.line(x, y, x + dx, y + dy, cPhMid);
            c.put(x + dx + 1, y + dy, cPhMid);
        }
    }

    // ------------------------------------------------------------ CRT: band
    void drawBand(Canvas& c, int dev, int look, float a) {
        const gui::Rect& r = L::kDisplayR;
        const int x0 = r.x0 + 1, x1 = r.x0 + 114;
        auto xOf = [&](double f) { return x0 + (int)std::lround(std::log10(f / 20.0) / 3.0 * (x1 - x0)); };
        auto yOf = [&](double db) { return 61 + (int)std::lround(-db); }; // 0 dB at y 61, 1 dB per pixel
        for (double f : {100.0, 1000.0, 10000.0}) c.vline(xOf(f), r.y0 + 2, r.y1, cPhFaint, 2);
        // bars: the output; dots: the input. The loudest band of the input reaches the 0 dB line
        for (int b = 0; b < kBands; ++b) {
            const int x = x0 + 3 * b, base = r.y1;
            const int yi = std::max(r.y0 + 8, 61 + (int)std::lround((specRef_ - specIn_[b]) * 0.8f));
            const int yo = std::max(r.y0 + 8, 61 + (int)std::lround((specRef_ - specOut_[b]) * 0.8f));
            for (int y = std::max(yo, r.y0 + 2); y <= base; ++y) {
                const uint32_t col = y == yo ? cPhDim : mixColour(0x4C3E28, 0x2A2317, (float)(y - yo) / 26.f);
                c.put(x, y, col); c.put(x + 1, y, col);
            }
            if (yi < yo - 1 && yi <= base) { c.put(x, yi, cPhDim); c.put(x + 1, yi, cPhDim); for (int y = yi + 3; y < yo - 1 && y <= base; y += 3) c.put(x + ((y / 3) & 1), y, cPhFaint); }
        }
        auto curve = [&](const pat::Device& d, float amt, uint32_t col, bool dotted) {
            const pat::EqAt e = pat::eqAt(d, amt, 48000.0);
            int py = -1;
            for (int x = x0; x <= x1; ++x) {
                const double f = 20.0 * std::pow(1000.0, (double)(x - x0) / (x1 - x0));
                const int y = std::clamp(yOf(std::clamp(pat::bandDb(d, e, f), -40.0, 11.0)), r.y0 + 2, r.y1);
                if (dotted) { if (x & 1) c.put(x, y, col); }
                else if (py >= 0 && y != r.y1) c.vline(x, std::min(py, y), std::max(py, y), col);
                else if (py >= 0 && py != r.y1) c.vline(x, py, y, col);
                else if (y != r.y1) c.put(x, y, col);
                py = y;
            }
        };
        curve(device(dev), a, cPhMid, false);
        if (look != dev) curve(device(look), std::max(a, 0.05f), cPh, true);
        c.text(r.x0 + 2, r.y0 + 2, "BAND", cPhDim);
    }

    // ------------------------------------------------------------ CRT: readout
    void drawStatus(Canvas& c, int dev, float a) {
        const pat::Device& d = device(dev);
        const pat::EqAt e = pat::eqAt(d, a, 48000.0);
        char l1[40], l2[40], l3[24], lo[12], hi[12];
        const double hp = e.hp > 0 ? std::max(20.0, e.hp) : 20.0;
        double lp = 22000.0;
        if (e.lp > 0) lp = std::min(lp, e.lp);
        if (e.post > 0) lp = std::min(lp, e.post);
        if (hp < 25.0 && lp > 18000.0) std::snprintf(l1, sizeof l1, "FULL BAND");
        else {
            fmtHz(lo, sizeof lo, hp);
            fmtHz(hi, sizeof hi, lp);
            std::snprintf(l1, sizeof l1, "BAND %s-%s", lo, hi);
        }
        if (core_->param(pMix) <= 0.f && a <= 0.001f) std::snprintf(l2, sizeof l2, "CLEAN COPY");
        else if (d.pumpDb > 0) std::snprintf(l2, sizeof l2, "PUMP %.0f DB 1/4", -a * d.pumpDb);
        else if (d.rate > 0 && d.mulaw && d.bits == 8) std::snprintf(l2, sizeof l2, "8 BIT MU-LAW");
        else if (d.rate > 0) std::snprintf(l2, sizeof l2, "%d BIT %.0f KHZ", d.bits, d.rate / 1000.0);
        else if (d.roomDb != 0) std::snprintf(l2, sizeof l2, "ROOM %.1f S", d.hallSec > 0 ? d.hallSec : 0.5);
        else if (d.sat == pat::SatSpeaker && d.drive >= 8) std::snprintf(l2, sizeof l2, "DRIVE +%.0f DB", a * d.drive);
        else if (pat::wowPeakPct(d) > 0) std::snprintf(l2, sizeof l2, "WOW %.2f %%", a * pat::wowPeakPct(d));
        else if (d.comp.ratio > 0) std::snprintf(l2, sizeof l2, "COMP %.0f:1", 1.0 + a * (d.comp.ratio - 1.0));
        else std::snprintf(l2, sizeof l2, "DRIVE +%.0f DB", a * d.drive);
        std::snprintf(l3, sizeof l3, "VOICING %s", core_->param(pVoicing) >= 0.5f ? "V1.1" : "V1.0");
        const char* idle[2] = {l1, l2};
        const float db = 20.f * std::log10(out_ + 1e-6f);
        drawReadout(c, idle, 2, "OUT", (db + 48.f) / 48.f, crt_s_);
        if (readoutParam() < 0) {
            int mx, my;
            c.text(L::kReadout.x0, 69, l3, mouseAt(mx, my) && kVoiceRow.contains(mx, my) ? cPh : cPhDim);
        }
    }

    // ------------------------------------------------------------ panel: device list
    void drawList(Canvas& c, int dev, int hov) {
        for (int i = 0; i < kN; ++i) {
            const Entry& e = kEntries[i];
            const bool sel = e.dev == dev;
            const char* s = device(e.dev).shortName;
            if (sel) {
                c.fill(e.x0 + 4, e.y - 1, 51, 9, cPlate);
                c.hline(e.x0 + 4, e.x0 + 54, e.y + 8, cCaseHi);
                c.text(e.x0 + 6, e.y, s, cRingOn);
            } else if (i == hov) c.text(e.x0 + 6, e.y, s, cInkBright);
            c.fill(e.x0 - 1, e.y + 1, 5, 5, cDotOff);
            c.fill(e.x0, e.y + 2, 3, 3, mixColour(0x4A3C2A, cRingOn, glow_[i]));
            if (glow_[i] > 0.05f) {
                c.blend(e.x0 + 1, e.y + 3, 0xFFFFFF, 0.5f * glow_[i]);
                for (int k = 0; k < 3; ++k) {
                    c.blend(e.x0 - 1, e.y + 2 + k, cRingOn, 0.35f * glow_[i]); c.blend(e.x0 + 3, e.y + 2 + k, cRingOn, 0.35f * glow_[i]);
                    c.blend(e.x0 + k, e.y + 1, cRingOn, 0.35f * glow_[i]); c.blend(e.x0 + k, e.y + 5, cRingOn, 0.35f * glow_[i]);
                }
            }
        }
    }

    // ------------------------------------------------------------ panel: rotary mode switch
    void drawRotary(Canvas& c, int dev) {
        const int cx = kRotX, cy = kRotY, at = rankOf(dev);
        const bool active = knobActive(0);
        for (int k = 0; k < kN; ++k) {
            const double an = rankAngle((float)k);
            const int x = (int)std::lround(cx + 22 * std::cos(an)) - 1, y = (int)std::lround(cy - 22 * std::sin(an)) - 1;
            c.fill(x + 1, y + 1, 2, 2, cCaseDark);
            c.fill(x, y, 2, 2, mixColour(cInkDim, cRingOn, glow_[k]));
            if (k == at) { c.put(x - 1, y, cRingGlow); c.put(x + 2, y + 1, cRingGlow); }
        }
        drawBody(c, cx, cy, 0);
        // chicken-head pointer, gliding from one place to the next
        const double an = rankAngle(rank_);
        const float ca = (float)std::cos(an), sa = (float)-std::sin(an), fx = (float)cx, fy = (float)cy;
        c.lineAA(fx - 6.f * ca + 1.f, fy - 6.f * sa + 1.f, fx + 13.f * ca + 1.f, fy + 13.f * sa + 1.f, 4.4f, 0x241A0E);
        c.lineAA(fx - 6.f * ca, fy - 6.f * sa, fx + 13.f * ca, fy + 13.f * sa, 4.2f, 0x3A2C1A);
        c.lineAA(fx - 5.f * ca, fy - 5.f * sa, fx + 8.f * ca, fy + 8.f * sa, 1.6f, cBrassLo);
        c.lineAA(fx + 9.f * ca, fy + 9.f * sa, fx + 13.f * ca, fy + 13.f * sa, 1.8f, cPh);
        // LCD
        const gui::KnobGeom& g = gui::knobGeom(gui::KnobSize::Standard);
        const gui::KnobStyle ks = knobStyle(0, style_);
        const int lx = cx - g.lcdW / 2, ly = cy + g.lcdDy;
        c.fill(lx + 1, ly + 1, g.lcdW - 2, 11, ks.lcdBg);
        c.bevel(lx, ly, g.lcdW, 13, cCaseDark, cCaseHi);
        c.textC(cx, ly + 3, device(dev).shortName, active ? ks.lcdActive : ks.lcdText);
    }

    // ------------------------------------------------------------ brass knobs: dark skirt, cap of the case's metal
    static void makeBody(std::vector<BodyPx>& b, int R, int CR) {
        const uint32_t skirt[4] = {0x120E0A, cSkirt, 0x2C241B, 0x3E3326};
        const uint32_t cap[4] = {cBrassLo, 0x94733F, cBrass, cBrassHi};
        for (int dy = -R; dy <= R; ++dy)
            for (int dx = -R; dx <= R; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > R * R + R) continue;
                const double l = (-dx - dy) / (R * 1.41421356);
                const int band = std::clamp((int)((l * 0.5 + 0.5) * 4.0), 0, 3);
                uint32_t col;
                bool isCap = false;
                if (d2 > (R - 1) * (R - 1) + 8) col = 0x0C0907;
                else if (d2 <= CR * CR + 6) {
                    isCap = true;
                    // turned metal: the light stands in two fans
                    const double fan = std::pow(std::fabs(std::cos(std::atan2((double)dy, (double)dx) - 0.785)), 6.0);
                    col = mixColour(cap[band], cBrassHi, (float)(0.45 * fan));
                    if (d2 > (CR - 1) * (CR - 1) + 5) col = band >= 2 ? 0xFFE8B8 : cBrassLo;
                } else {
                    const int ridge = (int)std::floor((std::atan2((double)dy, (double)dx) + PI) * (24.0 / PI));
                    col = skirt[(ridge & 1) ? (band > 0 ? band - 1 : 0) : band];
                }
                b.push_back({(int8_t)dx, (int8_t)dy, (uint8_t)isCap, (uint8_t)band, col, col});
            }
    }
    void drawBody(Canvas& c, int cx, int cy, int which) {
        if (bodyAge_ != metal_.age()) {
            bodyAge_ = metal_.age();
            const float a = (float)bodyAge_ / (float)pat::Metal::kAges;
            for (int k = 0; k < 2; ++k) for (BodyPx& p : body_[k])
                if (p.cap) p.now = pat::Metal::brass(p.clean, p.band, p.x + 40 * k, p.y, a);
        }
        c.disc(cx + 2, cy + 3, which ? 22 : 16, cCaseDark);
        for (const BodyPx& p : body_[which]) c.put(cx + p.x, cy + p.y, p.now);
    }

    // ------------------------------------------------------------ panel: MIX
    void drawMix(Canvas& c) {
        const int cx = kMixX, cy = kMixY;
        char val[32];
        core_->displayText(pMix, val, sizeof val);
        const float v = knobValue(1);
        const bool act = knobActive(1);
        // no label above the knob: the section strip already says MIX
        gui::KnobStyle ks = knobStyle(1, style_);
        gui::drawKnob(c, cx, cy, gui::KnobSize::Hero, v, "", val, false, ks);
        if (act) { // drawKnob would paint a label plate
            const gui::KnobGeom& g = gui::knobGeom(gui::KnobSize::Hero);
            c.fill(cx - g.lcdW / 2 + 1, cy + g.lcdDy + 1, g.lcdW - 2, 11, ks.lcdBg);
            c.textC(cx, cy + g.lcdDy + 3, val, ks.lcdActive);
        }
        drawBody(c, cx, cy, 1);
        gui::drawKnobPointer(c, cx, cy, 3.f, 20.f, v, 3.6f, 0x20160C);
        gui::drawKnobPointer(c, cx, cy, 14.f, 20.f, v, 2.2f, cPh);
        int mx = -1, my = -1;
        const bool in = mouseAt(mx, my) && drag_ < 0;
        const float mix = core_->param(pMix);
        auto caption = [&](int x, const char* s, bool hot, bool at) {
            c.text(x + 1, 206, s, cInkHi);
            c.text(x, 205, s, hot ? cInkBright : at ? cRingOn : cInk);
        };
        caption(263, "CLEAN", in && kCleanCap.contains(mx, my), mix <= 0.f);
        caption(352, "FULL", in && kFullCap.contains(mx, my), mix >= 1.f);
    }
};

} // namespace

gui::Editor* createPatinaEditor(PluginCore* core, pat::Chain* dsp) { return new PatinaEditor(core, dsp); }
void patinaEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
