// testkit: the checks every plugin has to pass (see checks.h).
#include "checks.h"
#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <thread>
#include "dsp/fft.h"
#include "gui/pixel_gui.h"

namespace tk {
namespace {

const double kPi = 3.14159265358979323846;
double dB(double a) { return 20.0 * std::log10(std::fabs(a) + 1e-15); }
bool isSynth() { return pluginDescriptor().isInstrument; }

struct Stereo { std::vector<float> L, R; };

#define TK_LIMIT(o, cond, ...) do { if (!(o).report) TK_CHECK(cond, __VA_ARGS__); } while (0)

bool has(const std::vector<int>& v, int x) { return std::find(v.begin(), v.end(), x) != v.end(); }
int numPrograms() { static const int n = [] { std::unique_ptr<PluginCore> c(createPluginCore()); return std::max(1, c->numPrograms()); }(); return n; }
std::string progName(PluginCore* c, int p) { return c->numPrograms() > 0 ? c->programName(p) : "default"; }
// k programs spread over the list, the first one always included
std::vector<int> somePrograms(const CheckOpts& o, int k) {
    if (!o.programs.empty()) return o.programs;
    std::vector<int> v;
    const int n = numPrograms();
    for (int i = 0; i < std::min(k, n); ++i) {
        const int p = i * n / std::min(k, n);
        if (!has(o.skipPrograms, p)) v.push_back(p);
    }
    return v;
}
std::vector<int> allPrograms(const CheckOpts& o) {
    std::vector<int> v;
    for (int p = 0; p < numPrograms(); ++p) if (!has(o.skipPrograms, p)) v.push_back(p);
    return v;
}

void load(PluginCore* c, const CheckOpts& o, int prog) {
    if (c->numPrograms() > 0) c->loadProgram(prog);
    if (o.setup) o.setup(c);
}
std::unique_ptr<PluginCore> make(const CheckOpts& o, double fs, int maxBlock, int prog) {
    std::unique_ptr<PluginCore> c(createPluginCore());
    c->prepare(fs, maxBlock);
    load(c.get(), o, prog);
    c->reset();
    return c;
}

std::vector<float> sine(double fs, size_t n, double f, double amp) {
    std::vector<float> x(n);
    const size_t ramp = (size_t)(0.01 * fs);
    for (size_t i = 0; i < n; ++i) x[i] = (float)(amp * std::sin(2 * kPi * f * (double)i / fs) * std::min(1.0, (double)i / (double)ramp));
    return x;
}
std::vector<MidiEvent> held(const CheckOpts& o, double fs, double on, double off) {
    std::vector<MidiEvent> ev;
    for (int n : o.notes) { ev.push_back(noteOn((int)(on * fs), n, 100)); if (off > on) ev.push_back(noteOff((int)(off * fs), n)); }
    return ev;
}

// One render for everything: input (may be empty), absolute-time events, a function called before every block
// and giving its length, and a playing 120 bpm transport.
struct Job {
    const std::vector<float>* in = nullptr;
    const std::vector<float>* inR = nullptr;     // (nullptr: the same as in)
    std::vector<MidiEvent> ev;
    int block = 256;
    std::function<int(size_t)> before;     // position -> block length (0 = `block`)
    std::function<Transport(size_t)> transport;
};
Stereo render(PluginCore* c, double fs, size_t n, Job job) {
    Stereo s;
    s.L.resize(n); s.R.resize(n);
    std::stable_sort(job.ev.begin(), job.ev.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.offset < b.offset; });
    std::vector<float> l(8192), r(8192);
    std::vector<MidiEvent> chunk;
    size_t e = 0;
    for (size_t p = 0; p < n;) {
        int m = job.before ? job.before(p) : 0;
        if (m <= 0) m = job.block;
        m = (int)std::min<size_t>((size_t)m, n - p);
        auto at = [&](const std::vector<float>* x, size_t i) { return x && i < x->size() ? (*x)[i] : 0.f; };
        for (size_t i = 0; i < (size_t)m; ++i) { l[i] = at(job.in, p + i); r[i] = at(job.inR ? job.inR : job.in, p + i); }
        chunk.clear();
        while (e < job.ev.size() && (size_t)job.ev[e].offset < p + (size_t)m) {
            MidiEvent x = job.ev[e++];
            x.offset = (int32_t)((size_t)x.offset < p ? 0 : (size_t)x.offset - p);
            chunk.push_back(x);
        }
        Transport t;
        if (job.transport) t = job.transport(p);
        else { t.bpm = 120; t.valid = t.playing = true; t.ppq = (double)p / fs * 2.0; }
        c->setTransport(t);
        c->setMidi(chunk.data(), (int)chunk.size());
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        c->process(ins, outs, m);
        c->setMidi(nullptr, 0);
        std::copy(l.begin(), l.begin() + m, s.L.begin() + (long)p);
        std::copy(r.begin(), r.begin() + m, s.R.begin() + (long)p);
        p += (size_t)m;
    }
    return s;
}
bool finite(const Stereo& s) { return allFinite(s.L) && allFinite(s.R); }
double peak(const Stereo& s, size_t a = 0, size_t b = (size_t)-1) { return std::max(peakAbs(s.L, a, b), peakAbs(s.R, a, b)); }
double level(const Stereo& s, size_t a, size_t b) {
    return 10.0 * std::log10(0.5 * (std::pow(10.0, rmsDb(s.L, a, b) / 10.0) + std::pow(10.0, rmsDb(s.R, a, b) / 10.0)) + 1e-20);
}
// the standard programme: guitar for effects, held notes for instruments
Stereo play(PluginCore* c, const CheckOpts& o, double fs, double seconds, int block = 256, std::function<int(size_t)> before = {}) {
    Job j;
    std::vector<float> g;
    if (isSynth()) j.ev = held(o, fs, 0, 0);
    else { g = guitar(fs, (size_t)(seconds * fs)); j.in = &g; }
    j.block = block; j.before = before;
    return render(c, fs, (size_t)(seconds * fs), j);
}

struct Biquad {
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
Biquad highpass(double fs, double f, double q) {
    const double w = 2 * kPi * f / fs, a = std::sin(w) / (2 * q), c = std::cos(w), n = 1 / (1 + a);
    return {(1 + c) / 2 * n, -(1 + c) * n, (1 + c) / 2 * n, -2 * c * n, (1 - a) * n};
}
// peak of the > 5 kHz part (4th order) in 1 ms steps, louder channel
std::vector<double> hfPeaks(const Stereo& s, double fs) {
    const size_t w = (size_t)(fs * 0.001);
    std::vector<double> p(s.L.size() / w + 1, 0.0);
    for (const auto* x : {&s.L, &s.R}) {
        Biquad a = highpass(fs, 5000, 0.5412), b = highpass(fs, 5000, 1.3066);
        for (size_t i = 0; i < x->size(); ++i) p[i / w] = std::max(p[i / w], std::fabs(b.run(a.run((*x)[i]))));
    }
    return p;
}
double maxIn(const std::vector<double>& p, double msA, double msB) {
    double m = 0;
    for (long i = std::max(0L, (long)msA); i < (long)msB && i < (long)p.size(); ++i) m = std::max(m, p[(size_t)i]);
    return m;
}
ClickPoint judge(int index, double burst, double around, const CheckLimits& lim) {
    ClickPoint c;
    c.index = index;
    c.dbfs = dB(burst);
    c.excessDb = c.dbfs - std::max(dB(around), -100.0);
    c.click = c.dbfs > lim.clickDbfs && c.excessDb > lim.clickExcessDb;
    return c;
}

std::vector<double> powerSpectrum(const std::vector<float>& x, size_t start, int n) {
    dsp::FFT fft;
    fft.init(n);
    std::vector<dsp::Cf> b((size_t)n);
    for (int i = 0; i < n; ++i) {   // Blackman-Harris: side lobes at -92 dB
        const double t = 2 * kPi * i / n, w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        b[(size_t)i] = {start + (size_t)i < x.size() ? (float)(x[start + (size_t)i] * w) : 0.f, 0.f};
    }
    fft.forward(b.data());
    std::vector<double> P((size_t)n / 2);
    for (int k = 0; k < n / 2; ++k) P[(size_t)k] = (double)b[(size_t)k].r * b[(size_t)k].r + (double)b[(size_t)k].i * b[(size_t)k].i;
    return P;
}

// level per octave band, 62 Hz .. 8 kHz, over 0.5 .. 2 s
std::vector<double> bands(const Stereo& s, double fs) {
    std::vector<double> v;
    int n = 1;
    while (n < (int)(1.5 * fs)) n <<= 1;
    std::vector<double> acc(8, 0.0);
    for (const auto* x : {&s.L, &s.R}) {
        std::vector<float> seg(x->begin() + (long)(0.5 * fs), x->begin() + (long)(2.0 * fs));
        const size_t m = seg.size();
        for (size_t i = 0; i < m; ++i) seg[i] *= (float)(0.5 - 0.5 * std::cos(2 * kPi * (double)i / (double)m));
        dsp::FFT fft; fft.init(n);
        std::vector<dsp::Cf> b((size_t)n, dsp::Cf{0, 0});
        for (size_t i = 0; i < m; ++i) b[i].r = seg[i];
        fft.forward(b.data());
        for (int k = 1; k < n / 2; ++k) {
            const double f = k * fs / n;
            const int oct = (int)std::floor(std::log2(f / 44.2));   // 62, 125, ... 8 k (edges at centre / sqrt 2)
            if (oct >= 0 && oct < 8) acc[(size_t)oct] += ((double)b[(size_t)k].r * b[(size_t)k].r + (double)b[(size_t)k].i * b[(size_t)k].i) / (fs * fs);
        }
    }
    for (double a : acc) v.push_back(10 * std::log10(a + 1e-30));
    return v;
}
// the largest difference in the bands within 40 dB of the loudest one of `ref`
double bandDiff(const std::vector<double>& ref, const std::vector<double>& x, int* where = nullptr) {
    const double top = *std::max_element(ref.begin(), ref.end());
    double w = 0;
    for (size_t k = 0; k < ref.size(); ++k) if (ref[k] > top - 40 && std::fabs(x[k] - ref[k]) > std::fabs(w)) { w = x[k] - ref[k]; if (where) *where = (int)k; }
    return w;
}

const char* kindOf() { return isSynth() ? "held notes" : "guitar"; }

} // namespace

std::vector<float> guitar(double fs, size_t n) {
    // (cached: most checks ask for the same signal again and again)
    static double cacheFs = 0;
    static std::vector<float> cache;
    if (fs == cacheFs && cache.size() >= n) return std::vector<float>(cache.begin(), cache.begin() + (long)n);
    std::vector<double> x(n, 0.0);
    const double f[3] = {82.41, 123.47, 164.81}, a[3] = {1.0, 0.8, 0.6};
    const size_t beat = (size_t)std::llround(0.5 * fs);
    std::vector<double> env(beat);
    for (size_t i = 0; i < beat; ++i) { const double u = (double)i / fs; env[i] = std::min(1.0, u / 0.002) * std::min(1.0, (0.5 - u) / 0.004); }
    for (int s = 0; s < 3; ++s)
        for (int k = 1; k <= 24; ++k) {
            const double fk = f[s] * k * std::sqrt(1.0 + 5e-5 * k * k);
            if (fk > 8000) break;
            const double amp = 0.142 * a[s] / k * std::fabs(std::sin(k * 0.45 + 0.2)), w = 2 * kPi * fk / fs;
            for (size_t b0 = 0, bi = 0; b0 < n; b0 += beat, ++bi) {
                const double d = (bi & 1) ? 9.0 + 1.6 * k : 1.5 + 0.35 * k;   // open, muted, open...
                const double dec = std::exp(-d / fs), cr = dec * std::cos(w), ci = dec * std::sin(w), ph = 1.7 * k + 0.9 * s;
                double re = amp * std::cos(ph), im = amp * std::sin(ph);   // a decaying rotation = one damped partial
                for (size_t i = 0; i < beat && b0 + i < n; ++i) {
                    x[b0 + i] += im * env[i];
                    const double t = re * cr - im * ci;
                    im = re * ci + im * cr; re = t;
                }
            }
        }
    cacheFs = fs;
    cache.assign(x.begin(), x.end());
    return cache;
}

namespace {
// K-weighted sample powers of both channels summed
std::vector<double> kPower(const std::vector<float>& L, const std::vector<float>& R, double fs) {
    const double f1 = 1681.974450955533, G = 3.999843853973347, Q1 = 0.7071752369554196, f2 = 38.13547087602444, Q2 = 0.5003270373238773;
    std::vector<double> p(L.size(), 0.0);
    for (const auto* x : {&L, &R}) {
        double K = std::tan(kPi * f1 / fs);
        const double Vh = std::pow(10.0, G / 20), Vb = std::pow(Vh, 0.4996667741545416);
        double a0 = 1 + K / Q1 + K * K;
        Biquad s1{(Vh + Vb * K / Q1 + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q1 + K * K) / a0, 2 * (K * K - 1) / a0, (1 - K / Q1 + K * K) / a0};
        K = std::tan(kPi * f2 / fs);
        a0 = 1 + K / Q2 + K * K;
        Biquad s2{1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / Q2 + K * K) / a0};
        for (size_t i = 0; i < x->size() && i < p.size(); ++i) { const double y = s2.run(s1.run((*x)[i])); p[i] += y * y; }
    }
    return p;
}
}
double lufs(const std::vector<float>& L, const std::vector<float>& R, double fs, size_t start, size_t end) {
    const auto p = kPower(L, R, fs);
    end = std::min(end, p.size());
    double s = 0;
    for (size_t i = start; i < end; ++i) s += p[i];
    return -0.691 + 10 * std::log10(s / (double)std::max<size_t>(1, end > start ? end - start : 1) + 1e-20);
}
double lufsMomentaryMax(const std::vector<float>& L, const std::vector<float>& R, double fs) {
    const auto p = kPower(L, R, fs);
    const size_t w = std::min(p.size(), (size_t)(0.4 * fs));
    double s = 0, best = 0;
    for (size_t i = 0; i < p.size(); ++i) { s += p[i]; if (i >= w) s -= p[i - w]; best = std::max(best, s); }
    return -0.691 + 10 * std::log10(best / (double)std::max<size_t>(1, w) + 1e-20);
}

// ---------------------------------------------------------------- hostile input
namespace {
const char* const kFxCases[] = {"NaN", "one NaN", "+Inf", "-Inf", "1e30", "FLT_MAX noise", "denormals", "DC 1.0", "+20 dBFS square",
                                "bpm 0", "bpm NaN", "bpm 1e6", "ppq jumps"};
const char* const kSynthCases[] = {"NaN on the unused input", "128 notes at once", "stuck / unknown note-offs", "bend + controller storm", "note storm",
                                   "bpm 0", "bpm NaN", "bpm 1e6", "ppq jumps"};
int hostileCases() { return isSynth() ? (int)(sizeof kSynthCases / sizeof *kSynthCases) : (int)(sizeof kFxCases / sizeof *kFxCases); }
}
HostileResult hostileInput(const CheckOpts& o) {
    HostileResult res;
    const double fs = o.fs;
    const auto progs = somePrograms(o, 3);
    const size_t n = (size_t)(9.0 * fs), a = (size_t)(0.5 * fs), b = (size_t)(0.55 * fs), c1 = (size_t)(1.0 * fs);
    std::vector<Stereo> clean(progs.size());   // the undisturbed runs, made once per process
    for (int k = 0; k < hostileCases(); ++k) {
        if (!mine(k)) continue;
        const char* name = isSynth() ? kSynthCases[k] : kFxCases[k];
        const std::string nm = name;
        for (size_t pi = 0; pi < progs.size(); ++pi) {
            const int p = progs[pi];
            // 0.5 s normal, 50 ms bad, a short silence, then normal again; `clean` has silence instead of the bad part
            Stereo hit;
            for (int bad = clean[pi].L.empty() ? 0 : 1; bad < 2; ++bad) {
                auto c = make(o, fs, 512, p);
                Job j;
                std::vector<float> in(n, 0.f);
                std::mt19937 rng(99);
                if (!isSynth()) {
                    const auto g = guitar(fs, n);
                    std::copy(g.begin(), g.begin() + (long)a, in.begin());
                    std::copy(g.begin(), g.end() - (long)c1, in.begin() + (long)c1);
                    if (bad)
                        for (size_t i = a; i < b; ++i) {
                            float v = 0;
                            if (nm == "NaN") v = NAN;
                            else if (nm == "one NaN") v = i == a + 7 ? NAN : 0.1f;
                            else if (nm == "+Inf") v = INFINITY;
                            else if (nm == "-Inf") v = -INFINITY;
                            else if (nm == "1e30") v = 1e30f;
                            else if (nm == "FLT_MAX noise") v = (rng() & 1) ? FLT_MAX : -FLT_MAX;
                            else if (nm == "denormals") v = 1e-40f;
                            else if (nm == "DC 1.0") v = 1.f;
                            else if (nm == "+20 dBFS square") v = (i / 50) & 1 ? 10.f : -10.f;
                            in[i] = v;
                        }
                } else {
                    j.ev = held(o, fs, 0, 0.45);
                    auto more = held(o, fs, 1.0, 0);
                    j.ev.insert(j.ev.end(), more.begin(), more.end());
                    if (bad) {
                        if (nm == "NaN on the unused input") std::fill(in.begin() + (long)a, in.begin() + (long)b, NAN);
                        if (nm == "128 notes at once") for (int q = 0; q < 128; ++q) { j.ev.push_back(noteOn((int)a, q, 127)); j.ev.push_back(noteOff((int)b, q)); }
                        if (nm == "stuck / unknown note-offs") for (int q = 0; q < 128; ++q) { j.ev.push_back(noteOff((int)a, q)); j.ev.push_back(noteOff((int)a + 3, q)); }
                        if (nm == "bend + controller storm") {
                            for (int q = 0; q < 400; ++q) {
                                const int t = (int)a + (int)(rng() % (unsigned)(b - a));
                                static const int ccs[5] = {1, 2, 11, 64, 74};
                                if (q & 1) j.ev.push_back(pitchBend(t, (float)(rng() % 2001) / 1000.f - 1.f)); else j.ev.push_back(cc(t, ccs[rng() % 5], (int)(rng() % 128)));
                            }
                            j.ev.push_back(pitchBend((int)b, 0));
                            for (auto kv : {std::pair<int, int>{1, 0}, {2, 0}, {11, 127}, {64, 0}, {74, 64}}) j.ev.push_back(cc((int)b, kv.first, kv.second));
                        }
                        if (nm == "note storm") for (int q = 0; q < 1000; ++q) {
                            const int t = (int)a + (int)(rng() % (unsigned)(b - a - 10)), nn = (int)(rng() % 128);
                            j.ev.push_back(noteOn(t, nn, 1 + (int)(rng() % 127)));
                            j.ev.push_back(noteOff((int)b, nn));
                        }
                    }
                }
                j.in = &in;
                if (bad && (nm.compare(0, 3, "bpm") == 0 || nm.compare(0, 3, "ppq") == 0))
                    j.transport = [&, nm](size_t pos) {
                        Transport t; t.valid = t.playing = true; t.bpm = 120; t.ppq = (double)pos / fs * 2;
                        if (pos >= a && pos < c1) {
                            if (nm == "bpm 0") t.bpm = 0;
                            if (nm == "bpm NaN") { t.bpm = NAN; t.ppq = NAN; }
                            if (nm == "bpm 1e6") t.bpm = 1e6;
                            if (nm == "ppq jumps") t.ppq = (pos / 256) & 1 ? -1e9 : 1e12;
                        }
                        return t;
                    };
                (bad ? hit : clean[pi]) = render(c.get(), fs, n, j);
            }
            ++res.cases;
            // Compared 6 s later: a very loud burst may ring through echoes and reverbs for a while. But whatever
            // came in, half a second into the next notes nothing above +20 dBFS may come out any more.
            const size_t m0 = (size_t)(7.0 * fs);
            const bool fin = finite(hit);
            const double tol = isSynth() ? 2.5 * o.lim.recoverDb : o.lim.recoverDb;   // (free-running phases beat differently)
            const double d = fin ? level(hit, m0, n) - level(clean[pi], m0, n) : 999, late = fin ? dB(peak(hit, (size_t)(1.5 * fs), n)) : 999;
            const bool ok = fin && std::fabs(d) <= tol && late < 20.0;
            if (!ok) ++res.bad;
            if (fin) res.worstRecoverDb = std::max(res.worstRecoverDb, std::fabs(d));
            auto c = make(o, fs, 64, p);
            const std::string pn = progName(c.get(), p);
            std::printf("  hostile %-26s %-14s %s, peak while it lasts %.1f dBFS, later %.1f dBFS, level after 6 s %+.2f dB%s\n", name, pn.c_str(), fin ? "finite" : "NOT FINITE",
                        fin ? dB(peak(hit, a, c1)) : 999.0, late, d, ok ? "" : "  <--");
            TK_LIMIT(o, fin, "hostile input '%s' (%s): NaN/Inf in the output", name, pn.c_str());
            TK_LIMIT(o, !fin || late < 20.0, "hostile input '%s' (%s): 1 s later still %.0f dBFS", name, pn.c_str(), late);
            TK_LIMIT(o, !fin || std::fabs(d) <= tol, "hostile input '%s' (%s): level %+.2f dB off 6 s later (limit %.1f)", name, pn.c_str(), d, tol);
        }
    }
    return res;
}

// ---------------------------------------------------------------- block sizes
BlockResult blockInvariance(const CheckOpts& o) {
    BlockResult res;
    const auto progs = somePrograms(o, 6);
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        const int p = progs[q];
        auto c = make(o, o.fs, 4096, p);
        const std::string pn = progName(c.get(), p);
        const Stereo ref = play(c.get(), o, o.fs, 2.0, 256);
        const double lr = level(ref, 0, ref.L.size());
        const auto br = bands(ref, o.fs);
        std::string line;
        double worst = -300, worstLevel = 0, worstBand = 0; int wb = 0;
        bool same = true, fin = true;
        for (int blk : {1, 7, 64, 511, 4096, 0}) {   // 0: random lengths, as hosts with loops and automation do
            c = make(o, o.fs, 4096, p);
            std::mt19937 rng(5);
            const Stereo s = play(c.get(), o, o.fs, 2.0, blk ? blk : 64, blk ? std::function<int(size_t)>{} : [&](size_t) { return 1 + (int)(rng() % 700); });
            double e = 0;
            for (size_t i = 0; i < s.L.size(); ++i) e += std::pow((double)s.L[i] - ref.L[i], 2) + std::pow((double)s.R[i] - ref.R[i], 2);
            fin = fin && finite(s);
            const double rd = e == 0 ? -300 : 10 * std::log10(e / (2.0 * (double)s.L.size()) + 1e-30) - lr;
            const double ld = level(s, 0, s.L.size()) - lr, bd = bandDiff(br, bands(s, o.fs));
            line += (blk ? "  " + std::to_string(blk) : std::string("  mixed")) + (rd <= -300 ? " exact" : " " + std::to_string((int)std::lround(rd)) + " dB");
            if (rd > worst) { worst = rd; wb = blk; }
            if (std::fabs(ld) > std::fabs(worstLevel)) worstLevel = ld;
            if (std::fabs(bd) > std::fabs(worstBand)) worstBand = bd;
            // not the same samples (free-running modulation stepped per block): then it must at least sound the same
            if (rd > o.lim.blockResidualDb && (std::fabs(ld) > o.lim.blockLevelDb || std::fabs(bd) > o.lim.blockBandDb)) same = false;
        }
        std::printf("  blocks %-14s%s", pn.c_str(), line.c_str());
        if (worst > o.lim.blockResidualDb) std::printf("   level %+.2f dB, octave bands %+.1f dB%s", worstLevel, worstBand, same ? "  (differs, sounds the same)" : "  <--");
        std::printf("\n");
        if (worst > res.worstResidualDb) { res.worstResidualDb = worst; res.worstBlock = wb; res.worstProgram = p; }
        if (std::fabs(worstLevel) > std::fabs(res.worstLevelDb)) res.worstLevelDb = worstLevel;
        if (std::fabs(worstBand) > std::fabs(res.worstBandDb)) res.worstBandDb = worstBand;
        TK_LIMIT(o, fin, "%s: output not finite at some block size", pn.c_str());
        TK_LIMIT(o, same, "%s: the block size changes the sound (residual %.1f dB at %d, level %+.2f dB, octave bands %+.1f dB)", pn.c_str(), worst, wb, worstLevel, worstBand);
    }
    return res;
}

// ---------------------------------------------------------------- sample rates
RateResult rateSweep(const CheckOpts& o) {
    RateResult res;
    const auto progs = somePrograms(o, 4);
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        const int p = progs[q];
        auto c = make(o, 48000, 512, p);
        const std::string pn = progName(c.get(), p);
        const Stereo ref = play(c.get(), o, 48000, 2.0);
        const double lr = level(ref, 0, ref.L.size());
        const auto br = bands(ref, 48000);
        std::string line, bad;
        for (double fs : {44100.0, 88200.0, 96000.0, 176400.0, 192000.0}) {
            c = make(o, fs, 512, p);
            const Stereo s = play(c.get(), o, fs, 2.0);
            const bool fin = finite(s);
            const double ld = fin ? level(s, 0, s.L.size()) - lr : 999;
            int wi = 0;
            const double wb = fin ? bandDiff(br, bands(s, fs), &wi) : 999;
            const bool ok = fin && std::fabs(ld) <= o.lim.rateLevelDb && std::fabs(wb) <= o.lim.rateBandDb;
            char t[160];
            std::snprintf(t, sizeof t, "  %.1fk %+.2f (%+.1f @%d)", fs / 1000, ld, wb, 62 << wi);
            (ok ? line : bad) += t;
            res.finite = res.finite && fin;
            if (std::fabs(ld) > std::fabs(res.worstLevelDb)) { res.worstLevelDb = ld; res.worstRate = fs; }
            if (std::fabs(wb) > std::fabs(res.worstBandDb)) res.worstBandDb = wb;
        }
        std::printf("  rates %-14s dB vs 48 kHz (octave band)%s%s%s\n", pn.c_str(), line.c_str(), bad.empty() ? "" : "  <--", bad.c_str());
        TK_LIMIT(o, bad.empty(), "%s sounds different at%s (level dB vs 48 kHz, worst octave band)", pn.c_str(), bad.c_str());
        for (double fs : {22050.0, 384000.0}) {
            c = make(o, fs, 512, p);
            const Stereo s = play(c.get(), o, fs, 0.5);
            res.finite = res.finite && finite(s);
            TK_LIMIT(o, finite(s) && peak(s) < 16, "%s at %.0f Hz: output not finite or huge (peak %.1f)", pn.c_str(), fs, peak(s));
        }
    }
    return res;
}

// ---------------------------------------------------------------- clicks
ClickResult automationZipper(const CheckOpts& o) {
    ClickResult res;
    const double fs = o.fs;
    std::unique_ptr<PluginCore> info(createPluginCore());
    const auto progs = o.programs.empty() ? std::vector<int>{0} : o.programs;
    for (int k = 0; k < info->numParams(); ++k) {
        if (!mine(k) || has(o.skipParams, k)) continue;
        const int steps = info->info(k).stepCount;
        if (steps > 0 && steps == info->numPrograms() - 1) continue;   // the patch selector: presetSwitchClick()
        for (int p : progs) {
            auto c = make(o, fs, 64, p);
            // 0.6 s to settle, then a jump every ~0.4 s (never at the same phase of the tone)
            const int jumps = 8;
            std::vector<size_t> at;
            for (int j = 0; j < jumps; ++j) at.push_back((size_t)((0.6 + 0.4037 * j) * fs) / 64 * 64);
            const size_t n = at.back() + (size_t)(0.45 * fs);
            c->setParam(k, 0.f);
            c->reset();
            Job j;
            std::vector<float> in;
            if (isSynth()) j.ev = held(o, fs, 0, 0); else { in = sine(fs, n, 220.0, 0.25); j.in = &in; }
            j.block = 64;
            size_t next = 0;
            j.before = [&](size_t pos) { if (next < at.size() && pos >= at[next]) { c->setParam(k, next & 1 ? 0.f : 1.f); ++next; } return 64; };
            const Stereo s = render(c.get(), fs, n, j);
            const auto h = hfPeaks(s, fs);
            const double lat = 1000.0 * c->latencySamples() / fs;
            ClickPoint worst;
            worst.index = k;
            for (size_t q : at) {
                const double t = 1000.0 * (double)q / fs;
                const double burst = std::max(maxIn(h, t, t + 40), maxIn(h, t + lat, t + lat + 40));
                const double around = std::max(maxIn(h, t - 200, t - 1), maxIn(h, t + lat + 60, t + std::min(400.0, lat + 390)));
                const ClickPoint cp = judge(k, burst, around, o.lim);
                if ((cp.click && !worst.click) || (cp.click == worst.click && std::min(cp.dbfs - o.lim.clickDbfs, cp.excessDb - o.lim.clickExcessDb) >
                                                   std::min(worst.dbfs - o.lim.clickDbfs, worst.excessDb - o.lim.clickExcessDb))) worst = cp;
            }
            res.points.push_back(worst);
            res.clicks += worst.click;
            std::printf("  zipper %-10s %-12s >5 kHz burst %6.1f dBFS, %+5.1f dB over the sound around it%s\n", info->info(k).name, progName(c.get(), p).c_str(), worst.dbfs,
                        worst.excessDb, worst.click ? "  <-- click" : "");
            TK_LIMIT(o, finite(s), "%s: output not finite while it is automated", info->info(k).name);
            TK_LIMIT(o, !worst.click, "%s clicks when it jumps (%s): burst %.1f dBFS, %.1f dB over the sound around it", info->info(k).name, progName(c.get(), p).c_str(),
                     worst.dbfs, worst.excessDb);
        }
    }
    return res;
}

ClickResult presetSwitchClick(const CheckOpts& o) {
    ClickResult res;
    const double fs = o.fs;
    const auto progs = allPrograms(o);
    if (progs.size() < 2) return res;
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        const int from = progs[q], to = progs[(q + 1) % progs.size()];
        auto c = make(o, fs, 64, from);
        const std::string a = progName(c.get(), from), b = progName(c.get(), to);
        const size_t sw = (size_t)(1.0 * fs) / 64 * 64, n = (size_t)(1.8 * fs);
        Job j;
        std::vector<float> in;
        if (isSynth()) j.ev = held(o, fs, 0, 0); else { in = sine(fs, n, 220.0, 0.25); j.in = &in; }
        j.block = 64;
        j.before = [&](size_t pos) { if (pos == sw) load(c.get(), o, to); return 64; };
        const Stereo s = render(c.get(), fs, n, j);
        const auto h = hfPeaks(s, fs);
        const double t = 1000.0 * (double)sw / fs, lat = 1000.0 * c->latencySamples() / fs;
        double around = std::max(maxIn(h, t - 300, t - 1), maxIn(h, t + lat + 80, t + 790));
        if (isSynth()) {   // the new patch starts the held notes: its own attack is not a click
            c = make(o, fs, 64, to);
            Job f;
            f.ev = held(o, fs, 0, 0);
            around = std::max(around, maxIn(hfPeaks(render(c.get(), fs, (size_t)(0.1 * fs), f), fs), 0, 80));
        }
        const ClickPoint cp = judge(from, std::max(maxIn(h, t, t + 60), maxIn(h, t + lat, t + lat + 60)), around, o.lim);
        res.points.push_back(cp);
        res.clicks += cp.click;
        std::printf("  switch %-13s -> %-13s >5 kHz burst %6.1f dBFS, %+5.1f dB over the sound around it%s\n", a.c_str(), b.c_str(), cp.dbfs, cp.excessDb, cp.click ? "  <-- click" : "");
        TK_LIMIT(o, finite(s), "switch %s -> %s: output not finite", a.c_str(), b.c_str());
        TK_LIMIT(o, !cp.click, "switching %s -> %s clicks: burst %.1f dBFS, %.1f dB over the sound around it", a.c_str(), b.c_str(), cp.dbfs, cp.excessDb);
    }
    return res;
}

// ---------------------------------------------------------------- does a change arrive while the plugin runs?
// A knob set before prepare() (that is how a project opens) and the same knob turned while the plugin plays have to end
// in the same sound. Both sides then play the same three seconds. How much two such takes differ anyway, because
// oscillators and modulation run freely, is measured: several takes with a different past of each side.
namespace {
constexpr int kTurnBlock = 128, kSlices = 12, kThirds = 28, kCells = 2 * kThirds;
constexpr double kPhrase = 3.0, kLongRest = 4.0, kTurnTol = 0.5;     // seconds; dB rms in the worst quarter second

double onGrid(double s, double fs) { return std::round(s * fs / kTurnBlock) * kTurnBlock / fs; }

// something for every knob to work on: a chord, a muted one, a low note, fast hits, a bend, a soft note, hum and hiss
std::vector<float> turnGuitar(double fs) {
    const size_t n = (size_t)(kPhrase * fs);
    std::vector<float> x(n, 0.f);
    const auto g = guitar(fs, (size_t)fs);
    std::copy(g.begin(), g.end(), x.begin());
    auto note = [&](double at, double len, double f, double amp, double decay, double bend = 1) {
        double ph[12] = {};
        for (size_t i = (size_t)(at * fs); i < std::min(n, (size_t)((at + len) * fs)); ++i) {
            const double u = (double)i / fs - at, e = std::min(1.0, u / 0.002) * std::min(1.0, (len - u) / 0.005) * std::exp(-decay * u);
            const double fr = f * std::pow(bend, std::min(1.0, std::max(0.0, (u - 0.1) / 0.15)));
            for (int k = 0; k < 12; ++k) {
                ph[k] += 2 * kPi * fr * (k + 1) / fs;
                if (fr * (k + 1) < 9000) x[i] += (float)(amp * e * std::exp(-decay * 0.3 * k * u) * std::sin(ph[k]) / (k + 1));
            }
        }
    };
    note(1.00, 0.48, 36.71, 0.35, 1.5);
    for (int k = 0; k < 3; ++k) note(1.5 + 0.125 * k, 0.12, 73.42, 0.35, 25);
    note(1.90, 0.45, 329.6, 0.20, 2.0, std::pow(2.0, 2 / 12.0));
    note(2.35, 0.35, 110.0, 0.02, 2.0);
    std::mt19937 rng(5);
    for (float& v : x) v += 1e-3f * ((float)(rng() % 2001) / 1000.f - 1.f);
    return x;
}
// the same for instruments: a chord, a soft and a hard note, two tied ones, one with the mod wheel
void turnNotes(const std::vector<int>& notes, double fs, double at, std::vector<MidiEvent>& ev) {
    auto t = [&](double s) { return (int)std::llround((at + s) * fs); };
    const int a = notes.front(), b = notes.back();
    for (int q : notes) { ev.push_back(noteOn(t(0), q, 100)); ev.push_back(noteOff(t(0.7), q)); }
    ev.insert(ev.end(), {noteOn(t(0.9), a, 25), noteOff(t(1.15), a), noteOn(t(1.2), a, 127), noteOff(t(1.45), a), noteOn(t(1.5), a, 90), noteOn(t(1.7), b, 90),
                         noteOff(t(1.75), a), noteOff(t(2.0), b), cc(t(2.05), 1, 100), noteOn(t(2.1), a, 100), noteOff(t(2.6), a), cc(t(2.9), 1, 0)});
}

// power per quarter second, middle / sides and third of an octave (31 Hz .. 16 kHz, overlapping)
using Picture = std::vector<double>;
Picture picture(const Stereo& s, size_t start, double fs) {
    static dsp::FFT fft;
    static int n = 0;
    static std::vector<double> win, where;
    if (!n) {       // (one sample rate per process)
        for (n = 1; n < (int)(0.3 * fs);) n <<= 1;
        fft.init(n);
        for (int i = 0; i < n; ++i) win.push_back((0.5 - 0.5 * std::cos(2 * kPi * i / n)) * 4.0 / std::sqrt(6.0) / n);
        for (int k = 0; k < n / 2; ++k) where.push_back(k ? 3 * std::log2(k * fs / n / 31.5) : -9);
    }
    Picture p((size_t)(kSlices * kCells), 0.0);
    std::vector<dsp::Cf> b((size_t)n);
    for (int j = 0; j < kSlices; ++j) {
        const size_t a = start + (size_t)(0.25 * j * fs);
        for (size_t i = 0; i < (size_t)n; ++i) {
            const double l = a + i < s.L.size() ? s.L[a + i] : 0.0, r = a + i < s.R.size() ? s.R[a + i] : 0.0;
            b[i] = {(float)(0.5 * (l + r) * win[i]), (float)(0.5 * (l - r) * win[i])};
        }
        fft.forward(b.data());
        for (int k = 1; k < n / 2; ++k) {
            const int t = (int)std::floor(where[(size_t)k]);
            if (t < -1 || t >= kThirds) continue;
            const dsp::Cf u = b[(size_t)k], v = b[(size_t)(n - k)];     // two real signals in one transform
            const double pw[2] = {0.25 * (std::pow((double)u.r + v.r, 2) + std::pow((double)u.i - v.i, 2)),
                                  0.25 * (std::pow((double)u.i + v.i, 2) + std::pow((double)v.r - u.r, 2))};
            const double f = where[(size_t)k] - t;
            for (int c = 0; c < 2; ++c) {
                double* q = &p[(size_t)((j * 2 + c) * kThirds)];
                if (t >= 0) q[t] += pw[c] * (1 - f);
                if (t + 1 < kThirds) q[t + 1] += pw[c] * f;
            }
        }
    }
    return p;
}
using Takes = std::vector<Picture>;
double floorOf(std::initializer_list<const Takes*> sets) {      // 45 dB under the loudest cell, at least -80 dBFS
    double t = 0;
    for (const Takes* s : sets) for (const Picture& p : *s) t = std::max(t, *std::max_element(p.begin(), p.end()));
    return std::max(1e-8, t * 3e-5);
}
double cellDb(double p, double fl) { return 10 * std::log10(p + fl); }
struct TurnDiff { double d = 0, noise = 0, ratio = 0; int slice = 0; };     // dB rms of the worst quarter second, against its own spread
TurnDiff compareTakes(const Takes& a, const Takes& b) {
    const double fl = floorOf({&a, &b}), lim = cellDb(2 * fl, fl);
    TurnDiff r;
    for (int j = 0; j < kSlices; ++j) {
        double d = 0, v = 0;
        int used = 0;
        for (size_t i = (size_t)(j * kCells); i < (size_t)((j + 1) * kCells); ++i) {
            double m[2] = {0, 0}, var = 0;
            for (int s = 0; s < 2; ++s) {
                const Takes& t = s ? b : a;
                const double n = (double)t.size();
                double q = 0;
                for (const Picture& p : t) { const double x = cellDb(p[i], fl); m[s] += x / n; q += x * x; }
                if (t.size() > 1) var += std::max(0.0, q - n * m[s] * m[s]) / (n - 1) / n;
            }
            if (m[0] < lim && m[1] < lim) continue;
            d += (m[0] - m[1]) * (m[0] - m[1]); v += var; ++used;
        }
        const double c = std::max(used, 6), q = std::sqrt(d / c / (kTurnTol * kTurnTol + v / c));
        if (q > r.ratio) { r.ratio = q; r.slice = j; r.d = std::sqrt(d / c); r.noise = std::sqrt(v / c); }
    }
    return r;
}
// How much of the way from `old` to `want` did it go? 0 = nothing happened, 1 = all of it. Take k of each set has the same past.
double partArrived(const Takes& old, const Takes& want, const Takes& got) {
    const double fl = floorOf({&old, &want, &got});
    double a = 0, b = 0;
    for (size_t k = 0; k < got.size(); ++k)
        for (size_t i = 0; i < got[k].size(); ++i) {
            const double o = cellDb(old[k][i], fl), w = cellDb(want[k][i], fl) - o;
            a += w * (cellDb(got[k][i], fl) - o); b += w * w;
        }
    return b > 0 ? a / b : 1;
}
bool silent(const Takes& s) { return floorOf({&s}) <= 1e-8 && *std::max_element(s[0].begin(), s[0].end()) < 1e-10; }     // -100 dBFS
// true: every take sounds like the one in which nobody touched anything, and not like the one it should sound like
bool nothingArrived(const Takes& old, const Takes& want, const Takes& got) {
    for (size_t k = 0; k < got.size(); ++k) {
        const double should = compareTakes({old[k]}, {want[k]}).d;
        if (should < 0.7 || compareTakes({old[k]}, {got[k]}).d > 0.35 * should) return false;
    }
    return true;
}
// Are a and b drawn from one pot? All takes are mixed and dealt out again many times. `chance` is the share of deals that come
// out at least as far apart as a and b are; t the distance in tolerances
struct Deal { double t = 0, chance = 0, d = 0; };
Deal dealAgain(const Takes& a, const Takes& b) {
    const double fl = floorOf({&a, &b}), lim = cellDb(2 * fl, fl);
    const size_t na = a.size(), n = na + b.size(), cells = a[0].size();
    std::vector<Picture> x(a);
    x.insert(x.end(), b.begin(), b.end());
    for (Picture& p : x) for (double& v : p) v = cellDb(v, fl);
    std::vector<char> use(cells);
    double weight[kSlices], count[kSlices];
    for (size_t j = 0; j < kSlices; ++j) {
        double v = 0, c = 0;
        for (size_t i = j * kCells; i < (j + 1) * kCells; ++i) {
            double m[2] = {0, 0}, q = 0;
            for (size_t r = 0; r < n; ++r) { m[r >= na] += x[r][i] / (double)(r < na ? na : n - na); q += x[r][i] * x[r][i]; }
            use[i] = m[0] > lim || m[1] > lim;
            if (!use[i]) continue;
            v += std::max(0.0, q - (double)na * m[0] * m[0] - (double)(n - na) * m[1] * m[1]) / (double)(n - 2) * (1.0 / (double)na + 1.0 / (double)(n - na));
            ++c;
        }
        count[j] = std::max(c, 6.0);
        weight[j] = 1 / (count[j] * kTurnTol * kTurnTol + v);
    }
    std::vector<size_t> id(n);
    for (size_t r = 0; r < n; ++r) id[r] = r;
    std::mt19937 rng(1);
    Deal res;
    int deals = 0, asFar = 0;
    for (int q = 0; q < 300; ++q) {
        size_t moved = 0;
        for (size_t r = 0; r < na; ++r) moved += id[r] >= na;
        if (q == 0 || (moved && moved < na)) {
            double best = 0, bd = 0;
            for (size_t j = 0; j < kSlices; ++j) {
                double d = 0;
                for (size_t i = j * kCells; i < (j + 1) * kCells; ++i) if (use[i]) {
                    double s = 0;
                    for (size_t r = 0; r < n; ++r) s += r < na ? x[id[r]][i] / (double)na : -x[id[r]][i] / (double)(n - na);
                    d += s * s;
                }
                if (d * weight[j] > best) { best = d * weight[j]; bd = d / count[j]; }
            }
            if (q == 0) { res.t = std::sqrt(best); res.d = std::sqrt(bd); } else { ++deals; asFar += best >= res.t * res.t * (1 - 1e-9); }
        }
        for (size_t r = n - 1; r > 0; --r) std::swap(id[r], id[rng() % (r + 1)]);
    }
    res.chance = (double)asFar / std::max(1, deals);
    return res;
}

using Act = std::function<void(PluginCore*)>;
void turnLoad(PluginCore* c, const CheckOpts& o, int prog) {        // (where there is settled(), setup() only waits for the same)
    if (!o.settled) return load(c, o, prog);
    if (c->numPrograms() > 0) c->loadProgram(prog);
}
enum class Turn { Never, First, Playing, Paused };   // no change; before prepare(); while a note sounds; in a pause
enum class Practice { None, Plain, Long };
// One take: [another past] a chord, [a pause], the change, [practice], a rest, the phrase that is compared. Plain practice is the
// phrase once. Long practice starts with a stretch of its own for every take (a change of patch may throw its dice anew, and then
// the past before it is forgotten) and ends with a long rest (tails). But a rest can also hide a fault: an engine that
// falls asleep may take over there what it had missed
Picture take(const CheckOpts& o, const Act& start, const Act& change, Turn when, bool pause, int k, Practice practice) {
    static const double past[12] = {0.0, 0.737, 1.611, 2.903, 0.371, 2.239, 1.123, 2.571, 0.557, 1.931, 3.307, 0.911};
    const double fs = o.fs, t0 = onGrid(past[k], fs), turn = t0 + onGrid(pause ? 3.4 : 0.5, fs);
    const bool again = practice != Practice::None, longer = practice == Practice::Long;
    const double t1 = t0 + onGrid(!pause ? 0.9 : again ? 4.6 : 3.4, fs);        // (after a pause the practice waits, too)
    const double warm = longer ? onGrid(3.5 + 1.5 * past[(k * 5 + 3) % 12], fs) : 0;
    const double t2 = t1 + warm + (again ? onGrid(kPhrase, fs) : 0) + onGrid(longer ? kLongRest : 1.2, fs);
    const std::vector<int>& notes = o.turnNotes.empty() ? o.notes : o.turnNotes;
    std::unique_ptr<PluginCore> c(createPluginCore());
    start(c.get());
    if (when == Turn::First) change(c.get());
    c->prepare(fs, 512);
    c->reset();
    if (o.settled) o.settled(c.get());
    auto pos = [&](double t) { return (size_t)std::llround(t * fs); };
    const size_t lat = (size_t)c->latencySamples(), n = pos(t2) + lat + pos(kPhrase + 0.1), turnAt = pos(turn), t2At = pos(t2);
    Job j;
    std::vector<float> in, inR;
    if (isSynth()) {
        // What was played before is different in every take: one to three keys, short and long notes and rests. So voices start
        // afresh, throw other dice for their phases, and their drift (it may move only while they sound) is somewhere else.
        // Other keys than in the phrase: the same key again would go on with the voice it has
        std::mt19937 rng((unsigned)k + 1);
        auto shorts = [&](double from, double to) {
            for (double t = from, len = 0; t < to - 0.3; t += len + 0.1 + 0.01 * (double)(rng() % 80)) {
                const size_t first = rng() % notes.size(), keys = rng() % 2 ? notes.size() : 1 + rng() % notes.size();
                const int up = o.turnNotes.empty() ? 1 + (int)(rng() % 7) : 0;
                len = std::min(0.05 + 0.01 * (double)(rng() % 90), to - 0.2 - t);
                for (size_t m = 0; m < keys; ++m) {
                    const int key = notes[(first + m) % notes.size()] + up;
                    j.ev.push_back(noteOn((int)pos(t), key, 80));
                    j.ev.push_back(noteOff((int)pos(t + len), key));
                }
            }
        };
        shorts(0, t0);
        for (int key : notes) { j.ev.push_back(noteOn((int)pos(t0), key, 100)); j.ev.push_back(noteOff((int)pos(t0 + 0.9), key)); }
        if (longer) {       // with a release of 10 s no rest is long enough: "all sound off" ends the notes, a different number in every take
            const int hits = (k * 7 + 4) % 12;
            for (int i = 0; i < hits; ++i) {
                const double t = t1 + 0.1 * i;
                for (int key : notes) { j.ev.push_back(noteOn((int)pos(t), key, 80)); j.ev.push_back(noteOff((int)pos(t + 0.03), key)); }
                j.ev.push_back(cc((int)pos(t + 0.04), 120, 0));
            }
            shorts(t1 + 1.2, t1 + warm);
        }
        if (again) turnNotes(notes, fs, t1 + warm, j.ev);
        turnNotes(notes, fs, t2, j.ev);
    } else {
        static const std::vector<float> g = turnGuitar(fs);
        in.assign(n + g.size(), 0.f);
        for (size_t i = 0; i < pos(t0); ++i) in[i] = g[(i + pos(0.5)) % g.size()];
        std::copy(g.begin(), g.begin() + (long)pos(0.9), in.begin() + (long)pos(t0));
        for (size_t i = 0; i < pos(warm); ++i) in[pos(t1) + i] = g[(i + pos(past[k])) % g.size()];
        if (again) std::copy(g.begin(), g.end(), in.begin() + (long)pos(t1 + warm));
        std::copy(g.begin(), g.end(), in.begin() + (long)t2At);
        inR.assign(in.size(), 0.f);     // the other guitar: a little softer and 3 ms later
        for (size_t i = pos(0.003); i < in.size(); ++i) inR[i] = 0.8f * in[i - pos(0.003)];
        j.in = &in;
        j.inR = &inR;
    }
    j.block = kTurnBlock;
    j.before = [&](size_t p) {
        if (p == turnAt && (when == Turn::Playing || when == Turn::Paused)) change(c.get());
        if (p == t2At && o.settled) o.settled(c.get());
        return kTurnBlock;
    };
    j.transport = [&](size_t p) {   // the phrase always starts at the same place of the song
        Transport t;
        t.bpm = 120; t.valid = t.playing = t.barValid = true;
        t.ppq = 64 + ((double)p / fs - t2) * 2;
        t.barPpq = std::floor(t.ppq / 4) * 4;
        return t;
    };
    const Stereo s = render(c.get(), fs, n, j);
    TK_LIMIT(o, finite(s), "the output is not finite after a change");
    return picture(s, t2At + lat, fs);
}

// Takes of one sound, made when they are asked for. Index 0: without a pause, 1: with one
struct TakeSet {
    const CheckOpts& o; Act start, change; Turn when;
    Takes t[2];
    const Takes& get(bool pause, int n) {
        Takes& v = t[pause];
        while ((int)v.size() < n) v.push_back(take(o, start, change, when, pause, (int)v.size(), Practice::None));
        return v;
    }
};
struct TurnVerdict { bool ok = true; std::string text; };
// `old` the sound before, `want` opened with the new setting. The change comes while the plugin runs
TurnVerdict turnCase(const CheckOpts& o, TakeSet& old, TakeSet& want, bool pause) {
    TakeSet got{o, want.start, want.change, pause ? Turn::Paused : Turn::Playing, {}};
    char t[200];
    const TurnDiff one = compareTakes(want.get(pause, 1), got.get(pause, 1));
    if (one.ratio <= 1) { std::snprintf(t, sizeof t, "%.2f dB", one.d); return {true, t}; }
    // not the same: how much do takes differ anyway?
    const Takes &w = want.get(pause, 4), &g = got.get(pause, 4), &b = old.get(pause, 4);
    const TurnDiff four = compareTakes(w, g), effect = compareTakes(b, w);
    const double part = partArrived(b, w, g);
    if (silent(w) && !silent(g)) { std::snprintf(t, sizeof t, "STILL SOUNDS after it was turned to silence"); return {false, t}; }
    auto takes = [&](const TakeSet& x, int from, int n, Practice pr) {
        Takes v;
        for (int k = from; k < from + n; ++k) v.push_back(take(o, x.start, x.change, x.when, pause, k, pr));
        return v;
    };
    if (nothingArrived(b, w, g)) {      // or is that only the tail of the chord before? Then it is gone after the phrase
        if (nothingArrived(takes(old, 0, 4, Practice::Plain), takes(want, 0, 4, Practice::Plain), takes(got, 0, 4, Practice::Plain))) {
            std::snprintf(t, sizeof t, "NOTHING ARRIVES: it should change the sound by %.1f dB", effect.d);
            return {false, t};
        }
    } else if (four.d * four.d <= kTurnTol * kTurnTol + 7.5 * four.noise * four.noise && (part > 0.5 || effect.ratio < 2)) {
        std::snprintf(t, sizeof t, "%.2f dB, by itself %.2f", four.d, four.noise);
        return {true, t};
    }
    // Long tails ring on, and some plugins learn while you play: once more after long practice, with more takes. What looks like
    // a fault has to show again in six other takes
    Deal d;
    for (int k = 0; k < 12; k += 6) {
        d = dealAgain(takes(want, k, 6, Practice::Long), takes(got, k, 6, Practice::Long));
        if (d.t < 1 || d.chance > 0.01) break;
    }
    std::snprintf(t, sizeof t, "%.2f dB (by itself %.2f, part %.2f), after more playing %.2f dB, %.2f x the tolerance, chance %.1f %%", four.d, four.noise, part, d.d,
                  d.t, 100 * d.chance);
    return {d.t < 1 || d.chance > 0.01, t};
}

void turnReport(const CheckOpts& o, TurnResult& res, const std::string& what, bool pause, const TurnVerdict& v) {
    ++res.cases;
    res.bad += !v.ok;
    std::printf("  %-58s %-9s %s%s\n", what.c_str(), pause ? "in a rest" : "playing", v.text.c_str(), v.ok ? "" : "  <--");
    TK_LIMIT(o, v.ok, "%s, changed %s: not the sound a project opens with (%s)", what.c_str(), pause ? "in a rest" : "while it plays", v.text.c_str());
}
}

TurnResult turnWhilePlaying(const CheckOpts& o) {
    TurnResult res;
    std::unique_ptr<PluginCore> info(createPluginCore());
    std::vector<int> progs = somePrograms(o, 6);
    const int np = info->numParams();
    const Act nothing = [](PluginCore*) {};
    for (int k = 0; k < np; ++k) {
        if (!mine(k) || has(o.skipTurn, k)) continue;
        const int steps = info->info(k).stepCount;
        std::vector<float> vals = {0.f, 1.f, 0.5f};
        if (steps > 0) {
            const int m = steps <= 12 ? steps : 2;      // (a preset selector: presetWhilePlaying() goes through the patches)
            vals.clear();
            for (int i = 0; i <= m; ++i) vals.push_back((float)std::lround((double)i * steps / m) / (float)steps);
        }
        auto startWith = [&](int p) -> Act { return [&o, p, k](PluginCore* c) { turnLoad(c, o, p); if (o.turnSetup) o.turnSetup(c, k); }; };
        auto setTo = [k](float v) -> Act { return [k, v](PluginCore* c) { c->setParam(k, v); }; };
        // the first program in which the knob does something
        int best = progs[0];
        double effect = -1;
        for (int p : progs) {
            TakeSet a{o, startWith(p), setTo(0), Turn::First, {}}, b{o, startWith(p), setTo(1), Turn::First, {}};
            double e = compareTakes(a.get(false, 1), b.get(false, 1)).d;
            if (steps > 1) { TakeSet m{o, startWith(p), setTo(vals[1]), Turn::First, {}}; e = std::max(e, compareTakes(a.get(false, 1), m.get(false, 1)).d); }
            if (e > effect) { effect = e; best = p; }
            if (e >= 3 && !o.full) break;
        }
        res.untested += effect < 1;
        TK_LIMIT(o, effect >= 1, "%s changes nothing in this test (%.2f dB): give it notes or settings it works with, or a reason (skipTurn)", info->info(k).name, effect);
        for (int p : o.full ? progs : std::vector<int>{best}) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            startWith(p)(c.get());
            const float was = c->param(k);
            TakeSet old{o, startWith(p), nothing, Turn::Never, {}};
            float far = was;
            int i = 0;
            auto name = [&](float a, float b) {
                char x[64], y[64], t[240];
                info->hostText(k, a, x, sizeof x); info->hostText(k, b, y, sizeof y);
                std::snprintf(t, sizeof t, "%s, %s %s -> %s", progName(c.get(), p).c_str(), info->info(k).name, x, y);
                return std::string(t);
            };
            for (float v : vals) {
                if (std::fabs(v - was) < 0.02f) continue;
                if (std::fabs(v - was) > std::fabs(far - was)) far = v;
                TakeSet want{o, startWith(p), setTo(v), Turn::First, {}};
                const bool ends = steps == 1 || (steps == 0 && v != 0.5f);     // both ways: playing and in a rest
                for (int way = 0; way < 2; ++way) if (ends || o.full || way == i % 2) turnReport(o, res, name(was, v), way, turnCase(o, old, want, way));
                ++i;
            }
            // and back
            const Act there = [&, p, k, far](PluginCore* q) { startWith(p)(q); q->setParam(k, far); };
            TakeSet old2{o, there, nothing, Turn::Never, {}}, want{o, there, setTo(was), Turn::First, {}};
            for (int way = 0; way < 2; ++way) if (o.full || steps == 1 || way == i % 2) turnReport(o, res, name(far, was), way, turnCase(o, old2, want, way));
        }
    }
    return res;
}

namespace {
std::vector<int> turnPrograms(const CheckOpts& o) { return o.full ? allPrograms(o) : somePrograms(o, 16); }
int turnStates(const CheckOpts& o) { return o.full ? (int)turnPrograms(o).size() : 6; }
}
TurnResult presetWhilePlaying(const CheckOpts& o) {
    TurnResult res;
    const auto progs = turnPrograms(o);
    const int np = (int)progs.size(), all = numPrograms(), states = turnStates(o);
    // every knob somewhere, but not the patch selectors (longer lists than any other) and what the check leaves alone
    auto shake = [&](PluginCore* c, unsigned seed) {
        std::mt19937 rng(seed);
        for (int k = 0; k < c->numParams(); ++k) {
            const float v = (float)(rng() % 1001) / 1000.f;
            if (c->info(k).stepCount <= 24 && !has(o.skipTurn, k)) c->setParam(k, v);
        }
    };
    std::unique_ptr<PluginCore> info(createPluginCore());
    for (int q = 0; q < np + states; ++q) {
        if (!mine(q)) continue;
        const bool state = q >= np;
        const int p = progs[(size_t)(state ? (q - np) * np / states : q)], prev = (p + all - 1) % all;
        std::vector<uint8_t> st;
        if (state) { std::unique_ptr<PluginCore> c(createPluginCore()); turnLoad(c.get(), o, p); shake(c.get(), 900u + (unsigned)p); st = c->saveState(); }
        const Act start = [&](PluginCore* c) { turnLoad(c, o, prev); shake(c, 100u + (unsigned)p); };
        const Act change = [&](PluginCore* c) { if (state) c->loadState(st.data(), st.size()); else turnLoad(c, o, p); };
        TakeSet old{o, start, [](PluginCore*) {}, Turn::Never, {}}, want{o, start, change, Turn::First, {}};
        for (int way = 0; way < 2; ++way) if (o.full || way == q % 2)
            turnReport(o, res, (state ? "project: " : "preset: ") + progName(info.get(), p), way, turnCase(o, old, want, way));
    }
    return res;
}

// ---------------------------------------------------------------- loudness
LoudnessResult bypassLoudness(const CheckOpts& o) {
    LoudnessResult res;
    const auto progs = allPrograms(o);
    const double fs = o.fs, secs = isSynth() ? 3.5 : 5.0;
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        auto c = make(o, fs, 512, progs[q]);
        const std::string pn = progName(c.get(), progs[q]);
        const Stereo s = play(c.get(), o, fs, secs);
        double v;
        if (isSynth()) {
            v = lufsMomentaryMax(s.L, s.R, fs);
            std::printf("  loudness %-14s %6.1f LUFS (momentary max), peak %.1f dBFS\n", pn.c_str(), v, dB(peak(s)));
        } else {
            const auto in = guitar(fs, s.L.size());
            v = lufs(s.L, s.R, fs, (size_t)fs) - lufs(in, in, fs, (size_t)fs);
            std::printf("  loudness %-14s %+5.1f dB K-weighted against the input, peak %.1f dBFS%s\n", pn.c_str(), v, dB(peak(s)), std::fabs(v) > o.lim.loudnessDb ? "  <--" : "");
            TK_LIMIT(o, std::fabs(v) <= o.lim.loudnessDb, "%s is %+.1f dB against bypass (K-weighted, limit %.0f)", pn.c_str(), v, o.lim.loudnessDb);
        }
        res.db.push_back(v);
        res.lo = std::min(res.lo, v); res.hi = std::max(res.hi, v);
    }
    if (isSynth() && !o.report) tallySpread("patch loudness (LUFS)", res.lo, res.hi, o.lim.patchSpreadDb);
    return res;
}

// ---------------------------------------------------------------- aliasing
namespace { const double kAliasHz[4] = {1244.5, 2489.0, 4978.0, 7458.6}; }
AliasResult aliasReport(const CheckOpts& o) {
    AliasResult res;
    const double fs = o.fs;
    const int N = 65536;
    const auto progs = somePrograms(o, 4);
    for (int k = 0; k < 4; ++k) {
        if (!mine(k)) continue;
        for (int p : progs) {
            auto c = make(o, fs, 512, p);
            const size_t n = (size_t)(0.4 * fs) + (size_t)c->latencySamples() + (size_t)N;
            double f0 = kAliasHz[k];
            Job j;
            std::vector<float> in;
            if (isSynth()) {
                const int note = 84 + 6 * k;
                f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);
                j.ev = {noteOn(0, note, 100)};
            } else { in = sine(fs, n, f0, 0.5 * kAliasHz[0] / f0); j.in = &in; }   // -6 dB per octave, like real programme
            const Stereo s = render(c.get(), fs, n, j);
            const auto P = powerSpectrum(s.L, n - (size_t)N, N);
            double total = 0, inh = 0;
            const double bin = fs / N;
            // everything that is not near a harmonic (instruments: of f0 / 2, for sub-octaves; wider for detuning)
            const double g = isSynth() ? f0 / 2 : f0;
            for (int i = (int)(20 / bin); i < N / 2; ++i) {
                const double f = i * bin, d = std::fabs(f - g * std::round(f / g));
                total += P[(size_t)i];
                if (d > std::max(30.0, (isSynth() ? 0.01 : 0.003) * f)) inh += P[(size_t)i];
            }
            // the places where harmonics above fs / 2 come back down; the noise floor around each is taken off
            double ali = 0;
            for (int h = 2; h <= 60; ++h) {
                double f = std::fmod(h * f0, fs);
                if (h * f0 < fs / 2) continue;
                if (f > fs / 2) f = fs - f;
                if (f < 40 || std::fabs(f - f0 * std::round(f / f0)) < 12 * bin) continue;
                const int b = (int)std::lround(f / bin);
                double e = 0;
                std::vector<double> nb;
                for (int i = -4; i <= 4; ++i) if (b + i > 0 && b + i < N / 2) e += P[(size_t)(b + i)];
                for (int i = 8; i <= 30; ++i) { if (b + i < N / 2) nb.push_back(P[(size_t)(b + i)]); if (b - i > 0) nb.push_back(P[(size_t)(b - i)]); }
                std::nth_element(nb.begin(), nb.begin() + (long)nb.size() / 2, nb.end());
                ali += std::max(0.0, e - 9 * 1.44 * nb[nb.size() / 2]);   // (mean of a chi-square floor = 1.44 x its median)
            }
            const double aDb = 10 * std::log10(ali / (total + 1e-30) + 1e-16), iDb = 10 * std::log10(inh / (total + 1e-30) + 1e-16);
            const bool silent = total < 1e-3;
            if (silent) { std::printf("  alias %-14s %.0f Hz: silent\n", progName(c.get(), p).c_str(), f0); continue; }
            TK_LIMIT(o, finite(s), "%s: output not finite on a high note", progName(c.get(), p).c_str());
            if (isSynth()) std::printf("  alias %-14s %.0f Hz: inharmonic %.1f dBc, at fold-back frequencies %.1f dBc (report only)\n", progName(c.get(), p).c_str(), f0, iDb, aDb);
            else std::printf("  alias %-14s %.0f Hz: folded harmonics %.1f dBc (all inharmonic incl. noise and modulation %.1f dBc)%s\n", progName(c.get(), p).c_str(), f0, aDb, iDb,
                             aDb > o.lim.aliasDbc ? "  <--" : "");
            if (aDb > res.worstDbc) { res.worstDbc = aDb; res.atHz = f0; }
            res.worstInharmonicDbc = std::max(res.worstInharmonicDbc, iDb);
            if (!isSynth()) TK_LIMIT(o, aDb <= o.lim.aliasDbc, "%s aliases on a %.0f Hz sine: %.1f dBc (limit %.0f)", progName(c.get(), p).c_str(), f0, aDb, o.lim.aliasDbc);
        }
    }
    return res;
}

// ---------------------------------------------------------------- DC and stereo
DcResult dcOffset(const CheckOpts& o) {
    DcResult res;
    const double fs = o.fs;
    const auto progs = allPrograms(o);
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        auto c = make(o, fs, 512, progs[q]);
        const size_t n = (size_t)(3.0 * fs), a = (size_t)(1.0 * fs);
        Job j;
        std::vector<float> in;
        if (isSynth()) j.ev = held(o, fs, 0, 0); else { in = sine(fs, n, 110.0, 0.5); j.in = &in; }
        const Stereo s = render(c.get(), fs, n, j);
        double dc = 0;
        for (const auto* x : {&s.L, &s.R}) {
            double sum = 0, w = 0;
            for (size_t i = a; i < n; ++i) { const double h = 0.5 - 0.5 * std::cos(2 * kPi * (double)(i - a) / (double)(n - a)); sum += h * (*x)[i]; w += h; }
            dc = std::max(dc, std::fabs(sum / w));
        }
        const std::string pn = progName(c.get(), progs[q]);
        if (dB(dc) > res.worstDbfs) { res.worstDbfs = dB(dc); res.program = progs[q]; }
        if (dB(dc) > o.lim.dcDbfs) std::printf("  dc %-14s %.1f dBFS  <--\n", pn.c_str(), dB(dc));
        TK_LIMIT(o, dB(dc) <= o.lim.dcDbfs, "%s: DC offset %.1f dBFS", pn.c_str(), dB(dc));
    }
    std::printf("  dc: worst %.1f dBFS (program %d)\n", res.worstDbfs, res.program + 1);
    return res;
}

StereoResult stereoCheck(const CheckOpts& o) {
    StereoResult res;
    const double fs = o.fs;
    const auto progs = allPrograms(o);
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        auto c = make(o, fs, 512, progs[q]);
        const double held1 = 3.0;      // one chord, then (instruments) eight short ones
        Stereo s;
        if (isSynth()) {
            Job j;
            j.ev = held(o, fs, 0, held1);
            // moving ones: the same chord again interferes with what still rings of it, more on one side than on the other
            static const int kMove[] = {0, -4, 3, -2, 5, -7, 1, -5};
            double t = held1;
            for (int m : kMove) {
                for (MidiEvent e : held(o, fs, t, t + 0.4)) { e.data1 = (uint8_t)std::max(0, std::min(127, e.data1 + m)); j.ev.push_back(e); }
                t += 0.5;
            }
            s = render(c.get(), fs, (size_t)(t * fs), j);
        } else s = play(c.get(), o, fs, held1);
        const size_t a = (size_t)(0.3 * fs), one = (size_t)(held1 * fs), n = s.L.size();
        double ll = 0, rr = 0, lr = 0;
        auto add = [&](size_t i0, size_t i1) { for (size_t i = i0; i < i1; ++i) { ll += (double)s.L[i] * s.L[i]; rr += (double)s.R[i] * s.R[i]; lr += (double)s.L[i] * s.R[i]; } };
        auto balance = [&] { return 10 * std::log10((ll + 1e-20) / (rr + 1e-20)); };
        add(a, one);
        const double corr = lr / std::sqrt(ll * rr + 1e-30);
        const double loss = 10 * std::log10((0.25 * (ll + rr + 2 * lr) + 1e-20) / (0.5 * (ll + rr) + 1e-20)), bal1 = balance();
        add(one, n);
        const double bal = balance();
        const std::string pn = progName(c.get(), progs[q]);
        const double limit = isSynth() ? o.lim.phraseBalanceDb : o.lim.balanceDb, limit1 = isSynth() ? o.lim.chordBalanceDb : o.lim.balanceDb;
        const bool ok = loss >= o.lim.monoLossDb && std::fabs(bal) <= limit && std::fabs(bal1) <= limit1;
        std::printf("  stereo %-14s correlation %+.2f, mono fold-down %+.1f dB, L-R balance %+.1f dB (one chord %+.1f)%s\n", pn.c_str(), corr, loss, bal, bal1, ok ? "" : "  <--");
        res.worstCorrelation = std::min(res.worstCorrelation, corr);
        res.worstMonoLossDb = std::min(res.worstMonoLossDb, loss);
        if (std::fabs(bal) > std::fabs(res.worstBalanceDb)) res.worstBalanceDb = bal;
        TK_LIMIT(o, ok, "%s (%s): mono fold-down %+.1f dB (limit %.1f), balance %+.1f dB (limit %.0f), after one chord %+.1f dB (limit %.0f)", pn.c_str(), kindOf(),
                 loss, o.lim.monoLossDb, bal, limit, bal1, limit1);
    }
    return res;
}

// ---------------------------------------------------------------- allocations
AllocResult processAllocates(const CheckOpts& o) {
    AllocResult res;
    const double fs = o.fs;
    std::unique_ptr<PluginCore> c(createPluginCore());
    c->prepare(fs, 1024);
    std::mt19937 rng(17);
    std::vector<float> l(1024), r(1024);
    const auto g = guitar(fs, (size_t)(2 * fs));
    size_t pos = 0;
    double ppq = 0;
    std::string where;
    for (int b = 0; b < 1200; ++b) {
        std::vector<MidiEvent> ev;
        const int n = b % 5 == 0 ? 1024 : 1 + (int)(rng() % 512);
        if (b % 40 == 20 && c->numPrograms() > 0) load(c.get(), o, (b / 40) % c->numPrograms());
        if (b % 3 == 0) c->setParam((int)(rng() % (unsigned)c->numParams()), (float)(rng() % 1001) / 1000.f);
        if (b % 200 == 150) c->setOffline(!c->offline());
        if (isSynth()) {
            if (b % 4 == 0) for (int k = 0; k < 6; ++k) ev.push_back((rng() & 1) ? noteOn((int)(rng() % (unsigned)n), 30 + (int)(rng() % 60)) : noteOff((int)(rng() % (unsigned)n), 30 + (int)(rng() % 60)));
            if (b % 9 == 0) ev.push_back(cc(0, (rng() & 1) ? 1 : 64, (int)(rng() % 128)));
            if (b % 11 == 0) ev.push_back(pitchBend(0, (float)(rng() % 2001) / 1000.f - 1.f));
            std::stable_sort(ev.begin(), ev.end(), [](const MidiEvent& x, const MidiEvent& y) { return x.offset < y.offset; });
        }
        for (int i = 0; i < n; ++i) { l[(size_t)i] = r[(size_t)i] = isSynth() ? 0.f : g[pos]; pos = (pos + 1) % g.size(); }
        Transport t; t.valid = t.playing = true; t.bpm = 90 + (b / 100) * 10; t.ppq = ppq; ppq += n / fs * t.bpm / 60;
        c->setTransport(t);
        c->setMidi(ev.data(), (int)ev.size());
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        AllocGuard guard;
        c->process(ins, outs, n);
        if (guard.count() > 0) {
            if (!res.allocations) { res.firstSize = guard.firstSize(); where = "block " + std::to_string(b) + ", program " + std::to_string(c->currentProgram() + 1); }
            res.allocations += guard.count();
        }
        c->setMidi(nullptr, 0);
    }
    std::printf("  allocations in process(): %lld%s%s\n", res.allocations, where.empty() ? "" : ", first in ", where.c_str());
    TK_LIMIT(o, res.allocations == 0, "process() allocates: %lld calls of operator new / delete, first one %d bytes in %s", res.allocations, (int)res.firstSize, where.c_str());
    return res;
}

// ---------------------------------------------------------------- tail, idle CPU
TailResult tailDecays(const CheckOpts& o) {
    TailResult res;
    const double fs = o.fs;
    const auto progs = somePrograms(o, 8);
    for (size_t q = 0; q < progs.size(); ++q) {
        if (!mine((int)q)) continue;
        auto c = make(o, fs, 512, progs[q]);
        const std::string pn = progName(c.get(), progs[q]);
        const int blk = 480, perWin = (int)(0.25 * fs / blk);
        std::vector<float> l((size_t)blk), r((size_t)blk);
        const auto g = guitar(fs, (size_t)(3 * fs));
        size_t pos = 0;
        double ppq = 0;
        auto window = [&](bool playing, bool first, bool last, double& pk) {   // 0.25 s; returns CPU seconds
            double cpu = 0;
            pk = 0;
            for (int b = 0; b < perWin; ++b) {
                std::vector<MidiEvent> ev;
                if (isSynth() && ((first && b == 0) || (last && b == perWin - 1))) for (int n : o.notes) ev.push_back(first ? noteOn(0, n) : noteOff(0, n));
                for (int i = 0; i < blk; ++i) l[(size_t)i] = r[(size_t)i] = playing && !isSynth() ? g[pos++ % g.size()] : 0.f;
                Transport t; t.valid = t.playing = true; t.bpm = 120; t.ppq = ppq; ppq += blk / fs * 2;
                c->setTransport(t);
                c->setMidi(ev.data(), (int)ev.size());
                const float* ins[2] = {l.data(), r.data()};
                float* outs[2] = {l.data(), r.data()};
                CpuTimer ct;
                c->process(ins, outs, blk);
                cpu += ct.seconds();
                c->setMidi(nullptr, 0);
                pk = std::max(pk, std::max(peakAbs(l), peakAbs(r)));
            }
            return cpu;
        };
        double pk = 0;
        std::vector<double> loud, tail;
        for (int w = 0; w < 10; ++w) loud.push_back(window(true, w == 0, w == 9, pk));
        // on to 40 s of silence even when it is quiet long before: a 1 s decay takes over 10 s to reach denormals
        const int maxW = (int)(o.lim.tailSeconds / 0.25), allW = std::max(maxW, 160);
        double lastLoud = 0, endDb = -300;
        for (int w = 0; w < allW; ++w) {
            tail.push_back(window(false, false, false, pk));
            if (w < maxW) endDb = dB(pk);
            if (dB(pk) > o.lim.tailDbfs) lastLoud = (w + 1) * 0.25;
        }
        std::sort(loud.begin(), loud.end());
        double spike = 0;   // the third highest of 5 neighbours: a pre-empted window is not a spike
        for (size_t i = 0; i + 5 <= tail.size(); ++i) {
            std::vector<double> v(tail.begin() + (long)i, tail.begin() + (long)i + 5);
            std::nth_element(v.begin(), v.begin() + 2, v.end());
            spike = std::max(spike, v[2]);
        }
        const double ratio = spike / std::max(loud[loud.size() / 2], 1e-9), pct = spike / 0.25 * 100;
        const bool decays = endDb <= o.lim.tailDbfs, cpuOk = ratio <= o.lim.tailCpuRatio || pct < 1.0;
        std::printf("  tail %-14s below %.0f dBFS after %.2f s%s, CPU in the tail %.2fx playing%s\n", pn.c_str(), o.lim.tailDbfs, lastLoud,
                    decays ? "" : (" (NOT: " + std::to_string((int)std::lround(endDb)) + " dBFS)").c_str(), ratio, decays && cpuOk ? "" : "  <--");
        res.worstSeconds = std::max(res.worstSeconds, lastLoud);
        res.worstEndDbfs = std::max(res.worstEndDbfs, endDb);
        res.worstCpuRatio = std::max(res.worstCpuRatio, ratio);
        TK_LIMIT(o, decays, "%s: still %.1f dBFS %.0f s after the input stopped", pn.c_str(), endDb, o.lim.tailSeconds);
        TK_LIMIT(o, cpuOk, "%s: CPU in the tail is %.1fx the CPU while playing (denormals?)", pn.c_str(), ratio);
    }
    return res;
}

IdleResult idleCpu(const CheckOpts& o) {
    IdleResult res;
    for (int p : somePrograms(o, 3)) {
        auto c = make(o, o.fs, 256, p);
        const double busy = bench(c.get(), o.fs, isSynth() ? o.notes : std::vector<int>{}, 256, 5, 0.3);
        std::vector<MidiEvent> off = {cc(0, 64, 0), cc(0, 123, 0)};
        std::vector<float> l(256), r(256);
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        auto silent = [&](double secs, bool first) {
            for (int b = 0; b < (int)(secs * o.fs / 256); ++b) {
                std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f);
                if (first && b == 0 && isSynth()) c->setMidi(off.data(), 2);
                c->process(ins, outs, 256);
                c->setMidi(nullptr, 0);
            }
        };
        silent(20.0, true);
        double best = 1e9;
        for (int k = 0; k < 5; ++k) { CpuTimer t; silent(0.5, false); best = std::min(best, t.seconds() / 0.5 * 100); }
        std::printf("  idle CPU %-14s %.3f %% of one core (playing %.2f %%)\n", progName(c.get(), p).c_str(), best, busy);
        res.worstPercent = std::max(res.worstPercent, best);
        res.playingPercent = std::max(res.playingPercent, busy);
        TK_LIMIT(o, best <= o.lim.idleCpuPercent, "%s: %.2f %% CPU with silent input (limit %.1f)", progName(c.get(), p).c_str(), best, o.lim.idleCpuPercent);
    }
    return res;
}

// ---------------------------------------------------------------- threads
RaceResult threadRace(const CheckOpts& o) {
    RaceResult res;
    const double fs = o.fs;
    std::unique_ptr<PluginCore> c(createPluginCore());
    c->prepare(fs, 256);
    c->reset();
    std::atomic<bool> stop{false};
    std::atomic<long long> edits{0};
    // what hosts do from their GUI thread while audio runs: automation, program and state changes, our editor's frames
    std::thread gui([&] {
        std::mt19937 rng(3);
        std::unique_ptr<gui::Editor> ed(c->createEditor());
        for (long long k = 0; !stop.load(std::memory_order_relaxed); ++k) {
            for (int q = 0; q < 6; ++q) c->setParam((int)(rng() % (unsigned)c->numParams()), (float)(rng() % 1001) / 1000.f);
            if (k % 7 == 0 && c->numPrograms() > 0) c->loadProgram((int)(rng() % (unsigned)c->numPrograms()));
            if (k % 11 == 0) { const auto st = c->saveState(); c->loadState(st.data(), st.size()); }
            char t[64];
            c->displayText((int)(rng() % (unsigned)c->numParams()), t, sizeof t);
            if (ed && k % 3 == 0) { ed->simulateHover((int)(rng() % 400), (int)(rng() % 270)); ed->renderFrame(); }
            edits.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });
    std::mt19937 rng(4);
    std::vector<float> l(256), r(256);
    const auto g = guitar(fs, (size_t)(2 * fs));
    size_t pos = 0;
    const auto t0 = std::chrono::steady_clock::now();
    double ppq = 0;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 2.5 && res.blocks < 60000) {
        std::vector<MidiEvent> ev;
        if (isSynth() && res.blocks % 20 == 0) for (int k = 0; k < 3; ++k) ev.push_back((rng() & 1) ? noteOn(0, 30 + (int)(rng() % 60)) : noteOff(0, 30 + (int)(rng() % 60)));
        for (int i = 0; i < 256; ++i) { l[(size_t)i] = r[(size_t)i] = isSynth() ? 0.f : g[pos]; pos = (pos + 1) % g.size(); }
        Transport t; t.valid = t.playing = true; t.bpm = 120; t.ppq = ppq; ppq += 256 / fs * 2;
        c->setTransport(t);
        c->setMidi(ev.data(), (int)ev.size());
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        c->process(ins, outs, 256);
        c->setMidi(nullptr, 0);
        res.finite = res.finite && allFinite(l) && allFinite(r);
        res.peak = std::max(res.peak, std::max(peakAbs(l), peakAbs(r)));
        ++res.blocks;
    }
    stop = true;
    gui.join();
    res.edits = edits.load();
    std::printf("  threads: %lld blocks against %lld rounds of edits, finite %s, peak %.1f dBFS\n", res.blocks, res.edits, res.finite ? "yes" : "NO", dB(res.peak));
    TK_LIMIT(o, res.finite && dB(res.peak) < o.lim.racePeakDbfs, "edits from another thread break the output (finite %d, peak %.1f dBFS)", (int)res.finite, dB(res.peak));
    TK_LIMIT(o, res.edits > 20 && res.blocks > 50, "the race test hardly ran (%lld edits, %lld blocks)", res.edits, res.blocks);
    return res;
}

// ---------------------------------------------------------------- all of them
void commonChecks(const CheckOpts& o) {
    std::unique_ptr<PluginCore> info(createPluginCore());
    const int params = info->numParams(), all = (int)allPrograms(o).size();
    auto on = [&](const char* name, int items, int flags = Normal) {
        const std::string key = "," + o.skip + ",";
        if (key.find(std::string(",") + name + ",") != std::string::npos) return false;
        return section((std::string("common.") + name).c_str(), items, flags);
    };
    if (on("hostile", hostileCases())) hostileInput(o);
    if (on("blocks", (int)somePrograms(o, 6).size())) blockInvariance(o);
    if (on("rates", (int)somePrograms(o, 4).size())) rateSweep(o);
    if (on("zipper", params)) automationZipper(o);
    if (numPrograms() > 1 && on("switch", all)) presetSwitchClick(o);
    if (on("turn", params)) turnWhilePlaying(o);
    if (numPrograms() > 1 && on("turnpreset", (int)turnPrograms(o).size() + turnStates(o))) presetWhilePlaying(o);
    if (on("loudness", all)) bypassLoudness(o);
    if (on("alias", 4)) aliasReport(o);
    if (on("dc", all)) dcOffset(o);
    if (on("stereo", all)) stereoCheck(o);
    if (on("alloc", 1)) processAllocates(o);
    if (on("tail", (int)somePrograms(o, 8).size())) tailDecays(o);
    if (on("threads", 1)) threadRace(o);
    if (on("idle", 1, Exclusive)) idleCpu(o);
}

} // namespace tk
