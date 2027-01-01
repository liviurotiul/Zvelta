// Epoch tests (links the core directly). Covers:
// per-patch level, pitch, bend, glide, clicks (note on/off/steal/patch change/gate/arp), sustain,
// all-notes-off, every knob audibly changes every patch, tempo sync (gate, echo, arp),
// sample rates, block sizes, state round-trip, stress, silence gate, CPU, GUI, demo renders.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include "testkit.h"
#include "checks.h"
#include "gui/pixel_gui.h"
#include "dsp/fft.h"
#include "epoch_engine.h"

epoch::Engine* epochEngine(PluginCore* c);
void epochEditorTestShowKnob(int k);

namespace {

using namespace epoch;
enum { pTone, pMotion, pAttack, pRelease, pDrive, pSub, pShimmer, pEcho, pSpace, pVolume, pPatch,
       pEra, pAir, pWidth, pDuck, pEchoTime, kNumParams };

struct St { std::vector<float> L, R; };

double sr = 48000.0;

St render(PluginCore* c, const std::vector<MidiEvent>& ev, double sec, double bpm = 120.0, int block = 256) {
    St s;
    s.L = tk::runSynth(c, ev, (size_t)(sec * sr), block, &s.R, bpm, sr);
    return s;
}

void setPatch(PluginCore* c, int i, bool modern = true) {
    c->loadProgram(i);
    c->setParam(pEra, modern && !std::getenv("EPOCH_CLASSIC") ? 1.0f : 0.0f);   // presets leave ERA alone
    c->reset();
}

double peakDb(const St& s) { return 20.0 * std::log10(std::max(tk::peakAbs(s.L), tk::peakAbs(s.R)) + 1e-12); }
double rmsDb2(const St& s, size_t a, size_t b) {
    return 10.0 * std::log10(0.5 * (std::pow(10.0, tk::rmsDb(s.L, a, b) / 10.0) + std::pow(10.0, tk::rmsDb(s.R, a, b) / 10.0)) + 1e-20);
}
bool finite(const St& s) { return tk::allFinite(s.L) && tk::allFinite(s.R); }


// test chord per patch (vel 100): the patch's own playing range where its hint names one,
// otherwise chosen from the flags (mono, riser) and the category
std::vector<int> levelChord(int i) {
    const Patch& p = patch(i);
    const std::string n = p.name, cat = p.cat;
    static const struct { const char* name; std::vector<int> notes; } kRange[] = {
        {"Grid Arp", {48, 52, 55}},          {"Night Arp", {60, 64, 67, 71, 72}}, {"Impact Boom", {31}},
        {"Sub Drop", {36}},                  {"Heartbeat", {28}},                 {"Octave Bass", {40}},
        {"Future Lead", {60}},               {"Seraph", {60, 64, 67}},            {"Flautando", {72, 76, 79}},
        {"Shriek", {72, 73}},                {"Dark Monks", {33, 40}},            {"Black Sun", {36, 43, 48}},
        {"Bowed Metal", {48, 54}},           {"Music Box", {60, 67}},             {"Harp Pluck", {48, 55, 60}},
        {"Neon Bass", {36, 43}},             {"Iron Cluster", {36, 37, 38}},      {"Wind", {48, 60}},
        {"Braam Rise", {36, 48}},            {"Red Alert", {60}},                {"Doom Organ", {36, 43}},
        {"Riff Layer", {40, 47}},            {"Downtune Hit", {28}},             {"Djent Pulse", {28}},
    };
    for (const auto& r : kRange) if (n == r.name) return r.notes;
    if (p.mono) return {36};
    if (p.riser != Riser::None) return {48, 55};
    if ((cat == "BRASS" || cat == "HIT") && n != "Titan Brass") return {36, 48};
    if (cat == "DRONE") return {36, 43};
    if (cat == "PULSE") return {36, 48};
    return {48, 52, 55, 60};
}

double riserSeconds(int i) {
    const Patch& p = patch(i);
    if (p.riser == Riser::None || p.riser == Riser::Shepard) return 0;
    return p.riserBars * 2.0;   // 120 bpm: 1 bar = 2 s
}
// level-test hold (s): bed sounds (sustain > 0, not a bar-length riser) are held 16 s, as they are played:
// slow attacks, gust LFOs and 10 s+ reverbs keep building long after a 3 s hold
double levelHold(int i) {
    const double rs = riserSeconds(i);
    if (rs > 0) return rs + 0.2;
    return patch(i).aS > 0.001f ? 16.0 : 3.0;
}

std::vector<MidiEvent> chordEvents(const std::vector<int>& notes, double on, double off, int vel = 100) {
    std::vector<MidiEvent> ev;
    for (int n : notes) ev.push_back(tk::noteOn((int)(on * sr), n, vel));
    for (int n : notes) ev.push_back(tk::noteOff((int)(off * sr), n));
    return ev;
}

// ---- spectral helpers
struct Features { std::vector<double> bands, env, cells; };
Features features(const St& s) {
    Features f;
    const int N = 4096;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> buf(N);
    const int nb = 24;
    f.bands.assign(nb, 0.0);
    int frames = 0;
    for (size_t st = 0; st + N <= s.L.size(); st += N) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / (N - 1));
            buf[i] = {(float)(0.5 * (s.L[st + i] + s.R[st + i]) * w), 0.0f};
        }
        fft.forward(buf.data());
        double cell[24] = {};
        for (int k = 1; k < N / 2; ++k) {
            const double hz = k * sr / N;
            if (hz < 40 || hz > 16000) continue;
            const int b = std::min(nb - 1, (int)(std::log2(hz / 40.0) / std::log2(16000.0 / 40.0) * nb));
            const double pw = (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
            f.bands[b] += pw;
            cell[b] += pw;
        }
        for (int b = 0; b < nb; ++b) f.cells.push_back(10.0 * std::log10(cell[b] + 1e-12));
        ++frames;
    }
    for (double& b : f.bands) b = 10.0 * std::log10(b / std::max(1, frames) + 1e-12);
    const size_t hop = (size_t)(0.1 * sr);
    for (size_t st = 0; st + hop <= s.L.size(); st += hop) f.env.push_back(std::max(-80.0, rmsDb2(s, st, st + hop)));
    return f;
}
double featureDist(const Features& a, const Features& b) {
    double db = 0, de = 0;
    for (size_t i = 0; i < a.bands.size(); ++i) db += std::fabs(std::max(a.bands[i], -100.0) - std::max(b.bands[i], -100.0));
    db /= (double)a.bands.size();
    const size_t n = std::min(a.env.size(), b.env.size());
    for (size_t i = 0; i < n; ++i) de += std::fabs(a.env[i] - b.env[i]);
    de /= (double)std::max<size_t>(1, n);
    double dmax = 0;
    for (size_t i = 0; i < n; ++i) if (a.env[i] > -60.0 || b.env[i] > -60.0) dmax = std::max(dmax, std::fabs(a.env[i] - b.env[i]));
    // spectrogram distance over the cells that are within 60 dB of the loudest cell
    double top = -300, dc = 0;
    int nc = 0;
    for (size_t i = 0; i < a.cells.size() && i < b.cells.size(); ++i) top = std::max(top, std::max(a.cells[i], b.cells[i]));
    for (size_t i = 0; i < a.cells.size() && i < b.cells.size(); ++i) {
        if (std::max(a.cells[i], b.cells[i]) < top - 60.0) continue;
        dc += std::fabs(std::max(a.cells[i], top - 60.0) - std::max(b.cells[i], top - 60.0));
        ++nc;
    }
    dc /= std::max(1, nc);
    return std::max(std::max(db, de), std::max(0.25 * dmax, dc));
}
double centroid(const St& s, size_t a, size_t b) {
    const int N = 8192;
    dsp::FFT fft; fft.init(N);
    std::vector<dsp::Cf> buf(N);
    double num = 0, den = 0;
    for (size_t st = a; st + N <= b; st += N) {
        for (int i = 0; i < N; ++i) buf[i] = {(float)(0.5 * (s.L[st + i] + s.R[st + i])), 0.0f};
        fft.forward(buf.data());
        for (int k = 1; k < N / 2; ++k) {
            const double p = (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
            num += p * k * sr / N; den += p;
        }
    }
    return num / (den + 1e-30);
}
// 4th-order Butterworth HP residual (dBFS peak) - click detector for sine material
double hpResidualDb(const std::vector<float>& x, double fc, size_t a, size_t b) {
    struct Bq { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
        double run(double v) { const double y = b0 * v + z1; z1 = b1 * v - a1 * y + z2; z2 = b2 * v - a2 * y; return y; } };
    auto mk = [&](double q) {
        const double w = 2 * 3.14159265358979 * fc / sr, al = std::sin(w) / (2 * q), cw = std::cos(w), a0 = 1 + al;
        Bq f; f.b0 = (1 + cw) / 2 / a0; f.b1 = -(1 + cw) / a0; f.b2 = (1 + cw) / 2 / a0; f.a1 = -2 * cw / a0; f.a2 = (1 - al) / a0; return f;
    };
    Bq f1 = mk(0.5412), f2 = mk(1.3066);
    double pk = 0;
    for (size_t i = 0; i < x.size() && i < b; ++i) {
        const double y = f2.run(f1.run(x[i]));
        if (i >= a) pk = std::max(pk, std::fabs(y));
    }
    return 20 * std::log10(pk + 1e-12);
}

void neutralTestKnobs(PluginCore* c) {
    for (int k = 0; k < 10; ++k) c->setParam(k, 0.5f);
    c->setParam(pDrive, 0); c->setParam(pSub, 0); c->setParam(pShimmer, 0); c->setParam(pEcho, 0);
    c->setParam(pVolume, 0.75f);
}


// ---- demo phrases (default tempo 120: beat = 0.5 s; a phrase may set its own tempo)
struct Phrase { std::vector<MidiEvent> ev; double sec = 8.0; double bpm = 120.0; double spb = 0.5; };
void setBpm(Phrase& p, double bpm) { p.bpm = bpm; p.spb = 60.0 / bpm; }
void addN(Phrase& p, int note, double beat, double len, int vel = 100) {
    p.ev.push_back(tk::noteOn((int)(beat * p.spb * sr), note, vel));
    p.ev.push_back(tk::noteOff((int)((beat + len) * p.spb * sr), note));
}
void addC(Phrase& p, std::initializer_list<int> notes, double beat, double len, int vel = 100) { for (int n : notes) addN(p, n, beat, len, vel); }
void ccRamp(Phrase& p, int ccn, double b0, double b1, int v0, int v1) {
    for (double b = b0; b <= b1 + 1e-9; b += 0.0625) {
        const double t = (b - b0) / std::max(1e-9, b1 - b0);
        p.ev.push_back(tk::cc((int)(b * p.spb * sr), ccn, (int)std::lround(v0 + (v1 - v0) * t)));
    }
}
void bendRamp(Phrase& p, double b0, double b1, float v0, float v1) {
    for (double b = b0; b <= b1 + 1e-9; b += 0.03125) {
        const double t = (b - b0) / std::max(1e-9, b1 - b0);
        p.ev.push_back(tk::pitchBend((int)(b * p.spb * sr), (float)(v0 + (v1 - v0) * t)));
    }
}
Phrase demo(int i) {
    Phrase p;
    const std::string n = patch(i).name;
    // ---- v2 patches: a typical phrase for each
    if (n == "Velvet") { addC(p, {45, 52, 59, 60, 64}, 0, 4); addC(p, {41, 48, 55, 57, 60}, 4, 4); addC(p, {43, 50, 55, 57, 62}, 8, 4); ccRamp(p, 1, 9, 11, 0, 90); p.sec = 7.0; return p; }
    if (n == "Black Sun") { addC(p, {36, 43, 48}, 0, 6); addC(p, {48, 51, 55, 60}, 6, 8); p.sec = 8.0; return p; }
    if (n == "Requiem") { addC(p, {45, 52, 57, 60, 64}, 0, 6); addC(p, {41, 48, 57, 60, 65}, 6, 8); ccRamp(p, 1, 9, 12, 0, 110); p.sec = 8.0; return p; }
    if (n == "Seraph") { addC(p, {64, 67}, 0, 4, 90); addC(p, {65, 69}, 4, 4, 90); addN(p, 72, 8, 6, 95); addN(p, 76, 10, 4, 85); p.sec = 8.0; return p; }
    if (n == "Dark Monks") { addC(p, {33, 40}, 0, 7); addC(p, {36, 43, 48}, 7, 7); ccRamp(p, 1, 10, 13, 0, 100); p.sec = 8.0; return p; }
    if (n == "Crescendo") { addC(p, {45, 52, 57, 60, 64}, 0, 6, 110); addC(p, {41, 48, 57, 60, 65}, 6, 6, 120); p.sec = 7.0; return p; }
    if (n == "Tremolo") { addC(p, {50, 57, 62, 65}, 0, 8); addC(p, {46, 53, 58, 62}, 8, 8); ccRamp(p, 1, 2, 10, 0, 120); p.sec = 8.5; return p; }
    if (n == "Flautando") { addC(p, {76, 79, 84}, 0, 7, 90); addC(p, {74, 77, 81, 86}, 7, 7, 90); p.sec = 8.0; return p; }
    if (n == "Shriek") {
        for (int k = 0; k < 8; ++k) addC(p, {79, 80}, 1 + k * 0.5, 0.3, 120);
        for (int k = 0; k < 8; ++k) addC(p, {84, 85}, 6 + k * 0.5, 0.3, 127);
        p.sec = 6.0; return p; }
    if (n == "Braam Stab") { addC(p, {36, 48}, 1, 1, 120); addC(p, {34, 46}, 5, 1, 120); addC(p, {31, 43}, 9, 1, 127); p.sec = 7.0; return p; }
    if (n == "Braam Rise") { addC(p, {36, 48}, 0, 8, 110); p.sec = 5.0; return p; }
    if (n == "Iron Cluster") { addC(p, {36, 37, 38}, 0, 8, 110); ccRamp(p, 1, 4, 7, 0, 100); ccRamp(p, 1, 7.5, 8, 100, 0); addC(p, {41, 42}, 9, 6, 115); p.sec = 8.0; return p; }
    if (n == "Anvil") { addN(p, 36, 0, 0.5, 127); addN(p, 41, 4, 0.5, 115); addN(p, 48, 8, 0.5, 120); p.sec = 8.0; return p; }
    if (n == "Sub Drop") { addN(p, 33, 0, 5, 120); addN(p, 40, 8, 4, 120); p.sec = 7.0; return p; }
    if (n == "Whoosh") { addN(p, 48, 0, 2.2); addN(p, 60, 4, 2.2); addN(p, 72, 8, 2.2); p.sec = 6.5; return p; }
    if (n == "Endless Fall") { addN(p, 60, 0, 14); p.sec = 8.5; return p; }
    if (n == "Dread") { addC(p, {36, 42}, 0, 14); ccRamp(p, 1, 9, 12, 0, 110); p.sec = 8.0; return p; }
    if (n == "Reactor") { addC(p, {28, 40}, 0, 14); ccRamp(p, 1, 9, 12, 0, 110); p.sec = 8.0; return p; }
    if (n == "Bowed Metal") { addN(p, 60, 0, 6); addC(p, {54, 60}, 6, 6); addN(p, 72, 9, 5); p.sec = 8.0; return p; }
    if (n == "Old Tape") { addC(p, {48, 55, 60, 64}, 0, 6); addC(p, {45, 52, 57, 60}, 6, 7); ccRamp(p, 1, 9, 12, 0, 100); p.sec = 8.0; return p; }
    if (n == "Wind") { addC(p, {36, 60, 79}, 0, 14); ccRamp(p, 1, 8, 12, 0, 110); p.sec = 8.0; return p; }
    if (n == "Heartbeat") { setBpm(p, 75); addN(p, 28, 0, 10); p.sec = 8.5; return p; }
    if (n == "Night Arp") { setBpm(p, 100); addC(p, {60, 64, 67, 71, 72}, 0, 16); ccRamp(p, 1, 8, 14, 0, 80); p.sec = 10.0; return p; }
    if (n == "Music Box") {
        const int m[14] = {72, 76, 79, 76, 74, 72, 71, 72, 74, 71, 67, 69, 71, 72};
        const double len[14] = {1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 2};
        double b = 0;
        for (int k = 0; k < 14; ++k) { addN(p, m[k], b, len[k] * 0.9, 88 + 8 * (k % 2)); b += len[k]; }
        p.sec = 8.0; return p; }
    if (n == "Harp Pluck") {
        const int m[10] = {48, 52, 55, 60, 64, 67, 72, 76, 79, 84};
        for (int k = 0; k < 20; ++k) addN(p, m[k < 10 ? k : 19 - k], k * 0.25, 0.25, 95 + 10 * (k % 4 == 0));
        addC(p, {45, 52, 57, 60}, 6, 2, 100);
        p.sec = 6.0; return p; }
    if (n == "Octave Bass") { addN(p, 40, 0, 6.2); addN(p, 43, 6, 4.2); addN(p, 38, 10, 4); ccRamp(p, 1, 6, 10, 0, 90); p.sec = 8.0; return p; }
    if (n == "Neon Bass") { addC(p, {36, 43}, 0, 6, 90); ccRamp(p, 1, 1, 5, 0, 110); ccRamp(p, 1, 5.5, 6, 110, 0); addC(p, {41, 48}, 7, 6, 125); p.sec = 8.0; return p; }
    if (n == "Future Lead") {
        addN(p, 64, 0, 3.1, 95); addN(p, 67, 3, 1.1, 105); addN(p, 69, 4, 4.1, 115); addN(p, 72, 8, 2.1, 110); addN(p, 71, 10, 4, 120);
        ccRamp(p, 1, 5, 8, 0, 110); ccRamp(p, 1, 8, 8.5, 110, 0); bendRamp(p, 12, 13.5, 0.0f, -1.0f); bendRamp(p, 14.2, 14.3, -1.0f, 0.0f);
        p.sec = 7.5; return p; }
    if (n == "Horizon") { addC(p, {45, 57, 60, 64}, 0, 4); addC(p, {41, 57, 60, 65}, 4, 4); addC(p, {48, 55, 60, 64}, 8, 4); p.sec = 8.5; }
    else if (n == "Cathedral") { addC(p, {38, 50, 57, 62, 65}, 0, 5); addC(p, {34, 46, 58, 62, 65}, 5, 5); p.sec = 8.5; }
    else if (n == "Ash Choir") { addC(p, {52, 59, 64, 67}, 0, 6); addC(p, {48, 55, 60, 64}, 6, 6); ccRamp(p, 1, 7, 10, 0, 90); p.sec = 8.0; }
    else if (n == "Neon Rain") { addC(p, {48, 55, 60, 63}, 0, 4, 85); addC(p, {44, 56, 60, 63}, 4, 4, 105); addC(p, {46, 58, 62, 65}, 8, 4, 127); p.sec = 8.0; }
    else if (n == "Glass Veil") { int m[5] = {76, 83, 79, 74, 71}; for (int k = 0; k < 5; ++k) addN(p, m[k], k * 2.0, 1.6, 90 + 8 * (k & 1)); p.sec = 8.0; }
    else if (n == "Dust Cloud") { addC(p, {48, 55, 62, 64}, 0, 11); p.sec = 8.0; }
    else if (n == "Abyss") { addC(p, {28, 40}, 0, 12); ccRamp(p, 1, 4, 10, 0, 80); p.sec = 8.0; }
    else if (n == "Throat") { addC(p, {26, 38}, 0, 12); ccRamp(p, 1, 6, 10, 0, 100); p.sec = 8.0; }
    else if (n == "Braam") { addC(p, {36, 48}, 0, 5, 120); addC(p, {32, 44}, 7, 5, 120); p.sec = 8.0; }
    else if (n == "Leviathan") { addC(p, {40, 52}, 0, 7, 115); ccRamp(p, 1, 3, 6, 0, 110); ccRamp(p, 1, 6.5, 7, 110, 0); addC(p, {38, 50}, 8, 5, 120); p.sec = 8.0; }
    else if (n == "Titan Brass") {
        addC(p, {50, 57, 62, 65}, 0, 0.75, 110); addC(p, {50, 57, 62, 65}, 1.5, 0.5, 90); addC(p, {50, 57, 62, 65}, 2, 1.5, 120);
        addC(p, {46, 53, 58, 62}, 4, 1.5, 115); addC(p, {48, 55, 60, 64}, 6, 4, 127); p.sec = 7.0; }
    else if (n == "Impact Boom") { addN(p, 28, 0, 1, 127); addN(p, 33, 5, 1, 105); addN(p, 28, 10, 1, 127); p.sec = 8.0; }
    else if (n == "Hybrid Pulse") { addC(p, {45, 52, 57, 60}, 0, 8); addC(p, {41, 53, 57, 60}, 8, 8); p.sec = 8.5; }
    else if (n == "Gallop") { addN(p, 40, 0, 8); addN(p, 43, 8, 4); addN(p, 42, 12, 4); p.sec = 8.5; }
    else if (n == "Grid Arp") { addC(p, {57, 60, 64}, 0, 8); addC(p, {53, 57, 60}, 8, 8); p.sec = 8.5; }
    else if (n == "Clockwork") { int m[16] = {72, 75, 79, 77, 75, 74, 72, 70, 72, 75, 79, 82, 80, 79, 75, 77}; for (int k = 0; k < 16; ++k) addN(p, m[k], k * 0.5, 0.4, 85 + 10 * (k % 3 == 0)); p.sec = 7.0; }
    else if (n == "Spiccato") { int m[8] = {50, 50, 57, 50, 53, 50, 57, 50}; for (int k = 0; k < 48; ++k) addN(p, m[k % 8] - (k >= 32 ? 2 : 0), k * 0.25, 0.2, k % 4 == 0 ? 115 : 85); p.sec = 7.0; }
    else if (n == "Ice Strings") { addC(p, {52, 59, 64, 67}, 0, 5); addC(p, {48, 55, 60, 64}, 5, 5); addC(p, {50, 57, 62, 66}, 10, 3); p.sec = 8.5; }
    else if (n == "Felt Ghost") { addC(p, {43, 55, 62, 67}, 0, 3, 80); addN(p, 74, 2, 1, 70); addN(p, 71, 3, 1, 65); addN(p, 69, 4, 2, 70); addC(p, {41, 53, 60, 65}, 6, 4, 75); addN(p, 72, 8, 2, 65); p.sec = 8.0; }
    else if (n == "Sub Pressure") { addN(p, 28, 0, 2.2); addN(p, 28, 2.5, 0.8); addN(p, 31, 3.2, 2); addN(p, 33, 5, 2.2); addN(p, 26, 7.5, 0.6); addN(p, 28, 8, 4); p.sec = 7.0; }
    else if (n == "Rise Up") { addN(p, 60, 0, 16.2); p.sec = 10.0; }
    else if (n == "Endless Rise") { addN(p, 60, 0, 14); p.sec = 8.5; }
    else if (n == "Downfall") { addN(p, 60, 0, 8.4, 110); p.sec = 7.0; }
    else if (n == "Fury Swell") { addN(p, 48, 0, 4.4, 110); addN(p, 43, 6, 4.4, 120); p.sec = 7.5; }
    // ---- 1.1
    else if (n == "Aurora") { addC(p, {60, 64, 67, 74}, 0, 6); addC(p, {57, 64, 69, 72}, 6, 7); p.sec = 8.0; }
    else if (n == "Frozen Choir") { addC(p, {57, 64, 69}, 0, 7); addC(p, {53, 60, 69}, 7, 7); p.sec = 8.5; }
    else if (n == "Hybrid Braam") { addC(p, {28, 40}, 0, 5, 120); addC(p, {31, 43}, 7, 5, 120); p.sec = 8.0; }
    else if (n == "Downtune Hit") { addN(p, 28, 0, 2, 120); addN(p, 28, 4, 2, 120); addN(p, 31, 8, 3, 127); p.sec = 7.0; }
    else if (n == "White Riser") { addN(p, 60, 0, 16.2); p.sec = 10.0; }
    else if (n == "Backward") { addC(p, {45, 52, 57, 60}, 0, 4.1); addC(p, {41, 48, 57, 60}, 6, 4.1); p.sec = 6.5; }
    else if (n == "Doom Organ") { addC(p, {28, 35, 40}, 0, 6); addC(p, {31, 38, 43}, 6, 4); addC(p, {29, 36, 41}, 10, 4); ccRamp(p, 1, 10, 13, 0, 120); p.sec = 8.0; }
    else if (n == "Data Rain") { addC(p, {45, 52, 57, 60}, 0, 8); addC(p, {41, 48, 57, 60}, 8, 6); p.sec = 8.0; }
    else if (n == "Djent Pulse") { addN(p, 28, 0, 8); addN(p, 31, 8, 4); addN(p, 27, 12, 4); p.sec = 8.5; }
    else if (n == "Triplet Run") { setBpm(p, 140); addC(p, {40, 52, 55, 59}, 0, 8); addC(p, {36, 48, 55, 60}, 8, 8); p.sec = 7.5; }
    else if (n == "Riff Layer") { int m[8] = {28, 28, 31, 28, 34, 33, 28, 26}; for (int k = 0; k < 32; ++k) addC(p, {m[k % 8], m[k % 8] + 7}, k * 0.5, 0.4, k % 4 ? 95 : 115); p.sec = 8.5; }
    else if (n == "Red Alert") { addN(p, 64, 0, 6); addN(p, 67, 6, 6); p.sec = 7.5; }
    else { addC(p, {48, 52, 55}, 0, 6); p.sec = 8.0; TK_CHECK(false, "%s has no demo phrase", n.c_str()); }
    return p;
}
// what the play hint of the patch asks for, velocity 100, seconds: the phrases on which ERA = MODERN is level-matched
Phrase playPhrase(int i) {
    Phrase p;
    const std::string n = patch(i).name;
    auto is = [&](std::initializer_list<const char*> l) { for (auto x : l) if (n == x) return true; return false; };
    auto note = [&](int k, double t, double d) { addN(p, k, 2.0 * t, 2.0 * d); };
    auto hold = [&](std::initializer_list<int> c, double d, double sec) { for (int k : c) note(k, 0, d); p.sec = sec; };
    auto line = [&](std::initializer_list<int> m, double step, double len, int count) {
        for (int k = 0; k < count; ++k) note(*(m.begin() + k % (int)m.size()), k * step, len);
        p.sec = count * step + 1.0;
    };
    if (is({"Black Sun"})) hold({36, 43, 48}, 10, 11);
    else if (is({"Seraph"})) hold({72}, 8, 9);
    else if (is({"Dark Monks"})) hold({36}, 8, 9);
    else if (is({"Flautando"})) hold({72, 79}, 8, 9);
    else if (is({"Spiccato"})) line({48, 48, 48, 48, 51, 51, 51, 51}, 0.125, 0.1, 32);
    else if (is({"Shriek"})) { line({84}, 0.5, 0.35, 8); line({85}, 0.5, 0.35, 8); }
    else if (is({"Braam", "Leviathan", "Hybrid Braam"})) hold({36, 48}, 3, 5);
    else if (is({"Braam Stab"})) { line({36}, 2, 0.6, 2); line({48}, 2, 0.6, 2); }
    else if (is({"Braam Rise"})) hold({36, 48}, 4, 5);
    else if (is({"Iron Cluster"})) hold({36, 37, 43}, 5, 6);
    else if (is({"Titan Brass"})) for (int k : {48, 55, 60, 64}) line({k}, 1, 0.6, 4);
    else if (is({"Impact Boom"})) hold({31}, 3, 4);
    else if (is({"Anvil"})) hold({36}, 3, 4);
    else if (is({"Sub Drop"})) hold({33}, 2, 3);
    else if (is({"Whoosh"})) hold({60}, 1.05, 2);
    else if (is({"Rise Up"})) hold({48}, 8, 9);
    else if (is({"White Riser"})) hold({60}, 8, 9);
    else if (is({"Endless Rise", "Endless Fall"})) hold({48}, 12, 13);
    else if (is({"Downfall"})) hold({48}, 4, 5);
    else if (is({"Fury Swell"})) hold({36}, 2.05, 3);
    else if (is({"Backward"})) hold({48, 55, 60, 64}, 2.03, 3);
    else if (is({"Abyss"})) hold({28}, 12, 13);
    else if (is({"Throat", "Dread", "Reactor"})) hold({36}, 12, 13);
    else if (is({"Bowed Metal", "Wind"})) hold({60}, 12, 13);
    else if (is({"Glass Veil"})) line({72, 79, 76}, 2, 2, 3);
    else if (is({"Hybrid Pulse"})) hold({36, 48, 55, 60}, 6, 7);
    else if (is({"Gallop", "Heartbeat", "Djent Pulse"})) hold({28}, 6, 7);
    else if (is({"Triplet Run"})) hold({36, 48, 51, 55}, 6, 7);
    else if (is({"Grid Arp"})) hold({48, 51, 55}, 6, 7);
    else if (is({"Night Arp"})) hold({48, 52, 55, 59, 60}, 8, 9);
    else if (is({"Data Rain"})) hold({48, 51, 55, 58}, 6, 7);
    else if (is({"Felt Ghost"})) for (int k : {48, 55, 60, 64}) line({k, k - 2, k}, 2, 1.9, 3);
    else if (is({"Doom Organ"})) for (int k : {36, 43, 48}) line({k, k + 3, k}, 2, 1.95, 3);
    else if (is({"Clockwork", "Harp Pluck", "Music Box"})) line({60, 64, 67, 72, 67, 64, 71, 67}, 0.25, 0.23, 24);
    else if (is({"Sub Pressure"})) line({33, 36, 31}, 2, 2, 3);
    else if (is({"Octave Bass"})) line({40, 43}, 3, 3, 2);
    else if (is({"Neon Bass"})) line({36, 43, 41}, 2, 2, 3);
    else if (is({"Future Lead"})) { note(72, 0, 1.5); note(76, 1.5, 1.5); note(79, 3, 3); p.sec = 7; }
    else if (is({"Downtune Hit"})) line({28}, 2, 1.2, 2);
    else if (is({"Riff Layer"})) for (int o : {0, 7}) line({28 + o, 28 + o, 31 + o, 28 + o, 33 + o, 28 + o, 34 + o, 33 + o}, 0.25, 0.2, 24);
    else if (is({"Red Alert"})) hold({72}, 5, 6);
    else hold({48, 55, 60, 64}, 8, 9);
    return p;
}
// band energies relative to the total (dB) and stereo width
void analyse(const char* name, const St& s) {
    const int N = 8192;
    dsp::FFT fft; fft.init(N);
    std::vector<dsp::Cf> buf(N);
    const double edges[6] = {20, 80, 250, 2000, 8000, 20000};
    double band[5] = {0, 0, 0, 0, 0}, tot = 0, mid = 0, side = 0, num = 0;
    for (size_t st = 0; st + N <= s.L.size(); st += N / 2) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / (N - 1));
            buf[i] = {(float)(0.5 * (s.L[st + i] + s.R[st + i]) * w), 0.0f};
        }
        fft.forward(buf.data());
        for (int k = 1; k < N / 2; ++k) {
            const double hz = k * sr / N, pw = (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
            for (int b = 0; b < 5; ++b) if (hz >= edges[b] && hz < edges[b + 1]) band[b] += pw;
            tot += pw; num += pw * hz;
        }
    }
    for (size_t i = 0; i < s.L.size(); ++i) { const double m = s.L[i] + s.R[i], d = s.L[i] - s.R[i]; mid += m * m; side += d * d; }
    auto rel = [&](double v) { return 10 * std::log10(v / (tot + 1e-30) + 1e-12); };
    std::printf("  %-12s pk %5.1f rms %5.1f cen %5.0f Hz | sub %5.1f low %5.1f mid %5.1f hi %5.1f air %5.1f | width %5.1f dB\n", name,
                peakDb(s), rmsDb2(s, 0, s.L.size()), num / (tot + 1e-30), rel(band[0]), rel(band[1]), rel(band[2]), rel(band[3]),
                rel(band[4]), 10 * std::log10(side / (mid + 1e-30) + 1e-12));
}
// energy in +-8 % around f (Goertzel sweep, 1 Hz steps)
double bandEnergy(const std::vector<float>& x, size_t a, size_t b, double f) {
    double e = 0;
    for (double g = f * 0.92; g <= f * 1.08; g += 1.0) {
        const double w = 2 * 3.14159265358979 * g / sr, cc = 2 * std::cos(w);
        double s1 = 0, s2 = 0;
        for (size_t i = a; i < b; ++i) { const double v = x[i] + cc * s1 - s2; s2 = s1; s1 = v; }
        e += (s1 * s1 + s2 * s2 - cc * s1 * s2) / ((double)(b - a) * (double)(b - a) / 4.0);
    }
    return e + 1e-20;
}
// loudest 300 ms window (dB RMS)
double maxWindowDb(const St& s) {
    const size_t w = (size_t)(0.3 * sr), hop = w / 4;
    double best = -200;
    for (size_t a = 0; a + w <= s.L.size(); a += hop) best = std::max(best, rmsDb2(s, a, a + w));
    return best;
}

// BS.1770 K-weighting (48 kHz coefficients)
std::vector<double> kWeighted(const std::vector<float>& x) {
    std::vector<double> y(x.size());
    double z1 = 0, z2 = 0, w1 = 0, w2 = 0;
    const double b0 = 1.53512485958697, b1 = -2.69169618940638, b2 = 1.19839281085285, a1 = -1.69065929318241, a2 = 0.73248077421585;
    const double d1 = -1.99004745483398, d2 = 0.99007225036621;
    for (size_t i = 0; i < x.size(); ++i) {
        const double v = x[i];
        const double t = b0 * v + z1; z1 = b1 * v - a1 * t + z2; z2 = b2 * v - a2 * t;
        const double u = t + w1; w1 = -2.0 * t - d1 * u + w2; w2 = t - d2 * u;
        y[i] = u;
    }
    return y;
}
// K-weighted momentary (400 ms) maximum loudness in LUFS
double kMomentaryMax(const St& s) {
    const auto l = kWeighted(s.L), r = kWeighted(s.R);
    const size_t w = (size_t)(0.4 * sr), hop = w / 4;
    double best = -200;
    for (size_t a = 0; a + w <= l.size(); a += hop) {
        double e = 0;
        for (size_t i = a; i < a + w; ++i) e += l[i] * l[i] + r[i] * r[i];
        best = std::max(best, -0.691 + 10 * std::log10(e / (double)w + 1e-20));
    }
    return best;
}
// L/R correlation below fc (4th-order Butterworth LP on both channels)
double lowCorr(const St& s, double fc) {
    struct Bq { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
        double run(double v) { const double y = b0 * v + z1; z1 = b1 * v - a1 * y + z2; z2 = b2 * v - a2 * y; return y; } };
    auto mk = [&](double q) {
        const double w = 2 * 3.14159265358979 * fc / sr, al = std::sin(w) / (2 * q), cw = std::cos(w), a0 = 1 + al;
        Bq b; b.b0 = (1 - cw) / 2 / a0; b.b1 = (1 - cw) / a0; b.b2 = (1 - cw) / 2 / a0; b.a1 = -2 * cw / a0; b.a2 = (1 - al) / a0; return b;
    };
    Bq l1 = mk(0.5412), l2 = mk(1.3066), r1 = mk(0.5412), r2 = mk(1.3066);
    double lr = 0, ll = 0, rr = 0;
    for (size_t i = 0; i < s.L.size(); ++i) {
        const double a = l2.run(l1.run(s.L[i])), b = r2.run(r1.run(s.R[i]));
        lr += a * b; ll += a * a; rr += b * b;
    }
    return lr / std::sqrt(ll * rr + 1e-30);
}
// mono energy (dB) between f0 and f1 over [a, b)
double bandDb(const St& s, double f0, double f1, size_t a, size_t b) {
    const int N = 8192;
    dsp::FFT fft; fft.init(N);
    std::vector<dsp::Cf> buf(N);
    double e = 0;
    int frames = 0;
    for (size_t st = a; st + N <= b; st += N / 2) {
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / (N - 1));
            buf[i] = {(float)(0.5 * (s.L[st + i] + s.R[st + i]) * w), 0.0f};
        }
        fft.forward(buf.data());
        for (int k = 1; k < N / 2; ++k) {
            const double hz = k * sr / N;
            if (hz >= f0 && hz < f1) e += (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
        }
        ++frames;
    }
    return 10 * std::log10(e / std::max(1, frames) + 1e-20);
}
int patchByName(const char* n) {
    for (int i = 0; i < kNumPatches; ++i) if (!std::strcmp(patch(i).name, n)) return i;
    std::printf("  FAIL: no patch named %s\n", n);
    ++tk::failures;
    return 0;
}

// ---- helpers for the character checks (times in seconds)
size_t at(double t) { return (size_t)std::max(0.0, t * sr); }
double rmsAt(const St& s, double t0, double t1) { return rmsDb2(s, at(t0), at(t1)); }
double cenAt(const St& s, double t0, double t1) { return centroid(s, at(t0), std::max(at(t1), at(t0) + 8192)); }
// share of the band f0..f1 in the total (dB) over t0..t1
double shareAt(const St& s, double f0, double f1, double t0, double t1) {
    const size_t a = at(t0), b = std::max(at(t1), a + 8192);
    return bandDb(s, f0, f1, a, b) - bandDb(s, 20, 20000, a, b);
}
double widthAt(const St& s, double t0, double t1) {
    double m = 0, d = 0;
    for (size_t i = at(t0); i < at(t1) && i < s.L.size(); ++i) { const double a = s.L[i] + s.R[i], b = s.L[i] - s.R[i]; m += a * a; d += b * b; }
    return 10 * std::log10(d / (m + 1e-30) + 1e-12);
}
// largest / smallest 10 ms RMS (dB) in t0..t1, and the time of the largest
double peak10(const St& s, double t0, double t1, double* when = nullptr) {
    double best = -200;
    for (double t = t0; t + 0.01 <= t1 + 1e-9; t += 0.0025) { const double v = rmsAt(s, t, t + 0.01); if (v > best) { best = v; if (when) *when = t; } }
    return best;
}
double min10(const St& s, double t0, double t1) {
    double best = 200;
    for (double t = t0; t + 0.01 <= t1 + 1e-9; t += 0.0025) best = std::min(best, rmsAt(s, t, t + 0.01));
    return best;
}
// amplitude-modulation index of the mono RMS envelope (1 ms hops) at frequency f over t0..t1
double envMod(const St& s, double t0, double t1, double f) {
    const size_t hop = (size_t)(0.001 * sr);
    double re = 0, im = 0, sum = 0;
    std::vector<double> e;
    for (size_t a = at(t0); a + hop <= at(t1); a += hop) {
        double q = 0;
        for (size_t i = a; i < a + hop; ++i) { const double m = 0.5 * (s.L[i] + s.R[i]); q += m * m; }
        e.push_back(std::sqrt(q / (double)hop));
    }
    double mean = 0;
    for (double v : e) mean += v;
    mean /= std::max<size_t>(1, e.size());
    for (size_t k = 0; k < e.size(); ++k) {
        const double w = 2 * 3.14159265358979 * f * (double)k * 0.001;
        re += (e[k] - mean) * std::cos(w); im -= (e[k] - mean) * std::sin(w);
        sum += e[k];
    }
    return 2.0 * std::sqrt(re * re + im * im) / (sum + 1e-30);
}

// synchronous envelope depth (dB peak to trough): power envelope (mono^2, 2 x one-pole 80 Hz), folded over
// `period` seconds from t0 (on the grid) to t1 and averaged per phase bin: the tremolo / throb as heard
double syncDepthDb(const St& s, double t0, double t1, double period) {
    const double a = 1.0 - std::exp(-2 * 3.14159265358979 * 80.0 / sr);
    const int nb = 64;
    std::vector<double> sum(nb, 0.0), cnt(nb, 0.0);
    double e1 = 0, e2 = 0;
    for (size_t i = 0; i < at(t1) && i < s.L.size(); ++i) {
        const double m = 0.5 * (s.L[i] + s.R[i]);
        e1 += (m * m - e1) * a;
        e2 += (e1 - e2) * a;
        if (i < at(t0)) continue;
        const double ph = std::fmod((double)i / sr - t0, period) / period;
        const int b = std::min(nb - 1, (int)(ph * nb));
        sum[b] += e2; cnt[b] += 1;
    }
    double hi = 0, lo = 1e300;
    for (int b = 0; b < nb; ++b) { const double v = sum[b] / std::max(1.0, cnt[b]); hi = std::max(hi, v); lo = std::min(lo, v); }
    return 10 * std::log10((hi + 1e-30) / (lo + 1e-30));
}
// render with knob automation: {time s, param, value} applied at the block that contains the time
struct Auto { double t; int k; float v; };
St renderAuto(PluginCore* c, const std::vector<MidiEvent>& evIn, double sec, const std::vector<Auto>& au, double bpm = 120.0, int blk = 64) {
    std::vector<MidiEvent> ev = evIn;
    std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
    St s;
    const size_t n = (size_t)(sec * sr);
    s.L.resize(n); s.R.resize(n);
    std::vector<float> zero(blk, 0.f), l(blk), r(blk);
    size_t ei = 0, ai = 0;
    for (size_t pos = 0; pos < n; pos += blk) {
        const int m = (int)std::min<size_t>(blk, n - pos);
        while (ai < au.size() && at(au[ai].t) < pos + m) { c->setParam(au[ai].k, au[ai].v); ++ai; }
        std::vector<MidiEvent> chunk;
        while (ei < ev.size() && (size_t)ev[ei].offset < pos + m) {
            MidiEvent e = ev[ei++];
            e.offset = (int32_t)((size_t)e.offset < pos ? 0 : (size_t)e.offset - pos);
            chunk.push_back(e);
        }
        Transport t;
        if (bpm > 0) { t.bpm = bpm; t.valid = true; t.playing = true; t.ppq = (double)pos / sr * bpm / 60.0; }
        c->setTransport(t);
        c->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {zero.data(), zero.data()};
        float* outs[2] = {l.data(), r.data()};
        c->process(ins, outs, m);
        c->setMidi(nullptr, 0);
        std::copy(l.begin(), l.begin() + m, s.L.begin() + (long)pos);
        std::copy(r.begin(), r.begin() + m, s.R.begin() + (long)pos);
    }
    return s;
}
// pitch-pattern shift (cents) of the spectrum at t1 relative to t0: cross-correlation of log-frequency
// spectra (10-cent bins, 150 Hz .. 4.8 kHz) over +-500 cents. Shepard tones: the direction of travel.
double specShiftCents(const std::vector<float>& x, double t0, double t1) {
    const int N = 16384, nb = 500;
    dsp::FFT fft; fft.init(N);
    std::vector<dsp::Cf> buf(N);
    auto spec = [&](double t) {
        std::vector<double> mag(N / 2);
        const size_t a = at(t);
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / (N - 1));
            buf[i] = {(float)((a + i < x.size() ? x[a + i] : 0.0f) * w), 0.0f};
        }
        fft.forward(buf.data());
        for (int k = 0; k < N / 2; ++k) mag[k] = std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i);
        std::vector<double> lg(nb);
        double top = -300;
        for (int b = 0; b < nb; ++b) {
            const double hz = 150.0 * std::pow(2.0, b / 120.0), kf = hz * N / sr;
            const int k0 = (int)kf;
            const double fr = kf - k0, v = mag[k0] * (1 - fr) + mag[k0 + 1] * fr;
            lg[b] = 20 * std::log10(v + 1e-12);
            top = std::max(top, lg[b]);
        }
        double mean = 0;
        for (double& v : lg) { v = std::max(v, top - 70.0); mean += v; }
        mean /= nb;
        for (double& v : lg) v -= mean;
        return lg;
    };
    const auto A = spec(t0), B = spec(t1);
    double best = -1e300;
    int bs = 0;
    for (int sft = -50; sft <= 50; ++sft) {
        double cc = 0;
        for (int b = 0; b < nb; ++b) { const int q = b + sft; if (q >= 0 && q < nb) cc += A[b] * B[q]; }
        if (cc > best) { best = cc; bs = sft; }
    }
    return bs * 10.0;
}

// objective checks that each v2 patch does its job in a cue, measured on its demo phrase
// (and, where a property needs a clean signal, on an extra render)
void character(PluginCore* c, Engine* eng, int i, const St& s, const Phrase& ph) {
    const std::string n = patch(i).name;
    auto line = [&](const char* fmt, auto... a) { std::printf("  %-12s char: ", n.c_str()); std::printf(fmt, a...); std::printf("\n"); };
    if (n == "Velvet") {
        const double w = widthAt(s, 1, 5), cen = cenAt(s, 1, 5);
        line("width %.1f dB, centroid %.0f Hz", w, cen);
        TK_CHECK(w > -12.0 && cen > 250 && cen < 1500, "Velvet: not a wide warm pad (width %.1f dB, centroid %.0f Hz)", w, cen);
    } else if (n == "Black Sun") {
        const double cen = cenAt(s, 1, 5), lo = shareAt(s, 20, 250, 1, 5);
        line("centroid %.0f Hz, 20-250 Hz share %.1f dB", cen, lo);
        TK_CHECK(cen < 600 && lo > -6.0, "Black Sun: not dark (centroid %.0f Hz, low share %.1f dB)", cen, lo);
    } else if (n == "Requiem") {
        // same chord with the wheel down and up: EE moves F1 down (270 Hz) and F2 up (2.3 kHz)
        double lo[2], hi[2], mid[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, i);
            std::vector<MidiEvent> ev = chordEvents({48, 55, 60, 64}, 0.0, 3.0);
            ev.push_back(tk::cc(0, 1, e ? 127 : 0));
            auto x = render(c, ev, 3.0);
            lo[e] = bandDb(x, 200, 400, at(1.5), at(3.0)); mid[e] = bandDb(x, 600, 1300, at(1.5), at(3.0)); hi[e] = bandDb(x, 1900, 3500, at(1.5), at(3.0));
        }
        const double m = shareAt(s, 400, 1400, 1.5, 3.0);
        line("400-1.4k share %.1f dB; wheel up (AAH > EE): 200-400 %+.1f, 600-1300 %+.1f, 1.9-3.5k %+.1f dB", m, lo[1] - lo[0], mid[1] - mid[0], hi[1] - hi[0]);
        TK_CHECK(m > -5.0, "Requiem: the 'aah' formant region is weak (%.1f dB)", m);
        TK_CHECK(lo[1] - lo[0] > 3.0 && mid[1] - mid[0] < -3.0 && hi[1] - hi[0] > 0.0, "Requiem: the wheel does not move the vowel toward EE");
    } else if (n == "Seraph") {
        const double cen = cenAt(s, 1.5, 3.5), lo = shareAt(s, 20, 200, 1.5, 3.5);
        line("centroid %.0f Hz, 20-200 Hz share %.1f dB", cen, lo);
        TK_CHECK(cen > 400 && cen < 2500 && lo < -20.0, "Seraph: not an airy high choir (centroid %.0f Hz, low share %.1f dB)", cen, lo);
    } else if (n == "Dark Monks") {
        const double cen = cenAt(s, 1, 3), lo = shareAt(s, 20, 250, 1, 3);
        line("centroid %.0f Hz, 20-250 Hz share %.1f dB", cen, lo);
        TK_CHECK(cen < 900 && lo > -10.0, "Dark Monks: not a low chant (centroid %.0f Hz, low share %.1f dB)", cen, lo);
    } else if (n == "Crescendo") {
        const double l0 = rmsAt(s, 0.2, 0.4), l1 = rmsAt(s, 2.2, 2.6), c0 = cenAt(s, 0.25, 0.45), c1 = cenAt(s, 2.2, 2.6);
        line("level %+.1f dB and centroid x%.2f from 0.3 s to 2.4 s", l1 - l0, c1 / c0);
        TK_CHECK(l1 - l0 > 12.0 && c1 / c0 > 1.3, "Crescendo: no bright swell (%+.1f dB, centroid x%.2f)", l1 - l0, c1 / c0);
    } else if (n == "Tremolo") {
        const double m16 = envMod(s, 1.0, 3.0, 16.0), m11 = envMod(s, 1.0, 3.0, 11.0);
        line("envelope modulation at 16 Hz (1/32) %.2f, at 11 Hz %.2f", m16, m11);
        TK_CHECK(m16 > 0.1 && m16 > 2.0 * m11, "Tremolo: no 1/32 tremolo (16 Hz %.2f, 11 Hz %.2f)", m16, m11);
        // bow-stroke depth as heard under the reverb: >= 6 dB synchronous 1/32 modulation on a held chord
        setPatch(c, i);
        auto x = render(c, chordEvents({50, 57, 62, 65}, 0.0, 6.0), 6.0);
        const double dep = syncDepthDb(x, 2.0, 6.0, 0.0625);
        line("synchronous 1/32 depth %.1f dB (held chord, default knobs)", dep);
        TK_CHECK(dep >= 6.0, "Tremolo: 1/32 bowing only %.1f dB deep", dep);
    } else if (n == "Flautando") {
        const double cen = cenAt(s, 1.5, 3), lo = shareAt(s, 20, 300, 1.5, 3);
        line("centroid %.0f Hz, 20-300 Hz share %.1f dB", cen, lo);
        TK_CHECK(cen > 1200 && lo < -25.0, "Flautando: not high and airy (centroid %.0f Hz, low share %.1f dB)", cen, lo);
    } else if (n == "Shriek") {
        double worstDip = 100, worstAtk = 0;
        for (int k = 1; k < 7; ++k) {
            const double t = 0.5 + 0.25 * k;
            double tp = t;
            const double pk = peak10(s, t, t + 0.06, &tp), tr = min10(s, t + 0.17, t + 0.245);
            worstDip = std::min(worstDip, pk - tr);
            worstAtk = std::max(worstAtk, tp - t);
        }
        const double cen = cenAt(s, 0.5, 2.5);
        line("stab peak-to-gap %.1f dB, peak %.0f ms after the key, centroid %.0f Hz", worstDip, worstAtk * 1000, cen);
        TK_CHECK(worstDip > 6.0 && worstAtk < 0.03 && cen > 1500, "Shriek: stabs are not short, sharp and bright");
    } else if (n == "Braam Stab") {
        const double pre = rmsAt(s, 0.0, 0.45);
        double tp = 0;
        peak10(s, 0.5, 0.7, &tp);
        const double dec = rmsAt(s, 0.5, 0.8) - rmsAt(s, 1.9, 2.2), lo = shareAt(s, 20, 250, 0.5, 1.5);
        line("pre-hit %.0f dB, peak %.0f ms after the key, decays %.1f dB by 1.5 s, 20-250 Hz share %.1f dB", pre, (tp - 0.5) * 1000, dec, lo);
        TK_CHECK(pre < -70.0 && tp - 0.5 < 0.06 && dec > 10.0 && lo > -8.0, "Braam Stab: not a heavy short stab");
        // the strike (first 150 ms, C1+C2 at velocity 120) must be brassy, not a sub thud: at least as bright
        // as the sustained Braam, and the stab must not hit the limiter
        setPatch(c, i);
        auto x = render(c, chordEvents({36, 48}, 0.0, 0.5, 120), 0.6);
        const double sc = cenAt(x, 0.0, 0.15), sm = shareAt(x, 500, 2000, 0.0, 0.15), sp = shareAt(x, 2000, 5000, 0.0, 0.15), spk = peakDb(x);
        line("strike (150 ms, vel 120): centroid %.0f Hz, 500-2k share %.1f dB, 2-5k share %.1f dB, peak %.1f dBFS", sc, sm, sp, spk);
        TK_CHECK(sc >= 240.0 && sm >= -8.0 && sp >= -25.0, "Braam Stab: the strike is a sub thud (centroid %.0f Hz, mid %.1f, presence %.1f dB)", sc, sm, sp);
        TK_CHECK(spk < -1.0, "Braam Stab: the stab hits the limiter (%.2f dBFS)", spk);
    } else if (n == "Braam Rise") {
        const double l0 = rmsAt(s, 0.2, 0.7), l1 = rmsAt(s, 3.4, 3.9), c0 = cenAt(s, 0.2, 0.7), c1 = cenAt(s, 3.4, 3.9);
        line("level %+.1f dB, centroid x%.2f over the 2-bar rise", l1 - l0, c1 / c0);
        TK_CHECK(l1 - l0 > 6.0 && c1 / c0 > 1.5, "Braam Rise: does not build (%+.1f dB, x%.2f)", l1 - l0, c1 / c0);
    } else if (n == "Iron Cluster") {
        // a sustained cluster with grit (250-2k body) and beating (slow envelope roughness 2-12 Hz)
        const double l0 = rmsAt(s, 0.8, 1.6), l1 = rmsAt(s, 1.6, 2.0), m = shareAt(s, 250, 2000, 0.5, 2.0);
        double rough = 0;
        for (double f = 2.0; f <= 12.0; f += 0.5) rough = std::max(rough, envMod(s, 0.5, 2.0, f));
        line("level %+.1f dB from 1.2 to 1.8 s (sustain), 250-2k share %.1f dB, beating (env. modulation 2-12 Hz) %.2f", l1 - l0, m, rough);
        TK_CHECK(std::fabs(l1 - l0) < 3.0 && m > -12.0 && rough > 0.05, "Iron Cluster: not a sustained, gritty, beating cluster");
    } else if (n == "Anvil") {
        double tp = 0;
        peak10(s, 0.0, 0.2, &tp);
        const double dec = rmsAt(s, 0.0, 0.3) - rmsAt(s, 1.5, 1.8), cen = cenAt(s, 0.0, 0.5);
        line("peak %.0f ms after the key, decays %.1f dB by 1.6 s, centroid %.0f Hz", tp * 1000, dec, cen);
        TK_CHECK(tp < 0.03 && dec > 6.0 && cen > 700, "Anvil: not a bright metallic hit");
    } else if (n == "Sub Drop") {
        const double f0 = tk::peakFreq(s.L, at(0.02), at(0.15), sr, 10, 200), f1 = tk::peakFreq(s.L, at(0.5), at(0.15), sr, 10, 200),
                     // (at 1.0 s the drop was at -48 dBFS, under its own reverb: which of the two was found depended on the phases)
                     f2 = tk::peakFreq(s.L, at(0.8), at(0.15), sr, 10, 200), lo = shareAt(s, 20, 120, 0.0, 0.6);
        line("pitch %.1f -> %.1f -> %.1f Hz, 20-120 Hz share %.1f dB", f0, f1, f2, lo);
        TK_CHECK(f1 < f0 && f2 < f1 && f2 < 0.6 * f0 && lo > -6.0, "Sub Drop: does not drop (%.1f %.1f %.1f Hz)", f0, f1, f2);
    } else if (n == "Whoosh") {
        double tp = 0;
        const double pk = peak10(s, 0.0, 2.0, &tp), early = rmsAt(s, 0.1, 0.2), late = rmsAt(s, tp + 0.8, tp + 0.9);
        const double c0 = cenAt(s, 0.3, 0.5), c1 = cenAt(s, tp - 0.1, tp + 0.1), w = widthAt(s, 0.0, 2.0);
        line("peak at %.2f s, %+.1f dB at 0.15 s, %+.1f dB 0.85 s after, centroid x%.2f into the peak, width %.1f dB", tp, early - pk, late - pk, c1 / c0, w);
        TK_CHECK(tp > 0.7 && tp < 1.3 && early - pk < -15.0 && late - pk < -8.0 && c1 / c0 > 1.5 && w > -15.0, "Whoosh: not a moving swell-and-pass");
    } else if (n == "Endless Fall") {
        const double sh = specShiftCents(s.L, 2.0, 3.0);
        line("pitch pattern moves %+.0f cents per second", sh);
        TK_CHECK(sh < -60.0, "Endless Fall: does not fall (%+.0f c/s)", sh);
    } else if (n == "Dread") {
        const double cen = cenAt(s, 3, 4), l0 = rmsAt(s, 3.0, 3.5), l1 = rmsAt(s, 4.0, 4.5);
        line("centroid %.0f Hz, level %+.1f dB from 3.25 to 4.25 s", cen, l1 - l0);
        TK_CHECK(cen < 1200 && std::fabs(l1 - l0) < 4.0, "Dread: not a dark sustained drone");
    } else if (n == "Reactor") {
        const double m2 = envMod(s, 2.0, 4.0, 2.0), m4 = envMod(s, 2.0, 4.0, 4.0), mOff = envMod(s, 2.0, 4.0, 3.3), hiss = shareAt(s, 2500, 4500, 2, 4);
        line("throb modulation 2 Hz %.2f / 4 Hz %.2f (off-grid 3.3 Hz %.2f), 2.5-4.5 kHz hiss share %.1f dB", m2, m4, mOff, hiss);
        TK_CHECK(std::max(m2, m4) > 0.06 && std::max(m2, m4) > 2.0 * mOff && hiss > -28.0, "Reactor: no tempo throb or steam hiss");
        setPatch(c, i);
        auto x = render(c, chordEvents({36, 43}, 0.0, 9.0), 9.0);
        const double dep = syncDepthDb(x, 3.0, 9.0, 0.25);
        line("synchronous 1/8 throb depth %.1f dB (held drone, default knobs)", dep);
        TK_CHECK(dep >= 5.0, "Reactor: 1/8 throb only %.1f dB deep", dep);
    } else if (n == "Bowed Metal") {
        const double l0 = rmsAt(s, 0.1, 0.3), l1 = rmsAt(s, 2.0, 2.5), cen = cenAt(s, 2, 3);
        line("bow-in %+.1f dB (0.2 s -> 2.2 s), centroid %.0f Hz", l1 - l0, cen);
        TK_CHECK(l1 - l0 > 6.0 && cen > 500, "Bowed Metal: no slow bowed onset");
    } else if (n == "Old Tape") {
        double sd[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, i);
            eng->fxBypass = true;
            std::vector<MidiEvent> ev = chordEvents({57}, 0.0, 4.0);
            ev.push_back(tk::cc(0, 1, e ? 127 : 0));
            auto x = render(c, ev, 4.0);
            eng->fxBypass = false;
            std::vector<double> cents;
            for (double t = 0.6; t < 3.6; t += 0.1) cents.push_back(1200 * std::log2(tk::pitchAutocorr(x.L, at(t), at(0.1), sr, 160, 300) / 220.0));
            double m = 0, v = 0;
            for (double q : cents) m += q;
            m /= cents.size();
            for (double q : cents) v += (q - m) * (q - m);
            sd[e] = std::sqrt(v / cents.size());
        }
        const double air = shareAt(s, 8000, 20000, 1, 5);
        line("pitch wow %.1f cents rms, %.1f with the wheel; 8-20 kHz share %.1f dB", sd[0], sd[1], air);
        TK_CHECK(sd[0] > 3.0 && sd[1] > 2.0 * sd[0] && air < -30.0, "Old Tape: no tape wow / too bright");
    } else if (n == "Wind") {
        // gusts: one held key over 12 s (the LFO is slow; one voice, so nothing averages it out)
        setPatch(c, i);
        auto g = render(c, chordEvents({72}, 0.0, 16.0), 16.0);
        std::vector<double> e;
        for (double t = 3.0; t < 15.9; t += 0.1) e.push_back(rmsAt(g, t, t + 0.1));
        double m = 0, v = 0;
        for (double q : e) m += q;
        m /= e.size();
        for (double q : e) v += (q - m) * (q - m);
        const double sd = std::sqrt(v / e.size());
        // a gust is also a timbre move: spread of the centroid (octaves rms) over 0.25 s windows
        std::vector<double> oc;
        for (double t = 3.0; t + 0.25 < 15.9; t += 0.25) oc.push_back(std::log2(cenAt(g, t, t + 0.25)));
        double om = 0, ov = 0;
        for (double q : oc) om += q;
        om /= oc.size();
        for (double q : oc) ov += (q - om) * (q - om);
        const double osd = std::sqrt(ov / oc.size());
        double cen[2];
        for (int e2 = 0; e2 < 2; ++e2) {
            setPatch(c, i);
            auto x = render(c, chordEvents({e2 ? 84 : 36}, 0.0, 4.0), 4.0);
            cen[e2] = cenAt(x, 2.5, 3.5);
        }
        line("gusts %.1f dB rms and %.2f oct rms of centroid; centroid low key %.0f Hz, high key %.0f Hz", sd, osd, cen[0], cen[1]);
        TK_CHECK(sd > 1.0 && osd > 0.2 && cen[1] > 3.0 * cen[0], "Wind: no gusts or no sea/wind contrast");
    } else if (n == "Heartbeat") {
        double worstLub = 100, dubMin = 100, dubMax = -100;
        const double beat = ph.spb;
        for (int k = 2; k < 9; ++k) {
            const double t = k * beat;
            const double lub = peak10(s, t, t + 0.08), dub = peak10(s, t + 0.25 * beat, t + 0.25 * beat + 0.08), tr = min10(s, t + 0.6 * beat, t + 0.97 * beat);
            worstLub = std::min(worstLub, lub - tr);
            dubMin = std::min(dubMin, dub - lub); dubMax = std::max(dubMax, dub - lub);
        }
        const double lo = shareAt(s, 20, 120, 1, 6);
        line("lub over the gap %.1f dB, dub %.1f..%.1f dB under the lub, 20-120 Hz share %.1f dB", worstLub, dubMin, dubMax, lo);
        TK_CHECK(worstLub > 20.0 && dubMin > -12.0 && dubMax < -1.0 && lo > -6.0, "Heartbeat: no lub-dub");
        // the beat onset is a muffled thump: energy above 8 kHz (HP residual peak) >= 45 dB under the peak
        const double tick = std::max(hpResidualDb(s.L, 8000, 0, s.L.size()), hpResidualDb(s.R, 8000, 0, s.R.size())) - peakDb(s);
        line("beat onset: > 8 kHz residual %.1f dB under the peak", -tick);
        TK_CHECK(tick <= -45.0, "Heartbeat: every beat ticks (> 8 kHz only %.1f dB under the peak)", -tick);
    } else if (n == "Night Arp") {
        const int want[8] = {60, 64, 67, 71, 72, 71, 67, 64};
        bool ok = eng->arpCount >= 16;
        for (int k = 0; k < 16 && ok; ++k) ok = eng->arpLog[k] == want[k % 8];
        std::printf("  %-12s char: arp", n.c_str());
        for (int k = 0; k < 16 && k < eng->arpCount; ++k) std::printf(" %d", eng->arpLog[k]);
        std::printf("\n");
        TK_CHECK(ok, "Night Arp: not the 8-step up-down bar figure");
    } else if (n == "Music Box") {
        const double cen = cenAt(s, 0, 6), lo = shareAt(s, 20, 300, 0, 6);
        line("centroid %.0f Hz, 20-300 Hz share %.1f dB", cen, lo);
        TK_CHECK(cen > 1000 && lo < -25.0, "Music Box: not small and bright");
    } else if (n == "Harp Pluck") {
        setPatch(c, i);
        eng->fxBypass = true;
        auto x = render(c, chordEvents({48}, 0.0, 2.0), 2.0);
        eng->fxBypass = false;
        const double c0 = cenAt(x, 0.0, 0.17), c1 = cenAt(x, 1.0, 1.17), d = rmsAt(x, 0.0, 0.17) - rmsAt(x, 1.0, 1.17);
        // the "pling": the 1-4 kHz band dies faster than the body
        const double hb = (bandDb(x, 1000, 4000, 0, at(0.2)) - bandDb(x, 1000, 4000, at(1.0), at(1.2))) - d;
        line("single note: centroid x%.2f darker, %.1f dB quieter after 1 s, 1-4 kHz falls %.1f dB more than the total", c0 / c1, d, hb);
        TK_CHECK(c0 / c1 > 1.05 && hb > 6.0 && d > 8.0, "Harp Pluck: does not pluck");
    } else if (n == "Octave Bass") {
        const double lo = shareAt(s, 20, 100, 0.5, 2.5), def = shareAt(s, 250, 2000, 0.5, 2.5);
        line("20-100 Hz share %.1f dB, 250-2k (small speakers) %.1f dB", lo, def);
        TK_CHECK(lo > -8.0 && def > -30.0, "Octave Bass: no sub or no definition");
    }
}

#include "epoch_fixes.h"
#include "epoch_new.h"
#include "epoch_old.h"
#include "epoch_editor.h"

} // namespace

int main(int argc, char** argv) {
    // usage: Epoch_test [shot.bmp] [--levels] [--demos]   (--levels / --demos: run only that part, for trim baking / listening)
    // The parts are tk::section()s: --list, --only knobs,pitch, --shard 2/8 (see tools/testkit/testkit.h);
    // scripts/test.py Epoch runs them all in parallel.
    // EPOCH_PROBE=<patch name>: render the patch three times (fresh, after another patch, again) and report
    // the first differing sample: renders must not depend on what played before (EPOCH_BYPASS / _NOECHO / _NOREV narrow it down)
    tk::init(argc, argv);
    const char* shot = "Epoch_gui.bmp";
    bool onlyLevels = false, onlyDemos = false;
    for (int a = 1; a < argc; ++a) {
        if (!std::strcmp(argv[a], "--levels")) onlyLevels = true;
        else if (!std::strcmp(argv[a], "--demos")) onlyDemos = true;
        else if (!std::strcmp(argv[a], "--only") || !std::strcmp(argv[a], "--shard")) ++a;   // handled by tk::init
        else if (argv[a][0] != '-') shot = argv[a];
    }
    std::string demoDir = "demos";
    {   // demos go next to the tests folder: build/out/Epoch/demos
        std::string exe = argv[0];
        const size_t sl = exe.find_last_of("/\\");
        if (sl != std::string::npos) demoDir = exe.substr(0, sl) + "/../demos";
    }
    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    Engine* eng = epochEngine(c);
    c->prepare(sr, 512);

    // ================================================================ 0. identity, names, strings
    if (tk::section("identity")) {
    TK_CHECK(c->numParams() == kNumParams, "param count changed (persistent IDs!)");
    TK_CHECK(c->numPrograms() == kNumPatches, "program count");
    TK_CHECK(c->info(pPatch).stepCount == kPatchGrid && kPatchGrid == 1020 && kPatchSteps == 102 && kNumPatches == 64, "patch stepCount");
    TK_CHECK(pluginDescriptor().isInstrument, "isInstrument");
    TK_CHECK(c->tailSamples() > 0, "tailSamples");
        int bad = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            const Patch& p = patch(i);
            TK_CHECK(std::strlen(p.name) <= 12, "patch name too long: %s", p.name);
            TK_CHECK(std::strlen(p.hint) <= 16 && std::strlen(p.mwText) <= 16, "patch text too long: %s", p.name);
            TK_CHECK(!std::strcmp(c->programName(i), p.name), "program name %d", i);
            c->setParam(pPatch, patchToParam(i));
            for (int k = 0; k < kNumParams; ++k) {
                if (k == pPatch) continue;
                TK_CHECK(std::strlen(c->info(k).name) <= 8, "label too long");
                for (int s = 0; s <= 10; ++s) {
                    const float v = c->param(k);
                    c->setParam(k, s / 10.0f);
                    char t[64];
                    c->displayText(k, t, sizeof t);
                    if (std::strlen(t) > 8) { if (bad++ < 5) std::printf("  long value '%s' (patch %s knob %d)\n", t, p.name, k); }
                    c->setParam(k, v);
                }
            }
        }
        TK_CHECK(bad == 0, "%d value strings longer than 8 chars", bad);
        // value text style: "<number> <unit>" with exactly one space, or a plain word ("OFF", "DRY")
        auto styleOk = [](const char* t) {
            const char* q = t;
            if (*q == '+' || *q == '-') ++q;
            const char* n0 = q;
            if (std::tolower((unsigned char)q[0]) == 'i' && std::tolower((unsigned char)q[1]) == 'n' && std::tolower((unsigned char)q[2]) == 'f') q += 3;
            else while (std::isdigit((unsigned char)*q) || *q == '.' || *q == '/') ++q;
            if (q == n0 || (!std::isdigit((unsigned char)n0[0]) && std::tolower((unsigned char)n0[0]) != 'i')) {
                for (const char* w = t; *w; ++w) if (!std::isalpha((unsigned char)*w)) return false;
                return t[0] != 0; // a word
            }
            if (!*q) return true; // bare number
            if (*q != ' ' || !q[1] || q[1] == ' ') return false;
            for (const char* u = q + 1; *u; ++u) if (!std::isalpha((unsigned char)*u) && *u != '%') return false;
            return true;
        };
        int badStyle = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            c->setParam(pPatch, patchToParam(i));
            for (int k = 0; k < kNumParams; ++k)
                for (int s = 0; s <= 100 && k != pPatch; ++s) {
                    char h[64], d[64];
                    c->hostText(k, s / 100.0f, h, sizeof h);
                    const float v = c->param(k);
                    c->setParam(k, s / 100.0f);
                    c->displayText(k, d, sizeof d);
                    c->setParam(k, v);
                    if (!styleOk(h) || !styleOk(d)) { if (badStyle++ < 5) std::printf("  bad style '%s' / '%s' (patch %s knob %d)\n", h, d, patch(i).name, k); }
                }
        }
        TK_CHECK(badStyle == 0, "%d value texts do not match '<number> <unit>' or a word", badStyle);
        // every slot filled, names unique, categories <= 12 chars. The first 52 are contiguous (one submenu each); the
        // patches of 1.1 come after them, because programs never move, and join an existing category
        int nCat = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            const Patch& p = patch(i);
            TK_CHECK(p.name[0] && p.cat[0] && p.hint[0] && p.mwText[0], "patch %d is empty", i + 1);
            TK_CHECK(std::strlen(p.cat) <= 12, "category too long: %s", p.cat);
            for (int j = 0; j < i; ++j) TK_CHECK(std::strcmp(patch(j).name, p.name), "duplicate patch name %s", p.name);
            if (i == 0 || std::strcmp(patch(i - 1).cat, p.cat)) {
                ++nCat;
                if (i < kNumOldPatches) { for (int j = 0; j < i; ++j) TK_CHECK(std::strcmp(patch(j).cat, p.cat), "category %s is split in the selector", p.cat); }
                else {
                    --nCat;
                    bool known = false;
                    for (int j = 0; j < kNumOldPatches; ++j) known = known || !std::strcmp(patch(j).cat, p.cat);
                    TK_CHECK(known, "%s: new category %s", p.name, p.cat);
                }
            }
        }
        TK_CHECK(nCat == 11, "%d categories (want 11)", nCat);
        TK_CHECK(!std::strcmp(patch(0).name, "Horizon"), "the default patch must stay Horizon");
        std::printf("patches: %d in %d categories\n", kNumPatches, nCat);
        // program load writes the stored knob positions
        const int braam = patchByName("Braam");
        c->loadProgram(braam);
        TK_CHECK(std::fabs(c->param(pDrive) - patch(braam).kDrv) < 1e-6f && std::fabs(c->param(pPatch) - patchToParam(braam)) < 1e-6f, "program load");
        // double-click (resetValue) returns a knob to the CURRENT patch's default
        {
            bool ok = true;
            for (int i = 0; i < kNumPatches; ++i) {
                c->loadProgram(i);
                const Patch& p = patch(i);
                for (int k = 0; k < kNumParams; ++k) if (k != pPatch) c->setParam(k, 0.93f);
                const float want[kNumParams] = {0.5f, 0.5f, 0.5f, 0.5f, p.kDrv, p.kSub, p.kShm, p.kEch, 0.5f, 0.75f, -1, 1, p.kAir, p.kWidth, p.kDuck, 0};
                for (int k = 0; k < kNumParams; ++k) ok = ok && (k == pPatch || std::fabs(c->resetValue(k) - want[k]) < 1e-6f);
            }
            TK_CHECK(ok, "resetValue() does not return the current patch's knob defaults");
            TK_CHECK(std::fabs(c->resetValue(pPatch) - c->info(pPatch).defaultValue) < 1e-6f, "resetValue(Patch)");
            c->loadProgram(braam);
        }
        char t[32];
        c->setParam(pDrive, 0.5f); c->displayText(pDrive, t, sizeof t);
        TK_CHECK(!std::strcmp(t, "9.0 DB"), "drive display '%s'", t);
        c->setParam(pSub, 0.0f); c->displayText(pSub, t, sizeof t);
        TK_CHECK(!std::strcmp(t, "OFF"), "sub display '%s'", t);
    }

    // ================================================================ 1. per-patch level + demos of the level chord
    double worstPeak = -100, bestPeak = 100, worstPs = 0;
    int worstPsP = 0;
    const double kTargetLufs = -13.5;
    double loMin = 100, loMax = -100;
    if (std::getenv("EPOCH_PROBE")) {
        const int pi = patchByName(std::getenv("EPOCH_PROBE"));
        if (std::getenv("EPOCH_BYPASS")) eng->fxBypass = true;
        if (std::getenv("EPOCH_NODUCK")) { eng->echoDuck = false; eng->echoMod = false; }
        if (std::getenv("EPOCH_NOECHO")) c->setParam(pEcho, 0.0f);
        St prev;
        for (int rep = 0; rep < 3; ++rep) {
            if (rep == 1) { setPatch(c, patchByName("Velvet")); render(c, chordEvents(levelChord(1), 0.0, 3.0), 5.0); }
            setPatch(c, pi);
            if (std::getenv("EPOCH_NOECHO")) c->setParam(pEcho, 0.0f);
            if (std::getenv("EPOCH_NOREV")) c->setParam(pSpace, 0.0f);
            auto s = render(c, chordEvents(levelChord(pi), 0.0, 3.0), 5.0);
            long first = -1;
            if (rep > 0) for (size_t k = 0; k < s.L.size(); ++k) if (s.L[k] != prev.L[k]) { first = (long)k; break; }
            std::printf("probe %s rep %d: K-mom %.2f peak %.2f, first difference to the previous rep at sample %ld\n", patch(pi).name, rep,
                        kMomentaryMax(s), peakDb(s), first);
            prev = s;
        }
        return 0;
    }
    const int nLevel = onlyDemos ? 0 : kNumPatches;
    // both eras: items 0..63 MODERN, 64..115 the 52 patches of 1.0 with ERA = CLASSIC (their trims were set on this chord)
    if (tk::section("level", kNumPatches + kNumOldPatches)) {
    std::printf("level (held chord, vel 100, default knobs):\n");
    for (int q = 0; q < (nLevel ? kNumPatches + kNumOldPatches : 0); ++q) {
        if (!tk::mine(q)) continue;
        const bool modern = q < kNumPatches;
        const int i = modern ? q : q - kNumPatches;
        setPatch(c, i, modern);
        const auto chord = levelChord(i);
        const double rs = riserSeconds(i);
        const double hold = levelHold(i);
        eng->psPeak();
        auto s = render(c, chordEvents(chord, 0.0, hold), hold + 2.0);
        const double ps = eng->psPeak();
        if (ps > worstPs) { worstPs = ps; worstPsP = i; }
        const double pk = peakDb(s);
        const double lufs = kMomentaryMax(s);
        const size_t a = (size_t)((rs > 0 ? 0.0 : 0.3) * sr), b = (size_t)((rs > 0 ? hold : 2.3) * sr);
        const double rms = rmsDb2(s, a, b);
        // mono compatibility: (L+R)/2 vs RMS(L,R)
        std::vector<float> mono(s.L.size());
        for (size_t k = 0; k < mono.size(); ++k) mono[k] = 0.5f * (s.L[k] + s.R[k]);
        const double monoDb = tk::rmsDb(mono, a, b);
        const double loud = maxWindowDb(s);
        size_t pkAt = 0;
        for (size_t k = 0; k < s.L.size(); ++k)
            if (std::max(std::fabs(s.L[k]), std::fabs(s.R[k])) > std::max(std::fabs(s.L[pkAt]), std::fabs(s.R[pkAt]))) pkAt = k;
        std::printf("  %-12s %c peak %6.1f dBFS @%5.2fs  rms %6.1f  loud300 %6.1f  K-mom %6.1f LUFS  mono %+5.1f dB  PS %5.2f  -> trim %+5.1f (peak room %+4.1f)\n",
                    patch(i).name, modern ? 'M' : 'C', pk, (double)pkAt / sr, rms, loud, lufs, monoDb - rms, ps, patch(i).trimDb + (kTargetLufs - lufs), -1.2 - pk);
        if (!modern) { loMin = std::min(loMin, lufs); loMax = std::max(loMax, lufs); }
        TK_CHECK(finite(s), "%s: non-finite output", patch(i).name);
        // Clockwork in CLASSIC: 1.0 already ran into its limiter on this chord (40 random runs: -1.1 dBFS on average, up to -0.5)
        const double most = !modern && !std::strcmp(patch(i).name, "Clockwork") ? -0.5 : -1.0;
        TK_CHECK(pk >= -18.0 && pk <= most, "%s: peak %.1f dBFS outside -18..%.1f", patch(i).name, pk, most);
        TK_CHECK(monoDb - rms > -3.5, "%s: poor mono compatibility (%.1f dB)", patch(i).name, monoDb - rms);
        worstPeak = std::max(worstPeak, pk);
        bestPeak = std::min(bestPeak, pk);
    }
    std::printf("loudness (CLASSIC): K-weighted momentary max %.1f .. %.1f LUFS; in-loop pitch shifter peak %.2f (%s)\n", loMin, loMax, worstPs,
                patch(worstPsP).name);
    // 1.0 had 4 dB here, on the one sequence of random phases its trims were set with; the next hits of the same build lay
    // up to 3.7 dB apart (Spiccato -15.2 .. -18.9). Strikes have one fixed phase now and the trims of old sessions stay.
    if (!onlyDemos) tk::tallySpread("CLASSIC patch loudness (LUFS)", loMin, loMax, 6.5);
    TK_CHECK(worstPs < 2.0, "shimmer pitch shifter driven to %.2f (%s): its safety clip would colour the tail", worstPs, patch(worstPsP).name);
    }
    // ERA = MODERN is matched on what the play hint asks for (1.0 was 11.4 dB apart there). Wider than the 4 dB above, because no
    // patch may reach the limiter on the chord of the level section either
    if (tk::section("level.play", kNumPatches)) {
        double lo = 100, hi = -100;
        for (int i = 0; i < nLevel; ++i) {
            if (!tk::mine(i)) continue;
            setPatch(c, i);
            const Phrase ph = playPhrase(i);
            auto s = render(c, ph.ev, ph.sec, ph.bpm, 128);
            const double m = kMomentaryMax(s), pk = peakDb(s);
            std::printf("  play phrase %-12s K-mom %6.1f LUFS  peak %5.1f dBFS\n", patch(i).name, m, pk);
            TK_CHECK(pk <= -1.0, "%s: peak %.1f dBFS on its own phrase", patch(i).name, pk);
            lo = std::min(lo, m); hi = std::max(hi, m);
        }
        if (!onlyDemos) tk::tallySpread("patch loudness on the play hint (LUFS)", lo, hi, 5.0);
    }
    if (onlyLevels) return tk::finish("Epoch");
    // 8 notes at velocity 127 must stay under the limiter ceiling
    if (tk::section("ceiling", kNumPatches)) for (int i = 0; i < nLevel; ++i) {
        if (!tk::mine(i)) continue;
        setPatch(c, i);
        std::vector<int> big = {36, 43, 48, 52, 55, 60, 64, 67};
        const double hold = std::min(10.0, std::max(2.5, levelHold(i)));
        auto s = render(c, chordEvents(big, 0.0, hold, 127), hold + 0.5);
        TK_CHECK(peakDb(s) <= -0.45, "%s: 8 notes vel 127 peak %.2f dBFS", patch(i).name, peakDb(s));
    }

    // ================================================================ 1b. HEAT: the band below the crossover stays clean and flat
    if (tk::section("heat")) {
        Heat h;
        h.prepare((float)sr);
        h.setVoicing(120, 5000);
        double worst = 0;
        for (double db : {0.5, 9.0, 36.0})
            for (double fq : {30.0, 40.0, 55.0, 65.0, 80.0, 96.0}) {
                h.reset();
                std::vector<float> x((size_t)sr), y((size_t)sr);
                for (size_t k = 0; k < x.size(); ++k) {
                    x[k] = (float)(0.3 * std::sin(2 * 3.14159265358979 * fq * (double)k / sr));
                    float l = x[k], r = x[k];
                    h.process(l, r, Heat::gainFor((float)db), 1.0f, true);
                    y[k] = l;
                }
                const double d = tk::toneDb(y, (size_t)(0.5 * sr), fq, sr) - tk::toneDb(x, (size_t)(0.5 * sr), fq, sr);
                worst = std::max(worst, std::fabs(d));
                TK_CHECK(std::fabs(d) < 1.0, "HEAT %.1f dB: %.0f Hz fundamental changes %+.2f dB", db, fq, d);
            }
        std::printf("HEAT (xover 120 Hz): worst fundamental change 30-96 Hz at 0.5/9/36 dB drive: %.2f dB\n", worst);
    }

    // ================================================================ 2. demo phrases (one per patch, 120 bpm)
    if (tk::section("demos", kNumPatches)) for (int i = 0; i < kNumPatches; ++i) {
        if (!tk::mine(i)) continue;
        setPatch(c, i);
        Phrase ph = demo(i);
        // render the tail out: up to 8 s extra, cut where it falls below -70 dBFS (1.5 s fade if it never does)
        auto s = render(c, ph.ev, ph.sec + 8.0, ph.bpm);
        character(c, eng, i, s, ph);
        {
            const float thr = (float)std::pow(10.0, -70.0 / 20.0);
            size_t last = 0;
            for (size_t k = 0; k < s.L.size(); ++k) if (std::fabs(s.L[k]) > thr || std::fabs(s.R[k]) > thr) last = k;
            size_t end = std::max((size_t)(ph.sec * sr), std::min(s.L.size(), last + (size_t)(0.2 * sr)));
            const size_t fade = end >= s.L.size() ? (size_t)(1.5 * sr) : (size_t)(0.2 * sr);
            s.L.resize(end); s.R.resize(end);
            for (size_t k = 0; k < fade && k < end; ++k) {
                const float g = (float)k / (float)fade;
                s.L[end - 1 - k] *= g; s.R[end - 1 - k] *= g;
            }
        }
        const double corr = lowCorr(s, 120.0);
        // only meaningful when the patch has real content down there (not just a filter skirt)
        const double lowRel = bandDb(s, 20, 100, 0, s.L.size()) - bandDb(s, 20, 20000, 0, s.L.size());
        char nm[64], path[600];
        std::snprintf(nm, sizeof nm, "%s", patch(i).name);
        for (char* q = nm; *q; ++q) if (*q == ' ' || *q == '/') *q = '_';
        std::snprintf(path, sizeof path, "%s/%02d_%s.wav", demoDir.c_str(), i + 1, nm);
        TK_CHECK(tk::writeWav(path, s.L, s.R, sr), "could not write %s", path);
        TK_CHECK(finite(s) && peakDb(s) <= -0.45, "%s demo: bad output (peak %.2f)", patch(i).name, peakDb(s));
        analyse(patch(i).name, s);
        std::printf("  %-12s %.1f s, L/R correlation below 120 Hz %.3f (20-100 Hz share %.1f dB)\n", "", s.L.size() / sr, corr, lowRel);
        if (lowRel > -20.0) TK_CHECK(corr >= 0.9, "%s demo: low end not mono (correlation %.2f below 120 Hz)", patch(i).name, corr);
    }

    if (onlyDemos) return tk::finish("Epoch");

    // ================================================================ 3. pitch, bend, glide
    eng->soloOscA = true; eng->fxBypass = true; eng->driftOff = true;
    // the engine takes the hooks over while it renders a note: without this one the first patch starts detuned
    render(c, chordEvents({45}, 0.0, 0.05), 0.1);
    if (tk::section("pitch", kNumPatches)) {
        double worst = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            if (!tk::mine(i)) continue;
            // unpitched (OSC A none) and Shepard patches have no single pitch; risers are measured at p = 0
            if (patch(i).a.type == Osc::Shepard || patch(i).a.type == Osc::None) continue;
            for (int note : {33, 45, 69, 81}) {
                setPatch(c, i);
                const bool swell = patch(i).riser == Riser::Swell, oneShot = patch(i).aS <= 0.001f && !swell;
                const double hold = swell ? 2.2 : 1.6;
                auto s = render(c, chordEvents({note}, 0.0, hold), hold);
                const double f0 = 440.0 * std::pow(2.0, (note - 69 + patch(i).a.semi + 0.01 * patch(i).a.cents) / 12.0);
                // one-shots: measure right after the attack; swell: just before its peak
                if (patch(i).arp && patch(i).arpMode == 3) {   // the random arp plays the note in any of its octaves: the first step alone
                    const double f2 = tk::pitchAutocorr(s.L, (size_t)(0.01 * sr), (size_t)(0.1 * sr), sr, 20.0, 2500.0);
                    const double want = f0 * std::pow(2.0, std::round(std::log2(f2 / f0)));
                    const double f1 = tk::peakFreq(s.L, (size_t)(0.01 * sr), (size_t)(0.11 * sr), sr, 0.8 * want, 1.25 * want);
                    const double cents = 1200.0 * std::log2(f1 / want);
                    worst = std::max(worst, std::fabs(cents));
                    TK_CHECK(std::fabs(cents) < 3.0, "%s note %d: pitch %.2f Hz (%+.2f cents off the octave)", patch(i).name, note, f1, cents);
                    continue;
                }
                const double t0 = swell ? 1.3 : (oneShot ? 0.02 : 0.6), len = swell ? 0.6 : (oneShot ? 0.12 : 0.6);
                // a sine chopped by a full-depth gate (Heartbeat) biases the autocorrelation: use the spectral peak
                // (and so does a saw with a period of less than 32 samples)
                const bool chopped = (patch(i).gate && patch(i).gateDepth > 0.9f && patch(i).a.type == Osc::Sine) || f0 > 1500.0;
                // both sides together (a stereo unison leans the sharp saws to one side); three windows, because two unison
                // saws half a period apart read an octave high for a moment: the median decides
                std::vector<float> mono(s.L.size());
                for (size_t k = 0; k < mono.size(); ++k) mono[k] = 0.5f * (s.L[k] + s.R[k]);
                auto pitchAt = [&](double t) {
                    return tk::pitchAutocorr(mono, (size_t)(t * sr), (size_t)(len * sr), sr, 20.0, std::max(2500.0, 1.5 * f0));
                };
                double three[3] = {0, 0, 0};
                if (!chopped) for (int q = 0; q < 3; ++q) three[q] = pitchAt(t0 + (swell || oneShot ? 0.0 : 0.2 * q));
                std::sort(three, three + 3);
                const double f = chopped ? tk::peakFreq(s.L, (size_t)(t0 * sr), (size_t)(len * sr), sr, 0.7 * f0, 1.4 * f0) : three[1];
                const double cents = 1200.0 * std::log2(f / f0);
                worst = std::max(worst, std::fabs(cents));
                TK_CHECK(std::fabs(cents) < 3.0, "%s note %d: pitch %.2f Hz (%+.2f cents)", patch(i).name, note, f, cents);
            }
        }
        std::printf("pitch: worst error %.3f cents over all pitched patches (notes 33/45/69/81)\n", worst);
    }
    if (tk::section("pitch.rates")) {
        for (double fsx : {44100.0, 96000.0}) {
            sr = fsx; c->prepare(sr, 512); setPatch(c, 0);
            auto s = render(c, chordEvents({57}, 0.0, 1.5), 1.5);
            const double f = tk::pitchAutocorr(s.L, (size_t)(0.6 * sr), (size_t)(0.6 * sr), sr);
            const double cents = 1200.0 * std::log2(f / 220.0);
            TK_CHECK(std::fabs(cents) < 3.0, "pitch at %.0f Hz: %+.2f cents", sr, cents);
            std::printf("pitch at %.0f Hz: %+.3f cents\n", sr, cents);
        }
        sr = 48000.0; c->prepare(sr, 512);
    }
    if (tk::section("bend")) {
        // pitch bend: +2 st default (Horizon), and every patch with a wider range
        std::vector<int> bendSet = {0};
        for (int i = 0; i < kNumPatches; ++i) if (patch(i).bend > 2.0f) bendSet.push_back(i);
        for (int i : bendSet) {
            setPatch(c, i);
            std::vector<MidiEvent> ev = chordEvents({45}, 0.0, 1.5);
            ev.push_back(tk::pitchBend(0, 1.0f));
            auto s = render(c, ev, 1.5);
            const double f = tk::pitchAutocorr(s.L, (size_t)(0.7 * sr), (size_t)(0.6 * sr), sr, 20.0, 2500.0);
            const double st = 12.0 * std::log2(f / 110.0) - patch(i).a.semi;
            const double want = patch(i).bend * 8191.0 / 8192.0;
            std::printf("bend %s: %+.3f st (want %+.2f)\n", patch(i).name, st, want);
            TK_CHECK(std::fabs(st - want) < 0.03, "%s bend %.3f st", patch(i).name, st);
        }
    }
    if (tk::section("glide")) {
        // mono legato glide (every mono patch): no retrigger dip (not on gated patches), lands on the target
        for (int sp = 0; sp < kNumPatches; ++sp) {
            if (!patch(sp).mono) continue;
            std::printf("%-12s ", patch(sp).name);
            setPatch(c, sp);
            std::vector<MidiEvent> ev = {tk::noteOn(0, 40), tk::noteOn((int)(0.8 * sr), 52), tk::noteOff((int)(0.9 * sr), 40),
                                         tk::noteOff((int)(1.6 * sr), 52)};
            auto s = render(c, ev, 1.7);
            const double f = tk::pitchAutocorr(s.L, (size_t)(1.1 * sr), (size_t)(0.4 * sr), sr);
            const double cents = 1200.0 * std::log2(f / (440.0 * std::pow(2.0, (52 - 69 + patch(sp).a.semi) / 12.0)));
            // 48.5 ms windows = 4 periods of the first note (saw RMS does not depend on pitch)
            const double before = tk::rmsDb(s.L, (size_t)(0.7 * sr), (size_t)(0.7485 * sr));
            double minW = 0;
            for (double t = 0.75; t < 1.0; t += 0.01) minW = std::min(minW, tk::rmsDb(s.L, (size_t)(t * sr), (size_t)((t + 0.0485) * sr)) - before);
            std::printf("glide: lands %+.2f cents, worst legato level dip %.2f dB\n", cents, minW);
            TK_CHECK(std::fabs(cents) < 3.0, "%s glide target %+.2f cents", patch(sp).name, cents);
            TK_CHECK(patch(sp).gate || minW > -1.0, "%s legato dip %.2f dB", patch(sp).name, minW);
            // the glide takes time: 0..25 ms after the legato note the average pitch is still below the target
            const double fm = tk::pitchAutocorr(s.L, (size_t)(0.800 * sr), (size_t)(0.025 * sr), sr, 50, 400 * std::pow(2.0, patch(sp).a.semi / 12.0));
            const double stm = 12.0 * std::log2(fm / 82.407) - patch(sp).a.semi;
            std::printf("%-12s glide: first 25 ms average %.2f st (target 12)\n", "", stm);
            TK_CHECK(stm > 3.0 && stm < 11.8, "%s glide mid-point %.2f st", patch(sp).name, stm);
        }
    }
    eng->soloOscA = false; eng->fxBypass = false; eng->driftOff = false;
    render(c, chordEvents({45}, 0.0, 0.05), 0.1);      // as above: or the next patch starts without its detune

    // ================================================================ 4. clicks: note on/off/steal, patch change, gate, arp
    eng->testPatches = true;
    auto prepTest = [&](int tp) {
        c->setParam(pPatch, patchToParam(tp));
        neutralTestKnobs(c);
        c->setParam(pVolume, 0.2f);
        c->reset();
    };
    if (tk::section("clicks.notes")) {
        // random notes with 13+ voice steals
        prepTest(TP_SINE);
        std::mt19937 rng(1234);
        std::vector<MidiEvent> ev;
        std::vector<int> held;
        int maxHeld = 0;
        for (int k = 0; k < 600; ++k) {
            const int t = (int)(0.1 * sr) + k * (int)(0.03 * sr) + (int)(rng() % 200);
            if (held.size() < 16 && (rng() % 3 != 0 || held.empty())) {
                int n = 48 + (int)(rng() % 36);
                ev.push_back(tk::noteOn(t, n, 40 + (int)(rng() % 87)));
                held.push_back(n);
            } else {
                const size_t j = rng() % held.size();
                ev.push_back(tk::noteOff(t, held[j]));
                held.erase(held.begin() + (long)j);
            }
            maxHeld = std::max(maxHeld, (int)held.size());
        }
        for (int n : held) ev.push_back(tk::noteOff((int)(19 * sr), n));
        auto s = render(c, ev, 20.0);
        const double res = std::max(hpResidualDb(s.L, 8000, 0, s.L.size()), hpResidualDb(s.R, 8000, 0, s.R.size()));
        std::printf("clicks: random notes (max %d held, steals): HP residual %.1f dBFS, peak %.1f dBFS\n", maxHeld, res, peakDb(s));
        TK_CHECK(res < -60.0, "note on/off/steal clicks: residual %.1f dBFS", res);
        TK_CHECK(finite(s), "random notes finite");

        // tk::maxStep: a sine voice may never step more than its own slope (2 pi f / fs * amplitude)
        {
            prepTest(TP_SINE);
            std::vector<MidiEvent> e1 = {tk::noteOn((int)(0.1 * sr), 69), tk::noteOff((int)(0.5 * sr), 69), tk::noteOn((int)(0.52 * sr), 69, 60),
                                         tk::noteOff((int)(0.9 * sr), 69)};
            auto s1 = render(c, e1, 1.2);
            const double bound = 2 * 3.14159265 * 440.0 / sr * tk::peakAbs(s1.L);
            const double st = tk::maxStep(s1.L);
            std::printf("clicks: single voice on/off/retrigger: maxStep %.5f (sine slope bound %.5f)\n", st, bound);
            TK_CHECK(st <= 1.1 * bound, "single voice click: maxStep %.5f > %.5f", st, bound);
            // 13 notes into 12 voices: the steal fades the old note in 4 ms
            prepTest(TP_SINE);
            std::vector<MidiEvent> e2;
            double sumSlope = 0;
            for (int k = 0; k < 13; ++k) {
                e2.push_back(tk::noteOn((int)((0.1 + 0.05 * k) * sr), 60 + k));
                e2.push_back(tk::noteOff((int)(1.6 * sr), 60 + k));
                sumSlope += 2 * 3.14159265 * 440.0 * std::pow(2.0, (60 + k - 69) / 12.0) / sr;
            }
            auto s2 = render(c, e2, 2.0);
            const double vAmp = tk::peakAbs(s1.L);   // one voice at velocity 100 (velDb 0 -> same for every voice)
            const double st2 = tk::maxStep(s2.L), b2 = sumSlope * vAmp;
            std::printf("clicks: 13-note steal: maxStep %.5f (sum of slopes %.5f)\n", st2, b2);
            TK_CHECK(st2 <= b2, "steal click: maxStep %.5f > %.5f", st2, b2);
        }

    }
    if (tk::section("clicks.steal")) {
        // stealing 4 / 8 / 12 releasing voices in one event block (long release): every steal fades
        for (int nSteal : {4, 8, 12}) {
            double resN[2];
            for (int pass = 0; pass < 2; ++pass) {   // pass 0: reference (voices already silent), 1: steal
                prepTest(TP_SINE);
                c->setParam(pRelease, 1.0f);
                c->setParam(pVolume, 0.35f);
                c->reset();
                std::vector<MidiEvent> e3;
                for (int k = 0; k < 12; ++k) { e3.push_back(tk::noteOn((int)(0.1 * sr), 48 + 2 * k)); e3.push_back(tk::noteOff((int)(1.0 * sr), 48 + 2 * k)); }
                const double t1 = pass ? 1.05 : 3.5;
                for (int k = 0; k < nSteal; ++k) { e3.push_back(tk::noteOn((int)(t1 * sr), 49 + 2 * k)); e3.push_back(tk::noteOff((int)((t1 + 0.5) * sr), 49 + 2 * k)); }
                auto s3 = render(c, e3, t1 + 0.3);
                const size_t a = (size_t)((t1 - 0.01) * sr), b = (size_t)((t1 + 0.1) * sr);
                resN[pass] = std::max(hpResidualDb(s3.L, 8000, a, b), hpResidualDb(s3.R, 8000, a, b));
            }
            std::printf("clicks: steal %2d releasing voices at once: HP residual %.1f dBFS (clean onset %.1f)\n", nSteal, resN[1], resN[0]);
            TK_CHECK(resN[1] < std::max(-60.0, resN[0] + 10.0), "steal of %d voices clicks: %.1f dBFS", nSteal, resN[1]);
        }

    }
    if (tk::section("clicks.patch")) {
        // patch change while notes are held (sine -> sine-echo patch -> sine)
        prepTest(TP_SINE);
        std::vector<int> pcTimes = {(int)(0.7 * sr), (int)(1.4 * sr), (int)(2.1 * sr)};
        std::vector<float> L, R;
        {
            std::vector<MidiEvent> e2 = chordEvents({57, 64, 69}, 0.05, 2.8);
            const int blk = 256;
            std::vector<float> zero(blk, 0.f), l(blk), r(blk);
            std::sort(e2.begin(), e2.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
            size_t ei = 0;
            int nextPc = 0, which = 0;
            for (int pos = 0; pos < (int)(3.2 * sr); pos += blk) {
                if (nextPc < 3 && pos >= pcTimes[nextPc]) { which ^= 1; c->setParam(pPatch, patchToParam(which ? TP_SINE_ECHO : TP_SINE)); ++nextPc; }
                std::vector<MidiEvent> chunk;
                while (ei < e2.size() && e2[ei].offset < pos + blk) { MidiEvent m = e2[ei++]; m.offset = std::max(0, m.offset - pos); chunk.push_back(m); }
                Transport t; c->setTransport(t);
                c->setMidi(chunk.data(), (int)chunk.size());
                const float* ins[2] = {zero.data(), zero.data()};
                float* outs[2] = {l.data(), r.data()};
                c->process(ins, outs, blk);
                L.insert(L.end(), l.begin(), l.end()); R.insert(R.end(), r.begin(), r.end());
            }
        }
        const double resPc = std::max(hpResidualDb(L, 8000, 0, L.size()), hpResidualDb(R, 8000, 0, R.size()));
        const double holdLvl = tk::rmsDb(L, (size_t)(2.3 * sr), (size_t)(2.6 * sr));
        std::printf("clicks: patch change with held chord: HP residual %.1f dBFS (held notes resume at %.1f dB)\n", resPc, holdLvl);
        TK_CHECK(resPc < -60.0, "patch-change click: residual %.1f dBFS", resPc);
        TK_CHECK(holdLvl > -40.0, "held notes did not resume after the patch change");

    }
    if (tk::section("clicks.steps")) {
        // gate + arp: per-step residual
        for (int tp : {TP_SINE_GATE, TP_SINE_ARP}) {
            prepTest(tp);
            auto g = render(c, chordEvents({57, 60, 64}, 0.0, 4.0), 4.3, 120.0);
            const double r2 = hpResidualDb(g.L, 8000, 0, g.L.size());
            std::printf("clicks: %s steps: HP residual %.1f dBFS, rms %.1f dB\n", tp == TP_SINE_GATE ? "gate" : "arp", r2, tk::rmsDb(g.L, 0, g.L.size()));
            TK_CHECK(r2 < -50.0, "gate/arp step clicks: %.1f dBFS", r2);
        }

    }
    if (tk::section("sync")) {
        // ================================================================ 5. tempo sync
        for (double bpm : {120.0, 97.0, 174.0}) {
            prepTest(TP_SINE_GATE);
            eng->gateTrigCount = 0;
            render(c, chordEvents({60}, 0.0, 3.0), 3.0, bpm);
            const double sps = 60.0 / bpm / 4.0 * sr;
            int bad = 0;
            for (int k = 1; k < eng->gateTrigCount; ++k) {
                const double want = std::ceil(k * sps - 1e-6);
                if (std::fabs(eng->gateTrigLog[k] - want) > 1.0) { if (bad++ < 3) std::printf("  onset %d at %d, want %.0f\n", k, eng->gateTrigLog[k], want); }
            }
            std::printf("gate sync %.0f bpm: %d onsets, %d off-grid\n", bpm, eng->gateTrigCount, bad);
            TK_CHECK(eng->gateTrigCount >= 20 && bad == 0, "gate sync at %.0f bpm", bpm);
        }
        {   // stopped transport: free-runs at 120 from the first note
            prepTest(TP_SINE_GATE);
            eng->gateTrigCount = 0;
            const int t0 = 12345;
            render(c, {tk::noteOn(t0, 60), tk::noteOff(t0 + (int)(1.5 * sr), 60)}, 2.0, 0.0);
            int bad = 0;
            for (int k = 0; k < eng->gateTrigCount && k < 10; ++k) if (std::abs(eng->gateTrigLog[k] - (t0 + k * 6000)) > 1) ++bad;
            TK_CHECK(eng->gateTrigCount >= 10 && bad == 0, "free-running gate (%d onsets, %d bad)", eng->gateTrigCount, bad);
        }
        {   // 1/8D echo at 120 bpm = 375 ms
            prepTest(TP_SINE_ECHO);
            c->setParam(pEcho, 0.5f);
            eng->echoMod = false; eng->echoDuck = false;
            auto s2 = render(c, {tk::noteOn((int)(0.5 * sr), 69), tk::noteOff((int)(0.53 * sr), 69)}, 1.5, 120.0);
            eng->echoMod = true; eng->echoDuck = true;
            // mid signal (L+R): the bass mono-maker phase-shifts the side of the ping-pong taps
            auto env = [&](size_t a, size_t b) { size_t best = a; float m = 0; for (size_t k = a; k < b; ++k) { const float v = std::fabs(s2.L[k] + s2.R[k]); if (v > m) { m = v; best = k; } } return std::pair<size_t, float>(best, m); };
            auto d = env((size_t)(0.5 * sr), (size_t)(0.7 * sr));
            auto e1 = env((size_t)(0.8 * sr), (size_t)(1.1 * sr));
            const double ms = ((double)e1.first - (double)d.first) / sr * 1000.0;
            std::printf("echo 1/8D at 120 bpm: first tap %.2f ms (level %.1f dB)\n", ms, 20 * std::log10(e1.second / d.second));
            TK_CHECK(std::fabs(ms - 375.0) < 0.5, "echo time %.2f ms", ms);
        }
        {   // slow tempo: 1/8D at 15 bpm = 3 s does not fit the 2.6 s line -> halves to 1.5 s (stays on the grid)
            prepTest(TP_SINE_ECHO);
            c->setParam(pEcho, 0.5f);
            eng->echoMod = false; eng->echoDuck = false;
            auto s2 = render(c, {tk::noteOn((int)(0.5 * sr), 69), tk::noteOff((int)(0.53 * sr), 69)}, 2.6, 15.0);
            eng->echoMod = true; eng->echoDuck = true;
            auto env = [&](size_t a, size_t b) { size_t best = a; float m = 0; for (size_t k = a; k < b; ++k) { const float v = std::fabs(s2.L[k] + s2.R[k]); if (v > m) { m = v; best = k; } } return std::pair<size_t, float>(best, m); };
            auto d = env((size_t)(0.5 * sr), (size_t)(0.7 * sr));
            auto e1 = env((size_t)(1.8 * sr), (size_t)(2.3 * sr));
            const double ms = ((double)e1.first - (double)d.first) / sr * 1000.0;
            std::printf("echo 1/8D at 15 bpm (3 s > line): first tap %.2f ms (want 1500, half the synced time)\n", ms);
            TK_CHECK(std::fabs(ms - 1500.0) < 1.0, "slow-tempo echo time %.2f ms", ms);
        }
    }
    if (tk::section("arp")) {
        {   // arp order for a held chord
            prepTest(TP_SINE_ARP);
            eng->arpCount = 0;
            render(c, chordEvents({55, 48, 52}, 0.0, 2.2), 2.4, 120.0);
            const int want[8] = {48, 52, 55, 60, 64, 67, 48, 52};
            bool ok = eng->arpCount >= 8;
            for (int k = 0; k < 8 && ok; ++k) ok = eng->arpLog[k] == want[k];
            std::printf("arp: %d steps, first:", eng->arpCount);
            for (int k = 0; k < 8 && k < eng->arpCount; ++k) std::printf(" %d", eng->arpLog[k]);
            std::printf("\n");
            TK_CHECK(ok, "arp order");
        }
        {   // E1 arp modes: hold C-E-G-B-C' (1 octave)
            auto arpRun = [&](int tp) {
                prepTest(tp);
                eng->arpCount = 0;
                render(c, chordEvents({60, 64, 67, 71, 72}, 0.0, 6.0), 6.0, 120.0);
            };
            auto show = [&](const char* nm) {
                std::printf("arp %s:", nm);
                for (int k = 0; k < 12 && k < eng->arpCount; ++k) std::printf(" %d", eng->arpLog[k]);
                std::printf("\n");
            };
            arpRun(TP_ARP_UPDOWN);
            show("up-down");
            const int ud[10] = {60, 64, 67, 71, 72, 71, 67, 64, 60, 64};
            bool ok = eng->arpCount >= 40;
            for (int k = 0; k < 40 && ok; ++k) ok = eng->arpLog[k] == ud[k % 8];
            TK_CHECK(ok, "arp up-down order (period 8, end notes not repeated)");
            arpRun(TP_ARP_DOWN);
            show("down");
            const int dn[5] = {72, 71, 67, 64, 60};
            ok = eng->arpCount >= 40;
            for (int k = 0; k < 40 && ok; ++k) ok = eng->arpLog[k] == dn[k % 5];
            TK_CHECK(ok, "arp down order");
            arpRun(TP_ARP_RANDOM);
            show("random");
            int seen[128] = {}, repeats = 0, outside = 0;
            for (int k = 0; k < eng->arpCount; ++k) {
                const int nt = eng->arpLog[k];
                if (nt != 60 && nt != 64 && nt != 67 && nt != 71 && nt != 72) ++outside;
                else ++seen[nt];
                if (k > 0 && nt == eng->arpLog[k - 1]) ++repeats;
            }
            TK_CHECK(eng->arpCount >= 40 && repeats == 0 && outside == 0 && seen[60] && seen[64] && seen[67] && seen[71] && seen[72],
                     "arp random: %d steps, %d repeats, %d outside the chord", eng->arpCount, repeats, outside);
            // the same seed after reset(): a render is repeatable
            int first[8];
            for (int k = 0; k < 8; ++k) first[k] = eng->arpLog[k];
            arpRun(TP_ARP_RANDOM);
            bool same = true;
            for (int k = 0; k < 8; ++k) same = same && first[k] == eng->arpLog[k];
            TK_CHECK(same, "arp random is not repeatable after reset()");
        }
    }
    if (tk::section("lfo-formant")) {
        {   // E3 formant shift: x1.22 moves the formant spectrum up by the same factor (note C1, dense harmonics)
            double cen[2];
            for (int e = 0; e < 2; ++e) {
                prepTest(e ? TP_FMT_HI : TP_FMT);
                c->setParam(pVolume, 0.75f);
                auto s = render(c, chordEvents({36}, 0.0, 1.5), 1.5);
                const size_t a = (size_t)(0.4 * sr), b = (size_t)(1.4 * sr);
                // centroid of the 400 Hz - 4 kHz region (the three formants)
                const int N = 16384;
                dsp::FFT fft; fft.init(N);
                std::vector<dsp::Cf> buf(N);
                for (int k = 0; k < N; ++k) buf[k] = {a + k < b ? s.L[a + k] : 0.0f, 0.0f};
                fft.forward(buf.data());
                double num = 0, den = 0;
                for (int k = 1; k < N / 2; ++k) {
                    const double hz = k * sr / N;
                    if (hz < 400 || hz > 4000) continue;
                    const double pw = (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
                    num += pw * hz; den += pw;
                }
                cen[e] = num / (den + 1e-30);
            }
            std::printf("formant shift x1.22: formant centroid %.0f -> %.0f Hz (x%.3f)\n", cen[0], cen[1], cen[1] / cen[0]);
            TK_CHECK(cen[1] / cen[0] > 1.12 && cen[1] / cen[0] < 1.32, "formant shift x%.3f (want ~1.22)", cen[1] / cen[0]);
        }
        {   // E4 inverted LFO pitch on OSC B: A (220 Hz) and B (440 Hz) move in opposite directions by the same cents
            prepTest(TP_LFO_INV);
            c->setParam(pVolume, 0.75f);
            auto s = render(c, chordEvents({57}, 0.0, 1.2), 1.2);
            const double fa = tk::peakFreq(s.L, (size_t)(0.3 * sr), (size_t)(0.8 * sr), sr, 180, 270);
            const double fb = tk::peakFreq(s.L, (size_t)(0.3 * sr), (size_t)(0.8 * sr), sr, 360, 540);
            const double da = 1200 * std::log2(fa / 220.0), db = 1200 * std::log2(fb / 440.0);
            std::printf("LFO pitch, OSC B inverted: A %+.1f cents, B %+.1f cents (depth 20)\n", da, db);
            TK_CHECK(std::fabs(std::fabs(da) - 20.0) < 2.0 && std::fabs(da + db) < 2.0, "inverted LFO pitch: A %+.1f, B %+.1f cents", da, db);
        }

    }
    if (tk::section("pedal")) {
        // ================================================================ 6. sustain pedal, all notes off, reset
        {
            prepTest(TP_SINE);
            std::vector<MidiEvent> e3 = {tk::noteOn(0, 60), tk::cc((int)(0.1 * sr), 64, 127), tk::noteOff((int)(0.2 * sr), 60),
                                         tk::cc((int)(1.0 * sr), 64, 0)};
            auto s3 = render(c, e3, 1.5);
            const double heldDb = tk::rmsDb(s3.L, (size_t)(0.7 * sr), (size_t)(0.9 * sr));
            const double after = 20 * std::log10(tk::peakAbs(s3.L, (size_t)(1.2 * sr)) + 1e-12);
            TK_CHECK(heldDb > -40.0 && after < -90.0, "sustain pedal: held %.1f dB, after pedal-up %.1f dB", heldDb, after);
            prepTest(TP_SINE);
            std::vector<MidiEvent> e4 = chordEvents({60, 64, 67}, 0.0, 5.0);
            e4.push_back(tk::cc((int)(0.5 * sr), 123, 0));
            auto s4 = render(c, e4, 1.0);
            TK_CHECK(20 * std::log10(tk::peakAbs(s4.L, (size_t)(0.6 * sr)) + 1e-12) < -90.0, "all notes off");
            prepTest(TP_SINE);
            render(c, {tk::noteOn(0, 60)}, 0.3);
            c->reset();
            auto s5 = render(c, {}, 0.5);
            TK_CHECK(tk::peakAbs(s5.L) == 0.0, "voice survived reset()");
        }
    }
    eng->testPatches = false;
    if (tk::section("cc120")) {   // CC120 All Sound Off also stops the reverb / echo tails
        for (const char* nm : {"Cathedral", "Glass Veil", "Throat"}) {
            setPatch(c, patchByName(nm));
            c->setParam(pSpace, 1.0f); c->setParam(pEcho, 0.8f);
            std::vector<MidiEvent> e5 = chordEvents({48, 55, 60, 64}, 0.0, 5.0);
            e5.push_back(tk::cc((int)(2.0 * sr), 120, 0));
            auto s5 = render(c, e5, 2.6);
            const double before = rmsDb2(s5, (size_t)(1.5 * sr), (size_t)(2.0 * sr));
            const double after = rmsDb2(s5, (size_t)(2.05 * sr), (size_t)(2.6 * sr));
            std::printf("CC120 on %s: %.1f dB before, %.1f dB 50-600 ms after\n", nm, before, after);
            TK_CHECK(after < -60.0, "%s: CC120 leaves %.1f dB of tail", nm, after);
        }
        // a note held only by the sustain pedal keeps sounding across a Patch automation step
        setPatch(c, 0);
        std::vector<MidiEvent> e6 = {tk::noteOn(0, 60), tk::cc((int)(0.1 * sr), 64, 127), tk::noteOff((int)(0.3 * sr), 60)};
        auto a6 = render(c, e6, 1.5);
        c->setParam(pPatch, patchToParam(1));
        auto b6 = render(c, {}, 1.0);
        const double lv = rmsDb2(b6, (size_t)(0.5 * sr), (size_t)(1.0 * sr));
        std::printf("pedal across a patch change: %.1f dB before, %.1f dB after\n", rmsDb2(a6, (size_t)(1.0 * sr), (size_t)(1.5 * sr)), lv);
        TK_CHECK(lv > -45.0 && eng->currentPatch() == 1, "pedalled note dropped on a patch change (%.1f dB)", lv);
        render(c, {tk::cc(0, 64, 0)}, 6.0);
        TK_CHECK(eng->voicesActive.load() == 0, "pedal-up after the patch change leaves a stuck note");
    }
    if (tk::section("shepard")) {   // E2: Endless Fall falls as cleanly as Endless Rise rises (no click when a partial hands over)
        const char* nm[2] = {"Endless Rise", "Endless Fall"};
        double res[2], sh[2];
        for (int e = 0; e < 2; ++e) {
            setPatch(c, patchByName(nm[e]));
            eng->fxBypass = true;
            std::vector<MidiEvent> ev = chordEvents({60}, 0.0, 9.0);
            ev.push_back(tk::cc(0, 1, 127));   // mod wheel = 4x speed: one octave per 2 s, 3+ hand-overs
            auto s = render(c, ev, 9.0);
            eng->fxBypass = false;
            res[e] = std::max(hpResidualDb(s.L, 12000, at(2.5), at(8.5)), hpResidualDb(s.R, 12000, at(2.5), at(8.5)));
            sh[e] = 2.0 * specShiftCents(s.L, 4.0, 4.5);
            std::printf("%s: pattern moves %+.0f cents/s (want %+.0f), HP>12k residual %.1f dBFS\n", nm[e], sh[e], e ? -600.0 : 600.0, res[e]);
        }
        TK_CHECK(sh[0] > 400 && sh[1] < -400, "Shepard direction: rise %+.0f, fall %+.0f cents/s", sh[0], sh[1]);
        TK_CHECK(res[1] < std::max(-70.0, res[0] + 6.0), "Endless Fall hand-over clicks: %.1f dBFS (rise %.1f)", res[1], res[0]);
    }

    // ================================================================ 7. every knob audibly changes every patch
    if (tk::section("knobs", kNumPatches * 10)) {
        double worst = 1e9;
        int worstP = 0, worstK = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            const auto chord = levelChord(i);
            const bool riser = patch(i).riser != Riser::None;
            const double hold = riser ? 3.5 : 2.0, len = hold + 2.0;
            for (int k = 0; k < 10; ++k) {
                if (!tk::mine(i * 10 + k)) continue;
                Features f[2];
                for (int e = 0; e < 2; ++e) {
                    setPatch(c, i);
                    c->setParam(k, (float)e);
                    if (k == pVolume) c->setParam(k, e ? 0.9f : 0.5f);
                    f[e] = features(render(c, chordEvents(chord, 0.0, hold), len));
                }
                const double d = featureDist(f[0], f[1]);
                if (d < worst) { worst = d; worstP = i; worstK = k; }
                TK_CHECK(d >= 1.0, "%s: knob %s barely changes the sound (%.2f dB)", patch(i).name, c->info(k).name, d);
            }
        }
        std::printf("knobs: smallest 0-vs-1 difference %.2f dB (%s / %s)\n", worst, patch(worstP).name, c->info(worstK).name);
    }
    if (tk::section("modwheel", kNumPatches)) {
        // the mod wheel audibly changes every patch
        double worstMw = 1e9;
        int worstMwP = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            if (!tk::mine(i)) continue;
            const auto chord = levelChord(i);
            const bool riser = patch(i).riser != Riser::None;
            const double hold = riser ? 3.5 : 2.0, len = hold + 2.0;
            Features fm[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, i);
                std::vector<MidiEvent> ev = chordEvents(chord, 0.0, hold);
                ev.push_back(tk::cc(0, 1, e ? 127 : 0));
                fm[e] = features(render(c, ev, len));
            }
            const double d = featureDist(fm[0], fm[1]);
            if (d < worstMw) { worstMw = d; worstMwP = i; }
            TK_CHECK(d >= 1.0, "%s: the mod wheel barely changes the sound (%.2f dB)", patch(i).name, d);
        }
        std::printf("mod wheel: smallest 0-vs-127 difference %.2f dB (%s)\n", worstMw, patch(worstMwP).name);
    }
    if (tk::section("tone.level", kNumPatches)) {
        // TONE should not act as a volume knob
        double worstTone = 0;
        int worstToneP = 0;
        for (int i = 0; i < kNumPatches; ++i) {
            if (!tk::mine(i)) continue;
            const auto chord = levelChord(i);
            const double hold = patch(i).riser != Riser::None ? 3.5 : 2.5;
            double lv[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, i);
                c->setParam(pTone, (float)e);
                auto s = render(c, chordEvents(chord, 0.0, hold), hold);
                lv[e] = rmsDb2(s, (size_t)(0.2 * sr), s.L.size());
            }
            const double d = lv[1] - lv[0];
            std::printf("  TONE 0->1 %-12s %+5.1f dB\n", patch(i).name, d);
            if (std::fabs(d) > std::fabs(worstTone)) { worstTone = d; worstToneP = i; }
            TK_CHECK(std::fabs(d) < 4.0, "%s: TONE 0->1 changes the level %+.1f dB", patch(i).name, d);
        }
        std::printf("TONE 0->1 level change: worst %+.1f dB (%s)\n", worstTone, patch(worstToneP).name);
    }
    if (tk::section("velocity", 11)) {
        int item = 0;
        // velocity -> brightness on the patches that promise it (1.5-6 kHz vs 60-400 Hz, note 48)
        for (const char* nm : {"Neon Rain", "Felt Ghost", "Braam", "Titan Brass", "Clockwork", "Shriek", "Braam Stab", "Music Box", "Harp Pluck", "Neon Bass", "Future Lead"}) {
            if (!tk::mine(item++)) continue;
            const int pi = patchByName(nm);
            double prevB = -1e9;
            bool up = true;
            std::printf("velocity brightness %-11s:", nm);
            for (int vel : {30, 64, 100, 127}) {
                setPatch(c, pi);
                auto s = render(c, chordEvents({48}, 0.0, 1.2, vel), 1.2);
                const size_t a = (size_t)(0.05 * sr), b = (size_t)(1.2 * sr);
                const double br = bandDb(s, 1500, 6000, a, b) - bandDb(s, 60, 400, a, b);
                std::printf(" %6.1f", br);
                if (br < prevB + 0.3) up = false;
                prevB = br;
            }
            std::printf(" dB\n");
            TK_CHECK(up, "%s: brightness does not rise with velocity", nm);
        }
    }
    if (tk::section("drive", 8)) {
        int item = 0;
        // DRIVE: more drive = more bite, never quieter or duller (also the Braam mod wheel HEAT)
        for (const char* nm : {"Braam", "Leviathan", "Gallop", "Sub Pressure", "Braam Stab", "Iron Cluster", "Reactor", "Octave Bass"}) {
            if (!tk::mine(item++)) continue;
            const int pi = patchByName(nm);
            double ref = 0, pm = -1e9, ph = -1e9;
            std::printf("DRIVE %-12s:", nm);
            for (float x : {0.5f, 0.75f, 1.0f}) {
                setPatch(c, pi);
                c->setParam(pDrive, x);
                auto s = render(c, chordEvents(levelChord(pi), 0.0, 3.0), 3.0);
                const size_t a = (size_t)(0.3 * sr), b = (size_t)(3.0 * sr);
                const double rms = rmsDb2(s, a, b), bm = bandDb(s, 250, 1000, a, b), bh = bandDb(s, 1000, 5000, a, b);
                if (x == 0.5f) ref = rms;
                std::printf("  %.2f: rms %+.1f mid %+.1f hi %+.1f", x, rms, bm, bh);
                TK_CHECK(std::fabs(rms - ref) <= 2.0, "%s DRIVE %.2f: level %+.1f dB vs 0.5", nm, x, rms - ref);
                TK_CHECK(bm >= pm - 2.0 && bh >= ph + 1.0, "%s DRIVE %.2f: duller (mid %+.1f, hi %+.1f dB)", nm, x, bm - pm, bh - ph);
                pm = bm; ph = bh;
            }
            std::printf("\n");
        }
    }
    if (tk::section("macros")) {
        {
            const int pi = patchByName("Braam");
            double v[2][3];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, pi);
                std::vector<MidiEvent> ev = chordEvents(levelChord(pi), 0.0, 3.0);
                ev.push_back(tk::cc(0, 1, e ? 127 : 0));
                auto s = render(c, ev, 3.0);
                const size_t a = (size_t)(0.3 * sr), b = (size_t)(3.0 * sr);
                v[e][0] = rmsDb2(s, a, b); v[e][1] = bandDb(s, 250, 1000, a, b); v[e][2] = bandDb(s, 1000, 5000, a, b);
            }
            std::printf("Braam mod wheel 0->127: rms %+.1f, 250-1k %+.1f, 1-5k %+.1f dB\n", v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2]);
            TK_CHECK(v[1][2] - v[0][2] > 1.0 && v[1][1] - v[0][1] > -1.0, "Braam mod wheel 'HEAT + BITE' does not add bite");
        }
        double prev = 0; bool mono = true;
        for (int st = 0; st <= 4; ++st) {
            setPatch(c, 0);
            c->setParam(pTone, st / 4.0f);
            auto s = render(c, chordEvents({48, 55, 60}, 0.0, 2.5), 2.5);
            const double cen = centroid(s, (size_t)(1.0 * sr), (size_t)(2.5 * sr));
            if (cen <= prev) mono = false;
            prev = cen;
        }
        TK_CHECK(mono, "TONE centroid not monotonic");
        {
            double lv[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, 0);
                c->setParam(pSub, (float)e);
                auto s = render(c, chordEvents({48}, 0.0, 2.5), 2.5);
                std::vector<float> seg(s.L.begin() + (long)(1.5 * sr), s.L.end());
                lv[e] = tk::toneDb(seg, 0, 65.406, sr);
            }
            std::printf("SUB 0->1 at f0/2: %+.1f dB\n", lv[1] - lv[0]);
            TK_CHECK(lv[1] - lv[0] >= 12.0, "SUB adds %.1f dB", lv[1] - lv[0]);
        }
        {   // SHIMMER: octave energy (4 f0 + 8 f0 bands, +12/+24 st over the tone) in the tail rises (Felt Ghost: near-sine tail)
            int fg = 0;
            for (int i = 0; i < kNumPatches; ++i) if (!std::strcmp(patch(i).name, "Felt Ghost")) fg = i;
            double rel[2];
            for (int e = 0; e < 2; ++e) {
                setPatch(c, fg);
                c->setParam(pShimmer, (float)e);
                c->setParam(pEcho, 0.0f);
                auto s = render(c, chordEvents({60}, 0.0, 1.5), 6.0);
                const size_t a = (size_t)(3.0 * sr), b = (size_t)(5.5 * sr);
                const double f0 = 261.63;
                rel[e] = 10 * std::log10(bandEnergy(s.L, a, b, 4 * f0) + bandEnergy(s.L, a, b, 8 * f0));
            }
            std::printf("SHIMMER 0->1: tail energy at 4 f0 + 8 f0 %+.1f dB\n", rel[1] - rel[0]);
            TK_CHECK(rel[1] - rel[0] >= 6.0, "SHIMMER octave change %.1f dB", rel[1] - rel[0]);
        }
    }

    // ================================================================ 8. reverb / shimmer stability
    if (tk::section("verb")) {
        setPatch(c, patchByName("Dust Cloud"));
        c->setParam(pShimmer, 1.0f);
        c->setParam(pSpace, 1.0f);
        auto s = render(c, chordEvents({48, 55, 60, 64, 67}, 0.0, 10.0, 127), 70.0, 120.0, 1024);
        const double last = 20 * std::log10(tk::peakAbs(s.L, (size_t)(69 * sr)) + 1e-12);
        std::printf("shimmer/space max: peak %.1f dBFS, after 60 s silence %.1f dBFS\n", peakDb(s), last);
        TK_CHECK(finite(s) && peakDb(s) <= -0.45, "shimmer stability: peak %.2f", peakDb(s));
        TK_CHECK(last < -80.0, "shimmer tail does not decay (%.1f dBFS)", last);
    }

    // ================================================================ 8b. risers: ATTACK moved mid-riser changes the speed, not the position
    // ATTACK 0.5 -> 0.3 (one zone: half the length) at 40 % of the riser. Before the fix the position jumped
    // from 40 % to 80 % (Swell: +18 dB at once); now the riser only speeds up from where it is, so 20 ms
    // later it is within a few % of the unchanged render (Swell: < 1 dB) and nothing clicks
    if (tk::section("risers", 6)) {
        int item = 0;
        for (const char* nm : {"Whoosh", "Fury Swell", "Braam Rise", "Rise Up", "Downfall", "Sub Drop"}) {
            if (!tk::mine(item++)) continue;
            const int pi = patchByName(nm);
            const double len = patch(pi).riserBars * 2.0, tc = 0.4 * len;
            double lv[2], res[2];
            for (int pass = 0; pass < 2; ++pass) {
                setPatch(c, pi);
                std::vector<Auto> au;
                if (pass) au.push_back({tc, pAttack, 0.3f});
                auto x = renderAuto(c, chordEvents({48, 55}, 0.0, len + 1.0), tc + 0.2, au);
                lv[pass] = rmsAt(x, tc + 0.015, tc + 0.03);
                res[pass] = std::max(hpResidualDb(x.L, 8000, at(tc - 0.005), at(tc + 0.05)), hpResidualDb(x.R, 8000, at(tc - 0.005), at(tc + 0.05)));
            }
            std::printf("riser %-10s ATTACK 0.5 -> 0.3 at %.1f s: level 20 ms later %+.2f dB vs unchanged, HP residual %.1f dBFS (unchanged %.1f)\n", nm, tc,
                        lv[1] - lv[0], res[1], res[0]);
            TK_CHECK(std::fabs(lv[1] - lv[0]) < 1.5, "%s: moving ATTACK mid-riser jumps the level (%+.2f dB)", nm, lv[1] - lv[0]);
            TK_CHECK(res[1] <= std::max(res[0] + 6.0, -90.0), "%s: moving ATTACK mid-riser clicks (%.1f vs %.1f dBFS)", nm, res[1], res[0]);
        }
    }

    // ================================================================ 8c. reverb modulation keeps running (4 min at 192 kHz)
    if (tk::section("verb.long")) {
        ShimmerVerb rv;
        const float f = 192000.0f;
        rv.prepare(f);
        rv.setDecay(6.0f);
        float l = 0, r = 0;
        const long long n = (long long)(240.0 * f);
        for (long long k = 0; k < n; ++k) rv.process(0.0f, 0.0f, l, r);
        const float p0 = rv.modPhase(0);
        for (int k = 0; k < 19200; ++k) rv.process(0.0f, 0.0f, l, r);
        double adv = rv.modPhase(0) - p0;
        if (adv < 0) adv += 1.0;
        const double want = 0.31 * 0.1;   // line 0 at 0.31 Hz over 0.1 s
        std::printf("reverb modulation after 240 s at 192 kHz: advances %.5f cycles in 0.1 s (want %.5f)\n", adv, want);
        TK_CHECK(std::fabs(adv - want) < 0.1 * want, "reverb modulation stalls after a long run (%.5f vs %.5f)", adv, want);
    }

    // ================================================================ 8d. patch switches with held chords on real patches (new engine blocks)
    if (tk::section("switch")) {
        const int seq[5] = {patchByName("Requiem"), patchByName("Night Arp"), patchByName("Endless Fall"), patchByName("Heartbeat"), patchByName("Requiem")};
        setPatch(c, seq[0]);
        std::vector<float> L, R;
        const double seg = 1.5;
        std::vector<MidiEvent> e2 = chordEvents({48, 55, 60, 64}, 0.05, 5 * seg - 0.2);
        std::sort(e2.begin(), e2.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
        const int blk = 256;
        std::vector<float> zero(blk, 0.f), l(blk), r(blk);
        size_t ei = 0;
        int cur = 0;
        for (int pos = 0; pos < (int)(5 * seg * sr); pos += blk) {
            const int want = std::min(4, (int)((double)pos / sr / seg));
            if (want != cur) { cur = want; c->setParam(pPatch, patchToParam(seq[cur])); }
            std::vector<MidiEvent> chunk;
            while (ei < e2.size() && e2[ei].offset < pos + blk) { MidiEvent m = e2[ei++]; m.offset = std::max(0, m.offset - pos); chunk.push_back(m); }
            Transport t; t.bpm = 120; t.valid = true; t.playing = true; t.ppq = (double)pos / sr * 2.0;
            c->setTransport(t);
            c->setMidi(chunk.data(), (int)chunk.size());
            const float* ins[2] = {zero.data(), zero.data()};
            float* outs[2] = {l.data(), r.data()};
            c->process(ins, outs, blk);
            c->setMidi(nullptr, 0);
            L.insert(L.end(), l.begin(), l.end()); R.insert(R.end(), r.begin(), r.end());
        }
        auto res = [&](double t0, double t1) { return std::max(hpResidualDb(L, 8000, at(t0), at(t1)), hpResidualDb(R, 8000, at(t0), at(t1))); };
        for (int k = 1; k < 5; ++k) {
            const double t = k * seg;
            const double sw = res(t - 0.005, t + 0.04), base = std::max(res(t - 0.6, t - 0.05), res(t + 0.15, t + 0.9));
            std::printf("patch switch %s -> %s with held chord: HP residual %.1f dBFS (around it %.1f)\n", patch(seq[k - 1]).name, patch(seq[k]).name, sw, base);
            TK_CHECK(sw <= std::max(-60.0, base + 6.0), "patch switch %s -> %s clicks (%.1f dBFS)", patch(seq[k - 1]).name, patch(seq[k]).name, sw);
        }
        TK_CHECK(tk::allFinite(L) && tk::allFinite(R), "patch switch render finite");
        setPatch(c, 0);
    }

    // ================================================================ 8e. patch-switch time spike at 192 kHz / 64-sample blocks
    if (tk::section("cpu.switch", 1, tk::Exclusive)) {
        const double fsx = 192000.0;
        const int blk = 64;
        std::unique_ptr<PluginCore> c2(createPluginCore());
        c2->prepare(fsx, blk);
        std::vector<float> zero(blk, 0.f), l(blk), r(blk);
        const float* ins[2] = {zero.data(), zero.data()};
        float* outs[2] = {l.data(), r.data()};
        std::vector<MidiEvent> on;
        for (int nn : {48, 55, 60, 64}) on.push_back(tk::noteOn(0, nn, 100));
        c2->setMidi(on.data(), (int)on.size());
        c2->process(ins, outs, blk);
        c2->setMidi(nullptr, 0);
        Engine* e2 = epochEngine(c2.get());
        std::vector<double> sw, other;   // block times (us): the block that applies the new patch / all others
        for (int k = 0; k < 2 * kNumPatches; ++k) {
            c2->setParam(pPatch, patchToParam((k * 7 + 3) % kNumPatches));
            for (int b = 0; b < 300; ++b) {   // 100 ms: the 8 ms fade-out, the switch, the fade-in
                const int before = e2->patchShown.load();
                const tk::CpuTimer timer;   // this thread's own time: other programs do not count
                c2->process(ins, outs, blk);
                const double us = 1e6 * timer.seconds();
                (e2->patchShown.load() != before ? sw : other).push_back(us);
            }
        }
        std::sort(sw.begin(), sw.end());
        std::sort(other.begin(), other.end());
        const double budget = 1e6 * blk / fsx;
        auto pct = [](const std::vector<double>& v, double q) { return v.empty() ? 0.0 : v[std::min(v.size() - 1, (size_t)(q * (double)v.size()))]; };
        // the 90th percentile of the switch blocks (OS scheduling jitter hits single blocks of any kind)
        std::printf("patch switch at 192 kHz / 64 (%d switches): switch block median %.0f us, p90 %.0f us, worst %.0f us; other blocks median %.1f us, "
                    "p99.9 %.0f us (budget %.0f us)\n", (int)sw.size(), pct(sw, 0.5), pct(sw, 0.9), sw.empty() ? 0.0 : sw.back(), pct(other, 0.5),
                    pct(other, 0.999), budget);
        TK_CHECK(sw.size() >= (size_t)kNumPatches, "patch switches not seen (%d)", (int)sw.size());
        TK_CHECK(pct(sw, 0.9) < 0.5 * budget, "patch switch block takes %.0f us of a %.0f us budget", pct(sw, 0.9), budget);
    }

    // ================================================================ 9. stress: random automation + MIDI, 3 rates, 3 block sizes
    if (tk::section("stress", 11)) {
        int item = 0;
        for (double fsx : {44100.0, 48000.0, 96000.0, 192000.0}) {
            for (int blk : {1, 64, 4096}) {
                if (fsx > 100000.0 && blk == 1) continue;   // 192 kHz: 64 and 4096
                if (!tk::mine(item++)) continue;
                std::mt19937 rng(777u + (unsigned)item);    // each item has its own sequence: the result does not depend on the shard
                sr = fsx;
                std::unique_ptr<PluginCore> c2(createPluginCore());
                c2->prepare(sr, blk);
                const double secs = blk == 1 ? 1.5 : 6.0;
                float worst = 0;
                bool fin = true;
                std::vector<int> on;
                for (double t = 0; t < secs; t += 0.25) {
                    for (int k = 0; k < kNumParams; ++k) if (rng() % 3 == 0) c2->setParam(k, (float)(rng() % 1000) / 999.0f);
                    std::vector<MidiEvent> ev;
                    for (int k = 0; k < 12; ++k) {
                        const int off = (int)(rng() % (unsigned)(0.25 * sr));
                        const int r = (int)(rng() % 10);
                        if (r < 4) { const int n = 24 + (int)(rng() % 80); ev.push_back(tk::noteOn(off, n, 1 + (int)(rng() % 127))); on.push_back(n); }
                        else if (r < 7 && !on.empty()) { const size_t j = rng() % on.size(); ev.push_back(tk::noteOff(off, on[j])); on.erase(on.begin() + (long)j); }
                        else if (r == 7) ev.push_back(tk::cc(off, 64, (rng() & 1) ? 127 : 0));
                        else if (r == 8) ev.push_back(tk::cc(off, 1, (int)(rng() % 128)));
                        else ev.push_back(tk::pitchBend(off, (float)((int)(rng() % 2001) - 1000) / 1000.0f));
                    }
                    std::vector<float> R;
                    const double bpm = 60.0 + (double)(rng() % 120);
                    auto L = tk::runSynth(c2.get(), ev, (size_t)(0.25 * sr), blk, &R, (rng() % 4) ? bpm : 0.0, sr);
                    fin = fin && tk::allFinite(L) && tk::allFinite(R);
                    worst = std::max(worst, (float)std::max(tk::peakAbs(L), tk::peakAbs(R)));
                }
                std::vector<MidiEvent> off = {tk::cc(0, 64, 0), tk::cc(0, 123, 0)};
                std::vector<float> R;
                // All Notes Off releases (RELEASE can be 30 s, reverb 24 s); All Sound Off two seconds later ends the tails
                tk::runSynth(c2.get(), off, (size_t)(2.0 * sr), 4096, &R, 0.0, sr);
                off = {tk::cc(0, 120, 0)};
                tk::runSynth(c2.get(), off, (size_t)(60.0 * sr), 4096, &R, 0.0, sr);
                auto L = tk::runSynth(c2.get(), {}, (size_t)(0.5 * sr), blk == 1 ? 64 : blk, &R, 0.0, sr);
                const bool zero = tk::peakAbs(L) == 0.0 && tk::peakAbs(R) == 0.0;
                std::printf("stress %5.0f Hz block %4d: finite %s, peak %.3f, exact silence after 60 s: %s\n", sr, blk, fin ? "yes" : "NO", worst,
                            zero ? "yes" : "NO");
                TK_CHECK(fin && worst <= 1.0f, "stress at %.0f/%d: finite %d peak %.3f", sr, blk, (int)fin, worst);
                TK_CHECK(zero, "no exact silence after release at %.0f/%d (%.3g)", sr, blk, tk::peakAbs(L));
            }
        }
        sr = 48000.0;
        c->prepare(sr, 512);
    }

    fixChecks(c, eng);
    newChecks(c, eng);
    oldChecks(c);

    // ================================================================ 10. state round-trip
    if (tk::section("state")) {
        c->loadProgram(12);
        c->setParam(pTone, 0.33f); c->setParam(pSpace, 0.81f); c->setParam(pDrive, 0.12f);
        auto st = c->saveState();
        std::unique_ptr<PluginCore> c2(createPluginCore());
        TK_CHECK(c2->loadState(st.data(), st.size()), "loadState failed");
        bool same = c2->currentProgram() == 12;
        for (int k = 0; k < c->numParams(); ++k) same = same && std::fabs(c->param(k) - c2->param(k)) < 1e-7f;
        TK_CHECK(same, "state round-trip");
        c2->loadProgram(1);
        TK_CHECK(std::fabs(c2->param(pShimmer) - patch(1).kShm) < 1e-6f && std::fabs(c2->param(pTone) - 0.5f) < 1e-6f, "program defaults");
    }

    // ================================================================ 10b. value text style: "<number> <unit>" or a word
    if (tk::section("valuetext")) {
        std::unique_ptr<PluginCore> vc(createPluginCore());
        auto styled = [](const char* t) {
            const char* s = t;
            if (!*s) return false;
            if (!(std::isdigit((unsigned char)*s) || *s == '+' || *s == '-' || *s == '.')) return std::strstr(t, "  ") == nullptr; // a word
            if (*s == '+' || *s == '-') ++s;
            if (std::strncmp(s, "inf", 3) == 0) s += 3;
            else {
                if (!std::isdigit((unsigned char)*s)) return false;
                while (std::isdigit((unsigned char)*s) || *s == '.' || *s == '/') ++s;
            }
            if (!*s) return true; // bare number (param without unit)
            if (*s != ' ' || s[1] == ' ' || !s[1]) return false;
            for (++s; *s; ++s) if (!(std::isalpha((unsigned char)*s) || *s == '%')) return false;
            return true;
        };
        int bad = 0;
        for (int pi = 0; pi < kNumPatches; ++pi) {
            vc->loadProgram(pi);
            for (int k = 0; k < vc->numParams(); ++k)
                for (int s = 0; s <= 200; ++s) {
                    char t[64];
                    vc->hostText(k, s / 200.0f, t, sizeof t);
                    if (!styled(t) && bad++ < 10) std::printf("bad value text: param %d patch %d \"%s\"\n", k, pi, t);
                }
        }
        TK_CHECK(bad == 0, "%d value texts break the \"<number> <unit>\" style", bad);
    }

    // ================================================================ 11. CPU (8 voices held, 48 kHz, 256 blocks)
    if (tk::section("cpu", 1, tk::Exclusive)) {
        double worst = 0, sum = 0;
        int wp = 0;
        std::printf("CPU (8 voices held):");
        for (int i = 0; i < kNumPatches; ++i) {
            setPatch(c, i);
            const double pct = tk::benchSynth(c, sr, 2.0, {36, 43, 48, 52, 55, 60, 64, 67});
            std::printf("%s %s %.2f%%", i % 4 == 0 ? "\n " : "", patch(i).name, pct);
            sum += pct;
            if (pct > worst) { worst = pct; wp = i; }
            TK_CHECK(pct < 8.0, "%s CPU %.2f%% over budget", patch(i).name, pct);
        }
        std::printf("\nCPU average %.2f%%, worst: %s %.2f%% (budget 8%%)\n", sum / kNumPatches, patch(wp).name, worst);
        setPatch(c, wp);
        std::vector<int> twelve = {36, 40, 43, 48, 52, 55, 60, 64, 67, 72, 76, 79};
        const double p12 = tk::benchSynth(c, sr, 2.0, twelve);
        std::printf("CPU 12 voices on %s: %.2f%%\n", patch(wp).name, p12);
        TK_CHECK(p12 < 8.0, "12 voices on %s: CPU %.2f%% over budget", patch(wp).name, p12);
    }

    editorChecks();

    // ================================================================ 12. GUI screenshot
    if (tk::section("gui")) {
        setPatch(c, patchByName("Iron Cluster"));
        render(c, chordEvents({36, 37, 48}, 0.0, 2.0), 1.2);
        TK_CHECK(tk::screenshot(c, shot), "screenshot failed");
        // hovered knob without tooltip: active label + readout (Attack on a riser patch shows bars)
        std::string base = shot;
        const size_t dot = base.rfind('.');
        if (dot != std::string::npos) base = base.substr(0, dot);
        setPatch(c, patchByName("Braam Rise"));
        render(c, chordEvents({36, 48}, 0.0, 2.0), 1.0);
        TK_CHECK(tk::screenshot(c, (base + "_active.bmp").c_str(), 206, 141, false), "active screenshot failed");
        // TONE hero tooltip, and the patch-name tooltip (carries the play hint, e.g. "C1+C2 HOLD 2S")
        setPatch(c, patchByName("Braam"));
        TK_CHECK(tk::screenshot(c, (base + "_tooltip.bmp").c_str(), 50, 160), "tooltip screenshot failed");
        TK_CHECK(tk::screenshot(c, (base + "_preset_tooltip.bmp").c_str(), 270, 30), "preset tooltip screenshot failed");
        // KnobGeom allows six letters on a small knob. RELEASE and SHIMMER have seven: 42 px, still inside the 47 px of the
        // value field and well inside the 51 px column. Everything else must be clean.
        std::unique_ptr<gui::Editor> ed(c->createEditor());
        int longLabels = 0;
        for (const auto& k : ed->knobs()) {
            const std::string label = c->info(k.param).name;
            if ((int)label.size() <= gui::knobGeom(k.size).maxLabel) continue;
            TK_CHECK(label == "Release" || label == "Shimmer", "label %s is longer than the shared limit", label.c_str());
            ++longLabels;
        }
        const int found = tk::checkKnobLayout(c);
        TK_CHECK(longLabels == 2 && found == longLabels, "%d knob layout problems, want only the %d long labels", found, longLabels);
        for (const auto& k : ed->knobs())
            TK_CHECK(gui::Canvas::textW(c->info(k.param).name) <= gui::knobGeom(k.size).lcdW, "label of param %d is wider than its knob", k.param);
        TK_CHECK(tk::knobsWithoutHelp(c) == 0, "%d params without help text", tk::knobsWithoutHelp(c));
    }

    return tk::finish("Epoch");
}
