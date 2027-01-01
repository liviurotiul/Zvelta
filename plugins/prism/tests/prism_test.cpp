// Prism tests (links the core directly). What they cover:
// identity/text, per-patch level, pitch, clicks (note on/off/steal/legato/patch change/state load),
// sustain + CC120/123, every knob audible on every patch, tempo sync (arp grid, duck, wobble,
// riser), sample rates, block sizes, state round-trip, stress, CPU, screenshot, demos.
// "review.*": regressions found by reviews of v1.0 / v1.1. "fix.*": one section for each bug fixed in v1.2.
// "oldsession.*": states of v1.0 and v1.1 open on the same patch, the same values and the same sound.
// "--levels" prints the output trims for prism_patches.cpp.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "testkit.h"
#include "dsp/fft.h"
#include "gui/pixel_gui.h"
#include "prism_engine.h"
#include "prism_patches.h"
#include "prism_tables.h"

prism::Engine* prismEngine(PluginCore* c);
#include "v11_states.h"

namespace {

using namespace prism;
const double PI = 3.14159265358979;

struct Out { std::vector<float> L, R; };

// like tk::runSynth, plus a transport start position and a stopped transport option
Out render(PluginCore* core, std::vector<MidiEvent> ev, double sec, double fs, double bpm = 120.0, int block = 256,
           double ppq0 = 0.0, bool playing = true) {
    const size_t N = (size_t)(sec * fs);
    std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
    Out o;
    o.L.assign(N, 0.f); o.R.assign(N, 0.f);
    std::vector<float> zero(block, 0.f), l(block), r(block);
    std::vector<MidiEvent> chunk;
    size_t e = 0;
    for (size_t p = 0; p < N; p += block) {
        const int n = (int)std::min<size_t>(block, N - p);
        chunk.clear();
        while (e < ev.size() && (size_t)ev[e].offset < p + n) {
            MidiEvent m = ev[e++];
            m.offset = (int32_t)((size_t)m.offset < p ? 0 : (size_t)m.offset - p);
            chunk.push_back(m);
        }
        Transport t;
        t.valid = true; t.bpm = bpm; t.playing = playing;
        t.ppq = ppq0 + (double)p / fs * bpm / 60.0;
        core->setTransport(t);
        core->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {zero.data(), zero.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, n);
        core->setMidi(nullptr, 0);
        std::memcpy(o.L.data() + p, l.data(), n * sizeof(float));
        std::memcpy(o.R.data() + p, r.data(), n * sizeof(float));
    }
    return o;
}

int S(double sec, double fs) { return (int)std::lround(sec * fs); }

// ---- BS.1770 K-weighted loudness (LUFS) of [a, b)
struct Biquad {
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    double tick(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
void kWeight(double fs, Biquad& s1, Biquad& s2) {
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(PI * f0 / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        s1 = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan(PI * f0 / fs);
        const double a0 = 1.0 + K / Q + K * K;
        s2 = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
    }
}
double lufs(const Out& o, size_t a, size_t b, double fs) {
    b = std::min(b, o.L.size());
    Biquad l1, l2, r1, r2;
    kWeight(fs, l1, l2); kWeight(fs, r1, r2);
    double e = 0;
    for (size_t i = 0; i < b; ++i) {
        const double yl = l2.tick(l1.tick(o.L[i])), yr = r2.tick(r1.tick(o.R[i]));
        if (i >= a) e += yl * yl + yr * yr;
    }
    return -0.691 + 10.0 * std::log10(e / std::max<size_t>(1, b - a) + 1e-20);
}
// max loudness over sliding windows of 'win' seconds (100 ms hop): LUFS-S (3 s) or LUFS-M (0.4 s)
double lufsMax(const Out& o, double win, double fs, size_t from = 0) {
    const size_t N = o.L.size();
    Biquad l1, l2, r1, r2;
    kWeight(fs, l1, l2); kWeight(fs, r1, r2);
    std::vector<double> e(N);
    for (size_t i = 0; i < N; ++i) {
        const double yl = l2.tick(l1.tick(o.L[i])), yr = r2.tick(r1.tick(o.R[i]));
        e[i] = yl * yl + yr * yr;
    }
    const size_t w = (size_t)(win * fs), hop = (size_t)(0.1 * fs);
    double best = -200;
    for (size_t a = from; a + w <= N; a += hop) {
        double s = 0;
        for (size_t i = a; i < a + w; ++i) s += e[i];
        best = std::max(best, -0.691 + 10.0 * std::log10(s / w + 1e-20));
    }
    return best;
}
bool decaying(const Patch& p) { return p.amp.s == 0.0f || p.arp != A_OFF; }
// keys and bells die away under a held chord: they are played as repeated chords, and their level is that of the phrase
bool struck(const Patch& p) { return p.vmode == V_POLY && p.a.type == O_FM && p.fm.op[0].s < 0.5f && p.amp.s > 0; }
double patchLoudness(const Patch& p, const Out& o, double fs) { return lufsMax(o, decaying(p) ? 0.4 : 3.0, fs); }

double peakDb(const Out& o, size_t a = 0, size_t b = (size_t)-1) {
    return 20.0 * std::log10(std::max(tk::peakAbs(o.L, a, b), tk::peakAbs(o.R, a, b)) + 1e-12);
}
bool finite(const Out& o) { return tk::allFinite(o.L) && tk::allFinite(o.R); }
std::vector<float> mono(const Out& o) {
    std::vector<float> m(o.L.size());
    for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * (o.L[i] + o.R[i]);
    return m;
}
// 2nd-order high-pass (click detector front end)
std::vector<float> hp(const std::vector<float>& x, double fc, double fs) {
    const double K = std::tan(PI * fc / fs), Q = 0.7071;
    const double a0 = 1 + K / Q + K * K;
    Biquad f{1 / a0, -2 / a0, 1 / a0, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0};
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = (float)f.tick(x[i]);
    return y;
}
// band energies (1/2-octave bands 40 Hz..16 kHz) in dB over [a, b)
std::vector<double> bands(const std::vector<float>& x, size_t a, size_t b, double fs) {
    const int N = 8192;
    dsp::FFT fft;
    fft.init(N);
    std::vector<double> acc(N / 2, 0.0);
    std::vector<dsp::Cf> buf(N);
    int frames = 0;
    for (size_t s = a; s + N <= b; s += N / 2) {
        for (int i = 0; i < N; ++i) buf[i] = {(float)(x[s + i] * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1)))), 0.f};
        fft.forward(buf.data());
        for (int k = 0; k < N / 2; ++k) acc[k] += (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
        ++frames;
    }
    std::vector<double> out;
    for (double f = 40; f < 16000; f *= 1.41421356) {
        const int k0 = (int)(f / fs * N), k1 = std::max(k0 + 1, (int)(f * 1.41421356 / fs * N));
        double e = 0;
        for (int k = k0; k < k1 && k < N / 2; ++k) e += acc[k];
        out.push_back(10 * std::log10(e / std::max(1, frames) + 1e-12));
    }
    return out;
}
double centroid(const std::vector<float>& x, size_t a, size_t b, double fs, int hop = 8192) {
    const int N = 8192;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> buf(N);
    double num = 0, den = 0;
    for (size_t s = a; s + N <= b; s += hop) {
        for (int i = 0; i < N; ++i) buf[i] = {(float)(x[s + i] * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1)))), 0.f};
        fft.forward(buf.data());
        for (int k = 1; k < N / 2; ++k) {
            const double m = std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i);
            num += m * k * fs / N; den += m;
        }
    }
    return den > 0 ? num / den : 0;
}
// RMS envelope in dB, 20 ms frames
std::vector<double> envDb(const std::vector<float>& x, double fs) {
    const size_t w = (size_t)(0.02 * fs);
    std::vector<double> e;
    for (size_t s = 0; s + w <= x.size(); s += w) e.push_back(tk::rmsDb(x, s, s + w));
    return e;
}

// energy (dB) of x[a, b) between f0 and f1 Hz (Hann frames, 8192)
double bandDb(const std::vector<float>& x, size_t a, size_t b, double f0, double f1, double fs) {
    const int N = 8192;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> buf(N);
    double e = 0;
    for (size_t s = a; s < b; s += N / 2) {
        for (int i = 0; i < N; ++i) {
            const float v = s + i < b && s + i < x.size() ? x[s + i] : 0.f;
            buf[i] = {(float)(v * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1)))), 0.f};
        }
        fft.forward(buf.data());
        for (int k = 1; k < N / 2; ++k) {
            const double f = (double)k * fs / N;
            if (f >= f0 && f < f1) e += (double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i;
        }
    }
    return 10 * std::log10(e + 1e-20);
}
// max |second difference| of x[a, b)
double maxD2(const std::vector<float>& x, size_t a, size_t b) {
    double m = 0;
    for (size_t i = std::max<size_t>(a, 2); i < b && i < x.size(); ++i) m = std::max(m, std::fabs((double)x[i] - 2.0 * x[i - 1] + x[i - 2]));
    return m;
}

// level (dB) of the strongest component within +-3 % of f in x[a, a + len) (Hann, zero-padded DFT)
double harmDb(const std::vector<float>& x, size_t a, size_t len, double f, double fs) {
    double best = -300;
    for (int k = -6; k <= 6; ++k) {
        const double fk = f * (1.0 + 0.005 * k), w = 2.0 * PI * fk / fs;
        double re = 0, im = 0;
        for (size_t i = 0; i < len && a + i < x.size(); ++i) {
            const double h = 0.5 - 0.5 * std::cos(2.0 * PI * (double)i / (double)(len - 1));
            re += x[a + i] * h * std::cos(w * (double)i); im -= x[a + i] * h * std::sin(w * (double)i);
        }
        best = std::max(best, 10.0 * std::log10(re * re + im * im + 1e-30));
    }
    return best;
}
// spectral centroid (Hz) of x[a, a + len)
double centroidShort(const std::vector<float>& x, size_t a, size_t len, double fs) {
    const int N = 8192;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> buf(N);
    for (int i = 0; i < N; ++i) {
        const float v = (size_t)i < len && a + i < x.size() ? x[a + i] : 0.f;
        buf[i] = {(float)(v * (0.5 - 0.5 * std::cos(2 * PI * i / (double)(len - 1)))), 0.f};
    }
    fft.forward(buf.data());
    double num = 0, den = 0;
    for (int k = 1; k < N / 2; ++k) {
        const double m = std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i);
        num += m * k * fs / N; den += m;
    }
    return den > 0 ? num / den : 0;
}

bool isBass(const Patch& p) { return !std::strcmp(p.cat, "BASS"); }
bool isMonoLead(const Patch& p) { return !isBass(p) && p.vmode != V_POLY && std::strcmp(p.cat, "FX") != 0; }
// the level / reference stimulus: triad, C2 mono for basses, C4 for mono leads, C3 for SUB DROP
std::vector<int> refNotes(const Patch& p) {
    if (isBass(p)) return {36};
    if (isMonoLead(p)) return {60};
    if (p.vmode != V_POLY) return {48};
    return {48, 52, 55};
}
std::vector<MidiEvent> hold(const std::vector<int>& notes, double on, double off, double fs, int vel = 100) {
    std::vector<MidiEvent> ev;
    for (int n : notes) ev.push_back(tk::noteOn(S(on, fs), n, vel));
    for (int n : notes) ev.push_back(tk::noteOff(S(off, fs), n));
    return ev;
}

// patch a core plays with its present parameters
int slotOf(PluginCore& c) { return patchIndexOf(c.param(kPatch), c.param(kPatchMap), c.param(kResponse)); }
const int kTextParams[] = {kMorph, kBright, kSpread, kMotion, kDrive, kAttack, kLength, kPump, kSpace, kVolume, kTouch, kRate, kResponse};

void setup(PluginCore* c, int p, double fs = 48000, int block = 4096) {
    c->prepare(fs, block);
    c->loadProgram(p);
    c->reset();
}

std::string fileName(int i, const char* host) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%02d_", i + 1);
    std::string s = buf;
    for (const char* q = host; *q; ++q) s += (*q == ' ') ? '_' : *q;
    return s + ".wav";
}

} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    // screenshots go to the current dir (Prism_gui{,_tooltip,_active,_preset_tooltip}.bmp); demos next to the exe: <out>/demos/Prism/
    std::string exeDir = argc > 0 ? argv[0] : "";
    {
        const size_t k = exeDir.find_last_of("/\\");
        exeDir = k == std::string::npos ? std::string(".") : exeDir.substr(0, k);
    }
    const std::string shot = "Prism_gui.bmp";
    const std::string demoDir = exeDir + "/../demos/";
    const bool quick = argc > 1 && !std::strcmp(argv[1], "--levels");

    std::unique_ptr<PluginCore> core(createPluginCore());
    Engine* eng = prismEngine(core.get());
    const double fs = 48000.0;
    const int NP = numPatches();

    // ================================================================ R. review regressions
    // R1. the tempo-synced echo is audible: first echo vs dry, isolated by bypassing the delay
    if (tk::section("review.echo", NP)) for (int p = 0; p < NP; ++p) {
        const Patch& P = patch(p);
        if (!tk::mine(p) || P.dlyRatio < 1.0f) continue;
        const int note = refNotes(P)[0] + 12;
        std::vector<MidiEvent> ev = {tk::noteOn(0, note, 100), tk::noteOff(S(P.arp != A_OFF ? 0.3 : 0.12, fs), note)};
        // fresh instances: synth::Reverb::reset() keeps its modulation phase (library bug)
        Out a, b;
        for (int pass = 0; pass < 2; ++pass) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            setup(c.get(), p);
            prismEngine(c.get())->testNoDelay = pass == 1;
            (pass ? b : a) = render(c.get(), ev, 1.2, fs);
        }
        size_t on = 0;   // onset (an arp starts on its own grid step)
        while (on < b.L.size() && std::fabs(b.L[on]) < 1e-3f && std::fabs(b.R[on]) < 1e-3f) ++on;
        const double tE = P.dlyBeats * 0.5 + (double)on / fs;
        std::vector<float> d(a.L.size());
        for (size_t i = 0; i < d.size(); ++i) d[i] = std::max(std::fabs(a.L[i] - b.L[i]), std::fabs(a.R[i] - b.R[i]));
        const double dry = peakDb(b, on, on + S(0.15, fs));
        const double echo = 20 * std::log10(tk::peakAbs(d, S(tE - 0.005, fs), S(tE + 0.15, fs)) + 1e-12);
        std::printf("echo %-13s first echo %.1f dB re dry (onset %.3f s, diff before %.1f dB)\n", P.name, echo - dry, (double)on / fs,
                    20 * std::log10(tk::peakAbs(d, 0, S(tE - 0.01, fs)) + 1e-12) - dry);
        TK_CHECK(echo - dry > -18.0 && echo - dry < -4.0, "%s first echo %.1f dB re dry", P.name, echo - dry);
    }
    // R2. low basses keep audible mids (150 Hz - 3 kHz vs the whole note), no sub-octave below f0
    if (tk::section("review.mids")) for (int p : {19, 20}) {
        for (int note : {28, 35}) {
            setup(core.get(), p);
            auto o = render(core.get(), hold({note}, 0.0, 0.6, fs, 110), 0.6, fs);
            const auto m = mono(o);
            const double all = bandDb(m, S(0.05, fs), S(0.45, fs), 10, 20000, fs);
            const double mid = bandDb(m, S(0.05, fs), S(0.45, fs), 150, 3000, fs) - all;
            const double inf = bandDb(m, S(0.05, fs), S(0.45, fs), 5, 0.75 * 440 * std::pow(2, (note - 69) / 12.0), fs) - all;
            std::printf("mids %-13s note %d: 150-3k %.1f dB, below f0 %.1f dB\n", patch(p).name, note, mid, inf);
            TK_CHECK(mid > -20.0, "%s note %d mids %.1f dB", patch(p).name, note, mid);
            TK_CHECK(inf < -20.0, "%s note %d energy below f0 %.1f dB", patch(p).name, note, inf);
        }
    }
    // R3. mono / bass patches are centred; poly key panning stays moderate
    if (tk::section("review.balance", NP)) for (int p = 0; p < NP; ++p) {
        if (!tk::mine(p)) continue;
        const Patch& P = patch(p);
        if (P.l1.dest[0] == D_PAN || P.l1.dest[1] == D_PAN || P.arp != A_OFF) continue;
        // per-note pan is off for mono / bass patches; unison voices keep a small random L/R
        const bool uni = P.a.n > 1 || P.b.n > 1;
        const double lim = P.vmode == V_POLY && !P.monoBass ? 3.5 : (uni ? 2.5 : 1.0);
        double worst = 0;
        for (int note : {28, 40, 84}) {
            setup(core.get(), p);
            core->setParam(kSpace, 0.0f);
            auto o = render(core.get(), hold({note}, 0.0, 0.5, fs), 0.5, fs);
            const auto l = hp(o.L, 200, fs), r = hp(o.R, 200, fs);
            const double bal = tk::rmsDb(l, S(0.05, fs), S(0.45, fs)) - tk::rmsDb(r, S(0.05, fs), S(0.45, fs));
            if (std::fabs(bal) > std::fabs(worst)) worst = bal;
        }
        std::printf("balance %-13s worst L/R %.1f dB\n", P.name, worst);
        TK_CHECK(std::fabs(worst) < lim, "%s L/R balance %.1f dB", P.name, worst);
    }
    // R4. hard 4-note chords (velocity 127, with octave) stay under -1 dBFS with little limiting
    if (tk::section("review.chord127", NP)) for (int p = 0; p < NP; ++p) {
        const Patch& P = patch(p);
        if (!tk::mine(p) || P.vmode != V_POLY) continue;
        double pk = -200, gr = 0;
        for (int root : {48, 60}) {
            setup(core.get(), p);
            auto o = render(core.get(), hold({root, root + 4, root + 7, root + 12}, 0.05, 1.5, fs, 127), 2.0, fs);
            pk = std::max(pk, peakDb(o));
            gr = std::max(gr, (double)eng->limMaxGrDb);
        }
        std::printf("vel127 chord %-13s peak %.1f dBFS, limiter %.1f dB\n", P.name, pk, gr);
        TK_CHECK(pk <= -1.0, "%s velocity-127 chord peak %.1f dBFS", P.name, pk);
        TK_CHECK(gr <= 5.0, "%s velocity-127 chord limiter gain reduction %.1f dB", P.name, gr);
    }
    // R5. the riser keeps rising to the end of its build
    if (tk::section("review.riser")) {
        setup(core.get(), 22);
        auto o = render(core.get(), hold({48, 55}, 0.0, 8.0, fs), 8.0, fs);
        const double start = lufs(o, S(0.4, fs), S(0.8, fs), fs);
        const double mid = lufs(o, S(3.6, fs), S(4.0, fs), fs), end = lufs(o, S(7.6, fs), S(8.0, fs), fs);
        std::printf("riser loudness %.1f / %.1f / %.1f LUFS-M (start / mid / end)\n", start, mid, end);
        TK_CHECK(end >= mid + 2.0, "riser end %.1f vs mid %.1f", end, mid);
        TK_CHECK(mid >= start + 1.0, "riser mid %.1f vs start %.1f", mid, start);
    }
    // R6. Glass Keys tine lasts: 2-8 kHz in 30-150 ms at velocity 110, C4
    if (tk::section("review.tine")) {
        setup(core.get(), 9);
        core->setParam(kSpace, 0.0f);
        auto o = render(core.get(), hold({60}, 0.0, 1.0, fs, 110), 1.0, fs);
        const auto m = mono(o);
        const double t = bandDb(m, S(0.03, fs), S(0.15, fs), 2000, 8000, fs) - bandDb(m, S(0.03, fs), S(0.15, fs), 10, 20000, fs);
        std::printf("glass keys tine 30-150 ms: %.1f dB\n", t);
        TK_CHECK(t > -30.0, "Glass Keys tine %.1f dB", t);
    }
    // R7. CC120 during a pending steal fade does not jump
    if (tk::section("review.cc120steal")) for (int p : {9, 12, 5}) {
        double d[2];
        for (int steal = 0; steal < 2; ++steal) {
            setup(core.get(), p);
            core->setParam(kSpace, 0.0f);
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 13; ++k) ev.push_back(tk::noteOn(0, 48 + 2 * k, 100));
            const size_t t0 = S(0.4, fs);
            if (steal) ev.push_back(tk::noteOn((int)t0 + 60, 90, 100));
            MidiEvent cc = tk::noteOn((int)t0 + 90, 0, 0);
            cc.status = 0xB0; cc.data1 = 120; cc.data2 = 0;
            ev.push_back(cc);
            auto o = render(core.get(), ev, 0.6, fs, 120, 4096);
            d[steal] = maxD2(mono(o), t0 + 90, t0 + 90 + S(0.01, fs));
        }
        std::printf("cc120 %-13s d2 %.4f with steal, %.4f without\n", patch(p).name, d[1], d[0]);
        TK_CHECK(d[1] <= 2.0 * d[0] + 1e-4, "%s CC120 during steal fade jumps (%.4f vs %.4f)", patch(p).name, d[1], d[0]);
    }
    // R8. low end mono-compatible on wide patches: side vs mid at 40-100 Hz on a C2 note
    if (tk::section("review.lowside")) for (int p : {0, 1, 12, 13, 14, 16}) {
        setup(core.get(), p);
        core->setParam(kSpace, 0.0f);
        auto o = render(core.get(), hold({36}, 0.0, 1.5, fs), 1.5, fs);
        std::vector<float> m(o.L.size()), sd(o.L.size());
        for (size_t i = 0; i < m.size(); ++i) { m[i] = 0.5f * (o.L[i] + o.R[i]); sd[i] = 0.5f * (o.L[i] - o.R[i]); }
        const double r = bandDb(sd, S(0.3, fs), S(1.4, fs), 40, 100, fs) - bandDb(m, S(0.3, fs), S(1.4, fs), 40, 100, fs);
        std::printf("low side %-13s side-mid 40-100 Hz %.1f dB\n", patch(p).name, r);
        TK_CHECK(r < -9.0, "%s low side %.1f dB re mid", patch(p).name, r);
    }
    // R9. double-click restores the current patch's defaults
    if (tk::section("review.reset")) for (int p : {0, 15, 19, 21}) {
        core->loadProgram(p);
        for (int k : {kMotion, kDrive, kPump, kSpace})
            TK_CHECK(std::fabs(core->resetValue(k) - core->param(k)) < 1e-6, "%s reset value of %s", patch(p).name, core->info(k).name);
    }

    // ================================================================ 0. identity, text
    if (tk::section("text")) {
        std::printf("wavetables built in %.1f ms\n", wavetableBuildMs());
        const PluginDescriptor& d = pluginDescriptor();
        TK_CHECK(!std::strcmp(d.name, "Prism") && d.isInstrument, "descriptor");
        TK_CHECK(d.vst2Id == (('L' << 24) | ('v' << 16) | ('P' << 8) | 'r'), "vst2 id");
        TK_CHECK(!std::strcmp(d.vst3Category, "Instrument|Synth"), "vst3 category");
        TK_CHECK(core->numParams() == kNumParams && kNumParams == 15, "param count changed (persistent IDs!)");
        TK_CHECK(core->info(kPatch).stepCount == kPatchSteps && kPatchSteps == 63 && NP <= kPatchSteps + 1, "patch grid must stay 64 slots (persistent format)");
        TK_CHECK(core->numPrograms() == NP && NP == 37 && kV11Patches == 26, "programs = patches");
        const char* forbidden[] = {"MOOG", "ROLAND", "JP", "YAMAHA", "DX", "SERUM", "VITAL", "HOOVER", "CASIO", "DOOM"};
        int maxLen = 0;
        for (int i = 0; i < kNumParams; ++i) {
            TK_CHECK(std::strlen(core->info(i).name) <= 8, "label too long: %s", core->info(i).name);
        }
        for (int p = 0; p < NP; ++p) {
            const Patch& P = patch(p);
            TK_CHECK(std::strlen(P.name) <= 12, "patch name too long: %s", P.name);
            TK_CHECK(core->programCategory(p) && core->programCategory(p)[0], "category");
            std::string up = P.name;
            for (const char* f : forbidden) TK_CHECK(up.find(f) == std::string::npos, "forbidden word %s in %s", f, P.name);
            core->loadProgram(p);
            for (int k : kTextParams)
                for (int s = 0; s <= 100; ++s) {
                    char buf[64];
                    core->setParam(k, s / 100.0f);
                    core->displayText(k, buf, sizeof buf);
                    maxLen = std::max(maxLen, (int)std::strlen(buf));
                    TK_CHECK(std::strlen(buf) <= 8, "value text too long: %s (%s, %s)", buf, core->info(k).name, P.name);
                }
        }
        std::printf("text: longest knob value %d chars\n", maxLen);
        // value text style: "<number> <unit>" with exactly one space, or a single word
        auto styleOk = [](const std::string& s) {
            if (s.empty()) return false;
            size_t i = 0;
            if (s[0] == '-' || s[0] == '+') ++i;
            const size_t d0 = i;
            if (s.compare(i, 3, "inf") == 0 || s.compare(i, 3, "INF") == 0) i += 3;
            else while (i < s.size() && (std::isdigit((unsigned char)s[i]) || s[i] == '.')) ++i;
            if (i == d0) // a word (OFF, OPEN, patch names): starts with a letter
                return std::isalpha((unsigned char)s[0]) != 0;
            if (i == s.size()) return true; // plain number
            if (s[i] != ' ' || i + 1 >= s.size()) return false;
            for (size_t j = i + 1; j < s.size(); ++j)
                if (!std::isalpha((unsigned char)s[j]) && s[j] != '%') return false;
            return true;
        };
        int styleChecked = 0;
        for (int p = 0; p < NP; ++p) {
            core->loadProgram(p);
            for (int k : kTextParams)
                for (int s = 0; s <= 200; ++s) {
                    char h[64], d[64];
                    core->setParam(k, s / 200.0f);
                    core->hostText(k, s / 200.0f, h, sizeof h);
                    core->displayText(k, d, sizeof d);
                    TK_CHECK(styleOk(h), "host text style: '%s' (%s, %s)", h, core->info(k).name, patch(p).name);
                    TK_CHECK(styleOk(d), "display text style: '%s' (%s, %s)", d, core->info(k).name, patch(p).name);
                    styleChecked += 2;
                }
        }
        std::printf("text: %d value texts match the \"<number> <unit>\" / word style\n", styleChecked);
        // program loading sets Patch + macro defaults
        core->loadProgram(7);
        TK_CHECK(core->param(kPatch) == patchValue(7) && core->param(kPatchMap) == 1.0f, "program sets patch");
        TK_CHECK(std::fabs(core->param(kMotion) - patch(7).defMotion) < 1e-6, "program sets macro defaults");
    }

    // ================================================================ 1. level per patch
    if (tk::section("level", NP)) for (int p = 0; p < NP; ++p) {
        if (!tk::mine(p)) continue;
        const Patch& P = patch(p);
        setup(core.get(), p);
        // a riser is measured over its whole 4-bar build (it swells up to the drop)
        const double hl = P.riseBars ? 8.05 : 3.05;
        auto o = render(core.get(), hold(refNotes(P), 0.05, hl, fs), hl + 0.55, fs);
        double l = patchLoudness(P, o, fs);
        if (struck(P)) {
            setup(core.get(), p);
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 8; ++k) for (const MidiEvent& e : hold({48, 52, 55}, k * 0.5, k * 0.5 + 0.4, fs)) ev.push_back(e);
            l = lufsMax(render(core.get(), ev, 4.0, fs), 3.0, fs);
        }
        const double pk = peakDb(o);
        const double c = centroid(mono(o), S(0.1, fs), S(3.0, fs), fs);
        // mono-sum loss vs stereo (RMS) of the dry synth (SPACE 0: ping-pong echoes are hard-panned)
        setup(core.get(), p);
        core->setParam(kSpace, 0.0f);
        o = render(core.get(), hold(refNotes(P), 0.05, 3.05, fs), 3.6, fs);
        const double st = 10 * std::log10(0.5 * (std::pow(10, tk::rmsDb(o.L, S(0.3, fs), S(3, fs)) / 10) + std::pow(10, tk::rmsDb(o.R, S(0.3, fs), S(3, fs)) / 10)));
        const double ml = tk::rmsDb(mono(o), S(0.3, fs), S(3, fs)) - st;
        std::printf("%-3d %-13s %7.1f LUFS, peak %7.1f, centroid %8.0f Hz, mono sum %7.1f dB\n", p + 1, P.name, l, pk, c, ml);
        TK_CHECK(finite(o), "%s not finite", P.name);
        TK_CHECK(pk >= -18.0 && pk <= -1.0, "%s peak %.1f dBFS outside -18..-1", P.name, pk);
        TK_CHECK(std::fabs(l + 16.0) <= 2.5, "%s loudness %.1f LUFS (target -16)", P.name, l);
        TK_CHECK(ml > -3.5, "%s mono-sum loss %.1f dB", P.name, ml);
        if (quick) std::printf("TRIM %d %.2f %.2f\n", p, -16.0 - l, -2.0 - pk);
    }
    if (quick) return tk::finish("Prism (levels only)");

    // ================================================================ 2. pitch
    if (tk::section("pitch", NP)) {
        // sine reference: DJENT SUB with MORPH 0 is the pure sub sine at the played note
        double worst = 0;
        if (tk::once()) for (int note : {24, 45, 69, 93, 108}) {
            setup(core.get(), 19);
            core->setParam(kMorph, 0.0f);
            core->setParam(kDrive, 0.0f);
            core->setParam(kSpace, 0.0f);
            auto o = render(core.get(), {tk::noteOn(0, note)}, 1.0, fs);
            const double f = tk::peakFreq(o.L, S(0.3, fs), S(0.6, fs), fs, 20, 20000);
            const double ex = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            const double ct = 1200 * std::log2(f / ex);
            worst = std::max(worst, std::fabs(ct));
            TK_CHECK(std::fabs(ct) < 0.5, "sine pitch note %d: %.2f ct", note, ct);
        }
        std::printf("\npitch (sine, peakFreq, notes 24..108): worst %.3f ct\n", worst);
        // every patch at C3 (pitch env settled, arp single note, macros that move pitch at rest)
        double worstPatch = 0;
        for (int p = 0; p < NP; ++p) {
            const Patch& P = patch(p);
            if (!tk::mine(p) || P.pe.rise) continue;   // RISER: pitch rise checked in the tempo section
            setup(core.get(), p);
            core->setParam(kMotion, 0.0f);
            core->setParam(kSpread, 0.0f);
            core->setParam(kSpace, 0.0f);
            core->setParam(kPump, 0.0f);
            core->setParam(kDrive, 0.0f);
            const bool bell = !std::strcmp(P.name, "FM BELL");
            if (bell) core->setParam(kMorph, 0.0f);
            if (P.arp != A_OFF) {   // open filter, full gate, slow sweep
                core->setParam(kBright, 1.0f); core->setParam(kMotion, 1.0f); core->setParam(kLength, 1.0f);
            }
            const int note = 48;
            const double expect = 440.0 * std::pow(2.0, (note + (P.pe.lengthScales ? P.pe.to : 0) - 69) / 12.0);
            auto o = render(core.get(), {tk::noteOn(S(0.05, fs), note)}, 2.4, fs);
            const auto m = mono(o);
            double f;
            size_t a = S(0.35, fs), len = S(0.12, fs);
            if (P.arp != A_OFF) { a = S(0.14, fs); len = S(0.1, fs); }   // first grid step at 0.125 s
            else if (P.amp.s == 0) { a = S(0.35, fs); len = S(0.1, fs); }   // after the filter sweep
            if (P.pe.lengthScales) { a = S(2.0, fs); len = S(0.3, fs); }
            if (bell) f = tk::peakFreq(m, a, S(0.3, fs), fs, 60, 400);
            else f = tk::pitchAutocorr(m, a, len, fs, 25, 1000);
            double ct = 1200 * std::log2(f / expect);
            // octave equivalence: layers an octave/fifth apart may make the period longer
            double ctm = std::fmod(std::fabs(ct) + 600.0, 1200.0) - 600.0;
            if (std::fabs(std::fabs(ct) - 1902.0) < 30) ctm = std::fabs(ct) - 1902.0;   // +7 st layer -> f0/2 period of a fifth
            worstPatch = std::max(worstPatch, std::fabs(ctm));
            TK_CHECK(std::fabs(ctm) < 3.0, "pitch %s: %.1f Hz vs %.1f Hz (%.1f ct)", P.name, f, expect, ct);
        }
        std::printf("pitch (every patch at C3): worst %.2f ct\n", worstPatch);
        if (tk::once()) {
            // supersaw outer partial and the detune clamp
            setup(core.get(), 0);
            render(core.get(), {}, 0.05, fs);
            std::printf("supersaw outer detune at d=.58: %.1f ct\n", eng->lastOuterCentsA);
            TK_CHECK(std::fabs(eng->lastOuterCentsA - 23.7f) < 1.0f, "supersaw outer detune %.1f ct", eng->lastOuterCentsA);
            core->setParam(kSpread, 1.0f);
            render(core.get(), {}, 0.2, fs);
            TK_CHECK(eng->lastDetuneEffA <= 0.85f + 1e-6f, "dEff clamp %.3f", eng->lastDetuneEffA);
            // pitch bend +2 st (and +12 on RAVE STAB)
            for (int p : {0, 4}) {
                setup(core.get(), p);
                core->setParam(kMotion, 0.0f); core->setParam(kSpread, 0.0f); core->setParam(kSpace, 0.0f);
                auto o = render(core.get(), {tk::pitchBend(0, 1.0f), tk::noteOn(S(0.05, fs), 48)}, 1.0, fs);
                const double f = tk::pitchAutocorr(mono(o), S(0.5, fs), S(0.12, fs), fs, 25, 2000);
                const double ex = 440.0 * std::pow(2.0, (48 + patch(p).bend - 69) / 12.0);
                double ct = 1200 * std::log2(f / ex);
                ct = std::fmod(std::fabs(ct) + 600.0, 1200.0) - 600.0;
                TK_CHECK(std::fabs(ct) < 3.0, "bend %s %.1f ct", patch(p).name, ct);
            }
        }
    }

    // ================================================================ 2b. aliasing and glide
    if (tk::section("alias")) {
        // strongest non-harmonic component (> 30 Hz from any k*f0, 20 Hz..20 kHz) relative to the
        // strongest harmonic, 64k-point Hann FFT
        auto aliasDb = [&](const std::vector<float>& x, size_t start, double f0) {
            const int N = 65536;
            dsp::FFT fft;
            fft.init(N);
            std::vector<dsp::Cf> b(N);
            for (int i = 0; i < N; ++i) b[i] = {(float)(x[start + i] * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1)))), 0.f};
            fft.forward(b.data());
            double harm = 1e-30, alias = 1e-30;
            for (int k = 1; k < N / 2; ++k) {
                const double f = k * fs / N;
                if (f < 20 || f > 20000) continue;
                const double m = (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
                const double h = std::round(f / f0);
                if (h >= 1 && std::fabs(f - h * f0) <= 30.0) harm = std::max(harm, m);
                else alias = std::max(alias, m);
            }
            return 10 * std::log10(alias / harm);
        };
        struct Case { int patch, note; float morph, bright, drive; double limit; const char* what; };
        const Case cases[] = {
            {19, 96, 1.0f, 1.0f, 0.0f, -60, "BLEP pulse, C7"},
            {3, 84, 0.5f, 1.0f, 0.0f, -60, "sync wavetable, C6"},
            {9, 84, 0.5f, 1.0f, 0.0f, -60, "FM keys vel 127, C6"},
            {18, 72, 0.5f, 1.0f, 0.0f, -60, "WT + FM stack, C5"},
            {9, 83, 0.0f, 0.0f, 1.0f, -45, "drive 30 dB, ~1 kHz"},
        };
        for (const Case& c : cases) {
            setup(core.get(), c.patch);
            core->setParam(kMorph, c.morph); core->setParam(kBright, c.bright); core->setParam(kDrive, c.drive);
            core->setParam(kMotion, 0.f); core->setParam(kSpread, 0.f); core->setParam(kSpace, 0.f); core->setParam(kPump, 0.f);
            core->setParam(kLength, 1.0f);
            auto o = render(core.get(), {tk::noteOn(0, c.note, 127)}, 1.8, fs);
            // base = the lowest common partial (subs and 0.5-ratio operators sit an octave down)
            const bool half = patch(c.patch).subLevel > 0 && patch(c.patch).subSemi == -12;
            const double f0 = 440.0 * std::pow(2.0, (c.note - 69) / 12.0) * (half || c.patch == 18 ? 0.5 : 1.0);
            const double a = aliasDb(o.L, S(0.1, fs), f0);
            std::printf("aliasing %-13s %-26s %6.1f dB\n", patch(c.patch).name, c.what, a);
            TK_CHECK(a <= c.limit, "aliasing %s (%s): %.1f dB", patch(c.patch).name, c.what, a);
        }
        // HERO LEAD legato glide C4 -> C5: 95 % of the interval after 70 ms (+-7)
        setup(core.get(), 2);
        core->setParam(kMotion, 0.f); core->setParam(kSpread, 0.f); core->setParam(kSpace, 0.f);
        auto o = render(core.get(), {tk::noteOn(S(0.05, fs), 60), tk::noteOn(S(0.5, fs), 72), tk::noteOff(S(0.52, fs), 60)}, 0.8, fs);
        const auto m = mono(o);
        double t95 = -1;
        for (double t = 0.49; t < 0.7; t += 0.0005) {
            const double f = tk::pitchAutocorr(m, S(t, fs), S(0.01, fs), fs, 240, 1100);
            if (12 * std::log2(f / 261.6256) >= 11.4) { t95 = t + 0.005 - 0.5; break; }
        }
        std::printf("glide: 95 %% of C4->C5 after %.1f ms (design 70)\n", t95 * 1000);
        TK_CHECK(t95 > 0.063 && t95 < 0.077, "glide time %.1f ms", t95 * 1000);
        // HERO LEAD level stays up through the legato change
        const double before = tk::rmsDb(m, S(0.4, fs), S(0.49, fs)), during = tk::rmsDb(m, S(0.5, fs), S(0.57, fs));
        TK_CHECK(during > before - 1.0, "legato dips the level (%.1f -> %.1f dB)", before, during);
    }

    // ================================================================ 3. clicks
    if (tk::section("clicks")) {
        auto stepRatio = [&](const std::vector<float>& x, size_t ev, double preMs = 50, double postMs = 5) {
            const auto h = hp(x, 8000, fs);
            const double pre = tk::maxStep(h, ev - S(preMs / 1000, fs), ev - S(0.0005, fs));
            const double post = tk::maxStep(h, ev, ev + S(postMs / 1000, fs));
            return post / std::max(pre, 0.002);   // steps below -54 dBFS (8 kHz HP) are inaudible
        };
        // note-off on sustained patches (release tails)
        for (int p : {0, 12, 2, 17, 9}) {
            setup(core.get(), p);
            auto o = render(core.get(), hold(refNotes(patch(p)), 0.05, 1.5, fs), 2.0, fs);
            const double r = stepRatio(mono(o), S(1.5, fs));
            TK_CHECK(r <= 2.0, "note-off click on %s (ratio %.2f)", patch(p).name, r);
        }
        // steal: 13 notes into 12 voices while ringing
        {
            setup(core.get(), 0);
            std::vector<MidiEvent> ev;
            for (int k = 0; k < 12; ++k) ev.push_back(tk::noteOn(S(0.05 + 0.02 * k, fs), 48 + k));
            ev.push_back(tk::noteOn(S(1.0, fs), 72));
            auto o = render(core.get(), ev, 1.4, fs);
            const double r = stepRatio(mono(o), S(1.0, fs));
            std::printf("\nclicks: steal ratio %.2f", r);
            TK_CHECK(r <= 2.0, "steal click (ratio %.2f)", r);
        }
        // patch change while ringing
        {
            setup(core.get(), 0);
            std::vector<MidiEvent> ev = hold({48, 52, 55}, 0.05, 3.0, fs);
            // render 1 s, change patch, continue
            auto a = render(core.get(), ev, 1.0, fs);
            core->setParam(kPatch, patchValue(12));
            std::vector<MidiEvent> none;
            auto b = render(core.get(), none, 0.3, fs, 120, 256, 2.0);
            std::vector<float> m = mono(a);
            const auto mb = mono(b);
            m.insert(m.end(), mb.begin(), mb.end());
            const auto h = hp(m, 8000, fs);
            const double pre = tk::maxStep(h, S(0.95, fs), S(1.0, fs));
            const double post = tk::maxStep(h, S(1.0, fs), S(1.02, fs));
            std::printf(", patch change ratio %.2f", post / pre);
            TK_CHECK(post <= 2.0 * pre, "patch change click (ratio %.2f)", post / pre);
            TK_CHECK(eng->currentPatch() == 12, "patch switch did not happen");
            TK_CHECK(eng->voicesSounding() == 0, "voices survived the patch change");
        }
        // state load while ringing
        {
            setup(core.get(), 5);
            auto st = core->saveState();
            setup(core.get(), 0);
            auto a = render(core.get(), hold({48, 52, 55}, 0.05, 3.0, fs), 1.0, fs);
            core->loadState(st.data(), st.size());
            auto b = render(core.get(), {}, 0.3, fs, 120, 256, 2.0);
            std::vector<float> m = mono(a);
            const auto mb = mono(b);
            m.insert(m.end(), mb.begin(), mb.end());
            const auto h = hp(m, 8000, fs);
            const double pre = tk::maxStep(h, S(0.95, fs), S(1.0, fs));
            const double post = tk::maxStep(h, S(1.0, fs), S(1.02, fs));
            std::printf(", state load ratio %.2f", post / pre);
            TK_CHECK(post <= 2.0 * pre, "state load click (ratio %.2f)", post / pre);
        }
        // mono legato note change (HERO LEAD) and mono retrigger (DJENT SUB)
        for (int p : {2, 19, 18}) {
            setup(core.get(), p);
            auto o = render(core.get(), {tk::noteOn(S(0.05, fs), 48), tk::noteOn(S(0.8, fs), 55), tk::noteOff(S(0.81, fs), 48)}, 1.2, fs);
            double r = stepRatio(mono(o), S(0.8, fs));
            if (patch(p).vmode == V_MONO) {
                // a mono retrigger replays the patch's pick transient (filter env burst): compare it
                // with the same note played fresh instead of with the sustained sine before it
                setup(core.get(), p);
                auto f = render(core.get(), {tk::noteOn(S(0.8, fs), 55)}, 1.2, fs);
                const auto hf = hp(mono(f), 8000, fs), ho = hp(mono(o), 8000, fs);
                r = tk::maxStep(ho, S(0.8, fs), S(0.805, fs)) / std::max(0.002, tk::maxStep(hf, S(0.8, fs), S(0.805, fs)));
            }
            std::printf(", %s legato %.2f", patch(p).name, r);
            TK_CHECK(r <= 2.0, "mono note change click on %s (ratio %.2f)", patch(p).name, r);
        }
        // All Sound Off while ringing (2 ms fade)
        {
            setup(core.get(), 0);
            auto o = render(core.get(), {tk::noteOn(S(0.05, fs), 48), tk::noteOn(S(0.05, fs), 55), tk::cc(S(0.8, fs), 120, 0)}, 1.2, fs);
            const double r = stepRatio(mono(o), S(0.8, fs));
            std::printf(", all-sound-off %.2f\n", r);
            TK_CHECK(r <= 2.0, "all sound off click (ratio %.2f)", r);
        }
        // note-on: pad attack, and ATTACK = 0 (0.5 ms) vs the same note's steady state. RESPONSE FULL: SNAP makes the
        // first milliseconds brighter than the rest by intention, and the edges of the waveform itself fall into them.
        // A click sits in the attack ramp, so there the first millisecond is compared with everything after it.
        for (int mode = 0; mode < 3; ++mode)   // CLASSIC ATTACK 0, FULL centre, FULL ATTACK 0
            for (int p : {12, 0, 5, 19}) {
                setup(core.get(), p);
                if (mode == 0) { core->setParam(kResponse, 0.0f); core->setParam(kTouch, 0.0f); }
                core->setParam(kAttack, mode == 1 ? 0.5f : 0.0f);
                core->setParam(kSpace, 0.0f);
                const Out o = render(core.get(), {tk::noteOn(S(0.2, fs), 48)}, 1.0, fs);
                const auto h = hp(mono(o), 8000, fs);
                const double t1 = mode == 0 ? 0.205 : 0.201;
                const double onset = tk::maxStep(h, S(0.2, fs), S(t1, fs));
                const double steady = tk::maxStep(h, S(t1, fs), S(0.6, fs));
                TK_CHECK(onset <= 2.0 * std::max(steady, 0.002), "note-on click on %s, mode %d (%.4f vs %.4f)", patch(p).name, mode, onset, steady);
                // DC step at the start
                TK_CHECK(std::fabs(o.L[S(0.2, fs) + 1]) < 0.01, "note-on DC step on %s, mode %d", patch(p).name, mode);
            }
    }

    // ================================================================ 4. MIDI: sustain, CC123, CC120, no stuck notes
    if (tk::section("midi")) {
        setup(core.get(), 0);
        core->setParam(kSpace, 0.0f);
        std::vector<MidiEvent> ev = {tk::cc(0, 64, 127), tk::noteOn(S(0.05, fs), 48), tk::noteOff(S(0.3, fs), 48), tk::cc(S(1.5, fs), 64, 0)};
        auto o = render(core.get(), ev, 3.0, fs);
        const double held = tk::rmsDb(o.L, S(1.2, fs), S(1.4, fs));
        const double after = tk::rmsDb(o.L, S(2.7, fs), S(3.0, fs));
        std::printf("sustain: held %.1f dB, after pedal-up %.1f dB\n", held, after);
        TK_CHECK(held > -40, "sustain pedal did not hold");
        TK_CHECK(after < -90, "pedal-up did not release");
        // CC123 / CC120
        for (int ccn : {123, 120}) {
            setup(core.get(), 0);
            core->setParam(kSpace, 0.0f);
            auto x = render(core.get(), {tk::noteOn(S(0.05, fs), 48), tk::noteOn(S(0.05, fs), 60), tk::cc(S(0.5, fs), ccn, 0)}, 1.5, fs);
            const double tail = ccn == 120 ? tk::rmsDb(x.L, S(0.506, fs), S(0.55, fs)) : tk::rmsDb(x.L, S(1.1, fs), S(1.5, fs));
            TK_CHECK(tail < -90, "CC%d did not silence (%.1f dB)", ccn, tail);
            TK_CHECK(eng->voicesSounding() == 0, "CC%d left voices", ccn);
        }
        // arp + sustain + transport stop: no stuck arp notes
        setup(core.get(), 7);
        core->setParam(kSpace, 0.0f);
        render(core.get(), {tk::cc(0, 64, 127), tk::noteOn(S(0.01, fs), 48), tk::noteOn(S(0.01, fs), 55), tk::noteOff(S(0.2, fs), 48),
                            tk::noteOff(S(0.2, fs), 55)}, 1.0, fs);
        TK_CHECK(eng->voicesSounding() > 0, "arp stopped while the pedal holds");
        render(core.get(), {tk::cc(0, 64, 0)}, 2.0, fs, 120, 256, 2.0, false);
        TK_CHECK(eng->voicesSounding() == 0, "stuck arp note after pedal up + transport stop");
        // velocity: 20 vs 127 follows 1 - s (1 - v^2)
        setup(core.get(), 12);
        core->setParam(kSpace, 0.0f); core->setParam(kMotion, 0.0f);
        auto lo = render(core.get(), {tk::noteOn(0, 48, 20)}, 2.0, fs);
        setup(core.get(), 12);
        core->setParam(kSpace, 0.0f); core->setParam(kMotion, 0.0f);
        auto hi = render(core.get(), {tk::noteOn(0, 48, 127)}, 2.0, fs);
        const double s = patch(12).velSens, v = 20 / 127.0;
        const double expDb = 20 * std::log10(1 - s * (1 - v * v));
        const double got = tk::rmsDb(lo.L, S(1.5, fs), S(2, fs)) - tk::rmsDb(hi.L, S(1.5, fs), S(2, fs));
        TK_CHECK(std::fabs(got - expDb) < 0.5, "velocity curve %.2f vs %.2f dB", got, expDb);
    }
    if (tk::section("modwheel", NP)) {
        // CC1 audibly changes every patch
        int mwDead = 0;
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            const auto notes = refNotes(patch(p));
            setup(core.get(), p);
            auto a = render(core.get(), hold(notes, 0.05, 2.0, fs), 2.6, fs);
            setup(core.get(), p);
            auto ev2 = hold(notes, 0.05, 2.0, fs);
            ev2.push_back(tk::cc(0, 1, 127));
            auto b = render(core.get(), ev2, 2.6, fs);
            // renders are deterministic after reset, so any residual is the wheel's doing
            double ea = 0, er = 0;
            for (size_t i = 0; i < a.L.size(); ++i) {
                ea += (double)a.L[i] * a.L[i] + (double)a.R[i] * a.R[i];
                const double dl = b.L[i] - a.L[i], dr = b.R[i] - a.R[i];
                er += dl * dl + dr * dr;
            }
            const double d = 10 * std::log10(er / std::max(ea, 1e-20) + 1e-20);
            if (d < -25.0) { ++mwDead; std::printf("  mod wheel weak on %s (residual %.1f dB)\n", patch(p).name, d); }
        }
        tk::tallySum("patches that ignore the mod wheel", mwDead, 0);
    }

    // ================================================================ 5. every knob audible on every patch
    if (tk::section("knobs", NP)) {
        int dead = 0;
        std::vector<std::string> loudLines;
        std::printf("\nknob check (max band / envelope difference 0 vs 1, dB):\n");
        std::printf("  %-13s %5s %5s %5s %5s %5s %5s %5s %5s %5s\n", "", "MORPH", "BRGHT", "SPRD", "MOTN", "DRIVE", "ATK", "LEN", "PUMP", "SPACE");
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            const Patch& P = patch(p);
            const auto notes = refNotes(P);
            std::printf("  %-13s", P.name);
            setup(core.get(), p);
            const Out def = render(core.get(), hold(notes, 0.05, 2.0, fs), 3.5, fs);
            const double lDef = patchLoudness(P, def, fs);
            char line[256];
            int lp = std::snprintf(line, sizeof line, "  %-13s", P.name);
            for (int k = 0; k < kVolume; ++k) {
                Out o[2];
                for (int s = 0; s < 2; ++s) {
                    setup(core.get(), p);
                    core->setParam(k, (float)s);
                    if (k != kPump && P.defPump == 0) core->setParam(kPump, 0.0f);
                    o[s] = render(core.get(), hold(notes, 0.05, 2.0, fs), 3.5, fs);
                }
                // loudness change of the extremes vs the patch default (design 6.7)
                const double d0 = patchLoudness(P, o[0], fs) - lDef, d1 = patchLoudness(P, o[1], fs) - lDef;
                lp += std::snprintf(line + lp, sizeof line - lp, " %+4.0f/%+3.0f", d0, d1);
                if (k == kDrive) TK_CHECK(std::fabs(d1) <= 3.0, "%s DRIVE 1 changes loudness by %.1f LU", P.name, d1);
                if (k == kSpace) TK_CHECK(d1 <= 3.0, "%s SPACE 1 adds %.1f LU", P.name, d1);
                if (k == kBright) TK_CHECK(d0 >= -15.0 && d1 <= 6.0, "%s BRIGHT loudness %.1f / %.1f LU", P.name, d0, d1);
                if (k == kMorph || k == kSpread || k == kMotion)
                    TK_CHECK(std::fabs(d0) <= 6.0 && std::fabs(d1) <= 6.0, "%s %s loudness %.1f / %.1f LU", P.name, core->info(k).name, d0, d1);
                const auto m0 = mono(o[0]), m1 = mono(o[1]);
                const auto b0 = bands(m0, S(0.05, fs), S(3.5, fs), fs), b1 = bands(m1, S(0.05, fs), S(3.5, fs), fs);
                double d = 0;
                for (size_t i = 0; i < b0.size(); ++i) if (std::max(b0[i], b1[i]) > -110) d = std::max(d, std::fabs(b0[i] - b1[i]));
                const auto e0 = envDb(m0, fs), e1 = envDb(m1, fs);
                double de = 0;
                for (size_t i = 0; i < e0.size(); ++i) if (std::max(e0[i], e1[i]) > -50) de = std::max(de, std::fabs(e0[i] - e1[i]));
                const double score = std::max(d, de);
                std::printf(" %5.1f", score);
                TK_CHECK(finite(o[0]) && finite(o[1]), "%s knob %d not finite", P.name, k);
                TK_CHECK(peakDb(o[1]) <= 0.0 && peakDb(o[0]) <= 0.0, "%s knob %d clips", P.name, k);
                if (score <= 1.0) { ++dead; std::printf("!"); }
            }
            std::printf("\n");
            loudLines.push_back(line);
        }
        tk::tallySum("dead knob / patch combinations", dead, 0);
        std::printf("knob loudness vs default (LU, knob at 0 / 1), MORPH BRIGHT SPREAD MOTION DRIVE ATTACK LENGTH PUMP SPACE:\n");
        for (auto& l : loudLines) std::printf("%s\n", l.c_str());
    }
    if (tk::section("macros")) {
        // VOLUME taper: 0.708 = 0 dB
        char buf[32];
        core->formatParam(kVolume, 0.708f, buf, sizeof buf);
        TK_CHECK(!std::strcmp(buf, "+0.0") || !std::strcmp(buf, "-0.0"), "volume 0.708 = %s", buf);
        // BRIGHT raises the centroid monotonically (SUPERSAW)
        double lastC = 0;
        bool mono_ = true;
        for (int s = 0; s <= 4; ++s) {
            setup(core.get(), 0);
            core->setParam(kBright, s / 4.0f);
            core->setParam(kSpace, 0.0f);
            auto o = render(core.get(), hold({48, 52, 55}, 0.05, 2.0, fs), 2.0, fs);
            const double c = centroid(mono(o), S(0.3, fs), S(1.9, fs), fs);
            if (c <= lastC) mono_ = false;
            lastC = c;
        }
        TK_CHECK(mono_, "BRIGHT centroid not monotonic");
        // LENGTH 0 / 1 scale the release x0.15 / x6
        setup(core.get(), 12);
        core->setParam(kLength, 0.0f);
        render(core.get(), {}, 0.1, fs);
        const float r0 = eng->lastReleaseSec;
        core->setParam(kLength, 1.0f);
        render(core.get(), {}, 0.2, fs);
        const float r1 = eng->lastReleaseSec;
        TK_CHECK(std::fabs(r0 / patch(12).amp.r - 0.15f) < 0.01f && std::fabs(r1 / patch(12).amp.r - 6.0f) < 0.1f, "LENGTH scale %.3f / %.3f", r0, r1);
        // measured release time: GLASS PAD default release 2.2 s to -60 dB
        setup(core.get(), 12);
        core->setParam(kSpace, 0.0f); core->setParam(kMotion, 0.0f);
        auto o = render(core.get(), hold({48}, 0.0, 2.0, fs), 5.0, fs);
        const double ref = tk::rmsDb(o.L, S(1.8, fs), S(1.95, fs));
        size_t t60 = 0;
        const size_t w = S(0.01, fs);
        for (size_t s = S(2.0, fs); s + w < o.L.size(); s += w)
            if (tk::rmsDb(o.L, s, s + w) < ref - 60) { t60 = s; break; }
        const double rel = (double)t60 / fs - 2.0;
        std::printf("release: GLASS PAD 2.2 s -> -60 dB after %.2f s\n", rel);
        TK_CHECK(rel > 2.2 * 0.85 && rel < 2.2 * 1.1, "release time %.2f s", rel);
    }

    // ================================================================ 6. tempo sync
    if (tk::section("tempo")) {
        // arp note starts on the 1/16 grid (120 / 174 bpm, ppq start 0 and 3.37)
        // (RESPONSE FULL: a chord that comes up to a quarter step late still gets the step it was played for)
        for (bool full : {true, false}) for (double bpm : {120.0, 174.0})
            for (double ppq0 : {0.0, 3.37}) {
                setup(core.get(), 7);
                if (!full) core->setParam(kResponse, 0.0f);
                eng->arpLogCount = 0;
                const long long clock0 = eng->sampleClock;
                render(core.get(), hold({48, 52, 55}, 0.1, 2.0, fs), 2.2, fs, bpm, 333, ppq0);
                const double spq = 60.0 / bpm * fs;   // samples per quarter
                double worst = 0;
                const double playedPpq = ppq0 + S(0.1, fs) / spq;
                const bool late = full && playedPpq / 0.25 - std::floor(playedPpq / 0.25) < 0.25;
                if (late) {
                    const double first = (double)(eng->arpLog[0] - clock0) - S(0.1, fs);
                    TK_CHECK(std::fabs(first) <= 1.0, "late arp chord waits %.0f samples", first);
                }
                for (int i = late ? 1 : 0; i < eng->arpLogCount; ++i) {
                    const double ppq = ppq0 + (double)(eng->arpLog[i] - clock0) / spq;
                    const double grid = std::round(ppq / 0.25) * 0.25;
                    worst = std::max(worst, std::fabs(ppq - grid) * spq);
                }
                std::printf("arp grid %.0f bpm ppq0 %.2f: %d steps, worst %.2f samples off\n", bpm, ppq0, eng->arpLogCount, worst);
                TK_CHECK(eng->arpLogCount >= (int)(1.8 * bpm / 60 * 4) - 2, "arp steps missing");
                TK_CHECK(worst <= 1.0, "arp off the grid by %.2f samples", worst);
            }
        // every step, whatever the block size and the sample rate: a step in the last half sample of a block was dropped
        for (int p : {7, 8, 28}) for (double sr : {44100.0, 48000.0}) for (int block : {1, 64, 512}) for (double bpm : {120.0, 128.0, 137.0}) {
            if (block == 1 && (p != 7 || bpm == 137.0)) continue;
            setup(core.get(), p, sr, 512);
            eng->arpLogCount = 0;
            const long long clock0 = eng->sampleClock;
            const double sec = block == 1 ? 5 : 20, step = 0.25 * 60.0 / bpm * sr;
            render(core.get(), {tk::noteOn(0, 60)}, sec, sr, bpm, block);
            const int want = (int)std::floor(((double)S(sec, sr) - 1) / step) + 1;
            double worst = 0;
            for (int i = 0; i < eng->arpLogCount; ++i) worst = std::max(worst, std::fabs((double)(eng->arpLog[i] - clock0) - i * step));
            TK_CHECK(std::abs(eng->arpLogCount - want) <= ((double)S(sec, sr) - (want - 1) * step < 2 ? 1 : 0) && worst <= 1.01,
                     "%s at %.0f Hz, %.0f bpm, block %d: %d of %d arp steps, worst %.1f samples off", patch(p).name, sr, bpm, block, eng->arpLogCount, want, worst);
        }
        // duck: the gain drop starts on each quarter (pure sine: DJENT SUB, MORPH 0, PUMP 1)
        {
            setup(core.get(), 19);
            core->setParam(kMorph, 0.0f);
            core->setParam(kPump, 1.0f);
            core->setParam(kSpace, 0.0f);
            core->setParam(kDrive, 0.0f);
            const double ppq0 = 3.37, bpm = 128;
            auto o = render(core.get(), {tk::noteOn(0, 93)}, 4.0, fs, bpm, 256, ppq0);
            const double spq = 60.0 / bpm * fs;
            double worstMs = 0;
            int checked = 0;
            for (int q = 4; q < 12; ++q) {
                const double t = (q - ppq0) * spq;
                if (t < 0.3 * fs || t + 0.2 * fs > o.L.size()) continue;
                const double ref = tk::rmsDb(o.L, (size_t)(t - S(0.012, fs)), (size_t)(t - S(0.002, fs)));
                // first 0.5 ms window 6 dB below the pre-beat level
                double at = 1e9;
                for (int d = -S(0.01, fs); d < S(0.01, fs); d += S(0.0001, fs)) {
                    const size_t a = (size_t)(t + d);
                    if (tk::rmsDb(o.L, a, a + S(0.001, fs)) < ref - 6) { at = d / fs * 1000.0 + 0.5; break; }
                }
                worstMs = std::max(worstMs, std::fabs(at));
                ++checked;
            }
            std::printf("duck: -6 dB point within %.2f ms of the beat (worst of %d)\n", worstMs, checked);
            TK_CHECK(checked >= 5 && worstMs <= 1.5, "duck not locked to the beat (%.2f ms)", worstMs);
        }
        // WOBBLE LFO period = 1/8 at 140 bpm (envelope autocorrelation of the cutoff sweep)
        {
            setup(core.get(), 21);
            core->setParam(kSpace, 0.0f);
            core->setParam(kDrive, 0.0f);
            const double bpm = 140;
            auto o = render(core.get(), {tk::noteOn(0, 36)}, 3.0, fs, bpm);
            const auto h = hp(mono(o), 400, fs);
            std::vector<float> env;
            const int w = 48;
            for (size_t s = S(0.5, fs); s + w < h.size(); s += w) { double e = 0; for (int i = 0; i < w; ++i) e += h[s + i] * h[s + i]; env.push_back((float)std::sqrt(e / w)); }
            const double expect = 0.5 * 60.0 / bpm * fs / w;   // in envelope frames
            double best = 0; int bestLag = 0;
            for (int lag = (int)(expect * 0.7); lag < (int)(expect * 1.3); ++lag) {
                double c = 0;
                for (size_t i = 0; i + lag < env.size(); ++i) c += env[i] * env[i + lag];
                if (c > best) { best = c; bestLag = lag; }
            }
            const double err = std::fabs(bestLag - expect) / expect;
            std::printf("wobble period %.1f frames vs %.1f expected (%.2f%%)\n", (double)bestLag, expect, err * 100);
            TK_CHECK(err < 0.02, "wobble LFO period off by %.2f %%", err * 100);
        }
        // RISER: pitch reaches +12 st at the end of the rise (4 bars at 120 bpm = 8 s)
        {
            setup(core.get(), 22);
            core->setParam(kMorph, 0.0f);   // saw only
            core->setParam(kPump, 0.0f);
            core->setParam(kSpace, 0.0f);
            core->setParam(kSpread, 0.0f);
            auto o = render(core.get(), {tk::noteOn(0, 48)}, 9.0, fs);
            const double f = tk::pitchAutocorr(mono(o), S(8.3, fs), S(0.2, fs), fs, 50, 2000);
            const double ex = 440.0 * std::pow(2.0, (60 - 69) / 12.0);
            double ct = 1200 * std::log2(f / ex);
            ct = std::fmod(std::fabs(ct) + 600.0, 1200.0) - 600.0;
            std::printf("riser: rise %.2f s, end pitch %.1f Hz (%.1f ct from +12)\n", eng->lastRiseSec, f, ct);
            TK_CHECK(std::fabs(eng->lastRiseSec - 8.0f) < 0.01f, "rise length");
            TK_CHECK(std::fabs(ct) < 10, "riser end pitch %.1f ct", ct);
        }
        // mid-run tempo change + transport stop with the arp: finite, no stuck notes
        {
            setup(core.get(), 8);
            render(core.get(), {tk::noteOn(0, 48), tk::noteOn(0, 55)}, 1.0, fs, 120);
            auto o = render(core.get(), {}, 1.0, fs, 174, 256, 2.0);
            auto o2 = render(core.get(), {tk::noteOff(100, 48), tk::noteOff(100, 55)}, 2.5, fs, 174, 256, 5.0, false);
            TK_CHECK(finite(o) && finite(o2), "tempo change not finite");
            TK_CHECK(eng->voicesSounding() == 0, "stuck notes after transport stop");
        }
    }

    // ================================================================ 7. sample rates and block sizes
    if (tk::section("rates", 5)) {
        const int list[5] = {0, 9, 18, 13, 7};   // 13 has noise (density is rate-independent)
        for (int i = 0; i < 5; ++i) {
            if (!tk::mine(i)) continue;
            const int p = list[i];
            double l48 = 0, c48 = 0;
            for (double sr : {48000.0, 44100.0, 96000.0}) {
                setup(core.get(), p, sr);
                const auto notes = refNotes(patch(p));
                auto o = render(core.get(), hold(notes, 0.05, 2.5, sr), 3.0, sr);
                const double l = lufs(o, S(0.05, sr), S(2.5, sr), sr);
                const double c = centroid(mono(o), S(0.1, sr), S(2.5, sr), sr, 1024);   // overlapping: an arp step must not fall between two frames
                if (sr == 48000.0) { l48 = l; c48 = c; }
                std::printf("%-12s %6.0f Hz: %6.1f LUFS, centroid %5.0f Hz\n", patch(p).name, sr, l, c);
                TK_CHECK(finite(o), "%s not finite at %.0f", patch(p).name, sr);
                TK_CHECK(std::fabs(l - l48) < 1.0, "%s loudness at %.0f differs by %.2f LU", patch(p).name, sr, l - l48);
                TK_CHECK(std::fabs(c / c48 - 1.0) < 0.05, "%s centroid at %.0f differs by %.1f %%", patch(p).name, sr, (c / c48 - 1) * 100);
                // pitch at every rate
                if (p != 7 && p != 22) {
                    setup(core.get(), p, sr);
                    core->setParam(kMotion, 0.f); core->setParam(kSpread, 0.f); core->setParam(kSpace, 0.f); core->setParam(kDrive, 0.f);
                    auto q = render(core.get(), {tk::noteOn(0, 48)}, 0.8, sr);
                    const double f = tk::pitchAutocorr(mono(q), S(0.4, sr), S(0.12, sr), sr, 25, 1000);
                    double ct = 1200 * std::log2(f / 130.8128);
                    ct = std::fmod(std::fabs(ct) + 600.0, 1200.0) - 600.0;
                    TK_CHECK(std::fabs(ct) < 3.0, "%s pitch at %.0f: %.1f ct", patch(p).name, sr, ct);
                }
            }
        }
    }
    if (tk::section("blocks")) {
        // block sizes 1 / 64 / 4096 give the same sound
        for (int p : {0, 7, 18}) {
            double ref = 0;
            for (int blk : {4096, 64, 1}) {
                setup(core.get(), p, fs, blk);
                auto o = render(core.get(), hold(refNotes(patch(p)), 0.05, 1.0, fs), 1.5, fs, 120, blk);
                const double l = lufs(o, 0, o.L.size(), fs);
                if (blk == 4096) ref = l;
                TK_CHECK(finite(o), "block %d not finite", blk);
                TK_CHECK(std::fabs(l - ref) < 0.3, "%s block %d loudness %.2f vs %.2f", patch(p).name, blk, l, ref);
            }
        }
        std::printf("block sizes 1/64/4096: consistent\n");
    }

    // ================================================================ 8. state round-trip
    if (tk::section("state")) {
        core.reset(createPluginCore());   // two fresh instances: A saves, B loads
        eng = prismEngine(core.get());
        setup(core.get(), 14);
        core->setParam(kMorph, 0.21f);
        core->setParam(kBright, 0.77f);
        core->setParam(kSpace, 0.33f);
        auto st = core->saveState();
        std::unique_ptr<PluginCore> c2(createPluginCore());
        c2->prepare(fs, 4096);
        TK_CHECK(c2->loadState(st.data(), st.size()), "loadState failed");
        for (int i = 0; i < kNumParams; ++i) TK_CHECK(std::fabs(c2->param(i) - core->param(i)) < 1e-7, "param %d not restored", i);
        TK_CHECK(c2->currentProgram() == core->currentProgram(), "program not restored");
        core->reset(); c2->reset();
        const auto ev = hold({48, 55, 60}, 0.05, 1.5, fs);
        auto a = render(core.get(), ev, 2.0, fs);
        auto b = render(c2.get(), ev, 2.0, fs);
        bool same = true;
        for (size_t i = 0; i < a.L.size(); ++i) same = same && a.L[i] == b.L[i] && a.R[i] == b.R[i];
        TK_CHECK(same, "state round-trip render not bit-identical");
        TK_CHECK(std::fabs(c2->param(kMorph) - 0.21f) < 1e-6, "tweaked macros reset by state load");
        // host automation of Patch alone keeps the macros
        core->setParam(kPatch, patchValue(3));
        render(core.get(), {}, 0.1, fs);
        TK_CHECK(eng->currentPatch() == 3 && std::fabs(core->param(kMorph) - 0.21f) < 1e-6, "patch automation touched macros");
        std::printf("state: round-trip bit-identical, macros survive\n");
    }

    // ================================================================ 8b. old projects (v1.0 states)
    // States saved by the v1.0 build (24 patches, 11 params, Patch = index / 23) BEFORE the patch list grew:
    // every program with its macros set to a distinct pattern, plus one whose Patch was changed by
    // automation only. They must reopen on the same patch with the same macro values, and Patch
    // automation recorded in such a project (values i / 23) must keep choosing patch i.
    if (tk::section("oldsession.v10")) {
        static const char* const kV10States[] = {
            "5453564c010000000b0000000000000000000000abaa0a3eabaa8a3e0000d03eabaa0a3f55552d3f0000503fabaa723f5555953d5555553e00000000",  // 0 Supersaw
            "5453564c010000000b000000010000005555953d5555553e0000b03e5555f53e55551d3f0000403fabaa623fabaa2a3c5555153e0000903e4316323d",  // 1 Saw Wall
            "5453564c010000000b000000020000005555153e0000903e5555d53e55550d3f0000303fabaa523f5555753fabaaaa3d0000603e5555b53e4316b23d",  // 2 Hero Lead
            "5453564c010000000b000000030000000000603e5555b53eabaafa3e0000203fabaa423f5555653fabaaaa3c0000203e5555953eabaada3eb290053e",  // 3 Sync Lead
            "5453564c010000000b000000040000005555953eabaada3e0000103fabaa323f5555553f0000783f0000c03dabaa6a3eabaaba3e0000003f4316323e",  // 4 Rave Stab
            "5453564c010000000b00000005000000abaaba3e0000003fabaa223f5555453f0000683f0000003dabaa2a3eabaa9a3e0000e03eabaa123fd39b5e3e",  // 5 Trance Pluck
            "5453564c010000000b000000060000000000e03eabaa123f5555353f0000583fabaa7a3f5555d53d5555753e0000c03eabaa023f5555253fb290853e",  // 6 Crystal
            "5453564c010000000b00000007000000abaa023f5555253f0000483fabaa6a3fabaa2a3d5555353e0000a03e5555e53e5555153f0000383f7ad39b3e",  // 7 Trance Arp
            "5453564c010000000b000000080000005555153f0000383fabaa5a3f55557d3fabaaea3d0000803e5555c53e5555053f0000283fabaa4a3f4316b23e",  // 8 Digi Seq
            "5453564c010000000b000000090000000000283fabaa4a3f55556d3f5555553d0000403e5555a53eabaaea3e0000183fabaa3a3f55555d3f0b59c83e",  // 9 Glass Keys
            "5453564c010000000b0000000a000000abaa3a3f55555d3f0000803f0000003e5555853eabaaca3e0000083fabaa2a3f55554d3f0000703fd39bde3e",  // 10 FM Bell
            "5453564c010000000b0000000b00000055554d3f0000703f0000803dabaa4a3eabaaaa3e0000f03eabaa1a3f55553d3f0000603f000000009cdef43e",  // 11 Digi Keys
            "5453564c010000000b0000000c0000000000603f00000000abaa0a3eabaa8a3e0000d03eabaa0a3f55552d3f0000503fabaa723f5555953db290053f",  // 12 Glass Pad
            "5453564c010000000b0000000d000000abaa723f5555953d5555553e0000b03e5555f53e55551d3f0000403fabaa623fabaa2a3c5555153e16b2103f",  // 13 Halo Choir
            "5453564c010000000b0000000e000000abaa2a3c5555153e0000903e5555d53e55550d3f0000303fabaa523f5555753fabaaaa3d0000603e7ad31b3f",  // 14 Drift Pad
            "5453564c010000000b0000000f000000abaaaa3d0000603e5555b53eabaafa3e0000203fabaa423f5555653fabaaaa3c0000203e5555953edff4263f",  // 15 Gate Pad
            "5453564c010000000b000000100000000000203e5555953eabaada3e0000103fabaa323f5555553f0000783f0000c03dabaa6a3eabaaba3e4316323f",  // 16 Future Chord
            "5453564c010000000b00000011000000abaa6a3eabaaba3e0000003fabaa223f5555453f0000683f0000003dabaa2a3eabaa9a3e0000e03ea7373d3f",  // 17 Reese
            "5453564c010000000b00000012000000abaa9a3e0000e03eabaa123f5555353f0000583fabaa7a3f5555d53d5555753e0000c03eabaa023f0b59483f",  // 18 Neuro
            "5453564c010000000b000000130000000000c03eabaa023f5555253f0000483fabaa6a3fabaa2a3d5555353e0000a03e5555e53e5555153f6f7a533f",  // 19 Djent Sub
            "5453564c010000000b000000140000005555e53e5555153f0000383fabaa5a3f55557d3fabaaea3d0000803e5555c53e5555053f0000283fd39b5e3f",  // 20 FM Bass
            "5453564c010000000b000000150000005555053f0000283fabaa4a3f55556d3f5555553d0000403e5555a53eabaaea3e0000183fabaa3a3f38bd693f",  // 21 Wobble
            "5453564c010000000b000000160000000000183fabaa3a3f55555d3f0000803f0000003e5555853eabaaca3e0000083fabaa2a3f55554d3f9cde743f",  // 22 Riser
            "5453564c010000000b00000017000000abaa2a3f55554d3f0000703f0000803dabaa4a3eabaaaa3e0000f03eabaa1a3f55553d3f0000603f0000803f",  // 23 Sub Drop
            "5453564c010000000b000000000000000000003f0000003f0000003f9a99993e000000000000003f0000003f00000000cdcc0c3f7d3f353fd39b5e3e",  // automated Patch -> 5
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
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->prepare(fs, 512);
            c->loadProgram(17);   // something else first: the load must replace it
            TK_CHECK(c->loadState(st.data(), st.size()), "v1.0 state %d not accepted", r);
            const int got = slotOf(*c);
            TK_CHECK(got == want, "v1.0 state %d reopens on patch %d (%s), expected %d (%s)", r, got,
                     patch(got, false).name, want, patch(want, false).name);
            bool macros = true;
            for (int i = 0; i <= kVolume; ++i) {
                float v;
                std::memcpy(&v, st.data() + 16 + 4 * i, 4);
                macros = macros && c->param(i) == v;
            }
            TK_CHECK(macros, "v1.0 state %d: macro values changed", r);
            TK_CHECK(c->param(kPatchMap) == 0.0f, "v1.0 state %d: not in v1.0-list mode", r);
            TK_CHECK(c->param(kResponse) == 0.0f && c->param(kTouch) == 0.0f && c->param(kRate) == 0.5f, "v1.0 state %d: does not keep the old sound", r);
            TK_CHECK(c->currentProgram() == want, "v1.0 state %d: the editor shows program %d", r, c->currentProgram());
            char nm[64];
            c->formatParam(kPatch, c->param(kPatch), nm, sizeof nm);
            TK_CHECK(!std::strcmp(nm, patch(want).hostName), "v1.0 state %d: host shows %s", r, nm);
            // the engine plays that patch, and saving again gives a state that reloads unchanged
            render(c.get(), {}, 0.05, fs);
            TK_CHECK(prismEngine(c.get())->currentPatch() == want, "v1.0 state %d: engine plays patch %d", r, prismEngine(c.get())->currentPatch());
            const auto st2 = c->saveState();
            std::unique_ptr<PluginCore> c2(createPluginCore());
            TK_CHECK(c2->loadState(st2.data(), st2.size()) && c2->saveState() == st2 &&
                     slotOf(*c2) == want, "v1.0 state %d: resaved state not stable", r);
            ok += got == want && macros;
        }
        // Patch automation recorded in a v1.0 project (values i / 23) replays onto the same patches
        int autoOk = 0;
        {
            const std::vector<uint8_t> st = unhex(kV10States[0]);
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->prepare(fs, 512);
            c->loadState(st.data(), st.size());
            for (int i = 0; i < 24; ++i) {
                c->setParam(kPatch, (float)i / 23.0f);
                render(c.get(), {}, 0.03, fs);
                autoOk += prismEngine(c.get())->currentPatch() == i;
            }
            TK_CHECK(autoOk == 24, "v1.0 Patch automation: %d/24 points play the recorded patch", autoOk);
            // choosing a patch in the editor (a program) switches to the current list: all reachable
            c->loadProgram(NP - 1);
            TK_CHECK(c->param(kPatchMap) == 1.0f && slotOf(*c) == NP - 1, "program load leaves v1.0 mode");
        }
        // current states: never remapped, every patch including the appended ones; automation by value too
        int curOk = 0;
        for (int p = 0; p < NP; ++p) {
            std::unique_ptr<PluginCore> c(createPluginCore()), c2(createPluginCore());
            c->loadProgram(p);
            const auto st = c->saveState();
            TK_CHECK(c2->loadState(st.data(), st.size()) && c2->currentProgram() == p && c2->param(kPatchMap) == 1.0f,
                     "v1.1 state of patch %d reopens on %d", p, c2->currentProgram());
            c2->setParam(kPatch, 0.0f);
            c2->setParam(kPatch, patchValue(p));
            curOk += slotOf(*c2) == p && c2->currentProgram() == p;
        }
        TK_CHECK(curOk == NP, "current grid: %d/%d patches by value", curOk, NP);
        // spare slots past the last patch play the last patch and say so
        {
            char nm[64];
            core->formatParam(kPatch, 1.0f, nm, sizeof nm);
            TK_CHECK(!std::strcmp(nm, patch(NP - 1).hostName), "spare slot shows %s", nm);
        }
        std::printf("old projects: %d/%d v1.0 states reopen on the same patch with the same macros; v1.0 Patch automation %d/24; current states %d/%d\n", ok, nOld, autoOk, curOk, NP);
    }

    // ================================================================ 8c. v1.1 projects: same patch, same knobs, same sound
    if (tk::section("oldsession.v11", (int)(sizeof kV11States / sizeof kV11States[0]))) {
        const int num = (int)(sizeof kV11States / sizeof kV11States[0]);
        double worstLevel = 0, worstBand = 0;
        for (int r = 0; r < num; ++r) {
            if (!tk::mine(r)) continue;
            const V11State& ref = kV11States[r];
            std::vector<uint8_t> st;
            for (size_t i = 0; ref.hex[i] && ref.hex[i + 1]; i += 2) st.push_back((uint8_t)std::stoi(std::string(ref.hex + i, 2), nullptr, 16));
            const int p = r / 2;
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->prepare(fs, 256);
            c->loadProgram(30);
            TK_CHECK(c->loadState(st.data(), st.size()), "v1.1 state %d not accepted", r);
            for (int i = 0; i < 12; ++i) {
                float v;
                std::memcpy(&v, st.data() + 16 + 4 * i, 4);
                TK_CHECK(c->param(i) == v, "v1.1 state %d: parameter %d changed", r, i);
            }
            TK_CHECK(slotOf(*c) == p && c->currentProgram() == p, "v1.1 state %d opens on patch %d", r, slotOf(*c));
            TK_CHECK(c->param(kTouch) == 0 && c->param(kResponse) == 0 && c->param(kRate) == 0.5f, "v1.1 state %d: new settings not neutral", r);
            c->reset();
            const Patch& P = patch(p, false);
            const std::vector<int> notes = P.monoBass ? std::vector<int>{36} : (P.vmode != V_POLY ? std::vector<int>{60} : std::vector<int>{48, 52, 55});
            std::vector<MidiEvent> ev;
            const int vel[3] = {100, 60, 120};
            for (int q = 0; q < 3; ++q) for (int n : notes) {
                ev.push_back(tk::noteOn((int)(q * 0.9 * fs), n, vel[q]));
                ev.push_back(tk::noteOff((int)((q * 0.9 + 0.7) * fs), n));
            }
            const Out o = render(c.get(), ev, 3.6, fs);
            const int N = 8192;
            dsp::FFT fft;
            fft.init(N);
            std::vector<dsp::Cf> b(N);
            double e[9] = {}, sum = 0;
            for (int ch = 0; ch < 2; ++ch) {
                const auto& x = ch ? o.R : o.L;
                for (float v : x) sum += (double)v * v;
                for (size_t a = 0; a + N <= x.size(); a += N / 2) {
                    for (int i = 0; i < N; ++i) b[i] = {(float)(x[a + i] * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1)))), 0.f};
                    fft.forward(b.data());
                    for (int i = 2; i < N / 2; ++i) {
                        const int j = (int)std::floor(std::log2(i * fs / N / 44.0));
                        if (j >= 0 && j < 9) e[j] += (double)b[i].r * b[i].r + (double)b[i].i * b[i].i;
                    }
                }
            }
            const double lvl = 10 * std::log10(sum / 2 / (double)o.L.size() + 1e-20) - ref.level[0] * 0.1;
            int top = -10000;
            for (int j = 0; j < 9; ++j) top = std::max(top, ref.level[1 + j]);
            double band = 0;
            for (int j = 0; j < 9; ++j) if (ref.level[1 + j] > top - 300) {
                const double d = 10 * std::log10(e[j] + 1e-12) - 60 - ref.level[1 + j] * 0.1;
                if (std::fabs(d) > std::fabs(band)) band = d;
            }
            // random by design: free start phases (pluck, arp), random filter steps. Everything else has to match.
            const bool random = p == 5 || p == 7 || p == 8;
            if (!random) { worstLevel = std::max(worstLevel, std::fabs(lvl)); worstBand = std::max(worstBand, std::fabs(band)); }
            std::printf("v1.1 %-13s%s level %+.2f dB, largest octave band %+.2f dB\n", P.name, r & 1 ? " edited" : "       ", lvl, band);
            TK_CHECK(std::fabs(lvl) < (random ? 2.5 : 0.5), "v1.1 state %d (%s): level changed by %.2f dB", r, P.name, lvl);
            TK_CHECK(std::fabs(band) < (random ? 7.0 : 1.5), "v1.1 state %d (%s): an octave band changed by %.2f dB", r, P.name, band);
        }
        std::printf("v1.1 projects: worst level %.2f dB, worst band %.2f dB (without the random patches)\n", worstLevel, worstBand);
    }

    // ================================================================ 8d. one section for each bug fixed in v1.2
    // largest sample step of both channels
    auto stepOf = [](const Out& o, size_t a, size_t b) { return std::max(tk::maxStep(o.L, a, b), tk::maxStep(o.R, a, b)); };
    auto rmsOf = [](const Out& o, size_t a, size_t b) {
        return 10 * std::log10(0.5 * (std::pow(10, tk::rmsDb(o.L, a, b) / 10) + std::pow(10, tk::rmsDb(o.R, a, b) / 10)) + 1e-20);
    };
    // largest difference of any half-octave band that matters in one of the two sounds
    auto toneDiff = [&](const Out& a, const Out& b, size_t from, size_t to) {
        const auto x = bands(mono(a), from, to, fs), y = bands(mono(b), from, to, fs);
        const double tx = *std::max_element(x.begin(), x.end()), ty = *std::max_element(y.begin(), y.end());
        double d = 0;
        for (size_t i = 0; i < x.size(); ++i) if (std::max(x[i] - tx, y[i] - ty) > -45) d = std::max(d, std::fabs(x[i] - y[i]));
        return d;
    };
    // the old echo and reverb tail came back when SPACE went up again
    if (tk::section("fix.ghosttail", 3)) {
        const int list[3] = {12, 13, 0};
        for (int i = 0; i < 3; ++i) if (tk::mine(i)) {
            double lvl[2];
            for (int fresh = 0; fresh < 2; ++fresh) {
                setup(core.get(), list[i]);
                render(core.get(), fresh ? std::vector<MidiEvent>{} : hold({48, 52, 55}, 0, 1.4, fs), 1.5, fs);
                core->setParam(kSpace, 0.0f);
                render(core.get(), {}, 20.5, fs, 120, 1024, 3.0);
                core->setParam(kSpace, patch(list[i]).defSpace);
                const Out o = render(core.get(), {tk::noteOn(0, 48, 1)}, 0.5, fs, 120, 256, 44.0);
                lvl[fresh] = rmsOf(o, S(0.1, fs), S(0.5, fs));
            }
            std::printf("ghost tail %-13s with history %.1f dB, without %.1f dB\n", patch(list[i]).name, lvl[0], lvl[1]);
            TK_CHECK(lvl[0] < lvl[1] + 3.0, "%s plays an old tail (%.1f vs %.1f dB)", patch(list[i]).name, lvl[0], lvl[1]);
        }
    }
    // the arp left out its first step when the host played the same place again; every step has its own key's velocity
    if (tk::section("fix.arp")) {
        for (int again = 0; again < 3; ++again) {   // first play, after reset(), after stop + play without reset()
            if (again == 0) setup(core.get(), 7);
            if (again == 1) core->reset();
            if (again == 2) { render(core.get(), hold({48, 52, 55}, 0, 0.04, fs), 0.06, fs); render(core.get(), {}, 3.0, fs, 120, 256, 0.12, false); }
            const Out o = render(core.get(), hold({48, 52, 55}, 0, 0.3, fs), 0.4, fs);
            const double first = rmsOf(o, 0, S(0.05, fs));
            TK_CHECK(first > -30, "arp, play %d: no first step (%.1f dB)", again, first);
        }
        // a loop inside one bar
        setup(core.get(), 7);
        render(core.get(), {tk::noteOn(0, 48), tk::noteOn(0, 55)}, 0.5, fs);
        eng->arpLogCount = 0;
        for (int k = 0; k < 4; ++k) render(core.get(), {}, 0.25, fs);   // ppq 0 .. 0.5 again and again
        TK_CHECK(eng->arpLogCount == 8, "arp in a loop of two steps: %d of 8 steps", eng->arpLogCount);
        double lv[2][3];
        for (int order = 0; order < 2; ++order) {
            setup(core.get(), 7);
            core->setParam(kSpace, 0.0f);
            std::vector<MidiEvent> ev = {tk::noteOn(0, 48, 30), tk::noteOn(0, 52, 30), tk::noteOn(0, 55, 127)};
            if (order) std::reverse(ev.begin(), ev.end());
            const Out o = render(core.get(), ev, 0.5, fs);
            for (int k = 0; k < 3; ++k) lv[order][k] = rmsOf(o, S(0.125 * k + 0.002, fs), S(0.125 * k + 0.06, fs));
        }
        std::printf("arp velocity 30 30 127: %.1f %.1f %.1f dB, notes sent in reverse %.1f %.1f %.1f dB\n", lv[0][0], lv[0][1], lv[0][2], lv[1][0], lv[1][1], lv[1][2]);
        for (int k = 0; k < 3; ++k) TK_CHECK(std::fabs(lv[0][k] - lv[1][k]) < 0.5, "arp loudness depends on the MIDI order (step %d)", k);
        TK_CHECK(lv[0][2] > lv[0][0] + 5 && lv[0][2] > lv[0][1] + 5, "arp does not play the keys' velocities");
        // RATE: steps in two seconds, all on their grid
        const float f[kNumRates] = {0.5f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f};
        for (int k = 0; k < kNumRates; ++k) {
            setup(core.get(), 7);
            core->setParam(kRate, (float)k / (kNumRates - 1));
            render(core.get(), {}, 0.05, fs, 120, 256, -0.1);
            eng->arpLogCount = 0;
            const long long c0 = eng->sampleClock;
            render(core.get(), {tk::noteOn(0, 48), tk::noteOn(0, 55)}, 2.0, fs);
            const double step = 0.125 * fs / f[k];
            double worst = 0;
            for (int i = 0; i < eng->arpLogCount; ++i) {
                const double at = (double)(eng->arpLog[i] - c0) / step;
                worst = std::max(worst, std::fabs(at - std::round(at)) * step);
            }
            const int want = (int)std::ceil(2.0 * fs / step - 1e-6);
            TK_CHECK(std::abs(eng->arpLogCount - want) <= 1 && worst <= 1.0, "RATE %d: %d steps (expected %d), %.1f samples off", k, eng->arpLogCount, want, worst);
        }
    }
    // a struck-again note jumped to its new velocity in one sample
    if (tk::section("fix.restrike")) {
        const struct { int patch; double limit; } list[] = {{20, 0.08}, {23, 0.006}, {16, 0.03}, {9, 0.04}};
        for (const auto& q : list) for (int dir = 0; dir < 2; ++dir) {
            setup(core.get(), q.patch);
            core->setParam(kSpace, 0.0f); core->setParam(kPump, 0.0f);
            const int note = patch(q.patch).monoBass ? 36 : 60;
            const Out o = render(core.get(), {tk::noteOn(0, note, dir ? 127 : 30), tk::noteOn(S(0.5, fs), note, dir ? 30 : 127)}, 0.8, fs);
            // the attack of the patch itself also has steps: those of a note struck again at the same velocity 127
            setup(core.get(), q.patch);
            core->setParam(kSpace, 0.0f); core->setParam(kPump, 0.0f);
            const Out same = render(core.get(), {tk::noteOn(0, note, 127), tk::noteOn(S(0.5, fs), note, 127)}, 0.6, fs);
            const double at = stepOf(o, S(0.5, fs), S(0.5, fs) + 8);
            const double around = std::max({stepOf(o, S(0.4, fs), S(0.5, fs)), stepOf(o, S(0.52, fs), S(0.6, fs)), stepOf(same, S(0.5, fs), S(0.5, fs) + 8)});
            std::printf("restrike %-13s %s step %.4f, around it %.4f\n", patch(q.patch).name, dir ? "127->30" : "30->127", at, around);
            TK_CHECK(at < 1.5 * around + 0.002, "%s: velocity step when struck again (%.4f vs %.4f)", patch(q.patch).name, at, around);
            TK_CHECK(at < q.limit, "%s: step %.4f when struck again", patch(q.patch).name, at);
        }
    }
    // ... and struck again while the last note fades, the attack went from the level it had fallen to back to the top in 0.5 ms,
    // in the middle of a wave: a click at any velocity. FM BASS also buzzed at 6 kHz while its index went to a new velocity.
    // The crossover that repairs it must not take the attack of the repeats: see the first 6 ms.
    if (tk::section("fix.restrike2", 4)) {
        const struct { int patch; double fc, limit[2], attack; } list[] = {
            {20, 6000, {6, 6}, 0}, {23, 1000, {6, 6}, 1.5}, {21, 1000, {7, 7}, 0}, {17, 1000, {6, 12}, 0}};   // CLASSIC, FULL
        for (int q = 0; q < 4; ++q) {
            if (!tk::mine(q)) continue;
            const Patch& P = patch(list[q].patch);
            for (int full = 0; full < 2; ++full) {
                auto play = [&](std::vector<MidiEvent> ev, double sec) {
                    setup(core.get(), list[q].patch);
                    if (!full) { core->setParam(kResponse, 0.0f); core->setParam(kTouch, 0.0f); }
                    core->setParam(kSpace, 0.0f); core->setParam(kPump, 0.0f); core->setParam(kMotion, 0.0f);
                    return hp(hp(mono(render(core.get(), ev, sec, fs)), list[q].fc, fs), list[q].fc, fs);
                };
                auto level = [&](const std::vector<float>& x, double t) { return tk::rmsDb(x, S(t - 0.001, fs), S(t + 0.019, fs)); };
                double worst = -200, at = 0, ref = 0;
                for (int note : {28, 36, 40}) for (int k = 0; k < 3; ++k) {
                    const int v0 = k == 1 ? 127 : 30, v1 = k == 0 ? 127 : 30;   // soft-hard, hard-soft, soft-soft
                    const double clean = level(play(hold({note}, 0.1, 0.4, fs, v1), 0.2), 0.1);
                    for (double gap : {0.03, 0.06, 0.1, 0.15, 0.3, 0.55, 1.4}) {
                        const double t = 0.55 + gap;
                        auto ev = hold({note}, 0.1, 0.55, fs, v0);
                        const double tail = level(play(ev, t + 0.1), t);   // what the old note still has up there is no click
                        ev.push_back(tk::noteOn(S(t, fs), note, v1));
                        const double l = level(play(ev, t + 0.1), t), r = std::max({clean, tail, -75.0});
                        if (l - r > worst) { worst = l - r; at = l; ref = r; }
                    }
                }
                std::printf("restrike after release %-9s %s above %.0f Hz: %.1f dB, without it %.1f dB (%+.1f)\n", P.name, full ? "FULL   " : "CLASSIC", list[q].fc, at, ref, worst);
                TK_CHECK(worst < list[q].limit[full], "%s %s: clicks %.1f dB above a clean strike or the old note when struck again in the release", P.name, full ? "FULL" : "CLASSIC", worst);
                if (list[q].attack <= 0) continue;
                for (double gap : {0.6, 1.1}) {
                    double again = 0, first = 0;
                    for (int note : {28, 33, 40}) {
                        setup(core.get(), list[q].patch);
                        if (!full) { core->setParam(kResponse, 0.0f); core->setParam(kTouch, 0.0f); }
                        core->setParam(kSpace, 0.0f); core->setParam(kPump, 0.0f);
                        auto ev = hold({note}, 0.1, 0.45, fs);
                        ev.push_back(tk::noteOn(S(0.55 + gap, fs), note));
                        const Out o = render(core.get(), ev, 0.6 + gap, fs);
                        first += rmsOf(o, S(0.1, fs), S(0.106, fs)) / 3;
                        again += rmsOf(o, S(0.55 + gap, fs), S(0.556 + gap, fs)) / 3;
                    }
                    std::printf("first 6 ms after %.1f s: %+.1f dB against the first strike\n", gap, again - first);
                    TK_CHECK(again > first - list[q].attack, "%s %s: a repeat after %.1f s starts %.1f dB softer", P.name, full ? "FULL" : "CLASSIC", gap, first - again);
                }
            }
        }
    }
    // DRIVE took the attack away
    if (tk::section("fix.driveattack")) {
        // v1.1: FM BASS lost 7.6 dB, SOFT TINE 5
        const struct { int patch; double limit; } list[] = {{20, 3.0}, {24, 4.0}, {9, 3.0}, {31, 3.0}};
        for (const auto& q : list) {
            const int p = q.patch;
            double a[2];
            for (int d = 0; d < 2; ++d) {
                setup(core.get(), p);
                core->setParam(kSpace, 0.0f); core->setParam(kDrive, (float)d);
                const int note = patch(p).monoBass ? 36 : 48;
                std::vector<MidiEvent> ev;
                const double step = 60.0 / 140 / 4;
                for (int k = 0; k < 16; ++k) { ev.push_back(tk::noteOn(S(k * step, fs), note)); ev.push_back(tk::noteOff(S((k + 0.5) * step, fs), note)); }
                const Out o = render(core.get(), ev, 16 * step, fs, 140);
                double at = 0, body = 0;
                for (int k = 4; k < 16; ++k) {
                    at += std::pow(10, rmsOf(o, S(k * step, fs), S(k * step + 0.006, fs)) / 10);
                    body += std::pow(10, rmsOf(o, S(k * step + 0.02, fs), S(k * step + 0.05, fs)) / 10);
                }
                a[d] = 10 * std::log10(at / body);
            }
            std::printf("drive attack %-13s first 6 ms re body: DRIVE 0 %+.1f dB, DRIVE 1 %+.1f dB\n", patch(p).name, a[0], a[1]);
            TK_CHECK(a[1] > a[0] - q.limit, "%s: DRIVE takes %.1f dB from the attack", patch(p).name, a[0] - a[1]);
        }
    }
    // a very soft note under DRIVE must not make the held chord jump (peaks rose by up to 3.3 dB for 30 ms)
    if (tk::section("fix.drivechord", NP)) for (int p = 0; p < NP; ++p) {
        if (!tk::mine(p) || patch(p).vmode != V_POLY || decaying(patch(p)) || patch(p).riseBars) continue;
        double d[2];
        for (int q = 0; q < 2; ++q) {   // DRIVE 0: what the note itself adds
            double before = 0, after = 0;
            for (int rep = 0; rep < 12; ++rep) {
                setup(core.get(), p, fs, 64);
                core->setParam(kDrive, (float)q);
                for (int k : {(int)kMotion, (int)kPump, (int)kSpace}) core->setParam(k, 0.0f);
                auto ev = hold({36, 43, 48}, 0, 1.5, fs);
                const int t = S(1 + rep * 0.0137, fs);
                ev.push_back(tk::noteOn(t, 72, 1));
                const Out o = render(core.get(), ev, 1.3, fs, 120, 64);
                before = std::max(before, (double)std::pow(10, peakDb(o, t - S(0.1, fs), t) / 20));
                after = std::max(after, (double)std::pow(10, peakDb(o, t + 24, t + S(0.03, fs)) / 20));
            }
            d[q] = 20 * std::log10(after / before);
        }
        std::printf("drive chord %-13s a velocity-1 note moves the peaks by %+.1f dB, without DRIVE by %+.1f dB\n", patch(p).name, d[1], d[0]);
        TK_CHECK(d[1] < 1.2 + std::max(0.0, d[0]), "%s: a velocity-1 note lifts the peaks of a held chord by %.1f dB", patch(p).name, d[1]);
    }
    // GLIDE 808: overlapping notes only glided, so a line faded away
    if (tk::section("fix.legato")) {
        for (int p = 0; p < NP; ++p) if (patch(p).vmode == V_LEGATO && patch(p).amp.s == 0) {
            const int n[12] = {36, 48, 39, 36, 41, 39, 36, 34, 36, 48, 43, 36};
            double lo[2] = {100, 100}, hi[2] = {-200, -200};
            for (int q = 0; q < 2; ++q) {
                setup(core.get(), p);
                std::vector<MidiEvent> ev;
                for (int i = 0; i < 12; ++i) { ev.push_back(tk::noteOn(S(i * 0.25, fs), n[i], 110)); ev.push_back(tk::noteOff(S(i * 0.25 + (q ? 0.28 : 0.23), fs), n[i])); }
                const Out o = render(core.get(), ev, 3.2, fs);
                for (int i = 0; i < 12; ++i) {
                    const double l = rmsOf(o, S(i * 0.25 + 0.02, fs), S(i * 0.25 + 0.22, fs));
                    lo[q] = std::min(lo[q], l); hi[q] = std::max(hi[q], l);
                }
                if (q) TK_CHECK(tk::maxStep(o.L, S(0.1, fs), S(3.0, fs)) < 0.05, "%s: step of %.3f in a legato line", patch(p).name, tk::maxStep(o.L, S(0.1, fs), S(3.0, fs)));
            }
            std::printf("%s eighth notes: with gaps %.1f .. %.1f dB, overlapping %.1f .. %.1f dB\n", patch(p).name, lo[0], hi[0], lo[1], hi[1]);
            TK_CHECK(hi[1] - lo[1] < 3.0 && std::fabs(lo[1] - lo[0]) < 3.0, "%s: an overlapping line spreads over %.1f dB", patch(p).name, hi[1] - lo[1]);
            // letting go of the upper key goes back to the lower one without a new stroke
            setup(core.get(), p);
            const Out o = render(core.get(), {tk::noteOn(0, 36), tk::noteOn(S(0.5, fs), 41), tk::noteOff(S(2.0, fs), 41)}, 2.6, fs);
            const double a = rmsOf(o, S(1.8, fs), S(2.0, fs)), b = rmsOf(o, S(2.2, fs), S(2.4, fs));
            TK_CHECK(b < a + 0.5, "%s: letting go of a key strikes again (%.1f -> %.1f dB)", patch(p).name, a, b);
        }
    }
    // the drive in front of the filter aliased (SAW WALL C6, one frequency line per partial at SPREAD 0)
    if (tk::section("fix.predrive")) {
        const int N = 65536;
        dsp::FFT fft;
        fft.init(N);
        for (float d : {0.15f, 0.5f, 1.0f}) {
            setup(core.get(), 1);
            core->setParam(kDrive, d); core->setParam(kSpread, 0.0f); core->setParam(kSpace, 0.0f); core->setParam(kMotion, 0.0f);
            const Out o = render(core.get(), {tk::noteOn(0, 84)}, 1.6, fs);
            std::vector<dsp::Cf> b(N);
            for (int i = 0; i < N; ++i) b[i] = {(float)(o.L[S(0.2, fs) + i] * (0.5 - 0.5 * std::cos(2 * PI * i / (N - 1)))), 0.f};
            fft.forward(b.data());
            double on = 0, off = 0;
            for (int k = 1; k < N / 2; ++k) {
                const double f = k * fs / N, h = f / (0.5 * 1046.502);
                if (f < 200 || f > 16000) continue;
                const double m = (double)b[k].r * b[k].r + (double)b[k].i * b[k].i;
                (std::fabs(h - std::round(h)) * 0.5 * 1046.502 < 0.025 * f + 15 ? on : off) += m;
            }
            const double a = 10 * std::log10(off / on);
            std::printf("pre-filter drive %.2f: between the partials %.1f dB\n", d, a);
            TK_CHECK(a < -38.0, "SAW WALL C6 DRIVE %.2f aliases: %.1f dB", d, a);
        }
    }
    // the pump jumped up in one sample when the host moved to another place
    if (tk::section("fix.pumpjump")) {
        for (int p : {17, 12}) {
            setup(core.get(), p);
            core->setParam(kPump, 1.0f); core->setParam(kSpace, 0.0f); core->setParam(kBright, 0.3f);
            render(core.get(), {tk::noteOn(0, 36)}, 1.51, fs);                      // just after a beat: ducked
            const Out a = render(core.get(), {}, 0.01, fs, 120, 480, 3.02);
            const Out b = render(core.get(), {}, 0.05, fs, 120, 256, 3.9);          // just before one: open
            const double at = std::max(std::fabs(b.L[0] - a.L.back()), std::fabs(b.R[0] - a.R.back())), later = stepOf(b, S(0.02, fs), S(0.05, fs));
            std::printf("pump jump %-13s step %.4f, steps of the open sound %.4f\n", patch(p).name, at, later);
            TK_CHECK(at < 0.5 * later + 0.002, "%s: pump jumps with the song position (%.4f)", patch(p).name, at);
        }
    }
    // hosts cut the longest tail
    if (tk::section("fix.tail")) {
        setup(core.get(), 14);
        core->setParam(kLength, 1.0f); core->setParam(kSpace, 1.0f);
        const double t = core->tailSamples() / fs;
        const Out o = render(core.get(), hold({48, 52, 55}, 0, 2, fs), 2.1 + t, fs, 120, 1024);
        const double end = rmsOf(o, o.L.size() - S(0.1, fs), o.L.size());
        std::printf("tail: DRIFT PAD at LENGTH 1, SPACE 1 is at %.1f dB after the reported %.0f s\n", end, t);
        TK_CHECK(end < -80, "reported tail too short: %.1f dB", end);
    }
    // the same song rendered twice has to be the same file; the random filter steps belong to their place in the bar
    if (tk::section("fix.repeat", NP)) {
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            setup(core.get(), p);
            Out o[2];
            for (Out& x : o) {
                core->reset();
                auto ev = hold(refNotes(patch(p)), 0.05, 1.0, fs);
                ev.push_back(tk::cc(S(0.5, fs), 1, 80)); ev.push_back(tk::cc(S(0.6, fs), 11, 90)); ev.push_back(tk::cc(S(0.6, fs), 74, 90));
                x = render(core.get(), ev, 2.0, fs);
            }
            TK_CHECK(o[0].L == o[1].L && o[0].R == o[1].R, "%s: two renders after reset() differ", patch(p).name);
        }
        if (tk::once()) {
            setup(core.get(), 8);
            core->setParam(kSpace, 0.0f); core->setParam(kMotion, 1.0f);
            double c[2][16], spread = 0;
            for (int pass = 0; pass < 2; ++pass) {
                const Out o = render(core.get(), hold({48, 55}, 0, 1.9, fs), 2.0, fs);
                for (int k = 0; k < 16; ++k) c[pass][k] = centroidShort(mono(o), S(0.125 * k + 0.01, fs), S(0.09, fs), fs);
                render(core.get(), {}, 1.0, fs, 120, 256, 5.0, false);
            }
            double worst = 0;
            for (int k = 1; k < 16; ++k) { worst = std::max(worst, std::fabs(std::log2(c[0][k] / c[1][k]))); spread = std::max(spread, std::fabs(std::log2(c[0][k] / c[0][k - 1]))); }
            std::printf("DIGI SEQ: brightness of a step differs by %.2f octaves from pass to pass, by up to %.2f from step to step\n", worst, spread);
            TK_CHECK(worst < 0.15 && spread > 0.5, "DIGI SEQ steps change from pass to pass (%.2f octaves)", worst);
        }
    }
    // with the host stopped, pump and gate began anywhere
    if (tk::section("fix.freeclock")) {
        for (int p : {15, 16}) {
            double lo = 100, hi = -200;
            for (double wait : {2.0, 2.13, 2.27, 2.41}) {
                setup(core.get(), p);
                render(core.get(), {}, wait, fs, 120, 256, 0, false);
                const double l = rmsOf(render(core.get(), hold({48, 52, 55}, 0, 0.5, fs), 0.15, fs, 120, 256, 0, false), 0, S(0.15, fs));
                lo = std::min(lo, l); hi = std::max(hi, l);
            }
            std::printf("host stopped: first 150 ms of %-13s %.1f .. %.1f dB\n", patch(p).name, lo, hi);
            TK_CHECK(hi - lo < 1.0, "%s: start depends on when the key is pressed (%.1f dB)", patch(p).name, hi - lo);
        }
        // a host that sends nonsense for its clock
        for (double bad : {(double)NAN, (double)INFINITY, -1e300}) {
            setup(core.get(), 7);
            const Out a = render(core.get(), hold({48, 55}, 0, 0.3, fs), 0.5, fs, bad), b = render(core.get(), hold({48, 55}, 0, 0.3, fs), 0.5, fs, 120, 256, bad);
            TK_CHECK(finite(a) && finite(b) && rmsOf(a, 0, a.L.size()) > -60, "broken host clock (%g)", bad);
        }
    }
    // aftertouch, expression and CC74 did nothing
    if (tk::section("fix.controllers", NP)) {
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            auto play = [&](bool full, std::vector<MidiEvent> extra) {
                setup(core.get(), p);
                if (!full) { core->setParam(kResponse, 0.0f); core->setParam(kTouch, 0.0f); }
                auto ev = hold(refNotes(patch(p)), 0.05, 1.5, fs);
                ev.insert(ev.end(), extra.begin(), extra.end());
                return render(core.get(), ev, 1.5, fs);
            };
            MidiEvent press = tk::cc(0, 127, 0);
            press.status = 0xD0;
            const Out plain = play(true, {}), wheel = play(true, {tk::cc(0, 1, 127)});
            const Out pr = play(true, {press}), bright = play(true, {tk::cc(0, 74, 127)}), dark = play(true, {tk::cc(0, 74, 0)}), ex = play(true, {tk::cc(0, 11, 64)});
            TK_CHECK(pr.L == wheel.L, "%s: channel pressure is not the mod wheel", patch(p).name);
            const double tone = toneDiff(bright, dark, S(0.05, fs), S(1.5, fs));
            TK_CHECK(tone > 3.0, "%s: CC74 changes the tone by %.1f dB only", patch(p).name, tone);
            const double d = rmsOf(ex, S(0.3, fs), S(1.5, fs)) - rmsOf(plain, S(0.3, fs), S(1.5, fs));
            TK_CHECK(d < -7 && d > -13.5, "%s: CC11 at 64 changes the level by %.1f dB", patch(p).name, d);   // 40 log(64/127) = -11.9, less where the limiter worked
            // old sessions: recorded data that never did anything stays without effect
            // (CC20 is unused: it only makes the block start at the same place)
            if (p < kV11Patches) TK_CHECK(play(false, {press, tk::cc(0, 11, 30), tk::cc(0, 74, 20)}).L == play(false, {tk::cc(0, 20, 0), tk::cc(0, 20, 0), tk::cc(0, 20, 0)}).L, "%s CLASSIC reacts to pressure / CC11 / CC74", patch(p).name);
        }
        if (tk::once()) {
            setup(core.get(), 0);
            const Out o = render(core.get(), {tk::cc(0, 11, 0), tk::noteOn(0, 48), tk::cc(S(0.5, fs), 121, 0)}, 1.0, fs);
            TK_CHECK(rmsOf(o, S(0.3, fs), S(0.45, fs)) < -80 && rmsOf(o, S(0.7, fs), S(1, fs)) > -35, "CC11 = 0 or CC121 does not work");
        }
    }
    // playing harder did not change the tone of 14 patches
    if (tk::section("fix.touch", NP)) {
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            auto play = [&](float touch, int vel) {
                setup(core.get(), p);
                if (touch >= 0) core->setParam(kTouch, touch);
                core->setParam(kSpace, 0.0f); core->setParam(kPump, 0.0f);
                return render(core.get(), hold(refNotes(patch(p)), 0.02, 1.5, fs, vel), 1.5, fs);
            };
            auto shape = [&](const Out& a, const Out& b) {   // tone only: bands relative to the level
                Out c = b;
                const double g = std::pow(10, (rmsOf(a, 0, a.L.size()) - rmsOf(b, 0, b.L.size())) / 20);
                for (size_t i = 0; i < c.L.size(); ++i) { c.L[i] *= (float)g; c.R[i] *= (float)g; }
                return toneDiff(a, c, S(0.02, fs), S(1.5, fs));
            };
            const double def = shape(play(-1, 127), play(-1, 30)), all = shape(play(1, 127), play(1, 30));
            const Out r0 = play(0, 100), r1 = play(1, 100);
            const double ref = toneDiff(r0, r1, S(0.02, fs), S(1.5, fs));
            std::printf("touch %-13s velocity 30 vs 127: %.1f dB as loaded, %.1f dB at TOUCH 100; velocity 100 moves by %.2f dB\n", patch(p).name, def, all, ref);
            TK_CHECK(def > 3.0, "%s: playing harder changes no band by more than %.1f dB", patch(p).name, def);
            const double t127 = shape(play(0, 127), play(1, 127)), t30 = shape(play(0, 30), play(1, 30));
            TK_CHECK(std::max(t127, t30) > 2.0, "%s: TOUCH 0 -> 1 changes no band by more than %.1f dB", patch(p).name, std::max(t127, t30));
            TK_CHECK(ref < 0.3, "%s: TOUCH changes velocity 100 (%.2f dB)", patch(p).name, ref);
            // the knob is turned after playing has begun: it did nothing then. The next notes have to sound as if it had been there.
            auto turned = [&](float from, float to) {
                setup(core.get(), p);
                core->setParam(kTouch, from);
                core->setParam(kSpace, 0.0f); core->setParam(kPump, 0.0f);
                render(core.get(), hold(refNotes(patch(p)), 0.02, 0.4, fs, 30), 1.0, fs);
                core->setParam(kTouch, to);
                return render(core.get(), hold(refNotes(patch(p)), 0.3, 1.5, fs, 30), 1.5, fs, 120, 256, 2.0);
            };
            const Out live = turned(0, 1), set = turned(1, 1), left = turned(0, 0);
            const double same = toneDiff(live, set, S(0.3, fs), S(1.5, fs)), acts = toneDiff(live, left, S(0.3, fs), S(1.5, fs)), want = toneDiff(set, left, S(0.3, fs), S(1.5, fs));
            TK_CHECK(want > 0.5, "%s: TOUCH does nothing at velocity 30", patch(p).name);
            TK_CHECK(same < 0.2 && acts > 0.8 * want, "%s: TOUCH turned while playing: %.1f dB of %.1f, %.2f dB off", patch(p).name, acts, want, same);
        }
        if (tk::once()) {
            // turning it under a held note: no steps, and the same at every block size
            Out o[3];
            for (int k = 0; k < 3; ++k) {
                setup(core.get(), 31);
                core->setParam(kSpace, 0.0f); core->setParam(kTouch, 0.0f);
                const int block = k == 0 ? 64 : (k == 1 ? 256 : 1024);
                o[k] = render(core.get(), {tk::noteOn(0, 33, 40)}, 1024 * 24 / fs, fs, 120, block);
                core->setParam(kTouch, 1.0f);
                const Out after = render(core.get(), {}, 1024 * 24 / fs, fs, 120, block, 1.024);
                o[k].L.insert(o[k].L.end(), after.L.begin(), after.L.end());
                o[k].R.insert(o[k].R.end(), after.R.begin(), after.R.end());
            }
            TK_CHECK(o[0].L == o[1].L && o[0].L == o[2].L, "TOUCH turned under a held note depends on the block size");
            const auto h = hp(hp(mono(o[0]), 6000, fs), 6000, fs);
            const double turn = tk::peakAbs(h, S(0.512, fs), S(0.6, fs)), calm = tk::peakAbs(h, S(0.3, fs), S(0.512, fs));
            TK_CHECK(turn < 2.0 * calm + 0.0005, "click when TOUCH is turned (%.5f vs %.5f)", turn, calm);
            // RATE and the two version markers are read straight from the host: they also act at once
            setup(core.get(), 7);
            render(core.get(), hold({45, 57, 60}, 0, 9, fs), 1.0, fs);
            core->setParam(kRate, 1.0f);
            eng->arpLogCount = 0;
            render(core.get(), {}, 2.0, fs, 120, 256, 2.0);
            TK_CHECK(std::abs(eng->arpLogCount - 32) <= 1, "RATE turned while playing: %d steps in 2 s, expected 32", eng->arpLogCount);
            setup(core.get(), 20);
            render(core.get(), hold({36}, 0, 0.5, fs), 0.6, fs);
            core->setParam(kResponse, 0.0f);
            render(core.get(), {}, 0.1, fs);
            TK_CHECK(!eng->fullResponse() && eng->currentPatch() == 20, "RESPONSE changed while playing does not act");
            core->setParam(kPatchMap, 0.0f);
            render(core.get(), {}, 0.1, fs);
            TK_CHECK(eng->currentPatch() == patchIndexOf(core->param(kPatch), 0.0f, 0.0f), "COMPAT changed while playing does not act");
        }
    }
    // HYPERSAW was SUPERSAW again (1.1 dB apart), and its MORPH a volume knob. SUPERSAW did not answer to velocity as loaded.
    if (tk::section("fix.supersaws")) {
        auto play = [&](int p, float morph, int vel) {
            setup(core.get(), p);
            if (morph >= 0) core->setParam(kMorph, morph);
            core->setParam(kPump, 0.0f);
            return render(core.get(), hold({48, 55, 60, 64}, 0.0, 2.5, fs, vel), 2.5, fs);
        };
        auto meanDiff = [&](const Out& a, const Out& b) {   // level-matched mean difference of the half-octave bands
            const auto x = bands(a.L, S(0.1, fs), S(2.5, fs), fs), y = bands(b.L, S(0.1, fs), S(2.5, fs), fs);
            const double tx = *std::max_element(x.begin(), x.end()), ty = *std::max_element(y.begin(), y.end());
            std::vector<double> d;
            double m = 0, r = 0;
            for (size_t i = 0; i < x.size(); ++i) if (x[i] > tx - 45 || y[i] > ty - 45) { d.push_back(x[i] - y[i]); m += d.back(); }
            for (double v : d) r += std::fabs(v - m / (double)d.size());
            return r / (double)d.size();
        };
        const double apart = meanDiff(play(0, -1, 100), play(26, -1, 100));
        double lo = 100, hi = -200;
        for (int i = 0; i <= 4; ++i) { const double l = lufsMax(play(26, 0.25f * (float)i, 100), 2.0, fs); lo = std::min(lo, l); hi = std::max(hi, l); }
        const double morph = meanDiff(play(26, 0, 100), play(26, 1, 100)), vel = meanDiff(play(0, -1, 40), play(0, -1, 100));
        std::printf("HYPERSAW: %.1f dB from SUPERSAW, MORPH changes the tone by %.1f dB and the loudness by %.1f LU; SUPERSAW velocity 40 -> 100 %.1f dB\n", apart, morph, hi - lo, vel);
        TK_CHECK(apart > 2.0, "HYPERSAW sounds like SUPERSAW (%.1f dB)", apart);
        TK_CHECK(morph > 3.0 && hi - lo < 2.5, "HYPERSAW MORPH: tone %.1f dB, loudness %.1f LU", morph, hi - lo);
        const double sub = meanDiff(play(23, 0, 100), play(23, 1, 100));
        std::printf("SUB DROP: MORPH changes the tone by %.1f dB\n", sub);
        TK_CHECK(sub > 5.0, "SUB DROP: MORPH changes the tone by only %.1f dB", sub);
        TK_CHECK(vel > 1.2, "SUPERSAW as loaded: velocity 40 -> 100 changes the tone by %.1f dB", vel);
        // ... and where the ear looks for it: the share above 3 kHz (it was 1 dB from velocity 40 to 120)
        double air[2];
        for (int k = 0; k < 2; ++k) {
            const Out o = play(0, -1, k ? 120 : 40);
            air[k] = tk::rmsDb(hp(hp(mono(o), 3000, fs), 3000, fs), S(0.1, fs), S(2.5, fs)) - rmsOf(o, S(0.1, fs), S(2.5, fs));
        }
        std::printf("SUPERSAW as loaded: velocity 40 -> 120 lifts the part above 3 kHz by %.1f dB more than the whole\n", air[1] - air[0]);
        TK_CHECK(air[1] - air[0] > 2.5, "SUPERSAW as loaded: velocity 40 -> 120 adds only %.1f dB above 3 kHz", air[1] - air[0]);
    }
    // knob ranges that did nothing
    if (tk::section("fix.deadranges", NP)) {
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            const Patch& P = patch(p);
            auto play = [&](int k, float v) {
                setup(core.get(), p);
                core->setParam(k, v);
                core->setParam(kPump, 0.0f);
                core->setParam(kVolume, 0.5f);   // below the limiter
                if (k != kSpace) core->setParam(kSpace, 0.0f);
                auto n = refNotes(P);
                if (p == 23) n[0] = 36;
                return render(core.get(), hold(n, 0.02, 1.2, fs), 1.3, fs);
            };
            auto moved = [&](int k, float a, float b, double t1, double limit, const char* what) {
                const double d = toneDiff(play(k, a), play(k, b), S(0.02, fs), S(t1, fs));
                TK_CHECK(d > limit, "%s: %s %.2f -> %.2f changes no band by more than %.2f dB", P.name, what, a, b, d);
                return d;
            };
            const double top = moved(kDrive, 0.85f, 1.0f, 1.2, 0.3, "DRIVE"), low = moved(kDrive, 0.0f, 0.4f, 1.2, 1.0, "DRIVE");
            const double br = moved(kBright, 0.7f, 0.85f, 1.2, 0.8, "BRIGHT"), br2 = moved(kBright, 0.85f, 1.0f, 1.2, 0.8, "BRIGHT");
            double at = 0, sp = 0;
            if (Engine::snapFor(P, 0.0f) > 0) {   // the first 20 ms: level, or the part above 2 kHz
                const Out a = play(kAttack, 0.0f), b = play(kAttack, 0.25f);
                size_t on = 0;
                while (on + 1 < a.L.size() && std::fabs(a.L[on]) < 1e-4f) ++on;
                auto top2k = [&](const Out& o) { return tk::rmsDb(hp(mono(o), 2000, fs), on, on + S(0.02, fs)); };
                at = std::max(rmsOf(a, on, on + S(0.01, fs)) - rmsOf(b, on, on + S(0.01, fs)), top2k(a) - top2k(b));
                TK_CHECK(at > 0.7, "%s: ATTACK 0.25 -> 0 adds %.2f dB to the start", P.name, at);
            }
            {   // SPREAD 0 -> 0.5: level of the side signal
                double sd[2];
                for (int i = 0; i < 2; ++i) {
                    const Out o = play(kSpread, 0.5f * (float)i);
                    std::vector<float> x(o.L.size());
                    for (size_t s = 0; s < x.size(); ++s) x[s] = 0.5f * (o.L[s] - o.R[s]);
                    sd[i] = tk::rmsDb(x, S(0.05, fs), S(1.2, fs)) - rmsOf(o, S(0.05, fs), S(1.2, fs));
                }
                sp = std::max(sd[1], -100.0) - std::max(sd[0], -100.0);
                TK_CHECK(sp > 2.0 && sd[1] > -45, "%s: SPREAD 0 -> 0.5 widens by %.1f dB to %.1f dB", P.name, sp, sd[1]);
            }
            const double m1 = moved(kMorph, 0.0f, 0.5f, 1.2, 0.8, "MORPH"), m2 = moved(kMorph, 0.5f, 1.0f, 1.2, 0.8, "MORPH");
            std::printf("ranges %-13s DRIVE low %.1f top %.1f, BRIGHT %.1f %.1f, ATTACK low %.1f, SPREAD low %.1f, MORPH %.1f %.1f dB\n", P.name, low, top, br, br2, at, sp, m1, m2);
        }
        // DRIVE shows what acts
        if (tk::once()) {
            char t[32];
            setup(core.get(), 1);
            core->formatParam(kDrive, 1.0f, t, sizeof t);
            TK_CHECK(!std::strcmp(t, "+36"), "DRIVE text %s", t);
            core->setParam(kResponse, 0.0f);
            core->formatParam(kDrive, 1.0f, t, sizeof t);
            TK_CHECK(!std::strcmp(t, "+18"), "DRIVE text on SAW WALL CLASSIC %s (acts with 18 dB)", t);
        }
    }
    // TRANCE PLUCK: the level of equal notes changed by almost 4 dB, left and right as well. SUB DROP sank to 16 Hz.
    if (tk::section("fix.notes")) {
        for (int p : {5, 7}) for (int note : {45, 52, 60, 67, 76}) {
            setup(core.get(), p);
            core->setParam(kSpace, 0.0f);
            double lo = 100, hi = -200, bal = 0;
            for (int k = 0; k < 8; ++k) {
                const Out o = render(core.get(), hold({note}, 0, 0.1, fs), 1.0, fs, 120, 256, 0, false);
                const double l = tk::rmsDb(o.L, 0, S(0.25, fs)), r = tk::rmsDb(o.R, 0, S(0.25, fs)), a = rmsOf(o, 0, S(0.25, fs));
                lo = std::min(lo, a); hi = std::max(hi, a); bal = l - r;
            }
            TK_CHECK(hi - lo < 1.0, "%s note %d: equal hits differ by %.1f dB", patch(p).name, note, hi - lo);
            TK_CHECK(std::fabs(bal) < 4.5, "%s note %d: left/right %.1f dB", patch(p).name, note, bal);
        }
        // ... also when the key is struck again while it still sounds (6 dB, up to 10: the old phases ran on)
        for (int p : {5, 7}) for (double step : {0.125, 0.25, 0.5}) {
            double worst = 0;
            for (int note : {45, 52, 60, 67, 76}) {
                setup(core.get(), p);
                core->setParam(kSpace, 0.0f);
                std::vector<MidiEvent> ev;
                for (int k = 0; k < 12; ++k) { ev.push_back(tk::noteOn(S(k * step, fs), note)); ev.push_back(tk::noteOff(S((k + 0.6) * step, fs), note)); }
                const Out o = render(core.get(), ev, 12 * step + 0.1, fs, 120, 256, 0, false);
                double lo = 100, hi = -200;
                for (int k = 1; k < 12; ++k) { const double a = rmsOf(o, S(k * step, fs), S(k * step + 0.12, fs)); lo = std::min(lo, a); hi = std::max(hi, a); }
                worst = std::max(worst, hi - lo);
            }
            std::printf("%s struck every %.3f s: hits %.2f dB apart at most\n", patch(p).name, step, worst);
            TK_CHECK(worst < 0.6, "%s struck every %.3f s: equal hits differ by %.1f dB", patch(p).name, step, worst);
        }
        // a repeat shorter than the 2 ms fade of the old note plays as loud as the same short note alone (it was silent)
        for (int p : {5, 7}) for (double ms : {0.5, 1.0, 1.9, 2.1, 3.0}) {
            double pk[2] = {0, 0};
            for (int k = 0; k < 2; ++k) {
                setup(core.get(), p);
                core->setParam(kSpace, 0.0f);
                std::vector<MidiEvent> ev;
                if (k) { ev.push_back(tk::noteOn(0, 60)); ev.push_back(tk::noteOff(S(0.13, fs), 60)); }
                ev.push_back(tk::noteOn(S(0.18, fs), 60));
                ev.push_back(tk::noteOff(S(0.18 + ms * 0.001, fs), 60));
                const Out o = render(core.get(), ev, 0.4, fs, 120, 256, 0, false);
                for (size_t i = S(0.182, fs); i < o.L.size(); ++i) pk[k] = std::max(pk[k], (double)std::max(std::fabs(o.L[i]), std::fabs(o.R[i])));
            }
            const double d = 20 * std::log10(pk[1] / (pk[0] + 1e-12) + 1e-12);
            TK_CHECK(pk[0] > 0.02 && std::fabs(d) < 1.5, "%s: a repeat of %.1f ms is %.1f dB off the single note", patch(p).name, ms, d);
        }
        // ... and from key to key it went from one side to the other (3.0 dB left to 2.6 dB right)
        for (int p : {5, 7}) {
            double worst = 0;
            for (int note = 40; note < 88; ++note) {
                setup(core.get(), p);
                core->setParam(kSpace, 0.0f);
                const Out o = render(core.get(), hold({note}, 0, 0.1, fs), 0.12, fs, 120, 256, 0, false);
                worst = std::max(worst, std::fabs(tk::rmsDb(o.L, 0, S(0.12, fs)) - tk::rmsDb(o.R, 0, S(0.12, fs))));
            }
            std::printf("%s: left/right at most %.1f dB apart on keys 40-87\n", patch(p).name, worst);
            TK_CHECK(worst < 1.2, "%s: a key is %.1f dB louder on one side", patch(p).name, worst);
        }
        setup(core.get(), 23);
        core->setParam(kSpace, 0.0f);
        const Out o = render(core.get(), {tk::noteOn(0, 36)}, 2.5, fs);
        const double f = tk::peakFreq(o.L, S(1.9, fs), S(0.5, fs), fs, 10, 200);
        std::printf("SUB DROP from C2 ends at %.1f Hz, %.1f dB\n", f, rmsOf(o, S(1.9, fs), S(2.4, fs)));
        TK_CHECK(f > 28 && f < 34, "SUB DROP from C2 ends at %.1f Hz", f);
        // a pluck that has died away gives its voice back although the key is still down
        setup(core.get(), 5);
        render(core.get(), {tk::noteOn(0, 48), tk::noteOn(0, 55)}, 6.0, fs);
        TK_CHECK(eng->voicesSounding() == 0, "%d silent voices are kept", eng->voicesSounding());
    }

    // ================================================================ 9. stress
    if (tk::section("stress", 4)) {
        const double rates[4] = {44100.0, 48000.0, 96000.0, 192000.0};
        std::uniform_real_distribution<float> u(0, 1);
        bool ok = true;
        double worst = 0;
        for (int si = 0; si < 4; ++si) {
            if (!tk::mine(si)) continue;
            const double sr = rates[si];
            std::mt19937 rng(7 + si);
            core->loadProgram(0);
            core->prepare(sr, 2048);
            core->reset();
            const double secs = sr > 100000 ? 6 : 12;
            const size_t N = (size_t)(secs * sr);
            std::vector<float> zero(2048, 0.f), l(2048), r(2048);
            std::vector<MidiEvent> ev;
            size_t pos = 0;
            int held[128] = {};
            while (pos < N) {
                const int blk = 1 + (int)(rng() % 2048);
                const int n = (int)std::min<size_t>(blk, N - pos);
                ev.clear();
                if (rng() % 4 == 0) { const int k = (int)(rng() % kNumParams); const float v = u(rng); core->setParam(k, v); }
                const int ne = rng() % 4;
                for (int k = 0; k < ne; ++k) {
                    const int off = (int)(rng() % n);
                    const int t = rng() % 15;
                    const int note = 24 + rng() % 72;
                    if (t < 5) { ev.push_back(tk::noteOn(off, note, 1 + rng() % 127)); held[note] = 1; }
                    else if (t < 9) { ev.push_back(tk::noteOff(off, note)); held[note] = 0; }
                    else if (t == 9) ev.push_back(tk::cc(off, 1, rng() % 128));
                    else if (t == 10) ev.push_back(tk::cc(off, 64, (rng() % 2) * 127));
                    else if (t == 11) ev.push_back(tk::pitchBend(off, u(rng) * 2 - 1));
                    else {   // expression, CC74, channel pressure
                        MidiEvent m = tk::cc(off, t == 12 ? 11 : 74, rng() % 128);
                        if (t == 14) m = MidiEvent{off, 0xD0, (uint8_t)(rng() % 128), 0, 0};
                        ev.push_back(m);
                    }
                }
                if (rng() % 400 == 0) ev.push_back(tk::cc(0, rng() % 2 ? 120 : 123, 0));
                std::sort(ev.begin(), ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
                Transport t;
                t.valid = true; t.playing = (pos / (size_t)sr) % 3 != 2; t.bpm = 90 + (pos / (size_t)sr % 4) * 30; t.ppq = pos / sr * t.bpm / 60.0;
                core->setTransport(t);
                core->setMidi(ev.data(), (int)ev.size());
                const float* ins[2] = {zero.data(), zero.data()};
                float* outs[2] = {l.data(), r.data()};
                core->process(ins, outs, n);
                for (int i = 0; i < n; ++i) {
                    ok = ok && std::isfinite(l[i]) && std::isfinite(r[i]) && std::fabs(l[i]) <= 1.0f && std::fabs(r[i]) <= 1.0f;
                    worst = std::max(worst, (double)std::max(std::fabs(l[i]), std::fabs(r[i])));
                }
                pos += n;
            }
            // all notes off (incl. pedal), then silence within 15 s
            std::vector<MidiEvent> off = {tk::cc(0, 64, 0), tk::cc(0, 123, 0)};
            for (int nn = 0; nn < 128; ++nn) if (held[nn]) off.push_back(tk::noteOff(0, nn));
            auto tail = render(core.get(), off, 15.0, sr, 120, 1024, 0, false);
            const double end = std::max(tk::rmsDb(tail.L, tail.L.size() - S(0.5, sr), tail.L.size()), tk::rmsDb(tail.R, tail.R.size() - S(0.5, sr), tail.R.size()));
            TK_CHECK(end < -90, "not silent 15 s after all-notes-off at %.0f Hz (%.1f dB)", sr, end);
            TK_CHECK(eng->voicesSounding() == 0, "stuck voices after stress at %.0f Hz", sr);
        }
        std::printf("stress: finite %d, max |x| %.3f\n", ok ? 1 : 0, worst);
        TK_CHECK(ok, "stress produced bad output");
    }

    // ================================================================ 10. CPU
    if (tk::section("cpu", 1, tk::Exclusive)) {
        double worst = 0, sum = 0;
        int worstP = 0;
        std::printf("\nCPU, 48 kHz, 8 voices held (%% of one core):\n");
        for (int p = 0; p < NP; ++p) {
            setup(core.get(), p, fs, 256);
            const double c = tk::benchSynth(core.get(), fs, 4.0, {48, 52, 55, 59, 60, 64, 67, 71}, 256);
            std::printf("  %-13s %5.2f%%\n", patch(p).name, c);
            sum += c;
            if (c > worst) { worst = c; worstP = p; }
        }
        setup(core.get(), 0, fs, 256);
        const double idle = tk::benchSynth(core.get(), fs, 3.0, {}, 256);
        std::printf("CPU worst %.2f%% (%s), mean %.2f%%, idle %.2f%%\n", worst, patch(worstP).name, sum / NP, idle);
        TK_CHECK(worst < 8.0, "CPU %.2f%% over budget (%s)", worst, patch(worstP).name);
    }

    // ================================================================ 11. GUI screenshot (live scope)
    if (tk::section("gui")) {
        setup(core.get(), 0, fs, 256);
        render(core.get(), {tk::noteOn(0, 48), tk::noteOn(0, 52), tk::noteOn(0, 55)}, 0.8, fs);
        TK_CHECK(tk::screenshot(core.get(), shot.c_str()), "screenshot failed");
        std::printf("screenshot: %s\n", shot.c_str());
        std::string tip = shot;
        tip.replace(tip.size() - 4, 4, "_tooltip.bmp");
        TK_CHECK(tk::screenshot(core.get(), tip.c_str(), 50, 148), "tooltip screenshot failed");   // MORPH
        std::string act = shot, pre = shot;
        act.replace(act.size() - 4, 4, "_active.bmp");
        pre.replace(pre.size() - 4, 4, "_preset_tooltip.bmp");
        // hovered BRIGHT without tooltip: active label + readout state
        TK_CHECK(tk::screenshot(core.get(), act.c_str(), 110, 148, false), "active screenshot failed");
        TK_CHECK(tk::screenshot(core.get(), pre.c_str(), 270, 30), "preset tooltip screenshot failed");
        TK_CHECK(tk::knobsWithoutHelp(core.get()) == 0, "%d params without help text", tk::knobsWithoutHelp(core.get()));
        TK_CHECK(tk::checkKnobLayout(core.get()) == 0, "knob layout problems (see above)");
    }

    // ================================================================ 11a. the optical bench: feeds, every patch, mouse
    if (tk::section("display")) {
        // the clock covers a whole gate pattern even at half speed, and stays in range
        setup(core.get(), 15, fs, 256);
        core->setTransport(Transport());   // stopped
        core->setParam(kRate, 0.0f);
        float top = 0;
        const int blocks = (int)(5.0 * fs / 256);   // 10 beats at 120 bpm
        std::vector<float> l(256), r(256);
        const float* in[2] = {l.data(), r.data()};
        float* out[2] = {l.data(), r.data()};
        const MidiEvent on = tk::noteOn(0, 57);
        for (int b = 0; b < blocks; ++b) {
            core->setMidi(&on, b == 0 ? 1 : 0);
            core->process(in, out, 256);
            const float beat = eng->uiBeat.load();
            TK_CHECK(beat >= 0.0f && beat < 24.0f, "display clock at %.2f", beat);
            top = std::max(top, beat);
        }
        core->setMidi(nullptr, 0);
        TK_CHECK(top > 9.0f && top < 11.0f, "display clock reached beat %.2f after 10 beats", top);

        // the light under the beam follows the LFO of the note where that one does not run with the song
        for (int p = 0; p < NP; ++p) {
            if (patch(p).l1.beats <= 0 || patch(p).l1.ppqLock) continue;
            setup(core.get(), p, fs, 256);
            render(core.get(), {tk::noteOn(0, 36)}, 0.9, fs, 120, 256, 0.37);
            const double want = std::fmod(1.8 / patch(p).l1.beats, 4.0), got = eng->uiLfo.load();
            TK_CHECK(std::fabs(std::remainder(got - want, 4.0)) < 0.02, "%s: LFO light at %.2f, LFO at %.2f", patch(p).name, got, want);
        }

        // every knob-like parameter can be reached, each once
        std::unique_ptr<gui::Editor> e(core->createEditor());
        int seen[kNumParams] = {};
        for (const auto& k : e->knobs()) ++seen[k.param];
        for (int i = 0; i < kNumParams; ++i) {
            const int want = i == kPatch || i == kPatchMap || i == kResponse ? 0 : 1;
            TK_CHECK(seen[i] == want, "%s has %d knobs", core->info(i).name, seen[i]);
        }
        // the screen of every patch, in both versions of the sound, silent and playing, at the ends of the knobs it reads
        for (int full = 0; full < 2; ++full)
            for (int i = 0; i < numPatches(); ++i) {
                core->loadProgram(i);
                core->setParam(kResponse, (float)full);
                core->reset();
                for (int v = 0; v < 3; ++v) {
                    for (int k : {(int)kMorph, (int)kSpread, (int)kDrive, (int)kSpace, (int)kPump, (int)kRate, (int)kMotion}) core->setParam(k, (float)v * 0.5f);
                    e->simulateTicks(1);
                    e->renderFrame();
                    core->setMidi(&on, 1);
                    for (int b = 0; b < 12; ++b) { core->process(in, out, 256); core->setMidi(nullptr, 0); }
                    e->simulateTicks(1);
                    TK_CHECK((int)e->renderFrame().size() == e->width() * e->height(), "frame of %s", patch(i, full != 0).name);
                }
            }
        // pushing the gem is only for the eye
        core->loadProgram(3);
        float before[kNumParams];
        for (int i = 0; i < kNumParams; ++i) before[i] = core->param(i);
        for (int k = 0; k < 5; ++k) { e->simulatePress(113, 67); e->simulateRelease(); e->simulateTicks(2); e->renderFrame(); }
        for (int i = 0; i < kNumParams; ++i) TK_CHECK(core->param(i) == before[i], "a click on the gem moved %s", core->info(i).name);
        // RESET in a session from v1.1 gives that patch as v1.1 had it, a patch chosen in the list gives today's
        core->loadProgram(16);
        core->setParam(kResponse, 0.0f);
        core->setParam(kDrive, 0.77f);
        core->setParam(kMorph, 0.11f);
        e->openPanel();
        e->simulateTicks(20);
        e->renderFrame();
        const gui::Rect q = e->panelItem(gui::Editor::kPanelReset);
        e->simulatePress((q.x0 + q.x1) / 2, (q.y0 + q.y1) / 2);
        e->simulateRelease();
        TK_CHECK(core->param(kResponse) == 0.0f && core->currentProgram() == 16, "RESET changed the version of an old session");
        for (int i = 0; i < kNumParams; ++i)
            if (i != kPatch && i != kPatchMap && i != kResponse)
                TK_CHECK(std::fabs(core->param(i) - patchDefault(16, i, false)) < 1e-6f, "RESET left %s at %.3f", core->info(i).name, core->param(i));
        e->closeOverlay();
        e->simulatePress(365, 32);      // next patch
        e->simulateRelease();
        TK_CHECK(core->param(kResponse) == 1.0f && core->currentProgram() == 17, "next patch: program %d, response %.0f", core->currentProgram(), core->param(kResponse));
    }

    // ================================================================ 11b. city-pop patches vs their references
    // Reference numbers come from the factory DX7 voices (ROM1A) evaluated with the documented DX7
    // maths: E.PIANO 1 at C4 velocity 70 (the "ballad touch" SOFT TINE is voiced
    // from) and BRASS 1, whose brightness bursts ~45 ms after the onset and then settles.
    if (tk::section("citypop")) {
        const int pST = 24, pBS = 25, pGK = 9;
        TK_CHECK(!std::strcmp(patch(pST).name, "SOFT TINE") && !std::strcmp(patch(pBS).name, "BRASS STAB"), "city-pop patch order");
        auto dry = [&](int p, int note, int vel, double len) {   // one held note, chorus / FX / LFO off
            setup(core.get(), p);
            core->setParam(kSpread, 0.0f);
            core->setParam(kSpace, 0.0f);
            core->setParam(kMotion, 0.0f);
            return mono(render(core.get(), {tk::noteOn(0, note, vel)}, len, fs));
        };
        const double c4 = 261.6256;
        // SOFT TINE: harmonic profile 10-50 ms vs E.PIANO 1 @ vel 70 (H2..H5 re H1: -2, -9, -15, -26 dB)
        {
            const auto x = dry(pST, 60, 100, 3.0);
            const size_t a = S(0.01, fs), n = S(0.04, fs);
            const double h1 = harmDb(x, a, n, c4, fs);
            const double ref[4] = {-2, -9, -15, -26};
            double worst = 0;
            for (int k = 2; k <= 5; ++k) {
                const double d = harmDb(x, a, n, k * c4, fs) - h1 - ref[k - 2];
                if (std::fabs(d) > std::fabs(worst)) worst = d;
            }
            // the 14:1 tine: sidebands at 13 and 15 x f0, present at the onset and gone within 300 ms
            const double t0 = std::max(harmDb(x, a, n, 13 * c4, fs), harmDb(x, a, n, 15 * c4, fs)) - h1;
            const size_t b = S(0.3, fs);
            const double t1 = std::max(harmDb(x, b, n, 13 * c4, fs), harmDb(x, b, n, 15 * c4, fs)) - harmDb(x, b, n, c4, fs);
            // decay of the held note (DX: rate 20-25 + RS3 -> 4-8 dB/s at C4)
            const double dec = (tk::rmsDb(x, S(0.1, fs), S(0.3, fs)) - tk::rmsDb(x, S(2.3, fs), S(2.5, fs))) / 2.2;
            std::printf("soft tine C4: H2-H5 worst %+.1f dB re E.PIANO 1 (vel 70), tine %.1f dB -> %.1f dB at 300 ms, decay %.1f dB/s\n",
                        worst, t0, t1, dec);
            TK_CHECK(std::fabs(worst) <= 6.0, "soft tine harmonic profile off by %.1f dB", worst);
            TK_CHECK(t0 > -32.0 && t0 < -15.0 && t1 < t0 - 8.0, "soft tine tine %.1f -> %.1f dB", t0, t1);
            TK_CHECK(dec > 3.0 && dec < 8.0, "soft tine decay %.1f dB/s", dec);
            // higher notes die faster (rate scaling), like the DX
            const auto hi = dry(pST, 84, 100, 3.0);
            const double decHi = (tk::rmsDb(hi, S(0.1, fs), S(0.3, fs)) - tk::rmsDb(hi, S(2.3, fs), S(2.5, fs))) / 2.2;
            TK_CHECK(decHi > dec + 1.0, "soft tine C6 decay %.1f vs C4 %.1f dB/s", decHi, dec);
            // touch: harder = brighter AND louder; no fundamental null at velocity 127 (index stays < 2.4 rad)
            double cen[3], lev[3], h1v[3];
            const int vels[3] = {64, 100, 127};
            for (int i = 0; i < 3; ++i) {
                const auto y = dry(pST, 60, vels[i], 0.5);
                cen[i] = centroidShort(y, S(0.01, fs), S(0.1, fs), fs);
                lev[i] = tk::rmsDb(y, S(0.01, fs), S(0.3, fs));
                h1v[i] = harmDb(y, S(0.01, fs), S(0.04, fs), c4, fs) - harmDb(y, S(0.01, fs), S(0.04, fs), 2 * c4, fs);
            }
            std::printf("soft tine velocity 64/100/127: centroid %.0f/%.0f/%.0f Hz, level %.1f/%.1f/%.1f dB, H1-H2 at 127 %.1f dB\n",
                        cen[0], cen[1], cen[2], lev[0], lev[1], lev[2], h1v[2]);
            TK_CHECK(cen[0] < cen[1] && cen[1] < cen[2], "soft tine brightness does not follow velocity");
            TK_CHECK(lev[0] < lev[1] - 1.0 && lev[1] < lev[2], "soft tine level does not follow velocity");
            TK_CHECK(h1v[2] > -10.0, "soft tine fundamental collapses at velocity 127 (%.1f dB)", h1v[2]);
            // not a GLASS KEYS duplicate: a far quieter 14:1 tine (sidebands 13/15 x f0 at the onset) and a
            // note that dies away like a real EP (GLASS KEYS holds at its operator sustain)
            double tine[2], tail[2];
            for (int i = 0; i < 2; ++i) {
                const auto y = dry(i ? pGK : pST, 60, 100, 6.2);
                const size_t a = S(0.01, fs), n = S(0.04, fs);
                tine[i] = std::max(harmDb(y, a, n, 13 * c4, fs), harmDb(y, a, n, 15 * c4, fs)) - harmDb(y, a, n, c4, fs);
                tail[i] = tk::rmsDb(y, S(5.8, fs), S(6.0, fs)) - tk::rmsDb(y, S(0.1, fs), S(0.3, fs));
            }
            std::printf("soft tine vs glass keys: tine sidebands %.1f vs %.1f dB, level at 5.9 s %.1f vs %.1f dB\n", tine[0], tine[1], tail[0], tail[1]);
            TK_CHECK(tine[0] < tine[1] - 6.0, "soft tine tine %.1f dB vs glass keys %.1f dB", tine[0], tine[1]);
            TK_CHECK(tail[0] < tail[1] - 6.0, "soft tine does not decay more than glass keys (%.1f vs %.1f dB)", tail[0], tail[1]);
            // review fixes (v1.1): rate scaling reaches the low notes, LENGTH works over its whole range,
            // touch has the widest level range of the EPs, and the top octaves round off
            auto slope = [&](const std::vector<float>& y, double a0, double a1) {   // least-squares dB/s over 100 ms windows
                double sx = 0, sy = 0, sxx = 0, sxy = 0; int m = 0;
                for (double t = a0; t < a1 - 1e-9; t += 0.1, ++m) {
                    const double l = tk::rmsDb(y, S(t, fs), S(t + 0.1, fs));
                    sx += t; sy += l; sxx += t * t; sxy += t * l;
                }
                return (m * sxy - sx * sy) / (m * sxx - sx * sx);
            };
            const double d2 = -slope(dry(pST, 36, 100, 6.2), 1.0, 6.0), d4 = -slope(dry(pST, 60, 100, 6.2), 1.0, 6.0);
            double lenTail[2];
            for (int i = 0; i < 2; ++i) {
                setup(core.get(), pST);
                core->setParam(kSpread, 0.0f); core->setParam(kSpace, 0.0f); core->setParam(kMotion, 0.0f);
                core->setParam(kLength, i ? 1.0f : 0.5f);
                const auto y = mono(render(core.get(), {tk::noteOn(0, 48, 100)}, 4.6, fs));
                lenTail[i] = tk::rmsDb(y, S(3.5, fs), S(4.5, fs));
            }
            const auto v20 = dry(pST, 60, 20, 0.5), v127 = dry(pST, 60, 127, 0.5);
            const double velRange = tk::rmsDb(v127, S(0.01, fs), S(0.3, fs)) - tk::rmsDb(v20, S(0.01, fs), S(0.3, fs));
            const auto c6 = dry(pST, 84, 100, 0.2);
            const double f6 = 4.0 * c4;
            const double h2c6 = harmDb(c6, S(0.01, fs), S(0.04, fs), 2 * f6, fs) - harmDb(c6, S(0.01, fs), S(0.04, fs), f6, fs);
            std::printf("soft tine: decay C2 %.1f / C4 %.1f dB/s, LENGTH 0.5 -> 1 at C3 +%.1f dB (4 s), velocity 20 -> 127 %.1f dB, C6 H2 %.1f dB\n",
                        d2, d4, lenTail[1] - lenTail[0], velRange, h2c6);
            TK_CHECK(d2 < d4 - 1.0, "soft tine: C2 decay %.1f dB/s not slower than C4 %.1f dB/s", d2, d4);
            TK_CHECK(lenTail[1] > lenTail[0] + 3.0, "soft tine: LENGTH 1 tail only %.1f dB above LENGTH 0.5", lenTail[1] - lenTail[0]);
            TK_CHECK(velRange >= 8.0, "soft tine velocity range %.1f dB", velRange);
            TK_CHECK(h2c6 > -13.0 && h2c6 < -7.0, "soft tine C6 H2 %.1f dB re H1", h2c6);
            // city-pop comping: a 5-note voicing at velocity 90 barely touches the safety limiter
            for (int p : {pST, pGK}) {
                setup(core.get(), p);
                render(core.get(), hold({50, 57, 60, 64, 69}, 0.05, 1.5, fs, 90), 2.0, fs);
                const double gr = eng->limMaxGrDb;
                std::printf("5-note vel90 voicing %-11s limiter %.1f dB\n", patch(p).name, gr);
                if (p == pST) TK_CHECK(gr < 1.5, "soft tine 5-note voicing limiter %.1f dB", gr);
            }
        }
        // BRASS STAB: dark onset, brightness peak 25-80 ms in (blat), settling to under half; lip scoop; velocity -> brightness
        {
            const auto x = dry(pBS, 60, 100, 0.6);
            double pk = 0; int pkAt = 0;
            for (int k = 0; k < 20; ++k) {
                const double c = centroidShort(x, S(0.01 * k, fs), S(0.01, fs), fs);
                if (c > pk) { pk = c; pkAt = k * 10 + 5; }
            }
            const double first = centroidShort(x, 0, S(0.01, fs), fs);
            const double settled = centroidShort(x, S(0.3, fs), S(0.1, fs), fs);
            const double pA = tk::pitchAutocorr(x, 0, S(0.025, fs), fs, 150, 400);
            const double pB = tk::pitchAutocorr(x, S(0.25, fs), S(0.05, fs), fs, 150, 400);
            const double scoop = 1200.0 * std::log2(pA / pB);
            std::printf("brass stab C4: centroid %.0f Hz at 5 ms, peak %.0f Hz at %d ms, %.0f Hz at 300-400 ms; scoop %.1f ct\n",
                        first, pk, pkAt, settled, scoop);
            TK_CHECK(pkAt >= 25 && pkAt <= 80, "brass stab brightness peak at %d ms", pkAt);
            TK_CHECK(first < 0.6 * pk && settled < 0.5 * pk, "brass stab blat shape %.0f / %.0f / %.0f Hz", first, pk, settled);
            TK_CHECK(scoop < -8.0 && scoop > -60.0, "brass stab scoop %.1f ct", scoop);
            const auto soft = dry(pBS, 60, 60, 0.3), hard = dry(pBS, 60, 127, 0.3);
            const double cs = centroidShort(soft, S(0.02, fs), S(0.06, fs), fs), ch = centroidShort(hard, S(0.02, fs), S(0.06, fs), fs);
            std::printf("brass stab velocity 60/127: attack centroid %.0f / %.0f Hz\n", cs, ch);
            TK_CHECK(ch > 1.25 * cs, "brass stab brightness does not follow velocity (%.0f vs %.0f Hz)", cs, ch);
            // the blat itself follows velocity: H8-H16 re all harmonics, 20-40 ms after the onset
            auto upper = [&](const std::vector<float>& y) {
                double hi = 0, all = 0;
                for (int k = 1; k <= 24; ++k) {
                    const double e = std::pow(10.0, harmDb(y, S(0.02, fs), S(0.02, fs), k * c4, fs) / 10.0);
                    all += e;
                    if (k >= 8 && k <= 16) hi += e;
                }
                return 10.0 * std::log10(hi / all);
            };
            const double u40 = upper(dry(pBS, 60, 40, 0.1)), u127 = upper(dry(pBS, 60, 127, 0.1));
            std::printf("brass stab blat (H8-H16 re all, 20-40 ms): velocity 40 %.1f dB, 127 %.1f dB\n", u40, u127);
            TK_CHECK(u127 > u40 + 6.0, "brass stab blat does not follow velocity (%.1f vs %.1f dB)", u40, u127);
        }
    }

    // ================================================================ 12. demos
    if (tk::section("demos", NP)) {
        const double bpm = 120, q = 60.0 / bpm;
        for (int p = 0; p < NP; ++p) {
            if (!tk::mine(p)) continue;
            const Patch& P = patch(p);
            setup(core.get(), p, fs, 256);
            std::vector<MidiEvent> ev;
            auto at = [&](double beats) { return S(beats * q, fs); };
            auto chord = [&](double b0, double len, std::initializer_list<int> notes, int vel = 100) {
                for (int n : notes) { ev.push_back(tk::noteOn(at(b0), n, vel)); ev.push_back(tk::noteOff(at(b0 + len) - 1, n)); }
            };
            double total = 8.0;
            const std::string cat = P.cat;
            if (!std::strcmp(P.name, "SOFT TINE")) {
                // city-pop ballad changes: Fmaj7 - Em7 - Dm7 - G7sus4 / G7, with a top-line fill
                chord(0, 3.8, {41, 53, 57, 60, 64}, 84); chord(4, 3.8, {40, 50, 55, 59, 62}, 80);
                chord(8, 3.8, {38, 48, 53, 57, 60}, 84); chord(12, 1.9, {43, 53, 55, 60, 62}, 80); chord(14, 1.9, {43, 53, 55, 59, 62}, 88);
                const int fill[4] = {72, 71, 69, 67};
                for (int k = 0; k < 4; ++k) { ev.push_back(tk::noteOn(at(3 + k * 0.25), fill[k], 96)); ev.push_back(tk::noteOff(at(3.2 + k * 0.25), fill[k])); }
            } else if (!std::strcmp(P.name, "BRASS STAB")) {
                // anime-OP hook: syncopated stabs, then a held swell
                const int ch[4][4] = {{60, 64, 67, 72}, {62, 65, 69, 74}, {64, 67, 71, 76}, {65, 69, 72, 77}};
                const double rh[5] = {0, 0.75, 1.5, 2.5, 3.0};
                for (int c = 0; c < 3; ++c)
                    for (double r : rh)
                        for (int n : ch[c]) { ev.push_back(tk::noteOn(at(c * 4 + r), n, r == 0 ? 120 : 104)); ev.push_back(tk::noteOff(at(c * 4 + r + 0.28), n)); }
                chord(12, 3.5, {65, 69, 72, 77}, 112);
            } else if (P.arp != A_OFF) {
                chord(0, 4, {57, 60, 64}); chord(4, 4, {53, 57, 60}); chord(8, 4, {55, 59, 62}); chord(12, 3.5, {52, 55, 59});
            } else if (P.riseBars) {
                chord(0, 15.5, {48, 55});
            } else if (!std::strcmp(P.name, "SUB DROP") || !std::strcmp(P.name, "IMPACT")) {
                ev.push_back(tk::noteOn(at(0), 48)); ev.push_back(tk::noteOff(at(3), 48));
                ev.push_back(tk::noteOn(at(8), 43)); ev.push_back(tk::noteOff(at(11), 43));
            } else if (!std::strcmp(P.name, "RAVE STAB")) {
                // syncopated chord stabs
                const int prog[4][3] = {{57, 60, 64}, {53, 57, 60}, {55, 59, 62}, {52, 55, 59}};
                const double rh[6] = {0, 0.75, 1.5, 2.5, 3.0, 3.5};
                for (int c = 0; c < 4; ++c)
                    for (double r : rh)
                        for (int n : prog[c]) { ev.push_back(tk::noteOn(at(c * 4 + r), n, 110)); ev.push_back(tk::noteOff(at(c * 4 + r + 0.3), n)); }
            } else if (cat == "BASS") {
                // low-tuned riff: drop-A style chugs and slides
                const int riff[16] = {33, 33, 0, 33, 36, 33, 0, 33, 31, 31, 0, 31, 38, 36, 34, 33};
                for (int k = 0; k < 16; ++k) {
                    if (!riff[k]) continue;
                    const double len = (p == 17 || p == 18 || p == 21 || P.vmode == V_LEGATO) ? 0.95 : 0.4;
                    ev.push_back(tk::noteOn(at(k * 0.5), riff[k], 100 + (k % 4 == 0 ? 20 : 0)));
                    ev.push_back(tk::noteOff(at(k * 0.5 + len), riff[k]));
                }
                for (int k = 0; k < 16; ++k) {
                    if (!riff[k]) continue;
                    ev.push_back(tk::noteOn(at(8 + k * 0.5), riff[k], 100));
                    ev.push_back(tk::noteOff(at(8 + k * 0.5 + 0.4), riff[k]));
                }
            } else if (isMonoLead(P)) {
                const int mel[] = {69, 72, 76, 74, 72, 71, 72, 74, 76, 79, 77, 76, 74, 72, 71, 69};
                for (int k = 0; k < 16; ++k) {
                    const double b = k * 0.75, len = k == 15 ? 2.0 : 0.8;   // overlapping -> legato glides
                    ev.push_back(tk::noteOn(at(b), mel[k]));
                    ev.push_back(tk::noteOff(at(b + len), mel[k]));
                }
            } else if (cat == "PLUCK" || cat == "KEYS") {
                const int prog[4][3] = {{57, 60, 64}, {53, 57, 60}, {55, 59, 62}, {52, 55, 59}};
                for (int c = 0; c < 4; ++c)
                    for (int k = 0; k < (cat == "KEYS" ? 2 : 4); ++k) {
                        const double b = c * 4 + k * (cat == "KEYS" ? 2.0 : 1.0) + (k % 2 ? 0.5 : 0.0) * (cat == "PLUCK");
                        for (int n : prog[c]) { ev.push_back(tk::noteOn(at(b), n + 12 * (cat == "PLUCK"), 90 + 10 * (k % 2))); ev.push_back(tk::noteOff(at(b + 0.6), n + 12 * (cat == "PLUCK"))); }
                    }
            } else {
                // pads / chords / lead walls: extended-voicing progression
                chord(0, 4, {45, 52, 57, 60, 64}); chord(4, 4, {41, 48, 53, 57, 64}); chord(8, 4, {43, 50, 55, 59, 62}); chord(12, 3.5, {40, 47, 52, 55, 59});
            }
            total = 8.0;
            auto o = render(core.get(), ev, total + 5.0, fs, bpm, 256);
            {   // keep the tail until it falls under -66 dBFS (at least 8 s), then a 50 ms fade-out
                size_t end = S(total, fs);
                for (size_t i = o.L.size(); i-- > end;)
                    if (std::fabs(o.L[i]) > 5e-4f || std::fabs(o.R[i]) > 5e-4f) { end = i; break; }
                end = std::min(o.L.size(), end + (size_t)S(0.1, fs));
                o.L.resize(end); o.R.resize(end);
                const size_t fl = (size_t)S(0.05, fs);
                for (size_t i = 0; i < fl && i < end; ++i) {
                    const float g = (float)i / (float)fl;
                    o.L[end - 1 - i] *= g; o.R[end - 1 - i] *= g;
                }
            }
            const std::string path = demoDir + fileName(p, P.hostName);
            TK_CHECK(finite(o), "demo %s not finite", P.name);
            TK_CHECK(tk::writeWav(path.c_str(), o.L, o.R, fs), "writing %s", path.c_str());
        }
        std::printf("demos: %s\n", demoDir.c_str());
    }
    return tk::finish("Prism");
}
