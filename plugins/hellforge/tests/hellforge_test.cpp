// Hellforge tests.
// Links the core directly.
//   Hellforge_test.exe            full suite (+ demos + screenshots)
//   Hellforge_test.exe --levels   only the per-patch level / trim report
//   Hellforge_test.exe --calib    measure shaper-input and output trims, write hellforge_calib.inc
//                                 (--only N: one patch; --rest: only the comp make-up of a running riff, all patches)
//   Hellforge_test.exe --demos    only render the demo phrases (--only N, --set k=v, --dir D)
//   Hellforge_test.exe --blocks   only the new engine-block tests
// The parts are tk::section()s (tools/testkit/testkit.h): --list, --only pitch,knobs, --shard 1/8;
// scripts/test.py Hellforge runs them all in parallel.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include "checks.h"
#include "dsp/fft.h"
#include "gui/pixel_gui.h"
#include "hellforge_engine.h"
#include "testkit.h"

hf::Engine* hellforgeEngine(PluginCore* c);

namespace {
using hf::K_ATTACK; using hf::K_CHOP; using hf::K_DRIVE; using hf::K_GRIT; using hf::K_MOTION; using hf::K_PATCH;
using hf::K_RELEASE; using hf::K_SPACE; using hf::K_SUB; using hf::K_TONE; using hf::K_VOLUME;
using hf::K_DOUBLE; using hf::K_PUNCH; using hf::K_CAB;

double FS = 48000.0;
const double BPM = 120.0;
const double RIFF_BPM = 140.0;
std::string gOutDir = ".";
std::vector<std::pair<int, float>> gDemoSet;   // --set k=v (tuning aid for the demo renders)
int gDemoOnly = -1;
std::string gDemoDir = "/../demos";

struct Audio { std::vector<float> L, R; };

size_t sec(double s) { return (size_t)(s * FS); }
double dbOf(double v) { return 20.0 * std::log10(v + 1e-12); }

Audio render(PluginCore* c, const std::vector<MidiEvent>& ev, double seconds, int block = 256, double bpm = BPM) {
    Audio a;
    a.L = tk::runSynth(c, ev, sec(seconds), block, &a.R, bpm, FS);
    return a;
}
int idx(const char* name) {
    for (int p = 0; p < hf::numPatches(); ++p) if (!std::strcmp(hf::patch(p).name, name)) return p;
    std::printf("  FAIL: no patch named %s\n", name);
    ++tk::failures;
    return 0;
}
// load a program (patch + its macro defaults), apply overrides, reset the engine
void setup(PluginCore* c, int patch, std::initializer_list<std::pair<int, float>> knobs = {}) {
    c->loadProgram(patch);
    for (auto& k : knobs) c->setParam(k.first, k.second);
    c->reset();
}
bool finite(const Audio& a) { return tk::allFinite(a.L) && tk::allFinite(a.R); }
double peak(const Audio& a, size_t s = 0, size_t e = (size_t)-1) { return std::max(tk::peakAbs(a.L, s, e), tk::peakAbs(a.R, s, e)); }
double rms(const Audio& a, size_t s, size_t e) {
    e = std::min(e, a.L.size());
    double acc = 0;
    for (size_t i = s; i < e; ++i) acc += 0.5 * ((double)a.L[i] * a.L[i] + (double)a.R[i] * a.R[i]);
    return 10.0 * std::log10(acc / (double)std::max<size_t>(1, e - s) + 1e-20);
}
// maximum short-term RMS over a 400 ms sliding window within [0, limit)
double stRms(const Audio& a, double limitSec = 3.0) {
    const size_t W = sec(0.4), hop = sec(0.05), end = std::min(a.L.size(), sec(limitSec));
    double best = -200;
    for (size_t s = 0; s + W <= end; s += hop) best = std::max(best, rms(a, s, s + W));
    return best;
}
std::vector<float> mono(const Audio& a) {
    std::vector<float> m(a.L.size());
    for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * (a.L[i] + a.R[i]);
    return m;
}
// averaged power spectrum (4096-point Hann frames)
std::vector<double> spectrum(const std::vector<float>& x, size_t s, size_t e) {
    const int N = 4096;
    dsp::FFT fft;
    fft.init(N);
    std::vector<double> P(N / 2, 0.0);
    std::vector<dsp::Cf> b(N);
    int frames = 0;
    e = std::min(e, x.size());
    for (size_t p = s; p + N <= e; p += N / 2, ++frames) {
        for (int i = 0; i < N; ++i) {
            const float w = 0.5f - 0.5f * std::cos(2.0f * 3.14159265f * (float)i / (float)(N - 1));
            b[i] = {x[p + i] * w, 0.0f};
        }
        fft.forward(b.data());
        for (int k = 0; k < N / 2; ++k) P[k] += (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
    }
    if (frames) for (double& v : P) v /= frames;
    return P;
}
double centroid(const std::vector<double>& P) {
    double num = 0, den = 0;
    for (size_t k = 1; k < P.size(); ++k) {
        const double f = (double)k * FS / 4096.0;
        if (f < 20 || f > 20000) continue;
        num += f * P[k]; den += P[k];
    }
    return den > 0 ? num / den : 0;
}
double bandDb(const std::vector<double>& P, double f0, double f1) {
    double s = 0;
    for (size_t k = 1; k < P.size(); ++k) {
        const double f = (double)k * FS / 4096.0;
        if (f >= f0 && f < f1) s += P[k];
    }
    return 10.0 * std::log10(s + 1e-20);
}
// spectral flatness 300 Hz - 4 kHz (0..1: higher = denser distortion)
double flatness(const std::vector<double>& P) {
    double lg = 0, ar = 0; int n = 0;
    for (size_t k = 1; k < P.size(); ++k) {
        const double f = (double)k * FS / 4096.0;
        if (f < 300 || f >= 4000) continue;
        lg += std::log(P[k] + 1e-20); ar += P[k]; ++n;
    }
    return n ? std::exp(lg / n) / (ar / n + 1e-20) : 0;
}
// median crest factor (peak / RMS, dB) over active 50 ms windows
double crestDb(const std::vector<float>& m) {
    const size_t W = sec(0.05);
    std::vector<double> c;
    for (size_t p = 0; p + W <= m.size(); p += W) {
        double acc = 0, pk = 0;
        for (size_t i = p; i < p + W; ++i) { acc += (double)m[i] * m[i]; pk = std::max(pk, (double)std::fabs(m[i])); }
        const double r = std::sqrt(acc / (double)W);
        if (r > 0.01) c.push_back(20.0 * std::log10(pk / r));
    }
    if (c.empty()) return 0;
    std::sort(c.begin(), c.end());
    return c[c.size() / 2];
}
// timbre difference: mean |dB| difference over 1/12-octave bands (100 Hz..16 kHz) that are within
// 45 dB of the loudest band in either spectrum (catches new inharmonic partials, e.g. crushing)
double specDiff(const std::vector<double>& A, const std::vector<double>& B) {
    std::vector<double> a, b;
    for (double f = 100; f < 16000; f *= 1.0595) { a.push_back(bandDb(A, f, f * 1.0595)); b.push_back(bandDb(B, f, f * 1.0595)); }
    const double ma = *std::max_element(a.begin(), a.end()), mb = *std::max_element(b.begin(), b.end());
    double s = 0; int n = 0;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] > ma - 45 || b[i] > mb - 45) { s += std::fabs(std::max(a[i], ma - 60) - std::max(b[i], mb - 60)); ++n; }
    return n ? s / n : 0;
}
// stereo width: side vs mid energy above 150 Hz (dB) in [s, e)
double widthDb(const Audio& a, size_t s, size_t e) {
    std::vector<float> M, S;
    e = std::min(e, a.L.size());
    for (size_t i = s; i < e; ++i) { M.push_back(0.5f * (a.L[i] + a.R[i])); S.push_back(0.5f * (a.L[i] - a.R[i])); }
    if (M.size() < 4096) return -100;
    const auto PM = spectrum(M, 0, M.size()), PS = spectrum(S, 0, S.size());
    return bandDb(PS, 150, 16000) - bandDb(PM, 150, 16000);
}
// 10 ms frame envelope in dB
std::vector<double> envelope(const Audio& a) {
    const size_t F = sec(0.01);
    std::vector<double> e;
    for (size_t p = 0; p + F <= a.L.size(); p += F) e.push_back(std::max(-90.0, rms(a, p, p + F)));
    return e;
}
double envDiff(const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0;
    size_t n = std::min(a.size(), b.size()), cnt = 0;
    for (size_t i = 0; i < n; ++i) if (a[i] > -70 || b[i] > -70) { s += std::fabs(a[i] - b[i]); ++cnt; }
    return cnt ? s / (double)cnt : 0;
}
// 4th-order high-pass at 5 kHz (click detector)
std::vector<float> hp5k(const std::vector<float>& x, double hz = 5000.0) {
    std::vector<float> y(x);
    for (int pass = 0; pass < 2; ++pass) {
        hf::Biquad b;
        b.highpass(FS, hz, 0.7071);
        for (auto& v : y) v = b.process(v);
    }
    return y;
}
double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }
// tuning error ignoring octave ambiguity of the period estimate
double centsOct(double f, double ref) { double c = cents(f, ref); return c - 1200.0 * std::round(c / 1200.0); }
// render with a valid but stopped transport (free-running sync at the host tempo)
Audio renderStopped(PluginCore* c, std::vector<MidiEvent> ev, double seconds, double bpm) {
    Audio a;
    const size_t n = sec(seconds);
    a.L.resize(n); a.R.resize(n);
    std::vector<float> l(256), r(256);
    std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& x, const MidiEvent& y) { return x.offset < y.offset; });
    size_t e = 0;
    std::vector<MidiEvent> chunk;
    for (size_t p = 0; p < n; p += 256) {
        const int len = (int)std::min<size_t>(256, n - p);
        chunk.clear();
        while (e < ev.size() && (size_t)ev[e].offset < p + len) { MidiEvent m = ev[e++]; m.offset = (int32_t)((size_t)m.offset < p ? 0 : m.offset - p); chunk.push_back(m); }
        Transport t; t.bpm = bpm; t.valid = true; t.playing = false; t.ppq = 123.37;
        c->setTransport(t);
        c->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        c->process(ins, outs, len);
        std::copy(l.begin(), l.begin() + len, a.L.begin() + p);
        std::copy(r.begin(), r.begin() + len, a.R.begin() + p);
    }
    c->setMidi(nullptr, 0);
    return a;
}

// inharmonic energy relative to total (dBc): 32768-point Blackman-Harris spectrum, bins within
// +-14 bins of a multiple of the measured f0 count as harmonic
double inharmonicDbc(const std::vector<float>& x, size_t s, double f0guess, bool exact = false) {
    const int N = 32768;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> b(N);
    for (int i = 0; i < N; ++i) {
        const double t = 2.0 * 3.14159265358979 * i / (N - 1);
        const double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        b[i] = {(float)(x[s + i] * w), 0.0f};
    }
    fft.forward(b.data());
    std::vector<double> P(N / 2);
    for (int k = 0; k < N / 2; ++k) P[k] = (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
    const double bin = FS / N;
    // refine f0 from the strongest bin near the guess
    int k0 = (int)std::lround(f0guess / bin), best = k0;
    for (int k = std::max(1, k0 - 40); k < std::min(N / 2 - 1, k0 + 40); ++k) if (P[k] > P[best]) best = k;
    const double a = std::log(P[best - 1] + 1e-30), c0 = std::log(P[best] + 1e-30), c = std::log(P[best + 1] + 1e-30);
    const double f0 = exact ? f0guess : (best + 0.5 * (a - c) / (a - 2 * c0 + c)) * bin;
    double harm = 0, inh = 0;
    for (int k = (int)(30.0 / bin); k < N / 2; ++k) {
        const double f = k * bin;
        if (f > 20000) break;
        const double h = f / f0, d = std::fabs(h - std::round(h)) * f0 / bin;
        if (std::round(h) >= 1 && d <= 14) harm += P[k]; else inh += P[k];
    }
    return 10.0 * std::log10(inh / (harm + inh + 1e-30) + 1e-30);
}
double stdDev(const std::vector<double>& v) {
    double m = 0, q = 0;
    for (double x : v) m += x;
    m /= std::max<size_t>(1, v.size());
    for (double x : v) q += (x - m) * (x - m);
    return std::sqrt(q / std::max<size_t>(1, v.size()));
}
// short-time spectral centroid (log2) and level (dB) over 2048-sample frames
void frameStats(const std::vector<float>& m, size_t s, size_t e, std::vector<double>& cent, std::vector<double>& lev) {
    const int N = 2048;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> b(N);
    for (size_t p = s; p + N <= e; p += N / 2) {
        double acc = 0;
        for (int i = 0; i < N; ++i) {
            const float w = 0.5f - 0.5f * std::cos(2.0f * 3.14159265f * (float)i / (float)(N - 1));
            b[i] = {m[p + i] * w, 0.0f};
            acc += (double)m[p + i] * m[p + i];
        }
        fft.forward(b.data());
        double num = 0, den = 0;
        for (int k = 1; k < N / 2; ++k) {
            const double f = k * FS / N, pw = (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
            if (f < 20 || f > 20000) continue;
            num += f * pw; den += pw;
        }
        cent.push_back(std::log2(den > 0 ? num / den : 1.0));
        lev.push_back(10.0 * std::log10(acc / N + 1e-20));
    }
}

std::string catOf(int p) { return hf::patch(p).cat; }
std::string nameOf(int p) { return hf::patch(p).name; }
bool isPoly(int p) { return hf::patch(p).vmode == hf::VM_POLY; }

// palm-muted 1/16 chugs on one note (the riff level test of v2 section 4)
std::vector<MidiEvent> chugEv(int note, double seconds, double bpm = RIFF_BPM, double gate = 0.6, int vel = 100) {
    std::vector<MidiEvent> ev;
    const double st = 60.0 / bpm / 4.0;
    for (int k = 0; k * st < seconds; ++k) {
        ev.push_back(tk::noteOn((int)sec(k * st), note, vel));
        ev.push_back(tk::noteOff((int)sec(k * st + st * gate), note));
    }
    return ev;
}
std::vector<MidiEvent> chordEv(const std::vector<int>& notes, double holdSec, int vel = 100) {
    std::vector<MidiEvent> ev;
    for (int n : notes) { ev.push_back(tk::noteOn(0, n, vel)); ev.push_back(tk::noteOff((int)sec(holdSec), n)); }
    return ev;
}
bool chugs(int p) { return catOf(p) == "RIFF" || nameOf(p) == "GLITCHER"; }   // riff-base patches play chugs
// the drum patch is measured as it is played: a repeated hit pattern (single decaying hits read
// 5-6 dB quieter than a kick/tom groove, so a single-hit trim ran the groove into the limiter)
// (the ringing anvil likewise: its hits stack up)
bool hitPattern(int p) { return nameOf(p) == "WAR DRUM" || nameOf(p) == "ANVIL"; }
std::vector<MidiEvent> hitEv(int p, int note, double seconds, int vel = 100) {
    if (nameOf(p) == "ANVIL") return chugEv(note, seconds, BPM / 4.0, 0.25, vel);   // 1/4 hits at 120 bpm
    return chugEv(note, seconds, RIFF_BPM / 2.0, 0.5, vel);                          // 1/8 hits at 140 bpm
}
double bpmFor(int p) { return chugs(p) || nameOf(p) == "WAR DRUM" ? RIFF_BPM : BPM; }
// calibration note sets spread over each patch's playing range (the level is their median)
std::vector<std::vector<int>> levelSets(int p) {
    const std::string cat = catOf(p), nm = nameOf(p);
    if (cat == "RIFF" || nm == "GLITCHER" || nm == "SUB NOISE") return {{26}, {33}, {38}};    // D1, A1, D2 (chugs; SUB NOISE is played as a low riff)
    if (nm == "WAR DRUM") return {{36}, {43}, {48}};                     // C2 .. C3
    if (nm == "HELL HORN") return {{36}, {43}, {48}};
    if (cat == "BASS") return {{28}, {36}, {43}};                       // E1, C2, G2
    if (cat == "LEAD") return {{55}, {60}, {67}};                       // around C4
    if (cat == "HIT" || cat == "FX") return {{41}, {48}, {55}};         // around C3
    return {{50, 53, 57}, {55, 59, 62}, {60, 64, 67}};                  // D3 / G3 / C4 triads
}
// the representative note(s) of a patch (the middle level set), held or chugged for holdSec
std::vector<MidiEvent> levelNotes(int p, double holdSec, int vel = 100) {
    const auto set = levelSets(p)[1];
    if (chugs(p)) return chugEv(set[0], holdSec, RIFF_BPM, 0.6, vel);
    if (hitPattern(p)) return hitEv(p, set[0], holdSec, vel);
    return chordEv(set, holdSec, vel);
}
Audio renderLevel(PluginCore* core, int p, double hold, double len, int vel = 100) {
    return render(core, levelNotes(p, hold, vel), len, 256, bpmFor(p));
}
// the patches whose purpose is the low end (v2 6.18 exemption) plus the war drum (kick body)
bool midExempt(int p) { const std::string n = nameOf(p); return n == "SUB NOISE" || n == "ABYSS" || n == "WAR DRUM" || n == "808 INFERNO"; }

// ---------------------------------------------------------------- demo phrases
struct Note { double beat, len; int note, vel; };
std::vector<MidiEvent> phrase(const std::vector<Note>& ns, std::vector<MidiEvent> extra = {}, double bpm = BPM) {
    std::vector<MidiEvent> ev = extra;
    const double spb = 60.0 / bpm;
    for (const Note& n : ns) {
        ev.push_back(tk::noteOn((int)sec(n.beat * spb), n.note, n.vel));
        ev.push_back(tk::noteOff((int)sec((n.beat + n.len) * spb) - 1, n.note));
    }
    return ev;
}
// riff pattern, one char per 16th: x root, X accented root, o octave up (accent), m minor 2nd,
// f minor 3rd, t tritone, s fifth, b flat 7 below the octave, - tie (extends the previous note), . rest
std::vector<Note> riff(const char* pat, int root, double gate = 0.55, double stepBeats = 0.25) {
    std::vector<Note> v;
    const int n = (int)std::strlen(pat);
    for (int i = 0; i < n; ++i) {
        const char ch = pat[i];
        if (ch == '.' || ch == '|' || ch == ' ') continue;
        if (ch == '-') { if (!v.empty()) v.back().len += stepBeats; continue; }
        int nt = root, vel = 96;
        switch (ch) {
        case 'X': vel = 127; break;
        case 'o': nt = root + 12; vel = 118; break;
        case 'm': nt = root + 1; break;
        case 'f': nt = root + 3; break;
        case 't': nt = root + 6; break;
        case 's': nt = root + 7; break;
        case 'b': nt = root + 10; break;
        default: break;
        }
        v.push_back({i * stepBeats, stepBeats * gate, nt, vel});
    }
    return v;
}
std::vector<Note> cat(std::vector<Note> a, const std::vector<Note>& b, double offsetBeats) {
    for (Note n : b) { n.beat += offsetBeats; a.push_back(n); }
    return a;
}
MidiEvent bendAt(double beat, float semis, float range, double bpm) { return tk::pitchBend((int)sec(beat * 60.0 / bpm), semis / range); }
// a bend gesture: up to `semis` over `beats`, hold, back
void bendGesture(std::vector<MidiEvent>& ev, double beat, double beats, float semis, float range, double bpm, bool back = true) {
    const int steps = 12;
    for (int k = 0; k <= steps; ++k) ev.push_back(bendAt(beat + beats * 0.5 * k / steps, semis * (float)k / steps, range, bpm));
    if (back) for (int k = 0; k <= steps; ++k) ev.push_back(bendAt(beat + beats * (0.75 + 0.25 * k / steps), semis * (1.0f - (float)k / steps), range, bpm));
}
void ccRamp(std::vector<MidiEvent>& ev, double t0, double t1, int v0, int v1) {
    const int steps = 24;
    for (int k = 0; k <= steps; ++k) ev.push_back(tk::cc((int)sec(t0 + (t1 - t0) * k / steps), 1, v0 + (v1 - v0) * k / steps));
}

struct Demo { std::vector<MidiEvent> ev; double len = 8.0, bpm = BPM; };
Demo demoFor(int p) {
    Demo d;
    const std::string nm = nameOf(p);
    const double rb = RIFF_BPM;
    const double s4 = 4.0 * 60.0 / rb;   // seconds per bar at the riff tempo
    auto riffDemo = [&](const std::vector<Note>& ns, double bars, std::vector<MidiEvent> extra = {}) {
        d.bpm = rb; d.ev = phrase(ns, extra, rb); d.len = bars * s4 + 1.0;
    };
    const int A1 = 33, D1 = 26, D2 = 38;
    if (nm == "FORGE RIFF") {
        auto a = riff("X.xxX.xx.xX.xxfx" "X.xxX.xxt.s.o.x.", A1);
        riffDemo(cat(a, riff("X.xxX.xx.xX.xxfx" "X..xX..xXxxxXxxx", D1), 8), 4);
    } else if (nm == "TAPE CHUG") {
        auto a = riff("X.x.xxX.x.xxo.x." "X.x.xxX.x.f-s-t-", D1, 0.5);
        riffDemo(cat(a, a, 8), 4);
    } else if (nm == "NINE STRING") {
        auto a = riff("X..X..x.X..X.xX." "X..X..x.Xx.XxxXo", A1, 0.45);
        riffDemo(cat(a, riff("X..X..x.X..X.xX." "XxXxXxXx.mmm.ttt", A1, 0.45), 8), 4);
    } else if (nm == "SAWBLADE") {
        auto a = riff("XxxxXxxxX.x.X.x." "XxxxXxxxXxXx----", D1, 0.6);
        std::vector<MidiEvent> mw;
        ccRamp(mw, 1.5 * s4, 2.0 * s4, 0, 127);
        ccRamp(mw, 2.0 * s4, 2.1 * s4, 127, 0);
        riffDemo(cat(a, riff("XxxxXxxxX.x.f.t." "X---------------", D1, 0.6), 8), 4, mw);
    } else if (nm == "STARVED") {
        auto a = riff("X.x.X...X.xx.f.." "X.x.X...X---....", A1, 0.55);
        riffDemo(cat(a, a, 8), 4);
    } else if (nm == "BITROT") {
        auto a = riff("XxxxXxxxXxxxXxfx" "XxxxXxxxXxtxsxox", D1, 0.55);
        riffDemo(cat(a, a, 8), 4, {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)});
    } else if (nm == "MOTORPEDAL") {
        auto a = riff("XxxxXxxxXxxxXxxx" "XxxxXxxxXxxxfxtx", A1, 0.6);
        riffDemo(cat(a, a, 8), 4, {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)});
    } else if (nm == "IRON PULSE") {
        auto a = riff("X.xxX.xxX.xxX.xx" "X.xxX.xxf.ffs.ss", D1, 0.6);
        riffDemo(cat(a, riff("X---X---X.xxX.xx" "X.x.X.x.o.o.o.o.", D1, 0.6), 8), 4);
    } else if (nm == "RED BASS") {
        auto a = riff("X.xX.xX.xX.xs.f." "X.xX.xX.x.t.s.o.", A1, 0.5);
        riffDemo(cat(a, a, 8), 4, {tk::cc((int)sec(2 * s4), 1, 100), tk::cc((int)sec(3 * s4), 1, 0)});
    } else if (nm == "MIC FEEDBACK") {
        auto a = riff("X.x.X...........X.x.X.x.o.......", D1, 0.5);
        riffDemo(cat(a, a, 8), 4, {tk::cc((int)sec(2 * s4), 1, 127)});
    } else if (nm == "RED LEAD" || nm == "HOWL LEAD" || nm == "RING SCREECH" || nm == "SYNC RIPPER") {
        // screaming lead phrase with bends (D minor), 120 bpm
        const float range = hf::patch(p).pbRange;
        std::vector<Note> ns = {{0, 0.5, 62, 110}, {0.5, 0.5, 65, 105}, {1, 1.5, 69, 120}, {2.5, 0.5, 67, 100}, {3, 1, 65, 110},
                                {4, 0.5, 69, 115}, {4.5, 0.5, 72, 110}, {5, 2.5, 74, 127}, {8, 0.25, 74, 110}, {8.25, 0.25, 72, 100},
                                {8.5, 0.25, 69, 100}, {8.75, 0.25, 67, 100}, {9, 1, 69, 115}, {10, 0.5, 65, 105}, {10.5, 0.5, 67, 105},
                                {11, 3, 62, 127}};
        if (nm == "HOWL LEAD") ns = {{0, 3.5, 62, 115}, {4, 0.5, 65, 105}, {4.5, 0.5, 67, 105}, {5, 3, 69, 127}, {8.5, 0.5, 72, 110}, {9, 5, 74, 127}};
        std::vector<MidiEvent> extra;
        bendGesture(extra, 1.25, 1.0, 2, range, BPM);
        bendGesture(extra, 5.5, 1.6, 2, range, BPM);
        bendGesture(extra, 11.5, 2.0, 1, range, BPM);
        if (nm == "RING SCREECH" || nm == "SYNC RIPPER") ccRamp(extra, 3.0, 4.5, 0, 127), ccRamp(extra, 4.5, 5.0, 127, 0);
        else ccRamp(extra, 5.5, 7.0, 0, 110), ccRamp(extra, 7.2, 7.4, 110, 0);
        d.ev = phrase(ns, extra); d.len = 8.0;
    } else if (nm == "DEMON SNARL") {
        d.ev = phrase({{0, 3.5, 38, 110}, {4, 1.5, 41, 120}, {5.5, 2, 36, 127}, {8, 4, 38, 110}, {12, 3.5, 44, 120}});
        d.len = 8.0;
    } else if (nm == "FM GRINDER") {
        auto a = riff("X.x.XxX.x.xXs.f." "X.x.XxX.t.s.o.x.", 36, 0.55);
        d.bpm = rb; d.ev = phrase(cat(a, a, 8), {tk::cc((int)sec(2 * s4), 1, 110)}, rb); d.len = 4 * s4 + 1;
    } else if (nm == "WOBBLE JAW") {
        std::vector<MidiEvent> mw = {tk::cc((int)sec(4.0), 1, 40), tk::cc((int)sec(5.0), 1, 80), tk::cc((int)sec(6.0), 1, 127), tk::cc((int)sec(7.0), 1, 0)};
        d.ev = phrase({{0, 4, 36, 110}, {4, 2, 39, 115}, {6, 2, 34, 120}, {8, 4, 36, 110}, {12, 4, 41, 120}}, mw); d.len = 8.0;
    } else if (nm == "TEAR BASS") {
        d.ev = phrase({{0, 1.5, 33, 115}, {1.5, 0.5, 33, 90}, {2, 2, 36, 110}, {4, 0.75, 33, 120}, {4.75, 0.75, 33, 100}, {5.5, 0.5, 39, 110},
                       {6, 2, 38, 120}, {8, 4, 33, 115}, {12, 4, 31, 120}}, {tk::cc((int)sec(4.0), 1, 127), tk::cc((int)sec(6.0), 1, 0)});
        d.len = 8.0;
    } else if (nm == "SUB NOISE") {
        auto a = riff("X.x.X.x.X-x.X.f." "X.x.X.x.X---s---", D2 - 12, 0.6);
        d.bpm = rb; d.ev = phrase(cat(a, a, 8), {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)}, rb); d.len = 4 * s4 + 1;
    } else if (nm == "ABYSS") {
        d.ev = phrase({{0, 3.5, 28, 115}, {3.5, 4.5, 31, 110}, {8, 3.5, 26, 120}, {11, 5, 28, 127}}, {tk::cc((int)sec(4.0), 1, 90), tk::cc((int)sec(6.0), 1, 0)});
        d.len = 9.0;
    } else if (nm == "DISSONANCE") {
        d.ev = phrase({{0, 0.5, 48, 120}, {1.5, 0.5, 48, 110}, {2, 1.5, 49, 127}, {4, 0.5, 46, 120}, {5.5, 0.5, 46, 110}, {6, 1.5, 52, 127},
                       {8, 0.5, 48, 120}, {9.5, 2, 54, 127}, {12, 3, 48, 127}}, {tk::cc((int)sec(5.0), 1, 127), tk::cc((int)sec(6.0), 1, 0)});
        d.len = 9.0;
    } else if (nm == "ANVIL") {
        d.ev = phrase({{0, 0.5, 48, 127}, {3, 0.5, 45, 110}, {4, 0.5, 41, 120}, {6, 0.25, 48, 100}, {6.5, 0.25, 48, 110}, {7, 0.5, 51, 127},
                       {8, 0.5, 36, 127}, {12, 0.5, 48, 127}}, {tk::cc((int)sec(6.0), 1, 127)});
        d.len = 9.0;
    } else if (nm == "HELL HORN") {
        d.ev = phrase({{0, 0.75, 38, 120}, {1, 0.5, 38, 100}, {1.5, 1.5, 41, 127}, {4, 0.75, 36, 120}, {5, 0.5, 36, 100}, {5.5, 1.5, 43, 127},
                       {8, 0.5, 38, 110}, {8.5, 0.5, 41, 110}, {9, 0.5, 44, 120}, {9.5, 2.5, 43, 127}, {12, 3.5, 38, 127}},
                     {tk::cc((int)sec(6.0), 1, 127), tk::cc((int)sec(7.5), 1, 0)});
        d.len = 8.5;
    } else if (nm == "WAR DRUM") {
        // kick / tom pattern at 140 bpm: low C2 kicks, toms on C3 / A2 / F2
        std::vector<Note> ns;
        const char* k = "X..x..X.x.X..x..X..x..X.x.X.x.x.";
        for (int i = 0; i < 32; ++i) if (k[i] != '.') ns.push_back({i * 0.25, 0.2, 36, k[i] == 'X' ? 127 : 100});
        for (int i : {4, 12, 20, 28}) ns.push_back({i * 0.25, 0.2, 48, 120});
        const int fill[8] = {52, 52, 48, 48, 45, 45, 41, 41};
        for (int i = 0; i < 8; ++i) ns.push_back({8.0 + 6.0 + i * 0.25, 0.2, fill[i], 110 + (i & 1) * 15});
        ns.push_back({16.0, 0.5, 36, 127});
        d.bpm = rb; d.ev = phrase(ns, {tk::cc((int)sec(2 * s4), 1, 127)}, rb); d.len = 4 * s4 + 1.5;
    } else if (nm == "GLITCHER") {
        auto a = riff("X.xxX.xxXxX.xxXx" "X.xxX.xxXxxxXxxx", A1, 0.6);
        d.bpm = rb; d.ev = phrase(cat(a, a, 8), {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)}, rb); d.len = 4 * s4 + 1;
    } else if (nm == "PITCH DIVE") {
        d.ev = phrase({{0, 3, 62, 120}, {4, 3, 69, 110}, {8, 3, 65, 127}}, {tk::cc((int)sec(4.0), 1, 127), tk::cc((int)sec(5.9), 1, 0)});
        d.len = 7.0;
    } else if (nm == "TEAR RISER") {
        d.ev = phrase({{0, 16, 50, 110}, {0, 16, 56, 110}}); d.len = 9.0;
    } else if (nm == "SIREN") {
        std::vector<MidiEvent> mw;
        ccRamp(mw, 4.0, 6.0, 0, 127);
        d.ev = phrase({{0, 7.5, 64, 115}, {8, 7.5, 67, 120}}, mw); d.len = 8.0;
    } else if (nm == "SHREDDER") {
        d.ev = phrase({{0, 4, 45, 110}, {4, 2, 48, 120}, {6, 2, 44, 115}, {8, 8, 45, 127}}, {tk::cc((int)sec(5.0), 1, 127)}); d.len = 8.5;
    } else if (nm == "GATE MACHINE") {
        d.ev = phrase({{0, 8, 33, 115}, {8, 4, 36, 120}, {12, 4, 31, 127}}, {tk::cc((int)sec(5.0), 1, 127), tk::cc((int)sec(6.0), 1, 0)}); d.len = 8.5;
    } else if (nm == "HELL CHOIR") {
        std::vector<Note> ns;
        for (int k : {50, 53, 57, 62}) ns.push_back({0, 3.5, k, 105});
        for (int k : {49, 52, 56, 61}) ns.push_back({4, 3.5, k, 120});
        for (int k : {46, 50, 53, 58}) ns.push_back({8, 7, k, 127});
        d.ev = phrase(ns, {tk::cc((int)sec(4.0), 1, 127)}); d.len = 9.5;
    } else if (nm == "DREAD DRONE") {
        d.ev = phrase({{0, 15, 38, 110}, {0, 15, 45, 105}}, {tk::cc((int)sec(5.0), 1, 110)}); d.len = 9.0;
    } else if (nm == "TWIN SAWS") {
        auto a = riff("X.xxX.x.X.xx.xf." "X.xxX.x.t.t.s.o.", D1, 0.6);
        riffDemo(cat(a, riff("X---x.x.X---x.x." "X.xxxxX.f-f-m-m-", D1, 0.7), 8), 4);
    } else if (nm == "SLUDGE LORD") {
        riffDemo(riff("X-----x.f---m---" "X-----x.t---f---" "X-----x.f---m---" "X---------------", D1, 0.8), 4, {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)});
    } else if (nm == "PALM MUTE") {
        auto a = riff("X.xxX.xxX.xxx.x." "X.xxX.xxf.xxt.x.", A1, 0.5);
        riffDemo(cat(a, a, 8), 4, {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)});
    } else if (nm == "DROP GATE") {
        riffDemo(riff("X-------x-------" "X-------f---t---" "X---------------" "X-------m-------", D1, 0.95), 4);
    } else if (nm == "808 INFERNO") {
        d.bpm = rb;
        d.ev = phrase({{0, 2.5, 33, 127}, {2.75, 0.5, 33, 90}, {3.5, 2.5, 36, 115}, {6, 2, 31, 120}, {8, 2.5, 33, 127}, {10.5, 1, 45, 110}, {11.5, 4, 28, 127}}, {}, rb);
        d.len = 4 * s4 + 0.5;
    } else if (nm == "REESE WAR") {
        d.ev = phrase({{0, 3.5, 33, 115}, {3.5, 0.5, 36, 110}, {4, 4, 31, 120}, {8, 4, 33, 115}, {12, 4, 38, 127}}, {tk::cc((int)sec(4.0), 1, 90), tk::cc((int)sec(6.0), 1, 0)});
        d.len = 8.0;
    } else if (nm == "NEURO SNAP") {
        auto a = riff("X-x.X-xxf-x.X.t." "X-x.X-xxs-x.o.x.", 36, 0.8);
        d.bpm = rb; d.ev = phrase(cat(a, a, 8), {tk::cc((int)sec(2 * s4), 1, 127), tk::cc((int)sec(3 * s4), 1, 0)}, rb); d.len = 4 * s4 + 1;
    } else if (nm == "BRAAM GATE") {
        d.ev = phrase({{0, 7, 38, 127}, {8, 7, 34, 127}}, {tk::cc((int)sec(6.0), 1, 127)}); d.len = 9.0;
    } else if (nm == "TORCH LEAD") {
        std::vector<MidiEvent> extra;
        const float range = hf::patch(p).pbRange;
        bendGesture(extra, 1.25, 1.0, 2, range, BPM);
        bendGesture(extra, 11.5, 2.0, 1, range, BPM);
        ccRamp(extra, 5.5, 7.0, 0, 110); ccRamp(extra, 7.2, 7.4, 110, 0);
        d.ev = phrase({{0, 1, 62, 110}, {1, 2, 69, 120}, {3, 1, 65, 105}, {4, 3.5, 67, 120}, {8, 0.5, 74, 115}, {8.5, 0.5, 72, 105}, {9, 1, 69, 115}, {10, 1, 65, 105}, {11, 4, 62, 127}}, extra);
        d.len = 8.5;
    } else if (nm == "CLEAN MENACE") {
        std::vector<Note> ns;
        const int arp[4][4] = {{38, 53, 57, 65}, {36, 52, 55, 64}, {34, 50, 58, 62}, {33, 49, 57, 64}};
        for (int b = 0; b < 4; ++b)
            for (int k = 0; k < 8; ++k) { const int o[8] = {0, 1, 2, 3, 2, 1, 3, 2}; ns.push_back({b * 4.0 + k * 0.5, k ? 0.5 : 3.8, arp[b][o[k]], k ? 95 : 110}); }
        d.ev = phrase(ns); d.len = 9.0;
    } else if (nm == "CATHEDRAL") {
        std::vector<Note> ns;
        for (int k : {38, 53, 57, 62}) ns.push_back({0, 7.5, k, 110});
        for (int k : {34, 50, 53, 58}) ns.push_back({8, 7.5, k, 115});
        d.ev = phrase(ns, {tk::cc((int)sec(6.0), 1, 100)}); d.len = 10.0;
    } else if (nm == "ALARM GRID") {
        d.ev = phrase({{0, 8, 57, 115}, {8, 4, 58, 120}, {12, 4, 57, 127}}, {tk::cc((int)sec(6.0), 1, 127)}); d.len = 8.5;
    } else {
        TK_CHECK(false, "%s has no demo phrase", nm.c_str());
        d.ev = phrase({{0, 4, 48, 110}}); d.len = 3.0;
    }
    return d;
}

struct DemoStats { double midSub, pres, crest, flat, cent; };
DemoStats demoStats(const Audio& a) {
    const auto m = mono(a);
    // only frames with signal
    const auto P = spectrum(m, 0, m.size());
    DemoStats s;
    s.midSub = bandDb(P, 300, 4000) - bandDb(P, 20, 120);
    s.pres = bandDb(P, 2000, 5000) - bandDb(P, 20, 20000);
    s.crest = crestDb(m);
    s.flat = flatness(P);
    s.cent = centroid(P);
    return s;
}

void renderDemos(PluginCore* core) {
    const int N = hf::numPatches();
    std::printf("demos (mid-sub = 300 Hz-4 kHz vs <120 Hz energy, pres = 2-5 kHz share, crest = median 50 ms peak/RMS, flat = 300-4k flatness):\n");
    int subFocused = 0;
    for (int p = 0; p < N; ++p) {
        if (!tk::mine(p)) continue;
        if (gDemoOnly >= 0 && p != gDemoOnly) continue;
        const std::string name = nameOf(p);
        Demo d = demoFor(p);
        setup(core, p);
        for (auto& kv : gDemoSet) core->setParam(kv.first, kv.second);
        core->reset();
        Audio a = render(core, d.ev, d.len, 256, d.bpm);
        char path[512];
        std::snprintf(path, sizeof path, "%s%s/%02d_%s.wav", gOutDir.c_str(), gDemoDir.c_str(), p + 1, name.c_str());
        for (char* q = path + std::strlen(gOutDir.c_str()) + 1; *q; ++q) if (*q == ' ') *q = '_';
        TK_CHECK(finite(a), "demo %s not finite", name.c_str());
        // the -2 dBFS limiter does the work; the soft clip (knee 0.85) may only round single transients
        size_t inClip = 0;
        for (size_t i = 0; i < a.L.size(); ++i) inClip += (std::fabs(a.L[i]) > 0.85f) + (std::fabs(a.R[i]) > 0.85f);
        const double clipPct = 50.0 * (double)inClip / (double)a.L.size();
        TK_CHECK(clipPct < 0.1, "demo %s: %.3f %% of samples in the safety clip", name.c_str(), clipPct);
        TK_CHECK(tk::writeWav(path, a.L, a.R, FS), "could not write %s", path);
        const DemoStats s = demoStats(a);
        if (s.midSub < 6.0) ++subFocused;
        std::printf("  demo %02d %-13s st-rms %6.1f dB  peak %6.1f  mid-sub %+6.1f  pres %6.1f  crest %4.1f  flat %.3f  centroid %5.0f Hz\n", p + 1,
                    name.c_str(), stRms(a, d.len), dbOf(peak(a)), s.midSub, s.pres, s.crest, s.flat, s.cent);
        // aggressiveness targets: mid-forward (only the sub-focused patches may be bass-heavy)
        if (!midExempt(p)) TK_CHECK(s.midSub >= 6.0, "demo %s is not mid-forward (300-4k vs <120 Hz %+.1f dB)", name.c_str(), s.midSub);
        // (CLEAN MENACE is the clean part; the 808 and the pads live lower than a riff)
        const double presMin = name == "CLEAN MENACE" ? -26.0 : name == "808 INFERNO" || name == "CATHEDRAL" ? -20.0 : -17.0;
        if (name != "SUB NOISE" && name != "ABYSS") TK_CHECK(s.pres >= presMin, "demo %s is dark (presence %.1f dB)", name.c_str(), s.pres);
        // played as written (accents, the wheel, howl in rests, stacked hits) the level stays near
        // the -14 dBFS window: -14 +-3 (MIC FEEDBACK: its POST comp lifts the howl in the rests, -10)
        const double stl = stRms(a, d.len);
        TK_CHECK(stl >= -17.0 && stl <= (name == "MIC FEEDBACK" ? -10.0 : -11.0), "demo %s short-term level %.1f dBFS (-14 +-3)", name.c_str(), stl);
        if (name == "WAR DRUM") {
            // a drum through the pedals, not a third sub patch: the crushed crack must be there
            TK_CHECK(s.midSub >= 0.0 && s.flat >= 0.3, "WAR DRUM demo: mid-sub %+.1f dB (>= 0), flatness %.3f (>= 0.3)", s.midSub, s.flat);
            setup(core, p, {{K_GRIT, 0.0f}});
            const DemoStats g = demoStats(render(core, d.ev, d.len, 256, d.bpm));
            std::printf("    WAR DRUM GRIT 0: presence %.1f dB vs %.1f at default, flatness %.3f vs %.3f\n", g.pres, s.pres, g.flat, s.flat);
            TK_CHECK(s.pres - g.pres >= 3.0, "WAR DRUM: GRIT default vs 0 moves presence only %.1f dB", s.pres - g.pres);
        }
        if (name == "ABYSS") {
            // the sub floor stays dominant, but the two-octave-up fuzz body is audible on small speakers
            const auto P = spectrum(mono(a), 0, a.L.size());
            const double sub = bandDb(P, 20, 60);
            double topBand = -300;
            for (double f = 60; f < 8000; f *= 1.5) topBand = std::max(topBand, bandDb(P, f, f * 1.5));
            std::printf("    ABYSS: <60 Hz %.1f dB vs loudest band above %.1f dB\n", sub, topBand);
            TK_CHECK(s.midSub >= -6.0 && s.pres >= -22.0, "ABYSS fuzz top inaudible: mid-sub %+.1f dB (>= -6), presence %.1f dB (>= -22)", s.midSub, s.pres);
            TK_CHECK(sub > topBand, "ABYSS: the sub is not the dominant band");
        }
    }
    if (gDemoOnly < 0) {
        std::printf("demos: %d sub-heavy renders (mid-sub < 6 dB), limit 4\n", subFocused);
        tk::tallySum("sub-heavy demo renders", subFocused, 4);
    }
}

// ---------------------------------------------------------------- level report / calibration
// quiet = true: measured at VOLUME -13.3 dB and reported at the 0 dB equivalent, so the output
// limiter (-2 dBFS) is out of the loop (the trims must not lean on it)
double medianLevel(PluginCore* core, int p, std::vector<double>* sets = nullptr, double* pk = nullptr, double* pk127 = nullptr, bool* fin = nullptr, float drive = -1.0f,
                   bool quiet = false) {
    std::vector<double> ls;
    const double volOff = quiet ? -20.0 * std::log10((double)hf::volumeGain(0.45f)) : 0.0;
    for (const auto& set : levelSets(p)) {
        setup(core, p);
        if (drive >= 0) core->setParam(K_DRIVE, drive);
        if (quiet) core->setParam(K_VOLUME, 0.45f);
        if (drive >= 0 || quiet) core->reset();
        Audio a = chugs(p) ? render(core, chugEv(set[0], 2.6), 3.5, 256, RIFF_BPM)
                  : hitPattern(p) ? render(core, hitEv(p, set[0], 2.6), 3.5, 256, bpmFor(p)) : render(core, chordEv(set, 2.5), 3.5);
        if (fin) *fin = *fin && finite(a);
        ls.push_back(stRms(a) + volOff);
        if (pk) *pk = std::max(*pk, dbOf(peak(a)));
        if (pk127) {
            setup(core, p);
            Audio b = chugs(p) ? render(core, chugEv(set[0], 2.6, RIFF_BPM, 0.6, 127), 3.5, 256, RIFF_BPM)
                      : hitPattern(p) ? render(core, hitEv(p, set[0], 2.6, 127), 3.5, 256, bpmFor(p)) : render(core, chordEv(set, 2.5, 127), 3.5);
            *pk127 = std::max(*pk127, dbOf(peak(b)));
        }
    }
    if (sets) *sets = ls;
    std::vector<double> sorted = ls;
    std::sort(sorted.begin(), sorted.end());
    return sorted[sorted.size() / 2];
}
hf::Engine* gEng = nullptr;
void levels(PluginCore* core, bool check) {
    const int N = hf::numPatches();
    std::printf("level (max 400 ms RMS, default knobs, vel 100, median of 3 note sets; riffs = 1/16 chugs at 140 bpm; target -14 +-2 dBFS):\n");
    for (int p = 0; p < N; ++p) {
        if (!tk::mine(p)) continue;
        if (gDemoOnly >= 0 && p != gDemoOnly) continue;
        std::vector<double> ls;
        double pk = -200, pk127 = -200;
        bool fin = true;
        gEng->testLimGrSum = 0; gEng->testLimN = 0; gEng->testLimGrMax = 0;
        for (int k = 0; k < 5; ++k) gEng->testStagePk[k] = gEng->testStageSq[k] = 0;
        gEng->testStageN = 0;
        const double l = medianLevel(core, p, &ls, &pk, &pk127, &fin);
        if (gDemoOnly >= 0) {
            for (int k = 0; k < 4; ++k) {
                const double r = std::sqrt(gEng->testStageSq[k] / (double)std::max<long long>(1, gEng->testStageN));
                std::printf("    stage %d (%s): peak %.1f dB, rms %.1f dB, crest %.1f dB\n", k, k == 0 ? "lane blend" : k == 1 ? "cab+HPF" : k == 2 ? "after comp" : "pre-output", dbOf(gEng->testStagePk[k]), dbOf(r), dbOf(gEng->testStagePk[k]) - dbOf(r));
            }
        }
        const double grAvg = gEng->testLimGrSum / (double)std::max<long long>(1, gEng->testLimN), grMax = gEng->testLimGrMax;
        const double trim = hf::patch(p).trimDb + (-14.0 - l);
        std::printf("  %02d %-13s %-4s level %6.1f (sets %6.1f %6.1f %6.1f)  peak %6.1f  vel127 peak %6.1f  limiter avg %.2f max %.1f dB  -> trim %+.1f\n", p + 1,
                    hf::patch(p).name, catOf(p).c_str(), l, ls[0], ls[1], ls[2], pk, pk127, grAvg, grMax, trim);
        if (check) {
            TK_CHECK(fin, "%s not finite", hf::patch(p).name);
            TK_CHECK(std::fabs(l + 14.0) <= 2.0, "%s level %.1f dBFS (target -14 +-2)", hf::patch(p).name, l);
            for (double x : ls) TK_CHECK(std::fabs(x + 14.0) <= 3.5, "%s level across its range %.1f dBFS", hf::patch(p).name, x);
            TK_CHECK(pk <= -1.0 && pk >= -18.0, "%s peak %.2f dBFS (must be -18..-1)", hf::patch(p).name, pk);
            TK_CHECK(pk127 <= -0.29, "%s velocity-127 peak %.2f dBFS", hf::patch(p).name, pk127);
        }
    }
}
// shaper-input peak of one note at velocity 100 (median over the level sets)
double shaperPeakDb(PluginCore* core, hf::Engine* eng, int p) {
    std::vector<double> v;
    for (const auto& set : levelSets(p)) {
        setup(core, p);
        eng->testShaperPeak = 0;
        render(core, {tk::noteOn(0, set[0]), tk::noteOff((int)sec(chugs(p) ? 0.064 : 1.0), set[0])}, chugs(p) ? 0.3 : 1.2, 256, bpmFor(p));
        v.push_back(dbOf(eng->testShaperPeak));
    }
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
// comp make-up of a running riff: its mean over the first 40 ms of hits 5-12 (1/8 notes at 140 bpm).
// Slow patches fade in anyway and start without it.
double riffMakeupDb(PluginCore* core, hf::Engine* eng, int p) {
    const hf::Patch& pt = hf::patch(p);
    if (pt.comp <= 0 || pt.aenv.a > 0.02f) return 0.0;
    const auto set = levelSets(p)[1];
    std::vector<MidiEvent> ev;
    const double st = 60.0 / RIFF_BPM / 2.0;
    for (int k = 0; k < 12; ++k)
        for (int n : set) { ev.push_back(tk::noteOn((int)sec(k * st), n)); ev.push_back(tk::noteOff((int)sec((k + 0.7) * st), n)); }
    std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
    setup(core, p);
    std::vector<float> l(48), r(48);
    const float* ins[2] = {l.data(), r.data()};
    float* outs[2] = {l.data(), r.data()};
    double sum = 0; int cnt = 0;
    size_t e = 0;
    for (int b = 0; b * 48 < (int)sec(12 * st); ++b) {
        std::vector<MidiEvent> c;
        while (e < ev.size() && ev[e].offset < (b + 1) * 48) { c.push_back(ev[e++]); c.back().offset -= b * 48; }
        Transport t; t.bpm = RIFF_BPM; t.valid = t.playing = true; t.ppq = b * 48 / FS * RIFF_BPM / 60.0;
        core->setTransport(t);
        core->setMidi(c.data(), (int)c.size());
        core->process(ins, outs, 48);
        const double hit = b * 48 / FS / st, in = (hit - std::floor(hit)) * st;
        if (hit >= 4 && in < 0.04) { sum += eng->compDb.load(); ++cnt; }
    }
    core->setMidi(nullptr, 0);
    return std::max(0.0, sum / std::max(1, cnt));
}
bool gCalibRest = false;
void calibrate(PluginCore* core, hf::Engine* eng) {
    const int N = hf::numPatches();
    std::string out = "// {name, inTrimDb, trimDb, driveLoDb, driveHiDb, compRestDb}: generated by Hellforge_test.exe --calib (shaper input\n"
                      "// -12 dBFS peak, output -14 dBFS short-term RMS, comp make-up of a running riff). Included by hellforge_patches.cpp.\n";
    auto row = [&](const hf::Patch& pt) {
        char line[200];
        std::snprintf(line, sizeof line, "{\"%s\", %.1ff, %.1ff, %.1ff, %.1ff, %.1ff},\n", pt.name, pt.inTrimDb, pt.trimDb, pt.driveLoDb, pt.driveHiDb, pt.compRestDb);
        out += line;
    };
    for (int p = 0; p < N; ++p) {
        hf::Patch& pt = const_cast<hf::Patch&>(hf::patch(p));   // test-only: calibrate in place
        if (gDemoOnly >= 0 && p != gDemoOnly) {   // --only N: recalibrate one patch, keep the others
            row(pt);
            continue;
        }
        if (gCalibRest) {
            pt.compRestDb = (float)riffMakeupDb(core, eng, p);
            std::printf("  %02d %-13s riff make-up %.1f dB\n", p + 1, pt.name, pt.compRestDb);
            row(pt);
            continue;
        }
        for (int it = 0; it < 2; ++it) pt.inTrimDb += (float)(-12.0 - shaperPeakDb(core, eng, p));
        for (int it = 0; it < 3; ++it) pt.trimDb += (float)(-14.0 - medianLevel(core, p, nullptr, nullptr, nullptr, nullptr, -1.0f, true));
        // DRIVE auto makeup at both ends (relative to the calibrated default)
        // (the howl patches self-oscillate at DRIVE 0 whatever the makeup, so the iteration may not
        // converge: keep the value with the smallest error seen, bounded to +-40 dB)
        const double ref = medianLevel(core, p, nullptr, nullptr, nullptr, nullptr, -1.0f, true);
        for (int end = 0; end < 2; ++end) {
            float& mk = end == 0 ? pt.driveLoDb : pt.driveHiDb;
            const float dv = end == 0 ? 0.0f : 1.0f;
            float bestMk = mk; double bestErr = 1e9;
            for (int it = 0; it < 5; ++it) {
                const double err = ref - medianLevel(core, p, nullptr, nullptr, nullptr, nullptr, dv, true);
                if (std::fabs(err) < bestErr) { bestErr = std::fabs(err); bestMk = mk; }
                if (std::fabs(err) < 0.1) break;
                mk = std::max(-40.0f, std::min(40.0f, mk + (float)err));
            }
            mk = bestMk;
        }
        pt.compRestDb = (float)riffMakeupDb(core, eng, p);
        row(pt);
        std::printf("  %02d %-13s inTrim %+6.1f dB  trim %+6.1f dB  drive makeup %+5.1f / %+5.1f dB\n", p + 1, pt.name, pt.inTrimDb, pt.trimDb, pt.driveLoDb, pt.driveHiDb);
    }
    const std::string path = gOutDir + "/hellforge_calib.inc";
    if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(out.data(), 1, out.size(), f); std::fclose(f); std::printf("wrote %s\n", path.c_str()); }
}

// ---------------------------------------------------------------- custom single-block patches
hf::Patch blockBase() {
    hf::Patch p;
    p.name = "TEST BLOCK"; p.cat = "TEST";
    p.vmode = hf::VM_MONO; p.voices = 1;
    p.aenv = {0.0005f, 0.3f, 1.0f, 0.01f};
    p.velAmp = 0;
    p.def[K_SPACE] = 0.5f;
    return p;
}

// ---------------------------------------------------------------- new engine blocks (v2 section 2 / test 6.19-6.23)
void blockTests(PluginCore* core, hf::Engine* eng) {
    const int N = hf::numPatches();
    // ---- ROT tables: 16 tables of 256 values in [-1, 1], table 0 = identity
    if (tk::section("blk.rot")) {
        bool ok = true;
        for (int t = 0; t < 16; ++t) for (int c = 0; c < 256; ++c) { const float v = hf::rotTableValue(t, c); ok = ok && v >= -1.0001f && v <= 1.0001f && std::isfinite(v); }
        TK_CHECK(ok, "ROT table values out of range");
        TK_CHECK(std::fabs(hf::rotTableValue(0, 0) + 1.0f) < 1e-5f && std::fabs(hf::rotTableValue(0, 255) - 1.0f) < 1e-5f, "ROT table 0 is not the identity");
        int distinct = 0;
        for (int t = 1; t < 16; ++t) { double d = 0; for (int c = 0; c < 256; ++c) d += std::fabs(hf::rotTableValue(t, c) - hf::rotTableValue(t - 1, c)); if (d > 1.0) ++distinct; }
        TK_CHECK(distinct == 15, "ROT tables not distinct (%d)", distinct);
    }
    // ---- FOLD ADAA: antiderivative continuous and periodic
    if (tk::section("blk.fold")) {
        double worst = 0;
        for (double u = -9.0; u < 9.0; u += 0.001) worst = std::max(worst, std::fabs(hf::AdaaFold::F(u + 1e-6) - hf::AdaaFold::F(u)));
        TK_CHECK(worst < 1e-5, "FOLD antiderivative not continuous (%.2e)", worst);
        TK_CHECK(std::fabs(hf::AdaaFold::F(0.3) - hf::AdaaFold::F(4.3)) < 1e-9 && std::fabs(hf::AdaaFold::T(0.5) - 0.5) < 1e-9 && std::fabs(hf::AdaaFold::T(1.5) - 0.5) < 1e-9,
                 "FOLD shape / period");
    }
    // ---- unison budget rule (6.x): copies x voices <= 24, mono up to 7
    if (tk::section("blk.unison")) for (int p = 0; p < N; ++p) {
        const hf::Patch& pt = hf::patch(p);
        const int vox = pt.vmode == hf::VM_POLY ? pt.voices : 1;
        TK_CHECK(eng->unisonFor(pt, 0) * vox <= 24 && eng->unisonFor(pt, 1) * vox <= 24, "%s breaks the unison budget", pt.name);
    }
    eng->testNoDrift = true;
    // ---- 6.21 SYNC sweep at A4 (o2 synced, pitch envelope sweeping it), PULSR at pw 0.02, PULSER lane on a 2 kHz sine
    if (tk::section("blk.pulse")) {
        hf::Patch p = blockBase();
        p.chainOn = false;
        p.o1.algo = hf::OSC_SAW; p.o1.db = -120;
        p.o2.algo = hf::OSC_SAW; p.o2.sync = true; p.o2.semis = 0;
        // static slave ratios (aliasing only), then a slow sweep (+24 -> 0 st over 20 s, so the moving
        // formant's own modulation sidebands stay inside the harmonic bins)
        double syncInh = -200;
        for (float st : {7.3f, 14.6f, 23.2f, -1.0f}) {
            if (st >= 0) { p.o2.semis = st; p.penv = hf::PE_NONE; }
            else { p.o2.semis = 0; p.penv = hf::PE_DROP; p.penvDest = hf::PD_O2; p.penvSt = 24; p.penvMs = 20000; p.penvCurve = 1; }
            setup(core, 0, {{K_VOLUME, 0.4f}}); eng->testSetPatch(p);
            Audio a = render(core, {tk::noteOn(0, 69)}, 1.2);
            const double inh = inharmonicDbc(mono(a), sec(0.25), 440.0, true);
            std::printf("sync A4, slave %s: inharmonic %.1f dBc (<= -40)\n", st >= 0 ? (st < 10 ? "+7.3 st" : st < 20 ? "+14.6 st" : "+23.2 st") : "sweep", inh);
            syncInh = std::max(syncInh, inh);
        }
        TK_CHECK(syncInh <= -40.0, "SYNC aliases (%.1f dBc)", syncInh);
        hf::Patch q = blockBase();
        q.chainOn = false;
        q.o1 = hf::OscP{}; q.o1.algo = hf::OSC_PULSR; q.o1.pulsrMs = 0.01f;   // clamps at pw 0.02
        setup(core, 0, {{K_VOLUME, 0.4f}}); eng->testSetPatch(q);
        Audio b = render(core, {tk::noteOn(0, 69)}, 1.0);
        const double pInh = inharmonicDbc(mono(b), sec(0.2), 440.0, true);
        if (std::getenv("HF_DUMP")) tk::writeWav((gOutDir + "/dump_pulsr.wav").c_str(), b.L, b.R, FS);
        std::printf("PULSR at pw 0.02 (A4): inharmonic %.1f dBc (<= -45)\n", pInh);
        TK_CHECK(pInh <= -45.0, "PULSR aliases (%.1f dBc)", pInh);
        // PULSR formant: the spectral null sits at 1/W whatever the note
        hf::Patch r = q; r.o1.pulsrMs = 1.0f;
        for (int note : {33, 45}) {
            setup(core, 0); eng->testSetPatch(r);
            Audio c = render(core, {tk::noteOn(0, note)}, 1.0);
            const auto P = spectrum(mono(c), sec(0.2), sec(1.0));
            const double nullDb = bandDb(P, 950, 1050), side = bandDb(P, 500, 600);
            std::printf("PULSR W 1 ms note %d: 1 kHz null %.1f dB under the 500-600 Hz band\n", note, side - nullDb);
            TK_CHECK(side - nullDb >= 10.0, "PULSR fixed-width formant missing (note %d)", note);
        }
        hf::Patch s = blockBase();
        s.o1.algo = hf::OSC_SINE;
        s.laneA = hf::LA_PULSER; s.pulserMs = 0.2f; s.pulserMix = 1.0f; s.fuzzDb = 0; s.tubeDb = 0; s.blend = 1.0f;
        setup(core, 0, {{K_GRIT, 0.5f}}); eng->testSetPatch(s);
        Audio d = render(core, {tk::noteOn(0, 95)}, 1.0);
        const double f0 = 440.0 * std::pow(2.0, (95 - 69) / 12.0);
        const double plInh = inharmonicDbc(mono(d), sec(0.2), f0, true);
        std::printf("PULSER lane on a %.0f Hz sine: inharmonic %.1f dBc (<= -40), level %.1f dB\n", f0, plInh, rms(d, sec(0.2), sec(0.9)));
        TK_CHECK(plInh <= -40.0, "PULSER lane aliases (%.1f dBc)", plInh);
        TK_CHECK(rms(d, sec(0.2), sec(0.9)) > -40.0, "PULSER lane silent");
        // the monostable lockout: a pulse wider than the period fires every other cycle (sub-octave)
        s.pulserMs = 0.8f;
        setup(core, 0, {{K_GRIT, 0.5f}}); eng->testSetPatch(s);
        Audio e = render(core, {tk::noteOn(0, 95)}, 1.0);
        const auto Pe = spectrum(mono(e), sec(0.2), sec(1.0));
        const double subOct = bandDb(Pe, f0 * 0.5 - 40, f0 * 0.5 + 40) - bandDb(Pe, f0 - 40, f0 + 40);
        std::printf("PULSER W 0.8 ms on a %.0f Hz sine: sub-octave %+.1f dB vs f0 (emergent)\n", f0, subOct);
        TK_CHECK(subOct > -6.0, "PULSER lockout does not create the sub-octave (%.1f dB)", subOct);
        // silence stays silent (no chatter)
        setup(core, 0, {{K_GRIT, 0.5f}}); eng->testSetPatch(s);
        Audio z = render(core, {tk::noteOn(0, 57), tk::noteOff((int)sec(0.2), 57)}, 1.5);
        TK_CHECK(dbOf(peak(z, sec(1.0), sec(1.5))) < -90, "PULSER chatters in silence (%.1f dBFS)", dbOf(peak(z, sec(1.0), sec(1.5))));
    }
    // ---- STARVE: the decay sputters (more broken-up 1 ms windows than the same note through FUZZ)
    if (tk::section("blk.starve")) {
        auto brokenShare = [&](uint8_t lane, double t0) {
            hf::Patch p = blockBase();
            p.o1.algo = hf::OSC_SINE; p.aenv = {0.0005f, 0.6f, 0.0f, 0.6f};
            p.laneA = lane; p.starveS = 0.9f; p.fuzzDb = 36; p.blend = 1.0f;
            setup(core, 0); eng->testSetPatch(p);
            Audio a = render(core, {tk::noteOn((int)sec(t0), 45)}, 1.0 + t0);
            if (std::getenv("HF_DUMP")) tk::writeWav((gOutDir + (lane == hf::LA_STARVE ? "/dump_starve.wav" : "/dump_fuzz.wav")).c_str(), a.L, a.R, FS);
            // sputter events: a 2 ms window at least 15 dB below the loudest window on both sides
            // (within 10 ms), the neighbours still above -45 dBFS: the decay breaks up instead of fading
            const auto m = mono(a);
            const size_t W = sec(0.002);
            std::vector<double> e;
            for (size_t s = 0; s + W <= m.size(); s += W) { double acc = 0; for (size_t i = s; i < s + W; ++i) acc += (double)m[i] * m[i]; e.push_back(10.0 * std::log10(acc / W + 1e-30)); }
            int events = 0;
            for (size_t i = 5; i + 5 < e.size(); ++i) {
                double l = -300, r = -300;
                for (size_t j = i - 5; j < i; ++j) l = std::max(l, e[j]);
                for (size_t j = i + 1; j <= i + 5; ++j) r = std::max(r, e[j]);
                if (l > -45 && r > -45 && e[i] < l - 15 && e[i] < r - 15) { ++events; i += 2; }
            }
            return (double)events;
        };
        // the sputter is random (1 .. 10 events, mean 4.3, the same in version 2.0): judge the mean of 32 notes
        double bs = 0, bf = 0;
        for (int k = 0; k < 32; ++k) { bs += brokenShare(hf::LA_STARVE, 0.01 * k) / 32.0; bf += brokenShare(hf::LA_FUZZ, 0.01 * k) / 32.0; }
        std::printf("STARVE: %.1f sputter events per decay (FUZZ %.1f)\n", bs, bf);
        TK_CHECK(bs >= 3.0 && bf <= 0.5, "STARVE does not sputter on the decay");
    }
    // ---- RING: inharmonic sidebands appear at |f1 +- f2|
    if (tk::section("blk.ring")) {
        hf::Patch p = blockBase();
        p.chainOn = false;
        p.o1.algo = hf::OSC_SINE; p.o2.algo = hf::OSC_SINE; p.o2.semis = 6; p.o2.cents = 37; p.ring = 1.0f;
        setup(core, 0); eng->testSetPatch(p);
        eng->testNoDrift = false;   // keep the cents
        Audio a = render(core, {tk::noteOn(0, 57)}, 1.0);
        eng->testNoDrift = true;
        const double f1 = 220.0, f2 = 220.0 * std::pow(2.0, 6.37 / 12.0);
        const auto P = spectrum(mono(a), sec(0.2), sec(1.0));
        const double sum = bandDb(P, f1 + f2 - 15, f1 + f2 + 15), carrier = bandDb(P, f1 - 15, f1 + 15);
        std::printf("RING: f1+f2 sideband %.1f dB over the carrier\n", sum - carrier);
        TK_CHECK(sum - carrier > 20.0, "RING mix does not suppress the carrier / make sidebands");
    }
    // ---- FORMANT3 + DEMON: the shift moves the formants down
    if (tk::section("blk.formant")) {
        auto cent = [&](float demon) {
            hf::Patch p = blockBase();
            p.chainOn = false;
            p.o1.algo = hf::OSC_SAW; p.flt = hf::FLT_FORMANT; p.vowel = 0; p.demon = demon;
            setup(core, 0); eng->testSetPatch(p);
            Audio a = render(core, {tk::noteOn(0, 45)}, 1.0);
            return centroid(spectrum(mono(a), sec(0.2), sec(1.0)));
        };
        const double c1 = cent(1.0f), c6 = cent(0.6f);
        std::printf("FORMANT3: centroid %.0f Hz at DEMON 1.0, %.0f Hz at 0.6\n", c1, c6);
        TK_CHECK(c6 < c1 * 0.8, "DEMON shift does not lower the formants");
    }
    // ---- GATED noise: square-gated at 36.7 Hz
    if (tk::section("blk.gated")) {
        hf::Patch p = blockBase();
        p.chainOn = false;
        p.o1.algo = hf::OSC_OFF;
        p.nz[0].type = hf::NZ_GATED; p.nz[0].db = 0; p.nz[0].rateHz = 36.7f;
        setup(core, 0); eng->testSetPatch(p);
        Audio a = render(core, {tk::noteOn(0, 45)}, 1.0);
        // envelope at 0.5 ms resolution: periodic on/off at 27.2 ms
        const auto m = mono(a);
        std::vector<float> env;
        for (size_t s = sec(0.1); s + 24 <= sec(0.9); s += 24) { double acc = 0; for (size_t i = s; i < s + 24; ++i) acc += (double)m[i] * m[i]; env.push_back((float)std::sqrt(acc / 24)); }
        const double rate = tk::pitchAutocorr(env, 0, env.size(), FS / 24.0, 10, 200);
        std::printf("GATED noise: gate rate %.1f Hz (36.7)\n", rate);
        TK_CHECK(std::fabs(rate - 36.7) < 1.5, "gated noise rate %.1f Hz", rate);
    }
    // ---- crusher PRE vs POST: the PRE crusher's aliasing goes through the lanes (more inharmonic density)
    if (tk::section("blk.crusher")) {
        // PRE (before the lanes) crushes what both lanes see; POST only lane A: on a tube-only blend
        // the PRE crusher is heard, the POST one is not
        auto inh = [&](bool pre) {
            hf::Patch p = blockBase();
            p.o1.algo = hf::OSC_SINE; p.fuzzDb = 20; p.tubeDb = 12; p.blend = 0.0f;
            p.crushPre = pre; p.crushBits = 6; p.crushHz = 7000; p.crushMix = 1.0f;
            setup(core, 0); eng->testSetPatch(p);
            Audio a = render(core, {tk::noteOn(0, 57)}, 1.0);
            return inharmonicDbc(mono(a), sec(0.2), 220.0);
        };
        const double iPre = inh(true), iPost = inh(false);
        std::printf("crusher on a tube-lane blend: PRE %.1f dBc vs POST %.1f dBc inharmonic\n", iPre, iPost);
        TK_CHECK(iPre > iPost + 20.0, "crusher PRE position does not reach lane B");
    }
    // ---- 6.20 STUTTER
    if (tk::section("blk.stutter")) {
        // attack repeat: the first repeat equals the step's first (live) slice
        hf::Patch p = blockBase();
        p.chainOn = false;
        p.o1.algo = hf::OSC_SAW; p.aenv = {0.0005f, 0.05f, 0.3f, 0.01f};
        p.stMask = 0xFFFF; p.stSlice = 0.125f; p.stAlways = true; p.def[K_CHOP] = 4.0f / 7.0f;
        setup(core, 0); eng->testSetPatch(p);
        Audio a = render(core, {tk::noteOn(0, 45), tk::noteOff((int)sec(0.4), 45)}, 0.6);   // step 1/16 = 125 ms, slice 1/32 = 62.5 ms
        const auto m = mono(a);
        const size_t L = sec(0.0625), s0 = 0, s1 = L;
        double xy = 0, xx = 0, yy = 0;
        for (size_t i = sec(0.002); i < L - sec(0.002); ++i) { xy += (double)m[s0 + i] * m[s1 + i]; xx += (double)m[s0 + i] * m[s0 + i]; yy += (double)m[s1 + i] * m[s1 + i]; }
        const double corr = xy / std::sqrt(xx * yy + 1e-30);
        std::printf("stutter: first repeat vs first slice correlation %.3f (>= 0.9)\n", corr);
        TK_CHECK(corr >= 0.9, "stutter does not repeat the attack (corr %.3f)", corr);
        // clicks: a sine through the stutter, HP 5 kHz outside the 1 ms crossfades
        hf::Patch q = p;
        q.o1.algo = hf::OSC_SINE; q.aenv = {0.0005f, 0.3f, 1.0f, 0.01f}; q.stPitch = -0.7f;
        setup(core, 0, {{K_VOLUME, 0.6f}}); eng->testSetPatch(q);
        Audio b = render(core, {tk::noteOn(0, 57)}, 2.0);
        const auto h = hp5k(mono(b));
        const size_t grid = sec(0.0625), ex = sec(0.0015);
        double outside = 0, inside = 0;
        for (size_t i = sec(0.05); i < h.size(); ++i) {
            const size_t ph = i % grid;
            const bool near = ph < ex + sec(0.001) || ph > grid - sec(0.0005);
            if (near) inside = std::max(inside, (double)std::fabs(h[i])); else outside = std::max(outside, (double)std::fabs(h[i]));
        }
        std::printf("stutter clicks (sine, HP5k): outside the crossfades %.1f dBFS, inside %.1f dBFS\n", dbOf(outside), dbOf(inside));
        TK_CHECK(dbOf(outside) < -60.0, "stutter clicks outside its crossfades (%.1f dBFS)", dbOf(outside));
        TK_CHECK(dbOf(inside) < -30.0, "stutter crossfades too abrupt (%.1f dBFS)", dbOf(inside));
        // ROLL down to 1/256 with the wheel up: finite
        setup(core, idx("GLITCHER"));
        Audio c = render(core, {tk::cc(0, 1, 127), tk::noteOn(0, 33)}, 3.0, 256, 140.0);
        TK_CHECK(finite(c) && peak(c) <= 1.0, "stutter ROLL not finite");
        // 40 bpm RAND: never reads past 1.9 s
        setup(core, idx("SHREDDER"));
        eng->testStutterMaxBack = 0;
        Audio d = render(core, {tk::cc(0, 1, 127), tk::noteOn(0, 45)}, 8.0, 256, 40.0);
        std::printf("stutter RAND at 40 bpm: furthest read %.2f s back (<= 1.9)\n", eng->testStutterMaxBack / FS);
        TK_CHECK(eng->testStutterMaxBack <= 1.9 * FS + 2, "stutter reads past 1.9 s (%.2f s)", eng->testStutterMaxBack / FS);
        TK_CHECK(finite(d), "stutter RAND not finite");
    }
    if (tk::section("blk.stutter20bpm", 4)) {
        // CHOP 1/4 (one beat per step) at 20 bpm: a step lasts 3 s, longer than the 1.9 s limit and the
        // ring; the held slice is re-anchored, so no read goes further back (44.1 and 192 kHz)
        int item = 0;
        for (double fsT : {44100.0, 192000.0}) {
            FS = fsT;
            core->prepare(fsT, 256);
            for (const char* nm : {"SHREDDER", "GLITCHER"}) {
                if (!tk::mine(item++)) continue;
                setup(core, idx(nm), {{K_CHOP, 1.0f / 7.0f}});
                eng->testStutterMaxBack = 0;
                std::vector<MidiEvent> ev;
                // (GLITCHER repeats on steps 5-6 and 9: 3 s per step, so 20 s reaches them)
                for (int k = 0; k < 40; ++k) { ev.push_back(tk::noteOn((int)sec(0.5 * k), 45)); ev.push_back(tk::noteOff((int)sec(0.5 * k + 0.4), 45)); }
                Audio e = render(core, ev, 20.0, 256, 20.0);
                std::printf("stutter %s CHOP 1/4 at 20 bpm, %.0f kHz: furthest read %.2f s back (<= 1.9)\n", nm, fsT / 1000.0, eng->testStutterMaxBack / FS);
                TK_CHECK(eng->testStutterMaxBack <= 1.9 * FS + 2, "%s stutter reads %.2f s back at 20 bpm", nm, eng->testStutterMaxBack / FS);
                TK_CHECK(finite(e) && peak(e) <= 1.0, "%s stutter at 20 bpm not finite", nm);
            }
        }
        FS = 48000.0;
        core->prepare(FS, 256);
    }
    if (tk::section("blk.stutterlock")) {
        hf::Patch q = blockBase();   // the sine patch of the click test above
        q.chainOn = false;
        q.stMask = 0xFFFF; q.stSlice = 0.125f; q.stAlways = true; q.def[K_CHOP] = 4.0f / 7.0f;
        q.o1.algo = hf::OSC_SINE; q.aenv = {0.0005f, 0.3f, 1.0f, 0.01f}; q.stPitch = -0.7f;
        // tempo change re-locks within one step: count steps over 1 s at 90 vs 180 bpm
        auto seams = [&](double bpm) {
            hf::Patch r = q; r.stMask = 0x5555; r.stPitch = 0;
            setup(core, 0); eng->testSetPatch(r);
            eng->testStutterSeams = 0;
            render(core, {tk::noteOn(0, 57)}, 2.0, 256, bpm);
            return eng->testStutterSeams;
        };
        const int s90 = seams(90.0), s180 = seams(180.0);
        std::printf("stutter seams in 2 s: %d at 90 bpm, %d at 180 bpm\n", s90, s180);
        TK_CHECK(s180 > s90 * 1.7 && s180 < s90 * 2.3, "stutter does not follow the tempo");
        // CHOP on a stutter patch sets the repeat grid (repeat presence differs between 1/16 and 1/4)
        double sp[2];
        const float chop[2] = {1.0f / 7.0f, 4.0f / 7.0f};
        for (int i = 0; i < 2; ++i) {
            setup(core, idx("GLITCHER"), {{K_CHOP, chop[i]}});
            Audio e = render(core, chugEv(33, 2.5), 3.0, 256, RIFF_BPM);
            sp[i] = rms(e, sec(0.5), sec(2.5));
            std::vector<double> cc, ll;
            frameStats(mono(e), sec(0.2), sec(2.6), cc, ll);
            sp[i] = stdDev(ll);
        }
        std::printf("GLITCHER CHOP 1/4 vs 1/16: level movement %.2f vs %.2f dB\n", sp[0], sp[1]);
        TK_CHECK(std::fabs(sp[0] - sp[1]) > 0.3, "CHOP does not change the stutter grid");
    }
    eng->testNoDrift = false;
    // ---- 6.19 HOWL safety (MIC FEEDBACK)
    if (tk::section("blk.howl")) {
        const int mf = idx("MIC FEEDBACK");
        setup(core, mf, {{K_GRIT, 1.0f}});
        eng->testHowlPeak = 0;
        Audio a = render(core, {tk::cc(0, 1, 127), tk::noteOn(0, 26), tk::noteOff((int)sec(0.064), 26), tk::noteOn((int)sec(1.0), 33), tk::noteOff((int)sec(1.5), 33)}, 3.0, 256, RIFF_BPM);
        std::printf("howl: GRIT 1 + MW: loop peak %.2f, output peak %.2f dBFS\n", eng->testHowlPeak, dbOf(peak(a)));
        TK_CHECK(finite(a) && peak(a) <= 1.0 && eng->testHowlPeak <= 1.7f, "howl unbounded (%.2f)", eng->testHowlPeak);
        // bloom after a 1/16 staccato note on D1
        setup(core, mf);
        const double st = 60.0 / RIFF_BPM / 4.0;
        Audio b = render(core, {tk::noteOn(0, 26), tk::noteOff((int)sec(st * 0.6), 26)}, 3.0, 256, RIFF_BPM);
        const double off = st * 0.6;
        double best = -200;
        for (double t = off; t < off + 0.25; t += 0.01) best = std::max(best, rms(b, sec(t), sec(t + 0.02)));
        const double fh = 36.708 * 4 * 4;   // H4, folded up to >= 300 Hz
        const auto P = spectrum(mono(b), sec(off + 0.1), sec(off + 0.4));
        const double nearFh = bandDb(P, fh * 0.94, fh * 1.06) - bandDb(P, 100, 8000);
        int kpk = 1;
        for (int k = 2; k < 2048; ++k) if (P[k] > P[kpk]) kpk = k;
        std::printf("howl bloom: %.1f dBFS within 250 ms after a 1/16 D1 note (>= -30), f_h %.0f Hz band share %.1f dB, spectral peak %.0f Hz\n", best, fh, nearFh, kpk * FS / 4096.0);
        TK_CHECK(best >= -30.0, "howl does not bloom (%.1f dBFS)", best);
        TK_CHECK(nearFh > -6.0, "howl not at f_h (%.1f dB)", nearFh);
        // stop: <= -100 dBFS 1 s after RELEASE + 300 ms with no voices (echo / reverb tails off)
        setup(core, mf, {{K_SPACE, 0.f}});
        b = render(core, {tk::noteOn(0, 26), tk::noteOff((int)sec(st * 0.6), 26)}, 3.0, 256, RIFF_BPM);
        const double rel = hf::releaseSec(hf::patch(mf), 0.5f);
        const double t0 = off + rel + 0.3 + 1.0;
        std::printf("howl stop: %.1f dBFS at %.2f s\n", dbOf(peak(b, sec(t0), sec(t0 + 0.2))), t0);
        TK_CHECK(dbOf(peak(b, sec(t0), sec(t0 + 0.2))) <= -100.0, "howl does not stop (%.1f dBFS)", dbOf(peak(b, sec(t0), sec(t0 + 0.2))));
        // note change while held: no step in the delay length (debug: sine through the howl patch)
        setup(core, mf, {{K_SPACE, 0.f}});
        Audio c = render(core, {tk::noteOn(0, 33), tk::noteOn((int)sec(0.6), 38), tk::noteOff((int)sec(1.2), 38)}, 1.3, 256, RIFF_BPM);
        const auto mc = mono(c);
        const double sBefore = tk::maxStep(mc, sec(0.3), sec(0.59)), sAt = tk::maxStep(mc, sec(0.59), sec(0.7)), sAfter = tk::maxStep(mc, sec(0.8), sec(1.15));
        std::printf("howl note change: step %.3f (before %.3f, after %.3f)\n", sAt, sBefore, sAfter);
        TK_CHECK(sAt < std::max(sBefore, sAfter) * 1.5 + 0.02, "howl note change steps");
    }
    // ---- 6.22 sub-focused patches <= 4 (currently 2)
    if (tk::section("blk.subfocus")) {
        std::printf("sub-focused patches: %d (limit 4)\n", hf::subFocusedCount());
        TK_CHECK(hf::subFocusedCount() <= 4, "too many sub-focused patches (%d)", hf::subFocusedCount());
    }
    // ---- 6.23 FBR buffers: DEMON SNARL at D1 (comb ratio 0.5) at 96 / 192 kHz keeps its pitch
    if (tk::section("blk.snarl")) {
        const int ds = idx("DEMON SNARL");
        for (double fs : {48000.0, 96000.0, 192000.0}) {
            FS = fs;
            core->prepare(fs, 256);
            eng->testNoDrift = true;
            setup(core, ds, {{K_MOTION, 0.f}, {K_GRIT, 0.f}, {K_SPACE, 0.f}});
            Audio a = render(core, {tk::noteOn(0, 26)}, 1.2);
            eng->testNoDrift = false;
            const double f = tk::pitchAutocorr(mono(a), sec(0.5), sec(0.6), FS, 15, 400);
            std::printf("DEMON SNARL D1 at %.0f Hz: %.2f Hz (%+.1f cents mod octave), finite %d\n", fs, f, centsOct(f, 36.708), (int)finite(a));
            TK_CHECK(finite(a) && std::fabs(centsOct(f, 36.708)) <= 5.0, "DEMON SNARL comb pitch at %.0f Hz", fs);
        }
        FS = 48000.0;
        core->prepare(FS, 256);
    }
    // ---- comb inverse-envelope feedback raises |fb| for negative fb too (TEAR BASS rings in the decay)
    if (tk::section("blk.comb")) {
        auto ring = [&](float ie) {
            hf::Patch p = blockBase();
            p.o1.algo = hf::OSC_SAW; p.fuzzDb = 10; p.blend = 1.0f; p.aenv = {0.0005f, 0.5f, 0.0f, 0.5f};
            p.fbr = hf::FBR_COMB; p.fbrFb = -0.6f; p.fbrIe = ie; p.fbrMix = 1.0f;
            core->prepare(FS, 256);   // power-on state (a ~1 dB comparison: no leftovers from earlier tests)
            setup(core, 0); eng->testSetPatch(p);
            Audio a = render(core, {tk::noteOn(0, 45)}, 1.0);
            const auto P = spectrum(mono(a), sec(0.25), sec(0.45));   // the decay while it can still be heard (-50 dB)
            // negative feedback: peaks at odd multiples of f/2 (an octave down)
            return bandDb(P, 110 * 0.5 - 8, 110 * 0.5 + 8) - bandDb(P, 40, 8000);
        };
        const double r0 = ring(0.0f), r3 = ring(0.3f);
        std::printf("comb fb -0.6 decay: sub resonance share %.1f dB (ie 0) -> %.1f dB (ie 0.3)\n", r0, r3);
        TK_CHECK(r3 > r0 + 1.0, "inverse-envelope feedback does not raise |fb| for negative fb");
    }
}

// ---------------------------------------------------------------- review regressions
void reviewTests(std::unique_ptr<PluginCore>& core, hf::Engine* eng, int N) {
    if (tk::section("rv.riser", 6)) {
        // TEAR RISER: no click when the Shepard phase wraps (every 2 bars), any TONE, MW 0 / 127
        double worstJump = 0;
        const int tr = idx("TEAR RISER");
        int item = 0;
        for (float tone : {0.f, 0.5f, 1.f})
            for (int mwv : {0, 127}) {
                if (!tk::mine(item++)) continue;
                setup(core.get(), tr, {{K_TONE, tone}, {K_SPACE, 0.f}, {K_MOTION, 0.f}, {K_GRIT, 0.f}});
                Audio a = render(core.get(), {tk::cc(0, 1, mwv), tk::noteOn(0, 57)}, 9.0);
                const auto h = hp5k(mono(a));
                std::vector<double> pk;
                for (double t = 2.0; t < 8.98; t += 0.01) pk.push_back(dbOf(tk::peakAbs(h, sec(t), sec(t + 0.01))));
                // a click is a 10 ms window far above the median of its +-150 ms neighbourhood
                double jump = -100, top = -300; size_t at = 0;
                for (size_t i = 15; i + 15 < pk.size(); ++i) {
                    std::vector<double> nb(pk.begin() + (long)i - 15, pk.begin() + (long)i + 16);
                    std::nth_element(nb.begin(), nb.begin() + 15, nb.end());
                    if (pk[i] - nb[15] > jump) { jump = pk[i] - nb[15]; at = i; top = pk[i]; }
                }
                worstJump = std::max(worstJump, jump);
                TK_CHECK(jump < 9.0 || top < -60.0, "TEAR RISER wrap click: TONE %.1f MW %d, HP5k %.1f dBFS, %.1f dB over its neighbourhood at %.2f s", tone, mwv, top, jump, 2.0 + 0.01 * at);
            }
        std::printf("tear riser: worst 10 ms HP5k peak %.1f dB over its +-150 ms neighbourhood (Shepard wraps every 2 bars)\n", worstJump);

    }
    if (tk::section("rv.aliasing")) {
        // aliasing of the 4x lanes (design 6.2): C7 at DRIVE 1, GRIT 0 (no crusher)
        eng->testNoDrift = true;
        for (const char* nm : {"FORGE RIFF", "TAPE CHUG", "HOWL LEAD", "STARVED"}) {
            const int p = idx(nm);
            for (int note : {84, 96}) {
                // C8 only on sine sources (a C8 FM / fold lead is source-limited, not a lane test)
                if (note == 96 && hf::patch(p).o1.algo != hf::OSC_SINE) continue;
                setup(core.get(), p, {{K_DRIVE, 1.f}, {K_GRIT, 0.f}, {K_SPACE, 0.f}, {K_MOTION, 0.f}, {K_SUB, 0.f}});
                Audio a = render(core.get(), {tk::noteOn(0, note)}, 1.3);
                const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);
                const double inh = inharmonicDbc(mono(a), sec(0.5), f0);
                if (std::getenv("HF_DUMP")) tk::writeWav((gOutDir + "/dump_alias_" + std::to_string(p) + "_" + std::to_string(note) + ".wav").c_str(), a.L, a.R, FS);
                std::printf("aliasing: %-12s note %d DRIVE 1: inharmonic %.1f dBc\n", nm, note, inh);
                TK_CHECK(inh <= -40.0, "%s note %d aliases (%.1f dBc, design <= -40)", nm, note, inh);
            }
        }

        eng->testNoDrift = false;
    }
    if (tk::section("rv.pmod", 5)) {
        // PMOD (motorised pedal): MOTION 0 vs default changes the movement on the PMOD patches
        eng->testNoDrift = true;
        int item = 0;
        for (const char* nm : {"FORGE RIFF", "MOTORPEDAL", "BITROT", "SAWBLADE", "FM GRINDER"}) {
            if (!tk::mine(item++)) continue;
            const int p = idx(nm);
            double cs[2], lsd[2];
            const float mv[2] = {0.f, hf::patch(p).def[K_MOTION]};
            for (int i = 0; i < 2; ++i) {
                setup(core.get(), p, {{K_MOTION, mv[i]}, {K_SPACE, 0.f}});
                Audio a = render(core.get(), {tk::noteOn(0, 33)}, 4.5);
                std::vector<double> c, l;
                frameStats(mono(a), sec(0.5), sec(4.5), c, l);
                cs[i] = stdDev(c); lsd[i] = stdDev(l);
            }
            std::printf("pmod %-11s centroid movement %.3f -> %.3f oct, level movement %.2f -> %.2f dB (MOTION 0 -> default)\n", nm, cs[0], cs[1], lsd[0], lsd[1]);
            TK_CHECK(cs[1] - cs[0] >= 0.05 || lsd[1] - lsd[0] >= 1.0, "%s: PMOD inaudible", nm);
        }
        eng->testNoDrift = false;

    }
    if (tk::section("rv.hiss", N)) {
        // TONE fully up keeps the bass patches out of hiss
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            // (SUB NOISE is exempt: its body is a band-passed gated noise buzz, the hiss is the sound)
            if (catOf(p) != "BASS" || nameOf(p) == "SUB NOISE") continue;
            setup(core.get(), p, {{K_TONE, 1.f}});
            Audio a = renderLevel(core.get(), p, 1.5, 2.0);
            const auto P = spectrum(mono(a), sec(0.2), sec(1.5));
            const double share = bandDb(P, 8000, 20000) - bandDb(P, 20, 20000);
            std::printf("  %-11s TONE 1: >8 kHz share %.1f dB\n", hf::patch(p).name, share);
            TK_CHECK(share <= -12.0, "%s TONE=1 too hissy (%.1f dB above 8 kHz)", hf::patch(p).name, share);
        }
    }
    if (tk::section("rv.velocity", N)) {
        // velocity reaches every patch (level or brightness)
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            auto vel = [&](int v, double& share3k) {
                setup(core.get(), p, {{K_SPACE, 0.f}});
                const int note = levelSets(p)[1][0];
                Audio b = render(core.get(), {tk::noteOn(0, note, v), tk::noteOff(sec(1.0), note)}, 1.2, 256, bpmFor(p));
                const auto Q = spectrum(mono(b), sec(0.02), sec(0.95));
                share3k = bandDb(Q, 3000, 20000) - bandDb(Q, 20, 20000);
                return stRms(b, 1.0);
            };
            double h30, h127;
            const double l30 = vel(30, h30), l127 = vel(127, h127);
            if (l127 - l30 < 4.0 && h127 - h30 < 3.0)
                std::printf("  velocity 30 -> 127 on %-12s: %+.1f dB, >3 kHz share %+.1f dB\n", hf::patch(p).name, l127 - l30, h127 - h30);
            TK_CHECK(l127 - l30 >= 3.0 || std::fabs(h127 - h30) >= 2.0, "%s ignores velocity (%.1f dB)", hf::patch(p).name, l127 - l30);
        }

    }
    if (tk::section("rv.release")) {
        // release follows the knob on driven PRE-comp patches (post-chain VCA)
        for (const char* nm : {"TAPE CHUG", "RED BASS", "SAWBLADE", "TEAR BASS", "HELL HORN"}) {
            const int p = idx(nm);
            setup(core.get(), p, {{K_SPACE, 0.f}, {K_CHOP, 0.f}});
            const double rel = hf::releaseSec(hf::patch(p), 0.5f);
            Audio a = render(core.get(), {tk::noteOn(0, 36), tk::noteOff(sec(0.6), 36)}, 0.6 + rel + 0.2);
            const double body = rms(a, sec(0.45), sec(0.6));
            const double at = rms(a, sec(0.6 + 0.5 * rel) - sec(0.004), sec(0.6 + 0.5 * rel) + sec(0.004));
            std::printf("  %-11s release %.0f ms: %.1f dB at half the release time\n", nm, rel * 1000, at - body);
            TK_CHECK(at - body <= -15.0, "%s release behaves like a gate (%.1f dB at half time)", nm, at - body);
        }

    }
    if (tk::section("rv.spacetail", N)) {
        // SPACE is audible in the tail (patches whose own release is short, so the tail is the FX)
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            if (hf::releaseSec(hf::patch(p), 0.5f) > 0.6f) continue;
            // the tail level, or (where a feedback howl fills the tail anyway) its stereo width,
            // envelope or timbre must change
            double tl[2], wd[2];
            std::vector<double> te[2], ts[2];
            const hf::Patch& pt = hf::patch(p);
            const double hold = 0.6 + std::min(1.5, (double)pt.aenv.a);
            for (int i = 0; i < 2; ++i) {
                setup(core.get(), p, {{K_SPACE, i ? 1.f : 0.f}, {K_CHOP, 0.f}});
                Audio a = render(core.get(), chordEv(levelSets(p)[1], hold), hold + 1.2, 256, bpmFor(p));
                tl[i] = rms(a, sec(hold + 0.05), sec(hold + 1.0)) - rms(a, sec(hold - 0.3), sec(hold));
                wd[i] = std::max(-40.0, widthDb(a, sec(hold + 0.05), sec(hold + 1.15)));
                Audio t; t.L.assign(a.L.begin() + sec(hold + 0.05), a.L.end()); t.R.assign(a.R.begin() + sec(hold + 0.05), a.R.end());
                te[i] = envelope(t);
                ts[i] = spectrum(mono(t), 0, t.L.size());
            }
            const double dl = tl[1] - tl[0], dw = wd[1] - wd[0], de = envDiff(te[0], te[1]), dt = specDiff(ts[0], ts[1]);
            const bool ok = dl >= 3.0 || dw >= 3.0 || de >= 2.0 || dt >= 3.0;
            if (!ok || dl < 3.0) std::printf("  SPACE tail on %-12s: level %+.1f dB, width %+.1f dB, envelope %.1f dB, timbre %.1f dB\n", pt.name, dl, dw, de, dt);
            TK_CHECK(ok, "%s: SPACE barely changes the tail", pt.name);
        }

    }
    if (tk::section("rv.blend")) {
        // mod wheel up between notes: the lane blend does not creep while silent
        setup(core.get(), 0, {{K_SPACE, 0.f}});
        render(core.get(), {tk::cc(0, 1, 64), tk::noteOn(sec(0.5), 45, 30)}, 0.505);
        const float blendAtOnset = eng->lastBlend();
        std::printf("blend 5 ms into a soft note after silence with MW 64: %.2f\n", blendAtOnset);
        TK_CHECK(blendAtOnset < 0.75f, "lane blend crept up while silent (%.2f)", blendAtOnset);

    }
    if (tk::section("rv.steal")) {
        // chords that steal several voices at once stay click-free
        auto stealPeak = [&](int chord, double atk) {
            core->reset();
            eng->forcePatch(hf::debugPatchIndex());
            core->setParam(K_ATTACK, (float)atk);
            core->setParam(K_VOLUME, 0.376f);   // -18 dB: 12 sines must not hit the safety clip
            core->reset();
            eng->forcePatch(hf::debugPatchIndex());
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 8; ++k) ev.push_back(tk::noteOn(0, 40 + k));
            for (int k = 0; k < chord; ++k) ev.push_back(tk::noteOn(sec(0.5), 60 + 3 * k));
            Audio a = render(core.get(), ev, 0.7);
            core->setParam(K_ATTACK, 0.5f);
            core->setParam(K_VOLUME, 0.75f);
            return dbOf(tk::peakAbs(hp5k(mono(a)), sec(0.49), sec(0.53))) + 18.0;   // full-scale equivalent
        };
        const double s1 = stealPeak(1, 0.85), s3 = stealPeak(3, 0.85), s4 = stealPeak(4, 0.85), s8 = stealPeak(8, 0.85);
        std::printf("multi-steal (HP5k peak): 1 %.1f, 3 %.1f, 4 %.1f, 8 %.1f dBFS\n", s1, s3, s4, s8);
        TK_CHECK(std::max({s1, s3, s4, s8}) < -60.0, "chord steal clicks");

    }
    if (tk::section("rv.pedal")) {
        // patch change while the sustain pedal holds a released chord: the chord keeps sounding
        {
            const int from = idx("DISSONANCE"), to = idx("HELL CHOIR");
            setup(core.get(), from, {{K_SPACE, 0.f}});
            std::vector<float> l(256), r(256);
            Audio b;
            Transport t; t.bpm = BPM; t.valid = true; t.playing = true;
            std::vector<MidiEvent> e0 = {tk::cc(0, 64, 127), tk::noteOn(0, 60), tk::noteOn(0, 64)};
            std::vector<MidiEvent> e1 = {tk::noteOff(0, 60), tk::noteOff(0, 64)}, e2 = {tk::cc(0, 64, 0)};
            const int nb = (int)(FS * 3.0 / 256);
            for (int blk = 0; blk < nb; ++blk) {
                std::vector<MidiEvent>* ev = nullptr;
                if (blk == 0) ev = &e0;
                if (blk == (int)(FS * 0.2 / 256)) ev = &e1;
                if (blk == (int)(FS * 0.6 / 256)) core->setParam(K_PATCH, hf::paramForPatch(to));
                if (blk == (int)(FS * 1.6 / 256)) ev = &e2;
                t.ppq = blk * 256 / FS * BPM / 60.0;
                core->setTransport(t);
                core->setMidi(ev ? ev->data() : nullptr, ev ? (int)ev->size() : 0);
                float* outs[2] = {l.data(), r.data()};
                const float* ins[2] = {l.data(), r.data()};
                core->process(ins, outs, 256);
                b.L.insert(b.L.end(), l.begin(), l.end());
                b.R.insert(b.R.end(), r.begin(), r.end());
            }
            core->setMidi(nullptr, 0);
            const double held = rms(b, sec(1.2), sec(1.55));
            std::printf("pedal-held chord across a patch change: %.1f dB in the new patch\n", held);
            TK_CHECK(eng->currentPatch() == to, "patch did not switch");
            TK_CHECK(held > -35.0, "pedal-held notes dropped on patch change (%.1f dB)", held);
        }
    }
}

// ---------------------------------------------------------------- per-patch clicks
void patchClickTests(PluginCore* core, hf::Engine* eng, int N) {
    (void)eng;
    // (a) every patch: the note-on edge (first 4 ms) stands no more than 9 dB above the attack that
    //     follows it (4-40 ms), and the note-off edge no more than 6 dB above the 40 ms before it
    //     (HP 5 kHz peaks; a saturated chug or a struck hit is a transient by design, a click is not)
    if (tk::section("clicks.edges", N)) {
    int worstP = 0; double worst = -100;
    for (int p = 0; p < N; ++p) {
        if (!tk::mine(p)) continue;
        const int note = levelSets(p)[1][0];
        setup(core, p, {{K_SPACE, 0.f}, {K_PUNCH, 0.f}});   // (PUNCH is a pick click by design)
        const hf::Patch& pt = hf::patch(p);
        const double hold = std::max(0.6, 0.4 + std::min(2.0, (double)pt.aenv.a * 2.0));
        Audio a = render(core, {tk::noteOn(sec(0.1), note), tk::noteOff(sec(0.1 + hold), note)}, 0.1 + hold + 0.5, 256, bpmFor(p));
        const auto h = hp5k(mono(a));
        const double t0 = 0.1, t1 = 0.1 + hold;
        const double on = dbOf(tk::peakAbs(h, sec(t0) - sec(0.001), sec(t0) + sec(0.004)));
        const double attack = dbOf(tk::peakAbs(h, sec(t0) + sec(0.004), sec(t0) + sec(0.040)));
        const double off = dbOf(tk::peakAbs(h, sec(t1) + sec(0.0005), sec(t1) + sec(0.006)));
        const double before = dbOf(tk::peakAbs(h, sec(t1) - sec(0.040), sec(t1)));
        const double exOn = on - std::max(attack, -70.0), exOff = off - std::max(before, -70.0);
        const double ex = std::max(exOn, exOff + 3.0);
        if (ex > worst) { worst = ex; worstP = p; }
        TK_CHECK(exOn <= 9.0 && exOff <= 6.0, "%s note on/off click: on %.1f vs attack %.1f, off %.1f vs before %.1f dBFS", pt.name, on, attack, off, before);
    }
    std::printf("per-patch note on/off: worst edge %.1f dB over its neighbourhood (%s)\n", worst, hf::patch(worstP).name);
    }
    // (b) patch change while a note is held, through every patch in turn: the switch fades through silence
    if (tk::section("clicks.switch", N)) {
    double worstSw = 0; int worstSwP = 0;
    for (int p = 0; p < N; ++p) {
        if (!tk::mine(p)) continue;
        const int q = (p + 1) % N;
        setup(core, p, {{K_SPACE, 0.f}});
        std::vector<float> l(256), r(256);
        Audio b;
        const int note = levelSets(p)[1][0];
        MidiEvent on = tk::noteOn(0, note);
        Transport t; t.bpm = BPM; t.valid = true; t.playing = true;
        for (int blk = 0; blk < (int)(FS * 1.2 / 256); ++blk) {
            if (blk == (int)(FS * 0.6 / 256)) core->setParam(K_PATCH, hf::paramForPatch(q));
            t.ppq = blk * 256 / FS * BPM / 60.0;
            core->setTransport(t);
            core->setMidi(blk == 0 ? &on : nullptr, blk == 0 ? 1 : 0);
            float* outs[2] = {l.data(), r.data()};
            const float* ins[2] = {l.data(), r.data()};
            core->process(ins, outs, 256);
            b.L.insert(b.L.end(), l.begin(), l.end());
            b.R.insert(b.R.end(), r.begin(), r.end());
        }
        core->setMidi(nullptr, 0);
        const auto h = hp5k(mono(b));
        const size_t sw = (size_t)(FS * 0.6 / 256) * 256;
        // fade-out (8 ms) against the old patch, fade-in against the new patch's own onset of that note
        const double before = tk::peakAbs(h, sw - sec(0.2), sw), fadeOut = tk::peakAbs(h, sw, sw + sec(0.0085));
        const double fadeIn = tk::peakAbs(h, sw + sec(0.0085), sw + sec(0.03)), after = tk::peakAbs(h, sw + sec(0.03), sw + sec(0.4));
        setup(core, q, {{K_SPACE, 0.f}});
        Audio fresh = render(core, {tk::noteOn(0, note)}, 0.1);
        const double freshOn = tk::peakAbs(hp5k(mono(fresh)), 0, sec(0.03));
        const double rOut = dbOf(fadeOut) - dbOf(std::max(before, 1e-4)), rIn = dbOf(fadeIn) - dbOf(std::max(std::max(after, freshOn), 1e-4));
        const double ratio = std::max(rOut, rIn);
        if (ratio > worstSw) { worstSw = ratio; worstSwP = p; }
        TK_CHECK(ratio <= 3.0, "patch change %s -> %s clicks (HP5k fade-out %+.1f dB, fade-in %+.1f dB)", hf::patch(p).name, hf::patch(q).name, rOut, rIn);
        TK_CHECK(finite(b), "patch change %s -> %s not finite", hf::patch(p).name, hf::patch(q).name);
    }
    std::printf("patch change while held (all %d pairs): worst %.1f dB HP5k over the patches (%s ->)\n", N, worstSw, hf::patch(worstSwP).name);
    }
}

// ======================================================================
// Regression tests of version 2.1 (one section per bug that 2.0 had) and of the new controls
// ======================================================================
// like render(), but with a callback before every block (position in samples): knob moves, odd transports
template <class F>
Audio renderWith(PluginCore* c, std::vector<MidiEvent> ev, double seconds, int block, double bpm, F&& before) {
    Audio a;
    const size_t n = sec(seconds);
    a.L.assign(n, 0.0f); a.R.assign(n, 0.0f);
    std::vector<float> zero((size_t)block, 0.0f);
    std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& x, const MidiEvent& y) { return x.offset < y.offset; });
    size_t e = 0;
    std::vector<MidiEvent> chunk;
    for (size_t p = 0; p < n; p += (size_t)block) {
        const int len = (int)std::min<size_t>((size_t)block, n - p);
        chunk.clear();
        while (e < ev.size() && (size_t)ev[e].offset < p + (size_t)len) {
            MidiEvent m = ev[e++];
            m.offset = (int32_t)((size_t)m.offset < p ? 0 : (size_t)m.offset - p);
            chunk.push_back(m);
        }
        Transport t;
        t.bpm = bpm; t.valid = true; t.playing = true; t.ppq = (double)p / FS * bpm / 60.0;
        before(p, t);
        c->setTransport(t);
        c->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {zero.data(), zero.data()};
        float* outs[2] = {a.L.data() + p, a.R.data() + p};
        c->process(ins, outs, len);
    }
    c->setMidi(nullptr, 0);
    return a;
}
// difference between two runs, relative to the signal
double residualDb(const Audio& a, const Audio& b) {
    double d = 0, s = 0;
    for (size_t i = 0; i < a.L.size() && i < b.L.size(); ++i) {
        const double l = (double)a.L[i] - b.L[i], r = (double)a.R[i] - b.R[i];
        d += l * l + r * r;
        s += (double)a.L[i] * a.L[i] + (double)a.R[i] * a.R[i];
    }
    return 10.0 * std::log10((d + 1e-20) / (s + 1e-20));
}
// level, then the share of four bands (60-250-1000-4000-12000 Hz) in dB
std::vector<double> levelBands(const Audio& a, size_t s0) {
    const auto P = spectrum(mono(a), s0, a.L.size());
    const double all = bandDb(P, 0, 24000);
    return {rms(a, s0, a.L.size()), bandDb(P, 60, 250) - all, bandDb(P, 250, 1000) - all, bandDb(P, 1000, 4000) - all, bandDb(P, 4000, 12000) - all};
}

void regressionTests(PluginCore* core, hf::Engine* eng, int N) {
    // The compressor sat wide open after a rest, so the first hit came 6-12 dB too quiet
    if (tk::section("fix.firsthit", N)) {
        double lo = 0, hi = 0;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const hf::Patch& pt = hf::patch(p);
            if (pt.compRestDb <= 0) continue;   // slow attacks and pads: nothing to hit
            if (pt.stMask != 0 || pt.vmode == hf::VM_POLY) continue;   // stutter patches rearrange the hits, chords ring over
            const int note = levelSets(p)[1][0];
            const double st = 60.0 / RIFF_BPM / 4.0;
            std::vector<MidiEvent> ev;
            for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 32}) {
                ev.push_back(tk::noteOn((int)sec(0.1 + k * st), note));
                ev.push_back(tk::noteOff((int)sec(0.1 + (k + 0.6) * st), note));
            }
            setup(core, p, {{K_SPACE, 0.f}, {K_CHOP, 0.f}});
            const Audio a = render(core, ev, 0.1 + 34 * st, 256, RIFF_BPM);
            auto hit = [&](int k) { return rms(a, sec(0.1 + k * st), sec(0.1 + k * st + 0.04)); };
            std::vector<double> s;
            for (int k = 6; k < 16; ++k) s.push_back(hit(k));
            std::sort(s.begin(), s.end());
            const double settled = 0.5 * (s[4] + s[5]), first = hit(0) - settled, rest = hit(32) - settled;
            std::printf("  first hit %02d %-13s settled %6.1f dB, first %+5.1f, after 4 beats rest %+5.1f, peak %.1f dBFS\n", p + 1, pt.name, settled, first, rest, dbOf(peak(a)));
            lo = std::min({lo, first, rest}); hi = std::max({hi, first, rest});
            TK_CHECK(std::min(first, rest) >= -6.0 &&   // (slow attacks and beating unisons: a single hit scatters)
                      std::max(first, rest) <= 3.5, "%s: first hit %+.1f dB, after a rest %+.1f dB against the running riff", pt.name, first, rest);
        }
        std::printf("first hits: %+.1f .. %+.1f dB against the running riff\n", lo, hi);
    }
    // SPACE at 0 froze the echo and reverb buffers: turning it up again replayed audio from seconds ago,
    // and turning it down cut the running tail
    if (tk::section("fix.spaceghost", N)) {
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p) || !hf::hasOwnFx(hf::patch(p))) continue;
            const int n = levelSets(p)[1][0];
            const std::vector<MidiEvent> soft = {tk::noteOn((int)sec(5.95), n, 1), tk::noteOff((int)sec(5.975), n)};   // wakes the engine
            auto ev = soft;
            ev.push_back(tk::noteOn(0, n)); ev.push_back(tk::noteOff((int)sec(0.9), n));
            auto move = [&](size_t s, Transport&) { core->setParam(K_SPACE, s < sec(1.0) || s >= sec(6.0) ? 1.0f : 0.0f); };
            setup(core, p, {{K_SPACE, 1.f}});
            const Audio a = renderWith(core, ev, 7.0, 256, BPM, move);
            setup(core, p, {{K_SPACE, 0.f}});
            const Audio b = renderWith(core, soft, 7.0, 256, BPM, [&](size_t s, Transport&) { core->setParam(K_SPACE, s >= sec(6.0) ? 1.0f : 0.0f); });
            setup(core, p, {{K_SPACE, 1.f}});
            const Audio c = render(core, {tk::noteOn(0, n), tk::noteOff((int)sec(0.9), n)}, 1.3);
            setup(core, p, {{K_SPACE, 1.f}});   // the same playing, SPACE stays down (the compressor lifts what rings on)
            const Audio d = renderWith(core, ev, 7.0, 256, BPM, [&](size_t s, Transport&) { core->setParam(K_SPACE, s < sec(1.0) ? 1.0f : 0.0f); });
            const double ghost = dbOf(peak(a, sec(6.0), sec(6.8))), clean = std::max(dbOf(peak(b, sec(6.0), sec(6.8))), dbOf(peak(d, sec(6.0), sec(6.8))));
            const double tail = rms(a, sec(1.06), sec(1.2)), und = rms(c, sec(1.06), sec(1.2));
            std::printf("  space %02d %-13s back up after 5 s: peak %.1f dBFS (without echo or history: %.1f); tail after going down %.1f dB (left alone %.1f)\n",
                        p + 1, hf::patch(p).name, ghost, clean, tail, und);
            TK_CHECK(ghost < std::max(clean + 6.0, -45.0), "%s: SPACE replays old audio (%.1f dBFS, clean %.1f)", hf::patch(p).name, ghost, clean);
            TK_CHECK(tail > und - 4.0, "%s: SPACE down cuts the tail (%.1f, left alone %.1f)", hf::patch(p).name, tail, und);
        }
    }
    // VOLUME and SPACE turned down in a rest: the engine sleeps then, and the next note began with the old setting
    if (tk::section("fix.turned-asleep", N)) {
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const int n = levelSets(p)[1][0];
            const double wait = 20.0, off = 0.5;
            const std::vector<MidiEvent> ev = {tk::noteOn(0, n), tk::noteOff((int)sec(off), n), tk::noteOn((int)sec(wait), n), tk::noteOff((int)sec(wait + 0.3), n)};
            setup(core, p, {{K_RELEASE, 0.f}});
            const Audio a = renderWith(core, ev, wait + 0.5, 256, BPM, [&](size_t s, Transport&) { core->setParam(K_VOLUME, s < sec(wait - 1) ? 0.75f : 0.0f); });
            const double was = dbOf(peak(a, 0, sec(0.5))), left = dbOf(peak(a, sec(wait), sec(wait + 0.5)));
            std::printf("  asleep %02d %-13s peak %.1f dBFS, VOLUME 0 in the rest: %.1f dBFS\n", p + 1, hf::patch(p).name, was, left);
            TK_CHECK(was > -40.0 && left < -100.0, "%s: VOLUME turned to 0 in a rest, the next note still peaks at %.1f dBFS", hf::patch(p).name, left);
        }
    }
    // SHREDDER picked random repeats before anything had been played: up to 286 ms of silence
    if (tk::section("fix.stutterstart")) {
        double late = 0;
        for (int p = 0; p < N; ++p) {
            if (hf::patch(p).stMask == 0) continue;
            for (double t0 : {0.013, 0.31, 0.77, 1.21}) {
                setup(core, p);
                const Audio a = render(core, {tk::noteOn((int)sec(t0), 45), tk::noteOff((int)sec(t0 + 0.6), 45), tk::noteOn((int)sec(t0 + 3.0), 45)}, t0 + 4.0, 256, RIFF_BPM);
                for (double on : {t0, t0 + 3.0}) {
                    double t = 0;
                    while (t < 0.5 && dbOf(peak(a, sec(on + t), sec(on + t + 0.001))) < -40) t += 0.001;
                    late = std::max(late, t);
                    TK_CHECK(t <= 0.03, "%s: note at %.2f s is heard %.0f ms late", hf::patch(p).name, on, t * 1000);
                }
            }
        }
        std::printf("stutter patches: a note after silence is heard within %.0f ms\n", late * 1000);
    }
    // a host that reports NaN / infinite tempo or position crashed the pedal sequence of some patches
    if (tk::section("fix.transport", N)) {
        const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
        const double bad[] = {nan, inf, -inf, 1e300, -1e300, 0.0, -120.0, 1e18};
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            setup(core, p);
            const auto ev = levelNotes(p, 1.4);
            const Audio a = renderWith(core, ev, 1.5, 256, BPM, [&](size_t s, Transport& t) {
                const size_t k = s / 256;
                if (s > sec(0.8) || k % 3 == 0) return;
                if (k % 3 == 1) t.bpm = bad[k % 8]; else t.ppq = bad[k % 8];
            });
            TK_CHECK(finite(a) && peak(a) <= 1.0 && rms(a, sec(1.0), sec(1.4)) > -45, "%s after a broken transport: finite %d, %.1f dB", hf::patch(p).name, (int)finite(a), rms(a, sec(1.0), sec(1.4)));
        }
    }
    // the chain ran in pieces cut at the host's block borders: BITROT, ANVIL and others changed by up to 7 dB
    if (tk::section("fix.blockfree", N)) {
        double worst = -300; std::string wn;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const auto ev = levelNotes(p, 0.8);
            setup(core, p);
            const Audio ref = render(core, ev, 1.1, 256, bpmFor(p));
            for (int blk : {1, 7, 64, 511}) {
                setup(core, p);
                const double r = residualDb(ref, render(core, ev, 1.1, blk, bpmFor(p)));
                if (r > worst) { worst = r; wn = hf::patch(p).name; }
                // (a few patches feed back chaotically: a rounding difference grows to -20 dB, inaudible as a level or tone)
                TK_CHECK(r <= -15.0, "%s: block %d differs from 256 by %.1f dB of the signal", hf::patch(p).name, blk, r);
            }
        }
        std::printf("block sizes 1 / 7 / 64 / 511: largest difference %.1f dB of the signal (%s)\n", worst, wn.c_str());
    }
    // reset() left LFOs, drift and the pedal behind: a bounce differed from the one before
    if (tk::section("fix.reset", N)) {
        double worst = -300; std::string wn;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const auto ev = levelNotes(p, 0.8);
            setup(core, p);
            const Audio a = render(core, ev, 1.37, 256, bpmFor(p));
            core->reset();
            const double r = residualDb(a, render(core, ev, 1.37, 256, bpmFor(p)));
            if (r > worst) { worst = r; wn = hf::patch(p).name; }
            TK_CHECK(r <= -30.0, "%s: the second bounce differs by %.1f dB of the signal", hf::patch(p).name, r);
        }
        std::printf("bounce, reset, bounce: largest difference %.1f dB of the signal (%s)\n", worst, wn.c_str());
        if (tk::once()) {
            setup(core, idx("HELL CHOIR"), {{K_SPACE, 0.f}});
            render(core, {tk::cc(0, 64, 127), tk::noteOn(10, 60)}, 0.2);
            core->reset();
            const Audio a = render(core, {tk::noteOn(0, 60), tk::noteOff((int)sec(0.3), 60)}, 4.5);
            TK_CHECK(rms(a, sec(4.0), sec(4.5)) < -80, "the sustain pedal survives reset() (%.1f dB)", rms(a, sec(4.0), sec(4.5)));
        }
    }
    // CC121 (reset all controllers) was ignored
    if (tk::section("fix.cc121")) {
        eng->testNoDrift = true;
        setup(core, idx("TAPE CHUG"), {{K_SUB, 0.f}, {K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}});
        const Audio a = render(core, {tk::cc(0, 1, 127), tk::cc(0, 64, 127), tk::pitchBend(0, 1.0f), tk::cc(100, 121, 0), tk::noteOn(200, 57), tk::noteOff((int)sec(1.0), 57)}, 3.0);
        const double f = tk::pitchAutocorr(mono(a), sec(0.5), sec(0.4), FS, 50, 1000);
        TK_CHECK(std::fabs(centsOct(f, 220.0)) < 3.0, "CC121 must centre the bend (%.2f Hz)", f);
        TK_CHECK(rms(a, sec(2.5), sec(3.0)) < -80, "CC121 must lift the pedal");
        eng->testNoDrift = false;
    }
    // the STARVE sputter was drawn once per sample: another sound at every rate
    if (tk::section("fix.starverate", 3)) {
        const double keep = FS;
        int item = 0;
        for (const char* nm : {"STARVED", "MIC FEEDBACK", "SAWBLADE"}) {
            if (!tk::mine(item++)) continue;
            const int p = idx(nm);
            std::vector<double> ref;
            for (double fs : {48000.0, 44100.0, 96000.0, 192000.0}) {
                FS = fs;
                core->prepare(fs, 512);
                setup(core, p);
                const auto b = levelBands(renderLevel(core, p, 4.0, 4.0), sec(0.5));
                if (ref.empty()) { ref = b; continue; }
                for (size_t k = 0; k < b.size(); ++k)
                    TK_CHECK(std::fabs(b[k] - ref[k]) <= 1.5, "%s at %.0f Hz: band %d %.1f dB, at 48 kHz %.1f", nm, fs, (int)k, b[k], ref[k]);
            }
        }
        FS = keep;
        core->prepare(FS, 256);
    }
    // echoes longer than the idle timer were lost at slow tempos
    if (tk::section("fix.slowecho")) {
        for (int p = 0; p < N; ++p) {
            const hf::Patch& pt = hf::patch(p);
            if (pt.echoMix <= 0 || pt.echoBeats < 0.5f || pt.stMask != 0) continue;
            const double bpm = 45.0, d = std::min(2.0, (double)pt.echoBeats * 60.0 / bpm);
            const int n = levelSets(p)[1][0];
            setup(core, p, {{K_SPACE, 0.8f}, {K_RELEASE, 0.2f}});
            const Audio a = renderWith(core, {tk::noteOn(0, n), tk::noteOff((int)sec(0.25), n)}, d + 1.0, 256, bpm, [](size_t, Transport&) {});
            const double dry = rms(a, 0, sec(0.25)), echo = rms(a, sec(d + 0.02), sec(d + 0.25));
            std::printf("  echo at 45 bpm %-13s %.2f s: %.1f dB below the note\n", pt.name, d, dry - echo);
            TK_CHECK(echo > dry - 40.0, "%s: no echo at 45 bpm (%.1f dB under the note)", pt.name, dry - echo);
        }
    }
    // the per-voice pre-drive ran at 1x: high notes of the driven patches grew inharmonic tones
    if (tk::section("fix.prealias")) {
        eng->testNoDrift = true;
        const struct { const char* nm; int note; double lim; } kC[] = {{"FORGE RIFF", 72, -48}, {"FORGE RIFF", 60, -60}, {"RED BASS", 72, -55}, {"TEAR BASS", 60, -65}, {"NINE STRING", 72, -42}};
        for (const auto& c : kC) {
            setup(core, idx(c.nm), {{K_GRIT, 0.f}, {K_SPACE, 0.f}, {K_MOTION, 0.f}, {K_SUB, 0.f}, {K_CHOP, 0.f}});
            const Audio a = render(core, {tk::noteOn(0, c.note)}, 1.4);
            const double inh = inharmonicDbc(mono(a), sec(0.5), 440.0 * std::pow(2.0, (c.note - 69) / 12.0));
            std::printf("pre-drive: %-12s note %d inharmonic %.1f dBc (limit %.0f)\n", c.nm, c.note, inh, c.lim);
            TK_CHECK(inh <= c.lim, "%s note %d aliases (%.1f dBc)", c.nm, c.note, inh);
        }
        eng->testNoDrift = false;
    }
    // stopped host: the first note after a rest starts the patch's pattern, whenever it is played
    if (tk::section("fix.stopped")) {
        for (int p = 0; p < N; ++p) {
            if (hf::patch(p).def[K_CHOP] <= 0.0f || (hf::patch(p).chopPattern & 1) == 0 || hf::patch(p).stMask != 0) continue;
            double lo = 1e9, hi = -1e9;
            for (double t0 : {1.5, 1.61, 1.73, 1.87}) {
                setup(core, p, {{K_SPACE, 0.f}});
                const int n = levelSets(p)[1][0];
                const Audio a = renderStopped(core, {tk::noteOn((int)sec(t0), n)}, t0 + 0.5, BPM);
                const double l = rms(a, sec(t0), sec(t0 + 0.05));
                lo = std::min(lo, l); hi = std::max(hi, l);
            }
            std::printf("  stopped host %-13s first 50 ms %.1f .. %.1f dB\n", hf::patch(p).name, lo, hi);
            TK_CHECK(hi - lo <= 3.0, "%s: with a stopped host the start depends on when you play (%.1f .. %.1f dB)", hf::patch(p).name, lo, hi);
            // the same soon after choosing the patch, and after a rest of less than a second (a closed step there is
            // 40 dB or more down; what still rings of the note before may add to it)
            double loC = 1e9, loR = 1e9;
            const int n = levelSets(p)[1][0];
            for (double w : {0.1, 0.3, 0.45, 0.6, 0.75, 0.9}) {
                setup(core, (p + 1) % N, {{K_SPACE, 0.f}});
                renderStopped(core, {}, 1.5, BPM);
                core->loadProgram(p); core->setParam(K_SPACE, 0.f);
                const Audio a = renderStopped(core, {tk::noteOn((int)sec(w), n)}, w + 0.2, BPM);
                loC = std::min(loC, rms(a, sec(w), sec(w + 0.1)));
                if (w < 0.45) continue;
                const double t1 = 2.4 + w;
                if (hf::releaseSec(hf::patch(p), hf::patch(p).def[K_RELEASE]) > w - 0.3) continue;   // still ringing: the gate runs on
                setup(core, p, {{K_SPACE, 0.f}});
                const Audio b = renderStopped(core, {tk::noteOn((int)sec(2.0), n), tk::noteOff((int)sec(2.4), n), tk::noteOn((int)sec(t1), n)}, t1 + 0.2, BPM);
                loR = std::min(loR, rms(b, sec(t1), sec(t1 + 0.1)));
            }
            std::printf("  stopped host %-13s first 100 ms, at worst: %.1f dB after choosing it, %.1f dB after a short rest%s\n", hf::patch(p).name, loC, loR > 1e8 ? 0.0 : loR, loR > 1e8 ? " (none: it rings on)" : "");
            TK_CHECK(loC >= lo - 6.0, "%s: a note soon after choosing the patch lands in a closed step (%.1f dB)", hf::patch(p).name, loC);
            TK_CHECK(loR >= lo - 12.0, "%s: a note after a short rest lands in a closed step (%.1f dB)", hf::patch(p).name, loR);
        }
    }
    // the pick click waited for its knob: DOUBLE or PUNCH raised seconds after a note clicked at up to -20 dBFS,
    // and DOUBLE raised during a note struck it again
    if (tk::section("fix.knobclick", N)) {
        struct Jump { const char* name; int k; float a, b, punch; };
        static const Jump kJ[] = {{"DOUBLE up", K_DOUBLE, 0.f, 0.75f, 0.5f}, {"DOUBLE down", K_DOUBLE, 0.75f, 0.f, 0.5f},
                                  {"PUNCH up", K_PUNCH, 0.f, 1.f, 0.f}, {"PUNCH down", K_PUNCH, 1.f, 0.f, 0.f},
                                  {"CAB", K_CAB, 0.f, 2.f / 6.f, 0.5f}, {"CAB back", K_CAB, 2.f / 6.f, 0.f, 0.5f}};
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const int n = levelSets(p)[1][0];
            double worstF = -300, worstH = -300; const char *wf = "", *wh = "";
            for (const Jump& j : kJ) {
                // v0 until the time t, v1 from there on
                auto ren = [&](float v0, float v1, double off, double t, double len) {
                    setup(core, p, {{K_SPACE, 0.f}, {K_RELEASE, 0.2f}, {K_CHOP, 0.f}, {K_PUNCH, j.punch}, {j.k, v0}});
                    return renderWith(core, {tk::noteOn(0, n), tk::noteOff((int)sec(off), n)}, len, 256, BPM,
                                      [&](size_t s, Transport&) { core->setParam(j.k, s >= sec(t) ? v1 : v0); });
                };
                // after the note, before the engine goes to sleep: no louder than with the knob there from the start, or left alone
                const double t = 1.3;
                const double f = dbOf(peak(ren(j.a, j.b, 0.3, t, t + 0.3), sec(t), sec(t + 0.3)));
                const double q = std::max(dbOf(peak(ren(j.a, j.a, 0.3, t, t + 0.3), sec(t), sec(t + 0.3))), dbOf(peak(ren(j.b, j.b, 0.3, t, t + 0.3), sec(t), sec(t + 0.3))));
                TK_CHECK(f <= std::max(q + 6.0, -70.0), "%s: %s long after the note is heard at %.1f dBFS (at rest %.1f)", hf::patch(p).name, j.name, f, q);
                if (f - std::max(q, -76.0) > worstF) { worstF = f - std::max(q, -76.0); wf = j.name; }
                // during the note: the top end of the 200 ms after the move against both settings held still
                const double h = 0.8;
                auto top = [&](const Audio& x) { return std::max(tk::peakAbs(hp5k(x.L), sec(h), sec(h + 0.2)), tk::peakAbs(hp5k(x.R), sec(h), sec(h + 0.2))); };
                auto around = [&](const Audio& x) { return std::max(tk::peakAbs(hp5k(x.L), sec(h - 0.3), sec(h + 0.3)), tk::peakAbs(hp5k(x.R), sec(h - 0.3), sec(h + 0.3))); };
                const Audio mv = ren(j.a, j.b, 3.0, h, h + 0.35), sa = ren(j.a, j.a, 3.0, h, h + 0.35), sb = ren(j.b, j.b, 3.0, h, h + 0.35);
                const double m = dbOf(top(mv)), s = dbOf(std::max(around(sa), around(sb)));
                const double pm = dbOf(peak(mv, sec(h), sec(h + 0.2))), ps = dbOf(std::max(peak(sa, sec(h - 0.3), sec(h + 0.3)), peak(sb, sec(h - 0.3), sec(h + 0.3))));
                TK_CHECK(pm <= std::max(ps + 3.0, -60.0), "%s: %s during a note jumps to %.1f dBFS (steady %.1f)", hf::patch(p).name, j.name, pm, ps);
                TK_CHECK(m <= std::max(s + 6.0, -50.0), "%s: %s during a note clicks (%.1f dBFS above 5 kHz, steady %.1f)", hf::patch(p).name, j.name, m, s);
                if (m - std::max(s, -56.0) > worstH) { worstH = m - std::max(s, -56.0); wh = j.name; }
            }
            std::printf("  knob jump %02d %-13s long after the note %+.1f dB (%s), during it %+.1f dB (%s) against the knob held still\n", p + 1, hf::patch(p).name, worstF, wf, worstH, wh);
        }
    }
    // the picture of the output (editor) keeps its time scale at every rate, and is written
    if (tk::section("fix.scope")) {
        const double keep = FS;
        for (double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
            FS = fs;
            core->prepare(fs, 256);
            setup(core, 0);
            render(core, {tk::noteOn(0, 45)}, 0.3);
            float mx = 0;
            for (const auto& s : eng->scope) mx = std::max(mx, std::fabs(s.load(std::memory_order_relaxed)));
            TK_CHECK(eng->scopeRate() >= 44000.0 && eng->scopeRate() < 88300.0 && mx > 0.05f, "scope at %.0f Hz: rate %.0f, peak %.3f", fs, eng->scopeRate(), mx);
        }
        FS = keep;
        core->prepare(FS, 256);
    }
    // sessions saved by version 2.0 (its own bytes: 11 values) open with the same patch, values and sound
    if (tk::section("oldsession")) {
        struct Old { const char* hex; const char* name; double lv[5]; };
        static const Old kOld[] = {
            // level and band shares measured on version 2.0: A1 chugs at 140 bpm, bars 2 and 3
            {"5453564c010000000b000000000000000000003f0000003f0000003f0000003f000000000000003f0000003f000000003333b33e0000403f00000000", "FORGE RIFF", {-14.5, -5.7, -4.0, -5.0, -17.2}},
            {"5453564c010000000b000000080000009a99993e3333333f0000003f0000003f000000000000003f0000003f000000009a99193f0000403f0821843e", "RED BASS", {-14.2, -3.3, -4.4, -7.7, -27.0}},
            {"5453564c010000000b000000140000000000003f0000003f0000003f0000003fcdcccc3e0000003f0000803e000000003333b33e0000403f4a29253f", "DISSONANCE", {-13.9, -4.3, -7.0, -13.1, -29.6}},
            {"5453564c010000000b0000001c0000000000003f0000003fcdcc4c3f0000003f000000000000003f0000003f2549123f3333b33e0000403fce39673f", "SHREDDER", {-19.0, -8.2, -2.2, -6.5, -16.1}},
            {"5453564c010000000b0000001f0000000000003f0000003f0000003f0000003f00000000cdcc4c3e0000003f000000003333b33e9a99193f0000803f", "DREAD DRONE", {-20.9, -9.6, -3.5, -4.1, -14.9}},
        };
        for (const Old& o : kOld) {
            std::vector<uint8_t> b;
            for (const char* h = o.hex; h[0] && h[1]; h += 2) { unsigned v = 0; std::sscanf(h, "%2x", &v); b.push_back((uint8_t)v); }
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->prepare(FS, 256);
            for (int i = K_DOUBLE; i <= K_CAB; ++i) c->setParam(i, 1.0f);   // whatever was set before
            TK_CHECK(c->loadState(b.data(), b.size()), "%s: the old state does not load", o.name);
            for (int i = 0; i < 11; ++i) {
                float v; std::memcpy(&v, b.data() + 16 + 4 * i, 4);
                TK_CHECK(c->param(i) == v, "%s: %s is %.6f, saved %.6f", o.name, c->info(i).name, c->param(i), v);
            }
            for (int i = K_DOUBLE; i <= K_CAB; ++i) TK_CHECK(c->param(i) == 0.0f, "%s: %s must be off in an old session", o.name, c->info(i).name);
            TK_CHECK(std::string(hf::patch(c->currentProgram()).name) == o.name && std::string(c->programName(c->currentProgram())) == o.name, "old state opens %s, not %s", c->programName(c->currentProgram()), o.name);
            c->reset();
            const double st = 60.0 / RIFF_BPM / 4.0;
            const auto lv = levelBands(render(c.get(), chugEv(33, 32 * st - 0.001), 32 * st, 256, RIFF_BPM), sec(8 * st));
            std::printf("  old session %-12s level %.1f dB (2.0: %.1f), bands %+.1f %+.1f %+.1f %+.1f dB against 2.0\n", o.name, lv[0], o.lv[0], lv[1] - o.lv[1], lv[2] - o.lv[2], lv[3] - o.lv[3], lv[4] - o.lv[4]);
            for (int k = 0; k < 5; ++k)
                TK_CHECK(std::fabs(lv[(size_t)k] - o.lv[k]) <= 1.6, "%s sounds different from 2.0: value %d is %.1f dB, was %.1f", o.name, k, lv[(size_t)k], o.lv[k]);
        }
    }

    // DOUBLE just above 0 was a hole: two half takes partly cancel each other (up to 4.5 dB down at 6 %), and from 10 % on
    // patches with an image of their own were narrower than with DOUBLE off
    if (tk::section("fix.double-low", N)) {
        static const float kV[] = {0.f, 0.004f, 0.01f, 0.03f, 0.06f, 0.1f, 0.2f, 0.35f, 0.5f};
        constexpr int kN = (int)(sizeof kV / sizeof kV[0]);
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            double lv[kN], sm[kN];
            Audio first;
            for (int k = 0; k < kN; ++k) {
                setup(core, p, {{K_DOUBLE, kV[k]}});
                const Audio a = renderLevel(core, p, 2.0, 2.2);
                double m = 0, s = 0;
                for (size_t i = 0; i < a.L.size(); ++i) {
                    m += 0.25 * ((double)a.L[i] + a.R[i]) * ((double)a.L[i] + a.R[i]);
                    s += 0.25 * ((double)a.L[i] - a.R[i]) * ((double)a.L[i] - a.R[i]);
                }
                lv[k] = stRms(a, 2.2);
                sm[k] = 10.0 * std::log10((s + 1e-20) / (m + 1e-20));
                if (k == 0) first = a;
                if (k == 1) {   // (not bit for bit: a few patches keep a trace of the render before, see the bounce test)
                    double d = 0, e = 0;
                    for (size_t i = 0; i < a.L.size(); ++i) { const double u = (double)a.L[i] - a.R[i], v = (double)first.L[i] - first.R[i]; d += (u - v) * (u - v); e += (double)a.L[i] * a.L[i]; }
                    TK_CHECK(d <= 1e-3 * e, "%s: DOUBLE that reads 0 %% is not off", hf::patch(p).name);
                }
            }
            double lo = 0, hi = 0, narrow = 0, back = 0;
            for (int k = 2; k < kN; ++k) {
                lo = std::min(lo, lv[k] - lv[0]); hi = std::max(hi, lv[k] - lv[0]);
                narrow = std::min(narrow, sm[k] - std::max(-30.0, sm[0]));
                if (k > 2) back = std::min(back, sm[k] - sm[k - 1]);
            }
            std::printf("  double 1-50 %% %02d %-13s level %+.1f .. %+.1f dB, side/mid %.1f dB off, %.1f at 1 %%, %.1f at 50 %%, never more than %.1f dB under off, %.1f back\n",
                        p + 1, hf::patch(p).name, lo, hi, sm[0], sm[2], sm[kN - 1], -narrow, -back);
            TK_CHECK(lo >= -2.5 && hi <= 2.5, "%s: DOUBLE changes the level by %+.1f .. %+.1f dB", hf::patch(p).name, lo, hi);
            TK_CHECK(narrow >= -1.5, "%s: DOUBLE makes it narrower (side/mid %.1f dB)", hf::patch(p).name, narrow);
            TK_CHECK(back >= -2.0, "%s: turning DOUBLE up makes it narrower (side/mid %.1f dB)", hf::patch(p).name, back);
        }
    }
    // one phrase says little about the width of a wide patch: ANVIL lost 0.06 of it on average, 0.13 on single chords
    if (tk::section("fix.double-wide", N)) {
        static const std::vector<std::vector<int>> sets = {{28}, {38}, {52}, {60}, {28, 35, 40}, {40, 47, 52}, {52, 59, 64}, {40, 43, 47, 50}, {50, 53, 57, 60}, {57, 60, 64, 67}};
        static const float kV[] = {0.f, 0.01f, 0.1f, 0.3f};
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            double w[4] = {}, least = 0;
            for (const auto& keys : sets) {
                double one[4];
                for (int k = 0; k < 4; ++k) {
                    setup(core, p, {{K_DOUBLE, kV[k]}});
                    std::vector<MidiEvent> ev;
                    for (int n : keys) { ev.push_back(tk::noteOn((int)sec(0.05), n, 100)); ev.push_back(tk::noteOff((int)sec(1.95), n)); }
                    const Audio a = render(core, ev, 2.4);
                    double m = 1e-20, s = 0;
                    for (size_t i = 0; i < a.L.size(); ++i) {
                        const double x = (double)a.L[i] + a.R[i], y = (double)a.L[i] - a.R[i];
                        m += x * x; s += y * y;
                    }
                    one[k] = std::sqrt(s / (m + s));   // 0 mono, 0.71 left and right unrelated
                    w[k] += one[k] / (double)sets.size();
                    least = std::min(least, one[k] - one[0]);
                }
            }
            std::printf("  width %02d %-13s %.2f with DOUBLE off, %.2f / %.2f / %.2f at 1 / 10 / 30 %%, one chord %+.2f\n", p + 1, hf::patch(p).name, w[0], w[1], w[2], w[3], least);
            for (int k = 1; k < 4; ++k)
                TK_CHECK(w[k] >= w[0] - 0.025, "%s: DOUBLE at %.0f %% makes it narrower (%.2f -> %.2f)", hf::patch(p).name, 100.0 * kV[k], w[0], w[k]);
        }
    }
    // DOUBLE: two takes left and right, the low end in the middle, the level kept, no holes in mono
    if (tk::section("new.double", N)) {
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            auto ren = [&](float v) { setup(core, p, {{K_DOUBLE, v}, {K_SPACE, 0.f}}); return renderLevel(core, p, 2.0, 2.2); };
            const Audio a = ren(0.f), b = ren(1.f);
            auto parts = [&](const Audio& x) {   // side / mid above 500 Hz and below 100 Hz, mono sum against the channels
                std::vector<float> s(x.L.size());
                for (size_t i = 0; i < s.size(); ++i) s[i] = 0.5f * (x.L[i] - x.R[i]);
                const auto M = spectrum(mono(x), 0, x.L.size()), S = spectrum(s, 0, s.size());
                const double m = bandDb(M, 20, 20000), sd = bandDb(S, 20, 20000);
                return std::vector<double>{bandDb(S, 500, 5000) - bandDb(M, 500, 5000), bandDb(S, 20, 100) - bandDb(M, 20, 20000),
                                           -10.0 * std::log10(1.0 + std::pow(10.0, (sd - m) / 10.0))};
            };
            const auto pa = parts(a), pb = parts(b);
            const double dl = stRms(b, 2.2) - stRms(a, 2.2);
            std::printf("  double %02d %-13s side/mid 0.5-5k %+6.1f -> %+5.1f dB, side < 100 Hz %6.1f dB, mono %.1f dB, level %+.1f dB\n", p + 1, hf::patch(p).name, pa[0], pb[0], pb[1], pb[2], dl);
            TK_CHECK(pb[0] >= -12.0 && pb[0] >= pa[0] - 1.5, "%s: DOUBLE does not widen (%.1f -> %.1f dB)", hf::patch(p).name, pa[0], pb[0]);
            TK_CHECK(pb[1] <= -20.0, "%s: DOUBLE spreads the low end (%.1f dB)", hf::patch(p).name, pb[1]);
            TK_CHECK(pb[2] >= -4.5, "%s: DOUBLE loses %.1f dB in mono", hf::patch(p).name, pb[2]);
            TK_CHECK(std::fabs(dl) <= 3.0, "%s: DOUBLE changes the level by %.1f dB", hf::patch(p).name, dl);
        }
    }
    // PUNCH: the first milliseconds step forward, the level of the riff stays
    if (tk::section("new.punch", N)) {
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const hf::Patch& pt = hf::patch(p);
            if (hf::attackSec(pt, pt.def[K_ATTACK]) > 0.01f || pt.stMask != 0 || pt.chopOwn) continue;   // no attack to lift
            auto ren = [&](float v) { setup(core, p, {{K_PUNCH, v}, {K_SPACE, 0.f}, {K_CHOP, 0.f}}); return render(core, chugEv(levelSets(p)[1][0], 1.7, RIFF_BPM / 2.0), 1.7, 256, RIFF_BPM); };
            const Audio a = ren(0.f), b = ren(1.f);
            const double st = 60.0 / RIFF_BPM / 2.0;
            auto snap = [&](const Audio& x) {
                double s = 0;
                for (int k = 2; k < 7; ++k) s += rms(x, sec(k * st), sec(k * st + 0.012)) - rms(x, sec(k * st + 0.04), sec(k * st + 0.1));
                return s / 5.0;
            };
            auto top = [&](const Audio& y) { Audio h; h.L = hp5k(y.L, 1000.0); h.R = hp5k(y.R, 1000.0); return h; };
            const double s0 = snap(a), s1 = snap(b), h0 = snap(top(a)), h1 = snap(top(b)), dl = stRms(b, 1.7) - stRms(a, 1.7);
            std::printf("  punch %02d %-13s first 12 ms against the body %+5.1f -> %+5.1f dB, above 1 kHz %+5.1f -> %+5.1f dB, level %+.1f dB, peak %.1f dBFS\n", p + 1, pt.name, s0, s1, h0, h1, dl, dbOf(peak(b)));
            // (a drum hit or an 808 meets the limiter with its low end: there the pick above 1 kHz is what comes forward)
            TK_CHECK(s1 - s0 >= 2.0 || h1 - h0 >= 4.0, "%s: PUNCH lifts the attack by %.1f dB only (above 1 kHz %.1f)", pt.name, s1 - s0, h1 - h0);
            TK_CHECK(std::fabs(dl) <= 3.5 && peak(b) <= 1.0, "%s: PUNCH changes the level by %.1f dB", pt.name, dl);
        }
    }
    // CAB: every cabinet is a sound of its own at about the same level (switching it while playing: fix.knobclick)
    if (tk::section("new.cab", N)) {
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            std::vector<std::vector<double>> P(hf::kNumCabs);
            std::vector<double> l(hf::kNumCabs);
            for (int c = 0; c < hf::kNumCabs; ++c) {
                setup(core, p, {{K_CAB, (float)c / (float)(hf::kNumCabs - 1)}});
                TK_CHECK(hf::cabIndex(core->param(K_CAB)) == c, "cab step %d", c);
                const Audio a = renderLevel(core, p, 1.5, 1.7);
                P[(size_t)c] = spectrum(mono(a), 0, a.L.size());
                l[(size_t)c] = stRms(a, 1.7);
                TK_CHECK(std::fabs(l[(size_t)c] - l[0]) <= (c == hf::CAB_RADIO ? 5.0 : 3.0) && peak(a) <= 1.0, "%s: cab %d changes the level by %.1f dB", hf::patch(p).name, c, l[(size_t)c] - l[0]);
            }
            double least = 1e9; int la = 0, lb = 0;
            for (int c = 1; c < hf::kNumCabs; ++c)
                for (int d = c + 1; d < hf::kNumCabs; ++d) {
                    double w = 0;
                    for (double f = 80; f < 8000; f *= 1.4142)
                        w = std::max(w, std::fabs((bandDb(P[(size_t)c], f, f * 1.4142) - l[(size_t)c]) - (bandDb(P[(size_t)d], f, f * 1.4142) - l[(size_t)d])));
                    if (w < least) { least = w; la = c; lb = d; }
                }
            TK_CHECK(least >= 2.0, "%s: cabs %d and %d sound the same (%.1f dB)", hf::patch(p).name, la, lb, least);
            // the knob says when the patch has no cabinet of its own: then the first two positions are the same
            char txt[32];
            core->formatParam(K_CAB, 0.0f, txt, sizeof txt);
            double own = 0;
            for (double f = 80; f < 8000; f *= 1.4142) own = std::max(own, std::fabs(bandDb(P[0], f, f * 1.4142) - bandDb(P[1], f, f * 1.4142)));
            TK_CHECK(std::string(txt) == (own < 0.5 ? "NO CAB" : "PATCH"), "%s: CAB reads %s, its own cabinet changes the sound by %.1f dB", hf::patch(p).name, txt, own);
        }
    }
}

// ---------------------------------------------------------------- the editor and what it reads from the engine
void testEditor(PluginCore* core) {
    hf::Engine* eng = hellforgeEngine(core);
    // every parameter but PATCH has exactly one knob
    {
        std::unique_ptr<gui::Editor> e(core->createEditor());
        std::vector<int> n((size_t)core->numParams(), 0);
        for (const auto& k : e->knobs()) ++n[(size_t)k.param];
        for (int i = 0; i < core->numParams(); ++i) TK_CHECK(n[(size_t)i] == (i == K_PATCH ? 0 : 1), "%s has %d knobs", core->info(i).name, n[(size_t)i]);
    }
    // the taps: notes, wheel, limiter, feedback
    setup(core, idx("FORGE RIFF"));
    const int before = eng->noteCount.load();
    render(core, {tk::noteOn(0, 33, 90), tk::noteOff(4000, 33), tk::noteOn(6000, 45, 64), {7000, 0xB0, 1, 127, 0}}, 0.5);
    TK_CHECK(eng->noteCount.load() == before + 2 && std::fabs(eng->noteVel.load() - 64.0f / 127.0f) < 1e-4f && std::fabs(eng->noteHz.load() - 110.0f) < 0.01f,
             "note tap: %d notes, velocity %.3f, %.2f Hz", eng->noteCount.load() - before, eng->noteVel.load(), eng->noteHz.load());
    TK_CHECK(eng->wheel.load() > 0.95f, "wheel tap %.3f", eng->wheel.load());
    render(core, {{0, 0xB0, 121, 0, 0}}, 0.1);
    setup(core, idx("ANVIL"), {{K_VOLUME, 1.0f}, {K_SUB, 1.0f}});
    render(core, {tk::noteOn(0, 33, 127)}, 0.06);
    const float hot = eng->limitDb.load();
    setup(core, idx("FORGE RIFF"), {{K_VOLUME, 0.4f}});
    render(core, {tk::noteOn(0, 33)}, 0.5);
    TK_CHECK(hot > 1.0f && eng->limitDb.load() < 0.1f, "limiter tap: loud %.2f dB, soft %.2f dB", hot, eng->limitDb.load());
    setup(core, idx("MIC FEEDBACK"));
    render(core, {tk::noteOn(0, 45), tk::noteOff((int)sec(0.6), 45)}, 1.3);
    const float howl = eng->howlPeak.load();
    render(core, {}, 9.0);
    TK_CHECK(howl > 0.05f && eng->howlPeak.load() < 1e-3f, "feedback tap: %.3f while it howls, %.4f after", howl, eng->howlPeak.load());
    // every patch: the picture moves while it plays, the same frames come out twice, and painting does not allocate
    int still = 0, differ = 0;
    long long allocs = 0;
    for (int p = 0; p < hf::numPatches(); ++p) {
        std::vector<uint32_t> last[2];
        for (int run = 0; run < 2; ++run) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->prepare(FS, 256);
            setup(c.get(), p, {{K_CHOP, p % 3 == 0 ? 4.0f / 7.0f : hf::patch(p).def[K_CHOP]}});
            std::unique_ptr<gui::Editor> e(c->createEditor());
            std::vector<uint32_t> idle = e->renderFrame();
            for (int f = 0; f < 12; ++f) {
                render(c.get(), f % 6 == 0 ? std::vector<MidiEvent>{tk::noteOn(0, 45 + f)} : std::vector<MidiEvent>{}, 1.0 / 30.0);
                if (f < 4) { e->simulateTicks(1); e->renderFrame(); continue; }
                tk::AllocGuard guard;
                e->simulateTicks(1);
                e->renderFrame();
                allocs += guard.count();
            }
            last[run] = e->renderFrame();
            still += last[run] == idle;
        }
        differ += last[0] != last[1];
    }
    TK_CHECK(still == 0, "the display stands still on %d patches", still);
    TK_CHECK(differ == 0, "%d patches give another picture the second time", differ);
    TK_CHECK(allocs == 0, "painting allocates (%lld calls)", allocs);
}

} // namespace

int main(int argc, char** argv) {
    {   // output dir = folder of the exe (build/out/tests)
        std::string exe = argv[0];
        const size_t s = exe.find_last_of("/\\");
        gOutDir = s == std::string::npos ? "." : exe.substr(0, s);
    }
    tk::init(argc, argv);
    bool onlyLevels = false, onlyDemos = false, onlyReview = false, onlyCalib = false, onlyBlocks = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--levels")) onlyLevels = true;
        if (!std::strcmp(argv[i], "--demos")) onlyDemos = true;
        if (!std::strcmp(argv[i], "--review")) onlyReview = true;
        if (!std::strcmp(argv[i], "--calib")) onlyCalib = true;
        if (!std::strcmp(argv[i], "--rest")) gCalibRest = true;
        if (!std::strcmp(argv[i], "--blocks")) onlyBlocks = true;
        if (!std::strcmp(argv[i], "--set") && i + 1 < argc) { int k; float v; if (std::sscanf(argv[++i], "%d=%f", &k, &v) == 2) gDemoSet.push_back({k, v}); }
        if (!std::strcmp(argv[i], "--only") && i + 1 < argc) gDemoOnly = std::atoi(argv[++i]) - 1;
        if (!std::strcmp(argv[i], "--dir") && i + 1 < argc) gDemoDir = argv[++i];
    }
    std::unique_ptr<PluginCore> core(createPluginCore());
    hf::Engine* eng = hellforgeEngine(core.get());
    gEng = eng;
    core->prepare(FS, 256);
    const int N = hf::numPatches();

    if (onlyLevels) { levels(core.get(), false); return 0; }
    if (onlyCalib) { calibrate(core.get(), eng); return 0; }
    if (onlyDemos) { renderDemos(core.get()); return tk::finish("Hellforge demos"); }
    if (onlyReview) { reviewTests(core, eng, N); return tk::finish("Hellforge review"); }
    if (onlyBlocks) { blockTests(core.get(), eng); return tk::finish("Hellforge blocks"); }

    // ---- 0. identity, params, programs, patch table rules
    if (tk::section("identity")) {
        TK_CHECK(core->numParams() == hf::kNumKnobs && hf::kNumKnobs == 14, "param count changed (persistent IDs!)");
        TK_CHECK(core->info(K_PATCH).stepCount == hf::kPatchGrid && hf::kPatchGrid == 992 && hf::kFirstBank == 32, "Patch grid changed (stored patches!)");
        TK_CHECK(N == 44, "expected 44 patches, have %d", N);
        // version 2.0 stored patch p as p / 31: every one of those values still selects the same patch, and every
        // step of the parameter selects a patch
        for (int p = 0; p < 32; ++p) {
            TK_CHECK(hf::patchForParam((float)p / 31.0f) == p, "stored patch value %d / 31 selects patch %d", p, hf::patchForParam((float)p / 31.0f));
            TK_CHECK(hf::paramForPatch(p) == (float)p / 31.0f, "patch %d is stored differently", p);
        }
        std::vector<int> reached(N, 0);
        for (int s = 0; s <= hf::kPatchGrid; ++s) {
            const int p = hf::patchForParam((float)s / (float)hf::kPatchGrid);
            if (p >= 0 && p < N) ++reached[p]; else TK_CHECK(false, "patch step %d is out of range (%d)", s, p);
        }
        for (int p = 0; p < N; ++p) TK_CHECK(reached[p] > 0 && hf::patchForParam(hf::paramForPatch(p)) == p, "patch %d cannot be selected", p);
        // automation drawn freely between the steps keeps the patches of 2.0, except on the one step of each new patch
        {
            int other = 0, stray = 0;
            const int kSweep = 200000;
            for (int i = 0; i <= kSweep; ++i) {
                const float v = (float)i / (float)kSweep;
                core->setParam(K_PATCH, v);
                const int now = core->currentProgram(), was = (int)(v * 31.0f + 0.5f);
                if (now == was) continue;
                ++other;
                const double edge = std::fabs((double)v * 31.0 - std::floor((double)v * 31.0) - 0.5);   // distance from the border between two old patches
                if (edge > 0.5 / hf::kPatchStep + 1e-3 && ++stray <= 5) std::printf("  Patch value %.5f selects %s, in 2.0 it was %s\n", v, hf::patch(now).name, hf::patch(was).name);
            }
            TK_CHECK(stray == 0, "%d of %d Patch values away from a border select another patch than in 2.0", stray, kSweep + 1);
            std::printf("Patch lane between the steps: %.2f %% of the range selects another patch than in 2.0\n", 100.0 * other / kSweep);
            TK_CHECK(other <= kSweep * 0.025, "%.1f %% of the Patch range selects another patch than in 2.0", 100.0 * other / kSweep);
            const struct { float v; const char* name; } kLane[] = {{0.045f, "TAPE CHUG"}, {0.205f, "MOTORPEDAL"}, {0.245f, "RED BASS"}};
            for (const auto& l : kLane) { core->setParam(K_PATCH, l.v); TK_CHECK(std::string(hf::patch(core->currentProgram()).name) == l.name, "Patch value %.3f must stay %s", l.v, l.name); }
        }
        TK_CHECK(core->numPrograms() == N, "programs != patches");
        const PluginDescriptor& d = pluginDescriptor();
        TK_CHECK(d.isInstrument && std::string(d.vst3Category) == "Instrument|Synth", "instrument flags");
        std::vector<std::string> seen;
        std::string last;
        for (int p = 0; p < N; ++p) {
            core->loadProgram(p);
            const hf::Patch& pt = hf::patch(p);
            const int pi = hf::patchForParam(core->param(K_PATCH));
            TK_CHECK(pi == p, "program %d loads patch %d", p, pi);
            for (int k = 0; k < 10; ++k) {
                TK_CHECK(std::fabs(core->param(k) - pt.def[k]) < 1e-6, "program %d (%s) macro %d default", p, pt.name, k);
                // double-click returns to the CURRENT patch's default, even after the knob moved
                core->setParam(k, 0.913f);
                TK_CHECK(std::fabs(core->resetValue(k) - pt.def[k]) < 1e-6, "%s resetValue(%d) %.3f != %.3f", pt.name, k, core->resetValue(k), pt.def[k]);
                core->setParam(k, pt.def[k]);
            }
            for (int k = K_DOUBLE; k <= K_CAB; ++k) {
                TK_CHECK(core->param(k) == pt.defX[k - K_DOUBLE] && core->resetValue(k) == pt.defX[k - K_DOUBLE], "%s default of %s", pt.name, core->info(k).name);
                TK_CHECK(p >= hf::kFirstBank || pt.defX[k - K_DOUBLE] == 0.0f, "%s: %s changes a patch of version 2.0", pt.name, core->info(k).name);
                TK_CHECK(core->legacyValue(k) == 0.0f, "old sessions must get %s = 0", core->info(k).name);
            }
            TK_CHECK(std::string(core->programCategory(p)) == pt.cat, "category");
            // categories are contiguous in each bank (the second one lists its additions in the same order)
            if (p == hf::kFirstBank) { seen.clear(); last.clear(); }
            if (pt.cat != last) {
                TK_CHECK(std::find(seen.begin(), seen.end(), std::string(pt.cat)) == seen.end(), "category %s is split in the patch list", pt.cat);
                seen.push_back(pt.cat); last = pt.cat;
            }
            TK_CHECK(std::strlen(pt.shortName) <= 7 && std::strlen(pt.tag) <= 32, "%s short name / tag too long", pt.name);   // VST2 display = 7 + NUL
            for (int q = 0; q < p; ++q) TK_CHECK(std::strcmp(hf::patch(q).shortName, pt.shortName) != 0, "%s short name not unique", pt.name);
            // no trademarks or names in the patch strings
            for (const char* bad : {"DOOM", "ETERNAL", "QUAKE", "GEIGER", "METASONIX", "ASSBLASTER", "WMD", "POLIVOKS", "ATOMIC", "KILLER", "WOLFENSTEIN", "PREY"}) {
                TK_CHECK(!std::strstr(pt.name, bad) && !std::strstr(pt.tag, bad), "%s uses a protected name (%s)", pt.name, bad);
            }
            char buf[64];
            for (int i = 0; i < core->numParams(); ++i)
                for (int s = 0; s <= 40; ++s) {
                    core->formatParam(i, (float)s / 40.0f, buf, sizeof buf);
                    TK_CHECK(std::strlen(buf) <= 8, "%s: %s value text over 8 chars: '%s'", pt.name, core->info(i).name, buf);
                }
        }
        // programs == patches in the same order, and currentProgram() follows the Patch parameter
        // (setPresetParam), so the menu tick / selector / state agree after Patch automation
        for (int p = 0; p < N; ++p) {
            TK_CHECK(std::string(core->programName(p)) == hf::patch(p).name, "program %d name != patch %d", p, p);
            core->loadProgram(p);
            TK_CHECK(core->currentProgram() == p, "loadProgram(%d) -> currentProgram %d", p, core->currentProgram());
        }
        for (int p = 0; p < N; ++p) {
            core->loadProgram((p + 5) % N);
            core->setParam(K_PATCH, hf::paramForPatch(p));
            TK_CHECK(core->currentProgram() == p, "Patch param %d -> currentProgram %d", p, core->currentProgram());
        }
        // value text style: "<number> <unit>" with one space; words stay words
        for (int i = 0; i < core->numParams(); ++i)
            for (int s = 0; s <= 40; ++s) {
                char t[64], f[64];
                core->hostText(i, (float)s / 40.0f, t, sizeof t);
                core->formatParam(i, (float)s / 40.0f, f, sizeof f);
                TK_CHECK(!std::strstr(t, "  ") && t[0] != ' ', "%s host text '%s' has extra spaces", core->info(i).name, t);
                const char* u = core->info(i).unit;
                const bool numeric = f[0] && (std::isdigit((unsigned char)f[0]) || f[0] == '-' || f[0] == '+');
                if (u[0] && numeric) TK_CHECK(std::string(t) == std::string(f) + " " + u, "%s host text '%s'", core->info(i).name, t);
                for (const char* q = f; *q; ++q)   // no unit glued to a number ("350ms")
                    TK_CHECK(!(std::isdigit((unsigned char)q[0]) && (q[1] == 'm' || q[1] == 's' || q[1] == 'd' || q[1] == '%')),
                             "%s text '%s' has a unit without a space", core->info(i).name, f);
            }
        std::printf("categories:");
        for (auto& c : seen) std::printf(" %s", c.c_str());
        std::printf("\n");
        core->loadProgram(0);
        char b[64];
        core->displayText(K_PATCH, b, sizeof b);
        TK_CHECK(std::string(b) == "FORGRIF", "first program must be FORGE RIFF (got %s)", b);
        // the mono patches run >= 30 dB on one lane; poly patches keep lane A <= 18 dB (chords stay clear)
        for (int p = 0; p < N; ++p) {
            const hf::Patch& pt = hf::patch(p);
            if (pt.vmode == hf::VM_POLY && pt.o1.algo != hf::OSC_SHEPARD && hf::patch(p).voices > 4) TK_CHECK(pt.fuzzDb <= 18.0f, "%s poly lane A %.0f dB", pt.name, pt.fuzzDb);
            if (pt.vmode != hf::VM_POLY) TK_CHECK(std::max(pt.fuzzDb, pt.tubeDb) >= 30.0f, "%s: no lane at 30 dB (%.0f)", pt.name, std::max(pt.fuzzDb, pt.tubeDb));
        }
    }

    // ---- 1. level per patch (+ peak window from the guidelines)
    if (tk::section("level", N)) levels(core.get(), true);
    if (tk::section("cluster", N)) {   // 8-note cluster at VOLUME 0 dB stays under the ceiling (poly patches)
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            if (!isPoly(p)) continue;
            setup(core.get(), p);
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 8; ++k) ev.push_back(tk::noteOn(0, 48 + k * 2, 127));
            Audio a = render(core.get(), ev, 2.0);
            TK_CHECK(dbOf(peak(a)) <= -0.29, "%s cluster peak %.2f dBFS", hf::patch(p).name, dbOf(peak(a)));
        }
    }
    // ---- 1b. mid focus (v2 6.18): 300 Hz-4 kHz >= below 120 Hz + 10 dB at the level notes
    if (tk::section("midfocus", N)) {
        double worst = 1e9; int worstP = 0;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            setup(core.get(), p);
            Audio a = renderLevel(core.get(), p, 2.0, 2.5);
            const auto P = spectrum(mono(a), 0, a.L.size());
            const double d = bandDb(P, 300, 4000) - bandDb(P, 20, 120);
            std::printf("  mid focus %02d %-13s 300-4k vs <120 Hz %+6.1f dB, crest %.1f dB, flatness %.3f%s\n", p + 1, hf::patch(p).name, d, crestDb(mono(a)),
                        flatness(P), midExempt(p) ? "  (sub-focused, exempt)" : "");
            if (midExempt(p)) continue;
            if (d < worst) { worst = d; worstP = p; }
            TK_CHECK(d >= 10.0, "%s not mid-focused (%.1f dB)", hf::patch(p).name, d);
        }
        std::printf("mid focus: worst %+.1f dB (%s)\n", worst, hf::patch(worstP).name);
    }

    // ---- 2. pitch (test hook: no drift / unison detune; SUB, GRIT, MOTION 0, no FX)
    eng->testNoDrift = true;
    if (tk::section("pitch", N)) {
        double worst = 0;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            const hf::Patch& pt = hf::patch(p);
            const std::string nm = pt.name;
            // inharmonic by design: Shepard, dives, pitch LFO, ring / tritone / semitone / inharmonic FM, stutter repeats
            if (pt.o1.algo == hf::OSC_SHEPARD || pt.penv == hf::PE_DIVE || pt.lfoPitchSt != 0 || pt.ring > 0 || pt.stMask != 0) continue;
            if (pt.aenv.s <= 0.001f) continue;   // percussive: gone by the time the pitch is measured
            if (nm == "DISSONANCE" || nm == "DREAD DRONE" || nm == "ANVIL" || nm == "FM GRINDER") continue;
            const int note = 57;
            double f = 220.0;
            const float s2 = pt.o2.algo != hf::OSC_OFF ? pt.o2.semis : 0.0f;
            if (s2 == -12 || s2 == 7 || s2 == 19) f = 110.0;   // sub-octave / fifth: common period an octave down
            if (pt.fbr == hf::FBR_COMB && pt.fbrRatio < 1) f = 110.0;
            setup(core.get(), p, {{K_SUB, 0.f}, {K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}, {K_CHOP, 0.f}});
            Audio a = render(core.get(), {tk::noteOn(0, note)}, 1.2);
            const auto m = mono(a);
            const double got = tk::pitchAutocorr(m, sec(0.6), sec(0.4), FS, 50, 1000);
            const double c = centsOct(got, f);
            worst = std::max(worst, std::fabs(c));
            TK_CHECK(std::fabs(c) <= 3.0, "%s pitch %.2f Hz vs %.2f (%.1f cents)", pt.name, got, f, c);
        }
        std::printf("pitch: worst patch error %.2f cents\n", worst);
        if (tk::once()) {
        // pure sine (debug patch) at several notes, and pitch bend range
        core->loadProgram(0);   // (the knobs of the last patch above would detune it: DOUBLE)
        eng->forcePatch(hf::debugPatchIndex());
        for (int note : {33, 45, 69, 93}) {
            Audio a = render(core.get(), {tk::noteOn(0, note)}, 0.6);
            const double ref = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            const double got = tk::peakFreq(mono(a), sec(0.1), sec(0.5), FS);
            TK_CHECK(std::fabs(cents(got, ref)) < 1.0, "sine pitch note %d: %.3f Hz vs %.3f", note, got, ref);
            core->reset(); eng->forcePatch(hf::debugPatchIndex());
        }
        setup(core.get(), idx("TAPE CHUG"), {{K_SUB, 0.f}, {K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}});
        Audio a = render(core.get(), {tk::pitchBend(0, 1.0f), tk::noteOn(0, 57)}, 1.0);
        const double got = tk::pitchAutocorr(mono(a), sec(0.5), sec(0.4), FS, 50, 1000);
        const double want = 220.0 * std::pow(2.0, 2.0 * 8191.0 / 8192.0 / 12.0);
        TK_CHECK(std::fabs(centsOct(got, want)) < 3.0, "bend +range: %.2f Hz vs %.2f", got, want);
        std::printf("pitch bend: %+.2f cents error\n", centsOct(got, want));
        }
    }
    // pitch envelopes (v2 6.13)
    if (tk::section("pitchenv")) {
        const int dive = idx("PITCH DIVE"), drum = idx("WAR DRUM");
        setup(core.get(), dive, {{K_SUB, 0.f}, {K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}});
        Audio a = render(core.get(), {tk::noteOn(0, 84)}, 1.4);
        const double ref = 440.0 * std::pow(2.0, (84 - 36 - 69) / 12.0);   // -36 st
        const double got = tk::pitchAutocorr(mono(a), sec(0.95), sec(0.3), FS, 40, 1000);
        std::printf("pitch dive: %.2f Hz after 930 ms (expected %.2f, %+.1f cents mod octave)\n", got, ref, centsOct(got, ref));
        TK_CHECK(std::fabs(centsOct(got, ref)) < 10.0, "dive depth");
        // mid-way: curve 3 after the 30 ms hold, at 0.47 s
        const double midRef = 440.0 * std::pow(2.0, (84 - 69 - 36.0 * std::pow((0.47 - 0.03) / 0.9, 3.0)) / 12.0);
        const double mid = tk::pitchAutocorr(mono(a), sec(0.45), sec(0.04), FS, 60, 2000);
        std::printf("pitch dive: %.1f Hz at 0.47 s (expected %.1f, %+.0f cents mod octave)\n", mid, midRef, centsOct(mid, midRef));
        TK_CHECK(std::fabs(centsOct(mid, midRef)) < 60.0, "dive should be mid-way at 0.47 s (%.1f Hz, expected %.1f)", mid, midRef);
        setup(core.get(), drum, {{K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}});
        Audio q = render(core.get(), {tk::noteOn(0, 45)}, 0.5);
        // (from 45 ms: the 4th-order post-HPF at 120 Hz delays the end of the drop by a few ms)
        const double fq = tk::pitchAutocorr(mono(q), sec(0.045), sec(0.12), FS, 40, 600);
        std::printf("war drum: %.2f Hz after the 25 ms drop (expected 110)\n", fq);
        TK_CHECK(std::fabs(centsOct(fq, 110.0)) < 10.0, "war drum drop end pitch");
    }
    eng->testNoDrift = false;

    // ---- 3. clicks: debug sine patch, HPF 5 kHz peaks around every transition
    if (tk::section("clicks.sine")) {
        core->loadProgram(0);
        auto clickPeak = [&](const std::vector<MidiEvent>& ev, double len, std::vector<size_t> marks) {
            core->reset();
            eng->forcePatch(hf::debugPatchIndex());
            Audio a = render(core.get(), ev, len);
            auto h = hp5k(mono(a));
            double worst = 0;
            for (size_t m : marks) worst = std::max(worst, tk::peakAbs(h, m > sec(0.01) ? m - sec(0.01) : 0, m + sec(0.03)));
            return dbOf(worst);
        };
        const int A2 = 45;
        double c1 = clickPeak({tk::noteOn(sec(0.1), A2), tk::noteOff(sec(0.5), A2)}, 0.8, {sec(0.1), sec(0.5)});
        double c2 = clickPeak({tk::noteOn(sec(0.1), A2), tk::noteOn(sec(0.3), A2), tk::noteOff(sec(0.6), A2)}, 0.8, {sec(0.3)});
        std::vector<MidiEvent> st;
        for (int k = 0; k < 9; ++k) st.push_back(tk::noteOn(sec(0.1 + 0.05 * k), 45 + k));
        core->setParam(K_VOLUME, 0.376f);
        double c3 = clickPeak(st, 0.8, {sec(0.5)}) + 18.0;   // 9th note steals (reported at full-scale equivalent)
        core->setParam(K_VOLUME, 0.75f);
        double c4 = clickPeak({tk::noteOn(sec(0.1), A2), tk::noteOn(sec(0.1), 52), tk::cc(sec(0.4), 123, 0)}, 0.8, {sec(0.4)});
        double c5 = clickPeak({tk::noteOn(sec(0.1), A2), tk::cc(sec(0.4), 120, 0)}, 0.8, {sec(0.4)});
        std::printf("clicks (HPF 5k peak, dBFS): on/off %.1f  retrig %.1f  steal %.1f  CC123 %.1f  CC120 %.1f\n", c1, c2, c3, c4, c5);
        TK_CHECK(c1 < -60 && c2 < -60 && c3 < -60 && c4 < -60, "click above -60 dBFS");
        TK_CHECK(c5 < -40, "CC120 hard fade too clicky (%.1f)", c5);
        // steal latency: the stolen note's onset is immediate
        core->reset(); eng->forcePatch(hf::debugPatchIndex());
        std::vector<MidiEvent> st2;
        for (int k = 0; k < 8; ++k) st2.push_back(tk::noteOn(0, 40 + k));
        st2.push_back(tk::noteOn(sec(0.3) + 37, 90));
        Audio a = render(core.get(), st2, 0.5);
        auto m = mono(a);
        std::vector<float> seg(m.begin() + sec(0.3) + 37 + sec(0.001), m.begin() + sec(0.3) + 37 + sec(0.011));
        TK_CHECK(tk::toneDb(seg, 0, 1480.0, FS) > -60, "stolen note not started immediately");
    }
    // real patches: steal on a poly 8 patch stays within its own steady-state steps
    if (tk::section("clicks.choir")) {
        setup(core.get(), idx("HELL CHOIR"), {{K_SPACE, 0.f}});
        std::vector<MidiEvent> ev;
        for (int k = 0; k < 9; ++k) ev.push_back(tk::noteOn(sec(0.05 * k), 48 + k));
        Audio a = render(core.get(), ev, 1.0);
        auto m = mono(a);
        const double steady = tk::maxStep(m, sec(0.6), sec(0.95));
        const double atSteal = tk::maxStep(m, sec(0.395), sec(0.45));
        std::printf("hell choir steal: max step %.3f vs steady %.3f\n", atSteal, steady);
        TK_CHECK(atSteal < steady * 1.6 + 0.02, "steal step too large");
    }
    patchClickTests(core.get(), eng, N);
    if (tk::section("clicks.automation")) {   // patch automation alone must not touch the macros; the switch fades through silence
        setup(core.get(), 0, {{K_SPACE, 0.f}});
        std::vector<float> l(256), r(256);
        Audio b;
        MidiEvent on = tk::noteOn(0, 33);
        Transport t; t.bpm = BPM; t.valid = true; t.playing = true;
        const int target = idx("SAWBLADE");
        for (int blk = 0; blk < (int)(FS * 1.2 / 256); ++blk) {
            if (blk == (int)(FS * 0.6 / 256)) { core->setParam(K_PATCH, hf::paramForPatch(target)); core->setParam(K_TONE, 0.5f); }
            t.ppq = blk * 256 / FS * BPM / 60.0;
            core->setTransport(t);
            core->setMidi(blk == 0 ? &on : nullptr, blk == 0 ? 1 : 0);
            float* outs[2] = {l.data(), r.data()};
            const float* ins[2] = {l.data(), r.data()};
            core->process(ins, outs, 256);
            b.L.insert(b.L.end(), l.begin(), l.end());
            b.R.insert(b.R.end(), r.begin(), r.end());
        }
        core->setMidi(nullptr, 0);
        TK_CHECK(eng->currentPatch() == target, "engine did not switch patch");
        TK_CHECK(rms(b, sec(0.8), sec(1.2)) > -30, "held note not continued in the new patch");
        TK_CHECK(std::fabs(core->param(K_TONE) - 0.5f) < 1e-6, "patch automation must not touch macros");
        const double dip = rms(b, sec(0.6) + 384, sec(0.6) + 384 + 96);
        TK_CHECK(dip < rms(b, sec(0.4), sec(0.5)) - 10, "patch change should fade through silence");
    }

    // ---- 4. sustain pedal / all notes off
    if (tk::section("sustain")) {
        const int poly = idx("HELL CHOIR");
        setup(core.get(), poly, {{K_SPACE, 0.f}});
        Audio a = render(core.get(), {tk::cc(0, 64, 127), tk::noteOn(sec(0.05), 60), tk::noteOff(sec(0.3), 60), tk::noteOn(sec(1.0), 64),
                                      tk::cc(sec(1.5), 64, 0)}, 3.0);
        TK_CHECK(rms(a, sec(1.1), sec(1.4)) > -30, "pedal should hold the released note");
        TK_CHECK(rms(a, sec(2.6), sec(3.0)) > -40, "pedal up must not release a key still held");
        setup(core.get(), poly, {{K_SPACE, 0.f}});
        Audio b = render(core.get(), {tk::cc(0, 64, 127), tk::noteOn(sec(0.05), 60), tk::noteOff(sec(0.3), 60), tk::cc(sec(1.0), 64, 0)}, 4.5);
        TK_CHECK(rms(b, sec(0.6), sec(0.9)) > -30, "pedal hold");
        TK_CHECK(rms(b, sec(4.0), sec(4.5)) < -80, "pedal up should release (%.1f dB)", rms(b, sec(4.0), sec(4.5)));
        setup(core.get(), poly, {{K_SPACE, 0.f}});
        Audio c = render(core.get(), {tk::noteOn(0, 60), tk::noteOn(0, 63), tk::cc(sec(0.5), 123, 0)}, 4.0);
        TK_CHECK(rms(c, sec(3.5), sec(4.0)) < -80, "CC123 should release everything (%.1f dB)", rms(c, sec(3.5), sec(4.0)));
        setup(core.get(), idx("DREAD DRONE"));   // long reverb tails + howl
        Audio d = render(core.get(), {tk::noteOn(0, 48), tk::cc(sec(2.0), 120, 0)}, 2.5);
        const double after = dbOf(peak(d, sec(2.0) + sec(0.005), sec(2.4)));
        std::printf("CC120: %.1f dBFS 5 ms after\n", after);
        TK_CHECK(after < -100, "CC120 must silence within 5 ms (%.1f)", after);
        // mono stack: back to the previous held note
        setup(core.get(), idx("TAPE CHUG"), {{K_SPACE, 0.f}});
        eng->testNoDrift = true;
        Audio e = render(core.get(), {tk::noteOn(0, 45), tk::noteOn(sec(0.4), 52), tk::noteOff(sec(0.8), 52)}, 1.4);
        eng->testNoDrift = false;
        const double fb = tk::pitchAutocorr(mono(e), sec(1.0), sec(0.3), FS, 40, 500);
        TK_CHECK(std::fabs(centsOct(fb, 110.0)) < 5, "mono stack return (%.1f Hz)", fb);
    }

    // ---- 5. glide (6.7): ABYSS legato 30 ms
    if (tk::section("glide")) {
        setup(core.get(), idx("ABYSS"), {{K_SUB, 0.f}, {K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}});
        eng->testNoDrift = true;
        Audio a = render(core.get(), {tk::noteOn(0, 48), tk::noteOn(sec(0.5), 60)}, 1.0);
        eng->testNoDrift = false;
        const double f8 = tk::pitchAutocorr(mono(a), sec(0.5) + sec(0.004), sec(0.012), FS, 60, 1200);
        const double f45 = tk::pitchAutocorr(mono(a), sec(0.5) + sec(0.045), sec(0.03), FS, 60, 1200);
        std::printf("glide 30 ms: %.1f Hz at 10 ms, %.1f Hz at 45 ms (target 261.6)\n", f8, f45);
        TK_CHECK(std::fabs(centsOct(f8, 261.63)) > 50, "glide should be under way at 10 ms");
        TK_CHECK(std::fabs(centsOct(f45, 261.63)) < 8, "glide should arrive by ~45 ms");
    }

    // ---- 6. tempo: chop 1/16 at 120 bpm (debug pattern x.x. = 1/8 on/off), stopped transport free-runs
    if (tk::section("tempo")) {
        core->loadProgram(0);
        core->reset();
        eng->forcePatch(hf::debugPatchIndex());
        core->setParam(K_CHOP, 4.0f / 7.0f);
        Audio a = render(core.get(), {tk::noteOn(0, 81)}, 2.0, 256, BPM);
        const size_t step = sec(0.125);
        int bad = 0;
        for (int k = 2; k < 14; ++k) {
            const double on = rms(a, k * step + 100, (k + 1) * step - 100);
            const bool want = (k % 2) == 0;
            if (want != (on > -30)) ++bad;
            if (want) {
                const double pre = dbOf(peak(a, k * step - 150, k * step - 85));
                const double post = dbOf(peak(a, k * step + 80, k * step + 150));
                if (!(pre < -40 && post > -12)) ++bad;
            }
        }
        TK_CHECK(bad == 0, "chop gate edges off the 1/16 grid (%d bad)", bad);
        core->reset(); eng->forcePatch(hf::debugPatchIndex()); core->setParam(K_CHOP, 4.0f / 7.0f);
        Audio b = render(core.get(), {tk::noteOn(0, 81)}, 2.0, 256, 140.0);
        const size_t st140 = (size_t)(FS * 60.0 / 140.0 / 4.0);
        TK_CHECK(rms(b, 4 * st140 + 100, 5 * st140 - 100) > -30 && rms(b, 5 * st140 + 100, 6 * st140 - 100) < -40, "chop at 140 bpm");
        core->reset(); eng->forcePatch(hf::debugPatchIndex()); core->setParam(K_CHOP, 4.0f / 7.0f);
        Audio c = renderStopped(core.get(), {tk::noteOn(0, 81)}, 1.0, 120.0);
        int flips = 0;
        double prev = rms(c, 100, step - 100);
        for (int k = 1; k < 7; ++k) { const double cur = rms(c, k * step + 400, (k + 1) * step - 400); if ((cur > -30) != (prev > -30)) ++flips; prev = cur; }
        TK_CHECK(flips >= 5, "chop should free-run on the 1/16 grid when stopped (%d flips)", flips);
        core->setParam(K_CHOP, 0.f);
    }

    // ---- 7. low end mono (6.6), sub floor, tight chugs
    if (tk::section("lowend", N)) {
        double worstSide = -200;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            setup(core.get(), p);
            Audio a = renderLevel(core.get(), p, 1.5, 2.0);
            std::vector<float> M(a.L.size()), S(a.L.size());
            hf::Biquad lm1, lm2, ls1, ls2;
            lm1.lowpass(FS, 120, 0.7071); lm2.lowpass(FS, 120, 0.7071); ls1 = lm1; ls2 = lm2;
            for (size_t i = 0; i < M.size(); ++i) {
                M[i] = lm2.process(lm1.process(0.5f * (a.L[i] + a.R[i])));
                S[i] = ls2.process(ls1.process(0.5f * (a.L[i] - a.R[i])));
            }
            const double sLo = tk::rmsDb(S, sec(0.2), sec(1.5)), mLo = tk::rmsDb(M, sec(0.2), sec(1.5));
            const double total = rms(a, sec(0.2), sec(1.5));
            // side below 120 Hz 20 dB under the mid's low end, or (patches whose low end is cut away)
            // 30 dB under the whole signal
            const double d = std::min(sLo - mLo, sLo - total + 10.0);
            worstSide = std::max(worstSide, d);
            TK_CHECK(d <= -20, "%s side below 120 Hz only %.1f dB under mid (mid lo %.1f, total %.1f)", hf::patch(p).name, d, mLo, total);
        }
        std::printf("low end: worst side/mid below 120 Hz %.1f dB\n", worstSide);
        if (tk::once()) {
        // F#1 on ABYSS (sub an octave down would be 23 Hz): nothing below 28 Hz above -40 dB
        setup(core.get(), idx("ABYSS"), {{K_SPACE, 0.f}});
        Audio f = render(core.get(), {tk::noteOn(0, 30)}, 1.5);
        const auto Pf = spectrum(mono(f), sec(0.3), sec(1.4));
        std::printf("F#1 (ABYSS): below 28 Hz %.1f dB vs total %.1f dB\n", bandDb(Pf, 5, 28), bandDb(Pf, 28, 20000));
        TK_CHECK(bandDb(Pf, 5, 28) - bandDb(Pf, 28, 20000) < -40, "sub below 28 Hz");
        // tight chugs: 1/16 at 180 bpm, 50 % gate: silent 30 ms after note-off (riff layers without a howl)
        for (const char* nm : {"NINE STRING", "TAPE CHUG", "RED BASS", "SAWBLADE", "BITROT"}) {
            setup(core.get(), idx(nm), {{K_SPACE, 0.f}});
            const double st = 60.0 / 180.0 / 4.0;
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 8; ++k) { ev.push_back(tk::noteOn(sec(k * st * 2), 38)); ev.push_back(tk::noteOff(sec(k * st * 2 + st * 0.5), 38)); }
            Audio c = render(core.get(), ev, 1.0, 256, 180.0);
            double worst = -200, body = -200;
            for (int k = 1; k < 7; ++k) {
                const size_t off = sec(k * st * 2 + st * 0.5);
                worst = std::max(worst, dbOf(peak(c, off + sec(0.030), off + sec(0.034))));
                body = std::max(body, dbOf(peak(c, off - sec(0.03), off)));
            }
            std::printf("%s chugs: %.1f dB 30 ms after note-off (body %.1f)\n", nm, worst - body, body);
            TK_CHECK(worst - body <= -40, "%s chugs not separated", nm);
        }
        }
    }

    // ---- 8. mod wheel liveness (6.15)
    if (tk::section("modwheel", N)) {
        int dead = 0;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            auto ren = [&](int mw) {
                setup(core.get(), p);
                auto ev = levelNotes(p, 2.0);
                ev.push_back(tk::cc(0, 1, mw));
                return render(core.get(), ev, 2.6, 256, bpmFor(p));
            };
            Audio a = ren(0), b = ren(127);
            const auto Pa = spectrum(mono(a), 0, a.L.size()), Pb = spectrum(mono(b), 0, b.L.size());
            double band = 0;
            for (double f = 50; f < 16000; f *= 1.26) band = std::max(band, std::fabs(bandDb(Pa, f, f * 1.26) - bandDb(Pb, f, f * 1.26)));
            const double env = envDiff(envelope(a), envelope(b)), tim = specDiff(Pa, Pb);
            if (band < 1.5 && env < 1.5 && tim < 3.0) { ++dead; std::printf("  MW dead on %s (band %.2f, env %.2f, timbre %.2f)\n", hf::patch(p).name, band, env, tim); }
        }
        tk::tallySum("patches that ignore the mod wheel", dead, 0);
    }

    // ---- 9. knob liveness (6.14): every knob except VOLUME audibly changes every patch
    if (tk::section("knobs", N * 12)) {
        int dead = 0;
        double minScore = 1e9;
        char weakest[64] = "";
        for (int p = 0; p < N; ++p) {
            for (int ki = 0; ki < 12; ++ki) {
                if (!tk::mine(p * 12 + ki)) continue;
                const int k = ki < 9 ? ki : K_DOUBLE + ki - 9;   // TONE .. SPACE, then DOUBLE, PUNCH, CAB
                if (k == K_PUNCH && hf::patch(p).aenv.a > 0.02f) continue;   // a sound that fades in has no attack to lift
                auto ren = [&](float v) {
                    setup(core.get(), p);
                    if (v >= 0) core->setParam(k, v);
                    if (k == K_DOUBLE) core->setParam(K_SPACE, 0.f);   // (the reverb is wide by itself)
                    core->reset();
                    const hf::Patch& pt = hf::patch(p);
                    const double hold = 1.2 + std::min(1.5, (double)pt.aenv.a);
                    const bool env = k == K_ATTACK || k == K_RELEASE;
                    return renderLevel(core.get(), p, hold, hold + (env ? 2.2 : 1.0) + std::min(1.0, 0.5 * pt.aenv.r));
                };
                Audio d = ren(-1.f);
                double best = 0, bestC = 0, bestE = 0, bestS = 0, bestL = 0, bestW = 0;
                const double wdef = widthDb(d, 0, d.L.size());
                const auto Pd = spectrum(mono(d), 0, d.L.size());
                const double rd = rms(d, 0, d.L.size()), cd = centroid(Pd);
                const auto ed = envelope(d);
                const float tryVals[2] = {0.f, 1.f};
                for (float v : tryVals) {
                    if (k == K_CHOP && v == 0.f && hf::patch(p).def[K_CHOP] == 0.f) v = 4.f / 7.f;
                    if (k == K_CHOP && v == 0.f && hf::patch(p).stMask != 0) v = 1.f / 7.f;   // OFF = the stutter's own grid
                    Audio x = ren(v);
                    best = std::max(best, std::fabs(rms(x, 0, x.L.size()) - rd));
                    const auto Px = spectrum(mono(x), 0, x.L.size());
                    if (k == K_SPACE) {   // SPACE lives in the tail: compare the part after the note-off too
                        const double hold = 1.2 + std::min(1.5, (double)hf::patch(p).aenv.a);
                        const size_t t0 = sec(hold + 0.05);
                        if (t0 + 8192 < x.L.size()) bestS = std::max(bestS, specDiff(spectrum(mono(x), t0, x.L.size()), spectrum(mono(d), t0, d.L.size())));
                    }
                    bestC = std::max(bestC, std::fabs(centroid(Px) / cd - 1.0));
                    bestS = std::max(bestS, specDiff(Px, Pd));
                    bestE = std::max(bestE, envDiff(envelope(x), ed));
                    // the low end the spectral measures above 100 Hz cannot see (SUB)
                    if (bandDb(Px, 25, 120) > bandDb(Px, 25, 20000) - 30) bestL = std::max(bestL, std::fabs(bandDb(Px, 25, 120) - bandDb(Pd, 25, 120)));
                    if (k == K_DOUBLE) {   // DOUBLE widens the part above the bass
                        auto wide = [&](const Audio& y) {
                            std::vector<float> s(y.L.size());
                            for (size_t i = 0; i < s.size(); ++i) s[i] = 0.5f * (y.L[i] - y.R[i]);
                            return std::max(-40.0, bandDb(spectrum(s, 0, s.size()), 500, 5000) - bandDb(spectrum(mono(y), 0, y.L.size()), 500, 5000));
                        };
                        bestW = std::max(bestW, std::fabs(wide(x) - wide(d)));
                    }
                    if (k == K_CHOP && hf::patch(p).stMask != 0) {   // the repeat grid: how much the level flutters
                        auto flutter = [&](const Audio& y) {
                            double m = 0, q = 0; int n = 0;
                            for (size_t i = 0; i + 240 <= sec(1.2); i += 240, ++n) { const double e = std::max(-40.0, rms(y, i, i + 240)); m += e; q += e * e; }
                            return std::sqrt(std::max(0.0, q / n - m / n * m / n));
                        };
                        bestE = std::max(bestE, 1.5 * std::fabs(flutter(x) - flutter(d)));   // (1 dB of flutter counts as alive)
                    }
                    if (k == K_PUNCH) {   // PUNCH lives in the first milliseconds
                        auto snap = [&](const Audio& y) { return rms(y, 0, sec(0.012)) - rms(y, sec(0.04), sec(0.1)); };
                        auto top = [&](const Audio& y) { Audio h; h.L = hp5k(y.L, 1000.0); h.R = hp5k(y.R, 1000.0); return h; };   // (a sub hides the pick)
                        bestE = std::max({bestE, std::fabs(snap(x) - snap(d)), 0.5 * std::fabs(snap(top(x)) - snap(top(d)))});
                    }
                    bestW = std::max(bestW, std::fabs(std::max(-40.0, widthDb(x, 0, x.L.size())) - std::max(-40.0, wdef)));
                }
                const bool alive = best >= 1.5 || bestC >= 0.10 || bestE >= 1.5 || bestS >= 3.0 || bestL >= 4.0 || bestW >= 3.0;
                const double score = std::max({best / 1.5, bestC / 0.1, bestE / 1.5, bestS / 3.0, bestL / 4.0, bestW / 3.0});
                if (score < minScore) { minScore = score; std::snprintf(weakest, sizeof weakest, "%s %s", hf::patch(p).name, core->info(k).name); }
                if (!alive) {
                    ++dead;
                    std::printf("  dead knob: %-13s %-7s rms %.2f dB, centroid %.1f %%, env %.2f dB, timbre %.2f dB\n", hf::patch(p).name, core->info(k).name, best, bestC * 100, bestE, bestS);
                }
            }
        }
        std::printf("knob liveness: %d dead knob/patch pairs (weakest: %s at %.2fx the threshold)\n", dead, weakest, minScore);
        tk::tallySum("dead knobs", dead, 0);
    }

    // ---- 10. DRIVE / GRIT / TONE / MOTION sweeps keep the loudness sane (auto makeup)
    if (tk::section("sweeps", N)) {
        double worstD = 0, worstO = 0;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            setup(core.get(), p);
            const double ref = stRms(renderLevel(core.get(), p, 2.0, 2.5), 2.5);
            for (int k : {K_DRIVE, K_GRIT, K_TONE, K_MOTION}) {
                for (float v : {0.f, 1.f}) {
                    setup(core.get(), p, {{k, v}});
                    const double l = stRms(renderLevel(core.get(), p, 2.0, 2.5), 2.5) - ref;
                    if (k == K_DRIVE) worstD = std::max(worstD, std::fabs(l)); else worstO = std::max(worstO, std::fabs(l));
                    TK_CHECK(std::fabs(l) <= (k == K_DRIVE ? 4.0 : 6.0), "%s %s=%.0f changes level by %.1f dB", hf::patch(p).name, core->info(k).name, v, l);
                }
            }
        }
        std::printf("sweeps: DRIVE worst %.1f dB, GRIT/TONE/MOTION worst %.1f dB\n", worstD, worstO);
    }

    // ---- 11. envelope times (6.3) on the debug sine
    if (tk::section("envelopes")) {
        core->loadProgram(0);
        core->reset(); eng->forcePatch(hf::debugPatchIndex());
        const hf::Patch& dp = hf::patch(hf::debugPatchIndex());
        auto inv = [&](bool attack, float target) {
            float lo = 0, hi = 1;
            for (int i = 0; i < 40; ++i) {
                const float m = 0.5f * (lo + hi);
                const float t = attack ? hf::attackSec(dp, m) : hf::releaseSec(dp, m);
                if (t < target) lo = m; else hi = m;
            }
            return 0.5f * (lo + hi);
        };
        core->setParam(K_ATTACK, inv(true, 0.1f));
        core->setParam(K_RELEASE, inv(false, 0.5f));
        core->reset(); eng->forcePatch(hf::debugPatchIndex());
        Audio a = render(core.get(), {tk::noteOn(0, 69), tk::noteOff(sec(0.5), 69)}, 1.2);
        auto at = [&](double t) { return dbOf(peak(a, sec(t), sec(t) + sec(0.0023))); };
        const double full = at(0.3);
        double tA = 0;
        for (double t = 0; t < 0.3; t += 0.001) if (at(t) >= full - 1.0) { tA = t; break; }
        double tR = 0;
        for (double t = 0.5; t < 1.15; t += 0.002) if (at(t) <= full - 60.0) { tR = t - 0.5; break; }
        std::printf("envelopes: attack reaches -1 dB at %.1f ms (100), release -60 dB at %.0f ms (500)\n", tA * 1000, tR * 1000);
        TK_CHECK(std::fabs(tA - 0.1) <= 0.015, "attack time");
        TK_CHECK(std::fabs(tR - 0.5) <= 0.05, "release time");
        core->setParam(K_ATTACK, 0.5f); core->setParam(K_RELEASE, 0.5f);
    }

    // ---- 12. comp POST: tails swell instead of fading; gate keeps silence silent
    if (tk::section("postcomp")) {
        // the same patch with and without its POST comp: the comp lifts the reverb tail
        double tl[2], bu[2];
        for (int i = 0; i < 2; ++i) {
            hf::Patch d = hf::patch(idx("DISSONANCE"));
            if (i == 0) d.comp = 0;
            setup(core.get(), 0); eng->testSetPatch(d);
            Audio a = render(core.get(), {tk::noteOn(0, 48), tk::noteOff(sec(0.2), 48)}, 2.0);
            bu[i] = rms(a, sec(0.05), sec(0.2)); tl[i] = rms(a, sec(0.95), sec(1.1));
        }
        std::printf("dissonance POST comp: tail - burst %.1f dB without, %.1f dB with the comp\n", tl[0] - bu[0], tl[1] - bu[1]);
        TK_CHECK((tl[1] - bu[1]) - (tl[0] - bu[0]) >= 6.0, "POST comp should lift the tail");
        for (int p = 0; p < N; ++p) {
            if (!hf::patch(p).compPost) continue;
            setup(core.get(), p);
            Audio s = render(core.get(), {}, 3.0);
            TK_CHECK(dbOf(peak(s)) < -100, "%s not silent with no input (%.1f)", hf::patch(p).name, dbOf(peak(s)));
        }
    }

    reviewTests(core, eng, N);
    blockTests(core.get(), eng);
    regressionTests(core.get(), eng, N);

    // ---- 13. sample rates: level within +-1 dB, pitch exact
    if (tk::section("rates", N)) {
        std::vector<double> ref(N);
        for (double fs : {48000.0, 44100.0, 96000.0}) {
            FS = fs;
            core->prepare(fs, 256);
            double worst = 0;
            for (int p = 0; p < N; ++p) {
                if (!tk::mine(p)) continue;
                setup(core.get(), p);
                const double l = stRms(renderLevel(core.get(), p, 2.0, 2.5), 2.5);
                if (fs == 48000.0) ref[p] = l;
                else {
                    worst = std::max(worst, std::fabs(l - ref[p]));
                    TK_CHECK(std::fabs(l - ref[p]) <= 1.0, "%s level at %.0f Hz differs by %.2f dB", hf::patch(p).name, fs, l - ref[p]);
                }
            }
            if (tk::once()) {
            eng->testNoDrift = true;
            setup(core.get(), idx("TAPE CHUG"), {{K_SUB, 0.f}, {K_GRIT, 0.f}, {K_MOTION, 0.f}, {K_SPACE, 0.f}});
            Audio a = render(core.get(), {tk::noteOn(0, 57)}, 1.0);
            const double f = tk::pitchAutocorr(mono(a), sec(0.5), sec(0.4), FS, 50, 1000);
            TK_CHECK(std::fabs(centsOct(f, 220.0)) < 3.0, "pitch at %.0f Hz: %.2f", fs, f);
            eng->testNoDrift = false;
            }
            if (fs != 48000.0) std::printf("sample rate %.0f: worst level difference %.2f dB\n", fs, worst);
        }
        FS = 48000.0;
        core->prepare(FS, 256);
    }

    // ---- 14. block sizes 1 / 64 / 4096 give the same result as 256
    if (tk::section("blocksizes", 5)) {
        int item = 0;
        for (const char* nm : {"FORGE RIFF", "GLITCHER", "HELL CHOIR", "DREAD DRONE", "MIC FEEDBACK"}) {
            if (!tk::mine(item++)) continue;
            const int p = idx(nm);
            setup(core.get(), p);
            const auto ev = levelNotes(p, 0.8);
            const double ref = rms(render(core.get(), ev, 1.2, 256, bpmFor(p)), 0, sec(1.2));
            for (int blk : {1, 64, 4096}) {
                setup(core.get(), p);
                Audio a = render(core.get(), ev, 1.2, blk, bpmFor(p));
                const double l = rms(a, 0, sec(1.2));
                TK_CHECK(finite(a) && std::fabs(l - ref) < 0.5, "%s block %d: %.2f vs %.2f dB", nm, blk, l, ref);
            }
        }
    }

    // ---- 15. state round trip, older state
    if (tk::section("state")) {
        std::mt19937 rng(11);
        std::uniform_real_distribution<float> u(0, 1);
        for (int i = 0; i < core->numParams(); ++i) core->setParam(i, u(rng));
        core->loadProgram(7);
        core->setParam(K_TONE, 0.123f);
        core->setParam(K_DOUBLE, 0.4f); core->setParam(K_PUNCH, 0.7f); core->setParam(K_CAB, 0.5f);
        const auto st = core->saveState();
        std::unique_ptr<PluginCore> c2(createPluginCore());
        TK_CHECK(c2->loadState(st.data(), st.size()), "loadState failed");
        bool same = true;
        for (int i = 0; i < core->numParams(); ++i) same = same && c2->param(i) == core->param(i);
        TK_CHECK(same && c2->currentProgram() == 7, "state round trip not exact");
        const auto st2 = c2->saveState();
        TK_CHECK(st2 == st, "state not bit-exact after reload");
        std::vector<uint8_t> old(st.begin(), st.begin() + 16 + 4 * 5);
        uint32_t n5 = 5;
        std::memcpy(old.data() + 8, &n5, 4);
        std::unique_ptr<PluginCore> c3(createPluginCore());
        c3->setParam(K_VOLUME, 0.2f);
        c3->loadProgram(0);
        TK_CHECK(c3->loadState(old.data(), old.size()), "old state");
        TK_CHECK(c3->param(K_TONE) == core->param(K_TONE) && c3->param(K_VOLUME) == 0.75f, "old state defaults");
        TK_CHECK(c3->param(K_DOUBLE) == 0.f && c3->param(K_PUNCH) == 0.f && c3->param(K_CAB) == 0.f, "old state must switch the new controls off");
    }

    // ---- 16. stress: random automation of all params + MIDI fuzz
    if (tk::section("stress")) {
        std::mt19937 rng(5);
        std::uniform_real_distribution<float> u(0, 1);
        core->prepare(FS, 512);
        core->loadProgram(0);
        core->reset();
        std::vector<float> l(512), r(512);
        std::vector<MidiEvent> ev;
        bool ok = true;
        double worst = 0;
        Transport t; t.bpm = 150; t.valid = true; t.playing = true;
        const int blocks = (int)(FS * 90 / 512);
        for (int b = 0; b < blocks; ++b) {
            ev.clear();
            if (b % 7 == 0) core->setParam((int)(rng() % (unsigned)core->numParams()), u(rng));
            const int ne = (int)(rng() % 6);
            for (int k = 0; k < ne; ++k) {
                const int off = (int)(rng() % 512), kind = (int)(rng() % 10);
                if (kind < 4) ev.push_back(tk::noteOn(off, 20 + (int)(rng() % 90), 1 + (int)(rng() % 127)));
                else if (kind < 7) ev.push_back(tk::noteOff(off, 20 + (int)(rng() % 90)));
                else if (kind == 7) ev.push_back(tk::pitchBend(off, u(rng) * 2 - 1));
                else if (kind == 8) ev.push_back(tk::cc(off, 1, (int)(rng() % 128)));
                else ev.push_back(tk::cc(off, (rng() % 2) ? 64 : ((rng() % 8) ? 123 : 120), (int)(rng() % 128)));
            }
            if (b == blocks / 2) for (int k = 0; k < 1000; ++k) ev.push_back(tk::noteOn(k % 512, k % 128, 100));
            std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& c) { return a.offset < c.offset; });
            if (b % 500 == 0) t.ppq = u(rng) * 1000; else t.ppq += 512 / FS * t.bpm / 60;   // transport jumps
            if (b % 900 == 0) t.bpm = 40 + u(rng) * 200;
            core->setTransport(t);
            core->setMidi(ev.data(), (int)ev.size());
            const float* ins[2] = {l.data(), r.data()};
            float* outs[2] = {l.data(), r.data()};
            core->process(ins, outs, 512);
            for (int i = 0; i < 512; ++i) {
                ok = ok && std::isfinite(l[i]) && std::isfinite(r[i]);
                worst = std::max(worst, (double)std::max(std::fabs(l[i]), std::fabs(r[i])));
            }
        }
        core->setMidi(nullptr, 0);
        std::printf("stress: finite=%d, max |out| %.3f\n", (int)ok, worst);
        TK_CHECK(ok && worst <= 1.0, "stress output bad");
        core->prepare(FS, 256);
    }
    if (tk::section("extremes", N)) {
        core->prepare(FS, 512);
        // every patch with every knob at the extremes and the wheel up stays finite and DC-free
        int bad = 0;
        for (int p = 0; p < N; ++p) {
            if (!tk::mine(p)) continue;
            for (float v : {0.f, 1.f}) {
                setup(core.get(), p, {{K_MOTION, v}, {K_TONE, v}, {K_DRIVE, v}, {K_GRIT, v}, {K_SUB, v}, {K_SPACE, v}, {K_CHOP, v}});
                Audio a = render(core.get(), {tk::cc(0, 1, 127), tk::noteOn(0, 96), tk::noteOn(0, 26), tk::noteOff(sec(1.5), 26)}, 2.0, 256, bpmFor(p));
                double dc = 0;
                for (size_t i = sec(0.5); i < a.L.size(); ++i) dc += a.L[i];
                dc /= (double)(a.L.size() - sec(0.5));
                if (!finite(a) || peak(a) > 1.0 || dbOf(std::fabs(dc)) > -40) {
                    ++bad;
                    std::printf("  extreme %s knobs %.0f: finite %d peak %.2f dc %.1f dB\n", hf::patch(p).name, v, (int)finite(a), peak(a), dbOf(std::fabs(dc)));
                }
            }
        }
        tk::tallySum("patches that misbehave at extreme settings", bad, 0);
        core->prepare(FS, 256);
    }
    if (tk::section("tail")) {
        core->prepare(FS, 512);
        // 20 s after the last release: silence (all notes off, pedal up)
        setup(core.get(), idx("DREAD DRONE"));
        Audio z = render(core.get(), {tk::noteOn(0, 50), tk::noteOn(0, 57), tk::noteOff(sec(0.5), 50), tk::noteOff(sec(0.5), 57)}, 21.0);
        std::printf("tail: %.1f dBFS 20 s after release\n", dbOf(peak(z, sec(20.5), sec(21.0))));
        TK_CHECK(dbOf(peak(z, sec(20.5), sec(21.0))) <= -120, "not silent 20 s after release");
        core->prepare(FS, 256);
    }

    // ---- 17. CPU: 8 voices held, 48 kHz, block 128 (and 32 for the worst)
    if (tk::section("cpu", 1, tk::Exclusive)) {
        std::vector<int> notes = {36, 43, 48, 52, 55, 60, 64, 67};
        double worst = 0, sum = 0; int worstP = 0;
        std::vector<double> all;
        core->prepare(FS, 128);
        for (int p = 0; p < N; ++p) {
            double c = 1e9;
            for (int r = 0; r < 3; ++r) { setup(core.get(), p); c = std::min(c, tk::benchSynth(core.get(), FS, 2.0, notes, 128)); }
            all.push_back(c); sum += c;
            if (c > worst) { worst = c; worstP = p; }
            std::printf("  cpu %02d %-13s %5.2f %%\n", p + 1, hf::patch(p).name, c);
        }
        std::sort(all.begin(), all.end());
        core->prepare(FS, 32);
        double c32 = 1e9;
        for (int r = 0; r < 3; ++r) { setup(core.get(), worstP); c32 = std::min(c32, tk::benchSynth(core.get(), FS, 2.0, notes, 32)); }
        core->prepare(FS, 128);
        setup(core.get(), 0);
        double idle = 1e9;
        for (int r = 0; r < 3; ++r) idle = std::min(idle, tk::benchSynth(core.get(), FS, 3.0, {}, 128));   // (the best of three, like the others)
        std::printf("cpu: average %.2f %%, median %.2f %%, worst %.2f %% (%s), block 32 worst %.2f %%, idle %.3f %%\n", sum / N, all[all.size() / 2], worst,
                    hf::patch(worstP).name, c32, idle);
        TK_CHECK(worst < 12.0, "CPU budget exceeded (%.2f %% on %s)", worst, hf::patch(worstP).name);
        TK_CHECK(c32 < 14.0, "CPU at block 32 %.2f %%", c32);
        TK_CHECK(all[all.size() / 2] < 8.0, "median CPU over 8 %%");
        TK_CHECK(idle < 0.5, "idle CPU %.2f %%", idle);
        // chord changes: 8-note chords on every 16th at 180 bpm, each one stealing all 8 voices
        // (the stolen notes fade in tail slots, so up to 16 voices render), on every poly patch
        {
            double worstSt = 0; int worstStP = 0;
            for (int p = 0; p < N; ++p) {
                if (!isPoly(p)) continue;
                double best = 1e9;
                for (int r = 0; r < 3; ++r) {
                    setup(core.get(), p);
                    std::vector<float> z(128, 0.0f), l(128), rr(128);
                    const float* ins[2] = {z.data(), z.data()};
                    float* outs[2] = {l.data(), rr.data()};
                    const int blocks = (int)(FS * 2.0 / 128);
                    std::vector<MidiEvent> ev;
                    int next = 0, k = 0;
                    double tot = 0;
                    for (int b = 0; b < blocks; ++b) {
                        ev.clear();
                        if (b * 128 >= next) {
                            for (int i = 0; i < 8; ++i) ev.push_back(tk::noteOff(0, ((k & 1) ? 36 : 37) + i * 5));
                            for (int i = 0; i < 8; ++i) ev.push_back(tk::noteOn(0, ((k & 1) ? 37 : 36) + i * 5));
                            ++k; next += 1000;
                        }
                        core->setMidi(ev.data(), (int)ev.size());
                        const tk::CpuTimer timer;   // this thread's own time: other programs do not count
                        core->process(ins, outs, 128);
                        const double s = timer.seconds();
                        core->setMidi(nullptr, 0);
                        if (b >= 40) tot += s;
                    }
                    best = std::min(best, 100.0 * tot / ((blocks - 40) * 128.0 / FS));
                }
                if (best > worstSt) { worstSt = best; worstStP = p; }
            }
            std::printf("cpu: chord stealing every 16th at 180 bpm, worst %.2f %% (%s)\n", worstSt, hf::patch(worstStP).name);
            TK_CHECK(worstSt < 12.0, "CPU with chord stealing %.2f %% on %s", worstSt, hf::patch(worstStP).name);
        }
        core->prepare(FS, 256);
    }

    // ---- 17b. patch switch cost at 192 kHz / block 128: the blocks around a switch (fade-out end,
    // clear, new patch, held notes replayed) must leave room in the block. (The ratio to a steady block is only
    // printed: it punishes a faster engine.)
    if (tk::section("cpu.switch", 1, tk::Exclusive)) {
        const double fsHi = 192000.0;
        const int blk = 128;
        double ratioBest = 1e9, swBest = 0, stBest = 0;
        for (int r = 0; r < 3; ++r) {
            core->prepare(fsHi, blk);
            core->loadProgram(0); core->reset();
            std::vector<float> z(blk, 0.0f), l(blk), rr(blk);
            const float* ins[2] = {z.data(), z.data()};
            float* outs[2] = {l.data(), rr.data()};
            MidiEvent on = tk::noteOn(0, 40);
            core->setMidi(&on, 1); core->process(ins, outs, blk); core->setMidi(nullptr, 0);
            auto timed = [&]() {
                const tk::CpuTimer timer;
                core->process(ins, outs, blk);
                return timer.seconds();
            };
            double sw = 0, st = 0;
            for (int p = 1; p < N; ++p) {
                core->setParam(K_PATCH, hf::paramForPatch(p));
                const int nb = (int)(0.03 * fsHi / blk);   // the 8 ms fade-out, the switch, the fade-in
                double mx = 0;
                for (int b = 0; b < nb; ++b) mx = std::max(mx, timed());
                double mxs = 0;
                for (int b = 0; b < nb; ++b) mxs = std::max(mxs, timed());   // the same window, steady
                sw += mx; st += mxs;
            }
            const double ratio = sw / std::max(1e-12, st);
            if (r == 0 || sw / (N - 1) < swBest) { ratioBest = ratio; swBest = sw / (N - 1); stBest = st / (N - 1); }
        }
        const double bt = blk / fsHi;
        std::printf("patch switch at 192 kHz / 128: worst block around a switch %.0f %% of the block time, steady %.0f %% (ratio %.2f)\n",
                    100.0 * swBest / bt, 100.0 * stBest / bt, ratioBest);
        TK_CHECK(swBest < 0.5 * bt, "patch switch block takes %.0f %% of the block time at 192 kHz", 100.0 * swBest / bt);
        core->prepare(FS, 256);
    }

    // ---- 18. demos + screenshots
    if (tk::section("demos", N)) renderDemos(core.get());
    if (tk::section("editor")) testEditor(core.get());
    if (tk::section("gui")) {
        setup(core.get(), 0);
        core->setParam(K_DRIVE, 0.62f);
        render(core.get(), chugEv(33, 0.5), 0.6, 256, RIFF_BPM);
        const std::string shot = gOutDir + "/Hellforge_gui.bmp";
        TK_CHECK(tk::screenshot(core.get(), shot.c_str()), "screenshot failed");
        TK_CHECK(tk::knobsWithoutHelp(core.get()) == 0, "%d knobs without help text", tk::knobsWithoutHelp(core.get()));
        TK_CHECK(tk::checkKnobLayout(core.get()) == 0, "knob layout problems (see above)");
        // DRIVE hero tooltip
        const std::string tip = gOutDir + "/Hellforge_tooltip.bmp";
        TK_CHECK(tk::screenshot(core.get(), tip.c_str(), 50, 160), "tooltip screenshot failed");
        // hovered TONE hero without tooltip: active label + readout
        const std::string act = gOutDir + "/Hellforge_gui_active.bmp";
        TK_CHECK(tk::screenshot(core.get(), act.c_str(), 110, 182, false), "active screenshot failed");
        const std::string tip2 = gOutDir + "/Hellforge_tooltip_patch.bmp";
        TK_CHECK(tk::screenshot(core.get(), tip2.c_str(), 270, 30), "patch tooltip screenshot failed");
        // the longest name on the selector
        setup(core.get(), idx("RING SCREECH"));
        const std::string longName = gOutDir + "/Hellforge_gui_longname.bmp";
        TK_CHECK(tk::screenshot(core.get(), longName.c_str()), "screenshot failed");
    }
    return tk::finish("Hellforge");
}
