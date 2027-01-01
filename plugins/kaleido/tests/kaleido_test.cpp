// Kaleido DSP + GUI tests (links the core directly).
//   Kaleido_test.exe [screenshot.bmp [demo folder]]   everything, then the demo renders and screenshots
//   Kaleido_test.exe --only targets                   tuning aid: how far the presets are from what they should do
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <random>
#include <string>
#include "testkit.h"
#include "kaleido_dsp.h"
#include "gui/pixel_gui.h"
#include "dsp/filters.h"
#include "dsp/fft.h"
#include "original_sound.h"

kal::Kaleido* kaleidoEngine(PluginCore* c);

namespace {
enum { pPitch, pOctave, pWarble, pMagic, pHold, pTracking, pTone, pLofi, pStereo, pMix, pOut, kNP };
const double PI = 3.14159265358979;
typedef std::vector<float> Buf;

float pitchV(double st) { return (float)(0.5 + st / 24.0); }
double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }
Buf slice(const Buf& x, size_t a, size_t b) { b = std::min(b, x.size()); return Buf(x.begin() + std::min(a, b), x.begin() + b); }

// ------------------------------------------------------------------ material
// guitar-ish note: harmonics with 1/n rolloff and a pluck decay; optional slide to f1 over [slideAt, slideAt+slideLen]
void addNote(Buf& x, double fs, double f0, size_t start, size_t len, double amp, bool palmMute = false,
             double f1 = 0.0, double slideAt = 0.0, double slideLen = 0.08) {
    const double decay = palmMute ? 25.0 : 1.2;
    double ph = 0.0;
    for (size_t i = 0; i < len && start + i < x.size(); ++i) {
        const double t = i / fs;
        double f = f0;
        if (f1 > 0 && t > slideAt) f = f0 * std::pow(f1 / f0, std::min(1.0, (t - slideAt) / slideLen));
        ph += 2 * PI * f / fs;
        double v = 0;
        for (int h = 1; h <= 12; ++h) v += std::sin(h * ph + 0.3 * h) / h;
        const double atk = std::min(1.0, t / 0.002);
        const double rem = (double)(len - i) / fs;
        const double rel = rem < 0.01 ? rem / 0.01 : 1.0;
        x[start + i] += (float)(amp * 0.45 * v * atk * rel * std::exp(-decay * t));
    }
}
void addPower(Buf& x, double fs, double root, size_t start, size_t len, double amp, bool pm = false) {
    addNote(x, fs, root, start, len, amp, pm);
    addNote(x, fs, root * 1.4983, start, len, amp * 0.8, pm);
    addNote(x, fs, root * 2.0, start, len, amp * 0.6, pm);
}
Buf sine(double fs, double f, double amp, double sec) {
    Buf x((size_t)(fs * sec));
    for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(amp * std::sin(2 * PI * f * i / fs));
    return x;
}
Buf pink(double fs, double sec, double amp, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(-1, 1);
    Buf x((size_t)(fs * sec));
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& v : x) {
        const double w = u(rng);
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        v = (float)(amp * 0.11 * (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362));
        b6 = w * 0.115926;
    }
    return x;
}

// demo material, D standard, 8 s; playing stops at ~6 s so tails are audible
const double D2 = 73.42, F2 = 87.31, G2 = 98.0, As2 = 116.54, D3 = 146.83, F3 = 174.61, G3 = 196.0, A3 = 220.0,
             C4 = 261.63, D4 = 293.66, E4 = 329.63, F4 = 349.23, A4 = 440.0;
Buf matRiff(double fs) { // A: clean single-note riff D3-F3-G3-A3-C4 with slides
    Buf x((size_t)(fs * 8), 0.f);
    const double q = 0.35;
    struct N { double f, t, len, to; } seq[] = {
        {D3, 0.0, 0.5, 0}, {F3, 0.5, 0.5, 0}, {G3, 1.0, 0.5, A3}, {C4, 1.5, 0.5, 0}, {A3, 2.0, 1.0, 0},
        {D3, 3.0, 0.5, 0}, {F3, 3.5, 0.5, G3}, {A3, 4.0, 0.5, 0}, {D4, 4.5, 3.4, 0}};
    for (const N& n : seq)
        addNote(x, fs, n.f, (size_t)(fs * (n.t + 0.05)), (size_t)(fs * n.len), q, false, n.to, 0.25, 0.08);
    return x;
}
Buf matChords(double fs) { // B: power chords D5 / F5 / G5 / A#5, 2 beats each at 90 bpm, then a held D5
    Buf x((size_t)(fs * 8), 0.f);
    const double beat = 60.0 / 90.0;
    const double roots[4] = {D2, F2, G2, As2};
    for (int k = 0; k < 4; ++k) addPower(x, fs, roots[k], (size_t)(fs * (0.05 + 2 * beat * k)), (size_t)(fs * 2 * beat), 0.33);
    addPower(x, fs, D2, (size_t)(fs * (0.05 + 8 * beat)), (size_t)(fs * 2.6), 0.33);
    return x;
}
Buf matChugs(double fs) { // C: palm-muted 16ths on low D at 160 bpm, accents on D5
    Buf x((size_t)(fs * 8), 0.f);
    const double step = 60.0 / 160.0 / 4.0;
    int k = 0;
    for (double t = 0.05; t < 5.3; t += step, ++k) {
        if (k % 8 == 7) addPower(x, fs, D2, (size_t)(fs * t), (size_t)(fs * step), 0.3);
        else addNote(x, fs, D2, (size_t)(fs * t), (size_t)(fs * step * 0.95), 0.5, true);
    }
    addPower(x, fs, D2, (size_t)(fs * 5.4), (size_t)(fs * 0.9), 0.33);
    return x;
}
Buf matArp(double fs) { // D: clean Dm(add9) arpeggio, then the held chord
    Buf x((size_t)(fs * 8), 0.f);
    const double notes[6] = {D3, A3, D4, E4, F4, A4};
    const double e8 = 60.0 / 90.0 / 2.0;
    int k = 0;
    for (double t = 0.05; t < 4.6; t += e8, ++k) {
        static const int order[8] = {0, 1, 2, 3, 4, 3, 2, 1};
        addNote(x, fs, notes[order[k % 8]], (size_t)(fs * t), (size_t)(fs * 1.2), 0.22);
    }
    for (int n = 0; n < 6; ++n) addNote(x, fs, notes[n], (size_t)(fs * (4.75 + 0.02 * n)), (size_t)(fs * 1.4), 0.18);
    return x;
}

// simple amp stand-in: HP 80 Hz, +24 dB into tanh, cab LP 5 kHz
Buf amp(const Buf& in, double fs) {
    dsp::SVF hp, lp1, lp2;
    hp.hp(80, 0.707, fs);
    lp1.lp(5000, 0.54, fs);
    lp2.lp(5000, 1.31, fs);
    Buf y(in.size());
    for (size_t i = 0; i < in.size(); ++i) y[i] = (float)(0.25 * lp2.tick(lp1.tick(std::tanh(15.85 * hp.tick(in[i])))));
    return y;
}

// ------------------------------------------------------------------ running
typedef std::vector<std::pair<size_t, std::pair<int, float>>> Events;
// stereo run with parameter events at absolute sample positions (in place, like most hosts)
void runSt(PluginCore* core, const Buf& inL, const Buf& inR, Buf& outL, Buf& outR, const Events& ev = {}, int block = 256) {
    outL.assign(inL.size(), 0.f);
    outR.assign(inL.size(), 0.f);
    std::vector<float> l(block), r(block);
    size_t e = 0;
    for (size_t p = 0; p < inL.size();) {
        while (e < ev.size() && ev[e].first <= p) { core->setParam(ev[e].second.first, ev[e].second.second); ++e; }
        size_t n = std::min((size_t)block, inL.size() - p);
        if (e < ev.size()) n = std::min(n, ev[e].first - p);
        std::memcpy(l.data(), &inL[p], n * 4);
        std::memcpy(r.data(), &inR[p], n * 4);
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, (int)n);
        std::memcpy(&outL[p], l.data(), n * 4);
        std::memcpy(&outR[p], r.data(), n * 4);
        p += n;
    }
}
Buf runMono(PluginCore* core, const Buf& x, Buf* right = nullptr, const Events& ev = {}, int block = 256) {
    Buf l, r;
    runSt(core, x, x, l, r, ev, block);
    if (right) *right = r;
    return l;
}

// test setup: clean, no warble, no magic, octave off, wet only, mono, TRACK 0.7, tone open
void setup(PluginCore* c) {
    c->loadProgram(0);
    c->setParam(pLofi, 0.f);
    c->setParam(pWarble, 0.f);
    c->setParam(pMagic, 0.f);
    c->setParam(pHold, 0.f);
    c->setParam(pOctave, 0.5f);
    c->setParam(pMix, 1.f);
    c->setParam(pStereo, 0.f);
    c->setParam(pTracking, 0.7f);
    c->setParam(pTone, 1.f);
    c->setParam(pOut, 0.5f);
    c->reset();
}
void init0(PluginCore* c) { // default sound at output gain 1
    c->loadProgram(0);
    c->setParam(pOut, 0.5f);
}
void cleanCore(PluginCore* c, double fs) { // what every section starts from
    c->prepare(fs, 256);
    init0(c);
    c->reset();
}

double rms(const Buf& x, size_t a = 0, size_t b = (size_t)-1) {
    b = std::min(b, x.size());
    double s = 0;
    for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return std::sqrt(s / std::max<size_t>(1, b - a));
}
double db(double v) { return 20.0 * std::log10(v + 1e-20); }
double corr(const Buf& a, const Buf& b, size_t s, size_t e) {
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = s; i < e; ++i) { ab += (double)a[i] * b[i]; aa += (double)a[i] * a[i]; bb += (double)b[i] * b[i]; }
    return ab / std::sqrt(aa * bb + 1e-30);
}
// band level (dB) of x through a 1/3-octave band-pass (4th order: two cascaded SVF BPs)
double bandDb(const Buf& x, double fc, double fs, size_t skip) {
    dsp::SVF a, b;
    a.bp(fc, 4.3, fs);
    b.bp(fc, 4.3, fs);
    double s = 0;
    size_t n = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        const double y = b.tick(a.tick(x[i]));
        if (i >= skip) { s += y * y; ++n; }
    }
    return 10 * std::log10(s / std::max<size_t>(1, n) + 1e-30);
}
double hpRmsDb(const Buf& x, double fc, double fs, size_t skip) { // 8-pole high-pass energy
    dsp::SVF f[4];
    const double q[4] = {0.5098, 0.6013, 0.9000, 2.5629};
    for (int k = 0; k < 4; ++k) f[k].hp(fc, q[k], fs);
    double s = 0;
    size_t n = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        double y = x[i];
        for (auto& ff : f) y = ff.tick(y);
        if (i >= skip) { s += y * y; ++n; }
    }
    return 10 * std::log10(s / std::max<size_t>(1, n) + 1e-30);
}
// energy of a tone at fo (+-width Hz) and of everything else 20 Hz .. fs/2, dB re a full-scale sine
void toneAndRest(const Buf& y, size_t from, double fo, double width, double fs, double& on, double& off) {
    int N = 65536;
    while (from + (size_t)N * 2 <= y.size()) N *= 2;
    std::vector<dsp::Cf> b((size_t)N);
    double w2 = 0;
    for (int i = 0; i < N; ++i) {
        const double a = 2 * PI * i / N, w = 0.35875 - 0.48829 * std::cos(a) + 0.14128 * std::cos(2 * a) - 0.01168 * std::cos(3 * a);
        w2 += w * w;
        b[(size_t)i] = {(float)(from + (size_t)i < y.size() ? w * y[from + (size_t)i] : 0.0), 0.f};
    }
    dsp::FFT f;
    f.init(N);
    f.forward(b.data());
    double e1 = 0, e0 = 0;
    for (int i = (int)(20 * N / fs); i < N / 2; ++i)
        (std::fabs(i * fs / N - fo) < width ? e1 : e0) += (double)b[(size_t)i].r * b[(size_t)i].r + (double)b[(size_t)i].i * b[(size_t)i].i;
    on = 10 * std::log10(4 * e1 / (N * w2) + 1e-20);
    off = 10 * std::log10(4 * e0 / (N * w2) + 1e-20);
}
// ------------------------------------------------------------------ presets: demo + analysis
enum Mat { A_RIFF, B_CHORDS, C_CHUGS, D_ARP };
enum Place { POST_CLEAN, POST_AMP, PRE_AMP };
struct DemoSpec { Mat mat; Place place; bool hold; };
const int kPrograms = 19;
const DemoSpec kDemo[kPrograms] = {
    {D_ARP, POST_CLEAN, true},    //  0 Star Fall
    {B_CHORDS, POST_AMP, false},  //  1 Chorus Wall
    {D_ARP, POST_CLEAN, false},   //  2 Seasick
    {A_RIFF, PRE_AMP, false},     //  3 Fifth Lead
    {D_ARP, POST_CLEAN, false},   //  4 Octave Halo
    {A_RIFF, POST_CLEAN, false},  //  5 Pixie Glitch
    {B_CHORDS, PRE_AMP, true},    //  6 Endless Jet
    {B_CHORDS, PRE_AMP, false},   //  7 Doom Wobble
    {A_RIFF, POST_CLEAN, false},  //  8 Ascension
    {D_ARP, POST_CLEAN, true},    //  9 Whale Song
    {D_ARP, POST_CLEAN, false},   // 10 Low Tide
    {A_RIFF, PRE_AMP, true},      // 11 Dread Sink
    {B_CHORDS, POST_AMP, false},  // 12 Melt
    {D_ARP, POST_CLEAN, false},   // 13 Glass Stair
    {B_CHORDS, PRE_AMP, true},    // 14 Bloom
    {A_RIFF, PRE_AMP, false},     // 15 Twin Ghost
    {A_RIFF, POST_CLEAN, false},  // 16 Worn Tape
    {C_CHUGS, PRE_AMP, true},     // 17 Broken Signal
    {D_ARP, POST_CLEAN, false},   // 18 Velvet Ghost
};

// ---- objective preset analysis on a probe pluck (A3 + harmonics, 0.25 s), effect only (MIX 100)
double centroid(const Buf& x, size_t a, size_t len, double fs) {
    int n = 1;
    while ((size_t)n < len) n <<= 1;
    std::vector<dsp::Cf> b(n);
    for (int i = 0; i < n; ++i) {
        const double w = i < (int)len ? 0.5 - 0.5 * std::cos(2 * PI * i / (len - 1)) : 0.0;
        b[i] = {(float)((a + i < x.size() ? x[a + i] : 0.f) * w), 0.f};
    }
    dsp::FFT f;
    f.init(n);
    f.forward(b.data());
    double s = 0, sw = 0;
    for (int k = 1; k < n / 2; ++k) {
        const double m = std::sqrt((double)b[k].r * b[k].r + (double)b[k].i * b[k].i), fk = k * fs / n;
        if (fk < 60) continue;
        s += m * fk;
        sw += m;
    }
    return sw > 0 ? s / sw : 0.0;
}
Buf envelope(const Buf& x, double fs) { // 5 ms RMS, one value per ms
    const size_t hop = (size_t)(fs * 0.001), win = (size_t)(fs * 0.005);
    Buf e;
    for (size_t p = 0; p + win < x.size(); p += hop) e.push_back((float)rms(x, p, p + win));
    return e;
}
struct Metrics {
    double lagMs = 0, firstSt = NAN, t30 = 0, dirSt = 0, corrLR = 1;     // A: pluck
    double heldT30 = 0, heldDir = 0;                                      // B1: pluck with HOLD on
    double swellDb = NAN, releaseS = NAN;                                 // B2: ringing chord, HOLD 0..3 s vs none
    double octDb = NAN, vibCents = NAN;                                   // C: sustained sine, Magic 0
};
const double kProbeF = 220.0;
Buf probe(double fs, double sec) {
    Buf x((size_t)(fs * sec), 0.f);
    addNote(x, fs, kProbeF, (size_t)(fs * 0.05), (size_t)(fs * 0.06), 0.5);
    return x;
}
// trail after the probe: first arrival (ms after the pick), t30 (s after the probe ends until 30 dB below the
// peak) and the cascade direction in semitones (pass 3 re pass 1: pitch for small steps, centroid for big ones)
void trail(const Buf& y, double fs, double P, double st, double& lag, double& t30, double& dir, size_t& a, size_t& endS) {
    Buf e = envelope(y, fs);
    const double emax = *std::max_element(e.begin(), e.end());
    size_t first = 0, last = 0;
    for (size_t i = 0; i < e.size(); ++i) if (e[i] > emax * 0.1) { first = i; break; }
    for (size_t i = 0; i < e.size() && i < 3000; ++i) if (e[i] > emax * 0.0316) last = i;
    lag = (double)first - 50.0;
    t30 = std::max(0.0, (last - 110.0) * 0.001);
    a = (size_t)((first + 5) * 0.001 * fs);
    endS = (size_t)((last + 1) * 0.001 * fs);
    const size_t len = (size_t)(std::min(0.08, std::max(0.04, P)) * fs);
    size_t a3 = a + (size_t)(std::min(3 * P, 0.6) * fs);
    if (a3 + len >= endS) a3 = a + (size_t)(std::min(2 * P, 0.6) * fs); // short trail: pass 2
    dir = 0.0;
    if (a3 + len >= endS) return;
    if (std::fabs(st) < 3.0) {
        const double f1 = kProbeF * std::pow(2.0, st / 12);
        const double y1 = tk::pitchAutocorr(y, a, len, fs, f1 * 0.6, f1 * 1.6);
        const double y3 = tk::pitchAutocorr(y, a3, len, fs, f1 * 0.5, f1 * 1.9);
        if (y1 > 0 && y3 > 0) dir = 12 * std::log2(y3 / y1);
    } else {
        dir = 12 * std::log2(centroid(y, a3, len, fs) / centroid(y, a, len, fs));
    }
}
Metrics analyze(PluginCore* c, int p, double fs) {
    Metrics m;
    auto prep = [&]() { c->loadProgram(p); c->setParam(pMix, 1.f); c->reset(); };
    const double st = 24.0 * c->programValue(p, pPitch) - 12.0;
    const double P = kal::totalLagMs(c->programValue(p, pTracking)) * 0.001;
    const bool octOn = std::fabs(2.0 * c->programValue(p, pOctave) - 1.0) > 0.02;
    Buf x = probe(fs, 4.0);
    {   // A: pluck
        prep();
        Buf r;
        Buf y = runMono(c, x, &r);
        size_t a, endS;
        trail(y, fs, P, st, m.lagMs, m.t30, m.dirSt, a, endS);
        if (!octOn) m.firstSt = 12 * std::log2(tk::pitchAutocorr(y, a, (size_t)(0.08 * fs), fs, kProbeF * 0.4, kProbeF * 2.6) / kProbeF);
        m.corrLR = corr(y, r, a, std::max(a + 4800, endS));
    }
    {   // B1: pluck with HOLD on throughout: how long the trails last and where they go
        prep();
        Buf y = runMono(c, x, nullptr, {{0, {pHold, 1.f}}});
        double lag;
        size_t a, endS;
        trail(y, fs, P, st, lag, m.heldT30, m.heldDir, a, endS);
    }
    {   // B2: ringing chord to 3 s; HOLD 0..3 s vs no HOLD: swell of the effect, then its release
        Buf ch((size_t)(fs * 6), 0.f);
        addPower(ch, fs, D2 * 2, (size_t)(fs * 0.05), (size_t)(fs * 2.95), 0.3);
        prep();
        Buf y0 = runMono(c, ch);
        prep();
        Buf y1 = runMono(c, ch, nullptr, {{0, {pHold, 1.f}}, {(size_t)(3.0 * fs), {pHold, 0.f}}});
        const double held = tk::rmsDb(y1, (size_t)(1.5 * fs), (size_t)(3.0 * fs));
        m.swellDb = held - tk::rmsDb(y0, (size_t)(1.5 * fs), (size_t)(3.0 * fs));
        Buf eh = envelope(y1, fs);
        size_t rl = 3000;
        for (size_t i = 3000; i < eh.size(); ++i) if (db(eh[i]) > held - 40) rl = i;
        m.releaseS = (rl - 3000) * 0.001;
    }
    {   // C: sustained sine, Magic 0: octave balance (band energy) and vibrato depth
        prep();
        c->setParam(pMagic, 0.f);
        const double f0 = 196.0, fp = f0 * std::pow(2.0, st / 12);
        Buf ys = runMono(c, sine(fs, f0, 0.25, 3.0));
        if (octOn) {
            const double oc = c->programValue(p, pOctave) > 0.5f ? 2.0 : 0.5;
            m.octDb = bandDb(ys, fp * oc, fs, (size_t)(0.8 * fs)) - bandDb(ys, fp, fs, (size_t)(0.8 * fs));
        } else {
            double lo = 1e9, hi = -1e9;
            for (double t = 0.8; t < 2.9; t += 0.05) {
                const double f = tk::pitchAutocorr(ys, (size_t)(t * fs), (size_t)(0.05 * fs), fs, fp * 0.7, fp * 1.4);
                if (f <= 0) continue;
                lo = std::min(lo, cents(f, fp));
                hi = std::max(hi, cents(f, fp));
            }
            m.vibCents = hi - lo;
        }
    }
    c->loadProgram(p);
    return m;
}
// listening targets turned into numbers. NAN / 0 = not checked.
struct Target {
    double firstSt, lagMin, lagMax, t30Min, t30Max; int dir;
    double heldT30Min; int heldDir; double swellMin, releaseMax, corrMax, octMin, octMax, vibMin;
};
const double N_ = NAN;
const Target kTargets[kPrograms] = {
    // first   lag       trail      dir | HOLD trail dir swell rel | corr  octave      vibrato
    {-0.6, 0, 80,   0.0, 0.40,  0,    0.6, -1, N_, N_,    0.8, N_, N_,   6},  //  0 Star Fall: dark chorus; held: falling trails
    {0.1, 10, 40,   0.0, 0.25,  0,    N_, 0, N_, N_,      0.8, N_, N_,   N_}, //  1 Chorus Wall: tight wide double, no trails
    {0.0, 0, 40,    0.0, 0.25,  0,    N_, 0, N_, N_,      N_, N_, N_,    40}, //  2 Seasick: >= +-20 cents of drift
    {7.0, 0, 25,    0.0, 0.25,  0,    N_, 0, N_, N_,      N_, N_, N_,    N_}, //  3 Fifth Lead: tight in-tune fifth
    {N_, 50, 200,   0.4, 3.0,  +1,    N_, 0, N_, N_,      0.8, -14, -4,  N_}, //  4 Octave Halo: rising octave shimmer
    {7.0, 0, 60,    0.08, 0.8, +1,    N_, 0, N_, N_,      0.8, N_, N_,   N_}, //  5 Pixie Glitch: fast rising chirps
    {N_, 0, 30,     0.04, 2.0,  0,    N_, 0, 6, 3.0,      0.8, N_, N_,   N_}, //  6 Endless Jet: resonant flanger, held jet
    {N_, 0, 120,    0.0, 0.6,   0,    N_, 0, N_, N_,      N_, 2, 10,     N_}, //  7 Doom Wobble: sub louder than the chord
    {2.0, 150, 400, 1.2, 6.0,  +1,    N_, 0, N_, N_,      0.8, N_, N_,   N_}, //  8 Ascension: slow whole-tone staircase
    {N_, 0, 80,     0.6, 5.0,  -1,    N_, 0, 6, 4.0,      0.8, -18, -6,  N_}, //  9 Whale Song: long falling song, held drone
    {-0.3, 0, 60,   0.0, 0.5,   0,    N_, 0, N_, N_,      0.8, N_, N_,   12}, // 10 Low Tide: woozy flat wash
    {N_, 80, 220,   0.15, 2.0, -1,    1.0, -1, N_, N_,    N_, -9, -4,    N_}, // 11 Dread Sink: sinking; held = long, at the edge
    {-1.5, 100, 300, 0.8, 5.0, -1,    N_, 0, N_, N_,      0.8, N_, N_,   N_}, // 12 Melt: chord melts down, >= 4 repeats
    {N_, 0, 120,    0.2, 2.0,  +1,    N_, 0, N_, N_,      0.8, -3, 3,    N_}, // 13 Glass Stair: rising M3 + octave
    {N_, 0, 80,     0.1, 3.0,   0,    N_, 0, 7, 3.0,      N_, -12, -3,   N_}, // 14 Bloom: held = screaming feedback
    {-5.0, 0, 25,   0.0, 0.25,  0,    N_, 0, N_, N_,      N_, N_, N_,    N_}, // 15 Twin Ghost: robotic fourth below
    {0.15, 180, 400, 0.25, 1.5, 0,    N_, 0, N_, N_,      0.85, N_, N_,  10}, // 16 Worn Tape: warbly quarter-second slapback
    {N_, 50, 220,   0.3, 3.0,  +1,    N_, 0, 6, 3.0,      N_, -3, 3,     N_}, // 17 Broken Signal: octave-up runaway
    {N_, 0, 40,     0.0, 0.4,   0,    N_, 0, N_, N_,      0.8, -9, -2,   N_}, // 18 Velvet Ghost: chorus + soft octave up
};

struct Render { Buf L, R, byL, byR, kalL, kalR, wetL; };
Render renderPreset(PluginCore* core, int p, double fs, float mixOverride = -1.f) {
    const DemoSpec& d = kDemo[p];
    Buf x = d.mat == A_RIFF ? matRiff(fs) : d.mat == B_CHORDS ? matChords(fs) : d.mat == C_CHUGS ? matChugs(fs) : matArp(fs);
    Buf pre = d.place == POST_AMP ? amp(x, fs) : x;
    Events ev;
    if (d.hold) { ev.push_back({(size_t)(fs * 5.5), {pHold, 1.f}}); ev.push_back({(size_t)(fs * 7.6), {pHold, 0.f}}); }
    Render r;
    core->loadProgram(p);
    if (mixOverride >= 0) core->setParam(pMix, mixOverride);
    core->reset();
    runSt(core, pre, pre, r.kalL, r.kalR, ev);
    core->loadProgram(p);
    core->setParam(pMix, 1.f);
    core->reset();
    Buf wr;
    runSt(core, pre, pre, r.wetL, wr, ev);
    if (d.place == PRE_AMP) { r.L = amp(r.kalL, fs); r.R = amp(r.kalR, fs); r.byL = r.byR = amp(x, fs); }
    else { r.L = r.kalL; r.R = r.kalR; r.byL = r.byR = pre; }
    core->loadProgram(p);
    return r;
}
} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    const char *shot = "Kaleido_gui.bmp", *demoDir = nullptr;
    for (int i = 1, pos = 0; i < argc; ++i) {
        if (argv[i][0] == '-') { if (std::strcmp(argv[i], "--list") && !std::strchr(argv[i], '=')) ++i; continue; } // the test kit's
        if (pos == 0) shot = argv[i];
        else if (pos == 1) demoDir = argv[i];
        ++pos;
    }
    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    kal::Kaleido* eng = kaleidoEngine(c);
    TK_CHECK(c->numParams() == kNP, "param count changed (persistent IDs!)");
    TK_CHECK(c->numPrograms() == kPrograms, "program count changed: extend kDemo and kTargets");
    const double fs = 48000.0;
    c->prepare(fs, 256);

    // ---- 1. pitch accuracy of the primary voice (clean +-5 cents, LO-FI +-10)
    if (tk::section("pitch", 2)) for (int lofi = 0; lofi <= 1; ++lofi) {
        if (!tk::mine(lofi)) continue;
        cleanCore(c, fs);
        double worst = 0;
        for (double st : {-12.0, -5.0, -2.5, 4.0, 7.0, 12.0}) {
            setup(c);
            c->setParam(pLofi, (float)lofi);
            c->setParam(pPitch, pitchV(st));
            c->reset();
            Buf y = runMono(c, sine(fs, 196.0, 0.25, 1.0));
            const double f = tk::pitchAutocorr(y, (size_t)(0.3 * fs), (size_t)(0.5 * fs), fs, 60, 1000);
            const double e = cents(f, 196.0 * std::pow(2.0, st / 12.0));
            worst = std::max(worst, std::fabs(e));
            TK_CHECK(std::fabs(e) < (lofi ? 10.0 : 5.0), "%s pitch %+.1f st off by %.1f cents", lofi ? "lo-fi" : "clean", st, e);
        }
        std::printf("1. primary pitch accuracy (%s): worst %.2f cents\n", lofi ? "lo-fi" : "clean", worst);
    }

    // ---- 2. octave voice
    if (tk::section("octave")) {
        cleanCore(c, fs);
        struct O { double st, oct, f, tol; } cases[] = {{7, 1.0, 196.0 * std::pow(2.0, 19 / 12.0), 5},
                                                        {-5, -1.0, 196.0 * std::pow(2.0, -17 / 12.0), 8},
                                                        {0, -1.0, 98.0 * std::pow(2.0, 6 / 1200.0), 8}};
        for (const O& o : cases) {
            setup(c);
            c->setParam(pPitch, pitchV(o.st));
            c->setParam(pOctave, (float)(0.5 + o.oct / 2));
            c->reset();
            Buf y = runMono(c, sine(fs, 196.0, 0.25, 2.4));
            const double f = tk::pitchAutocorr(y, (size_t)(0.3 * fs), (size_t)(2.0 * fs), fs, 40, 1000);
            const double e = cents(f, o.f);
            std::printf("2. octave: pitch %+.0f, octave %+.0f -> %.2f Hz (%+.1f cents)\n", o.st, o.oct, f, e);
            TK_CHECK(std::fabs(e) < o.tol, "octave voice off by %.1f cents", e);
        }
    }

    // ---- 3. unison chorus: slightly sharp, moving; no deep static comb with the dry
    if (tk::section("unison")) {
        cleanCore(c, fs);
        setup(c);
        c->setParam(pPitch, 0.5f);
        c->reset();
        Buf y = runMono(c, sine(fs, 196.0, 0.25, 4.5));
        const double f = tk::pitchAutocorr(y, (size_t)(0.5 * fs), (size_t)(4.0 * fs), fs, 60, 1000);
        const double e = cents(f, 196.0);
        setup(c);
        c->setParam(pPitch, 0.5f);
        c->setParam(pMix, 0.5f);
        c->reset();
        Buf n = pink(fs, 4.5, 0.3, 11);
        Buf yo = runMono(c, n);
        double mn = 1e9, mx = -1e9;
        for (double fc = 200; fc <= 5100; fc *= std::pow(2.0, 1.0 / 3.0)) {
            const double d = bandDb(yo, fc, fs, (size_t)(0.5 * fs)) - bandDb(n, fc, fs, (size_t)(0.5 * fs));
            mn = std::min(mn, d);
            mx = std::max(mx, d);
        }
        std::printf("3. unison chorus: mean %+.1f cents; dry+wet 1/3-oct bands %.1f..%.1f dB re input\n", e, mn, mx);
        TK_CHECK(e > 3.0 && e < 9.0, "unison chorus detune %.1f cents", e);
        TK_CHECK(mx - mn < 12.0, "static comb notch (%.1f dB spread)", mx - mn);
    }

    // ---- 4. latency 0, bit-exact dry at MIX 0 (in place and out of place), dry at unity at MIX 50
    if (tk::section("latency")) {
        cleanCore(c, fs);
        TK_CHECK(c->latencySamples() == 0, "latency must be 0");
        for (int prog : {0, 5, 14}) {
            c->loadProgram(prog);
            c->setParam(pOut, 0.5f); // (a gain of exactly 1)
            c->setParam(pMix, 0.f);
            c->reset();
            Buf xl = pink(fs, 1.0, 0.5, 3), xr = pink(fs, 1.0, 0.4, 4);
            Buf ol, orr;
            runSt(c, xl, xr, ol, orr, {}, 300);
            bool exact = true;
            for (size_t i = 0; i < xl.size(); ++i) exact = exact && ol[i] == xl[i] && orr[i] == xr[i];
            // out of place
            c->reset();
            Buf ol2(xl.size()), or2(xl.size());
            for (size_t p = 0; p < xl.size(); p += 512) {
                const int nn = (int)std::min<size_t>(512, xl.size() - p);
                const float* ins[2] = {&xl[p], &xr[p]};
                float* outs[2] = {&ol2[p], &or2[p]};
                c->process(ins, outs, nn);
            }
            for (size_t i = 0; i < xl.size(); ++i) exact = exact && ol2[i] == xl[i] && or2[i] == xr[i];
            TK_CHECK(exact, "MIX 0 is not bit-exact (preset %d)", prog);
        }
        init0(c);
        c->setParam(pOut, 0.5f);
        c->setParam(pPitch, pitchV(7));
        c->setParam(pMix, 0.5f);
        c->reset();
        Buf imp((size_t)fs, 0.f);
        imp[0] = 0.5f;
        Buf y = runMono(c, imp);
        size_t first = 0;
        for (size_t i = 1; i < y.size(); ++i) if (std::fabs(y[i]) > 1e-6) { first = i; break; }
        std::printf("4. latency 0: dry impulse %.4f (in 0.5000), first wet sample at %.2f ms\n", y[0], first * 1000.0 / fs);
        TK_CHECK(std::fabs(y[0] - 0.5f) < 1e-6, "dry impulse not at unity");
        TK_CHECK(first >= (size_t)(kal::kD0Ms * 0.001 * fs) - 2, "wet earlier than D0");
    }

    // ---- 5. mix law (1 kHz, PITCH +7)
    if (tk::section("mixlaw")) {
        cleanCore(c, fs);
        auto meas = [&](float mix, double& dryDb, double& wetDb) {
            setup(c);
            c->setParam(pPitch, pitchV(7));
            c->setParam(pMix, mix);
            c->reset();
            Buf y = runMono(c, sine(fs, 1000.0, 0.25, 1.5));
            Buf s = slice(y, (size_t)(0.5 * fs), (size_t)(1.5 * fs));
            dryDb = tk::toneDb(s, 0, 1000.0, fs) - db(0.25);
            wetDb = tk::toneDb(s, 0, 1000.0 * std::pow(2.0, 7 / 12.0), fs) - db(0.25);
        };
        double d50, w50, d100, w100, d25, w25;
        meas(0.5f, d50, w50);
        meas(1.0f, d100, w100);
        meas(0.25f, d25, w25);
        std::printf("5. mix law: MIX 50 dry %+.2f wet %+.2f | MIX 100 dry %+.1f wet %+.2f | MIX 25 dry %+.2f wet %+.2f dB\n",
                    d50, w50, d100, w100, d25, w25);
        TK_CHECK(std::fabs(d50) < 0.1, "MIX 50 dry %.2f dB", d50);
        TK_CHECK(std::fabs(w50) < 1.5, "MIX 50 wet %.2f dB", w50);
        TK_CHECK(d100 < -40.0, "MIX 100 still has dry (%.1f dB)", d100);
        TK_CHECK(std::fabs(d25) < 0.1 && std::fabs(w25 - w50 + 6.02) < 1.0, "MIX 25 law (dry %.2f, wet %.2f)", d25, w25);
    }

    // ---- 6. octave balance: constant power
    if (tk::section("balance")) {
        cleanCore(c, fs);
        Buf x((size_t)(fs * 2.5), 0.f);
        addNote(x, fs, 146.83, 100, x.size() - 200, 0.5);
        addNote(x, fs, 220.0, 100, x.size() - 200, 0.4);
        double ref = 0, worst = 0;
        for (float ov : {0.5f, 0.75f, 0.875f, 1.0f, 0.25f, 0.0f}) {
            setup(c);
            c->setParam(pPitch, pitchV(-5));
            c->setParam(pOctave, ov);
            c->reset();
            Buf y = runMono(c, x);
            const double l = db(rms(y, (size_t)(0.5 * fs), (size_t)(2.0 * fs)));
            if (ov == 0.5f) ref = l;
            else worst = std::max(worst, std::fabs(l - ref));
        }
        std::printf("6. octave balance: worst level change %.2f dB vs octave off\n", worst);
        TK_CHECK(worst < 1.5, "octave balance not constant power (%.2f dB)", worst);
    }

    // ---- 7. feedback stability: MAGIC 1 + HOLD, bursts, then random automation of everything
    if (tk::section("stability")) {
        cleanCore(c, fs);
        double worstOver = -1e9, worstLoop = 0;
        bool finite = true;
        for (int lofi = 0; lofi <= 1; ++lofi) {
            init0(c);
            c->setParam(pMagic, 1.f);
            c->setParam(pHold, 1.f);
            c->setParam(pLofi, (float)lofi);
            c->setParam(pStereo, 1.f);
            c->setParam(pMix, 1.f);
            c->reset();
            eng->loopPeak = 0;
            Buf x = pink(fs, 20.0, 1.0, 21 + lofi);
            const double pk = tk::peakAbs(x);
            for (size_t i = 0; i < x.size(); ++i) {
                const double t = std::fmod(i / fs, 2.0);
                x[i] = t < 0.5 ? (float)(x[i] * 0.5 / pk) : 0.f;
            }
            Buf r;
            Buf y = runMono(c, x, &r);
            finite = finite && tk::allFinite(y) && tk::allFinite(r);
            worstOver = std::max(worstOver, std::max(tk::peakAbs(y), tk::peakAbs(r)) - 0.5 - 0.8);
            worstLoop = std::max(worstLoop, eng->loopPeak);
        }
        // random automation of every parameter (Output fixed) every 50 ms, 60 s. Without HOLD and below
        // unity loop gain the wet ceiling is relaxed (knee 0.9, limit 1.4), so the bound here is dry + 1.4.
        std::mt19937 rng(5);
        std::uniform_real_distribution<float> u(0, 1);
        init0(c);
        c->reset();
        eng->loopPeak = 0;
        Buf x = pink(fs, 60.0, 1.0, 9);
        const double pk = tk::peakAbs(x);
        for (size_t i = 0; i < x.size(); ++i) x[i] = std::fmod(i / fs, 2.0) < 0.5 ? (float)(x[i] * 0.5 / pk) : 0.f;
        Events ev;
        for (size_t p = 0; p < x.size(); p += (size_t)(0.05 * fs)) {
            const int k = (int)(rng() % (kNP - 1));
            const int q = k < pOut ? k : k + 1;
            ev.push_back({p, {q, u(rng)}});
        }
        Buf r;
        Buf y = runMono(c, x, &r, ev, 128);
        finite = finite && tk::allFinite(y) && tk::allFinite(r);
        const double autoOver = std::max(tk::peakAbs(y), tk::peakAbs(r)) - 0.5 - 1.4;
        const double autoLoop = eng->loopPeak;
        std::printf("7. stability: finite %s, HOLD peak over (dry + 0.8) %+.3f, automation peak over (dry + 1.4) %+.3f, "
                    "loop peak %.3f / %.3f, NaN resets %d\n", finite ? "yes" : "NO", worstOver, autoOver, worstLoop, autoLoop, eng->resets);
        TK_CHECK(finite, "non-finite output");
        TK_CHECK(worstOver <= 1e-3, "output above dry peak + wet ceiling (HOLD)");
        TK_CHECK(autoOver <= 1e-3, "output above dry peak + wet ceiling (automation)");
        TK_CHECK(worstLoop <= 0.5 + 1e-6, "loop peak %.3f under HOLD", worstLoop);
        TK_CHECK(autoLoop <= 0.5 + 1e-6, "loop peak %.3f", autoLoop);
        TK_CHECK(eng->resets == 0, "NaN recovery triggered %d times", eng->resets);
    }

    // ---- 8. self-oscillation in silence; release decays
    if (tk::section("selfosc")) {
        cleanCore(c, fs);
        init0(c);
        c->setParam(pMagic, 1.f);
        c->setParam(pHold, 1.f);
        c->setParam(pTracking, 0.5f);
        c->setParam(pMix, 1.f);
        c->reset();
        Buf x((size_t)(fs * 64), 0.f);
        Buf b = pink(fs, 1.0, 1.0, 31);
        const double pk = tk::peakAbs(b);
        for (size_t i = 0; i < b.size(); ++i) x[i] = (float)(b[i] * 0.5 / pk);
        const size_t rel = (size_t)(fs * 61);
        Buf y = runMono(c, x, nullptr, {{rel, {pHold, 0.f}}});
        double settle = -1e9;
        for (size_t s0 = (size_t)(fs * 4); s0 + (size_t)(fs * 0.5) < rel; s0 += (size_t)(fs * 0.5))
            settle = std::max(settle, tk::rmsDb(y, s0, s0 + (size_t)(fs * 0.5)));
        const double during = tk::rmsDb(y, (size_t)(fs * 1.5), (size_t)(fs * 3.0));
        size_t dec = 0;
        for (size_t s0 = rel; s0 + (size_t)(fs * 0.05) < y.size(); s0 += (size_t)(fs * 0.05))
            if (tk::rmsDb(y, s0, s0 + (size_t)(fs * 0.05)) > -60.0) dec = s0 - rel;
        std::printf("8. self-oscillation: %.1f dBFS right after playing, settles at <= %.1f dBFS in silence (4..61 s), "
                    "release to -60 dBFS in %.2f s\n", during, settle, dec / fs);
        TK_CHECK(tk::allFinite(y), "non-finite self-oscillation");
        TK_CHECK(settle <= -21.0, "self-oscillation in silence too loud (%.1f dBFS)", settle);
        TK_CHECK(settle > -60.0, "held MAGIC at full does not self-oscillate");
        TK_CHECK(dec < (size_t)(fs * 8), "release did not decay within 8 s");
    }

    // ---- 9. release decay (no hold)
    if (tk::section("release")) {
        cleanCore(c, fs);
        init0(c);
        c->setParam(pMagic, 0.5f);
        c->setParam(pTracking, 0.5f);
        c->setParam(pMix, 1.f);
        c->reset();
        Buf x((size_t)(fs * 4), 0.f);
        Buf b = pink(fs, 0.2, 0.5, 41);
        std::copy(b.begin(), b.end(), x.begin());
        Buf y = runMono(c, x);
        const double ref = db(rms(x, 0, b.size()));
        size_t last = 0;
        for (size_t s0 = b.size(); s0 + 480 < y.size(); s0 += 480)
            if (tk::rmsDb(y, s0, s0 + 480) > ref - 60.0) last = s0 + 480;
        std::printf("9. release decay (MAGIC 50, TRACK 50): tail -60 dB after %.2f s\n", (last - b.size()) / fs);
        TK_CHECK(last - b.size() < (size_t)(2.0 * fs), "tail too long");
    }

    // ---- 10. cascade direction: repeats climb with PITCH up, fall with PITCH down
    if (tk::section("cascade")) for (double st : {4.0, -5.0}) {
        cleanCore(c, fs);
        setup(c);
        c->setParam(pPitch, pitchV(st));
        c->setParam(pTracking, 0.1f);
        c->setParam(pMagic, 0.2f);
        c->setParam(pHold, 1.f);
        c->reset();
        Buf x((size_t)(fs * 1.6), 0.f);
        for (size_t i = 0; i < (size_t)(0.08 * fs); ++i)
            x[i] = (float)(0.4 * std::sin(2 * PI * 440.0 * i / fs) * std::min(1.0, std::min(i, (size_t)(0.08 * fs) - i) / 96.0));
        Buf y = runMono(c, x);
        const double period = kal::totalLagMs(0.1) * 0.001;
        double fr[4];
        std::printf("10. cascade %+.0f st (pass %.0f ms):", st, period * 1000);
        for (int k = 1; k <= 3; ++k) {
            // the strongest 60 ms window inside pass k
            size_t best = 0;
            double be = -1e9;
            for (double t = (k - 0.5) * period; t < (k + 0.5) * period; t += 0.005) {
                const double e = tk::rmsDb(y, (size_t)(t * fs), (size_t)((t + 0.04) * fs));
                if (e > be) { be = e; best = (size_t)(t * fs); }
            }
            fr[k] = tk::peakFreq(y, best, (size_t)(0.04 * fs), fs, 100, 4000);
            std::printf("  #%d %.0f Hz (%+.2f st)", k, fr[k], 12 * std::log2(fr[k] / 440.0));
        }
        std::printf("\n");
        for (int k = 1; k <= 3; ++k) {
            const double steps = 12 * std::log2(fr[k] / 440.0);
            TK_CHECK(std::fabs(steps - k * st) < 0.4 * k + 0.1, "repeat %d at %+.2f st, expected %+.1f", k, steps, k * st);
        }
    }

    // ---- 11. click-free automation
    if (tk::section("automation")) {
        cleanCore(c, fs);
        auto staticWorst = [&](const Buf& x) {
            double w = 0;
            for (float pv : {0.f, 1.f})
                for (float ov : {0.f, 0.5f, 1.f})
                for (float hv : {0.f, 1.f}) {
                    init0(c);
                    c->setParam(pPitch, pv);
                    c->setParam(pOctave, ov);
                    c->setParam(pHold, hv);
                    c->setParam(pTone, 1.f);
                    c->setParam(pTracking, 1.f);
                    c->setParam(pMix, 0.5f);
                    c->reset();
                    Buf y = runMono(c, x);
                    w = std::max(w, tk::maxStep(y, (size_t)(0.5 * fs)));
                }
            return w;
        };
        auto automated = [&](const Buf& x) {
            Events ev;
            const size_t N = x.size();
            for (size_t p = 0; p < N; p += 64) {
                const double t = (double)p / N;
                ev.push_back({p, {pPitch, (float)t}});
                ev.push_back({p, {pTracking, (float)t}});
                ev.push_back({p, {pOctave, (float)t}});
                ev.push_back({p, {pMix, (float)(0.5 + 0.5 * std::sin(2 * PI * t * 3))}});
                ev.push_back({p, {pTone, (float)(0.5 + 0.5 * std::cos(2 * PI * t * 2))}});
            }
            for (size_t p = (size_t)(0.25 * fs), k = 0; p < N; p += (size_t)(0.5 * fs), ++k) {
                ev.push_back({p, {pLofi, (float)(k & 1)}});
                ev.push_back({p + 4000, {pStereo, (float)((k >> 1) & 1)}});
                ev.push_back({p + 9000, {pHold, (float)((k + 1) & 1)}});
            }
            std::stable_sort(ev.begin(), ev.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            init0(c);
            c->setParam(pMix, 0.5f);
            c->reset();
            Buf y = runMono(c, x, nullptr, ev);
            size_t at = 0;
            double mx = 0;
            for (size_t i = (size_t)(0.1 * fs) + 1; i < y.size(); ++i)
                if (std::fabs(y[i] - y[i - 1]) > mx) { mx = std::fabs(y[i] - y[i - 1]); at = i; }
            std::printf("    (largest step %.4f at %.3f s)\n", mx, at / fs);
            return tk::maxStep(y, (size_t)(0.1 * fs));
        };
        Buf s = sine(fs, 100.0, 0.25, 4.5);
        const double st1 = staticWorst(s), au1 = automated(s);
        Buf pc((size_t)(fs * 4.5), 0.f);
        addPower(pc, fs, D2, 100, pc.size() - 200, 0.33);
        for (size_t i = 0; i < pc.size(); ++i) pc[i] *= (float)std::exp(1.1 * i / fs); // keep it ringing
        const double st2 = staticWorst(pc), au2 = automated(pc);
        std::printf("11. automation: sine max step %.4f (static worst %.4f) | power chord %.4f (static %.4f)\n", au1, st1, au2, st2);
        TK_CHECK(au1 <= st1 + 0.01, "click on automation (sine)");
        TK_CHECK(au2 <= 2.0 * st2, "click on automation (power chord)");
    }

    // ---- 12. stereo
    if (tk::section("stereo")) {
        cleanCore(c, fs);
        Buf n = pink(fs, 4.0, 0.4, 51);
        auto runW = [&](bool wide, Buf& r) {
            setup(c);
            c->setParam(pPitch, pitchV(-0.6));
            c->setParam(pWarble, 0.25f);
            c->setParam(pStereo, wide ? 1.f : 0.f);
            c->reset();
            return runMono(c, n, &r);
        };
        Buf wr, mr;
        Buf wl = runW(true, wr), ml = runW(false, mr);
        const size_t a = (size_t)(0.5 * fs), e = n.size();
        const double cc = corr(wl, wr, a, e);
        Buf sum(n.size());
        for (size_t i = 0; i < n.size(); ++i) sum[i] = 0.5f * (wl[i] + wr[i]);
        const double lvl = db(rms(sum, a, e)) - db(rms(ml, a, e));
        double worstBand = 0;
        for (double fc = 100; fc <= 8000; fc *= std::pow(2.0, 1.0 / 3.0))
            worstBand = std::min(worstBand, bandDb(sum, fc, fs, a) - bandDb(ml, fc, fs, a));
        bool monoEq = true;
        for (size_t i = 0; i < n.size(); ++i) monoEq = monoEq && ml[i] == mr[i];
        // MONO with a stereo input: wet identical, dry stays stereo
        setup(c); //
        c->setParam(pMix, 0.5f);
        c->reset();
        Buf xl = pink(fs, 1.0, 0.3, 61), xr = pink(fs, 1.0, 0.3, 62), ol, orr;
        runSt(c, xl, xr, ol, orr);
        double wetDiff = 0;
        for (size_t i = 0; i < xl.size(); ++i) wetDiff = std::max(wetDiff, (double)std::fabs((ol[i] - xl[i]) - (orr[i] - xr[i])));
        std::printf("12. stereo: WIDE L/R correlation %.2f, mono sum %+.2f dB vs MONO, worst band %+.1f dB; MONO L==R %s, "
                    "stereo dry kept (wet L-R diff %.1g)\n", cc, lvl, worstBand, monoEq ? "yes" : "NO", wetDiff);
        TK_CHECK(cc < 0.9, "WIDE not decorrelated");
        TK_CHECK(std::fabs(lvl) < 1.5, "WIDE mono sum level %.2f dB", lvl);
        TK_CHECK(worstBand > -6.0, "WIDE mono sum notch %.1f dB", worstBand);
        TK_CHECK(monoEq, "MONO wet differs between L and R");
        TK_CHECK(wetDiff < 1e-6, "MONO wet not identical for stereo input");
    }

    // ---- 13. every control audible
    if (tk::section("controls")) {
        cleanCore(c, fs);
        Buf x((size_t)(fs * 3), 0.f);
        addPower(x, fs, D2, 100, (size_t)(fs * 1.4), 0.33);
        addPower(x, fs, G2, (size_t)(fs * 1.5), (size_t)(fs * 1.4), 0.33);
        const double ref = rms(x);
        double weakest = 1e9;
        int weakP = -1;
        for (int p = 0; p < kNP; ++p) {
            Buf y[2];
            for (int k = 0; k < 2; ++k) {
                init0(c);
                if (p == pHold) c->setParam(pMagic, 0.f);
                if (p == pMagic) c->setParam(pHold, 0.f);
                c->setParam(p, (float)k);
                c->reset();
                y[k] = runMono(c, x);
            }
            double d = 0;
            for (size_t i = 0; i < x.size(); ++i) d += (double)(y[0][i] - y[1][i]) * (y[0][i] - y[1][i]);
            const double rel = db(std::sqrt(d / x.size())) - db(ref);
            if (rel < weakest) { weakest = rel; weakP = p; }
            TK_CHECK(rel >= -26.0, "%s barely audible (%.1f dB)", c->info(p).name, rel);
        }
        std::printf("13. every control audible: weakest is %s at %.1f dB re input\n", c->info(weakP).name, weakest);
    }

    // ---- 14. LO-FI does what it says
    if (tk::section("lofi")) {
        cleanCore(c, fs);
        Buf xa = pink(fs, 3.0, 0.3, 71); // broadband material
        double hi[2], lo[2], b16[2];
        for (int lf = 0; lf <= 1; ++lf) {
            setup(c);
            c->setParam(pLofi, (float)lf);
            c->setParam(pPitch, pitchV(4));
            c->reset();
            Buf y = runMono(c, xa);
            hi[lf] = hpRmsDb(y, 12000, fs, (size_t)(0.5 * fs));
            b16[lf] = bandDb(y, 16000, fs, (size_t)(0.5 * fs));
            lo[lf] = db(rms(y, (size_t)(0.5 * fs)));
        }
        setup(c);
        c->setParam(pLofi, 1.f);
        c->setParam(pMagic, 0.6f);
        c->reset();
        Buf z((size_t)(fs * 2), 0.f);
        Buf yz = runMono(c, z);
        bool zero = true;
        for (float v : yz) zero = zero && v == 0.f;
        std::printf("14. lo-fi: energy above 12 kHz %.1f dB, 16 kHz band %.1f dB re clean (overall %+.1f dB); silence stays 0: %s\n",
                    hi[1] - hi[0], b16[1] - b16[0], lo[1] - lo[0], zero ? "yes" : "NO");
        TK_CHECK(hi[1] - hi[0] <= -12.0, "lo-fi not band-limited (%.1f dB above 12 kHz)", hi[1] - hi[0]);
        TK_CHECK(b16[1] - b16[0] <= -24.0, "lo-fi not band-limited (%.1f dB at 16 kHz)", b16[1] - b16[0]);
        TK_CHECK(zero, "silence through lo-fi is not exactly 0");
    }

    // ---- 15. sample rates
    if (tk::section("rates", 3)) for (int ri = 0; ri < 3; ++ri) {
        if (!tk::mine(ri)) continue;
        const double r = ri == 0 ? 44100.0 : ri == 1 ? 96000.0 : 192000.0;
        c->prepare(r, 512);
        const size_t want = r == 44100.0 ? 32768 : r == 96000.0 ? 65536 : 131072;
        setup(c);
        c->setParam(pPitch, pitchV(7));
        c->reset();
        const size_t ring = eng->ringSize();
        Buf y = runMono(c, sine(r, 196.0, 0.25, 1.0), nullptr, {}, 512);
        const double f = tk::pitchAutocorr(y, (size_t)(0.3 * r), (size_t)(0.5 * r), r, 60, 1000);
        const double e = cents(f, 196.0 * std::pow(2.0, 7 / 12.0));
        std::printf("15. %.0f Hz: +7 st %+.2f cents, ring %zu\n", r, e, ring);
        TK_CHECK(std::fabs(e) < 5.0, "pitch off at %.0f Hz", r);
        TK_CHECK(ring == want && eng->ringSize() == ring, "ring size %zu at %.0f Hz", ring, r);
        // stability + release at this rate: MAGIC 1 + HOLD, a noise burst, 6 s held, then released
        for (int lofi = 0; lofi <= 1; ++lofi) {
            init0(c);
            c->setParam(pMagic, 1.f);
            c->setParam(pHold, 1.f);
            c->setParam(pLofi, (float)lofi);
            c->setParam(pTracking, 0.5f);
            c->setParam(pMix, 1.f);
            c->reset();
            eng->loopPeak = 0;
            const int res0 = eng->resets;
            Buf x((size_t)(r * 14), 0.f);
            Buf b = pink(r, 0.5, 1.0, 81);
            const double pk = tk::peakAbs(b);
            for (size_t i = 0; i < b.size(); ++i) x[i] = (float)(b[i] * 0.5 / pk);
            const size_t rel = (size_t)(r * 6);
            Buf rr;
            Buf y = runMono(c, x, &rr, {{rel, {pHold, 0.f}}}, 512);
            size_t dec = 0;
            for (size_t s0 = rel; s0 + (size_t)(r * 0.05) < y.size(); s0 += (size_t)(r * 0.05))
                if (tk::rmsDb(y, s0, s0 + (size_t)(r * 0.05)) > -60.0) dec = s0 - rel;
            const double peak = std::max(tk::peakAbs(y), tk::peakAbs(rr));
            std::printf("    %.0f Hz %s: HOLD peak %.3f, loop peak %.3f, release to -60 dBFS in %.2f s\n", r,
                        lofi ? "lo-fi" : "clean", peak, eng->loopPeak, dec / r);
            TK_CHECK(tk::allFinite(y) && tk::allFinite(rr), "non-finite at %.0f Hz", r);
            TK_CHECK(peak <= 0.8 + 1e-3 && eng->loopPeak <= 0.5 + 1e-6, "HOLD level at %.0f Hz", r);
            TK_CHECK(eng->resets == res0, "NaN recovery at %.0f Hz", r);
            TK_CHECK(dec < (size_t)(r * 8), "release did not decay within 8 s at %.0f Hz", r);
        }
    }

    // ---- 23. low notes at tight TRACKING (baritone / drop tunings): the grain floor follows the input period
    if (tk::section("lownotes", 36)) {
        cleanCore(c, fs);
        int item = 0;
        auto held = [&](double f0, double sec) { // 6 harmonics, sustained
            Buf x((size_t)(fs * sec));
            for (size_t i = 0; i < x.size(); ++i) {
                double v = 0;
                for (int h = 1; h <= 6; ++h) v += std::sin(2 * PI * f0 * h * i / fs + h) / h;
                x[i] = (float)(0.2 * v);
            }
            return x;
        };
        // share of the energy (15 Hz .. 5 kHz) within +-1.5 % of the harmonics of fo, dB
        auto onTarget = [&](const Buf& y, size_t a, size_t len, double fo) {
            int n = 1;
            while ((size_t)n < len) n <<= 1;
            std::vector<dsp::Cf> b(n);
            for (int i = 0; i < n; ++i) {
                const double w = i < (int)len ? 0.5 - 0.5 * std::cos(2 * PI * i / (len - 1)) : 0.0;
                b[i] = {(float)(y[a + std::min((size_t)i, len - 1)] * w), 0.f};
            }
            dsp::FFT f;
            f.init(n);
            f.forward(b.data());
            double on = 0, tot = 0;
            for (int k = 1; k < n / 2; ++k) {
                const double fk = k * fs / n;
                if (fk < 15 || fk > 5000) continue;
                const double e = (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
                tot += e;
                const double hn = std::max(1.0, std::round(fk / fo));
                if (std::fabs(fk - hn * fo) < 0.015 * hn * fo) on += e;
            }
            return 10 * std::log10(on / (tot + 1e-30) + 1e-30);
        };
        struct V { double st, oct; } voices[] = {{7, 0}, {-5, 0}, {12, 0}, {-12, 0}, {0, -1}};
        const double notes[3] = {61.74, D2, G2}; // B1, D2, G2
        double worst = 0;
        std::string at;
        for (double tr : {0.9, 1.0})
            for (const V& v : voices)
                for (double f0 : notes) {
                    if (!tk::mine(item++)) continue;
                    setup(c);
                    c->setParam(pPitch, pitchV(v.st));
                    c->setParam(pOctave, (float)(0.5 + 0.5 * v.oct));
                    c->setParam(pTracking, (float)tr);
                    c->reset();
                    Buf y = runMono(c, held(f0, 3.0));
                    const double fo = f0 * std::pow(2.0, v.st / 12.0) * (v.oct < 0 ? 0.5 : 1.0);
                    const double d = onTarget(y, (size_t)(1.0 * fs), (size_t)(1.8 * fs), fo);
                    if (d < worst) {
                        worst = d;
                        char s[96];
                        std::snprintf(s, sizeof s, "%+.0f st%s on %.1f Hz, TRACK %.1f", v.st, v.oct < 0 ? " octave down" : "", f0, tr);
                        at = s;
                    }
                    TK_CHECK(d >= -1.0, "%+.0f st (oct %+.0f) on %.1f Hz at TRACK %.1f: %.1f dB on target", v.st, v.oct, f0, tr, d);
                }
        // the shipped tight presets on the low strings
        double presetWorst = 0;
        for (int p : {3, 15})
            for (double f0 : notes) {
                if (!tk::mine(item++)) continue;
                c->loadProgram(p);
                c->setParam(pMix, 1.f);
                c->reset();
                Buf y = runMono(c, held(f0, 3.0));
                const double d = onTarget(y, (size_t)(1.0 * fs), (size_t)(1.8 * fs), f0 * std::pow(2.0, (24.0 * c->programValue(p, pPitch) - 12.0) / 12.0));
                presetWorst = std::min(presetWorst, d);
                TK_CHECK(d >= -1.0, "%s on %.1f Hz: %.1f dB on target", c->programName(p), f0, d);
            }
        std::printf("23. low notes (B1/D2/G2, +7 -5 +-12 octave down, TRACK 0.9/1.0): worst %.2f dB on target (%s); "
                    "Fifth Lead / Twin Ghost worst %.2f dB\n", worst, at.c_str(), presetWorst);
        init0(c);
    }

    // ---- 24. TRACKING jumps re-seat (crossfade) instead of swooping the pitch
    if (tk::section("reseat")) {
        cleanCore(c, fs);
        Buf x = sine(fs, 220.0, 0.25, 3.5);
        double worst = 0;
        for (auto ab : {std::make_pair(0.f, 1.f), std::make_pair(1.f, 0.f), std::make_pair(0.1f, 0.9f),
                        std::make_pair(0.5f, 0.6f), std::make_pair(0.6f, 0.7f)}) {
            setup(c);
            c->setParam(pTracking, ab.first);
            c->reset();
            const int rs0 = eng->reseats;
            Buf y = runMono(c, x, nullptr, {{(size_t)(2.0 * fs), {pTracking, ab.second}}});
            double w = 0;
            for (double t = 2.0; t < 3.0; t += 0.025) {
                const double f = tk::pitchAutocorr(y, (size_t)(t * fs), (size_t)(0.04 * fs), fs, 100, 500);
                if (f > 0) w = std::max(w, std::fabs(cents(f, 220.0)));
            }
            const double maxStep = tk::maxStep(y, (size_t)(1.9 * fs));
            std::printf("24. TRACK %.1f -> %.1f: worst pitch %.0f cents, re-seats %d, max step %.4f\n", ab.first, ab.second, w,
                        eng->reseats - rs0, maxStep);
            worst = std::max(worst, w);
            TK_CHECK(w < 100.0, "TRACK %.1f -> %.1f swoops %.0f cents", ab.first, ab.second, w);
            TK_CHECK(maxStep < 0.02, "TRACK %.1f -> %.1f clicks (%.4f)", ab.first, ab.second, maxStep);
            if (std::fabs(ab.second - ab.first) > 0.5f) TK_CHECK(eng->reseats > rs0, "no re-seat on a big TRACK jump");
        }
        init0(c);
    }

    // ---- 25. the top of MAGIC (knob only): long trails, but they always end
    if (tk::section("magictop")) {
        cleanCore(c, fs);
        auto t60 = [&](const Buf& y, size_t from) { // s after `from` until 60 dB below the level just before it
            const size_t hop = (size_t)(0.01 * fs);
            double ref = 0;
            for (size_t s0 = from - 30 * hop; s0 < from; s0 += hop) ref = std::max(ref, rms(y, s0, s0 + hop));
            size_t last = from;
            for (size_t s0 = from; s0 + hop < y.size(); s0 += hop) if (rms(y, s0, s0 + hop) > ref * 1e-3) last = s0;
            return (last - from) / fs;
        };
        setup(c);
        c->setParam(pMagic, 1.f);
        c->setParam(pTracking, 0.6f);
        c->reset();
        Buf x((size_t)(fs * 30), 0.f);
        addNote(x, fs, A3, 0, (size_t)(fs * 0.5), 0.5);
        Buf y = runMono(c, x);
        const double tA = t60(y, (size_t)(0.5 * fs));
        // loose TRACKING + noise: the longest trails; still clearly decaying
        double worstDrop = 1e9;
        for (int lf = 0; lf <= 1; ++lf)
            for (double st : {0.0, -1.0, 0.3}) {
                setup(c);
                c->setParam(pMagic, 1.f);
                c->setParam(pTracking, 0.1f);
                c->setParam(pLofi, (float)lf);
                c->setParam(pWarble, 0.3f);
                c->setParam(pStereo, 1.f);
                c->setParam(pPitch, pitchV(st));
                c->reset();
                Buf z((size_t)(fs * 22), 0.f);
                Buf b = pink(fs, 0.5, 0.5, 91);
                std::copy(b.begin(), b.end(), z.begin());
                Buf yz = runMono(c, z);
                const double drop = tk::rmsDb(yz, (size_t)(6 * fs), (size_t)(8 * fs)) - tk::rmsDb(yz, (size_t)(20 * fs), (size_t)(22 * fs));
                worstDrop = std::min(worstDrop, drop);
            }
        std::printf("25. MAGIC 100 (no HOLD): T60 %.2f s at unison, TRACK 0.6; loose TRACK trails fall >= %.1f dB from 7 s to 21 s\n",
                    tA, worstDrop);
        TK_CHECK(tA >= 2.5 && tA < 20.0, "MAGIC 100 trail T60 %.2f s", tA);
        TK_CHECK(worstDrop >= 20.0, "MAGIC 100 trail not decaying (%.1f dB)", worstDrop);
        init0(c);
    }

    // ---- 26. reported tail covers the longest knob-only trail (octave voice landing on unison)
    if (tk::section("tail")) {
        cleanCore(c, fs);
        init0(c);
        c->setParam(pPitch, pitchV(-12));
        c->setParam(pOctave, 1.f);
        c->setParam(pMagic, 1.f);
        c->setParam(pTracking, 0.f);
        c->setParam(pLofi, 0.f);
        c->setParam(pStereo, 0.f);
        c->setParam(pWarble, 0.f);
        c->setParam(pMix, 1.f);
        c->reset();
        Buf x((size_t)(fs * 45), 0.f);
        Buf b = pink(fs, 0.5, 0.5, 95);
        std::copy(b.begin(), b.end(), x.begin());
        Buf y = runMono(c, x);
        const double ref = tk::peakAbs(y, 0, (size_t)(fs * 1.0));
        size_t last = 0;
        for (size_t s0 = b.size(); s0 + 480 < y.size(); s0 += 480)
            if (tk::peakAbs(y, s0, s0 + 480) > ref * 1e-3) last = s0 + 480;
        const double tail = c->tailSamples() / fs, measured = (last - b.size()) / fs;
        std::printf("26. tail: octave-on-unison MAGIC 100 trail -60 dB after %.2f s, reported %.2f s\n", measured, tail);
        TK_CHECK(measured <= tail, "tail under-reported (%.2f s measured, %.2f s reported)", measured, tail);
        init0(c);
    }

    // ---- 16. NaN / Inf / huge input
    if (tk::section("hostile")) {
        cleanCore(c, fs);
        c->loadProgram(5);
        c->reset();
        Buf x((size_t)(fs * 2), 0.f);
        addNote(x, fs, 196.0, 100, x.size() - 200, 0.5);
        x[(size_t)fs / 2] = std::nanf("");
        x[(size_t)fs / 2 + 50] = INFINITY;
        for (size_t i = (size_t)fs; i < (size_t)fs + 32; ++i) x[i] = 1e30f;
        Buf r;
        Buf y = runMono(c, x, &r);
        // wet back within 100 ms of the NaN: compare with a clean run
        Buf x2 = x;
        x2[(size_t)fs / 2] = 0.f;
        x2[(size_t)fs / 2 + 50] = 0.f;
        c->reset();
        Buf y2 = runMono(c, x2);
        const size_t a = (size_t)(fs * 0.6), b = (size_t)(fs * 0.9);
        double d = 0;
        for (size_t i = a; i < b; ++i) d = std::max(d, (double)std::fabs(y[i] - y2[i]));
        bool fin = true;
        for (size_t i = 0; i < y.size(); ++i)
            if (i < (size_t)fs || i >= (size_t)fs + 32) fin = fin && std::isfinite(y[i]) && std::isfinite(r[i]);
        const double after = tk::rmsDb(y, (size_t)(1.3 * fs), (size_t)(1.9 * fs)) - tk::rmsDb(x, (size_t)(1.3 * fs), (size_t)(1.9 * fs));
        std::printf("16. NaN/Inf/huge input: finite %s, wet identical 100 ms after NaN (max diff %.1g), level after huge %+.1f dB\n",
                    fin ? "yes" : "NO", d, after);
        TK_CHECK(fin, "non-finite output");
        TK_CHECK(d < 1e-6, "wet disturbed after a NaN input sample");
        TK_CHECK(after > -6.0 && tk::allFinite(slice(y, (size_t)(fs * 1.1), y.size())), "no recovery after huge input");

        // internal NaN (a poisoned filter state): one reset, output stays finite, gains kept, wet back within 100 ms
        c->loadProgram(5);
        c->reset();
        Buf xn((size_t)(fs * 1.5), 0.f);
        addNote(xn, fs, 196.0, 100, xn.size() - 200, 0.5);
        const size_t cut = (size_t)(fs * 0.5);
        const int res0 = eng->resets;
        Buf ya = runMono(c, slice(xn, 0, cut));
        eng->poisonForTest();
        Buf yb = runMono(c, slice(xn, cut, xn.size()));
        const int resetsDone = eng->resets - res0;
        c->reset();
        Buf yc = runMono(c, xn);
        const double back = tk::rmsDb(yb, (size_t)(0.1 * fs), (size_t)(0.6 * fs)) - tk::rmsDb(yc, cut + (size_t)(0.1 * fs), cut + (size_t)(0.6 * fs));
        std::printf("16b. internal NaN: resets %d, finite %s, level 100..600 ms after %+.1f dB re a clean run\n", resetsDone,
                    tk::allFinite(yb) ? "yes" : "NO", back);
        TK_CHECK(resetsDone == 1, "internal NaN: %d resets", resetsDone);
        TK_CHECK(tk::allFinite(ya) && tk::allFinite(yb), "internal NaN: non-finite output");
        TK_CHECK(std::fabs(back) < 3.0, "internal NaN: level %+.1f dB after recovery", back);
    }

    // ---- 17. silence after a note
    if (tk::section("silence", 2)) for (int lf = 0; lf <= 1; ++lf) {
        if (!tk::mine(lf)) continue;
        cleanCore(c, fs);
        c->setParam(pMagic, 0.5f);
        c->setParam(pLofi, (float)lf);
        c->reset();
        Buf x((size_t)(fs * 21), 0.f);
        addNote(x, fs, 146.83, 100, (size_t)(fs * 0.8), 0.5);
        Buf r;
        Buf y = runMono(c, x, &r);
        const double pk = std::max((double)tk::peakAbs(y, (size_t)(fs * 20)), (double)tk::peakAbs(r, (size_t)(fs * 20)));
        std::printf("17. silence (%s): peak in the last second %.3g\n", lf ? "lo-fi" : "clean", pk);
        if (lf) TK_CHECK(pk == 0.0, "lo-fi silence not exactly 0 (%.3g)", pk);
        else TK_CHECK(pk < 1e-9, "clean silence %.3g", pk);
    }

    // ---- 18 + 22. presets: levels, analysis, demo renders
    if (tk::section("presets", kPrograms)) {
        cleanCore(c, fs);
        // default: next to the tests folder, build/out/Kaleido/demos (like the other plugins)
        std::string defDir = "demos";
        {
            const std::string exe = argv[0];
            const size_t sl = exe.find_last_of("/\\");
            if (sl != std::string::npos) defDir = exe.substr(0, sl) + "/../demos";
        }
        const char* dir = demoDir ? demoDir : defDir.c_str();
        std::printf("18/22. presets on their demo material (8 s renders in %s)\n", dir);
        for (int p = 0; p < c->numPrograms(); ++p) {
            if (!tk::mine(p)) continue;
            Render r = renderPreset(c, p, fs);
            const size_t E = (size_t)(fs * 5.4);
            const double lvl = db(rms(r.L, 0, r.L.size())) - db(rms(r.byL, 0, r.byL.size()));
            const double pk = db(std::max(tk::peakAbs(r.L), tk::peakAbs(r.R)));
            const DemoSpec& d = kDemo[p];
            Buf x = d.mat == A_RIFF ? matRiff(fs) : d.mat == B_CHORDS ? matChords(fs) : d.mat == C_CHUGS ? matChugs(fs) : matArp(fs);
            Buf in = d.place == POST_AMP ? amp(x, fs) : x;
            const double wetRe = db(rms(r.wetL, 0, E)) - db(rms(in, 0, E)); // effect-only render re its input
            const double lr = corr(r.kalL, r.kalR, (size_t)(0.5 * fs), E);
            static const char* mats[4] = {"riff", "chords", "chugs", "arpeggio"};
            static const char* places[3] = {"post, clean", "post amp", "pre amp"};
            std::printf("  %2d %-13s %-8s %-8s %-11s%s level %+4.1f dB re bypass, peak %5.1f dBFS, effect %+4.1f dB, L/R corr %4.2f\n",
                        p, c->programName(p), c->programCategory(p), mats[d.mat], places[d.place], d.hold ? " +HOLD" : "      ",
                        lvl, pk, wetRe, lr);
            TK_CHECK(tk::allFinite(r.L) && tk::allFinite(r.R), "preset %d non-finite", p);
            TK_CHECK(pk <= -1.0 && pk >= -18.0, "preset %s peak %.1f dBFS", c->programName(p), pk);
            TK_CHECK(lvl >= -3.0 && lvl <= (d.hold ? 5.5 : 4.0), "preset %s level %+.1f dB re bypass", c->programName(p), lvl);
            char path[256];
            std::snprintf(path, sizeof path, "%s/%02d_%s.wav", dir, p, c->programName(p));
            for (char* q = path + std::strlen(dir) + 1; *q; ++q) if (*q == ' ') *q = '_';
            TK_CHECK(tk::writeWav(path, r.L, r.R, fs), "demo %s not written", path);
        }
        c->loadProgram(0);
    }

    // ---- 22b. preset listening targets, measured on probes (effect only)
    if (tk::section("targets", kPrograms)) {
        cleanCore(c, fs);
        std::printf("22b. preset targets (effect only): first pitch st | lag ms | trail t30 s, dir st | HOLD: trail s, "
                    "dir st, swell dB vs no HOLD, release s | L/R corr | octave dB re primary | vibrato p-p cents\n");
        int misses = 0;
        for (int p = 0; p < c->numPrograms(); ++p) {
            if (!tk::mine(p)) continue;
            const Metrics m = analyze(c, p, fs);
            const Target& t = kTargets[p];
            std::string bad;
            auto chk = [&](bool ok, const char* what) { if (!ok) { bad += " "; bad += what; } };
            if (!std::isnan(t.firstSt)) { // (YIN may land an octave off on a mix of passes: pitch class)
                double d = m.firstSt - t.firstSt;
                d -= 12.0 * std::round(d / 12.0);
                chk(std::fabs(d) < 0.3, "pitch");
            }
            chk(m.lagMs <= t.lagMax && m.lagMs >= t.lagMin, "lag");
            chk(m.t30 >= t.t30Min && m.t30 <= t.t30Max, "trail");
            if (t.dir) chk(m.dirSt * t.dir > 1.0, "direction");
            if (!std::isnan(t.heldT30Min)) chk(m.heldT30 >= t.heldT30Min, "held-trail");
            if (t.heldDir) chk(m.heldDir * t.heldDir > 1.0, "held-direction");
            if (!std::isnan(t.swellMin)) chk(m.swellDb >= t.swellMin && m.releaseS <= t.releaseMax, "held-swell");
            if (!std::isnan(t.corrMax)) chk(m.corrLR < t.corrMax, "stereo");
            if (!std::isnan(t.octMin)) chk(m.octDb >= t.octMin && m.octDb <= t.octMax, "octave");
            if (!std::isnan(t.vibMin)) chk(m.vibCents >= t.vibMin, "vibrato");
            std::printf("  %2d %-13s %+6.2f | %5.1f | %4.2f %+6.1f | %4.2f %+6.1f %+6.1f %4.2f | %5.2f | %+6.1f | %5.1f  %s%s\n", p,
                        c->programName(p), m.firstSt, m.lagMs, m.t30, m.dirSt, m.heldT30, m.heldDir, m.swellDb, m.releaseS,
                        m.corrLR, m.octDb, m.vibCents, bad.empty() ? "ok" : "MISS:", bad.c_str());
            misses += !bad.empty();
        }
        tk::tallySum("presets that miss their listening targets", misses, 0);
    }

    // ---- 32. LO-FI has the same dirt at every sample rate (spurs of 5 kHz went from -63 to -12 dB with the rate)
    if (tk::section("lofirates")) {
        double lo[3] = {99, 99, 99}, hi[3] = {-99, -99, -99};
        const double fr[3] = {3000.3, 5000.3, 8000.3};
        for (double r : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
            c->prepare(r, 256);
            for (int k = 0; k < 3; ++k) {
                setup(c);
                c->setParam(pLofi, 1.f);
                c->setParam(pPitch, pitchV(4));
                c->reset();
                Buf y = runMono(c, sine(r, fr[k], 0.25, 2.0));
                double on, d;
                toneAndRest(y, (size_t)(0.6 * r), fr[k] * std::pow(2.0, 4 / 12.0), 300.0, r, on, d);
                d -= db(0.25);
                lo[k] = std::min(lo[k], d);
                hi[k] = std::max(hi[k], d);
            }
        }
        std::printf("32. lo-fi dirt over 44.1..192 kHz: 3 kHz %.1f..%.1f, 5 kHz %.1f..%.1f, 8 kHz %.1f..%.1f dB\n", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
        for (int k = 0; k < 3; ++k) TK_CHECK(hi[k] - lo[k] < 5.0, "lo-fi dirt at %.0f Hz depends on the sample rate (%.1f dB)", fr[k], hi[k] - lo[k]);
        c->prepare(fs, 256);
    }

    // ---- 38. what the display shows is what happens: loop meter, delay, empty scope at the start
    if (tk::section("meters")) {
        cleanCore(c, fs);
        double prev = -1;
        for (float mg : {0.f, 0.1f, 0.3f, 0.6f, 1.f}) { // (the meter used to show the loop input, whatever MAGIC said)
            setup(c);
            c->setParam(pMagic, mg);
            c->reset();
            runMono(c, sine(fs, 440, 0.25, 1.0));
            const double v = eng->guiLoopLevel.load();
            TK_CHECK(v > prev, "loop meter does not follow MAGIC (%.4f at %.1f)", v, mg);
            if (mg == 0.f) TK_CHECK(v == 0.0, "loop meter moves with MAGIC at 0");
            prev = v;
        }
        double off = 0;
        std::string txt;
        for (double f : {61.74, 440.0}) for (float tr : {1.f, 0.6f}) {
            setup(c);
            c->setParam(pTracking, tr);
            c->setParam(pPitch, pitchV(-5));
            c->reset();
            Buf x((size_t)(fs * 3));
            for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(0.25 * std::sin(2 * PI * f * i / fs) * (1 + 0.5 * std::sin(2 * PI * 1.1 * i / fs)));
            Buf y = runMono(c, x);
            // measured delay: where the 1.1 Hz loudness wave of the wet lines up with that of the input
            auto phase = [&](const Buf& z) {
                double re = 0, im = 0;
                const size_t a = (size_t)(1.0 * fs), n = (size_t)(fs / 1.1);
                for (size_t i = a; i < a + n; ++i) { const double p2 = (double)z[i] * z[i], w = 2 * PI * 1.1 * i / fs; re += p2 * std::cos(w); im += p2 * std::sin(w); }
                return std::atan2(im, re);
            };
            double dph = phase(y) - phase(x);
            dph -= 2 * PI * std::floor(dph / (2 * PI));
            const double ms = dph / (2 * PI * 1.1) * 1000, shown = eng->guiLagMs.load();
            char b[80];
            std::snprintf(b, sizeof b, " %.0f Hz TRACK %.1f: %.1f / %.1f;", f, tr, ms, shown);
            txt += b;
            off = std::max(off, std::fabs(ms - shown));
        }
        std::printf("38. delay measured / shown (ms):%s\n", txt.c_str());
        TK_CHECK(off < 8.0, "shown delay is %.1f ms off", off);
        // a fresh engine in dirty memory
        std::vector<unsigned char> mem(sizeof(kal::Kaleido) + 64, 0xFF);
        void* at = mem.data();
        size_t room = mem.size();
        at = std::align(alignof(kal::Kaleido), sizeof(kal::Kaleido), at, room);
        kal::Kaleido* e2 = new (at) kal::Kaleido();
        int dirty = 0;
        for (auto& h : e2->guiHist) dirty += h.load() != 0.f;
        TK_CHECK(dirty == 0, "%d scope values are not initialised", dirty);
        e2->~Kaleido();
    }

    // ---- 33. the presets and the old sessions sound like version 1.0.0: its own figures (tests/original_sound.h)
    if (tk::section("original", original::kPresets)) {
        double worst = 0;
        for (int p = 0; p < original::kPresets; ++p) {
            if (!tk::mine(p)) continue;
            const short* want = original::kOriginal + p * original::kWin * original::kFigs;
            for (int session = 0; session < 2; ++session) {
                cleanCore(c, fs);
                c->loadProgram(p);
                if (session) { // the same through a saved session; then HOLD, LO-FI, PITCH and TRACKING are used
                    const std::vector<uint8_t> st = c->saveState();
                    c->loadProgram((p + 7) % 19);
                    TK_CHECK(c->loadState(st.data(), st.size()), "session refused");
                }
                const std::vector<double> f = original::figures(c, !session);
                double d = 0;
                for (size_t i = 0; i < f.size(); ++i) d = std::max(d, std::fabs(f[i] - want[i] * 0.01));
                TK_CHECK(d < 0.1, "%s (%s) is not the sound of 1.0.0: a level is %.2f dB off", c->programName(p), session ? "old session" : "preset", d);
                worst = std::max(worst, d);
            }
        }
        std::printf("33. original sound: worst level difference to 1.0.0 %.3f dB (stored with 0.005 dB resolution)\n", worst);
        init0(c);
    }

    // ---- 45. the presets keep the levels they have always had
    if (tk::section("levels", kPrograms)) {
        cleanCore(c, fs);
        Buf mats[4] = {matRiff(fs), matChords(fs), matChugs(fs), matArp(fs)};
        for (int p = 0; p < c->numPrograms(); ++p) {
            if (!tk::mine(p)) continue;
            double sum = 0;
            for (const Buf& x : mats) {
                c->loadProgram(p);
                c->reset();
                Buf r, l = runMono(c, x, &r);
                const double a = rms(l), b = rms(r);
                sum += db(std::sqrt((a * a + b * b) / 2)) - db(rms(x));
            }
            sum /= 4;
            std::printf("45. %-13s %+.1f dB\n", c->programName(p), sum);
            TK_CHECK(sum > -4.0 && sum < 7.0, "%s is %+.1f dB against bypass", c->programName(p), sum);
        }
        c->loadProgram(0);
    }

    // ---- 46. no dead zones: every tenth of every knob changes the sound
    if (tk::section("ranges", 7)) {
        const int knobs[7] = {pPitch, pOctave, pWarble, pMagic, pTracking, pTone, pMix};
        for (int k = 0; k < 7; ++k) {
            if (!tk::mine(k)) continue;
            cleanCore(c, fs);
            Buf x((size_t)(fs * 2.5), 0.f), prev;
            addPower(x, fs, D2, 100, (size_t)(fs * 1.0), 0.33);
            addNote(x, fs, A3, (size_t)(fs * 1.1), (size_t)(fs * 0.7), 0.4);
            if (knobs[k] == pTone) x = pink(fs, 2.5, 0.3, 121); // (the chord has nothing up there)
            double weakest = 1e9;
            int at = 0;
            for (int j = 0; j <= 10; ++j) {
                setup(c);
                c->setParam(pMagic, 0.4f);
                c->setParam(pMix, 0.5f);
                c->setParam(knobs[k], j / 10.f);
                c->reset();
                Buf y = runMono(c, x);
                if (j) {
                    double d = 0;
                    for (size_t i = 0; i < y.size(); ++i) d += (double)(y[i] - prev[i]) * (y[i] - prev[i]);
                    d = db(std::sqrt(d / y.size())) - db(rms(x));
                    if (d < weakest) { weakest = d; at = j; }
                }
                prev = y;
            }
            std::printf("46. %-9s smallest change for a tenth of the knob: %.1f dB re input (at %d0 %%)\n", c->info(knobs[k]).name, weakest, at);
            TK_CHECK(weakest > -40.0, "%s does nothing around %d0 %%", c->info(knobs[k]).name, at);
        }
    }

    // ---- 47. sessions saved by version 1.0.0 (its real bytes) load the same preset and the same values
    if (tk::section("oldsession")) {
        cleanCore(c, fs);
        struct Old { int prog; float v[11]; uint8_t bytes[60]; };
        static const Old olds[] = {
            {0, {0.474999994f, 0.5f, 0.25f, 0.300000012f, 0, 0.600000024f, 0.200000003f, 1, 1, 0.5f, 0.5f}, // Star Fall
             {
              0x54, 0x53, 0x56, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x33, 0x33, 0xF3, 0x3E,
              0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x80, 0x3E, 0x9A, 0x99, 0x99, 0x3E, 0x00, 0x00, 0x00, 0x00, 0x9A, 0x99, 0x19, 0x3F,
              0xCD, 0xCC, 0x4C, 0x3E, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x3F}},
            {6, {0.512499988f, 0.5f, 0.100000001f, 0.949999988f, 0, 1, 0.899999976f, 0, 1, 0.5f, 0.5f}, // Endless Jet
             {
              0x54, 0x53, 0x56, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x33, 0x33, 0x03, 0x3F,
              0x00, 0x00, 0x00, 0x3F, 0xCD, 0xCC, 0xCC, 0x3D, 0x33, 0x33, 0x73, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
              0x66, 0x66, 0x66, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x3F}},
            {9, {0.479200006f, 0.449999988f, 0.300000012f, 1, 0, 0.600000024f, 0.449999988f, 0, 1, 0.400000006f, 0.419999987f}, // Whale Song
             {
              0x54, 0x53, 0x56, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0xB4, 0x59, 0xF5, 0x3E,
              0x66, 0x66, 0xE6, 0x3E, 0x9A, 0x99, 0x99, 0x3E, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x9A, 0x99, 0x19, 0x3F,
              0x66, 0x66, 0xE6, 0x3E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0xCD, 0xCC, 0xCC, 0x3E, 0x3D, 0x0A, 0xD7, 0x3E}},
            {18, {0.5f, 0.699999988f, 0.25f, 0.100000001f, 0, 0.800000012f, 0.649999976f, 0, 1, 0.449999988f, 0.5f}, // Velvet Ghost
             {
              0x54, 0x53, 0x56, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3F,
              0x33, 0x33, 0x33, 0x3F, 0x00, 0x00, 0x80, 0x3E, 0xCD, 0xCC, 0xCC, 0x3D, 0x00, 0x00, 0x00, 0x00, 0xCD, 0xCC, 0x4C, 0x3F,
              0x66, 0x66, 0x26, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x66, 0x66, 0xE6, 0x3E, 0x00, 0x00, 0x00, 0x3F}},
            {12, {0.8125f, 0.310000002f, 0.620000005f, 0.930000007f, 1, 0.0700000003f, 0.985000014f, 0, 0, 0.660000026f, 0.709999979f}, // edited Melt
             {
              0x54, 0x53, 0x56, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x50, 0x3F,
              0x52, 0xB8, 0x9E, 0x3E, 0x52, 0xB8, 0x1E, 0x3F, 0x7B, 0x14, 0x6E, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x29, 0x5C, 0x8F, 0x3D,
              0xF6, 0x28, 0x7C, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC3, 0xF5, 0x28, 0x3F, 0x8F, 0xC2, 0x35, 0x3F}},
        };
        for (const Old& o : olds) {
            c->loadProgram(3);
            TK_CHECK(c->loadState(o.bytes, sizeof o.bytes), "1.0.0 state %d refused", o.prog);
            TK_CHECK(c->currentProgram() == o.prog, "1.0.0 state selects preset %d instead of %d", c->currentProgram(), o.prog);
            for (int i = 0; i < 11; ++i) TK_CHECK(c->param(i) == o.v[i], "1.0.0 state: %s %.6f instead of %.6f", c->info(i).name, c->param(i), o.v[i]);
        }
        static const char* const names[19] = {"Star Fall", "Chorus Wall", "Seasick", "Fifth Lead", "Octave Halo", "Pixie Glitch", "Endless Jet",
            "Doom Wobble", "Ascension", "Whale Song", "Low Tide", "Dread Sink", "Melt", "Glass Stair", "Bloom", "Twin Ghost", "Worn Tape",
            "Broken Signal", "Velvet Ghost"};
        for (int p = 0; p < 19; ++p) TK_CHECK(!std::strcmp(c->programName(p), names[p]), "preset %d is now %s", p, c->programName(p));
        TK_CHECK(pluginDescriptor().vst2Id == (('L' << 24) | ('v' << 16) | ('K' << 8) | 'd'), "VST2 id changed");
        const uint32_t uid[4] = {0x72728CF3, 0xF5FA4BC3, 0x914AAC82, 0x41504F2A};
        TK_CHECK(!std::memcmp(pluginDescriptor().vst3Uid, uid, sizeof uid), "VST3 UID changed");
        std::printf("47. five sessions of 1.0.0 load unchanged\n");
        c->loadProgram(0);
    }

    // ---- 19. CPU
    if (tk::section("cpu", 1, tk::Exclusive)) {
        auto worst = [&](double r) {
            c->prepare(r, 256);
            c->loadProgram(0);
            c->setParam(pLofi, 0.f);
            c->setParam(pStereo, 1.f);
            c->setParam(pOctave, 1.0f);
            c->setParam(pPitch, 1.0f);
            c->setParam(pTracking, 1.0f);
            c->setParam(pHold, 1.f);
            c->setParam(pOctave, 0.75f);
            c->reset();
            return tk::benchPercent(c, r, 20);
        };
        const double c48 = worst(48000), c96 = worst(96000);
        c->prepare(fs, 256);
        c->loadProgram(0);
        c->reset();
        const double cDef = tk::benchPercent(c, fs, 20);
        std::printf("19. cpu: default preset %.2f%%, worst case (clean, WIDE, octave, +12 st, HOLD) %.2f%% at 48k, %.2f%% at 96k\n",
                    cDef, c48, c96);
        TK_CHECK(c48 < 3.0, "over the 3%% budget at 48k (%.2f%%)", c48);
        TK_CHECK(c96 < 6.0, "over the 6%% budget at 96k (%.2f%%)", c96);
        TK_CHECK(cDef < 2.0, "default preset over the 2%% guideline (%.2f%%)", cDef);
    }

    // ---- 20. state round-trip, older state, tail, block size, hold bridge, display texts
    if (tk::section("state")) {
        cleanCore(c, fs);
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> u(0, 1);
        c->loadProgram(12);
        float want[kNP];
        for (int i = 0; i < kNP; ++i) { c->setParam(i, u(rng)); want[i] = c->param(i); }
        const std::vector<uint8_t> st = c->saveState();
        c->loadProgram(1);
        TK_CHECK(c->loadState(st.data(), st.size()), "loadState failed");
        int bad = 0;
        for (int i = 0; i < kNP; ++i) if (std::fabs(c->param(i) - want[i]) > 1e-6f) ++bad;
        TK_CHECK(bad == 0, "%d params not restored", bad);
        TK_CHECK(c->currentProgram() == 12, "program not restored (%d)", c->currentProgram());
        std::vector<uint8_t> old(st.begin(), st.begin() + 16 + 4 * 8);
        uint32_t n8 = 8;
        std::memcpy(old.data() + 8, &n8, 4);
        TK_CHECK(c->loadState(old.data(), old.size()), "old state");
        TK_CHECK(c->param(pStereo) == c->info(pStereo).defaultValue && c->param(pMix) == c->info(pMix).defaultValue,
                 "params missing from an old state do not load defaults");
        // display texts
        char b[32];
        struct T { int p; float v; const char* s; } texts[] = {
            {pPitch, 0.5f, "UNISON"}, {pPitch, pitchV(7), "+7.0 ST"}, {pOctave, 0.5f, "OFF"}, {pOctave, 0.325f, "DN 35"},
            {pOctave, 0.75f, "UP 50"}, {pTracking, 0.6f, "59 MS"}, {pTracking, 1.f, "10.5 MS"}, {pTone, 0.1f, "1.6K HZ"},
            {pTone, 1.f, "OPEN"}, {pHold, 1.f, "HOLD"}, {pStereo, 0.f, "MONO"}, {pLofi, 1.f, "ON"}, {pOut, 0.5f, "+0.0 DB"}};
        for (const T& t : texts) {
            c->setParam(t.p, t.v);
            c->displayText(t.p, b, sizeof b);
            TK_CHECK(std::strcmp(b, t.s) == 0, "%s shows '%s', expected '%s'", c->info(t.p).name, b, t.s);
        }
        // block-size invariance (no automation)
        Buf x((size_t)(fs * 1.5), 0.f);
        addPower(x, fs, D2, 100, x.size() - 200, 0.33);
        Buf y1, y2;
        c->loadProgram(5); c->reset(); y1 = runMono(c, x, nullptr, {}, 1);
        c->loadProgram(5); c->reset(); y2 = runMono(c, x, nullptr, {}, 4096);
        double d = 0;
        for (size_t i = 0; i < x.size(); ++i) d = std::max(d, (double)std::fabs(y1[i] - y2[i]));
        // GUI interaction through the real window procedure: Shift-click latches HOLD, a plain click
        // unlatches, a plain click on an unlatched HOLD is momentary; PITCH drags click into semitones.
        int latchOk = 0, dragOk = 0;
        {   // the same on every system, without a window
            c->loadProgram(0);
            std::unique_ptr<gui::Editor> ed(c->createEditor());
            const int hx = 170, hy = 209; // HOLD button (canvas)
            ed->simulatePress(hx, hy);
            const bool momDown = c->param(pHold) > 0.5f;
            ed->simulateRelease();
            const bool momUp = c->param(pHold) < 0.5f;
            ed->simulatePress(hx, hy, gui::kModShift);
            ed->simulateRelease();
            const bool latched = c->param(pHold) > 0.5f;
            ed->simulatePress(hx, hy);
            ed->simulateRelease();
            const bool unlatched = c->param(pHold) < 0.5f;
            latchOk = (momDown && momUp) + latched + unlatched;
            ed->simulatePress(50, 182);
            ed->simulateMove(50, 182 - 13);
            const float vSnap = c->param(pPitch);
            ed->simulateRelease();
            c->setParam(pPitch, 0.475f);
            ed->simulatePress(50, 182, gui::kModShift);
            ed->simulateMove(50, 182 - 13, gui::kModShift);
            const float vFree = c->param(pPitch);
            ed->simulateRelease();
            dragOk = (std::fabs(vSnap - 14.f / 24.f) < 1e-5f) + (std::fabs(vFree - (0.475f + 26 * 0.0008f)) < 1e-4f);
            std::printf("    gui: HOLD momentary %d/%d, Shift-latch %d, unlatch %d | PITCH drag %+.3f st (snapped), "
                        "Shift-drag %+.3f st (free)\n", momDown, momUp, latched, unlatched, 24.0 * vSnap - 12.0,
                        24.0 * vFree - 12.0);
            TK_CHECK(latchOk == 3, "HOLD momentary / Shift-latch / unlatch failed");
            TK_CHECK(dragOk == 2, "PITCH semitone drag / Shift free drag failed");
        }
#ifdef _WIN32
        {
            c->loadProgram(0);
            HWND parent = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 800, 540, nullptr, nullptr, nullptr, nullptr);
            gui::Editor* ed = c->createEditor();
            if (parent && ed && ed->open(parent)) {
                HWND h = GetWindow(parent, GW_CHILD);
                auto at = [](int x, int y) { return (LPARAM)MAKELONG(x * 2, y * 2); };
                const int hx = 170, hy = 209; // HOLD button (canvas)
                SendMessageA(h, WM_LBUTTONDOWN, MK_LBUTTON, at(hx, hy));
                const bool momDown = c->param(pHold) > 0.5f;
                SendMessageA(h, WM_LBUTTONUP, 0, at(hx, hy));
                const bool momUp = c->param(pHold) < 0.5f;
                SendMessageA(h, WM_LBUTTONDOWN, MK_LBUTTON | MK_SHIFT, at(hx, hy));
                SendMessageA(h, WM_LBUTTONUP, MK_SHIFT, at(hx, hy));
                const bool latched = c->param(pHold) > 0.5f;
                SendMessageA(h, WM_LBUTTONDOWN, MK_LBUTTON, at(hx, hy));
                SendMessageA(h, WM_LBUTTONUP, 0, at(hx, hy));
                const bool unlatched = c->param(pHold) < 0.5f;
                latchOk = (momDown && momUp) + latched + unlatched;
                // PITCH hero at (50, 182): start -0.6 st; 26 window px up = +2.5 st -> +1.9 -> clicks to +2
                SendMessageA(h, WM_LBUTTONDOWN, MK_LBUTTON, at(50, 182));
                SendMessageA(h, WM_MOUSEMOVE, MK_LBUTTON, MAKELONG(100, 364 - 26));
                const float vSnap = c->param(pPitch);
                SendMessageA(h, WM_LBUTTONUP, 0, MAKELONG(100, 364 - 26));
                c->setParam(pPitch, 0.475f);
                SendMessageA(h, WM_LBUTTONDOWN, MK_LBUTTON | MK_SHIFT, at(50, 182)); // Shift: fine and free
                SendMessageA(h, WM_MOUSEMOVE, MK_LBUTTON | MK_SHIFT, MAKELONG(100, 364 - 26));
                const float vFree = c->param(pPitch);
                SendMessageA(h, WM_LBUTTONUP, 0, MAKELONG(100, 364 - 26));
                dragOk = (std::fabs(vSnap - 14.f / 24.f) < 1e-5f) + (std::fabs(vFree - (0.475f + 26 * 0.0008f)) < 1e-4f);
                std::printf("    gui: HOLD momentary %d/%d, Shift-latch %d, unlatch %d | PITCH drag %+.3f st (snapped), "
                            "Shift-drag %+.3f st (free)\n", momDown, momUp, latched, unlatched, 24.0 * vSnap - 12.0,
                            24.0 * vFree - 12.0);
                ed->close();
            }
            delete ed;
            if (parent) DestroyWindow(parent);
            c->loadProgram(0);
        }
#endif
        // tail reporting
        c->loadProgram(8);
        runMono(c, Buf((size_t)(fs * 0.5), 0.f));
        const double tailS = c->tailSamples() / fs;
        std::printf("20. state ok; block 1 vs 4096 max diff %.2g; tail (Ascension) %.2f s\n", d, tailS);
        TK_CHECK(d < 1e-5, "output depends on the host block size");
        TK_CHECK(latchOk == 3, "HOLD momentary / Shift-latch / unlatch failed");
        TK_CHECK(dragOk == 2, "PITCH semitone drag / Shift free drag failed");
        TK_CHECK(tailS > 1.0 && tailS <= 40.0, "tail %.2f s", tailS);
        c->loadProgram(0);
    }

    // ---- 21. GUI
    if (tk::section("gui")) {
        cleanCore(c, fs);
        c->loadProgram(0);
        c->prepare(fs, 256);
        Buf x((size_t)(fs * 1.5), 0.f);
        addPower(x, fs, D2, 100, x.size() - 200, 0.33);
        runMono(c, x);
        TK_CHECK(tk::screenshot(c, shot), "screenshot failed");
        auto variant = [&](const char* suffix) { std::string s(shot); s.replace(s.size() - 4, 4, suffix); return s; };
        TK_CHECK(tk::screenshot(c, variant("_tooltip.bmp").c_str(), 170, 209), "tooltip screenshot failed"); // HOLD button
        TK_CHECK(tk::screenshot(c, variant("_active.bmp").c_str(), 50, 182, false), "active screenshot failed"); // PITCH hero
        TK_CHECK(tk::screenshot(c, variant("_preset_tooltip.bmp").c_str(), 270, 30), "preset tooltip failed");
        TK_CHECK(tk::screenshot(c, variant("_display_tooltip.bmp").c_str(), 80, 70), "display tooltip failed");
        c->loadProgram(14); // Bloom, HOLD on: gold display
        c->setParam(pHold, 1.f);
        c->reset();
        runMono(c, x);
        TK_CHECK(tk::screenshot(c, variant("_hold.bmp").c_str()), "hold screenshot failed");
        c->setParam(pHold, 0.f);
        TK_CHECK(tk::knobsWithoutHelp(c) == 0, "%d params without help text", tk::knobsWithoutHelp(c));
        TK_CHECK(tk::checkKnobLayout(c) == 0, "knob layout problems (see above)");
        for (int p = 0; p < c->numPrograms(); ++p) TK_CHECK(c->programCategory(p) && c->programCategory(p)[0], "category %d", p);
        c->loadProgram(0);

        // two editors show the same, the mark at the bottom left never changes, and values that are no numbers do no harm
        {
            std::unique_ptr<gui::Editor> a(c->createEditor()), b(c->createEditor());
            const std::vector<uint32_t> idle = a->renderFrame();
            b->renderFrame();
            c->setParam(pHold, 1.f);
            runMono(c, x);
            for (int k = 0; k < 40; ++k) { a->simulateTicks(1); b->simulateTicks(1); a->renderFrame(); b->renderFrame(); }
            const std::vector<uint32_t> held = a->renderFrame();
            TK_CHECK(held == b->renderFrame(), "two editors show different pictures");
            int mark = 0;
            for (int y = 2 * 253; y < 2 * 268; ++y) for (int px = 2 * 20; px < 2 * 80; ++px) mark += idle[(size_t)y * 800 + px] != held[(size_t)y * 800 + px];
            TK_CHECK(mark == 0, "the mark changes with HOLD (%d pixels)", mark);
            for (std::atomic<float>* v : {&eng->guiPrimarySt, &eng->guiOctaveSt, &eng->guiInput, &eng->guiLoopLevel, &eng->guiLoopGain,
                                          &eng->guiLagMs, &eng->guiWarblePhase}) v->store(NAN);
            for (auto& h : eng->guiHist) h.store(INFINITY);
            for (int h = 0; h <= 1; ++h) { c->setParam(pHold, (float)h); a->simulateTicks(3); a->renderFrame(); }
            c->setParam(pHold, 0.f);
            c->loadProgram(0);
            c->reset();
            runMono(c, x);
        }
    }
    return tk::finish("Kaleido");
}
