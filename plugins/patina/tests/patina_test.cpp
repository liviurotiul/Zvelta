// Patina DSP + GUI tests (links the core directly). The tests
// without a number were added with v1.1 (section 13). Sections: Patina_test --list
// usage: Patina_test [screenshot.bmp] [demoDir] [--only a,b] [--shard i/n]
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include "checks.h"
#include "testkit.h"
#include "patina_dsp.h"
#include "gui/pixel_gui.h"
#include "dsp/fft.h"
#include "synth/saturation.h"

pat::Chain* patinaEngine(PluginCore* c);

namespace {
enum { pMix, pDevice, pVoicing };
const double PI = 3.14159265358979;
const int kN = pat::kNumDevices;
typedef std::vector<float> Buf;

double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }
float devV(int d) { return pat::deviceValue(d); }

// Test rows: every device row that is a sound of its own: the 16 devices of v1.0, then the 18 of v1.1
const int kRows = pat::kNumV10Devices + kN;
int rowV(int k) { return k < pat::kNumV10Devices ? 0 : 1; }
int rowD(int k) { return k < pat::kNumV10Devices ? k : k - pat::kNumV10Devices; }
const pat::Device& rowDev(int k) { return pat::device(rowD(k), rowV(k)); }
std::string rowName(int k) { return std::string(rowDev(k).name) + (rowV(k) ? "" : " (V1.0)"); }

// ------------------------------------------------------------------ host simulation
struct Host {
    PluginCore* c;
    double fs = 48000.0;
    int block = 256;
    bool valid = true, playing = false;
    double bpm = 120.0, ppq = 0.0;
    std::function<void(size_t)> onBlock; // called before each block with the sample position
    void prepare() { c->prepare(fs, block); c->reset(); }
    void run(const Buf& inL, const Buf& inR, Buf& outL, Buf& outR, bool inPlace = true) {
        const size_t n = inL.size();
        outL.assign(n, 0.f);
        outR.assign(n, 0.f);
        Buf l(block), r(block), ol(block), or_(block);
        for (size_t p = 0; p < n; p += block) {
            const int m = (int)std::min<size_t>(block, n - p);
            if (onBlock) onBlock(p);
            Transport t;
            t.bpm = bpm; t.ppq = ppq; t.playing = playing; t.valid = valid;
            c->setTransport(t);
            std::memcpy(l.data(), inL.data() + p, m * sizeof(float));
            std::memcpy(r.data(), inR.data() + p, m * sizeof(float));
            const float* ins[2] = {l.data(), r.data()};
            if (inPlace) {
                float* outs[2] = {l.data(), r.data()};
                c->process(ins, outs, m);
                std::memcpy(outL.data() + p, l.data(), m * sizeof(float));
                std::memcpy(outR.data() + p, r.data(), m * sizeof(float));
            } else {
                float* outs[2] = {ol.data(), or_.data()};
                c->process(ins, outs, m);
                std::memcpy(outL.data() + p, ol.data(), m * sizeof(float));
                std::memcpy(outR.data() + p, or_.data(), m * sizeof(float));
            }
            if (playing && valid) ppq += m * bpm / (60.0 * fs);
        }
    }
};

// ------------------------------------------------------------------ signals
Buf sine(double fs, double f, double amp, double sec, double ph0 = 0.0) {
    Buf x((size_t)(fs * sec));
    for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(amp * std::sin(2 * PI * f * i / fs + ph0));
    return x;
}
Buf pink(double fs, double sec, double rmsDb, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(-1, 1);
    Buf x((size_t)(fs * sec));
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& v : x) {
        const double w = u(rng);
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        v = (float)(b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362);
        b6 = w * 0.115926;
    }
    double s = 0;
    for (float v : x) s += (double)v * v;
    const double g = std::pow(10.0, rmsDb / 20.0) / std::sqrt(s / x.size());
    for (auto& v : x) v = (float)(v * g);
    return x;
}

// polyBLEP saw
struct Saw {
    double ph = 0;
    double next(double dt) {
        ph += dt;
        if (ph >= 1) ph -= 1;
        double v = 2 * ph - 1;
        auto blep = [](double t, double d) {
            if (t < d) { t /= d; return t + t - t * t - 1; }
            if (t > 1 - d) { t = (t - 1) / d; return t * t + t + t + 1; }
            return 0.0;
        };
        return v - blep(ph, dt);
    }
};

// guitar-ish plucked note: harmonics 1/n with a pluck decay
void addPluck(Buf& x, double fs, double f0, size_t start, double len, double amp) {
    const size_t n = (size_t)(len * fs);
    double ph = 0;
    for (size_t i = 0; i < n && start + i < x.size(); ++i) {
        const double t = i / fs;
        ph += 2 * PI * f0 / fs;
        double v = 0;
        for (int h = 1; h <= 10; ++h) v += std::sin(h * ph + 0.4 * h) / h * std::exp(-t * h * 0.6);
        const double atk = std::min(1.0, t / 0.003), rem = (double)(n - i) / fs, rel = rem < 0.02 ? rem / 0.02 : 1.0;
        x[start + i] += (float)(amp * v * atk * rel * std::exp(-1.5 * t));
    }
}

// synthetic metal mix: drop-D power chords (two guitars L/R), kick, snare at 120 BPM; about -10 LUFS
struct Stereo { Buf L, R; };
double lufs(const Buf& L, const Buf& R, double fs);
Stereo metalMix(double fs, double sec, unsigned seed = 7) {
    const size_t n = (size_t)(fs * sec);
    Stereo m{Buf(n, 0.f), Buf(n, 0.f)};
    const double beat = 0.5; // 120 BPM
    const double roots[] = {73.42, 73.42, 87.31, 98.0, 73.42, 73.42, 116.54, 110.0};
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(-1, 1);
    for (int g = 0; g < 2; ++g) {
        Buf gtr(n, 0.f);
        Saw s[6];
        const double det[6] = {1.0, 1.0035, 0.9968, 1.4983, 1.4983 * 1.003, 2.0};
        synth::CabinetEq cab;
        cab.setSampleRate((float)fs);
        double lp = 0;
        for (size_t i = 0; i < n; ++i) {
            const double t = i / fs;
            const int step = (int)(t / (beat / 2)); // 8th notes
            const double root = roots[(step / 8) % 8] * (g ? 1.0015 : 1.0);
            const double tin = t - step * (beat / 2);
            const bool mute = (step % 4) != 0;
            const double env = mute ? std::exp(-tin * 18.0) : std::exp(-tin * 1.5);
            double v = 0;
            for (int k = 0; k < 6; ++k) v += s[k].next(root * det[k] / fs) * (k < 3 ? 0.4 : 0.25);
            v *= env;
            v = std::tanh(v * 12.0 + 0.1 * u(rng) * env);
            lp += (v - lp) * 0.5;
            gtr[i] = cab.process((float)lp) * 0.35f;
        }
        for (size_t i = 0; i < n; ++i) (g ? m.R : m.L)[i] += gtr[i] + 0.25f * (g ? m.L : m.R)[i] * 0.0f;
        // a little bleed so the guitars are partly correlated (like a real double-tracked mix)
    }
    for (size_t i = 0; i < n; ++i) { const float a = m.L[i], b = m.R[i]; m.L[i] = a + 0.3f * b; m.R[i] = b + 0.3f * a; }
    // kick on every beat, snare on 2 and 4
    for (double t = 0; t < sec; t += beat) {
        const size_t s0 = (size_t)(t * fs);
        double ph = 0;
        for (size_t i = 0; i < (size_t)(0.25 * fs) && s0 + i < n; ++i) {
            const double tt = i / fs;
            ph += 2 * PI * (55.0 + 90.0 * std::exp(-tt * 40.0)) / fs;
            const float k = (float)(0.9 * std::sin(ph) * std::exp(-tt * 14.0) + 0.3 * u(rng) * std::exp(-tt * 300.0));
            m.L[s0 + i] += k; m.R[s0 + i] += k;
        }
        const int bi = (int)std::lround(t / beat);
        if (bi % 2 == 1) {
            double lp = 0;
            for (size_t i = 0; i < (size_t)(0.2 * fs) && s0 + i < n; ++i) {
                const double tt = i / fs;
                const double w = u(rng);
                lp += (w - lp) * 0.6;
                const float sn = (float)((0.55 * lp + 0.35 * std::sin(2 * PI * 190.0 * tt)) * std::exp(-tt * 18.0));
                m.L[s0 + i] += sn; m.R[s0 + i] += sn;
            }
        }
    }
    // master it like a release: normalise to -10 LUFS through a soft limiter (ceiling -0.3 dBFS)
    const Buf L0 = m.L, R0 = m.R;
    double gdb = -10.0 - lufs(m.L, m.R, fs);
    for (int it = 0; it < 6; ++it) {
        const double g = std::pow(10.0, gdb / 20.0);
        for (size_t i = 0; i < n; ++i) {
            m.L[i] = (float)(0.966 * std::tanh(L0[i] * g / 0.966));
            m.R[i] = (float)(0.966 * std::tanh(R0[i] * g / 0.966));
        }
        gdb += -10.0 - lufs(m.L, m.R, fs);
    }
    return m;
}
// clean arpeggio (Dm add9), 8th notes at 120 BPM, about -20 dBFS RMS
Buf arpeggio(double fs, double sec) {
    Buf x((size_t)(fs * sec), 0.f);
    const double notes[] = {146.83, 220.0, 293.66, 329.63, 349.23, 440.0, 349.23, 293.66};
    for (int k = 0; k * 0.25 < sec; ++k) addPluck(x, fs, notes[k % 8] * ((k / 16) % 2 ? 0.8909 : 1.0), (size_t)(k * 0.25 * fs), 1.2, 0.18);
    return x;
}

// ------------------------------------------------------------------ analysis
// BS.1770 loudness (K-weighting via the 48 kHz biquads, gated), stereo
double lufs(const Buf& L, const Buf& R, double fs) {
    (void)fs;
    auto kw = [](const Buf& x) {
        Buf y(x.size());
        double s1[2] = {0, 0}, s2[2] = {0, 0};
        const double b0 = 1.53512485958697, b1 = -2.69169618940638, b2 = 1.19839281085285, a1 = -1.69065929318241, a2 = 0.73248077421585;
        const double c0 = 1.0, c1 = -2.0, c2 = 1.0, d1 = -1.99004745483398, d2 = 0.99007225036621;
        for (size_t i = 0; i < x.size(); ++i) {
            const double v = x[i];
            const double w = v - a1 * s1[0] - a2 * s1[1];
            const double o = b0 * w + b1 * s1[0] + b2 * s1[1];
            s1[1] = s1[0]; s1[0] = w;
            const double w2 = o - d1 * s2[0] - d2 * s2[1];
            const double o2 = c0 * w2 + c1 * s2[0] + c2 * s2[1];
            s2[1] = s2[0]; s2[0] = w2;
            y[i] = (float)o2;
        }
        return y;
    };
    const Buf a = kw(L), b = kw(R);
    const size_t win = 19200, hop = 4800;
    std::vector<double> z;
    for (size_t s = 0; s + win <= a.size(); s += hop) {
        double e = 0;
        for (size_t i = s; i < s + win; ++i) e += (double)a[i] * a[i] + (double)b[i] * b[i];
        z.push_back(e / win);
    }
    auto loud = [](double e) { return -0.691 + 10.0 * std::log10(e + 1e-30); };
    double sum = 0; int cnt = 0;
    for (double e : z) if (loud(e) > -70.0) { sum += e; ++cnt; }
    if (!cnt) return -120.0;
    const double rel = loud(sum / cnt) - 10.0;
    sum = 0; cnt = 0;
    for (double e : z) if (loud(e) > rel) { sum += e; ++cnt; }
    return cnt ? loud(sum / cnt) : -120.0;
}

// Peak between the samples (dBTP): 8 x band-limited interpolation (64-tap Blackman sinc) around every sample above half the sample peak
double truePeakDb(const Buf& x) {
    const int T = 32;
    static std::vector<double> h; // 7 phases of 2 T taps
    if (h.empty())
        for (int p = 1; p < 8; ++p)
            for (int k = -T + 1; k <= T; ++k) {
                const double t = k - p / 8.0, u = t / T;
                h.push_back(std::sin(PI * t) / (PI * t) * (0.42 + 0.5 * std::cos(PI * u) + 0.08 * std::cos(2 * PI * u)));
            }
    const double sp = tk::peakAbs(x);
    double pk = sp;
    const int n = (int)x.size();
    for (int i = 0; i + 1 < n; ++i) {
        if (std::max(std::fabs(x[i]), std::fabs(x[i + 1])) < 0.5 * sp) continue;
        for (int p = 0; p < 7; ++p) {
            double s = 0;
            for (int k = std::max(-T + 1, -i); k <= std::min(T, n - 1 - i); ++k) s += x[i + k] * h[(size_t)(p * 2 * T + k + T - 1)];
            pk = std::max(pk, std::fabs(s));
        }
    }
    return db(pk);
}

// Welch power spectrum (Hann), bins 0..N/2
std::vector<double> psd(const Buf& x, size_t start, size_t end, int N) {
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> b(N);
    std::vector<double> p(N / 2 + 1, 0.0);
    int frames = 0;
    for (size_t s = start; s + N <= end; s += N / 2) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * PI * i / N);
            b[i] = {(float)(x[s + i] * w), 0.f};
        }
        fft.forward(b.data());
        for (int k = 0; k <= N / 2; ++k) p[k] += (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
        ++frames;
    }
    for (auto& v : p) v /= std::max(1, frames);
    return p;
}
// power in [f0, f1] from a psd
double bandPow(const std::vector<double>& p, double fs, int N, double f0, double f1) {
    double s = 0;
    for (int k = std::max(1, (int)std::floor(f0 * N / fs)); k <= std::min((int)p.size() - 1, (int)std::ceil(f1 * N / fs)); ++k) s += p[k];
    return s;
}
// output/input response in dB at f (1/12-octave band power ratio)
double gRespOct = 1.0 / 12.0; // analysis bandwidth (octaves); 1/3 for devices with a room (modal ripple)
double respDb(const std::vector<double>& po, const std::vector<double>& pi, double fs, int N, double f) {
    const double r = std::pow(2.0, gRespOct / 2.0);
    return 10.0 * std::log10((bandPow(po, fs, N, f / r, f * r) + 1e-30) / (bandPow(pi, fs, N, f / r, f * r) + 1e-30));
}

// instantaneous frequency from positive zero crossings, resampled to `rate` Hz (linear)
std::vector<double> instFreq(const Buf& x, size_t start, size_t end, double fs, double rate) {
    std::vector<double> tc;
    for (size_t i = start + 1; i < end; ++i)
        if (x[i - 1] < 0 && x[i] >= 0) tc.push_back((i - 1) + x[i - 1] / (double)(x[i - 1] - x[i]));
    std::vector<double> f;
    if (tc.size() < 3) return f;
    std::vector<double> tm, fr;
    for (size_t k = 1; k < tc.size(); ++k) { tm.push_back(0.5 * (tc[k] + tc[k - 1])); fr.push_back(fs / (tc[k] - tc[k - 1])); }
    const double step = fs / rate;
    size_t j = 0;
    for (double t = tm.front(); t <= tm.back(); t += step) {
        while (j + 1 < tm.size() && tm[j + 1] < t) ++j;
        const double w = j + 1 < tm.size() ? (t - tm[j]) / (tm[j + 1] - tm[j]) : 0.0;
        f.push_back(fr[j] + (j + 1 < fr.size() ? (fr[j + 1] - fr[j]) * w : 0.0));
    }
    return f;
}
std::vector<double> movingAvg(const std::vector<double>& x, int w) {
    std::vector<double> y(x.size());
    double s = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        s += x[i];
        if (i >= (size_t)w) s -= x[i - w];
        y[i] = s / std::min<size_t>(i + 1, w);
    }
    return y;
}
// dominant frequency of a (detrended) control signal sampled at `rate`, searched in [f0, f1]
double dominantHz(const std::vector<double>& x, double rate, double f0, double f1) {
    double mean = 0;
    for (double v : x) mean += v;
    mean /= x.size();
    double best = 0, bf = 0;
    for (double f = f0; f <= f1; f += 0.002) {
        double re = 0, im = 0;
        for (size_t i = 0; i < x.size(); ++i) { const double a = 2 * PI * f * i / rate; re += (x[i] - mean) * std::cos(a); im += (x[i] - mean) * std::sin(a); }
        const double m = re * re + im * im;
        if (m > best) { best = m; bf = f; }
    }
    return bf;
}
// RMS envelope in windows of w samples (dB)
std::vector<double> envDb(const Buf& x, size_t start, size_t end, size_t w) {
    std::vector<double> e;
    for (size_t s = start; s + w <= end; s += w) {
        double a = 0;
        for (size_t i = s; i < s + w; ++i) a += (double)x[i] * x[i];
        e.push_back(10.0 * std::log10(a / w + 1e-30));
    }
    return e;
}
double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, (size_t)(p * (v.size() - 1)))];
}
Buf slice(const Buf& x, size_t a, size_t b) { b = std::min(b, x.size()); return Buf(x.begin() + std::min(a, b), x.begin() + b); }

void setMixDev(PluginCore* c, float mix, int dev, int voicing = 1) {
    c->setParam(pMix, mix);
    c->setParam(pDevice, devV(dev));
    c->setParam(pVoicing, (float)voicing);
}

// band-centre and corner search on a measured response (normalised to the model in the passband)
struct Resp { std::vector<double> po, pi; double fs; int N; };
Resp measure(PluginCore* c, int row, float mix, double fs, double sec = 8.0, double lvl = -40.0) {
    Host h{c};
    h.fs = fs;
    h.prepare();
    setMixDev(c, mix, rowD(row), rowV(row));
    h.valid = true; h.playing = false; // beds off
    Buf x = pink(fs, sec, lvl, 99), oL, oR;
    h.run(x, x, oL, oR);
    int N = 8192;
    while (N < fs * 1.3) N *= 2; // < 1 Hz bins so the low corners resolve
    const size_t s0 = (size_t)(0.5 * fs);
    return {psd(oL, s0, oL.size(), N), psd(x, s0, x.size(), N), fs, N};
}
// frequency (searching from `from` toward `to`, log steps) where measured response (offset-corrected) crosses `level`
double crossing(const Resp& r, double offset, double level, double from, double to) {
    const int steps = 400;
    double prev = respDb(r.po, r.pi, r.fs, r.N, from) - offset;
    double fp = from;
    for (int i = 1; i <= steps; ++i) {
        const double f = from * std::pow(to / from, (double)i / steps);
        const double v = respDb(r.po, r.pi, r.fs, r.N, f) - offset;
        if ((prev - level) * (v - level) <= 0) {
            const double t = (level - prev) / (v - prev + 1e-12);
            return fp * std::pow(f / fp, t);
        }
        prev = v;
        fp = f;
    }
    return -1.0;
}
double offsetToModel(const Resp& r, const pat::Device& d, const pat::EqAt& e) {
    std::vector<double> diffs;
    for (int i = 0; i < 120; ++i) {
        const double f = 40.0 * std::pow(400.0, i / 119.0);
        if (f > 0.4 * r.fs) break;
        const double m = pat::bandDb(d, e, f);
        if (m > -1.5) diffs.push_back(respDb(r.po, r.pi, r.fs, r.N, f) - m);
    }
    return percentile(diffs, 0.5);
}

// spectral distance (1/3-octave bands 31.5 Hz..16 kHz, mean removed, losses capped at 30 dB)
double specDist(const Resp& r) {
    std::vector<double> v;
    for (int b = 0; b < 28; ++b) {
        const double f = 31.5 * std::pow(2.0, b / 3.0);
        if (f > 0.42 * r.fs) break;
        const double rr = std::pow(2.0, 1.0 / 6.0);
        double d = 10.0 * std::log10((bandPow(r.po, r.fs, r.N, f / rr, f * rr) + 1e-30) / (bandPow(r.pi, r.fs, r.N, f / rr, f * rr) + 1e-30));
        v.push_back(std::max(-30.0, d));
    }
    double m = 0;
    for (double x : v) m += x;
    m /= v.size();
    double s = 0;
    for (double x : v) s += (x - m) * (x - m);
    return std::sqrt(s / v.size());
}

// -10 LUFS, 10 s; made when a section needs it
const Stereo& metal10() {
    static const Stereo m = [] {
        Stereo x = metalMix(48000.0, 10.0);
        std::printf("  metal mix: %.1f LUFS, peak %.1f dBFS\n", lufs(x.L, x.R, 48000.0), db(std::max(tk::peakAbs(x.L), tk::peakAbs(x.R))));
        return x;
    }();
    return m;
}
void scaleTo(Buf& L, Buf& R, double target, double fs) {
    const float g = (float)std::pow(10.0, (target - lufs(L, R, fs)) / 20.0);
    for (auto& v : L) v *= g;
    for (auto& v : R) v *= g;
}
Buf joined(const Buf& a, const Buf& b) { Buf x = a; x.insert(x.end(), b.begin(), b.end()); return x; }
// out - in (LU) between two times
double gainLu(const Buf& iL, const Buf& iR, const Buf& oL, const Buf& oR, double fs, double t0, double t1) {
    const size_t a = (size_t)(t0 * fs), b = (size_t)(t1 * fs);
    return lufs(slice(oL, a, b), slice(oR, a, b), fs) - lufs(slice(iL, a, b), slice(iR, a, b), fs);
}

std::string demoDir;

} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    const char* shot = "Patina_gui.bmp";
    {
        demoDir = "demos";
        const std::string exe = argv[0];
        const size_t sl = exe.find_last_of("/\\");
        if (sl != std::string::npos) demoDir = exe.substr(0, sl) + "/../demos";
        int pos = 0;
        for (int i = 1; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--only") || !std::strcmp(argv[i], "--shard")) { ++i; continue; } // handled by tk::init
            if (argv[i][0] == '-') continue;
            if (pos == 0) shot = argv[i];
            else if (pos == 1) demoDir = argv[i];
            ++pos;
        }
    }
    const double fs = 48000.0;
    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    pat::Chain* e = patinaEngine(c);
    { Host h{c}; h.prepare(); }

    std::printf("Patina tests\n");
    if (tk::section("basics")) {
        TK_CHECK(c->numParams() == 3, "params %d", c->numParams());
        TK_CHECK(c->numPrograms() == kN && kN == 18, "programs %d", c->numPrograms());
        TK_CHECK(c->latencySamples() == 0, "latency");
        // device values: each selects its device, the parameter grid keeps it
        for (int d = 0; d < kN; ++d) {
            c->setParam(pDevice, devV(d));
            TK_CHECK(c->currentProgram() == d && pat::deviceIndex(c->param(pDevice)) == d, "device %d does not select itself", d);
        }
    }

    // ---- 6 + 7. loudness: trims (tune mode prints the table)
    if (tk::section("loudness", kRows)) {
        std::printf("6/7. loudness match (MIX 1, pink -18 dBFS and the -10 LUFS mix), MIX sweep\n");
        const Buf pk = pink(fs, 8.0, -18.0, 3);
        const Stereo& mix10 = metal10();
        const double inPink = lufs(pk, pk, fs);
        double worstSweep = 0;
        for (int d = 0; d < kRows; ++d) {
            if (!tk::mine(d)) continue;
            auto loudAt = [&](float mx, const Buf& L, const Buf& R) {
                Host h{c};
                h.prepare();
                setMixDev(c, mx, rowD(d), rowV(d));
                h.valid = true; h.playing = false;
                Buf oL, oR;
                h.run(L, R, oL, oR);
                return lufs(slice(oL, (size_t)(0.5 * fs), oL.size()), slice(oR, (size_t)(0.5 * fs), oR.size()), fs);
            };
            const double dp = loudAt(1.f, pk, pk) - lufs(slice(pk, (size_t)(0.5 * fs), pk.size()), slice(pk, (size_t)(0.5 * fs), pk.size()), fs);
            const double dm = loudAt(1.f, mix10.L, mix10.R) - lufs(slice(mix10.L, (size_t)(0.5 * fs), mix10.L.size()), slice(mix10.R, (size_t)(0.5 * fs), mix10.R.size()), fs);
            const pat::Device& dv = rowDev(d);
            const bool lenient = dv.cat == pat::CatPhone || dv.cat == pat::CatRadio || dv.cat == pat::CatRoom;
            double sweepMax = 0;
            char sw[160] = "";
            for (int k = 0; k <= 10; ++k) {
                const double l = loudAt(k / 10.f, pk, pk) - inPink;
                sweepMax = std::max(sweepMax, std::fabs(l));
                char t[12];
                std::snprintf(t, sizeof t, "%+.1f ", l);
                std::strcat(sw, t);
            }
            worstSweep = std::max(worstSweep, sweepMax);
            std::printf("  %2d %-21s pink %+5.2f LU, mix %+5.2f LU | sweep %s(max %.2f)\n", d, rowName(d).c_str(), dp, dm, sw, sweepMax);
            TK_CHECK(std::fabs(dp) <= 1.0, "%s pink loudness %+.2f LU", rowName(d).c_str(), dp);
            if (lenient) TK_CHECK(dm >= -2.0 && dm <= 1.0, "%s mix loudness %+.2f LU", rowName(d).c_str(), dm);
            else TK_CHECK(std::fabs(dm) <= 1.0, "%s mix loudness %+.2f LU", rowName(d).c_str(), dm);
            TK_CHECK(sweepMax <= 1.5, "%s MIX sweep loudness off by %.2f LU", rowName(d).c_str(), sweepMax);
        }
        std::printf("  worst sweep deviation %.2f LU (limit 1.5)\n", worstSweep);
    }
    // ---- 1. bit-exact zero
    if (tk::section("bypass", kN)) {
        std::printf("1. bit-exact at MIX 0\n");
        const Buf nl = pink(fs, 2.0, -12.0, 11), nr = pink(fs, 2.0, -12.0, 12);
        int bad = 0;
        double worstMs = 0;
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            for (int ip = 0; ip < 2; ++ip) {
                Host h{c};
                h.prepare();
                setMixDev(c, 0.f, d);
                h.playing = true;
                Buf oL, oR;
                h.run(nl, nr, oL, oR, ip == 0);
                if (std::memcmp(oL.data(), nl.data(), nl.size() * 4) || std::memcmp(oR.data(), nr.data(), nr.size() * 4)) ++bad;
            }
            // automation step 1 -> 0 at 1.0 s
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d);
            h.playing = true;
            const size_t step = (size_t)fs;
            size_t changed = 0; // block where the automation point lands
            h.onBlock = [&](size_t p) { if (p >= step) { if (!changed) changed = p; c->setParam(pMix, 0.f); } };
            Buf oL, oR;
            h.run(nl, nr, oL, oR);
            size_t firstExact = oL.size();
            for (size_t i = oL.size(); i-- > step;) {
                if (oL[i] != nl[i] || oR[i] != nr[i]) break;
                firstExact = i;
            }
            const double ms = ((double)firstExact - (double)changed) * 1000.0 / fs;
            worstMs = std::max(worstMs, ms);
            TK_CHECK(ms <= 12.0, "%s: exact again only %.1f ms after the slam", pat::device(d).name, ms);
        }
        std::printf("  devices x (separate + in-place): %d mismatches; after a 1 -> 0 slam exact within %.1f ms (limit 12)\n", bad, worstMs);
        TK_CHECK(bad == 0, "%d devices not bit-exact at MIX 0", bad);
    }

    // ---- 2. frequency response
    if (tk::section("response", kRows)) {
        std::printf("2. frequency response: -3 dB corners vs table (MIX 1, +-12 %%) and LP at MIX 0.5 (+-15 %%)\n");
        for (int d = 0; d < kRows; ++d) {
            if (!tk::mine(d)) continue;
            const pat::Device& dv = rowDev(d);
            const Resp r = measure(c, d, 1.f, fs);
            gRespOct = dv.roomDb != 0 ? 1.0 / 3.0 : 1.0 / 12.0;
            const pat::EqAt eq = pat::eqAt(dv, 1.0, fs);
            const double off = offsetToModel(r, dv, eq);
            char line[200];
            int k = std::snprintf(line, sizeof line, "  %2d %-21s", d, rowName(d).c_str());
            auto check = [&](const char* what, double F, bool lp, double tol) {
                const double lvl = pat::bandDb(dv, eq, F);
                const double f = lp ? crossing(r, off, lvl, F * 0.5, std::min(F * 2.0, 0.45 * fs)) : crossing(r, off, lvl, F * 2.0, F * 0.5);
                const double err = f > 0 ? (f / F - 1.0) * 100.0 : 999.0;
                k += std::snprintf(line + k, sizeof line - k, " %s %.0f->%.0f (%+.1f%%)", what, F, f, err);
                if (dv.hallSec > 0) tol = 25.0; // the echoes and the hall add their own colour
                TK_CHECK(std::fabs(err) <= tol, "%s %s corner %.0f Hz measured %.0f Hz", rowName(d).c_str(), what, F, f);
            };
            if (dv.hp > 0) check("HP", dv.hp, false, 12.0);
            if (dv.lp > 0) check("LP", dv.lp, true, 12.0);
            if (dv.postLp > 0 && (dv.lp <= 0 || dv.postLp < dv.lp * 1.5)) {
                if (dv.lp <= 0) check("POST", dv.postLp, true, 12.0);
            }
            std::printf("%s\n", line);
            gRespOct = 1.0 / 12.0;
            if (dv.lp > 0 && dv.rate <= 0) { // (a digital device's band at MIX 0.5 is set by its sample rate, not the LP)
                const Resp h = measure(c, d, 0.5f, fs);
                const pat::EqAt eh = pat::eqAt(dv, 0.5, fs);
                const double oh = offsetToModel(h, dv, eh);
                const double F = eh.lp;
                const double f = crossing(h, oh, pat::bandDb(dv, eh, F), F * 0.5, std::min(F * 2.0, 0.45 * fs));
                const double err = f > 0 ? (f / F - 1.0) * 100.0 : 999.0;
                std::printf("      MIX 0.5: LP %.0f -> %.0f (%+.1f%%)\n", F, f, err);
                TK_CHECK(std::fabs(err) <= (dv.hallSec > 0 ? 25.0 : 15.0), "%s LP at MIX 0.5: %.0f vs %.0f Hz", rowName(d).c_str(), f, F);
            }
        }
    }

    // ---- 3. treble saturates first (Cassette)
    if (tk::section("saturation", 2)) {
        for (int v = 0; v < 2; ++v) {
        if (!tk::mine(v)) continue;
        // a tone steps from -30 to -6 dBFS (peak) after 3 s; the gain change right after the step is the
        // saturation's (the slow loudness residual cannot follow within 150 ms)
        Host h{c};
        auto drop = [&](double f, double* thd) {
            h.prepare();
            setMixDev(c, 1.f, 0, v);
            h.valid = true; h.playing = false;
            Buf x = sine(fs, f, 1.0, 3.4);
            const size_t st = (size_t)(3.0 * fs);
            for (size_t i = 0; i < x.size(); ++i) x[i] *= (float)std::pow(10.0, (i < st ? -30.0 : -6.0) / 20.0);
            Buf oL, oR;
            h.run(x, x, oL, oR);
            const size_t a0 = st - (size_t)(0.4 * fs), a1 = st - (size_t)(0.02 * fs), b0 = st + (size_t)(0.03 * fs), b1 = st + (size_t)(0.15 * fs);
            const double gLo = tk::rmsDb(oL, a0, a1) - tk::rmsDb(x, a0, a1);
            const double gHi = tk::rmsDb(oL, b0, b1) - tk::rmsDb(x, b0, b1);
            if (thd) {
                const int N = 4096;
                const auto po = psd(oL, b0, st + (size_t)(0.4 * fs), N);
                const double fund = bandPow(po, fs, N, f * 0.97, f * 1.03);
                double hsum = 0;
                for (int k = 2; k <= 9; ++k) if (k * f < 0.45 * fs) hsum += bandPow(po, fs, N, k * f * 0.97, k * f * 1.03);
                *thd = 100.0 * std::sqrt(hsum / fund);
            }
            return gLo - gHi;
        };
        double thd = 0;
        const double drop1 = drop(1000.0, &thd), drop10 = drop(10000.0, nullptr);
        std::printf("3. Cassette V1.%d saturation: gain drop -30 -> -6 dBFS: 1 kHz %.2f dB, 10 kHz %.2f dB; THD 1 kHz/-6 dBFS %.2f %%\n",
                    v, drop1, drop10, thd);
        // (2.0 in v1.0. The level match now follows such a jump at once and gives the 10 kHz tone, which counts more in
        // loudness, up to 0.5 dB back.)
        TK_CHECK(drop10 >= drop1 + 1.5, "treble does not saturate first (%.2f vs %.2f dB)", drop10, drop1);
        TK_CHECK(thd >= 0.3 && thd <= 5.0, "Cassette THD %.2f %%", thd);
        }
    }

    // ---- 4. wow / flutter
    if (tk::section("wow", 2)) {
        std::printf("4. wow and flutter (3.15 kHz tone, 20 s)\n");
        for (int v = 0; v < 2; ++v) {
        if (!tk::mine(v)) continue;
        auto wow = [&](int d, double* rate, double* corr, double* peakAll) {
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d, v);
            h.valid = true; h.playing = true; // transport running (the beds are tiny against a -12 dBFS tone)
            const Buf x = sine(fs, 3150.0, 0.25, 21.0);
            Buf oL, oR;
            h.run(x, x, oL, oR);
            const double rateHz = 1000.0;
            auto fl = instFreq(oL, (size_t)fs, oL.size(), fs, rateHz), fr = instFreq(oR, (size_t)fs, oR.size(), fs, rateHz);
            for (auto& v : fl) v = v / 3150.0 - 1.0;
            for (auto& v : fr) v = v / 3150.0 - 1.0;
            const auto sl = movingAvg(fl, 125), sr = movingAvg(fr, 125); // < 4 Hz
            double pk = 0, pkAll = 0;
            for (size_t i = 200; i < sl.size(); ++i) pk = std::max(pk, std::fabs(sl[i]));
            const auto s8 = movingAvg(fl, 20);
            for (size_t i = 200; i < s8.size(); ++i) pkAll = std::max(pkAll, std::fabs(s8[i]));
            if (peakAll) *peakAll = pkAll * 100.0;
            if (rate) {
                std::vector<double> dec;
                for (size_t i = 0; i < sl.size(); i += 50) dec.push_back(sl[i]);
                *rate = dominantHz(dec, rateHz / 50.0, 0.2, 2.0);
            }
            if (corr) {
                const size_t n = std::min(sl.size(), sr.size());
                double a = 0, b = 0, ab = 0;
                for (size_t i = 200; i < n; ++i) { a += sl[i] * sl[i]; b += sr[i] * sr[i]; ab += sl[i] * sr[i]; }
                *corr = ab / std::sqrt(a * b + 1e-30);
            }
            return pk * 100.0;
        };
        double rate = 0, corr = 0, all = 0;
        const double st = wow(3, &rate, &corr, &all);
        std::printf("  V1.%d Stretched Tape: < 4 Hz peak %.2f %% (1.7 +-25 %%), dominant %.3f Hz (0.4 +-20 %%), L/R corr %.4f\n", v, st, rate, corr);
        TK_CHECK(st >= 1.7 * 0.75 && st <= 1.7 * 1.25, "Stretched wow peak %.2f %%", st);
        TK_CHECK(std::fabs(rate / 0.4 - 1.0) <= 0.2, "Stretched wow rate %.3f Hz", rate);
        TK_CHECK(corr >= 0.99, "L/R wow correlation %.4f", corr);
        const double vi = wow(6, &rate, nullptr, nullptr);
        std::printf("  Vinyl: peak %.3f %% (table %.2f +-20 %%) at %.3f Hz (0.556 +-5 %%)\n", vi, pat::device(6, v).wow.pct, rate);
        TK_CHECK(std::fabs(vi / pat::device(6, v).wow.pct - 1.0) <= 0.2, "Vinyl wow %.3f %%", vi);
        TK_CHECK(std::fabs(rate / 0.5556 - 1.0) <= 0.05, "Vinyl wow rate %.3f Hz", rate);
        wow(0, nullptr, nullptr, &all);
        std::printf("  Cassette: total peak %.3f %% (<= 0.35 %%)\n", all);
        TK_CHECK(all <= 0.35, "Cassette wow+flutter %.3f %%", all);
        }
    }

    // ---- 5. noise floor
    if (tk::section("noise", kRows + 1)) {
        std::printf("5. noise beds (silent input, MIX 1, transport playing)\n");
        const Buf z((size_t)(fs * 40.0), 0.f);
        for (int d = 0; d < kRows; ++d) {
            if (!tk::mine(d)) continue;
            const pat::Device& dv = rowDev(d);
            const bool events = dv.crackleRate > 0 || dv.popRate > 0;
            if (dv.hiss == pat::HissNone && dv.staticDb == 0 && dv.humDb == 0 && dv.rumbleDb == 0 && !events) continue;
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, rowD(d), rowV(d));
            h.playing = true;
            const size_t len = (size_t)(fs * (dv.staticDb != 0 ? 40.0 : 20.0));
            const int c0 = e->gui.crackles.load();
            Buf oL, oR;
            h.run(slice(z, 0, len), slice(z, 0, len), oL, oR);
            const int events_n = e->gui.crackles.load() - c0;
            if (!events) {
                double p = 0;
                auto add = [&](float v) { if (v != 0) p += std::pow(10.0, v / 10.0); };
                add(dv.hissDb); add(dv.humDb); add(dv.rumbleDb); add(dv.staticDb); add(dv.whistleDb);
                const double want = 10.0 * std::log10(p);
                const double got = tk::rmsDb(oL, (size_t)fs, oL.size());
                std::printf("  %-21s bed %.1f dBFS (table %.1f)\n", rowName(d).c_str(), got, want);
                TK_CHECK(std::fabs(got - want) <= 2.0, "%s noise %.1f vs %.1f dBFS", rowName(d).c_str(), got, want);
            } else {
                const double rate = events_n / (len / fs), want = dv.crackleRate + dv.popRate;
                std::printf("  %-21s %d crackle/pop events = %.2f/s (table %.2f/s)\n", rowName(d).c_str(), events_n, rate, want);
                TK_CHECK(std::fabs(rate / want - 1.0) <= 0.25, "%s crackle rate %.2f vs %.2f", rowName(d).c_str(), rate, want);
            }
        }
        // transport gating (Cassette)
        if (tk::mine(kRows)) {
        Host h{c};
        h.prepare();
        setMixDev(c, 1.f, 0);
        h.playing = true;
        const size_t stopAt = (size_t)(1.0 * fs);
        h.onBlock = [&](size_t p) { if (p >= stopAt) h.playing = false; };
        Buf oL, oR;
        h.run(slice(z, 0, (size_t)(2 * fs)), slice(z, 0, (size_t)(2 * fs)), oL, oR);
        const double after = db(tk::peakAbs(oL, stopAt + (size_t)(0.061 * fs) + 256));
        const double bedStep = tk::maxStep(oL, (size_t)(0.2 * fs), stopAt), fadeStep = tk::maxStep(oL, stopAt, stopAt + (size_t)(0.1 * fs));
        h.prepare();
        h.onBlock = nullptr;
        h.valid = false;
        h.run(slice(z, 0, (size_t)fs), slice(z, 0, (size_t)fs), oL, oR);
        const double inv = tk::rmsDb(oL, (size_t)(0.2 * fs), oL.size());
        // start fade
        h.prepare();
        h.valid = true; h.playing = false;
        const size_t playAt = (size_t)(0.5 * fs);
        h.onBlock = [&](size_t p) { if (p >= playAt) h.playing = true; };
        h.run(slice(z, 0, (size_t)(1.5 * fs)), slice(z, 0, (size_t)(1.5 * fs)), oL, oR);
        const double startStep = tk::maxStep(oL, playAt - 256, playAt + (size_t)(0.1 * fs));
        const double beforePlay = db(tk::peakAbs(oL, 0, playAt));
        std::printf("  stop: %.1f dBFS after 60 ms; no transport: bed %.1f dBFS; before play %.1f dBFS; fade steps start %.2g / stop %.2g vs bed %.2g\n",
                    after, inv, beforePlay, startStep, fadeStep, bedStep);
        TK_CHECK(after < -120.0, "beds not off after stop (%.1f dBFS)", after);
        TK_CHECK(inv > -70.0, "beds not on without transport (%.1f dBFS)", inv);
        TK_CHECK(beforePlay < -120.0, "beds on while stopped (%.1f dBFS)", beforePlay);
        TK_CHECK(startStep <= 2.0 * bedStep && fadeStep <= 2.0 * bedStep, "bed fade steps too large");
        }
    }

    // ---- 7b. MIX law: spectral distance at 0.5 vs 1.0
    if (tk::section("mix-law", kRows)) {
        std::printf("7b. MIX law: spectral distance at MIX 0.5 / MIX 1 (30..70 %%)\n");
        for (int d = 0; d < kRows; ++d) {
            if (!tk::mine(d)) continue;
            const double d1 = specDist(measure(c, d, 1.f, fs, 6.0, -24.0)), dh = specDist(measure(c, d, 0.5f, fs, 6.0, -24.0));
            const double r = dh / std::max(1e-9, d1);
            std::printf("  %2d %-21s %.2f dB / %.2f dB = %.0f %%%s\n", d, rowName(d).c_str(), dh, d1, r * 100.0, d1 < 1.0 ? " (no spectral change, skipped)" : "");
            if (d1 >= 1.0) TK_CHECK(r >= 0.3 && r <= 0.7, "%s MIX law %.0f %%", rowName(d).c_str(), r * 100.0);
        }
    }

    // ---- 8. no comb: a steady tone must not beat (a dry/wet blend of a moving delay beats deeply)
    if (tk::section("comb", 2 * 8 + 1)) {
        std::printf("8. no comb filtering at partial MIX (steady tones, 5th-percentile envelope re median)\n");
        const int wowDevs[] = {0, 1, 2, 3, 4, 5, 7, 14};
        double worst = 0;
        for (int it = 0; it < 16; ++it) {
            if (!tk::mine(it)) continue;
            const int d = wowDevs[it % 8], v = it / 8;
            const pat::Device& dv = pat::device(d, v);
            const double top = std::min(4000.0, 0.7 * (dv.lp > 0 ? dv.lp : 20000.0));
            for (float mx : {0.25f, 0.5f, 0.75f}) {
                for (double f : {250.0, 500.0, 1000.0, 2000.0, top}) {
                    if (f < 1.3 * dv.hp) continue;
                    Host h{c};
                    h.prepare();
                    setMixDev(c, mx, d, v);
                    h.valid = true; h.playing = false;
                    const Buf x = sine(fs, f, 0.12, 6.0);
                    Buf oL, oR;
                    h.run(x, x, oL, oR);
                    const auto ev = envDb(oL, (size_t)fs, oL.size(), (size_t)(0.010 * fs));
                    const double dip = percentile(ev, 0.05) - percentile(ev, 0.5);
                    worst = std::min(worst, dip);
                    TK_CHECK(dip >= -3.0, "%s MIX %.2f %.0f Hz: envelope dips %.1f dB (comb)", dv.name, mx, f, dip);
                }
            }
        }
        std::printf("  morph: worst dip %.2f dB (limit -3)\n", worst);
        if (tk::mine(16)) {
        // sensitivity: a 50 % linear blend of Stretched Tape (full) with dry must show the beating
        Host h{c};
        h.prepare();
        setMixDev(c, 1.f, 3);
        h.valid = true; h.playing = false;
        double sens = 0;
        for (double f : {500.0, 1000.0, 2000.0}) {
            const Buf x = sine(fs, f, 0.12, 6.0);
            Buf oL, oR;
            h.prepare();
            h.run(x, x, oL, oR);
            // level-match the wet to the dry, then blend 50/50
            const double g = std::sqrt(std::pow(10.0, (tk::rmsDb(x, (size_t)fs, x.size()) - tk::rmsDb(oL, (size_t)fs, oL.size())) / 10.0));
            Buf b(x.size());
            for (size_t i = 0; i < x.size(); ++i) b[i] = 0.5f * x[i] + 0.5f * (float)g * oL[i];
            const auto ev = envDb(b, (size_t)fs, b.size(), (size_t)(0.010 * fs));
            sens = std::min(sens, percentile(ev, 0.05) - percentile(ev, 0.5));
        }
        std::printf("  50 %% linear blend of Stretched Tape: %.1f dB (must be <= -6)\n", sens);
        TK_CHECK(sens <= -6.0, "the comb test cannot see a linear blend (%.1f dB)", sens);
        }
    }

    // ---- 9. pump
    if (tk::section("pump", 2)) {
        for (int v = 0; v < 2; ++v) {
        if (!tk::mine(v)) continue;
        std::printf("9. Disco Pump V1.%d\n", v);
        auto pumpRun = [&](float mx, bool valid, bool playing, double bpm, std::vector<double>* minsT, double* depth, double* rec) {
            Host h{c};
            h.prepare();
            setMixDev(c, mx, 15, v);
            h.valid = valid; h.playing = playing; h.bpm = bpm; h.ppq = 0.0;
            const Buf x = sine(fs, 2000.0, 0.03, 8.0);
            Buf oL, oR;
            h.run(x, x, oL, oR);
            const size_t w = (size_t)(0.001 * fs);
            const auto ev = envDb(oL, 0, oL.size(), w); // 1 ms frames
            const double beatMs = 60000.0 / (valid ? bpm : 120.0);
            double dsum = 0, rsum = 0;
            int nb = 0;
            for (int b = 2; (b + 1) * beatMs < ev.size() - 2; ++b) {
                const size_t s0 = (size_t)(b * beatMs), s1 = (size_t)((b + 1) * beatMs);
                size_t im = s0;
                for (size_t i = s0; i < s1; ++i) if (ev[i] < ev[im]) im = i;
                double ref = 0; int nr = 0;
                for (size_t i = s0 + (size_t)(0.75 * beatMs); i < s0 + (size_t)(0.95 * beatMs); ++i) { ref += ev[i]; ++nr; }
                ref /= nr;
                if (minsT) minsT->push_back((double)im);
                dsum += ev[im] - ref;
                rsum += ev[s0 + (size_t)(0.65 * beatMs)] - ref;
                ++nb;
            }
            *depth = dsum / nb;
            if (rec) *rec = rsum / nb;
        };
        std::vector<double> mins;
        double depth1 = 0, rec1 = 0, depthH = 0;
        pumpRun(1.f, true, true, 120.0, &mins, &depth1, &rec1);
        double worstLate = 0;
        for (size_t k = 0; k < mins.size(); ++k) worstLate = std::max(worstLate, mins[k] - (k + 2) * 500.0);
        pumpRun(0.5f, true, true, 120.0, nullptr, &depthH, nullptr);
        std::vector<double> m2, m3;
        double dd = 0;
        pumpRun(1.f, false, false, 120.0, &m2, &dd, nullptr);
        pumpRun(1.f, true, true, 90.0, &m3, &dd, nullptr);
        auto period = [](const std::vector<double>& m) { return (m.back() - m.front()) / (m.size() - 1); };
        std::printf("  120 BPM: minimum %.0f ms after the beat (<= 15), depth %.2f dB (-10 +-1), at 0.65 beat %.2f dB (> -1); "
                    "MIX 0.5 depth %.2f dB (-5 +-0.7)\n", worstLate, depth1, rec1, depthH);
        std::printf("  no transport: period %.1f ms (500 +-1 %%); 90 BPM: period %.1f ms (667 +-1 %%)\n", period(m2), period(m3));
        TK_CHECK(worstLate >= 0 && worstLate <= 15.0, "pump minimum %.1f ms after the beat", worstLate);
        TK_CHECK(std::fabs(depth1 + 10.0) <= 1.0, "pump depth %.2f dB", depth1);
        TK_CHECK(rec1 > -1.0, "pump not back by 0.65 beat (%.2f dB)", rec1);
        TK_CHECK(std::fabs(depthH + 5.0) <= 0.7, "pump depth at MIX 0.5 %.2f dB", depthH);
        TK_CHECK(std::fabs(period(m2) / 500.0 - 1.0) <= 0.01, "free-run period %.1f ms", period(m2));
        TK_CHECK(std::fabs(period(m3) / 666.67 - 1.0) <= 0.01, "90 BPM period %.1f ms", period(m3));
        }
    }

    // ---- 10. device switching
    if (tk::section("switch")) {
        Host h{c};
        h.block = 64;
        h.prepare();
        setMixDev(c, 1.f, 0);
        h.valid = false;
        const size_t n = (size_t)(20 * fs);
        Buf x = sine(fs, 220.0, 0.3, 20.0);
        std::mt19937 rng(5);
        std::uniform_real_distribution<double> u(0, 1);
        for (auto& v : x) v += (float)(0.02 * (u(rng) * 2 - 1));
        size_t nextChange = (size_t)(0.3 * fs), changeAt = 0;
        int target = 0, switches = 0, lateSettles = 0, progBad = 0;
        double worstSettle = 0;
        bool waiting = false;
        std::vector<std::pair<size_t, int>> changes;
        h.onBlock = [&](size_t p) {
            if (waiting) {
                if (e->loadedDevice() == target && !e->bypassed() && e->amount() > 0.9f && p > changeAt) {
                    // running the new device: settled when the fade-in finished
                }
            }
            if (p >= nextChange) {
                int nt;
                do nt = (int)(u(rng) * kN) % kN; while (nt == target);
                target = nt;
                c->setParam(pDevice, devV(target));
                if (c->currentProgram() != target) ++progBad;
                changeAt = p;
                changes.push_back({p, target});
                waiting = true;
                ++switches;
                nextChange = p + (size_t)((0.037 + 0.363 * u(rng)) * fs);
            }
        };
        // settle check: run block by block and look at the engine state
        Buf oL(n), oR(n);
        Buf l(64), r(64);
        for (size_t p = 0; p < n; p += 64) {
            h.onBlock(p);
            Transport t;
            c->setTransport(t);
            std::memcpy(l.data(), x.data() + p, 64 * 4);
            std::memcpy(r.data(), x.data() + p, 64 * 4);
            const float* ins[2] = {l.data(), r.data()};
            float* outs[2] = {l.data(), r.data()};
            c->process(ins, outs, 64);
            std::memcpy(oL.data() + p, l.data(), 64 * 4);
            std::memcpy(oR.data() + p, r.data(), 64 * 4);
            if (waiting && e->loadedDevice() == target && e->running()) {
                // limit: 35 ms + the device's tape delay (the warm-up waits until it has flushed) + 1 block
                const pat::Device& dv = pat::device(target);
                const double tapeMs = 2.0 * 1000.0 * (dv.wow.pct / (200.0 * PI * std::max(0.01f, dv.wow.hz)) +
                                                      dv.drift.pct / (200.0 * PI * std::max(0.01f, dv.drift.hz)) +
                                                      dv.flutter.pct / (200.0 * PI * std::max(0.01f, dv.flutter.hz)));
                const double ms = (p + 64 - changeAt) * 1000.0 / fs;
                worstSettle = std::max(worstSettle, ms - tapeMs);
                if (ms > 35.0 + tapeMs + 64000.0 / fs) ++lateSettles;
                waiting = false;
            }
        }
        // largest step of every device while it just plays this signal (a 4-bit device steps by itself, a speaker lifts the
        // noise): around a switch it must not get larger than the two devices make it, plus the margin the test always had
        const double inStep = tk::maxStep(x);
        double own[kN];
        for (int d = 0; d < kN; ++d) {
            Host hs{c};
            hs.block = 64;
            hs.valid = false;
            hs.prepare();
            setMixDev(c, 1.f, d);
            Buf sl, sr;
            const Buf xs = slice(x, 0, (size_t)(5 * fs));
            hs.run(xs, xs, sl, sr);
            own[d] = std::max(tk::maxStep(sl, (size_t)(1 * fs)), tk::maxStep(sr, (size_t)(1 * fs)));
        }
        double outStep = 0, over = -1;
        for (size_t q = 0; q < changes.size(); ++q) {
            const int from = q ? changes[q - 1].second : 0, to = changes[q].second;
            const size_t a = changes[q].first, b = std::min(n, a + (size_t)(0.08 * fs));
            const double st = std::max(tk::maxStep(oL, a, b), tk::maxStep(oR, a, b));
            const double lim = 2 * inStep + 0.02 + std::max(0.0, std::max(own[from], own[to]) - inStep);
            outStep = std::max(outStep, st);
            over = std::max(over, st - lim);
            TK_CHECK(st <= lim, "switching %s -> %s clicks: step %.3f (limit %.3f)", pat::device(from).name, pat::device(to).name, st, lim);
        }
        {
            size_t at = 0; double mx = 0;
            for (size_t i = 1; i < oL.size(); ++i) { const double d = std::fabs(oL[i] - oL[i - 1]); if (d > mx) { mx = d; at = i; } }
            std::printf("    largest step %.3f at %.4f s\n", mx, at / fs);
            for (auto& ch : changes)
                if (ch.first + (size_t)(0.5 * fs) > at && ch.first < at + (size_t)(0.1 * fs))
                    std::printf("     change at %.4f s -> %s\n", ch.first / fs, pat::device(ch.second).name);
        }
        std::printf("10. %d device switches: largest step around a switch %.3f (input %.3f), %.3f below its limit, slowest settle %.1f ms beyond the tape delay (35 + 1 block), "
                    "program mismatches %d\n", switches, outStep, inStep, -over, worstSettle, progBad);
        TK_CHECK(tk::allFinite(oL) && tk::allFinite(oR), "switching: non-finite");
        TK_CHECK(lateSettles == 0, "%d switches settled late (worst %.1f ms)", lateSettles, worstSettle);
        TK_CHECK(progBad == 0, "currentProgram() != Device %d times", progBad);
    }

    // ---- 11. MIX jumps on Stretched Tape
    if (tk::section("mix-jump", 2)) {
        for (int v = 0; v < 2; ++v) {
        if (!tk::mine(v)) continue;
        auto jump = [&](float from, float to, double rampSec) {
            Host h{c};
            h.prepare();
            setMixDev(c, from, 3, v);
            h.valid = true; h.playing = false;
            const size_t at = (size_t)(3.0 * fs);
            h.onBlock = [&](size_t p) {
                if (p < at) return;
                const double t = rampSec > 0 ? std::min(1.0, (p - at) / (rampSec * fs)) : 1.0;
                c->setParam(pMix, (float)(from + (to - from) * t));
            };
            const Buf x = sine(fs, 1000.0, 0.25, 6.0);
            Buf oL, oR;
            h.run(x, x, oL, oR);
            auto f = instFreq(oL, at - (size_t)(0.5 * fs), at + (size_t)((rampSec + 0.5) * fs), fs, 1000.0);
            const auto sm = movingAvg(f, 10); // 10 ms
            double pk = 0;
            for (size_t i = 20; i < sm.size(); ++i) pk = std::max(pk, std::fabs(sm[i] / 1000.0 - 1.0));
            return pk * 100.0;
        };
        // (a jump to 0 itself is a 10 ms fade to the exact dry signal, checked in test 1; here 1 -> 0.25 checks the
        // depth splice, 0 -> 1 the start from dry and the ramp the slew)
        const double down = jump(1.f, 0.25f, 0.0), up = jump(0.f, 1.f, 0.0), ramp = jump(1.f, 0.f, 1.0);
        const double wowPk = pat::wowPeakPct(pat::device(3, v));
        std::printf("11. Stretched Tape V1.%d MIX jumps: 1->0.25 %.2f %%, 0->1 %.2f %% (limit wow %.2f + 1.5 = %.2f); 1 s ramp %.2f %% (limit %.2f)\n",
                    v, down, up, wowPk, wowPk + 1.5, ramp, wowPk + 1.1);
        TK_CHECK(down <= wowPk + 1.5 && up <= wowPk + 1.5, "MIX jump swoops (%.2f / %.2f %%)", down, up);
        TK_CHECK(ramp <= wowPk + 1.1, "MIX ramp bends pitch %.2f %%", ramp);
        }
    }

    // ---- 22. compressor devices: steady squash, no level riding
    if (tk::section("compressor", 14)) {
        std::printf("22. compressor devices: level steps (riff in / quiet part after) and dynamic range\n");
        const Stereo mm = metalMix(fs, 16.0, 21); // -10 LUFS
        auto render = [&](int d, int v, const std::function<double(size_t)>& lvl, Buf& iL, Buf& iR, Buf& oL, Buf& oR) {
            iL = mm.L; iR = mm.R;
            for (size_t i = 0; i < iL.size(); ++i) {
                const float g = (float)std::pow(10.0, (lvl(i) + 10.0) / 20.0);
                iL[i] *= g; iR[i] *= g;
            }
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d, v);
            h.valid = true; h.playing = false;
            h.run(iL, iR, oL, oR);
        };
        auto gainAt = [&](const Buf& iL, const Buf& iR, const Buf& oL, const Buf& oR, double t0, double t1) {
            const size_t a = (size_t)(t0 * fs), b = (size_t)(t1 * fs);
            return lufs(slice(oL, a, b), slice(oR, a, b), fs) - lufs(slice(iL, a, b), slice(iR, a, b), fs);
        };
        const size_t half = (size_t)(8.0 * fs);
        const int compDevs[] = {8, 5, 11, 12, 9, 10, 15};
        for (int it = 0; it < 14; ++it) {
            if (!tk::mine(it)) continue;
            const int d = compDevs[it % 7], v = it / 7;
            Buf iL, iR, oL, oR;
            // riff comes in: -24 -> -14 LUFS at 8 s. Out-minus-in right after the step vs 3 s later: no swell.
            render(d, v, [&](size_t i) { return i < half ? -24.0 : -14.0; }, iL, iR, oL, oR);
            const double up0 = gainAt(iL, iR, oL, oR, 8.0, 9.0), up1 = gainAt(iL, iR, oL, oR, 11.0, 12.0);
            const double pre = gainAt(iL, iR, oL, oR, 6.0, 7.0);
            // quiet part after a loud one: -14 -> -30 LUFS at 8 s. v1.0 kept the level of the loud part for good (that is
            // what made exports quieter than playback). Now the gain comes up again within a few seconds, slowly enough
            // not to be heard as a jump: 4 dB/s, plus 1 dB for the change of material.
            render(d, v, [&](size_t i) { return i < half ? -14.0 : -30.0; }, iL, iR, oL, oR);
            double dn[6];
            for (int q = 0; q < 6; ++q) dn[q] = gainAt(iL, iR, oL, oR, 8.0 + q, 9.0 + q);
            double rise = 0;
            for (int q = 0; q < 5; ++q) rise = std::max(rise, std::fabs(dn[q + 1] - dn[q]));
            // dynamic range: 2 s sections alternating -14 / -34 LUFS (20 dB), from 4 s on
            render(d, v, [&](size_t i) { return ((i / (size_t)(2.0 * fs)) % 2) ? -34.0 : -14.0; }, iL, iR, oL, oR);
            double loudO = 0, quietO = 0, loudI = 0, quietI = 0;
            for (int s = 2; s < 8; ++s) {
                const size_t a = (size_t)((2.0 * s + 0.5) * fs), b = (size_t)((2.0 * s + 2.0) * fs);
                const double lo = lufs(slice(oL, a, b), slice(oR, a, b), fs), li = lufs(slice(iL, a, b), slice(iR, a, b), fs);
                if (s % 2) { quietO += lo / 3; quietI += li / 3; } else { loudO += lo / 3; loudI += li / 3; }
            }
            const double rangeIn = loudI - quietI, rangeOut = loudO - quietO;
            const pat::Device& dv = pat::device(d, v);
            std::printf("   %-14s V1.%d step up: out-in %+5.1f before, %+5.1f / %+5.1f at 0-1 s / 3-4 s after (swell %+4.1f); "
                        "step down: %+5.1f -> %+5.1f after 5 s, at most %.1f LU/s; range %.1f dB -> %.1f dB (%.0f:1)\n", dv.name, v, pre, up0, up1,
                        up1 - up0, dn[0], dn[5], rise, rangeIn, rangeOut, dv.comp.ratio);
            // (a room mode or the pump moves the output by 1 LU from half second to half second by itself)
            const double swell = d == 10 || d == 15 ? 2.0 : 1.5;
            TK_CHECK(std::fabs(up1 - up0) <= swell, "%s swells %.1f LU after a riff comes in", dv.name, up1 - up0);
            TK_CHECK(rise <= 5.0, "%s: the level moves %.1f LU within a second in the quiet part", dv.name, rise);
            TK_CHECK(std::fabs(dn[5] - (d == 8 || d == 10 ? -1.5 : 0.0)) <= 2.5, "%s: quiet part still %+.1f LU off after 5 s", dv.name, dn[5]);
            TK_CHECK(rangeOut < rangeIn - 3.0, "%s does not compress (%.1f -> %.1f dB)", dv.name, rangeIn, rangeOut);
            if (dv.comp.ratio >= 8.f) TK_CHECK(rangeOut <= 10.0, "%s: 20 dB range only squashed to %.1f dB", dv.name, rangeOut);
        }
    }

    // ---- 23. device switch: device to device, never a flash of the full-range dry signal
    if (tk::section("switch-flash")) {
        // a 1 s loop of the mix (so the same loop position can be compared), device d from 4 d s on
        const Stereo m1 = metalMix(fs, 1.0, 5);
        const size_t L1 = m1.L.size(), n = (size_t)(4.0 * kN * fs);
        Buf iL(n), iR(n), oL, oR;
        for (size_t i = 0; i < n; ++i) { iL[i] = m1.L[i % L1]; iR[i] = m1.R[i % L1]; }
        Host h{c};
        h.prepare();
        setMixDev(c, 1.f, 0);
        h.valid = true; h.playing = false;
        h.onBlock = [&](size_t p) { c->setParam(pDevice, devV(std::min(kN - 1, (int)(p / (size_t)(4.0 * fs))))); };
        h.run(iL, iR, oL, oR);
        const int N = 4096; // 85 ms from the switch: warm-up (5 ms + tape delay) + 20 ms crossfade fit in it
        auto band = [&](size_t s, double f0, double f1) {
            const auto pl = psd(oL, s, s + N, N), pr = psd(oR, s, s + N, N);
            return bandPow(pl, fs, N, f0, f1) + bandPow(pr, fs, N, f0, f1);
        };
        const auto pin = psd(iL, 0, N, N);
        const double floorLf = 1e-6 * bandPow(pin, fs, N, 20, 150), floorHf = 1e-6 * bandPow(pin, fs, N, 6000, 20000);
        double worst = -99;
        int worstD = 0;
        for (int d = 1; d < kN; ++d) {
            const size_t t = (size_t)(4.0 * d * fs);
            double ex = -99;
            for (int b = 0; b < 2; ++b) {
                const double f0 = b ? 6000 : 20, f1 = b ? 20000 : 150, fl = b ? floorHf : floorLf;
                const double sw = band(t, f0, f1), od = band(t - (size_t)(2 * fs), f0, f1), nw = band(t + (size_t)(2 * fs), f0, f1);
                ex = std::max(ex, 10.0 * std::log10((sw + fl) / (std::max(od, nw) + fl)));
            }
            if (ex > worst) { worst = ex; worstD = d; }
            TK_CHECK(ex <= 3.0, "%s -> %s: switch window %.1f dB above both devices", pat::device(d - 1).name, pat::device(d).name, ex);
        }
        std::printf("23. switch flash: device-to-device switches, worst band excess (< 150 Hz, > 6 kHz) %+.1f dB at %s -> %s (limit +3)\n",
                    worst, pat::device(worstD - 1).name, pat::device(worstD).name);
    }

    // ---- 24. play start while sound passes: no click (tape position splice, pump phase crossfade)
    if (tk::section("play-start", 8)) {
        std::printf("24. transport start with signal passing (220 Hz tone, stopped 3 s, then play from ppq 0.37)\n");
        auto d2max = [](const Buf& x, size_t a, size_t b) {
            double mx = 0;
            for (size_t i = std::max<size_t>(a, 2); i < b; ++i) mx = std::max(mx, std::fabs((double)x[i] - 2.0 * x[i - 1] + x[i - 2]));
            return mx;
        };
        const int startDevs[] = {0, 3, 6, 15};
        for (int it = 0; it < 8; ++it) {
            if (!tk::mine(it)) continue;
            const int d = startDevs[it % 4], v = it / 4;
            const Buf x = sine(fs, 220.0, 0.3, 7.0);
            const size_t start = (size_t)(3.0 * fs);
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d, v);
            h.valid = true; h.playing = false; h.ppq = 0.37;
            h.onBlock = [&](size_t p) { h.playing = p >= start; };
            Buf oL, oR;
            h.run(x, x, oL, oR);
            const double steady = std::max(d2max(oL, (size_t)(4.5 * fs), (size_t)(6.5 * fs)), d2max(oR, (size_t)(4.5 * fs), (size_t)(6.5 * fs)));
            const double at = std::max(d2max(oL, start - 256, start + (size_t)(0.1 * fs)), d2max(oR, start - 256, start + (size_t)(0.1 * fs)));
            std::printf("   %-14s largest 2nd difference at play start %.5f vs %.5f while playing (x%.2f, limit 3)\n", pat::device(d).name, at,
                        steady, at / steady);
            TK_CHECK(at <= 3.0 * steady, "%s clicks at play start (x%.1f)", pat::device(d).name, at / steady);
        }
    }

    // ---- 25. noise beds follow the input loudness
    if (tk::section("bed-level")) {
        const Buf arp = arpeggio(fs, 6.0);
        const double la = lufs(arp, arp, fs);
        double bed[2] = {0, 0};
        const double lv[2] = {-28.0, -14.0};
        for (int k = 0; k < 2; ++k) {
            Buf x(arp.size() + (size_t)(4.0 * fs), 0.f);
            const float g = (float)std::pow(10.0, (lv[k] - la) / 20.0);
            for (size_t i = 0; i < arp.size(); ++i) x[i] = arp[i] * g;
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, 5); // Memo Recorder: flat hiss
            h.valid = true; h.playing = true;
            Buf oL, oR;
            h.run(x, x, oL, oR);
            const size_t a = arp.size() + (size_t)(2.0 * fs);
            bed[k] = tk::rmsDb(oL, a, oL.size());
        }
        std::printf("25. Memo Recorder bed after a %.0f LUFS / %.0f LUFS arpeggio: %.1f / %.1f dBFS (difference %.1f dB, expect 14 +-3)\n", lv[0],
                    lv[1], bed[0], bed[1], bed[1] - bed[0]);
        TK_CHECK(std::fabs(bed[1] - bed[0] - 14.0) <= 3.0, "noise bed does not follow the input level (%.1f dB)", bed[1] - bed[0]);
    }

    // ---- 12. digital character
    if (tk::section("digital", 2)) {
        Host h{c};
        for (int v = 0; v < 2; ++v) {
        if (!tk::mine(v)) continue;
        auto tone = [&](int d, double f, double amp, Buf& o) {
            h.prepare();
            setMixDev(c, 1.f, d, v);
            h.valid = true; h.playing = false;
            const Buf x = sine(fs, f, amp, 3.0);
            Buf oR;
            h.run(x, x, o, oR);
        };
        Buf o;
        const int N = 16384;
        tone(13, 15000.0, 0.25, o);
        auto p = psd(o, (size_t)fs, o.size(), N);
        const double alias = 10.0 * std::log10(bandPow(p, fs, N, 11000, 11080) / bandPow(p, fs, N, 14960, 15040));
        tone(11, 1020.0, std::pow(10.0, -10.0 / 20.0), o); // 1020 Hz: not a sub-multiple of the 8 kHz rate
        p = psd(o, (size_t)fs, o.size(), N);
        const double t1 = bandPow(p, fs, N, 1000, 1040);
        const double image = 10.0 * std::log10(bandPow(p, fs, N, 6960, 7000) / t1);
        const double noise = bandPow(p, fs, N, 300, 3400) - t1;
        const double snr = 10.0 * std::log10(t1 / noise);
        std::printf("12. V1.%d Twelve Bit alias at 11.04 kHz: %+.1f dB re 15 kHz tone (>= -20); Phone Call image at 6.98 kHz %.1f dB (<= -30), "
                    "SNR %.1f dB (30..40)\n", v, alias, image, snr);
        TK_CHECK(alias >= -20.0, "Twelve Bit alias %.1f dB", alias);
        TK_CHECK(image <= -30.0, "Phone Call image %.1f dB", image);
        TK_CHECK(snr >= 30.0 && snr <= 40.0, "Phone Call SNR %.1f dB", snr);
        }
    }

    // ---- 13. ceiling
    if (tk::section("ceiling", kRows + 1)) {
        Host h{c};
        h.valid = true; h.playing = false;
        Buf oL, oR;
        if (tk::mine(kRows)) {
        h.prepare();
        setMixDev(c, 1.f, 12);
        const Buf x = sine(fs, 1000.0, 2.0, 2.0);
        h.run(x, x, oL, oR);
        const double pk = std::max(tk::peakAbs(oL, (size_t)(0.2 * fs)), tk::peakAbs(oR, (size_t)(0.2 * fs)));
        std::printf("13. ceiling: +6 dBFS sine on Phone Speaker -> peak %.4f (<= 0.895)\n", pk);
        TK_CHECK(pk <= 0.895, "ceiling peak %.4f", pk);
        }
        const Stereo& mix10 = metal10();
        double worst = 0, inFrac = 0;
        int worstDev = 0;
        {
            size_t over = 0;
            for (size_t i = 0; i < mix10.L.size(); ++i) over += (std::fabs(mix10.L[i]) > 0.631f) + (std::fabs(mix10.R[i]) > 0.631f);
            inFrac = 100.0 * over / (2.0 * mix10.L.size());
        }
        for (int d = 0; d < kRows; ++d) {
            if (!tk::mine(d)) continue;
            h.prepare();
            setMixDev(c, 1.f, rowD(d), rowV(d));
            h.run(mix10.L, mix10.R, oL, oR);
            size_t over = 0;
            for (size_t i = 0; i < oL.size(); ++i) over += (std::fabs(oL[i]) > 0.631f) + (std::fabs(oR[i]) > 0.631f);
            const double pc = 100.0 * over / (2.0 * oL.size());
            std::printf("    above -4 dBFS: %s %.2f%%, peak %.4f\n", rowName(d).c_str(), pc, std::max(tk::peakAbs(oL), tk::peakAbs(oR)));
            TK_CHECK(std::max(tk::peakAbs(oL), tk::peakAbs(oR)) <= 0.895, "%s peak above the ceiling", rowName(d).c_str());
            if (pc > worst) { worst = pc; worstDev = d; }
        }
        // a loudness-matched device cannot have fewer hot samples than a dense master already has: the limit is
        // max(2 %, the input's own share)
        const double lim = std::max(2.0, inFrac);
        std::printf("    -10 LUFS mix above -4 dBFS: input %.2f %%, worst device %.2f %% (%s, limit %.2f %%)\n", inFrac, worst,
                    rowName(worstDev).c_str(), lim);
        TK_CHECK(worst <= lim, "%s: %.2f %% of samples above -4 dBFS", rowName(worstDev).c_str(), worst);
    }

    // ---- 13b. peaks between the samples: the ceiling works on samples, so the dense, bright devices need room below it
    if (tk::section("true-peak", kRows)) {
        // a release-like mix, and the same with a cymbal wash and a hi-hat, clipped like a loud master: both at -1 dBTP
        Stereo mix[2] = {metal10(), metal10()};
        std::mt19937 rng(11);
        std::uniform_real_distribution<float> u(-1.f, 1.f);
        float lp[2] = {0, 0};
        for (size_t i = 0; i < mix[1].L.size(); ++i) {
            const float e = 0.03f + 0.12f * std::exp(-(float)std::fmod((double)i / fs, 0.25) * 30.f);
            float* x[2] = {&mix[1].L[i], &mix[1].R[i]};
            for (int k = 0; k < 2; ++k) {
                const float w = u(rng);
                lp[k] += (w - lp[k]) * 0.6f;
                *x[k] = 0.95f * std::tanh(*x[k] + e * (w - lp[k]));
            }
        }
        for (Stereo& m : mix) {
            const float g = (float)std::pow(10.0, (-1.0 - std::max(truePeakDb(m.L), truePeakDb(m.R))) / 20.0);
            for (auto& v : m.L) v *= g;
            for (auto& v : m.R) v *= g;
        }
        Host h{c};
        h.valid = true; h.playing = false;
        Buf oL, oR;
        auto peak = [&](const Stereo& m, int d, int v, float amount = 1.f) {
            h.prepare();
            setMixDev(c, amount, d, v);
            h.run(m.L, m.R, oL, oR);
            return std::max(truePeakDb(oL), truePeakDb(oR));
        };
        // the devices with a ceiling of their own (Device::ceilDb) and what they may reach on the normal mix. The list is fixed here: without
        // that ceiling they measure +0.69, +0.46 and -0.62
        struct Limit { int dev; double dbtp; };
        const Limit limits[] = {{9, -0.6}, {15, -0.6}, {16, -1.1}}; // FM Radio, Disco Pump, Handheld Game
        Stereo full = mix[1]; // the bright one with its samples up to 0 dBFS
        const float fg = 1.f / std::max(tk::peakAbs(full.L), tk::peakAbs(full.R));
        for (auto& v : full.L) v *= fg;
        for (auto& v : full.R) v *= fg;
        if (tk::once()) std::printf("13b. peaks between the samples, two mixes at -1 dBTP (%.1f / %.1f LUFS, the second very bright):\n", lufs(mix[0].L, mix[0].R, fs), lufs(mix[1].L, mix[1].R, fs));
        for (int k = 0; k < kRows; ++k) {
            if (!tk::mine(k)) continue;
            const double a = peak(mix[0], rowD(k), rowV(k)), lu = lufs(oL, oR, fs) - lufs(mix[0].L, mix[0].R, fs), b = peak(mix[1], rowD(k), rowV(k));
            std::printf("    %-22s %+.2f / %+.2f dBTP, %+.2f LU\n", rowName(k).c_str(), a, b, lu);
            for (float amount : {0.01f, 0.03f, 0.1f, 0.25f, 1.f}) { // the samples themselves stay below full scale, in both voicings
                peak(full, rowD(k), rowV(k), amount);
                const double sp = std::max(tk::peakAbs(oL), tk::peakAbs(oR));
                TK_CHECK(sp <= 1.0, "%s at MIX %.0f %%: sample peak %.3f", rowName(k).c_str(), 100 * amount, sp);
            }
            if (!rowV(k)) continue; // between the samples the V1.0 rows stay as they were
            TK_CHECK(std::max(a, b) < 0.0, "%s: %.2f / %.2f dBTP", rowName(k).c_str(), a, b);
            for (const Limit& l : limits) {
                if (l.dev != rowD(k)) continue;
                TK_CHECK(a <= l.dbtp, "%s: %.2f dBTP on a normal mix, limit %.1f", rowName(k).c_str(), a, l.dbtp);
                const double a0 = peak(mix[0], rowD(k), 0), b0 = peak(mix[1], rowD(k), 0);
                if (rowD(k) < pat::kNumV10Devices) // no less headroom than the V1.0 voicing has on these two mixes
                    TK_CHECK(a <= a0 && b <= b0, "%s: %.2f / %.2f dBTP, in V1.0 %.2f / %.2f", rowName(k).c_str(), a, b, a0, b0);
                else // a new device has the same ceiling in both rows
                    TK_CHECK(a0 <= l.dbtp, "%s, VOICING V1.0: %.2f dBTP on a normal mix, limit %.1f", rowName(k).c_str(), a0, l.dbtp);
            }
        }
    }

    // ---- 14. stress
    if (tk::section("stress", 4)) {
        const int stressBlocks[] = {1, 7, 64, 4096};
        for (int it = 0; it < 4; ++it) {
            if (!tk::mine(it)) continue;
            const int blk = stressBlocks[it];
            Host h{c};
            h.block = blk;
            h.prepare();
            const double sec = blk == 64 ? 30.0 : 4.0;
            const size_t n = (size_t)(sec * fs);
            std::mt19937 rng(31 + blk);
            std::uniform_real_distribution<double> u(0, 1);
            Buf x(n);
            for (size_t i = 0; i < n; ++i) {
                const int seg = (int)(i / (size_t)(0.5 * fs)) % 3;
                x[i] = seg == 0 ? (float)(u(rng) * 2 - 1) : seg == 1 ? 0.f : ((i / 40) % 2 ? 1.f : -1.f);
            }
            const size_t nanAt = n / 2;
            x[nanAt] = std::nanf("");
            h.onBlock = [&](size_t) {
                if (u(rng) < (blk == 1 ? 0.002 : 0.5)) c->setParam(pMix, (float)u(rng));
                if (u(rng) < (blk == 1 ? 0.0005 : 0.2)) c->setParam(pDevice, (float)u(rng));
                if (u(rng) < 0.02) c->setParam(pVoicing, (float)u(rng));
                h.playing = u(rng) < 0.999 ? h.playing : !h.playing;
            };
            Buf oL, oR;
            h.run(x, x, oL, oR);
            const bool fin = tk::allFinite(oL) && tk::allFinite(oR);
            const double pk = std::max(tk::peakAbs(oL), tk::peakAbs(oR));
            // recovery: the block after the NaN block is finite and the chain produces sound again within 50 ms
            const size_t after = (nanAt / blk + 1) * blk;
            const bool rec = tk::allFinite(slice(oL, after, after + blk));
            std::printf("14. stress block %4d, %.0f s: finite %s, peak %.4f, recovers after NaN %s\n", blk, sec, fin ? "yes" : "NO", pk, rec ? "yes" : "NO");
            TK_CHECK(fin, "stress non-finite (block %d)", blk);
            TK_CHECK(pk <= 1.0, "stress peak %.4f (block %d)", pk, blk);
            TK_CHECK(rec, "no recovery after NaN (block %d)", blk);
        }
    }

    // ---- 15. sample rates
    if (tk::section("rates", 3)) {
        const double rates[] = {44100.0, 96000.0, 192000.0};
        for (int it = 0; it < 3; ++it) {
            if (!tk::mine(it)) continue;
            const double r = rates[it];
            int bad = 0;
            for (int d : {0, 8, 9, 11}) {
                const pat::Device& dv = pat::device(d);
                const Resp rr = measure(c, pat::kNumV10Devices + d, 1.f, r, 4.0);
                const pat::EqAt eq = pat::eqAt(dv, 1.0, r);
                const double off = offsetToModel(rr, dv, eq);
                const double fl = crossing(rr, off, pat::bandDb(dv, eq, dv.lp), dv.lp * 0.5, std::min(dv.lp * 2.0, 0.45 * r));
                const double fh = crossing(rr, off, pat::bandDb(dv, eq, dv.hp), dv.hp * 2.0, dv.hp * 0.5);
                if (std::fabs(fl / dv.lp - 1.0) > 0.12 || std::fabs(fh / dv.hp - 1.0) > 0.12) {
                    ++bad;
                    std::printf("   %s at %.0f: HP %.0f LP %.0f\n", dv.name, r, fh, fl);
                }
            }
            // wow rate (Vinyl)
            Host h{c};
            h.fs = r;
            h.prepare();
            setMixDev(c, 1.f, 6);
            h.valid = true; h.playing = false;
            const Buf x = sine(r, 3150.0, 0.25, 12.0);
            Buf oL, oR;
            h.run(x, x, oL, oR);
            auto f = instFreq(oL, (size_t)r, oL.size(), r, 1000.0);
            for (auto& v : f) v = v / 3150.0 - 1.0;
            const auto sm = movingAvg(f, 125);
            std::vector<double> dec;
            for (size_t i = 0; i < sm.size(); i += 50) dec.push_back(sm[i]);
            const double rate = dominantHz(dec, 20.0, 0.3, 1.0);
            std::printf("15. %.1f kHz: corners off %d/4, Vinyl wow %.3f Hz\n", r / 1000.0, bad, rate);
            TK_CHECK(bad == 0, "corners at %.0f Hz", r);
            TK_CHECK(std::fabs(rate / 0.5556 - 1.0) <= 0.05, "wow rate at %.0f Hz: %.3f", r, rate);
        }
    }

    // ---- 16. determinism
    if (tk::section("determinism", 5)) {
        int diff = 0;
        const int detDevs[] = {3, 6, 7, 8, 14};
        for (int it = 0; it < 5; ++it) {
            if (!tk::mine(it)) continue;
            const int d = detDevs[it];
            Buf a[2], b[2];
            const Buf x = pink(fs, 3.0, -20.0, 77);
            for (int k = 0; k < 2; ++k) {
                std::unique_ptr<PluginCore> c2(createPluginCore());
                Host h{c2.get()};
                h.prepare();
                c2->setParam(pMix, 1.f);
                c2->setParam(pDevice, devV(d));
                h.playing = true;
                h.ppq = 8.0;
                h.run(x, x, k ? b[0] : a[0], k ? b[1] : a[1]);
            }
            if (std::memcmp(a[0].data(), b[0].data(), a[0].size() * 4) || std::memcmp(a[1].data(), b[1].data(), a[1].size() * 4)) ++diff;
        }
        std::printf("16. determinism: %d devices differ between two renders from the same ppq\n", diff);
        TK_CHECK(diff == 0, "renders not repeatable");
    }

    // ---- 17. latency
    if (tk::section("latency")) {
        Host h{c};
        h.prepare();
        setMixDev(c, 1.f, 0);
        h.valid = true; h.playing = false;
        const Buf x = pink(fs, 4.0, -20.0, 5);
        Buf oL, oR;
        h.run(x, x, oL, oR);
        double best = -1e30;
        int lag = 0;
        for (int L = 0; L < (int)(0.005 * fs); ++L) {
            double s = 0;
            for (size_t i = (size_t)fs; i < x.size(); ++i) s += (double)oL[i] * x[i - L];
            if (s > best) { best = s; lag = L; }
        }
        std::printf("17. latencySamples %d; Cassette mean lag %.2f ms (<= 1.2)\n", c->latencySamples(), lag * 1000.0 / fs);
        TK_CHECK(lag * 1000.0 / fs <= 1.2, "Cassette lag %.2f ms", lag * 1000.0 / fs);
    }

    // ---- 18. programs and state
    if (tk::section("state")) {
        int bad = 0;
        for (int p = 0; p < kN; ++p) {
            c->setParam(pMix, 0.3f);
            c->loadProgram(p);
            if (std::fabs(c->param(pDevice) - devV(p)) > 1e-6f || c->param(pMix) != 1.f || c->param(pVoicing) != 1.f || c->currentProgram() != p ||
                std::strcmp(c->programName(p), pat::device(p).name)) ++bad;
        }
        c->setParam(pMix, 0.37f);
        c->setParam(pDevice, devV(9));
        const auto st = c->saveState();
        std::unique_ptr<PluginCore> c2(createPluginCore());
        const bool ok = c2->loadState(st.data(), st.size());
        const bool same = ok && std::fabs(c2->param(pMix) - 0.37f) < 1e-6f && c2->currentProgram() == 9 && c2->param(pVoicing) == 1.f;
        char t0[32], t1[32];
        c->hostText(pMix, 0.37f, t0, sizeof t0);
        c->hostText(pDevice, devV(13), t1, sizeof t1);
        std::printf("18. programs: %d bad; state round-trip %s; host text '%s' / '%s'\n", bad, same ? "ok" : "FAILED", t0, t1);
        TK_CHECK(bad == 0, "program table");
        TK_CHECK(same, "state round-trip");
        TK_CHECK(std::strcmp(t0, "37 %") == 0, "mix host text '%s'", t0);
    }

    // ---- 19. CPU
    if (tk::section("cpu", 1, tk::Exclusive)) {
        double sum = 0, worst = 0;
        int worstDev = 0;
        // tk::benchPercent generates its test signal (3 sin() per sample) inside the timed loop; at MIX 0 the
        // plugin is an exact copy, so that run measures the generator. Limits apply to the net plugin cost.
        double base = 1e9;
        for (int k = 0; k < 3; ++k) {
            Host h0{c};
            h0.prepare();
            setMixDev(c, 0.f, 3);
            base = std::min(base, tk::benchPercent(c, 48000.0, 4.0));
        }
        std::printf("19. CPU (48 kHz stereo, block 256, %% of one core, net of the bench generator %.2f %%):\n   ", base);
        for (int d = 0; d < kN; ++d) {
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d);
            const double p = std::max(0.0, tk::benchPercent(c, 48000.0, 6.0) - base);
            sum += p;
            std::printf(" %s %.2f%s", pat::device(d).shortName, p, d == 7 ? "\n   " : "");
            const double lim = pat::device(d).roomDb != 0 ? 1.8 : 1.2;
            TK_CHECK(p <= lim, "%s CPU %.2f %% (limit %.1f)", pat::device(d).name, p, lim);
            if (p > worst) { worst = p; worstDev = d; }
        }
        Host h{c};
        h.prepare();
        setMixDev(c, 0.f, 3);
        const double zero = std::max(0.0, tk::benchPercent(c, 48000.0, 6.0) - base);
        std::printf("\n    average %.2f %% (<= 0.8), worst %.2f %% (%s), MIX 0 %.3f %%\n", sum / kN, worst, pat::device(worstDev).name, zero);
        TK_CHECK(sum / kN <= 0.8, "average CPU %.2f %%", sum / kN);
        TK_CHECK(worst <= 2.0, "CPU hard limit");
        // twice the sample rate, twice the work
        setMixDev(c, 1.f, 3);
        Host hr{c};
        hr.prepare();
        const double cpu48 = tk::bench(c, 48000.0);
        hr.fs = 96000.0;
        hr.prepare();
        const double cpu96 = tk::bench(c, 96000.0);
        std::printf("    Stretched Tape %.2f %% at 48 kHz, %.2f %% at 96 kHz\n", cpu48, cpu96);
        TK_CHECK(cpu96 <= 2.0 * cpu48 + 0.05, "CPU at 96 kHz %.2f vs %.2f at 48", cpu96, cpu48);
    }

    // ---- 21. demos
    if (tk::section("demos", kN + 4)) {
        std::printf("21. demo renders in %s\n", demoDir.c_str());
        const double sec = 8.0;
        const Buf arp = arpeggio(fs, sec);
        const Stereo hit = metalMix(fs, sec, 3);
        Buf inL((size_t)(sec * fs)), inR(inL.size());
        const size_t half = (size_t)(4.0 * fs);
        for (size_t i = 0; i < inL.size(); ++i) {
            if (i < half) { inL[i] = arp[i]; inR[i] = arp[i]; }
            else { inL[i] = hit.L[i - half]; inR[i] = hit.R[i - half]; }
        }
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d);
            h.playing = true;
            h.onBlock = [&](size_t p) { c->setParam(pMix, p >= half ? 0.f : 1.f); };
            Buf oL, oR;
            h.run(inL, inR, oL, oR);
            char path[400];
            {   // the device half vs the clean input: the level jump the listener hears when Mix slams to 0
                const size_t a0 = (size_t)(0.5 * fs);
                const double dev = lufs(slice(oL, a0, half), slice(oR, a0, half), fs), in = lufs(slice(inL, a0, half), slice(inR, a0, half), fs);
                const double post = lufs(slice(oL, half + (size_t)(0.1 * fs), oL.size()), slice(oR, half + (size_t)(0.1 * fs), oR.size()), fs);
                std::printf("   %02d %-14s arpeggio through the device %+5.2f LU re clean, peak %5.1f dBFS; after the slam %.1f LUFS\n", d,
                            pat::device(d).name, dev - in, db(std::max(tk::peakAbs(oL, 0, half), tk::peakAbs(oR, 0, half))), post);
            }
            std::snprintf(path, sizeof path, "%s/%02d_%s.wav", demoDir.c_str(), d, c->programName(d));
            for (char* q = path + demoDir.size() + 1; *q; ++q) if (*q == ' ') *q = '_';
            TK_CHECK(tk::writeWav(path, oL, oR, fs), "demo %s", path);
        }
        // 8-bar sweeps on 16 s of material (arpeggio over the mix)
        const double ssec = 16.0;
        const bool any = tk::mine(kN) || tk::mine(kN + 1) || tk::mine(kN + 3);
        const Stereo m16 = metalMix(fs, any ? ssec : 0.5, 9);
        const Buf a16 = arpeggio(fs, any ? ssec : 0.5);
        Buf sL(m16.L.size()), sR(m16.R.size());
        for (size_t i = 0; i < sL.size(); ++i) { sL[i] = 0.6f * m16.L[i] + a16[i]; sR[i] = 0.6f * m16.R[i] + a16[i]; }
        auto sweep = [&](int d, const char* name) {
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, d);
            h.playing = true;
            h.onBlock = [&](size_t p) { c->setParam(pMix, (float)std::max(0.0, 1.0 - p / (ssec * fs))); };
            Buf oL, oR;
            h.run(sL, sR, oL, oR);
            TK_CHECK(tk::writeWav((demoDir + "/" + name).c_str(), oL, oR, fs), "demo %s", name);
        };
        if (tk::mine(kN)) sweep(0, "sweep_cassette.wav");
        if (tk::mine(kN + 1)) sweep(3, "sweep_stretch.wav");
        if (tk::mine(kN + 2)) {
            const Stereo m32 = metalMix(fs, 36.0, 4);
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, 0);
            h.playing = true;
            h.onBlock = [&](size_t p) { c->setParam(pDevice, devV(std::min(kN - 1, (int)(p / (2.0 * fs))))); };
            Buf oL, oR;
            h.run(m32.L, m32.R, oL, oR);
            TK_CHECK(tk::writeWav((demoDir + "/switch_tour.wav").c_str(), oL, oR, fs), "switch tour");
        }
        if (tk::mine(kN + 3)) {
            Host h{c};
            h.playing = true;
            h.prepare();
            setMixDev(c, 1.f, 15);
            Buf oL, oR;
            h.run(sL, sR, oL, oR);
            TK_CHECK(tk::writeWav((demoDir + "/pump_120.wav").c_str(), oL, oR, fs), "pump demo");
        }
    }

    // ================================================================ added with v1.1
    // ---- the level depends on what is played now, not on what was played before
    if (tk::section("history", kRows)) {
        std::printf("history: the same bars at the same level, whatever was played before (out - in, LU)\n");
        Stereo loud = metalMix(fs, 9.0);
        scaleTo(loud.L, loud.R, -14.0, fs);
        Buf quiet = arpeggio(fs, 9.0), quiet2 = quiet;
        scaleTo(quiet, quiet2, -28.0, fs);
        const Buf bothL = joined(quiet, loud.L), bothR = joined(quiet, loud.R), gap((size_t)(0.5 * fs), 0.f);
        for (int k = 0; k < kRows; ++k) {
            if (!tk::mine(k)) continue;
            Buf l, r;
            auto fresh = [&](double ppq) {
                Host h{c};
                h.playing = true;
                h.ppq = ppq;
                h.prepare();
                setMixDev(c, 1.f, rowD(k), rowV(k));
                return h;
            };
            // an export that starts at a quiet intro against playback started at the loud part
            Host h = fresh(0.0);
            h.run(bothL, bothR, l, r);
            const double bounced = gainLu(bothL, bothR, l, r, fs, 13.0, 18.0);
            h = fresh(18.0);
            h.run(loud.L, loud.R, l, r);
            const double started = gainLu(loud.L, loud.R, l, r, fs, 4.0, 9.0);
            // the quiet part in a fresh session and after the loud part was played
            h = fresh(0.0);
            h.run(quiet, quiet, l, r);
            const double first = gainLu(quiet, quiet, l, r, fs, 3.0, 9.0);
            auto pause = [&] { h.playing = false; h.run(gap, gap, l, r); h.playing = true; h.ppq = 0.0; };
            pause();
            h.run(loud.L, loud.R, l, r);
            pause();
            h.run(quiet, quiet, l, r);
            const double again = gainLu(quiet, quiet, l, r, fs, 3.0, 9.0);
            std::printf("  %-21s loud part: after the intro %+5.1f, started there %+5.1f | quiet part: first %+5.1f, after a loud one %+5.1f\n",
                        rowName(k).c_str(), bounced, started, first, again);
            const double lim = rowDev(k).fadeDb > 0 ? 3.0 : 1.0; // the AM fade is at another point of its cycle
            TK_CHECK(std::fabs(bounced - started) <= lim, "%s: export and playback differ by %.1f LU", rowName(k).c_str(), bounced - started);
            TK_CHECK(std::fabs(first - again) <= 0.3, "%s: a loud part changes the next playback by %.1f LU", rowName(k).c_str(), again - first);
        }
    }

    // ---- one loud accident is forgotten
    if (tk::section("burst", kN)) {
        Buf q = pink(fs, 14.0, -24.0, 8), q2 = q;
        scaleTo(q, q2, -24.0, fs);
        Buf x = q;
        for (size_t i = 0; i < (size_t)(0.3 * fs); ++i) x[i + (size_t)fs] = (float)(0.7 * std::sin(2 * PI * 200.0 * i / fs));
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            double g[2];
            for (int k = 0; k < 2; ++k) {
                Host h{c};
                h.prepare();
                setMixDev(c, 1.f, d);
                Buf l, r;
                h.run(k ? x : q, k ? x : q, l, r);
                g[k] = gainLu(k ? x : q, k ? x : q, l, r, fs, 8.0, 14.0);
            }
            std::printf("  burst: %-14s 7 s after a -3 dBFS burst %+5.2f LU, without it %+5.2f LU\n", pat::device(d).name, g[1], g[0]);
            TK_CHECK(std::fabs(g[1] - g[0]) <= 1.0, "%s: a burst shifts the level by %.1f LU", pat::device(d).name, g[1] - g[0]);
        }
    }

    // ---- MIX comes in: right level from the first bar
    if (tk::section("entry", kN)) {
        Stereo m = metalMix(fs, 5.0);
        scaleTo(m.L, m.R, -14.0, fs);
        const size_t at = (size_t)(4.0 * fs);
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            double lv[2];
            for (int k = 0; k < 2; ++k) { // always on / switched on at 4 s
                Host h{c};
                h.playing = true;
                h.prepare();
                setMixDev(c, k ? 0.f : 1.f, d);
                h.onBlock = [&](size_t p) { if (k && p >= at) c->setParam(pMix, 1.f); };
                Buf l, r;
                h.run(m.L, m.R, l, r);
                lv[k] = tk::lufs(l, r, fs, at + (size_t)(0.05 * fs), at + (size_t)(0.45 * fs));
            }
            std::printf("  entry: %-14s first 400 ms %+5.2f LU against the device that was on all the time\n", pat::device(d).name, lv[1] - lv[0]);
            TK_CHECK(std::fabs(lv[1] - lv[0]) <= (pat::device(d).fadeDb > 0 ? 4.0 : 2.0), "%s comes in %.1f LU off", pat::device(d).name, lv[1] - lv[0]);
        }
    }

    // ---- MIX goes up from a low or middle setting, where the device has been measured already
    if (tk::section("mix-up", kN)) {
        std::printf("mix-up: MIX at 5 / 10 / 25 / 50 %% (or 100 -> 10 %%) for 6 s, then 100 %%, or a 4 s ramp: first second and 2 s later against 100 %% all along (LU)\n");
        Stereo m[2];
        m[0] = metalMix(fs, 11.0);
        m[1].L = m[1].R = arpeggio(fs, 11.0);
        for (auto& x : m) scaleTo(x.L, x.R, -14.0, fs);
        const double at = 7.0;
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            double worst[2] = {0, 0};
            std::string line;
            for (const Stereo& x : m) {
                double ref[2] = {0, 0};
                for (int k = -1; k < 6; ++k) { // -1 = 100 % all along, 0..3 = held, 4 = ramp, 5 = down and up again
                    const float held[4] = {0.05f, 0.1f, 0.25f, 0.5f};
                    Host h{c};
                    h.playing = true;
                    h.prepare();
                    setMixDev(c, k == 4 ? 0.f : k >= 0 && k < 4 ? held[k] : 1.f, d);
                    h.onBlock = [&](size_t p) {
                        const double t = (double)p / fs;
                        if (k >= 0 && t >= at) c->setParam(pMix, 1.f);
                        else if (k == 4) c->setParam(pMix, (float)std::clamp((t - at + 4.0) / 4.0, 0.0, 1.0));
                        else if (k == 5) c->setParam(pMix, t >= 3.0 ? 0.1f : 1.f);
                    };
                    Buf l, r;
                    h.run(x.L, x.R, l, r);
                    for (int q = 0; q < 2; ++q) {
                        const double v = tk::lufs(l, r, fs, (size_t)((at + 0.05 + 2.0 * q) * fs), (size_t)((at + 1.05 + 2.0 * q) * fs));
                        if (k < 0) { ref[q] = v; continue; }
                        if (std::fabs(v - ref[q]) > std::fabs(worst[q])) worst[q] = v - ref[q];
                        if (q == 0) { char t[16]; std::snprintf(t, sizeof t, " %+.1f", v - ref[q]); line += t; }
                    }
                }
                line += " |";
            }
            std::printf("  mix-up: %-14s%s worst %+.1f, 2 s later %+.1f\n", pat::device(d).name, line.c_str(), worst[0], worst[1]);
            TK_CHECK(std::fabs(worst[0]) <= 3.0, "%s: MIX going up is %.1f LU off", pat::device(d).name, worst[0]);
            TK_CHECK(std::fabs(worst[1]) <= 1.2, "%s: 2 s after MIX went up still %.1f LU off", pat::device(d).name, worst[1]);
        }
    }

    // ---- a loud part is there from its first hit, and one loud hit in a quiet part does not pump the rest up
    if (tk::section("first-hits", kRows)) {
        std::printf("first-hits: a part 14 dB louder, first 400 ms against the same bars when the part was playing already (LU); the quiet part after one hit of 120 ms\n");
        Buf q = arpeggio(fs, 6.0), q2 = q;
        scaleTo(q, q2, -28.0, fs);
        Stereo loud = metalMix(fs, 5.0);
        scaleTo(loud.L, loud.R, -14.0, fs);
        const Buf xL = joined(q, loud.L), xR = joined(q, loud.R), yL = joined(loud.L, loud.L), yR = joined(loud.R, loud.R);
        Buf hit = q;
        for (size_t i = 0; i < (size_t)(0.12 * fs); ++i) { // the same hit as a loud note, faded at both ends
            const double w = std::min({1.0, (double)i / 240.0, ((0.12 * fs) - (double)i) / 240.0});
            hit[i + (size_t)(3.0 * fs)] += (float)(w * 0.35 * std::sin(2 * PI * 220.0 * (double)i / fs));
        }
        for (int k = 0; k < kRows; ++k) {
            if (!tk::mine(k)) continue;
            auto run = [&](const Buf& l, const Buf& r, Buf& oL, Buf& oR) {
                Host h{c};
                h.playing = true;
                h.prepare();
                setMixDev(c, 1.f, rowD(k), rowV(k));
                h.run(l, r, oL, oR);
            };
            Buf oL, oR, pL, pR;
            run(xL, xR, oL, oR);
            run(yL, yR, pL, pR);
            const size_t a = (size_t)(6.0 * fs), a2 = loud.L.size(), len = (size_t)(0.4 * fs);
            const double first = tk::lufs(oL, oR, fs, a, a + len) - tk::lufs(pL, pR, fs, a2, a2 + len);
            run(hit, hit, oL, oR);
            run(q, q, pL, pR);
            double swell = -99;
            for (double t = 3.4; t < 4.5; t += 0.25)
                swell = std::max(swell, tk::lufs(oL, oR, fs, (size_t)(t * fs), (size_t)((t + 0.5) * fs)) - tk::lufs(pL, pR, fs, (size_t)(t * fs), (size_t)((t + 0.5) * fs)));
            std::printf("  first-hits: %-21s %+5.1f | after one hit %+5.1f\n", rowName(k).c_str(), first, swell);
            // (Shellac has no compressor: it lets another share of the arpeggio through than of the mix, which takes a second to measure)
            TK_CHECK(first >= (rowD(k) == 7 ? -4.0 : -2.5) && first <= 2.5, "%s: a loud part comes in %.1f LU off", rowName(k).c_str(), first);
            if (rowDev(k).hallSec <= 0) TK_CHECK(swell <= 2.0, "%s: the music swells by %.1f LU after one hit", rowName(k).c_str(), swell);
        }
    }

    // ---- a breakdown keeps the hiss of its song
    if (tk::section("hiss-hold", kRows)) {
        const Buf pk = pink(fs, 16.0, -18.0, 12);
        Buf x = pk, y = pk;
        scaleTo(x, y, -14.0, fs);
        for (size_t i = (size_t)(8.0 * fs); i < x.size(); ++i) x[i] *= 0.25f; // 12 dB quieter for 8 s
        const double gaps[2] = {7.7, 15.7};
        for (double g : gaps) for (size_t i = (size_t)(g * fs); i < (size_t)((g + 0.3) * fs); ++i) x[i] = 0.f;
        for (int k = 0; k < kRows; ++k) {
            if (!tk::mine(k) || rowDev(k).hissDb >= 0 || rowDev(k).roomDb != 0) continue;
            Host h{c};
            h.playing = true;
            h.prepare();
            setMixDev(c, 1.f, rowD(k), rowV(k));
            Buf l, r;
            h.run(x, x, l, r);
            double bed[2];
            for (int q = 0; q < 2; ++q) { // (the median does not see crackle)
                std::vector<double> v;
                for (size_t i = (size_t)((gaps[q] + 0.15) * fs); i < (size_t)((gaps[q] + 0.28) * fs); ++i) v.push_back(std::fabs(l[i]));
                bed[q] = db(percentile(v, 0.5));
            }
            std::printf("  hiss-hold: %-21s median %.1f dBFS in the loud part, %.1f after 8 s of a part 12 dB quieter\n", rowName(k).c_str(), bed[0], bed[1]);
            TK_CHECK(bed[1] - bed[0] >= (rowDev(k).crackleRate > 0 ? -9.0 : -5.0), "%s: the hiss sinks by %.1f dB in a quiet passage", rowName(k).c_str(), bed[0] - bed[1]);
        }
    }

    // ---- 1 % is nearly clean, also on a loud master
    if (tk::section("low-mix")) {
        const Stereo& mix10 = metal10();
        for (int d : {0, 6, 13}) {
            Host h{c};
            Buf l, r, a, b;
            h.prepare();
            setMixDev(c, 0.01f, d);
            const Buf x = sine(fs, 1000.0, 0.95, 3.0);
            h.run(x, x, l, r);
            const double h3 = tk::toneDb(l, (size_t)(2 * fs), 3000.0, fs) - tk::toneDb(l, (size_t)(2 * fs), 1000.0, fs);
            // what the level does to the mix: the same bars 26 dB lower, scaled back
            h.prepare();
            h.run(mix10.L, mix10.R, a, r);
            Buf lowL = mix10.L, lowR = mix10.R;
            for (auto& v : lowL) v *= 0.05f;
            for (auto& v : lowR) v *= 0.05f;
            h.prepare();
            h.run(lowL, lowR, b, r);
            double xy = 0, xx = 0, yy = 0;
            for (size_t i = (size_t)(4 * fs); i < a.size(); ++i) { xy += (double)a[i] * b[i]; xx += (double)b[i] * b[i]; yy += (double)a[i] * a[i]; }
            const double nl = 10.0 * std::log10((yy - xy * xy / xx) / yy + 1e-12);
            std::printf("  low-mix: %-10s MIX 1 %%: 3rd harmonic of a -0.4 dBFS tone %.1f dBc (<= -50), distortion of the -10 LUFS mix %.1f dB (<= -45), peak %.3f\n",
                        pat::device(d).name, h3, nl, tk::peakAbs(a));
            TK_CHECK(h3 <= -50.0, "%s at MIX 1 %%: H3 %.1f dBc", pat::device(d).name, h3);
            TK_CHECK(nl <= -45.0, "%s at MIX 1 %%: %.1f dB of distortion", pat::device(d).name, nl);
            TK_CHECK(tk::peakAbs(a) <= 1.0, "%s at MIX 1 %%: peak %.3f above full scale", pat::device(d).name, tk::peakAbs(a));
        }
    }

    // ---- the converters sound the same at every sample rate
    if (tk::section("clock", 3)) {
        const int devs[] = {11, 13, 16};
        for (int it = 0; it < 3; ++it) {
            if (!tk::mine(it)) continue;
            const int d = devs[it];
            double lo = 1e9, hi = -1e9;
            std::printf("  clock: %-14s SNR", pat::device(d).name);
            for (double r : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
                Host h{c};
                h.fs = r;
                h.prepare();
                setMixDev(c, 1.f, d);
                const double ft = d == 13 ? 3000.0 : 1020.0, top = d == 13 ? 12000.0 : 3400.0;
                const Buf x = sine(r, ft, 0.316, 5.0);
                Buf l, rr;
                h.run(x, x, l, rr);
                const int N = r > 100000.0 ? 262144 : 65536;
                const auto p = psd(l, (size_t)(1.5 * r), l.size(), N);
                double sig = 0;
                for (int k = 1; k * ft < top; ++k) sig += bandPow(p, r, N, k * ft - 8.0, k * ft + 8.0);
                const double snr = 10.0 * std::log10(sig / (bandPow(p, r, N, 200.0, top) - sig));
                std::printf(" %.1f", snr);
                lo = std::min(lo, snr);
                hi = std::max(hi, snr);
            }
            std::printf(" dB at 44.1 .. 192 kHz\n");
            TK_CHECK(hi - lo <= 3.0, "%s: the grit changes by %.1f dB with the sample rate", pat::device(d).name, hi - lo);
            if (d == 11) TK_CHECK(lo >= 36.0, "Phone Call SNR %.1f dB", lo);
        }
    }

    // ---- one broken input sample: sound and level are back
    if (tk::section("bad-input", kN)) {
        Stereo m = metalMix(fs, 8.0);
        scaleTo(m.L, m.R, -14.0, fs);
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            double ref = 0, worst = 0;
            for (float bad : {0.f, 1e6f, 1e20f, FLT_MAX, -FLT_MAX, INFINITY, NAN}) {
                Buf iL = m.L, iR = m.R, l, r;
                if (bad != 0.f) iL[(size_t)(2.0 * fs) + 5] = iR[(size_t)(2.0 * fs) + 6] = bad;
                Host h{c};
                h.prepare();
                setMixDev(c, 1.f, d);
                h.run(iL, iR, l, r);
                TK_CHECK(tk::allFinite(l) && tk::allFinite(r) && tk::peakAbs(l) <= 1.0, "%s: bad output after %g", pat::device(d).name, bad);
                const double v = tk::lufs(l, r, fs, (size_t)(5 * fs));
                if (bad == 0.f) ref = v;
                worst = std::max(worst, std::fabs(v - ref));
            }
            std::printf("  bad-input: %-14s level 3-6 s after one huge / non-finite sample: off by at most %.2f LU\n", pat::device(d).name, worst);
            TK_CHECK(worst <= 0.7, "%s: level off by %.1f LU after a bad sample", pat::device(d).name, worst);
        }
    }

    // ---- the host's block size changes nothing
    if (tk::section("blocks", 7)) {
        const int devs[] = {0, 3, 6, 8, 14, 15, 17};
        Stereo m = metalMix(fs, 4.0);
        for (int it = 0; it < 7; ++it) {
            if (!tk::mine(it)) continue;
            Buf ref, rr;
            double worst = -300;
            for (int blk : {256, 1, 7, 100, 4096}) {
                Host h{c};
                h.block = blk;
                h.playing = true;
                h.ppq = 3.0;
                h.prepare();
                setMixDev(c, 0.8f, devs[it]);
                Buf l;
                h.run(m.L, m.R, l, rr);
                if (blk == 256) { ref = l; continue; }
                double s = 0, dd = 0;
                for (size_t i = 0; i < l.size(); ++i) { s += (double)ref[i] * ref[i]; dd += ((double)l[i] - ref[i]) * ((double)l[i] - ref[i]); }
                worst = std::max(worst, 10.0 * std::log10(dd / s + 1e-30));
            }
            std::printf("  blocks: %-14s blocks of 1, 7, 100, 4096 against 256: difference %.0f dB\n", pat::device(devs[it]).name, worst);
            TK_CHECK(worst <= -80.0, "%s: block size changes the sound (%.0f dB)", pat::device(devs[it]).name, worst);
        }
        // a device switch lands at the same time
        if (tk::once()) {
            const Buf x = pink(fs, 1.0, -20.0, 2);
            const size_t at = 4096 * 6;
            double lo = 1e9, hi = -1e9;
            for (int blk : {64, 256, 1024, 2048, 4096}) {
                Buf o[2], rr;
                for (int k = 0; k < 2; ++k) {
                    Host h{c};
                    h.block = blk;
                    h.prepare();
                    setMixDev(c, 1.f, 9);
                    h.onBlock = [&](size_t p) { if (k && p >= at) c->setParam(pDevice, devV(12)); };
                    h.run(x, x, o[k], rr);
                }
                size_t i = 0;
                while (i < x.size() && std::fabs(o[0][i] - o[1][i]) < 1e-6f) ++i;
                const double ms = ((double)i - (double)at) * 1000.0 / fs;
                lo = std::min(lo, ms);
                hi = std::max(hi, ms);
            }
            std::printf("  blocks: a device switch is heard %.1f .. %.1f ms after it was made (blocks of 64 .. 4096)\n", lo, hi);
            TK_CHECK(lo >= 0.0 && hi <= 12.0, "device switch after %.1f ms", hi);
        }
    }

    // ---- device switch at a low MIX: no bump
    if (tk::section("low-switch")) {
        const int pairs[][2] = {{13, 15}, {0, 2}, {8, 9}};
        for (float mx : {0.02f, 0.1f}) {
            for (auto& pr : pairs) {
                Host h{c};
                h.prepare();
                setMixDev(c, mx, pr[0]);
                const Buf x = sine(fs, 200.0, 0.2, 3.0);
                const size_t at = (size_t)(2.0 * fs);
                h.onBlock = [&](size_t p) { if (p >= at) c->setParam(pDevice, devV(pr[1])); };
                Buf l, r;
                h.run(x, x, l, r);
                const auto ev = envDb(l, (size_t)fs, l.size(), (size_t)(0.010 * fs));
                const double before = percentile(std::vector<double>(ev.begin(), ev.begin() + 90), 0.5);
                const double after = percentile(std::vector<double>(ev.begin() + 150, ev.end()), 0.5);
                double top = -99;
                for (size_t i = 95; i < 120; ++i) top = std::max(top, ev[i] - std::max(before, after));
                std::printf("  low-switch: MIX %.0f %% %s -> %s: %+.2f dB over the louder one\n", 100 * mx, pat::device(pr[0]).name, pat::device(pr[1]).name, top);
                TK_CHECK(top <= 0.5, "switch at MIX %.0f %% bumps by %.2f dB", 100 * mx, top);
            }
        }
    }

    // ---- small ones: gain reduction display, tail, hiss
    if (tk::section("small")) {
        {
            const Buf x = arpeggio(fs, 3.0);
            Host h{c};
            h.prepare();
            setMixDev(c, 1.f, 8);
            Buf l, r;
            h.run(x, x, l, r);
            c->setParam(pDevice, devV(6));
            h.run(x, x, l, r);
            const float gr = e->gui.gr.load();
            std::printf("  small: Vinyl after AM Radio shows %.2f dB gain reduction\n", gr);
            TK_CHECK(std::fabs(gr) < 0.01f, "Vinyl has no dynamics but shows %.2f dB", gr);
        }
        for (int d : {0, 10, 17}) {
            Buf x = pink(fs, 6.0, -14.0, 9);
            for (size_t i = (size_t)fs; i < x.size(); ++i) x[i] = 0.f;
            Host h{c};
            h.playing = false; // no beds
            h.prepare();
            setMixDev(c, 1.f, d);
            Buf l, r;
            h.run(x, x, l, r);
            const double pk = tk::rmsDb(l, (size_t)(0.5 * fs), (size_t)fs);
            size_t last = (size_t)fs;
            for (size_t i = (size_t)fs; i + 480 < l.size(); i += 480) if (tk::rmsDb(l, i, i + 480) > pk - 60.0) last = i + 480;
            std::printf("  small: %-12s rings %.2f s to -60 dB, tail told to the host %.2f s\n", pat::device(d).name, last / fs - 1.0, c->tailSamples() / fs);
            TK_CHECK(c->tailSamples() >= (int)(last - (size_t)fs), "%s: tail reported too short", pat::device(d).name);
        }
        {
            // the hiss of an intro stays when the quiet guitar comes in after silence, and follows it slowly
            Buf a = arpeggio(fs, 10.0), a2 = a;
            scaleTo(a, a2, -30.0, fs);
            const Buf x = joined(Buf((size_t)(3 * fs), 0.f), a);
            Host h{c};
            h.playing = true;
            h.prepare();
            setMixDev(c, 1.f, 0);
            float at05 = 0, end = 0;
            h.onBlock = [&](size_t p) { if (p <= (size_t)(3.5 * fs)) at05 = e->tracker().noiseDb(); end = e->tracker().noiseDb(); };
            Buf l, r;
            h.run(x, x, l, r);
            std::printf("  small: noise beds %.1f dB half a second after a -30 LUFS part starts (>= -4), %.1f dB at the end (<= -11)\n", at05, end);
            TK_CHECK(at05 >= -4.f, "hiss ducks by %.1f dB when the guitar comes in", at05);
            TK_CHECK(end <= -11.f, "hiss does not follow a quiet part (%.1f dB)", end);
        }
    }

    // ---- the calibration table still fits the devices (levels off by more: measure it again, see kSeeds)
    if (tk::section("calibration", kRows)) {
        Stereo mats[3];
        mats[0] = metalMix(fs, 6.0);
        mats[1].L = mats[1].R = pink(fs, 6.0, -18.0, 4);
        mats[2].L = mats[2].R = arpeggio(fs, 6.0);
        for (auto& m : mats) scaleTo(m.L, m.R, -14.0, fs);
        for (int k = 0; k < kRows; ++k) {
            if (!tk::mine(k)) continue;
            double b[3], mean = 0;
            for (int q = 0; q < 3; ++q) {
                Host h{c};
                h.prepare();
                setMixDev(c, 1.f, rowD(k), rowV(k));
                Buf l, r;
                h.run(mats[q].L, mats[q].R, l, r);
                b[q] = e->current().biasDb();
                mean += b[q] / 3.0;
            }
            std::printf("  calibration: %-21s measured part of the level match: mix %+.1f, pink %+.1f, arpeggio %+.1f dB\n", rowName(k).c_str(), b[0], b[1], b[2]);
            TK_CHECK(std::fabs(mean) <= 1.8, "%s: calibration off by %.1f dB", rowName(k).c_str(), mean);
        }
    }

    // ---- V1.1 taste that the descriptions promise: Twelve Bit keeps the punch of v1.0, AM Radio is not the quiet one
    if (tk::section("promises")) {
        Stereo m = metalMix(fs, 8.0);
        scaleTo(m.L, m.R, -14.0, fs);
        auto run = [&](int d, int v, Buf& l, Buf& r) {
            Host h{c};
            h.playing = true;
            h.prepare();
            setMixDev(c, 1.f, d, v);
            h.run(m.L, m.R, l, r);
        };
        const size_t a = (size_t)(2 * fs);
        double crest[2];
        Buf l, r;
        for (int v = 0; v < 2; ++v) { run(13, v, l, r); const Buf t = slice(l, a, l.size()); crest[v] = db(tk::peakAbs(t)) - tk::rmsDb(t, 0, t.size()); }
        run(8, 1, l, r);
        const double am = gainLu(m.L, m.R, l, r, fs, 2.0, 8.0);
        std::printf("  promises: Twelve Bit crest %.1f dB in V1.0, %.1f dB in V1.1; AM Radio V1.1 %+.1f LU\n", crest[0], crest[1], am);
        TK_CHECK(crest[1] >= crest[0] - 0.6, "Twelve Bit V1.1 loses %.1f dB of punch", crest[0] - crest[1]);
        TK_CHECK(std::fabs(am) <= 1.3, "AM Radio V1.1 is %+.1f LU off", am);
    }

    // ---- V1.0 / V1.1: different enough to be worth it, clickless to change
    if (tk::section("voicing", kN)) {
        const Stereo& mix10 = metal10();
        for (int d = 0; d < kN; ++d) {
            if (!tk::mine(d)) continue;
            const int N = 8192;
            std::vector<double> sp[2];
            for (int v = 0; v < 2; ++v) {
                Host h{c};
                h.prepare();
                setMixDev(c, 1.f, d, v);
                TK_CHECK(e->current().bypassed(), "voicing test");
                Buf l, r;
                h.run(mix10.L, mix10.R, l, r);
                TK_CHECK(e->current().loadedRow() == v * kN + d, "voicing %d of device %d not loaded", v, d);
                const auto p = psd(l, (size_t)(2 * fs), l.size(), N);
                for (double f = 63.0; f < 12000.0; f *= 1.26) sp[v].push_back(10.0 * std::log10(bandPow(p, fs, N, f / 1.122, f * 1.122) + 1e-6));
            }
            double m = 0, lm = 0;
            for (size_t i = 0; i < sp[0].size(); ++i) m += (sp[1][i] - sp[0][i]) / sp[0].size();
            for (size_t i = 0; i < sp[0].size(); ++i) lm += std::fabs(sp[1][i] - sp[0][i] - m) / sp[0].size();
            // change it while a tone plays
            Host h{c};
            h.block = 64;
            h.playing = false;
            h.prepare();
            setMixDev(c, 1.f, d, 0);
            const Buf x = sine(fs, 220.0, 0.3, 4.0);
            h.onBlock = [&](size_t p) { c->setParam(pVoicing, (p / (size_t)(0.7 * fs)) % 2 ? 1.f : 0.f); };
            Buf l, r;
            h.run(x, x, l, r);
            // its own steps, without a change (the 4-bit device moves in steps anyway)
            h.onBlock = nullptr;
            h.prepare();
            setMixDev(c, 1.f, d, 1);
            Buf l1;
            h.run(x, x, l1, r);
            const double step = tk::maxStep(l, (size_t)(0.1 * fs)), in = std::max(tk::maxStep(x), tk::maxStep(l1, (size_t)(0.1 * fs)));
            std::printf("  voicing: %-14s V1.1 against V1.0: %.2f dB average change per third-octave band; largest step while changing %.3f (without %.3f)\n",
                        pat::device(d).name, lm, step, in);
            if (d < pat::kNumV10Devices) TK_CHECK(lm >= 0.3, "%s: V1.1 hardly differs (%.2f dB)", pat::device(d).name, lm);
            else TK_CHECK(lm < 1e-6, "%s has only one voicing", pat::device(d).name);
            TK_CHECK(step <= 2 * in + 0.02, "%s: changing the voicing clicks (%.3f)", pat::device(d).name, step);
        }
    }

    // ---- sessions and automation written by v1.0
    if (tk::section("old-sessions")) {
        // states saved by the original v1.0.0 build (2 parameters), devices 0..15, MIX 100 / 35 / 0 / 80 % in turn
        const char* const states[16] = {
            "5453564c0100000002000000050000000000803f00000000", // Cassette, MIX 100
            "5453564c0100000002000000000000003333b33e8988883d", // Pocket Player, MIX 35
            "5453564c010000000200000000000000000000008988083e", // Car Cassette, MIX 0
            "5453564c010000000200000008000000cdcc4c3fcdcc4c3e", // Stretched Tape, MIX 80
            "5453564c0100000002000000000000000000803f8988883e", // Video Tape, MIX 100
            "5453564c0100000002000000000000003333b33eabaaaa3e", // Memo Recorder, MIX 35
            "5453564c01000000020000000b00000000000000cdcccc3e", // Vinyl, MIX 0
            "5453564c010000000200000000000000cdcc4c3fefeeee3e", // Shellac 78, MIX 80
            "5453564c0100000002000000000000000000803f8988083f", // AM Radio, MIX 100
            "5453564c01000000020000000e0000003333b33e9a99193f", // FM Radio, MIX 35
            "5453564c01000000020000000000000000000000abaa2a3f", // Next Room, MIX 0
            "5453564c010000000200000000000000cdcc4c3fbcbb3b3f", // Phone Call, MIX 80
            "5453564c0100000002000000010000000000803fcdcc4c3f", // Phone Speaker, MIX 100
            "5453564c0100000002000000000000003333b33ededd5d3f", // Twelve Bit, MIX 35
            "5453564c01000000020000000000000000000000efee6e3f", // Dusty Loop, MIX 0
            "5453564c010000000200000004000000cdcc4c3f0000803f", // Disco Pump, MIX 80
        };
        const float mixes[4] = {1.f, 0.35f, 0.f, 0.8f};
        int bad = 0;
        for (int d = 0; d < 16; ++d) {
            uint8_t raw[24];
            for (int i = 0; i < 24; ++i) { unsigned b = 0; std::sscanf(states[d] + 2 * i, "%2x", &b); raw[i] = (uint8_t)b; }
            std::unique_ptr<PluginCore> c2(createPluginCore());
            const bool ok = c2->loadState(raw, sizeof raw);
            if (!ok || c2->currentProgram() != d || std::fabs(c2->param(pMix) - mixes[d % 4]) > 1e-6f || c2->param(pVoicing) != 0.f) {
                ++bad;
                std::printf("   state %d: ok %d, device %d, MIX %.3f, voicing %.0f\n", d, (int)ok, c2->currentProgram(), c2->param(pMix), c2->param(pVoicing));
            }
            // saved again by this version and loaded: still V1.0
            const auto st = c2->saveState();
            std::unique_ptr<PluginCore> c3(createPluginCore());
            c3->loadState(st.data(), st.size());
            if (c3->currentProgram() != d || c3->param(pVoicing) != 0.f || c3->param(pMix) != c2->param(pMix)) ++bad;
        }
        // the host picks a program in an old session: the device of that number, still as in v1.0
        {
            std::unique_ptr<PluginCore> c2(createPluginCore());
            TK_CHECK(c2->param(pVoicing) == 1.f, "a new instance starts with V1.0");
            c2->setParam(pVoicing, 0.f);
            for (int p = 0; p < kN; ++p) {
                c2->loadProgram(p);
                if (c2->param(pVoicing) != 0.f || c2->currentProgram() != p || c2->param(pMix) != 1.f) ++bad;
            }
        }
        // automation points are the v1.0 steps; between them everything but the two narrow new windows is as before
        for (int k = 0; k < 16; ++k) {
            c->setParam(pDevice, (float)k / 15.f);
            if (c->currentProgram() != k || pat::deviceIndex((float)k / 15.f) != k) ++bad;
            if (std::strcmp(pat::device(k, 0).name, pat::device(k, 1).name)) ++bad;
        }
        // what people fix by hand or with a controller: whole percents and MIDI CC values
        int fixedBad = 0;
        for (int n : {100, 127}) for (int k = 0; k <= n; ++k) {
            const float v = (float)((double)k / n);
            c->setParam(pDevice, v);
            if (c->currentProgram() != (int)(v * 15.f + 0.5f)) { ++fixedBad; std::printf("   %d/%d selects %d\n", k, n, c->currentProgram()); }
        }
        TK_CHECK(fixedBad == 0, "%d percent or CC values select another device than in v1.0", fixedBad);
        int moved = 0;
        for (int i = 0; i <= 6000; ++i) {
            const float v = i / 6000.f;
            const int d = pat::deviceIndex(v);
            if (d != (int)(v * 15.f + 0.5f)) { ++moved; if (d != 16 && d != 17) ++bad; }
        }
        std::printf("  old-sessions: 16 v1.0 states and 16 automation steps, %d wrong; %.1f %% of the Device range (none of it a v1.0 step) is new\n", bad, moved / 60.0);
        TK_CHECK(bad == 0, "%d v1.0 states or steps load differently", bad);
        TK_CHECK(moved <= 75, "the new devices take %.1f %% of the range", moved / 60.0);
    }

    // ---- 20. GUI
    if (tk::section("gui")) {
        Host h{c};
        h.prepare();
        setMixDev(c, 1.f, 0);
        h.playing = true;
        const Buf x = arpeggio(fs, 1.0);
        Buf oL, oR;
        h.run(x, x, oL, oR);
        auto variant = [&](const char* suffix) {
            std::string s = shot;
            const size_t dot = s.rfind(".bmp");
            return (dot == std::string::npos ? s : s.substr(0, dot)) + suffix;
        };
        TK_CHECK(tk::screenshot(c, shot), "screenshot failed");
        TK_CHECK(tk::screenshot(c, variant("_tooltip.bmp").c_str(), 330, 175), "tooltip screenshot failed");
        TK_CHECK(tk::screenshot(c, variant("_legend_tooltip.bmp").c_str(), 110, 146), "legend tooltip screenshot failed");
        TK_CHECK(tk::screenshot(c, variant("_rotary_hover.bmp").c_str(), 50, 182, false), "rotary hover screenshot failed");
        setMixDev(c, 0.4f, 8);
        h.run(x, x, oL, oR);
        TK_CHECK(tk::screenshot(c, variant("_radio.bmp").c_str()), "radio screenshot failed");
        for (int d : {6, 10, 11, 12, 13, 16, 17}) {
            setMixDev(c, 1.f, d);
            h.run(x, x, oL, oR);
            char sfx[32];
            std::snprintf(sfx, sizeof sfx, "_dev%02d.bmp", d);
            TK_CHECK(tk::screenshot(c, variant(sfx).c_str()), "device screenshot failed");
        }
        setMixDev(c, 1.f, 0);
        TK_CHECK(tk::knobsWithoutHelp(c) == 0, "%d params without help text", tk::knobsWithoutHelp(c));
        // the check wants a knob for each of the first ten parameters. Voicing has none on purpose
        // (the panel is Device + MIX only), so exactly that one line is expected.
        const int problems = tk::checkKnobLayout(c);
        TK_CHECK(problems == 1, "%d knob layout problems, expected only the missing Voicing knob (see above)", problems);
        std::printf("20. GUI: layout + help checked, screenshots written next to %s\n", shot);
    }

    // ---- the window: what the mouse does, and that every picture runs clean and cheap
    if (tk::section("window")) {
        std::unique_ptr<PluginCore> own(createPluginCore());
        PluginCore* w = own.get();
        struct Link : HostLink {
            int open = 0, begins = 0, bad = 0;
            void beginEdit(int) override { ++begins; if (++open != 1) ++bad; }
            void performEdit(int, float) override { if (open != 1) ++bad; }
            void endEdit(int) override { if (--open != 0) ++bad; }
        } link;
        w->host = &link;
        Host h{w};
        h.prepare();
        h.playing = true;
        setMixDev(w, 0.4f, 0);
        std::unique_ptr<gui::Editor> e(w->createEditor());
        auto frame = [&] { e->simulateTicks(1); return e->renderFrame(); };
        frame();

        // one wheel notch = one device, up through all of them in the order of the parameter values, and back
        e->simulateMove(50, 182);
        frame();
        int n = 0, wrong = 0;
        float last = w->param(pDevice);
        for (; n < 40; ++n) {
            e->simulateWheel(50, 182, 1.f);
            frame();
            const float v = w->param(pDevice);
            if (v == last) break;
            if (v < last || v != devV(pat::deviceIndex(v))) ++wrong;
            last = v;
        }
        TK_CHECK(n == kN - 1 && !wrong && w->currentProgram() == 15, "the wheel needs %d notches for %d devices, %d steps wrong", n, kN, wrong);
        for (int k = 0; k < kN - 1; ++k) { e->simulateWheel(50, 182, -1.f); frame(); }
        TK_CHECK(w->currentProgram() == 0, "wheel back ends at device %d", w->currentProgram());
        e->simulateWheel(50, 182, 3.f);
        frame();
        TK_CHECK(w->currentProgram() == 3, "3 notches at once give device %d", w->currentProgram());
        e->undo();
        TK_CHECK(w->currentProgram() == 0, "undo of the wheel gives device %d", w->currentProgram());
        e->redo();
        TK_CHECK(w->currentProgram() == 3, "redo of the wheel gives device %d", w->currentProgram());
        frame();
        // the host moves the parameter while the mouse rests on the rotary: the window must not answer
        const int begun = link.begins;
        for (int k = 0; k <= pat::kDeviceSteps; ++k) {
            w->setParam(pDevice, (float)k / (float)pat::kDeviceSteps);
            frame();
            if (std::lround(w->param(pDevice) * (float)pat::kDeviceSteps) != k) ++wrong;
        }
        TK_CHECK(link.begins == begun && !wrong, "automation is changed by the window under a resting mouse");

        // a drag reaches every device, each one with about the same travel
        w->setParam(pDevice, 0.f);
        frame();
        e->simulatePress(50, 182);
        int seen[kN] = {}, most = 0, kinds = 0;
        for (int y = 182; y > 182 - 140; --y) { e->simulateMove(50, y); if (y % 3 == 0) frame(); ++seen[w->currentProgram()]; }
        e->simulateRelease();
        for (int d = 0; d < kN; ++d) { kinds += seen[d] > 0; if (d != 0 && d != 15) most = std::max(most, seen[d]); }
        TK_CHECK(kinds == kN && most <= 9 && w->currentProgram() == 15, "drag: %d devices, up to %d px each, ends at %d", kinds, most, w->currentProgram());

        // list, captions, voicing, title cassette
        e->simulateMove(395, 200);
        e->simulateTicks(60);
        e->renderFrame();
        TK_CHECK(std::fabs(w->param(pMix) - 0.4f) < 1e-6f, "choosing devices moved Mix to %.2f", w->param(pMix));
        auto click = [&](int x, int y) { e->simulatePress(x, y); e->simulateRelease(); frame(); };
        click(160, 240);
        TK_CHECK(w->currentProgram() == 17, "a click on ARENA gives device %d", w->currentProgram());
        click(228, 204);
        TK_CHECK(w->currentProgram() == 16, "a click on HANDHELD gives device %d", w->currentProgram());
        click(275, 208);
        TK_CHECK(w->param(pMix) == 0.f, "CLEAN sets Mix to %.2f", w->param(pMix));
        click(364, 208);
        TK_CHECK(w->param(pMix) == 1.f, "FULL sets Mix to %.2f", w->param(pMix));
        click(300, 72);
        TK_CHECK(w->param(pVoicing) == 1.f, "a single click on the voicing line changes the sound");
        for (float want : {0.f, 1.f}) {
            click(300, 72);
            e->simulatePress(300, 72, 0, true);
            e->simulateRelease();
            frame();
            TK_CHECK(w->param(pVoicing) == want, "a double-click on the voicing line gives %.0f", w->param(pVoicing));
        }
        click(110, 24);
        TK_CHECK(link.bad == 0 && link.open == 0, "%d edits outside a gesture", link.bad);

        // every picture with real sound: no allocation, bounded cost; Mix moving (the case is painted again each frame)
        const Buf x = arpeggio(fs, 1.0);
        Buf oL, oR;
        long long allocs = 0;
        double worst = 0, sum = 0;
        int frames = 0, worstDev = 0;
        for (int d = 0; d < kN; ++d) {
            setMixDev(w, 1.f, d);
            h.run(x, x, oL, oR);
            frame();
            frame();
            double best = 1e9, all = 0;
            for (int k = 0; k < 24; ++k) {
                const Buf part(x.begin() + 1600 * k, x.begin() + 1600 * (k + 1));
                w->setParam(pMix, 1.f - (float)(k % 8) * 0.04f);
                h.run(part, part, oL, oR);
                tk::AllocGuard guard;
                const auto t0 = std::chrono::steady_clock::now();
                e->simulateTicks(1);
                e->renderFrame();
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                allocs += guard.count();
                best = std::min(best, ms);
                all += ms;
                ++frames;
            }
            sum += all;
            if (best > worst) { worst = best; worstDev = d; }
        }
        std::printf("  window: frame with a moving Mix %.2f ms on average, dearest picture %.2f ms (%s), %lld allocations\n", sum / frames, worst,
                    pat::device(worstDev).name, allocs);
        TK_CHECK(allocs == 0, "%lld allocations while painting", allocs);
        TK_CHECK(worst < 3.0, "a frame of %s takes %.2f ms", pat::device(worstDev).name, worst);

        // the same frames of the same sound give the same picture
        std::vector<uint32_t> pics[2];
        for (int k = 0; k < 2; ++k) {
            std::unique_ptr<PluginCore> c2(createPluginCore());
            Host h2{c2.get()};
            h2.prepare();
            h2.playing = true;
            setMixDev(c2.get(), 1.f, 3);
            std::unique_ptr<gui::Editor> e2(c2->createEditor());
            for (int q = 0; q < 40; ++q) {
                const Buf part(x.begin() + 1024 * q, x.begin() + 1024 * (q + 1));
                h2.run(part, part, oL, oR);
                e2->simulateTicks(1);
                e2->renderFrame();
            }
            pics[k] = e2->renderFrame();
        }
        TK_CHECK(pics[0] == pics[1], "the picture depends on more than the frame number and the sound");
        e.reset();
        w->host = nullptr;
    }
    return tk::finish("Patina");
}
