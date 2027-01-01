// Bigfoot tests (links the core directly).
// The parts are tk::section()s (tools/testkit/testkit.h): --list, --only pitch,knobs, --shard 1/8;
// scripts/test.py runs them in parallel. "fix.*" are regression tests for bugs of version 1.0.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "testkit.h"
#include "dsp/fft.h"
#include "gui/pixel_gui.h"
#include "bigfoot_engine.h"

bigfoot::Engine* bigfootEngine(PluginCore* c);

using namespace bigfoot;

namespace {

double FS = 48000.0;
const double BPM = 120.0;

// ---------------------------------------------------------------- helpers
struct Render {
    std::vector<float> L, R;
};

struct Seq {
    std::vector<MidiEvent> ev;
    double fs = 48000.0;
    size_t at(double beat) const { return (size_t)std::llround(beat * 60.0 / BPM * fs); }
    void note(double beat, double len, int n, int vel = 100) {
        ev.push_back(tk::noteOn((int)at(beat), n, vel));
        ev.push_back(tk::noteOff((int)at(beat + len), n));
    }
    void chord(double beat, double len, std::initializer_list<int> ns, int vel = 100) {
        for (int n : ns) note(beat, len, n, vel);
    }
    void cc(double beat, int num, int val) { ev.push_back(tk::cc((int)at(beat), num, val)); }
    void ramp(double b0, double b1, int num, int v0, int v1) {
        const int steps = 64;
        for (int i = 0; i <= steps; ++i) cc(b0 + (b1 - b0) * i / steps, num, v0 + (v1 - v0) * i / steps);
    }
};

void setPatch(PluginCore* c, int p) { c->loadProgram(p); }

Render render(PluginCore* c, const std::vector<MidiEvent>& ev, double sec, int block = 256, double bpm = BPM) {
    Render r;
    c->reset();
    r.L = tk::runSynth(c, ev, (size_t)(sec * FS), block, &r.R, bpm, FS);
    return r;
}

double rmsDb2(const Render& r, size_t a, size_t b) {
    b = std::min(b, r.L.size());
    double s = 0;
    for (size_t i = a; i < b; ++i) s += (double)r.L[i] * r.L[i] + (double)r.R[i] * r.R[i];
    return 10.0 * std::log10(s / (double)(b > a ? 2 * (b - a) : 1) + 1e-20);
}
double peak2(const Render& r, size_t a = 0, size_t b = (size_t)-1) {
    return std::max(tk::peakAbs(r.L, a, b), tk::peakAbs(r.R, a, b));
}
bool finite2(const Render& r) { return tk::allFinite(r.L) && tk::allFinite(r.R); }

// BS.1770 K-weighted loudness of [a, b) (48 kHz coefficients; fine for a relative check at 44.1/96)
double lufs(const Render& r, size_t a, size_t b) {
    b = std::min(b, r.L.size());
    auto kw = [&](const std::vector<float>& x) {
        double s1[2] = {0, 0}, s2[2] = {0, 0};
        const double b0 = 1.53512485958697, b1 = -2.69169618940638, b2 = 1.19839281085285;
        const double a1 = -1.69065929318241, a2 = 0.73248077421585;
        const double c1 = -1.99004745483398, c2 = 0.99007225036621;
        double acc = 0;
        for (size_t i = 0; i < b; ++i) {
            const double v = x[i];
            const double y = b0 * v + s1[0];
            s1[0] = b1 * v - a1 * y + s1[1];
            s1[1] = b2 * v - a2 * y;
            const double z = y + s2[0];
            s2[0] = -2.0 * y - c1 * z + s2[1];
            s2[1] = y - c2 * z;
            if (i >= a) acc += z * z;
        }
        return acc / (double)(b - a);
    };
    return -0.691 + 10.0 * std::log10(kw(r.L) + kw(r.R) + 1e-20);
}

// 2nd-order high-pass at fc (RBJ), for click detection
std::vector<float> highpass(const std::vector<float>& x, double fc) {
    const double w = 2 * 3.14159265358979 * fc / FS, cs = std::cos(w), al = std::sin(w) / (2 * 0.7071);
    const double b0 = (1 + cs) / 2, b1 = -(1 + cs), b2 = (1 + cs) / 2, a0 = 1 + al, a1 = -2 * cs, a2 = 1 - al;
    std::vector<float> y(x.size());
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        const double v = (b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        x2 = x1; x1 = x[i]; y2 = y1; y1 = v;
        y[i] = (float)v;
    }
    return y;
}

// time/frequency fingerprint: 2048-sample frames x 10 octave bands of mid + side energy (dB)
std::vector<double> fingerprint(const Render& r) {
    const int N = 2048;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> buf(N);
    std::vector<double> f;
    for (size_t p = 0; p + N <= r.L.size(); p += N) {
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < N; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / (N - 1));
                const double v = pass == 0 ? 0.5 * (r.L[p + i] + r.R[p + i]) : 0.5 * (r.L[p + i] - r.R[p + i]);
                buf[i] = dsp::Cf{(float)(v * w), 0.0f};
            }
            fft.forward(buf.data());
            const int bands = pass == 0 ? 10 : 1;
            for (int bnd = 0; bnd < bands; ++bnd) {
                const double lo = pass == 0 ? 20.0 * std::pow(2.0, bnd) : 20.0, hi = pass == 0 ? lo * 2 : 20000.0;
                double e = 0;
                for (int k = std::max(1, (int)(lo / FS * N)); k <= std::min(N / 2 - 1, (int)(hi / FS * N)); ++k)
                    e += (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
                f.push_back(10 * std::log10(e + 1e-12));
            }
        }
    }
    return f;
}
// mean absolute difference of two fingerprints. levelFree: first remove the best single gain
// offset (median difference), so a knob that only makes the sound louder / quieter does not count
double fpDistance(const std::vector<double>& a, const std::vector<double>& b, bool levelFree = false) {
    std::vector<double> d;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        const double x = std::max(a[i], -60.0), y = std::max(b[i], -60.0);
        if (x <= -60.0 && y <= -60.0) continue;
        d.push_back(x - y);
    }
    if (d.empty()) return 0.0;
    double off = 0;
    if (levelFree) {
        std::vector<double> m = d;
        std::nth_element(m.begin(), m.begin() + m.size() / 2, m.end());
        off = m[m.size() / 2];
    }
    double s = 0;
    for (double v : d) s += std::fabs(v - off);
    return s / (double)d.size();
}

// mid energy (dB) in [lo, hi) Hz over [a, b), averaged over 4096-sample Hann frames
double bandDb(const Render& r, size_t a, size_t b, double lo, double hi, int N = 4096) {
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> buf(N);
    double e = 0;
    b = std::min(b, r.L.size());
    for (size_t p = a; p + N <= b; p += N / 2) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / (N - 1));
            buf[i] = dsp::Cf{(float)(0.5 * (r.L[p + i] + r.R[p + i]) * w), 0.0f};
        }
        fft.forward(buf.data());
        for (int k = std::max(1, (int)(lo / FS * N)); k < std::min(N / 2, (int)(hi / FS * N)); ++k)
            e += (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
    }
    return 10 * std::log10(e + 1e-20);
}
// brightness of a sustained note: energy above 6 harmonics relative to the total (dB)
double brightDb(const Render& r, size_t a, size_t b, double f0) {
    return bandDb(r, a, b, 6.5 * f0, 16000.0) - bandDb(r, a, b, 20.0, 16000.0);
}

bool isPoly(int p) { return patch(p).mode == POLY; }
std::vector<int> testNotes(int p) {
    const Patch& P = patch(p);
    if (isPoly(p) && P.penvSt == 0) return {60, 64, 67};   // zaps are played one note at a time
    if (std::strcmp(P.cat, "BASS") == 0) return {36};
    return {60};
}

// held (sustaining patches) or re-struck (percussive patches) test chord, for level checks
double attackSec(int p) { return patch(p).riseBeats > 0 ? patch(p).riseBeats * 60.0 / BPM : patch(p).aa / 1000.0; }
struct LevelResult { double lufs, peak; bool finite; double rms; };
LevelResult levelTest(PluginCore* c, int p, int vel = 100, int mw = 0) {
    const Patch& P = patch(p);
    Seq s; s.fs = FS;
    const auto ns = testNotes(p);
    const bool percussive = P.as < 0.5f;
    double a0 = 0.5 + (P.riseBeats > 0 ? 1.0 : 2.0) * attackSec(p), len = 4.0;
    if (percussive) {
        for (int k = 0; k < 8; ++k) for (int n : ns) s.note(k * 1.0, 0.8, n, vel);
        a0 = 0.5; len = 4.0;
    } else {
        for (int n : ns) s.note(0, (a0 + 3.0) * 2.0, n, vel);
    }
    const double total = a0 + 3.2;
    if (mw > 0) s.cc(0, 1, mw);
    Render r = render(c, s.ev, total + 0.3);
    (void)len;
    return {lufs(r, (size_t)(a0 * FS), (size_t)((a0 + 3.0) * FS)), 20 * std::log10(peak2(r) + 1e-12), finite2(r),
            rmsDb2(r, (size_t)(a0 * FS), (size_t)((a0 + 3.0) * FS))};
}

// phrase for the "every knob changes the sound" test: overlapping notes (glide/legato), releases
// (decay/space) and a re-attack
std::vector<MidiEvent> knobPhrase(int p) {
    Seq s; s.fs = FS;
    const bool bass = std::strcmp(patch(p).cat, "BASS") == 0;
    const int a = bass ? 36 : 60, b = bass ? 43 : 67;
    if (isPoly(p)) {
        s.chord(0, 0.9, {a, a + 4});
        s.chord(1.0, 1.8, {b, b + 3});
    } else {
        s.note(0, 1.0, a);
        s.note(0.9, 2.0, b);
    }
    s.note(3.4, 0.4, a + 12, 110);
    return s.ev;
}

// time between envelope repeats (autocorrelation of a 1 kHz envelope) in [lo, hi] seconds
double envelopePeriod(const Render& r, size_t a, size_t b, double lo, double hi) {
    const int dec = (int)(FS / 1000);
    std::vector<double> env;
    for (size_t i = a; i + dec <= b; i += dec) {
        double s = 0;
        for (int k = 0; k < dec; ++k) s += std::fabs(r.L[i + k]) + std::fabs(r.R[i + k]);
        env.push_back(s / dec);
    }
    double mean = 0;
    for (double v : env) mean += v;
    mean /= env.size();
    for (double& v : env) v -= mean;
    int best = -1;
    double bv = -1e30;
    std::vector<double> ac((size_t)(hi * 1000) + 3, 0.0);
    for (int lag = (int)(lo * 1000) - 1; lag <= (int)(hi * 1000) + 1; ++lag) {
        double s = 0;
        for (size_t i = 0; i + lag < env.size(); ++i) s += env[i] * env[i + lag];
        ac[lag] = s;
        if (lag >= (int)(lo * 1000) && lag <= (int)(hi * 1000) && s > bv) { bv = s; best = lag; }
    }
    if (best <= 0) return 0;
    const double y0 = ac[best - 1], y1 = ac[best], y2 = ac[best + 1];
    const double d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
    return (best + (std::isfinite(d) ? d : 0.0)) / 1000.0;
}

// ---------------------------------------------------------------- sessions of version 1.0
// knobs off centre, so that the old response curves are compared as well
float oldKnob(int i) {
    static const float k[10] = {0.55f, 0.45f, 0.6f, 0.65f, 0.3f, 0.4f, 0.45f, 0.55f, 0.6f, 0.5f};
    return k[i];
}
// what version 1.0 wrote: header (magic, format, 11 parameters, program) + values
std::vector<uint8_t> oldState(int p) {
    std::vector<uint8_t> st(16 + 4 * 11);
    const uint32_t hdr[4] = {0x4C565354, 1, 11, (uint32_t)p};
    std::memcpy(st.data(), hdr, 16);
    for (int i = 0; i < 11; ++i) {
        const float v = i < 10 ? oldKnob(i) : (float)p / 23.0f;
        std::memcpy(st.data() + 16 + 4 * i, &v, 4);
    }
    return st;
}
// loudness (LUFS) and four band levels of a short phrase
void sessionFigures(PluginCore* c, int p, double* f) {
    Seq s; s.fs = FS;
    const bool bass = std::strcmp(patch(p).cat, "BASS") == 0;
    const int a = bass ? 33 : 57;
    if (isPoly(p)) { s.chord(0, 1.5, {a, a + 3, a + 7}); s.chord(2, 3, {a - 4, a, a + 3}, 80); }
    else { s.note(0, 0.8, a); s.note(1, 0.8, a + 7, 80); s.note(2, 3, a + 3); }
    const Render r = render(c, s.ev, 3.0);
    const double edge[5] = {30, 150, 600, 2400, 9600};
    f[0] = lufs(r, 0, r.L.size());
    for (int k = 0; k < 4; ++k) f[k + 1] = bandDb(r, 0, r.L.size(), edge[k], edge[k + 1]) - 60.0;
}
double diffDb(const Render& a, const Render& b) {   // energy of a - b against a
    double d = 0, e = 1e-20;
    for (size_t i = 0; i < a.L.size(); ++i) {
        d += ((double)a.L[i] - b.L[i]) * ((double)a.L[i] - b.L[i]) + ((double)a.R[i] - b.R[i]) * ((double)a.R[i] - b.R[i]);
        e += (double)a.L[i] * a.L[i] + (double)a.R[i] * a.R[i];
    }
    return 10 * std::log10(d / e + 1e-20);
}
// sessionFigures() of the version 1.0 binary
const double kSession10[kNumOldPatches][5] = {
    {-13.9, 8.3, 2.9, -11.0, -30.0},   // Fat Bass
    {-13.5, 10.0, -16.7, -39.8, -84.2},   // Sub Thump
    {-14.1, 5.6, 3.3, -3.5, -19.6},   // Growl Bass
    {-14.3, 7.3, 1.4, -6.1, -23.3},   // Pedal Bass
    {-15.3, 5.9, 1.9, -15.0, -27.5},   // Funk Bass
    {-14.1, 5.7, 4.2, -6.0, -25.7},   // Night Drive
    {-15.6, 4.3, 2.7, -17.2, -33.4},   // Acid Ladder
    {-14.1, -4.4, 4.8, 0.2, -8.1},   // Big Lead
    {-13.0, -37.0, 5.2, 1.6, -7.0},   // Sync Scream
    {-14.1, -41.5, 4.7, 0.6, -10.0},   // Prog Solo
    {-14.0, -5.5, 4.0, 1.6, -9.9},   // Fifth Lead
    {-16.6, -51.4, 3.6, -3.8, -60.0},   // Whistle
    {-14.8, -5.7, 3.6, -1.2, -11.1},   // Thick Mono
    {-16.1, -46.6, 3.5, -2.2, -16.1},   // Poly Brass
    {-20.0, -36.3, -0.1, -7.1, -26.6},   // Brass Stab
    {-22.0, -39.7, -2.2, -10.8, -22.6},   // Poly Keys
    {-16.0, -9.9, 3.6, -4.1, -15.5},   // Square Organ
    {-27.1, -40.0, -10.7, -10.8, -25.1},   // Funk Clav
    {-15.3, -16.2, 4.0, -2.5, -24.7},   // Warm Pad
    {-16.8, -51.9, 2.0, -3.4, -23.4},   // Dark Strings
    {-16.3, -27.7, 0.7, -0.1, -22.9},   // Slow Sweep
    {-25.8, -42.3, -7.0, -13.3, -27.3},   // Seq Pluck
    {-29.2, -69.2, -11.7, -15.1, -29.1},   // Laser Zap
    {-12.2, -8.1, -3.2, 2.3, -0.3},   // Wind Riser
};

// ---------------------------------------------------------------- demo phrases (120 bpm)
std::vector<MidiEvent> demoPhrase(int p, double& seconds) {
    Seq s; s.fs = FS;
    seconds = 8.5;
    const char* name = patch(p).name;
    auto is = [&](const char* n) { return std::strcmp(name, n) == 0; };
    if (is("Fat Bass")) {   // E-minor riff in 16ths, open-E pedal with climbing accents
        const int r[32] = {28, 28, 40, 28, 28, 31, 28, 33, 28, 28, 40, 28, 34, 33, 31, 28,
                           28, 28, 40, 28, 28, 31, 28, 33, 36, 36, 35, 35, 34, 33, 31, 31};
        for (int k = 0; k < 64; ++k) s.note(k * 0.25, 0.2, r[k % 32], k % 4 == 0 ? 115 : 95);
    } else if (is("Sub Thump")) {   // djent-style syncopated sub hits
        const double hits[] = {0, 0.75, 1.5, 2.0, 2.75, 3.5, 4, 4.75, 5.5, 6, 6.5, 7, 7.25, 7.5};
        int k = 0;
        for (int bar = 0; bar < 2; ++bar)
            for (double h : hits) s.note(bar * 8 + h, 0.4, (k++ % 7) == 5 ? 26 : 28, 110);
    } else if (is("Growl Bass")) {  // gallop riff, mod wheel opens the gated growl in bar 3
        for (int k = 0; k < 16; ++k) {
            const int n = (k / 4) % 4 == 3 ? 31 : 28;
            s.note(k, 0.45, n, 110); s.note(k + 0.5, 0.2, n, 90); s.note(k + 0.75, 0.2, n, 90);
        }
        s.ramp(8, 9, 1, 0, 127); s.ramp(14, 15, 1, 127, 0);
    } else if (is("Pedal Bass")) {  // slow pedal tones with wheel vibrato on the last
        const int ns[5] = {28, 24, 26, 31, 28};
        for (int k = 0; k < 4; ++k) s.note(k * 3.0, 2.9, ns[k], 100);
        s.note(12, 4, ns[4], 100);
        s.ramp(13, 14, 1, 0, 90);
    } else if (is("Funk Bass")) {   // syncopated octave funk line
        const double t[] = {0, 0.75, 1.0, 1.5, 2.25, 2.5, 3.0, 3.5};
        const int n[] = {28, 40, 28, 38, 28, 40, 31, 33};
        for (int bar = 0; bar < 4; ++bar)
            for (int k = 0; k < 8; ++k) s.note(bar * 4 + t[k], 0.22, n[k] + (bar == 2 ? 5 : 0), k % 2 ? 90 : 115);
    } else if (is("Night Drive")) { // 8th-note octave pulse through Em - C - D - Em
        const int roots[4] = {28, 24, 26, 28};
        for (int k = 0; k < 32; ++k) s.note(k * 0.5, 0.4, roots[k / 8] + (k % 2 ? 12 : 0), 100);
    } else if (is("Acid Ladder")) { // 16th acid line with slides (overlaps) and accents
        const int n[16] = {33, 33, 45, 33, 36, 33, 38, 40, 33, 45, 33, 31, 33, 36, 43, 40};
        const bool slide[16] = {0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0};
        const bool acc[16] = {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0};
        for (int k = 0; k < 64; ++k) {
            const int i = k % 16;
            s.note(k * 0.25, slide[i] ? 0.3 : 0.15, n[i], acc[i] ? 127 : 85);
        }
    } else if (std::strcmp(patch(p).cat, "LEAD") == 0) {   // legato solo line + held note with wheel
        const int n[] = {64, 67, 69, 71, 74, 71, 69, 67, 69, 64};
        const double d[] = {1, 0.5, 0.5, 1, 1, 0.5, 0.5, 1, 1, 6};
        double t = 0;
        for (int k = 0; k < 10; ++k) { s.note(t, d[k] + 0.05, n[k], 105); t += d[k]; }
        s.ramp(t - 4.5, t - 3.0, 1, 0, 110);
        s.cc(t + 1.0, 1, 0);
        seconds = (t + 1.5) * 0.5 + 1.5;
    } else if (is("Poly Brass")) {   // Em - C - D - Em swells
        s.chord(0, 3.8, {52, 55, 59, 64}); s.chord(4, 3.8, {48, 52, 55, 60});
        s.chord(8, 3.8, {50, 54, 57, 62}); s.chord(12, 3.8, {52, 55, 59, 64}, 115);
    } else if (is("Brass Stab")) {   // stabs
        const double t[] = {0, 1.5, 3, 4, 5.5, 7, 8, 9.5, 11, 12, 13.5, 14.5};
        for (int k = 0; k < 12; ++k) {
            const int r = (k / 3) % 2 ? 48 : 52;
            s.chord(t[k], 0.35, {r, r + 3 + (r == 48 ? 1 : 0), r + 7, r + 12}, k % 3 == 0 ? 120 : 100);
        }
    } else if (is("Poly Keys") || is("Square Organ")) {
        const int ch[4][4] = {{52, 55, 59, 62}, {48, 52, 55, 59}, {45, 48, 52, 55}, {47, 50, 54, 57}};
        for (int bar = 0; bar < 4; ++bar)
            for (int b = 0; b < 4; ++b)
                if (is("Square Organ") ? b == 0 : true) {
                    const double len = is("Square Organ") ? 3.8 : 0.9;
                    if (is("Square Organ") && b) continue;
                    for (int k = 0; k < 4; ++k) s.note(bar * 4 + b, len, ch[bar][k], b == 0 ? 105 : 85);
                }
    } else if (is("Funk Clav")) {    // 16th funk comping, wheel brings in the auto-wah
        const bool hit[16] = {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0};
        for (int k = 0; k < 64; ++k)
            if (hit[k % 16]) s.chord(k * 0.25, 0.12, {52, 55, 59, 62}, k % 4 == 0 ? 115 : 90);
        s.ramp(8, 9, 1, 0, 127);
    } else if (is("Warm Pad") || is("Dark Strings")) {
        s.chord(0, 7.8, {40, 52, 55, 59}); s.chord(8, 7.8, {36, 48, 55, 60});
        seconds = 10.0;
    } else if (is("Slow Sweep")) {
        s.chord(0, 15.0, {40, 52, 59, 64});
        seconds = 10.0;
    } else if (is("Seq Pluck")) {    // 16th arpeggio
        const int arp[8] = {64, 67, 71, 76, 71, 67, 64, 59};
        for (int k = 0; k < 56; ++k) s.note(k * 0.25, 0.18, arp[k % 8] - (k >= 32 ? 4 : 0), k % 4 == 0 ? 110 : 90);
    } else if (is("Laser Zap")) {
        const int n[] = {72, 79, 67, 84, 72, 76};
        for (int k = 0; k < 6; ++k) s.note(k * 2.0, 0.3, n[k], 110);
        s.ramp(6, 7, 1, 0, 127);
    } else if (is("Wind Riser")) {   // 4-bar riser: one held note, wheel opens the filter
        s.note(0, 14.0, 60, 100);
        s.ramp(2, 14, 1, 0, 127);
        seconds = 8.0;
    } else if (is("Drop Tune")) {   // drop-D chug with open notes, played like a pick
        const char* h = "X.xX.xX.X.xx.X..";
        const int n[16] = {26, 26, 26, 26, 26, 26, 29, 29, 26, 26, 26, 26, 26, 32, 32, 31};
        for (int k = 0; k < 64; ++k)
            if (h[k % 16] != '.') s.note(k * 0.25, h[k % 16] == 'X' ? 0.42 : 0.15, n[k % 16] + (k >= 48 ? 3 : 0), h[k % 16] == 'X' ? 118 : 92);
    } else if (is("Dread Reese")) {   // long slides, half time
        const int n[6] = {28, 27, 24, 31, 28, 23};
        const double t[7] = {0, 3, 4, 7, 8, 12, 15};
        for (int k = 0; k < 6; ++k) s.note(t[k], t[k + 1] - t[k] + 0.1, n[k], 105);
        s.ramp(8, 14, 1, 0, 127);
    } else if (is("Stomp 808")) {
        const double t[] = {0, 1.5, 2.75, 4, 5.5, 6.25, 7, 8, 9.5, 10.75, 12, 13.5};
        const int n[] = {28, 28, 31, 28, 28, 33, 31, 28, 28, 31, 26, 24};
        for (int k = 0; k < 12; ++k) s.note(t[k], 1.1, n[k], k % 4 == 0 ? 120 : 100);
    } else if (is("Sasquatch")) {   // slow heavy riff
        const double t[] = {0, 1, 1.5, 2, 3, 4, 5, 5.5, 6, 7, 8, 9, 9.5, 10, 11, 12};
        const int n[] = {28, 28, 28, 31, 29, 28, 28, 28, 34, 33, 28, 28, 28, 31, 29, 28};
        for (int k = 0; k < 16; ++k) s.note(t[k], k == 15 ? 2.8 : 0.45 + 0.4 * (k % 5 == 3), n[k], 110);
    } else if (is("Moss Acid")) {   // held keys, WALK plays
        s.note(0, 7.9, 33, 100); s.note(8, 3.9, 36, 100); s.note(12, 3.0, 31, 110);
        s.ramp(8, 14, 1, 0, 110);
    } else if (is("Power Riff")) {   // fifths and octaves
        const double t[] = {0, 0.75, 1.5, 2, 2.5, 3.5, 4, 4.75, 5.5, 6, 7, 8, 8.75, 9.5, 10, 10.5, 11.5, 12};
        const int n[] = {40, 40, 40, 43, 45, 40, 40, 40, 46, 45, 43, 40, 40, 40, 43, 45, 47, 40};
        for (int k = 0; k < 18; ++k) s.chord(t[k], k == 17 ? 2.8 : 0.4, {n[k], n[k] + 7, n[k] + 12}, k % 3 == 0 ? 118 : 100);
    } else if (is("Taiga")) {
        s.chord(0, 4.0, {45, 57, 60, 64, 71}); s.chord(4, 4.0, {41, 53, 60, 64, 69}); s.chord(8, 6.8, {48, 55, 62, 64, 71});
    } else if (is("Pine Pluck")) {
        const int arp[8] = {57, 64, 69, 72, 76, 72, 69, 64};
        for (int k = 0; k < 56; ++k)
            if (k % 8 != 6) s.note(k * 0.25, 0.2, arp[k % 8] - (k >= 32 ? 4 : 0), k % 4 == 0 ? 115 : 88);
        s.ramp(8, 12, 1, 0, 100);
    } else if (is("Avalanche")) {
        s.note(0, 15.0, 57, 100);
    } else {
        s.chord(0, 6, {60, 64, 67});
    }
    // every demo is 8 s at 120 bpm: no new notes after beat 14.5, everything released by beat 15
    seconds = 8.0;
    std::vector<MidiEvent> out;
    const int lastOn = (int)s.at(14.5), lastOff = (int)s.at(15.0);
    for (MidiEvent e : s.ev) {
        const bool on = e.type() == 0x90 && e.data2 > 0;
        const bool off = e.type() == 0x80 || (e.type() == 0x90 && e.data2 == 0);
        if (on && e.offset >= lastOn) continue;
        if (off && e.offset > lastOff) e.offset = lastOff;
        if (!on && !off && e.offset > lastOff) continue;
        out.push_back(e);
    }
    return out;
}

// DRIVE timbre probe: brightness (energy above the 6th harmonic vs total) of one held note
double driveBright(PluginCore* c, int p, float drive, int mw = 0, double* lu = nullptr, double* crest = nullptr, double* air = nullptr) {
    const Patch& P = patch(p);
    const int note = std::strcmp(P.cat, "BASS") == 0 ? 40 : 60;
    c->loadProgram(p);
    c->setParam(mDrive, drive);
    c->setParam(mSpace, 0.0f);
    Seq s; s.fs = FS;
    s.note(0, 4, note, 100);
    if (mw) s.cc(0, 1, mw);
    const bool perc = P.as < 0.5f;
    const double t0 = perc ? 0.005 : 0.5 + (P.riseBeats > 0 ? 1.0 : 2.0) * attackSec(p), len = perc ? 0.25 : 0.9;
    s.ev[1].offset = (int)((t0 + len + 0.5) * FS);
    Render r = render(c, s.ev, t0 + len + 0.1);
    const size_t a = (size_t)(t0 * FS), b = a + (size_t)(len * FS);
    if (lu) *lu = lufs(r, a, b);
    if (crest) *crest = 20 * std::log10(peak2(r, a, b) + 1e-12) - rmsDb2(r, a, b);
    if (air) *air = bandDb(r, a, b, 5000.0, 16000.0) - bandDb(r, a, b, 20.0, 16000.0);
    return brightDb(r, a, b, 440.0 * std::pow(2.0, (note - 69) / 12.0));
}

struct Host : HostLink {
    int edits = 0;
    bool seen[16] = {};
    void beginEdit(int) override {}
    void performEdit(int p, float) override { ++edits; if (p >= 0 && p < 16) seen[p] = true; }
    void endEdit(int) override {}
};

} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    std::string dir = argc > 0 ? argv[0] : "";
    {
        const size_t s = dir.find_last_of("/\\");
        dir = s == std::string::npos ? std::string(".") : dir.substr(0, s);
    }
    const std::string shot = "Bigfoot_gui.bmp";   // screenshots go to the current dir (like LBass / Octopussy)
    const std::string demoDir = dir + "/../demos/";
    if (argc > 3 && std::strcmp(argv[1], "dump") == 0) {   // dump <patch> <note> [knob value]...: 2 s note -> wav
        std::unique_ptr<PluginCore> pc(createPluginCore());
        pc->prepare(FS, 256);
        pc->loadProgram(std::atoi(argv[2]));
        Seq s; s.fs = FS;
        for (int a = 4; a + 1 < argc; a += 2) {
            if (std::atoi(argv[a]) == 99) s.cc(0, 1, std::atoi(argv[a + 1]));   // 99 = mod wheel
            else pc->setParam(std::atoi(argv[a]), (float)std::atof(argv[a + 1]));
        }
        s.note(0, 3.0, std::atoi(argv[3]), 100);
        Render r = render(pc.get(), s.ev, 2.5);
        tk::writeWav((dir + "/dump.wav").c_str(), r.L, r.R, FS);
        return 0;
    }
    if (argc > 2 && std::strcmp(argv[1], "det") == 0) {   // det <patch> [space]: where do two renders diverge
        std::unique_ptr<PluginCore> pc(createPluginCore());
        pc->prepare(FS, 256);
        const int p = std::atoi(argv[2]);
        double sec = 3;
        auto ev = demoPhrase(p, sec);
        Render r[2];
        for (int k = 0; k < 2; ++k) {
            if (k == 1 && argc > 4) {   // dirty the state with another patch / tempo / rate first
                const int q = std::atoi(argv[4]);
                if (q >= 100) { pc->prepare(96000.0, 256); pc->prepare(FS, 256); }
                pc->loadProgram(q % 100);
                double s2 = 3;
                pc->reset();
                tk::runSynth(pc.get(), demoPhrase(q % 100, s2), (size_t)(2 * FS), 256, nullptr, 90.0, FS);
            }
            pc->loadProgram(p);
            if (argc > 3) pc->setParam(mSpace, (float)std::atof(argv[3]));
            r[k] = render(pc.get(), ev, 3.0);
        }
        size_t i = 0;
        while (i < r[0].L.size() && r[0].L[i] == r[1].L[i]) ++i;
        std::printf("first difference at sample %zu (%.4f s)\n", i, i / FS);
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "drive") == 0) {   // drive: brightness vs DRIVE per patch
        std::unique_ptr<PluginCore> pc(createPluginCore());
        pc->prepare(FS, 256);
        for (int p = 0; p < kNumPatches; ++p) {
            double l0, l1, l2, c0, c1, c2;
            const double b0 = driveBright(pc.get(), p, 0.0f, 0, &l0, &c0), b1 = driveBright(pc.get(), p, factoryKnob(patch(p), mDrive, true), 0, &l1, &c1),
                         b2 = driveBright(pc.get(), p, 1.0f, 0, &l2, &c2);
            std::printf("crest %.1f %.1f %.1f   ", c0, c1, c2);
            std::printf("%-13s bright %6.1f %6.1f %6.1f  (d %+5.1f %+5.1f)  LUFS %6.1f %6.1f %6.1f\n", patch(p).name, b0, b1, b2, b1 - b0,
                        b2 - b1, l0, l1, l2);
        }
        return 0;
    }
    if (argc > 2 && std::strcmp(argv[1], "probe") == 0) {   // probe <patch> <knob>: level vs knob
        std::unique_ptr<PluginCore> pc(createPluginCore());
        pc->prepare(FS, 256);
        const int p = std::atoi(argv[2]), k = argc > 3 ? std::atoi(argv[3]) : 0;
        for (int i = 0; i <= 4; ++i) {
            pc->loadProgram(p);
            pc->setParam(k, i / 4.0f);
            const LevelResult lr = levelTest(pc.get(), p);
            char buf[32];
            pc->formatParam(k, i / 4.0f, buf, sizeof buf);
            std::printf("%s knob %d = %.2f (%s): %.1f LUFS, peak %.1f\n", patch(p).name, k, i / 4.0f, buf, lr.lufs, lr.peak);
        }
        return 0;
    }

    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    Engine* eng = bigfootEngine(c);
    c->prepare(FS, 256);

    // ---- identity / parameters / programs
    if (tk::section("params")) {
        TK_CHECK(pluginDescriptor().isInstrument, "not an instrument");
        TK_CHECK(std::strcmp(pluginDescriptor().vst3Category, "Instrument|Synth") == 0, "vst3 category");
        TK_CHECK(c->numParams() == 15 && kNumParams == 15, "param count changed (persistent IDs!)");
        TK_CHECK(c->info(pPatch).stepCount == 92, "Patch stepCount (stored values depend on it!)");
        TK_CHECK(c->numPrograms() == kNumPatches, "program count");
        for (int p = 0; p < kNumPatches; ++p) {
            c->loadProgram(p);
            TK_CHECK(patchIndexFromParam(c->param(pPatch)) == p, "program %d does not select its patch", p);
            TK_CHECK(c->programCategory(p) != nullptr, "category");
        }
        {   // GLIDE default follows the patch glide time
            c->loadProgram(7);   // Big Lead, 70 ms
            char buf[32];
            c->formatParam(mGlide, c->param(mGlide), buf, sizeof buf);
            const float ms = glideKnobToMs(c->param(mGlide));
            std::printf("Big Lead GLIDE default: %s (%.1f ms)\n", buf, ms);
            TK_CHECK(std::fabs(ms - 70.0f) < 0.03f * 70.0f, "glide default %.1f ms", ms);
        }
        for (int p = 0; p < kNumPatches; ++p) {   // DRIVE: number and unit fit the value box of a small knob
            c->loadProgram(p);
            for (int k = 0; k <= 50; ++k) {
                char buf[32];
                c->formatParam(mDrive, (float)k / 50.0f, buf, sizeof buf);
                TK_CHECK(std::strlen(buf) <= 4, "%s: DRIVE text '%s' is too wide", patch(p).name, buf);
            }
        }
        {   // value text style: "<number> <unit>" (one space) or a word; LCD text <= 8 chars
            auto styleOk = [](const char* t) {
                const char* p = t;
                if (*p == '+' || *p == '-') ++p;
                if (!(std::isdigit((unsigned char)*p))) {      // a word: letters/digits/'/', no spaces
                    for (const char* q = t; *q; ++q) if (*q == ' ') return false;
                    return *t != 0;
                }
                while (std::isdigit((unsigned char)*p) || *p == '.') ++p;
                if (*p == 0) return false;                     // number without unit
                if (*p != ' ') return false;
                ++p;
                if (!*p || *p == ' ') return false;
                for (; *p; ++p) if (*p == ' ' || std::isdigit((unsigned char)*p)) return false;
                return true;
            };
            int worst = 0;
            for (int p = 0; p < kNumPatches; ++p) {
                c->loadProgram(p);
                for (int i = 0; i < kNumParams; ++i) {
                    if (i == pPatch) continue;   // patch names
                    const float keep = c->param(i);
                    for (int k = 0; k <= 100; ++k) {
                        char host[64], lcd[64];
                        c->hostText(i, k / 100.0f, host, sizeof host);
                        c->setParam(i, k / 100.0f);
                        c->displayText(i, lcd, sizeof lcd);
                        worst = std::max(worst, (int)std::strlen(lcd));
                        TK_CHECK(styleOk(host), "host value text style: patch %d knob %d '%s'", p, i, host);
                        TK_CHECK(styleOk(lcd), "LCD value text style: patch %d knob %d '%s'", p, i, lcd);
                        TK_CHECK(std::strlen(lcd) <= 8, "value text too long: patch %d knob %d '%s'", p, i, lcd);
                    }
                    c->setParam(i, keep);
                }
            }
            std::printf("longest knob value text: %d chars\n", worst);
        }
    }

    // ---- level per patch (held chord / note, velocity 100)
    if (tk::section("levels", kNumPatches)) {
        std::printf("\n%-14s %8s %8s\n", "patch", "LUFS", "peak");
        double lmin = 1e9, lmax = -1e9;
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            setPatch(c, p);
            const LevelResult lr = levelTest(c, p);
            const double sug = patch(p).gainDb + std::min(-14.0 - lr.lufs, -3.0 - lr.peak);
            std::printf("%-14s %8.1f %8.1f   (suggested gainDb %.1f)\n", patch(p).name, lr.lufs, lr.peak, sug);
            lmin = std::min(lmin, lr.lufs); lmax = std::max(lmax, lr.lufs);
            TK_CHECK(lr.finite, "%s: non-finite output", patch(p).name);
            TK_CHECK(lr.peak > -18.0 && lr.peak < -1.0, "%s: held-chord peak %.1f dBFS outside -18..-1", patch(p).name, lr.peak);
            // sustaining patches are normalised to -14 LUFS; plucks/stabs (high crest factor) are normalised
            // to a -3 dBFS peak instead so they never clip, which leaves them a few LU quieter
            if (patch(p).as >= 0.5f)
                TK_CHECK(std::fabs(lr.lufs + 14.0) <= 1.5, "%s: loudness %.1f LUFS (target -14 +-1.5)", patch(p).name, lr.lufs);
            else
                TK_CHECK(lr.lufs > -24.0 && lr.lufs < -12.5 && lr.peak > -6.0, "%s: percussive level %.1f LUFS / %.1f dBFS", patch(p).name, lr.lufs, lr.peak);
        }
        std::printf("loudness spread: %.1f .. %.1f LUFS\n", lmin, lmax);
    }

    // ---- level behaviour: DRIVE sweep <= 6 dB, mod wheel <= +4 dB, other macros <= 10 dB,
    //          velocity 127 never clips
    if (tk::section("levels.knobs", kNumPatches)) {
        double wDrive = 0, wMw = -100, wMacro = 0;
        int pDrive = 0, pMw = 0, pMacro = 0, kMacro = 0;
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            setPatch(c, p);
            const double ref = levelTest(c, p).lufs;
            double lo = ref, hi = ref;
            for (float v : {0.0f, 0.25f, 0.75f, 1.0f}) {
                setPatch(c, p);
                c->setParam(mDrive, v);
                const double l = levelTest(c, p).lufs;
                lo = std::min(lo, l); hi = std::max(hi, l);
            }
            if (hi - lo > wDrive) { wDrive = hi - lo; pDrive = p; }
            TK_CHECK(hi - lo <= 6.0, "%s: DRIVE sweep changes loudness by %.1f dB", patch(p).name, hi - lo);
            setPatch(c, p);
            const LevelResult mw = levelTest(c, p, 100, 127);
            if (mw.lufs - ref > wMw) { wMw = mw.lufs - ref; pMw = p; }
            TK_CHECK(mw.lufs - ref <= 4.0, "%s: mod wheel adds %.1f dB", patch(p).name, mw.lufs - ref);
            for (int k : {mCutoff, mReso, mEnvAmt, mAttack, mDecay, mDetune, mSpace})
                for (float v : {0.0f, 1.0f}) {
                    if (k == mAttack && v == 1.0f && patch(p).riseBeats > 0) continue;   // a 64 s rise: still quiet by design
                    setPatch(c, p);
                    if (k == mAttack) c->setParam(pWalk, 0.0f);   // sixteenths end before a one-second attack gets loud
                    c->setParam(k, v);
                    const LevelResult l = levelTest(c, p);
                    const double d = std::fabs(l.lufs - ref);
                    // closing a 24 dB lowpass 3 octaves is allowed to get quiet; everything else stays within 10 dB
                    if (!(k == mCutoff && v == 0.0f)) {
                        if (d > wMacro) { wMacro = d; pMacro = p; kMacro = k; }
                        TK_CHECK(d <= 10.0, "%s: %s at %.0f changes loudness by %.1f dB", patch(p).name, c->info(k).name, v, d);
                    }
                    TK_CHECK(l.peak < 0.0, "%s: %s at %.0f clips (%.1f dBFS)", patch(p).name, c->info(k).name, v, l.peak);
                }
            setPatch(c, p);
            const LevelResult hard = levelTest(c, p, 127);
            TK_CHECK(hard.peak < 0.0 && hard.finite, "%s: velocity 127 peak %.1f dBFS", patch(p).name, hard.peak);
        }
        std::printf("DRIVE sweep: worst %.1f dB (%s); mod wheel: worst %+.1f dB (%s); macros: worst %.1f dB (%s %s)\n", wDrive,
                    patch(pDrive).name, wMw, patch(pMw).name, wMacro, patch(pMacro).name, c->info(kMacro).name);
    }

    // ---- headroom: a 4-note chord at velocity 127 on every poly patch stays below the output
    //          safety clipper's knee (-1 dBFS), i.e. the clipper never shapes ordinary playing
    if (tk::section("headroom", kNumPatches)) {
        double worst = -100;
        int wp = 0;
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            if (!isPoly(p)) continue;
            setPatch(c, p);
            c->setParam(mVolume, 0.25f);   // -12.04 dB before the clipper: measures the unclipped peak
            Seq s; s.fs = FS;
            const bool perc = patch(p).as < 0.5f;
            for (int k = 0; k < (perc ? 4 : 1); ++k) s.chord(k * 2.0, perc ? 0.8 : 7.0, {55, 60, 64, 67}, 127);
            Render r = render(c, s.ev, 4.5 + (patch(p).riseBeats > 0 ? 1.0 : 2.0) * attackSec(p));
            const double pk = 20 * std::log10(peak2(r) + 1e-12) + 12.04;
            std::printf("  %-13s 4 notes vel 127: %.1f dBFS\n", patch(p).name, pk);
            if (pk > worst) { worst = pk; wp = p; }
            TK_CHECK(pk < -1.0, "%s: 4-note chord at velocity 127 peaks at %.2f dBFS (clipper knee -1)", patch(p).name, pk);
        }
        std::printf("headroom: loudest 4-note chord at velocity 127: %s %.1f dBFS\n", patch(wp).name, worst);
    }

    // ---- every knob audibly changes every patch (0 vs 1)
    if (tk::section("knobs", kNumPatches)) {
        int weak = 0;
        double minD = 1e9;
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            const auto ph = knobPhrase(p);
            char line[256];
            int n = std::snprintf(line, sizeof line, "%-13s", patch(p).name);
            for (int k = 0; k < kNumParams; ++k) {
                if (k >= 10 && k != pSub && k != pEdge) continue;
                setPatch(c, p);
                c->setParam(k, 0.0f);
                const auto f0 = fingerprint(render(c, ph, 4.5));
                setPatch(c, p);
                c->setParam(k, 1.0f);
                const auto f1 = fingerprint(render(c, ph, 4.5));
                // level-free (a pure gain change does not count), except VOLUME which is only a gain
                const double d = fpDistance(f0, f1, k != mVolume);
                minD = std::min(minD, d);
                n += std::snprintf(line + n, sizeof line - n, " %5.1f", d);
                if (d < 1.0) ++weak;
                TK_CHECK(d >= 1.0, "%s: knob %s barely changes the sound (%.2f dB)", patch(p).name, c->info(k).name, d);
            }
            std::printf("knobs %s\n", line);
        }
        std::printf("knob audibility: min distance %.2f dB, %d weak\n", minD, weak);
    }

    // ---- DRIVE adds grit on every patch: from the patch default to 100 % the sound gets
    //          brighter (energy above the 6th harmonic) or denser (crest factor), at about the same level
    if (tk::section("drive", kNumPatches)) {
        double worstB = 1e9;
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            double l1, l2, c1, c2, a1, a2;
            const double b1 = driveBright(c, p, factoryKnob(patch(p), mDrive, true), 0, &l1, &c1, &a1);
            const double b2 = driveBright(c, p, 1.0f, 0, &l2, &c2, &a2);
            const double score = std::max(std::max(b2 - b1, a2 - a1), c1 - c2);
            worstB = std::min(worstB, score);
            std::printf("drive %-13s brightness %+5.1f dB, >5 kHz %+5.1f dB, crest %+5.1f dB, level %+4.1f dB\n", patch(p).name, b2 - b1,
                        a2 - a1, c2 - c1, l2 - l1);
            TK_CHECK(b2 - b1 >= 1.5 || a2 - a1 >= 1.5 || c1 - c2 >= 1.2,
                     "%s: DRIVE up adds no grit (brightness %+.1f, >5 kHz %+.1f, crest %+.1f dB)", patch(p).name, b2 - b1, a2 - a1, c2 - c1);
            TK_CHECK(b2 - b1 > -1.5, "%s: DRIVE up makes the sound darker (%.1f dB)", patch(p).name, b2 - b1);
            TK_CHECK(std::fabs(l2 - l1) < 3.0, "%s: DRIVE up changes the level by %.1f dB", patch(p).name, l2 - l1);
        }
        std::printf("DRIVE grit: worst score %.1f dB\n", worstB);
    }

    // ---- Sub Thump: the mod wheel growl adds upper harmonics on E1 / E2
    if (tk::section("growl")) {
        for (int note : {28, 40}) {
            auto band = [&](int mw) {
                setPatch(c, 1);
                c->setParam(mSpace, 0.0f);
                Seq s; s.fs = FS;
                s.note(0, 4, note, 100);
                if (mw) s.cc(0, 1, mw);
                Render r = render(c, s.ev, 1.6);
                return bandDb(r, (size_t)(0.5 * FS), (size_t)(1.5 * FS), 300.0, 3000.0);
            };
            const double d = band(127) - band(0);
            std::printf("Sub Thump wheel growl, note %d: 300 Hz-3 kHz %+.1f dB\n", note, d);
            TK_CHECK(d >= 6.0, "Sub Thump wheel adds only %.1f dB at 300 Hz-3 kHz (note %d)", d, note);
        }
    }

    // ---- pitch accuracy (DETUNE 0: drift / tolerance / detune off, oscillators coherent)
    if (tk::section("pitch")) {
        for (double fs : {44100.0, 48000.0, 96000.0}) {
            FS = fs;
            c->prepare(fs, 256);
            struct PT { const char* name; int note; int expect; };
            const PT cases[] = {{"Whistle", 48, 48}, {"Whistle", 60, 60}, {"Whistle", 72, 72}, {"Whistle", 84, 84},
                                {"Sub Thump", 28, 28}, {"Sub Thump", 40, 40}, {"Fat Bass", 28, 28}, {"Fat Bass", 40, 28},
                                {"Prog Solo", 60, 60}, {"Prog Solo", 72, 72}, {"Poly Brass", 57, 57}, {"Seq Pluck", 64, 64}};
            double worst = 0;
            for (const PT& t : cases) {
                int p = 0;
                while (p < kNumPatches && std::strcmp(patch(p).name, t.name) != 0) ++p;
                setPatch(c, p);
                c->setParam(mDetune, 0.0f); c->setParam(mEnvAmt, 0.0f);   // a sweeping filter shifts the apparent pitch
                Seq s; s.fs = fs;
                s.note(0, 4, t.note, 100);
                Render r = render(c, s.ev, 1.2);
                const bool perc = patch(p).as < 0.5f;
                const double f = tk::pitchAutocorr(r.L, (size_t)((perc ? 0.06 : 0.6) * fs), (size_t)((perc ? 0.15 : 0.5) * fs), fs, 25.0, 4000.0);
                const double cents = 1200.0 * std::log2(f / (440.0 * std::pow(2.0, (t.expect - 69) / 12.0)));
                worst = std::max(worst, std::fabs(cents));
                TK_CHECK(std::fabs(cents) < 3.0, "pitch %s note %d at %.0f Hz: %.2f cents off", t.name, t.note, fs, cents);
            }
            // pitch bend +2 st (full up) on Whistle
            setPatch(c, 11);
            c->setParam(mDetune, 0.0f);
            Seq s; s.fs = fs;
            s.note(0, 4, 60, 100);
            s.ev.push_back(tk::pitchBend((int)(0.1 * fs), 1.0f));
            Render r = render(c, s.ev, 1.2);
            const double f = tk::pitchAutocorr(r.L, (size_t)(0.6 * fs), (size_t)(0.5 * fs), fs, 25.0, 4000.0);
            const double cents = 1200.0 * std::log2(f / (440.0 * std::pow(2.0, (62 - 69) / 12.0)));
            TK_CHECK(std::fabs(cents) < 3.0, "bend +2 st: %.2f cents off at %.0f Hz", cents, fs);
            std::printf("pitch @%.0f Hz: worst %.2f cents, bend +2 st %.2f cents\n", fs, worst, cents);
        }
        FS = 48000.0;
        c->prepare(FS, 256);
    }

    // ---- aliasing: strongest non-harmonic component below 20 kHz relative to the fundamental
    if (tk::section("aliasing")) {
        auto aliasDbc = [&](const Render& r, double f0) {
            const size_t N = 32768, a = r.L.size() - N - 1000;
            dsp::FFT fft;
            fft.init((int)N);
            std::vector<dsp::Cf> buf(N);
            for (size_t i = 0; i < N; ++i) {
                const double w = 0.35875 - 0.48829 * std::cos(2 * 3.14159265358979 * i / (N - 1)) + 0.14128 * std::cos(4 * 3.14159265358979 * i / (N - 1)) -
                                 0.01168 * std::cos(6 * 3.14159265358979 * i / (N - 1));   // Blackman-Harris
                buf[i] = dsp::Cf{(float)(0.5 * (r.L[a + i] + r.R[a + i]) * w), 0.0f};
            }
            fft.forward(buf.data());
            std::vector<double> mag(N / 2);
            for (size_t k = 0; k < N / 2; ++k) mag[k] = std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i);
            const double bin = FS / N;
            double fund = 0;
            for (int k = (int)(f0 * 0.97 / bin); k <= (int)(f0 * 1.03 / bin); ++k) fund = std::max(fund, mag[k]);
            double worst = 0;
            for (size_t k = (size_t)(30 / bin); k < (size_t)(20000 / bin); ++k) {
                const double f = k * bin;
                const double h = std::round(f / f0);
                if (h >= 1 && std::fabs(f - h * f0) < std::max(6 * bin, 0.004 * h * f0)) continue;   // harmonic (+ window skirt)
                worst = std::max(worst, mag[k]);
            }
            return 20 * std::log10((worst + 1e-12) / (fund + 1e-12));
        };
        // every oscillator patch at its default sound (DETUNE 0 so detuning is not counted): no
        // grit, chaos or aliasing between the harmonics
        for (int p = 0; p < kNumPatches; ++p) {
            if (patch(p).o[0].shape == OFF || patch(p).chorus > 0 || patch(p).noise > 0) continue;   // chorus / noise are meant to be "inharmonic"
            setPatch(c, p);
            c->setParam(mDetune, 0.0f); c->setParam(mSpace, 0.0f);
            c->setParam(pSub, 0.0f); c->setParam(pWalk, 0.0f);   // SUB is an octave below the harmonics, WALK moves
            const int note = std::strcmp(patch(p).cat, "BASS") == 0 ? 40 : (patch(p).sync ? 64 : 69);
            Seq s; s.fs = FS;
            s.note(0, 8, note, 100);
            Render r = render(c, s.ev, 1.8);
            double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            if (patch(p).o[2].shape != OFF && patch(p).o[2].oct < 0 && !(note == 40 && patch(p).o[2].oct < 0 && f0 / 2 < 32)) f0 *= 0.5;
            if (std::strcmp(patch(p).name, "Fifth Lead") == 0) f0 = 440.0 * std::pow(2.0, (note - 12 - 69) / 12.0);
            const double al = aliasDbc(r, f0);
            if (patch(p).as >= 0.5f) {
                std::printf("inharmonic %-13s: %.1f dBc\n", patch(p).name, al);
                TK_CHECK(al <= -45, "%s: inharmonic content %.1f dBc", patch(p).name, al);
            }
        }
        struct AC { int patch, note; float cutoff, drive; int mw; double limit; const char* what; };
        const AC cases[] = {{6, 83, 1.0f, 0.0f, 0, -70, "saw 1 kHz"},   {6, 105, 1.0f, 0.0f, 0, -50, "saw 3.5 kHz"},
                            {11, 83, 1.0f, 0.0f, 0, -70, "triangle 1 kHz"}, {17, 83, 1.0f, 0.0f, 0, -70, "narrow pulse 1 kHz"},
                            {8, 83, 1.0f, 0.0f, 64, -45, "hard sync 1 kHz"}, {8, 83, 1.0f, 0.5f, 64, -45, "sync + patch drive"},
                            {2, 81, 0.75f, 1.0f, 0, -45, "drive +26 dB 880 Hz"}};
        for (const AC& t : cases) {
            setPatch(c, t.patch);
            c->setParam(pResponse, 0.0f);   // the knob values below are meant for the 1.0 curves
            c->setParam(mDetune, 0.0f); c->setParam(mCutoff, t.cutoff); c->setParam(mReso, 0.0f);
            c->setParam(mEnvAmt, 0.0f); c->setParam(mDrive, t.drive); c->setParam(mSpace, 0.0f);
            Seq s; s.fs = FS;
            s.note(0, 8, t.note, 100);
            if (t.mw) s.cc(0, 1, t.mw);
            Render r = render(c, s.ev, 1.8);
            const double f0 = 440.0 * std::pow(2.0, (t.note - 69) / 12.0);
            const double al = aliasDbc(r, f0);
            std::printf("aliasing %-20s: %.1f dBc (limit %.0f)\n", t.what, al, t.limit);
            TK_CHECK(al <= t.limit, "aliasing %s: %.1f dBc", t.what, al);
        }
    }

    // ---- clicks: note on/off, steal, patch change, CC120, DETUNE sweep, legato
    if (tk::section("clicks")) {
        // events rendered with a dark filter (CUTOFF low, ENV AMT 0): any VCA / switching click is
        // broadband and shows up above 6 kHz, while the music itself has almost nothing there
        auto clickRatio = [&](const Render& r, const std::vector<size_t>& at, double& evPk, double& stPk) {
            std::vector<float> m(r.L.size());
            for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * (r.L[i] + r.R[i]);
            const auto hp = highpass(highpass(m, 6000.0), 6000.0);
            const size_t w = (size_t)(0.005 * FS);
            std::vector<char> near(hp.size(), 0);
            for (size_t e : at) for (size_t i = (e > w ? e - w : 0); i < std::min(hp.size(), e + w); ++i) near[i] = 1;
            evPk = 0; stPk = 0;
            for (size_t i = (size_t)(0.05 * FS); i < hp.size(); ++i) {
                const double a = std::fabs(hp[i]);
                if (near[i]) evPk = std::max(evPk, a); else stPk = std::max(stPk, a);
            }
            return 20 * std::log10((evPk + 1e-9) / (std::max(stPk, 1e-4)));
        };
        auto dark = [&](int p) { setPatch(c, p); c->setParam(mCutoff, 0.15f); c->setParam(mEnvAmt, 0.0f); c->setParam(mReso, 0.2f); c->setParam(mSpace, 0.0f); };
        struct Case { const char* what; int patch; };
        // a) repeated notes (mono retrigger + release) on Fat Bass, plus fast poly hits on Seq Pluck
        for (int p : {0, 21, 4}) {
            dark(p);
            Seq s; s.fs = FS;
            std::vector<size_t> at;
            for (int k = 0; k < 16; ++k) { s.note(k * 0.25, 0.15, k % 3 ? 40 : 28, 100); at.push_back(s.at(k * 0.25)); at.push_back(s.at(k * 0.25 + 0.15)); }
            Render r = render(c, s.ev, 4.5);
            double ev, st;
            const double ratio = clickRatio(r, at, ev, st);
            std::printf("clicks %-12s note on/off: event HF %.1f dB vs steady (%.5f / %.5f)\n", patch(p).name, ratio, ev, st);
            TK_CHECK(ratio < 6.0 || ev < 1e-3, "%s: click on note on/off (%.1f dB)", patch(p).name, ratio);
        }
        // b) voice steal: 9 and 10 notes on 8 voices (Poly Brass)
        {
            dark(13);
            Seq s; s.fs = FS;
            for (int k = 0; k < 8; ++k) s.note(k * 0.1, 8, 48 + 3 * k, 100);
            s.note(2.0, 2, 80, 100);
            s.note(2.5, 2, 83, 100);
            Render r = render(c, s.ev, 3.5);
            double ev, st;
            const double ratio = clickRatio(r, {s.at(2.0), s.at(2.5)}, ev, st);
            std::printf("clicks steal: %.1f dB (%.5f / %.5f)\n", ratio, ev, st);
            TK_CHECK(ratio < 6.0 || ev < 1e-3, "click on voice steal (%.1f dB)", ratio);
        }
        // c) patch change with a note held + d) CC120 + e) DETUNE sweep through the coherent threshold
        {
            dark(0);
            c->reset();
            Seq s; s.fs = FS;
            s.note(0, 6, 40, 100);
            s.note(0.5, 6, 47, 100);
            s.cc(5.0, 120, 0);
            std::stable_sort(s.ev.begin(), s.ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
            const int B = 256;
            const size_t N = (size_t)(3.2 * FS);
            Render r; r.L.resize(N); r.R.resize(N);
            std::vector<float> zero(B, 0.f), l(B), rr(B);
            size_t e = 0;
            const size_t tPatch = (size_t)(0.8 * FS), tSweep0 = (size_t)(1.6 * FS), tSweep1 = (size_t)(2.2 * FS);
            const size_t tCC = (size_t)(2.6 * FS);
            bool changed = false;
            for (size_t pos = 0; pos < N; pos += B) {
                std::vector<MidiEvent> chunk;
                while (e < s.ev.size() && (size_t)s.ev[e].offset < pos + B) { MidiEvent m = s.ev[e++]; m.offset -= (int)pos; chunk.push_back(m); }
                if (pos <= tCC && tCC < pos + B) chunk.push_back(tk::cc((int)(tCC - pos), 120, 0));
                if (!changed && pos >= tPatch) { c->setParam(pPatch, patchToParam(2)); changed = true; }   // Growl Bass
                if (pos >= tSweep0 && pos < tSweep1) c->setParam(mDetune, 0.5f * (1.0f - (float)(pos - tSweep0) / (float)(tSweep1 - tSweep0)));
                c->setMidi(chunk.data(), (int)chunk.size());
                const float* ins[2] = {zero.data(), zero.data()};
                float* outs[2] = {l.data(), rr.data()};
                c->process(ins, outs, B);
                c->setMidi(nullptr, 0);
                for (int i = 0; i < B && pos + i < N; ++i) { r.L[pos + i] = l[i]; r.R[pos + i] = rr[i]; }
            }
            TK_CHECK(eng->currentPatch() == 2, "patch automation did not switch the engine (%d)", eng->currentPatch());
            TK_CHECK(std::fabs(c->param(mCutoff) - 0.15f) < 1e-6, "patch automation changed the macros");
            double ev, st;
            const double ratio = clickRatio(r, {tPatch, tCC}, ev, st);
            std::printf("clicks patch change / CC120: %.1f dB (%.5f / %.5f)\n", ratio, ev, st);
            TK_CHECK(ratio < 6.0 || ev < 1e-3, "click on patch change / CC120 (%.1f dB)", ratio);
            const double after = rmsDb2(r, tCC + (size_t)(0.02 * FS), N);
            TK_CHECK(after < -90, "CC120 did not silence (%.1f dB)", after);
            std::vector<size_t> none;
            const double sweep = clickRatio(r, {tSweep0, (tSweep0 + tSweep1) / 2, tSweep1}, ev, st);
            std::printf("clicks DETUNE sweep: %.1f dB\n", sweep);
            TK_CHECK(sweep < 6.0 || ev < 1e-3, "click during DETUNE sweep");
        }
        // f) legato on Sync Scream (unison) and Big Lead
        for (int p : {8, 7}) {
            dark(p);
            Seq s; s.fs = FS;
            std::vector<size_t> at;
            for (int k = 0; k < 8; ++k) { s.note(k * 0.5, 0.6, 60 + (k * 5) % 12, 100); at.push_back(s.at(k * 0.5)); }
            Render r = render(c, s.ev, 4.6);
            double ev, st;
            const double ratio = clickRatio(r, at, ev, st);
            std::printf("clicks legato %-12s: %.1f dB\n", patch(p).name, ratio);
            TK_CHECK(ratio < 6.0 || ev < 1e-3, "%s: click on legato (%.1f dB)", patch(p).name, ratio);
        }
        // g) smooth waveform: no sample step bigger than the waveform's own (Sub Thump, Whistle)
        for (int p : {1, 11}) {
            setPatch(c, p);
            c->setParam(mSpace, 0.0f);
            Seq s; s.fs = FS;
            for (int k = 0; k < 12; ++k) s.note(k * 0.3, k % 2 ? 0.35 : 0.2, p == 1 ? 28 + (k % 3) * 5 : 60 + (k % 4) * 3, 60 + 5 * k);
            Render r = render(c, s.ev, 4.5);
            const double ms = std::max(tk::maxStep(r.L), tk::maxStep(r.R));
            const double pk = peak2(r);
            std::printf("max sample step %-10s: %.4f (peak %.3f)\n", patch(p).name, ms, pk);
            TK_CHECK(ms < (p == 1 ? 0.05 : 0.1) * pk, "%s: sample step %.4f vs peak %.3f (click)", patch(p).name, ms, pk);
        }
    }

    // ---- MIDI: sustain pedal, velocity-0 note-off, all notes off, reset, random notes
    if (tk::section("midi")) {
        {
            setPatch(c, 16);   // Square Organ: sustain 1, release 40 ms, dry
            Seq s; s.fs = FS;
            s.note(0, 0.4, 60, 100);
            s.cc(0.2, 64, 127);
            s.cc(2.0, 64, 0);
            s.ev.push_back(tk::noteOn((int)s.at(3.0), 64, 100));
            s.ev.push_back(tk::noteOn((int)s.at(3.5), 64, 0));   // velocity 0 = note off
            Render r = render(c, s.ev, 2.5);
            const double held = rmsDb2(r, s.at(1.0), s.at(1.8)), gone = rmsDb2(r, s.at(2.4), s.at(2.9));
            const double v0 = rmsDb2(r, s.at(4.0), s.at(4.9));
            std::printf("sustain: held %.1f dB, after pedal up %.1f dB, after vel-0 note-off %.1f dB\n", held, gone, v0);
            TK_CHECK(held > -40, "sustain pedal did not hold the note");
            TK_CHECK(gone < -90, "pedal up did not release");
            TK_CHECK(v0 < -90, "velocity 0 did not release");
        }
        for (int p : {0, 8, 13, 18}) {   // 1000 random notes, then all-notes-off -> silence, no voices
            setPatch(c, p);
            c->setParam(mSpace, 0.0f);
            std::mt19937 rng(7 + p);
            Seq s; s.fs = FS;
            std::vector<int> held;
            for (int k = 0; k < 1000; ++k) {
                const int off = (int)(k * 0.004 * FS);
                if (rng() % 3 != 0 || held.empty()) { const int n = 30 + rng() % 60; s.ev.push_back(tk::noteOn(off, n, 1 + rng() % 127)); held.push_back(n); }
                else { const size_t i = rng() % held.size(); s.ev.push_back(tk::noteOff(off, held[i])); held.erase(held.begin() + i); }
                if (k == 500) s.ev.push_back(tk::cc(off, 64, 127));
                if (k == 700) s.ev.push_back(tk::cc(off, 64, 0));
            }
            s.ev.push_back(tk::cc((int)(4.1 * FS), 123, 0));
            const double rel = patch(p).ar / 1000.0 * 2.0 + 0.2;
            Render r = render(c, s.ev, 4.2 + rel + 0.5);
            const double tail = rmsDb2(r, (size_t)((4.2 + rel) * FS), r.L.size());
            TK_CHECK(tail < -90, "%s: all-notes-off left sound (%.1f dB)", patch(p).name, tail);
            TK_CHECK(eng->activeVoiceCount() == 0, "%s: %d voices still active", patch(p).name, eng->activeVoiceCount());
            TK_CHECK(finite2(r), "%s: random notes non-finite", patch(p).name);
        }
        {   // reset() while notes are held -> silence
            setPatch(c, 13);
            Seq s; s.fs = FS;
            s.chord(0, 10, {60, 64, 67});
            tk::runSynth(c, s.ev, (size_t)FS, 256, nullptr, BPM, FS);
            c->reset();
            auto y = tk::runSynth(c, {}, (size_t)(0.2 * FS), 256, nullptr, BPM, FS);
            TK_CHECK(tk::peakAbs(y) < 1e-6, "reset() left sound");
        }
        {   // mono note priority: hold C, press E, release E -> back to C
            setPatch(c, 0);
            c->setParam(mDetune, 0.0f);
            Seq s; s.fs = FS;
            s.note(0, 4, 48, 100);
            s.note(1, 1, 52, 100);
            Render r = render(c, s.ev, 2.0);
            const double f1 = tk::pitchAutocorr(r.L, s.at(1.3), (size_t)(0.3 * FS), FS);
            const double f2 = tk::pitchAutocorr(r.L, s.at(2.4), (size_t)(0.3 * FS), FS);
            std::printf("mono priority: %.2f Hz while E held, %.2f Hz after release\n", f1, f2);
            // Fat Bass has a sub octave, so the period may be one octave down
            const double oc = std::fmod(std::fabs(1200 * std::log2(f2 / 130.81)) + 600.0, 1200.0) - 600.0;
            TK_CHECK(std::fabs(oc) < 5, "did not return to the held note");
        }

        {   // low-note priority (Pedal Bass): hold E1, press A1 -> still E1; release E1 -> A1
            setPatch(c, 3);
            c->setParam(mDetune, 0.0f); c->setParam(mEnvAmt, 0.0f);
            Seq s; s.fs = FS;
            s.note(0, 3, 28, 100);
            s.note(1, 4, 33, 100);
            Render r = render(c, s.ev, 3.0);
            const double f1 = tk::pitchAutocorr(r.L, s.at(1.6), (size_t)(0.4 * FS), FS, 25.0, 400.0);
            const double f2 = tk::pitchAutocorr(r.L, s.at(4.2), (size_t)(0.4 * FS), FS, 25.0, 400.0);
            const double c1 = 1200 * std::log2(f1 / 41.203), c2 = 1200 * std::log2(f2 / 55.0);
            std::printf("low-note priority: %.2f Hz with E1+A1 held (%.1f c from E1), %.2f Hz after E1 up (%.1f c from A1)\n", f1, c1, f2, c2);
            TK_CHECK(std::fabs(c1) < 10, "Pedal Bass: low-note priority lost (%.2f Hz)", f1);
            TK_CHECK(std::fabs(c2) < 10, "Pedal Bass: did not move to the remaining key (%.2f Hz)", f2);
        }
        {   // CC120 (all sound off) also silences the delay / reverb tails within 20 ms
            setPatch(c, 18);   // Warm Pad, default SPACE
            Seq s; s.fs = FS;
            s.cc(0, 64, 127);
            s.note(0, 4, 60, 100);
            s.cc(3.0, 120, 0);
            Render r = render(c, s.ev, 2.5);
            const double before = 20 * std::log10(peak2(r, s.at(2.6), s.at(2.95)) + 1e-12);
            const double after = 20 * std::log10(peak2(r, s.at(3.0) + (size_t)(0.02 * FS), r.L.size()) + 1e-12);
            std::printf("CC120 with SPACE: %.1f dBFS before, %.1f dBFS from 20 ms after\n", before, after);
            if (argc > 1 && std::strcmp(argv[1], "cc120") == 0) {
                for (int ms = 0; ms < 60; ms += 2)
                    std::printf("  %d ms: %.1f\n", ms, 20 * std::log10(peak2(r, s.at(3.0) + (size_t)(ms * 0.001 * FS), s.at(3.0) + (size_t)((ms + 2) * 0.001 * FS)) + 1e-12));
                return 1;
            }
            TK_CHECK(after < -80, "CC120 left effect tails (%.1f dBFS)", after);
        }
        {   // a dense MIDI burst (1500 events) during a patch-change fade never leaves notes hanging
            setPatch(c, 15);   // Poly Keys
            c->setParam(mSpace, 0.0f);
            c->reset();
            std::vector<float> z(512, 0.f), l(512), rr(512);
            const float* ins[2] = {z.data(), z.data()};
            float* outs[2] = {l.data(), rr.data()};
            auto block = [&](const std::vector<MidiEvent>& ev) {
                c->setMidi(ev.data(), (int)ev.size());
                c->process(ins, outs, 512);
                c->setMidi(nullptr, 0);
            };
            block({tk::noteOn(0, 60, 100)});
            for (int k = 0; k < 20; ++k) block({});
            c->setParam(pPatch, patchToParam(7));   // Big Lead
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 40; ++k) ev.push_back(tk::noteOn(10, 40 + k, 100));
            ev.push_back(tk::noteOff(20, 40));
            for (int k = 0; k < 40; ++k) ev.push_back(tk::noteOff(100, 40 + k));
            for (int k = 0; k < 700; ++k) {   // overflow the queue
                ev.push_back(tk::noteOn(120 + k / 4, 30 + k % 60, 90));
                ev.push_back(tk::noteOff(121 + k / 4, 30 + k % 60));
            }
            block(ev);
            block({tk::noteOff(0, 60)});
            double pk = 0;
            for (int k = 0; k < 400; ++k) { block({}); if (k > 280) pk = std::max(pk, (double)std::max(tk::peakAbs(l), tk::peakAbs(rr))); }
            std::printf("MIDI burst during patch change: peak after 3 s %.6f, %d voices\n", pk, eng->activeVoiceCount());
            TK_CHECK(pk < 1e-4 && eng->activeVoiceCount() == 0, "notes stuck after a MIDI burst during a patch change (peak %.4f)", pk);
            c->setParam(mSpace, 0.5f);
        }
        {   // double-click (resetValue) returns each knob to the current patch's own default
            int bad = 0;
            for (int p = 0; p < kNumPatches; ++p) {
                c->loadProgram(p);
                for (int i = 0; i < kNumParams; ++i) {
                    if (i == pPatch || i == pResponse) continue;
                    const float want = c->param(i);
                    c->setParam(i, 0.9f);
                    if (std::fabs(c->resetValue(i) - want) > 1e-6f) ++bad;
                    c->setParam(i, want);
                }
            }
            c->loadProgram(7);
            std::printf("resetValue: %d mismatches; Big Lead GLIDE resets to %.3f\n", bad, c->resetValue(mGlide));
            TK_CHECK(bad == 0, "resetValue does not return the patch default (%d knobs)", bad);
        }
        {   // two instances at different rates / oversampling do not affect each other
            std::unique_ptr<PluginCore> a(createPluginCore());
            a->prepare(FS, 256);
            a->loadProgram(2);   // Growl Bass, 4x
            Seq s; s.fs = FS;
            s.note(0, 2, 40, 100);
            Render r1 = render(a.get(), s.ev, 1.0);
            std::unique_ptr<PluginCore> b(createPluginCore());
            b->prepare(96000.0, 256);   // Fat Bass at 96 kHz (1x)
            tk::runSynth(b.get(), {tk::noteOn(0, 40, 100)}, 9600, 256, nullptr, BPM, 96000.0);
            Render r2 = render(a.get(), s.ev, 1.0);
            TK_CHECK(r1.L == r2.L && r1.R == r2.R, "a second instance changed the first one's sound");
            std::printf("two instances: independent %d\n", (int)(r1.L == r2.L));
        }
    }

    // ---- low end: no sub-audio rumble (noise patches) and a mono-compatible low end (pads)
    if (tk::section("lowend")) {
        auto sideMid = [&](const Render& r, size_t a, size_t b) {   // side vs mid energy below 150 Hz (dB)
            Render m = r, sd = r;
            for (size_t i = 0; i < r.L.size(); ++i) {
                const float mid = 0.5f * (r.L[i] + r.R[i]), side = 0.5f * (r.L[i] - r.R[i]);
                m.L[i] = m.R[i] = mid; sd.L[i] = sd.R[i] = side;
            }
            return bandDb(sd, a, b, 20.0, 100.0) - bandDb(m, a, b, 20.0, 100.0);
        };
        for (int p : {23, 20}) {   // Wind Riser, Slow Sweep (pink noise)
            setPatch(c, p);
            Seq s; s.fs = FS;
            s.note(0, 12, 60, 100);
            Render r = render(c, s.ev, 6.0);
            const double sub = bandDb(r, (size_t)(1.0 * FS), r.L.size(), 1.0, 20.0, 65536) - bandDb(r, (size_t)(1.0 * FS), r.L.size(), 1.0, 20000.0, 65536);
            std::printf("%-12s energy below 20 Hz: %.1f dB of total\n", patch(p).name, sub);
            TK_CHECK(sub < -35.0, "%s: %.1f dB of the energy is below 20 Hz", patch(p).name, sub);
        }
        double worst = -300;
        for (int p = 0; p < kNumPatches; ++p) {
            setPatch(c, p);
            Seq s; s.fs = FS;
            const int n = std::strcmp(patch(p).cat, "BASS") == 0 ? 28 : 36;   // E1 / C2
            s.note(0, 8, n, 100);
            Render r = render(c, s.ev, 3.5);
            const double sm = sideMid(r, (size_t)(1.5 * FS), r.L.size());
            if (sm > worst) worst = sm;
            TK_CHECK(sm < -20.0, "%s: side below 100 Hz at %.1f dB of mid (not mono-safe)", patch(p).name, sm);
        }
        std::printf("low end: worst side/mid below 100 Hz %.1f dB\n", worst);
    }

    // ---- glide (Whistle at 200 ms, legato) and legato-only glide (Acid, detached notes)
    if (tk::section("glide")) {
        setPatch(c, 11);
        c->setParam(mDetune, 0.0f);
        c->setParam(mGlide, glideMsToKnob(200.0f));
        Seq s; s.fs = FS;
        s.note(0, 1.2, 60, 100);
        s.note(1.0, 2.0, 72, 100);
        Render r = render(c, s.ev, 2.0);
        double prev = 0;
        bool mono = true;
        for (double t : {0.04, 0.08, 0.12, 0.16, 0.22}) {
            const double f = tk::pitchAutocorr(r.L, s.at(1.0) + (size_t)(t * FS) - (size_t)(0.02 * FS), (size_t)(0.04 * FS), FS, 100, 2000);
            if (f < prev - 1) mono = false;
            prev = f;
        }
        const double c200 = 1200 * std::log2(prev / 523.25);
        std::printf("glide 200 ms: %.1f cents from target at 200 ms, monotonic %d\n", c200, (int)mono);
        TK_CHECK(std::fabs(c200) < 20, "glide not at target after 200 ms (%.1f c, 40 ms window)", c200);
        TK_CHECK(mono, "glide not monotonic");
        setPatch(c, 6);   // Acid: legato-only glide, detached notes jump
        c->setParam(mDetune, 0.0f); c->setParam(mEnvAmt, 0.0f);
        c->setParam(mReso, 0.0f);
        Seq a; a.fs = FS;
        a.note(0, 0.4, 45, 100);
        a.note(1.0, 1.0, 57, 100);
        Render ra = render(c, a.ev, 1.2);
        const double fa = tk::pitchAutocorr(ra.L, a.at(1.0) + (size_t)(0.02 * FS), (size_t)(0.04 * FS), FS, 50, 1000);
        const double ca = 1200 * std::log2(fa / 220.0);
        std::printf("legato-only glide, detached note: %.1f cents at 20-60 ms\n", ca);
        TK_CHECK(std::fabs(ca) < 10, "detached note glided (%.1f c)", ca);
    }

    // ---- tempo sync: gated growl LFO (1/16) and synced delay (1/8 dotted)
    if (tk::section("tempo")) {
        for (double bpm : {120.0, 90.0}) {
            setPatch(c, 2);   // Growl: wheel -> 1/16 square LFO on the cutoff
            Seq s; s.fs = FS;
            s.ev.push_back(tk::noteOn(0, 40, 100));
            s.ev.push_back(tk::cc(0, 1, 127));
            Render r;
            c->reset();
            r.L = tk::runSynth(c, s.ev, (size_t)(3.0 * FS), 256, &r.R, bpm, FS);
            Render hr;   // the gate moves the cutoff: look at the envelope above 700 Hz
            hr.L = highpass(highpass(r.L, 700.0), 700.0);
            hr.R = highpass(highpass(r.R, 700.0), 700.0);
            // 1 kHz envelope, then the mean spacing of its rising mid-level crossings over ~20 gates
            std::vector<double> env;
            const int dec = (int)(FS / 1000);
            for (size_t i = (size_t)(0.5 * FS); i + dec <= hr.L.size(); i += dec) {
                double s2 = 0;
                for (int k = 0; k < dec; ++k) s2 += std::fabs(hr.L[i + k]) + std::fabs(hr.R[i + k]);
                env.push_back(s2);
            }
            for (double& v : env) v = 20 * std::log10(v + 1e-9);
            {   // 15 ms moving average (the growl itself is grainy)
                std::vector<double> sm(env.size(), 0.0);
                for (size_t i = 15; i < env.size(); ++i) { double a2 = 0; for (int k = 0; k < 15; ++k) a2 += env[i - k]; sm[i] = a2 / 15; }
                env.assign(sm.begin() + 20, sm.end());
            }
            // strongest modulation frequency of the (dB) envelope, 3..20 Hz
            double mean = 0;
            for (double v : env) mean += v;
            mean /= (double)env.size();
            std::vector<float> ef(env.size());
            for (size_t i = 0; i < env.size(); ++i) ef[i] = (float)(env[i] - mean);
            const double fmod = tk::peakFreq(ef, 0, ef.size(), 1000.0, 3.0, 20.0);
            const double per = fmod > 0 ? 1.0 / fmod : 0.0;
            const double want = 60.0 / bpm / 4.0;
            std::printf("tempo %.0f bpm: LFO 1/16 period %.2f ms (want %.2f)\n", bpm, per * 1000, want * 1000);
            TK_CHECK(std::fabs(per - want) < 0.002, "synced LFO period %.4f s, want %.4f", per, want);
            setPatch(c, 21);  // Seq Pluck: 1/8 dotted ping-pong delay
            c->setParam(mDecay, 0.2f);
            Seq d; d.fs = FS;
            d.ev.push_back(tk::noteOn(0, 72, 110));
            d.ev.push_back(tk::noteOff((int)(0.05 * FS), 72));
            c->reset();
            r.L = tk::runSynth(c, d.ev, (size_t)(3.0 * FS), 256, &r.R, bpm, FS);
            const double dl = envelopePeriod(r, 0, r.L.size(), 0.3, 0.6);
            const double wantD = 60.0 / bpm * 0.75;
            std::printf("tempo %.0f bpm: delay echo spacing %.2f ms (want %.2f)\n", bpm, dl * 1000, wantD * 1000);
            TK_CHECK(std::fabs(dl - wantD) < 0.003, "synced delay %.4f s, want %.4f", dl, wantD);
        }
    }

    // ---- sample rates: same loudness at 44.1 / 96 kHz as at 48 kHz
    if (tk::section("rates", kNumPatches)) {
        std::vector<double> ref(kNumPatches);
        for (int p = 0; p < kNumPatches; ++p) if (tk::mine(p)) { setPatch(c, p); ref[p] = levelTest(c, p).rms; }
        for (double fs : {44100.0, 96000.0}) {
            FS = fs;
            c->prepare(fs, 512);
            double worst = 0;
            for (int p = 0; p < kNumPatches; ++p) {
                if (!tk::mine(p)) continue;
                setPatch(c, p);
                const LevelResult lr = levelTest(c, p);
                worst = std::max(worst, std::fabs(lr.rms - ref[p]));
                TK_CHECK(lr.finite, "%s non-finite at %.0f Hz", patch(p).name, fs);
                TK_CHECK(std::fabs(lr.rms - ref[p]) < 1.0, "%s: %.1f dB RMS at %.0f Hz vs %.1f at 48k", patch(p).name, lr.rms, fs, ref[p]);
            }
            std::printf("sample rate %.0f: worst loudness difference vs 48k %.2f dB\n", fs, worst);
        }
        FS = 48000.0;
        c->prepare(FS, 256);
    }

    // ---- block sizes 1 / 64 / 4096 give the same output as 256
    if (tk::section("blocks")) {
        for (int p : {0, 8, 13, 20, 28, 33}) {
            setPatch(c, p);
            double sec = 3;
            auto ev = demoPhrase(p, sec);
            Render a = render(c, ev, 3.0, 256);
            for (int B : {1, 64, 4096}) {
                setPatch(c, p);
                c->prepare(FS, B);
                Render b = render(c, ev, 3.0, B);
                double d = 0, e = 0;
                for (size_t i = 0; i < a.L.size(); ++i) { d += (double)(a.L[i] - b.L[i]) * (a.L[i] - b.L[i]); e += (double)a.L[i] * a.L[i]; }
                const double rel = 10 * std::log10(d / (e + 1e-20) + 1e-30);
                TK_CHECK(rel < -60, "%s: block %d differs from 256 (%.1f dB)", patch(p).name, B, rel);
                if (p == 0) std::printf("block %4d vs 256: difference %.1f dB\n", B, rel);
            }
            c->prepare(FS, 256);
            Render again = render(c, ev, 3.0, 256);
            TK_CHECK(again.L == a.L, "%s: rendering twice is not identical", patch(p).name);
        }
    }

    // ---- state round trip, old states, host notification
    if (tk::section("state")) {
        std::mt19937 rng(11);
        std::uniform_real_distribution<float> u(0, 1);
        c->loadProgram(9);
        for (int i = 0; i < kNumParams; ++i) if (i != pPatch) c->setParam(i, u(rng));
        const auto st = c->saveState();
        std::unique_ptr<PluginCore> c2(createPluginCore());
        TK_CHECK(c2->loadState(st.data(), st.size()), "loadState failed");
        bool same = c2->currentProgram() == c->currentProgram();
        for (int i = 0; i < c->numParams(); ++i) same = same && c2->param(i) == c->param(i);
        TK_CHECK(same, "state round trip mismatch");
        c2->prepare(FS, 256);
        Seq s; s.fs = FS;
        s.note(0, 2, 64, 100);
        Render r1 = render(c, s.ev, 1.0), r2 = render(c2.get(), s.ev, 1.0);
        TK_CHECK(r1.L == r2.L, "restored state renders differently");
        // an older state with only the 10 macros keeps the Patch default
        std::vector<uint8_t> old(16 + 4 * 10);
        uint32_t hdr[4] = {0x4C565354, 1, 10, 0};
        std::memcpy(old.data(), hdr, 16);
        for (int i = 0; i < 10; ++i) { const float v = 0.25f; std::memcpy(old.data() + 16 + 4 * i, &v, 4); }
        std::unique_ptr<PluginCore> c3(createPluginCore());
        c3->setParam(pPatch, 0.0f);
        TK_CHECK(c3->loadState(old.data(), old.size()), "old state rejected");
        TK_CHECK(c3->param(mCutoff) == 0.25f && c3->param(pPatch) == 0.0f, "old state not applied with defaults");
        Host h;
        c->host = &h;
        c->guiProgram(5);
        int seen = 0;
        for (int i = 0; i < kNumParams; ++i) seen += h.seen[i];
        TK_CHECK(seen == kNumParams, "patch select notified only %d params", seen);
        c->host = nullptr;
    }

    // ---- stress: random automation, random MIDI, patch changes, noise-like abuse
    if (tk::section("stress")) {
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> u(0, 1);
        std::vector<float> l(4096), r(4096), z(4096, 0.f);
        bool ok = true;
        float worst = 0;
        c->prepare(FS, 4096);
        c->reset();
        for (int b = 0; b < 1500; ++b) {
            const int n = 1 + (int)(rng() % 700);
            if (b % 7 == 0) { const int i = (int)(rng() % kNumParams); if (i != pPatch) c->setParam(i, u(rng)); }
            if (b % 97 == 0) c->setParam(pPatch, u(rng));
            std::vector<MidiEvent> ev;
            const int ne = rng() % 6;
            for (int k = 0; k < ne; ++k) {
                const int off = (int)(rng() % n);
                switch (rng() % 9) {
                case 0: case 1: case 2: ev.push_back(tk::noteOn(off, 20 + rng() % 90, rng() % 128)); break;
                case 3: case 4: ev.push_back(tk::noteOff(off, 20 + rng() % 90)); break;
                case 5: ev.push_back(tk::cc(off, 1, rng() % 128)); break;
                case 6: ev.push_back(tk::cc(off, 64, rng() % 2 ? 127 : 0)); break;
                case 7: ev.push_back(tk::pitchBend(off, u(rng) * 2 - 1)); break;
                default: ev.push_back(tk::cc(off, rng() % 2 ? 123 : 120, 0)); break;
                }
            }
            std::sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& b2) { return a.offset < b2.offset; });
            Transport t; t.valid = true; t.playing = (b / 200) % 2 == 0; t.bpm = 60 + (b % 300); t.ppq = b * 0.1;
            c->setTransport(t);
            c->setMidi(ev.data(), (int)ev.size());
            const float* ins[2] = {z.data(), z.data()};
            float* outs[2] = {l.data(), r.data()};
            c->process(ins, outs, n);
            c->setMidi(nullptr, 0);
            for (int i = 0; i < n; ++i) {
                ok = ok && std::isfinite(l[i]) && std::isfinite(r[i]);
                worst = std::max(worst, std::max(std::fabs(l[i]), std::fabs(r[i])));
            }
        }
        std::printf("stress: finite %d, peak %.3f\n", (int)ok, worst);
        TK_CHECK(ok && worst <= 1.0f, "stress produced bad output (peak %.3f)", worst);
        c->prepare(FS, 256);
    }

    // ---- sessions saved with version 1.0: 11 parameters, Patch = p / 23. They select the same patch, keep every value,
    //      and sound as they did (figures measured with the 1.0 binary: loudness and four bands, knobs off centre)
    if (tk::section("fix.oldsession", kNumOldPatches)) {
        for (int p = 0; p < kNumOldPatches; ++p) {
            if (!tk::mine(p)) continue;
            const auto st = oldState(p);
            std::unique_ptr<PluginCore> o(createPluginCore());
            o->prepare(FS, 256);
            TK_CHECK(o->loadState(st.data(), st.size()), "state of version 1.0 rejected");
            TK_CHECK(o->currentProgram() == p && patchIndexFromParam(o->param(pPatch)) == p, "old session: patch %d became %d", p, o->currentProgram());
            TK_CHECK(o->param(pPatch) == (float)p / 23.0f, "old session: Patch value moved (%.6f)", o->param(pPatch));
            for (int i = 0; i < 10; ++i) TK_CHECK(o->param(i) == oldKnob(i), "old session: %s %.4f instead of %.4f", o->info(i).name, o->param(i), oldKnob(i));
            for (int i : {pSub, pEdge, pWalk, pResponse}) TK_CHECK(o->param(i) == 0.0f, "old session: %s is not neutral", o->info(i).name);
            double f[5];
            sessionFigures(o.get(), p, f);
            std::printf("session %-13s", patch(p).name);
            for (int k = 0; k < 5; ++k) std::printf(" %6.1f (%+.1f)", f[k], f[k] - kSession10[p][k]);
            std::printf("\n");
            // Slow Sweep: poly glide starts from the chord before, no longer from random notes of it
            // Laser Zap: silent held notes no longer make the next zap quieter
            const bool fixed = std::strcmp(patch(p).name, "Slow Sweep") == 0 || std::strcmp(patch(p).name, "Laser Zap") == 0;
            const double tol = fixed ? 2.0 : 0.6, top = *std::max_element(kSession10[p] + 1, kSession10[p] + 5);
            for (int k = 0; k < 5; ++k)
                if (k == 0 || kSession10[p][k] > top - 28.0)   // quieter bands are filter leakage and noise
                    TK_CHECK(std::fabs(f[k] - kSession10[p][k]) < (k == 0 ? tol : 1.5 * tol), "%s: old session, figure %d: %.1f dB, was %.1f", patch(p).name, k, f[k], kSession10[p][k]);
        }
        if (tk::once()) {   // automation written by 1.0 holds any value 0..1: rounded to the nearest of 24 patches, except on the new steps
            for (int k = 0; k <= kPatchSteps; ++k) {
                const float v = (float)k / (float)kPatchSteps;
                const int was = (int)(v * 23.0f + 0.5f), now = patchIndexFromParam(v);
                TK_CHECK(now == was || (k % 4 == 2 && now >= kNumOldPatches), "Patch step %d: %d, was %d", k, now, was);
            }
            for (int p = 0; p < kNumPatches; ++p) TK_CHECK(patchIndexFromParam(patchToParam(p)) == p, "patch %d does not round-trip", p);
        }
    }

    // ---- the factory sound does not depend on RESPONSE: FULL only moves the knobs' travel
    if (tk::section("response", kNumOldPatches)) {
        for (int p = 0; p < kNumOldPatches; ++p) {
            if (!tk::mine(p)) continue;
            const auto ph = knobPhrase(p);
            setPatch(c, p);
            const Render a = render(c, ph, 3.0);
            setPatch(c, p);
            for (int i = 0; i < 10; ++i) c->setParam(i, factoryKnob(patch(p), i, false));
            c->setParam(pResponse, 0.0f);
            const Render b = render(c, ph, 3.0);
            // Acid Ladder: its DETUNE starts at 0 in FULL, where notes start in phase. Same sound, other phase.
            const bool phase = patch(p).locked() && !patch(p).phaseReset;
            const double d = phase ? 20 * std::log10(fpDistance(fingerprint(a), fingerprint(b)) / 100 + 1e-9) : diffDb(a, b);
            TK_CHECK(d < -40.0, "%s: FULL and CLASSIC differ at the factory settings (%.1f dB)", patch(p).name, d);
        }
    }

    // ---- no dead travel: both halves of the knobs that had some change the sound (RESPONSE = FULL)
    if (tk::section("travel", kNumPatches)) {
        double least = 1e9;
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            const auto ph = knobPhrase(p);
            for (int k : {(int)mReso, (int)mDrive, (int)mAttack, (int)mSpace, (int)pSub, (int)pEdge}) {
                std::vector<double> f[3];
                for (int h = 0; h < 3; ++h) { setPatch(c, p); c->setParam(k, 0.5f * h); f[h] = fingerprint(render(c, ph, 4.5)); }
                for (int h = 0; h < 2; ++h) {
                    const double d = fpDistance(f[h], f[h + 1]);
                    least = std::min(least, d);
                    if (d < 0.6) std::printf("  %s %s %d-%d %%: %.2f dB\n", patch(p).name, c->info(k).name, 50 * h, 50 * h + 50, d);
                    TK_CHECK(d >= 0.25, "%s: %s does nothing between %d and %d %% (%.2f dB)", patch(p).name, c->info(k).name, 50 * h, 50 * h + 50, d);
                }
            }
        }
        std::printf("knob travel: smallest change of a half %.2f dB\n", least);
    }

    // ---- 1.0 restarted a note on the phase the old one had left, so tight repeats differed from hit to hit
    if (tk::section("fix.tight")) {
        for (int p : {0, 2, 3, 7, 15, 24, 32}) {
            setPatch(c, p);
            c->setParam(mDetune, 0.0f);
            c->setParam(mSpace, 0.0f);
            const bool bass = std::strcmp(patch(p).cat, "BASS") == 0;
            Seq s; s.fs = FS;
            for (int k = 0; k < 16; ++k) s.note(0.05 + k * 0.25, 0.18, bass ? 28 : 52, 110);   // the release runs into the next hit
            const Render r = render(c, s.ev, 2.2);
            const size_t len = (size_t)(0.04 * FS);
            std::vector<double> mean(len, 0.0);
            for (int k = 1; k < 16; ++k) for (size_t i = 0; i < len; ++i) mean[i] += r.L[s.at(0.05 + k * 0.25) + i] / 15.0;
            double em = 1e-20, worst = 0;
            for (double v : mean) em += v * v;
            for (int k = 1; k < 16; ++k) {
                double d = 0;
                for (size_t i = 0; i < len; ++i) { const double x = r.L[s.at(0.05 + k * 0.25) + i] - mean[i]; d += x * x; }
                worst = std::max(worst, d);
            }
            const double db = 10 * std::log10(worst / em + 1e-20);
            std::printf("tight repeats %-12s: largest deviation from the mean hit %.1f dB\n", patch(p).name, db);
            TK_CHECK(db < -20.0, "%s: repeats at DETUNE 0 differ by %.1f dB", patch(p).name, db);
        }
    }

    // ---- equal hits of the basses of 1.1 have equal levels. Sasquatch differed by up to 6 dB: its unison voices started at
    // random phases. It must not get there by starting them in step, which takes away the mids it is heard by.
    if (tk::section("hits")) {
        struct Case { int p; double limit; };   // Dread Reese and Moss Acid have free-running oscillators, by design
        for (const Case& k : {Case{24, 0.5}, Case{25, 4.5}, Case{26, 0.5}, Case{27, 0.5}, Case{28, 2.5}})
            for (float attack : {0.5f, 0.65f, 0.75f, 0.85f}) {
                if (attack > 0.5f && k.p != 27) continue;
                double worst = 0;
                for (int note : {26, 33, 40})
                    for (double step : {0.25, 0.5, 0.8}) {   // beats: 125 to 400 ms
                        setPatch(c, k.p);
                        c->setParam(pWalk, 0.0f);
                        c->setParam(mAttack, attack);
                        Seq s; s.fs = FS;
                        for (int i = 0; i < 16; ++i) s.note(0.05 + i * step, step * 0.8, note, 100);
                        const Render r = render(c, s.ev, 0.3 + 8 * step);
                        double lo = 1e9, hi = -1e9;
                        // the first one comes out of silence; 400 ms of attack take a few hits to build up
                        for (int i = attack > 0.8f ? 5 : 1; i < 16; ++i) {
                            const double l = lufs(r, s.at(0.05 + i * step), s.at(0.05 + (i + 0.8) * step));
                            lo = std::min(lo, l); hi = std::max(hi, l);
                        }
                        worst = std::max(worst, hi - lo);
                    }
                std::printf("equal hits %-12s ATTACK %2.0f %%: %.2f dB apart at most\n", patch(k.p).name, attack * 100, worst);
                TK_CHECK(worst < k.limit, "%s: equal hits differ by %.1f dB", patch(k.p).name, worst);
            }
        setPatch(c, 27);
        Seq s; s.fs = FS;
        const int riff[8] = {28, 28, 40, 31, 28, 35, 33, 31};
        for (int i = 0; i < 16; ++i) s.note(0.05 + i * 0.5, 0.4, riff[i % 8], 100);
        const Render r = render(c, s.ev, 4.2);
        const double mids = bandDb(r, 0, r.L.size(), 700, 3000) - bandDb(r, 0, r.L.size(), 30, 16000);
        std::printf("Sasquatch: 700 Hz - 3 kHz %.1f dB below the whole\n", -mids);
        TK_CHECK(mids > -17.0, "Sasquatch lost its mids: %.1f dB", mids);
        // The start phases decide how the lows add up. SUB must give more of them over its whole travel (one set lost 2 dB
        // between 60 and 100 %), and low and high riffs keep the average level of random phases.
        const struct { int root; double level; } riffs[3] = {{24, -16.0}, {28, -15.3}, {40, -13.3}};
        for (const auto& q : riffs) {
            double low[5], level = 0;
            for (int k = 0; k < 5; ++k) {
                setPatch(c, 27);
                c->setParam(pWalk, 0.0f);
                c->setParam(pSub, 0.6f + 0.1f * (float)k);
                Seq t; t.fs = FS;
                for (int i = 0; i < 16; ++i) t.note(0.05 + i * 0.5, 0.4, q.root + riff[i % 8] - 28, 100);
                const Render x = render(c, t.ev, 4.2);
                low[k] = bandDb(x, 0, x.L.size(), 20, 110);
                if (k == 0) level = lufs(x, 0, x.L.size());
            }
            std::printf("Sasquatch riff from %d: %.1f LUFS, lows at SUB 60-100 %%: %.1f %.1f %.1f %.1f %.1f dB\n", q.root, level, low[0], low[1], low[2], low[3], low[4]);
            TK_CHECK(std::fabs(level - q.level) < 0.8, "Sasquatch riff from %d: %.1f LUFS, random phases have %.1f", q.root, level, q.level);
            for (int k = 1; k < 5; ++k)
                TK_CHECK(low[k] > low[k - 1] - 0.1, "Sasquatch riff from %d: SUB %d %% has %.1f dB less lows than %d %%", q.root, 60 + 10 * k, low[k - 1] - low[k], 50 + 10 * k);
        }
        // slow ATTACK, played faster than it rises: every note swells on from the level of the last one. When the old voices
        // faded slowly instead, they cancelled the new ones on some notes, and 24 hits per second ran out of voices (clicks).
        double lo = 1e9, hi = -1e9;
        for (int note = 24; note <= 48; note += 4) {
            setPatch(c, 27);
            c->setParam(pWalk, 0.0f);
            c->setParam(mAttack, 0.79f);
            Seq t; t.fs = FS;
            for (int i = 0; i < 24; ++i) t.note(0.05 + i * 0.2, 0.18, note, 100);
            const Render x = render(c, t.ev, 2.6);
            const double l = bandDb(x, t.at(0.05 + 8 * 0.2), t.at(0.05 + 24 * 0.2), 20, 16000);
            lo = std::min(lo, l); hi = std::max(hi, l);
        }
        std::printf("Sasquatch, ATTACK 79 %%, fast repeats: %.1f dB between the notes, weakest %.1f dB\n", hi - lo, lo);
        TK_CHECK(hi - lo < 3.0, "Sasquatch with a slow ATTACK: fast notes differ by %.1f dB", hi - lo);
        setPatch(c, 27);
        c->setParam(pWalk, 0.0f);
        c->setParam(mAttack, 0.79f);
        Seq f; f.fs = FS;
        for (int i = 0; i < 72; ++i) f.note(0.05 + i * BPM / 60.0 / 24.0, 0.8 * BPM / 60.0 / 24.0, 28, 100);
        const Render x = render(c, f.ev, 3.0);
        const auto y = highpass(highpass(x.L, 6000.0), 6000.0);
        double pk = 0, pw = 0;
        for (size_t i = (size_t)FS; i < y.size(); ++i) { pk = std::max(pk, (double)std::fabs(y[i])); pw += (double)y[i] * y[i]; }
        const double crest = 20 * std::log10(pk / std::sqrt(pw / (double)(y.size() - (size_t)FS)) + 1e-20);
        std::printf("Sasquatch, ATTACK 79 %%, 24 hits per second: crest factor above 6 kHz %.1f dB\n", crest);
        TK_CHECK(crest < 27.0, "Sasquatch clicks at 24 hits per second: crest factor above 6 kHz %.1f dB", crest);
    }

    // ---- 1.0 scaled the ringing tail by the gain of the new patch
    if (tk::section("fix.tail")) {
        for (int to : {22, 0, 26}) {
            Render r[2];
            for (int k = 0; k < 2; ++k) {
                setPatch(c, 20);   // Slow Sweep
                c->setParam(mDecay, 0.25f);
                c->reset();
                Seq s; s.fs = FS;
                s.chord(0, 3.0, {57, 60, 64});
                r[k].L = tk::runSynth(c, s.ev, (size_t)(3.5 * FS), 256, &r[k].R, BPM, FS);
                if (k) c->loadProgram(to);
                std::vector<float> R, L = tk::runSynth(c, {}, (size_t)(0.5 * FS), 256, &R, BPM, FS);
                r[k].L = L; r[k].R = R;
            }
            const double a = rmsDb2(r[0], (size_t)(0.05 * FS), (size_t)(0.25 * FS)), b = rmsDb2(r[1], (size_t)(0.05 * FS), (size_t)(0.25 * FS));
            std::printf("tail across a change to %-10s: %.1f dB, without change %.1f dB\n", patch(to).name, b, a);
            TK_CHECK(a > -70.0 && std::fabs(a - b) < 3.0, "tail jumps from %.1f to %.1f dB when %s loads", a, b, patch(to).name);
        }
        // effects that are ducked by a held note: the next patch must not let them jump back in one sample. The voices
        // fade in 6 ms; after that only echo and reverb are left, and any step in them shows in the second difference.
        for (int from : {29, 30, 31, 34})   // Campfire, Timberwolf, Owl Call, Pine Pluck
            for (int to : {0, 18}) {
                double worst = -200, level = -200;
                for (int k = 0; k < 6; ++k) {
                    setPatch(c, from);
                    c->reset();
                    tk::runSynth(c, {tk::noteOn(0, 60, 110)}, (size_t)(1.5 * FS) + (size_t)(64 * k), 64, nullptr, BPM, FS);
                    c->loadProgram(to);
                    const auto y = tk::runSynth(c, {}, (size_t)(0.1 * FS), 64, nullptr, BPM, FS);
                    double d = 0;
                    for (size_t i = 240; i < 1200; ++i) d = std::max(d, (double)std::fabs(y[i + 1] - 2.0f * y[i] + y[i - 1]));
                    worst = std::max(worst, 20 * std::log10(d + 1e-12));
                    level = std::max(level, 20 * std::log10(tk::peakAbs(y, 600, 2400) + 1e-12));
                }
                std::printf("ducked tail of %-10s when %-8s loads: largest step %.1f dBFS, tail peak %.1f dBFS\n", patch(from).name, patch(to).name, worst, level);
                TK_CHECK(level > -60.0, "%s: no tail left to test", patch(from).name);
                TK_CHECK(worst < -38.0, "%s -> %s: step of %.1f dBFS in the ducked effects", patch(from).name, patch(to).name, worst);
            }
    }

    // ---- the mono maker leaves old sessions as wide as they were (side against mid, measured from the 1.0 binary)
    if (tk::section("fix.width")) {
        const struct { int p; double side; } ref[] = {{19, -5.6}, {18, -7.3}, {7, -20.5}, {12, -7.6}, {15, -10.9}, {16, -10.6}, {20, -8.8}};
        for (const auto& q : ref) {
            setPatch(c, q.p);
            c->setParam(pResponse, 0.0f);
            Seq s; s.fs = FS;
            const double b = BPM / 60.0;   // seconds to beats
            s.chord(0, 0.8 * b, {57, 60, 64}, 96); s.chord(0.9 * b, 0.8 * b, {53, 57, 60, 65}, 96); s.chord(1.8 * b, 0.8 * b, {55, 59, 62, 67}, 96);
            for (int k = 0; k < 6; ++k) s.note((2.8 + 0.15 * k) * b, 0.1 * b, 72 + (k % 3) * 2, 110);
            const Render r = render(c, s.ev, 4.25);
            double m = 0, d = 0;
            for (size_t i = 0; i < r.L.size(); ++i) { const double a = r.L[i], e = r.R[i]; m += (a + e) * (a + e); d += (a - e) * (a - e); }
            const double w = 10 * std::log10(d / m);
            std::printf("width %-12s: side %.1f dB against mid, 1.0 had %.1f\n", patch(q.p).name, w, q.side);
            TK_CHECK(std::fabs(w - q.side) < 0.9, "%s: side %.1f dB, was %.1f", patch(q.p).name, w, q.side);
        }
    }

    // ---- CC123 left the low-note priority stuck; held keys that had died away kept their voices and made zaps quieter
    if (tk::section("fix.patchnote")) {
        // a note that arrives in the same sample as a patch change (automation on the bar line) plays on the new patch
        for (int from : {0, 18, 28})
            for (int to : {0, 7, 32}) {
                if (from == to) continue;
                setPatch(c, from);
                c->reset();
                tk::runSynth(c, {tk::noteOn(0, 45, 100), tk::noteOff(20000, 45)}, 20256, 256, nullptr, BPM, FS);   // still ringing
                setPatch(c, to);
                const auto x = tk::runSynth(c, {tk::noteOn(0, 45, 100)}, 24000, 256, nullptr, BPM, FS);
                const double db = 20 * std::log10(tk::peakAbs(x, 12000) + 1e-12);
                TK_CHECK(db > -30, "%s -> %s: the note is lost (%.1f dBFS)", patch(from).name, patch(to).name, db);
            }
    }
    if (tk::section("fix.stuck")) {
        setPatch(c, 3);   // Pedal Bass
        Seq s; s.fs = FS;
        s.ev.push_back(tk::noteOn(0, 28, 100));
        s.cc(2, 123, 0);
        s.note(4, 2, 40, 100);
        const Render r = render(c, s.ev, 3.0);
        const double after = rmsDb2(r, s.at(4.4), s.at(5.6));
        TK_CHECK(after > -30.0, "Pedal Bass: a higher note after CC123 is silent (%.1f dB)", after);
        double ref = 0;
        for (int held = 0; held < 4; ++held) {
            setPatch(c, 22);   // Laser Zap
            c->setParam(mSpace, 0.0f);
            Seq z; z.fs = FS;
            for (int k = 0; k < held; ++k) z.note(0, 7.5, 48 + 4 * k, 100);
            z.note(4, 0.6, 72, 100);
            const Render q = render(c, z.ev, 2.6);
            const double pk = 20 * std::log10(peak2(q, z.at(4)) + 1e-12);
            if (held == 1) ref = pk;
            if (held > 1) TK_CHECK(std::fabs(pk - ref) < 1.0, "Laser Zap: %d silent held keys change the next zap from %.1f to %.1f dB", held, ref, pk);
            if (held == 1) TK_CHECK(pk > -14.0, "Laser Zap: a silent held key makes the next zap %.1f dB", pk);
        }
        for (int p : {15, 21}) {
            setPatch(c, p);
            Seq z; z.fs = FS;
            for (int k = 0; k < 8; ++k) z.ev.push_back(tk::noteOn(0, 60 + k, 100));
            render(c, z.ev, 8.0);
            TK_CHECK(eng->activeVoiceCount() == 0, "%s: %d voices still run after the keys died away", patch(p).name, eng->activeVoiceCount());
        }
    }

    // ---- the sub protection also faded normal oscillators: notes below E1 vanished
    if (tk::section("fix.lownotes")) {
        for (int p = 0; p < kNumPatches; ++p) {
            if (std::strcmp(patch(p).cat, "BASS") != 0 || patch(p).walk) continue;
            double l[2];
            for (int k = 0; k < 2; ++k) {
                setPatch(c, p);
                c->setParam(mSpace, 0.0f);
                Seq s; s.fs = FS;
                s.note(0, 4, k ? 16 : 36, 100);
                l[k] = lufs(render(c, s.ev, 1.5), (size_t)(0.2 * FS), (size_t)(1.2 * FS));
            }
            std::printf("low notes %-12s: E0 is %.1f LU below C2\n", patch(p).name, l[0] - l[1]);
            TK_CHECK(l[1] > l[0] - 14.0, "%s: E0 is %.1f LU below C2", patch(p).name, l[0] - l[1]);
        }
    }

    // ---- effects that sleep: CC120 while asleep muted the next echo; echoes longer than the hold time were lost
    if (tk::section("fix.fxsleep")) {
        for (int p : {21, 22, 8}) {
            double wet[2];
            for (int k = 0; k < 2; ++k) {
                setPatch(c, p);
                c->setParam(mDecay, 0.3f);
                Seq s; s.fs = FS;
                s.note(0, 0.05, 60, 100);
                if (k) s.cc(14, 120, 0);
                s.note(18, 0.05, 60, 100);
                const Render r = render(c, s.ev, 11.0);
                wet[k] = rmsDb2(r, s.at(18) + (size_t)(0.2 * FS), r.L.size());
            }
            std::printf("effects after CC120 %-12s: %.1f dB, normal %.1f dB\n", patch(p).name, wet[1], wet[0]);
            TK_CHECK(std::fabs(wet[1] - wet[0]) < 1.0, "%s: CC120 while the effects sleep changes the next note's effects (%.1f -> %.1f dB)", patch(p).name, wet[0], wet[1]);
        }
        setPatch(c, 5);   // Night Drive at 40 bpm: the echo comes after 1.125 s
        c->setParam(mDecay, 0.2f);
        c->reset();
        const auto y = tk::runSynth(c, {tk::noteOn(0, 48, 100), tk::noteOff(1500, 48)}, (size_t)(2.0 * FS), 256, nullptr, 40.0, FS);
        const double echo = 20 * std::log10(tk::peakAbs(y, (size_t)(1.05 * FS), (size_t)(1.5 * FS)) + 1e-12);
        TK_CHECK(echo > -40.0, "Night Drive at 40 bpm has no echo (%.1f dBFS)", echo);
    }

    // ---- DRIVE stepped once per 32 samples; the new controls have to be quiet as well when they jump
    if (tk::section("fix.jumps")) {
        const int note[4] = {40, 28, 64, 64}, pat[4] = {0, 1, 18, 11};
        for (int t = 0; t < 4; ++t)
            for (int k : {(int)mDrive, (int)pSub, (int)pEdge, (int)pResponse})
                for (int dir = 0; dir < 2; ++dir) {
                    setPatch(c, pat[t]);
                    c->setParam(mSpace, 0.0f);
                    c->setParam(k, (float)dir);
                    c->reset();
                    Render r; std::vector<float> R;
                    r.L = tk::runSynth(c, {tk::noteOn(0, note[t], 100)}, (size_t)(1.0 * FS), 256, nullptr, BPM, FS);
                    c->setParam(k, (float)(1 - dir));
                    const auto b = tk::runSynth(c, {}, (size_t)(0.8 * FS), 256, nullptr, BPM, FS);
                    r.L.insert(r.L.end(), b.begin(), b.end());
                    const auto h = highpass(highpass(r.L, 6000.0), 6000.0);
                    auto env = [&](double t0, double t1) {   // loudest 1 ms
                        double m = 0;
                        for (size_t i = (size_t)(t0 * FS); i + 48 < (size_t)(t1 * FS); i += 24) { double e = 0; for (int q = 0; q < 48; ++q) e += (double)h[i + q] * h[i + q]; m = std::max(m, e / 48); }
                        return 10 * std::log10(m + 1e-20);
                    };
                    const double ev = env(0.995, 1.12), st = std::max(env(0.6, 0.98), env(1.25, 1.7));
                    TK_CHECK(ev < st + 8.0 || ev < -75.0, "%s: click when %s jumps to %d: %.1f dB, steady %.1f dB", patch(pat[t]).name, c->info(k).name, 1 - dir, ev, st);
                }
    }

    // ---- single notes of the poly patches all sat on the left, and moved to the other side below 400 Hz
    if (tk::section("fix.image")) {
        for (int p = 0; p < kNumPatches; ++p) {
            if (!isPoly(p)) continue;
            double full[2], low[2];
            for (int k = 0; k < 2; ++k) {
                setPatch(c, p);
                c->setParam(mSpace, 0.0f);
                c->setParam(mDecay, 0.1f);
                Seq s; s.fs = FS;
                s.note(0, 1.0, 55, 100);
                s.note(16, 1.0, 57, 100);
                Render r = render(c, s.ev, 9.0);
                const size_t a = k ? s.at(16) : 0, b = a + (size_t)(0.6 * FS);
                Render l = r, q = r;
                l.R = l.L; q.L = q.R;
                full[k] = bandDb(l, a, b, 100, 16000) - bandDb(q, a, b, 100, 16000);
                low[k] = bandDb(l, a, b, 100, 400) - bandDb(q, a, b, 100, 400);
            }
            std::printf("image %-13s: L-R of two notes %+.1f / %+.1f dB, below 400 Hz %+.1f / %+.1f dB\n", patch(p).name, full[0], full[1], low[0], low[1]);
            if (patch(p).chorus > 0) continue;   // the chorus adds its own image
            TK_CHECK(full[0] * full[1] < 0, "%s: single notes do not alternate (%+.1f, %+.1f dB)", patch(p).name, full[0], full[1]);
            TK_CHECK(full[0] * low[0] > 0 && full[1] * low[1] > 0, "%s: a note sits on another side below 400 Hz", patch(p).name);
        }
    }

    // ---- poly glide started every note from the last one: now the k-th note comes from the k-th note of the chord before
    if (tk::section("fix.polyglide")) {
        setPatch(c, 19);   // Dark Strings
        c->setParam(mDetune, 0.0f); c->setParam(mSpace, 0.0f); c->setParam(mAttack, 0.05f); c->setParam(mDecay, 0.0f);
        c->setParam(mGlide, glideMsToKnob(1500.0f));
        Seq s; s.fs = FS;
        s.chord(0, 2.0, {48, 60});
        s.chord(2.0, 2.0, {50, 62});
        const Render r = render(c, s.ev, 2.0);
        // 40-140 ms after the change both voices are close to where they came from (C3 130.8, C4 261.6 Hz)
        std::vector<float> m(r.L.size());
        for (size_t i = 0; i < m.size(); ++i) m[i] = r.L[i] + r.R[i];
        const double lo = tk::peakFreq(m, s.at(2.0) + (size_t)(0.04 * FS), (size_t)(0.1 * FS), FS, 100, 190);
        const double c0 = 1200 * std::log2(lo / 130.81);
        std::printf("poly glide: low voice %.0f cents above its old note after 90 ms (target 200)\n", c0);
        TK_CHECK(c0 > -30 && c0 < 120, "poly glide: the low voice starts at %.1f Hz", lo);
    }

    // ---- the reported tail covers what really rings on
    if (tk::section("fix.tailsamples")) {
        for (int p : {18, 20, 21, 33}) {
            setPatch(c, p);
            c->setParam(mDecay, 0.75f);
            const double tail = c->tailSamples() / FS;
            Seq s; s.fs = FS;
            s.chord(0, 4.0, {48, 60});
            const Render r = render(c, s.ev, 2.0 + tail + 0.5);
            const double end = rmsDb2(r, (size_t)((2.0 + tail) * FS), r.L.size());
            std::printf("tail %-12s: %.1f s reported, %.1f dB left\n", patch(p).name, tail, end);
            TK_CHECK(end < -80.0, "%s: %.1f dB left after the reported tail of %.1f s", patch(p).name, end, tail);
        }
    }

    // ---- SUB: a sine an octave below the lowest note (at the note itself up to C2), mono; EDGE: mids up, lows untouched
    if (tk::section("subedge")) {
        for (int p : {0, 2, 7, 13, 32}) {
            const bool bass = std::strcmp(patch(p).cat, "BASS") == 0;
            const int note = bass ? 40 : 60;
            const double f = 440.0 * std::pow(2.0, (note - 12 - 69) / 12.0);
            Render r[3];
            for (int k = 0; k < 3; ++k) {
                setPatch(c, p);
                c->setParam(mSpace, 0.0f);
                c->setParam(pSub, k == 1 ? 1.0f : 0.0f);
                c->setParam(pEdge, k == 2 ? 1.0f : 0.0f);
                Seq s; s.fs = FS;
                if (isPoly(p)) s.chord(0, 4, {note, note + 7}); else s.note(0, 4, note, 100);
                r[k] = render(c, s.ev, 1.6);
            }
            const size_t a = (size_t)(0.5 * FS), b = (size_t)(1.5 * FS);
            std::vector<float> m(r[1].L.size());
            for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * (r[1].L[i] + r[1].R[i]);
            const double tone = tk::toneDb(m, a, f, FS);
            const double low = bandDb(r[2], a, b, 20, 100) - bandDb(r[0], a, b, 20, 100), mid = bandDb(r[2], a, b, 700, 3000) - bandDb(r[0], a, b, 700, 3000);
            std::printf("%-12s SUB sine %.1f dBFS at %.1f Hz; EDGE: below 100 Hz %+.2f dB, 700 Hz-3 kHz %+.1f dB\n", patch(p).name, tone, f, low, mid);
            TK_CHECK(tone > -16.0 && tone < -7.0, "%s: SUB sine at %.1f dBFS", patch(p).name, tone);
            if (bass) TK_CHECK(std::fabs(low) < 0.5, "%s: EDGE changes the lows by %.2f dB", patch(p).name, low);
            TK_CHECK(mid > 3.0, "%s: EDGE adds only %.1f dB of mids", patch(p).name, mid);
        }
    }

    // ---- SUB never takes low end away: it runs in step with the fundamental it strengthens
    if (tk::section("sublows", kNumPatches)) {
        const double b = BPM / 60.0;   // seconds to beats
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p) || (std::strcmp(patch(p).cat, "BASS") != 0 && std::strcmp(patch(p).name, "Power Riff") != 0)) continue;
            for (int t = 0; t < 4; ++t) {   // as it is, RESO up, DRIVE up, and long notes across C2 (the sine changes octave)
                double low[5];
                for (int k = 0; k < 5; ++k) {
                    setPatch(c, p);
                    c->setParam(pWalk, 0.0f);
                    c->setParam(mSpace, 0.0f);
                    if (t == 1) c->setParam(mReso, 1.0f);
                    if (t == 2) { c->setParam(mDrive, 1.0f); c->setParam(mCutoff, 0.75f); }
                    c->setParam(pSub, 0.25f * (float)k);
                    Seq s; s.fs = FS;
                    if (t < 3) { const int riff[6] = {0, 0, 3, 5, 0, 0}; for (int i = 0; i < 6; ++i) s.note(0.5 * i * b, 0.42 * b, 28 + riff[i], 100); }
                    else { s.note(0, 2.2 * b, 33, 100); s.note(2 * b, 2.2 * b, 40, 100); s.note(4 * b, 2 * b, 38, 100); }
                    const Render r = render(c, s.ev, t < 3 ? 3.2 : 6.2);
                    low[k] = bandDb(r, 0, r.L.size(), 20, t < 3 ? 110 : 140);
                }
                std::printf("SUB %-11s %-12s: lows at 25/50/75/100 %% %+.1f %+.1f %+.1f %+.1f dB\n", patch(p).name,
                            t == 0 ? "riff" : t == 1 ? "RESO 100" : t == 2 ? "DRIVE 100" : "across C2", low[1] - low[0], low[2] - low[0], low[3] - low[0], low[4] - low[0]);
                for (int k = 1; k < 5; ++k)
                    TK_CHECK(low[k] - low[0] > -0.6, "%s (%d): SUB %d %% takes %.1f dB of lows away", patch(p).name, t, 25 * k, low[0] - low[k]);
            }
        }
        if (tk::once()) {   // the same note twelve times: a steady floor, also with free-running oscillators
            for (int p : {0, 3, 25}) {
                double lo[2] = {1e9, 1e9};
                for (int k = 0; k < 2; ++k) {
                    setPatch(c, p);
                    c->setParam(pSub, 0.5f * (float)k);
                    Seq s; s.fs = FS;
                    for (int i = 0; i < 12; ++i) s.note(0.8 * i * b, 0.5 * b, 28, 100);
                    const Render r = render(c, s.ev, 9.8);
                    for (int i = 0; i < 12; ++i) lo[k] = std::min(lo[k], bandDb(r, s.at(0.8 * i * b) + 7200, s.at(0.8 * i * b) + 24000, 20, 90));
                }
                std::printf("SUB 50 %% on %-11s: weakest of 12 hits %+.1f dB\n", patch(p).name, lo[1] - lo[0]);
                TK_CHECK(lo[1] > lo[0], "%s: with SUB the weakest hit loses %.1f dB of lows", patch(p).name, lo[0] - lo[1]);
            }
        }
    }

    // ---- WALK: steps on the host's grid, independent of the block size; nothing hangs, whatever happens to the key
    if (tk::section("walk")) {
        for (int w : {1, 3, 7}) {   // PULSE, GALLOP, TRIPLET
            std::vector<float> ref;
            for (int B : {256, 64, 1024, 441}) {
                setPatch(c, 26);   // Stomp 808, short
                c->setParam(mDecay, 0.05f);
                c->setParam(pWalk, (float)w / (kNumWalks - 1));
                c->reset();
                const auto y = tk::runSynth(c, {tk::noteOn(100, 40, 100), tk::noteOff((int)(3.5 * FS), 40)}, (size_t)(5 * FS), B, nullptr, 133.7, FS);
                if (B == 256) {
                    ref = y;
                    const WalkPattern& W = walkPattern(w);
                    int found = 0, expected = 0;
                    for (int64_t st = 1; ; ++st) {   // every step with a gate starts a note where the song says so
                        const double t = (double)st * W.stepBeats * 60.0 / 133.7;
                        if (t > 3.4) break;
                        if (W.s[st % W.len].gate == 0) continue;
                        ++expected;
                        const size_t i = (size_t)std::llround(t * FS);
                        // a new note: after 1 ms the output is louder than in the 2 ms before the step
                        if (tk::peakAbs(y, i + 20, i + 300) > 3.0 * tk::peakAbs(y, i - 96, i) + 0.01) ++found;
                    }
                    std::printf("WALK %-8s: %d of %d steps on the grid\n", W.name, found, expected);
                    TK_CHECK(expected > 10 && found == expected, "WALK %s: %d of %d steps on the grid", W.name, found, expected);
                } else {
                    double d = 0, e = 1e-20;
                    for (size_t i = 0; i < y.size(); ++i) { d += (double)(y[i] - ref[i]) * (y[i] - ref[i]); e += (double)ref[i] * ref[i]; }
                    TK_CHECK(10 * std::log10(d / e + 1e-20) < -60, "WALK %d: block %d differs by %.1f dB", w, B, 10 * std::log10(d / e + 1e-20));
                }
            }
        }
        for (int k = 0; k < 3; ++k) {   // host stopped / without transport / playing without a position: the pattern runs by itself
            setPatch(c, 21);   // short and high, so that the envelope shows the steps and not the waveform
            c->setParam(mSpace, 0.0f);
            c->setParam(pWalk, 0.125f);
            c->reset();
            Transport tr; tr.valid = k != 1; tr.playing = k == 2; tr.bpm = BPM; tr.ppq = 12.0;
            std::vector<float> l(480), q(480), z(480, 0.f), all;
            for (int b = 0; b < 200; ++b) {
                const MidiEvent on = tk::noteOn(0, 84, 100);
                c->setTransport(tr);
                c->setMidi(&on, b == 0 ? 1 : 0);
                const float* ins[2] = {z.data(), z.data()};
                float* outs[2] = {l.data(), q.data()};
                c->process(ins, outs, 480);
                all.insert(all.end(), l.begin(), l.end());
            }
            c->setMidi(nullptr, 0);
            Render r; r.L = r.R = all;
            const double per = envelopePeriod(r, (size_t)(0.25 * FS), all.size(), 0.18, 0.32);   // two steps: they differ
            TK_CHECK(std::fabs(per - 0.25) < 0.002, "WALK without a song position (%d): two steps take %.1f ms, want 250", k, per * 1000);
        }
        // key held for 2 s; at 1 s something happens; 1 s after the key went up everything has to be quiet
        const char* what[] = {"key up", "CC123", "CC120", "WALK off", "WALK on", "other pattern", "stop", "locate", "patch change", "pedal"};
        for (int p : {0, 32, 3})
            for (int t = 0; t < 10; ++t) {
                setPatch(c, p);
                c->setParam(mSpace, 0.0f);
                c->setParam(mDecay, 0.3f);
                c->setParam(pWalk, t == 4 ? 0.0f : 0.75f);
                c->reset();
                Transport tr; tr.valid = true; tr.playing = true; tr.bpm = BPM; tr.ppq = 3.0;
                std::vector<float> l(480), q(480), z(480, 0.f);
                double e1 = 0, e2 = 0;
                for (int b = 0; b < 400; ++b) {   // 10 ms blocks
                    std::vector<MidiEvent> ev;
                    if (b == 0) { ev.push_back(tk::noteOn(0, 36, 100)); ev.push_back(tk::noteOn(5, 43, 100)); if (t == 9) ev.push_back(tk::cc(6, 64, 127)); }
                    if (b == 100) {
                        if (t == 1) ev.push_back(tk::cc(0, 123, 0));
                        if (t == 2) ev.push_back(tk::cc(0, 120, 0));
                        if (t == 3) c->setParam(pWalk, 0.0f);
                        if (t == 4) c->setParam(pWalk, 0.75f);
                        if (t == 5) c->setParam(pWalk, 0.25f);
                        if (t == 6) tr.playing = false;
                        if (t == 7) tr.ppq = 77.13;
                        if (t == 8) c->setParam(pPatch, patchToParam(15));
                    }
                    if (b == (t == 9 ? 50 : 200)) { ev.push_back(tk::noteOff(0, 36)); ev.push_back(tk::noteOff(0, 43)); }
                    if (b == 200 && t == 9) ev.push_back(tk::cc(0, 64, 0));
                    c->setTransport(tr);
                    c->setMidi(ev.data(), (int)ev.size());
                    const float* ins[2] = {z.data(), z.data()};
                    float* outs[2] = {l.data(), q.data()};
                    c->process(ins, outs, 480);
                    c->setMidi(nullptr, 0);
                    if (tr.playing) tr.ppq += 0.02;
                    const double pk = std::max(tk::peakAbs(l), tk::peakAbs(q));
                    if (b >= 120 && b < 200) e1 = std::max(e1, pk);
                    if (b >= 300) e2 = std::max(e2, pk);
                }
                const bool goesOn = t != 1 && t != 2;   // WALK off: the held keys simply play on
                TK_CHECK((e1 > 0.02) == goesOn, "WALK on %s, %s: peak %.4f in the second after it", patch(p).name, what[t], e1);
                TK_CHECK(e2 < 1e-4 && eng->activeVoiceCount() == 0, "WALK on %s, %s: still sounds after the key is up (%.4f)", patch(p).name, what[t], e2);
            }
        // WALK off with two keys down, one of them only held by the pedal: both play on, as if WALK had never been on
        for (int p : {0, 3, 18}) {   // mono, low-note priority, poly
            const double f45 = 110.0, f52 = 164.81;
            bool low[2] = {};
            std::vector<float> y;
            for (int k = 0; k < 2; ++k) {
                setPatch(c, p);
                c->setParam(mSpace, 0.0f);
                c->setParam(mAttack, 0.0f);
                c->setParam(mDecay, 0.2f);
                c->setParam(pWalk, k ? 0.25f : 0.0f);
                c->reset();
                tk::runSynth(c, {tk::noteOn(0, 45, 100), tk::cc(4800, 64, 127), tk::noteOff(9600, 45), tk::noteOn(14400, 52, 100)}, (size_t)FS, 256, nullptr, BPM, FS);
                c->setParam(pWalk, 0.0f);
                y = tk::runSynth(c, {}, (size_t)FS, 256, nullptr, BPM, FS);
                low[k] = tk::toneDb(y, 24000, f45, FS) > tk::toneDb(y, 24000, f52, FS);
            }
            const auto z = tk::runSynth(c, {tk::noteOff(0, 52)}, (size_t)FS, 256, nullptr, BPM, FS);
            const auto e = tk::runSynth(c, {tk::cc(0, 64, 0)}, (size_t)(4 * FS), 256, nullptr, BPM, FS);
            std::printf("WALK off on %-10s: peak %.3f, lower key %.1f dB, upper key %.1f dB\n", patch(p).name, tk::peakAbs(y, 24000),
                        tk::toneDb(y, 24000, f45, FS), tk::toneDb(y, 24000, f52, FS));
            TK_CHECK(tk::peakAbs(y, 24000) > 0.02, "%s: the held keys go silent when WALK is switched off", patch(p).name);
            if (!isPoly(p)) TK_CHECK(low[0] == low[1], "%s: the wrong key plays on after WALK", patch(p).name);
            TK_CHECK(tk::peakAbs(z, 24000) > 0.02, "%s: the pedal does not hold the keys after WALK", patch(p).name);
            TK_CHECK(tk::peakAbs(e, (size_t)(3.5 * FS)) < 1e-4, "%s: a note hangs after WALK", patch(p).name);
        }
        c->setTransport(Transport());
    }

    // ---- Avalanche: the rise lasts as many beats as ATTACK says, at every tempo, and then holds
    if (tk::section("riser")) {
        int p = 0;
        while (std::strcmp(patch(p).name, "Avalanche") != 0) ++p;
        for (double bpm : {90.0, 150.0}) {
            setPatch(c, p);
            char t[32];
            c->hostText(mAttack, c->param(mAttack), t, sizeof t);
            TK_CHECK(std::strcmp(t, "16 BEAT") == 0, "riser length text '%s'", t);
            c->reset();
            Render r;
            const double rise = 16 * 60.0 / bpm;
            r.L = tk::runSynth(c, {tk::noteOn(0, 57, 100)}, (size_t)((rise + 4) * FS), 256, &r.R, bpm, FS);
            auto lv = [&](double t0) { return lufs(r, (size_t)(t0 * FS), (size_t)((t0 + 0.8) * FS)); };
            const double q1 = lv(0.25 * rise), q2 = lv(0.5 * rise), q3 = lv(0.75 * rise), top = lv(rise + 0.3), hold = lv(rise + 3);
            std::printf("riser at %.0f bpm: %.1f %.1f %.1f | top %.1f, 3 s later %.1f LUFS\n", bpm, q1, q2, q3, top, hold);
            TK_CHECK(q2 > q1 + 2 && q3 > q2 + 2 && top > q3 - 0.5, "riser does not rise steadily");
            TK_CHECK(std::fabs(hold - top) < 1.5, "riser does not hold (%.1f -> %.1f)", top, hold);
        }
    }

    // ---- CC11 (expression) and CC74 (brightness) work in FULL and stay ignored in old sessions
    if (tk::section("controllers")) {
        for (int full = 0; full < 2; ++full) {
            auto play = [&](int num, int val) {
                setPatch(c, 0);
                c->setParam(pResponse, (float)full);
                Seq s; s.fs = FS;
                if (num) s.cc(0, num, val);
                s.note(0.1, 4, 40, 100);
                return render(c, s.ev, 1.5);
            };
            const size_t a = (size_t)(0.5 * FS), b = (size_t)(1.4 * FS);
            const Render r0 = play(0, 0), ex = play(11, 64), br = play(74, 127), dk = play(74, 0), mid = play(74, 64);
            const double e = lufs(ex, a, b) - lufs(r0, a, b), up = brightDb(br, a, b, 82.4) - brightDb(r0, a, b, 82.4), dn = brightDb(dk, a, b, 82.4) - brightDb(r0, a, b, 82.4);
            std::printf("%s: CC11 64 %+.1f dB, CC74 127 / 0 brightness %+.1f / %+.1f dB\n", full ? "FULL" : "CLASSIC", e, up, dn);
            TK_CHECK(mid.L == r0.L, "CC74 at 64 is not neutral");
            if (full) TK_CHECK(e < -8 && e > -16 && up > 3 && dn < -6, "CC11 / CC74 have no effect");
            else TK_CHECK(ex.L == r0.L && br.L == r0.L && dk.L == r0.L, "CC11 / CC74 change a session of version 1.0");
        }
    }

    // ---- CPU: 8 voices held (mono patches: one note, unison stacks), 48 kHz
    if (tk::section("cpu", 1, tk::Exclusive)) {
        double worst = 0;
        int worstP = 0;
        std::printf("CPU (8 notes held, 48 kHz, 256-sample blocks):\n");
        for (int p = 0; p < kNumPatches; ++p) {
            setPatch(c, p);
            c->prepare(FS, 256);
            double pc = 1e9;   // best of 3 (other processes share the machine)
            for (int rep = 0; rep < 3; ++rep) {
                c->reset();
                pc = std::min(pc, tk::benchSynth(c, FS, 2.0, {48, 52, 55, 59, 62, 65, 69, 72}));
            }
            std::printf("  %-14s %.2f%%\n", patch(p).name, pc);
            if (pc > worst) { worst = pc; worstP = p; }
        }
        std::printf("CPU worst: %s %.2f%% (budget 8%%)\n", patch(worstP).name, worst);
        TK_CHECK(worst < 8.0, "CPU over budget: %s %.2f%%", patch(worstP).name, worst);
        setPatch(c, 0);
        c->prepare(FS, 256);
        const double idle = tk::benchSynth(c, FS, 3.0, {});
        std::printf("CPU idle: %.3f%%\n", idle);
        TK_CHECK(idle < 0.5, "idle CPU %.3f%%", idle);
    }

    // ---- demos
    if (tk::section("demos", kNumPatches)) {
        for (int p = 0; p < kNumPatches; ++p) {
            if (!tk::mine(p)) continue;
            setPatch(c, p);
            double sec = 8;
            const auto ev = demoPhrase(p, sec);
            // the phrase, then its release / effect tails (4 s), with a 300 ms fade at the very end
            Render r = render(c, ev, sec + 4.0);
            {
                const size_t fl = (size_t)(0.3 * FS), N = r.L.size();
                for (size_t i = 0; i < fl; ++i) {
                    const float g = (float)(fl - i) / (float)fl;
                    r.L[N - fl + i] *= g; r.R[N - fl + i] *= g;
                }
            }
            char path[512];
            std::string nm = patch(p).name;
            for (char& ch : nm) if (ch == ' ') ch = '_';
            std::snprintf(path, sizeof path, "%s%02d_%s.wav", demoDir.c_str(), p + 1, nm.c_str());
            TK_CHECK(tk::writeWav(path, r.L, r.R, FS), "demo write %s", path);
            TK_CHECK(finite2(r), "%s demo non-finite", patch(p).name);
            TK_CHECK(peak2(r) < 1.0, "%s demo clips", patch(p).name);
            std::printf("demo %-14s peak %6.1f dBFS  loudness %6.1f LUFS\n", patch(p).name, 20 * std::log10(peak2(r) + 1e-9),
                        lufs(r, 0, r.L.size()));
        }
    }

    // ---- GUI screenshot with a live scope (Big Lead holding a note)
    if (tk::section("gui")) {
        setPatch(c, 7);
        c->prepare(FS, 256);
        c->reset();
        tk::runSynth(c, {tk::noteOn(0, 52, 100)}, (size_t)(0.8 * FS), 256, nullptr, BPM, FS);
        TK_CHECK(tk::screenshot(c, shot.c_str()), "screenshot failed");
        std::string tip = shot;
        tip.replace(tip.size() - 4, 4, "_tooltip.bmp");
        // CUTOFF hero tooltip
        TK_CHECK(tk::screenshot(c, tip.c_str(), 50, 160), "tooltip screenshot failed");
        std::string act = shot, pre = shot;
        act.replace(act.size() - 4, 4, "_active.bmp");
        pre.replace(pre.size() - 4, 4, "_preset_tooltip.bmp");
        // hovered RESO knob without tooltip: active label + readout state
        TK_CHECK(tk::screenshot(c, act.c_str(), 102, 148, false), "active screenshot failed");
        TK_CHECK(tk::screenshot(c, pre.c_str(), 270, 30), "preset tooltip screenshot failed");
        TK_CHECK(tk::knobsWithoutHelp(c) == 0, "%d params without help text", tk::knobsWithoutHelp(c));
        TK_CHECK(tk::checkKnobLayout(c) == 0, "knob layout problems (see above)");
        std::unique_ptr<gui::Editor> e(c->createEditor());
        for (int p : {(int)pSub, (int)pEdge, (int)pWalk}) {
            int knobs = 0;
            for (const auto& k : e->knobs()) knobs += k.param == p;
            TK_CHECK(knobs == 1, "param %d has %d knobs", p, knobs);
        }
        for (int p = 0; p < kNumPatches; ++p) {   // every patch draws in both views, silent and sounding
            setPatch(c, p);
            for (int view = 0; view < 2; ++view) {
                bigfootEngine(c)->guiView.store(view);
                e->simulateTicks(3);
                e->renderFrame();
                tk::runSynth(c, {tk::noteOn(0, 12 + 3 * p, 127), tk::noteOn(0, 19 + 3 * p, 60), tk::noteOff(4000, 12 + 3 * p), tk::noteOff(4000, 19 + 3 * p)}, 4800, 256, nullptr, BPM, FS);
                e->simulateTicks(1);
                e->renderFrame();
            }
        }
        // the CLASSIC lamp: knobs that stand where the patch put them keep its sound, the ones the player turned stay put
        setPatch(c, 0);
        c->setParam(mCutoff, 0.7f);
        const gui::Rect lamp{247, 254, 301, 267};
        auto press = [&](int x, int y) { e->simulatePress(x, y); e->simulateRelease(); };
        std::vector<float> was;
        for (int i = 0; i < kNumParams; ++i) was.push_back(c->param(i));
        press((lamp.x0 + lamp.x1) / 2, 260);
        TK_CHECK(c->param(pResponse) < 0.5f && c->param(mCutoff) == 0.7f, "CLASSIC switch");
        for (int i = 0; i < 10; ++i)
            TK_CHECK(i == mCutoff || std::fabs(c->param(i) - c->resetValue(i)) < 1e-4f, "knob %d left the patch's sound", i);
        press((lamp.x0 + lamp.x1) / 2, 260);
        for (int i = 0; i < kNumParams; ++i) TK_CHECK(std::fabs(c->param(i) - was[(size_t)i]) < 1e-5f, "param %d after two switches", i);
        // a click on the display changes the view, and the choice outlives the window
        bigfootEngine(c)->guiView.store(0);
        press(230, 60);
        TK_CHECK(bigfootEngine(c)->guiView.load() == 1, "click on the display");
        e.reset(c->createEditor());
        e->renderFrame();
        TK_CHECK(bigfootEngine(c)->guiView.load() == 1, "view after reopening");
        press(230, 60);
        TK_CHECK(bigfootEngine(c)->guiView.load() == 0, "second click on the display");
    }

    // ---- what the engine tells the editor
    if (tk::section("guifeed")) {
        Engine& E = *bigfootEngine(c);
        setPatch(c, 18);   // Warm Pad, 8 voices
        c->prepare(FS, 256);
        c->reset();
        tk::runSynth(c, {}, 512, 256, nullptr, BPM, FS);
        TK_CHECK(E.cutoffNow.load() == 0.0f, "filter shown without a note");
        tk::runSynth(c, {tk::noteOn(0, 45, 100), tk::noteOn(0, 52, 100), tk::noteOn(0, 57, 77)}, (size_t)(0.5 * FS), 256, nullptr, BPM, FS);
        double cents = 0;
        int used = 0;
        for (int v = 0; v < kLogical; ++v) {
            if (E.voiceLevel[v].load() <= 0) continue;
            ++used;
            double best = 1e9;
            for (int n : {45, 52, 57}) best = std::min(best, std::fabs(1200 * std::log2(E.voiceHz[v].load() / (440 * std::exp2((n - 69) / 12.0)))));
            cents = std::max(cents, best);
        }
        TK_CHECK(used == 3 && cents < 1.0, "voices shown: %d, %.2f cents off", used, cents);
        TK_CHECK(E.lastVelocity.load() == 77, "velocity shown: %d", E.lastVelocity.load());
        // the filter shown opens with CUTOFF, one octave per sixth of the knob
        const float f0 = E.cutoffNow.load();
        c->setParam(mCutoff, c->param(mCutoff) + 1.0f / 6.0f);
        tk::runSynth(c, {}, (size_t)(0.2 * FS), 256, nullptr, BPM, FS);
        const double oct = std::log2(E.cutoffNow.load() / f0);
        TK_CHECK(f0 > 50 && oct > 0.7 && oct < 1.6, "filter shown moved %.2f octaves", oct);
        tk::runSynth(c, {tk::noteOff(0, 45), tk::noteOff(0, 52), tk::noteOff(0, 57)}, (size_t)(12 * FS), 256, nullptr, BPM, FS);
        used = 0;
        for (int v = 0; v < kLogical; ++v) used += E.voiceLevel[v].load() > 0;
        TK_CHECK(used == 0 && E.cutoffNow.load() == 0.0f, "%d voices still shown after the release", used);
        // LIMIT
        const int l0 = E.limitCounter.load();
        setPatch(c, 0);
        tk::runSynth(c, {tk::noteOn(0, 33, 100), tk::noteOff(20000, 33)}, 24000, 256, nullptr, BPM, FS);
        TK_CHECK(E.limitCounter.load() == l0, "LIMIT lights at a normal level");
        setPatch(c, 32);   // Power Riff: a loud chord 6 dB up
        c->setParam(mVolume, 1.0f);
        const auto loud = tk::runSynth(c, {tk::noteOn(0, 40, 127), tk::noteOn(0, 47, 127), tk::noteOn(0, 52, 127), tk::noteOn(0, 59, 127)}, 48000, 256, nullptr, BPM, FS);
        TK_CHECK(E.limitCounter.load() > l0, "LIMIT stays dark at %.1f dBFS", 20 * std::log10(tk::peakAbs(loud)));
        setPatch(c, 0);
        c->reset();
    }

    return tk::finish("Bigfoot");
}
