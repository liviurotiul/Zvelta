// LBass editor: a beige home computer whose green CRT is a fish finder. What is deep in the sound is deep in the water.
//   SONAR     the last 5.5 s, treble at the surface, sub at the sea floor. Green = the bass that comes in, amber = what
//             LBass added. In front swims the bass: depth = the note, mouth = level, belly = SUB, spines = CLANK,
//             tail = GROWL, teeth = GRIT, a dart forward = PUNCH, scales and amber eye = MODERN. Silence has a story, too.
//   SPECTRUM  the same colours as bars;  SCOPE  the output waveform.  A click on the display steps through the three.
// MATCH (readout) compares the loudness of output and input; a click writes OUTPUT so that they are equal.
// Freq, Mix and the v1.2 Harmonics / Character / Tighten / Mud Cut stay automatable but are off the panel; the ADV LED
// lights when any of them is away from its (neutral) default, and a click on it folds an old set's v1.2 Tighten /
// Harmonics into TIGHT / HARMONICS (same sound, as host edits).
// Everything that moves is advanced once per frame_ in step(); nothing is allocated after the constructor.
#include "lbass_editor.h"
#include "dsp/fft.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

using gui::Canvas;
using gui::KnobSize;
namespace L = gui::layout;

const int CW = 400, CH = 270;
const uint32_t cCase = 0xCFC4A6, cCaseHi = 0xEBE3CC, cCaseLo = 0xA89C7C, cCaseDark = 0x7D735A, cInk = 0x3B3424;
const uint32_t cBezel = 0x45413A, cBezelHi = 0x5E594E, cBezelLo = 0x2C2A25;
const uint32_t cScreen = 0x06120A, cPhos = 0x4DFF88, cPhosMid = 0x2FAE5C, cPhosDim = 0x1B6B37, cPhosFaint = 0x0E3A1E;
const uint32_t cAmber = 0xFFB648, cAmberMid = 0xC87A1C, cAmberDim = 0x7A4A10, cAmberFaint = 0x3A2408, cRed = 0xFF4A30;

// params (persistent indices, see lbass.cpp)
enum { pFreq, pHarmTrim, pCharacter, pSub, pTighten, pMud, pGrowl, pClank, pMix, pOutput,
       pHarmonics, pTight, pGrit, pSafe, pVoice, pPunch, pCab };
// hidden params whose non-default value changes the sound ("ADV")
const int kHidden[] = {pFreq, pHarmTrim, pCharacter, pTighten, pMud, pMix};

const int kHeroCy = 170;                            // 12 px above the usual hero row: makes room for the VOICE switch.
                                                    // The heroes stand 3 px further apart: full LED rings ran into one
const gui::Rect kVoice{20, 224, 139, 239};          // two halves: CLASSIC | MODERN
const int kVoiceMid = 80;                           // first pixel of the MODERN half
const gui::Rect kMatch{269, 68, 371, 77};           // MATCH line of the readout
const gui::Rect kTightRow{269, 58, 371, 67}, kNoteRow{269, 48, 371, 57}, kOutRow{269, 78, 371, 87};
// bottom strip LEDs, right-aligned by the toolkit (labels of 3, 4 and 5 characters)
const gui::Rect kAdvLed{258, 253, 291, 268}, kClipLed{292, 253, 331, 268}, kPowerLed{332, 253, 381, 268};

const gui::Section kSections[] = {{"VOICE", 1, 3}, {"LOW END", 4, 5}, {"OUTPUT", 6, 6}};

// one line per preset for the browser
const char* const kPresetInfo[] = {
    "The start of every LBass: a little of everything",
    "Less sub, more mids: sits under palm mutes",
    "Bright pick and grit, kept very even",
    "Heavy lows for thin recordings",
    "Gritty mids in front, made to be heard",
    "Just enough to leave it on everywhere",
    "All-round start for a bass DI under guitars",
    "Dense and fuzzy, for A1 and lower",
    "The pick in front, soft body behind it",
    "Fuzz through the cabinet: no amp needed",
    "Round and dark, through the cabinet",
    "Strong harmonics: audible without any sub",
    "Little sub, very even: leaves the kick its room",
    "Gives a plain sub or 808 something to hear",
    "Everything dirty: a bass that plays lead",
};

// ---- the depth scale: rows of the display, 8 kHz at the surface, 22 Hz at the sea floor
const int kRows = 40, kCols = 166, kSonarX = 63, kLaneX = 229;
const double kTopHz = 8000.0, kFloorHz = 22.0;
double rowHz(double row) { return kTopHz * std::pow(kFloorHz / kTopHz, row / (kRows - 1)); }
double hzRow(double hz) { return (kRows - 1) * std::log(hz / kTopHz) / std::log(kFloorHz / kTopHz); }

struct Zone { const char* label; double lo, hi; int y; const char* title; const char* tip; };
const Zone kZones[4] = {
    {"CLANK", 2000, 5000, 51, "Clank zone", "2 to 5 kHz: pick and strings. The word lights up as CLANK adds something."},
    {"GROWL", 500, 1500, 60, "Growl zone", "500 Hz to 1.5 kHz: the snarl between the guitars. The word lights up as GROWL adds something."},
    {"HARM", 80, 500, 69, "Harmonics zone", "80 to 500 Hz: overtones of the low notes. The word lights up as HARMONICS adds something."},
    {"SUB", 22, 80, 78, "Sub zone", "Below 80 Hz: weight. The word lights up with the low end that comes in."}};

float toDb(float lin) { return 20.f * std::log10(lin + 1e-6f); }

// green (w = 0) to amber (w = 1) phosphor for a level 0..1
uint32_t echoColour(float v, float w) {
    static const uint32_t g[5] = {cScreen, cPhosFaint, cPhosDim, cPhosMid, 0x3FDB74};
    static const uint32_t a[5] = {cScreen, cAmberFaint, cAmberDim, cAmberMid, cAmber};
    const float t = gui::clamp01(v) * 4.f;
    const int i = std::min(3, (int)t);
    return gui::mixColour(gui::mixColour(g[i], g[i + 1], t - i), gui::mixColour(a[i], a[i + 1], t - i), w);
}

// ---------------------------------------------------------------- analysis: spectrum in / out, note, loudness
class Analyser {
public:
    static const int N = 2048, kBars = 59;
    float in[kRows] = {}, add[kRows] = {};      // per row: level of the output 0..1, share of it that is new 0..1
    float barIn[kBars] = {}, barOut[kBars] = {};
    float peakDb = -120.f;                      // input, newest 40 ms
    bool sound = false;                         // there is a signal (and the host is running)
    float noteHz = 0.f;                         // 0 = none
    int note = -1;                              // MIDI number
    float cents = 0.f;

    Analyser() {
        fft_.init(N);
        z_.resize(N);
        win_.resize(N);
        pIn_.resize(N / 2 + 1);
        pOut_.resize(N / 2 + 1);
        kw_.resize(N / 2 + 1);
        for (int i = 0; i < N; ++i) win_[i] = 0.5f - 0.5f * (float)std::cos(2.0 * 3.14159265358979 * (i + 0.5) / N);
    }

    // outDb = OUTPUT, taken out again: a level change adds nothing
    void step(const LBassScopeSource& s, float outDb, bool restartMatch) {
        const int w = s.specWrite();
        still_ = w == last_ ? still_ + 1 : 0;
        last_ = w;
        if (s.specRate() != rate_) setRate(s.specRate());
        if (restartMatch) n_ = 0;
        float pk = 0.f;
        if (still_ < 8) for (int k = 1; k <= 960; ++k) pk = std::fmax(pk, std::fabs(s.specIn(w - k)));
        peakDb = toDb(pk);
        sound = peakDb > -60.f;
        if (!sound) {
            for (float& v : in) v = 0.f;
            for (float& v : add) v = 0.f;
            for (float& v : barIn) v = std::fmax(0.f, v - 0.06f);
            for (float& v : barOut) v = std::fmax(0.f, v - 0.06f);
            noteHz = 0.f; note = -1; cand_ = -1;
            return;
        }
        for (int i = 0; i < N; ++i) z_[i] = {s.specIn(w - N + i) * win_[i], s.specOut(w - N + i) * win_[i]};
        fft_.forward(z_.data());
        // one transform for both: input in the real part, output in the imaginary part
        const float norm = 16.f / ((float)N * (float)N * 1.5f), og = std::pow(10.f, -outDb / 10.f);
        double kIn = 0, kOut = 0;
        for (int k = 1; k < N / 2; ++k) {
            const dsp::Cf a = z_[k], b = z_[N - k];
            pIn_[k] = ((a.r + b.r) * (a.r + b.r) + (a.i - b.i) * (a.i - b.i)) * 0.25f * norm;
            pOut_[k] = ((a.r - b.r) * (a.r - b.r) + (a.i + b.i) * (a.i + b.i)) * 0.25f * norm * og;
            kIn += pIn_[k] * kw_[k];
            kOut += pOut_[k] * kw_[k];
        }
        // the picture follows the level of the track, like LBass itself does
        float top = 1e-9f;
        for (int k = 2; k < N / 2; ++k) top = std::fmax(top, pIn_[k]);
        const float topDb = 10.f * std::log10(top);
        ref_ = topDb > ref_ ? topDb : std::fmax(-50.f, ref_ + (topDb - ref_) * 0.01f);
        for (int r = 0; r < kRows; ++r) {
            const float a = band(pIn_, rowHz(r + 0.5), rowHz(r - 0.5)), b = band(pOut_, rowHz(r + 0.5), rowHz(r - 0.5));
            in[r] = std::pow(gui::clamp01((b - ref_ + 40.f) / 40.f), 1.6f);
            add[r] = gui::clamp01((b - a - 1.5f) / 6.f);
        }
        for (int i = 0; i < kBars; ++i) {
            const double lo = barHz(i), hi = barHz(i + 1);
            const float a = gui::clamp01((band(pIn_, lo, hi) - ref_ + 40.f) / 42.f), b = gui::clamp01((band(pOut_, lo, hi) - ref_ + 40.f) / 42.f);
            barIn[i] = a > barIn[i] ? a : barIn[i] + (a - barIn[i]) * 0.3f;
            barOut[i] = b > barOut[i] ? b : barOut[i] + (b - barOut[i]) * 0.3f;
        }
        // loudness: K-weighted like LUFS, rests left out, mean over about 3 s
        const float kDb = 10.f * (float)std::log10(kIn + 1e-12);
        loudest_ = std::fmax(kDb, loudest_ - 0.02f);
        if (kDb > loudest_ - 20.f) {
            n_ = std::min(n_ + 1, 100);
            mIn_ += (kIn - mIn_) / n_;
            mOut_ += (kOut - mOut_) / n_;
        }
        findNote(s, w);
    }
    bool matchReady() const { return n_ >= 30; }
    // loudness of the output against the input, without OUTPUT
    float matchDb() const { return 10.f * (float)std::log10((mOut_ + 1e-12) / (mIn_ + 1e-12)); }
    static double barHz(int i) { return 25.0 * std::pow(8000.0 / 25.0, (double)i / kBars); }

private:
    dsp::FFT fft_;
    std::vector<dsp::Cf> z_;
    std::vector<float> win_, pIn_, pOut_, kw_;
    float rate_ = 0.f, ref_ = -30.f, loudest_ = -120.f;
    int last_ = 0, still_ = 1000, n_ = 0, cand_ = -1, candN_ = 0, lost_ = 0;
    double mIn_ = 0, mOut_ = 0;

    void setRate(float sr) {
        rate_ = sr;
        n_ = 0;
        for (int k = 0; k <= N / 2; ++k) {
            const double f = k * (double)sr / N, hp = f * f / (f * f + 38.1 * 38.1), r = std::pow(f / 1500.0, 4.0);
            kw_[k] = (float)(hp * hp * (1.0 + 2.512 * r) / (1.0 + r));
        }
    }
    // level of a band in dB (a sine reads its own level)
    float band(const std::vector<float>& p, double lo, double hi) const {
        double a = lo * N / rate_, b = hi * N / rate_;
        if (b - a < 1.5) { // narrower than the window's main lobe: interpolate
            const double m = 0.5 * (a + b);
            const int k = std::max(1, std::min(N / 2 - 2, (int)m));
            const float t = gui::clamp01((float)(m - k));
            return 10.f * std::log10((p[k] + (p[k + 1] - p[k]) * t) * 1.5f + 1e-12f);
        }
        a = std::max(0.0, a + 0.5); b = std::min(N / 2 - 1.0, b + 0.5); // bin k covers k-0.5 .. k+0.5
        float sum = 0.f;
        for (int k = (int)a; k <= (int)b; ++k) {
            const double from = std::max(a, (double)k), to = std::min(b, k + 1.0);
            if (to > from) sum += p[k] * (float)(to - from);
        }
        return 10.f * std::log10(sum + 1e-12f);
    }
    // normalised autocorrelation of the input at about 3 kHz; the first strong peak is the note
    void findNote(const LBassScopeSource& s, int w) {
        const int M = 460, kMaxLag = 150;
        float x[M], nd[kMaxLag + 1];
        for (int i = 0; i < M; ++i) {
            float v = 0.f;
            for (int k = 0; k < 8; ++k) v += s.specIn(w - (M - i) * 8 + k);
            x[i] = v;
        }
        const float sr = rate_ / 8.f;
        const int minLag = std::max(4, (int)(sr / 420.f));
        float best = 0.f;
        for (int l = minLag; l <= kMaxLag; ++l) {
            float ac = 0.f, e = 1e-9f;
            for (int i = 0; i + l < M; ++i) { ac += x[i] * x[i + l]; e += x[i] * x[i] + x[i + l] * x[i + l]; }
            nd[l] = 2.f * ac / e;
            best = std::fmax(best, nd[l]);
        }
        int lag = 0;
        if (best > 0.6f)
            for (int l = minLag + 1; l < kMaxLag; ++l)
                if (nd[l] > 0.88f * best && nd[l] >= nd[l - 1] && nd[l] > nd[l + 1]) { lag = l; break; }
        if (!lag) { if (++lost_ > 20) { noteHz = 0.f; note = -1; } return; }
        lost_ = 0;
        const float a = nd[lag - 1], b = nd[lag], c = nd[lag + 1], d = a - 2.f * b + c;
        const float hz = sr / (lag + (d < 0.f ? 0.5f * (a - c) / d : 0.f));
        const float m = 69.f + 12.f * std::log2(hz / 440.f);
        const int n = (int)std::lround(m);
        if (n == cand_) ++candN_;
        else { cand_ = n; candN_ = 1; }
        if (candN_ >= 2) { note = n; noteHz = hz; cents = (m - n) * 100.f; }
    }
};

// ---------------------------------------------------------------- the bass
class Fish {
public:
    struct Look { float mouth, belly, spines, tail; bool teeth, modern; };
    enum { kHookAt = 360, kBiteAt = 1350, kGoneAt = 1410 }; // frames of silence: 12 s, 45 s, 47 s

    bool gone() const { return gone_; }
    int hook() const { return (int)std::lround(hookY_); }  // tip of the hook below the top of the display; <= 0 = not there
    bool hit(int x, int y) const { return !gone_ && std::abs(x - (int)X) <= 16 && std::abs(y - (int)y_) <= 8; }
    void poke() { kick_ = 7.f; blink_ = 0; for (int k = 0; k < 5; ++k) bubble(); }

    // depth 0..1 or < 0 = keep; onset 0..1 = a note started, that hard
    void step(float depth, float onset, float punch, const Look& k, int silent, bool motion) {
        look_ = k;
        if (silent == 0) {
            if (gone_) { gone_ = false; y_ = (float)L::kDisplay.y0 - 8; }
            hookY_ = std::fmax(0.f, hookY_ - 5.f);
        }
        if (depth >= 0.f) goal_ = 58.f + 20.f * gui::clamp01(depth);
        float to = goal_;
        if (silent > 45 && motion) to = 69.f + 3.f * std::sin(phase_ * 0.11f);
        if (!motion) { kick_ = 0.f; hookY_ = 0.f; gone_ = false; slope_ = 0.f; mouth_ = k.mouth; y_ = std::floor(to); bub_.clear(); return; }
        if (silent >= kHookAt && silent < kGoneAt) hookY_ = std::fmin(20.f, hookY_ + 0.35f);
        if (silent >= kBiteAt) { // should have played something
            if (silent < kGoneAt - 30) { to = 48.f + 18.f; y_ = gui::approach(y_, to, 0.2f); }
            else { hookY_ = std::fmax(0.f, hookY_ - 1.2f); y_ -= 1.2f; to = y_; gone_ = gone_ || y_ < 38.f; if (gone_) hookY_ = 0.f; }
        }
        const float before = y_;
        if (silent < kBiteAt) y_ = gui::approach(y_, to, silent ? 0.05f : 0.16f, 0.02f);
        slope_ = gui::approach(slope_, std::fmax(-1.f, std::fmin(1.f, (y_ - before) * 0.6f)), 0.35f);
        const float back = hookY_ > 1.f && silent < kBiteAt ? -6.f : 0.f;
        back_ = gui::approach(back_, back, 0.06f);
        if (onset > 0.f) { kick_ = std::fmax(kick_, punch * 6.f); if (onset > 0.5f) { bubble(); bubble(); } }
        kick_ *= 0.84f;
        mouth_ = gui::approach(mouth_, k.mouth, k.mouth > mouth_ ? 0.6f : 0.3f);
        phase_ += silent > 45 ? 0.12f : 0.2f + 0.55f * k.tail;
        blink_ = blink_ > 0 ? blink_ - 1 : (rng_.uni() < 0.012f ? 4 : 0);
        if (silent > 45 && rng_.uni() < 0.02f) bubble();
        bub_.step(-0.012f, 0.97f);
    }

    void draw(Canvas& c) const {
        const gui::Rect r = L::kDisplay;
        bub_.each([&](const gui::Particle& p) {
            const int x = (int)p.x, y = (int)p.y;
            if (!r.contains(x + 1, y + 1) || !r.contains(x, y)) return;
            c.put(x, y, cPhosMid);
            if (p.age > 12) { c.put(x + 1, y, cPhosDim); c.put(x, y + 1, cPhosDim); }
        });
        if (hook() > 1) { // line and hook
            const int hx = 259, hy = r.y0 + hook();
            c.vline(hx, r.y0, hy - 5, cPhosDim);
            for (int k = 0; k < 5; ++k) c.put(hx, hy - 4 + k, cAmber);
            c.put(hx - 1, hy + 1, cAmber); c.put(hx - 2, hy + 1, cAmber); c.put(hx - 3, hy, cAmber); c.put(hx - 3, hy - 1, cAmber);
        }
        if (!gone_) body(c);
    }

private:
    static constexpr float X = 248.f;
    Look look_{0, 0, 0, 0, false, false};
    float y_ = 70.f, goal_ = 70.f, slope_ = 0.f, kick_ = 0.f, mouth_ = 0.f, phase_ = 0.f, hookY_ = 0.f, back_ = 0.f;
    int blink_ = 0;
    bool gone_ = false;
    gui::Particles bub_{24};
    gui::Rng rng_{0xBA55};

    void bubble() { bub_.spawn({X + 12.f + rng_.range(-1, 2), y_ + rng_.range(-1, 2), rng_.range(-0.5f, 0.15f), rng_.range(-0.5f, -0.1f), 22.f + 16.f * rng_.uni()}); }

    void body(Canvas& c) const {
        static const int up[21] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 5, 5, 5, 5, 4, 4, 4, 3, 3, 2, 1};
        static const int dn[21] = {1, 1, 1, 2, 2, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 2, 2, 1};
        const gui::Rect r = L::kDisplay;
        const int ox = (int)std::lround(X + kick_ + back_), oy = (int)std::lround(y_);
        auto put = [&](int x, int y, uint32_t col) { // the body bends towards the tail and points where it swims
            const float swim = x < 2 ? std::sin(phase_ + x * 0.28f) * (2.f - x) * 0.11f : 0.f;
            const int px = ox + x, py = oy + y + (int)std::lround(swim + slope_ * x * 0.25f);
            if (r.contains(px, py)) c.put(px, py, col);
        };
        const bool mod = look_.modern;
        // tail: a fork
        for (int k = 0; k < 6; ++k)
            for (int y = -k; y <= k; ++y) {
                if (k > 3 && std::abs(y) < k - 3) continue;
                put(-11 - k, y, std::abs(y) == k || k == 5 ? cPhos : mod ? cPhosMid : ((k + y) & 1) ? cPhosDim : cScreen);
            }
        // spines
        const int sp = (int)std::lround(look_.spines * 5.f);
        for (int x = -5; x <= 4; ++x) {
            const int top = -up[x + 10] - 1, h = (x & 1) ? sp : std::max(0, sp - 2);
            for (int k = 0; k < h; ++k) put(x - k / 2, top - k, x & 1 ? (k == h - 1 ? cPhos : cPhosMid) : cPhosDim);
        }
        put(-4, dn[6] + 1, cPhosMid); put(-5, dn[5] + 1, cPhosMid); put(-5, dn[5] + 2, cPhosMid); // fin below
        const int gape = (int)std::lround(mouth_ * 4.f);
        for (int x = -10; x <= 10; ++x) {
            const int i = x + 10, fat = (int)std::lround(look_.belly * std::fmax(0.f, 1.f - std::fabs((x - 1) / 8.f)));
            const int u = up[i], d = std::max(1, dn[i] + fat), open = x > 5 ? gape * (x - 5) / 5 : 0;
            for (int y = -u; y <= d; ++y) {
                const bool edge = y == -u || y == d || x == -10;
                uint32_t col;
                if (edge) col = cPhos;
                else if (x < 4 && y == 0) col = x % 3 ? cPhosMid : cPhos;                    // the stripe of a bass
                else if (x == 3) col = cPhosMid;                                            // gill
                else if (mod) col = ((x + (y & 1) * 2) & 3) == 0 ? cPhosMid : y < 0 ? cPhosDim : cPhosFaint; // scales
                else col = y < 0 ? cPhosFaint : cScreen;
                put(x, y > 0 ? y + open : y, col);
            }
            for (int k = 1; k <= open; ++k) put(x, k, cScreen);
            if (x > 5) {
                if (!open) put(x, 0, cPhosDim);
                else { put(x, 0, cPhos); put(x, open + 1, cPhos); }
                if (look_.teeth && open >= 2 && (x & 1)) { put(x, 1, 0xE8FFEE); put(x - 1, open, 0xE8FFEE); }
            }
        }
        // eye, in a dark socket
        for (int y = -2; y <= 0; ++y) for (int x = 5; x <= 7; ++x) if (x < 7 || y < 0) put(x, y, cScreen);
        if (blink_ > 0) { put(5, -1, cPhos); put(6, -1, cPhos); }
        else {
            const uint32_t e = mod ? cAmber : 0xC8FFD8;
            const bool up2 = hook() > 1; // looks up at it
            put(5, -2, e); put(6, -2, up2 ? cScreen : e); put(5, -1, e); put(6, -1, up2 ? e : cScreen);
        }
        const int f = std::sin(phase_ * 0.7f) > 0.f ? 1 : 0; // side fin
        put(0, 2, cPhos); put(-1, 2 + f, cPhos); put(-2, 3, cPhosMid);
    }
};

// ---------------------------------------------------------------- the editor
class LBassEditor : public gui::Editor {
public:
    LBassEditor(PluginCore* core, const LBassScopeSource* scope) : Editor(core, CW, CH, 2), scope_(scope) {
        addKnob(pHarmonics, L::colX(1) - 2, kHeroCy, KnobSize::Hero);
        addKnob(pGrowl, L::colX(2) + 1, kHeroCy, KnobSize::Hero);
        addPair(3, pClank, -1);
        addButton(pGrit, L::colX(3), L::kSmallBottom);
        addPair(4, pSub, pPunch);
        addPair(5, pTight, -1);
        addButton(pSafe, L::colX(5), L::kSmallBottom); // directly under TIGHT: it only changes how TIGHT works
        addButton(pCab, L::colX(L::kOutputCol), L::kSmallTop); // signal order: cabinet, then level
        addKnob(pOutput, L::colX(L::kOutputCol), L::kSmallBottom, KnobSize::Small);
        crt_ = L::kScreen;

        crtStyle_.screen = cScreen;
        crtStyle_.bright = cPhos;
        crtStyle_.mid = cPhosMid;
        crtStyle_.dim = cPhosDim;
        crtStyle_.faint = cPhosFaint;
        crtStyle_.bezel = cBezel;
        crtStyle_.bezelHi = cBezelHi;
        crtStyle_.bezelLo = cBezelLo;
        crtStyle_.corner = cCase;

        panel_.ink = cInk;
        panel_.inkHi = cCaseHi;
        panel_.bracket = 0x857C65; // ink at ~50 % over the case
        panel_.grooveLo = cCaseLo;
        panel_.grooveHi = cCaseHi;
        panel_.shadow = cCaseLo;
        panel_.accent = 0xB4561C;

        sonar_.assign((size_t)kCols * kRows, cScreen);
        for (int i = 0; i < kCols; ++i) pushColumn(false); // the sea floor is there from the start
    }

protected:
    const char* presetInfo(int p) const override {
        return p >= 0 && p < (int)(sizeof kPresetInfo / sizeof *kPresetInfo) ? kPresetInfo[p] : nullptr;
    }
    bool randomizable(int param) const override { return param != pCab && Editor::randomizable(param); }

    bool tooltipAt(int x, int y, const char*& title, const char*& text) override {
        if (kVoice.contains(x, y)) { title = core_->info(pVoice).name; text = core_->info(pVoice).help; return true; }
        if (L::kDisplay.contains(x, y)) {
            const int v = view();
            if (v == kSonar) {
                if (x < kSonarX - 1)
                    for (const Zone& z : kZones) if (y >= z.y - 1 && y <= z.y + 7) { title = z.title; text = z.tip; return true; }
                if (fish_.hit(x, y)) {
                    title = "The bass";
                    text = "Swims as deep as the note you play. SUB feeds it, CLANK raises its spines, GROWL moves its tail, GRIT "
                           "gives it teeth, PUNCH makes it dart. Do not leave it alone for too long.";
                    return true;
                }
                title = "Sonar";
                text = "Your sound over the last 5 seconds: treble at the surface, sub at the sea floor. Green = what comes in, "
                       "amber = what LBass adds. Click: spectrum, scope.";
            } else if (v == kSpectrum) {
                title = "Spectrum";
                text = "25 Hz to 8 kHz. Green = what comes in, amber = what LBass adds, dark = what it takes away. OUTPUT is left "
                       "out. Click: scope, sonar.";
            } else {
                title = "Scope";
                text = "Live view of the output waveform, always drawn at full height. Click: sonar, spectrum.";
            }
            return true;
        }
        if (readoutParam() < 0) {
            if (kNoteRow.contains(x, y)) { title = "Note"; text = "The note that comes in, and its frequency."; return true; }
            if (kTightRow.contains(x, y)) {
                title = "Tight meter";
                text = "What TIGHT does to the low end right now, 2 dB per step. Left (green) = held back, right (amber) = lifted.";
                return true;
            }
            if (kMatch.contains(x, y)) {
                title = "Match";
                text = "How much louder (+) or quieter (-) the output is than the input, by ear-weighted loudness over 3 seconds. "
                       "Click to set OUTPUT so that both are equal: then you compare the tone, not the volume.";
                return true;
            }
            if (kOutRow.contains(x, y)) {
                title = "Output level";
                text = "Peak of the louder side, -48 to 0 dBFS. The last block turns red when the output goes over 0.";
                return true;
            }
        }
        if (kClipLed.contains(x, y)) { title = "Clip"; text = "The output went over 0 dBFS. Turn OUTPUT down if nothing behind LBass does."; return true; }
        if (kPowerLed.contains(x, y)) { title = "Power"; text = "LBass is on. It adds no latency."; return true; }
        if (kAdvLed.contains(x, y)) {
            int p[8];
            float v[8];
            title = "ADV";
            text = scope_->foldPlan(p, v) > 0
                       ? "Lit: a v1.2 Tighten or Harmonics value from an older set is active on top of TIGHT / "
                         "HARMONICS, so those knobs cannot remove it. Click to fold it into the knobs: same sound, "
                         "and from then on the knobs control all of it (UNDO behind the zvelta mark goes back)."
                   : advanced()
                       ? "Lit: a setting that is not on the panel (Freq, Mix or a v1.2 Character or Mud Cut value "
                         "from an older set or automation) is active on top of the knobs."
                       : "Lights when a setting that is not on the panel (Freq, Mix, or a v1.2 value from an "
                         "older set or automation) changes the sound. All of them are at their defaults now.";
            return true;
        }
        return Editor::tooltipAt(x, y, title, text);
    }

    bool clickableAt(int x, int y) override {
        int p[8];
        float v[8];
        if (kVoice.contains(x, y) || L::kDisplay.contains(x, y)) return true;
        if (kMatch.contains(x, y)) return readoutParam() < 0 && matchable();
        return kAdvLed.contains(x, y) && scope_->foldPlan(p, v) > 0;
    }

    int controlAt(int x, int y) override { return kVoice.contains(x, y) ? pVoice : -1; }

    bool onClick(int x, int y, bool) override {
        if (kVoice.contains(x, y)) { setParam(pVoice, x >= kVoiceMid ? 1.f : 0.f); return true; }
        if (L::kDisplay.contains(x, y)) {
            if (view() == kSonar && fish_.hit(x, y)) fish_.poke();
            else scope_->displayView().store((view() + 1) % kViews, std::memory_order_relaxed);
            return true;
        }
        if (kMatch.contains(x, y) && readoutParam() < 0) {
            if (!matchable()) return false;
            setParam(pOutput, gui::clamp01((18.f - an_.matchDb()) / 30.f));
            return true;
        }
        if (!kAdvLed.contains(x, y)) return false;
        // ADV: fold the v1.2 trims into the panel knobs, all as one gesture of host edits
        int p[8];
        float v[8];
        const int n = scope_->foldPlan(p, v);
        if (n <= 0) return false;
        for (int k = 0; k < n; ++k) core_->guiBegin(p[k]);
        for (int k = 0; k < n; ++k) core_->guiSet(p[k], v[k]);
        for (int k = 0; k < n; ++k) core_->guiEnd(p[k]);
        return true;
    }

    // fly reels: six holes that turn with the knob; what the layer adds right now shines through them
    void drawKnobCap(Canvas& c, const Knob& k, float v) override {
        if (k.size != KnobSize::Hero) return;
        const float glow = glow_[k.param == pHarmonics ? 2 : 1];
        const uint32_t hole = gui::mixColour(0x121212, cAmber, glow), rim = gui::mixColour(0x242424, cAmberDim, glow);
        for (int i = 0; i < 6; ++i) {
            const double a = (225.0 - v * 270.0 + 30.0 + 60.0 * i) * 3.14159265358979 / 180.0;
            const int x = (int)std::lround(k.cx + 10.0 * std::cos(a)), y = (int)std::lround(k.cy - 10.0 * std::sin(a));
            for (int dy = -1; dy <= 2; ++dy)
                for (int dx = -1; dx <= 2; ++dx) {
                    const bool cornerPx = (dx == -1 || dx == 2) && (dy == -1 || dy == 2);
                    if (!cornerPx) c.put(x + dx, y + dy, dx == 2 || dy == 2 ? 0x6A6A6A : dx == -1 || dy == -1 ? rim : hole);
                }
        }
    }

    void paint(Canvas& c) override {
        step();
        background(c, [](Canvas& b) { drawCase(b); });

        // ---- CRT: header, preset selector, display, readout
        gui::drawCrtScreen(c, crtStyle_);
        static const char* const hookRows[12] = {"....-..", "....-..", "....#..", "...#.#.", "....#..", "....#..",
                                                 "....#..", "#...#..", "##..#..", "#...#..", ".#.##..", "..##..."};
        static const gui::Sprite hook{hookRows, 7, 12};
        const bool away = view() == kSonar && (fish_.hook() > 0 || fish_.gone()); // it is in the water
        gui::drawCrtHeader(c, "LBASS", "BASS ENHANCER", away ? nullptr : &hook, crtStyle_);
        drawPresets(c, crtStyle_);
        if (view() == kSonar) drawSonar(c);
        else if (view() == kSpectrum) drawSpectrum(c);
        else drawScope(c);
        drawStatus(c);

        // ---- knob panel
        gui::drawSeparator(c, L::kSepTop, panel_);
        gui::drawSections(c, kSections, 3, panel_);
        drawKnobs(gui::KnobStyle());
        drawVoice(c);

        // ---- bottom strip
        const gui::StripLed leds[] = {{"ADV", 0xFFB02E, advanced()}, {"CLIP", cRed, clip_ > 0}, {"POWER", 0x5CFF6A, true}};
        gui::drawBottomStrip(c, "LBASS", pluginDescriptor().version, [](Canvas& cv, int x, int y) { // the stripes are a fish, too
            static const uint32_t stripes[4] = {0xD8402E, 0xF0902A, 0xE8C83A, 0x4E9E4A};
            static const int half[26] = {4, 3, 2, 1, 1, 2, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 2, 2, 1, 1, 0};
            for (int k = 0; k < 26; ++k) {
                const int s = k < 5 ? 3 : 3 - std::min(3, (k - 5) / 5);
                for (int dy = -half[k]; dy <= half[k]; ++dy) cv.put(x + k, y + 4 + dy, stripes[s]);
            }
            cv.fill(x + 20, y + 2, 2, 2, cInk);
        }, leds, 3, panel_);
    }

private:
    enum { kSonar, kSpectrum, kScope, kViews };
    const LBassScopeSource* scope_;
    gui::CrtStyle crtStyle_;
    gui::PanelStyle panel_;
    Analyser an_;
    Fish fish_;
    std::vector<uint32_t> sonar_;       // kCols columns of kRows colours, ring
    int sonarW_ = 0;
    unsigned col_ = 0;                  // columns so far
    unsigned stepped_ = ~0u;            // frame_ of the last step
    float glow_[4] = {};                // CLANK, GROWL, HARM, SUB
    float lowSlow_ = -60.f, tightDb_ = 0.f;
    int silent_ = 0, sinceHit_ = 100, clip_ = 0;
    gui::LevelMeter out_;
    float seen_[pCab + 1] = {};

    int view() const { return scope_->displayView().load(std::memory_order_relaxed) % kViews; }
    float outputDb() const { return -18.f + 30.f * core_->param(pOutput); }
    bool matchable() const { return an_.matchReady() && std::fabs(an_.matchDb() + outputDb()) >= 0.3f; }
    void setParam(int p, float v) { core_->guiBegin(p); core_->guiSet(p, v); core_->guiEnd(p); }
    bool advanced() const {
        for (int p : kHidden)
            if (std::fabs(core_->param(p) - core_->info(p).defaultValue) > 0.002f) return true;
        return false;
    }

    // ---------------------------------------------------------------- once per frame
    void step() {
        if (stepped_ == frame_) return;
        stepped_ = frame_;
        bool changed = false;
        for (int p = 0; p <= pCab; ++p) {
            const float v = core_->param(p);
            if (v != seen_[p] && p != pOutput) changed = true; // another sound: measure its loudness afresh
            seen_[p] = v;
        }
        an_.step(*scope_, outputDb(), changed);
        silent_ = an_.sound ? 0 : std::min(silent_ + 1, 1 << 20);

        typedef LBassScopeSource S;
        const bool on = an_.sound;
        const float out = on ? scope_->meter(S::kOut) : 0.f, outDb = toDb(out);
        out_.push((outDb + 48.f) / 48.f);
        clip_ = out >= 1.f ? 30 : std::max(0, clip_ - 1);
        static const S::Meter src[4] = {S::kClank, S::kGrowl, S::kHarm, S::kLow};
        for (int i = 0; i < 4; ++i) {
            const float g = on ? gui::clamp01((toDb(scope_->meter(src[i])) - outDb + 32.f) / 28.f) : 0.f;
            glow_[i] = gui::approach(glow_[i], g, g > glow_[i] ? 0.7f : 0.2f);
        }
        tightDb_ = gui::approach(tightDb_, on ? scope_->meter(S::kTightDb) : 0.f, 0.5f);

        // a new note: the low end jumps by 5 dB
        const float low = on ? toDb(scope_->meter(S::kLow)) : -60.f;
        float onset = 0.f;
        ++sinceHit_;
        if (low - lowSlow_ > 5.f && low > -45.f && sinceHit_ > 4) { onset = gui::clamp01((low - lowSlow_) / 12.f); sinceHit_ = 0; }
        lowSlow_ += (low - lowSlow_) * (low > lowSlow_ ? 0.5f : 0.15f);

        const float sub = core_->param(pSub);
        Fish::Look k;
        k.mouth = on ? gui::clamp01((outDb + 30.f) / 26.f) : 0.f;
        k.belly = (sub - 0.5f) * 4.f + (tightDb_ < -4.f ? -1.f : tightDb_ > 4.f ? 1.f : 0.f);
        k.spines = core_->param(pClank);
        k.tail = on ? core_->param(pGrowl) * (0.3f + 0.7f * glow_[1]) : 0.f;
        k.teeth = core_->param(pGrit) > 0.5f;
        k.modern = core_->param(pVoice) > 0.5f;
        const float depth = an_.note >= 0 ? (float)(std::log2(400.0 / an_.noteHz) / std::log2(400.0 / 30.0)) : -1.f;
        fish_.step(depth, onset, 0.25f + core_->param(pPunch), k, silent_, animated());
        if (on || animated()) pushColumn(on);
    }

    // newest column of the sonar. Ordered dither keeps it grainy, like the echo of a real one
    void pushColumn(bool on) {
        static const float bayer[4] = {-0.09f, 0.03f, 0.06f, -0.03f};
        uint32_t* d = &sonar_[(size_t)sonarW_ * kRows];
        const float t = (float)col_ * 0.055f;
        const int floorRow = 37 - (int)std::lround(0.9f * std::sin(t) + 0.8f * std::sin(t * 2.3f + 1.f) * std::sin(t * 0.37f));
        for (int r = 0; r < kRows; ++r) {
            uint32_t c = cScreen;
            if (on) {
                const float v = an_.in[r] + bayer[(col_ & 1) * 2 + (r & 1)];
                if (v > 0.12f) c = echoColour(0.15f + 0.85f * std::floor(v * 7.f) / 6.f, an_.add[r]);
            }
            if (c == cScreen && r >= floorRow) c = r == floorRow ? cPhosDim : ((r + (int)col_) & 1) ? cPhosFaint : cScreen;
            d[r] = c;
        }
        sonarW_ = (sonarW_ + 1) % kCols;
        ++col_;
    }

    // ---------------------------------------------------------------- display
    // frequency range of the control in the readout; false = it has none
    bool touchedRange(double& lo, double& hi) const {
        switch (readoutParam()) {
        case pHarmonics: lo = 80; hi = 1000; return true;
        case pGrowl: lo = 500; hi = 1500; return true;
        case pClank: lo = 2000; hi = 5000; return true;
        case pGrit: lo = 80; hi = core_->param(pVoice) > 0.5f ? 1500 : 500; return true;
        case pSub: lo = 22; hi = 80; return true;
        case pTight: case pSafe: lo = 22; hi = core_->param(pVoice) > 0.5f ? 160 : 80; return true;
        case pPunch: lo = 22; hi = 8000; return true;
        case pCab: lo = 45; hi = 4600; return true;
        default: return false;
        }
    }
    uint32_t zoneColour(int i) const { return gui::mixColour(cPhosDim, i == 3 ? cPhos : cAmber, glow_[i]); }

    void drawSonar(Canvas& c) {
        const gui::Rect r = L::kDisplay;
        for (int i = 0; i < kCols; ++i) {
            const uint32_t* s = &sonar_[(size_t)((sonarW_ + i) % kCols) * kRows];
            for (int y = 0; y < kRows; ++y) c.put(kSonarX + i, r.y0 + y, s[y]);
        }
        // the water in front: the floor
        for (int x = kLaneX; x <= r.x1; ++x) {
            c.put(x, r.y1 - 2, cPhosDim);
            c.put(x, r.y1 - ((x + 1) & 1), cPhosFaint);
        }
        // depth scale
        for (int i = 0; i < 4; ++i) {
            c.text(r.x0, kZones[i].y, kZones[i].label, zoneColour(i));
            c.put(kSonarX - 2, r.y0 + (int)std::lround(hzRow(kZones[i].lo < 30 ? 30 : kZones[i].lo)), cPhosDim);
        }
        double lo, hi;
        if (touchedRange(lo, hi)) c.vline(kSonarX - 2, r.y0 + std::max(0, (int)std::lround(hzRow(hi))), r.y0 + std::min(kRows - 1, (int)std::lround(hzRow(lo))), cPhos);
        fish_.draw(c);
        if (fish_.gone()) c.textC(kSonarX + kCols / 2, 61, "GONE FISHING", cPhosDim);
    }

    void drawSpectrum(Canvas& c) {
        const gui::Rect r = L::kDisplay;
        const int H = 30;
        auto xOf = [&](double hz) { return r.x0 + (int)std::lround(4.0 * Analyser::kBars * std::log(hz / 25.0) / std::log(8000.0 / 25.0)); };
        double lo, hi;
        const bool touched = touchedRange(lo, hi);
        for (int i = 0; i < 4; ++i) {
            const int a = xOf(std::max(25.0, kZones[i].lo)), b = xOf(kZones[i].hi);
            c.textC((a + b) / 2, r.y0, kZones[i].label, zoneColour(i));
        }
        for (int b = 0; b < Analyser::kBars; ++b) {
            const int x = r.x0 + 4 * b, in = (int)std::lround(an_.barIn[b] * H), out = (int)std::lround(an_.barOut[b] * H);
            const bool mark = touched && Analyser::barHz(b + 1) > lo && Analyser::barHz(b) < hi;
            c.fill(x, r.y1, 3, 1, mark ? cPhos : cPhosFaint);
            for (int k = 1; k <= std::max(in, out); ++k) c.fill(x, r.y1 - k, 3, 1, k > out ? cPhosFaint : k > in ? cAmber : cPhosMid);
        }
    }

    void drawScope(Canvas& c) {
        const gui::Rect& r = L::kDisplay;
        const int X0 = r.x0, Y0 = r.y0, W = r.x1 - r.x0 + 1, H = r.y1 - r.y0 + 1, MID = Y0 + H / 2;
        for (int g = 0; g <= 6; ++g) c.vline(X0 + std::min(W - 1, g * W / 6), Y0, Y0 + H - 1, cPhosFaint, 2);
        c.hline(X0, X0 + W - 1, MID, cPhosFaint, 2);
        c.hline(X0, X0 + W - 1, Y0, cPhosFaint, 4);
        c.hline(X0, X0 + W - 1, Y0 + H - 1, cPhosFaint, 4);

        float s[1024];
        const int w = scope_->scopeWrite();
        for (int k = 0; k < 1024; ++k) s[k] = an_.sound ? scope_->scopeSample(w + k) : 0.f;
        int start = 1024 - W - 1;
        for (int k = start; k > start - 500; --k)
            if (s[k - 1] < 0.f && s[k] >= 0.f) { start = k; break; }
        float peak = 0.f;
        for (int x = 0; x < W; ++x) peak = std::fmax(peak, std::fabs(s[start + x]));
        const float scale = (H / 2 - 3) / (peak > 0.05f ? peak : 0.05f);
        int prev = MID;
        for (int x = 0; x < W; ++x) {
            int y = MID - (int)std::lround(s[start + x] * scale);
            y = y < Y0 + 1 ? Y0 + 1 : y > Y0 + H - 2 ? Y0 + H - 2 : y;
            const int a = x ? std::min(prev, y) : y, b = x ? std::max(prev, y) : y;
            for (int yy = a; yy <= b; ++yy) { c.put(X0 + x, yy, cPhos); c.put(X0 + x, yy + 1, cPhosDim); }
            prev = y;
        }
        // knock-out 2 px wider/taller than the toolkit's so the trace stops short of the label instead of touching it
        c.fill(r.x0 + 1, r.y0 + 1, Canvas::textW("SCOPE") + 4, 10, crtStyle_.screen);
        gui::drawPanelLabel(c, r, "SCOPE", crtStyle_);
    }

    // readout: the touched control, otherwise note, TIGHT, MATCH and the output level
    void drawStatus(Canvas& c) {
        const int X = L::kReadout.x0, R = L::kReadout.x1;
        int mx, my;
        if (readoutParam() >= 0) { drawReadout(c, nullptr, 0, nullptr, 0.f, crtStyle_); return; }
        if (mouseAt(mx, my) && kVoice.contains(mx, my)) {
            const bool m = core_->param(pVoice) > 0.5f;
            c.text(X, 49, "VOICE", cPhosMid);
            c.text(X, 59, m ? "MODERN" : "CLASSIC", cPhos, 2);
            c.text(X, 79, m ? "1.4, STRONGER" : "AS UP TO 1.3", cPhosDim);
            return;
        }
        char t[24];
        c.text(X, 49, "NOTE", cPhosDim);
        if (an_.note >= 0) {
            static const char* const names[12] = {"C", "C\x01", "D", "D\x01", "E", "F", "F\x01", "G", "G\x01", "A", "A\x01", "B"};
            std::snprintf(t, sizeof t, "%s%d", names[an_.note % 12], an_.note / 12 - 1);
            c.text(X + 36, 49, t, cPhos);
            std::snprintf(t, sizeof t, "%d HZ", (int)std::lround(an_.noteHz));
            c.textR(R, 49, t, cPhosMid);
        } else c.text(X + 36, 49, "-", cPhosDim);

        c.text(X, 59, "TIGHT", cPhosDim);
        const int steps = (int)std::lround(std::fmax(-10.f, std::fmin(10.f, tightDb_)) * 0.5f);
        for (int k = -5; k <= 5; ++k) {
            const bool lit = k < 0 ? k >= steps : k <= steps;
            c.fill(X + 67 + 6 * k, 60, 5, 5, k == 0 ? cPhosMid : lit && k < 0 ? cPhos : lit ? cAmber : cPhosFaint);
        }

        const bool can = matchable(), due = can && std::fabs(an_.matchDb() + outputDb()) >= 1.f, hot = can && mouseAt(mx, my) && kMatch.contains(mx, my);
        if (due || hot) { // a key on the screen
            c.fill(kMatch.x0, kMatch.y0, kMatch.x1 - kMatch.x0 + 1, 9, hot ? cPhosMid : cPhosFaint);
            c.text(X + 1, 69, "MATCH", hot ? cScreen : cPhos);
        } else c.text(X + 1, 69, "MATCH", can ? cPhosMid : cPhosDim);
        if (an_.matchReady()) {
            const float d = an_.matchDb() + outputDb();
            std::snprintf(t, sizeof t, "%+.1f DB", std::fabs(d) < 0.05f ? 0.0 : (double)d);
            c.textR(R, 69, t, hot ? cScreen : due ? cPhos : cPhosMid);
        } else c.textR(R, 69, "-", cPhosDim);

        c.text(X, 79, "OUT", cPhosDim);
        out_.draw(c, X + 22, 80, 13, 5, 5, 1, cPhos, cPhosMid, cPhosFaint);
        if (clip_ > 0) c.fill(X + 22 + 12 * 6, 80, 5, 5, cRed);
    }

    // ---------------------------------------------------------------- panel
    void drawVoice(Canvas& c) {
        const gui::Rect r = kVoice;
        const int W = r.x1 - r.x0 + 1, H = r.y1 - r.y0 + 1;
        const bool m = core_->param(pVoice) > 0.5f;
        int mx = -1, my = -1;
        const bool over = mouseAt(mx, my) && r.contains(mx, my);
        c.fill(r.x0, r.y0, W, H, 0x1A1A1E);
        c.bevel(r.x0, r.y0, W, H, cCaseLo, cCaseHi);
        for (int k = 0; k < 2; ++k) {
            const int x0 = k ? kVoiceMid : r.x0 + 1, x1 = k ? r.x1 - 1 : kVoiceMid - 1, w = x1 - x0 + 1;
            const bool on = m == (k == 1), hot = over && !on && (mx >= kVoiceMid) == (k == 1);
            c.fill(x0, r.y0 + 1, w, H - 2, on ? 0x1E1E22 : hot ? 0x404046 : 0x34343A);
            c.bevel(x0, r.y0 + 1, w, H - 2, on ? 0x101014 : hot ? 0x8A8A94 : 0x66666E, on ? 0x3A3A40 : 0x141418);
            const char* t = k ? "MODERN" : "CLASSIC";
            const int y = r.y0 + 4 + on, tx = x0 + (w - Canvas::textW(t) - 9) / 2;
            c.fill(tx, y + 1, 5, 5, on ? 0xFF9A1F : 0x4A3A20);
            if (on) { c.hline(tx, tx + 4, y, 0x8A5A20); c.hline(tx, tx + 4, y + 6, 0x8A5A20); }
            c.text(tx + 9, y, t, on ? 0xFFC070 : hot ? 0xE8E4D8 : 0xA8A498);
        }
    }

    // beige plastic that has seen some summers: grain, a yellowed side, cooling slots
    static void drawCase(Canvas& c) {
        static const uint32_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        gui::Rng rng(0x1BA55);
        for (int y = 0; y < CH; ++y)
            for (int x = 0; x < CW; ++x) {
                const float sun = gui::clamp01((float)(x - 190) / 420.f + (float)(110 - y) / 420.f); // the window was on the right
                const float n = rng.uni();
                uint32_t p = sun * 16.f > (float)bayer[y & 3][x & 3] + 0.5f ? 0xD1C29A : cCase;
                if (n < 0.035f) p = gui::mixColour(p, cCaseLo, 0.22f);
                else if (n > 0.965f) p = gui::mixColour(p, cCaseHi, 0.35f);
                c.put(x, y, p);
            }
        c.bevel(0, 0, CW, CH, cCaseHi, cCaseDark);
        c.bevel(1, 1, CW - 2, CH - 2, cCaseHi, cCaseLo);
        for (int side = 0; side < 2; ++side) // slots beside the tube
            for (int y = 18; y <= 86; y += 5) {
                const int x = side ? 387 : 5;
                c.fill(x, y, 8, 2, 0x5A5240);
                c.hline(x, x + 7, y + 2, cCaseHi);
                c.put(x, y, cCaseDark); c.put(x + 7, y, cCaseDark);
            }
    }
};

} // namespace

gui::Editor* createLBassEditor(PluginCore* core, const LBassScopeSource* scope) { return new LBassEditor(core, scope); }
void lbassEditorSize(int& w, int& h) { w = CW * 2; h = CH * 2; }
