// Plastikeys tests. Links the core directly.
//   Plastikeys_test.exe                 full suite (writes out/demos/Plastikeys/*.wav + the GUI screenshot)
//   Plastikeys_test.exe -v              full suite, verbose (per-patch levels, knob/mod-wheel table, aliasing)
//   Plastikeys_test.exe --analyze [-v]  sound analysis only: levels, envelopes, centroids, demo renders
//   Plastikeys_test.exe --probe <patch> [<param> <value>]... [fx 0|1]   one patch: peaks, centroids, pitch
//   Plastikeys_test.exe --osc <wave> [Hz]   PD oscillator brightness vs DCW;  --shot  screenshot only
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "testkit.h"
#include "dsp/fft.h"
#include "checks.h"
#include "gui/pixel_gui.h"
#include "plastikeys_engine.h"
#include "plastikeys_editor.h"
#include "old_sound.h"

pk::Engine* plastikeysEngine(PluginCore* c);

namespace {

using Vec = std::vector<float>;
const double kFs = 48000.0;
enum { pBright, pSweep, pAttack, pDecay, pRelease, pDetune, pChorus, pCrunch, pSpace, pVolume, pPatch, pPatchMap,
       pBite, pSpeaker, pOctave, pTouch, pResponse, kNumParams };
const char* kKnob[10] = {"BRIGHT", "SWEEP", "ATTACK", "DECAY", "RELEASE", "DETUNE", "CHORUS", "CRUNCH", "SPACE", "VOLUME"};

std::string gOutDir = ".";
bool gVerbose = false;

struct Synth {
    std::unique_ptr<PluginCore> core;
    pk::Engine* eng;
    explicit Synth(double fs = kFs, int block = 512) : core(createPluginCore()) {
        eng = plastikeysEngine(core.get());
        core->prepare(fs, block);
    }
    void patch(int p) {      // as chosen from the list: RESPONSE FULL
        core->loadProgram(p);
        core->reset();
    }
    void classic(int p) {    // as version 1.1 loaded it: every knob at the centre, RESPONSE CLASSIC
        core->loadProgram(p);
        for (int k = 0; k < 10; ++k) core->setParam(k, 0.5f);
        core->setParam(pBite, 0.0f);
        core->setParam(pSpeaker, 0.0f);
        core->setParam(pResponse, 0.0f);
        core->reset();
    }
    void item(int it);
};

int N() { return pk::numPatches(); }
constexpr int kOldPatches = 24;      // the patches of version 1.1
// Most per-patch checks run on every patch as it is now, then on the 24 old ones in CLASSIC.
int items() { return N() + kOldPatches; }
int patchOf(int it) { return it < N() ? it : it - N(); }
void Synth::item(int it) { if (it < N()) patch(it); else classic(it - N()); }
const pk::PatchDef& P(int i) { return pk::patch(i); }
// Fretless (v1.1) sits in the appended CITY POP group but is a bass in every respect
bool isBass(int p) { return std::strcmp(P(p).cat, "BASS") == 0 || std::strcmp(P(p).name, "Fretless") == 0 || P(p).lowMono; }
bool isLead(int p) { return std::strcmp(P(p).cat, "LEAD") == 0 || (!isBass(p) && P(p).vmode != pk::VMode::Poly); }
// metallic by design: no single pitch to measure
bool inharmonic(int p) {
    for (const char* n : {"Ring Bass", "PD Bell", "Toy Piano", "Glass Rain"}) if (!std::strcmp(P(p).name, n)) return true;
    return false;
}
// silent after a quarter of a second: nothing left to measure later in a held note
bool shortStab(int p) { return !std::strcmp(P(p).name, "Mute Stab"); }
bool isMono(int p) { return P(p).vmode != pk::VMode::Poly; }

// the test chord / note for a patch
std::vector<int> testNotes(int p) {
    if (isBass(p)) return {36};
    if (isLead(p)) return {60};
    return {48, 52, 55};
}

std::vector<MidiEvent> hold(const std::vector<int>& notes, size_t on, size_t off, int vel = 100) {
    std::vector<MidiEvent> e;
    for (int n : notes) e.push_back(tk::noteOn((int)on, n, vel));
    if (off > on) for (int n : notes) e.push_back(tk::noteOff((int)off, n));
    return e;
}

// render with a per-block hook (param changes, transport tricks)
Vec renderHook(PluginCore* core, std::vector<MidiEvent> events, size_t len, int block, Vec* right, double bpm,
               const std::function<void(size_t, Transport&)>& hook, double fs = kFs) {
    std::stable_sort(events.begin(), events.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
    Vec L(len), R(len), zero(block, 0.f), l(block), r(block);
    std::vector<MidiEvent> chunk;
    size_t e = 0;
    for (size_t p = 0; p < len; p += block) {
        const int n = (int)std::min<size_t>(block, len - p);
        chunk.clear();
        while (e < events.size() && (size_t)events[e].offset < p + n) {
            MidiEvent m = events[e++];
            m.offset = (int32_t)((size_t)m.offset < p ? 0 : (size_t)m.offset - p);
            chunk.push_back(m);
        }
        Transport t;
        if (bpm > 0) { t.bpm = bpm; t.valid = true; t.playing = true; t.ppq = (double)p / fs * bpm / 60.0; }
        if (hook) hook(p, t);
        core->setTransport(t);
        core->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {zero.data(), zero.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, n);
        core->setMidi(nullptr, 0);
        std::memcpy(L.data() + p, l.data(), n * sizeof(float));
        std::memcpy(R.data() + p, r.data(), n * sizeof(float));
    }
    if (right) *right = R;
    return L;
}

Vec render(PluginCore* core, const std::vector<MidiEvent>& ev, size_t len, Vec* right = nullptr, int block = 128, double bpm = 0) {
    return tk::runSynth(core, ev, len, block, right, bpm, kFs);
}

double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }
double rms(const Vec& x, size_t a, size_t b) {
    b = std::min(b, x.size());
    double s = 0;
    for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return b > a ? std::sqrt(s / (double)(b - a)) : 0.0;
}
double loudestRms(const Vec& x, size_t win) {
    double best = 0;
    for (size_t a = 0; a + win <= x.size(); a += win / 10) best = std::max(best, rms(x, a, a + win));
    return best;
}
double peak2(const Vec& a, const Vec& b) { return std::max(tk::peakAbs(a), tk::peakAbs(b)); }
// 4x "true peak" (linear interpolation is enough for a sanity bound)
double truePeak(const Vec& x) {
    double pk = 0;
    for (size_t i = 0; i + 1 < x.size(); ++i)
        for (int k = 0; k < 4; ++k) pk = std::max(pk, std::fabs(x[i] + (x[i + 1] - x[i]) * k * 0.25));
    return pk;
}
double maxStep2(const Vec& L, const Vec& R, size_t a, size_t b) { return std::max(tk::maxStep(L, a, b), tk::maxStep(R, a, b)); }

// ---------------------------------------------------------------- spectra
std::vector<double> magSpec(const float* x, size_t len, int nfft) {
    dsp::FFT fft;
    fft.init(nfft);
    std::vector<dsp::Cf> buf(nfft, dsp::Cf{0.f, 0.f});
    const size_t n = std::min<size_t>(len, (size_t)nfft);
    static std::vector<double> win;      // the window of the last length (most calls use the same one)
    static double wsum = 0;
    if (win.size() != n) {
        win.resize(n);
        wsum = 0;
        for (size_t i = 0; i < n; ++i) {
            const double t = 2.0 * 3.14159265358979 * (double)i / (double)(n - 1);
            win[i] = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
            wsum += win[i];
        }
    }
    for (size_t i = 0; i < n; ++i) buf[i].r = (float)(x[i] * win[i]);
    fft.forward(buf.data());
    std::vector<double> m(nfft / 2);
    for (int k = 0; k < nfft / 2; ++k) m[k] = 2.0 * std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i) / wsum;
    return m;
}
double centroid(const Vec& x, size_t a, size_t len, double fs = kFs) {
    if (a + len > x.size()) len = x.size() - a;
    int nfft = 1;
    while ((size_t)nfft < len) nfft <<= 1;
    auto m = magSpec(x.data() + a, len, nfft);
    double s = 0, w = 0;
    for (size_t k = 1; k < m.size(); ++k) { const double f = k * fs / nfft; if (f > 20000) break; s += f * m[k] * m[k]; w += m[k] * m[k]; }
    return w > 0 ? s / w : 0;
}

// amplitude-weighted centroid (less dominated by the strongest partial than the power centroid)
double centroidAmp(const Vec& x, size_t a, size_t len, double fs = kFs) {
    if (a + len > x.size()) len = x.size() - a;
    int nfft = 1;
    while ((size_t)nfft < len) nfft <<= 1;
    auto m = magSpec(x.data() + a, len, nfft);
    double s = 0, w = 0;
    for (size_t k = 1; k < m.size(); ++k) { const double f = k * fs / nfft; if (f > 20000) break; s += f * m[k]; w += m[k]; }
    return w > 0 ? s / w : 0;
}
// energy above fsplit relative to the total (dB)
double hfShare(const Vec& x, size_t a, size_t len, double fsplit, double fs = kFs) {
    if (a + len > x.size()) len = x.size() - a;
    int nfft = 1;
    while ((size_t)nfft < len) nfft <<= 1;
    auto m = magSpec(x.data() + a, len, nfft);
    double hi = 0, tot = 1e-30;
    for (size_t k = 1; k < m.size(); ++k) { const double f = k * fs / nfft; tot += m[k] * m[k]; if (f >= fsplit) hi += m[k] * m[k]; }
    return 10 * std::log10(hi / tot + 1e-30);
}

// ---------------------------------------------------------------- "audible difference" features
struct Feat {
    double level = -200;
    std::vector<double> bands, env;
    double side = -200;
    std::vector<double> fine;
    std::vector<std::vector<double>> spec;   // short-time 1/3-octave bands (43 ms frames)
};
Feat features(const Vec& L, const Vec& R, bool fine = false) {
    Feat f;
    Vec M(L.size());
    double sm = 0, ss = 0;
    for (size_t i = 0; i < L.size(); ++i) {
        M[i] = 0.5f * (L[i] + R[i]);
        const double s = 0.5 * (L[i] - R[i]);
        sm += (double)M[i] * M[i]; ss += s * s;
    }
    f.level = db(std::sqrt(sm / L.size()));
    f.side = 10.0 * std::log10((ss + 1e-20) / (sm + 1e-20));
    // 1/3-octave band energies of the whole render (Welch, 8192-point frames)
    const int nfft = 8192;
    std::vector<double> acc(nfft / 2, 0.0);
    int frames = 0;
    for (size_t a = 0; a + nfft <= M.size(); a += nfft / 2, ++frames) {
        auto m = magSpec(M.data() + a, nfft, nfft);
        for (int k = 0; k < nfft / 2; ++k) acc[k] += m[k] * m[k];
    }
    for (double fc = 40.0; fc < 16000.0; fc *= 1.2599) {
        const int k0 = (int)(fc / 1.122 / kFs * nfft), k1 = (int)(fc * 1.122 / kFs * nfft);
        double e = 0;
        for (int k = std::max(1, k0); k <= k1 && k < nfft / 2; ++k) e += acc[k];
        f.bands.push_back(10.0 * std::log10(e / std::max(frames, 1) + 1e-20));
    }
    for (size_t a = 0; a + 960 <= M.size(); a += 960) f.env.push_back(db(rms(M, a, a + 960)));
    for (size_t a = 0; a + 2048 <= M.size(); a += 1024) {
        auto m = magSpec(M.data() + a, 2048, 2048);
        std::vector<double> b;
        for (double fc = 63.0; fc < 16000.0; fc *= 1.2599) {
            const int k0 = (int)(fc / 1.122 / kFs * 2048), k1 = (int)(fc * 1.122 / kFs * 2048);
            double e = 0;
            for (int k = std::max(1, k0); k <= std::max(k0, k1) && k < 1024; ++k) e += m[k] * m[k];
            b.push_back(10.0 * std::log10(e + 1e-20));
        }
        f.spec.push_back(b);
    }
    if (fine) {
        // fine spectrum (2.9 Hz bins, 0..6 kHz) of the sustained middle part
        const int nf = 16384;
        const size_t a = std::min(M.size() - nf, (size_t)(0.05 * kFs));
        auto m = magSpec(M.data() + a, nf, nf);
        for (int k = 1; k < (int)(6000.0 / kFs * nf); ++k) f.fine.push_back(db(m[k]));
    }
    return f;
}
// largest of: level change, mean band change, mean envelope change, side/mid change (dB)
double featDist(const Feat& a, const Feat& b, double* which = nullptr) {
    const double dl = std::fabs(a.level - b.level);
    double bm = 0, bw = 0;
    double top = -200;
    for (size_t i = 0; i < a.bands.size(); ++i) top = std::max(top, std::max(a.bands[i], b.bands[i]));
    for (size_t i = 0; i < a.bands.size(); ++i)
        if (std::max(a.bands[i], b.bands[i]) > top - 60) { bm += std::fabs(std::max(a.bands[i], top - 70) - std::max(b.bands[i], top - 70)); bw += 1; }
    bm = bw > 0 ? bm / bw : 0;
    double em = 0, ew = 0, etop = -200;
    for (size_t i = 0; i < a.env.size(); ++i) etop = std::max(etop, std::max(a.env[i], b.env[i]));
    for (size_t i = 0; i < a.env.size() && i < b.env.size(); ++i)
        if (std::max(a.env[i], b.env[i]) > etop - 50) {
            em += std::fabs(std::max(a.env[i], etop - 60) - std::max(b.env[i], etop - 60));
            ew += 1;
        }
    em = ew > 0 ? em / ew : 0;
    const double ds = (a.side > -60 || b.side > -60) ? std::fabs(std::max(a.side, -60.0) - std::max(b.side, -60.0)) : 0.0;
    double fm = 0;
    if (!a.fine.empty() && a.fine.size() == b.fine.size()) {
        double ftop = -200, fw = 0;
        for (size_t i = 0; i < a.fine.size(); ++i) ftop = std::max(ftop, std::max(a.fine[i], b.fine[i]));
        for (size_t i = 0; i < a.fine.size(); ++i)
            if (std::max(a.fine[i], b.fine[i]) > ftop - 40) { fm += std::fabs(std::max(a.fine[i], ftop - 60) - std::max(b.fine[i], ftop - 60)); fw += 1; }
        fm = fw > 0 ? fm / fw : 0;
    }
    // most-changed moment: a 43 ms frame whose band spectrum moved by >= 3 dB on average
    double sm = 0;
    if (!a.spec.empty() && a.spec.size() == b.spec.size()) {
        double stop = -200;
        for (auto& fr : a.spec) for (double v : fr) stop = std::max(stop, v);
        for (auto& fr : b.spec) for (double v : fr) stop = std::max(stop, v);
        for (size_t t = 0; t < a.spec.size(); ++t) {
            double acc = 0, w = 0;
            for (size_t k = 0; k < a.spec[t].size(); ++k)
                if (std::max(a.spec[t][k], b.spec[t][k]) > stop - 60) {
                    acc += std::fabs(std::max(a.spec[t][k], stop - 70) - std::max(b.spec[t][k], stop - 70));
                    w += 1;
                }
            if (w >= 3) sm = std::max(sm, acc / w);
        }
        sm /= 3.0;
    }
    const double d = std::max({dl, bm, em, ds, fm, sm});
    if (which) *which = d == dl ? 0 : d == bm ? 1 : d == em ? 2 : d == ds ? 3 : d == fm ? 4 : 5;
    return d;
}

// ---------------------------------------------------------------- analysis helpers
// time (s) at which the RMS envelope (10 ms) falls below peak - dB after the peak
double fallTime(const Vec& x, double dbDown) {
    std::vector<double> e;
    for (size_t a = 0; a + 480 <= x.size(); a += 480) e.push_back(db(rms(x, a, a + 480)));
    size_t pk = 0;
    for (size_t i = 0; i < e.size(); ++i) if (e[i] > e[pk]) pk = i;
    for (size_t i = pk; i < e.size(); ++i) if (e[i] < e[pk] - dbDown) return i * 0.01;
    return e.size() * 0.01;
}
double attackTime(const Vec& x) {   // time to reach -3 dB of the peak envelope
    std::vector<double> e;
    for (size_t a = 0; a + 240 <= x.size(); a += 240) e.push_back(rms(x, a, a + 240));
    double pk = 0;
    for (double v : e) pk = std::max(pk, v);
    for (size_t i = 0; i < e.size(); ++i) if (e[i] >= pk * 0.707) return i * 0.005;
    return 0;
}

std::string fname(int p) {
    std::string s = P(p).name;
    for (char& c : s) if (c == ' ' || c == '/') c = '_';
    char b[64];
    std::snprintf(b, sizeof b, "%02d_%s", p + 1, s.c_str());
    return b;
}

// ================================================================ demo phrases (120 bpm)
struct NoteEv { double beat, len; int note; int vel; };
std::vector<MidiEvent> phrase(const std::vector<NoteEv>& ns, double bpm = 120.0) {
    std::vector<MidiEvent> e;
    const double spb = 60.0 / bpm * kFs;
    for (const NoteEv& n : ns) {
        e.push_back(tk::noteOn((int)(n.beat * spb), n.note, n.vel));
        e.push_back(tk::noteOff((int)((n.beat + n.len) * spb), n.note));
    }
    return e;
}
void chord(std::vector<NoteEv>& v, double beat, double len, std::initializer_list<int> notes, int vel = 96) {
    for (int n : notes) v.push_back({beat, len, n, vel});
}
std::vector<NoteEv> demoNotes(int p) {
    std::vector<NoteEv> v;
    const std::string cat = P(p).cat, name = P(p).name;
    if (cat == "BASS" || (p >= kOldPatches && isBass(p))) {
        // drop-tuned chug riff in E (sounds an octave down: the patches are oct -1)
        const int E = 40, F = 41, G = 43, Bb = 46, A = 45, D = 50;
        const int riff[16] = {E, E, E, G, E, E, Bb, A, E, E, E, F, E, E, D, G};
        for (int bar = 0; bar < 2; ++bar)
            for (int i = 0; i < 16; ++i) v.push_back({bar * 4.0 + i * 0.25, i % 4 == 3 ? 0.24 : 0.18, riff[i], i % 4 == 0 ? 120 : 96});
        v.push_back({8.0, 2.0, E, 120});
    } else if (cat == "LEAD" || (p >= kOldPatches && isLead(p))) {
        // legato solo line with overlaps (glide) and a held note
        const int mel[] = {64, 67, 69, 71, 72, 71, 69, 67, 69, 74, 72, 71, 69, 67, 64, 67};
        const double len[] = {0.5, 0.5, 0.5, 0.5, 1.0, 0.5, 0.5, 1.0, 0.5, 1.0, 0.5, 0.5, 0.5, 0.5, 1.0, 2.0};
        double b = 0;
        for (int i = 0; i < 16; ++i) { v.push_back({b, len[i] + 0.05, mel[i], 100}); b += len[i]; }
    } else if (cat == "KEYS") {
        // Em - C - G - D, comping rhythm
        const std::initializer_list<int> ch[4] = {{52, 55, 59, 64}, {48, 52, 55, 60}, {55, 59, 62, 67}, {50, 54, 57, 62}};
        for (int c = 0; c < 4; ++c) {
            const double b = c * 2.0;
            if (name == "Ring Clav" || name == "Harpsi") {
                for (int k = 0; k < 8; ++k) if (k != 3 && k != 6) chord(v, b + k * 0.25, 0.16, ch[c], k % 2 ? 84 : 110);
            } else {
                chord(v, b, 1.4, ch[c], 100);
                chord(v, b + 1.5, 0.45, ch[c], 80);
            }
        }
        v.push_back({8.0, 2.0, 64, 100});
        chord(v, 8.0, 2.0, {40, 52, 55, 59});
    } else if (cat == "PAD/BRASS") {
        if (name == "Digi Brass") {
            chord(v, 0, 0.4, {52, 56, 59, 64}, 110);
            chord(v, 0.75, 0.4, {52, 56, 59, 64}, 100);
            chord(v, 1.5, 2.3, {53, 57, 60, 65}, 110);
            chord(v, 4.0, 0.4, {55, 59, 62, 67}, 110);
            chord(v, 4.75, 0.4, {55, 59, 62, 67}, 100);
            chord(v, 5.5, 2.5, {52, 56, 59, 64}, 115);
        } else {
            chord(v, 0, 3.9, {40, 52, 55, 59}, 96);
            chord(v, 4, 3.9, {36, 52, 55, 60}, 96);
            chord(v, 8, 3.5, {38, 50, 54, 57}, 96);
        }
    } else if (cat == "PLUCK/BELL" || name == "Arcade Arp" || name == "Glass Rain") {
        if (name == "PD Bell") {
            const int mel[] = {64, 67, 71, 69, 64, 60, 62, 67};
            for (int i = 0; i < 8; ++i) v.push_back({i * 1.0, 0.9, mel[i], 100});
        } else {
            const int arp[] = {52, 59, 64, 67, 71, 67, 64, 59};
            const int arp2[] = {48, 55, 60, 64, 67, 64, 60, 55};
            for (int i = 0; i < 32; ++i) v.push_back({i * 0.25, 0.2, (i < 16 ? arp : arp2)[i % 8], i % 4 == 0 ? 112 : 92});
        }
    } else if (name == "Fretless") {
        // city-pop fretless line in E (sounds an octave down): legato overlaps slide, detached notes don't
        const NoteEv line[] = {{0, 0.55, 52, 100}, {0.5, 0.6, 57, 96}, {1.0, 0.45, 59, 104}, {1.5, 0.35, 57, 88},
                               {2.0, 1.05, 55, 100}, {3.0, 0.9, 52, 96}, {4.0, 0.45, 48, 104}, {4.5, 0.45, 55, 92},
                               {5.0, 0.55, 60, 100}, {5.5, 0.6, 62, 96}, {6.0, 1.9, 64, 110}};
        for (const NoteEv& e : line) v.push_back(e);
    } else {   // FX: gate pad, long chords against the tempo
        chord(v, 0, 3.9, {40, 52, 55, 59}, 100);
        chord(v, 4, 3.9, {36, 48, 55, 60}, 100);
    }
    return v;
}

// ================================================================ tests
void testParams() {
    Synth s;
    PluginCore* c = s.core.get();
    TK_CHECK(c->numParams() == kNumParams && kNumParams == 17, "param count changed (persistent IDs!)");
    TK_CHECK(c->numPrograms() == N() && N() == 36, "program count %d", c->numPrograms());
    TK_CHECK(c->info(pPatch).stepCount == pk::kPatchSteps && pk::kPatchSteps == 63 && N() <= pk::kPatchSteps + 1, "Patch grid must stay 64 slots (persistent format)");
    int longest = 0;
    for (int p = 0; p < N(); ++p) {
        TK_CHECK(c->programCategory(p) && *c->programCategory(p), "category %d", p);
        TK_CHECK(std::strlen(P(p).name) <= 12, "patch name too long: %s", P(p).name);
        c->loadProgram(p);
        TK_CHECK(c->param(pPatch) == pk::patchValue(p) && c->param(pPatchMap) == 1.0f, "program %d -> patch param", p);
        for (int k = 0; k < pVolume; ++k) TK_CHECK(c->param(k) == pk::factoryKnob(P(p), k, true) && pk::factoryKnob(P(p), k, false) == 0.5f, "program %d macro %d not as designed", p, k);
        TK_CHECK(c->param(pResponse) == 1.0f && c->param(pOctave) == 0.5f && c->param(pTouch) == 0.5f && c->param(pBite) == P(p).bite && c->param(pSpeaker) == P(p).speaker,
                 "program %d: new controls not as designed", p);
        for (int mode = 0; mode < 2; ++mode) for (int k = 0; k < 10; ++k)
            for (float v : {0.0f, 0.1f, 0.25f, 0.49f, 0.5f, 0.51f, 0.75f, 0.9f, 1.0f}) {
                c->setParam(pResponse, mode ? 0.0f : 1.0f);
                c->setParam(k, v);
                char buf[64];
                c->displayText(k, buf, sizeof buf);
                int len = 0;   // the toolkit drops spaces when the LCD needs it (checkKnobLayout checks the fit)
                for (const char* q = buf; *q; ++q) len += *q != ' ';
                longest = std::max(longest, len);
                TK_CHECK(len <= 8 && buf[0], "display '%s' (%s, %s=%.2f) too long/empty", buf, P(p).name, kKnob[k], v);
            }
    }
    std::printf("params: %d, programs: %d, longest knob readout %d chars\n", kNumParams, N(), longest);
}

// ---- oscillator correctness
Vec oscRender(pk::Wave w, double f, float d, size_t len, double fs = kFs, float note = 60) {
    pk::PdLine o;
    o.setShapes(w, w);
    o.setRomPos((note - 24.0f) / 12.0f);
    o.reset(0);
    Vec y(len);
    for (size_t i = 0; i < len; ++i) y[i] = o.process((float)(f / fs), (float)std::log2(f / fs), d, 0.0f);
    return y;
}
void testOscillators() {
    const int nfft = 65536;
    // bin-exact frequency
    auto binF = [&](double f, double fs) { return std::round(f / fs * nfft) * fs / nfft; };
    // 1. sine identity at DCW 0
    double worstThd = -300;
    for (int w = pk::Saw; w < pk::NumWaves; ++w) {
        if (w >= pk::Reso1 && w <= pk::Reso3) continue;
        const double f = binF(220.0, kFs);
        Vec y = oscRender((pk::Wave)w, f, 0.0f, nfft + 4096);
        auto m = magSpec(y.data() + 4096, nfft, nfft);
        const int k1 = (int)std::lround(f / kFs * nfft);
        double h = 0;
        for (int k = 2; k <= 20; ++k) h += m[k * k1] * m[k * k1];
        const double thd = 10 * std::log10(h / (m[k1] * m[k1]) + 1e-30);
        worstThd = std::max(worstThd, thd);
        TK_CHECK(thd < -80.0, "wave %d at DCW 0: THD %.1f dB (want < -80)", w, thd);
    }
    // 2. DC removed, spectral centroid rises with DCW, square symmetry, reso peak
    double worstDc = 0;
    for (int w = pk::Saw; w <= pk::Reso3; ++w) {
        double prev = 0;
        bool mono = true;
        for (int s = 0; s <= 10; ++s) {
            const float d = s / 10.0f;
            Vec y = oscRender((pk::Wave)w, 110.0, d, 48000);
            double dc = 0;
            for (size_t i = 4800; i < 48000; ++i) dc += y[i];
            dc /= 43200.0;
            if (std::fabs(dc) > 0.01) std::printf("  DC wave %d DCW %.1f: %.4f\n", w, d, dc);
            worstDc = std::max(worstDc, std::fabs(dc));
            const double cen = centroid(y, 4800, 32768);
            if (s > 0 && cen < prev * 0.995) mono = false;
            prev = cen;
        }
        TK_CHECK(mono, "wave %d: centroid not monotonic in DCW", w);
    }
    TK_CHECK(worstDc < 0.01, "DC offset %.4f", worstDc);
    {
        const double f = binF(110.0, kFs);
        const int k1 = (int)std::lround(f / kFs * nfft);
        Vec y = oscRender(pk::Square, f, 1.0f, nfft + 4096);
        auto m = magSpec(y.data() + 4096, nfft, nfft);
        double worst = -300;
        for (int h = 2; h <= 16; h += 2) worst = std::max(worst, db(m[h * k1]) - db(std::max(m[(h - 1) * k1], m[(h + 1) * k1])));
        TK_CHECK(worst < -60.0, "square even harmonics only %.1f dB below the odd ones", worst);
        std::printf("osc: worst THD at DCW 0 %.1f dB, |DC| max %.4f, square even harmonics %.1f dB\n", worstThd, worstDc, worst);
    }
    for (float d : {0.5f, 1.0f}) {
        const double f = binF(110.0, kFs);
        const int k1 = (int)std::lround(f / kFs * nfft);
        Vec y = oscRender(pk::Reso1, f, d, nfft + 4096);
        auto m = magSpec(y.data() + 4096, nfft, nfft);
        int best = 2;
        for (int h = 2; h <= 24; ++h) if (m[h * k1] > m[best * k1]) best = h;
        // DCW -> resonance multiple is exponential: r = 16^DCW (4 at 0.5, 16 at 1)
        const bool ok = d < 0.75f ? (best == 4 || best == 5) : (best == 15 || best == 16);
        TK_CHECK(ok, "RESO1 DCW %.1f: strongest harmonic %d", d, best);
        std::printf("osc: RESO1 at DCW %.1f peaks at harmonic %d\n", d, best);
    }
    // 6. aliasing: all PD waves at DCW 1, C1..C7, worst non-harmonic component 20 Hz..20 kHz
    for (double fs : {48000.0, 44100.0}) {
        double worstLow = -300, worstC7 = -300;
        int wl = 0;
        for (int w = pk::Saw; w <= pk::Reso3; ++w)
            for (int oct = 1; oct <= 7; ++oct) {
                const double f = binF(32.703 * std::pow(2.0, oct - 1), fs);
                const int k1 = (int)std::lround(f / fs * nfft);
                Vec y = oscRender((pk::Wave)w, f, 1.0f, nfft + 4096, fs);
                auto m = magSpec(y.data() + 4096, nfft, nfft);
                double worst = -300;
                for (int k = (int)(20.0 / fs * nfft); k < (int)(20000.0 / fs * nfft); ++k) {
                    const int r = k % k1;
                    if (r <= 6 || r >= k1 - 6) continue;   // harmonic (+ window leakage)
                    worst = std::max(worst, db(m[k]));
                }
                const double rel = worst - db(m[k1]);
                if (gVerbose) std::printf("  alias fs %.0f wave %d C%d: %.1f dB\n", fs, w, oct, rel);
                if (oct <= 6) { if (rel > worstLow) { worstLow = rel; wl = w; } }
                else worstC7 = std::max(worstC7, rel);
            }
        const double slack = fs < 46000 ? 3.0 : 0.0;
        std::printf("osc aliasing @%.1fk: worst C1-C6 %.1f dB (wave %d), C7 %.1f dB\n", fs / 1000, worstLow, wl, worstC7);
        TK_CHECK(worstLow < -60.0 + slack, "aliasing up to C6 %.1f dB at %.0f Hz", worstLow, fs);
        TK_CHECK(worstC7 < -45.0 + slack, "aliasing at C7 %.1f dB at %.0f Hz", worstC7, fs);
    }
}

// ---- level per patch (peak -18..-1 dBFS)
void testLevels(bool verbose) {
    Synth s;
    double lo = 1e9, hi = -1e9;
    for (int it = 0; it < items(); ++it) {
        if (!tk::mine(it)) continue;
        const int p = patchOf(it);
        s.item(it);
        Vec R;
        const size_t len = (size_t)(2.5 * kFs);
        Vec L = render(s.core.get(), hold(testNotes(p), 0, (size_t)(2.0 * kFs)), len, &R);
        TK_CHECK(tk::allFinite(L) && tk::allFinite(R), "%s: not finite", P(p).name);
        const double pkDb = db(std::max(truePeak(L), truePeak(R)));
        Vec M(L.size());
        for (size_t i = 0; i < L.size(); ++i) M[i] = 0.5f * (L[i] + R[i]);
        // RMS of the loudest 0.5 s (works for plucks and slow pads alike)
        const double r = db(loudestRms(M, (size_t)(0.5 * kFs)));
        lo = std::min(lo, r); hi = std::max(hi, r);
        size_t pi = 0;
        for (size_t i = 0; i < L.size(); ++i) if (std::fabs(L[i]) > std::fabs(L[pi])) pi = i;
        if (verbose) std::printf("  level %-13s%s peak %6.1f dBFS (L %6.1f at %.3f s)  rms %6.1f dBFS\n", P(p).name, it < N() ? "" : " (classic)", pkDb, db(std::fabs(L[pi])), pi / kFs, r);
        TK_CHECK(pkDb >= -18.0 && pkDb <= -1.0, "%s: peak %.1f dBFS outside -18..-1", P(p).name, pkDb);
        // CLASSIC was levelled by this rms, FULL is by loudness (section "loudness"): bright patches have less rms
        TK_CHECK(r > (it < N() ? -26.0 : -22.0) && r < -16.0, "%s: rms %.1f dBFS far from the -19 dBFS target", P(p).name, r);
        // fortissimo 10-note chord: the safety clipper knee is touched on < 1% of samples
        s.core->reset();
        std::vector<int> big = isMono(p) ? std::vector<int>{testNotes(p)[0]} : std::vector<int>{36, 43, 48, 52, 55, 59, 62, 64, 67, 71};
        Vec R2;
        Vec L2 = render(s.core.get(), hold(big, 0, (size_t)(1.5 * kFs), 127), (size_t)(2.0 * kFs), &R2);
        size_t knee = 0;
        for (size_t i = 0; i < L2.size(); ++i) knee += std::fabs(L2[i]) > 0.89f || std::fabs(R2[i]) > 0.89f;
        TK_CHECK(knee < L2.size() / 100, "%s: fortissimo chord hits the clipper on %.1f%% of samples", P(p).name, 100.0 * knee / L2.size());
        TK_CHECK(peak2(L2, R2) < 1.0, "%s: fortissimo output >= 1.0", P(p).name);
    }
    std::printf("levels: all %d patches peak inside -18..-1 dBFS; rms %.1f .. %.1f dBFS\n", items(), lo, hi);
}

// ---- pitch. Measured on the mono sum with the timbre frozen (SWEEP 0 = DCW held at
// its sustain level), LFO / pitch envelope / noise / FX off. 1+1' patches keep their detune (proves the
// symmetric split); dual-wave patches are measured in unison (DETUNE 0), since two different waves
// detuned against each other have no single autocorrelation pitch.
double lineF0(int note, float semis) { return 440.0 * std::pow(2.0, (note + semis - 69.0) / 12.0); }
double expectedF0(int p, int note) {
    const pk::PatchDef& d = P(p);
    float semis = d.l1.semis;
    if (d.lines == pk::LineMode::Dual) semis = std::min(semis, d.l2.semis);
    return lineF0(note, semis);
}
Vec mono(const Vec& L, const Vec& R) { Vec M(L.size()); for (size_t i = 0; i < L.size(); ++i) M[i] = 0.5f * (L[i] + R[i]); return M; }
void pitchSetup(Synth& s, int p) {
    s.patch(p);
    s.eng->dbgNoLfo = s.eng->dbgNoPitchEnv = s.eng->dbgFxBypass = s.eng->dbgNoNoise = true;
    s.core->setParam(pSweep, 0.0f);
    if (P(p).lines == pk::LineMode::Dual) s.core->setParam(pDetune, 0.0f);
    if (P(p).l1.a >= pk::Reso1 && P(p).l1.a <= pk::Reso3) s.core->setParam(pBright, 0.0f);
}
void testPitch() {
    Synth s;
    double worst = 0;
    std::string worstName;
    int measured = 0;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        const std::string nm = P(p).name;
        if (inharmonic(p) || shortStab(p)) continue;   // inharmonic by design
        for (int note = 36; note <= 96; note += 6) {
            const double f = expectedF0(p, note), f1 = lineF0(note, P(p).l1.semis);
            if (f < 30.0 || f1 > 1900.0) continue;
            pitchSetup(s, p);
            Vec R;
            Vec L = render(s.core.get(), hold({note}, 0, 0), (size_t)(0.8 * kFs), &R);
            const double m = tk::pitchAutocorr(mono(L, R), (size_t)(0.2 * kFs), (size_t)(0.5 * kFs), kFs, 25.0, 2000.0);
            // the fundamental, or (dual patches with a quiet sub line / paired waves) an octave of it
            double c = 1e9;
            for (double ref : {f, f1, 0.5 * f1}) {
                if (ref != f && ref == 0.5 * f1 && P(p).l1.a == P(p).l1.b) continue;
                const double cc = 1200.0 * std::log2(m / ref);
                if (std::fabs(cc) < std::fabs(c)) c = cc;
            }
            const bool tight = P(p).lines == pk::LineMode::Single || P(p).lines == pk::LineMode::Double;
            const double tol = tight && P(p).driveDb < 12.0f ? 1.5 : 3.0;   // hard drive weighs the detuned copy more
            TK_CHECK(std::fabs(c) <= tol, "%s note %d: %.2f Hz vs %.2f (%.2f cents)", nm.c_str(), note, m, f, c);
            ++measured;
            if (std::fabs(c) > worst) { worst = std::fabs(c); worstName = nm + " " + std::to_string(note); }
        }
    }
    std::printf("pitch: %d patch/note pairs, worst error %.2f cents (%s)\n", measured, worst, worstName.c_str());
    // A4 on Digi EP
    if (tk::once()) {
        int ep = 0;
        for (int p = 0; p < N(); ++p) if (std::string(P(p).name) == "Digi EP") ep = p;
        s.patch(ep);
        s.eng->dbgNoLfo = s.eng->dbgFxBypass = true;
        Vec L = render(s.core.get(), hold({69}, 0, 0), (size_t)(1.2 * kFs));
        const double m = tk::pitchAutocorr(L, (size_t)(0.1 * kFs), (size_t)(1.0 * kFs), kFs);
        TK_CHECK(std::fabs(1200 * std::log2(m / 440.0)) < 0.5, "Digi EP A4 = %.3f Hz", m);
        std::printf("pitch: Digi EP A4 = %.3f Hz\n", m);
    }
    // bend: full up = +200 cents (Sub Pulse, single sustained sine-ish line)
    if (tk::once()) {
        s.patch(2);
        s.eng->dbgNoLfo = s.eng->dbgFxBypass = true;
        std::vector<MidiEvent> ev = hold({57}, 0, 0);
        ev.push_back(tk::pitchBend(0, 1.0f));
        Vec L = render(s.core.get(), ev, (size_t)(1.0 * kFs));
        const double m = tk::pitchAutocorr(L, (size_t)(0.2 * kFs), (size_t)(0.6 * kFs), kFs);
        const double c = 1200 * std::log2(m / expectedF0(2, 57));
        TK_CHECK(std::fabs(c - 200.0) < 1.0, "full bend = %.2f cents", c);
        std::printf("pitch: full bend = %+.2f cents\n", c);
    }
}

// ---- clicks
int findPatch(const char* name) {
    for (int p = 0; p < N(); ++p) if (std::string(P(p).name) == name) return p;
    return 0;
}
float firstAttackMs(int p) {
    const pk::EnvDef& e = P(p).l1.dca;
    return e.n > 0 ? e.st[0].ms : 0.5f;
}
void testClicks() {
    Synth s;
    double worstRatio = 0;
    std::string worstWhat;
    auto judge = [&](const char* what, int p, double step, double ref) {
        const double ratio = step / std::max(ref, 1e-6);
        if (ratio > worstRatio) { worstRatio = ratio; worstWhat = std::string(what) + " / " + P(p).name; }
        TK_CHECK(step <= 1.5 * ref + 2e-4, "%s click on %s: step %.4f vs steady %.4f", what, P(p).name, step, ref);
    };
    const size_t sec = (size_t)kFs;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        const std::vector<int> notes = testNotes(p);
        // ---- note-off (and note-on for attacks >= 5 ms)
        {
            s.patch(p);
            Vec R;
            const size_t off = sec / 2;
            Vec L = render(s.core.get(), hold(notes, 0, off), sec, &R);
            const double steady = maxStep2(L, R, off - sec / 5, off);
            judge("note-off", p, maxStep2(L, R, off, off + sec / 10), steady);
            if (firstAttackMs(p) >= 5.0f) {
                const double after = maxStep2(L, R, (size_t)(0.3 * kFs), off);
                judge("note-on", p, maxStep2(L, R, 0, (size_t)(0.02 * kFs)), after);
            }
        }
        // ---- same-note re-strike while sounding (a re-struck pluck may attack again: allowed like
        //      a fresh note's own attack)
        {
            s.patch(p);
            Vec R1;
            Vec L1 = render(s.core.get(), hold(notes, 0, 0), sec / 10, &R1);
            const double fresh = maxStep2(L1, R1, 0, sec / 50);
            s.patch(p);
            Vec R;
            std::vector<MidiEvent> ev = hold(notes, 0, 0);
            for (int n : notes) ev.push_back(tk::noteOn((int)(sec / 2), n, 100));
            Vec L = render(s.core.get(), ev, sec, &R);
            const double ref = std::max(maxStep2(L, R, sec / 4, sec / 2), maxStep2(L, R, sec / 2 + sec / 20, sec));
            const double step = maxStep2(L, R, sec / 2 - 16, sec / 2 + sec / 50);
            TK_CHECK(step <= 1.5 * ref + fresh + 2e-4, "re-strike click on %s: %.4f (steady %.4f, fresh %.4f)", P(p).name, step, ref, fresh);
        }
        // ---- voice steal (poly: 13th note) / note change (mono)
        {
            s.patch(p);
            Vec R;
            std::vector<MidiEvent> ev;
            const size_t t = (size_t)(0.6 * kFs);
            int newNote;
            if (isMono(p)) { ev = hold({notes[0]}, 0, 0); newNote = notes[0] + 7; }
            else { for (int k = 0; k < 12; ++k) ev.push_back(tk::noteOn(k * 64, 36 + k, 100)); newNote = 55; }
            ev.push_back(tk::noteOn((int)t, newNote, 100));
            Vec L = render(s.core.get(), ev, sec, &R);
            // reference: the same new note started alone (its own attack is not a click)
            s.core->reset();
            Vec R1;
            Vec L1 = render(s.core.get(), hold({newNote}, 0, 0), sec / 10, &R1);
            const double fresh = maxStep2(L1, R1, 0, sec / 50);
            const double steady = maxStep2(L, R, t - sec / 5, t);
            const double steadyAfter = maxStep2(L, R, t + sec / 20, t + sec / 5);
            const double step = maxStep2(L, R, t - 8, t + sec / 50);
            TK_CHECK(step <= 1.5 * std::max(steady, steadyAfter) + fresh + 2e-4, "steal click on %s: %.4f (steady %.4f, fresh %.4f)",
                     P(p).name, step, steady, fresh);
            worstRatio = std::max(worstRatio, 0.0);
        }
        // ---- patch change while notes play
        {
            s.patch(p);
            Vec R;
            const size_t t = sec / 2 + 37;
            const int next = (p + 1) % N();
            float before[10];
            for (int k = 0; k < 10; ++k) before[k] = s.core->param(k);
            Vec L = renderHook(s.core.get(), hold(notes, 0, 0), sec, 128, &R, 0.0, [&](size_t pos, Transport&) {
                if (pos >= t && pos < t + 128) s.core->setParam(pPatch, pk::patchValue(next));
            });
            const double steady = maxStep2(L, R, t - sec / 5, t);
            // held keys play on in the new patch: its own attack (faded in over 5 ms) is allowed
            Synth s2;
            s2.patch(next);   // knobs nobody moved follow the patch (hostpatch)
            Vec R1;
            Vec L1 = render(s2.core.get(), hold(notes, 0, 0), sec / 10, &R1);
            const double fresh = maxStep2(L1, R1, 0, sec / 20);   // same window as the step below
            judge("patch change", p, std::max(0.0, maxStep2(L, R, t, t + sec / 20) - fresh), steady);
            TK_CHECK(s.eng->currentPatch() == next, "patch change did not happen (%s)", P(p).name);
            TK_CHECK(s.eng->activeVoices() > 0 || shortStab(p) || shortStab(next), "held notes stopped by the patch change (%s)", P(p).name);
            for (int k = 0; k < 10; ++k) TK_CHECK(s.core->param(k) == before[k], "patch automation touched macro %d", k);
        }
        // ---- CC120 all sound off
        {
            s.patch(p);
            Vec R;
            const size_t t = sec / 2;
            std::vector<MidiEvent> ev = hold(notes, 0, 0);
            ev.push_back(tk::cc((int)t, 120, 0));
            Vec L = render(s.core.get(), ev, sec, &R);
            judge("CC120", p, maxStep2(L, R, t, t + sec / 20), maxStep2(L, R, t - sec / 5, t));
            TK_CHECK(s.eng->activeVoices() == 0, "CC120 left voices on (%s)", P(p).name);
        }
    }
    std::printf("clicks: note on/off, re-strike, steal, patch change, CC120 clean on all patches (worst step ratio %.2f: %s)\n",
                worstRatio, worstWhat.c_str());
}

// ---- sustain, all-notes-off, reset, polyphony, mono modes
void testMidi() {
    Synth s;
    const size_t sec = (size_t)kFs;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        // pedal holds, pedal-up releases, nothing sticks
        s.patch(p);
        std::vector<MidiEvent> ev;
        ev.push_back(tk::cc(0, 64, 127));
        for (int n : testNotes(p)) { ev.push_back(tk::noteOn(10, n)); ev.push_back(tk::noteOff(sec / 4, n)); }
        render(s.core.get(), ev, sec);
        TK_CHECK(s.eng->activeVoices() > 0 || P(p).l1.dca.sus < 0, "%s: pedal did not hold", P(p).name);
        render(s.core.get(), {tk::cc(0, 64, 0)}, 25 * sec);
        TK_CHECK(s.eng->activeVoices() == 0, "%s: notes stuck after pedal up", P(p).name);
        // CC123
        s.core->reset();
        std::vector<MidiEvent> ev2;
        for (int k = 0; k < 6; ++k) ev2.push_back(tk::noteOn(k * 100, 50 + k * 3));
        ev2.push_back(tk::cc(sec / 2, 123, 0));
        render(s.core.get(), ev2, 25 * sec);
        TK_CHECK(s.eng->activeVoices() == 0, "%s: notes stuck after CC123", P(p).name);
        // reset()
        render(s.core.get(), hold({60, 64}, 0, 0), sec / 4);
        s.core->reset();
        Vec L = render(s.core.get(), {}, 256);
        TK_CHECK(s.eng->activeVoices() == 0 && tk::peakAbs(L) == 0.0, "%s: reset() left sound", P(p).name);
    }
    // polyphony: 30 notes pile up under the pedal -> 12 voices
    if (tk::once()) {
        s.patch(findPatch("Digi Strings"));
        std::vector<MidiEvent> ev{tk::cc(0, 64, 127)};
        for (int k = 0; k < 30; ++k) { ev.push_back(tk::noteOn(k * 200, 40 + k)); ev.push_back(tk::noteOff(k * 200 + 100, 40 + k)); }
        render(s.core.get(), ev, sec);
        TK_CHECK(s.eng->activeVoices() == 12, "pedal pile-up: %d voices", s.eng->activeVoices());
    }
    // mono legato glide: Reso Bass C2 -> G2 = 7 semitones at 45 ms/oct = 26.25 ms
    if (tk::once()) {
        s.patch(findPatch("Reso Bass"));
        render(s.core.get(), {tk::noteOn(0, 36)}, sec / 4);
        std::vector<float> track;
        Vec dummy;
        renderHook(s.core.get(), {tk::noteOn(0, 43)}, sec / 10, 1, &dummy, 0.0, [&](size_t, Transport&) { track.push_back(s.eng->dbgVoicePitch(0)); });
        int t0 = -1, t1 = -1;
        for (size_t i = 0; i < track.size(); ++i) {
            if (t0 < 0 && track[i] > 36.0f) t0 = (int)i;
            if (t1 < 0 && track[i] >= 43.0f) t1 = (int)i;
        }
        const double ms = (t1 - t0 + 1) / kFs * 1000.0;
        TK_CHECK(t0 >= 0 && t1 > t0 && std::fabs(ms - 26.25) < 2.6, "glide C2->G2 took %.2f ms", ms);
        std::printf("mono: legato glide C2->G2 %.2f ms (design 26.25)\n", ms);
        // a detached note neither glides nor fails to retrigger
        render(s.core.get(), {tk::noteOff(0, 36), tk::noteOff(0, 43)}, sec / 2);
        render(s.core.get(), {tk::noteOn(0, 48)}, 64, nullptr, 64);
        TK_CHECK(s.eng->dbgVoicePitch(0) == 48.0f, "detached note glided (%.2f)", s.eng->dbgVoicePitch(0));
        // hold C, add E, release E -> back to C
        s.core->reset();
        render(s.core.get(), {tk::noteOn(0, 36), tk::noteOn(4800, 40), tk::noteOff(9600, 40)}, sec / 2);
        TK_CHECK(s.eng->dbgVoicePitch(0) == 36.0f && s.eng->activeVoices() == 1, "stack return: pitch %.2f", s.eng->dbgVoicePitch(0));
    }
    std::printf("midi: sustain, CC123, reset, 30-note pedal pile-up (12 voices), mono stack OK\n");
}

// ---- every knob audibly changes every patch, mod wheel
void testKnobs(bool verbose) {
    Synth s;
    double weakest = 1e9;
    std::string weakestWhat;
    int fails = 0;
    auto offFor = [&](int p) {
        const pk::EnvDef& e = P(p).l1.dca;
        if (shortStab(p)) return (size_t)(0.1 * kFs);      // a palm mute: played shorter than it rings
        if (e.sus < 0) return (size_t)(0.3 * kFs);
        double atk = 0;
        for (int i = 0; i <= e.sus && i < e.n; ++i) atk += e.st[i].ms * 0.001;
        return (size_t)(std::max(1.2, atk + 1.0) * kFs);
    };
    auto run = [&](int it, int knob, float v, int mw) {
        const int p = patchOf(it);
        s.item(it);
        if (knob >= 0) s.core->setParam(knob, v);
        const size_t off = offFor(p);
        std::vector<MidiEvent> ev = hold(testNotes(p), 0, off);
        if (mw) ev.push_back(tk::cc(0, 1, mw));
        Vec R;
        Vec L = render(s.core.get(), ev, off + (size_t)(1.4 * kFs), &R, 128, 120.0);
        return std::make_pair(L, R);
    };
    for (int it = 0; it < items(); ++it) {
        if (!tk::mine(it)) continue;
        const int p = patchOf(it);
        auto ref = run(it, -1, 0.5f, 0);
        const Feat f0 = features(ref.first, ref.second, true);
        auto again = run(it, -1, 0.5f, 0);
        TK_CHECK(featDist(f0, features(again.first, again.second, true)) == 0.0, "%s: render not deterministic", P(p).name);
        for (int k = 0; k < 10; ++k) {
            auto lo = run(it, k, 0.0f, 0), hi = run(it, k, 1.0f, 0);
            double wl, wh;
            const double dl = featDist(f0, features(lo.first, lo.second), &wl), dh = featDist(f0, features(hi.first, hi.second), &wh);
            const double d = std::max(dl, dh);
            if (d < weakest) { weakest = d; weakestWhat = std::string(P(p).name) + " " + kKnob[k]; }
            if (verbose) std::printf("  knob %-13s %-8s  0: %5.1f dB  1: %5.1f dB\n", P(p).name, kKnob[k], dl, dh);
            if (d < 1.0) ++fails;
            TK_CHECK(d >= 1.0, "%s: %s does nothing audible (%.2f / %.2f dB)", P(p).name, kKnob[k], dl, dh);
        }
        auto mw = run(it, -1, 0.5f, 127);
        const double dm = featDist(f0, features(mw.first, mw.second, true));
        if (verbose) std::printf("  modwheel %-13s %5.1f dB\n", P(p).name, dm);
        TK_CHECK(dm >= 1.0, "%s: mod wheel does nothing audible (%.2f dB)", P(p).name, dm);
    }
    std::printf("knobs: every knob audibly changes every patch (weakest: %s, %.1f dB); mod wheel acts on all patches\n",
                weakestWhat.c_str(), weakest);
}

// ---- monotonic BRIGHT / time knobs
void testMonotonic() {
    Synth s;
    int bad = 0;
    for (int it = 0; it < items(); ++it) {
        if (!tk::mine(it)) continue;
        const int p = patchOf(it);
        // brightness = power centroid or amplitude-weighted centroid: every BRIGHT step must raise at
        // least one of them (the power one is fooled by ring-mod difference tones, the amplitude one by
        // broad 1/n^2 tails, so neither alone is a fair judge on every patch)
        double prevP = 0, prevA = 0;
        for (int st = 0; st <= 4; ++st) {
            s.item(it);
            s.eng->dbgFxBypass = true;
            s.core->setParam(pBright, st / 4.0f);
            Vec L = render(s.core.get(), hold(testNotes(p), 0, 0), (size_t)(0.5 * kFs));
            const double cp = centroid(L, (size_t)(0.05 * kFs), 16384), ca = centroidAmp(L, (size_t)(0.05 * kFs), 16384);
            if (st > 0 && cp < prevP * 0.98 && ca < prevA * 0.98) {
                ++bad;
                TK_CHECK(false, "%s: BRIGHT %.2f lowers the brightness (centroid %.0f < %.0f, amp-centroid %.0f < %.0f)", P(p).name,
                         st / 4.0, cp, prevP, ca, prevA);
            }
            prevP = cp; prevA = ca;
            s.eng->dbgFxBypass = false;
        }
    }
    // time macros follow the mapping and are monotonic
    for (bool full : {false, true}) {
    double prevA = -1, prevD = -1, prevR = -1;
    for (int st = 0; st <= 4; ++st) {
        const float v = st / 4.0f;
        const double a = pk::macro::attackSec(v, 0.1f, full), d = pk::macro::decaySec(v, 0.3f), r = pk::macro::releaseSec(v, 0.2f, full);
        TK_CHECK(a > prevA && d > prevD && r > prevR, "time macros not monotonic at %.2f", v);
        prevA = a; prevD = d; prevR = r;
    }
    TK_CHECK(std::fabs(pk::macro::attackSec(0.5f, 0.1f, full) - 0.1f) < 1e-6 && std::fabs(pk::macro::releaseSec(0.5f, 0.2f, full) - 0.2f) < 1e-6,
             "macros at 0.5 are not identity");
    }
    // measured envelope: ATTACK 0 / 0.5 / 1 on Glass Pad, RELEASE on Digi Strings
    if (tk::once()) {
        const int gp = findPatch("Glass Pad");
        double t[3];
        for (int k = 0; k < 3; ++k) {
            s.patch(gp);
            s.eng->dbgFxBypass = true;
            s.core->setParam(pAttack, k * 0.5f);
            Vec L = render(s.core.get(), hold({60}, 0, 0), (size_t)(4.5 * kFs));
            t[k] = attackTime(L);
            s.eng->dbgFxBypass = false;
        }
        TK_CHECK(t[0] < t[1] && t[1] < t[2] && t[0] < 0.05, "ATTACK times %.3f %.3f %.3f", t[0], t[1], t[2]);
        std::printf("macros: Glass Pad attack (to -3 dB) at ATTACK 0/0.5/1 = %.3f / %.3f / %.3f s\n", t[0], t[1], t[2]);
    }
    // release: after note-off the voice is gone within release * 1.05 + 5 ms
    for (int it = 0; it < items(); ++it) {
        if (!tk::mine(it)) continue;
        const int p = patchOf(it);
        s.item(it);
        const pk::PatchDef& d = P(p);
        const double rel = (d.l1.dca.relMs >= 0 ? d.l1.dca.relMs : d.relMs) * 0.001;
        const double kf = std::exp2(-std::max(d.l1.kfA, d.l2.kfA) / 9.0 * (testNotes(p)[0] - 60.0) / 24.0);
        render(s.core.get(), hold(testNotes(p), 0, 0), (size_t)(0.5 * kFs));
        size_t t = 0;
        Vec dummy;
        std::vector<MidiEvent> offs;
        for (int n : testNotes(p)) offs.push_back(tk::noteOff(0, n));
        renderHook(s.core.get(), offs, (size_t)((rel * std::max(kf, 1.0) * 1.05 + 0.2) * kFs), 16, &dummy, 0.0, [&](size_t pos, Transport&) {
            if (!t && pos > 0 && s.eng->activeVoices() == 0) t = pos;
        });
        const double limit = rel * std::max(kf, 1.0) * 1.05 + 0.005 + 16 / kFs;
        TK_CHECK(t > 0 && t / kFs <= limit, "%s: voice still on %.3f s after note-off (release %.3f)", d.name, t / kFs, rel);
    }
    std::printf("macros: BRIGHT raises the centroid on every patch (%d violations), time macros monotonic, releases on time\n", bad);
}

// ---- tempo sync
std::vector<double> risingEdges(const std::vector<float>& g) {
    std::vector<double> e;
    for (size_t i = 1; i < g.size(); ++i)
        if (g[i - 1] < 0.5f && g[i] >= 0.5f) e.push_back((double)(i - 1) + (0.5 - g[i - 1]) / (g[i] - g[i - 1]));
    return e;
}
void testTempo() {
    Synth s;
    const int gp = findPatch("Gate Pad");
    for (double bpm : {120.0, 97.0, 174.0}) {
        s.patch(gp);
        const size_t len = (size_t)(16 * 4 * 60.0 / bpm * kFs);   // 16 bars
        std::vector<float> g(len);
        s.eng->dbgGate = g.data(); s.eng->dbgGateLen = len; s.eng->dbgGatePos = 0;
        render(s.core.get(), hold({60}, 0, 0), len, nullptr, 128, bpm);
        s.eng->dbgGate = nullptr;
        auto e = risingEdges(g);
        const double period = 0.25 * 60.0 / bpm * kFs, slew = 0.0015 * kFs - 1.0;   // ramp reaches 0.5 on its 72nd sample
        double worst = 0;
        for (size_t k = 0; k < e.size(); ++k) {
            const double expect = std::round((e[k] - slew) / period) * period + slew;
            worst = std::max(worst, std::fabs(e[k] - expect));
        }
        TK_CHECK(e.size() >= 60 && worst <= 1.0, "gate at %.0f bpm: %zu edges, worst %.2f samples off grid", bpm, e.size(), worst);
        std::printf("tempo: gate 1/16 at %.0f bpm, %zu edges over 16 bars, worst %.2f samples off the grid\n", bpm, e.size(), worst);
    }
    // ppq jump (loop / locate) and the mod-wheel 1/32 switch stay on the grid
    {
        s.patch(gp);
        const size_t len = (size_t)(4 * kFs);
        std::vector<float> g(len);
        s.eng->dbgGate = g.data(); s.eng->dbgGateLen = len; s.eng->dbgGatePos = 0;
        std::vector<MidiEvent> ev = hold({60}, 0, 0);
        ev.push_back(tk::cc((int)(2 * kFs), 1, 127));
        renderHook(s.core.get(), ev, len, 128, nullptr, 120.0, [&](size_t pos, Transport& t) {
            if (pos >= (size_t)kFs) t.ppq += 3.37;   // jump
        });
        s.eng->dbgGate = nullptr;
        auto e = risingEdges(g);
        const double slew = 0.0015 * kFs - 1.0;
        double worst = 0;
        int fast = 0;
        for (double x : e) {
            if (x < kFs + 2000) continue;
            const double ppq = (x - slew) / kFs * 2.0 + 3.37;
            const double div = x > 2 * kFs + 0.1 * kFs ? 0.125 : 0.25;
            if (div < 0.2) ++fast;
            const double ph = ppq / div - std::round(ppq / div);
            worst = std::max(worst, std::fabs(ph * div / 2.0 * kFs));
        }
        TK_CHECK(worst <= 1.0 && fast > 20, "gate after ppq jump / 1/32 switch: worst %.2f samples, %d fast edges", worst, fast);
        std::printf("tempo: after a ppq jump and the mod-wheel 1/32 switch the gate stays on the grid (worst %.2f samples)\n", worst);
    }
    // synced delay: dotted 1/8 on Reso Pluck
    {
        const int rp = findPatch("Reso Pluck");
        for (double bpm : {120.0, 97.0, 174.0, 0.0}) {
            const double T = 0.75 * 60.0 / (bpm > 0 ? bpm : 120.0);
            const size_t len = (size_t)((T + 0.3) * kFs);
            s.patch(rp);
            s.core->setParam(pSpace, 0.0f);
            s.core->setParam(pRelease, 0.0f);
            Vec dry = render(s.core.get(), hold({72}, 0, (size_t)(0.03 * kFs)), len, nullptr, 128, bpm);
            s.patch(rp);
            s.core->setParam(pRelease, 0.0f);
            Vec wet = render(s.core.get(), hold({72}, 0, (size_t)(0.03 * kFs)), len, nullptr, 128, bpm);
            TK_CHECK(std::fabs(s.eng->delaySeconds() - T) < 1e-5, "delay time %.5f vs %.5f", s.eng->delaySeconds(), T);
            // correlate the wet-dry difference with the dry note
            const size_t W = (size_t)(0.05 * kFs);
            double best = -1e30;
            int bestLag = 0;
            for (int lag = (int)((T - 0.02) * kFs); lag <= (int)((T + 0.02) * kFs); ++lag) {
                double acc = 0;
                for (size_t i = 0; i < W; ++i) acc += (double)dry[i] * (wet[i + lag] - dry[i + lag]);
                if (acc > best) { best = acc; bestLag = lag; }
            }
            TK_CHECK(std::abs(bestLag - (int)std::lround(T * kFs)) <= 1, "delay echo at %d samples, want %ld (bpm %.0f)", bestLag,
                     std::lround(T * kFs), bpm);
            std::printf("tempo: dotted-1/8 delay at %s: echo at %.2f ms (want %.2f)\n", bpm > 0 ? std::to_string((int)bpm).c_str() : "stopped",
                        bestLag / kFs * 1000.0, T * 1000.0);
        }
    }
}

// ---- sample rates and block sizes
void testRatesBlocks() {
    double worstDb = 0, worstCents = 0;
    std::vector<double> ref(N());
    for (double fs : {48000.0, 44100.0, 96000.0}) {
        Synth s(fs);
        for (int p = 0; p < N(); ++p) {
            if (!tk::mine(p)) continue;
            s.patch(p);
            Vec R;
            const size_t len = (size_t)(1.0 * fs);
            std::vector<MidiEvent> ev;
            for (int n : testNotes(p)) ev.push_back(tk::noteOn(0, n, 100));
            Vec L = tk::runSynth(s.core.get(), ev, len, 256, &R, 0.0, fs);
            TK_CHECK(tk::allFinite(L) && tk::allFinite(R), "%s not finite at %.0f", P(p).name, fs);
            const double r = db(rms(L, (size_t)(0.05 * fs), len));
            if (fs == 48000.0) ref[p] = r;
            else {
                worstDb = std::max(worstDb, std::fabs(r - ref[p]));
                TK_CHECK(std::fabs(r - ref[p]) < 1.5, "%s: level at %.0f Hz differs by %.2f dB", P(p).name, fs, r - ref[p]);
            }
        }
        // pitch at this rate
        if (!tk::once()) continue;
        s.patch(findPatch("Digi Strings"));
        s.eng->dbgNoLfo = s.eng->dbgFxBypass = true;
        Vec L = tk::runSynth(s.core.get(), {tk::noteOn(0, 57)}, (size_t)(1.0 * fs), 256, nullptr, 0.0, fs);
        const double m = tk::pitchAutocorr(L, (size_t)(0.5 * fs), (size_t)(0.4 * fs), fs);
        const double c = 1200 * std::log2(m / 220.0);
        worstCents = std::max(worstCents, std::fabs(c));
        TK_CHECK(std::fabs(c) < 3.0, "pitch at %.0f Hz: %.2f cents", fs, c);
    }
    std::printf("rates: 44.1/48/96 kHz finite, level within %.2f dB of 48k, pitch within %.2f cents\n", worstDb, worstCents);
    // block sizes 1 / 64 / 4096 give the same output as 128
    double worstDiff = 0;
    for (int p : {0, 9, 16, 22, 24, 29, 34}) {
        if (!tk::mine(p)) continue;
        Synth s;
        s.patch(p);
        std::vector<MidiEvent> ev = hold({48, 55, 60}, 100, (size_t)(0.6 * kFs));
        ev.push_back(tk::noteOn(30000, 64));
        ev.push_back(tk::cc(20000, 1, 90));
        ev.push_back(tk::pitchBend(25000, 0.3f));
        Vec R0;
        Vec L0 = render(s.core.get(), ev, (size_t)kFs, &R0, 128, 120.0);
        for (int b : {1, 64, 4096}) {
            s.patch(p);
            Vec R1;
            Vec L1 = render(s.core.get(), ev, (size_t)kFs, &R1, b, 120.0);
            double d = 0;
            for (size_t i = 0; i < L0.size(); ++i) d = std::max(d, (double)std::max(std::fabs(L0[i] - L1[i]), std::fabs(R0[i] - R1[i])));
            worstDiff = std::max(worstDiff, d);
            TK_CHECK(d < 1e-4, "%s: block %d differs from 128 by %.2e", P(p).name, b, d);
        }
    }
    std::printf("blocks: sizes 1/64/4096 match 128 within %.1e\n", worstDiff);
}

// ---- old projects: states saved by v1.0 (23 patches, 11 params, Patch = index / 22) BEFORE the patch
// list grew. Every program with its macros set to a distinct pattern, plus one whose Patch was changed
// by automation only. They must reopen on the same patch with the same macros, and Patch automation
// recorded in such a project (values i / 22) must keep choosing patch i.
void testOldProjects() {
    static const char* const kV10States[] = {
        "5453564c010000000b0000000000000000000000abaa0a3eabaa8a3e0000d03eabaa0a3f55552d3f0000503fabaa723f5555953d5555553e00000000",  // 0 PD Bass
        "5453564c010000000b000000010000005555953d5555553e0000b03e5555f53e55551d3f0000403fabaa623fabaa2a3c5555153e0000903e8c2e3a3d",  // 1 Reso Bass
        "5453564c010000000b000000020000005555153e0000903e5555d53e55550d3f0000303fabaa523f5555753fabaaaa3d0000603e5555b53e8c2eba3d",  // 2 Sub Pulse
        "5453564c010000000b000000030000000000603e5555b53eabaafa3e0000203fabaa423f5555653fabaaaa3c0000203e5555953eabaada3ee9a20b3e",  // 3 Riddim Bass
        "5453564c010000000b000000040000005555953eabaada3e0000103fabaa323f5555553f0000783f0000c03dabaa6a3eabaaba3e0000003f8c2e3a3e",  // 4 Ring Bass
        "5453564c010000000b00000005000000abaaba3e0000003fabaa223f5555453f0000683f0000003dabaa2a3eabaa9a3e0000e03eabaa123f2fba683e",  // 5 Reso Lead
        "5453564c010000000b000000060000000000e03eabaa123f5555353f0000583fabaa7a3f5555d53d5555753e0000c03eabaa023f5555253fe9a28b3e",  // 6 Noise Lead
        "5453564c010000000b00000007000000abaa023f5555253f0000483fabaa6a3fabaa2a3d5555353e0000a03e5555e53e5555153f0000383fbae8a23e",  // 7 Toy Lead
        "5453564c010000000b000000080000005555153f0000383fabaa5a3f55557d3fabaaea3d0000803e5555c53e5555053f0000283fabaa4a3f8c2eba3e",  // 8 Synth Reed
        "5453564c010000000b000000090000000000283fabaa4a3f55556d3f5555553d0000403e5555a53eabaaea3e0000183fabaa3a3f55555d3f5d74d13e",  // 9 Digi EP
        "5453564c010000000b0000000a000000abaa3a3f55555d3f0000803f0000003e5555853eabaaca3e0000083fabaa2a3f55554d3f0000703f2fbae83e",  // 10 Vibes
        "5453564c010000000b0000000b00000055554d3f0000703f0000803dabaa4a3eabaaaa3e0000f03eabaa1a3f55553d3f0000603f000000000000003f",  // 11 Harpsi
        "5453564c010000000b0000000c0000000000603f00000000abaa0a3eabaa8a3e0000d03eabaa0a3f55552d3f0000503fabaa723f5555953de9a20b3f",  // 12 Toy Piano
        "5453564c010000000b0000000d000000abaa723f5555953d5555553e0000b03e5555f53e55551d3f0000403fabaa623fabaa2a3c5555153ed145173f",  // 13 Home Organ
        "5453564c010000000b0000000e000000abaa2a3c5555153e0000903e5555d53e55550d3f0000303fabaa523f5555753fabaaaa3d0000603ebae8223f",  // 14 Ring Clav
        "5453564c010000000b0000000f000000abaaaa3d0000603e5555b53eabaafa3e0000203fabaa423f5555653fabaaaa3c0000203e5555953ea38b2e3f",  // 15 Digi Brass
        "5453564c010000000b000000100000000000203e5555953eabaada3e0000103fabaa323f5555553f0000783f0000c03dabaa6a3eabaaba3e8c2e3a3f",  // 16 Glass Pad
        "5453564c010000000b00000011000000abaa6a3eabaaba3e0000003fabaa223f5555453f0000683f0000003dabaa2a3eabaa9a3e0000e03e74d1453f",  // 17 Digi Strings
        "5453564c010000000b00000012000000abaa9a3e0000e03eabaa123f5555353f0000583fabaa7a3f5555d53d5555753e0000c03eabaa023f5d74513f",  // 18 Dark Choir
        "5453564c010000000b000000130000000000c03eabaa023f5555253f0000483fabaa6a3fabaa2a3d5555353e0000a03e5555e53e5555153f46175d3f",  // 19 Vapor Pad
        "5453564c010000000b000000140000005555e53e5555153f0000383fabaa5a3f55557d3fabaaea3d0000803e5555c53e5555053f0000283f2fba683f",  // 20 PD Bell
        "5453564c010000000b000000150000005555053f0000283fabaa4a3f55556d3f5555553d0000403e5555a53eabaaea3e0000183fabaa3a3f175d743f",  // 21 Reso Pluck
        "5453564c010000000b000000160000000000183fabaa3a3f55555d3f0000803f0000003e5555853eabaaca3e0000083fabaa2a3f55554d3f0000803f",  // 22 Gate Pad
        "5453564c010000000b000000000000000000003f0000003f0000003f0000003f0000003f0000003f0000003f0000003f0000003f0000003f2fba683e",  // automated Patch -> 5
    };
    auto unhex = [](const char* h) {
        std::vector<uint8_t> b;
        for (size_t i = 0; h[i] && h[i + 1]; i += 2) b.push_back((uint8_t)std::stoi(std::string(h + i, 2), nullptr, 16));
        return b;
    };
    const int nOld = (int)(sizeof kV10States / sizeof kV10States[0]);
    int ok = 0;
    for (int r = 0; r < nOld; ++r) {
        const std::vector<uint8_t> st = unhex(kV10States[r]);
        uint32_t nParams = 0;
        std::memcpy(&nParams, st.data() + 8, 4);
        TK_CHECK(nParams == 11 && st.size() == 16 + 4 * 11, "v1.0 state %d malformed", r);
        const int want = r < nOld - 1 ? r : 5;
        Synth s;
        s.core->loadProgram(17);   // something else first: the load must replace it
        TK_CHECK(s.core->loadState(st.data(), st.size()), "v1.0 state %d not accepted", r);
        const int got = pk::patchIndexOf(s.core->param(pPatch), s.core->param(pPatchMap));
        TK_CHECK(got == want, "v1.0 state %d reopens on patch %d (%s), expected %d (%s)", r, got, P(got).name, want, P(want).name);
        bool macros = true;
        for (int i = 0; i <= pVolume; ++i) {
            float v;
            std::memcpy(&v, st.data() + 16 + 4 * i, 4);
            macros = macros && s.core->param(i) == v;
        }
        TK_CHECK(macros, "v1.0 state %d: macro values changed", r);
        TK_CHECK(s.core->param(pPatchMap) == 0.0f, "v1.0 state %d: not in v1.0-list mode", r);
        char nm[64];
        s.core->formatParam(pPatch, s.core->param(pPatch), nm, sizeof nm);
        TK_CHECK(!std::strcmp(nm, P(want).name), "v1.0 state %d: host shows %s", r, nm);
        render(s.core.get(), {}, 2048);
        TK_CHECK(plastikeysEngine(s.core.get())->currentPatch() == want, "v1.0 state %d: engine plays patch %d", r,
                 plastikeysEngine(s.core.get())->currentPatch());
        const auto st2 = s.core->saveState();
        Synth s2;
        TK_CHECK(s2.core->loadState(st2.data(), st2.size()) && s2.core->saveState() == st2 &&
                 pk::patchIndexOf(s2.core->param(pPatch), s2.core->param(pPatchMap)) == want, "v1.0 state %d: resaved state not stable", r);
        ok += got == want && macros;
    }
    // Patch automation recorded in a v1.0 project (values i / 22) replays onto the same patches
    int autoOk = 0;
    {
        const std::vector<uint8_t> st = unhex(kV10States[0]);
        Synth s;
        s.core->loadState(st.data(), st.size());
        for (int i = 0; i < 23; ++i) {
            s.core->setParam(pPatch, (float)i / 22.0f);
            render(s.core.get(), {}, 1024);
            autoOk += plastikeysEngine(s.core.get())->currentPatch() == i;
        }
        TK_CHECK(autoOk == 23, "v1.0 Patch automation: %d/23 points play the recorded patch", autoOk);
        // choosing a patch in the editor (a program) switches to the current list: all patches reachable
        s.core->loadProgram(N() - 1);
        TK_CHECK(s.core->param(pPatchMap) == 1.0f && pk::patchIndexOf(s.core->param(pPatch), s.core->param(pPatchMap)) == N() - 1,
                 "program load leaves v1.0 mode");
    }
    // current states: never remapped, every patch including the appended one; automation by value too
    int curOk = 0;
    for (int p = 0; p < N(); ++p) {
        Synth a, b;
        a.core->loadProgram(p);
        const auto st = a.core->saveState();
        TK_CHECK(b.core->loadState(st.data(), st.size()) && b.core->currentProgram() == p && b.core->param(pPatchMap) == 1.0f,
                 "v1.1 state of patch %d reopens on %d", p, b.core->currentProgram());
        b.core->setParam(pPatch, 0.0f);
        b.core->setParam(pPatch, pk::patchValue(p));
        curOk += pk::patchIndexOf(b.core->param(pPatch), b.core->param(pPatchMap)) == p && b.core->currentProgram() == p;
    }
    TK_CHECK(curOk == N(), "current grid: %d/%d patches by value", curOk, N());
    {
        Synth a;
        char nm[64];
        a.core->formatParam(pPatch, 1.0f, nm, sizeof nm);
        TK_CHECK(!std::strcmp(nm, P(N() - 1).name), "spare slot shows %s", nm);
    }
    std::printf("old projects: %d/%d v1.0 states reopen on the same patch with the same macros; v1.0 Patch automation %d/23; current states %d/%d\n", ok, nOld, autoOk, curOk, N());
}

// ---- Fretless (v1.1): the gestures that make a fretless line
void testFretless(bool classic) {
    const int p = findPatch("Fretless");
    TK_CHECK(p == 23, "Fretless moved (stored Patch values select by position)");
    auto dry = [&](const std::vector<MidiEvent>& ev, size_t len) {
        Synth s;
        if (classic) s.classic(p); else s.patch(p);
        s.core->setParam(pChorus, 0.0f);
        s.core->setParam(pSpace, 0.0f);
        return render(s.core.get(), ev, len);
    };
    // level (dB) of harmonics k0..k1 of f in x[a, a + n) (Hann-windowed DFT at each harmonic)
    auto harm = [](const Vec& x, size_t a, size_t n, double f, int k0, int k1) {
        double e = 0;
        for (int k = k0; k <= k1; ++k) {
            const double w = 2.0 * 3.14159265358979 * f * k / kFs;
            double re = 0, im = 0;
            for (size_t i = 0; i < n; ++i) {
                const double h = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * (double)i / (double)(n - 1));
                re += x[a + i] * h * std::cos(w * (double)i); im -= x[a + i] * h * std::sin(w * (double)i);
            }
            e += re * re + im * im;
        }
        return 10.0 * std::log10(e + 1e-30);
    };
    const double e2 = 82.4069;   // MIDI 52 sounds E2 (the patch is an octave down)
    const size_t sec = (size_t)kFs;
    // 1. "mwah": upper harmonics (5-10) bloom after a dark onset and settle again; harder = more bloom
    for (int i = 0; i < 2; ++i) {
        const Vec x = dry(hold({52}, 0, 2 * sec, i ? 120 : 80), 2 * sec);
        const size_t n = (size_t)(0.03 * kFs);
        const double up0 = harm(x, 0, n, e2, 5, 10) - harm(x, 0, n, e2, 1, 1);
        const double up1 = harm(x, (size_t)(0.12 * kFs), n, e2, 5, 10) - harm(x, (size_t)(0.12 * kFs), n, e2, 1, 1);
        const double up2 = harm(x, (size_t)(1.2 * kFs), n, e2, 5, 10) - harm(x, (size_t)(1.2 * kFs), n, e2, 1, 1);
        std::printf("fretless vel %d: harmonics 5-10 re H1 %.1f dB (0-30 ms) -> %.1f dB (120 ms) -> %.1f dB (1.2 s)\n", i ? 120 : 80, up0, up1, up2);
        TK_CHECK(up1 > up0 + 8.0, "Fretless: no mwah bloom (%.1f -> %.1f dB)", up0, up1);
        TK_CHECK(up2 < up1 - 2.0, "Fretless: the bloom does not settle (%.1f -> %.1f dB)", up1, up2);
    }
    // 1b. the "mwah" is a vowel-like formant (the RESO line), not just a filter opening: a harmonic stands
    //     at least 4 dB above both of its second neighbours while the note blooms (60-300 ms), then relaxes
    for (int note : {40, 52}) {
        const Vec x = dry(hold({note}, 0, 2 * sec, 80), 2 * sec);
        const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0) / 2.0;   // sounds an octave down
        auto bump = [&](double t, int& at) {
            const size_t a = (size_t)(t * kFs), n = (size_t)(std::max(0.06, 6.0 / f0) * kFs);
            double h[24];
            const double h1 = harm(x, a, n, f0, 1, 1);
            for (int k = 1; k <= 23; ++k) h[k] = harm(x, a, n, f0, k, k) - h1;
            double best = -99;
            at = 0;
            for (int k = 4; k <= 21; ++k)
                if (h[k] > -30.0 && h[k] - std::max(h[k - 2], h[k + 2]) > best) { best = h[k] - std::max(h[k - 2], h[k + 2]); at = k; }
            return best;
        };
        double peak = -99, late;
        int peakAt = 0, lateAt = 0;
        for (double t = 0.06; t <= 0.3; t += 0.03) {
            int k;
            const double b = bump(t, k);
            if (b > peak) { peak = b; peakAt = k; }
        }
        late = bump(1.4, lateAt);
        std::printf("fretless note %d: formant %.1f dB above its neighbours at H%d (%.0f Hz) during the bloom, %.1f dB at 1.4 s\n",
                    note, peak, peakAt, peakAt * f0, late);
        TK_CHECK(peak >= 4.0 && peakAt * f0 > 250.0 && peakAt * f0 < 1000.0, "Fretless note %d: no mwah formant (%.1f dB at %.0f Hz)", note, peak,
                 peakAt * f0);
        TK_CHECK(late < peak - 4.0, "Fretless note %d: the formant does not relax (%.1f -> %.1f dB)", note, peak, late);
    }
    // 2. soft finger attack: the onset takes a few ms, no pick click
    {
        const Vec x = dry(hold({52}, 0, sec), sec / 2);
        double pk = 0;
        for (size_t i = 0; i < (size_t)(0.1 * kFs); ++i) pk = std::max(pk, (double)std::fabs(x[i]));
        size_t t50 = 0;
        while (t50 < x.size() && std::fabs(x[t50]) < 0.5 * pk) ++t50;
        std::printf("fretless: onset reaches half of its peak after %.1f ms\n", 1000.0 * t50 / kFs);
        TK_CHECK(t50 > (size_t)(0.003 * kFs), "Fretless onset too hard (%.1f ms)", 1000.0 * t50 / kFs);
    }
    // 3. slides: an overlapping (legato) 4th glides in ~96 ms (230 ms / octave, linear); a detached note jumps.
    //    Pitch is tracked on the fundamental only (four one-poles at 130 Hz): the moving "mwah" formant
    //    would otherwise bias the autocorrelation by about half a semitone.
    auto fundamental = [](Vec x) {
        const float g = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * 130.0 / kFs));
        float s[4] = {};
        for (float& v : x) {
            float in = v;
            for (float& st : s) { st += g * (in - st); in = st; }
            v = in;
        }
        return x;
    };
    {
        std::vector<MidiEvent> ev = {tk::noteOn(0, 52, 100), tk::noteOn((int)(0.5 * kFs), 57, 100), tk::noteOff((int)(0.5 * kFs) + 1, 52),
                                     tk::noteOff((int)(1.2 * kFs), 57)};
        const Vec x = fundamental(dry(ev, (size_t)(1.2 * kFs)));
        auto st = [&](double t) { return 12.0 * std::log2(tk::pitchAutocorr(x, (size_t)(t * kFs), (size_t)(0.04 * kFs), kFs, 60, 160) / e2); };
        const double mid = st(0.53), end = st(0.70);
        // arrival: first 10 ms step whose pitch is within 0.1 st of the A
        double arrive = -1;
        for (double t = 0.5; t < 0.8 && arrive < 0; t += 0.005)   // 30 ms windows, arrival = window centre
            if (std::fabs(12.0 * std::log2(tk::pitchAutocorr(x, (size_t)(t * kFs), (size_t)(0.03 * kFs), kFs, 60, 160) / e2) - 5.0) < 0.1)
                arrive = (t + 0.015 - 0.5) * 1000.0;
        std::printf("fretless legato 4th arrives after %.0f ms (230 ms per octave: 96 ms)\n", arrive);
        TK_CHECK(arrive > 60.0 && arrive < 140.0, "Fretless 4th slide arrives after %.0f ms", arrive);
        std::printf("fretless legato slide E->A: %.2f st at 30-70 ms, %.2f st at 200-240 ms\n", mid, end);
        TK_CHECK(mid > 0.8 && mid < 4.2 && std::fabs(end - 5.0) < 0.15, "Fretless slide %.2f / %.2f st", mid, end);
        std::vector<MidiEvent> ev2 = {tk::noteOn(0, 52, 100), tk::noteOff((int)(0.4 * kFs), 52), tk::noteOn((int)(0.5 * kFs), 57, 100),
                                      tk::noteOff((int)(1.2 * kFs), 57)};
        const Vec y = fundamental(dry(ev2, (size_t)(1.2 * kFs)));
        const double jump = 12.0 * std::log2(tk::pitchAutocorr(y, (size_t)(0.55 * kFs), (size_t)(0.04 * kFs), kFs, 60, 160) / e2);
        TK_CHECK(std::fabs(jump - 5.0) < 0.15, "Fretless detached note glides (%.2f st)", jump);
    }
    // 4. finger vibrato only on long notes: none in the first 300 ms, a few cents after a second
    {
        Vec x = dry(hold({52}, 0, 3 * sec), 3 * sec);
        // fundamental only (two one-poles at 120 Hz): the mwah's moving upper harmonics would bias the estimate
        const float g = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * 120.0 / kFs));
        float s1 = 0, s2 = 0;
        for (float& v : x) { s1 += g * (v - s1); s2 += g * (s1 - s2); v = s2; }
        auto dev = [&](double t0, double t1) {
            double lo = 1e9, hi = -1e9;
            for (double t = t0; t < t1; t += 0.02) {
                const double c = 1200.0 * std::log2(tk::pitchAutocorr(x, (size_t)(t * kFs), (size_t)(0.05 * kFs), kFs, 60, 120) / e2);
                lo = std::min(lo, c); hi = std::max(hi, c);
            }
            return hi - lo;
        };
        const double early = dev(0.1, 0.35), late = dev(1.5, 2.5);
        std::printf("fretless vibrato: %.1f ct p-p early, %.1f ct p-p after 1.5 s\n", early, late);
        TK_CHECK(early < 4.0 && late > 8.0, "Fretless vibrato %.1f / %.1f ct", early, late);
    }
}

// ---- mono / legato: an overlapped repeat of the same key (on E, on E, off E) keeps the new note
// sounding until its own note-off; poly patches are unchanged (v1.1 engine fix)
void testMonoRepeat() {
    for (const char* name : {"PD Bass", "Fretless"}) {
        Synth s;
        s.patch(findPatch(name));
        s.core->setParam(pChorus, 0.0f);
        s.core->setParam(pSpace, 0.0f);
        const int f = (int)(0.273 * kFs);
        std::vector<MidiEvent> ev = {tk::noteOn(0, 40, 100), tk::noteOn(f, 40, 100), tk::noteOff(f + (int)(0.01 * kFs), 40),
                                     tk::noteOff((int)(0.8 * kFs), 40)};
        const Vec x = render(s.core.get(), ev, (size_t)(1.6 * kFs));
        const double a = tk::rmsDb(x, (size_t)(0.35 * kFs), (size_t)(0.45 * kFs));
        const double b = tk::rmsDb(x, (size_t)(0.6 * kFs), (size_t)(0.75 * kFs));
        const double c = tk::rmsDb(x, (size_t)(1.4 * kFs), (size_t)(1.6 * kFs));
        std::printf("mono repeat %-8s: %.1f dB after the first note-off, %.1f dB before the second, %.1f dB after it\n", name, a, b, c);
        TK_CHECK(a > -40.0 && b > -40.0, "%s: overlapped repeat cut by the old note-off (%.1f / %.1f dB)", name, a, b);
        TK_CHECK(c < b - 30.0, "%s: note stuck after the second note-off (%.1f dB)", name, c);
    }
}

// ---- state round-trip, determinism
void testState() {
    Synth a;
    a.core->loadProgram(7);
    std::mt19937 rng(7);
    for (int k = 0; k < kNumParams; ++k) if (k != pPatch && k != pPatchMap && k != pResponse) a.core->setParam(k, std::uniform_real_distribution<float>(0, 1)(rng));
    const std::vector<uint8_t> st = a.core->saveState();
    Synth b;
    TK_CHECK(b.core->loadState(st.data(), st.size()), "loadState failed");
    for (int k = 0; k < kNumParams; ++k) TK_CHECK(a.core->param(k) == b.core->param(k), "param %d not restored", k);
    TK_CHECK(b.core->currentProgram() == 7, "program not restored");
    a.core->reset(); b.core->reset();
    std::vector<MidiEvent> ev = hold({48, 52, 55}, 0, 20000);
    Vec A = render(a.core.get(), ev, 48000), B = render(b.core.get(), ev, 48000);
    TK_CHECK(A == B, "restored instance renders differently");
    // an older state (only the 10 knobs saved) leaves Patch at its default
    std::vector<uint8_t> old(st.begin(), st.end() - 4);
    uint32_t n = 10;
    std::memcpy(old.data() + 8, &n, 4);
    Synth c;
    c.core->setParam(pPatch, 0.0f);
    TK_CHECK(c.core->loadState(old.data(), old.size()), "old state rejected");
    TK_CHECK(c.core->param(pPatch) == 0.0f && c.core->param(3) == a.core->param(3), "old state not applied as expected");
    // determinism across fresh instances
    Synth d1, d2;
    d1.patch(16); d2.patch(16);
    TK_CHECK(render(d1.core.get(), ev, 30000) == render(d2.core.get(), ev, 30000), "fresh instances differ");
    std::printf("state: round-trip exact (patch + knobs, renders identical), older state loads, deterministic\n");
}

// ---- stress
void testStress() {
    Synth s;
    std::mt19937 rng(1234);
    auto U = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    const int blocks[] = {1, 7, 128, 4096, 0, 333, 64};
    double total = 0, pk = 0;
    bool finite = true;
    std::vector<float> l(4096), r(4096), z(4096, 0.f);
    double fs = kFs;
    while (total < 60.0) {
        if (U(0, 1) < 0.004f) { fs = U(0, 1) < 0.5f ? 44100.0 : (U(0, 1) < 0.5f ? 96000.0 : 48000.0); s.core->prepare(fs, 4096); }
        const int n = blocks[rng() % 7];
        for (int k = 0; k < kNumParams; ++k) if (U(0, 1) < 0.3f) s.core->setParam(k, U(0, 1));
        std::vector<MidiEvent> ev;
        const int ne = rng() % 4;
        for (int k = 0; k < ne; ++k) {
            const int off = n > 0 ? (int)(rng() % n) : 0;
            const int t = rng() % 7;
            if (t <= 2) ev.push_back(tk::noteOn(off, 24 + rng() % 84, 1 + rng() % 127));
            else if (t == 3) ev.push_back(tk::noteOff(off, 24 + rng() % 84));
            else if (t == 4) ev.push_back(tk::pitchBend(off, U(-1, 1)));
            else if (t == 5) ev.push_back(tk::cc(off, (const int[]){1, 11, 74}[rng() % 3], rng() % 128));
            else ev.push_back(tk::cc(off, 64, rng() % 2 ? 127 : 0));
        }
        if (U(0, 1) < 0.01f) ev.push_back(tk::cc(0, 120 + (rng() % 2) * 3, 0));
        std::sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
        Transport t;
        t.valid = U(0, 1) < 0.8f; t.playing = U(0, 1) < 0.7f; t.bpm = U(40, 240); t.ppq = total * 2.0;
        s.core->setTransport(t);
        s.core->setMidi(ev.data(), (int)ev.size());
        const float* ins[2] = {z.data(), z.data()};
        float* outs[2] = {l.data(), r.data()};
        s.core->process(ins, outs, n);
        s.core->setMidi(nullptr, 0);
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(l[i]) || !std::isfinite(r[i])) finite = false;
            pk = std::max(pk, (double)std::max(std::fabs(l[i]), std::fabs(r[i])));
        }
        total += n / fs;
        if (U(0, 1) < 0.002f) { std::vector<MidiEvent> none; s.core->setMidi(none.data(), 0); s.core->process(ins, outs, 0); }
    }
    TK_CHECK(finite, "stress: non-finite output");
    TK_CHECK(pk < 1.0, "stress: peak %.3f", pk);
    std::printf("stress: 60 s random automation/MIDI/blocks/rates: finite, peak %.3f\n", pk);
}

// ---- crunch
void testCrunch() {
    Synth s;
    s.classic(findPatch("Toy Lead"));
    s.core->setParam(pCrunch, 1.0f);
    render(s.core.get(), hold({60}, 0, 0), 9600);
    const pk::Crunch& c = s.eng->crunch();
    TK_CHECK(std::fabs(c.rateHz() - 9380.0f) < 0.005f * 9380.0f, "crunch rate %.1f Hz", c.rateHz());
    TK_CHECK(std::fabs(c.stepSize() - 1.0f / 128.0f) < 1e-7f, "crunch step %.6f", c.stepSize());
    const long h0 = c.holds();
    render(s.core.get(), {}, 48000);
    const double hz = (double)(c.holds() - h0);
    TK_CHECK(std::fabs(hz - 9380.0) < 0.005 * 9380.0, "measured hold rate %.0f Hz", hz);
    s.core->setParam(pCrunch, 0.0f);
    render(s.core.get(), {}, 4800);
    TK_CHECK(c.amount() == 0.0f, "crunch 0 is not off");
    // bit-exact bypass: crunch 0 on a crunch patch == the same patch rendered with crunch forced off
    {
        Synth a, b;
        a.patch(findPatch("Toy Lead")); b.patch(findPatch("Toy Lead"));
        a.core->setParam(pCrunch, 0.0f); b.core->setParam(pCrunch, 0.0f);
        std::vector<MidiEvent> ev = hold({60, 67}, 0, 20000);
        TK_CHECK(render(a.core.get(), ev, 30000) == render(b.core.get(), ev, 30000), "crunch bypass not deterministic");
    }
    // silence stays silent (no hiss, no denormal build-up), idle costs nothing
    s.patch(findPatch("Vapor Pad"));
    render(s.core.get(), hold({48, 55}, 0, 4800), 48000);
    Vec L = render(s.core.get(), {}, (size_t)(12 * kFs));
    const double tail = tk::peakAbs(L, (size_t)(11 * kFs));
    TK_CHECK(tail < 1e-6, "Vapor Pad tail after 12 s silence: %.2e", tail);
    std::printf("crunch: 9.38 kHz / 8-bit at full, exact bypass at 0; silence after tails = %.1e\n", tail);
}

// ---- CPU (< 8 % with 8 voices held)
void testCpu() {
    double worst = 0, worst12 = 0;
    std::string worstName;
    const std::vector<int> eight = {48, 52, 55, 59, 62, 65, 69, 72};
    std::vector<int> twelve = eight;
    for (int n : {38, 43, 76, 79}) twelve.push_back(n);
    std::printf("cpu (%% of one core, 48 kHz, 8 voices held):");
    for (int p = 0; p < N(); ++p) {
        Synth s;
        s.patch(p);
        double c = 1e9;
        for (int rep = 0; rep < 2; ++rep) { s.core->reset(); c = std::min(c, tk::benchSynth(s.core.get(), kFs, 2.0, eight, 128)); }
        if (p % 6 == 0) std::printf("\n ");
        std::printf(" %s %.2f |", P(p).name, c);
        if (c > worst) { worst = c; worstName = P(p).name; }
        TK_CHECK(c < 8.0, "%s: %.2f %% CPU", P(p).name, c);
        s.core->reset();
        worst12 = std::max(worst12, tk::benchSynth(s.core.get(), kFs, 1.0, twelve, 32));
    }
    Synth s;
    s.patch(0);
    const double idle = tk::benchSynth(s.core.get(), kFs, 2.0, {}, 128);
    std::printf("\ncpu: worst patch %s %.2f %% (8 voices, 128-sample blocks), 12 voices / 32-sample blocks worst %.2f %%, idle %.3f %%\n",
                worstName.c_str(), worst, worst12, idle);
    TK_CHECK(idle < 0.5, "idle CPU %.3f %%", idle);
}


// ---- consistency (review fixes): repeated strikes, re-strike during release, stereo balance, steals,
//      held keys across patch changes, late events while idle, sub-octave, ring aliasing
double goertzelHann(const Vec& x, size_t a, size_t b, double f) {
    double re = 0, im = 0, ws = 0;
    for (size_t i = a; i < b; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * (double)(i - a) / (double)(b - a - 1));
        const double ph = 2.0 * 3.14159265358979 * f * (double)(i - a) / kFs;
        re += x[i] * w * std::cos(ph); im += x[i] * w * std::sin(ph); ws += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / ws;
}
// side energy relative to mid below fc (dB)
double lowSideDb(const Vec& L, const Vec& R, size_t a, size_t b, double fc) {
    synth::Svf fm, fsd;
    for (synth::Svf* f : {&fm, &fsd}) { f->setSampleRate((float)kFs); f->setMode(synth::Svf::LP); f->setQ(0.7071f); f->setCutoff((float)fc); }
    double em = 1e-30, es = 1e-30;
    for (size_t i = 0; i < b && i < L.size(); ++i) {
        const float m = fm.process(0.5f * (L[i] + R[i])), sd = fsd.process(0.5f * (L[i] - R[i]));
        if (i >= a) { em += (double)m * m; es += (double)sd * sd; }
    }
    return 10.0 * std::log10(es / em);
}
void dryVoice(Synth& s, int p) {
    s.patch(p);
    s.eng->dbgNoLfo = s.eng->dbgFxBypass = s.eng->dbgNoNoise = true;
}
void testConsistency() {
    const size_t sec = (size_t)kFs;
    double worstRep = -1, worstRe = -1, worstBal = 0, worstSide = -300;
    std::string wRep, wRe, wBal, wSide;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        Synth s;
        const int note = testNotes(p)[0] + (isBass(p) ? 4 : 0);
        // 1. the same note struck 12 times (each after the last has died away): same level every time
        {
            dryVoice(s, p);
            const double relS = std::min(6.0, P(p).relMs * 0.001 * 2.0 + 0.3);
            const size_t per = (size_t)((0.5 + relS) * kFs);
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 12; ++k) { ev.push_back(tk::noteOn((int)(k * per), note, 100)); ev.push_back(tk::noteOff((int)(k * per + sec / 2), note)); }
            Vec R;
            Vec L = render(s.core.get(), ev, 12 * per, &R);
            Vec M = mono(L, R);
            const double f0 = expectedF0(p, note);
            double mn = 1e9, mx = -1e9, fmn = 1e9, fmx = -1e9;
            for (int k = 0; k < 12; ++k) {
                const size_t a = k * per + (size_t)(0.05 * kFs), b = k * per + (size_t)(0.45 * kFs);
                const double r = db(rms(M, a, b)), g = db(goertzelHann(M, a, b, f0));
                mn = std::min(mn, r); mx = std::max(mx, r); fmn = std::min(fmn, g); fmx = std::max(fmx, g);
            }
            const double spread = std::max(mx - mn, isBass(p) ? fmx - fmn : 0.0);
            if (spread > worstRep) { worstRep = spread; wRep = P(p).name; }
            TK_CHECK(mx - mn < 1.0, "%s: 12 strikes of one note vary by %.2f dB", P(p).name, mx - mn);
            if (isBass(p)) TK_CHECK(fmx - fmn < 1.0, "%s: bass fundamental varies by %.2f dB over 12 strikes", P(p).name, fmx - fmn);
        }
        // 2. re-strike while the note is still releasing: not quieter than the first strike (slow-attack
        //    patches continue from the release level, so they may be louder early on)
        {
            dryVoice(s, p);
            const size_t off = (size_t)(0.6 * kFs), t2 = off + (size_t)(0.04 * kFs);
            Vec R;
            Vec L = render(s.core.get(), {tk::noteOn(0, note, 100), tk::noteOff((int)off, note), tk::noteOn((int)t2, note, 100)}, t2 + sec, &R);
            Vec M = mono(L, R);
            double worst = 0;
            for (auto w : {std::make_pair(0.01, 0.12), std::make_pair(0.2, 0.55)}) {
                const double r1 = db(rms(M, (size_t)(w.first * kFs), (size_t)(w.second * kFs)));
                const double r2 = db(rms(M, t2 + (size_t)(w.first * kFs), t2 + (size_t)(w.second * kFs)));
                worst = std::max(worst, r1 - r2);
                TK_CHECK(r2 > r1 - 1.0, "%s: re-strike during release %.2f dB quieter (%.2f..%.2f s)", P(p).name, r1 - r2, w.first, w.second);
            }
            if (worst > worstRe) { worstRe = worst; wRe = P(p).name; }
        }
        // 3. stereo balance of the dry voice; mono low end through drive / crunch / chorus / ensemble
        //    (SPACE 0: reverb and echo are meant to be wide)
        {
            dryVoice(s, p);
            Vec R;
            Vec L = render(s.core.get(), hold(testNotes(p), 0, 0), sec, &R);
            const double bal = std::fabs(db(rms(L, sec / 10, sec)) - db(rms(R, sec / 10, sec)));
            if (bal > worstBal) { worstBal = bal; wBal = P(p).name; }
            TK_CHECK(bal < 0.5, "%s: dry voice leans %.2f dB to one side", P(p).name, bal);
            s.patch(p);
            s.core->setParam(pSpace, 0.0f);
            L = render(s.core.get(), hold({40}, 0, 0), 2 * sec, &R);
            const double side = lowSideDb(L, R, sec / 2, 2 * sec, 120.0);
            if (side > worstSide) { worstSide = side; wSide = P(p).name; }
            TK_CHECK(side < -20.0, "%s: E2 side below 120 Hz at %.1f dB relative to mid", P(p).name, side);
        }
    }
    std::printf("consistency: 12 repeated strikes vary <= %.2f dB (%s), re-strike in release worst -%.2f dB (%s), dry L/R balance <= %.2f dB (%s), "
                "low side <= %.1f dB (%s)\n", worstRep, wRep.c_str(), worstRe, wRe.c_str(), worstBal, wBal.c_str(), worstSide, wSide.c_str());

    // 4. a 12-note chord landing on 12 pedal-held voices: 12 simultaneous steals, no click
    if (tk::once()) for (const char* name : {"Home Organ", "Glass Pad", "Digi Brass", "Digi Strings"}) {
        Synth s;
        const int p = findPatch(name);
        dryVoice(s, p);
        std::vector<MidiEvent> ev{tk::cc(0, 64, 127)};
        for (int k = 0; k < 12; ++k) { ev.push_back(tk::noteOn(k * 64, 40 + k, 100)); ev.push_back(tk::noteOff(k * 64 + 32, 40 + k)); }
        const size_t t = (size_t)(1.2 * kFs);
        for (int k = 0; k < 12; ++k) ev.push_back(tk::noteOn((int)t, 60 + k, 1));
        Vec R;
        Vec L = render(s.core.get(), ev, t + sec / 4, &R);
        const double steady = maxStep2(L, R, t - sec / 5, t);
        const double step = maxStep2(L, R, t, t + (size_t)(0.004 * kFs));
        // the new chord's own attack, played alone, is allowed
        dryVoice(s, p);
        std::vector<MidiEvent> ev2;
        for (int k = 0; k < 12; ++k) ev2.push_back(tk::noteOn(0, 60 + k, 1));
        Vec R1;
        Vec L1 = render(s.core.get(), ev2, sec / 20, &R1);
        const double fresh = maxStep2(L1, R1, 0, (size_t)(0.004 * kFs));
        TK_CHECK(step <= 1.5 * steady + fresh + 2e-4, "%s: 12 simultaneous steals click: step %.4f vs steady %.4f (fresh %.4f)", name, step, steady, fresh);
        std::printf("steal: %-12s 12 simultaneous steals step %.4f (steady %.4f, chord alone %.4f)\n", name, step, steady, fresh);
    }
    // 5. held keys play on through a patch change (poly and mono targets); released keys do not
    if (tk::once()) {
        Synth s;
        s.patch(findPatch("Digi Strings"));
        const size_t t = sec / 2;
        int during = -1, notesOk = 0;
        renderHook(s.core.get(), hold({48, 52, 55}, 0, 0), sec, 128, nullptr, 0.0, [&](size_t pos, Transport&) {
            if (pos >= t && pos < t + 128) s.core->setParam(pPatch, pk::patchValue(findPatch("Glass Pad")));
            if (pos >= t + sec / 10 && during < 0) {
                during = s.eng->activeVoices();
                for (int k = 0; k < 12; ++k)
                    if (s.eng->dbgVoiceActive(k)) notesOk += s.eng->dbgVoiceNote(k) == 48 || s.eng->dbgVoiceNote(k) == 52 || s.eng->dbgVoiceNote(k) == 55;
            }
        });
        TK_CHECK(s.eng->currentPatch() == findPatch("Glass Pad") && during == 3 && notesOk == 3, "held chord after a patch change: %d voices (%d right notes)", during, notesOk);
        render(s.core.get(), {tk::noteOff(0, 48), tk::noteOff(0, 52), tk::noteOff(0, 55)}, 12 * sec);
        TK_CHECK(s.eng->activeVoices() == 0, "held chord stuck after the patch change");
        // mono target: the held keys rebuild the note stack, the newest key sounds
        s.patch(findPatch("Digi EP"));
        renderHook(s.core.get(), {tk::noteOn(0, 40), tk::noteOn(100, 47)}, sec, 128, nullptr, 0.0, [&](size_t pos, Transport&) {
            if (pos >= t && pos < t + 128) s.core->setParam(pPatch, pk::patchValue(findPatch("Reso Bass")));
        });
        int act = -1;
        for (int k = 0; k < 12; ++k) if (s.eng->dbgVoiceActive(k)) act = k;
        TK_CHECK(s.eng->activeVoices() == 1 && act >= 0 && s.eng->dbgVoicePitch(act) == 47.0f, "mono after patch change: %d voices", s.eng->activeVoices());
        render(s.core.get(), {tk::noteOff(0, 47)}, sec / 4);
        TK_CHECK(s.eng->activeVoices() == 1 && act >= 0 && s.eng->dbgVoicePitch(act) == 40.0f, "mono stack lost on patch change (pitch %.1f)", act >= 0 ? s.eng->dbgVoicePitch(act) : -1.0f);
        render(s.core.get(), {tk::noteOff(0, 40)}, 2 * sec);
        TK_CHECK(s.eng->activeVoices() == 0, "mono note stuck after the patch change");
        // a pedal-held note whose key is up ends with the old patch (no stuck note on the new one)
        s.patch(findPatch("Digi Strings"));
        renderHook(s.core.get(), {tk::cc(0, 64, 127), tk::noteOn(0, 60), tk::noteOff(1000, 60)}, sec, 128, nullptr, 0.0, [&](size_t pos, Transport&) {
            if (pos >= t && pos < t + 128) s.core->setParam(pPatch, pk::patchValue(findPatch("Glass Pad")));
        });
        render(s.core.get(), {tk::cc(0, 64, 0)}, 2 * sec);
        TK_CHECK(s.eng->activeVoices() == 0, "pedal note stuck after the patch change");
    }
    // 6. a misbehaving host: events past the end of the block while idle are not lost
    if (tk::once()) {
        Synth s;
        s.patch(0);
        std::vector<MidiEvent> ev{tk::noteOn(5000, 40, 100)};
        Vec l(4096), r(4096), z(4096, 0.f);
        const float* ins[2] = {z.data(), z.data()};
        float* outs[2] = {l.data(), r.data()};
        s.core->setMidi(ev.data(), 1);
        s.core->process(ins, outs, 4096);
        s.core->setMidi(nullptr, 0);
        TK_CHECK(s.eng->activeVoices() == 1, "late note-on while idle was dropped");
    }
    // 7. no sub-octave on harmonic patches (Toy Lead's former SQUARE/PULSE pair sounded an octave low)
    {
        Synth s;
        double worst = -300;
        std::string wn;
        for (int p = 0; p < N(); ++p) {
            const std::string nm = P(p).name;
            if (!tk::mine(p) || inharmonic(p) || shortStab(p)) continue;
            for (int note : {48, 60, 72}) {
                pitchSetup(s, p);
                Vec R;
                Vec L = render(s.core.get(), hold({note}, 0, 0), (size_t)(0.8 * kFs), &R);
                Vec M = mono(L, R);
                const double f0 = expectedF0(p, note);
                const size_t a = (size_t)(0.25 * kFs), b = (size_t)(0.75 * kFs);
                const double rel = db(goertzelHann(M, a, b, 0.5 * f0)) - db(goertzelHann(M, a, b, f0));
                if (rel > worst) { worst = rel; wn = nm + " " + std::to_string(note); }
                TK_CHECK(rel < -12.0, "%s note %d: f0/2 component at %.1f dB re f0", nm.c_str(), note, rel);
            }
        }
        std::printf("sub-octave: worst f0/2 component %.1f dB re f0 (%s)\n", worst, wn.c_str());
    }
    // 8. ring patches: the ring product does not fold back at high notes
    if (tk::once()) {
        const int nfft = 65536;
        double worstAll = -300;
        std::string wn;
        for (const char* name : {"PD Bell", "Ring Clav", "Ring Bass"}) {
            Synth s;
            const int p = findPatch(name);
            for (int note : {72, 84, 96}) {
                dryVoice(s, p);
                Vec R;
                Vec L = render(s.core.get(), hold({note}, 0, 0), (size_t)nfft + 4800, &R);
                auto m = magSpec(L.data() + 4800, nfft, nfft);
                const double g = 0.5 * 440.0 * std::pow(2.0, (note + P(p).l1.semis - 69.0) / 12.0);   // f1 / 2 grid
                const double gb = g / kFs * nfft;
                double pk = 0, worst = 1e-30;
                int wk = 0;
                for (int k = 1; k < (int)(20000.0 / kFs * nfft); ++k) pk = std::max(pk, m[k]);
                for (int k = (int)(20.0 / kFs * nfft); k < (int)(20000.0 / kFs * nfft); ++k) {
                    const double r = std::fmod((double)k, gb);
                    if (r <= 8 || r >= gb - 8) continue;
                    if (m[k] > worst) { worst = m[k]; wk = k; }
                }
                const double rel = db(worst) - db(pk);
                if (gVerbose) std::printf("  ring alias %s note %d: %.1f dB at %.0f Hz (grid %.1f Hz)\n", name, note, rel, wk * kFs / nfft, g);
                if (rel > worstAll) { worstAll = rel; wn = std::string(name) + " " + std::to_string(note); }
                // C7 (top of a bell's range, partner at 14.6 kHz): -40 dB dry, the patch's TONE filter takes ~12 dB more
                TK_CHECK(rel < (note >= 96 ? -40.0 : -45.0), "%s note %d: ring aliasing %.1f dB", name, note, rel);
            }
        }
        std::printf("ring: worst fold-back component %.1f dB (%s)\n", worstAll, wn.c_str());
    }
}

// ---- demos + analysis
void renderDemos(bool analyze) {
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        Synth s;
        s.patch(p);
        auto notes = demoNotes(p);
        double end = 0;
        for (auto& n : notes) end = std::max(end, n.beat + n.len);
        const size_t len = (size_t)((end * 0.5 + 2.0) * kFs);
        Vec R;
        Vec L = render(s.core.get(), phrase(notes), len, &R, 256, 120.0);
        const std::string path = gOutDir + "/../demos/" + fname(p) + ".wav";
        TK_CHECK(tk::writeWav(path.c_str(), L, R, kFs), "could not write %s", path.c_str());
        TK_CHECK(tk::allFinite(L) && peak2(L, R) < 1.0, "%s demo not clean", P(p).name);
        if (analyze) {
            Vec M(L.size());
            for (size_t i = 0; i < L.size(); ++i) M[i] = 0.5f * (L[i] + R[i]);
            std::printf("  demo %-13s %5.1fs peak %6.1f dB rms %6.1f dB centroid %5.0f Hz side %5.1f dB\n", P(p).name, len / kFs,
                        db(peak2(L, R)), db(rms(M, 0, M.size())), centroid(M, 0, M.size()), features(L, R).side);
        }
    }
    std::printf("demos: %d phrases written to out/Plastikeys/demos/\n", N());
}

void analyzePatches() {
    // single held note analysis with FX on: attack, decay to -20/-40 dB, centroid at 50 ms / 500 ms
    for (int p = 0; p < N(); ++p) {
        Synth s;
        s.patch(p);
        Vec R;
        const int note = testNotes(p)[0];
        Vec L = render(s.core.get(), hold({note}, 0, (size_t)(2.0 * kFs)), (size_t)(4.0 * kFs), &R);
        size_t pi = 0;
        for (size_t i = 0; i < L.size(); ++i) if (std::fabs(L[i]) > std::fabs(L[pi])) pi = i;
        std::printf("  %-13s pk %5.1f@%5.3fs atk %5.3fs  -20dB %5.2fs  -40dB %5.2fs  cen@50ms %5.0f  cen@0.5s %5.0f  cen@1.5s %5.0f  rms %5.1f\n", P(p).name,
                    db(std::fabs(L[pi])), pi / kFs, attackTime(L), fallTime(L, 20), fallTime(L, 40), centroid(L, (size_t)(0.03 * kFs), 4096),
                    centroid(L, (size_t)(0.5 * kFs), 8192), centroid(L, (size_t)(1.5 * kFs), 8192), db(rms(L, 0, (size_t)(1.5 * kFs))));
        (void)pi;
    }
}

void testScreenshot() {
    Synth s;
    s.patch(0);
    s.core->setParam(pBright, 0.62f);
    render(s.core.get(), hold({40}, 0, 0), 6000);
    // screenshots go to the current dir (same names as the rest of the family)
    const std::string path = "Plastikeys_gui.bmp";
    TK_CHECK(tk::screenshot(s.core.get(), path.c_str()), "screenshot failed");
    TK_CHECK(tk::screenshot(s.core.get(), "Plastikeys_gui_tooltip.bmp", 50, 160), "tooltip screenshot failed");   // BRIGHT hero
    TK_CHECK(tk::screenshot(s.core.get(), "Plastikeys_gui_preset_tooltip.bmp", 270, 30), "patch tooltip screenshot failed");
    // hovered DECAY knob without tooltip: active label + readout state
    TK_CHECK(tk::screenshot(s.core.get(), "Plastikeys_gui_active.bmp", 230, 148, false), "active screenshot failed");
    TK_CHECK(tk::knobsWithoutHelp(s.core.get()) == 0, "%d params without help text", tk::knobsWithoutHelp(s.core.get()));
    TK_CHECK(tk::checkKnobLayout(s.core.get()) == 0, "knob layout problems (see above)");
    std::printf("gui: screenshot %s (+ tooltips, active), all params have help, knob layout ok\n", path.c_str());
}

// what the editor shows and does besides the knobs
void testEditor() {
    struct NullHost : HostLink { void beginEdit(int) override {} void performEdit(int, float) override {} void endEdit(int) override {} } host;
    Synth s;
    s.core->host = &host;
    s.patch(9);   // Digi EP
    std::unique_ptr<gui::Editor> e(s.core->createEditor());
    auto click = [&](int x, int y) { e->simulatePress(x, y); e->simulateRelease(); };
    auto frames = [&](int n) { for (int i = 0; i < n; ++i) { render(s.core.get(), {}, 1600); e->simulateTicks(1); e->renderFrame(); } };
    auto shownKey = [&](int note) {
        for (const auto& w : s.eng->feed.voice) if ((w.load() & 127u) == (uint32_t)note && (w.load() >> 14 & 1u)) return true;
        return false;
    };
    frames(2);
    // the feed names the keys that are down, and forgets them
    render(s.core.get(), {tk::noteOn(0, 64, 90), tk::noteOn(0, 67, 30)}, 2048);
    TK_CHECK(shownKey(64) && shownKey(67) && !shownKey(60), "the feed does not show the keys that are held");
    TK_CHECK(s.eng->feed.levL.load() > 0.001f && s.eng->feed.levR.load() > 0.001f, "no level in the feed");
    frames(8);
    render(s.core.get(), {tk::noteOff(0, 64), tk::noteOff(0, 67)}, 48000 * 4);
    TK_CHECK(!shownKey(64) && !shownKey(67), "keys stay lit");
    // OCT / TOUCH / SPKR: the wheel and the right button, as on a knob
    for (const auto& q : {std::pair<int, int>{pOctave, 0}, {pTouch, 1}, {pSpeaker, 2}}) {
        const int x = 50, y = 220 + 11 * q.second;
        const float was = s.core->param(q.first), step = q.first == pOctave ? 0.25f : 0.025f;
        e->simulateWheel(x, y, 1.f);
        TK_CHECK(std::fabs(s.core->param(q.first) - was - step) < 1e-4f, "%s: one notch %.3f -> %.3f", s.core->info(q.first).name, was, s.core->param(q.first));
        e->simulateRightClick(x, y);
        TK_CHECK(s.core->param(q.first) == s.core->resetValue(q.first), "%s: right-click gives %.3f", s.core->info(q.first).name, s.core->param(q.first));
    }
    // a key clicked on the screen (middle C: white key 21) plays and ends by itself
    const int notes = s.eng->feed.notes.load();
    click(28 + 6 * 21 + 2, 85);
    render(s.core.get(), {}, 4800);
    TK_CHECK(s.eng->feed.notes.load() == notes + 1 && shownKey(60), "a clicked key does not play");
    render(s.core.get(), {}, 24000);
    TK_CHECK(!shownKey(60), "a clicked key hangs");
    // a click on a key the host holds does not end its note, whichever came first
    render(s.core.get(), {tk::noteOn(0, 60)}, 480);
    click(28 + 6 * 21 + 2, 85);
    render(s.core.get(), {}, 30000);
    TK_CHECK(shownKey(60), "a click ends the note the host holds");
    render(s.core.get(), {tk::noteOff(0, 60)}, 480);
    TK_CHECK(!shownKey(60), "the key hangs after a click on it");
    click(28 + 6 * 21 + 2, 85);
    render(s.core.get(), {}, 480);
    render(s.core.get(), {tk::noteOn(0, 60)}, 30000);
    TK_CHECK(shownKey(60), "an earlier click ends the note the host holds");
    render(s.core.get(), {tk::noteOff(0, 60)}, 24000);
    TK_CHECK(!shownKey(60), "the key hangs after an earlier click on it");
    const int notes2 = s.eng->feed.notes.load();
    // ... but not later, when nobody processed in the meantime
    click(28 + 6 * 21 + 2, 85);
    e->simulateTicks(1); e->renderFrame();
    for (int i = 0; i < 12; ++i) { e->simulateTicks(1); e->renderFrame(); }
    render(s.core.get(), {}, 4800);
    TK_CHECK(s.eng->feed.notes.load() == notes2, "an old click plays late");
    // function display: octave up twice, back, speaker up, and the FULL switch
    click(74, 220); click(74, 220);
    TK_CHECK(s.core->param(pOctave) == 1.0f, "OCT right twice: %.2f", s.core->param(pOctave));
    click(74, 220);
    TK_CHECK(s.core->param(pOctave) == 1.0f, "OCT leaves its range");
    click(26, 220);
    TK_CHECK(s.core->param(pOctave) == 0.75f, "OCT left: %.2f", s.core->param(pOctave));
    click(50, 220);
    TK_CHECK(s.core->param(pOctave) == 0.5f, "OCT middle: %.2f", s.core->param(pOctave));
    click(74, 242);
    TK_CHECK(s.core->param(pSpeaker) == 0.25f, "SPKR right: %.2f", s.core->param(pSpeaker));
    click(280, 260);
    TK_CHECK(s.core->param(pResponse) == 0.0f, "FULL does not switch");
    click(280, 260);
    TK_CHECK(s.core->param(pResponse) == 1.0f, "FULL does not switch back");
    // the host moved Patch alone: a knob can be grabbed where it is shown, and nothing else changes
    {
        const int toy = findPatch("Toy Lead");
        s.patch(0);
        s.core->setParam(pPatch, pk::patchValue(toy));
        e->simulateMove(50, 150);
        frames(1);
        bool all = s.core->currentProgram() == toy;
        for (int k : {pSweep, pDecay, pDetune, pChorus, pCrunch, pSpace}) all = all && std::fabs(s.core->param(k) - pk::factoryKnob(P(toy), k, true)) < 1e-4f;
        TK_CHECK(all, "knobs are not where they are shown after a Patch move by the host");
        s.patch(9);
    }
    // the wheel text names the second line by where it is
    for (int p = 0; p < N(); ++p)
        if (P(p).mod.l2Level > 0 && std::strstr(plastikeysWheelText(P(p)), "BRIGHT+"))
            TK_CHECK((std::strstr(plastikeysWheelText(P(p)), "OCT") != nullptr) == (P(p).l2.semis > P(p).l1.semis), "%s: wheel text %s", P(p).name, plastikeysWheelText(P(p)));
    // arrows and the list keep VOLUME and load everything else
    s.core->setParam(pVolume, 0.3f);
    click(362, 30);
    TK_CHECK(s.core->currentProgram() == 10 && s.core->param(pVolume) == 0.3f && s.core->param(pSpeaker) == 0.0f, "next patch: %d, volume %.2f",
             s.core->currentProgram(), s.core->param(pVolume));
    e->openBrowser();
    const gui::Rect row = e->browserRow(12);
    if (row.x1 > row.x0) click((row.x0 + row.x1) / 2, (row.y0 + row.y1) / 2);
    TK_CHECK(s.core->currentProgram() == 12 && s.core->param(pVolume) == 0.3f, "the list: %d, volume %.2f", s.core->currentProgram(), s.core->param(pVolume));
    e->closeOverlay();
    // no allocation while it runs, on any patch, with the waveform and with the scope
    for (int view = 0; view < 2; ++view) {
        for (int p = 0; p < N(); ++p) {   // one round to warm up
            s.patch(p);
            render(s.core.get(), {tk::noteOn(0, 48 + p % 24, 120)}, 1600);
            e->simulateTicks(1); e->renderFrame();
        }
        for (int p = 0; p < N(); ++p) {
            s.patch(p);
            render(s.core.get(), {tk::noteOn(0, 40 + p, 127), tk::noteOff(1200, 40 + p)}, 1600);
            tk::AllocGuard g;
            for (int i = 0; i < 3; ++i) { e->simulateTicks(1); e->renderFrame(); }
            const long long n = g.count();
            TK_CHECK(n == 0, "%s: drawing allocates (%lld times)", P(p).name, n);
        }
        click(100, 55);   // the trace: waveform <-> scope
    }
    std::printf("editor: keys, clicks, function display, FULL, patches keep VOLUME, no allocation while drawing\n");
}

// value text style: tokens separated by ONE space; every number is followed by a unit; words stay words
bool valueTextOk(const char* t) {
    static const char* kUnits[] = {"%", "dB", "ms", "s", "ct", "kHz", "Hz", "bit", "oct"};
    std::string s = t;
    if (s.empty() || s.front() == ' ' || s.back() == ' ' || s.find("  ") != std::string::npos) return false;
    std::vector<std::string> tok;
    for (size_t a = 0; a <= s.size();) { size_t b = s.find(' ', a); if (b == std::string::npos) b = s.size(); tok.push_back(s.substr(a, b - a)); a = b + 1; }
    auto isNum = [](const std::string& w) { size_t i = (w[0] == '+' || w[0] == '-') ? 1 : 0; if (i >= w.size()) return false;
        for (; i < w.size(); ++i) if (!std::isdigit((unsigned char)w[i]) && w[i] != '.') return false;
        return true; };
    auto isUnit = [&](const std::string& w) { for (const char* u : kUnits) if (w == u) return true; return false; };
    bool anyNum = false;
    for (size_t k = 0; k < tok.size(); ++k) {
        // one word may name what the number is: "PICK 40 %", "BLIP 20 %", "DBL 12 ct", "S 60 %"
        if (k == 0 && tok.size() == 3 && (tok[0] == "PICK" || tok[0] == "BLIP" || tok[0] == "DBL" || tok[0] == "S")) continue;
        if (isNum(tok[k])) { anyNum = true; if (k + 1 >= tok.size() || !isUnit(tok[k + 1])) return false; ++k; }
        else if (isUnit(tok[k])) return false;                      // unit without number
    }
    return anyNum || tok.size() == 1;                               // a lone word ("OFF", "DRY", "-INF")
}

void testValueText() {
    int bad = 0, checked = 0;
    for (int it = 0; it < items(); ++it) {
        if (!tk::mine(it)) continue;
        const int p = patchOf(it);
        Synth s;
        s.item(it);
        for (int i = 0; i < kNumParams; ++i) {
            if (i == pPatch || i == pPatchMap) continue;
            for (int k = 0; k <= 200; ++k) {
                char h[64];
                s.core->hostText(i, k / 200.0f, h, sizeof h);
                ++checked;
                if (!valueTextOk(h)) { if (++bad <= 10) std::printf("  bad value text: patch %d param %d v %.3f '%s'\n", p, i, k / 200.0f, h); }
            }
        }
    }
    std::printf("value text: %d texts checked, %d off-style\n", checked, bad);
    TK_CHECK(bad == 0, "%d value texts do not match '<number> <unit>' / word style", bad);
}

} // namespace

// double-click (resetValue) returns each macro to the current patch's own default, for every patch
void testResetValue() {
    Synth s;
    PluginCore* c = s.core.get();
    int bad = 0, checked = 0;
    for (int p = 0; p < N(); ++p) {
        c->loadProgram(p);   // VOLUME is never moved by this test: presets leave it alone
        float want[10];
        for (int i = 0; i < 10; ++i) want[i] = c->param(i);
        // also select the patch via the Patch param alone after loading a different program
        c->loadProgram((p + 1) % N());
        for (int i = 0; i < pVolume; ++i) c->setParam(i, 0.9f);
        c->setParam(pPatch, pk::patchValue(p));
        for (int i = 0; i < 10; ++i) {
            ++checked;
            if (std::fabs(c->resetValue(i) - want[i]) > 1e-6f) {
                ++bad;
                std::printf("  %s %s resets to %.3f, patch default %.3f\n", P(p).name, kKnob[i], c->resetValue(i), want[i]);
            }
        }
    }
    std::printf("resetValue: %d patches x 10 knobs = %d checked, %d mismatches\n", N(), checked, bad);
    TK_CHECK(bad == 0, "resetValue does not return the current patch's default (%d knobs)", bad);
    TK_CHECK(checked == N() * 10, "resetValue checked %d knobs", checked);
}

// ================================================================ version 1.2
double lufsOf(const Vec& L, const Vec& R) { return tk::lufs(L, R, kFs); }
// a phrase in the range the patch is meant for
Vec phraseRender(Synth& s, int p, Vec* R, int vel = 100) {
    std::vector<NoteEv> v;
    double end = 0;
    auto add = [&](double len, double gap, std::initializer_list<int> ns) { for (int n : ns) v.push_back({end, len, n, vel}); end += len + gap; };
    if (isBass(p)) for (auto [n, d] : {std::pair<int, double>{40, .6}, {40, .44}, {43, .44}, {40, 1.0}, {45, .6}, {38, .6}, {40, 2.4}}) add(d, 0.06, {n});
    else if (isLead(p)) for (auto [n, d] : {std::pair<int, double>{64, .6}, {67, .6}, {69, 1.2}, {71, .6}, {72, 1.2}, {67, 2.0}}) add(d, 0.04, {n});
    else if (firstAttackMs(p) >= 60.0f || !std::strcmp(P(p).cat, "PAD/BRASS") || !std::strcmp(P(p).cat, "FX")) { add(4.0, 0.1, {52, 55, 59, 64}); add(4.0, 0.1, {48, 55, 60, 64}); }
    else { for (int k = 0; k < 2; ++k) { add(1.2, 0.1, {52, 55, 59, 64}); add(0.4, 0.1, {52, 55, 59, 64}); add(1.2, 0.1, {48, 52, 55, 60}); } }
    return render(s.core.get(), phrase(v), (size_t)((end * 0.5 + 0.6) * kFs), R, 128, 120.0);
}

// factory patches are matched in loudness, and BRIGHT changes the tone, not the level
void testLoudness(bool verbose) {
    double lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9};
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        Synth s;
        s.patch(p);
        Vec R;
        Vec L = phraseRender(s, p, &R);
        const double l0 = lufsOf(L, R), target = isBass(p) ? -20.0 : -17.0;
        const double lean = lufsOf(L, L) - lufsOf(R, R);
        TK_CHECK(std::fabs(lean) < 2.5, "%s leans %.1f dB to one side in a phrase", P(p).name, lean);
        const int g = isBass(p);
        lo[g] = std::min(lo[g], l0); hi[g] = std::max(hi[g], l0);
        double d[2];
        for (int k = 0; k < 2; ++k) {
            s.patch(p);
            s.core->setParam(pBright, (float)k);
            L = phraseRender(s, p, &R);
            d[k] = lufsOf(L, R) - l0;
            TK_CHECK(std::fabs(d[k]) < 2.5, "%s: BRIGHT %d changes the loudness by %.1f LU", P(p).name, k * 100, d[k]);
            TK_CHECK(peak2(L, R) < 1.0, "%s: BRIGHT %d clips", P(p).name, k * 100);
        }
        if (verbose) std::printf("  loudness %-13s %6.1f LUFS, BRIGHT 0: %+.1f, 100: %+.1f LU\n", P(p).name, l0, d[0], d[1]);
        TK_CHECK(std::fabs(l0 - target) < 2.0, "%s: %.1f LUFS, target %.0f", P(p).name, l0, target);
    }
    tk::tallySpread("LUFS spread of the basses", lo[1], hi[1], 2.5);
    tk::tallySpread("LUFS spread of the other patches", lo[0], hi[0], 3.0);
}

// RESPONSE FULL: no knob has a dead half
void testTravel(bool verbose) {
    // the sound has nothing there: a stab that is silent before the key is up has no release to lengthen
    struct Skip { const char* patch; int knob; };
    const Skip skips[] = {{"Mute Stab", pRelease}};
    double weakest = 1e9;
    std::string what;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        Synth s;
        for (int k = 0; k < 9; ++k) {
            bool skip = false;
            for (const Skip& q : skips) skip = skip || (!std::strcmp(q.patch, P(p).name) && q.knob == k);
            if (skip) continue;
            Feat f[3];
            for (int j = 0; j < 3; ++j) {
                s.patch(p);
                s.core->setParam(k, j * 0.5f);
                Vec R;
                const Vec L = phraseRender(s, p, &R);
                f[j] = features(L, R);
            }
            for (int j = 0; j < 2; ++j) {
                const double d = featDist(f[j], f[j + 1]);
                if (verbose) std::printf("  travel %-13s %-8s %s half %.2f dB\n", P(p).name, kKnob[k], j ? "right" : "left ", d);
                if (d < weakest) { weakest = d; what = std::string(P(p).name) + " " + kKnob[k] + (j ? " right" : " left"); }
                TK_CHECK(d >= 0.25, "%s: the %s half of %s does nothing (%.2f dB)", P(p).name, j ? "right" : "left", kKnob[k], d);
            }
        }
    }
    std::printf("travel: both halves of nine knobs change the sound (weakest %s, %.2f dB)\n", what.c_str(), weakest);
}

// ---- projects of version 1.1: the sound they were made with
int oldSessions() { return (int)(sizeof oldsound::kOldSessions / sizeof oldsound::kOldSessions[0]); }
void testOldSessions() {
    double worstL = 0, worstB = 0;
    for (int i = 0; i < oldSessions(); ++i) {
        if (!tk::mine(i)) continue;
        const oldsound::Session& o = oldsound::kOldSessions[i];
        const std::vector<uint8_t> st = oldsound::unhex(o.state);
        uint32_t np = 0;
        std::memcpy(&np, st.data() + 8, 4);
        Synth s(kFs, 256);
        s.core->loadProgram(30);
        TK_CHECK(np == 12 && s.core->loadState(st.data(), st.size()), "v1.1 state %d not accepted", i);
        const int p = i % kOldPatches;
        TK_CHECK(s.core->currentProgram() == p && s.core->param(pResponse) == 0.0f && s.core->param(pBite) == 0.0f && s.core->param(pSpeaker) == 0.0f &&
                 s.core->param(pOctave) == 0.5f && s.core->param(pTouch) == 0.5f && s.core->param(pPatchMap) == 1.0f, "v1.1 state %d: wrong patch or new controls not neutral", i);
        for (int k = 0; k < 12; ++k) { float v; std::memcpy(&v, st.data() + 16 + 4 * k, 4); TK_CHECK(s.core->param(k) == v, "v1.1 state %d: param %d changed", i, k); }
        s.core->reset();
        const oldsound::Figures f = oldsound::measure(s.core.get());
        // Meant to differ: basses with two lines of one wave, whose fundamentals cancelled each other (bassfundamental)
        const bool locked = isBass(p) && (P(p).lines == pk::LineMode::Double || P(p).lines == pk::LineMode::Single);
        const double tolL = locked ? 2.6 : 0.15, tolB = locked ? 6.0 : 0.8;
        const double dl = std::fabs(f[0] - o.fig[0]);
        float top = -200;
        for (int b = 1; b <= oldsound::kBands; ++b) top = std::max(top, o.fig[b]);
        double db1 = 0;
        for (int b = 1; b <= oldsound::kBands; ++b) if (o.fig[b] > top - 45) db1 = std::max(db1, (double)std::fabs(f[b] - o.fig[b]));
        if (gVerbose) std::printf("  session %-13s loudness %+.2f LU, bands %.2f dB, balance %+.2f dB%s\n", P(p).name, f[0] - o.fig[0], db1, f[9] - o.fig[9], locked ? "  (bass fix)" : "");
        TK_CHECK(dl <= tolL && db1 <= tolB && std::fabs(f[9] - o.fig[9]) < 0.5, "v1.1 session %d (%s) sounds different: %.2f LU, %.2f dB in a band, balance %.2f dB", i,
                 P(p).name, f[0] - o.fig[0], db1, f[9] - o.fig[9]);
        if (!locked) { worstL = std::max(worstL, dl); worstB = std::max(worstB, db1); }
    }
    std::printf("old sessions: v1.1 states sound as they did, within %.2f LU and %.2f dB per octave band\n", worstL, worstB);
}

double bandDb(const Vec& x, double lo, double hi, double fs = kFs) {
    int nfft = 1;
    while ((size_t)nfft * 2 <= x.size()) nfft <<= 1;
    auto m = magSpec(x.data(), nfft, nfft);
    double e = 1e-30;
    for (int k = (int)(lo / fs * nfft); k < (int)(hi / fs * nfft) && k < nfft / 2; ++k) e += m[k] * m[k];
    return 10 * std::log10(e);
}

// ---- BITE, SPEAKER, OCTAVE, TOUCH
void testNewControls() {
    double minBite = 1e9, maxLoud = -1e9, maxSpk = 0;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        Synth s;
        auto get = [&](int param, float v, Vec& L, Vec& R) { s.patch(p); if (param >= 0) s.core->setParam(param, v); L = phraseRender(s, p, &R); };
        Vec L0, R0, L1, R1;
        get(pBite, 0.0f, L0, R0);
        get(pBite, 1.0f, L1, R1);
        const double loud = lufsOf(L1, R1) - lufsOf(L0, R0);
        const Vec m0 = mono(L0, R0), m1 = mono(L1, R1);
        if (isBass(p)) {
            const double mids = bandDb(m1, 700, 3000) - bandDb(m0, 700, 3000) - loud, lows = bandDb(m1, 30, 110) - bandDb(m0, 30, 110);
            minBite = std::min(minBite, mids);
            TK_CHECK(mids > 2.5, "%s: BITE lifts 700 Hz - 3 kHz by %.1f dB only", P(p).name, mids);
            TK_CHECK(std::fabs(lows) < 1.0, "%s: BITE moves the low end by %.1f dB", P(p).name, lows);
        }
        maxLoud = std::max(maxLoud, std::fabs(loud));
        TK_CHECK(std::fabs(loud) < 5.0, "%s: BITE changes the loudness by %.1f LU", P(p).name, loud);
        // SPEAKER: no lows, no top, mono (it stands in the room: echo and reverb of SPACE stay around it)
        auto dry = [&](float v, Vec& L, Vec& R) { s.patch(p); s.core->setParam(pSpace, 0.0f); s.core->setParam(pSpeaker, v); L = phraseRender(s, p, &R); };
        dry(0.0f, L0, R0);
        dry(1.0f, L1, R1);
        const Vec n0 = mono(L0, R0), n1 = mono(L1, R1);
        const double ref = bandDb(n1, 300, 3500) - bandDb(n0, 300, 3500);
        if (isBass(p)) TK_CHECK(bandDb(n1, 30, 120) - bandDb(n0, 30, 120) < ref - 12, "%s: SPEAKER keeps the low end", P(p).name);
        TK_CHECK(bandDb(n1, 9000, 16000) - bandDb(n1, 300, 3500) < -25, "%s: SPEAKER keeps the top", P(p).name);
        TK_CHECK(features(L1, R1).side < -40, "%s: SPEAKER is not mono (%.1f dB side)", P(p).name, features(L1, R1).side);
        TK_CHECK(peak2(L1, R1) < 1.0, "%s: SPEAKER clips", P(p).name);
        // ... and about as loud all the way, except that a small speaker has no lows for a bass
        get(pSpeaker, 0.0f, L0, R0);
        const double l0 = lufsOf(L0, R0);
        if (!isBass(p)) for (float v : {0.25f, 0.5f, 0.75f, 1.0f}) {
            get(pSpeaker, v, L1, R1);
            const double d = lufsOf(L1, R1) - l0;
            maxSpk = std::max(maxSpk, std::fabs(d));
            TK_CHECK(std::fabs(d) < 1.8, "%s: SPEAKER %.0f %% changes the loudness by %.1f LU", P(p).name, v * 100, d);
        }
        // OCTAVE: key n at +1 is key n + 12 at 0 (LFOs and noise run on, so compare levels and tone, not samples)
        for (int o : {-2, -1, 1, 2}) {
            const int note = 60;
            s.patch(p);
            s.core->setParam(pOctave, 0.5f + 0.25f * o);
            render(s.core.get(), hold({note}, 0, 0), 64);
            float a = 0, b = 1;
            for (int k = 0; k < 12; ++k) if (s.eng->dbgVoiceActive(k)) a = s.eng->dbgVoicePitch(k);
            s.patch(p);
            render(s.core.get(), hold({note + 12 * o}, 0, 0), 64);
            for (int k = 0; k < 12; ++k) if (s.eng->dbgVoiceActive(k)) b = s.eng->dbgVoicePitch(k);
            TK_CHECK(std::fabs(a - b) < 1e-3f, "%s: OCTAVE %+d plays pitch %.2f, expected %.2f", P(p).name, o, a, b);
        }
        // TOUCH 0: every velocity the same; 1: a wider range than as designed
        double range[3];
        for (int k = 0; k < 3; ++k) {
            double l[2];
            for (int q = 0; q < 2; ++q) { s.patch(p); s.core->setParam(pTouch, k * 0.5f); L1 = phraseRender(s, p, &R1, q ? 120 : 40); l[q] = lufsOf(L1, R1); }
            range[k] = l[1] - l[0];
        }
        TK_CHECK(std::fabs(range[0]) < 0.3, "%s: TOUCH 0 still follows velocity (%.2f LU)", P(p).name, range[0]);
        if (P(p).velAmp > 0) TK_CHECK(range[2] > range[1] + 0.5, "%s: TOUCH 100 is not more dynamic (%.2f / %.2f LU)", P(p).name, range[1], range[2]);
    }
    std::printf("new controls: BITE lifts the mids of the basses by >= %.1f dB (loudness within %.1f LU); SPEAKER narrow, mono, loudness within %.1f LU; OCTAVE exact; TOUCH 0 flat\n", minBite, maxLoud, maxSpk);
}

// ---- v1.1 ignored aftertouch, CC11 and CC74. FULL follows them, CLASSIC still does not.
void testPerformance() {
    for (bool classic : {false, true}) {
        Synth s;
        const int p = findPatch("Digi Strings");
        auto get = [&](MidiEvent e, Vec& R) {
            if (classic) s.classic(p); else s.patch(p);
            std::vector<MidiEvent> ev = hold({52, 59}, 0, 0);
            ev.insert(ev.begin(), e);
            return render(s.core.get(), ev, (size_t)(1.5 * kFs), &R);
        };
        Vec R0, R;
        const Vec ref = get(tk::cc(0, 20, 0), R0);
        const double l0 = lufsOf(ref, R0);
        const Vec at = get(MidiEvent{0, 0xD0, 127, 0, 0}, R), wheel = get(tk::cc(0, 1, 127), R);
        Vec Rx;
        const Vec half = get(tk::cc(0, 11, 64), Rx);
        const double lx = lufsOf(half, Rx) - l0;
        const Vec dark = get(tk::cc(0, 74, 0), R), bright = get(tk::cc(0, 74, 127), R), neutral = get(tk::cc(0, 74, 64), R);
        const size_t a = (size_t)(0.5 * kFs);
        if (classic) {
            TK_CHECK(at == ref && half == ref && dark == ref && bright == ref, "CLASSIC reacts to aftertouch / CC11 / CC74");
        } else {
            TK_CHECK(at == wheel && at != ref, "aftertouch does not do what the mod wheel does");
            TK_CHECK(std::fabs(lx - 40.0 * std::log10(64.0 / 127.0)) < 0.5, "CC11 = 64 gives %.2f dB", lx);
            TK_CHECK(neutral == ref, "CC74 = 64 is not neutral");
            const double c0 = centroidAmp(dark, a, 32768), c1 = centroidAmp(ref, a, 32768), c2 = centroidAmp(bright, a, 32768);
            TK_CHECK(c0 < c1 * 0.9 && c2 > c1 * 1.05, "CC74 does not move the brightness (%.0f / %.0f / %.0f Hz)", c0, c1, c2);
            std::printf("performance: CC11 = 64 %.1f dB, CC74 centroid %.0f / %.0f / %.0f Hz, aftertouch = mod wheel\n", lx, c0, c1, c2);
            // CC121 puts them back
            s.patch(p);
            render(s.core.get(), {tk::cc(0, 11, 0), tk::cc(1, 74, 0), tk::cc(2, 121, 0)}, 512);
            Vec R2;
            const Vec back = render(s.core.get(), hold({52, 59}, 0, 0), (size_t)(1.5 * kFs), &R2);
            TK_CHECK(std::fabs(lufsOf(back, R2) - l0) < 0.5, "CC121 does not reset expression (%.1f LU)", lufsOf(back, R2) - l0);
        }
    }
}

// ---- v1.1: the fundamental of PD Bass faded to -38 dB when its two lines drifted out of phase
void testBassFundamental() {
    for (bool classic : {false, true})
        for (int note : {33, 38, 40}) {
            Synth s;
            const int p = findPatch("PD Bass");
            if (classic) s.classic(p); else s.patch(p);
            Vec R;
            const Vec L = render(s.core.get(), hold({note}, 0, 0), (size_t)(12 * kFs), &R), M = mono(L, R);
            double lo = 1e9, hi = -1e9;
            for (double t = 0.3; t < 11.4; t += 0.5) {
                const double v = db(goertzelHann(M, (size_t)(t * kFs), (size_t)((t + 0.5) * kFs), expectedF0(p, note)));
                lo = std::min(lo, v); hi = std::max(hi, v);
            }
            TK_CHECK(hi - lo < 4.0, "PD Bass note %d%s: fundamental moves by %.1f dB over 12 s", note, classic ? " (classic)" : "", hi - lo);
            if (note == 38) std::printf("bass fundamental%s: %.1f .. %.1f dB over 12 s\n", classic ? " (classic)" : "", lo, hi);
        }
}

// ---- v1.1: a note on the same sample as a patch change came 8 ms late and faded in
void testPatchChange() {
    for (const char* from : {"Glass Pad", "Digi EP"}) {
        Synth s;
        const int src = findPatch(from), dst = findPatch("PD Bass");
        s.classic(src);
        const size_t t = (size_t)kFs / 128 * 128;
        std::vector<MidiEvent> ev = hold({48, 55}, 0, (size_t)(0.5 * kFs));
        ev.push_back(tk::noteOn((int)t, 40));
        Vec R;
        const Vec L = renderHook(s.core.get(), ev, t + 24000, 128, &R, 0.0, [&](size_t pos, Transport&) { if (pos == t) s.core->setParam(pPatch, pk::patchValue(dst)); });
        s.classic(dst);
        const Vec ref = render(s.core.get(), hold({40}, 0, 0), 24000);
        double best = -1e30;
        int lag = 0;
        for (int q = 0; q < 600; ++q) {
            double a = 0;
            for (int i = 0; i < 2000; ++i) a += (double)L[t + q + i] * ref[i];
            if (a > best) { best = a; lag = q; }
        }
        const double d = db(rms(L, t + lag, t + lag + 48)) - db(rms(ref, 0, 48));
        std::printf("patch change from %s: the note starts %.2f ms later, its first ms at %+.1f dB\n", from, lag / kFs * 1000, d);
        TK_CHECK(lag < (int)(0.005 * kFs), "note on a patch change %.1f ms late", lag / kFs * 1000);
        TK_CHECK(std::fabs(d) < 3.0, "note on a patch change: first ms at %+.1f dB", d);
    }
}

// ---- v1.1: the PULSE width followed the sample rate (Synth Reed: centroid 631 Hz at 44.1k, 790 Hz at 192k)
void testReedRates() {
    double lo = 1e9, hi = 0;
    for (double fs : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
        Synth s(fs);
        s.classic(findPatch("Synth Reed"));
        const Vec L = tk::runSynth(s.core.get(), hold({52, 55, 59}, 0, 0), (size_t)fs, 256, nullptr, 0.0, fs);
        const double c = centroid(L, (size_t)(0.4 * fs), (size_t)(0.5 * fs), fs);
        lo = std::min(lo, c); hi = std::max(hi, c);
    }
    std::printf("reed: centroid %.0f .. %.0f Hz over 44.1 .. 192 kHz\n", lo, hi);
    TK_CHECK(hi / lo < 1.04, "Synth Reed changes its tone with the sample rate (%.0f .. %.0f Hz)", lo, hi);
}

// ---- v1.1: RELEASE was read at the note-on, turning it while a note was held did nothing
void testLiveRelease() {
    double t[2];
    for (int k = 0; k < 2; ++k) {
        Synth s;
        s.classic(findPatch("PD Bass"));
        const size_t off = (size_t)kFs;
        const Vec L = renderHook(s.core.get(), hold({48}, 0, off), (size_t)(5 * kFs), 128, nullptr, 0.0,
                                 [&](size_t pos, Transport&) { if (k && pos >= off / 2) s.core->setParam(pRelease, 1.0f); });
        const double ref = rms(L, off - 4800, off);
        size_t i = off;
        while (i + 480 < L.size() && rms(L, i, i + 480) > 0.01 * ref) i += 48;
        t[k] = (i - off) / kFs;
    }
    std::printf("release: -40 dB after %.2f s, with RELEASE turned up during the note %.2f s\n", t[0], t[1]);
    TK_CHECK(t[1] > 1.0 && t[1] > 5 * t[0], "RELEASE does nothing for a held note (%.2f / %.2f s)", t[0], t[1]);
}

// ---- v1.1 announced no tail: hosts cut the release, the echoes and the room off
void testTail() {
    double longest = 0;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        for (int longer = 0; longer < 2; ++longer) {
            Synth s;
            s.patch(p);
            if (longer) { s.core->setParam(pRelease, 0.85f); s.core->setParam(pSpace, 1.0f); }
            const double tail = s.core->tailSamples() / kFs;
            TK_CHECK(tail > 0.05 && tail <= 60.0, "%s: tail %.2f s", P(p).name, tail);
            const size_t off = (size_t)(0.5 * kFs), end = off + (size_t)(tail * kFs);
            Vec R;
            const Vec L = render(s.core.get(), hold(testNotes(p), 0, off), end + 9600, &R);
            const double pk = peak2(L, R), rest = std::max(tk::peakAbs(L, end), tk::peakAbs(R, end));
            TK_CHECK(db(rest) < db(pk) - 50.0, "%s: %.1f dB left after the announced tail of %.1f s", P(p).name, db(rest) - db(pk), tail);
            longest = std::max(longest, tail);
        }
    }
    std::printf("tail: everything has died away when the announced tail ends (longest %.1f s)\n", longest);
}

// ---- no allocation in reset() and on patch changes; VOLUME survives a preset; the scope shows the same time at every rate
void testRealtime() {
    {
        Synth s;
        s.patch(0);
        render(s.core.get(), hold({40}, 0, 0), 4800);
        std::vector<float> l(256), r(256), z(256, 0.f);
        const float* ins[2] = {z.data(), z.data()};
        float* outs[2] = {l.data(), r.data()};
        const MidiEvent on = tk::noteOn(0, 50);
        long long n = 0;
        {
            tk::AllocGuard g;
            s.core->reset();
            for (int i = 0; i < 400; ++i) {
                if (i % 10 == 0) s.core->setParam(pPatch, pk::patchValue(i / 10 % N()));
                s.core->setParam(pSpace, i % 7 / 6.0f);
                s.core->setMidi(&on, i % 5 == 0);
                s.core->process(ins, outs, 256);
                if (i % 50 == 49) s.core->reset();
            }
            n = g.count();
        }
        TK_CHECK(n == 0, "reset() / patch changes allocate (%lld times)", n);
    }
    {
        Synth s;
        s.core->setParam(pVolume, 0.31f);
        for (int p = 0; p < N(); ++p) { s.core->loadProgram(p); TK_CHECK(s.core->param(pVolume) == 0.31f, "choosing %s moves VOLUME", P(p).name); }
        // ... and the menu names the patch a v1.0 project plays (its Patch values are on another grid)
        s.core->setParam(pPatchMap, 0.0f);
        for (int i = 0; i < 23; ++i) { s.core->setParam(pPatch, i / 22.0f); TK_CHECK(s.core->currentProgram() == i, "v1.0 patch %d shown as %d", i, s.core->currentProgram()); }
    }
    for (double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
        Synth s(fs);
        s.patch(0);
        tk::runSynth(s.core.get(), {tk::noteOn(0, 40)}, 1024, 256, nullptr, 0.0, fs);
        const int a = s.eng->feed.scopePos.load();
        tk::runSynth(s.core.get(), {}, (size_t)(fs / 10), 256, nullptr, 0.0, fs);
        int d = s.eng->feed.scopePos.load() - a;
        if (d < 0) d += pk::GuiFeed::kScope;
        TK_CHECK(d > 2000 && d < 2800, "scope: %d points in 0.1 s at %.0f Hz", d, fs);
    }
    std::printf("realtime: no allocation in reset() and patch changes, VOLUME kept by presets, scope time base independent of the rate\n");
}

// ---- BITE: third octaves from 1 to 8 kHz. Added late, the driven band would cut a notch around 5 kHz
void testBiteBands() {
    const int patches[] = {findPatch("Wire Bass"), findPatch("Drop Grind"), findPatch("Ring Bass"), findPatch("Digi EP"), findPatch("Digi Strings")};
    const double rates[3] = {44100, 48000, 96000};
    double worstDip = 99, worstRate = 0;
    for (int p : patches) {
        std::vector<double> at100[3];
        for (int r = 0; r < 3; ++r) {
            Synth s(rates[r]);
            auto bands = [&](float bite) {
                s.patch(p);
                s.core->setParam(pBite, bite);
                s.core->reset();
                const Vec L = tk::runSynth(s.core.get(), hold({isBass(p) ? 40 : 60}, 0, (size_t)(1.4 * rates[r])), (size_t)(1.5 * rates[r]), 256, nullptr, 0, rates[r]);
                std::vector<double> b;
                for (int k = 0; k < 10; ++k) { const double f = 1000 * std::pow(2.0, k / 3.0); b.push_back(bandDb(L, f * 0.8909, f * 1.1225, rates[r])); }
                return b;
            };
            const std::vector<double> off = bands(0.0f);
            for (float bite : {0.025f, 0.5f, 1.0f}) {
                std::vector<double> d = bands(bite);
                for (size_t k = 0; k < d.size(); ++k) d[k] -= off[k];
                const double low = *std::min_element(d.begin(), d.end());
                const double want = bite == 1.0f ? 3.0 : bite == 0.5f ? 1.0 : -0.2;
                TK_CHECK(low > want, "%s at %.0f Hz: BITE %.1f %% leaves a third octave at %+.1f dB", P(p).name, rates[r], bite * 100, low);
                if (bite == 1.0f) { at100[r] = d; worstDip = std::min(worstDip, low); }
            }
        }
        for (size_t k = 0; k < 9; ++k)   // up to 6.3 kHz
            for (int r : {0, 2}) {
                const double d = std::fabs(at100[r][k] - at100[1][k]);
                worstRate = std::max(worstRate, d);
                TK_CHECK(d < 1.5, "%s: BITE at %.0f Hz differs from 48 kHz by %.1f dB in third octave %d", P(p).name, rates[r], d, (int)k);
            }
    }
    std::printf("BITE 100 %%: every third octave from 1 to 8 kHz up by at least %.1f dB; 44.1 / 48 / 96 kHz within %.1f dB\n", worstDip, worstRate);
}

// ---- SWEEP and the right half of DECAY move the tone envelope of a patch. Drop Grind had one with nothing in it (1.0 to
// 0.92), so both were dead there; and a deeper one must leave a held low note its mids.
void testMetalSweep() {
    auto tone = [](const Feat& a, const Feat& b) {   // third octaves at equal level, mean change of those within 50 dB of the top
        double top = -200, sum = 0, n = 0;
        for (size_t i = 0; i < a.bands.size(); ++i) top = std::max(top, std::max(a.bands[i], b.bands[i]));
        for (size_t i = 0; i < a.bands.size(); ++i)
            if (std::max(a.bands[i], b.bands[i]) > top - 50) { sum += std::fabs((a.bands[i] - a.level) - (b.bands[i] - b.level)); n += 1; }
        return sum / std::max(n, 1.0);
    };
    for (const char* name : {"Drop Grind", "Wire Bass"}) {
        const int p = findPatch(name);
        Synth s;
        auto at = [&](int knob, float v) {
            s.patch(p);
            s.core->setParam(knob, v);
            Vec R;
            const Vec L = phraseRender(s, p, &R);
            return features(L, R);
        };
        const Feat c = at(pSweep, 0.5f);
        const double lo = tone(at(pSweep, 0.0f), c), hi = tone(c, at(pSweep, 1.0f)), dec = tone(c, at(pDecay, 1.0f));
        s.patch(p);
        Vec R;
        const Vec L = render(s.core.get(), hold({28}, 0, (size_t)(3.0 * kFs)), (size_t)(3.0 * kFs), &R);
        const Vec late(L.begin() + (long)(1.5 * kFs), L.end());
        const double mids = bandDb(late, 700, 3000, kFs) - bandDb(late, 30, 16000, kFs);
        std::printf("%s: SWEEP changes the tone by %.2f / %.2f dB per half, DECAY above the centre by %.2f dB; held E1 has 700 Hz - 3 kHz at %.1f dB\n", name, lo, hi, dec, mids);
        TK_CHECK(lo > 1.0 && hi > 0.4 && dec > 0.8, "%s: SWEEP %.2f / %.2f dB, DECAY %.2f dB: dead", name, lo, hi, dec);
        if (!std::strcmp(name, "Drop Grind")) TK_CHECK(mids > -16.5, "%s: a held note sinks to %.1f dB between 700 Hz and 3 kHz", name, mids);
    }
}

// ---- Patch moved by the host: the same sound as the patch from the list, unless a knob was moved
void testHostPatch() {
    double worst = 0;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p)) continue;
        const int q = (p * 7 + 5) % N(), q2 = (q + 11) % N();
        for (int mode = 0; mode < 2; ++mode) {   // FULL, CLASSIC
            auto play = [&](Synth& s, Vec& R) { s.core->reset(); return phraseRender(s, p, &R); };
            auto load = [&](Synth& s, int prog) { s.core->loadProgram(prog); if (mode) s.core->setParam(pResponse, 0.0f); };
            Synth a, b, c;
            Vec Ra, Rb, Rc;
            if (mode) a.classic(p); else a.patch(p);
            if (mode) { a.core->setParam(pBite, P(p).bite); a.core->setParam(pSpeaker, P(p).speaker); }
            const Vec La = play(a, Ra);
            if (mode) b.classic(q); else load(b, q);
            if (mode) { b.core->setParam(pBite, P(q).bite); b.core->setParam(pSpeaker, P(q).speaker); }
            render(b.core.get(), {}, 1024);
            b.core->setParam(pPatch, pk::patchValue(q2));   // over a third patch
            render(b.core.get(), {}, 1024);
            b.core->setParam(pPatch, pk::patchValue(p));
            const auto st = b.core->saveState();            // saved before anything ran
            const Vec Lb = play(b, Rb);
            TK_CHECK(c.core->loadState(st.data(), st.size()), "state after a Patch move not accepted");
            const Vec Lc = play(c, Rc);
            double d = 0;
            for (size_t i = 0; i < La.size(); ++i)
                d = std::max(d, (double)std::max(std::max(std::fabs(La[i] - Lb[i]), std::fabs(Ra[i] - Rb[i])), std::max(std::fabs(La[i] - Lc[i]), std::fabs(Ra[i] - Rc[i]))));
            worst = std::max(worst, d);
            TK_CHECK(d < 1e-3, "%s (%s): Patch moved by the host sounds different from the list (%.4f)", P(p).name, mode ? "CLASSIC" : "FULL", d);
            for (int i : {pSweep, pDecay, pDetune, pChorus, pCrunch, pSpace, pBite, pSpeaker}) {
                char ta[32], tb[32];
                a.core->hostText(i, a.core->param(i), ta, sizeof ta);
                b.core->hostText(i, b.core->param(i), tb, sizeof tb);
                TK_CHECK(!std::strcmp(ta, tb), "%s: %s reads %s, not %s, after a Patch move", P(p).name, b.core->info(i).name, tb, ta);
            }
        }
    }
    // a knob that was moved stays where it is, also at the value the old patch had
    if (tk::mine(0)) {
        const int clean = findPatch("PD Bass"), crunchy = findPatch("Toy Lead");
        TK_CHECK(P(clean).crunch == 0.0f && P(crunchy).crunch > 0.0f, "test patches");
        Synth s;
        s.core->loadProgram(clean);
        s.core->setParam(pBright, 0.8f);
        s.core->setParam(pPatch, pk::patchValue(crunchy));
        render(s.core.get(), {}, 1024);
        auto off = [&] { char t[32]; s.core->hostText(pCrunch, s.core->param(pCrunch), t, sizeof t); return !std::strcmp(t, "OFF"); };
        TK_CHECK(!off(), "CRUNCH does not follow the patch");
        s.core->setParam(pCrunch, 0.2f);
        render(s.core.get(), {}, 1024);
        s.core->setParam(pCrunch, 0.0f);
        render(s.core.get(), {}, 1024);
        TK_CHECK(off(), "CRUNCH turned to 0 by the host does not stay off");
        TK_CHECK(s.core->param(pBright) == 0.8f, "a moved knob moved again");
        s.core->setParam(pPatch, pk::patchValue(clean));
        render(s.core.get(), {}, 1024);
        s.core->setParam(pPatch, pk::patchValue(crunchy));
        render(s.core.get(), {}, 1024);
        TK_CHECK(!off(), "after a round trip CRUNCH does not follow again");
    }
    std::printf("host Patch moves: same sound as from the list, largest sample difference %.6f\n", worst);
}

// ---- v1.1 projects with a Patch value above the last patch of v1.1 (slots 24 .. 63 played Fretless)
void testOldSlots() {
    std::vector<uint8_t> st = oldsound::unhex(oldsound::kOldSessions[0].state);
    int ok = 0;
    for (int k = 0; k < 64; ++k) {
        const float v = (float)k / 63.0f;
        std::memcpy(st.data() + 16 + 4 * pPatch, &v, 4);
        const int want = std::min(k, kOldPatches - 1);
        Synth s;
        s.core->loadProgram(30);
        TK_CHECK(s.core->loadState(st.data(), st.size()), "state with slot %d not accepted", k);
        const auto again = s.core->saveState();
        Synth t;
        TK_CHECK(t.core->loadState(again.data(), again.size()), "resaved state with slot %d not accepted", k);
        render(s.core.get(), {}, 512);
        render(t.core.get(), {}, 512);
        char nm[64];
        s.core->hostText(pPatch, s.core->param(pPatch), nm, sizeof nm);
        const bool good = s.core->currentProgram() == want && s.eng->currentPatch() == want && t.core->currentProgram() == want && t.eng->currentPatch() == want && !std::strcmp(nm, P(want).name);
        TK_CHECK(good, "v1.1 project with Patch slot %d plays %s, expected %s", k, P(s.eng->currentPatch()).name, P(want).name);
        ok += good;
        if (k != 40) continue;
        // recorded automation stays on the old list; a program chosen from the new list ends that
        s.core->setParam(pPatch, 35.0f / 63.0f);
        TK_CHECK(s.core->currentProgram() == kOldPatches - 1, "v1.1 Patch automation reaches the new patches");
        s.core->loadProgram(30);
        render(s.core.get(), {}, 512);
        TK_CHECK(s.core->currentProgram() == 30, "a new patch cannot be chosen in an old project");
        s.core->setParam(pPatch, 35.0f / 63.0f);
        render(s.core.get(), {}, 512);
        TK_CHECK(s.core->currentProgram() == 35, "after choosing a new patch the list is still the old one");
        // ... also when it is a patch v1.1 had, if the editor says so
        t.core->setParam(pPatch, pk::patchValue(0));
        dynamic_cast<PatchLink&>(*t.core).chosenFromList();
        t.core->setParam(pPatch, 35.0f / 63.0f);
        TK_CHECK(t.core->currentProgram() == 35, "the list of the editor does not open the new patches");
    }
    std::printf("old Patch slots: %d/64 v1.1 values select the patch v1.1 played\n", ok);
}

// ---- DETUNE from 0 up: the line may not jump to one side before its copy is there
void testDetuneLean() {
    double worst = 0;
    for (int p = 0; p < N(); ++p) {
        if (!tk::mine(p) || isBass(p) || !pk::thickable(P(p))) continue;
        Synth s;
        for (int round = 0; round < 2; ++round) {   // successive notes go to alternating sides
            double ref = 0;
            for (float d : {0.0f, 0.02f, 0.2f, 0.5f}) {
                s.patch(p);
                s.core->setParam(pDetune, d);
                s.core->reset();
                if (round) render(s.core.get(), {tk::noteOn(0, 64), tk::noteOff(480, 64)}, 48000 * 4);
                Vec R;
                const Vec L = render(s.core.get(), hold({64}, 0, 0), 48000 * 3, &R);
                const double bal = db(rms(L, 0, L.size())) - db(rms(R, 0, R.size()));
                if (d == 0.0f) { ref = bal; continue; }
                const double lean = std::fabs(bal - ref), tol = d < 0.1f ? 0.6 : d < 0.3f ? 1.5 : 2.5;
                if (d < 0.1f) worst = std::max(worst, lean);
                TK_CHECK(lean < tol, "%s: DETUNE %.0f %% moves the note %.1f dB to one side", P(p).name, d * 100, lean);
            }
        }
    }
    std::printf("DETUNE 2 %%: notes stay in place within %.2f dB\n", worst);
}

// ---- the FULL light in an old project: the knobs move so that the tone stays
void testFullLight() {
    double worstTone = 0, worstLevel = 0;
    for (int p = 0; p < kOldPatches; ++p) {
        if (!tk::mine(p)) continue;
        std::vector<uint8_t> st = oldsound::unhex(oldsound::kOldSessions[p].state);
        struct Case { int knob; float v; double tol; } cases[] = {{-1, 0.5f, 0.5}, {pRelease, 0.8f, 1.2}, {pDecay, 0.25f, 1.2}};
        // the amounts behind the knobs, over the travel
        for (int k : {pSweep, pDecay, pRelease, pChorus, pCrunch, pSpace})
            for (int step = 0; step <= 20; ++step) {
                float q[10] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f}, f[10];
                q[k] = (float)step * 0.05f;
                for (int i = 0; i < 10; ++i) f[i] = pk::convertKnob(P(p), i, q[i], true);
                const pk::MacroVals a = pk::computeMacros(P(p), q, false), b = pk::computeMacros(P(p), f, true);
                const float rel = (P(p).l1.dca.relMs >= 0 ? P(p).l1.dca.relMs : P(p).relMs) * 0.001f;
                const float ra = pk::macro::releaseSec(a.release, rel, false), rb = pk::macro::releaseSec(b.release, rel, true);
                const double d = std::max({std::fabs(a.crunch - b.crunch), std::fabs(a.chorusMix - b.chorusMix), std::fabs(a.revMix - b.revMix), std::fabs(a.delayMix - b.delayMix),
                                           std::fabs(a.susMul - b.susMul), std::fabs(a.blip - b.blip), k == pRelease ? 0.3f * std::fabs(ra - rb) : 0.0f});
                TK_CHECK(d < 0.01, "%s: %s at %.0f %% means something else after the FULL light (off by %.3f)", P(p).name, kKnob[k], q[k] * 100, d);
            }
        for (const Case& c : cases) {
            for (int k = 0; k < 10; ++k) { const float v = k == c.knob ? c.v : 0.5f; std::memcpy(st.data() + 16 + 4 * k, &v, 4); }
            const float pv = pk::patchValue(p);
            std::memcpy(st.data() + 16 + 4 * pPatch, &pv, 4);
            Synth s;
            s.core->loadState(st.data(), st.size());
            s.core->reset();
            Vec R0, R1, R2;
            const Vec L0 = phraseRender(s, p, &R0);
            PatchLink& link = dynamic_cast<PatchLink&>(*s.core);
            link.switchResponse();
            TK_CHECK(s.core->param(pResponse) == 1.0f, "the light does not switch");
            if (c.knob < 0) for (int k = 0; k < 10; ++k) TK_CHECK(std::fabs(s.core->param(k) - pk::factoryKnob(P(p), k, true)) < 1e-4f, "%s: centred %s goes to %.2f", P(p).name, kKnob[k], s.core->param(k));
            s.core->reset();
            const Vec L1 = phraseRender(s, p, &R1);
            const double g = lufsOf(L1, R1) - lufsOf(L0, R0);
            const Vec m0 = mono(L0, R0), m1 = mono(L1, R1);
            double top = -300, tone = 0;
            const double e[9] = {40, 80, 160, 320, 640, 1280, 2560, 5120, 10240};
            for (int b = 0; b < 8; ++b) top = std::max(top, bandDb(m0, e[b], e[b + 1]));
            for (int b = 0; b < 8; ++b) if (bandDb(m0, e[b], e[b + 1]) > top - 40) tone = std::max(tone, std::fabs(bandDb(m1, e[b], e[b + 1]) - bandDb(m0, e[b], e[b + 1]) - g));
            worstTone = std::max(worstTone, tone);
            worstLevel = std::max(worstLevel, std::fabs(g));
            TK_CHECK(tone < c.tol, "%s, %s at %.0f %%: the FULL light changes a band by %.1f dB at equal loudness", P(p).name, c.knob < 0 ? "all" : kKnob[c.knob], c.v * 100, tone);
            if (c.knob >= 0) continue;
            link.switchResponse();
            s.core->reset();
            const Vec L2 = phraseRender(s, p, &R2);
            const double back = std::fabs(lufsOf(L2, R2) - lufsOf(L0, R0));
            TK_CHECK(back < 0.02, "%s: there and back changes the level by %.2f LU", P(p).name, back);
        }
    }
    std::printf("FULL light in old projects: tone within %.2f dB per octave at equal loudness, level steps up to %.1f LU\n", worstTone, worstLevel);
}

int main(int argc, char** argv) {
    tk::init(argc, argv);
    std::string exe = argv[0];
    const size_t slash = exe.find_last_of("/\\");
    gOutDir = slash == std::string::npos ? "." : exe.substr(0, slash);
    bool analyze = false, verbose = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--analyze")) analyze = true;
        if (!std::strcmp(argv[i], "-v")) verbose = gVerbose = true;
    }
    synth::ScopedFtz ftz;
    if (argc >= 2 && !std::strcmp(argv[1], "--cons")) { testConsistency(); return tk::finish("Plastikeys (consistency)"); }
    if (argc >= 2 && !std::strcmp(argv[1], "--shot")) { testScreenshot(); return tk::finish("Plastikeys (screenshot)"); }
    if (argc >= 3 && !std::strcmp(argv[1], "--osc")) {   // --osc wave f : centroid vs DCW (alone, ring with square 2f)
        const int w = std::atoi(argv[2]);
        const double f = argc > 3 ? std::atof(argv[3]) : 130.81;
        for (int k = 0; k <= 10; ++k) {
            const float d = k / 10.0f;
            Vec a = oscRender((pk::Wave)w, f, d, 32768), b = oscRender(pk::Square, 2 * f, 0.6f + 0.4f * d, 32768), r(a.size());
            for (size_t i = 0; i < a.size(); ++i) r[i] = a[i] * b[i];
            std::printf("d %.1f: alone %6.0f Hz rms %5.1f | ring %6.0f Hz rms %5.1f\n", d, centroid(a, 4096, 16384), db(rms(a, 4096, 32768)),
                        centroid(r, 4096, 16384), db(rms(r, 4096, 32768)));
        }
        return 0;
    }
    if (argc >= 3 && !std::strcmp(argv[1], "--det")) {
        Synth s;
        const int p = std::atoi(argv[2]);
        s.patch((p + 1) % N());
        render(s.core.get(), hold({60}, 0, 1000), 20000);
        Vec a[2];
        for (int k = 0; k < 2; ++k) {
            s.patch(p);
            Vec R;
            a[k] = render(s.core.get(), hold(testNotes(p), 0, (size_t)(1.2 * kFs)), (size_t)(2.6 * kFs), &R, 128, 120.0);
        }
        for (size_t i = 0; i < a[0].size(); ++i)
            if (a[0][i] != a[1][i]) { std::printf("first diff at %zu (%.4f s): %g vs %g\n", i, i / kFs, a[0][i], a[1][i]); break; }
        return 0;
    }
    if (argc >= 2 && !std::strcmp(argv[1], "--probe")) {
        // --probe <patch> [knob value]... [fx0] : triad peak / rms / peak time
        Synth s;
        const int p = argc > 2 ? std::atoi(argv[2]) : 0;
        s.patch(p);
        for (int i = 3; i + 1 < argc; i += 2) {
            if (!std::strcmp(argv[i], "fx")) { s.eng->dbgFxBypass = std::atoi(argv[i + 1]) != 0; continue; }
            s.core->setParam(std::atoi(argv[i]), (float)std::atof(argv[i + 1]));
        }
        Vec R;
        Vec L = render(s.core.get(), hold(testNotes(p), 0, (size_t)(2.0 * kFs)), (size_t)(2.5 * kFs), &R);
        size_t pi = 0;
        for (size_t i = 0; i < L.size(); ++i) if (std::fabs(L[i]) > std::fabs(L[pi])) pi = i;
        std::printf("%s: peak %.1f dB at %.4f s, rms(0.02..1.8) %.1f dB\n", P(p).name, db(std::fabs(L[pi])), pi / kFs,
                    db(rms(L, 960, (size_t)(1.8 * kFs))));
        for (size_t a = 0; a + 4800 <= L.size(); a += 4800) std::printf("%.1f ", db(tk::peakAbs(L, a, a + 4800)));
        std::printf("\n");
        std::printf("centroid@0.05 %.0f Hz, @0.5 %.0f Hz, amp-centroid %.0f Hz, hf share %.1f dB\n", centroid(L, (size_t)(0.05 * kFs), 16384),
                    centroid(L, (size_t)(0.5 * kFs), 16384), centroidAmp(L, (size_t)(0.05 * kFs), 16384), hfShare(L, (size_t)(0.05 * kFs), 16384, 2000.0));
        const double f = expectedF0(p, testNotes(p)[0]);
        for (double t0 : {0.05, 0.15, 0.4, 0.8, 1.2})
            std::printf("pitch@%.2f: %.2f cents\n", t0, 1200 * std::log2(tk::pitchAutocorr(L, (size_t)(t0 * kFs), (size_t)(0.5 * kFs), kFs, 25, 2000) / f));
        tk::writeWav((gOutDir + "/probe.wav").c_str(), L, R, kFs);
        return 0;
    }
    if (analyze) {
        testLevels(true);
        analyzePatches();
        renderDemos(true);
        if (verbose) testKnobs(true);
        return tk::finish("Plastikeys (analysis)");
    }
    const int n = N(), all = items();
    if (tk::section("params")) testParams();
    if (tk::section("osc")) testOscillators();
    if (tk::section("levels", all)) testLevels(verbose);
    if (tk::section("loudness", n)) testLoudness(verbose);
    if (tk::section("pitch", n)) testPitch();
    if (tk::section("clicks", n)) testClicks();
    if (tk::section("midi", n)) testMidi();
    if (tk::section("consistency", n)) testConsistency();
    if (tk::section("knobs", all)) testKnobs(verbose);
    if (tk::section("travel", n)) testTravel(verbose);
    if (tk::section("metalsweep")) testMetalSweep();
    if (tk::section("monotonic", all)) testMonotonic();
    if (tk::section("tempo")) testTempo();
    if (tk::section("rates", n)) testRatesBlocks();
    if (tk::section("state")) testState();
    if (tk::section("oldprojects")) testOldProjects();
    if (tk::section("oldsessions", oldSessions())) testOldSessions();
    if (tk::section("fretless")) { testFretless(false); testFretless(true); }
    if (tk::section("monorepeat")) testMonoRepeat();
    if (tk::section("newcontrols", n)) testNewControls();
    if (tk::section("bitebands")) testBiteBands();
    if (tk::section("hostpatch", n)) testHostPatch();
    if (tk::section("oldslots")) testOldSlots();
    if (tk::section("detunelean", n)) testDetuneLean();
    if (tk::section("fulllight", kOldPatches)) testFullLight();
    if (tk::section("performance")) testPerformance();
    if (tk::section("bassfundamental")) testBassFundamental();
    if (tk::section("patchchange")) testPatchChange();
    if (tk::section("reedrates")) testReedRates();
    if (tk::section("release")) testLiveRelease();
    if (tk::section("tail", n)) testTail();
    if (tk::section("realtime")) testRealtime();
    if (tk::section("reset")) testResetValue();
    if (tk::section("valuetext", all)) testValueText();
    if (tk::section("stress")) testStress();
    if (tk::section("crunch")) testCrunch();
    if (tk::section("demos", n)) renderDemos(false);
    if (tk::section("gui")) { testScreenshot(); testEditor(); }
    if (tk::section("cpu", 1, tk::Exclusive)) testCpu();
    return tk::finish("Plastikeys");
}
