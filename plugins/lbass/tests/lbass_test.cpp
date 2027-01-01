// LBass DSP + GUI tests (links the core directly).
// Usage: LBass_test [screenshot.bmp]     sections: --list, --only presets,safe.rests, --shard 1/4 (testkit.h)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include "testkit.h"
#include "gui/pixel_gui.h"
#include "../lbass_editor.h"

namespace {
const double kPi2 = 2 * 3.14159265358979323846;

// persistent parameter indices (see lbass.cpp)
enum { pFreq, pHarmTrim, pChar, pSub, pTighten, pMud, pGrowl, pClank, pMix, pOut, pHarm, pTight, pGrit, pSafe, pVoice, pPunch, pCab, kNum };

// largest second difference |y[i]-2y[i-1]+y[i-2]| in [a, b)
double maxD2(const std::vector<float>& y, size_t a, size_t b) {
    double m = 0;
    for (size_t i = a + 2; i < b && i < y.size(); ++i) m = std::fmax(m, std::fabs(y[i] - 2.0 * y[i - 1] + y[i - 2]));
    return m;
}

// harmonic test riff (E1/A1/E2 saw-ish, plucked envelope); deterministic, no RNG
std::vector<float> riff(double fs, double secs, double level = 1.0) {
    std::vector<float> x((size_t)(fs * secs));
    const double notes[] = {41.2, 41.2, 55.0, 41.2, 82.4, 41.2, 55.0, 73.4};
    double ph = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        const double t = i / fs;
        const int k = (int)(t / 0.125);
        const double tn = t - k * 0.125;
        ph += notes[k % 8] / fs;
        double s = 0;
        for (int h = 1; h <= 30; ++h) s += std::sin(kPi2 * h * ph) / h;
        x[i] = (float)(level * 0.35 * std::tanh(1.5 * s) * std::exp(-tn * 6) * (tn < 0.11 ? 1.0 : 0.2));
    }
    return x;
}

// accent / ghost riff for the Tighten tests: 16ths on E1, every 4th note accented (vel 1 vs 0.45),
// then one 1.5 s sustained note. Returns onsets of accents and ghosts and the long note.
struct Dyn { std::vector<float> x; std::vector<size_t> acc, ghost; size_t longNote; };
Dyn dynRiff(double fs, double level) {
    Dyn d;
    const double s16 = 60.0 / 140 / 4;
    const int n16 = 32;
    d.x.assign((size_t)(fs * (n16 * s16 + 2.0)), 0.f);
    auto pluck = [&](size_t st, double f, double vel, double dur, double tau) {
        double ph = 0;
        for (size_t i = 0; i < (size_t)(dur * fs) && st + i < d.x.size(); ++i) {
            const double t = i / fs;
            ph += f / fs;
            double s = 0;
            for (int h = 1; h <= 20; ++h) s += std::sin(kPi2 * h * ph) / (h * h * 0.5 + 0.5);
            const double rel = (size_t)(dur * fs) - i < 240 ? ((size_t)(dur * fs) - i) / 240.0 : 1.0;
            d.x[st + i] += (float)(level * 0.4 * vel * s * (1 - std::exp(-t / 0.002)) * std::exp(-t / tau) * rel);
        }
    };
    for (int k = 0; k < n16; ++k) {
        const size_t st = (size_t)(k * s16 * fs) + 2400;
        const bool acc = k % 4 == 0;
        pluck(st, 41.2, acc ? 1.0 : 0.45, s16 * 0.9, 0.15);
        (acc ? d.acc : d.ghost).push_back(st);
    }
    d.longNote = (size_t)(n16 * s16 * fs) + 2400;
    pluck(d.longNote, 41.2, 1.0, 1.9, 0.8);
    return d;
}

// low band (<120 Hz, 2x one-pole) helpers
std::vector<float> lowBand(const std::vector<float>& x, double fs) {
    const double a = 1 - std::exp(-kPi2 * 120 / fs);
    double l1 = 0, l2 = 0;
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) { l1 += (x[i] - l1) * a; l2 += (l1 - l2) * a; y[i] = (float)l2; }
    return y;
}
double meanOnsetPeakDb(const std::vector<float>& lb, const std::vector<size_t>& on, double fs) {
    double s = 0;
    for (size_t o : on) {
        double pk = 0;
        for (size_t i = o; i < o + (size_t)(0.06 * fs) && i < lb.size(); ++i) pk = std::fmax(pk, std::fabs(lb[i]));
        s += 20 * std::log10(pk + 1e-12);
    }
    return s / on.size();
}
// crude small speaker: 2x one-pole high-pass at 150 Hz
std::vector<float> smallSpeaker(const std::vector<float>& x, double fs) {
    const double a = std::exp(-kPi2 * 150 / fs);
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        const double h1 = a * (y1 + x[i] - x1); x1 = x[i]; y1 = h1;
        const double h2 = a * (y2 + h1 - x2); x2 = h1; y2 = h2;
        y[i] = (float)h2;
    }
    return y;
}

// process mono in (copied to L/R) with a fixed block size; hook(pos) runs before each block
template <class F>
std::vector<float> runBlocks(PluginCore* core, const std::vector<float>& in, int block, F hook) {
    std::vector<float> y(in.size()), l(block), r(block);
    for (size_t p = 0; p < in.size(); p += block) {
        const int n = (int)std::min<size_t>(block, in.size() - p);
        hook(p);
        for (int i = 0; i < n; ++i) l[i] = r[i] = in[p + i];
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, n);
        for (int i = 0; i < n; ++i) y[p + i] = l[i];
    }
    return y;
}

uint64_t hashOf(const std::vector<float>& y) {
    uint64_t h = 1469598103934665603ull;
    for (float v : y) { uint32_t b; std::memcpy(&b, &v, 4); h = (h ^ b) * 1099511628211ull; }
    return h;
}
double rmsAll(const std::vector<float>& y) {
    double s = 0;
    for (float v : y) s += (double)v * v;
    return 10 * std::log10(s / y.size() + 1e-30);
}

// state exactly as LBass v1.2.x saved it (PluginCore state v1: magic, version, 10 params, program)
std::vector<uint8_t> v12State(const float* p, int program) {
    std::vector<uint8_t> s(16 + 40);
    const uint32_t hdr[4] = {0x4C565354, 1, 10, (uint32_t)program};
    std::memcpy(s.data(), hdr, 16);
    std::memcpy(s.data() + 16, p, 40);
    return s;
}

// v1.2 factory presets (Freq Harm Char Sub Tight Mud Growl Clank Mix Out)
const float kV12Presets[6][10] = {
    {0.50f, 0.50f, 0.40f, 0.667f, 0.30f, 0.25f, 0.25f, 0.20f, 1.0f, 0.60f},
    {0.55f, 0.55f, 0.50f, 0.640f, 0.60f, 0.35f, 0.30f, 0.30f, 1.0f, 0.58f},
    {0.60f, 0.40f, 0.65f, 0.610f, 0.70f, 0.45f, 0.30f, 0.65f, 1.0f, 0.56f},
    {0.35f, 0.70f, 0.25f, 0.720f, 0.40f, 0.20f, 0.15f, 0.10f, 1.0f, 0.57f},
    {0.50f, 0.55f, 0.70f, 0.667f, 0.50f, 0.30f, 0.70f, 0.40f, 1.0f, 0.55f},
    {0.50f, 0.25f, 0.40f, 0.667f, 0.15f, 0.15f, 0.10f, 0.10f, 1.0f, 0.60f}};

// Old-state cases, rendered by the v1.2.1 build (by a small tool linked against the 1.2.1 objects):
// 6 presets x 2 input levels, 6 random states, 2 states with host automation of the old params.
struct OldCase { float p[10]; int prog; double level; bool autom; };
std::vector<OldCase> oldCases() {
    std::vector<OldCase> cases;
    for (int i = 0; i < 6; ++i)
        for (double lv : {1.0, 0.1}) { OldCase c; std::memcpy(c.p, kV12Presets[i], 40); c.prog = i; c.level = lv; c.autom = false; cases.push_back(c); }
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> u(0, 1);
    for (int k = 0; k < 6; ++k) {
        OldCase c;
        for (float& v : c.p) v = u(rng);
        c.p[8] = k < 3 ? 1.f : c.p[8];
        c.prog = 0; c.level = k & 1 ? 0.1 : 1.0; c.autom = false;
        cases.push_back(c);
    }
    for (int k = 0; k < 2; ++k) { OldCase c; std::memcpy(c.p, kV12Presets[k * 2], 40); c.prog = k * 2; c.level = k ? 0.1 : 1.0; c.autom = true; cases.push_back(c); }
    return cases;
}
const struct { double rms; uint64_t hash; } kV121[20] = {
    {-12.582508, 0xbd4d1b9f5516b095ull}, {-32.582162, 0xe3a04f9865cb89e0ull}, {-12.749538, 0xca954f54fb4fa8caull},
    {-29.898318, 0x8e3de05e5537f405ull}, {-15.139192, 0xa2946ef763440565ull}, {-29.981174, 0x726547fb0ba6c64aull},
    {-11.388591, 0x8b026490d42a8d45ull}, {-31.388508, 0x5d0cb48e7bb21522ull}, {-12.551803, 0xf3e3716a291adb77ull},
    {-31.663059, 0x3c8d54fd163225c0ull}, {-14.160401, 0x12da7600d00a219dull}, {-34.160288, 0x7fcdaa071bad3603ull},
    {-17.428229, 0xc60297905f6f1abcull}, {-29.754311, 0x4cce28c9cbcd4f99ull}, {-1.255871, 0x9e9ea2f982f2cfbfull},
    {-36.105098, 0x3a8abeecd53eab41ull}, {-32.311559, 0x0ce0cb8682cca169ull}, {-26.937083, 0x401365880bb24943ull},
    {-12.034884, 0x7a243574c47fa9ecull}, {-26.004820, 0xc67a0bee05e6e064ull},
};
// render an old case with the same block size and automation as the reference tool
std::vector<float> renderOld(PluginCore* core, const OldCase& c) {
    const double fs = 48000;
    core->prepare(fs, 256);
    core->reset();
    return runBlocks(core, riff(fs, 2.0, c.level), 256, [&](size_t p) {
        if (!c.autom) return;
        const double t = p / fs; // host automation of OLD params (Harmonics, Character, Tighten, Mud, Freq)
        core->setParam(1, (float)(0.5 + 0.45 * std::sin(6.283 * 0.7 * t)));
        core->setParam(2, (float)(0.5 + 0.5 * std::sin(6.283 * 0.4 * t)));
        core->setParam(4, (float)(0.5 + 0.5 * std::sin(6.283 * 0.55 * t + 1)));
        core->setParam(5, (float)(0.4 + 0.4 * std::sin(6.283 * 0.3 * t + 2)));
        core->setParam(0, (float)(0.5 + 0.3 * std::sin(6.283 * 0.25 * t)));
    });
}

// one plucked bass note (same model as dynRiff) added into x
void addPluck(std::vector<float>& x, double fs, size_t st, double f, double vel, double dur, double tau, double level) {
    double ph = 0;
    const size_t len = (size_t)(dur * fs);
    for (size_t i = 0; i < len && st + i < x.size(); ++i) {
        const double t = i / fs;
        ph += f / fs;
        double s = 0;
        for (int h = 1; h <= 20; ++h) s += std::sin(kPi2 * h * ph) / (h * h * 0.5 + 0.5);
        const double rel = len - i < 240 ? (len - i) / 240.0 : 1.0;
        x[st + i] += (float)(level * 0.4 * vel * s * (1 - std::exp(-t / 0.002)) * std::exp(-t / tau) * rel);
    }
}
// baritone chug: B0 / E1 / D1 eighths at 120 bpm, accents on the beat, a longer note every 2 bars. Brighter
// than addPluck (a picked DI: 1/h partials up to 8 kHz whose top fades within the note)
std::vector<float> chugRiff(double fs, double secs, double level) {
    std::vector<float> x((size_t)(fs * secs), 0.f);
    const double fr[] = {30.87, 30.87, 41.2, 30.87, 36.7, 30.87, 41.2, 46.2};
    int k = 0;
    for (double t0 = 0.05; t0 < secs - 0.5; ++k) {
        const double d = k % 16 == 15 ? 0.5 : 0.25, f = fr[k % 8], vel = k % 2 ? 0.55 : 1.0;
        const size_t st = (size_t)(t0 * fs), len = (size_t)(d * 0.9 * fs);
        double ph = 0;
        for (size_t i = 0; i < len && st + i < x.size(); ++i) {
            const double t = i / fs, bright = std::exp(-t * 6);
            ph += f / fs;
            double s = 0;
            for (int h = 1; h <= 60 && f * h < 8000; ++h) s += std::sin(kPi2 * h * ph) / h * (h == 1 ? 1.0 : 0.35 + 0.65 * bright);
            const double rel = len - i < 240 ? (len - i) / 240.0 : 1.0;
            x[st + i] += (float)(level * 0.3 * vel * s * (1 - std::exp(-t / 0.001)) * std::exp(-t * 1.6) * rel);
        }
        t0 += d;
    }
    return x;
}
// Sixteenths (100 bpm at a step of 0.15 s) on a very low string, every note rings until the next pick cuts it: the lows keep their level, only the
// overtones come back with each pick. What a recorded dense riff looks like.
struct Dense { std::vector<float> x; std::vector<size_t> on; };
Dense denseRiff(double fs, double secs, double level, double step = 0.15) {
    Dense d;
    d.x.assign((size_t)(fs * secs), 0.f);
    const double fr[] = {29.1, 29.1, 34.6, 29.1, 38.9, 29.1, 29.1, 32.7};
    for (int n = 0; (n + 1) * step + 0.1 < secs; ++n) {
        const size_t st = (size_t)((0.1 + n * step) * fs), len = (size_t)(step * fs), xf = (size_t)(0.004 * fs);
        const double vel = n % 2 ? 0.8 : 1.0;
        d.on.push_back(st);
        std::vector<double> note(len + xf, 0.0);
        for (int h = 1; h * fr[n % 8] < 5000; ++h) { // each partial is a turning, shrinking pointer
            const double f = h * fr[n % 8], a = (h < 3 ? 0.35 : 1.0) * std::pow(f / 100, -0.9) * (f > 1000 ? 0.5 : 1.0);
            const std::complex<double> turn = std::polar(std::exp(-(1.5 + f * 0.016) / fs), kPi2 * f / fs);
            std::complex<double> z = std::polar(a, h * h * 0.9);
            for (double& v : note) { v += z.imag(); z *= turn; }
        }
        for (size_t i = 0; i < note.size() && st + i < d.x.size(); ++i) {
            const double edge = i < xf ? (double)i / xf : i >= len ? 1.0 - (double)(i - len) / xf : 1.0;
            d.x[st + i] += (float)(level * 0.2 * vel * edge * note[i]);
        }
    }
    return d;
}
// RBJ biquad (lp / hp) and BS.1770 K-weighted loudness at 48 kHz (dB, ungated)
struct Biquad {
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    double tick(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
Biquad rbj(bool hp, double f, double fs) {
    const double w = kPi2 * f / fs, c = std::cos(w), al = std::sin(w) / (2 * 0.70710678), a0 = 1 + al;
    Biquad b;
    b.b0 = (hp ? (1 + c) : (1 - c)) / 2 / a0; b.b1 = (hp ? -(1 + c) : (1 - c)) / a0; b.b2 = b.b0;
    b.a1 = -2 * c / a0; b.a2 = (1 - al) / a0;
    return b;
}
double subDb(const std::vector<float>& y, double fs) { // < 80 Hz, 4th order
    Biquad a = rbj(false, 80, fs), b = rbj(false, 80, fs);
    double s = 0;
    for (float v : y) { const double o = b.tick(a.tick(v)); s += o * o; }
    return 10 * std::log10(s / y.size() + 1e-30);
}
double kDb(const std::vector<float>& y) {
    Biquad a{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585};
    Biquad b{1, -2, 1, -1.99004745483398, 0.99007225036621};
    double s = 0;
    for (float v : y) { const double o = b.tick(a.tick(v)); s += o * o; }
    return 10 * std::log10(s / y.size() + 1e-30);
}
double rmsRange(const std::vector<float>& y, size_t a, size_t b) {
    double s = 0;
    for (size_t i = a; i < b && i < y.size(); ++i) s += (double)y[i] * y[i];
    return 10 * std::log10(s / (b - a) + 1e-30);
}

// neutral settings for isolated measurements: harmonics/growl/clank off, everything else at default
void neutral(PluginCore* core) {
    for (int i = 0; i < core->numParams(); ++i) core->setParam(i, core->info(i).defaultValue);
    core->setParam(pHarm, 0.f);
    core->setParam(pGrowl, 0.f);
    core->setParam(pClank, 0.f);
}
// ---- LBass 1.3: its six factory presets and random states, as 1.3.0 saved them (14 params)
const float kV13Presets[6][14] = {
    {0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.25f, 0.20f, 1.0f, 0.573f, 0.25f, 0.30f, 0.f, 1.f},
    {0.50f, 0.50f, 0.20f, 0.640f, 0.30f, 0.25f, 0.30f, 0.30f, 1.0f, 0.574f, 0.30f, 0.60f, 0.f, 1.f},
    {0.50f, 0.50f, 0.20f, 0.610f, 0.30f, 0.25f, 0.30f, 0.65f, 1.0f, 0.625f, 0.16f, 0.70f, 1.f, 1.f},
    {0.50f, 0.50f, 0.20f, 0.900f, 0.30f, 0.25f, 0.15f, 0.10f, 1.0f, 0.476f, 0.35f, 0.40f, 0.f, 1.f},
    {0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.70f, 0.40f, 1.0f, 0.569f, 0.30f, 0.50f, 1.f, 1.f},
    {0.50f, 0.50f, 0.20f, 0.667f, 0.30f, 0.25f, 0.10f, 0.10f, 1.0f, 0.602f, 0.06f, 0.15f, 0.f, 1.f}};
struct Case13 { float p[14]; int prog; };
// 0..11: the presets and 6 random states with LEVEL SAFE off, 12..23: the same with LEVEL SAFE on
std::vector<Case13> cases13() {
    std::vector<Case13> v;
    std::mt19937 rng(43);
    std::uniform_real_distribution<float> u(0, 1);
    for (int k = 0; k < 12; ++k) {
        Case13 c;
        c.prog = k < 6 ? k : 0;
        for (int i = 0; i < 14; ++i) c.p[i] = k < 6 ? kV13Presets[k][i] : u(rng);
        if (k >= 6) { c.p[8] = k < 9 ? 1.f : c.p[8]; c.p[12] = (float)(k & 1); }
        c.p[13] = 0.f;
        v.push_back(c);
    }
    for (int k = 0; k < 12; ++k) { Case13 c = v[k]; c.p[13] = 1.f; v.push_back(c); }
    return v;
}
std::vector<uint8_t> v13State(const Case13& c) {
    std::vector<uint8_t> s(16 + 56);
    const uint32_t hdr[4] = {0x4C565354, 1, 14, (uint32_t)c.prog};
    std::memcpy(s.data(), hdr, 16);
    std::memcpy(s.data() + 16, c.p, 56);
    return s;
}
// full range, below 80 Hz, above 150 Hz, above 2 kHz (dB)
struct Bands { double db[4]; };
Bands bands(const std::vector<float>& y, double fs) {
    Bands b;
    b.db[0] = rmsAll(y); b.db[1] = subDb(y, fs); b.db[2] = rmsAll(smallSpeaker(y, fs));
    Biquad h1 = rbj(true, 2000, fs), h2 = h1;
    double s = 0;
    for (float v : y) { const double o = h2.tick(h1.tick(v)); s += o * o; }
    b.db[3] = 10 * std::log10(s / y.size() + 1e-30);
    return b;
}
// A riff of sines has 6-8 dB more sub than a real DI (recordings: below 80 Hz 10-13 dB under the whole signal). This
// gives it the balance of one: first-order high-pass at 110 Hz.
std::vector<float> likeDi(const std::vector<float>& x, double fs) {
    const double a = 1 - std::exp(-kPi2 * 110 / fs);
    double z = 0;
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) { z += (x[i] - z) * a; y[i] = (float)(1.6 * (x[i] - z)); }
    return y;
}
// power spectrum (Blackman window, 2^16 points from the end of x)
std::vector<double> spectrum(const std::vector<float>& x) {
    const int N = 65536;
    std::vector<std::complex<double>> a(N);
    const size_t o = x.size() > (size_t)N ? x.size() - N : 0;
    const int bits = 16;
    for (int i = 0; i < N; ++i) {
        const double w = 0.42 - 0.5 * std::cos(kPi2 * i / N) + 0.08 * std::cos(2 * kPi2 * i / N);
        int r = 0;
        for (int k = 0; k < bits; ++k) r |= ((i >> k) & 1) << (bits - 1 - k);
        a[r] = o + i < x.size() ? w * x[o + i] : 0.0;
    }
    for (int len = 2; len <= N; len <<= 1) {
        const std::complex<double> wl = std::polar(1.0, -kPi2 / len);
        for (int i = 0; i < N; i += len) {
            std::complex<double> w = 1;
            for (int k = 0; k < len / 2; ++k, w *= wl) { const auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; }
        }
    }
    std::vector<double> p(N / 2);
    for (int i = 0; i < N / 2; ++i) p[i] = std::norm(a[i]);
    return p;
}
// mean change of the third-octave bands 40 Hz - 10 kHz (dB) after level matching
double toneChange(const std::vector<float>& x, const std::vector<float>& y, double fs) {
    const auto a = spectrum(x), b = spectrum(y);
    const double bin = fs / 65536;
    std::vector<double> d;
    double mean = 0, sum = 0;
    for (double f = 40; f < 10000; f *= std::pow(2.0, 1 / 3.0)) {
        double pa = 1e-20, pb = 1e-20;
        for (int i = (int)(f * 0.891 / bin); i < (int)(f * 1.122 / bin); ++i) { pa += a[i]; pb += b[i]; }
        d.push_back(10 * std::log10(pb / pa));
        mean += d.back();
    }
    mean /= d.size();
    for (double v : d) sum += std::fabs(v - mean);
    return sum / d.size();
}
// energy 2-10 kHz off the harmonics of f0, against all of it there (dB)
double offGridDb(const std::vector<float>& x, double fs, double f0) {
    const auto p = spectrum(x);
    const double bin = fs / 65536;
    double off = 1e-30, all = 1e-20;
    for (int i = (int)(2000 / bin); i < (int)(10000 / bin); ++i) {
        const double f = i * bin;
        all += p[i];
        if (std::fabs(f - f0 * std::round(f / f0)) > 8) off += p[i];
    }
    return 10 * std::log10(off / all);
}
} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    const char* shot = "LBass_gui.bmp";
    for (int i = 1; i < argc; ++i) { // arguments that are not testkit options
        if (!std::strcmp(argv[i], "--only") || !std::strcmp(argv[i], "--shard")) ++i;
        else if (argv[i][0] != '-') { shot = argv[i]; break; }
    }
    std::unique_ptr<PluginCore> core(createPluginCore());
    // v1.2 params keep their names (hosts show them in automation lanes); Harmonics moved to index 10
    if (tk::section("params")) {
        TK_CHECK(core->numParams() == kNum, "param count changed (persistent IDs!)");
        const char* v12[10] = {"Freq", "Harm Trim", "Character", "Sub Level", "Tighten", "Mud Cut", "Growl", "Clank", "Mix", "Output"};
        for (int i = 0; i < 10; ++i) TK_CHECK(std::string(core->info(i).name) == v12[i], "param %d renamed to %s", i, core->info(i).name);
        TK_CHECK(core->info(pGrit).stepCount == 1 && core->info(pSafe).stepCount == 1, "GRIT / LVL SAFE must be on/off params");
        TK_CHECK(core->info(pSafe).defaultValue == 1.f, "LEVEL SAFE must default to on");
    }

    if (tk::section("harmonics.rates")) for (double fs : {44100.0, 48000.0, 96000.0}) {
        core->prepare(fs, 512);
        const size_t N = (size_t)(fs * 2);
        std::vector<float> src(N);
        for (size_t i = 0; i < N; ++i) {
            const double t = i / fs;
            src[i] = (float)(0.25 * std::sin(2 * 3.14159265 * 41.2 * t) + 0.03 * std::sin(2 * 3.14159265 * 1100 * t));
        }
        core->loadProgram(0);
        core->setParam(pHarm, 0.0f);
        core->reset();
        auto off = tk::run(core.get(), src);
        core->setParam(pHarm, 0.7f);
        core->reset();
        auto on = tk::run(core.get(), src);
        const size_t st = N / 2;
        const double h3off = tk::toneDb(off, st, 123.6, fs), h3on = tk::toneDb(on, st, 123.6, fs);
        std::printf("fs=%.0f  2f %.1f -> %.1f dB, 3f %.1f -> %.1f dB\n", fs, tk::toneDb(off, st, 82.4, fs),
                    tk::toneDb(on, st, 82.4, fs), h3off, h3on);
        TK_CHECK(h3on > h3off + 20, "harmonics not generated at fs=%.0f", fs);
        TK_CHECK(tk::allFinite(on), "non-finite output");
    }

    // random automation stress
    if (tk::section("stress")) {
        core->prepare(48000, 256);
        std::mt19937 rng(1);
        std::uniform_real_distribution<float> u(0, 1);
        std::vector<float> noise(48000 * 10);
        for (auto& v : noise) v = (u(rng) * 2 - 1) * 0.9f;
        bool ok = true;
        std::vector<float> l(256), r(256);
        for (size_t p = 0; p < noise.size(); p += 256) {
            if ((p / 256) % 7 == 0) core->setParam(rng() % core->numParams(), u(rng));
            for (int i = 0; i < 256; ++i) l[i] = r[i] = noise[p + i];
            const float* ins[2] = {l.data(), r.data()};
            float* outs[2] = {l.data(), r.data()};
            core->process(ins, outs, 256);
            for (int i = 0; i < 256; ++i) ok = ok && std::isfinite(l[i]) && std::isfinite(r[i]);
        }
        TK_CHECK(ok, "non-finite output under automation");
    }

    // state round-trip (v1.3 state: all 14 params, LEVEL SAFE kept as saved)
    if (tk::section("state")) {
        core->loadProgram(2);
        core->setParam(pSafe, 0.f);
        auto s = core->saveState();
        std::unique_ptr<PluginCore> other(createPluginCore());
        TK_CHECK(other->loadState(s.data(), s.size()), "loadState failed");
        for (int i = 0; i < core->numParams(); ++i) TK_CHECK(other->param(i) == core->param(i), "state mismatch p%d", i);
        core->setParam(pSafe, 1.f);
        s = core->saveState();
        other->loadState(s.data(), s.size());
        TK_CHECK(other->param(pSafe) == 1.f, "v1.3 state with LEVEL SAFE on did not load on");
    }

    // ---------------------------------------------------------------- compatibility with v1.2 sets
    // (a) VST3: a state saved by v1.2.x (10 params) loads with the v1.3 params at their legacy values
    //     (LEVEL SAFE off) and renders bit-identical to the 1.2.1 build, also with automation of old params.
    if (tk::section("compat.vst3")) {
        const auto cases = oldCases();
        int exact = 0;
        for (size_t k = 0; k < cases.size(); ++k) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            const auto st = v12State(cases[k].p, cases[k].prog);
            TK_CHECK(c->loadState(st.data(), st.size()), "v1.2 state %d rejected", (int)k);
            for (int i = 0; i < 10; ++i) TK_CHECK(c->param(i) == cases[k].p[i], "v1.2 state %d: param %d changed", (int)k, i);
            TK_CHECK(c->param(pSafe) == 0.f && c->param(pGrit) == 0.f && c->param(pHarm) == 0.25f && c->param(pTight) == 0.30f,
                     "v1.2 state %d: new params not at their legacy values", (int)k);
            TK_CHECK(c->currentProgram() == cases[k].prog, "v1.2 state %d: program index lost", (int)k);
            auto y = renderOld(c.get(), cases[k]);
            const double db = rmsAll(y);
            const bool same = hashOf(y) == kV121[k].hash;
            exact += same;
            TK_CHECK(std::fabs(db - kV121[k].rms) < 1e-5, "v1.2 state %d renders %.6f dB, 1.2.1 rendered %.6f dB", (int)k, db, kV121[k].rms);
            TK_CHECK(same, "v1.2 state %d is not bit-identical to the 1.2.1 render", (int)k);
        }
        std::printf("compat VST3: %d/%d old states bit-identical to 1.2.1 (incl. 2 with automation of old params)\n", exact, (int)cases.size());
    }
    // (b) the 1.2.0 preset fingerprints (Growl/Clank off, 44.1 kHz) still hold for v1.2 states
    if (tk::section("compat.golden")) {
        static const double kGolden[6] = {-12.68991, -12.73616, -15.12792, -11.61982, -12.73635, -14.17595};
        for (int p = 0; p < 6; ++p) {
            float v[10];
            std::memcpy(v, kV12Presets[p], 40);
            v[6] = v[7] = 0.f;
            const auto st = v12State(v, p);
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->loadState(st.data(), st.size());
            c->prepare(44100, 256);
            c->reset();
            auto y = tk::run(c.get(), riff(44100, 2));
            const double db = tk::rmsDb(y, 22050, y.size());
            TK_CHECK(std::fabs(db - kGolden[p]) < 0.001, "v1.2 preset %d sound changed vs 1.2.0 (%.5f vs %.5f dB)", p, db, kGolden[p]);
        }
    }
    // (c) VST2: a host without chunks restores a v1.2 set param by param (maybe effSetProgram first, then
    //     setParameter 0..9) into a fresh instance, so the new params keep the selected factory program's values:
    //     LEVEL SAFE is ON. With the Default program the only difference to v1.2 is the Tighten type: switching
    //     LEVEL SAFE off is bit-identical. With any program, setting the four new controls to their legacy values
    //     (LEVEL SAFE off, HARMONICS 25, TIGHT 30, GRIT off) gives the exact v1.2 sound: the documented remedy.
    if (tk::section("compat.vst2")) {
        const auto cases = oldCases();
        double worstOn = 0;
        int remedyExact = 0;
        for (size_t k = 0; k < cases.size(); ++k) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->loadProgram(cases[k].prog);
            for (int i = 0; i < 10; ++i) c->setParam(i, cases[k].p[i]);
            TK_CHECK(c->param(pSafe) == 1.f, "VST2 restore: LEVEL SAFE should stay at its default (on)");
            auto yOn = renderOld(c.get(), cases[k]);
            const double dOn = rmsAll(yOn) - kV121[k].rms;
            c->setParam(pSafe, 0.f);
            auto yOff = renderOld(c.get(), cases[k]);
            const bool exactOff = hashOf(yOff) == kV121[k].hash;
            std::printf("compat VST2 case %2d (prog %d, in %s): LEVEL SAFE on %+5.2f dB vs 1.2.1, off %s\n", (int)k, cases[k].prog,
                        cases[k].level > 0.5 ? "hot " : "-20dB", dOn, exactOff ? "bit-identical" : "differs");
            if (cases[k].prog == 0) {
                TK_CHECK(exactOff, "VST2 restore case %d (Default program) with LEVEL SAFE off is not bit-identical", (int)k);
                worstOn = std::fmax(worstOn, std::fabs(dOn));
            }
            for (int i : {pHarm, pTight, pGrit, pSafe}) c->setParam(i, c->legacyValue(i));
            const bool exactRemedy = hashOf(renderOld(c.get(), cases[k])) == kV121[k].hash;
            remedyExact += exactRemedy;
            TK_CHECK(exactRemedy, "VST2 restore case %d (program %d): HARMONICS 25 / TIGHT 30 / GRIT off / LEVEL SAFE off "
                                  "is not bit-identical to 1.2.1", (int)k, cases[k].prog);
        }
        std::printf("compat VST2: remedy (new controls at legacy values) bit-identical in %d/%d cases, all programs\n",
                    remedyExact, (int)cases.size());
        std::printf("compat VST2: Default-program sets with LEVEL SAFE on: loudness within %.2f dB of 1.2.1\n", worstOn);
    }
    // (e) ADV "fold in" on old sets: v1.2 Tighten / Harm Trim move into TIGHT / HARMONICS, the sound stays
    //     (Mud Cut snapped by at most 0.24 dB at 300 Hz), and afterwards TIGHT 0 really means no tightening.
    if (tk::section("compat.fold")) {
        const auto cases = oldCases();
        double worst = -400;
        for (size_t k = 0; k < cases.size(); ++k) {
            if (cases[k].autom) continue;
            std::unique_ptr<PluginCore> a(createPluginCore()), b(createPluginCore());
            const auto st = v12State(cases[k].p, cases[k].prog);
            a->loadState(st.data(), st.size());
            b->loadState(st.data(), st.size());
            auto* view = dynamic_cast<LBassScopeSource*>(b.get());
            TK_CHECK(view != nullptr, "core does not expose the fold plan");
            int fp[8];
            float fv[8];
            const int n = view->foldPlan(fp, fv);
            for (int i = 0; i < n; ++i) b->setParam(fp[i], fv[i]);
            TK_CHECK(view->foldPlan(fp, fv) == 0, "fold in case %d is not complete after one click", (int)k);
            TK_CHECK(b->param(pTighten) == 0.30f && b->param(pHarmTrim) == 0.50f, "fold in case %d left a Tighten/Harm trim", (int)k);
            const auto ya = renderOld(a.get(), cases[k]), yb = renderOld(b.get(), cases[k]);
            double d = 0, sg = 0;
            for (size_t i = 0; i < ya.size(); ++i) { d += (double)(ya[i] - yb[i]) * (ya[i] - yb[i]); sg += (double)ya[i] * ya[i]; }
            const double rel = 10 * std::log10(d / sg + 1e-30);
            worst = std::fmax(worst, rel);
            TK_CHECK(rel < -35 && std::fabs(rmsAll(ya) - rmsAll(yb)) < 0.05, "fold in case %d changes the sound (%.1f dB)", (int)k, rel);
            // afterwards TIGHT alone sets the amount: TIGHT 0 renders like the old set with its Tighten at 0
            // (and the 300 Hz cut that TIGHT 0 leaves: Mud Cut - the TIGHT 30 share)
            b->setParam(pTight, 0.f);
            std::unique_ptr<PluginCore> r(createPluginCore());
            r->loadState(st.data(), st.size());
            r->setParam(pTighten, 0.f);
            r->setParam(pMud, std::fmax(0.f, b->param(pMud) - 0.25f));
            TK_CHECK(std::fabs(rmsAll(renderOld(b.get(), cases[k])) - rmsAll(renderOld(r.get(), cases[k]))) < 0.01,
                     "fold in case %d: TIGHT 0 does not remove the old tightening", (int)k);
        }
        std::printf("ADV fold in: old sets keep their sound (worst difference %.1f dB below the signal)\n", -worst);
    }
    // (d) automation of each old (hidden) param still changes the sound in a fresh v1.3 instance,
    //     and an old and a new param automated together never fight: the result does not depend on the order.
    if (tk::section("compat.automation")) {
        const auto in = riff(48000, 1.5);
        core->prepare(48000, 256);
        core->loadProgram(0);
        core->reset();
        const auto base = tk::run(core.get(), in);
        for (int p : {pFreq, pHarmTrim, pChar, pTighten, pMud, pMix}) {
            core->loadProgram(0);
            core->reset();
            auto y = runBlocks(core.get(), in, 256, [&](size_t pos) { core->setParam(p, (float)(0.5 + 0.5 * std::sin(pos / 48000.0 * 4))); });
            double d = 0, s = 0;
            for (size_t i = 0; i < y.size(); ++i) { d += (double)(y[i] - base[i]) * (y[i] - base[i]); s += (double)base[i] * base[i]; }
            const double rel = 10 * std::log10(d / s + 1e-30);
            std::printf("automating hidden %-10s: difference %.1f dB below the signal\n", core->info(p).name, -rel);
            TK_CHECK(rel > -40, "automation of old param %s has no audible effect", core->info(p).name);
        }
        const std::pair<int, int> pairs[] = {{pTighten, pTight}, {pMud, pTight}, {pChar, pGrit}, {pHarmTrim, pHarm}};
        for (auto pr : pairs) {
            auto render = [&](bool oldFirst) {
                core->loadProgram(0);
                core->reset();
                return runBlocks(core.get(), in, 256, [&](size_t pos) {
                    const float a = (float)(0.5 + 0.4 * std::sin(pos / 48000.0 * 5)), b = (float)(0.5 + 0.5 * std::sin(pos / 48000.0 * 3));
                    if (oldFirst) { core->setParam(pr.first, a); core->setParam(pr.second, b); }
                    else { core->setParam(pr.second, b); core->setParam(pr.first, a); }
                });
            };
            TK_CHECK(hashOf(render(true)) == hashOf(render(false)), "%s and %s fight (order-dependent result)",
                     core->info(pr.first).name, core->info(pr.second).name);
        }
    }

    // ---------------------------------------------------------------- v1.3 controls, measured
    // LEVEL SAFE: same tightening and loudness at -6 and -26 dB input; real tightening; loudness-neutral
    if (tk::section("safe.level")) {
        const double fs = 48000;
        struct M { double gain, spread, drop; };
        auto measure = [&](float safe, float tight, double level) {
            Dyn d = dynRiff(fs, level);
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pSafe, safe);
            core->setParam(pTight, tight);
            core->reset();
            auto y = tk::run(core.get(), d.x);
            auto lb = lowBand(y, fs);
            M m;
            m.gain = tk::rmsDb(y, 0, y.size()) - tk::rmsDb(d.x, 0, d.x.size());
            m.spread = meanOnsetPeakDb(lb, d.acc, fs) - meanOnsetPeakDb(lb, d.ghost, fs);
            m.drop = tk::rmsDb(lb, d.longNote + 4800, d.longNote + 9600) -
                     tk::rmsDb(lb, d.longNote + (size_t)(1.3 * fs), d.longNote + (size_t)(1.6 * fs));
            return m;
        };
        for (float safe : {0.f, 1.f}) {
            double maxLevelDep = 0, maxGain = 0;
            for (float t : {0.f, 0.3f, 0.5f, 0.7f, 1.f}) {
                const M hot = measure(safe, t, 1.0), low = measure(safe, t, 0.05);
                std::printf("%s TIGHT %.1f: gain %+5.2f / %+5.2f dB (hot / -26 dB), accent-ghost %5.2f / %5.2f dB, long-note drop %5.1f / %5.1f dB\n",
                            safe > 0.5f ? "LVL SAFE" : "v1.2    ", t, hot.gain, low.gain, hot.spread, low.spread, hot.drop, low.drop);
                maxLevelDep = std::fmax(maxLevelDep, std::fabs(hot.gain - low.gain));
                maxLevelDep = std::fmax(maxLevelDep, std::fabs(hot.spread - low.spread));
                maxGain = std::fmax(maxGain, std::fmax(std::fabs(hot.gain - measure(safe, 0.f, 1.0).gain), 0.0));
            }
            std::printf("%s: level dependence up to %.2f dB, loudness change over TIGHT up to %.2f dB\n",
                        safe > 0.5f ? "LVL SAFE" : "v1.2    ", maxLevelDep, maxGain);
            if (safe > 0.5f) {
                TK_CHECK(maxLevelDep < 0.3, "LEVEL SAFE tightening depends on input level (%.2f dB)", maxLevelDep);
                TK_CHECK(maxGain < 0.5, "LEVEL SAFE changes the loudness by %.2f dB over TIGHT", maxGain);
            }
        }
        const M t0 = measure(1.f, 0.f, 1.0), t7 = measure(1.f, 0.7f, 1.0), t1 = measure(1.f, 1.f, 0.05);
        TK_CHECK(t7.spread < t0.spread - 1.5, "LEVEL SAFE TIGHT 0.7 does not even out accents (%.2f -> %.2f dB)", t0.spread, t7.spread);
        TK_CHECK(t1.spread < t0.spread - 2.0, "LEVEL SAFE TIGHT 1 at -26 dB does not tighten (%.2f -> %.2f dB)", t0.spread, t1.spread);
        TK_CHECK(t7.drop < t0.drop - 1.0, "LEVEL SAFE TIGHT 0.7 does not keep long notes even (%.1f -> %.1f dB)", t0.drop, t7.drop);
    }
    // LEVEL SAFE over time (things a steady-state riff does not show):
    // (1) stop-start: 3 groups of 4 B0 accents with 1 s / 3 s rests, cold start after reset: the first hit of
    //     each group is within 1 dB of the 4th (it was 3.5-12 dB quieter in the first build)
    if (tk::section("safe.stopstart")) {
        const double fs = 48000;
        for (double rest : {1.0, 3.0}) {
            std::vector<float> in((size_t)(fs * (0.5 + 3 * (1.0 + rest))), 0.f);
            std::vector<size_t> on;
            for (int g = 0; g < 3; ++g)
                for (int k = 0; k < 4; ++k) {
                    on.push_back((size_t)((0.1 + g * (1.0 + rest) + k * 0.25) * fs));
                    addPluck(in, fs, on.back(), 30.87, 1.0, 0.2, 0.5, 1.0);
                }
            const auto li = lowBand(in, fs);
            for (float t : {0.3f, 0.7f, 1.f}) {
                core->prepare(fs, 256);
                neutral(core.get());
                core->setParam(pTight, t);
                core->reset();
                const auto lo = lowBand(tk::run(core.get(), in), fs);
                double worst = 0, lv[12];
                for (size_t j = 0; j < on.size(); ++j) {
                    const size_t a = on[j] + (size_t)(0.01 * fs), b = a + (size_t)(0.05 * fs);
                    lv[j] = rmsRange(lo, a, b) - rmsRange(li, a, b);
                    if (j % 4 == 3) worst = std::fmax(worst, std::fabs(lv[j - 3] - lv[j]));
                }
                std::printf("stop-start rest %.0f s TIGHT %.1f: hits 1-4 %+.1f %+.1f %+.1f %+.1f | %+.1f %+.1f %+.1f %+.1f dB, "
                            "worst 1st vs 4th %.2f dB\n", rest, t, lv[0], lv[1], lv[2], lv[3], lv[4], lv[5], lv[6], lv[7], worst);
                TK_CHECK(worst < 1.0, "LEVEL SAFE: first hit after reset/rest differs %.2f dB from the 4th (TIGHT %.1f)", worst, t);
            }
        }
    }
    // (2) moving TIGHT 0 <-> 1 mid-riff: every 250 ms window after the step within 1 dB of an instance that had
    //     the new TIGHT all along (the makeup lag gave a 1.5-2 s swell of up to 4 dB in the first build)
    if (tk::section("safe.step")) {
        const double fs = 48000;
        const auto in = chugRiff(fs, 6.0, 1.0);
        for (int dir = 0; dir < 2; ++dir) {
            const float from = dir ? 1.f : 0.f, to = dir ? 0.f : 1.f;
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pTight, to);
            core->reset();
            const auto ref = runBlocks(core.get(), in, 256, [](size_t) {});
            neutral(core.get());
            core->setParam(pTight, from);
            core->reset();
            const auto y = runBlocks(core.get(), in, 256, [&](size_t p) { if (p >= (size_t)(2 * fs)) core->setParam(pTight, to); });
            double worst = 0;
            for (size_t a = (size_t)(2 * fs); a + (size_t)(fs / 4) <= y.size(); a += (size_t)(fs / 4))
                worst = std::fmax(worst, std::fabs(rmsRange(y, a, a + (size_t)(fs / 4)) - rmsRange(ref, a, a + (size_t)(fs / 4))));
            std::printf("TIGHT step %.0f -> %.0f mid-riff: worst 250 ms window %.2f dB from the new steady state\n", from, to, worst);
            TK_CHECK(worst < 1.0, "LEVEL SAFE: moving TIGHT %.0f -> %.0f swells the loudness by %.2f dB", from, to, worst);
        }
    }
    // (3) one instance, hot then 30 dB quieter: once settled the quiet part tightens and sounds like in a fresh
    //     instance (the reference no longer freezes at the hot level)
    if (tk::section("safe.drop")) {
        const double fs = 48000;
        const Dyn hot = dynRiff(fs, 1.0), quiet = dynRiff(fs, 0.0316);
        const size_t L = quiet.x.size();
        const int reps = 4;
        std::vector<float> seq(hot.x), fresh;
        for (int r = 0; r < reps; ++r) { seq.insert(seq.end(), quiet.x.begin(), quiet.x.end()); fresh.insert(fresh.end(), quiet.x.begin(), quiet.x.end()); }
        for (float t : {0.7f, 1.f}) {
            auto last = [&](const std::vector<float>& x) {
                core->prepare(fs, 256);
                neutral(core.get());
                core->setParam(pTight, t);
                core->reset();
                const auto y = tk::run(core.get(), x);
                return std::vector<float>(y.end() - L, y.end());
            };
            const auto a = last(seq), b = last(fresh);
            const auto la = lowBand(a, fs), lb = lowBand(b, fs);
            const double ga = rmsAll(a) - rmsAll(quiet.x), gb = rmsAll(b) - rmsAll(quiet.x);
            const double sa = meanOnsetPeakDb(la, quiet.acc, fs) - meanOnsetPeakDb(la, quiet.ghost, fs);
            const double sb = meanOnsetPeakDb(lb, quiet.acc, fs) - meanOnsetPeakDb(lb, quiet.ghost, fs);
            std::printf("level drop -30 dB, TIGHT %.1f: gain %+.2f (after hot) / %+.2f (fresh) dB, accent-ghost %.2f / %.2f dB\n",
                        t, ga, gb, sa, sb);
            TK_CHECK(std::fabs(ga - gb) < 0.5 && std::fabs(sa - sb) < 0.5, "LEVEL SAFE does not follow a 30 dB level drop (TIGHT %.1f)", t);
        }
    }
    // (4) old v1.2 state: LEVEL SAFE switched on and off again during playback returns to the v1.2 output
    if (tk::section("safe.toggle")) {
        const auto cases = oldCases();
        const OldCase& oc = cases[4]; // v1.2 Djent Clank, hot
        const auto st = v12State(oc.p, oc.prog);
        const double fs = 48000;
        const auto in = riff(fs, 6.0, oc.level);
        auto render = [&](bool toggle) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->loadState(st.data(), st.size());
            c->prepare(fs, 256);
            c->reset();
            return runBlocks(c.get(), in, 256, [&](size_t p) {
                if (!toggle) return;
                if (p == 256 * 188) c->setParam(pSafe, 1.f);      // ~1 s
                else if (p == 256 * 375) c->setParam(pSafe, 0.f); // ~2 s
            });
        };
        const auto a = render(false), b = render(true);
        const size_t from = (size_t)(3 * fs); // 1 s after switching back
        double d = 0, sg = 0;
        for (size_t i = from; i < a.size(); ++i) { d += (double)(a[i] - b[i]) * (a[i] - b[i]); sg += (double)a[i] * a[i]; }
        const double rel = 10 * std::log10(d / sg + 1e-30);
        std::printf("old state, LEVEL SAFE on and off again: back to the v1.2 output %.0f dB below the signal\n", -rel);
        TK_CHECK(rel < -80, "old state: switching LEVEL SAFE on and off does not return to the v1.2 output (%.1f dB)", rel);
    }
    // TIGHT brings the 300 Hz mud cut along (0 at TIGHT 0, about -7 dB at 1)
    if (tk::section("mud")) {
        const double fs = 48000;
        std::vector<float> s((size_t)fs);
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float)(0.1 * std::sin(kPi2 * 300 * i / fs));
        double db[3];
        int k = 0;
        for (float t : {0.f, 0.3f, 1.f}) {
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pOut, 0.6f); // 0 dB
            core->setParam(pTight, t);
            core->reset();
            auto y = tk::run(core.get(), s);
            db[k++] = tk::toneDb(y, s.size() / 2, 300, fs) + 20.0;
        }
        std::printf("TIGHT 0 / 0.3 / 1: 300 Hz %+.1f / %+.1f / %+.1f dB\n", db[0], db[1], db[2]);
        TK_CHECK(std::fabs(db[0]) < 0.5 && db[1] < -2.0 && db[2] < -6.0 && db[2] > -8.5, "TIGHT mud cut curve off");
    }
    // HARMONICS: linear travel, 50 % clearly audible on a small speaker; GRIT swaps even for odd harmonics
    if (tk::section("harmonics.grit")) {
        const double fs = 48000;
        auto in = riff(fs, 2.0, 0.7);
        auto spk = [&](float h) {
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pHarm, h);
            core->reset();
            return tk::rmsDb(smallSpeaker(tk::run(core.get(), in), fs), 4800, in.size());
        };
        const double b = spk(0.f), q1 = spk(0.25f) - b, q2 = spk(0.5f) - b, q3 = spk(0.75f) - b, q4 = spk(1.f) - b;
        std::printf("HARMONICS small-speaker loudness 25/50/75/100%%: %+.1f / %+.1f / %+.1f / %+.1f dB\n", q1, q2, q3, q4);
        TK_CHECK(q1 > 0.2 && q2 > q1 + 0.5 && q3 > q2 + 0.5 && q4 > q3 + 0.5, "HARMONICS travel not useful everywhere");
        std::vector<float> s((size_t)fs * 2);
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float)(0.25 * std::sin(kPi2 * 41.2 * i / fs));
        double h2[2], h3[2];
        for (int g = 0; g < 2; ++g) {
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pHarm, 0.5f);
            core->setParam(pGrit, (float)g);
            core->reset();
            auto y = tk::run(core.get(), s);
            h2[g] = tk::toneDb(y, s.size() / 2, 82.4, fs);
            h3[g] = tk::toneDb(y, s.size() / 2, 123.6, fs);
        }
        std::printf("GRIT off/on: h2 %.1f / %.1f dB, h3 %.1f / %.1f dB\n", h2[0], h2[1], h3[0], h3[1]);
        TK_CHECK(h3[1] > h3[0] + 6 && h2[1] < h2[0] - 6, "GRIT does not swap even for odd harmonics");
        // ... at the same loudness: an A/B click on GRIT changes the colour, not the level (B0-E1 riff)
        const auto ch = chugRiff(fs, 4.0, 1.0);
        for (float h : {0.25f, 0.5f, 1.f}) {
            double g[2];
            for (int gr = 0; gr < 2; ++gr) {
                core->prepare(fs, 256);
                neutral(core.get());
                core->setParam(pHarm, h);
                core->setParam(pGrit, (float)gr);
                core->reset();
                g[gr] = rmsAll(tk::run(core.get(), ch));
            }
            std::printf("GRIT on vs off at HARMONICS %.0f%%: %+.2f dB\n", h * 100, g[1] - g[0]);
            TK_CHECK(std::fabs(g[1] - g[0]) < 0.2, "GRIT changes the loudness by %.2f dB at HARMONICS %.2f", g[1] - g[0], h);
        }
    }
    // factory presets: hidden params neutral (ADV off), LEVEL SAFE on, and as loud as the dry signal (K-weighted, as LUFS) on two
    // riffs with the spectrum of a real DI, equally at any input level. OUTPUT is set to the median of eight recorded DIs, which
    // differ among themselves by 1-4 dB (CLASSIC) and 3-5 dB (MODERN, it does more): hence 2 dB here and not 0.5, and
    // 3.5 on the E1 riff, which has hardly anything above 300 Hz.
    if (tk::section("presets", 15)) {
        const double fs = 48000;
        for (int p = 0; p < core->numPrograms(); ++p) {
            if (!tk::mine(p)) continue;
            core->loadProgram(p);
            for (int i : {pFreq, pHarmTrim, pChar, pTighten, pMud, pMix})
                TK_CHECK(std::fabs(core->param(i) - core->info(i).defaultValue) < 1e-6, "preset %d sets hidden param %d", p, i);
            TK_CHECK(core->param(pSafe) == 1.f, "preset %d has LEVEL SAFE off", p);
            TK_CHECK(core->param(pVoice) == (p < 6 ? 0.f : 1.f), "preset %d has the wrong VOICE", p);
            double g[4], pk = 0, sub = 0;
            int k = 0;
            for (double lv : {1.0, 0.1})
                for (int src = 0; src < 2; ++src) {
                    const auto x = likeDi(src ? dynRiff(fs, lv).x : chugRiff(fs, 6.0, lv), fs);
                    core->prepare(fs, 256);
                    core->loadProgram(p);
                    core->reset();
                    const auto y = tk::run(core.get(), x);
                    g[k++] = kDb(y) - kDb(x);
                    pk = std::fmax(pk, 20 * std::log10(tk::peakAbs(y) / tk::peakAbs(x)));
                    if (lv > 0.5 && src == 0) sub = subDb(y, fs) - subDb(x, fs);
                }
            std::printf("preset %-15s vs dry, K-weighted: B0 %+5.2f / E1 %+5.2f dB (hot), %+5.2f / %+5.2f dB (-20 dB); "
                        "peak %+.1f dB; sub <80 Hz %+5.2f dB\n", core->programName(p), g[0], g[1], g[2], g[3], pk, sub);
            for (int i = 0; i < 4; ++i) TK_CHECK(std::fabs(g[i]) < (i % 2 ? 3.5 : 2.0), "preset %d not loudness-matched (%.2f dB)", p, g[i]);
            TK_CHECK(std::fabs(g[0] - g[2]) < 0.3 && std::fabs(g[1] - g[3]) < 0.3, "preset %d depends on the input level", p);
            TK_CHECK(pk < 6.0, "preset %d raises the peaks by %.1f dB", p, pk);
        }
        // Sub Monster really has more sub than the dry bass now, and clearly more than Default
        if (tk::once()) {
            const auto x = likeDi(chugRiff(fs, 6.0, 1.0), fs);
            double sub[2];
            for (int k = 0; k < 2; ++k) {
                core->prepare(fs, 256);
                core->loadProgram(k * 3);
                core->reset();
                sub[k] = subDb(tk::run(core.get(), x), fs) - subDb(x, fs);
            }
            TK_CHECK(sub[1] > sub[0] + 2.0 && sub[1] > 2.0, "Sub Monster sub %.2f dB (Default %.2f dB)", sub[1], sub[0]);
        }
    }

    // ---------------------------------------------------------------- sets saved by 1.3
    // LEVEL SAFE off: bit-identical. LEVEL SAFE on: the same sound; only the first note over a noise floor, the
    // left / right linking and the aliasing of GROWL / CLANK were repaired (reference: rendered by the 1.3.0 source).
    if (tk::section("compat.v13")) {
        static const struct { double db[4]; uint64_t hash; } kRef[24] = {
            {{-13.3113, -16.0157, -24.6860, -42.2008}, 0xea8cf73f0de11f92ull},
            {{-30.1689, -32.7770, -42.4930, -61.9348}, 0x48ad9084878de658ull},
            {{-13.0461, -15.6866, -24.2126, -39.7892}, 0x4aab7a6f17cbb2ffull},
            {{-31.7505, -33.8706, -45.5297, -65.4548}, 0x658ebf795668b6ecull},
            {{-12.2284, -14.9475, -22.4673, -39.9298}, 0x3aedb97959d44d0full},
            {{-34.0853, -36.5672, -45.2322, -61.7601}, 0x5cf5f37849db8ef1ull},
            {{-8.6404, -14.2628, -16.4874, -35.0189}, 0xc2956f7cc282d33bull},
            {{-43.7066, -46.3139, -55.0708, -78.4850}, 0x1359794a11ff6309ull},
            {{-17.3009, -23.3912, -24.0858, -46.8711}, 0xb3875957fa9c10dfull},
            {{-37.4433, -39.4798, -52.4994, -75.0527}, 0x77f28ced77c856b4ull},
            {{-8.0159, -12.1025, -17.4147, -34.4527}, 0xdabcaf5dc408d5acull},
            {{-22.2563, -24.8655, -33.0374, -51.8391}, 0x1bf665465d90efabull},
            {{-15.0459, -18.0882, -25.3977, -42.2010}, 0xc9d073077002508cull},
            {{-35.0025, -38.2804, -45.2943, -61.9361}, 0x7db7a9e17f01860bull},
            {{-14.3773, -17.1483, -24.8079, -39.7893}, 0x05d4eacfa02a6dbeull},
            {{-34.7718, -37.1785, -47.3597, -65.4556}, 0xe7f90fc595c6bf16ull},
            {{-14.9551, -18.0936, -23.7394, -39.9301}, 0x3eee2b6a8bd7379cull},
            {{-34.6492, -37.2717, -45.3587, -61.7601}, 0x656f8a8b3c50ea3aull},
            {{-8.6404, -14.2628, -16.4874, -35.0189}, 0xc2956f7cc282d33bull},
            {{-52.2198, -55.8234, -61.1782, -78.4892}, 0x88996d21943ff15aull},
            {{-17.1891, -23.1557, -24.0732, -46.8732}, 0x1c6affc29a0dca40ull},
            {{-45.6996, -48.0750, -57.7995, -75.0533}, 0x77f6cacf95d87e61ull},
            {{-8.0159, -12.1025, -17.4147, -34.4527}, 0xdabcaf5dc408d5acull},
            {{-23.3639, -25.9758, -34.0782, -51.8407}, 0xff6f95e4c4f20a76ull},
        };
        const auto cs = cases13();
        int exact = 0;
        double worst = 0;
        for (size_t k = 0; k < cs.size(); ++k) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            const auto st = v13State(cs[k]);
            TK_CHECK(c->loadState(st.data(), st.size()), "1.3 state %d rejected", (int)k);
            for (int i = 0; i < 14; ++i) TK_CHECK(c->param(i) == cs[k].p[i], "1.3 state %d: param %d changed", (int)k, i);
            TK_CHECK(c->param(pVoice) == 0.f && c->param(pPunch) == 0.f && c->param(pCab) == 0.f, "1.3 state %d: VOICE / PUNCH / CAB not neutral", (int)k);
            TK_CHECK(c->currentProgram() == cs[k].prog, "1.3 state %d: program index lost", (int)k);
            c->prepare(48000, 256);
            c->reset();
            const auto y = runBlocks(c.get(), riff(48000, 2.0, k % 2 ? 0.1 : 1.0), 256, [](size_t) {});
            if (k < 12) {
                const bool same = hashOf(y) == kRef[k].hash;
                exact += same;
                TK_CHECK(same, "1.3 state %d (LEVEL SAFE off) is not bit-identical", (int)k);
            }
            const Bands b = bands(y, 48000);
            for (int i = 0; i < 4; ++i) {
                worst = std::fmax(worst, std::fabs(b.db[i] - kRef[k].db[i]));
                TK_CHECK(std::fabs(b.db[i] - kRef[k].db[i]) < 0.2, "1.3 state %d: band %d %.2f dB, was %.2f", (int)k, i, b.db[i], kRef[k].db[i]);
            }
        }
        std::printf("compat 1.3: %d/12 states with LEVEL SAFE off bit-identical, all 24 within %.3f dB per band\n", exact, worst);
        // The treble alone, 6-9 and 9-14 kHz, far below the whole signal (LEVEL SAFE on, a brighter riff): the cleaner shaper of
        // GROWL / CLANK must not make it louder. With one FIR for everything it was up to 1.6 and 3.4 dB too loud.
        static const double kTreble[12][2] = {
            {12.811, 0.427}, {-4.440, -16.055}, {24.755, 15.888}, {-16.057, -29.377},
            {25.004, 13.305}, {-16.600, -29.792}, {19.104, 7.181}, {-18.739, -31.218},
            {9.847, -0.682}, {-16.311, -26.974}, {23.444, 13.112}, {-16.598, -25.053}};
        double top[2] = {};
        for (int k = 0; k < 12; ++k) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            const auto st = v13State(cs[(size_t)k + 12]);
            c->loadState(st.data(), st.size());
            c->prepare(48000, 256);
            c->reset();
            const auto p = spectrum(runBlocks(c.get(), likeDi(chugRiff(48000, 3.0, k % 2 ? 0.1 : 1.0), 48000), 256, [](size_t) {}));
            double e[2] = {1e-20, 1e-20};
            for (size_t i = 0; i < p.size(); ++i) {
                const double f = i * 48000.0 / 65536;
                if (f >= 6000 && f < 14000) e[f >= 9000] += p[i];
            }
            for (int b = 0; b < 2; ++b) {
                const double d = 10 * std::log10(e[b]) - kTreble[k][b];
                top[b] = std::fmax(top[b], std::fabs(d));
                TK_CHECK(std::fabs(d) < (b ? 0.6 : 0.3), "1.3 state %d: %s kHz changed by %+.2f dB", k + 12, b ? "9-14" : "6-9", d);
            }
        }
        std::printf("compat 1.3, LEVEL SAFE on: 6-9 kHz within %.2f dB, 9-14 kHz within %.2f dB\n", top[0], top[1]);
        // VST2: the host selects the program and sets the parameters it knows. What it does not know must not change the
        // sound: 14..16 are neutral in the default and presets 1-6, and 10..13 of those presets are still the 1.3 values.
        for (int p = 0; p < 6; ++p) {
            for (int i : {pVoice, pPunch, pCab}) TK_CHECK(core->programValue(p, i) == 0.f && core->info(i).defaultValue == 0.f, "preset %d changes old VST2 sets (param %d)", p, i);
            for (int i = 10; i < 14; ++i) TK_CHECK(core->programValue(p, i) == kV13Presets[p][i], "preset %d: param %d is not the 1.3 value", p, i);
        }
    }
    // Every DI has a noise floor. The level reference used to settle on it, and the first note after it was ducked by up to
    // 10 dB; the same in rests and at the step from a quiet verse to a loud chorus (1.3 and before).
    if (tk::section("safe.noisefloor")) {
        const double fs = 48000;
        std::mt19937 rng(5);
        std::uniform_real_distribution<float> u(-1, 1);
        struct Case { const char* name; double floorDb, pre, rest, verse, limit; };
        const Case cs[] = {{"hum -75 dBFS before note 1", -75, 1.5, 0.3, 1.0, 1.5}, {"rumble -60 dBFS, 2 s rest", -60, 1.0, 2.0, 1.0, 1.5},
                           {"rumble -60 dBFS, 8 s rest", -60, 1.0, 8.0, 1.0, 1.5}, {"verse -12 dB, then chorus", -90, 0.5, 0.3, 0.25, 2.5}};
        for (const Case& q : cs) for (int voice = 0; voice < 2; ++voice) for (float t : {0.3f, 0.6f, 1.f}) {
            std::vector<float> in((size_t)(fs * (q.pre + 8 * 0.4 + q.rest + 2.5)), 0.f);
            const double a = std::pow(10.0, q.floorDb / 20);
            double lp = 0;
            for (size_t i = 0; i < in.size(); ++i) { lp += (u(rng) - lp) * 0.006; in[i] = (float)(a * (std::sin(kPi2 * 50 * i / fs) + 8 * lp)); }
            std::vector<size_t> on;
            double at = q.pre;
            for (int k = 0; k < 14; ++k, at += 0.35) {
                if (k == 8) at += q.rest;
                on.push_back((size_t)(at * fs));
                addPluck(in, fs, on.back(), 41.2, 1.0, 0.25, 0.4, k < 8 ? q.verse : 1.0);
            }
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pVoice, (float)voice);
            core->setParam(pTight, t);
            core->reset();
            const auto li = lowBand(in, fs), lo = lowBand(tk::run(core.get(), in), fs);
            auto gain = [&](int k) { const size_t s = on[k] + (size_t)(0.005 * fs), e = s + (size_t)(0.05 * fs); return rmsRange(lo, s, e) - rmsRange(li, s, e); };
            const double first = gain(0) - gain(7), after = gain(8) - gain(13);
            std::printf("%-27s VOICE %d TIGHT %.1f: note 1 %+.1f dB, first note after the rest %+.1f dB against the settled riff\n", q.name, voice, t, first, after);
            TK_CHECK(first > -q.limit && after > -q.limit && first < 3 && after < 3, "%s, VOICE %d, TIGHT %.1f: first notes %+.1f / %+.1f dB", q.name, voice, t, first, after);
        }
    }
    // one detector for both sides: TIGHT never moves the image (1.3: up to 5.8 dB)
    if (tk::section("stereo")) {
        const double fs = 48000;
        const auto l = chugRiff(fs, 4.0, 1.0);
        for (int voice = 0; voice < 2; ++voice) for (float t : {0.3f, 1.f}) {
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pVoice, (float)voice);
            core->setParam(pTight, t);
            core->setParam(pPunch, 0.5f);
            core->reset();
            std::vector<float> a(l), b(l.size());
            for (size_t i = 0; i < b.size(); ++i) b[i] = (float)(l[i] * 0.4 * (1 + 0.6 * std::sin(kPi2 * 1.3 * i / fs)));
            const std::vector<float> a0 = a, b0 = b;
            for (size_t p = 0; p + 256 <= a.size(); p += 256) { const float* in[2] = {&a[p], &b[p]}; float* out[2] = {&a[p], &b[p]}; core->process(in, out, 256); }
            const auto la = lowBand(a, fs), lb = lowBand(b, fs), la0 = lowBand(a0, fs), lb0 = lowBand(b0, fs);
            double worst = 0;
            for (size_t s = 9600; s + 9600 < a.size(); s += 4800) {
                if (rmsRange(la0, s, s + 4800) < -40) continue;
                worst = std::fmax(worst, std::fabs(rmsRange(la, s, s + 4800) - rmsRange(lb, s, s + 4800) - rmsRange(la0, s, s + 4800) + rmsRange(lb0, s, s + 4800)));
            }
            std::printf("stereo balance, VOICE %d TIGHT %.1f: worst shift %.2f dB\n", voice, t, worst);
            TK_CHECK(worst < 1.0, "TIGHT %.1f moves the image by %.2f dB (VOICE %d)", t, worst, voice);
        }
    }
    // MODERN: GROWL and CLANK only ever add (CLASSIC cuts up to -15 dB at 1.7-2.2 kHz and -9 dB around 5-6.5 kHz).
    // A quiet probe tone over a loud low note = the gain the plucked string noise gets.
    if (tk::section("modern.nonotch")) {
        const double fs = 48000;
        for (int which : {pClank, pGrowl}) for (float v : {0.4f, 0.65f, 1.f}) {
            double lo = 99;
            std::printf("MODERN %s %.2f, probe gain:", core->info(which).name, v);
            for (double f : {700.0, 1000.0, 1500.0, 1900.0, 2200.0, 3000.0, 4000.0, 5000.0, 6500.0}) {
                std::vector<float> x((size_t)fs * 2);
                for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(0.4 * std::sin(kPi2 * 41.2 * i / fs) + 0.00316 * std::sin(kPi2 * f * i / fs));
                double g[2];
                for (int on = 0; on < 2; ++on) {
                    core->prepare(fs, 256);
                    neutral(core.get());
                    core->setParam(pVoice, 1.f);
                    if (on) core->setParam(which, v);
                    core->reset();
                    g[on] = tk::toneDb(tk::run(core.get(), x), (size_t)fs, f, fs);
                }
                std::printf(" %.0f Hz %+.1f", f, g[1] - g[0]);
                lo = std::fmin(lo, g[1] - g[0]);
            }
            std::printf("\n");
            TK_CHECK(lo > -1.5, "MODERN %s %.2f cuts a hole of %.1f dB", core->info(which).name, v, lo);
        }
    }
    // MODERN CLANK lifts the pick at the start of a note as much as later (CLASSIC: 3-10 dB less, its level follower is late)
    if (tk::section("modern.pick")) {
        const double fs = 48000;
        std::vector<float> x((size_t)(fs * 2.5), 0.f), burst(x.size(), 0.f);
        addPluck(x, fs, (size_t)(0.5 * fs), 41.2, 1.0, 1.8, 1.0, 1.0);
        for (double t0 : {0.5, 1.3}) for (size_t i = 0; i < 2400; ++i) burst[(size_t)(t0 * fs) + i] = (float)(0.1 * std::exp(-(i / fs) / 0.004) * std::sin(kPi2 * 3000 * i / fs));
        for (size_t i = 0; i < x.size(); ++i) x[i] += burst[i];
        for (float v : {0.4f, 0.65f, 1.f}) {
            std::vector<float> y[2];
            for (int on = 0; on < 2; ++on) {
                core->prepare(fs, 256);
                neutral(core.get());
                core->setParam(pVoice, 1.f);
                if (on) core->setParam(pClank, v);
                core->reset();
                y[on] = tk::run(core.get(), x);
            }
            double g[2];
            for (int k = 0; k < 2; ++k) {
                const size_t s = (size_t)((k ? 1.3 : 0.5) * fs), n = (size_t)(0.012 * fs);
                auto top = [&](const std::vector<float>& z) { Biquad h1 = rbj(true, 2000, fs), h2 = h1; double e = 0; for (size_t i = s - 480; i < s + n; ++i) { const double o = h2.tick(h1.tick(z[i])); if (i >= s) e += o * o; } return 10 * std::log10(e + 1e-30); };
                g[k] = top(y[1]) - top(y[0]);
            }
            std::printf("MODERN CLANK %.2f: pick at the note start %+.1f dB, in the held note %+.1f dB\n", v, g[0], g[1]);
            TK_CHECK(g[0] > 9 * v && g[0] > g[1] - 2.0, "MODERN CLANK %.2f: pick attack only %+.1f dB (held note %+.1f)", v, g[0], g[1]);
        }
    }
    // MODERN HARMONICS works up the neck (CLASSIC fades out above E2: the layer is 23 dB under the note at D3)
    if (tk::section("modern.neck")) {
        const double fs = 48000;
        std::printf("MODERN HARMONICS 50, harmonics 2-6 against the note:");
        for (double f : {30.87, 41.2, 55.0, 82.4, 110.0, 146.8}) {
            std::vector<float> x((size_t)fs * 2);
            for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(0.25 * std::sin(kPi2 * f * i / fs));
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pVoice, 1.f);
            core->setParam(pHarm, 0.5f);
            core->reset();
            const auto y = tk::run(core.get(), x);
            double p = 0;
            for (int h = 2; h <= 6; ++h) p += std::pow(10.0, tk::toneDb(y, (size_t)fs, h * f, fs) / 10);
            const double rel = 10 * std::log10(p) - tk::toneDb(y, (size_t)fs, f, fs);
            std::printf(" %.0f Hz %+.1f", f, rel);
            TK_CHECK(rel > -12 && rel < 4, "MODERN HARMONICS at %.0f Hz: layer %+.1f dB", f, rel);
        }
        std::printf("\n");
    }
    // ---------------------------------------------------------------- every control, over its whole travel, on a riff with the
    // spectrum of a real DI, in both voices. spectral change in dB after level matching, per quarter of the travel
    if (tk::section("travel", 2)) {
        const double fs = 48000;
        const auto x = likeDi(chugRiff(fs, 4.0, 0.7), fs);
        for (int voice = 0; voice < 2; ++voice) {
            if (!tk::mine(voice)) continue;
            auto render = [&](std::initializer_list<std::pair<int, float>> set) {
                core->prepare(fs, 256);
                core->loadProgram(0);
                core->setParam(pVoice, (float)voice);
                for (auto& s : set) core->setParam(s.first, s.second);
                core->reset();
                return tk::run(core.get(), x);
            };
            auto change = [&](const std::vector<float>& a, const std::vector<float>& b) { return toneChange(a, b, fs); };
            for (int p : {pHarm, pGrowl, pClank, pSub, pTight, pPunch}) {
                std::vector<float> y[5];
                for (int k = 0; k < 5; ++k) y[k] = render({{p, k * 0.25f}});
                double d[4], least = 99;
                for (int k = 0; k < 4; ++k) { d[k] = change(y[k], y[k + 1]); least = std::fmin(least, d[k]); }
                const double full = change(y[0], y[4]);
                // CLASSIC HARMONICS is nearly inaudible on a real DI. That is the sound old sets have; MODERN is the repair.
                // PUNCH and TIGHT change the notes in time more than the average spectrum.
                const double lim = p == pPunch || p == pTight ? 0.02 : p == pHarm && !voice ? 0.05 : 0.2;
                std::printf("VOICE %d %-10s per quarter %.2f %.2f %.2f %.2f dB, whole travel %.2f dB\n", voice, core->info(p).name, d[0], d[1], d[2], d[3], full);
                TK_CHECK(least > lim, "VOICE %d: %s has a dead quarter (%.2f dB)", voice, core->info(p).name, least);
            }
            const double cab = change(render({}), render({{pCab, 1.f}})), grit = change(render({{pHarm, 0.5f}, {pGrowl, 0.5f}}), render({{pHarm, 0.5f}, {pGrowl, 0.5f}, {pGrit, 1.f}}));
            std::printf("VOICE %d CAB %.2f dB, GRIT %.2f dB (HARMONICS 50, GROWL 50)\n", voice, cab, grit);
            TK_CHECK(cab > 2 && grit > (voice ? 0.5 : 0.05), "VOICE %d: CAB %.2f / GRIT %.2f dB does too little", voice, cab, grit);
            if (voice) {
                const double h = rmsAll(smallSpeaker(render({{pHarm, 1.f}}), fs)) - rmsAll(smallSpeaker(render({{pHarm, 0.f}}), fs));
                std::printf("MODERN HARMONICS 0 -> 100 on a small speaker: %+.1f dB\n", h);
                TK_CHECK(h > 2.5, "MODERN HARMONICS adds only %+.1f dB on a small speaker", h);
            }
        }
        if (tk::once()) { // switching VOICE there and back leaves nothing behind
            core->prepare(fs, 256);
            core->loadProgram(0);
            core->reset();
            const auto a = tk::run(core.get(), x);
            core->reset();
            const auto b = runBlocks(core.get(), x, 256, [&](size_t p) { if (p == 256 * 100) core->setParam(pVoice, 1.f); if (p == 256 * 200) core->setParam(pVoice, 0.f); });
            double d = 0, sg = 0;
            for (size_t i = 256 * 600; i < a.size(); ++i) { d += (double)(a[i] - b[i]) * (a[i] - b[i]); sg += (double)a[i] * a[i]; }
            std::printf("VOICE there and back: %.0f dB under the signal 2 s later\n", -10 * std::log10(d / sg + 1e-30));
            TK_CHECK(10 * std::log10(d / sg + 1e-30) < -25, "VOICE there and back changes CLASSIC");
        }
    }
    // PUNCH: what it does to the level, 10 ms windows, every 1 ms: PUNCH p against PUNCH 0 (dB)
    auto punchGain = [&](const std::vector<float>& x, double fs, int voice, float p) {
        std::vector<float> y[2];
        for (int k = 0; k < 2; ++k) {
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pVoice, (float)voice);
            core->setParam(pPunch, k ? p : 0.f);
            core->reset();
            y[k] = tk::run(core.get(), x);
        }
        std::vector<double> g;
        const size_t ms = (size_t)(fs / 1000);
        for (size_t o = 0; o + 10 * ms < x.size(); o += ms) {
            const double a = rmsRange(y[0], o, o + 10 * ms), b = rmsRange(y[1], o, o + 10 * ms);
            g.push_back(a > -90 ? b - a : 0.0);
        }
        return g;
    };
    // highest gain in [a, b) ms
    auto topOf = [](const std::vector<double>& g, int a, int b) {
        double m = -99;
        for (int i = std::max(0, a); i < b && i < (int)g.size(); ++i) m = std::fmax(m, g[(size_t)i]);
        return m;
    };
    // A dense riff: every note rings until the next pick, so the level hardly moves. Before, PUNCH lifted only notes after a gap.
    if (tk::section("punch.dense", 2)) for (int voice = 0; voice < 2; ++voice) {
        if (!tk::mine(voice)) continue;
        double med[4];
        int k = 0;
        for (double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
            const Dense r = denseRiff(fs, 5.0, 1.0);
            const auto g = punchGain(r.x, fs, voice, 1.f);
            std::vector<double> lift, width;
            for (size_t n = 2; n + 1 < r.on.size(); ++n) {
                const int o = (int)(r.on[n] * 1000 / fs);
                const double body = topOf(g, o + 85, o + 135), d = topOf(g, o - 10, o + 40) - body;
                int w = 0;
                for (int i = o - 10; i < o + 90; ++i) w += g[(size_t)i] > body + 0.5 * d;
                lift.push_back(d);
                width.push_back(w);
            }
            std::sort(lift.begin(), lift.end());
            std::sort(width.begin(), width.end());
            med[k++] = lift[lift.size() / 2];
            std::printf("PUNCH 100, VOICE %d, %.0f Hz: dense riff, front against body: least %+.1f, median %+.1f, most %+.1f dB, %.0f ms long\n", voice, fs,
                        lift.front(), lift[lift.size() / 2], lift.back(), width[width.size() / 2]);
            TK_CHECK(lift.front() > 2.0 && lift[lift.size() / 2] > 4.0 && lift.back() < 7.0, "PUNCH: fronts in a dense riff %+.1f / %+.1f / %+.1f dB (VOICE %d)", lift.front(), lift[lift.size() / 2], lift.back(), voice);
            TK_CHECK(width[width.size() / 2] > 10 && width[width.size() / 2] < 60, "PUNCH: the front is %.0f ms long", width[width.size() / 2]);
        }
        for (double m : med) TK_CHECK(std::fabs(m - med[1]) < 0.5, "PUNCH depends on the sample rate (%.1f / %.1f dB)", m, med[1]);
        // half the knob is half the lift, and the input level does not matter
        const Dense hot = denseRiff(48000, 3.0, 1.0), soft = denseRiff(48000, 3.0, 0.05);
        const auto a = punchGain(hot.x, 48000, voice, 1.f), b = punchGain(soft.x, 48000, voice, 1.f), c = punchGain(hot.x, 48000, voice, 0.5f);
        double full = 0, quiet = 0, half = 0;
        for (size_t n = 2; n + 1 < hot.on.size(); ++n) {
            const int o = (int)(hot.on[n] / 48);
            full += topOf(a, o - 10, o + 40) - topOf(a, o + 85, o + 135);
            quiet += topOf(b, o - 10, o + 40) - topOf(b, o + 85, o + 135);
            half += topOf(c, o - 10, o + 40) - topOf(c, o + 85, o + 135);
        }
        TK_CHECK(std::fabs(quiet / full - 1) < 0.05 && half / full > 0.35 && half / full < 0.65, "PUNCH: -26 dB input %.2f, half the knob %.2f of the lift", quiet / full, half / full);
    }
    // The loudness stays, whether the notes are dense, chugged or far apart.
    if (tk::section("punch.level", 2)) for (int voice = 0; voice < 2; ++voice) {
        if (!tk::mine(voice)) continue;
        const double fs = 48000;
        std::vector<float> sparse((size_t)(fs * 10), 0.f);
        for (int n = 0; n < 9; ++n) addPluck(sparse, fs, (size_t)((0.1 + n * 1.1) * fs), n % 3 ? 41.2 : 55.0, 1.0, 1.0, 0.5, 1.0);
        const std::vector<float> in[5] = {denseRiff(fs, 10.0, 1.0).x, likeDi(chugRiff(fs, 10.0, 1.0), fs), likeDi(sparse, fs),
                                          denseRiff(fs, 10.0, 1.0, 60.0 / 180 / 4).x, denseRiff(fs, 10.0, 1.0, 60.0 / 200 / 4).x};
        double d[5];
        for (int k = 0; k < 5; ++k) {
            double l[2];
            for (int p = 0; p < 2; ++p) {
                core->prepare(fs, 256);
                core->loadProgram(0);
                core->setParam(pVoice, (float)voice);
                core->setParam(pPunch, (float)p);
                core->reset();
                l[p] = kDb(tk::run(core.get(), in[k]));
            }
            d[k] = l[1] - l[0];
            TK_CHECK(std::fabs(d[k]) < (k == 1 ? 0.7 : 0.5), "PUNCH changes the loudness by %+.2f dB (riff %d, VOICE %d)", d[k], k, voice);
        }
        std::printf("PUNCH 0 -> 100, VOICE %d: loudness %+.2f dB (dense), %+.2f dB (chugs), %+.2f dB (far apart), %+.2f / %+.2f dB (sixteenths at 180 / 200 bpm)\n", voice, d[0], d[1], d[2], d[3], d[4]);
    }
    // What must not be taken for a pick: a ringing note, two strings beating, tremolo, finger slides, fret clicks in a rest.
    if (tk::section("punch.false", 2)) for (int voice = 0; voice < 2; ++voice) {
        if (!tk::mine(voice)) continue;
        const double fs = 48000;
        std::mt19937 rng(5);
        std::uniform_real_distribution<float> u(-1, 1);
        const char* const what[] = {"low B held", "two strings beating", "tremolo", "finger slides", "fret clicks", "slides on a dark note"};
        for (int k = 0; k < 6; ++k) {
            std::vector<float> x((size_t)(fs * 5), 0.f);
            if (k == 4) { addPluck(x, fs, 4800, 41.2, 1.0, 1.4, 0.5, 1.0); addPluck(x, fs, 192000, 41.2, 1.0, 0.9, 0.5, 1.0); }
            else {
                addPluck(x, fs, 4800, k == 0 ? 30.9 : k == 5 ? 41.2 : 55.0, 1.0, 4.8, k == 5 ? 1.0 : 2.0, 0.7);
                if (k == 1) addPluck(x, fs, 4800, 55.5, 1.0, 4.8, 2.0, 0.6);
            }
            Biquad hp = rbj(true, 900, fs), lp = rbj(false, 4000, fs);
            for (size_t i = 0; i < x.size(); ++i) {
                const double t = i / fs, r = u(rng);
                if (k == 2) x[i] *= (float)(1 + 0.15 * std::sin(kPi2 * 5 * t)) /* 2.6 dB */;
                const double noise = lp.tick(hp.tick(r));
                if (k == 3) for (double t0 : {1.5, 2.3, 3.4}) if (t > t0 && t < t0 + 0.3) x[i] += (float)(0.03 * std::sin(kPi2 * (t - t0) / 0.6) * noise);
                if (k == 5) for (double t0 : {1.9, 3.1, 4.2}) if (t > t0 && t < t0 + 0.3) x[i] += (float)(0.008 * std::sin(kPi2 * (t - t0) / 0.6) * noise);
                if (k == 4) for (double t0 : {1.9, 2.2, 2.7, 3.2}) if (t > t0 && t < t0 + 0.03) x[i] += (float)(0.012 * std::exp(-(t - t0) / 0.004) * r);
            }
            const auto g = punchGain(x, fs, voice, 1.f);
            double lo = 99;
            for (int i = 1200; i < 1400; ++i) lo = std::fmin(lo, g[(size_t)i]);
            const double first = topOf(g, 90, 150) - lo, later = topOf(g, 250, k == 4 ? 3990 : 4800) - lo;
            std::printf("PUNCH 100, VOICE %d, %s: first pick %+.1f dB, after that at most %+.1f dB\n", voice, what[k], first, later);
            TK_CHECK(first > 3.5, "PUNCH misses the pick of: %s (%+.1f dB, VOICE %d)", what[k], first, voice);
            TK_CHECK(later < 1.0, "PUNCH takes this for a pick: %s (%+.1f dB, VOICE %d)", what[k], later, voice);
        }
    }
    // A low power chord beats while it rings, through distortion by several dB. That is one pick, not twenty.
    if (tk::section("punch.chord", 2)) for (int voice = 0; voice < 2; ++voice) {
        if (!tk::mine(voice)) continue;
        const double fs = 48000, root[3] = {41.2, 23.1, 55.0};
        for (int k = 0; k < 9; ++k) { // three chords: clean, pushed, distorted
            std::vector<double> c((size_t)(fs * 5), 0.0);
            for (double f0 : {root[k % 3], root[k % 3] * 1.4983})
                for (int h = 1; h * f0 < 7000; ++h) {
                    const double f = h * f0 * std::sqrt(1 + 8e-5 * h * h);
                    const std::complex<double> turn = std::polar(std::exp(-(0.5 + h * 0.12) / fs), kPi2 * f / fs);
                    std::complex<double> z = std::polar(0.18 / h, h * h * 0.7);
                    for (size_t i = 4800; i < c.size(); ++i) { c[i] += z.imag() * std::fmin(1.0, (i - 4800) / 240.0); z *= turn; }
                }
            std::vector<float> x(c.size());
            Biquad hp = rbj(true, 90, fs), lp = rbj(false, 4800, fs);
            for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(k < 3 ? c[i] : 0.3 * lp.tick(std::tanh((k < 6 ? 6.0 : 30.0) * hp.tick(c[i]))));
            const auto g = punchGain(x, fs, voice, 1.f);
            double lo = 99;
            for (int i = 400; i < 4800; ++i) lo = std::fmin(lo, g[(size_t)i]);
            int swings = 0;
            bool up = false;
            for (int i = 200; i < 4800; ++i) {
                if (!up && g[(size_t)i] > lo + 2.0) { up = true; ++swings; }
                if (up && g[(size_t)i] < lo + 1.0) up = false;
            }
            const double first = topOf(g, 90, 150) - lo;
            std::printf("PUNCH 100, VOICE %d, fifth on %.0f Hz, %s: first pick %+.1f dB, then %d swings\n", voice, root[k % 3], k < 3 ? "clean" : k < 6 ? "pushed" : "distorted", first, swings);
            TK_CHECK(first > 3.5 && swings <= (k < 6 ? 0 : 3), "PUNCH flutters on a ringing chord: first pick %+.1f dB, then %d swings (chord %d, VOICE %d)", first, swings, k, voice);
        }
    }
    // A soft part right after a loud one.
    if (tk::section("punch.soft", 2)) for (int voice = 0; voice < 2; ++voice) {
        if (!tk::mine(voice)) continue;
        const double fs = 48000;
        for (double down : {12.0, 15.0, 18.0}) {
            const Dense r = denseRiff(fs, 8.0, 1.0);
            std::vector<float> x = r.x;
            const size_t turn = r.on[26]; // 4 s
            for (size_t i = turn; i < x.size(); ++i) x[i] *= (float)std::pow(10.0, -down / 20);
            const auto g = punchGain(x, fs, voice, 1.f);
            int lifted = 0, all = 0;
            for (size_t n = 26; r.on[n] < turn + (size_t)(2 * fs); ++n, ++all) {
                const int o = (int)(r.on[n] * 1000 / fs);
                lifted += topOf(g, o - 10, o + 40) - topOf(g, o + 85, o + 135) >= 2.0;
            }
            std::printf("PUNCH 100, VOICE %d, a part %.0f dB softer: %d of %d picks lifted in its first 2 s\n", voice, down, lifted, all);
            TK_CHECK(lifted >= all * 2 / 3, "PUNCH: only %d of %d picks lifted in a part %.0f dB softer (VOICE %d)", lifted, all, down, voice);
        }
    }
    // A programmed sub has no overtones: its start is lifted all the same, and the lift itself does not click.
    if (tk::section("punch.sub")) for (int voice = 0; voice < 2; ++voice) {
        const double fs = 48000;
        std::vector<float> x((size_t)(fs * 3), 0.f);
        for (int n = 0; n < 4; ++n)
            for (size_t i = 0; i < (size_t)(0.6 * fs); ++i) {
                const double t = i / fs, e = std::fmin(1.0, t / 0.02) * std::fmin(1.0, (0.6 - t) / 0.05);
                x[(size_t)((0.1 + 0.7 * n) * fs) + i] = (float)(0.4 * e * e * (3 - 2 * e) * std::sin(kPi2 * 45 * t));
            }
        const auto g = punchGain(x, fs, voice, 1.f);
        const double lift = topOf(g, 800, 860) - topOf(g, 1000, 1300);
        double click[2];
        for (int p = 0; p < 2; ++p) {
            core->prepare(fs, 256);
            neutral(core.get());
            core->setParam(pVoice, (float)voice);
            core->setParam(pPunch, (float)p);
            core->reset();
            const auto y = tk::run(core.get(), x);
            Biquad a = rbj(true, 500, fs), b = a;
            double m = 0;
            for (float v : y) m = std::fmax(m, std::fabs(b.tick(a.tick(v))));
            click[p] = 20 * std::log10(m / tk::peakAbs(x));
        }
        std::printf("PUNCH 100, VOICE %d, sine sub: start %+.1f dB, above 500 Hz %.0f -> %.0f dB under the sub\n", voice, lift, click[0], click[1]);
        TK_CHECK(lift > 3.5, "PUNCH does not lift a sub (%+.1f dB, VOICE %d)", lift, voice);
        TK_CHECK(click[1] < -30, "PUNCH clicks on a sub (%.0f dB, VOICE %d)", click[1], voice);
    }
    // Turned up during a held note it waits for the next pick. Turned back to 0 it leaves nothing behind.
    if (tk::section("punch.move")) for (int voice = 0; voice < 2; ++voice) {
        const double fs = 48000;
        const Dense r = denseRiff(fs, 3.0, 1.0);
        const std::vector<float>& x = r.x;
        std::vector<float> y[2];
        const size_t up = (r.on[5] + 2400) / 48 * 48, down = up + 48000, next = r.on[6];
        for (int k = 0; k < 2; ++k) {
            core->prepare(fs, 48);
            neutral(core.get());
            core->setParam(pVoice, (float)voice);
            core->reset();
            y[k] = runBlocks(core.get(), x, 48, [&](size_t p) { if (k && p == up) core->setParam(pPunch, 1.f); if (k && p == down) core->setParam(pPunch, 0.f); });
        }
        double held = -99;
        for (size_t o = up; o + 480 < next - 480; o += 48) held = std::fmax(held, rmsRange(y[1], o, o + 480) - rmsRange(y[0], o, o + 480));
        const double lift = rmsRange(y[1], next + 240, next + 1440) - rmsRange(y[0], next + 240, next + 1440);
        double rest = 0;
        for (size_t i = down + 24000; i < x.size(); ++i) rest = std::fmax(rest, std::fabs((double)y[1][i] - y[0][i]));
        std::printf("PUNCH turned up during a note, VOICE %d: %+.1f dB in that note, %+.1f dB at the next pick, %g left after turning it back\n", voice, held, lift, rest);
        TK_CHECK(held < 0.5 && lift > 2.5 && rest < 1e-6, "PUNCH moved: %+.1f / %+.1f dB, rest %g (VOICE %d)", held, lift, rest, voice);
    }
    // VOICE back within the 60 ms in which the new engine warms up (presets browsed fast, undo, automation): both engines went on
    // running, at twice the CPU and with PUNCH at double speed. Afterwards it must sound as if nothing had happened.
    if (tk::section("voice.flip")) {
        const auto x = likeDi(chugRiff(48000, 4.0, 1.0), 48000);
        double worst = -300;
        for (int prog : {2, 6, 8})
            for (int ms : {5, 30, 50, 70}) {
                std::vector<float> y[2];
                for (int k = 0; k < 2; ++k) {
                    core->prepare(48000, 48);
                    core->loadProgram(prog);
                    core->setParam(pPunch, 0.6f);
                    core->reset();
                    const float v = core->param(pVoice);
                    y[k] = runBlocks(core.get(), x, 48, [&](size_t p) {
                        if (k && p == 48000) core->setParam(pVoice, 1.f - v);
                        if (k && p == 48000 + (size_t)ms * 48) core->setParam(pVoice, v);
                    });
                }
                for (size_t i = 0; i < x.size(); ++i) y[1][i] -= y[0][i];
                const double d = rmsRange(y[1], 72000, x.size()) - rmsRange(y[0], 72000, x.size());
                worst = std::fmax(worst, d);
                TK_CHECK(d < -100, "preset %d: VOICE away and back in %d ms leaves a difference of %.0f dB", prog, ms, d);
            }
        std::printf("VOICE away and back: difference afterwards %.0f dB\n", worst);
    }
    // From a MODERN to a CLASSIC preset: MODERN is heard for another 60 ms. It must not do that with the GROWL, CLANK and OUTPUT of
    // the new preset (up to 12 dB too loud at 1-8 kHz).
    if (tk::section("voice.burst")) {
        const auto x = likeDi(chugRiff(48000, 2.0, 1.0), 48000);
        auto render = [&](int a, int b, size_t at) {
            core->prepare(48000, 48);
            core->loadProgram(a);
            core->reset();
            return runBlocks(core.get(), std::vector<float>(x.begin(), x.begin() + (std::ptrdiff_t)at + 4800), 48, [&](size_t p) { if (p == at && b >= 0) core->loadProgram(b); });
        };
        auto mid = [&](std::vector<float> y, size_t at, bool all) { // level of the 58 ms after the switch, 1-8 kHz or everything
            Biquad h = rbj(true, 1000, 48000), l = rbj(false, 8000, 48000);
            if (!all) for (float& v : y) v = (float)l.tick(h.tick(v));
            return rmsRange(y, at + 480, at + 58 * 48);
        };
        double worst[2] = {-300, -300};
        for (size_t at : {48000u, 62400u}) {
            double still[15][2];
            for (int p = 0; p < 15; ++p) { const auto y = render(p, -1, at); for (int q = 0; q < 2; ++q) still[p][q] = mid(y, at, q); }
            for (int a = 6; a < 15; ++a)
                for (int b = 0; b < 6; ++b) {
                    const auto y = render(a, b, at);
                    for (int q = 0; q < 2; ++q) {
                        const double d = mid(y, at, q) - std::fmax(still[a][q], still[b][q]);
                        worst[q] = std::fmax(worst[q], d);
                        TK_CHECK(d < 2.0, "preset %d to %d: burst of %+.1f dB (%s)", a, b, d, q ? "whole signal" : "1-8 kHz");
                    }
                }
        }
        std::printf("MODERN to CLASSIC preset: at most %+.1f dB at 1-8 kHz, %+.1f dB in all, over the louder one\n", worst[0], worst[1]);
    }
    // values for the editor: the OUT meter sees both sides (1.3 showed L + R, so nothing for L = -R), and clips at 1
    if (tk::section("meters")) {
        auto* view = dynamic_cast<LBassScopeSource*>(core.get());
        TK_CHECK(view != nullptr, "no display data");
        core->prepare(48000, 256);
        core->loadProgram(7); // Drop Tuned Wall: every layer is on
        core->reset();
        auto l = chugRiff(48000, 1.0, 1.0);
        std::vector<float> r(l);
        for (float& v : r) v = -v;
        double pk = 0;
        for (size_t p = 0; p + 256 <= l.size(); p += 256) {
            const float* in[2] = {&l[p], &r[p]};
            float* out[2] = {&l[p], &r[p]};
            core->process(in, out, 256);
            pk = std::fmax(pk, std::fmax(tk::peakAbs(l, p, p + 256), tk::peakAbs(r, p, p + 256)));
            TK_CHECK(view->meter(LBassScopeSource::kOut) >= (float)tk::peakAbs(l, p, p + 256), "OUT meter under the peak");
            TK_CHECK(view->meter(LBassScopeSource::kOut) <= (float)pk * 1.0001f, "OUT meter over the peak");
        }
        for (int m = LBassScopeSource::kLow; m <= LBassScopeSource::kClank; ++m) TK_CHECK(view->meter((LBassScopeSource::Meter)m) > 1e-3f, "meter %d shows nothing", m);
        TK_CHECK(view->specWrite() > 20000 && view->scopeWrite() > 5000, "display buffers do not run");
        TK_CHECK(core->tailSamples() > 0, "no tail reported");
        // the TIGHT meter is the gain of the low band, also with the Tighten of a v1.2 set (it stood at 0 there). 30 Hz on one
        // side only: the louder side counts.
        for (float voice : {0.f, 1.f}) for (float safe : {0.f, 1.f}) for (double lv : {0.5, 0.02}) {
            core->prepare(48000, 256);
            neutral(core.get());
            core->setParam(pVoice, voice);
            core->setParam(pSafe, safe);
            core->setParam(pTight, 1.f);
            core->setParam(pSub, 2.f / 3.f); // 0 dB
            core->setParam(pOut, 0.6f);      // 0 dB
            core->reset();
            std::vector<float> a(256), b(256, 0.f);
            double si = 0, so = 0, mt = 0;
            for (int k = 0; k < 750; ++k) {
                for (int i = 0; i < 256; ++i) { a[i] = (float)(lv * std::sin(kPi2 * 30 * (k * 256 + i) / 48000.0)); b[i] = 0.1f * a[i]; if (k >= 375) si += (double)a[i] * a[i]; }
                const float* in[2] = {b.data(), a.data()};
                float* out[2] = {b.data(), a.data()};
                core->process(in, out, 256);
                if (k >= 375) { for (float v : a) so += (double)v * v; mt += view->meter(LBassScopeSource::kTightDb) / 375; }
            }
            const double real = 10 * std::log10(so / si);
            std::printf("TIGHT meter, VOICE %d, LEVEL SAFE %d, peak %.2f: %+.1f dB, real gain %+.1f dB\n", (int)voice, (int)safe, lv, mt, real);
            TK_CHECK(std::fabs(mt - real) < 1.0, "TIGHT meter shows %+.1f dB, the low end moves by %+.1f dB", mt, real);
        }
    }
    // Aliasing on what a bass plays: notes with harmonics up to 9 kHz. Everything off the harmonic grid above 2 kHz, against the
    // signal there. (A loud 1-2 kHz sine into MODERN GROWL + GRIT folds to -33 dBc: that is a fuzz, and not a bass note.)
    if (tk::section("alias.notes", 15)) for (int p = 0; p < core->numPrograms(); ++p) {
        if (!tk::mine(p)) continue;
        double worst = -300;
        for (double fs : {44100.0, 48000.0}) for (double f0 : {41.37, 98.13, 196.7}) {
            std::vector<float> x((size_t)(fs * 1.5));
            for (size_t i = 0; i < x.size(); ++i) {
                double s = 0;
                for (int h = 1; h * f0 < 9000; ++h) s += std::sin(kPi2 * std::fmod(f0 * h * (double)i / fs, 1.0) + h * h) / std::pow(h, 1.3);
                x[i] = (float)(0.15 * s);
            }
            core->prepare(fs, 256);
            core->loadProgram(p);
            core->reset();
            worst = std::fmax(worst, offGridDb(tk::run(core.get(), x), fs, f0));
        }
        std::printf("alias on bass notes, %-15s worst %.1f dB\n", core->programName(p), worst);
        TK_CHECK(worst < -50, "%s: folded harmonics %.1f dB on a bass note", core->programName(p), worst);
    }

    // parameter steps must not click: 41.2 Hz + 900 Hz, every param jumped 0<->1 at a block edge
    if (tk::section("steps", 2 * kNum)) {
        const size_t N = 48128, at = 24064;
        for (int item = 0; item < 2 * core->numParams(); ++item) {
            if (!tk::mine(item)) continue;
            const int pi = item / 2, voice = item % 2;
            double worst = 0, steady = 0;
            for (int ph = 0; ph < 4; ++ph)
                for (int dir = 0; dir < 2; ++dir) {
                    core->prepare(48000, 256);
                    core->loadProgram(0);
                    core->setParam(pVoice, (float)voice);
                    core->setParam(pi, dir ? 1.f : 0.f);
                    core->reset();
                    std::vector<float> in(N);
                    for (size_t i = 0; i < N; ++i)
                        in[i] = (float)(0.5 * std::sin(kPi2 * 41.2 * (i + ph * 97) / 48000.0) + 0.1 * std::sin(kPi2 * 900.0 * i / 48000.0));
                    auto y = runBlocks(core.get(), in, 256, [&](size_t p) { if (p == at) core->setParam(pi, dir ? 0.f : 1.f); });
                    steady = std::fmax(steady, std::fmax(maxD2(y, 12000, at - 64), maxD2(y, at + 4800, N)));
                    worst = std::fmax(worst, maxD2(y, at - 64, at + 4800));
                }
            std::printf("step %-10s VOICE %d x%.2f\n", core->info(pi).name, voice, worst / steady);
            TK_CHECK(worst < 3.0 * steady, "%s step clicks (x%.1f, VOICE %d)", core->info(pi).name, worst / steady, voice);
        }
    }

    // aliasing of the Growl/Clank shapers at 44.1 kHz: 3.5 kHz + 41.2 Hz, folded partials vs fundamental
    if (tk::section("alias.sine")) for (int which : {6, 7}) {
        const double fs = 44100, f0 = 3500;
        core->prepare(fs, 256);
        core->loadProgram(0);
        core->setParam(pHarm, 0.f);
        core->setParam(6, 0.f);
        core->setParam(7, 0.f);
        core->setParam(which, 1.f);
        core->reset();
        std::vector<float> in((size_t)fs * 2);
        for (size_t i = 0; i < in.size(); ++i) in[i] = (float)(0.3 * std::sin(kPi2 * f0 * i / fs) + 0.3 * std::sin(kPi2 * 41.2 * i / fs));
        auto y = tk::run(core.get(), in);
        const double ref = tk::toneDb(y, in.size() / 2, f0, fs);
        double worst = -300;
        for (int k = 7; k <= 40; ++k) {
            double fa = std::fmod(k * f0, fs);
            if (fa > fs / 2) fa = fs - fa;
            bool harm = fa < 100;
            for (int j = 1; j * f0 < fs / 2; ++j) harm = harm || std::fabs(j * f0 - fa) < 60;
            if (!harm) worst = std::fmax(worst, tk::toneDb(y, in.size() / 2, fa, fs) - ref);
        }
        std::printf("alias %s=1 @44.1k: %.1f dBc\n", which == 6 ? "Growl" : "Clank", worst);
        TK_CHECK(worst < (which == 6 ? -55.0 : -40.0), "%s aliasing too high (%.1f dBc)", which == 6 ? "Growl" : "Clank", worst);
    }

    // block size independence (1 vs 4096) for static settings, both Tighten types
    if (tk::section("blocks")) for (float voice : {0.f, 1.f}) for (float safe : {0.f, 1.f}) {
        auto in = riff(48000, 1);
        core->prepare(48000, 4096);
        core->loadProgram(2);
        core->setParam(pSafe, safe);
        core->setParam(pVoice, voice);
        core->setParam(pPunch, voice * 0.5f);
        core->setParam(pCab, voice);
        core->reset();
        auto a = runBlocks(core.get(), in, 1, [](size_t) {});
        core->reset();
        auto b = runBlocks(core.get(), in, 4096, [](size_t) {});
        double d = 0;
        for (size_t i = 0; i < a.size(); ++i) d = std::fmax(d, std::fabs(a[i] - b[i]));
        TK_CHECK(d == 0.0, "block size changes output (max diff %g, LEVEL SAFE %d, VOICE %d)", d, (int)safe, (int)voice);
    }

    // NaN / Inf input recovers
    if (tk::section("badinput")) {
        core->prepare(48000, 256);
        for (int voice = 0; voice < 2; ++voice) {
            core->loadProgram(0);
            core->setParam(pVoice, (float)voice);
            core->setParam(pPunch, voice * 0.5f);
            core->setParam(pCab, (float)voice);
            core->reset();
            auto in = riff(48000, 1);
            in[1000] = std::nanf("");
            in[2000] = INFINITY;
            in[3000] = 1e30f;
            auto y = tk::run(core.get(), in);
            TK_CHECK(tk::allFinite(y), "non-finite output after NaN/Inf input");
            TK_CHECK(tk::rmsDb(y, 24000, y.size()) > -40.0, "no recovery after NaN input");
        }
    }

    // garbage / truncated state never crashes and never leaves params out of range
    if (tk::section("garbage")) {
        std::unique_ptr<PluginCore> other(createPluginCore());
        core->loadProgram(3);
        auto good = core->saveState();
        std::mt19937 rng(7);
        for (int k = 0; k < 500; ++k) {
            std::vector<uint8_t> junk(rng() % 200);
            for (auto& b : junk) b = (uint8_t)rng();
            if ((k & 1) && junk.size() >= good.size()) std::copy(good.begin(), good.begin() + 8, junk.begin());
            other->loadState(junk.data(), junk.size());
        }
        for (size_t len = 0; len < good.size(); ++len) other->loadState(good.data(), len);
        bool inRange = true;
        for (int i = 0; i < other->numParams(); ++i) inRange = inRange && other->param(i) >= 0.f && other->param(i) <= 1.f;
        TK_CHECK(inRange, "garbage state produced out-of-range params");
    }

    // value texts
    if (tk::section("texts")) {
        char buf[32];
        core->formatParam(pMud, 0.f, buf, sizeof buf);
        TK_CHECK(std::string(buf) == "0.0", "Mud Cut 0 shows '%s'", buf);
        core->formatParam(pGrit, 1.f, buf, sizeof buf);
        TK_CHECK(std::string(buf) == "Odd", "GRIT on shows '%s'", buf);
        core->formatParam(pSafe, 0.f, buf, sizeof buf);
        TK_CHECK(std::string(buf) == "Off", "LVL SAFE off shows '%s'", buf);
        core->formatParam(pVoice, 1.f, buf, sizeof buf);
        TK_CHECK(std::string(buf) == "Modern", "VOICE on shows '%s'", buf);
        for (int i = 0; i < core->numParams(); ++i)
            for (int k = 0; k <= 1000; ++k) { core->formatParam(i, k / 1000.f, buf, sizeof buf); TK_CHECK(std::strcmp(buf, "-0.0") != 0, "%s shows -0.0 at %.3f", core->info(i).name, k / 1000.0); }
    }

    if (tk::section("cpu", 1, tk::Exclusive)) {
        core->loadProgram(1);
        core->prepare(48000, 256);
        core->reset();
        std::printf("cpu: %.2f%% of one core (48k stereo)\n", tk::bench(core.get(), 48000));
        core->setParam(pSafe, 0.f);
        std::printf("cpu (LEVEL SAFE off): %.2f%% of one core (48k stereo)\n", tk::bench(core.get(), 48000));
        for (int i : {pHarm, pGrowl, pClank, pPunch, pCab, pVoice, pSafe, pGrit}) core->setParam(i, 1.f);
        const double all = tk::bench(core.get(), 48000);
        std::printf("cpu (MODERN, everything on): %.2f%% of one core (48k stereo)\n", all);
        TK_CHECK(all < 2.5, "MODERN with everything on uses %.2f%% of a core", all);
    }

    // Automation, presets, states and our own frames from a second thread while audio runs (see common_checks.cpp). Nothing may
    // get louder than the loudest setting that stands still (plus 2 dB for a knob that moves during a note, 1 dB in the tame race).
    if (tk::section("threads")) {
        const auto in = chugRiff(48000, 1.0, 0.5);
        auto play = [&](PluginCore& c, size_t& pos, double& peak) {
            std::vector<float> l(256), r2(256);
            for (size_t i = 0; i < 256; ++i) { l[i] = r2[i] = in[pos]; pos = (pos + 1) % in.size(); }
            const float* i2[2] = {l.data(), r2.data()};
            float* o2[2] = {l.data(), r2.data()};
            c.process(i2, o2, 256);
            const double p = tk::peakAbs(l);
            if (!(p < 1e9)) return false;
            peak = std::fmax(peak, p);
            return true;
        };
        // tame: LEVEL SAFE on and OUTPUT at 0 dB all the time. The settings that are loud on purpose are out, so the limit is tight
        // enough to catch a wrong level. Not tame: everything, which mostly shows that nothing blows up.
        for (bool tame : {false, true}) {
            double steady = 0;
            for (float voice : {0.f, 1.f}) for (float grit : {0.f, 1.f}) for (float harm : {0.f, 1.f}) {
                std::unique_ptr<PluginCore> c(createPluginCore());
                for (int p : {pFreq, pHarmTrim, pSub, pTighten, pGrowl, pClank, pOut, pTight, pPunch}) c->setParam(p, 1.f);
                c->setParam(pMud, 0.f); c->setParam(pSafe, tame ? 1.f : 0.f);
                if (tame) c->setParam(pOut, 0.6f);
                c->setParam(pVoice, voice); c->setParam(pGrit, grit); c->setParam(pHarm, harm);
                c->prepare(48000, 256);
                c->reset();
                size_t pos = 0;
                while (pos + 256 < in.size()) TK_CHECK(play(*c, pos, steady), "loudest setting is not finite");
            }
            std::unique_ptr<PluginCore> c(createPluginCore());
            if (tame) { c->setParam(pSafe, 1.f); c->setParam(pOut, 0.6f); }
            c->prepare(48000, 256);
            c->reset();
            std::atomic<bool> stop{false};
            std::atomic<int> edits{0};
            std::thread gui([&] {
                std::mt19937 rng(3);
                std::unique_ptr<gui::Editor> e(c->createEditor());
                for (int k = 0; !stop; ++k) {
                    for (int q = 0; q < 6; ++q) { const int p = (int)(rng() % kNum); const float v = (float)(rng() % 1001) / 1000.f; if (!tame || (p != pSafe && p != pOut)) c->setParam(p, v); }
                    if (k % 7 == 0) { c->loadProgram((int)(rng() % (unsigned)c->numPrograms())); if (tame) c->setParam(pOut, 0.6f); } // presets have LEVEL SAFE on
                    if (k % 11 == 0) { const auto st = c->saveState(); c->loadState(st.data(), st.size()); }
                    if (k % 3 == 0) { e->simulateTicks(1); e->renderFrame(); }
                    if (k % 50 == 0) { e->simulatePress(150, 60); e->simulateRelease(); } // every view of the display
                    ++edits;
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
            });
            double peak = 0;
            size_t pos = 0;
            bool finite = true;
            for (int b = 0; finite && (b < 15000 || edits < 200) && b < 400000; ++b) finite = play(*c, pos, peak);
            stop = true;
            gui.join();
            std::printf("threads%s: %d rounds of edits, peak %.1f dBFS, loudest steady setting %.1f dBFS\n", tame ? " (LEVEL SAFE on, OUTPUT 0 dB)" : "", edits.load(), 20 * std::log10(peak), 20 * std::log10(steady));
            TK_CHECK(finite && peak < steady * (tame ? 1.12 : 1.26), "edits from another thread break the output (finite %d, peak %.1f dBFS)", (int)finite, 20 * std::log10(peak));
            TK_CHECK(edits >= 200, "the race hardly ran: %d rounds", edits.load());
        }
    }

    if (tk::section("gui")) {
        core->loadProgram(0);
        TK_CHECK(tk::screenshot(core.get(), shot), "screenshot failed");
        TK_CHECK(tk::knobsWithoutHelp(core.get()) == 0, "%d params without help text", tk::knobsWithoutHelp(core.get()));
        {
            std::string tip(shot), act(shot), pre(shot), grit(shot), legacy(shot);
            tip.replace(tip.size() - 4, 4, "_tooltip.bmp");
            act.replace(act.size() - 4, 4, "_active.bmp");
            pre.replace(pre.size() - 4, 4, "_preset_tooltip.bmp");
            grit.replace(grit.size() - 4, 4, "_safe_tooltip.bmp");
            legacy.replace(legacy.size() - 4, 4, "_v12set.bmp");
            TK_CHECK(tk::screenshot(core.get(), tip.c_str(), 50, 160), "tooltip screenshot failed");
            // hovered GROWL hero without tooltip: active label + readout state
            TK_CHECK(tk::screenshot(core.get(), act.c_str(), 110, 182, false), "active screenshot failed");
            TK_CHECK(tk::screenshot(core.get(), pre.c_str(), 270, 30), "preset tooltip screenshot failed");
            TK_CHECK(tk::screenshot(core.get(), grit.c_str(), 290, 209), "LEVEL SAFE tooltip screenshot failed");
            // a v1.2 set (Djent Clank): panel at neutral, LVL SAFE off, ADV lit; ADV tooltip
            const auto st = v12State(kV12Presets[2], 2);
            std::unique_ptr<PluginCore> old(createPluginCore());
            old->loadState(st.data(), st.size());
            TK_CHECK(tk::screenshot(old.get(), legacy.c_str(), 320, 260), "v1.2 set screenshot failed");
        }
        // Layout: Freq, Harm Trim, Character, Tighten, Mud Cut and Mix are intentionally off the panel. The testkit's
        // "params 0..9 each need one knob" rule reports exactly those; every other check must be clean.
        {
            // VOICE is a two-way switch of the editor's own, tested below
            const int hidden[] = {pFreq, pHarmTrim, pChar, pTighten, pMud, pMix};
            const int onPanel[] = {pSub, pGrowl, pClank, pOut, pHarm, pTight, pGrit, pSafe, pPunch, pCab};
            gui::Editor* e = core->createEditor();
            auto count = [&](int p) { int n = 0; for (const auto& k : e->knobs()) n += k.param == p; return n; };
            for (int p : hidden) TK_CHECK(count(p) == 0, "hidden param %d has a knob", p);
            for (int p : onPanel) TK_CHECK(count(p) == 1, "panel param %d has %d knobs", p, count(p));
            TK_CHECK(e->knobs().size() == 10, "panel has %d controls", (int)e->knobs().size());
            delete e;
            const int problems = tk::checkKnobLayout(core.get());
            TK_CHECK(problems == 6, "knob layout problems besides the 6 hidden params (%d reported, see above)", problems);
        }
    }

    // what is not a toolkit knob: VOICE, the display, MATCH, the ADV LED, the preset browser
    if (tk::section("gui.controls")) {
        auto* view = dynamic_cast<LBassScopeSource*>(core.get());
        core->loadProgram(7); // Drop Tuned Wall, MODERN
        core->prepare(48000, 512);
        core->reset();
        std::unique_ptr<gui::Editor> e(core->createEditor());
        auto click = [&](int x, int y) { e->simulateMove(x, y); e->simulatePress(x, y); e->simulateRelease(); e->simulateMove(395, 100); };
        e->renderFrame();

        click(40, 231);
        TK_CHECK(core->param(pVoice) == 0.f, "CLASSIC half does not select CLASSIC");
        click(40, 231);
        TK_CHECK(core->param(pVoice) == 0.f, "a second click on CLASSIC changes VOICE");
        click(120, 231);
        TK_CHECK(core->param(pVoice) == 1.f, "MODERN half does not select MODERN");
        e->undo();
        TK_CHECK(core->param(pVoice) == 0.f, "VOICE click is not undone");
        e->redo();
        e->simulateWheel(40, 231, -1.f);
        TK_CHECK(core->param(pVoice) == 0.f, "wheel down on VOICE does not select CLASSIC");
        e->simulateWheel(40, 231, 1.f);
        TK_CHECK(core->param(pVoice) == 1.f, "wheel up on VOICE does not select MODERN");
        e->simulateRightClick(40, 231);
        TK_CHECK(core->param(pVoice) == core->resetValue(pVoice), "right-click on VOICE does not reset it");
        e->undo();
        TK_CHECK(core->param(pVoice) == 1.f, "right-click on VOICE is not undone");

        for (int k = 1; k <= 3; ++k) {
            click(150, 60);
            e->renderFrame();
            TK_CHECK(view->displayView().load() == k % 3, "display click %d shows view %d", k, view->displayView().load());
        }

        // MATCH: nothing to do without a signal; afterwards the output is as loud as the input
        const float before = core->param(pOut);
        click(300, 72);
        TK_CHECK(core->param(pOut) == before, "MATCH moved OUTPUT without a signal");
        core->setParam(pOut, 0.9f);
        const auto in = chugRiff(48000, 1.0, 1.0);
        auto play = [&](int frames) {
            std::vector<float> l(1600), rr(1600);
            size_t pos = 0;
            double a = 0, b = 0;
            for (int f = 0; f < frames; ++f) {
                for (float& v : l) v = in[pos++ % in.size()];
                rr = l;
                a += std::pow(10.0, 0.1 * tk::rmsDb(l, 0, 1600));
                for (int o = 0; o < 1600; o += 400) {
                    const float* i2[2] = {&l[o], &rr[o]};
                    float* o2[2] = {&l[o], &rr[o]};
                    core->process(i2, o2, 400);
                }
                b += std::pow(10.0, 0.1 * tk::rmsDb(l, 0, 1600));
                e->simulateTicks(1);
                e->renderFrame();
            }
            return 10.0 * std::log10((b + 1e-12) / (a + 1e-12));
        };
        play(120);
        click(300, 72);
        const double matched = -18.0 + 30.0 * core->param(pOut);
        std::printf("MATCH sets OUTPUT to %+.1f dB\n", matched);
        TK_CHECK(matched > -12.0 && matched < 6.0, "MATCH sets OUTPUT to %.1f dB", matched);
        const float once = core->param(pOut);
        play(120);
        click(300, 72);
        TK_CHECK(std::fabs(core->param(pOut) - once) * 30.0 < 0.7, "a second MATCH moves OUTPUT by %.2f dB", 30.0 * (core->param(pOut) - once));

        // the same input and frames give the same picture
        {
            std::vector<uint32_t> first;
            for (int run = 0; run < 2; ++run) {
                core->loadProgram(7);
                core->prepare(48000, 512);
                core->reset();
                play(30);
                e.reset(core->createEditor());
                play(40);
                const auto& px = e->renderFrame();
                if (!run) first = px;
                else TK_CHECK(px == first, "the picture depends on more than the sound and the frame");
            }
        }
        // a long silence (the fish has gone), then sound again: nothing may break
        for (int f = 0; f < 1700; ++f) { e->simulateTicks(1); if (f % 3 == 0) e->renderFrame(); }
        play(30);

        // ADV of a v1.2 set: one click folds the old Tighten into TIGHT
        const auto st = v12State(kV12Presets[2], 2);
        std::unique_ptr<PluginCore> old(createPluginCore());
        old->loadState(st.data(), st.size());
        auto* oldView = dynamic_cast<LBassScopeSource*>(old.get());
        int p[8];
        float v[8];
        TK_CHECK(oldView->foldPlan(p, v) > 0, "nothing to fold in a v1.2 set");
        std::unique_ptr<gui::Editor> oe(old->createEditor());
        oe->renderFrame();
        oe->simulatePress(272, 260);
        oe->simulateRelease();
        TK_CHECK(oldView->foldPlan(p, v) == 0, "a click on ADV does not fold");

        for (int q = 0; q < core->numPrograms(); ++q) TK_CHECK(core->programCategory(q) && core->programCategory(q)[0], "preset %d has no category", q);
    }
    return tk::finish("LBass");
}
