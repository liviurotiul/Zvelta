// SCALPEL DSP + GUI tests (links the core directly).
// Usage: Scalpel_test [screenshot.bmp] [demoDir]     sections: --list, --only gate,audit, --shard 1/4 (testkit.h)
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include "testkit.h"
#include "checks.h"
#include "scalpel_dsp.h"
#include "scalpel_editor.h"
#include "gui/pixel_gui.h"
#include "dsp/filters.h"
#include "dsp/fft.h"
#include "synth/saturation.h"

namespace {
enum { pTight, pBoost, pDrive, pGate, pBright, pTuning, pMid, pLowCut, kNP };
const double PI = 3.14159265358979323846;
const double FS = 48000.0;
typedef std::vector<float> Buf;

float tuningV(int n) { return (float)n / 14.0f; }
float gateV(double thrDb) { return (float)(0.02 + 0.98 * (thrDb + 78.0) / 42.0); }
double db(double x) { return 10.0 * std::log10(x + 1e-30); }

// ------------------------------------------------------------------ material: Karplus-Strong guitar
struct KsString {
    std::vector<float> buf = std::vector<float>(16384, 0.f);
    int w = 0;
    double delay = 100, prev = 0, loss = 0.999;
    double lpZ = 0, lpA = 0;           // brightness of the loop (palm mute = darker)
    double env = 1, envK = 1;          // fret-hand mute: fast fade of what we hear (a real mute does not wait a period)
    void setFreq(double f, double fs) { delay = fs / f - 0.5; }
    void setT60(double t60, double f, double fs) { loss = std::pow(10.0, -3.0 / (t60 * f)); (void)fs; }
    void pluck(double amp, double fs, double f, bool mute, std::mt19937& rng) {
        setFreq(f, fs);
        if (env < 1.0) { std::fill(buf.begin(), buf.end(), 0.f); prev = lpZ = 0; }
        env = 1;
        envK = 1;
        const int n = (int)delay;
        std::uniform_real_distribution<double> u(-1, 1);
        // excitation: noise, low-passed (pick brightness), pick-position comb (1/7 of the string)
        std::vector<double> e((size_t)n);
        double z = 0;
        const double a = std::exp(-2 * PI * (mute ? 600.0 : 3500.0) / fs);
        for (int i = 0; i < n; ++i) { z = (1 - a) * u(rng) + a * z; e[(size_t)i] = z; }
        const int P = std::max(1, n / 7);
        for (int i = n - 1; i >= P; --i) e[(size_t)i] -= e[(size_t)(i - P)];
        double pk = 1e-9;
        for (double v : e) pk = std::max(pk, std::fabs(v));
        for (int i = 0; i < n; ++i) buf[(size_t)((w - n + i + 16384) & 16383)] += (float)(amp * e[(size_t)i] / pk);
        lpA = mute ? std::exp(-2 * PI * 900.0 / fs) : 0.0;
    }
    inline double tick() {
        const double rp = w - delay;
        const int i0 = (int)std::floor(rp);
        const double fr = rp - i0;
        const double y = buf[(size_t)(i0 & 16383)] * (1 - fr) + buf[(size_t)((i0 + 1) & 16383)] * fr;
        double f = loss * 0.5 * (y + prev);
        prev = y;
        lpZ = (1 - lpA) * f + lpA * lpZ;   // extra loop low-pass while muted
        f = lpA > 0 ? lpZ : f;
        buf[(size_t)(w & 16383)] = (float)f;
        ++w;
        const double out = y * env;
        env *= envK;
        return out;
    }
};

struct NoteEv { double t, f, len; bool mute; double amp; double bendTo = 0; };

// render a list of notes on up to 3 strings (string index = note index % voices), pickup LP 5 kHz
Buf renderNotes(const std::vector<NoteEv>& ev, double sec, double fs, unsigned seed, int voices = 1) {
    Buf x((size_t)(sec * fs), 0.f);
    std::mt19937 rng(seed);
    std::vector<KsString> s((size_t)voices);
    std::vector<double> end((size_t)voices, 0), bendF((size_t)voices, 0), bendT((size_t)voices, 0), baseF((size_t)voices, 0),
        startT((size_t)voices, 0), t60((size_t)voices, 1);
    std::vector<bool> muted((size_t)voices, false);
    size_t next = 0;
    double pu = 0;
    const double pa = std::exp(-2 * PI * 5000.0 / fs);
    for (size_t i = 0; i < x.size(); ++i) {
        const double t = i / fs;
        while (next < ev.size() && ev[next].t <= t) {
            const NoteEv& e = ev[next];
            const int v = (int)(next % (size_t)voices);
            s[(size_t)v].pluck(e.amp, fs, e.f, e.mute, rng);
            t60[(size_t)v] = e.mute ? 0.20 : 6.0;
            s[(size_t)v].setT60(t60[(size_t)v], e.f, fs);
            end[(size_t)v] = t + e.len;
            baseF[(size_t)v] = e.f;
            bendF[(size_t)v] = e.bendTo;
            startT[(size_t)v] = t;
            muted[(size_t)v] = false;
            ++next;
        }
        double y = 0;
        for (int v = 0; v < voices; ++v) {
            KsString& k = s[(size_t)v];
            if (baseF[(size_t)v] > 0 && bendF[(size_t)v] > 0) {   // bend: glide over 150 ms, starting 120 ms in
                const double u = std::min(1.0, std::max(0.0, (t - startT[(size_t)v] - 0.12) / 0.15));
                k.setFreq(baseF[(size_t)v] * std::pow(bendF[(size_t)v] / baseF[(size_t)v], u), fs);
            }
            if (!muted[(size_t)v] && baseF[(size_t)v] > 0 && t >= end[(size_t)v]) {   // fret hand lifts: fast damping
                k.envK = std::exp(-6.907755 / (0.008 * fs));   // -60 dB in 8 ms
                muted[(size_t)v] = true;
            }
            y += k.tick();
        }
        pu = (1 - pa) * y + pa * pu;
        x[i] = (float)pu;
    }
    return x;
}

void normalizePeak(Buf& x, double dbfs) {
    double pk = 1e-9;
    for (float v : x) pk = std::max(pk, (double)std::fabs(v));
    const double g = std::pow(10.0, dbfs / 20.0) / pk;
    for (float& v : x) v = (float)(v * g);
}

// hum (50 Hz + harmonics to 1 kHz) at -66 dBFS and hiss (white) at -80 dBFS
void addNoise(Buf& x, double fs, unsigned seed, double humDb = -66.0, double hissDb = -80.0) {
    std::mt19937 rng(seed);
    std::normal_distribution<double> n(0, 1);
    const double hum = std::pow(10.0, humDb / 20.0), hiss = std::pow(10.0, hissDb / 20.0);
    double norm = 0;
    for (int h = 1; h <= 20; ++h) norm += 1.0 / (h * h);
    norm = 1.0 / std::sqrt(norm);
    for (size_t i = 0; i < x.size(); ++i) {
        double v = 0;
        for (int h = 1; h <= 20; ++h) v += std::sin(2 * PI * 50.0 * h * i / fs + h) / h;
        x[i] += (float)(hum * norm * v + hiss * n(rng));
    }
}

// riff (a): palm-muted 16ths on the open low string at 140 bpm with accents and rests (2 bars + tail)
const double k16 = 60.0 / 140.0 / 4.0;
const char* const kPatA = "X.xxX.xxX.x.Xxx.X.xxX.xxXxXx..x."; // X accent, x normal, . rest
Buf riffA(double f0, double fs, std::vector<size_t>* onsets = nullptr, unsigned seed = 1) {
    std::vector<NoteEv> ev;
    for (int i = 0; kPatA[i]; ++i) {
        if (kPatA[i] == '.') continue;
        ev.push_back({i * k16, f0, k16 * 0.95, true, kPatA[i] == 'X' ? 1.0 : 0.6});
        if (onsets) onsets->push_back((size_t)std::lround(i * k16 * fs));
    }
    Buf x = renderNotes(ev, 32 * k16 + 0.6, fs, seed);
    normalizePeak(x, -12.0);
    return x;
}
// riff (b): sustained power chord (root, 5th, octave), seconds long
Buf riffB(double f0, double fs, double sec = 3.0, double dbfs = -12.0) {
    std::vector<NoteEv> ev = {{0.0, f0, sec, false, 1.0}, {0.004, f0 * 1.4983, sec, false, 0.8}, {0.008, f0 * 2, sec, false, 0.6}};
    Buf x = renderNotes(ev, sec, fs, 7, 3);
    normalizePeak(x, dbfs);
    return x;
}
// riff (c): single-note lead line two octaves above the low string, with bends (+2 st over 150 ms)
Buf riffC(double f0, double fs) {
    const double r = 4.0 * f0;
    auto st = [&](double s) { return r * std::pow(2.0, s / 12.0); };
    std::vector<NoteEv> ev = {{0.0, st(0), 0.45, false, 1.0},  {0.45, st(3), 0.45, false, 0.9, st(5)},
                              {0.9, st(7), 0.3, false, 0.9},   {1.2, st(10), 0.9, false, 1.0, st(12)},
                              {2.1, st(7), 0.3, false, 0.8},   {2.4, st(5), 1.4, false, 1.0, st(7)}};
    Buf x = renderNotes(ev, 4.2, fs, 11, 2);
    normalizePeak(x, -12.0);
    return x;
}
// riff (e): staccato 16ths, 50 % duty (note on for half a 16th, then the fret hand mutes)
Buf riffE(double f0, double fs, std::vector<size_t>* ends = nullptr) {
    std::vector<NoteEv> ev;
    for (int i = 0; i < 16; ++i) {
        ev.push_back({i * k16 * 2, f0, k16, false, 1.0});   // 8ths with a 16th gap: clear gaps for the gate
        if (ends) ends->push_back((size_t)std::lround((i * k16 * 2 + k16) * fs));
    }
    Buf x = renderNotes(ev, 16 * 2 * k16 + 0.3, fs, 5);
    normalizePeak(x, -12.0);
    return x;
}
Buf sine(double fs, double f, double amp, double sec) {
    Buf x((size_t)(fs * sec));
    for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(amp * std::sin(2 * PI * f * i / fs));
    return x;
}

// ------------------------------------------------------------------ reference amps
enum AmpType { REF_HI, REF_MID, REF_CLEAN };
Buf refAmp(const Buf& in, AmpType type, double fs) {
    synth::Oversampler<4> os;
    synth::CabinetEq cab;
    cab.setSampleRate((float)fs);
    cab.setTone(0.5f);
    const double fs4 = fs * 4;
    const double aHp = std::exp(-2 * PI * 30.0 / fs4), aLp = std::exp(-2 * PI * 8000.0 / fs4);
    dsp::SVF bell;
    bell.bell(500.0, 0.7, -6.0, fs4);
    double hpX = 0, hpY = 0, lp = 0;
    const double g1 = type == REF_HI ? 20.0 : 8.0, t01 = std::tanh(0.1);
    Buf out(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        float b[4];
        os.upsample(in[i], b);
        for (int k = 0; k < 4; ++k) {
            double x = b[k];
            if (type == REF_CLEAN) {
                x = std::tanh(2.0 * x);
            } else {
                const double h = aHp * (hpY + x - hpX);   // HP1 30 Hz
                hpX = x;
                hpY = h;
                x = std::tanh(g1 * h + 0.1) - t01;
                lp = (1 - aLp) * x + aLp * lp;
                x = std::tanh(12.0 * lp);
                x = bell.tick(x);
                x = std::tanh(4.0 * x);
            }
            b[k] = (float)x;
        }
        out[i] = cab.process(os.downsample(b)) * 0.5f;
    }
    return out;
}

// ------------------------------------------------------------------ analysis
// zero-phase band-pass energy signal: 4th-order (2 x Butterworth^2 forward-backward) between lo and hi
Buf bandpass(const Buf& x, double lo, double hi, double fs) {
    std::vector<double> y(x.begin(), x.end());
    auto pass = [&](bool rev) {
        dsp::SVF h, l;
        if (lo > 0) h.hp(lo, 0.7071, fs);
        if (hi > 0) l.lp(hi, 0.7071, fs);
        if (rev) std::reverse(y.begin(), y.end());
        for (double& v : y) { if (lo > 0) v = h.tick(v); if (hi > 0) v = l.tick(v); }
        if (rev) std::reverse(y.begin(), y.end());
    };
    pass(false);
    pass(true);
    return Buf(y.begin(), y.end());
}
double energy(const Buf& x, size_t a, size_t b) {
    double s = 0;
    for (size_t i = a; i < std::min(b, x.size()); ++i) s += (double)x[i] * x[i];
    return s;
}
double rms(const Buf& x, size_t a = 0, size_t b = (size_t)-1) {
    b = std::min(b, x.size());
    return std::sqrt(energy(x, a, b) / (double)std::max<size_t>(1, b - a));
}
void scale(Buf& x, double g) { for (float& v : x) v = (float)(v * g); }
// Hann-windowed single-frequency amplitude (sine of amplitude 1 -> 0 dB)
double toneAmpDb(const Buf& x, size_t a, size_t n, double f, double fs) {
    double re = 0, im = 0, ws = 0;
    for (size_t i = 0; i < n && a + i < x.size(); ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * PI * i / (double)n);
        const double ph = 2 * PI * f * (double)i / fs;
        re += w * x[a + i] * std::cos(ph);
        im += w * x[a + i] * std::sin(ph);
        ws += w;
    }
    return 20.0 * std::log10(2.0 * std::sqrt(re * re + im * im) / ws + 1e-15);
}
// 1/3-octave band powers (dB, normalised to total power) from a Welch spectrum, 50 Hz .. 10 kHz
std::vector<double> thirdOctave(const Buf& x, double fs) {
    const int N = 4096;
    dsp::FFT fft;
    fft.init(N);
    std::vector<double> P(N / 2 + 1, 0.0);
    std::vector<dsp::Cf> b((size_t)N);
    for (size_t s = 0; s + N <= x.size(); s += N / 2) {
        for (int i = 0; i < N; ++i) b[(size_t)i] = {(float)(x[s + (size_t)i] * (0.5 - 0.5 * std::cos(2 * PI * i / N))), 0.f};
        fft.forward(b.data());
        for (int k = 0; k <= N / 2; ++k) P[(size_t)k] += (double)b[(size_t)k].r * b[(size_t)k].r + (double)b[(size_t)k].i * b[(size_t)k].i;
    }
    std::vector<double> bands;
    double tot = 0;
    for (double fc = 50.0; fc <= 10000.0; fc *= std::pow(2.0, 1.0 / 3.0)) {
        const double lo = fc / std::pow(2.0, 1.0 / 6.0), hi = fc * std::pow(2.0, 1.0 / 6.0);
        double s = 0;
        for (int k = (int)std::ceil(lo * N / fs); k <= (int)std::floor(hi * N / fs) && k <= N / 2; ++k) s += P[(size_t)k];
        bands.push_back(s + 1e-20);
        tot += s;
    }
    for (double& v : bands) v = db(v / tot);
    return bands;
}
double lsd(const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0;
    for (size_t i = 0; i < a.size(); ++i) s += (a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(s / (double)a.size());
}

// ------------------------------------------------------------------ plugin helpers
struct Peek : gui::Editor {   // the editor's own answer to "is this preset edited?"
    static bool modified(const gui::Editor* e) { return (e->*&Peek::presetModified)(); }
};
struct Plug {
    std::unique_ptr<PluginCore> c;
    explicit Plug(double fs = FS) : c(createPluginCore()) { c->prepare(fs, 512); }
    PluginCore* operator->() { return c.get(); }
    PluginCore* get() { return c.get(); }
    void preset(int p, int tuning) {
        c->setParam(pTuning, tuningV(tuning));
        c->loadProgram(p);
        c->reset();
    }
    Buf run(const Buf& in, Buf* right = nullptr) { return tk::run(c.get(), in, 256, right); }
};
Buf pedal(const Buf& in, int tuning, int preset, double fs = FS) {
    Plug p(fs);
    p.preset(preset, tuning);
    return p.run(in);
}
// loudness-matched pair: scale b so its RMS equals a's
void matchTo(const Buf& a, Buf& b) { scale(b, rms(a) / std::max(1e-12, rms(b))); }

const int kPresets = 14;
const char* const kPresetNames[kPresets] = {"Modern Tight", "Surgical", "Thrash Push", "Thick Doom", "Lead Sustain", "Funk Cutting", "Djent Click",
                                            "Swedish Saw", "Scooped 84", "Low Tuned Wall", "Endless Lead", "Cutting Lead", "Bass Bite", "On The Edge"};
enum { PR_MODERN, PR_SURGICAL, PR_THRASH, PR_DOOM, PR_LEAD, PR_FUNK, PR_CLICK, PR_SAW, PR_SCOOP, PR_WALL, PR_ENDLESS, PR_CUTLEAD, PR_BASS, PR_EDGE };

std::string g_demoDir;
void writePair(const char* nameA, Buf a, const char* nameB, Buf b) {
    // loudness-matched within the pair, then the pair is peak-normalised to -1 dBFS
    matchTo(a, b);
    const double pk = std::max(tk::peakAbs(a), tk::peakAbs(b));
    const double g = std::pow(10.0, -1.0 / 20.0) / std::max(1e-9, pk);
    scale(a, g);
    scale(b, g);
    TK_CHECK(tk::writeWav((g_demoDir + "/" + nameA).c_str(), a, a, FS), "cannot write a demo");
    TK_CHECK(tk::writeWav((g_demoDir + "/" + nameB).c_str(), b, b, FS), "cannot write a demo");
}
// A group of files written with ONE shared gain (the loudest peak lands at -1 dBFS), so levels stay comparable
// across the group. matchLoudness: every file is first RMS-matched to the first one (amp-output comparisons);
// false keeps the true level differences (DI files for re-amping: the pedal's boost into the amp must survive).
// Returns the shared gain in dB.
double writeGroup(std::vector<std::pair<std::string, Buf>> g, bool matchLoudness) {
    if (matchLoudness)
        for (size_t i = 1; i < g.size(); ++i) matchTo(g[0].second, g[i].second);
    double pk = 0;
    for (auto& e : g) pk = std::max(pk, tk::peakAbs(e.second));
    const double gain = std::pow(10.0, -1.0 / 20.0) / std::max(1e-9, pk);
    for (auto& e : g) {
        scale(e.second, gain);
        TK_CHECK(tk::writeWav((g_demoDir + "/" + e.first).c_str(), e.second, e.second, FS), "cannot write a demo");
    }
    return 20 * std::log10(gain);
}


// ---- REF-HI with grid-conduction blocking (report only, 9.1): the coupling cap charges while the grid
// conducts and leaks with tauMs, so big low-frequency hits shift the bias and the note "blooms" back.
struct Block {
    double vc = 0, kc = 0, kl = 0;
    void init(double fs4, double tauMs) { kc = 1.0 - std::exp(-1.0 / (0.0005 * fs4)); kl = std::exp(-1.0 / (tauMs * 0.001 * fs4)); }
    inline double tick(double v) {
        const double g = v - vc;
        if (g > 0.6) vc += (g - 0.6) * kc;
        vc *= kl;
        return v - vc;
    }
};
Buf refAmpBlock(const Buf& in, double tauMs, double fs) {
    synth::Oversampler<4> os;
    synth::CabinetEq cab;
    cab.setSampleRate((float)fs);
    cab.setTone(0.5f);
    const double fs4 = fs * 4;
    const double aHp = std::exp(-2 * PI * 30.0 / fs4), aLp = std::exp(-2 * PI * 8000.0 / fs4);
    dsp::SVF bell;
    bell.bell(500.0, 0.7, -6.0, fs4);
    Block b1, b2;
    b1.init(fs4, tauMs);
    b2.init(fs4, tauMs);
    double hpX = 0, hpY = 0, lp = 0;
    const double t01 = std::tanh(0.1);
    Buf out(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        float b[4];
        os.upsample(in[i], b);
        for (int k = 0; k < 4; ++k) {
            double x = b[k];
            const double h = aHp * (hpY + x - hpX);
            hpX = x;
            hpY = h;
            x = std::tanh(b1.tick(20.0 * h) + 0.1) - t01;
            lp = (1 - aLp) * x + aLp * lp;
            x = std::tanh(b2.tick(12.0 * lp));
            x = bell.tick(x);
            x = std::tanh(4.0 * x);
            b[k] = (float)x;
        }
        out[i] = cab.process(os.downsample(b)) * 0.5f;
    }
    return out;
}

// thin-guard material: several voicings, each its own pluck (single low note, power chord, root-octave-12th,
// two re-struck chords), so one chord's beating pattern does not decide the figure
Buf thinMaterial(double f0, double fs) {
    std::vector<Buf> parts;
    parts.push_back(renderNotes({{0.0, f0, 1.5, false, 1.0}}, 1.5, fs, 101, 1));
    parts.push_back(renderNotes({{0.0, f0, 1.5, false, 1.0}, {0.004, f0 * 1.4983, 1.5, false, 0.8}, {0.008, f0 * 2, 1.5, false, 0.6}}, 1.5, fs, 102, 3));
    parts.push_back(renderNotes({{0.0, f0, 1.5, false, 1.0}, {0.005, f0 * 2, 1.5, false, 0.7}, {0.01, f0 * 3, 1.5, false, 0.5}}, 1.5, fs, 103, 3));
    parts.push_back(renderNotes({{0.0, f0, 0.7, false, 1.0}, {0.004, f0 * 1.4983, 0.7, false, 0.8}, {0.75, f0 * 1.335, 0.7, false, 1.0}, {0.754, f0 * 2.0, 0.7, false, 0.8}}, 1.5, fs, 104, 2));
    Buf x;
    for (Buf& q : parts) { normalizePeak(q, -12.0); x.insert(x.end(), q.begin(), q.end()); }
    return x;
}
// [f0, 2.5 f0] band of (processed -> amp) vs (bypass -> amp), loudness-matched, dB
double bandFigure(const Buf& processed, const Buf& bypassAmp, double f0, AmpType amp) {
    Buf o = refAmp(processed, amp, FS);
    matchTo(bypassAmp, o);
    const Buf bb = bandpass(bypassAmp, f0, 2.5 * f0, FS), bp = bandpass(o, f0, 2.5 * f0, FS);
    return db(energy(bp, 0, o.size()) / energy(bb, 0, o.size()));
}
Buf pedalAt(const Buf& in, int tuningSet, int preset) {
    Plug p;
    p.preset(preset, tuningSet);
    return p.run(in);
}
// TS benchmark: the classic clean-boost trick (dry + 11 x first-order high-pass at 720 Hz, no tuning tracking),
// at the same +12 dB at 2 kHz. The thin guard is measured against it: it is accepted as tight, not thin.
Buf tsBoost(const Buf& in) {
    const double g = std::tan(PI * 720.0 / FS), G = g / (1 + g);
    const double W = std::tan(PI * 2000.0 / FS), A = 12.0;
    const double n2k = 1.0 / std::sqrt((A * A * W * W + g * g) / (A * A * (W * W + g * g))) / A * std::pow(10.0, 12.0 / 20.0);
    double st = 0;
    Buf o(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const double v = (in[i] - st) * G, lp = v + st;
        st = lp + v;
        o[i] = (float)((in[i] + 11.0 * (in[i] - lp)) * n2k);
    }
    return o;
}

// ------------------------------------------------------------------ regression helpers
// peak above 8 kHz (4th-order Butterworth) in x[a, b)
double hfPeakDb(const Buf& x, size_t a, size_t b, double fs) {
    dsp::SVF h1, h2;
    h1.hp(8000.0, 0.5412, fs);
    h2.hp(8000.0, 1.3066, fs);
    double p = 0;
    for (size_t i = 0; i < std::min(b, x.size()); ++i) {
        const double v = h2.tick(h1.tick(x[i]));
        if (i >= a) p = std::max(p, std::fabs(v));
    }
    return 20 * std::log10(p + 1e-12);
}
struct Move { size_t at; int param; float value; };
// process a mono signal in blocks of bs samples; parameters move at exact sample positions (blocks are cut there)
Buf runMoves(PluginCore* c, const Buf& in, int bs, const std::vector<Move>& mv) {
    Buf l = in, r = in;
    size_t k = 0;
    for (size_t o = 0; o < in.size();) {
        while (k < mv.size() && mv[k].at <= o) { c->setParam(mv[k].param, mv[k].value); ++k; }
        size_t m = std::min((size_t)bs, in.size() - o);
        if (k < mv.size()) m = std::min(m, mv[k].at - o);
        const float* ins[2] = {l.data() + o, r.data() + o};
        float* outs[2] = {l.data() + o, r.data() + o};
        c->process(ins, outs, (int)m);
        o += m;
    }
    return l;
}

// ---- sessions saved by version 1.0.0: the state, the program it was on, its six values and how it sounded
// (RMS, then the RMS after band-passes at 80, 300, 1200 and 4500 Hz, on oldSignal(), dBFS)
struct OldSession { const char* hex; int program; float v[6]; double level[5]; };
const OldSession kOld[] = {
    {"5453564c0100000006000000000000000000003fdaac2a3f0000000000000000000000002549123e",
     0, {0.5f, 0.666700006f, 0.f, 0.f, 0.f, 0.142857149f}, {-18.91, -22.85, -23.47, -29.78, -42.03}},
    {"5453564c0100000006000000010000009a99193fe71d473f00000000ec51383f0000803fb76ddb3e",
     1, {0.600000024f, 0.777800024f, 0.f, 0.720000029f, 1.f, 0.428571433f}, {-21.69, -25.82, -26.17, -32.22, -43.92}},
    {"5453564c010000000600000002000000cdcccc3ecd3b0e3f6de73b3ee17a143f0000803f00000000",
     2, {0.400000006f, 0.555599988f, 0.183500007f, 0.579999983f, 1.f, 0.f}, {-24.43, -28.50, -28.80, -35.34, -47.19}},
    {"5453564c0100000006000000030000009a99193e6688e33e6ade713e00000000000000006edb363f",
     3, {0.150000006f, 0.444400012f, 0.236200005f, 0.f, 0.f, 0.714285731f}, {-16.79, -19.48, -22.57, -31.33, -43.48}},
    {"5453564c0100000006000000040000009a99993e2653553ffdf6953e9a99993e0000803f2549123e",
     4, {0.300000012f, 0.833299994f, 0.292899996f, 0.300000012f, 1.f, 0.142857149f}, {-17.97, -21.35, -22.90, -30.26, -42.12}},
    {"5453564c010000000600000005000000cdcccc3e68b32a3e00000000e17a143f0000803f00000000",
     5, {0.400000006f, 0.166700006f, 0.f, 0.579999983f, 1.f, 0.f}, {-31.30, -35.46, -35.59, -42.12, -53.96}},
    {"5453564c0100000006000000040000003d0ad73e6666663f8fc2353f3333b33e00000000dbb66d3f",
     4, {0.419999987f, 0.899999976f, 0.709999979f, 0.349999994f, 0.f, 0.928571403f}, {-12.09, -15.00, -17.98, -24.57, -35.15}},
    {"5453564c0100000006000000010000007b146e3f52b89e3e8fc2f53d000000000000803f0000803f",
     1, {0.930000007f, 0.310000002f, 0.119999997f, 0.f, 1.f, 1.f}, {-31.42, -36.02, -35.63, -41.29, -52.91}},
};
Buf oldSignal() {
    std::mt19937 rng(5);
    Buf x(96000);
    for (size_t i = 0; i < x.size(); ++i) {
        const double t = std::fmod(i / 48000.0, 0.25);
        double s = 0;
        for (int h = 1; h <= 12; ++h) s += std::sin(2 * PI * 61.7 * h * t + h * h) / h;
        x[i] = (float)(0.22 * s * std::exp(-9 * t) + 1e-4 * ((double)(rng() >> 8) / 8388608.0 - 1.0));
    }
    return x;
}

} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    std::vector<const char*> plain;   // arguments that are not testkit options
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--only") || !std::strcmp(argv[i], "--shard")) ++i;
        else if (argv[i][0] != '-') plain.push_back(argv[i]);
    }
    const char* shot = !plain.empty() ? plain[0] : "Scalpel_gui.bmp";
    {
        std::string defDir = "demos";
        const std::string exe = argv[0];
        const size_t sl = exe.find_last_of("/\\");
        if (sl != std::string::npos) defDir = exe.substr(0, sl) + "/../demos";
        g_demoDir = plain.size() > 1 ? plain[1] : defDir;
    }
    auto variant = [&](const char* suffix) {
        std::string s = shot;
        const size_t dot = s.rfind(".bmp");
        if (dot != std::string::npos) s = s.substr(0, dot);
        return s + suffix;
    };
    // ---------------------------------------------------------------- basics
    if (tk::section("basics")) {
        Plug p;
        TK_CHECK(p->numParams() == kNP, "param count %d", p->numParams());
        TK_CHECK(p->latencySamples() == 0, "latency %d", p->latencySamples());
        TK_CHECK(p->numPrograms() == kPresets, "programs %d", p->numPrograms());
        for (int i = 0; i < kNP; ++i)
            TK_CHECK(std::fabs(p->param(i) - p->info(i).defaultValue) < 1e-4f, "preset 0 != defaults at param %d", i);
        char b[64];
        p->setParam(pTight, 0.5f);
        p->displayText(pTight, b, sizeof b);
        std::printf("  display: TIGHT %s", b);
        p->displayText(pBoost, b, sizeof b);
        std::printf(", BOOST %s", b);
        p->displayText(pTuning, b, sizeof b);
        std::printf(", TUNING %s\n", b);
        p->setParam(pTight, 0.5f);
        p->displayText(pTight, b, sizeof b);
        TK_CHECK(std::strcmp(b, "664 HZ") == 0, "TIGHT noon at D2 shows '%s', want 664 HZ", b);
        p->setParam(pTight, 1.0f);
        p->displayText(pTight, b, sizeof b);
        TK_CHECK(std::strcmp(b, "1.3 KHZ") == 0, "TIGHT max at D2 shows '%s', want 1.3 KHZ", b);
        p->hostText(pBoost, 0.6667f, b, sizeof b);
        TK_CHECK(std::strcmp(b, "+12.0 dB") == 0, "host text '%s'", b);
        p->hostText(pGate, 0.f, b, sizeof b);
        TK_CHECK(std::strcmp(b, "Off") == 0, "gate off host text '%s'", b);
        p->hostText(pGate, gateV(-54), b, sizeof b);
        TK_CHECK(std::strcmp(b, "-54 dB") == 0, "gate host text '%s'", b);
        p->setParam(pTuning, tuningV(2));
        p->displayText(pMid, b, sizeof b);
        TK_CHECK(std::strcmp(b, "0.0 DB") == 0, "MID centre shows '%s'", b);
        p->displayText(pLowCut, b, sizeof b);
        TK_CHECK(std::strcmp(b, "44 HZ") == 0, "LOW CUT 0 at D2 shows '%s'", b);
        p->hostText(pMid, 1.f, b, sizeof b);
        TK_CHECK(std::strcmp(b, "+10.0 dB") == 0, "MID max host text '%s'", b);
        p->hostText(pLowCut, 1.f, b, sizeof b);
        TK_CHECK(std::strcmp(b, "294 Hz") == 0, "LOW CUT max host text '%s'", b);
        for (int i = 0; i < kPresets; ++i) TK_CHECK(std::strcmp(p->programName(i), kPresetNames[i]) == 0 && p->programCategory(i), "program %d", i);
        // tuning table
        for (int n = 0; n < 15; ++n) {
            p->setParam(pTuning, tuningV(n));
            TK_CHECK(scl::tuningIndex(p->param(pTuning)) == n, "tuning step %d", n);
        }
        TK_CHECK(std::fabs(scl::tuningHz(14) - 36.71) < 0.01 && std::fabs(scl::tuningHz(0) - 82.41) < 0.01, "tuning Hz");
    }

    // ---------------------------------------------------------------- 9.9 filter math
    if (tk::section("filter", 6)) {
        std::printf("9.9 filter math\n");
        auto measure = [](double fs, const scl::Settings& s, double f) {
            Plug p(fs);
            p->setParam(pTight, s.tight);
            p->setParam(pBoost, s.boost);
            p->setParam(pDrive, 0.f);
            p->setParam(pGate, 0.f);
            p->setParam(pBright, s.bright ? 1.f : 0.f);
            p->setParam(pTuning, tuningV(s.tuning));
            p->setParam(pMid, s.mid);
            p->setParam(pLowCut, s.lowCut);
            p->reset();
            const double sec = std::max(0.4, 12.0 / f) + 0.25;
            const Buf in = sine(fs, f, 0.003, sec);
            const Buf o = p.run(in);
            const size_t n = (size_t)(std::max(0.2, 8.0 / f) * fs);
            return toneAmpDb(o, o.size() - n, n, f, fs) - toneAmpDb(in, in.size() - n, n, f, fs);
        };
        const double freqs[] = {25, 30, 40, 50, 70, 100, 150, 200, 300, 500, 700, 1000, 1500, 2000, 3000, 5000, 7000, 10000};
        double worstModel = 0, worstRate = 0;
        int item = -1;
        for (int tune : {0, 2, 8, 14}) {
            if (!tk::mine(++item)) continue;
            for (int k = 0; k < 6; ++k) {   // MID and LOW CUT, alone and together
                scl::Settings s;
                s.tuning = tune;
                s.mid = k == 1 || k == 5 ? 0.5f : k & 1 ? 1.f : 0.f;
                s.lowCut = k < 2 ? 0.35f * (float)(k + 1) : k < 4 ? 0.f : 1.f;
                for (double f : freqs)
                    if (f >= 0.4 * scl::tuningHz(tune)) worstModel = std::max(worstModel, std::fabs(measure(FS, s, f) - scl::responseDb(s, f, FS)));
            }
            for (float tight : {0.f, 0.5f, 1.f})
                for (bool br : {false, true}) {
                    scl::Settings s;
                    s.tight = tight;
                    s.bright = br;
                    s.tuning = tune;
                    for (double f : freqs) {
                        if (f < 0.4 * scl::tuningHz(tune)) continue;
                        const double m = measure(FS, s, f), a = scl::responseDb(s, f, FS);
                        worstModel = std::max(worstModel, std::fabs(m - a));
                    }
                }
        }
        std::printf("  measured vs analytic response (display model), 4 tunings x (3 TIGHT x BRIGHT + 6 MID / LOW CUT): max %.3f dB\n", worstModel);
        TK_CHECK(worstModel <= 0.3, "pedal response differs from the analytic model by %.2f dB", worstModel);
        // sample-rate independence
        if (tk::mine(4)) for (double fs : {44100.0, 96000.0, 192000.0}) for (int k = 0; k < 2; ++k) {
            scl::Settings s;
            if (k) { s.mid = 1.f; s.lowCut = 0.6f; }
            for (double f : freqs) {
                if (f < 30) continue;
                worstRate = std::max(worstRate, std::fabs(measure(fs, s, f) - measure(FS, s, f)));
            }
        }
        std::printf("  response at 44.1/96/192 kHz vs 48 kHz (30 Hz..10 kHz): max %.3f dB\n", worstRate);
        TK_CHECK(worstRate <= 0.3, "sample-rate dependence %.2f dB", worstRate);
        // sub-HP -3 dB point: divide the analytic non-sub-HP parts out of the measurement
        double worstHp = 0;
        const bool last = tk::mine(5);
        if (last) for (int tune : {0, 5, 14}) {
            scl::Settings s;
            s.tuning = tune;
            s.tight = 0.f;
            const double f0 = scl::tuningHz(tune), fh = scl::kSubHpRatio * f0;
            auto subOnly = [&](double f) {
                const double r = std::tan(PI * f / FS) / std::tan(PI * fh / FS), r4 = r * r * r * r;
                const double analyticSub = 10.0 * std::log10(r4 / (1 + r4));
                return measure(FS, s, f) - (scl::responseDb(s, f, FS) - analyticSub);
            };
            double lo = 0.3 * f0, hi = 1.2 * f0;
            for (int it = 0; it < 14; ++it) {
                const double mid = std::sqrt(lo * hi);
                if (subOnly(mid) < -3.0103) lo = mid; else hi = mid;
            }
            const double f3 = std::sqrt(lo * hi);
            worstHp = std::max(worstHp, std::fabs(f3 / fh - 1.0));
            std::printf("  sub-HP %s: -3 dB at %.1f Hz (target %.1f)\n", scl::tuningName(tune), f3, fh);
        }
        TK_CHECK(worstHp <= 0.05, "sub-HP corner off by %.1f %%", worstHp * 100);
        // shelf floor: measured 30 Hz level at E2 with the sub-HP, tone, DC block and the 2 kHz norm divided out
        if (last) for (float tight : {0.5f, 1.0f}) {
            scl::Settings s;
            s.tuning = 0;
            s.tight = tight;
            s.boost = 0.f;
            const double f = 30.0, fs4 = 4 * FS, fc = scl::cornerHz(tight, scl::kE2), A = 1 + scl::pushAmount(tight);
            const double W = std::tan(PI * f / fs4), Wc = std::tan(PI * fc / fs4), W2 = std::tan(PI * 2000.0 / fs4);
            const double sh = 10 * std::log10((A * A * W * W + Wc * Wc) / (A * A * (W * W + Wc * Wc)));
            const double sh2 = 10 * std::log10((A * A * W2 * W2 + Wc * Wc) / (A * A * (W2 * W2 + Wc * Wc)));
            const double other = scl::responseDb(s, f, FS) - (sh - sh2);           // sub-HP + DC + tone + norm part
            const double shelfMeasured = measure(FS, s, f) - other + sh2;          // un-normalised shelf at 30 Hz
            const double floorDb = -20 * std::log10(A);
            std::printf("  shelf floor TIGHT %.1f: measured %.2f dB at 30 Hz, asymptote %.2f dB\n", tight, shelfMeasured, floorDb);
            TK_CHECK(std::fabs(shelfMeasured - floorDb) <= 0.5, "shelf floor %.2f vs %.2f", shelfMeasured, floorDb);
        }
    }

    // ---------------------------------------------------------------- 9.7 loudness drift + 2 kHz BOOST accuracy
    if (tk::section("loudness", 15)) {
        std::printf("9.7 loudness drift\n");
        double worst = 0;
        for (int tune = 0; tune < 15; ++tune)
            for (int k = 0; k <= 10; ++k) {
                if (!tk::mine(tune)) continue;
                Plug p;
                p->setParam(pTuning, tuningV(tune));
                p->setParam(pTight, k / 10.f);
                p->setParam(pMid, (float)((k * 7) % 11) / 10.f);   // must not matter at 2 kHz
                p->reset();
                const Buf in = sine(FS, 2000.0, 0.01, 0.15);
                const Buf o = p.run(in);
                const size_t n = 2400;
                const double g = toneAmpDb(o, o.size() - n, n, 2000, FS) - toneAmpDb(in, in.size() - n, n, 2000, FS);
                worst = std::max(worst, std::fabs(g - 12.0));
            }
        std::printf("  2 kHz gain = BOOST (+12 dB) over TIGHT 0..1 x 15 tunings: worst error %.3f dB\n", worst);
        TK_CHECK(worst <= 0.3, "BOOST is not the 2 kHz gain (%.2f dB off)", worst);
        const Buf a = riffA(scl::tuningHz(2), FS);
        double ref = 0, maxDev = 0;
        if (tk::once()) for (int k = 0; k <= 4; ++k) {
            Plug p;
            p->setParam(pDrive, k / 4.f);
            const double r = 20 * std::log10(rms(p.run(a)));
            if (k == 0) ref = r;
            std::printf("  DRIVE %2.0f dB: pedal out RMS %+.2f dB vs DRIVE 0\n", scl::driveDb(k / 4.0), r - ref);
            maxDev = std::max(maxDev, std::fabs(r - ref));
        }
        TK_CHECK(maxDev <= 1.5, "DRIVE changes loudness by %.2f dB", maxDev);
    }

    // ---------------------------------------------------------------- 9.8 level independence
    if (tk::section("level")) {
        std::printf("9.8 level independence\n");
        const Buf b6 = riffB(scl::tuningHz(2), FS, 1.5, -6.0);
        Buf b20 = b6;
        scale(b20, std::pow(10.0, -14.0 / 20.0));
        double worst = 0;
        for (int k = 0; k <= 10; ++k) {
            Plug p1, p2;
            p1->setParam(pTight, k / 10.f);
            p2->setParam(pTight, k / 10.f);
            worst = std::max(worst, lsd(thirdOctave(p1.run(b6), FS), thirdOctave(p2.run(b20), FS)));
        }
        std::printf("  -6 vs -20 dBFS DI, level-normalised LSD over the TIGHT sweep: max %.3f dB\n", worst);
        TK_CHECK(worst <= 0.5, "spectral shape depends on level (LSD %.2f dB)", worst);
    }

    // ---------------------------------------------------------------- 9.1 palm-mute bloom (report)
    if (tk::section("bloom", 15)) {
        // REPORT ONLY: the outcome depends on the amp's memory. REF-HI is memoryless: every chug
        // ends as a clipped square at f0 whether or not the lows were cut before it, so tightening shows up in
        // the attack only. With grid-conduction blocking (every tube preamp has it) the same pedal removes the
        // bloom, but by an amount set by an amp constant we cannot validate without the real amps.
        std::printf("9.1 palm-mute bloom (report): late/early [f0, 4 f0] improvement, Modern Tight vs bypass\n");
        for (int tune = 0; tune < 15; tune += 1) {
            if (!tk::mine(tune)) continue;
            const double f0 = scl::tuningHz(tune);
            std::vector<size_t> on;
            const Buf di = riffA(f0, FS, &on, 1 + tune);
            const Buf pd = pedal(di, tune, PR_MODERN);
            double imp[2], early[2];
            for (int am = 0; am < 2; ++am) {
                Buf by = am == 0 ? refAmp(di, REF_HI, FS) : refAmpBlock(di, 22.0, FS);
                Buf pe = am == 0 ? refAmp(pd, REF_HI, FS) : refAmpBlock(pd, 22.0, FS);
                matchTo(by, pe);
                const Buf bb = bandpass(by, f0, 4 * f0, FS), bp = bandpass(pe, f0, 4 * f0, FS);
                double eB = 0, lB = 0, eP = 0, lP = 0;
                for (size_t k = 0; k < on.size(); ++k) {
                    const size_t s0 = on[k], nx = k + 1 < on.size() ? on[k + 1] : di.size();
                    const size_t e1 = s0 + (size_t)(0.020 * FS), l0 = s0 + (size_t)(0.050 * FS);
                    const size_t l1 = std::min(s0 + (size_t)(0.300 * FS), nx - (size_t)(0.002 * FS));
                    eB += energy(bb, s0, e1); eP += energy(bp, s0, e1);
                    if (l1 > l0) { lB += energy(bb, l0, l1); lP += energy(bp, l0, l1); }
                }
                imp[am] = db(lB / eB) - db(lP / eP);
                early[am] = db(eP / eB);
            }
            TK_CHECK(imp[1] > 0.0, "%s: no less bloom behind the blocking amp (%.1f dB)", scl::tuningName(tune), imp[1]);
            std::printf("  %-3s REF-HI: late/early %+5.1f dB, early band %+5.1f dB | REF-HI + blocking 22 ms: %+5.1f dB, %+5.1f dB\n",
                        scl::tuningName(tune), imp[0], early[0], imp[1], early[1]);
        }
    }

    // ---------------------------------------------------------------- 9.2 / 9.3 thin guard + tuning invariance
    if (tk::section("thin", kPresets)) {
        std::printf("9.2 thin guard: [f0, 2.5 f0] after the amp vs bypass, loudness-matched, mean of 15 tunings\n"
                    "9.3 tuning invariance: spread of the REF-CLEAN figure (the pedal's own EQ + cab) across the 15 tunings\n");
        auto mean = [](const double* v) { double m = 0; for (int t = 0; t < 15; ++t) m += v[t]; return m / 15.0; };
        auto spread = [](const double* v) { double a = 1e9, b = -1e9; for (int t = 0; t < 15; ++t) { a = std::min(a, v[t]); b = std::max(b, v[t]); } return b - a; };
        std::vector<Buf> di, by[3];
        double tsHi = 0, tsMid = 0;
        for (int tune = 0; tune < 15; ++tune) {
            const double f0 = scl::tuningHz(tune);
            di.push_back(thinMaterial(f0, FS));
            for (int am = 0; am < 3; ++am) by[am].push_back(refAmp(di.back(), (AmpType)am, FS));
            const Buf tsb = tsBoost(di.back());
            tsHi += bandFigure(tsb, by[REF_HI].back(), f0, REF_HI) / 15.0;
            tsMid += bandFigure(tsb, by[REF_MID].back(), f0, REF_MID) / 15.0;
        }
        std::printf("  TS benchmark (dry + 11 x HP 720 Hz): REF-HI %+.1f dB, REF-MID %+.1f dB\n", tsHi, tsMid);
        for (int pr = 0; pr < kPresets; ++pr) {
            if (!tk::mine(pr)) continue;
            double fig[3][15], stuck[15];
            for (int tune = 0; tune < 15; ++tune) {
                const double f0 = scl::tuningHz(tune);
                const Buf pd = pedalAt(di[(size_t)tune], tune, pr);
                for (int am = 0; am < 3; ++am) fig[am][tune] = bandFigure(pd, by[am][(size_t)tune], f0, (AmpType)am);
                stuck[tune] = bandFigure(pedalAt(di[(size_t)tune], 0, pr), by[REF_CLEAN][(size_t)tune], f0, REF_CLEAN);
            }
            const double hi = mean(fig[REF_HI]), mid = mean(fig[REF_MID]), cl = mean(fig[REF_CLEAN]);
            const double sp = spread(fig[REF_CLEAN]), sps = spread(stuck);
            std::printf("  %-14s REF-HI %+5.1f  REF-MID %+5.1f  REF-CLEAN %+5.1f dB | spread %.2f dB (TUNING stuck at E2: %.2f dB), REF-HI %.2f dB (amp chaos, not gated)\n",
                        kPresetNames[pr], hi, mid, cl, sp, sps, spread(fig[REF_HI]));
            switch (pr) {
            case PR_MODERN: case PR_THRASH: case PR_LEAD:   // tight, never thinner than the classic boost
                TK_CHECK(hi >= tsHi + 1.0 && mid >= tsMid + 1.0, "%s thinner than TS benchmark + 1 dB", kPresetNames[pr]);
                break;
            case PR_SURGICAL:                               // the surgical style may go as far as the benchmark
                TK_CHECK(hi >= tsHi - 0.5 && mid >= tsMid - 0.5, "%s thinner than the TS benchmark", kPresetNames[pr]);
                break;
            case PR_DOOM:                                   // keeps its weight
                TK_CHECK(hi >= -3.0 && mid >= -3.0, "%s loses weight (%.1f / %.1f dB)", kPresetNames[pr], hi, mid);
                break;
            case PR_FUNK: {                                 // clean amp: lows trimmed, not gone
                double mn = 1e9, mx = -1e9;
                for (int t = 0; t < 15; ++t) { mn = std::min(mn, fig[REF_CLEAN][t]); mx = std::max(mx, fig[REF_CLEAN][t]); }
                TK_CHECK(mn >= -12.0 && mx <= -6.0, "Funk Cutting through REF-CLEAN %.1f..%.1f dB (want -12..-6)", mn, mx);
                break;
            }
            }
            // DRIVE holds the push path up while the note decays under it, and LOW CUT follows the string all the way (TIGHT only
            // 0.7 octaves per octave): with a lot of either, the balance moves more from tuning to tuning
            const double most = pr == PR_LEAD || pr == PR_SAW || pr == PR_ENDLESS || pr == PR_CUTLEAD ? 4.0 : pr == PR_CLICK || pr == PR_EDGE ? 2.6 : 2.0;
            TK_CHECK(sp <= most, "%s tuning spread %.2f dB (limit %.1f)", kPresetNames[pr], sp, most);
            TK_CHECK(sp < sps, "%s: tracking does not beat TUNING stuck at E2 (%.2f vs %.2f)", kPresetNames[pr], sp, sps);
        }
    }

    // ---------------------------------------------------------------- 9.4 IMD
    if (tk::section("imd", 3)) {
        std::printf("9.4 IMD (f0 + 1 kHz, 4:1, REF-HI)\n");
        int item = -1;
        for (int tune : {0, 5, 14}) {
            if (!tk::mine(++item)) continue;
            const double f0 = scl::tuningHz(tune);
            Buf in((size_t)(2.5 * FS));
            for (size_t i = 0; i < in.size(); ++i)
                in[i] = (float)(0.2 * std::sin(2 * PI * f0 * i / FS) + 0.05 * std::sin(2 * PI * 1000.0 * i / FS));
            double r[5];
            for (int k = 0; k < 5; ++k) {
                Plug p;
                p->setParam(pTuning, tuningV(tune));
                p->setParam(pTight, k * 0.25f);
                const Buf o = refAmp(p.run(in), REF_HI, FS);
                const size_t a = (size_t)(0.5 * FS), n = (size_t)(2.0 * FS);
                const double c = std::pow(10.0, toneAmpDb(o, a, n, 1000.0, FS) / 10.0);
                double sb = 0;
                for (double d : {-2.0, -1.0, 1.0, 2.0}) sb += std::pow(10.0, toneAmpDb(o, a, n, 1000.0 + d * f0, FS) / 10.0);
                r[k] = db(sb / c);
            }
            std::printf("  %-3s sidebands vs 1 kHz at TIGHT 0/.25/.5/.75/1: %+.1f %+.1f %+.1f %+.1f %+.1f dB\n",
                        scl::tuningName(tune), r[0], r[1], r[2], r[3], r[4]);
            for (int k = 1; k < 5; ++k) TK_CHECK(r[k] < r[k - 1], "%s IMD not decreasing at step %d", scl::tuningName(tune), k);
            TK_CHECK(r[1] - r[3] >= 6.0, "%s IMD .25 -> .75 only %.1f dB", scl::tuningName(tune), r[1] - r[3]);
        }
    }

    // ---------------------------------------------------------------- 9.5 aliasing
    if (tk::section("aliasing")) {
        std::printf("9.5 aliasing (pedal alone, DRIVE max, BOOST 0, BRIGHT on)\n");
        const int N = 65536;
        dsp::FFT fft;
        fft.init(N);
        for (double lvl : {-12.0, -6.0}) {
            double worst = -999;
            for (double f : {2500.0, 3500.0, 4500.0}) {
                Plug p;
                p->setParam(pDrive, 1.f);
                p->setParam(pBoost, 0.f);
                p->setParam(pBright, 1.f);
                // bin-centred frequency so the analysis has no leakage of its own
                const double fb = std::round(f * N / FS) * FS / N;
                const Buf o = p.run(sine(FS, fb, std::pow(10.0, lvl / 20.0), 0.3 + N / FS));
                std::vector<dsp::Cf> b((size_t)N);
                const size_t a = o.size() - N;
                for (int i = 0; i < N; ++i) {   // 4-term Blackman-Harris
                    const double t = 2 * PI * i / N;
                    const double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
                    b[(size_t)i] = {(float)(o[a + (size_t)i] * w), 0.f};
                }
                fft.forward(b.data());
                std::vector<double> P(N / 2);
                for (int k = 0; k < N / 2; ++k) P[(size_t)k] = (double)b[(size_t)k].r * b[(size_t)k].r + (double)b[(size_t)k].i * b[(size_t)k].i;
                const int k0 = (int)std::lround(fb * N / FS);
                double fund = 0;
                for (int k = k0 - 4; k <= k0 + 4; ++k) fund += P[(size_t)k];
                double alias = 0;
                for (int k = (int)(20.0 * N / FS); k < (int)(20000.0 * N / FS); ++k) {
                    const double fk = k * FS / N;
                    const double h = fk / fb;
                    if (std::fabs(h - std::round(h)) * fb < 8 * FS / N) continue;   // harmonic (+-8 bins)
                    double s = 0;
                    for (int j = k - 4; j <= k + 4; ++j) s += P[(size_t)j];       // integrate the window's main lobe
                    alias = std::max(alias, s);
                }
                worst = std::max(worst, db(alias / fund));
            }
            std::printf("  %.0f dBFS input: largest inharmonic component %.1f dBc\n", lvl, worst);
            if (lvl == -12.0) TK_CHECK(worst <= -60.0, "aliasing %.1f dBc at -12 dBFS", worst);
            else TK_CHECK(worst <= -50.0, "aliasing %.1f dBc at -6 dBFS", worst);
        }
    }

    // ---------------------------------------------------------------- 9.6 gate
    if (tk::section("gate")) {
        std::printf("9.6 gate\n");
        // (i) a decaying note must not chatter
        for (int tune : {0, 5, 14}) {
            const double f0 = scl::tuningHz(tune);
            std::vector<NoteEv> ev = {{0.0, f0, 10.0, false, 1.0}};
            Buf x = renderNotes(ev, 4.0, FS, 3);
            normalizePeak(x, -12.0);
            addNoise(x, FS, 4);
            Plug p;
            p->setParam(pTuning, tuningV(tune));
            p->setParam(pGate, gateV(-54));
            int transitions = 0;
            bool wasMuting = false;
            for (size_t s = 0; s < x.size(); s += 32) {
                const int n = (int)std::min<size_t>(32, x.size() - s);
                Buf l(x.begin() + (long)s, x.begin() + (long)s + n), r = l;
                const float* ins[2] = {l.data(), r.data()};
                float* outs[2] = {l.data(), r.data()};
                p->process(ins, outs, n);
                const bool m = scalpelEngine(p.get())->guiMuting.load();
                if (m && !wasMuting) ++transitions;
                wasMuting = m;
            }
            std::printf("  (i) %-3s 4 s decaying note: %d open->close transitions\n", scl::tuningName(tune), transitions);
            TK_CHECK(transitions <= 1, "gate chatters at %s (%d)", scl::tuningName(tune), transitions);
        }
        // (ii) residual noise in the gaps (riff a + hum + hiss, then 1 s of noise only), GATE -54, BOOST +12
        {
            const double f0 = scl::tuningHz(2);
            Buf x = riffA(f0, FS);
            x.resize(x.size() + (size_t)(1.2 * FS), 0.f);
            addNoise(x, FS, 9);
            Plug p;
            p->setParam(pGate, gateV(-54));
            const Buf o = p.run(x);
            Plug q;
            const Buf ou = q.run(x);
            const size_t a = o.size() - (size_t)(0.6 * FS);
            const double res = 20 * std::log10(rms(o, a, o.size()) + 1e-12), un = 20 * std::log10(rms(ou, a, ou.size()));
            std::printf("  (ii) gap residual %.1f dBFS (ungated %.1f dBFS)\n", res, un);
            TK_CHECK(res <= -76.0, "gap residual %.1f dBFS", res);
        }
    }
    if (tk::section("gate.timing", 15)) {
        // (iii) staccato gaps and the note-end -> -30 dB timing law (per-sample gain read-out)
        {
            double worstGap = 0, worstLaw = 0;
            for (int tune = 0; tune < 15; ++tune) {
                if (!tk::mine(tune)) continue;
                const double f0 = scl::tuningHz(tune);
                const float gv = gateV(-42);
                // staccato riff e
                std::vector<size_t> ends;
                Buf x = riffE(f0, FS, &ends);
                addNoise(x, FS, 12);
                Plug p;
                p->setParam(pTuning, tuningV(tune));
                p->setParam(pGate, gv);
                std::vector<float> g(x.size());
                for (size_t i = 0; i < x.size(); ++i) {
                    float l = x[i], r = x[i];
                    const float* ins[2] = {&l, &r};
                    float* outs[2] = {&l, &r};
                    p->process(ins, outs, 1);
                    g[i] = scalpelEngine(p.get())->lastGateGain();
                }
                double gapWorst = 0;
                for (size_t k = 0; k + 1 < ends.size(); ++k) {
                    size_t i = ends[k];
                    while (i < x.size() && g[i] > 0.0316f) ++i;
                    gapWorst = std::max(gapWorst, (double)(i - ends[k]) / FS * 1000.0);
                }
                if (tune <= 5) worstGap = std::max(worstGap, gapWorst);
                // timing law on a clean burst: f0 sine at -20 dBFS for 200 ms, then a -70 dBFS 1 kHz bed only
                Buf y((size_t)(0.6 * FS));
                const size_t stop = (size_t)std::lround(std::round(0.2 * f0) / f0 * FS);   // whole periods
                for (size_t i = 0; i < y.size(); ++i) {
                    y[i] = (float)(std::pow(10.0, -70.0 / 20) * std::sin(2 * PI * 1000.0 * i / FS));
                    if (i < stop) y[i] += (float)(0.1 * std::sin(2 * PI * f0 * i / FS));
                }
                Plug q;
                q->setParam(pTuning, tuningV(tune));
                q->setParam(pGate, gv);
                size_t hit = 0;
                for (size_t i = 0; i < y.size(); ++i) {
                    float l = y[i], r = y[i];
                    const float* ins[2] = {&l, &r};
                    float* outs[2] = {&l, &r};
                    q->process(ins, outs, 1);
                    if (i > stop && !hit && scalpelEngine(q.get())->lastGateGain() <= 0.0316f) hit = i;
                }
                const double measured = (double)(hit - stop) / FS * 1000.0;
                const double law = 1000.0 / f0 + scl::kGateHoldMs + scl::gateReleaseMs(gv, f0) / 2.0;
                worstLaw = std::max(worstLaw, std::fabs(measured - law));
                std::printf("  (iii) %-3s staccato gap -> -30 dB in %4.1f ms; note end -> -30 dB %5.1f ms (law %5.1f)\n",
                            scl::tuningName(tune), gapWorst, measured, law);
            }
            TK_CHECK(worstGap <= 50.0, "staccato gaps take %.1f ms to reach -30 dB (E2..B1)", worstGap);
            TK_CHECK(worstLaw <= 3.0, "gate timing law off by %.1f ms", worstLaw);
        }
    }
    if (tk::section("gate.onset")) {
        // (iv) onset: no loss, no click
        {
            const double f0 = scl::tuningHz(2);
            std::vector<NoteEv> ev = {{0.5, f0, 0.5, false, 1.0}};
            Buf x = renderNotes(ev, 1.2, FS, 21);
            normalizePeak(x, -12.0);
            addNoise(x, FS, 22);
            Plug a, b;
            b->setParam(pGate, gateV(-54));
            const Buf oa = a.run(x), ob = b.run(x);
            const size_t on = (size_t)(0.5 * FS);
            const double e5 = db(energy(ob, on, on + 240) / energy(oa, on, on + 240));
            const Buf ha = bandpass(oa, 8000, 0, FS), hb = bandpass(ob, 8000, 0, FS);
            const double hf = db(energy(hb, on, on + 96) / energy(ha, on, on + 96));
            std::printf("  (iv) onset 0-5 ms energy %+.2f dB vs gate OFF, >8 kHz in first 2 ms %+.2f dB\n", e5, hf);
            TK_CHECK(e5 >= -1.0, "gate eats the onset (%.2f dB)", e5);
            TK_CHECK(hf <= 1.0, "gate opening clicks (%.2f dB HF)", hf);
        }
        // (v) GATE OFF is bit-exact: gate used then switched off == never gated
        {
            Buf x = riffA(scl::tuningHz(2), FS);
            x.resize(x.size() + (size_t)(1.0 * FS), 0.f);
            addNoise(x, FS, 31);
            Plug a, b;
            b->setParam(pGate, gateV(-48));
            Buf oa = a.run(x);
            Buf ob(x.size());
            const size_t sw = (size_t)(1.0 * FS);
            for (size_t s = 0; s < x.size(); s += 256) {
                if (s >= sw) b->setParam(pGate, 0.f);
                const int n = (int)std::min<size_t>(256, x.size() - s);
                Buf l(x.begin() + (long)s, x.begin() + (long)s + n), r = l;
                const float* ins[2] = {l.data(), r.data()};
                float* outs[2] = {l.data(), r.data()};
                b->process(ins, outs, n);
                std::copy(l.begin(), l.end(), ob.begin() + (long)s);
            }
            size_t diff = 0;
            for (size_t i = sw + 512; i < x.size(); ++i) diff += oa[i] != ob[i];
            std::printf("  (v) GATE OFF after use: %zu samples differ from the ungated chain\n", diff);
            TK_CHECK(diff == 0, "GATE OFF is not bit-exact (%zu samples)", diff);
        }
        // (vi) the gate starts closed: hum and hiss before the first note stay out, the note itself comes in at once
        for (int again = 0; again < 2; ++again) {
            const double f0 = scl::tuningHz(2);
            const size_t on = (size_t)(0.5 * FS);
            Buf x = renderNotes({{0.5, f0, 0.5, false, 1.0}}, 1.2, FS, 21);
            normalizePeak(x, -12.0);
            addNoise(x, FS, 22);
            Plug p, q;
            p->setParam(pGate, gateV(-48));
            if (again) p.run(riffA(f0, FS));   // a reset in the middle of playing (transport stop, bounce)
            p->reset();
            const Buf o = p.run(x), ref = q.run(x);
            const double pre = 20 * std::log10(tk::peakAbs(o, 0, on - 480) + 1e-12);
            const double e5 = db(energy(o, on, on + 240) / energy(ref, on, on + 240));
            std::printf("  (vi) after %s: %.1f dBFS before the first note, its first 5 ms %+.2f dB vs gate OFF\n", again ? "a reset while playing" : "prepare", pre, e5);
            TK_CHECK(pre <= -100.0, "the gate lets noise through before the first note (%.1f dBFS)", pre);
            TK_CHECK(e5 >= -1.0, "the closed gate eats the first note (%.2f dB)", e5);
        }
    }

    // ---------------------------------------------------------------- 9.10 control audit
    if (tk::section("audit", 9)) {
        std::printf("9.10 control audit (level-matched LSD, riffs a+b at D2): DI / REF-MID / REF-HI\n");
        const double f0 = scl::tuningHz(2);
        Buf ab = riffA(f0, FS);
        const Buf bb = riffB(f0, FS, 2.0);
        ab.insert(ab.end(), bb.begin(), bb.end());
        struct C { int p; float lo, hi; const char* n; } cs[] = {
            {pTight, 0.f, 1.f, "TIGHT"}, {pBoost, 0.f, 1.f, "BOOST"}, {pDrive, 0.f, 1.f, "DRIVE"}, {pBright, 0.f, 1.f, "BRIGHT"},
            {pTuning, 0.f, 1.f, "TUNING"}, {pMid, 0.f, 1.f, "MID"}, {pLowCut, 0.f, 1.f, "LOW CUT"}};
        int item = -1;
        for (const C& c : cs) {
            if (!tk::mine(++item)) continue;
            Plug a, b;
            a->setParam(c.p, c.lo);
            b->setParam(c.p, c.hi);
            const Buf oa = a.run(ab), ob = b.run(ab);
            const double dDi = lsd(thirdOctave(oa, FS), thirdOctave(ob, FS));
            const double dMid = lsd(thirdOctave(refAmp(oa, REF_MID, FS), FS), thirdOctave(refAmp(ob, REF_MID, FS), FS));
            const double dHi = lsd(thirdOctave(refAmp(oa, REF_HI, FS), FS), thirdOctave(refAmp(ob, REF_HI, FS), FS));
            std::printf("  %-7s %.2f / %.2f / %.2f dB\n", c.n, dDi, dMid, dHi);
            // SCALPEL always feeds an amp: BRIGHT and DRIVE are judged after the amps (BRIGHT >= 0.8 dB, DRIVE >= 0.75 dB
            // through REF-HI, plus its sustain figure below); the others on the stronger of DI / REF-MID (>= 1 dB)
            if (c.p == pBright) TK_CHECK(std::max(dMid, dHi) >= 0.8, "BRIGHT has too little effect after the amp (%.2f / %.2f dB)", dMid, dHi);
            else if (c.p == pDrive) TK_CHECK(dHi >= 0.75, "DRIVE has too little effect through REF-HI (%.2f dB)", dHi);
            else if (c.p == pMid || c.p == pLowCut) {   // both ends and the middle must differ, after the amp
                Plug m;
                m->setParam(c.p, 0.5f);
                const Buf om = refAmp(m.run(ab), REF_HI, FS);
                const auto t = thirdOctave(om, FS);
                const double a1 = lsd(thirdOctave(refAmp(oa, REF_HI, FS), FS), t), a2 = lsd(t, thirdOctave(refAmp(ob, REF_HI, FS), FS));
                std::printf("          0 -> .5: %.2f dB, .5 -> 1: %.2f dB after REF-HI\n", a1, a2);
                TK_CHECK(dHi >= 1.5 && a1 >= 0.6 && a2 >= 0.6, "%s has too little effect after the amp (%.2f; %.2f / %.2f dB)", c.n, dHi, a1, a2);
            }
            else TK_CHECK(std::max(dDi, dMid) >= 1.0, "%s has too little effect (%.2f / %.2f dB)", c.n, dDi, dMid);
        }
        if (tk::mine(7)) {   // DRIVE's job is sustain: drop of a held lead note from 0.1-0.3 s to 1.5-1.7 s, at the DI
            Buf x = renderNotes({{0.0, 4 * f0 * 1.335, 2.0, false, 1.0}}, 2.0, FS, 43);
            normalizePeak(x, -12.0);
            double drop[2];
            for (int k = 0; k < 2; ++k) {
                Plug p;
                p->setParam(pDrive, (float)k);
                const Buf o = p.run(x);
                drop[k] = 20 * std::log10(rms(o, (size_t)(0.1 * FS), (size_t)(0.3 * FS)) / rms(o, (size_t)(1.5 * FS), (size_t)(1.7 * FS)));
            }
            std::printf("  DRIVE   sustain: held note drops %.1f dB at DRIVE 0, %.1f dB at max (%.1f dB more sustain)\n", drop[0],
                        drop[1], drop[0] - drop[1]);
            TK_CHECK(drop[0] - drop[1] >= 6.0, "DRIVE adds too little sustain (%.2f dB)", drop[0] - drop[1]);
        }
        if (tk::mine(8)) {   // GATE on riff d: noise in the gaps after the amp
            Buf x = riffA(f0, FS);
            x.resize(x.size() + (size_t)(1.0 * FS), 0.f);
            addNoise(x, FS, 41);
            Plug a, b;
            b->setParam(pGate, 1.f);
            const Buf oa = refAmp(a.run(x), REF_HI, FS), ob = refAmp(b.run(x), REF_HI, FS);
            const size_t s0 = x.size() - (size_t)(0.5 * FS);
            const double d = 20 * std::log10(rms(oa, s0, x.size()) / std::max(1e-12, rms(ob, s0, x.size())));
            std::printf("  GATE    gap noise after REF-HI %.1f dB lower (OFF vs max)\n", d);
            TK_CHECK(d >= 1.0, "GATE has too little effect (%.2f dB)", d);
        }
    }

    // ---------------------------------------------------------------- 9.11 presets keep TUNING
    if (tk::section("presets.tuning")) {
        std::printf("9.11 presets keep TUNING\n");
        int bad = 0, loads = 0;
        auto check = [&](PluginCore* c, const gui::Editor* e, int step) {
            ++loads;
            bad += scl::tuningIndex(c->param(pTuning)) != step || (e && Peek::modified(e));
        };
        Plug p;
        // a VST2 host changes the program (effSetProgram = loadProgram) with the window closed: after automation of TUNING,
        // with and without audio in between, and after a session.
        Buf blk(256, 0.f);
        for (int pr = 0; pr < kPresets; ++pr) {
            const int step = (pr * 4 + 5) % 15;
            p->setParam(pTuning, tuningV(step));
            if (pr & 1) p.run(blk);
            p->loadProgram(pr);
            check(p.get(), nullptr, step);
            p->loadProgram((pr + 1) % kPresets);
            check(p.get(), nullptr, step);
        }
        {
            Plug s;
            s->setParam(pTuning, tuningV(7));
            const std::vector<uint8_t> st = s->saveState();
            TK_CHECK(p->loadState(st.data(), st.size()), "session refused");
            p->loadProgram(1);
            check(p.get(), nullptr, 7);
            p->prepare(96000, 512);
            p->loadProgram(2);
            check(p.get(), nullptr, 7);
        }
        // everything else of the preset does arrive
        for (int pr = 0; pr < kPresets; ++pr) {
            for (int i = 0; i < kNP; ++i) p->setParam(i, 0.9f);
            p->loadProgram(pr);
            for (int i = 0; i < kNP; ++i)
                if (i != pTuning) TK_CHECK(p->param(i) == p->programValue(pr, i), "%s: param %d not loaded", kPresetNames[pr], i);
        }
        // via the editor (guiProgram is what the preset selector calls)
        p->setParam(pTuning, tuningV(10));
        std::unique_ptr<gui::Editor> e(p->createEditor());
        e->renderFrame();
        for (int pr = kPresets - 1; pr >= 0; --pr) {
            p->guiProgram(pr);
            check(p.get(), e.get(), 10);
        }
        // the selector's arrow, right after the host changed TUNING and before any repaint
        p->setParam(pTuning, tuningV(13));
        const int before = p->currentProgram();
        e->simulatePress(362, 33, 0, false);
        e->simulateRelease();
        TK_CHECK(p->currentProgram() != before, "the preset arrow was not hit");
        check(p.get(), e.get(), 13);
        p->setParam(pMid, p->param(pMid) > 0.5f ? 0.2f : 0.8f);
        TK_CHECK(Peek::modified(e.get()), "a moved MID does not mark the preset as edited");
        e.reset();
        std::printf("  %d failures over %d loads (host program changes with the window closed, the editor, its arrow)\n", bad, loads);
        TK_CHECK(bad == 0, "a preset changed TUNING or showed as modified");
        // state round trip
        Plug q;
        q->setParam(pTight, 0.3f);
        q->setParam(pGate, 0.5f);
        q->setParam(pTuning, tuningV(12));
        q->setParam(pMid, 0.2f);
        q->setParam(pLowCut, 0.7f);
        const std::vector<uint8_t> st = q->saveState();
        Plug r;
        TK_CHECK(r->loadState(st.data(), st.size()), "loadState failed");
        for (int i = 0; i < kNP; ++i) TK_CHECK(std::fabs(r->param(i) - q->param(i)) < 1e-6f, "state param %d", i);
    }

    // ---------------------------------------------------------------- 9.12 robustness
    if (tk::section("silence")) {
        std::printf("9.12 robustness\n");
        {
            Plug p;
            const Buf o = p.run(Buf((size_t)(0.3 * FS), 0.f));
            const double pk = tk::peakAbs(o, (size_t)(0.1 * FS));
            std::printf("  silence in: output peak %.1f dBFS after 100 ms\n", 20 * std::log10(pk + 1e-30));
            TK_CHECK(pk <= 1e-6, "silence produces output");
            // after a riff, every preset decays below -120 dBFS once the input stops
            double worstMs = 0;
            for (int pr = 0; pr < kPresets; ++pr) {
                Buf x = riffA(scl::tuningHz(2), FS);
                const size_t end = x.size();
                x.resize(end + (size_t)(1.5 * FS), 0.f);
                const Buf o2 = pedal(x, 2, pr);
                size_t last = end;
                for (size_t i = end; i < o2.size(); ++i) if (std::fabs(o2[i]) > 1e-6f) last = i;
                worstMs = std::max(worstMs, (double)(last - end) / FS * 1000.0);
            }
            std::printf("  after a riff: below -120 dBFS within %.0f ms of the input stopping (all presets)\n", worstMs);
            TK_CHECK(worstMs <= 1000.0, "tail does not die (%.0f ms)", worstMs);
        }
        {
            double worst = -999;
            for (int pr = 0; pr < kPresets; ++pr) {
                const Buf o = pedal(riffA(scl::tuningHz(2), FS), 2, pr);
                double m = 0;
                for (float v : o) m += v;
                worst = std::max(worst, 20 * std::log10(std::fabs(m / (double)o.size()) + 1e-12));
            }
            std::printf("  DC in the output on riff a (all presets): %.1f dBFS\n", worst);
            TK_CHECK(worst <= -60.0, "DC %.1f dBFS", worst);
        }
    }
    if (tk::section("stress")) {
        {
            Plug p;
            std::mt19937 rng(77);
            std::uniform_real_distribution<float> u(0.f, 1.f), n(-1.f, 1.f);
            double pk = 0;
            bool finite = true;
            Buf l(256), r(256);
            for (int b = 0; b < (int)(30 * FS / 256); ++b) {
                if (b % 8 == 0) for (int i = 0; i < kNP; ++i) p->setParam(i, u(rng));
                for (int i = 0; i < 256; ++i) { l[(size_t)i] = n(rng); r[(size_t)i] = (b / 50) % 2 ? n(rng) : l[(size_t)i]; }
                if (b % 97 == 5) for (int i = 0; i < 256; ++i) l[(size_t)i] = r[(size_t)i] = 0.f;
                const float* ins[2] = {l.data(), r.data()};
                float* outs[2] = {l.data(), r.data()};
                p->process(ins, outs, 256);
                for (int i = 0; i < 256; ++i) {
                    if (!std::isfinite(l[(size_t)i]) || !std::isfinite(r[(size_t)i])) finite = false;
                    pk = std::max(pk, (double)std::max(std::fabs(l[(size_t)i]), std::fabs(r[(size_t)i])));
                }
            }
            std::printf("  30 s random automation + full-scale noise: finite %s, peak %+.1f dBFS\n", finite ? "yes" : "NO",
                        20 * std::log10(pk));
            TK_CHECK(finite && pk <= std::pow(10.0, 24.0 / 20.0), "stress test failed");
        }
        // stereo <-> identical hand-off: each channel must equal that channel processed on its own (gate off, so
        // the linked key plays no part). (a) distinct L/R cut to digital silence on a block boundary; (b) identical
        // L/R that turn distinct. Reference: the channel fed to a fresh instance on both inputs (mono path).
        {
            const double f0 = scl::tuningHz(2);
            const size_t n = (size_t)(1.5 * FS), cut = 256 * 180;
            Buf L = riffA(f0, FS), R = sine(FS, 1000.0, 0.3, 1.5);
            L.resize(n, 0.f);
            Buf La = L, Ra = R, Lb = L, Rb = R;
            for (size_t i = cut; i < n; ++i) La[i] = Ra[i] = 0.f;                 // (a) both go silent
            for (size_t i = 0; i < cut; ++i) Rb[i] = Lb[i];                       // (b) identical, then distinct
            auto setup = [](Plug& p) { p->setParam(pDrive, 0.5f); p->setParam(pBright, 1.f); p->setParam(pTight, 0.7f); };
            double worst = 0;
            for (int t = 0; t < 2; ++t) {
                const Buf& l = t ? Lb : La;
                const Buf& r = t ? Rb : Ra;
                Plug st, rl, rr;
                setup(st); setup(rl); setup(rr);
                Buf outL = l, outR = r;   // stereo, in place, 256-sample blocks
                for (size_t o = 0; o < n; o += 256) {
                    const int m = (int)std::min((size_t)256, n - o);
                    const float* ins[2] = {outL.data() + o, outR.data() + o};
                    float* outs[2] = {outL.data() + o, outR.data() + o};
                    st->process(ins, outs, m);
                }
                const Buf refL = rl.run(l), refR = rr.run(r);
                for (size_t i = 0; i < n; ++i)
                    worst = std::max(worst, (double)std::max(std::fabs(outL[i] - refL[i]), std::fabs(outR[i] - refR[i])));
            }
            std::printf("  stereo -> silence and mono -> stereo hand-off: max error vs per-channel processing %.1e\n", worst);
            TK_CHECK(worst < 1e-6, "mono/stereo hand-off changes a channel (%.2e)", worst);
        }
    }
    if (tk::section("blocks", 10)) {
        // block-size invariance (odd sizes in place) at 44.1 and 192 kHz, gate + drive + BRIGHT on, bit-exact vs 256
        {
            int bad = 0, item = 0;
            for (double fs : {44100.0, 192000.0}) {
                Buf in = riffA(scl::tuningHz(5), fs);
                in.resize((size_t)(1.0 * fs));
                addNoise(in, fs, 9);
                Buf inR = in;
                for (size_t i = 0; i < inR.size(); ++i) inR[i] *= 0.7f;
                auto runBlocks = [&](int bs) {
                    std::unique_ptr<PluginCore> c(createPluginCore());
                    c->prepare(fs, 4096);
                    c->setParam(pGate, gateV(-48)); c->setParam(pDrive, 0.5f); c->setParam(pBright, 1.f);
                    c->setParam(pTuning, tuningV(5));
                    c->setParam(pMid, 0.8f); c->setParam(pLowCut, 0.4f);
                    Buf l = in, r = inR, ol(in.size()), orr(in.size());
                    const bool inPlace = bs % 2 == 1;
                    for (size_t o = 0; o < in.size(); o += (size_t)bs) {
                        const int m = (int)std::min((size_t)bs, in.size() - o);
                        const float* ins[2] = {l.data() + o, r.data() + o};
                        float* outs[2] = {inPlace ? l.data() + o : ol.data() + o, inPlace ? r.data() + o : orr.data() + o};
                        c->process(ins, outs, m);
                    }
                    if (inPlace) { ol = l; orr = r; }
                    ol.insert(ol.end(), orr.begin(), orr.end());
                    return ol;
                };
                Buf ref;
                for (int bs : {1, 7, 63, 65, 4096}) {
                    if (!tk::mine(item++)) continue;
                    if (ref.empty()) ref = runBlocks(256);
                    bad += runBlocks(bs) != ref;
                }
            }
            std::printf("  block sizes 1/7/63/65/4096 (odd in place) at 44.1 and 192 kHz: %d of 10 differ from 256\n", bad);
            TK_CHECK(bad == 0, "output depends on the block size");
        }
    }
    if (tk::section("extremes", 4 * 256)) {
        // extremes: all 256 on/off combinations of the eight controls, +12 dBFS D1 input, at 4 rates
        {
            bool ok = true;
            double pk = 0;
            int item = 0;
            for (double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
                Buf x = sine(fs, scl::tuningHz(14), 2.0, 0.25);   // + the 3 kHz tone: +12 dBFS peak
                for (size_t i = 0; i < x.size(); ++i) x[i] += (float)(2.0 * std::sin(2 * PI * 3000.0 * (double)i / fs));
                for (int m = 0; m < 256; ++m) {
                    if (!tk::mine(item++)) continue;
                    Plug p(fs);
                    for (int i = 0; i < kNP; ++i) p->setParam(i, (m >> i) & 1 ? 1.f : 0.f);
                    const Buf o = p.run(x);
                    for (float v : o) { if (!std::isfinite(v)) ok = false; pk = std::max(pk, (double)std::fabs(v)); }
                }
            }
            std::printf("  256 extreme control combinations x 4 rates at +12 dBFS: finite %s, peak %+.1f dBFS\n", ok ? "yes" : "NO",
                        20 * std::log10(pk));
            TK_CHECK(ok && pk <= 4.0 * std::pow(10.0, 24.0 / 20.0), "extremes test failed");   // input + 18 dB BOOST + 6 dB
        }
    }

    // ---------------------------------------------------------------- 1.1: old sessions
    if (tk::section("oldsessions")) {
        std::printf("sessions saved by 1.0.0\n");
        const Buf x = oldSignal();
        for (const OldSession& o : kOld) {
            std::vector<uint8_t> st;
            for (const char* h = o.hex; *h; h += 2) { unsigned b = 0; std::sscanf(h, "%2x", &b); st.push_back((uint8_t)b); }
            Plug p;
            p->loadProgram(7);            // something else first: nothing of it may survive
            p->setParam(pLowCut, 0.9f);
            TK_CHECK(p->loadState(st.data(), st.size()), "a 1.0.0 state does not load");
            TK_CHECK(p->currentProgram() == o.program, "program %d, was %d", p->currentProgram(), o.program);
            for (int i = 0; i < 6; ++i) TK_CHECK(p->param(i) == o.v[i], "%s: %s is %.6f, was %.6f", kPresetNames[o.program], p->info(i).name, p->param(i), o.v[i]);
            TK_CHECK(scl::midDb(p->param(pMid)) == 0.0 && p->param(pLowCut) == 0.f, "MID or LOW CUT is not neutral in an old session");
            p->reset();
            const Buf y = p.run(x);
            double m[5] = {tk::rmsDb(y, 4800, y.size())}, worst = 0;
            const double fc[4] = {80, 300, 1200, 4500};
            for (int k = 0; k < 4; ++k) {
                dsp::SVF b;
                b.bp(fc[k], 1.0, FS);
                Buf z = y;
                for (float& v : z) v = (float)b.tick(v);
                m[k + 1] = tk::rmsDb(z, 4800, z.size());
            }
            for (int k = 0; k < 5; ++k) worst = std::max(worst, std::fabs(m[k] - o.level[k]));
            std::printf("  %-13s %-3s level %.2f dBFS, worst band %.3f dB off 1.0.0\n", kPresetNames[o.program], scl::tuningName(scl::tuningIndex(o.v[5])), m[0], worst);
            TK_CHECK(worst <= 0.03, "%s sounds different from 1.0.0 (%.2f dB)", kPresetNames[o.program], worst);
        }
    }

    // ---------------------------------------------------------------- 1.1: moving controls
    if (tk::section("moves", 6)) {
        std::printf("controls that move\n");
        // everything glides on its own clock, not on the host's blocks (a lone TIGHT jump used to take 12 ms at block 1, 99 ms at 64)
        {
            Buf in = riffA(scl::tuningHz(2), FS);
            in.resize((size_t)(1.6 * FS));
            const std::vector<Move> mv = {{9600, pTight, 1.f}, {9600, pLowCut, 0.8f}, {19203, pMid, 1.f}, {24000, pDrive, 0.6f}, {24001, pBoost, 0.3f},
                                          {33000, pTuning, 1.f}, {40000, pBright, 1.f}, {40300, pBright, 0.f}, {52007, pMid, 0.5f}, {52100, pLowCut, 0.f}};
            auto go = [&](int bs) { Plug p; p->setParam(pGate, gateV(-54)); return runMoves(p.get(), in, bs, mv); };
            Buf ref;
            int item = 0;
            for (int bs : {1, 7, 13, 100, 511}) {
                if (!tk::mine(item++)) continue;
                if (ref.empty()) ref = go(64);
                const Buf o = go(bs);
                double d = 0;
                for (size_t i = 0; i < o.size(); ++i) d = std::max(d, (double)std::fabs(o[i] - ref[i]));
                std::printf("  block %3d vs 64 while everything moves: largest difference %.1f dBFS\n", bs, 20 * std::log10(d + 1e-12));
                TK_CHECK(d <= 1e-5, "the block size changes how controls glide (%.1f dBFS at block %d)", 20 * std::log10(d), bs);
            }
        }
        if (tk::mine(5)) {
            // BRIGHT turned back within its own 20 ms fade
            const Buf in = sine(FS, 220.0, 0.25, 0.6);
            auto hf = [&](std::vector<Move> mv) { Plug p; return hfPeakDb(runMoves(p.get(), in, 64, mv), 14000, in.size(), FS); };
            const double one = hf({{14400, pBright, 1.f}});
            for (int ms : {2, 4, 8, 12, 19})
                for (int dir = 0; dir < 2; ++dir) {
                    const float a = dir ? 0.f : 1.f;
                    std::vector<Move> mv = {{14400, pBright, a}, {14400 + (size_t)(48 * ms), pBright, 1.f - a}};
                    if (dir) mv.insert(mv.begin(), {0, pBright, 1.f});
                    const double v = hf(mv);
                    TK_CHECK(v <= std::max(-70.0, one + 6.0), "BRIGHT clicks when turned back after %d ms (%.1f dBFS above 8 kHz)", ms, v);
                    if (!dir) std::printf("  BRIGHT on and off again after %2d ms: %.1f dBFS above 8 kHz (single toggle %.1f)\n", ms, v, one);
                }
            // MID / LOW CUT through their whole range on a low note, and MID in and out of its neutral centre
            const Buf low = sine(FS, 110.0, 0.25, 0.8);
            const std::vector<std::vector<Move>> jumps = {{{14400, pMid, 1.f}, {24000, pMid, 0.f}}, {{14400, pMid, 0.f}, {24000, pMid, 0.5f}},
                                                          {{14400, pLowCut, 1.f}, {24000, pLowCut, 0.f}}};
            for (size_t k = 0; k < jumps.size(); ++k) {
                Plug p;
                const double v = hfPeakDb(runMoves(p.get(), low, 64, jumps[k]), 14000, low.size(), FS);
                std::printf("  %s jumps: %.1f dBFS above 8 kHz\n", k < 2 ? "MID" : "LOW CUT", v);
                TK_CHECK(v <= -60.0, "%s zipper %.1f dBFS", k < 2 ? "MID" : "LOW CUT", v);
            }
            // neutral MID is out of the signal path again
            Plug a, b;
            const Buf oa = runMoves(a.get(), low, 64, {{4800, pMid, 0.9f}, {9600, pMid, 0.5f}}), ob = runMoves(b.get(), low, 64, {});
            double d = 0;
            for (size_t i = 36000; i < low.size(); ++i) d = std::max(d, (double)std::fabs(oa[i] - ob[i]));
            TK_CHECK(d <= 1e-5, "MID back at 0 dB still colours the sound (%.2e)", d);
        }
    }

    // ---------------------------------------------------------------- 1.1: bad input
    if (tk::section("badinput")) {
        std::printf("bad input\n");
        const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
        const struct { const char* n; float v; int len; } cases[] = {{"one NaN", nan, 1}, {"50 ms NaN", nan, 2400}, {"-Inf", -inf, 1}, {"1e30", 1e30f, 1}, {"50 ms 1e30", 1e30f, 2400}, {"1e8 spike", 1e8f, 1}};
        for (const auto& c : cases)
            for (int side = 0; side < 2; ++side) {        // both channels, then only the right one
                Plug p, q;
                for (Plug* k : {&p, &q}) { (*k)->setParam(pDrive, 0.5f); (*k)->setParam(pMid, 0.8f); (*k)->setParam(pLowCut, 0.3f); }
                Buf l = riffA(scl::tuningHz(2), FS), r = l;
                const size_t at = 24007;
                Buf cl = l, cr = r;                        // the undisturbed run has silence there
                for (int i = 0; i < c.len; ++i) { r[at + (size_t)i] = c.v; cr[at + (size_t)i] = 0.f; if (!side) { l[at + (size_t)i] = c.v; cl[at + (size_t)i] = 0.f; } }
                auto go = [](Plug& pl, Buf& a, Buf& b) {
                    for (size_t o = 0; o < a.size(); o += 256) {
                        const int m = (int)std::min<size_t>(256, a.size() - o);
                        const float* ins[2] = {a.data() + o, b.data() + o};
                        float* outs[2] = {a.data() + o, b.data() + o};
                        pl->process(ins, outs, m);
                    }
                };
                go(p, l, r);
                go(q, cl, cr);
                const size_t end = at + (size_t)c.len;
                double d = 0;
                size_t loud = end;
                for (size_t i = end; i < l.size(); ++i) {
                    if (std::fabs(r[i]) > 2.f) loud = i;
                    if (i > end + (size_t)(0.5 * FS)) d = std::max(d, (double)std::max(std::fabs(l[i] - cl[i]), std::fabs(r[i] - cr[i])));
                }
                std::printf("  %-10s %s: finite %s, above +6 dBFS for %.0f ms after it, 0.5 s later within %.1e of an undisturbed run\n", c.n, side ? "right" : "both ",
                            tk::allFinite(l) && tk::allFinite(r) ? "yes" : "NO", (double)(loud - end) / FS * 1000.0, d);
                TK_CHECK(tk::allFinite(l) && tk::allFinite(r), "%s comes out again", c.n);
                TK_CHECK(d <= 1e-3, "%s: the sound does not come back (%.2e)", c.n, d);
                TK_CHECK((double)(loud - end) / FS <= 0.1, "%s rings for %.0f ms", c.n, (double)(loud - end) / FS * 1000.0);
            }
    }

    // ---------------------------------------------------------------- 1.1: LEARN and the read-outs for the editor
    if (tk::section("learn")) {
        std::printf("LEARN: the open low string sets TUNING\n");
        int wrong = 0, n = 0;
        std::vector<float> rec((size_t)scl::Engine::kLearnSize);
        for (double fs : {44100.0, 48000.0, 96000.0})
            for (int t = 0; t < 15; ++t)
                for (int k = 0; k < (fs == 48000.0 ? 6 : 1); ++k) {
                    const double f = scl::tuningHz(t) * std::pow(2.0, (k - 2.5) * 12.0 / 1200.0);   // up to +-30 cents out
                    Buf x = renderNotes({{0.02, f, 2.0, false, 1.0}}, 0.5, fs, (unsigned)(50 + k));
                    normalizePeak(x, -18.0);
                    addNoise(x, fs, (unsigned)k);
                    Plug p(fs);
                    p->setParam(pGate, 1.f);      // recording ignores the gate
                    scl::Engine* e = scalpelEngine(p.get());
                    e->learnStart();
                    p.run(x);
                    const int len = e->learnRead(rec.data());
                    double hz = 0;
                    const int got = scl::detectTuning(rec.data(), len, e->learnRate(), &hz);
                    ++n;
                    if (got != t || std::fabs(1200 * std::log2(hz / f)) > 12) { ++wrong; std::printf("  %s at %.0f Hz (%.2f Hz): heard %d, %.2f Hz\n", scl::tuningName(t), fs, f, got, hz); }
                }
        std::printf("  %d of %d strings wrong\n", wrong, n);
        TK_CHECK(wrong == 0, "LEARN hears the wrong string");
        std::mt19937 rng(3);
        std::normal_distribution<float> g(0.f, 0.05f);
        for (float& v : rec) v = g(rng);
        TK_CHECK(scl::detectTuning(rec.data(), (int)rec.size(), 6000.0) == -1, "noise is a string");
        std::fill(rec.begin(), rec.end(), 0.f);
        TK_CHECK(scl::detectTuning(rec.data(), (int)rec.size(), 6000.0) == -1, "silence is a string");
        TK_CHECK(scl::detectTuning(rec.data(), 100, 6000.0) == -1, "100 samples are a string");
        for (double f : {30.87, 29.14, 27.5}) {    // B0, A#0, A0: heard, but below the range
            Buf x = renderNotes({{0.02, f, 2.0, false, 1.0}}, 0.5, FS, 50);
            normalizePeak(x, -18.0);
            addNoise(x, FS, 1);
            Plug p;
            scl::Engine* e = scalpelEngine(p.get());
            e->learnStart();
            p.run(x);
            double hz = 0;
            const int got = scl::detectTuning(rec.data(), e->learnRead(rec.data()), e->learnRate(), &hz);
            TK_CHECK(got == scl::kBelowTunings && std::fabs(1200 * std::log2(hz / f)) < 12, "%.2f Hz: heard %d, %.2f Hz", f, got, hz);
        }
        int chords = 0;                            // a power chord repeats at half or a third of its root: not a string
        for (int kind = 0; kind < 2; ++kind)
            for (int t = -7; t < 8; ++t) {         // roots B2 .. A1
                const double f = scl::tuningHz(t);
                Buf x = kind ? renderNotes({{0.0, f, 2.0, false, 1.0}, {0.004, f * 1.3348, 2.0, false, 0.9}}, 1.0, FS, 5, 2) : riffB(f, FS, 1.0);
                addNoise(x, FS, 2);
                Plug p;
                scl::Engine* e = scalpelEngine(p.get());
                e->learnStart();
                p.run(x);
                double hz = 0;
                const int got = scl::detectTuning(rec.data(), e->learnRead(rec.data()), e->learnRate(), &hz);
                if (got == -1 || (kind == 0 && got == t)) continue;                    // (the root itself is right)
                ++chords;
                std::printf("  %s on %.1f Hz: heard %d, %.1f Hz\n", kind ? "fourth" : "power chord", f, got, hz);
            }
        TK_CHECK(chords <= 1, "%d of 30 chords name a wrong string", chords);
        const Buf high = sine(6000.0, 220.0, 0.2, 0.34);
        const int hi = scl::detectTuning(high.data(), (int)high.size(), 6000.0);
        std::printf("  a 220 Hz tone: %d\n", hi);
        TK_CHECK(hi == -1, "a 220 Hz tone is a low string");
        // read-outs
        Plug p;
        p->setParam(pDrive, 1.f);
        scl::Engine* e = scalpelEngine(p.get());
        const Buf in = sine(FS, 440.0, 0.5, 0.2);
        const Buf o = p.run(in);
        TK_CHECK(std::fabs(e->guiInPeak.load() - 0.5) < 0.03, "input meter %.3f", e->guiInPeak.load());
        TK_CHECK(std::fabs(e->guiOutPeak.load() - tk::peakAbs(o, o.size() - 2400)) < 0.05, "output meter %.3f", e->guiOutPeak.load());
        TK_CHECK(e->guiClip.load() > 0.8, "clip read-out %.3f at DRIVE max", e->guiClip.load());
        p->setParam(pDrive, 0.f);
        p->setParam(pGate, 1.f);
        p.run(Buf(96000, 0.f));
        TK_CHECK(e->guiClip.load() < 0.05 && e->guiGateGain.load() < 0.001 && e->guiMuting.load(), "read-outs in silence: clip %.3f, gate %.3f", e->guiClip.load(), e->guiGateGain.load());
    }

    // ---------------------------------------------------------------- 9.13 CPU / latency
    if (tk::section("cpu", 1, tk::Exclusive)) {
        std::printf("9.13 CPU / latency\n");
        Plug p;
        TK_CHECK(p->latencySamples() == 0, "latency");
        const double cpuMono = tk::benchPercent(p.get(), FS, 10);
        // distinct L/R (the hardest case): input precomputed, so only the plugin is timed
        // (tk::benchPercent computes its sine inside the timed loop, which costs about as much as the plugin)
        Plug q;
        q->setParam(pGate, 0.5f);
        q->setParam(pDrive, 0.5f);
        q->setParam(pMid, 0.8f);
        q->setParam(pLowCut, 0.4f);
        const int blocks = (int)(10 * FS / 256);
        Buf srcL((size_t)blocks * 256), srcR(srcL.size());
        for (size_t i = 0; i < srcL.size(); ++i) {
            const double ph = 2 * PI * 73.4 * (double)i / FS;
            srcL[i] = (float)(0.3 * std::sin(ph) + 0.05 * std::sin(7 * ph));
            srcR[i] = (float)(0.3 * std::sin(ph * 1.003) + 0.05 * std::sin(5 * ph));
        }
        Buf l(256), r(256);
        const tk::CpuTimer timer;
        for (int b = 0; b < blocks; ++b) {
            std::memcpy(l.data(), srcL.data() + (size_t)b * 256, 256 * sizeof(float));
            std::memcpy(r.data(), srcR.data() + (size_t)b * 256, 256 * sizeof(float));
            const float* ins[2] = {l.data(), r.data()};
            float* outs[2] = {l.data(), r.data()};
            q->process(ins, outs, 256);
        }
        const double cpu = timer.seconds() / 10.0 * 100.0;
        std::printf("  CPU at 48 kHz: %.2f %% distinct L/R (gate, drive, MID and LOW CUT on); tk::benchPercent (mono on stereo, sine "
                    "generation included) %.2f %%; latency 0\n", cpu, cpuMono);
        TK_CHECK(cpu <= 1.0, "CPU %.2f %%", cpu);
        if (cpu > 0.5) std::printf("  note: above the 0.5 %% target (limit 1 %%)\n");
        TK_CHECK(cpuMono <= 1.0, "CPU %.2f %%", cpuMono);
    }

    // ---------------------------------------------------------------- preset report (objective targets per style)
    if (tk::section("presets")) {
        std::printf("Preset report (D2)\n");
        const double f0 = scl::tuningHz(2);
        // Lead Sustain: how long a lead note stays within 12 dB of its start through REF-MID, vs bypass
        {
            std::vector<NoteEv> ev = {{0.0, 4 * f0 * 1.335, 3.0, false, 1.0}};
            Buf x = renderNotes(ev, 3.0, FS, 51);
            normalizePeak(x, -12.0);
            auto sustain = [&](const Buf& o) {
                const double ref = rms(o, (size_t)(0.05 * FS), (size_t)(0.15 * FS));
                for (size_t s = (size_t)(0.15 * FS); s + 4800 < o.size(); s += 2400)
                    if (rms(o, s, s + 4800) < ref * 0.25) return (double)s / FS;
                return (double)o.size() / FS;
            };
            const double by = sustain(refAmp(x, REF_MID, FS)), le = sustain(refAmp(pedal(x, 2, PR_LEAD), REF_MID, FS));
            const double mo = sustain(refAmp(pedal(x, 2, PR_MODERN), REF_MID, FS));
            // the decay itself, over 2.3 s
            auto drop = [&](int pr) { const Buf o = refAmp(pedal(x, 2, pr), REF_MID, FS); return 20 * std::log10(rms(o, (size_t)(0.1 * FS), (size_t)(0.2 * FS)) / rms(o, (size_t)(2.4 * FS), (size_t)(2.5 * FS))); };
            const double dm = drop(PR_MODERN), dl = drop(PR_LEAD), de = drop(PR_ENDLESS);
            std::printf("  a lead note loses %.1f dB in 2.3 s with Modern Tight, %.1f with Lead Sustain, %.1f with Endless Lead\n", dm, dl, de);
            TK_CHECK(dl <= dm - 5.0 && de <= dl, "the lead presets do not sustain (%.1f / %.1f / %.1f dB)", dm, dl, de);
            std::printf("  Lead Sustain: note stays within 12 dB for %.2f s (bypass %.2f s, Modern Tight %.2f s)\n", le, by, mo);
            TK_CHECK(le > by && le >= mo, "Lead Sustain does not add sustain");
        }
        // Surgical: silence between chugs (gap residual relative to the chugs) through REF-HI
        {
            Buf x = riffA(f0, FS);
            addNoise(x, FS, 61);
            const Buf om = refAmp(pedal(x, 2, PR_MODERN), REF_HI, FS), os = refAmp(pedal(x, 2, PR_SURGICAL), REF_HI, FS);
            // the rest at steps 28..29 of the pattern (after the chug on step 27)
            const size_t a = (size_t)((28 * k16 + 0.06) * FS), b = (size_t)(30 * k16 * FS);
            const double gm = 20 * std::log10(rms(om, a, b) / rms(om)), gs = 20 * std::log10(rms(os, a, b) / rms(os) + 1e-9);
            std::printf("  Surgical: rest after the last chug %.1f dB below the riff (Modern Tight, no gate: %.1f dB)\n", -gs, -gm);
            TK_CHECK(gs < gm - 20.0, "Surgical gate does not clear the rest");
        }
        // Funk Cutting: hum between scratches through REF-CLEAN
        {
            Buf x = riffE(2 * f0, FS);
            x.resize(x.size() + (size_t)(0.5 * FS), 0.f);
            addNoise(x, FS, 71);
            const Buf o = refAmp(pedal(x, 2, PR_FUNK), REF_CLEAN, FS), ob = refAmp(x, REF_CLEAN, FS);
            const size_t s = x.size() - (size_t)(0.3 * FS);
            std::printf("  Funk Cutting: hum after the phrase %.1f dBFS (bypass %.1f dBFS)\n", 20 * std::log10(rms(o, s, x.size()) + 1e-12),
                        20 * std::log10(rms(ob, s, x.size())));
            TK_CHECK(rms(o, s, x.size()) < rms(ob, s, x.size()) * 0.1, "Funk Cutting leaves hum");
        }
        // Bass Bite: grit on top, the lows kept, as its text says (a bass line from E1 up, pedal output against the dry bass)
        {
            Buf x = renderNotes({{0.0, 41.20, 0.8, false, 1.0}, {0.8, 49.00, 0.4, false, 0.9}, {1.2, 55.00, 0.4, false, 0.9}, {1.6, 41.20, 0.4, true, 0.8},
                                 {2.0, 61.74, 0.5, false, 0.9}, {2.5, 73.42, 0.5, false, 0.9}, {3.0, 41.20, 1.0, false, 1.0}}, 4.0, FS, 81);
            normalizePeak(x, -12.0);
            for (int tune : {14, 2}) {   // D1, as the text asks for, and D2, where a new instance stands
                const Buf o = pedal(x, tune, PR_BASS);
                double g[3];
                const double band[3][2] = {{25, 50}, {50, 100}, {1000, 4000}};
                for (int k = 0; k < 3; ++k) g[k] = db(energy(bandpass(o, band[k][0], band[k][1], FS), 0, o.size()) / energy(bandpass(x, band[k][0], band[k][1], FS), 0, x.size()));
                const double pk = 20 * std::log10(tk::peakAbs(o));
                std::printf("  Bass Bite, TUNING %s: 25-50 Hz %+.1f dB, 50-100 Hz %+.1f dB, 1-4 kHz %+.1f dB against the dry bass, peak %.1f dBFS\n", scl::tuningName(tune), g[0], g[1], g[2], pk);
                if (tune == 14) TK_CHECK(g[0] >= 0.0 && g[1] >= 0.0, "Bass Bite takes lows from a bass (%+.1f / %+.1f dB)", g[0], g[1]);
                else TK_CHECK(g[0] >= -3.5 && g[1] >= 0.0, "Bass Bite at TUNING D2 takes lows from a bass (%+.1f / %+.1f dB)", g[0], g[1]);
                TK_CHECK(g[2] >= g[1] + 6.0, "Bass Bite has no bite (1-4 kHz %+.1f dB)", g[2]);
                TK_CHECK(pk <= -3.0, "Bass Bite peaks at %.1f dBFS", pk);
            }
        }
        // level: the styles for clean amps must not drop below bypass or jump out; behind a driven amp every style ends up equally loud
        {
            Buf x = tk::guitar(FS, (size_t)(3 * FS));   // a representative riff level
            normalizePeak(x, -10.0);
            double lo = 1e9, hi = -1e9;
            const Buf bc = refAmp(x, REF_CLEAN, FS);
            for (int pr = 0; pr < kPresets; ++pr) {
                const Buf o = pedal(x, 2, pr), am = refAmp(o, REF_MID, FS), cl = refAmp(o, REF_CLEAN, FS);
                const double v = tk::lufs(am, am, FS), c = tk::lufs(cl, cl, FS) - tk::lufs(bc, bc, FS);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
                std::printf("  %-14s after REF-MID %.1f LUFS, after REF-CLEAN %+.1f LU vs bypass\n", kPresetNames[pr], v, c);
                if (pr == PR_FUNK || pr == PR_EDGE || pr == PR_BASS) TK_CHECK(std::fabs(c) <= 3.0, "%s is %+.1f LU against bypass on a clean amp", kPresetNames[pr], c);
            }
            TK_CHECK(hi - lo <= 3.0, "presets differ by %.1f LU after the amp", hi - lo);
        }
        // no two styles may sound the same behind both amps
        {
            Buf x = riffA(f0, FS);
            const Buf b2 = riffB(f0, FS, 2.0);
            x.insert(x.end(), b2.begin(), b2.end());
            std::vector<std::vector<double>> t[2];
            for (int pr = 0; pr < kPresets; ++pr)
                for (int k = 0; k < 2; ++k) t[k].push_back(thirdOctave(refAmp(pedal(x, 2, pr), k ? REF_CLEAN : REF_MID, FS), FS));
            double least = 1e9;
            int a = 0, b = 0;
            for (int i = 0; i < kPresets; ++i) for (int k = 0; k < i; ++k) { const double d = std::max(lsd(t[0][(size_t)i], t[0][(size_t)k]), lsd(t[1][(size_t)i], t[1][(size_t)k])); if (d < least) { least = d; a = k; b = i; } }
            std::printf("  most similar styles (the larger difference of REF-MID and REF-CLEAN): %s / %s, %.2f dB\n", kPresetNames[a], kPresetNames[b], least);
            TK_CHECK(least >= 0.5, "%s and %s are nearly the same (%.2f dB)", kPresetNames[a], kPresetNames[b], least);
        }
    }

    // ---------------------------------------------------------------- 9.14 GUI
    if (tk::section("gui")) {
        std::printf("9.14 GUI\n");
        Plug p;
        p.run(riffA(scl::tuningHz(2), FS));   // meter has something to show
        TK_CHECK(tk::knobsWithoutHelp(p.get()) == 0, "%d params without help", tk::knobsWithoutHelp(p.get()));
        TK_CHECK(tk::checkKnobLayout(p.get()) == 0, "knob layout problems (see above)");
        TK_CHECK(tk::screenshot(p.get(), shot), "screenshot failed");
        TK_CHECK(tk::screenshot(p.get(), variant("_tooltip.bmp").c_str(), 50, 182), "tooltip screenshot failed");
        TK_CHECK(tk::screenshot(p.get(), variant("_display_tooltip.bmp").c_str(), 120, 70), "display tooltip failed");
        TK_CHECK(tk::screenshot(p.get(), variant("_active.bmp").c_str(), 170, 182, false), "active screenshot failed");
        Plug g;
        g->loadProgram(PR_SURGICAL);
        g->setParam(pTuning, tuningV(10));
        g.run(Buf(4800, 0.f));   // gate muting on silence -> GATE LED, dim curve
        TK_CHECK(tk::screenshot(g.get(), variant("_surgical.bmp").c_str()), "surgical screenshot failed");
        TK_CHECK(tk::screenshot(g.get(), variant("_tuning_active.bmp").c_str(), 350, 182, false), "tuning screenshot failed");
    }

    // what the editor does by itself: LEARN, click-to-cut, the display tap, preset notes
    if (tk::section("editor")) {
        std::printf("editor\n");
        // one 30 Hz frame: audio, tick, paint. Returns the finished picture.
        struct Frames {
            Plug p;
            std::unique_ptr<gui::Editor> e;
            size_t at = 0;
            Frames() : e(p->createEditor()) { e->renderFrame(); }
            PluginCore* operator->() { return p.get(); }
            PluginCore* get() { return p.get(); }
            const std::vector<uint32_t>& frame(const Buf& x) {
                Buf b(1600, 0.f);
                for (float& v : b) v = at < x.size() ? x[at++] : 0.f;
                p.run(b);
                e->simulateTicks(1);
                return e->renderFrame();
            }
            void click(int x, int y) { e->simulateMove(x, y); e->simulatePress(x, y); e->simulateRelease(); }
        };
        const int kGateX = 290, kTuneX = 350, kLearnY = 228;
        auto noise = [](double db, size_t n) {
            std::mt19937 rng(11);
            std::normal_distribution<float> g(0.f, (float)std::pow(10.0, db / 20));
            Buf x(n);
            for (float& v : x) v = g(rng);
            return x;
        };
        for (int t : {0, 7, 14}) {                 // LEARN sets TUNING from one plucked string, and undo takes it back
            Frames f;
            f->setParam(pTuning, tuningV(3));
            f.click(kTuneX, kLearnY);
            Buf x = renderNotes({{0.4, scl::tuningHz(t), 2.5, false, 1.0}}, 3.0, FS, 5);
            normalizePeak(x, -15.0);
            addNoise(x, FS, 6);
            int n = 0;
            while (n < 90 && scl::tuningIndex(f->param(pTuning)) == 3) { f.frame(x); ++n; }
            std::printf("  LEARN heard %s after %d frames (note at 12)\n", scl::tuningName(scl::tuningIndex(f->param(pTuning))), n);
            TK_CHECK(scl::tuningIndex(f->param(pTuning)) == t, "LEARN set TUNING to %s, not %s", scl::tuningName(scl::tuningIndex(f->param(pTuning))), scl::tuningName(t));
            TK_CHECK(!scalpelEngine(f.get())->learning(), "the recorder still runs");
            f.e->undo();
            TK_CHECK(scl::tuningIndex(f->param(pTuning)) == 3, "undo after LEARN");
        }
        for (double hz : {30.87, 27.5}) {          // a string below D1: the closest setting, not "no string heard"
            Frames f;
            f.click(kTuneX, kLearnY);
            Buf x = renderNotes({{0.4, hz, 2.5, false, 1.0}}, 3.0, FS, 5);
            normalizePeak(x, -15.0);
            addNoise(x, FS, 6);
            for (int i = 0; i < 90; ++i) f.frame(x);
            TK_CHECK(scl::tuningIndex(f->param(pTuning)) == 14, "%.1f Hz set TUNING to %s", hz, scl::tuningName(scl::tuningIndex(f->param(pTuning))));
        }
        for (int kind = 0; kind < 3; ++kind)       // a riff names no string; the first lone note after it does
            for (int start = 0; start < 5; ++start) {
                const double f0 = scl::tuningHz(7);
                Buf x;
                for (int k = 0; k < 2; ++k) {
                    Buf r;
                    if (kind == 0) r = riffA(f0 * (k ? 1.1892 : 1.0), FS, nullptr, 21);
                    else if (kind == 1) r = riffE(f0 * (k ? 1.3348 : 1.0), FS);
                    else {                                                  // open notes that follow each other without a rest
                        std::vector<NoteEv> ev;
                        for (int i = 0; i < 8; ++i) ev.push_back({i * 0.5, f0 * std::pow(2.0, ((i * 5 + k) % 7) / 12.0), 0.49, false, 1.0});
                        r = renderNotes(ev, 4.0, FS, 23);
                        normalizePeak(r, -12.0);
                    }
                    x.insert(x.end(), r.begin(), r.end());
                }
                x.erase(x.begin(), x.begin() + start * 7000);
                const int riff = (int)(x.size() / 1600);
                Buf note = renderNotes({{0.4, scl::tuningHz(9), 2.5, false, 1.0}}, 2.0, FS, 5);
                normalizePeak(note, -15.0);
                x.insert(x.end(), note.begin(), note.end());
                addNoise(x, FS, 6);
                Frames f;
                f.click(kTuneX, kLearnY);
                for (int i = 0; i < riff; ++i) f.frame(x);
                TK_CHECK(f->param(pTuning) == tuningV(2) && !f.e->canUndo(), "riff %d from %d: LEARN set TUNING to %s", kind, start,
                         scl::tuningName(scl::tuningIndex(f->param(pTuning))));
                for (int i = 0; i < 60; ++i) f.frame(x);
                TK_CHECK(scl::tuningIndex(f->param(pTuning)) == 9, "riff %d from %d: the note after it set %s", kind, start,
                         scl::tuningName(scl::tuningIndex(f->param(pTuning))));
            }
        {   // heart monitor: every pick is one beat, at any DRIVE; a ringing string and steady noise are none
            std::vector<size_t> on;
            Buf x = riffA(scl::tuningHz(2), FS, &on);
            addNoise(x, FS, 8);
            int least = 1 << 30, most = 0;
            for (int pr = 0; pr < kPresets; ++pr) {
                Frames f;
                f->loadProgram(pr);
                for (int i = 0; i < (int)(x.size() / 1600); ++i) f.frame(x);
                const int n = scalpelBeats(f.e.get());
                least = std::min(least, n);
                most = std::max(most, n);
            }
            std::printf("  heart monitor: %d..%d beats over all presets for %d picks\n", least, most, (int)on.size());
            TK_CHECK(least == most, "the preset changes the number of beats (%d..%d)", least, most);
            TK_CHECK(least >= (int)on.size() - 2 && most <= (int)on.size() + 1, "%d..%d beats for %d picks", least, most, (int)on.size());
            for (int t : {0, 7, 14}) {
                Frames f;
                f->loadProgram(PR_ENDLESS);
                Buf y = renderNotes({{0.4, scl::tuningHz(t), 2.5, false, 1.0}}, 3.0, FS, 5);
                normalizePeak(y, -12.0);
                addNoise(y, FS, 9);
                for (int i = 0; i < 88; ++i) f.frame(y);
                TK_CHECK(scalpelBeats(f.e.get()) == 1, "one %s note: %d beats", scl::tuningName(t), scalpelBeats(f.e.get()));
            }
            Frames f;
            f->setParam(pBoost, 1.f);
            f->setParam(pDrive, 1.f);
            const Buf h = noise(-45, 48000 * 4);
            for (int i = 0; i < 118; ++i) f.frame(h);
            TK_CHECK(scalpelBeats(f.e.get()) <= 1, "steady noise: %d beats", scalpelBeats(f.e.get()));
        }
        {   // nobody plays: TUNING stays
            Frames f;
            f.click(kTuneX, kLearnY);
            const Buf x = noise(-70, 48000 * 16);
            for (int i = 0; i < 460; ++i) f.frame(x);
            TK_CHECK(f->param(pTuning) == tuningV(2) && !scalpelEngine(f.get())->learning() && !f.e->canUndo(), "LEARN without a string");
            f.click(kTuneX, kLearnY);
            f.click(kTuneX, kLearnY);
            TK_CHECK(!scalpelEngine(f.get())->learning(), "a second click must stop LEARN");
            f.click(kTuneX, kLearnY);
            f.e.reset();
            TK_CHECK(!scalpelEngine(f.get())->learning(), "closing the editor must stop LEARN");
        }
        for (double db : {-80.0, -66.0, -58.0}) {  // LEARN sets GATE above the noise: the noise mutes, a note opens it
            Frames f;
            Buf x = renderNotes({{0.0, scl::tuningHz(2), 1.2, false, 1.0}}, 1.6, FS, 7);   // a note still rings after the click
            normalizePeak(x, -12.0);
            x.resize(48000 * 12, 0.f);
            const Buf h = noise(db, x.size());
            for (size_t i = 0; i < x.size(); ++i) x[i] += h[i];
            f.click(kGateX, kLearnY);
            int n = 0;
            while (n < 320 && f->param(pGate) == 0.f) { f.frame(x); ++n; }
            const float v = f->param(pGate);
            std::printf("  LEARN with noise at %.0f dBFS rms: gate %.1f dB after %d frames\n", db, scl::gateThresholdDb(v), n);
            TK_CHECK(scl::gateOn(v), "LEARN did not set the gate");
            int muted = 0;
            for (int i = 0; i < 60; ++i) { f.frame(x); if (i >= 20) muted += scalpelEngine(f.get())->guiMuting.load(); }
            TK_CHECK(muted == 40, "noise at %.0f dBFS is not muted after LEARN (%d of 40)", db, muted);
            TK_CHECK(scl::gateThresholdDb(v) < std::max(-77.0, db + 26.0), "gate %.1f dB is far above noise at %.0f", scl::gateThresholdDb(v), db);
        }
        {   // too loud to be noise: GATE stays
            Frames f;
            f.click(kGateX, kLearnY);
            const Buf x = noise(-25, 48000 * 12);
            for (int i = 0; i < 320; ++i) f.frame(x);
            TK_CHECK(f->param(pGate) == 0.f, "LEARN took a loud signal for noise");
        }
        for (int tune : {0, 2, 14})                // a click in the display puts the corner under the mouse
            for (int x = 100; x <= 180; x += 20) {
                Frames f;
                f->setParam(pTuning, tuningV(tune));
                f.click(x, 70);
                const double want = 30.0 * std::pow(10000.0 / 30.0, (x - 28) / 235.0), lo = scl::cornerHz(0, scl::tuningHz(tune)), hi = scl::cornerHz(1, scl::tuningHz(tune));
                const double got = scl::cornerHz(f->param(pTight), scl::tuningHz(tune)), aim = std::max(lo, std::min(hi, want));
                TK_CHECK(std::fabs(std::log2(got / aim)) < 0.01, "click at %.0f Hz put the corner at %.0f", want, got);
                TK_CHECK(std::fabs(f->param(pTight) - 0.5f) < 1e-4f || f.e->canUndo(), "click-to-cut has no undo");
            }
        {   // same audio, same picture; and the picture moves with the audio
            Frames a, b;
            const Buf x = riffA(scl::tuningHz(2), FS);
            bool same = true;
            int moved = 0;
            std::vector<uint32_t> last;
            for (int i = 0; i < 60; ++i) {
                const std::vector<uint32_t> pa = a.frame(x);
                same = same && pa == b.frame(x);
                moved += pa != last;
                last = pa;
            }
            TK_CHECK(same, "two editors with the same audio differ");
            TK_CHECK(moved >= 58, "only %d of 60 frames changed", moved);
        }
        {   // display tap: rate, levels, and the same at every block size and sample rate
            for (double fs : {22050.0, 44100.0, 48000.0, 96000.0, 192000.0}) {
                const Buf x = sine(fs, 500.0, 0.25, 1.0);
                for (int block : {1, 37, 512, 4096}) {
                    Plug p(fs);
                    scl::Engine* e = scalpelEngine(p.get());
                    const uint32_t s0 = e->slicePos(), t0 = e->tapPos();
                    Buf o(x.size());
                    for (size_t i = 0; i < x.size(); i += (size_t)block) {
                        const int m = (int)std::min((size_t)block, x.size() - i);
                        const float* in[2] = {&x[i], &x[i]};
                        Buf r((size_t)m);
                        float* out[2] = {&o[i], r.data()};
                        p->process(in, out, m);
                    }
                    const int slices = (int)(e->slicePos() - s0);
                    const double sec = (e->tapPos() - t0) / e->tapRate();
                    TK_CHECK(std::abs(slices - 200) <= 1 && std::fabs(sec - 1.0) < 0.001, "tap at %.0f / %d: %d slices, %.4f s", fs, block, slices, sec);
                    const scl::Engine::Slice s = e->slice(e->slicePos() - 1);
                    TK_CHECK(std::fabs(s.hi[0] - 0.25) < 0.01 && std::fabs(s.lo[1] + 0.25) < 0.01, "slice extremes %.3f %.3f", s.lo[1], s.hi[0]);
                    TK_CHECK(std::fabs(s.out - tk::peakAbs(o, o.size() - (size_t)(0.01 * fs))) < 0.02, "slice output %.3f", s.out);
                }
            }
        }
        Frames f;
        for (int i = 0; i < f->numPrograms(); ++i) {   // every preset has a note that fits the browser, and can be reached
            f.e->openBrowser();
            f.e->simulateWheel(40, 60, 99.f);
            const gui::Rect r = f.e->browserRow(i);
            TK_CHECK(r.x1 > r.x0, "%s is not in the list", f->programName(i));
            if (r.x1 <= r.x0) continue;
            f.click((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
            TK_CHECK(f->currentProgram() == i, "%s cannot be chosen", f->programName(i));
            f.e->closeOverlay();
        }
    }

    // ---------------------------------------------------------------- demo renders
    if (tk::section("demos", 4)) {
        std::printf("demo renders -> %s\n", g_demoDir.c_str());
        auto chugMaterial = [&](double f0, unsigned seed) {
            Buf a = riffA(f0, FS, nullptr, seed);
            Buf a2 = riffA(f0, FS, nullptr, seed + 100);
            a.insert(a.end(), a2.begin(), a2.end());
            Buf b = riffB(f0, FS, 2.5);
            a.insert(a.end(), b.begin(), b.end());
            addNoise(a, FS, seed);
            return a;
        };
        int item = 0;
        for (int tune : {2, 5, 10}) {
            if (!tk::mine(item++)) continue;
            const char* tn = scl::tuningName(tune);
            char n1[96], n2[96];
            const Buf di = chugMaterial(scl::tuningHz(tune), 300 + tune);
            const Buf by = refAmp(di, REF_HI, FS);
            const std::string pre = std::string("scalpel_") + tn;
            // amp outputs: bypass, Modern Tight, Surgical, Thick Doom as one loudness-matched group (shared peak gain)
            writeGroup({{pre + "_chug_bypass_hi.wav", refAmp(di, REF_HI, FS)},
                        {pre + "_chug_modern_hi.wav", refAmp(pedal(di, tune, PR_MODERN), REF_HI, FS)},
                        {pre + "_chug_surgical_hi.wav", refAmp(pedal(di, tune, PR_SURGICAL), REF_HI, FS)},
                        {pre + "_chug_doom_hi.wav", refAmp(pedal(di, tune, PR_DOOM), REF_HI, FS)}}, true);
            std::snprintf(n1, sizeof n1, "scalpel_%s_chug_bypass_mid.wav", tn);
            std::snprintf(n2, sizeof n2, "scalpel_%s_chug_modern_mid.wav", tn);
            writePair(n1, refAmp(di, REF_MID, FS), n2, refAmp(pedal(di, tune, PR_MODERN), REF_MID, FS));
            // DI files for re-amping through the Neural amps / Live's Amp: NOT loudness-matched, one shared gain,
            // so the pedal's +12 dB push into the amp is kept (the bypass file is the true DI times this gain)
            const Buf diModern = pedal(di, tune, PR_MODERN);
            const double gDb = writeGroup({{pre + "_di_bypass.wav", di}, {pre + "_di_modern.wav", diModern}}, false);
            std::printf("  %s DI pair: shared gain %+.1f dB, Modern Tight %+.1f dB RMS over bypass\n", tn, gDb,
                        20 * std::log10(rms(diModern) / rms(di)));
        }
        if (tk::mine(3)) {
            Buf lead = riffC(scl::tuningHz(2), FS);
            addNoise(lead, FS, 501);
            // bypass / Modern Tight (DRIVE 0) / Lead Sustain: the last two differ by what DRIVE adds
            writeGroup({{"scalpel_D2_lead_bypass_hi.wav", refAmp(lead, REF_HI, FS)},
                        {"scalpel_D2_lead_modern_hi.wav", refAmp(pedal(lead, 2, PR_MODERN), REF_HI, FS)},
                        {"scalpel_D2_lead_sustain_hi.wav", refAmp(pedal(lead, 2, PR_LEAD), REF_HI, FS)}}, true);
            Buf funk = riffE(2 * scl::tuningHz(2), FS);
            Buf f2 = riffE(2 * scl::tuningHz(2) * 1.335, FS);
            funk.insert(funk.end(), f2.begin(), f2.end());
            addNoise(funk, FS, 502);
            writePair("scalpel_D2_funk_bypass_clean.wav", refAmp(funk, REF_CLEAN, FS), "scalpel_D2_funk_cutting_clean.wav",
                      refAmp(pedal(funk, 2, PR_FUNK), REF_CLEAN, FS));
            const Buf di = chugMaterial(scl::tuningHz(14), 777);
            Plug g;
            g.preset(PR_MODERN, 14);
            g->setParam(pGate, gateV(-54));
            writePair("scalpel_D1_gate_off_hi.wav", refAmp(pedal(di, 14, PR_MODERN), REF_HI, FS), "scalpel_D1_gate_54_hi.wav",
                      refAmp(g.run(di), REF_HI, FS));
        }
    }

    return tk::finish("Scalpel");
}
