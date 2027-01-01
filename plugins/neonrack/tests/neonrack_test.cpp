// NEON RACK DSP + GUI tests (links the core directly).
// Usage: NeonRack_test [screenshot.bmp] [demo dir] [--only section,...] [--shard i/n] [--list]
//   --only presets (levels, targets, demos)   --only levels.squash,levels.presets,levels.drift,levels.hot
// The parts are tk::section()s; scripts/test.py NeonRack runs them in parallel.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include "testkit.h"
#include "neonrack_dsp.h"
#include "gui/pixel_gui.h"
#include "dsp/filters.h"
#include "dsp/fft.h"

neon::Rack* neonRackEngine(PluginCore* c);

namespace {
enum { pSquash, pChorus, pSpace, pGlass, pEcho, pLine, pOutput, pStyle, pTime, pMode, pBloom, pRepeats, kNP };
const double PI = 3.14159265358979;
typedef std::vector<float> Buf;

float styleV(int s) { return (float)s / 7.f; }
float timeV(int t) { return (float)t / 7.f; }
float modeV(int m) { return (float)m / (float)(neon::kNumModes - 1); }
bool isBass(int p) { return p == 10 || p == 11; } // the presets made for a bass
double db(double v) { return 20.0 * std::log10(v + 1e-20); }
double rms(const Buf& x, size_t a = 0, size_t b = (size_t)-1) {
    b = std::min(b, x.size());
    double s = 0;
    for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return std::sqrt(s / (double)std::max<size_t>(1, b - a));
}
Buf add(const Buf& a, const Buf& b, double kb = 1.0) {
    Buf y(a.size());
    for (size_t i = 0; i < a.size(); ++i) y[i] = (float)(a[i] + kb * b[i]);
    return y;
}
Buf scaled(const Buf& a, double k) { Buf y(a); for (auto& v : y) v = (float)(v * k); return y; }
double corr(const Buf& a, const Buf& b, size_t s, size_t e) {
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = s; i < e && i < a.size(); ++i) { ab += (double)a[i] * b[i]; aa += (double)a[i] * a[i]; bb += (double)b[i] * b[i]; }
    return ab / std::sqrt(aa * bb + 1e-30);
}

// ------------------------------------------------------------------ fixtures (synthesised)
// Karplus-Strong string: noise burst through a loop with a 2-tap average; t60 in s, bright 0..1 (pluck LP)
void addKS(Buf& x, double fs, double f, double t0, double len, double amp, double t60, double bright, unsigned seed,
           double gateSec = 0.0) {
    const size_t start = (size_t)(t0 * fs);
    const double P = fs / f;
    const int N = std::max(2, (int)P);
    const double frac = P - N;
    std::vector<double> d((size_t)N + 2);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(-1, 1);
    double lp = 0, mean = 0;
    const double a = 0.15 + 0.8 * bright;
    for (auto& v : d) { lp += a * (u(rng) - lp); v = lp; mean += lp; }
    mean /= (double)d.size();
    for (auto& v : d) v -= mean;
    const double g = std::pow(10.0, -3.0 * P / (fs * t60));
    const size_t L = (size_t)(len * fs);
    size_t w = 0;
    double prev = 0, ap = 0;
    const double apc = (1.0 - frac) / (1.0 + frac); // fractional tuning allpass
    for (size_t i = 0; i < L && start + i < x.size(); ++i) {
        const double y0 = d[w];
        const double avg = 0.5 * (y0 + prev);
        prev = y0;
        const double out = apc * avg + ap - apc * 0; // first-order allpass (approx.)
        ap = avg - apc * out;
        d[w] = g * out;
        w = (w + 1) % (size_t)N;
        double env = 1.0;
        const double t = (double)i / fs;
        if (gateSec > 0 && t > gateSec) env = std::exp(-(t - gateSec) / 0.012);
        const double rem = (double)(L - i) / fs;
        if (rem < 0.01) env *= rem / 0.01;
        x[start + i] += (float)(amp * y0 * env);
    }
}
void normalizePeak(Buf& x, double peak) {
    double m = 0;
    for (float v : x) m = std::max(m, (double)std::fabs(v));
    if (m > 0) for (auto& v : x) v = (float)(v * peak / m);
}
// clean amp stand-in (clean amp sim): HP 70 Hz, gentle saturation, cab LP 6 kHz
Buf cleanAmp(const Buf& in, double fs) {
    dsp::SVF hp, lp, mid;
    hp.hp(70, 0.7, fs);
    lp.lp(6000, 0.7, fs);
    mid.bell(1800, 0.8, 2.0, fs);
    Buf y(in.size());
    for (size_t i = 0; i < in.size(); ++i) y[i] = (float)lp.tick(mid.tick(std::tanh(1.5 * hp.tick(in[i])) / 1.5));
    return y;
}
// DI fixture: 110 BPM, 8 s. Bars 1-2: 16th-note cutting on Dmaj7 / Em7 with muted ghosts; then a maj7 arpeggio, a
// single-note line ending on a held note, silence from ~7.3 s.
Buf guitarDI(double fs) {
    Buf x((size_t)(fs * 8.0), 0.f);
    const double beat = 60.0 / 110.0, s16 = beat / 4.0;
    const double dmaj7[4] = {146.83, 220.0, 277.18, 369.99}, em7[4] = {164.81, 246.94, 293.66, 392.0};
    static const int accent[16] = {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0};
    unsigned seed = 1;
    for (int bar = 0; bar < 2; ++bar) {
        const double* ch = bar ? em7 : dmaj7;
        for (int k = 0; k < 16; ++k) {
            const double t = bar * 4 * beat + k * s16 + 0.02;
            const bool down = (k % 2) == 0;
            for (int s = 0; s < 4; ++s) {
                const int si = down ? s : 3 - s;
                if (accent[k]) addKS(x, fs, ch[si], t + 0.004 * s, 0.6, 0.30, 0.9, 0.85, seed++, 0.16);
                else addKS(x, fs, ch[si], t + 0.003 * s, 0.08, 0.12, 0.05, 0.5, seed++, 0.02);
            }
        }
    }
    // maj7 arpeggio (6 eighths), then a single-note line ending on a held note; everything has rung out by ~7.6 s
    const double arp[6] = {146.83, 220.0, 277.18, 369.99, 440.0, 369.99};
    for (int k = 0; k < 6; ++k) addKS(x, fs, arp[k], 8 * beat + k * beat / 2 + 0.02, 1.4, 0.30, 2.5, 0.7, seed++);
    const double line[5] = {440.0, 493.88, 554.37, 659.26, 587.33};
    for (int k = 0; k < 5; ++k)
        addKS(x, fs, line[k], 11 * beat + k * beat / 2 + 0.02, k == 4 ? 0.5 : beat / 2, 0.42, 2.0, 0.75, seed++);
    normalizePeak(x, 0.5);
    return x;
}
Buf guitarAmp(double fs) {
    Buf x = cleanAmp(guitarDI(fs), fs);
    normalizePeak(x, 0.5);
    return x;
}
// bass fixture: 8th-note thumb slaps on D1/D2 with octave pops, then two long fretless-style notes
Buf bassFix(double fs) {
    Buf x((size_t)(fs * 8.0), 0.f);
    const double beat = 60.0 / 110.0, e8 = beat / 2.0;
    unsigned seed = 100;
    for (int k = 0; k < 16; ++k) {
        const double t = k * e8 + 0.02;
        const bool pop = (k % 4) == 3;
        const double f = pop ? 146.83 : (k % 8 < 4 ? 73.42 : 55.0);
        addKS(x, fs, f, t, e8 * 0.95, pop ? 0.6 : 0.5, pop ? 0.5 : 0.9, pop ? 0.95 : 0.8, seed++);
    }
    addKS(x, fs, 73.42, 16 * e8 + 0.02, 1.2, 0.5, 3.0, 0.4, seed++);
    addKS(x, fs, 110.0, 16 * e8 + 1.25, 1.3, 0.5, 3.0, 0.4, seed++);
    normalizePeak(x, 0.5);
    return x;
}
// level fixtures (review 1): sparse single notes, 16th-note cutting strums, sustained chords, palm-muted low D;
// all through the clean-amp stand-in, peaks at -6 dBFS
Buf fixSingles(double fs, double sec = 8.0) {
    Buf x((size_t)(fs * sec), 0.f);
    const double f[8] = {329.6, 392.0, 440.0, 493.9, 587.3, 659.3, 587.3, 493.9};
    for (int k = 0; k * 0.9 + 0.9 <= sec; ++k) addKS(x, fs, f[k % 8], 0.02 + 0.9 * k, 0.9, 0.4, 1.6, 0.7, 900 + k);
    Buf y = cleanAmp(x, fs);
    normalizePeak(y, 0.5);
    return y;
}
Buf fixStrums(double fs, double sec = 8.0) {
    Buf x((size_t)(fs * sec), 0.f);
    const double dm7[4] = {146.83, 220.0, 261.63, 349.23}, s16 = 60.0 / 110.0 / 4.0;
    unsigned seed = 2000;
    for (int k = 0; (k + 1) * s16 < sec - 0.3; ++k) {
        const double t = 0.02 + k * s16;
        for (int s = 0; s < 4; ++s) {
            const int si = (k % 2) ? 3 - s : s;
            if (k % 4 == 0) addKS(x, fs, dm7[si], t + 0.004 * s, s16 * 1.6, 0.30, 0.8, 0.8, seed++, s16 * 1.2);
            else if (k % 2) addKS(x, fs, dm7[si], t + 0.002 * s, 0.03, 0.18, 0.05, 0.9, seed++, 0.015);
            else addKS(x, fs, dm7[si], t + 0.003 * s, s16 * 0.9, 0.21, 0.5, 0.7, seed++, s16 * 0.6);
        }
    }
    Buf y = cleanAmp(x, fs);
    normalizePeak(y, 0.5);
    return y;
}
Buf fixChords(double fs) {
    Buf x((size_t)(fs * 9.0), 0.f);
    const double ch[4][5] = {{130.8, 164.8, 196.0, 246.9, 329.6}, {110.0, 164.8, 196.0, 246.9, 329.6},
                             {146.8, 220.0, 261.6, 349.2, 440.0}, {98.0, 123.5, 146.8, 196.0, 246.9}};
    unsigned seed = 3000;
    for (int c = 0; c < 4; ++c)
        for (int s = 0; s < 5; ++s) addKS(x, fs, ch[c][s], 0.02 + 2.0 * c + 0.03 * s, 2.4, 0.3, 4.0, 0.6, seed++);
    Buf y = cleanAmp(x, fs);
    normalizePeak(y, 0.5);
    return y;
}
Buf fixPalm(double fs) {
    Buf x((size_t)(fs * 6.0), 0.f);
    const double s16 = 60.0 / 110.0 / 4.0;
    for (int k = 0; (k + 1) * s16 < 5.8; ++k) addKS(x, fs, 73.42, 0.02 + k * s16, 0.12, k % 4 ? 0.7 : 1.0, 0.3, 0.3, 4000 + k, 0.04);
    Buf y = cleanAmp(x, fs);
    normalizePeak(y, 0.5);
    return y;
}
Buf sine(double fs, double f, double amp, double sec) {
    Buf x((size_t)(fs * sec));
    for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(amp * std::sin(2 * PI * f * (double)i / fs));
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

// ------------------------------------------------------------------ running
struct Ev { size_t pos; int param; float val; }; // param -1: host tempo = val (0 = no transport)
struct Host { bool valid = false; double bpm = 120.0; bool playing = false; };

void runSt(PluginCore* core, const Buf& inL, const Buf& inR, Buf& outL, Buf& outR, std::vector<Ev> ev = {},
           Host host = Host(), int block = 256, bool inPlace = true) {
    std::sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) { return a.pos < b.pos; });
    outL.assign(inL.size(), 0.f);
    outR.assign(inL.size(), 0.f);
    std::vector<float> l((size_t)block), r((size_t)block), ol((size_t)block), orr((size_t)block);
    size_t e = 0;
    double ppq = 0.0;
    const double fs = neonRackEngine(core)->sampleRate();
    for (size_t p = 0; p < inL.size();) {
        while (e < ev.size() && ev[e].pos <= p) {
            if (ev[e].param < 0) {
                host.valid = ev[e].val > 0;
                host.bpm = ev[e].val;
            } else core->setParam(ev[e].param, ev[e].val);
            ++e;
        }
        size_t n = std::min((size_t)block, inL.size() - p);
        if (e < ev.size()) n = std::min(n, ev[e].pos - p);
        Transport t;
        t.valid = host.valid;
        t.bpm = host.bpm;
        t.playing = host.valid && host.playing;
        t.ppq = ppq;
        core->setTransport(t);
        std::memcpy(l.data(), &inL[p], n * 4);
        std::memcpy(r.data(), &inR[p], n * 4);
        const float* ins[2] = {l.data(), r.data()};
        if (inPlace) {
            float* outs[2] = {l.data(), r.data()};
            core->process(ins, outs, (int)n);
            std::memcpy(&outL[p], l.data(), n * 4);
            std::memcpy(&outR[p], r.data(), n * 4);
        } else {
            float* outs[2] = {ol.data(), orr.data()};
            core->process(ins, outs, (int)n);
            std::memcpy(&outL[p], ol.data(), n * 4);
            std::memcpy(&outR[p], orr.data(), n * 4);
        }
        if (host.valid && host.playing) ppq += (double)n / fs * host.bpm / 60.0;
        p += n;
    }
}
void runMono(PluginCore* core, const Buf& x, Buf& L, Buf& R, std::vector<Ev> ev = {}, Host h = Host(), int block = 256) {
    runSt(core, x, x, L, R, ev, h, block);
}

// neutral setup: one style, everything else off/neutral
void setup(PluginCore* c, int style, float squash = 0.f, float chorus = 0.f, float space = 0.f, float glass = 0.5f,
           bool echo = false, bool line = false) {
    neon::Rack* r = neonRackEngine(c);
    r->testMutePlate = r->testMuteEcho = r->testWetOnly = false;
    c->setParam(pSquash, squash);
    c->setParam(pChorus, chorus);
    c->setParam(pSpace, space);
    c->setParam(pGlass, glass);
    c->setParam(pEcho, echo ? 1.f : 0.f);
    c->setParam(pLine, line ? 1.f : 0.f);
    c->setParam(pOutput, 0.5f);
    c->setParam(pStyle, styleV(style));
    c->setParam(pTime, timeV(4));
    c->setParam(pMode, 0.f);
    c->setParam(pBloom, 0.f);
    c->setParam(pRepeats, 0.f);
    c->reset();
}

// ------------------------------------------------------------------ analysis
// Welch power spectrum (Hann 4096, hop 2048), bins 0..N/2
std::vector<double> powerSpec(const Buf& x, size_t a, size_t b, int N = 4096) {
    static dsp::FFT fft;
    if (fft.size() != N) fft.init(N);
    std::vector<double> P((size_t)N / 2 + 1, 0.0);
    std::vector<dsp::Cf> buf((size_t)N);
    b = std::min(b, x.size());
    int frames = 0;
    for (size_t s = a; s + (size_t)N <= b; s += (size_t)N / 2) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * PI * i / N);
            buf[(size_t)i] = {(float)(x[s + (size_t)i] * w), 0.f};
        }
        fft.forward(buf.data());
        for (int k = 0; k <= N / 2; ++k) P[(size_t)k] += (double)buf[(size_t)k].r * buf[(size_t)k].r + (double)buf[(size_t)k].i * buf[(size_t)k].i;
        ++frames;
    }
    for (auto& v : P) v /= std::max(1, frames);
    return P;
}
double bandPow(const std::vector<double>& P, double fs, double f1, double f2) {
    const int N = (int)(P.size() - 1) * 2;
    double s = 0;
    for (size_t k = 0; k < P.size(); ++k) {
        const double f = k * fs / N;
        if (f >= f1 && f < f2) s += P[k];
    }
    return s;
}
// third-octave bands fc = 1000 * 2^(k/3)
std::vector<double> thirdOct(const std::vector<double>& P, double fs, double f0, double f1, std::vector<double>* centres = nullptr) {
    std::vector<double> out;
    for (int k = -30; k <= 14; ++k) {
        const double fc = 1000.0 * std::pow(2.0, k / 3.0);
        if (fc < f0 || fc > f1) continue;
        out.push_back(10 * std::log10(bandPow(P, fs, fc * std::pow(2.0, -1.0 / 6), fc * std::pow(2.0, 1.0 / 6)) + 1e-30));
        if (centres) centres->push_back(fc);
    }
    return out;
}
// frame-wise, level-matched log-spectral distance (third-octave bands 50 Hz-16 kHz), dB
double lsd(const Buf& a, const Buf& b, double fs) {
    const int N = 2048;
    static dsp::FFT fft;
    if (fft.size() != N) fft.init(N);
    const double ka = 1.0 / (rms(a) + 1e-12), kb = 1.0 / (rms(b) + 1e-12);
    std::vector<dsp::Cf> A((size_t)N), B((size_t)N);
    double sum = 0;
    int frames = 0;
    for (size_t s = 0; s + (size_t)N <= std::min(a.size(), b.size()); s += (size_t)N / 2) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * PI * i / N);
            A[(size_t)i] = {(float)(a[s + (size_t)i] * w * ka), 0.f};
            B[(size_t)i] = {(float)(b[s + (size_t)i] * w * kb), 0.f};
        }
        fft.forward(A.data());
        fft.forward(B.data());
        double ea = 0;
        for (int k = 1; k < N / 2; ++k) ea += (double)A[(size_t)k].r * A[(size_t)k].r + (double)A[(size_t)k].i * A[(size_t)k].i;
        if (ea < 1e-4) continue; // silent frame
        double d2 = 0;
        int nb = 0;
        for (int band = -13; band <= 12; ++band) {
            const double fc = 1000.0 * std::pow(2.0, band / 3.0), lo = fc * std::pow(2.0, -1.0 / 6), hi = fc * std::pow(2.0, 1.0 / 6);
            double pa = 1e-9, pb = 1e-9;
            for (int k = (int)(lo * N / fs); k <= (int)(hi * N / fs) && k < N / 2; ++k) {
                if (k < 1) continue;
                pa += (double)A[(size_t)k].r * A[(size_t)k].r + (double)A[(size_t)k].i * A[(size_t)k].i;
                pb += (double)B[(size_t)k].r * B[(size_t)k].r + (double)B[(size_t)k].i * B[(size_t)k].i;
            }
            const double d = 10 * std::log10(pa / pb);
            d2 += d * d;
            ++nb;
        }
        sum += std::sqrt(d2 / nb);
        ++frames;
    }
    return frames ? sum / frames : 0.0;
}
// pitch track (cents re ref) with windows of win s, hop hop s
std::vector<double> pitchTrack(const Buf& x, double fs, double ref, double t0, double t1, double win, double hop) {
    std::vector<double> c;
    for (double t = t0; t + win <= t1; t += hop) {
        const double f = tk::pitchAutocorr(x, (size_t)(t * fs), (size_t)(win * fs), fs, ref * 0.7, ref * 1.4);
        c.push_back(1200.0 * std::log2(f / ref));
    }
    return c;
}
// RT60 from Schroeder backward integration of the 1 kHz octave band (T20 x 3, from -5 to -25 dB)
double rt60Octave(const Buf& x, double fs, size_t start, double fc = 1000.0) {
    dsp::SVF a, b;
    a.bp(fc, 1.41, fs);
    b.bp(fc, 1.41, fs);
    std::vector<double> e;
    for (size_t i = 0; i < x.size(); ++i) {
        const double y = b.tick(a.tick(x[i]));
        if (i >= start) e.push_back(y * y);
    }
    for (size_t i = e.size() - 1; i > 0; --i) e[i - 1] += e[i];
    const double e0 = e[0];
    double t5 = -1, t25 = -1;
    for (size_t i = 0; i < e.size(); ++i) {
        const double d = 10 * std::log10(e[i] / e0 + 1e-30);
        if (t5 < 0 && d <= -5) t5 = (double)i / fs;
        if (t25 < 0 && d <= -25) { t25 = (double)i / fs; break; }
    }
    return (t5 >= 0 && t25 > t5) ? 3.0 * (t25 - t5) : -1.0;
}
// index of the largest |x| in [a, b)
size_t argmaxAbs(const Buf& x, size_t a, size_t b) {
    size_t k = a;
    for (size_t i = a; i < b && i < x.size(); ++i) if (std::fabs(x[i]) > std::fabs(x[k])) k = i;
    return k;
}

// blocks (of 256) whose RMS is within `within` dB of the loudest block: "while playing / note sustains"
std::vector<char> loudBlocks(const Buf& x, double within = 20.0) {
    std::vector<double> r;
    for (size_t p = 0; p + 256 <= x.size(); p += 256) r.push_back(db(rms(x, p, p + 256)));
    const double mx = r.empty() ? 0 : *std::max_element(r.begin(), r.end());
    std::vector<char> m;
    for (double v : r) m.push_back(v > mx - within);
    return m;
}

double chorusCentsExpected(int s) {
    const neon::Style& st = neon::kStyles[s];
    const double sw = st.swingMs * 0.001, r = st.rateHz;
    return st.sine ? 1200.0 * std::log2(1.0 + 2.0 * PI * sw * r) : 1200.0 * std::log2(1.0 + 4.0 * sw * r);
}

// ------------------------------------------------------------------ presets (renders + objective targets)
struct PresetRender { Buf L, R, dry; double grAvg = 0; bool bass = false; };
PresetRender renderPreset(PluginCore* c, int p, double fs, const Buf& gtr, const Buf& bass) {
    PresetRender r;
    r.bass = isBass(p);
    c->loadProgram(p);
    neon::Rack* rk = neonRackEngine(c);
    rk->testMutePlate = rk->testMuteEcho = rk->testWetOnly = false;
    c->reset();
    const Buf& src = r.bass ? bass : gtr;
    Buf in(src);
    in.resize(src.size() + (size_t)(3 * fs), 0.f);
    r.dry = in;
    // GR average while playing (blocks of 256 with input RMS above -40 dBFS)
    Host h;
    h.valid = true;
    h.bpm = 110;
    h.playing = true;
    r.L.assign(in.size(), 0.f);
    r.R.assign(in.size(), 0.f);
    double grSum = 0;
    int grN = 0;
    double ppq = 0;
    const std::vector<char> loud = loudBlocks(in);
    std::vector<float> l(256), rr(256);
    for (size_t pos = 0; pos < in.size(); pos += 256) {
        const size_t n = std::min<size_t>(256, in.size() - pos);
        Transport t;
        t.valid = true; t.bpm = 110; t.playing = true; t.ppq = ppq;
        c->setTransport(t);
        std::memcpy(l.data(), &in[pos], n * 4);
        std::memcpy(rr.data(), &in[pos], n * 4);
        const float* ins[2] = {l.data(), rr.data()};
        float* outs[2] = {l.data(), rr.data()};
        c->process(ins, outs, (int)n);
        std::memcpy(&r.L[pos], l.data(), n * 4);
        std::memcpy(&r.R[pos], rr.data(), n * 4);
        if (pos / 256 < loud.size() && loud[pos / 256]) { grSum += rk->lastGrDb(); ++grN; }
        ppq += (double)n / fs * 110.0 / 60.0;
    }
    r.grAvg = grN ? grSum / grN : 0;
    return r;
}
// level: channel-power sum (as BS.1770 sums channels, no K-weighting) re the dry input on both sides
struct PresetNumbers { double level, peak, width, tail; };
PresetNumbers measurePreset(const PresetRender& r, double fs) {
    PresetNumbers m;
    const size_t E = (size_t)(8.0 * fs);
    const double pw = 0.5 * (rms(r.L, 0, E) * rms(r.L, 0, E) + rms(r.R, 0, E) * rms(r.R, 0, E));
    m.level = 10 * std::log10(pw) - db(rms(r.dry, 0, E));
    m.peak = db(std::max(tk::peakAbs(r.L), tk::peakAbs(r.R)));
    const double playEnd = r.bass ? 6.9 : 7.6;
    const size_t P1 = (size_t)((playEnd - 0.6) * fs);
    const Buf mid = scaled(add(r.L, r.R), 0.5), side = scaled(add(r.L, r.R, -1.0), 0.5);
    m.width = db(rms(side, 0, P1)) - db(rms(mid, 0, P1));
    // tail: 0.1-0.8 s after the playing has rung out, re the playing level (stereo power)
    auto pwr = [&](size_t a, size_t b) { return 10 * std::log10(0.5 * (rms(r.L, a, b) * rms(r.L, a, b) + rms(r.R, a, b) * rms(r.R, a, b)) + 1e-30); };
    m.tail = pwr((size_t)((playEnd + 0.1) * fs), (size_t)((playEnd + 0.8) * fs)) - pwr(0, P1);
    return m;
}
struct Target { double grMin, grMax, widthMin, widthMax, tailMin, tailMax; };
// GR = average gain reduction while playing (dB); width = side/mid RMS while playing (dB);
// tail = RMS 0.5-1.5 s after the playing stops re the playing RMS (dB): plate + echo amount.
// tail tiers (in words): tiny -65..-40, light -45..-30, medium -36..-24, big -28..-16, biggest -24..-12
const int kNumPresets = 21;
const Target kTargets[kNumPresets] = {
    /* Cutting        strong levelling, tiny plate */ {4.0, 10.0, -24, -6, -65, -40},
    /* Night Drive    ping-pong + 1.8 s plate     */ {1.5, 7.0, -14, -3, -36, -24},
    /* Ballad Clean   longest dark plate           */ {1.0, 6.0, -16, -4, -28, -16},
    /* Split Chorus   the bare split, widest       */ {0.5, 4.0, -5, 0, -65, -40},
    /* Line Cutting   Cutting for the DI           */ {4.0, 10.0, -24, -6, -65, -40},
    /* Fusion Lead    sustain comp, most feedback  */ {4.0, 10.0, -16, -5, -28, -16},
    /* Fusion Chords  echo kept low                */ {3.0, 9.0, -16, -5, -45, -30},
    /* Anime Bridge   biggest space, wide          */ {1.0, 6.0, -10, -2, -24, -12},
    /* Math Clean     light, a little chorus       */ {0.5, 5.0, -20, -8, -45, -30},
    /* Sparkle Arps   Math Clean with more space   */ {0.5, 5.0, -18, -6, -36, -24},
    /* Bass Sheen     dry, tight, mono low end     */ {4.0, 10.0, -30, -12, -200, -50},
    /* Fretless Chorus chorus only                 */ {2.0, 9.0, -16, -6, -200, -40},
    // since 1.1
    /* Djent Clean    tight, wide pair, clear echo */ {2.0, 7.0, -10, -3, -36, -22},
    /* Post Bloom     bloom + many repeats         */ {2.0, 7.0, -12, -4, -18, -7},
    /* Intro Fog      almost only space            */ {2.5, 8.0, -6, 0, -13, -4},
    /* Tapping Glass  even, bright, fast echo      */ {3.5, 9.0, -14, -6, -38, -24},
    /* Tri Stack      three voices, deep           */ {2.0, 7.5, -9, -3, -30, -18},
    /* Quiet Pad      open, wide, soft plate       */ {0.5, 4.0, -6, 0, -25, -14},
    /* Organ Spin     the fast rotor               */ {3.0, 8.5, -12, -1, -48, -30},
    /* Low Tuned Wide dry, lows in the middle      */ {3.0, 8.5, -11, -2, -200, -45},
    /* Glass Cascade  wide, clear dotted echo      */ {0.5, 5.0, -18, -6, -30, -18},
};
} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    const char* pos[2] = {"NeonRack_gui.bmp", nullptr}; // screenshot, demo dir
    for (int a = 1, k = 0; a < argc; ++a) {
        if (!std::strcmp(argv[a], "--only") || !std::strcmp(argv[a], "--shard")) ++a; // handled by tk::init
        else if (argv[a][0] != '-' && k < 2) pos[k++] = argv[a];
    }
    const char* shot = pos[0];
    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    neon::Rack* rk = neonRackEngine(c);
    const double fs = 48000.0;
    c->prepare(fs, 256);
    const Buf gtr = guitarAmp(fs), di = guitarDI(fs), bass = bassFix(fs);
    Buf L, R;

    // ---- 1. chorus pitch per style (CHORUS 100 %, 440 Hz, wet copy tracked)
    if (tk::section("chorus.pitch", neon::kNumStyles)) {
        std::printf("1. chorus pitch (R wet copy, 440 Hz): style  expected / measured cents, rate Hz, plateau share\n");
        for (int s = 0; s < neon::kNumStyles; ++s) {
            if (!tk::mine(s)) continue;
            setup(c, s, 0.f, 1.f);
            rk->testWetOnly = true;
            const neon::Style& st = neon::kStyles[s];
            const double per = 1.0 / st.rateHz;
            const double dur = 0.6 + std::max(2.0 * per, 0.6);
            const Buf x = sine(fs, 440.0, 0.3, dur);
            runMono(c, x, L, R);
            rk->testWetOnly = false;
            const double win = st.sine ? 0.008 : 0.02, hop = st.sine ? 0.002 : 0.005;
            std::vector<double> tr = pitchTrack(R, fs, 440.0, 0.5, dur, win, hop);
            double mean = 0;
            for (double v : tr) mean += v;
            mean /= (double)tr.size();
            double pk = 0;
            for (double& v : tr) { v -= mean; pk = std::max(pk, std::fabs(v)); }
            // robust peak: 98th percentile of |dev|
            std::vector<double> a;
            for (double v : tr) a.push_back(std::fabs(v));
            std::sort(a.begin(), a.end());
            const double p98 = a[(size_t)(0.98 * (a.size() - 1))];
            int changes = 0;
            for (size_t i = 1; i < tr.size(); ++i) changes += (tr[i - 1] < 0) != (tr[i] < 0) && std::fabs(tr[i]) > 0.2 * p98 ? 1 : 0;
            // count sign changes with hysteresis
            changes = 0;
            int sgn = 0;
            for (double v : tr) {
                if (v > 0.3 * p98 && sgn <= 0) { if (sgn < 0) ++changes; sgn = 1; }
                else if (v < -0.3 * p98 && sgn >= 0) { if (sgn > 0) ++changes; sgn = -1; }
            }
            const double span = hop * (double)tr.size();
            const double rate = changes / 2.0 / span;
            size_t plateau = 0;
            for (double v : a) plateau += v > 0.7 * p98;
            const double share = (double)plateau / (double)a.size();
            const double exp = chorusCentsExpected(s);
            std::printf("   %-8s %5.1f / %5.1f cents, rate %5.2f Hz (style %5.2f), plateau %3.0f %%\n", st.name, exp, p98, rate,
                        st.rateHz, share * 100);
            TK_CHECK(std::fabs(p98 - exp) <= 0.2 * exp, "style %s depth %.1f cents vs %.1f", st.name, p98, exp);
            if (!st.sine || span * st.rateHz >= 4.0)
                TK_CHECK(std::fabs(rate - st.rateHz) <= 0.05 * st.rateHz + 0.5 / span, "style %s rate %.2f Hz", st.name, rate);
            if (st.sine) TK_CHECK(share < 0.4 + 0.1, "style %s should be sinusoidal (plateau %.0f %%)", st.name, share * 100);
            else TK_CHECK(share >= 0.6, "style %s pitch not square-ish (plateau %.0f %%)", st.name, share * 100);
            if (st.bleed == 0.f) { // L stays dry
                setup(c, s, 0.f, 1.f);
                runMono(c, x, L, R);
                std::vector<double> tl = pitchTrack(L, fs, 440.0, 0.5, dur, 0.02, 0.01);
                double lo = 1e9, hi = -1e9;
                for (double v : tl) { lo = std::min(lo, v); hi = std::max(hi, v); }
                TK_CHECK(hi - lo <= 1.0, "style %s: dry L pitch moves %.2f cents", st.name, hi - lo);
            }
        }
    }

    // ---- 2. BBD band limit (wet copy on pink noise)
    if (tk::section("chorus.band")) {
        setup(c, 0, 0.f, 1.f);
        rk->testWetOnly = true;
        const Buf x = pink(fs, 4.0, 0.3, 7);
        runMono(c, x, L, R);
        rk->testWetOnly = false;
        const auto P = powerSpec(R, (size_t)(0.5 * fs), R.size());
        const double hi = 10 * std::log10(bandPow(P, fs, 12000, 16000)), mid = 10 * std::log10(bandPow(P, fs, 1000, 3000));
        std::printf("2. BBD band limit: wet 12-16 kHz is %.1f dB below 1-3 kHz (need >= 15)\n", mid - hi);
        TK_CHECK(mid - hi >= 15.0, "wet not band-limited (%.1f dB)", mid - hi);
    }

    // ---- 3. mono sum
    if (tk::section("chorus.mono")) {
        // A JC-style split loses 3 dB in mono above the split at CHORUS 100 % (dry on one side, an uncorrelated wet copy
        // on the other), exactly like the two-speaker amp recorded in stereo and summed. The test guards against
        // cancellation: mean loss near the theory, no deep notch, nothing louder than dry.
        double worstMean = 0, worstHi = -99;
        std::printf("3. mono sum (L+R)/2 vs CHORUS 0 at CHORUS 100 %%, third octaves 100 Hz-5 kHz: style mean / worst band\n   ");
        for (int s = 0; s < neon::kNumStyles; ++s) {
            setup(c, s, 0.f, 0.f);
            Buf L0, R0;
            runMono(c, gtr, L0, R0);
            setup(c, s, 0.f, 1.f);
            runMono(c, gtr, L, R);
            Buf m0 = scaled(add(L0, R0), 0.5), m1 = scaled(add(L, R), 0.5);
            const auto P0 = powerSpec(m0, 0, m0.size()), P1 = powerSpec(m1, 0, m1.size());
            std::vector<double> fc;
            const auto b0 = thirdOct(P0, fs, 99, 5100, &fc), b1 = thirdOct(P1, fs, 99, 5100);
            double mean = 0, lo = 0;
            for (size_t k = 0; k < fc.size(); ++k) {
                const double d = b1[k] - b0[k];
                mean += d;
                lo = std::min(lo, d);
                worstHi = std::max(worstHi, d);
            }
            mean /= (double)fc.size();
            worstMean = std::min(worstMean, mean);
            const double floorDb = neon::kStyles[s].sine ? -9.5 : -7.5; // shimmer: quasi-static comb (small sweep)
            std::printf("%s %+.1f/%+.1f  ", neon::kStyles[s].name, mean, lo);
            TK_CHECK(mean >= -4.5, "style %s mono mean %+.1f dB", neon::kStyles[s].name, mean);
            TK_CHECK(lo >= floorDb, "style %s mono notch %+.1f dB", neon::kStyles[s].name, lo);
        }
        std::printf("\n   worst mean %+.1f dB (theory -3.0, need >= -4.5), loudest band %+.1f dB (<= +1.5)\n", worstMean, worstHi);
        TK_CHECK(worstHi <= 1.5, "mono sum louder than dry (%+.1f dB)", worstHi);
        // with echo + plate
        double worst = 0;
        for (int s = 0; s < neon::kNumStyles; ++s) {
            setup(c, s, 0.f, 1.f, 1.f, 0.5f, true);
            Buf in(gtr);
            in.resize(gtr.size() + (size_t)(2 * fs), 0.f);
            runMono(c, in, L, R);
            const double m = db(rms(scaled(add(L, R), 0.5))), avg = 0.5 * (db(rms(L)) + db(rms(R)));
            worst = std::min(worst, m - avg);
        }
        std::printf("   with SPACE 100 %% + ECHO: mono RMS re mean L/R RMS worst %+.1f dB (nothing cancels: >= -3.5)\n", worst);
        TK_CHECK(worst >= -3.5, "mono sum loses %.1f dB with space", worst);
    }

    // ---- 4. low band stays dry and centred (BASS, 60 Hz + 2 kHz)
    if (tk::section("chorus.lows")) {
        setup(c, 7, 0.f, 1.f);
        Buf x = sine(fs, 60.0, 0.3, 3.0), x2 = sine(fs, 2000.0, 0.2, 3.0);
        x = add(x, x2);
        runMono(c, x, L, R);
        // complex 60 Hz component over 2 s (whole periods)
        auto comp = [&](const Buf& y, double& mag, double& ph) {
            double re = 0, im = 0;
            const size_t a = (size_t)(0.5 * fs), b = a + (size_t)(2.0 * fs);
            for (size_t i = a; i < b; ++i) { re += y[i] * std::cos(2 * PI * 60 * (double)i / fs); im -= y[i] * std::sin(2 * PI * 60 * (double)i / fs); }
            mag = db(std::sqrt(re * re + im * im));
            ph = std::atan2(im, re) * 180 / PI;
        };
        double mL, pL, mR, pR;
        comp(L, mL, pL);
        comp(R, mR, pR);
        double dp = std::fabs(pL - pR);
        if (dp > 180) dp = 360 - dp;
        // wobble: 60 Hz level of R in 100 ms windows
        dsp::SVF lp1, lp2;
        lp1.lp(90, 0.7071, fs);
        lp2.lp(90, 0.7071, fs);
        Buf r60(R.size());
        for (size_t i = 0; i < R.size(); ++i) r60[i] = (float)lp2.tick(lp1.tick(R[i]));
        double lo = 1e9, hi = -1e9;
        for (double t = 0.5; t + 0.1 <= 3.0; t += 0.1) {
            const double v = db(rms(r60, (size_t)(t * fs), (size_t)((t + 0.1) * fs)));
            lo = std::min(lo, v); hi = std::max(hi, v);
        }
        std::printf("4. low band (BASS, CHORUS 100 %%): 60 Hz L vs R %.2f dB, %.2f deg; R 60 Hz wobble %.2f dB\n", mL - mR, dp, hi - lo);
        TK_CHECK(std::fabs(mL - mR) <= 0.2 && dp <= 2.0, "60 Hz differs between L and R");
        TK_CHECK(hi - lo <= 0.3, "60 Hz wobbles %.2f dB", hi - lo);
    }

    // ---- 5. compressor
    if (tk::section("comp")) {
        // bit-exact bypass at SQUASH 0: the rest of the chain is linear, so out(x/2) * 2 == out(x) exactly
        setup(c, 0, 0.f, 0.f, 0.f, 0.675f);
        Buf La, Ra, Lb, Rb;
        runMono(c, gtr, La, Ra);
        setup(c, 0, 0.f, 0.f, 0.f, 0.675f);
        runMono(c, scaled(gtr, 0.5), Lb, Rb);
        size_t diff = 0;
        // (values under 1e-30 are excluded: flush-to-zero makes the tiny tail of x/2 differ from that of x)
        for (size_t i = 0; i < La.size(); ++i) diff += La[i] != Lb[i] * 2.f && std::fabs(La[i]) > 1e-30f;
        setup(c, 0, 0.5f, 0.f, 0.f, 0.675f);
        runMono(c, gtr, La, Ra);
        setup(c, 0, 0.5f, 0.f, 0.f, 0.675f);
        runMono(c, scaled(gtr, 0.5), Lb, Rb);
        size_t diffOn = 0;
        for (size_t i = 0; i < La.size(); ++i) diffOn += La[i] != Lb[i] * 2.f;
        std::printf("5. comp: SQUASH 0 bypass: %zu samples differ from linear scaling (need 0; SQUASH 50 %%: %zu)\n", diff, diffOn);
        TK_CHECK(diff == 0, "SQUASH 0 is not a bypass");
        TK_CHECK(diffOn > 1000, "SQUASH 50 %% does nothing");

        auto avgGr = [&](float sq, double gainDb, int style, double* outRms = nullptr) {
            setup(c, style, sq, 0.f, 0.f, 0.675f);
            const Buf x = scaled(gtr, std::pow(10.0, gainDb / 20));
            Buf l, r;
            double sum = 0;
            int nn = 0;
            l.assign(x.size(), 0.f);
            const std::vector<char> loud = loudBlocks(gtr);
            std::vector<float> a(256), b(256);
            for (size_t pos = 0; pos + 256 <= x.size(); pos += 256) {
                std::memcpy(a.data(), &x[pos], 1024);
                std::memcpy(b.data(), &x[pos], 1024);
                const float* ins[2] = {a.data(), b.data()};
                float* outs[2] = {a.data(), b.data()};
                c->process(ins, outs, 256);
                std::memcpy(&l[pos], a.data(), 1024);
                if (loud[pos / 256]) { sum += rk->lastGrDb(); ++nn; }
            }
            if (outRms) *outRms = db(rms(l)) - gainDb;
            return sum / std::max(1, nn);
        };
        const double g5 = avgGr(0.5f, 0, 0), g10 = avgGr(1.0f, 0, 0);
        const double g10q = avgGr(1.0f, -18, 0);
        std::printf("   average GR while playing (CUTTING): SQUASH 50 %% %.1f dB (3-7), 100 %% %.1f dB (7-12); at -24 dBFS peaks %.1f dB "
                    "(level independence %.2f dB, need <= 1.5)\n", g5, g10, g10q, std::fabs(g10 - g10q));
        TK_CHECK(g5 >= 3 && g5 <= 7, "GR at 50 %% = %.1f", g5);
        TK_CHECK(g10 >= 7 && g10 <= 12, "GR at 100 %% = %.1f", g10);
        TK_CHECK(std::fabs(g10 - g10q) <= 1.5, "GR depends on input level");
        double r0 = 0;
        avgGr(0.f, 0, 0, &r0);
        double worst = 0;
        for (float sq : {0.25f, 0.5f, 0.75f, 1.f}) {
            double rr = 0;
            avgGr(sq, 0, 0, &rr);
            std::printf("   [squash %.2f loudness %+.2f dB]\n", sq, rr - r0);
            worst = std::max(worst, std::fabs(rr - r0));
        }
        std::printf("   loudness across SQUASH 0..100 %%: worst %.2f dB from SQUASH 0 (need <= 2)\n", worst);
        TK_CHECK(worst <= 2.0, "SQUASH changes loudness by %.1f dB", worst);

        // pick survives: isolated plucks every 0.6 s
        Buf pl((size_t)(fs * 4.8), 0.f);
        for (int k = 0; k < 8; ++k) addKS(pl, fs, k % 2 ? 196.0 : 146.83, 0.05 + 0.6 * k, 0.55, 0.4, 1.5, 0.8, 500 + k);
        normalizePeak(pl, 0.5);
        auto pickRatio = [&](int style, float sq) {
            setup(c, style, sq, 0.f, 0.f, 0.5f);
            runMono(c, pl, L, R);
            double sum = 0;
            for (int k = 1; k < 8; ++k) {
                const size_t on = (size_t)((0.05 + 0.6 * k) * fs);
                const double peak = db(tk::peakAbs(L, on, on + (size_t)(0.004 * fs)));
                const double sus = db(rms(L, on + (size_t)(0.05 * fs), on + (size_t)(0.15 * fs)));
                sum += peak - sus;
            }
            return sum / 7;
        };
        std::printf("   pick survives (onset peak / sustain, SQUASH 100 %% vs 0 %%):");
        for (int s = 0; s < neon::kNumStyles; ++s) {
            if (s == 4 || s == 7) continue; // FUSION (sustain) and BASS (slap peaks): fast attack by design
            const double d = pickRatio(s, 1.f) - pickRatio(s, 0.f);
            std::printf(" %s %+.1f", neon::kStyles[s].name, d);
            TK_CHECK(d >= -1.0, "style %s dulls the pick (%.1f dB)", neon::kStyles[s].name, d);
        }
        std::printf(" dB\n");
    }

    // ---- 6. GLASS and LINE
    if (tk::section("glass.line")) {
        auto toneGain = [&](int style, float glass, double f, bool line = false, double amp = 0.1) {
            setup(c, style, 0.f, 0.f, 0.f, glass, false, line);
            const Buf x = sine(fs, f, amp, 1.0);
            runMono(c, x, L, R);
            return tk::toneDb(L, (size_t)(0.5 * fs), f, fs) - tk::toneDb(x, (size_t)(0.5 * fs), f, fs);
        };
        const double ref1k = toneGain(1, 0.5f, 1000); // the style trim, removed from the corner search
        const double d73 = toneGain(1, 0.f, 73.4) - toneGain(1, 1.f, 73.4);
        const double d42 = toneGain(1, 1.f, 4200) - toneGain(1, 0.f, 4200);
        // -3 dB point at g = 0: sqrt(hpLo * hpHi) of the style (NIGHT 38 -> 160 Hz: 78 Hz)
        const double fExp = std::sqrt((double)neon::kStyles[1].hpLo * neon::kStyles[1].hpHi);
        double lo = 30, hi = 300;
        for (int it = 0; it < 18; ++it) {
            const double m = std::sqrt(lo * hi);
            if (toneGain(1, 0.5f, m) - ref1k < -3.0103) lo = m; else hi = m;
        }
        const double f3 = std::sqrt(lo * hi);
        std::printf("6. GLASS: 73 Hz %.1f dB lower at +1 (>= 6), 4.2 kHz %.1f dB higher (6-10), HP -3 dB at g 0: %.1f Hz (%.0f +-5 %%)\n",
                    d73, d42, f3, fExp);
        TK_CHECK(d73 >= 6.0, "GLASS low cut %.1f dB", d73);
        TK_CHECK(d42 >= 6.0 && d42 <= 10.0, "GLASS presence %.1f dB", d42);
        TK_CHECK(std::fabs(f3 / fExp - 1.0) <= 0.05, "HP corner %.1f Hz", f3);
        // low strings survive warm GLASS (review 1): low D 73.4 Hz within 1 dB of 1 kHz at GLASS -1 on every guitar
        // style; low B 30.9 Hz within 1.5 dB at the Bass Sheen GLASS (+40)
        std::printf("   low end re 1 kHz: GLASS -1, 73.4 Hz:");
        for (int s = 0; s < 7; ++s) {
            const double d = toneGain(s, 0.f, 73.4) - toneGain(s, 0.f, 1000);
            std::printf(" %s %+.2f", neon::kStyles[s].name, d);
            TK_CHECK(d >= -1.0, "style %s loses the low D at GLASS -1 (%.2f dB)", neon::kStyles[s].name, d);
        }
        {
            const double dB = toneGain(7, 0.7f, 30.9) - toneGain(7, 0.7f, 1000), dE = toneGain(7, 0.7f, 41.2) - toneGain(7, 0.7f, 1000);
            const double dG = toneGain(0, 0.675f, 73.4) - toneGain(0, 0.675f, 1000);
            std::printf(" dB\n   Bass Sheen GLASS +40: low B 30.9 Hz %+.2f dB, low E 41.2 Hz %+.2f dB (>= -1.5); Cutting preset low D %+.2f dB\n",
                        dB, dE, dG);
            TK_CHECK(dB >= -1.5 && dE >= -1.5, "Bass Sheen cuts the bass fundamentals");
        }
        // LINE on the DI fixture
        setup(c, 0, 0.f, 0.f, 0.f, 0.5f, false, false);
        Buf L0, R0;
        runMono(c, di, L0, R0);
        setup(c, 0, 0.f, 0.f, 0.f, 0.5f, false, true);
        runMono(c, di, L, R);
        const double dr = db(rms(L)) - db(rms(L0));
        const double t10 = toneGain(0, 0.5f, 10000, true) - toneGain(0, 0.5f, 10000, false);
        setup(c, 0, 0.f, 0.f, 0.f, 0.5f, false, true);
        const Buf s1 = sine(fs, 1000, 0.5, 1.0);
        runMono(c, s1, L, R);
        const double f1 = tk::toneDb(L, (size_t)(0.5 * fs), 1000, fs);
        double hsum = 0;
        for (int h = 2; h <= 5; ++h) hsum += std::pow(10.0, (tk::toneDb(L, (size_t)(0.5 * fs), 1000.0 * h, fs) - f1) / 10.0);
        const double thd = 100.0 * std::sqrt(hsum);
        std::printf("   LINE: RMS on/off %+.2f dB (+-1), 10 kHz %.1f dB lower (>= 12), THD at -6 dBFS %.2f %% (0.5-3)\n", dr, -t10, thd);
        TK_CHECK(std::fabs(dr) <= 1.0, "LINE level %+.2f dB", dr);
        TK_CHECK(-t10 >= 12.0, "LINE top end %.1f dB", -t10);
        TK_CHECK(thd >= 0.5 && thd <= 3.0, "LINE THD %.2f %%", thd);
    }

    // ---- 7. echo sync
    if (tk::section("echo.sync")) {
        auto echoPos = [&](double rate, Host h, int timeIdx, int style = 0) {
            if (rate != rk->sampleRate()) c->prepare(rate, 256);
            setup(c, style, 0.f, 0.f, 1.f, 0.5f, true);
            c->setParam(pTime, timeV(timeIdx));
            rk->testMutePlate = true;
            Buf x((size_t)(rate * 3.2), 0.f);
            x[1000] = 0.5f;
            runMono(c, x, L, R, {}, h);
            rk->testMutePlate = false;
            const size_t d0 = argmaxAbs(L, 0, 2000);
            const size_t d1 = argmaxAbs(L, 2000 + (size_t)(0.03 * rate), L.size());
            return (double)d1 - (double)d0;
        };
        Host h120{true, 120, true}, h90{true, 90, true}, none{}, h50{true, 50, true};
        const double a = echoPos(fs, h120, 4), b = echoPos(fs, h90, 5), cN = echoPos(fs, none, 4), d = echoPos(fs, h50, 7);
        std::printf("7. echo: 120 BPM 1/8 D %.0f (18000), 90 BPM 1/4 %.0f (32000), no host %.0f (18000), 50 BPM 1/2 %.0f (57600)\n", a, b, cN, d);
        TK_CHECK(std::fabs(a - 18000) <= 1, "1/8 D at 120");
        TK_CHECK(std::fabs(b - 32000) <= 1, "1/4 at 90");
        TK_CHECK(std::fabs(cN - 18000) <= 1, "fallback 120 BPM");
        TK_CHECK(std::fabs(d - 57600) <= 1, "halving above 1.5 s");
        for (double r2 : {44100.0, 96000.0, 192000.0}) {
            const double e = echoPos(r2, h120, 4);
            TK_CHECK(std::fabs(e - 0.375 * r2) <= 1, "echo at %.0f Hz: %.0f samples", r2, e);
            std::printf("   at %.0f Hz: %.0f samples = %.3f ms (375)\n", r2, e, e / r2 * 1000);
        }
        c->prepare(fs, 256);
        // repeat ratio: 1 kHz burst, CENTRE style, compare repeats 2 and 3 (ducking released by then)
        setup(c, 0, 0.f, 0.f, 1.f, 0.5f, true);
        rk->testMutePlate = true;
        Buf x((size_t)(fs * 1.6), 0.f);
        for (size_t i = 0; i < (size_t)(0.05 * fs); ++i) x[i + 100] = (float)(0.1 * std::sin(2 * PI * 1000 * (double)i / fs) * std::sin(PI * (double)i / (0.05 * fs)));
        runMono(c, x, L, R, {}, h120);
        rk->testMutePlate = false;
        const size_t T = 18000;
        const double r2 = db(tk::peakAbs(L, 100 + 2 * T, 100 + 2 * T + 3000)), r3 = db(tk::peakAbs(L, 100 + 3 * T, 100 + 3 * T + 3000));
        const double fbDb = db(neon::kStyles[0].fb);
        std::printf("   repeat ratio %.2f dB (feedback %.2f dB, +-0.5)\n", r3 - r2, fbDb);
        TK_CHECK(std::fabs((r3 - r2) - fbDb) <= 0.5, "repeat ratio");
        // tempo jump 120 -> 140 mid-note
        setup(c, 1, 0.f, 0.f, 0.6f, 0.5f, true);
        rk->testMutePlate = true;
        const Buf s = sine(fs, 220, 0.3, 3.0);
        const size_t jump = (size_t)(1.5 * fs);
        std::vector<float> l(64), rr(64);
        L.assign(s.size(), 0.f);
        size_t activeAt = 0;
        for (size_t pos = 0; pos < s.size(); pos += 64) {
            Transport t;
            t.valid = true; t.playing = true; t.bpm = pos >= jump ? 140 : 120; t.ppq = 0;
            c->setTransport(t);
            std::memcpy(l.data(), &s[pos], 256);
            std::memcpy(rr.data(), &s[pos], 256);
            const float* ins[2] = {l.data(), rr.data()};
            float* outs[2] = {l.data(), rr.data()};
            c->process(ins, outs, 64);
            std::memcpy(&L[pos], l.data(), 256);
            if (pos >= jump && !activeAt && rk->echoDelaySamples() == (int)std::lround(0.75 * 60 / 140 * fs)) activeAt = pos + 64;
        }
        rk->testMutePlate = false;
        const double ms = (double)(activeAt - jump) / fs * 1000;
        const double st = tk::maxStep(L, jump - 4800, jump + 9600), sd = tk::maxStep(s, jump - 4800, jump + 9600);
        std::printf("   tempo jump 120->140: new time active after %.1f ms (<= 45), max step %.4f vs dry %.4f (<= 2x)\n", ms, st, sd);
        TK_CHECK(activeAt > 0 && ms <= 45.0, "tempo jump too slow");
        TK_CHECK(st <= 2.0 * sd, "tempo jump clicks");
    }

    // ---- 8. ducking
    if (tk::section("echo.duck")) {
        auto echoOnly = [&](int style, bool echo, Buf& eL) {
            Host h{true, 120, true};
            setup(c, style, 0.f, 0.f, 1.f, 0.5f, echo);
            c->setParam(pTime, timeV(7)); // 1/2 = 1 s at 120 BPM
            rk->testMutePlate = true;
            Buf x = sine(fs, 330, 0.3, 4.0);
            for (size_t i = (size_t)(2.0 * fs); i < x.size(); ++i) x[i] = 0.f;
            for (size_t i = 0; i < 240; ++i) x[(size_t)(2.0 * fs) - 240 + i] *= (float)(1.0 - i / 240.0);
            Buf l, r;
            runMono(c, x, l, r, {}, h);
            rk->testMutePlate = false;
            eL = l;
            return x;
        };
        std::printf("8. ducking (echo level during the note vs 0.6-0.9 s after it stops):");
        for (int s = 0; s < neon::kNumStyles; ++s) {
            if (neon::kStyles[s].duckDb < 8) continue;
            Buf on, off;
            echoOnly(s, true, on);
            echoOnly(s, false, off);
            const Buf e = add(on, off, -1.0);
            const double during = db(rms(e, (size_t)(1.3 * fs), (size_t)(1.9 * fs)));
            const double after = db(rms(e, (size_t)(2.6 * fs), (size_t)(2.9 * fs)));
            std::printf(" %s %.1f dB (duck %.0f)", neon::kStyles[s].name, after - during, neon::kStyles[s].duckDb);
            TK_CHECK(after - during >= neon::kStyles[s].duckDb - 2.0, "style %s ducks only %.1f dB", neon::kStyles[s].name, after - during);
        }
        std::printf("\n");
        // ECHO off: echo gone after 100 ms
        Host h{true, 120, true};
        setup(c, 1, 0.f, 0.f, 1.f, 0.5f, true);
        rk->testMutePlate = true;
        Buf x = sine(fs, 330, 0.3, 3.0);
        for (size_t i = (size_t)(1.0 * fs); i < x.size(); ++i) x[i] = 0.f;
        runMono(c, x, L, R, {{(size_t)(1.5 * fs), pEcho, 0.f}}, h);
        rk->testMutePlate = false;
        const double rest = db(std::max(tk::peakAbs(L, (size_t)(1.6 * fs)), tk::peakAbs(R, (size_t)(1.6 * fs))));
        std::printf("   ECHO off: peak 100 ms after switching off %.1f dBFS (< -70)\n", rest);
        TK_CHECK(rest < -70.0, "echo still audible after off (%.1f dBFS)", rest);
    }

    // ---- 10. plate
    if (tk::section("plate", neon::kNumStyles)) {
        std::printf("10. plate: style RT60 target / measured (1 kHz octave), dark top (12-20 k re 1-3 k), L/R corr\n");
        for (int s = 0; s < neon::kNumStyles; ++s) {
            if (!tk::mine(s)) continue;
            setup(c, s, 0.f, 0.f, 1.f, 0.5f);
            rk->testMuteEcho = true;
            Buf x((size_t)(fs * 7.0), 0.f);
            std::mt19937 rng(11);
            std::uniform_real_distribution<double> u(-1, 1);
            for (size_t i = 0; i < (size_t)(0.1 * fs); ++i) x[i] = (float)(0.3 * u(rng));
            runMono(c, x, L, R);
            Buf L0, R0;
            setup(c, s, 0.f, 0.f, 1.f, 0.5f);
            rk->testMuteEcho = true;
            rk->testMutePlate = true;
            runMono(c, x, L0, R0);
            rk->testMutePlate = rk->testMuteEcho = false;
            const Buf pL = add(L, L0, -1.0), pR = add(R, R0, -1.0);
            const double rt = rt60Octave(pL, fs, (size_t)(0.12 * fs));
            const auto P = powerSpec(pL, (size_t)(0.2 * fs), (size_t)(0.7 * fs), 4096);
            const double dark = 10 * std::log10(bandPow(P, fs, 1000, 3000) / (bandPow(P, fs, 12000, 20000) + 1e-30));
            const double cr = corr(pL, pR, (size_t)(0.2 * fs), (size_t)(1.5 * fs));
            const double tgt = neon::kStyles[s].rt60;
            std::printf("   %-8s %.2f / %.2f s, top %.1f dB below (>= 18), corr %.2f (< 0.5)\n", neon::kStyles[s].name, tgt, rt, dark, cr);
            TK_CHECK(std::fabs(rt / tgt - 1.0) <= 0.25, "style %s RT %.2f vs %.2f", neon::kStyles[s].name, rt, tgt);
            const double darkMin = s == 6 ? 12.0 : 18.0; // MATH: the brighter, modern plate
            TK_CHECK(dark >= darkMin, "style %s plate top too bright (%.1f dB)", neon::kStyles[s].name, dark);
            TK_CHECK(std::fabs(cr) < 0.5, "style %s plate L/R correlation %.2f", neon::kStyles[s].name, cr);
        }
    }
    if (tk::section("plate.noise")) { // 60 s of full-scale noise at ANIME
        setup(c, 5, 1.f, 1.f, 1.f, 1.f, true);
        std::mt19937 rng(3);
        std::uniform_real_distribution<double> u(-1, 1);
        Buf x((size_t)(fs * 60.0));
        for (auto& v : x) v = (float)u(rng);
        runMono(c, x, L, R);
        const double pk = std::max(tk::peakAbs(L), tk::peakAbs(R));
        std::printf("   60 s full-scale noise (ANIME, all at 100 %%): finite %d, peak %.3f (< 1.0)\n", tk::allFinite(L) && tk::allFinite(R), pk);
        TK_CHECK(tk::allFinite(L) && tk::allFinite(R) && pk < 1.0, "full-scale noise");
    }

    // ---- 11. style switch clicks
    if (tk::section("style.steps")) {
        Buf x((size_t)(fs * 4.5), 0.f);
        for (double f : {146.83, 220.0, 277.18, 369.99}) {
            Buf s = sine(fs, f, 0.08, 4.5);
            for (size_t i = 0; i < s.size(); ++i) x[i] += s[i] * (float)std::min(1.0, (double)i / (0.02 * fs));
        }
        c->loadProgram(1);
        c->reset();
        std::vector<Ev> ev;
        for (int s = 0; s < 8; ++s) ev.push_back({(size_t)((0.25 + 0.5 * s) * fs), pStyle, styleV((s + 1) % 8)});
        runMono(c, x, L, R, ev, Host{true, 120, true});
        const double st = std::max(tk::maxStep(L, (size_t)(0.1 * fs)), tk::maxStep(R, (size_t)(0.1 * fs)));
        const double sd = tk::maxStep(x, (size_t)(0.1 * fs));
        std::printf("11. style stepping every 0.5 s: max step %.4f vs dry %.4f (<= 2x), finite %d\n", st, sd, tk::allFinite(L) && tk::allFinite(R));
        TK_CHECK(st <= 2.0 * sd && tk::allFinite(L) && tk::allFinite(R), "style switch clicks");
    }

    // ---- 12. control audit (from Night Drive)
    if (tk::section("controls")) {
        std::printf("12. control audit (level-matched LSD from Night Drive, guitar fixture, need >= 1.0 dB):\n   ");
        Buf in(gtr);
        in.resize(gtr.size() + (size_t)(2 * fs), 0.f);
        const Host h{true, 110, true};
        auto render = [&](int p, float v, Buf& l, Buf& r) {
            c->loadProgram(1);
            if (p >= 0) c->setParam(p, v);
            c->reset();
            runMono(c, in, l, r, {}, h);
        };
        Buf l0, r0, l1, r1;
        const char* names[] = {"SQUASH", "CHORUS", "SPACE", "GLASS", "ECHO", "LINE"};
        for (int p : {pSquash, pChorus, pSpace, pGlass, pEcho, pLine}) {
            render(p, 0.f, l0, r0);
            render(p, 1.f, l1, r1);
            double d = std::max(lsd(l0, l1, fs), lsd(r0, r1, fs));
            if (p == pChorus || p == pSpace) {
                d = std::max(d, lsd(add(l0, r0, -1.0), add(l1, r1, -1.0), fs));
                d = std::max(d, lsd(r0, r1, fs));
            }
            std::printf("%s %.1f  ", names[p], d);
            TK_CHECK(d >= 1.0, "%s 0->1 LSD %.2f dB", names[p], d);
        }
        render(pOutput, 0.f, l0, r0);
        render(pOutput, 1.f, l1, r1);
        const double outRange = db(rms(l1)) - db(rms(l0));
        std::printf("OUTPUT range %.1f dB (24)\n   STYLE neighbours:", outRange);
        TK_CHECK(std::fabs(outRange - 24.0) < 0.5, "OUTPUT range");
        for (int s = 0; s + 1 < 8; ++s) {
            render(pStyle, styleV(s), l0, r0);
            render(pStyle, styleV(s + 1), l1, r1);
            const double d = std::max(lsd(l0, l1, fs), lsd(r0, r1, fs));
            std::printf(" %d-%d %.1f", s, s + 1, d);
            TK_CHECK(d >= 1.0, "STYLE %d vs %d LSD %.2f", s, s + 1, d);
        }
        render(pTime, timeV(2), l0, r0);
        render(pTime, timeV(5), l1, r1);
        const double dt = std::max(lsd(l0, l1, fs), lsd(r0, r1, fs));
        std::printf("\n   TIME 1/8 vs 1/4: %.1f dB\n", dt);
        TK_CHECK(dt >= 1.0, "TIME LSD %.2f", dt);
        std::printf("   since 1.1: ");
        for (int m = 0; m + 1 < neon::kNumModes; ++m) {
            render(pMode, modeV(m), l0, r0);
            render(pMode, modeV(m + 1), l1, r1);
            const double d = std::max(std::max(lsd(l0, l1, fs), lsd(r0, r1, fs)), lsd(add(l0, r0, -1.0), add(l1, r1, -1.0), fs));
            std::printf("MODE %d-%d %.1f  ", m, m + 1, d);
            TK_CHECK(d >= 1.0, "MODE %d vs %d LSD %.2f", m, m + 1, d);
        }
        for (int p : {pBloom, pRepeats}) { // the lower half already does something, the upper half still more
            Buf l2, r2;
            render(p, 0.f, l0, r0);
            render(p, 0.35f, l1, r1);
            render(p, 1.f, l2, r2);
            const double d1 = std::max(lsd(l0, l1, fs), lsd(r0, r1, fs)), d2 = std::max(lsd(l1, l2, fs), lsd(r1, r2, fs));
            std::printf("%s 0-35 %% %.1f, 35-100 %% %.1f  ", p == pBloom ? "BLOOM" : "REPEATS", d1, d2);
            TK_CHECK(d1 >= 1.0 && d2 >= 1.0, "%s LSD %.2f / %.2f", p == pBloom ? "BLOOM" : "REPEATS", d1, d2);
        }
        std::printf("\n");
    }

    // ---- 13. stress
    if (tk::section("stress")) {
        c->loadProgram(0);
        c->reset();
        std::mt19937 rng(42);
        std::uniform_real_distribution<double> u(0, 1);
        const size_t N = (size_t)(fs * 30);
        Buf x(N), y(N);
        for (size_t i = 0; i < N; ++i) {
            const int seg = (int)(i / (size_t)(fs * 0.7)) % 4;
            x[i] = seg == 0 ? (float)(2 * u(rng) - 1) : seg == 1 ? 0.f : seg == 2 ? 0.9f : (float)(0.5 * std::sin(i * 0.05));
            y[i] = seg == 2 ? -0.9f : (float)(2 * u(rng) - 1) * (seg == 0 ? 1.f : 0.3f);
        }
        std::vector<Ev> ev;
        for (size_t p = 0; p < N; p += (size_t)(fs * (0.05 + 0.45 * u(rng)))) {
            const int k = (int)(u(rng) * kNP) % kNP;
            ev.push_back({p, k, (float)u(rng)});
            if (u(rng) < 0.3) ev.push_back({p, -1, (float)(u(rng) < 0.2 ? 0.0 : 20 + 380 * u(rng))});
        }
        runSt(c, x, y, L, R, ev, Host{true, 120, true}, 199);
        const double pk = std::max(tk::peakAbs(L), tk::peakAbs(R));
        std::printf("13. stress 30 s random automation + noise/silence/DC: finite %d, peak %.3f (<= 0.98)\n", tk::allFinite(L) && tk::allFinite(R), pk);
        TK_CHECK(tk::allFinite(L) && tk::allFinite(R) && pk <= 0.98, "stress");
    }

    // ---- 14. state
    if (tk::section("state")) {
        c->loadProgram(7);
        c->setParam(pGlass, 0.3f);
        const auto st = c->saveState();
        std::unique_ptr<PluginCore> c2(createPluginCore());
        const bool ok = c2->loadState(st.data(), st.size());
        bool same = ok && c2->currentProgram() == c->currentProgram();
        for (int i = 0; i < kNP; ++i) same = same && std::fabs(c2->param(i) - c->param(i)) < 1e-6f;
        std::printf("14. state round-trip %s\n", same ? "ok" : "FAILED");
        TK_CHECK(same, "state round-trip");
        c->loadProgram(0);
    }

    // ---- 15. latency 0, in place vs out of place, sample rates
    if (tk::section("latency")) {
        TK_CHECK(c->latencySamples() == 0, "latency must be 0");
        c->loadProgram(1);
        c->reset();
        Buf L1, R1;
        runSt(c, gtr, gtr, L, R, {}, Host{true, 110, true}, 256, true);
        c->loadProgram(1);
        c->reset();
        runSt(c, gtr, gtr, L1, R1, {}, Host{true, 110, true}, 256, false);
        bool same = true;
        for (size_t i = 0; i < L.size(); ++i) same = same && L[i] == L1[i] && R[i] == R1[i];
        std::printf("15. latency %d; in-place == out-of-place: %s\n", c->latencySamples(), same ? "bit-exact" : "DIFFERENT");
        TK_CHECK(same, "in-place differs");
        // dry impulse lands at sample 0 (no delay through the chain)
        setup(c, 0, 0.f, 0.f, 0.f, 0.5f);
        Buf imp((size_t)fs, 0.f);
        imp[0] = 0.5f;
        runMono(c, imp, L, R);
        TK_CHECK(argmaxAbs(L, 0, 100) == 0, "impulse peak not at sample 0");
    }
    if (tk::section("rates", 4)) {
        std::printf("15b. sample rates: chorus rate (CUTTING) / plate RT (NIGHT)\n");
        int item = 0;
        for (double r2 : {44100.0, 48000.0, 96000.0, 192000.0}) {
            if (!tk::mine(item++)) continue;
            c->prepare(r2, 256);
            setup(c, 0, 0.f, 1.f);
            rk->testWetOnly = true;
            const Buf s = sine(r2, 440.0, 0.3, 4.6);
            runMono(c, s, L, R);
            rk->testWetOnly = false;
            std::vector<double> tr = pitchTrack(R, r2, 440.0, 0.5, 4.6, 0.02, 0.005);
            double mean = 0;
            for (double v : tr) mean += v;
            mean /= (double)tr.size();
            // rate from the first and last rising crossing
            std::vector<double> rises;
            int sg = 0;
            for (size_t i = 0; i < tr.size(); ++i) {
                const double v = tr[i] - mean;
                if (v > 2.0 && sg <= 0) { if (sg < 0) rises.push_back(0.5 + 0.005 * (double)i); sg = 1; }
                else if (v < -2.0 && sg >= 0) sg = -1;
            }
            double rate = 0;
            if (rises.size() >= 2) rate = (double)(rises.size() - 1) / (rises.back() - rises.front());
            setup(c, 1, 0.f, 0.f, 1.f);
            rk->testMuteEcho = true;
            Buf x((size_t)(r2 * 5.0), 0.f);
            std::mt19937 rng(11);
            std::uniform_real_distribution<double> u(-1, 1);
            for (size_t i = 0; i < (size_t)(0.1 * r2); ++i) x[i] = (float)(0.3 * u(rng));
            Buf L0, R0;
            runMono(c, x, L, R);
            setup(c, 1, 0.f, 0.f, 1.f);
            rk->testMuteEcho = rk->testMutePlate = true;
            runMono(c, x, L0, R0);
            rk->testMuteEcho = rk->testMutePlate = false;
            const double rt = rt60Octave(add(L, L0, -1.0), r2, (size_t)(0.12 * r2));
            std::printf("   %6.0f Hz: %.3f Hz (0.50 +-1 %%), RT %.2f s (1.80 +-25 %%)\n", r2, rate, rt);
            TK_CHECK(std::fabs(rate / 0.5 - 1.0) <= 0.01, "chorus rate at %.0f Hz: %.3f", r2, rate);
            TK_CHECK(std::fabs(rt / 1.8 - 1.0) <= 0.25, "plate RT at %.0f Hz: %.2f", r2, rt);
        }
        c->prepare(fs, 256);
    }

    // ---- 16. CPU
    if (tk::section("cpu", 1, tk::Exclusive)) {
        c->loadProgram(7);
        for (int p : {pSquash, pChorus, pSpace, pGlass, pEcho}) c->setParam(p, 1.f);
        c->reset();
        const double worst = tk::bench(c, fs);
        c->setParam(pLine, 1.f);
        const double withLine = tk::bench(c, fs), at1 = tk::bench(c, fs, {}, 1), at16 = tk::bench(c, fs, {}, 16);
        c->setParam(pBloom, 1.f);
        c->setParam(pRepeats, 1.f);
        double all = 0.0, all1 = 0.0;
        for (int m = 0; m < neon::kNumModes; ++m) {
            c->setParam(pMode, modeV(m));
            const double v = tk::bench(c, fs);
            std::printf("%s%s %.2f %%", m ? ", " : "16. cpu, everything on: MODE ", neon::kModeNames[m], v);
            all = std::max(all, v);
            all1 = std::max(all1, tk::bench(c, fs, {}, 1));
        }
        c->loadProgram(0);
        c->reset();
        const double def = tk::bench(c, fs);
        std::printf("\n    default %.2f %%, ANIME + ECHO + the old knobs 100 %% %.2f %%, plus LINE %.2f %% (block 1: %.2f, block 16: %.2f), plus the new knobs "
                    "%.2f %% (block 1: %.2f) (budget 2 %%)\n", def, worst, withLine, at1, at16, all, all1);
        TK_CHECK(at1 < 2.0 && all1 < 2.0, "CPU at block 1: %.2f %% / %.2f %%", at1, all1);
        TK_CHECK(all < 2.0, "over the 2 %% budget with everything on (%.2f %%)", all);
        TK_CHECK(withLine < 2.0, "over the 2 %% budget (%.2f %%)", withLine);
    }

    // ---- 18. levels on real playing densities, loud->soft drift, onset peaks, block size, non-finite input (reviews)
    {
        const Buf fS = fixSingles(fs), fT = fixStrums(fs), fC = fixChords(fs), fP = fixPalm(fs);
        const Buf* fx[3] = {&fS, &fT, &fC};
        const char* fxName[3] = {"singles", "strums", "chords"};
        const Host h{true, 110, true};
        auto lvl = [&](const Buf& in, const Buf& l, const Buf& r) {
            const double pw = 0.5 * (rms(l) * rms(l) + rms(r) * rms(r));
            return 10 * std::log10(pw + 1e-30) - db(rms(in));
        };
        // a. SQUASH keeps the loudness on all three densities (CUTTING, chorus / space off, GLASS 0)
        if (tk::section("levels.squash")) {
        std::printf("18a. loudness re SQUASH 0 (CUTTING, chorus/space off), SQUASH 25/50/75/100 %%, need within 1.5 dB:\n");
        double worstSq = 0;
        for (int f = 0; f < 3; ++f) {
            setup(c, 0, 0.f, 0.f, 0.f, 0.5f);
            runMono(c, *fx[f], L, R, {}, h);
            const double l0 = lvl(*fx[f], L, R);
            std::printf("   %-8s", fxName[f]);
            for (float sq : {0.25f, 0.5f, 0.75f, 1.f}) {
                setup(c, 0, sq, 0.f, 0.f, 0.5f);
                runMono(c, *fx[f], L, R, {}, h);
                const double d = lvl(*fx[f], L, R) - l0;
                std::printf(" %+5.2f", d);
                worstSq = std::max(worstSq, std::fabs(d));
            }
            std::printf(" dB\n");
        }
        TK_CHECK(worstSq <= 1.5, "SQUASH changes the loudness by %.2f dB on real densities", worstSq);
        }
        // b. every guitar preset within 1.5 dB of dry on all three densities; Cutting on strums within 1 dB
        if (tk::section("levels.presets", kNumPresets)) {
        std::printf("18b. preset level re dry (dB) on singles / strums / chords (need within 1.5; Cutting strums within 1.0):\n");
        double spreadMax = 0;
        for (int p = 0; p < kNumPresets; ++p) {
            if (isBass(p) || !tk::mine(p)) continue;
            double lo = 99, hi = -99, capPct = 0;
            std::printf("   %-15s", c->programName(p));
            for (int f = 0; f < 3; ++f) {
                c->loadProgram(p);
                c->reset();
                rk->capCount_ = 0;
                runMono(c, *fx[f], L, R, {}, h);
                capPct = std::max(capPct, 100.0 * (double)rk->capCount_ / (double)L.size());
                const double d = lvl(*fx[f], L, R);
                lo = std::min(lo, d);
                hi = std::max(hi, d);
                std::printf(" %+5.2f", d);
                TK_CHECK(std::fabs(d) <= 1.5, "preset %s on %s: %+.2f dB re dry", c->programName(p), fxName[f], d);
                if (p == 0 && f == 1) TK_CHECK(std::fabs(d) <= 1.0, "Cutting on 16th strums %+.2f dB re dry", d);
            }
            spreadMax = std::max(spreadMax, hi - lo);
            std::printf("   (spread %.2f, onset cap > 0.1 dB on %.2f %% of samples)\n", hi - lo, capPct);
        }
        std::printf("   largest spread across densities %.2f dB\n", spreadMax);
        }
        // c. loud -> soft: 4 s strums, then single notes 14 dB lower; gain re dry per second must not ride
        if (tk::section("levels.drift", 3)) {
        std::printf("18c. loud->soft drift (4 s strums, then notes 14 dB lower; gain re dry, s 5..15; need drift <= 1.5 dB):\n");
        {
            const Buf soft = fixSingles(fs, 12.0);
            Buf x(fT.begin(), fT.begin() + (size_t)(4 * fs));
            for (float v : soft) x.push_back(v * (float)std::pow(10.0, -14.0 / 20.0));
            int item = 0;
            for (int p : {0, 1, 5}) {
                if (!tk::mine(item++)) continue;
                c->loadProgram(p);
                c->setParam(pChorus, 0.f);
                c->setParam(pSpace, 0.f);
                c->reset();
                runMono(c, x, L, R, {}, h);
                double lo = 99, hi = -99, sx = 0, sy = 0, sxx = 0, sxy = 0;
                std::printf("   %-12s", c->programName(p));
                for (int sIdx = 5; sIdx < 15; ++sIdx) {
                    const size_t a = (size_t)(sIdx * fs), b = (size_t)((sIdx + 1) * fs);
                    const double g = db(rms(L, a, b)) - db(rms(x, a, b));
                    lo = std::min(lo, g);
                    hi = std::max(hi, g);
                    sx += sIdx; sy += g; sxx += (double)sIdx * sIdx; sxy += sIdx * g;
                    std::printf(" %+.1f", g);
                }
                // drift = least-squares trend over the 10 s; the range also holds the note-to-note differences
                const double slope = (10 * sxy - sx * sy) / (10 * sxx - sx * sx), drift = slope * 10.0;
                std::printf("  drift %+.2f dB / 10 s, range %.2f dB\n", drift, hi - lo);
                TK_CHECK(std::fabs(drift) <= 1.5, "preset %s rides the level after a loud->soft step (%.2f dB)", c->programName(p), drift);
                TK_CHECK(hi - lo <= 2.0, "preset %s: soft part level range %.2f dB", c->programName(p), hi - lo);
            }
        }
        }
        // d. hot input: peaks at -3 dBFS never reach the safety ceiling (-1 dBFS) on any preset
        if (tk::section("levels.hot", kNumPresets)) {
            const float k3 = (float)std::pow(10.0, 3.0 / 20.0);
            const Buf* gx[3] = {&fS, &fT, &fP};
            int over = 0;
            double worst = -99;
            for (int p = 0; p < kNumPresets; ++p) {
                if (!tk::mine(p)) continue;
                for (int f = 0; f < (isBass(p) ? 1 : 3); ++f) {
                    const Buf in = scaled(isBass(p) ? bass : *gx[f], k3);
                    c->loadProgram(p);
                    c->reset();
                    runMono(c, in, L, R, {}, h);
                    const double pk = std::max(tk::peakAbs(L), tk::peakAbs(R));
                    worst = std::max(worst, db(pk));
                    int o = 0;
                    for (size_t i = 0; i < L.size(); ++i) o += std::fabs(L[i]) > 0.891f || std::fabs(R[i]) > 0.891f;
                    if (o) std::printf("   over: %s on fixture %d: %d samples, peak %.2f dBFS\n", c->programName(p), f, o, db(pk));
                    over += o;
                }
            }
            std::printf("18d. input peaks -3 dBFS, all presets x singles/strums/palm mutes (bass: bass fixture): highest output peak %.2f dBFS, "
                        "%d samples above -1 dBFS (need 0)\n", worst, over);
            TK_CHECK(over == 0, "%d samples reach the safety ceiling at -3 dBFS input", over);
        }
        // e. block-size independence: Cutting and Night Drive at blocks 1, 7, 33, 4096 vs 256
        if (tk::section("blocks")) {
            std::printf("18e. block size (vs 256): ");
            double worstDiff = -400;
            for (int p : {0, 1, 13, 18}) { // with the 1.1 parts: BLOOM + REPEATS, ROTOR
                Buf L0, R0;
                c->loadProgram(p);
                c->reset();
                runSt(c, gtr, gtr, L0, R0, {}, h, 256);
                const double ref = db(rms(L0));
                for (int b : {1, 7, 33, 4096}) {
                    c->loadProgram(p);
                    c->reset();
                    runSt(c, gtr, gtr, L, R, {}, h, b);
                    const double d = std::max(db(rms(add(L, L0, -1.0))), db(rms(add(R, R0, -1.0)))) - ref;
                    worstDiff = std::max(worstDiff, d);
                    std::printf("%s/%d %s  ", c->programName(p), b, d < -300 ? "bit-exact" : "differs");
                    TK_CHECK(d <= -90.0, "preset %d at block %d differs by %.1f dB", p, b, d);
                }
            }
            std::printf("\n     worst difference %.0f dB\n", worstDiff);
        }
        // f. non-finite / absurd input: NaN, +Inf, 1e30 bursts
        if (tk::section("hostile", 1, tk::Exclusive)) {
            c->loadProgram(1);
            c->reset();
            Buf x(gtr);
            const size_t a = (size_t)(1.0 * fs), b = (size_t)(2.0 * fs), cc = (size_t)(3.0 * fs);
            x[a] = NAN;
            for (size_t i = b; i < b + 100; ++i) x[i] = INFINITY;
            for (size_t i = cc; i < cc + 100; ++i) x[i] = (i & 1) ? 1e30f : -1e30f;
            runMono(c, x, L, R, {}, h);
            const bool fin = tk::allFinite(L) && tk::allFinite(R);
            const double after = db(rms(L, cc + 100 + 256, cc + 100 + 256 + (size_t)(0.2 * fs)));
            // CPU: 2 s of NaN vs 2 s of the guitar, 192 kHz, block 4096, ECHO on
            c->prepare(192000.0, 4096);
            c->loadProgram(1);
            c->reset();
            const Buf g192 = scaled(sine(192000.0, 220.0, 1.0, 2.0), 0.3);
            Buf nanIn(g192.size(), NAN);
            double sec[2] = {1e9, 1e9};
            for (int k = 0; k < 6; ++k) { // the best of three runs each
                const Buf& in = k & 1 ? nanIn : g192;
                tk::CpuTimer t;
                runSt(c, in, in, L, R, {}, h, 4096);
                sec[k & 1] = std::min(sec[k & 1], t.seconds());
            }
            const bool fin2 = tk::allFinite(L) && tk::allFinite(R);
            const double ratio = sec[1] / sec[0];
            c->prepare(fs, 256);
            std::printf("18f. NaN / +Inf / 1e30 input: output finite %d (all-NaN input at 192 kHz: %d), level 5 ms after the 1e30 "
                        "burst %.1f dBFS, CPU with NaN input %.2fx normal (need <= 2)\n", fin, fin2, after, ratio);
            TK_CHECK(fin && fin2, "non-finite output from non-finite input");
            TK_CHECK(after > -60.0, "output did not recover after the burst");
            TK_CHECK(ratio <= 2.0, "NaN input costs %.2fx CPU", ratio);
        }
    }

    // ================================================================ 19. regressions fixed in 1.1
    auto stereoDb = [&](const Buf& l, const Buf& r, double t0, double t1) {
        const double a = rms(l, (size_t)(t0 * fs), (size_t)(t1 * fs)), b = rms(r, (size_t)(t0 * fs), (size_t)(t1 * fs));
        return 10 * std::log10(0.5 * (a * a + b * b) + 1e-30);
    };
    auto hpf4k = [&](const Buf& x) { // leaves only what a click adds to a low sine
        dsp::SVF a, b;
        a.hp(4000, 0.5412, fs);
        b.hp(4000, 1.3066, fs);
        Buf y(x.size());
        for (size_t i = 0; i < x.size(); ++i) y[i] = (float)b.tick(a.tick(x[i]));
        return y;
    };
    // the first chord after a pause with hiss is not crushed (it was 14-26 dB down for 100 ms)
    if (tk::section("comp.hiss", 3)) {
        std::printf("19a. first chord after 2 s of hiss at -58 dBFS, gain re dry minus that of a chord in steady playing:\n");
        Buf ch = fixChords(fs);
        ch.resize((size_t)(2 * fs));
        std::mt19937 rng(3);
        std::uniform_real_distribution<double> u(-1, 1);
        Buf steady, first((size_t)(4 * fs));
        for (int k = 0; k < 4; ++k) steady.insert(steady.end(), ch.begin(), ch.end());
        for (float& v : first) v = (float)(0.00126 * u(rng));
        for (size_t i = 0; i < ch.size(); ++i) first[(size_t)(2 * fs) + i] += ch[i];
        int item = 0;
        for (int p : {0, 5, 10}) {
            if (!tk::mine(item++)) continue;
            const double w[4] = {0.02, 0.05, 0.1, 0.2}, need[3] = {-12.0, -4.0, -4.0};
            double g[2][3];
            for (int k = 0; k < 2; ++k) {
                c->loadProgram(p);
                for (int q : {pSpace, pChorus, pEcho}) c->setParam(q, 0.f);
                c->reset();
                const Buf& x = k ? first : steady;
                const double t0 = k ? 2.0 : 6.0;
                runMono(c, x, L, R);
                for (int i = 0; i < 3; ++i) g[k][i] = stereoDb(L, R, t0 + w[i], t0 + w[i + 1]) - stereoDb(x, x, t0 + w[i], t0 + w[i + 1]);
            }
            std::printf("   %-12s", c->programName(p));
            for (int i = 0; i < 3; ++i) {
                std::printf("  %.0f-%.0f ms %+.1f dB", w[i] * 1000, w[i + 1] * 1000, g[1][i] - g[0][i]);
                TK_CHECK(g[1][i] - g[0][i] >= need[i], "%s: first chord %.1f dB down", c->programName(p), g[1][i] - g[0][i]);
            }
            std::printf("\n");
        }
    }
    // the level is there from the start (the makeup took 2-4 s to arrive), and a pop does not push it
    if (tk::section("comp.level", 5)) {
        std::printf("19b. strums in 2 s windows, gain re dry; and how far a 50 ms pop (0 and +20 dBFS) moves the level 0.5-5 s later:\n");
        const Buf x = fixStrums(fs, 12.0);
        int item = 0;
        for (int p : {0, 1, 2, 5, 8}) {
            if (!tk::mine(item++)) continue;
            auto go = [&](double at, double amp, Buf& l, Buf& r) {
                Buf y(x);
                if (amp > 0) for (size_t i = 0; i < (size_t)(0.05 * fs); ++i) y[(size_t)(at * fs) + i] = (float)((i / 50 & 1) ? amp : -amp);
                c->loadProgram(p);
                c->setParam(pSpace, 0.f);
                c->reset();
                runMono(c, y, l, r, {}, Host{true, 110, true});
            };
            Buf l0, r0;
            go(0, 0, l0, r0);
            double lo = 99, hi = -99, pop[2] = {0, 0};
            std::printf("   %-12s", c->programName(p));
            for (int w = 0; w < 5; ++w) {
                const double g = stereoDb(l0, r0, 2 * w, 2 * w + 2) - stereoDb(x, x, 2 * w, 2 * w + 2);
                std::printf(" %+.2f", g);
                lo = std::min(lo, g);
                hi = std::max(hi, g);
            }
            for (double at : {0.0, 3.0})
                for (double amp : {1.0, 10.0}) {
                    go(at, amp, L, R);
                    for (double t = at + 0.5; t < at + 5.0; t += 0.5) pop[at > 0] = std::max(pop[at > 0], std::fabs(stereoDb(L, R, t, t + 0.5) - stereoDb(l0, r0, t, t + 0.5)));
                }
            std::printf("  spread %.2f dB, pop at the start %.2f dB, at 3 s %.2f dB\n", hi - lo, pop[0], pop[1]);
            TK_CHECK(hi - lo <= 1.3, "%s: level moves %.2f dB in the first seconds", c->programName(p), hi - lo);
            TK_CHECK(pop[0] <= 1.5 && pop[1] <= 0.7, "%s: a pop shifts the level by %.2f / %.2f dB", c->programName(p), pop[0], pop[1]);
        }
    }
    // the gain does not follow the waveform of a low note (4.6 % THD at 41 Hz before)
    if (tk::section("comp.ripple")) {
        std::printf("19c. THD of a low sine at the SQUASH of the presets:");
        for (int p : {0, 5, 10})
            for (double f : {41.0, 55.0}) {
                setup(c, p == 0 ? 0 : p == 5 ? 4 : 7, 0.65f);
                const Buf x = sine(fs, f, 0.35, 3.0);
                runMono(c, x, L, R);
                const double a = tk::toneDb(L, (size_t)(2 * fs), f, fs);
                double h = 0;
                for (int k = 2; k < 8; ++k) h += std::pow(10.0, (tk::toneDb(L, (size_t)(2 * fs), k * f, fs) - a) / 10.0);
                const double thd = 100.0 * std::sqrt(h);
                std::printf(" %s %.0f Hz %.3f %%", c->programName(p), f, thd);
                TK_CHECK(thd <= 0.3, "%s: %.2f %% THD at %.0f Hz", c->programName(p), thd, f);
            }
        std::printf("\n");
    }
    // a new sample rate leaves nothing of the old one behind: bit-exact with a fresh instance
    if (tk::section("rates.fresh")) {
        size_t diff = 0;
        for (auto r2 : {std::pair<double, double>{44100, 96000}, {48000, 192000}, {96000, 44100}}) {
            std::unique_ptr<PluginCore> a(createPluginCore()), b(createPluginCore());
            for (int p : {1, 13}) {
                Buf l1, r1;
                a->prepare(r2.first, 256);
                a->loadProgram(p);
                a->reset();
                runMono(a.get(), sine(r2.first, 300, 0.3, 0.2), L, R);
                a->prepare(r2.second, 256);
                b->prepare(r2.second, 256);
                b->loadProgram(p);
                b->reset();
                const Buf x = pink(r2.second, 0.7, 0.3, 5);
                runMono(a.get(), x, L, R);
                runMono(b.get(), x, l1, r1);
                for (size_t i = 0; i < L.size(); ++i) diff += L[i] != l1[i] || R[i] != r1[i];
            }
        }
        std::printf("19d. sample rate change: %zu samples differ from a fresh instance (need 0)\n", diff);
        TK_CHECK(diff == 0, "stale state after a sample rate change");
    }
    // switching while a note sounds: what appears above 4 kHz (a 220 Hz sine has nothing there)
    if (tk::section("clicks.switch", neon::kNumStyles + kNumPresets)) {
        Buf x = sine(fs, 220, 0.25, 2.2);
        for (size_t i = 0; i < 4800; ++i) x[i] *= (float)(0.5 - 0.5 * std::cos(PI * (double)i / 4800)); // no onset for the echo to repeat
        const size_t at = (size_t)(1.5 * fs), end = (size_t)(2.1 * fs);
        auto burst = [&](const std::vector<Ev>& ev, double& steady) {
            c->reset();
            runMono(c, x, L, R, ev, Host{true, 120, true});
            const Buf a = hpf4k(L), b = hpf4k(R);
            steady = db(std::max(tk::peakAbs(a, at - 9600, at), tk::peakAbs(b, at - 9600, at)));
            return db(std::max(tk::peakAbs(a, at, end), tk::peakAbs(b, at, end)));
        };
        double worst = -300, st = 0;
        int wa = 0, wb = 0;
        for (int a = 0; a < neon::kNumStyles; ++a) { // every STYLE pair at SPACE 100 %, echo on
            if (!tk::mine(a)) continue;
            for (int b = 0; b < neon::kNumStyles; ++b) {
                if (a == b) continue;
                c->loadProgram(1);
                c->setParam(pSpace, 1.f);
                c->setParam(pStyle, styleV(a));
                const double v = burst({{at, pStyle, styleV(b)}}, st);
                if (v > worst) { worst = v; wa = a; wb = b; }
            }
        }
        if (worst > -300) std::printf("19e. STYLE pairs: worst %.1f dBFS (%s -> %s)\n", worst, neon::kStyles[wa].name, neon::kStyles[wb].name);
        TK_CHECK(worst <= -50.0, "STYLE %d -> %d ticks at %.1f dBFS", wa, wb, worst);
        for (int a = 0; a < kNumPresets; ++a) { // preset pairs. BLOOM has a shimmer of its own above 4 kHz
            if (!tk::mine(neon::kNumStyles + a)) continue;
            double w = -300;
            int to = 0;
            for (int b = 0; b < kNumPresets; ++b) {
                if (a == b || c->programValue(b, pBloom) > 0.2f) continue;
                c->loadProgram(a);
                std::vector<Ev> ev;
                for (int i = 0; i < kNP; ++i) ev.push_back({at, i, c->programValue(b, i)});
                const double v = burst(ev, st);
                if (v > std::max(w, st + 3.0)) { w = v; to = b; }
            }
            std::printf("19e. from %-16s worst %.1f dBFS (to %s)\n", c->programName(a), w, c->programName(to));
            TK_CHECK(w <= -50.0, "preset %d -> %d ticks at %.1f dBFS", a, to, w);
        }
    }
    // CHORUS switched on again in silence plays nothing from before (-31.6 dBFS before)
    if (tk::section("chorus.reengage")) {
        double worst = -400;
        for (int m = 0; m < neon::kNumModes; ++m) {
            c->loadProgram(1);
            c->setParam(pMode, modeV(m));
            c->setParam(pChorus, 0.8f);
            c->setParam(pSpace, 0.f);
            c->reset();
            Buf x = sine(fs, 330, 0.5, 2.5);
            for (size_t i = (size_t)fs; i < x.size(); ++i) x[i] = 0.f;
            runMono(c, x, L, R, {{(size_t)(0.5 * fs), pChorus, 0.f}, {(size_t)(2.0 * fs), pChorus, 0.8f}});
            worst = std::max(worst, db(std::max(tk::peakAbs(L, (size_t)(2.0 * fs)), tk::peakAbs(R, (size_t)(2.0 * fs)))));
        }
        std::printf("19f. CHORUS switched on again in silence: %.0f dBFS (<= -90)\n", worst);
        TK_CHECK(worst <= -90.0, "old audio at %.1f dBFS when the chorus comes back", worst);
        // and it comes and goes without a click while a note sounds
        double click = -400;
        for (int m = 0; m < neon::kNumModes; ++m)
            for (int k = 0; k < 4; ++k) {
                const float lo = 0.f, hi = k < 2 ? 0.02f : 0.8f;
                setup(c, 1, 0.3f, k & 1 ? hi : lo);
                c->setParam(pMode, modeV(m));
                c->reset();
                Buf x = sine(fs, 220, 0.25, 2.0);
                for (size_t i = 0; i < 4800; ++i) x[i] *= (float)(0.5 - 0.5 * std::cos(PI * (double)i / 4800));
                runMono(c, x, L, R, {{(size_t)(1.5 * fs), pChorus, k & 1 ? lo : hi}});
                const Buf a = hpf4k(L), b = hpf4k(R);
                click = std::max(click, db(std::max(tk::peakAbs(a, (size_t)(1.5 * fs), (size_t)(1.9 * fs)), tk::peakAbs(b, (size_t)(1.5 * fs), (size_t)(1.9 * fs)))));
            }
        std::printf("19f. CHORUS on and off under a note, every MODE: %.1f dBFS above 4 kHz (<= -66)\n", click);
        TK_CHECK(click <= -66.0, "CHORUS on / off clicks at %.1f dBFS", click);
    }
    // meters: a peak between two looks of the display is not lost
    if (tk::section("meters")) {
        setup(c, 0, 0.f);
        rk->guiPeakL.exchange(0.f);
        Buf x((size_t)(0.05 * fs), 0.f);
        x[100] = 0.5f;
        runMono(c, x, L, R, {}, Host(), 64);
        const float a = rk->guiPeakL.exchange(0.f);
        x[100] = 0.f;
        runMono(c, x, L, R, {}, Host(), 64);
        const float b = rk->guiPeakL.exchange(0.f);
        std::printf("19g. output meter: %.3f after a click 37 blocks ago (peak %.3f), then %.5f\n", a, tk::peakAbs(L), b);
        TK_CHECK(a > 0.3f && b < 0.01f, "meter loses peaks (%.3f, %.3f)", a, b);
    }
    // what the display reads: input peak (also in place), plate level, audio clock, history rate, and that it shows them
    if (tk::section("display")) {
        for (double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
            c->prepare(rate, 256);
            setup(c, 0, 0.f);
            const uint32_t t0 = rk->guiClockMs.load();
            runMono(c, Buf((size_t)rate, 0.f), L, R, {}, Host(), 64);
            const int ms = (int)(rk->guiClockMs.load() - t0);
            const double hist = rk->guiHistRate.load();
            TK_CHECK(std::abs(ms - 1000) <= 1, "audio clock: %d ms after 1 s at %.0f Hz", ms, rate);
            TK_CHECK(hist > 20000 && hist < 25000, "history rate %.0f Hz at %.0f Hz", hist, rate);
        }
        c->prepare(fs, 256);
        // mean brightness of the road (canvas y 80..84, left of the beat marks) after 1 s of guitar with the editor open
        auto road = [&](float space, float bloom, float& in, float& wet) {
            setup(c, 0, 0.f);
            c->setParam(pSpace, space);
            c->setParam(pBloom, bloom);
            c->reset();
            std::unique_ptr<gui::Editor> e(c->createEditor()); // discards what the meters held
            Buf x(gtr.begin(), gtr.begin() + (size_t)fs);
            runMono(c, x, L, R);
            in = rk->guiInPeak.load() / (float)tk::peakAbs(x);
            wet = rk->guiWetPeak.load();
            const std::vector<uint32_t>& px = e->renderFrame();
            double sum = 0;
            for (int y = 160; y < 170; ++y)
                for (int x2 = 60; x2 < 250; ++x2) sum += gui::luma(px[(size_t)y * (size_t)e->width() + (size_t)x2]);
            return sum / (10 * 190);
        };
        float in = 0, dryWet = 0, wetWet = 0, bloomWet = 0;
        const double dry = road(0.f, 0.f, in, dryWet), wet = road(0.6f, 0.f, in, wetWet), blo = road(0.f, 0.8f, in, bloomWet);
        std::printf("19i. display: input peak %.3f of the real one; plate tap %.4f / %.4f / %.4f and road brightness %.1f / %.1f / %.1f (dry / SPACE / BLOOM)\n",
                    in, dryWet, wetWet, bloomWet, dry, wet, blo);
        TK_CHECK(std::fabs(in - 1.f) < 1e-4f, "input peak reads %.4f of the real one", in);
        TK_CHECK(dryWet == 0.f && wetWet > 0.01f && bloomWet > 0.01f, "plate tap: %.4f dry, %.4f, %.4f", dryWet, wetWet, bloomWet);
        TK_CHECK(wet > 1.5 * dry && blo > 1.5 * dry, "the road does not get wet: %.1f -> %.1f / %.1f", dry, wet, blo);

        // a window opened long after the last note shows nothing of it: LIMIT, GR and meter as in an instance that never played
        {
            auto part = [](const std::vector<uint32_t>& px, int w, int x0, int y0, int x1, int y1) {
                std::vector<uint32_t> v;
                for (int y = 2 * y0; y < 2 * y1; ++y) v.insert(v.end(), px.begin() + y * w + 2 * x0, px.begin() + y * w + 2 * x1);
                return v;
            };
            std::vector<uint32_t> limit[2], gr[2], meter[2];
            for (int k = 0; k < 2; ++k) {
                std::unique_ptr<PluginCore> q(createPluginCore());
                q->prepare(fs, 256);
                q->setParam(pOutput, 1.f);
                q->reset();
                if (k) runMono(q.get(), sine(fs, 200, 0.9, 0.5), L, R);
                const float held = std::max(neonRackEngine(q.get())->guiPeakL.load(), neonRackEngine(q.get())->guiGr.load());
                runMono(q.get(), Buf((size_t)(3 * fs), 0.f), L, R);
                std::unique_ptr<gui::Editor> e(q->createEditor());
                const std::vector<uint32_t>& px = e->renderFrame();
                limit[k] = part(px, e->width(), 292, 253, 336, 268);
                gr[k] = part(px, e->width(), 270, 78, 372, 88);
                meter[k] = part(px, e->width(), 327, 241, 374, 248);
                TK_CHECK(!k || held > 0.9f, "the loud part did not reach the meters (%.2f)", held);
            }
            TK_CHECK(limit[0] == limit[1], "LIMIT shows a peak from before the window was opened");
            TK_CHECK(gr[0] == gr[1], "GR shows a value from before the window was opened");
            TK_CHECK(meter[0] == meter[1], "the meter shows a peak from before the window was opened");

            // the ECHO light flashes only while an echo can be heard
            for (int k = 0; k < 3; ++k) {
                setup(c, 0, 0.f, 0.f, k == 1 ? 0.4f : 0.f, 0.5f, true);
                c->setParam(pRepeats, k == 2 ? 0.4f : 0.f);
                c->reset();
                std::unique_ptr<gui::Editor> e(c->createEditor());
                std::vector<uint32_t> first;
                bool moved = false;
                for (int f = 0; f < 20; ++f) {
                    runMono(c, Buf(1600, 0.f), L, R);
                    e->simulateTicks(1);
                    const std::vector<uint32_t> led = part(e->renderFrame(), e->width(), 252, 253, 292, 268);
                    if (f == 0) first = led;
                    else moved = moved || led != first;
                }
                TK_CHECK(moved == (k > 0), "ECHO light %s with SPACE %s, REPEATS %s", moved ? "flashes" : "is still", k == 1 ? "up" : "0", k == 2 ? "up" : "0");
            }
        }

        // a click on the skyline shows the scope, changes no parameter, and is kept when the window is opened again
        std::vector<float> before;
        for (int i = 0; i < kNP; ++i) before.push_back(c->param(i));
        std::vector<uint32_t> cityPx, scopePx, again;
        {
            std::unique_ptr<gui::Editor> e(c->createEditor());
            cityPx = e->renderFrame();
            TK_CHECK(cityPx == e->renderFrame(), "two pictures of the same frame differ");
            e->simulatePress(60, 70);
            e->simulateRelease();
            e->simulateMove(395, 100);
            e->simulateTicks(1);
            scopePx = e->renderFrame();
        }
        TK_CHECK(rk->guiCity.load() == 0 && cityPx != scopePx, "the click did not bring the scope");
        {
            std::unique_ptr<gui::Editor> e(c->createEditor());
            e->renderFrame();
            TK_CHECK(rk->guiCity.load() == 0, "the scope was forgotten");
            e->simulatePress(60, 70);
            e->simulateRelease();
        }
        TK_CHECK(rk->guiCity.load() == 1, "the second click did not bring the city back");
        for (int i = 0; i < kNP; ++i) TK_CHECK(c->param(i) == before[(size_t)i], "the click moved parameter %d", i);

        // every style, mode and echo time with playing and stopped host: draws, and stays inside its own frame
        std::unique_ptr<gui::Editor> e(c->createEditor());
        c->setParam(pEcho, 1.f);
        c->setParam(pRepeats, 1.f);
        c->setParam(pChorus, 1.f);
        int bad = 0;
        for (int k = 0; k < 32; ++k) {
            c->setParam(pStyle, (float)(k % 8) / 7.f);
            c->setParam(pTime, (float)((k * 3) % 8) / 7.f);
            c->setParam(pMode, (float)(k % 4) / 3.f);
            Buf x(gtr.begin(), gtr.begin() + 4800);
            runMono(c, x, L, R, {}, Host{true, k % 3 ? 60.0 + 9 * k : 30.0, (k & 1) != 0});
            e->simulateTicks(3);
            const std::vector<uint32_t>& px = e->renderFrame();
            const size_t w = (size_t)e->width();
            const uint32_t edge = px[(size_t)(2 * 60) * w + 2 * 268]; // between the picture and the readout: always screen
            for (int y = 2 * 50; y < 2 * 87; ++y) bad += gui::luma(px[(size_t)y * w + 2 * 268]) > gui::luma(edge) + 60;
        }
        TK_CHECK(bad == 0, "%d pixels outside the picture", bad);
    }
    // LINE saturates softly (it ran into a hard clip at 0 dBFS)
    if (tk::section("line.knee")) {
        double prevStep = 0, y1 = 0;
        double al = -300;
        for (double lv : {-20.0, -6.0, 0.0, 3.5, 6.0}) { // aliases of a 4750 Hz tone: 5th harmonic and up folds down
            setup(c, 0, 0.f, 0.f, 0.f, 0.5f, false, true);
            runMono(c, sine(fs, 4750, std::pow(10.0, lv / 20), 0.6), L, R);
            const double a = tk::toneDb(L, (size_t)(0.2 * fs), 4750, fs);
            double w = -300;
            for (int k = 6; k < 16; ++k) {
                double q = std::fmod(k * 4750.0, fs);
                if (q > fs / 2) q = fs - q;
                w = std::max(w, tk::toneDb(L, (size_t)(0.2 * fs), q, fs) - a);
            }
            if (lv <= 0.0) al = std::max(al, w);
            std::printf("%s %+.1f dBFS: %.0f dBc", lv < -19 ? "19h. LINE alias of 4750 Hz at" : ",", lv, w);
        }
        std::printf("\n");
        TK_CHECK(al <= -60.0, "LINE aliases at %.1f dBc below 0 dBFS", al);
        // level in / level out keeps rising without a corner up to +9 dBFS
        for (int k = 0; k <= 10; ++k) {
            setup(c, 0, 0.f, 0.f, 0.f, 0.5f, false, true);
            runMono(c, sine(fs, 300, std::pow(10.0, (-6.0 + 1.5 * k) / 20), 0.3), L, R);
            const double y = db(rms(L, (size_t)(0.1 * fs)));
            if (k >= 1) {
                const double step = y - y1;
                TK_CHECK(step > 0.0 && (k < 2 || std::fabs(step - prevStep) < 0.5), "LINE has a corner at %+.1f dBFS (%.2f / %.2f dB)", -6.0 + 1.5 * k, prevStep, step);
                prevStep = step;
            }
            y1 = y;
        }
    }
    // TIME longer than 1.5 s is halved, and the display is told
    if (tk::section("echo.halving")) {
        std::printf("19i. echo time (ms) / times halved:");
        for (auto q : {std::pair<double, int>{100, 0}, {81, 0}, {79, 1}, {60, 1}, {39, 2}}) {
            setup(c, 0, 0.f, 0.f, 1.f, 0.5f, true);
            c->setParam(pTime, timeV(7));
            c->reset();
            runMono(c, Buf(4096, 0.f), L, R, {}, Host{true, q.first, true});
            const double want = 120000.0 / q.first / (1 << q.second);
            std::printf(" %.0f BPM %.0f / %d", q.first, rk->guiEchoMs.load(), rk->guiEchoHalved.load());
            TK_CHECK(std::fabs(rk->guiEchoMs.load() - want) < 1.0 && rk->guiEchoHalved.load() == q.second, "1/2 at %.0f BPM", q.first);
        }
        std::printf("\n");
    }

    // ================================================================ 20. MODE, BLOOM, REPEATS
    if (tk::section("modes", neon::kNumModes)) {
        std::printf("20a. MODE: loudness re CHORUS 0 (stereo power) / mono sum / side re mid, at CHORUS 10 25 50 75 100 %%:\n");
        const Buf fT = fixStrums(fs, 6.0);
        for (int m = 0; m < neon::kNumModes; ++m) {
            if (!tk::mine(m)) continue;
            std::printf("   %-6s", neon::kModeNames[m]);
            double ref = 0, side100 = 0;
            for (float ch : {0.f, 0.1f, 0.25f, 0.5f, 0.75f, 1.f}) {
                setup(c, 2, 0.f, ch);
                c->setParam(pMode, modeV(m));
                c->reset();
                runMono(c, fT, L, R);
                const Buf mid = scaled(add(L, R), 0.5), side = scaled(add(L, R, -1.0), 0.5);
                const double st = stereoDb(L, R, 0, 6), mo = db(rms(mid)), sd = db(rms(side)) - mo;
                if (ch == 0.f) { ref = st; continue; }
                std::printf("  %+.1f/%+.1f/%.1f", st - ref, mo - ref, sd);
                TK_CHECK(std::fabs(st - ref) <= 2.0, "MODE %s at CHORUS %.2f: loudness %+.2f dB", neon::kModeNames[m], ch, st - ref);
                TK_CHECK(mo - ref >= -4.0 && mo - ref <= 1.5, "MODE %s at CHORUS %.2f: mono sum %+.2f dB", neon::kModeNames[m], ch, mo - ref);
                side100 = sd;
            }
            TK_CHECK(side100 >= -18.0, "MODE %s is not stereo (%.1f dB)", neon::kModeNames[m], side100);
            // no hole in the mids at a low CHORUS (ROTOR had -10 dB around 600 Hz): third octaves of noise re CHORUS 0
            {
                const Buf nz = pink(fs, 6.0, 0.25, 9);
                std::vector<double> ref3[3];
                double worst = 99, at = 0, wc = 0;
                for (float ch : {0.f, 0.02f, 0.05f, 0.1f, 0.2f}) {
                    setup(c, 2, 0.f, ch);
                    c->setParam(pMode, modeV(m));
                    c->reset();
                    runMono(c, nz, L, R);
                    const Buf mono = scaled(add(L, R), 0.5);
                    const Buf* sig[3] = {&L, &R, &mono};
                    for (int k = 0; k < 3; ++k) {
                        std::vector<double> fc;
                        const std::vector<double> v = thirdOct(powerSpec(*sig[k], (size_t)fs, nz.size()), fs, 195, 1300, &fc); // above that the rotor has its usual shape at any CHORUS
                        if (ch == 0.f) { ref3[k] = v; continue; }
                        for (size_t b = 0; b < v.size(); ++b)
                            if (v[b] - ref3[k][b] < worst) { worst = v[b] - ref3[k][b]; at = fc[b]; wc = ch; }
                    }
                }
                std::printf("   low CHORUS, 200-1300 Hz: deepest %.1f dB (%.0f Hz, CHORUS %.0f %%);", worst, at, wc * 100);
                TK_CHECK(worst >= -3.0, "MODE %s: %.1f dB at %.0f Hz with CHORUS %.2f", neon::kModeNames[m], worst, at, wc);
            }
            // the lows stay centred and steady: 50 Hz, L against R and over time
            setup(c, 2, 0.f, 1.f);
            c->setParam(pMode, modeV(m));
            c->reset();
            runMono(c, sine(fs, 50, 0.3, 3.0), L, R);
            double lo = 99, hi = -99;
            for (double t = 0.5; t < 2.9; t += 0.1)
                for (const Buf* b : {&L, &R}) {
                    const double v = db(rms(*b, (size_t)(t * fs), (size_t)((t + 0.1) * fs)));
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
            std::printf("   50 Hz moves %.2f dB\n", hi - lo);
            TK_CHECK(hi - lo <= 1.0, "MODE %s: 50 Hz moves %.2f dB", neon::kModeNames[m], hi - lo);
        }
    }
    if (tk::section("bloom")) {
        Buf imp((size_t)(8 * fs), 0.f);
        for (size_t i = 0; i < 480; ++i) imp[i] = (float)(0.5 * std::sin(i * 0.09) * std::sin(PI * (double)i / 480));
        std::printf("20b. BLOOM at SPACE 0 (BALLAD), tail 0.05-3 s re the hit:");
        double prev = -300;
        for (float b : {0.f, 0.1f, 0.2f, 0.35f, 0.5f, 0.75f, 1.f}) {
            setup(c, 2);
            c->setParam(pBloom, b);
            c->reset();
            runMono(c, imp, L, R);
            const double t = stereoDb(L, R, 0.05, 3.0) - stereoDb(imp, imp, 0, 3.0);
            std::printf(" %.0f %% %.1f", b * 100, t);
            if (b == 0.f) TK_CHECK(t < -100, "BLOOM 0 leaves a tail (%.1f dB)", t);
            else TK_CHECK(t > prev + 2.0 && t > -32.0 && t < 6.0, "BLOOM %.0f %%: tail %.1f dB after %.1f", b * 100, t, prev);
            prev = t;
        }
        // an octave above the note grows out of the tail
        double oct[2];
        for (int k = 0; k < 2; ++k) {
            setup(c, 2, 0.f, 0.f, k ? 0.f : 1.f);
            c->setParam(pBloom, k ? 0.5f : 0.f);
            c->reset();
            Buf x = sine(fs, 440, 0.3, 4.0);
            for (size_t i = (size_t)(3 * fs); i < x.size(); ++i) x[i] = 0.f;
            runMono(c, x, L, R);
            const auto P = powerSpec(L, (size_t)(3.1 * fs), (size_t)(3.7 * fs));
            oct[k] = 10 * std::log10(bandPow(P, fs, 820, 940) / bandPow(P, fs, 400, 480));
        }
        std::printf("\n    880 re 440 Hz in the tail: plate only %.1f dB, BLOOM 50 %% %.1f dB (-25..-6)\n", oct[0], oct[1]);
        TK_CHECK(oct[1] > oct[0] + 15 && oct[1] > -25 && oct[1] < -6, "BLOOM octave %.1f dB", oct[1]);
        // everything at 100 %, loud noise for 10 s, then it has to die away
        setup(c, 5, 1.f, 1.f, 1.f, 1.f, true);
        for (int p : {pMode, pBloom, pRepeats}) c->setParam(p, 1.f);
        c->setParam(pTime, timeV(7));
        c->reset();
        Buf n = pink(fs, 10.0, 1.5, 3);
        n.resize((size_t)(28 * fs), 0.f);
        runMono(c, n, L, R, {}, Host{true, 120, true});
        const double a = stereoDb(L, R, 5, 10), b = stereoDb(L, R, 15, 16), e = stereoDb(L, R, 27, 28);
        std::printf("    all at 100 %% after 10 s of loud noise: %.1f dBFS, 5 s later %.1f, 17 s later %.1f; peak %.3f\n", a, b, e, std::max(tk::peakAbs(L), tk::peakAbs(R)));
        TK_CHECK(b < a - 10 && e < a - 45 && tk::allFinite(L) && tk::peakAbs(L) <= 0.98, "BLOOM + REPEATS do not die away (%.1f %.1f %.1f)", a, b, e);
    }
    // the tail the host is told covers what really rings: until the output stays 60 dB below its peak
    if (tk::section("tail", 5)) {
        struct { int style, time; float space, bloom, repeats; double bpm; const char* what; } const T[5] = {
            {0, 7, 0.2f, 0.f, 1.f, 81, "Cutting, REPEATS 100 %, 1/2"},  {5, 7, 0.2f, 0.f, 1.f, 81, "Anime, REPEATS 100 %, 1/2"},
            {5, 4, 0.2f, 1.f, 0.f, 120, "Anime, BLOOM 100 %"},          {5, 5, 1.f, 0.5f, 0.5f, 90, "Anime, SPACE 100 %, both 50 %"},
            {2, 7, 0.5f, 1.f, 1.f, 81, "Ballad, both 100 %, 1/2"}};
        for (int k = 0; k < 5; ++k) {
            if (!tk::mine(k)) continue;
            setup(c, T[k].style, 0.f, 0.3f, T[k].space, 0.5f, true);
            c->setParam(pTime, timeV(T[k].time));
            c->setParam(pBloom, T[k].bloom);
            c->setParam(pRepeats, T[k].repeats);
            c->reset();
            Buf x(gtr.begin(), gtr.begin() + (size_t)fs);
            x.resize((size_t)(34 * fs), 0.f);
            runMono(c, x, L, R, {}, Host{true, T[k].bpm, true});
            const double lim = 1e-3 * std::max(tk::peakAbs(L), tk::peakAbs(R));
            size_t last = 0;
            for (size_t i = 0; i < L.size(); ++i) if (std::fabs(L[i]) > lim || std::fabs(R[i]) > lim) last = i;
            const double real = (double)last / fs - 1.0, told = c->tailSamples() / fs;
            std::printf("20d. tail, %s: told %.1f s, -60 dB after %.1f s\n", T[k].what, told, real);
            TK_CHECK(told >= real && told <= 30.01, "%s: the host is told %.1f s, it rings %.1f s", T[k].what, told, real);
        }
    }
    if (tk::section("repeats", 3)) {
        Buf imp((size_t)(8 * fs), 0.f);
        for (size_t i = 0; i < 2400; ++i) imp[i] = (float)(0.5 * std::sin(i * 0.06) * std::sin(PI * (double)i / 2400));
        const double T = 0.375;
        int item = 0;
        for (int st : {0, 1, 6}) {
            if (!tk::mine(item++)) continue;
            std::printf("20c. REPEATS (%s, SPACE 0): 1st / 2nd / 4th repeat re the hit:", neon::kStyles[st].name);
            double prev = -300;
            for (float v : {0.f, 0.1f, 0.25f, 0.5f, 0.75f, 1.f}) {
                setup(c, st, 0.f, 0.f, 0.f, 0.5f, true);
                c->setParam(pRepeats, v);
                c->reset();
                runMono(c, imp, L, R, {}, Host{true, 120, true});
                double e[5];
                for (int k = 0; k < 5; ++k) e[k] = stereoDb(L, R, k * T, k * T + 0.12);
                std::printf("  %.0f %% %.1f/%.1f/%.1f", v * 100, e[1] - e[0], e[2] - e[0], e[4] - e[0]);
                if (v == 0.f) TK_CHECK(e[1] - e[0] < -100, "REPEATS 0 leaves an echo");
                else TK_CHECK(e[1] - e[0] > prev + 1.7 && e[1] - e[0] > -34.0 && e[1] - e[0] < -2.0 && e[2] < e[1] - 1.0 && e[4] < e[2] - 5.0, "REPEATS %.0f %%", v * 100);
                prev = e[1] - e[0];
            }
            std::printf("\n");
        }
        if (tk::once()) { // needs ECHO on
            Buf l0, r0;
            setup(c, 1, 0.f, 0.f, 0.f, 0.5f, false);
            runMono(c, imp, l0, r0);
            c->setParam(pRepeats, 1.f);
            c->reset();
            runMono(c, imp, L, R);
            TK_CHECK(db(rms(add(L, l0, -1.0))) < -120, "REPEATS sounds with ECHO off");
        }
    }

    // ---- 21. sessions saved by 1.0 (9 parameters): the 12 presets and one edited one, bytes written by that version
    if (tk::section("old.sessions")) {
        static const char* const kOld[13] = {
            "5453564c0100000009000000000000006666263f3333b33ecdcc4c3ecdcc2c3f00000000000000000000003f000000002549123f",
            "5453564c010000000900000001000000cdcccc3e9a99193f6666e63e3333133f0000803f000000000000003f2549123e2549123f",
            "5453564c0100000009000000020000009a99993e0000003f0000003f0000003f0000803f000000000000003f2549923e6edb363f",
            "5453564c010000000900000003000000cdcc4c3e9a99593f9a99193ecdcc0c3f00000000000000000000003fb76ddb3e6edb363f",
            "5453564c0100000009000000040000003333333f9a99993e9a99193e9a99193f000000000000803f0000003f000000002549123f",
            "5453564c0100000009000000050000009a99193f3333b33ecdcccc3e6666e63e0000803f000000000000003f2549123f6edb363f",
            "5453564c010000000900000006000000cdcc0c3f6666e63e0000803e0000203f0000803f000000000000003f2549123f2549923e",
            "5453564c0100000009000000070000003333b33e3333333fcdcc0c3fcdcc0c3f0000803f000000000000003f6edb363fb76d5b3f",
            "5453564c0100000009000000080000000000803ecdcc4c3e9a99993e6666263f0000803f000000000000003fb76d5b3f2549923e",
            "5453564c0100000009000000090000009a99993e3333b33e6666e63e9a99193f0000803f000000000000003fb76d5b3f2549123f",
            "5453564c01000000090000000a0000006666e63e9a99193ecdcccc3d3333333f00000000000000000000003f0000803f2549923e",
            "5453564c01000000090000000b0000006666e63ecdcc0c3f0000803ecdcccc3e00000000000000000000003f0000803f6edb363f",
            "5453564c0100000009000000070000006de7fb3d3333333fcdcc0c3f9a99993e00000000000000000000203f2549923e0000803f",
        };
        // parameter values as 1.0 had them (Squash Chorus Space Glass Echo Line Output Style Time)
        const float S = 1.f / 7.f;
        const float old[13][9] = {
            {0.65f, 0.35f, 0.20f, 0.675f, 0, 0, 0.5f, 0 * S, 4 * S}, {0.40f, 0.60f, 0.45f, 0.575f, 1, 0, 0.5f, 1 * S, 4 * S},
            {0.30f, 0.50f, 0.50f, 0.500f, 1, 0, 0.5f, 2 * S, 5 * S}, {0.20f, 0.85f, 0.15f, 0.550f, 0, 0, 0.5f, 3 * S, 5 * S},
            {0.70f, 0.30f, 0.15f, 0.600f, 0, 1, 0.5f, 0 * S, 4 * S}, {0.60f, 0.35f, 0.40f, 0.450f, 1, 0, 0.5f, 4 * S, 5 * S},
            {0.55f, 0.45f, 0.25f, 0.625f, 1, 0, 0.5f, 4 * S, 2 * S}, {0.35f, 0.70f, 0.55f, 0.550f, 1, 0, 0.5f, 5 * S, 6 * S},
            {0.25f, 0.20f, 0.30f, 0.650f, 1, 0, 0.5f, 6 * S, 2 * S}, {0.30f, 0.35f, 0.45f, 0.600f, 1, 0, 0.5f, 6 * S, 4 * S},
            {0.45f, 0.15f, 0.10f, 0.700f, 0, 0, 0.5f, 7 * S, 2 * S}, {0.45f, 0.55f, 0.25f, 0.400f, 0, 0, 0.5f, 7 * S, 5 * S},
            {0.123f, 0.70f, 0.55f, 0.30f, 0, 0, 0.625f, 2 * S, 1}};
        int bad = 0;
        for (int k = 0; k < 13; ++k) {
            std::vector<uint8_t> st;
            for (const char* p = kOld[k]; *p; p += 2) {
                auto nib = [](char ch) { return ch <= '9' ? ch - '0' : ch - 'a' + 10; };
                st.push_back((uint8_t)(nib(p[0]) * 16 + nib(p[1])));
            }
            for (int dirty = 0; dirty < 2; ++dirty) { // into a fresh instance, and over a preset that uses the new knobs
                std::unique_ptr<PluginCore> o(createPluginCore());
                if (dirty) o->loadProgram(14);
                bool ok = o->loadState(st.data(), st.size()) && o->currentProgram() == (k < 12 ? k : 7);
                for (int i = 0; i < 9; ++i) ok = ok && std::fabs(o->param(i) - old[k][i]) < 1e-6f;
                for (int i = 9; i < kNP; ++i) ok = ok && o->param(i) == 0.f;
                bad += !ok;
                TK_CHECK(ok, "1.0 session %d loads wrong values", k);
            }
        }
        for (int p = 0; p < 12; ++p)
        {
            for (int i = 0; i < 9; ++i) TK_CHECK(std::fabs(c->programValue(p, i) - old[p][i]) < 1e-6f, "preset %d differs from 1.0 in parameter %d", p, i);
            for (int i = 9; i < kNP; ++i) TK_CHECK(c->programValue(p, i) == 0.f, "preset %d must leave the new knobs at 0", p);
        }
        static const char* const kNames[12] = {"Cutting", "Night Drive", "Ballad Clean", "Split Chorus", "Line Cutting", "Fusion Lead",
                                               "Fusion Chords", "Anime Bridge", "Math Clean", "Sparkle Arps", "Bass Sheen", "Fretless Chorus"};
        for (int p = 0; p < 12; ++p) TK_CHECK(!std::strcmp(c->programName(p), kNames[p]), "preset %d moved", p);
        std::printf("21. sessions of 1.0: %d of 26 wrong\n", bad);
    }

    // ---- 9. presets: level, peak, objective targets, demo renders
    if (tk::section("presets", kNumPresets)) {
        std::string defDir = "demos";
        {
            const std::string exe = argv[0];
            const size_t sl = exe.find_last_of("/\\");
            if (sl != std::string::npos) defDir = exe.substr(0, sl) + "/../demos";
        }
        const char* dir = pos[1] ? pos[1] : defDir.c_str();
        std::printf("9. presets (8 s + 3 s tail at 110 BPM, demos in %s)\n", dir);
        std::printf("   #  name              level dB  peak dBFS   GR dB  width dB  tail dB   targets\n");
        int misses = 0;
        if (tk::once()) {
            Buf dg(gtr), db2(bass);
            dg.resize(gtr.size() + (size_t)(3 * fs), 0.f);
            db2.resize(bass.size() + (size_t)(3 * fs), 0.f);
            char path[512];
            std::snprintf(path, sizeof path, "%s/00_dry.wav", dir);
            TK_CHECK(tk::writeWav(path, dg, dg, fs), "demo %s", path);
            std::snprintf(path, sizeof path, "%s/00_dry_bass.wav", dir);
            TK_CHECK(tk::writeWav(path, db2, db2, fs), "demo %s", path);
        }
        for (int p = 0; p < c->numPrograms(); ++p) {
            if (!tk::mine(p)) continue;
            const PresetRender r = renderPreset(c, p, fs, gtr, bass);
            const PresetNumbers m = measurePreset(r, fs);
            const double lvl = m.level, pk = m.peak, width = m.width, tail = m.tail;
            const Target& t = kTargets[p];
            std::string bad;
            if (r.grAvg < t.grMin || r.grAvg > t.grMax) bad += " GR";
            if (width < t.widthMin || width > t.widthMax) bad += " width";
            if (tail < t.tailMin || tail > t.tailMax) bad += " tail";
            std::printf("   %2d %-16s  %+6.2f   %7.1f   %6.1f  %7.1f  %7.1f   %s%s\n", p, c->programName(p), lvl, pk, r.grAvg, width, tail,
                        bad.empty() ? "ok" : "MISS:", bad.c_str());
            misses += !bad.empty();
            TK_CHECK(tk::allFinite(r.L) && tk::allFinite(r.R), "preset %d not finite", p);
            TK_CHECK(pk >= -18.0 && pk <= -1.0, "preset %s peak %.1f dBFS", c->programName(p), pk);
            TK_CHECK(std::fabs(lvl) <= 1.5, "preset %s level %+.2f dB re dry", c->programName(p), lvl);
            char path[512];
            std::snprintf(path, sizeof path, "%s/%02d_%s.wav", dir, p + 1, c->programName(p));
            for (char* q = path + std::strlen(dir) + 1; *q; ++q) if (*q == ' ') *q = '_';
            TK_CHECK(tk::writeWav(path, r.L, r.R, fs), "demo %s not written", path);
            if (p == 1) { // 13: Night Drive summed to mono
                std::snprintf(path, sizeof path, "%s/13_mono_check_night_drive.wav", dir);
                TK_CHECK(tk::writeWav(path, scaled(add(r.L, r.R), 0.5), scaled(add(r.L, r.R), 0.5), fs), "demo %s", path);
            }
        }
        tk::tallySum("presets that miss their objective targets", misses, 0);
        // 14: DI fixture, Cutting with LINE off then on (4 s each)
        if (tk::once()) {
            Buf part(di.begin(), di.begin() + (size_t)(4 * fs));
            Buf a1, b1, a2, b2;
            c->loadProgram(0);
            c->reset();
            runMono(c, part, a1, b1, {}, Host{true, 110, true});
            c->loadProgram(4);
            c->reset();
            runMono(c, part, a2, b2, {}, Host{true, 110, true});
            a1.insert(a1.end(), a2.begin(), a2.end());
            b1.insert(b1.end(), b2.begin(), b2.end());
            char path[512];
            std::snprintf(path, sizeof path, "%s/14_line_vs_amp.wav", dir);
            TK_CHECK(tk::writeWav(path, a1, b1, fs), "demo %s", path);
        }
        for (int p = 0; p < c->numPrograms(); ++p) TK_CHECK(c->programCategory(p) && c->programCategory(p)[0], "category %d", p);
        c->loadProgram(0);
    }
    // ---- 9c. the echo of the presets that are named for it: loudest repeat after staccato chords, alone, re the last hit
    if (tk::section("presets.echo", 6)) {
        struct { int p; double lo, hi; } const E[6] = {{12, -18, -14}, {15, -18, -14}, {16, -18, -14}, {20, -18, -14}, {13, -14, -8}, {9, -30, -18}};
        for (int k = 0; k < 6; ++k) {
            if (!tk::mine(k)) continue;
            // a short E minor chord every half second for 4.5 s, then silence (bright picked strings, 160 ms)
            Buf x((size_t)(8 * fs), 0.f);
            for (int hit = 0; hit < 9; ++hit)
                for (size_t i = 0; i < (size_t)(0.16 * fs); ++i) {
                    const double t = i / fs;
                    double v = 0;
                    for (double f : {164.8, 246.9, 329.6, 392.0, 493.9})
                        for (int h = 1; h < 10; ++h) v += std::sin(2 * PI * f * h * t + h) / h * std::exp(-t * (3 + h));
                    x[(size_t)(hit * 0.5 * fs) + i] = (float)(0.07 * v * std::min(1.0, (0.16 - t) / 0.012));
                }
            Buf l0, r0;
            c->loadProgram(E[k].p);
            rk->testMutePlate = rk->testWetOnly = false;
            rk->testMuteEcho = true;
            c->reset();
            runMono(c, x, l0, r0, {}, Host{true, 110, true});
            rk->testMuteEcho = false;
            c->loadProgram(E[k].p);
            c->reset();
            runMono(c, x, L, R, {}, Host{true, 110, true});
            const size_t w = (size_t)(0.1 * fs), step = (size_t)(0.01 * fs);
            auto loudest = [&](const Buf& a, const Buf& b, double from, double to) {
                double m = 0;
                for (size_t s = (size_t)(from * fs); s + w <= std::min(a.size(), (size_t)(to * fs)); s += step) {
                    const double p = rms(a, s, s + w), q = rms(b, s, s + w);
                    m = std::max(m, p * p + q * q);
                }
                return 10 * std::log10(m + 1e-30);
            };
            const double rep = loudest(add(L, l0, -1.0), add(R, r0, -1.0), 4.16, 8.0) - loudest(L, R, 4.0, 4.2);
            std::printf("9c. %-14s loudest repeat %.1f dB re the hit (%.0f..%.0f)\n", c->programName(E[k].p), rep, E[k].lo, E[k].hi);
            TK_CHECK(rep >= E[k].lo && rep <= E[k].hi, "%s: loudest repeat %.1f dB", c->programName(E[k].p), rep);
        }
    }
    if (tk::section("presets.relations")) { // presets 0-9 on the guitar phrase
        double gWidth[10] = {}, gTail[10] = {};
        for (int p = 0; p < 10; ++p) {
            const PresetNumbers m = measurePreset(renderPreset(c, p, fs, gtr, bass), fs);
            gWidth[p] = m.width;
            gTail[p] = m.tail;
        }
        int widest = 0, biggest = 0;
        for (int p = 1; p < 10; ++p) {
            if (gWidth[p] > gWidth[widest]) widest = p;
            if (gTail[p] > gTail[biggest]) biggest = p;
        }
        std::printf("9b. widest guitar preset: %s, biggest space: %s; Sparkle Arps vs Math Clean tail %+.1f dB, Ballad vs Cutting %+.1f dB\n",
                    c->programName(widest), c->programName(biggest), gTail[9] - gTail[8], gTail[2] - gTail[0]);
        TK_CHECK(widest == 3, "Split Chorus should be the widest of the first ten presets");
        TK_CHECK(biggest == 7, "Anime Bridge should have the biggest space of the first ten presets");
        TK_CHECK(gTail[9] > gTail[8] + 3 && gTail[2] > gTail[0] + 3 && gTail[1] > gTail[0] + 3, "space ordering");
    }

    // ---- 17. GUI
    if (tk::section("gui")) {
        c->loadProgram(1); // Night Drive with a processed second of audio so the scope and echo bars show
        c->prepare(fs, 256);
        c->reset();
        Buf x(gtr.begin(), gtr.begin() + (size_t)(1.2 * fs));
        runMono(c, x, L, R, {}, Host{true, 110, true});
        TK_CHECK(tk::screenshot(c, shot), "screenshot failed");
        auto variant = [&](const char* suffix) { std::string s(shot); s.replace(s.size() - 4, 4, suffix); return s; };
        TK_CHECK(tk::screenshot(c, variant("_tooltip.bmp").c_str(), 50, 148), "tooltip screenshot failed");      // CHORUS
        TK_CHECK(tk::screenshot(c, variant("_style.bmp").c_str(), 170, 148, false), "style screenshot failed");   // STYLE active
        TK_CHECK(tk::screenshot(c, variant("_display_tooltip.bmp").c_str(), 200, 70), "display tooltip failed");
        TK_CHECK(tk::screenshot(c, variant("_preset_tooltip.bmp").c_str(), 270, 30), "preset tooltip failed");
        TK_CHECK(tk::knobsWithoutHelp(c) == 0, "%d params without help text", tk::knobsWithoutHelp(c));
        TK_CHECK(tk::checkKnobLayout(c) == 0, "knob layout problems (see above)");
        std::printf("17. GUI: layout problems %d, knobs without help %d, screenshots written\n", tk::checkKnobLayout(c), tk::knobsWithoutHelp(c));
        c->loadProgram(0);
    }
    return tk::finish("NeonRack");
}
