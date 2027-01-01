// Octopussy DSP + GUI tests (links the core directly).
// usage: Octopussy_test [shot.bmp] [--list] [--only a,b] [--shard i/n]   (scripts/test.py runs the sections in parallel)
//   main()          engine, detector, latency, state, screenshots
//   compatTests()   v1.0 and v1.1 sessions: values, views, automation, VST2 restore
//   punchTests()    PUNCH range and clicks
//   v12Tests()      one regression test per bug fixed in v1.2, and the v1.2 parameters and presets
//   dropTests()     DROP (sound, changes, panel) and the attack of short hits
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include "testkit.h"
#include "checks.h"
#include "octopussy_dsp.h"
#include "octopussy_params.h"
#include "gui/pixel_gui.h"

octo::Octopussy* octopussyEngine(PluginCore* c);
void octopussySyncViews(PluginCore* c);
void octopussyGuiFrame(PluginCore* c);
int octopussyHiddenCustom(const PluginCore* c, char* buf, size_t n);
void compatTests();
void punchTests();
void v12Tests();
void dropTests();

using namespace octo;

namespace {
const double PI = 3.14159265358979;

// guitar-ish note: harmonics with 1/n rolloff and a pluck decay
void addNote(std::vector<float>& x, double fs, double f0, size_t start, size_t len, double amp, bool palmMute = false) {
    const double decay = palmMute ? 25.0 : 1.2;
    for (size_t i = 0; i < len && start + i < x.size(); ++i) {
        const double t = i / fs;
        double v = 0;
        for (int h = 1; h <= 12; ++h) v += std::sin(2 * PI * f0 * h * t + 0.3 * h) / h;
        const double atk = std::min(1.0, t / 0.002);
        x[start + i] += (float)(amp * 0.45 * v * atk * std::exp(-decay * t));
    }
}

// chord hit with per-harmonic decay and a short release (realistic chug envelope)
void addHit(std::vector<float>& x, double fs, double f0, size_t start, size_t len, double amp, double dec) {
    double ph[24] = {};
    for (size_t i = 0; i < len && start + i < x.size(); ++i) {
        const double t = i / fs;
        double v = 0;
        for (int h = 1; h <= 20; ++h) {
            ph[h] += 2 * PI * f0 * h / fs;
            v += std::sin(ph[h] + 0.37 * h * h) / h * std::exp(-dec * (1 + 0.24 * h) * t);
        }
        double y = amp * 0.45 * v * std::min(1.0, t / 0.0015);
        const double rem = (double)(len - i) / fs;
        if (rem < 0.006) y *= rem / 0.006;
        x[start + i] += (float)y;
    }
}

typedef std::vector<std::pair<size_t, std::pair<int, float>>> Events;

// run with parameter changes applied at fixed sample positions, any block size
std::vector<float> runAuto(PluginCore* core, const std::vector<float>& x, int block, const Events& ev) {
    std::vector<float> l(x.size()), r(x.size()), y(x.size());
    size_t e = 0;
    for (size_t p = 0; p < x.size();) {
        while (e < ev.size() && ev[e].first <= p) { core->setParam(ev[e].second.first, ev[e].second.second); ++e; }
        size_t n = std::min((size_t)block, x.size() - p);
        if (e < ev.size()) n = std::min(n, ev[e].first - p);
        for (size_t i = 0; i < n; ++i) l[i] = r[i] = x[p + i];
        const float* ins[2] = {l.data(), r.data()};
        float* outs[2] = {l.data(), r.data()};
        core->process(ins, outs, (int)n);
        std::memcpy(&y[p], l.data(), n * sizeof(float));
        p += n;
    }
    return y;
}

// Preset load as a host/GUI does it: the next audio block (or editor frame) runs before further edits, which
// is when the core lines up the panel views with the raw params (octopussySyncViews).
void loadPreset(PluginCore* c, int p) {
    c->loadProgram(p);
    octopussySyncViews(c);
}

void configure(PluginCore* c, float dry, float o1, float o2, int quality) {
    loadPreset(c, 0);
    c->setParam(pDry, dry);
    c->setParam(pOct1, o1);
    c->setParam(pOct2, o2);
    c->setParam(pQuality, quality * 0.5f);
    c->setParam(pGate, 0.f); // gate off for measurement
}
} // namespace

int main(int argc, char** argv) {
    tk::init(argc, argv);
    const char* shot = "Octopussy_gui.bmp";
    for (int a = 1; a < argc; ++a) {
        if (!std::strcmp(argv[a], "--only") || !std::strcmp(argv[a], "--shard")) ++a; // handled by tk::init
        else if (argv[a][0] != '-') shot = argv[a];
    }
    std::unique_ptr<PluginCore> core(createPluginCore());
    octo::Octopussy* eng = octopussyEngine(core.get());
    if (tk::section("identity")) {
        TK_CHECK(core->numParams() == 18, "param count changed (persistent IDs!)");
        // v1.0 parameters keep their index, default (except Quality: HQ for new inserts) and step count
        static const char* const names[10] = {"Dry", "Oct -1", "Oct -2", "Tone", "Formant", "Attack", "Glide",
                                              "Gate (old)", "Quality", "Output"};
        static const float defs[10] = {0.f, 1.f, 0.f, 1.f, 0.6f, 0.3f, 0.1f, 1.f / 3.f, 1.f, 0.5f};
        for (int i = 0; i < 10; ++i) {
            TK_CHECK(std::strcmp(core->info(i).name, names[i]) == 0, "param %d renamed to '%s'", i, core->info(i).name);
            TK_CHECK(std::fabs(core->info(i).defaultValue - defs[i]) < 1e-6f, "param %d default changed", i);
            TK_CHECK(core->info(i).stepCount == (i == pQuality ? 2 : 0), "param %d step count changed", i);
        }
        static const char* const later[8] = {"Punch", "Gate", "Legato", "HQ", "Grit", "Low Cut", "Stereo", "Drop"};
        static const float laterDef[8] = {0.4f, 0.085f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};
        for (int i = 10; i < kNumParams; ++i) {
            TK_CHECK(std::strcmp(core->info(i).name, later[i - 10]) == 0, "param %d renamed to '%s'", i, core->info(i).name);
            TK_CHECK(std::fabs(core->info(i).defaultValue - laterDef[i - 10]) < 1e-6f, "param %d default changed", i);
        }
        TK_CHECK(core->info(pStereo).stepCount == 1, "STEREO must be an on/off param");
        TK_CHECK(core->info(pDrop).stepCount == 11, "DROP must have 12 steps");
        TK_CHECK(core->info(pLegato).stepCount == 1 && core->info(pHq).stepCount == 1, "LEGATO / HQ must be on/off params");
        const PluginDescriptor& d = pluginDescriptor();
        TK_CHECK(std::strcmp(d.name, "Octopussy") == 0 && d.vst2Id == (('O' << 24) | ('c' << 16) | ('t' << 8) | 'P') &&
                     d.vst3Uid[0] == 0x46E80FDD && d.vst3Uid[1] == 0x45454729 && d.vst3Uid[2] == 0xB06E1D04 &&
                     d.vst3Uid[3] == 0xA6EEF706, "plugin identity changed");
        TK_CHECK(std::strcmp(d.version, "1.2.0") == 0 && d.versionInt == 1200, "version");
        // new insert: HQ on, panel views consistent with the raw params
        TK_CHECK(core->param(pHq) == 1.f && core->param(pQuality) == 1.f, "new instance should start in HQ");
        TK_CHECK(octopussyHiddenCustom(core.get(), nullptr, 0) == 0, "new instance shows ADV");
    }

    // ---- 1. latency fixed (150 ms) and identical for Mix and HQ, dry path sample-exact
    if (tk::section("latency")) for (double fs : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0}) {
        core->prepare(fs, 512);
        const int L = core->latencySamples();
        TK_CHECK(L == (int)std::lround(0.150 * fs), "latency %d at fs=%.0f", L, fs);
        for (int q = 1; q <= 2; ++q) {
            configure(core.get(), 1.f, 0.f, 0.f, q);
            core->reset();
            std::vector<float> imp((size_t)(fs * 0.5), 0.f);
            imp[1000] = 1.f;
            auto y = tk::run(core.get(), imp, 333);
            TK_CHECK(core->latencySamples() == L, "latency changed with quality");
            TK_CHECK(std::fabs(y[1000 + L] - 1.f) < 1e-4, "dry impulse not at latency (q=%d fs=%.0f): %f", q, fs, y[1000 + L]);
        }
    }

    const double fs = 48000.0;
    core->prepare(fs, 256);
    const int L = core->latencySamples();

    // ---- 2. null test: ratio 1.0 with phases locked to the analysis must reconstruct the input.
    //  (a) steady tone: validates windows, packed FFTs, overlap-add and normalisation exactly
    //  (b) note sequence: validates onset segmentation (away from the deliberate note-change fades)
    if (tk::section("null", 2)) for (int q = 1; q <= 2; ++q) {
        if (!tk::mine(q)) continue;
        auto nullRun = [&](const std::vector<float>& x) {
            configure(core.get(), 0.f, 1.f, 0.f, q);
            core->setParam(pFormant, 0.f);
            core->setParam(pAttack, 0.f);
            core->setParam(pTone, 1.f);
            core->setParam(pGlide, 0.f);
            eng->ratioOverride = 1.0;
            eng->lockPhaseToAnalysis = true;
            core->reset();
            auto y = tk::run(core.get(), x);
            eng->ratioOverride = 0.0;
            eng->lockPhaseToAnalysis = false;
            return y;
        };
        auto snrOver = [&](const std::vector<float>& x, const std::vector<float>& y, size_t a, size_t b) {
            double es = 0, ee = 0;
            for (size_t i = a; i < b && i + L < x.size(); ++i) {
                const double d = y[i + L] - x[i];
                es += (double)x[i] * x[i];
                ee += d * d;
            }
            return 10 * std::log10(es / (ee + 1e-20));
        };
        std::vector<float> steady((size_t)(fs * 2), 0.f);
        for (size_t i = 0; i < steady.size(); ++i) {
            double v = 0;
            for (int h = 1; h <= 12; ++h) v += std::sin(2 * PI * 110.0 * h * i / fs + 0.3 * h) / h;
            steady[i] = (float)(0.2 * v);
        }
        const double s1 = snrOver(steady, nullRun(steady), 20000, 80000);

        std::vector<float> x((size_t)(fs * 3), 0.f);
        addNote(x, fs, 110.0, 4800, 30000, 0.5);
        addNote(x, fs, 146.8, 4800 + 30000, 40000, 0.5);
        addNote(x, fs, 98.0, 4800 + 70000, 50000, 0.5);
        const int on0 = eng->onsetsDetected();
        auto y = nullRun(x);
        const int ons = eng->onsetsDetected() - on0;
        const size_t g = (size_t)(0.040 * fs);
        const double s2 = std::min({snrOver(x, y, 4800 + g, 34800 - g), snrOver(x, y, 34800 + g, 74800 - g),
                                    snrOver(x, y, 74800 + g, 124800 - g)});
        std::printf("null test %s: steady %.1f dB, note sequence %.1f dB, onsets %d/3\n", q == 1 ? "MIX" : "HQ ", s1, s2, ons);
        TK_CHECK(s1 > 60.0, "steady null SNR too low (%.1f dB)", s1);
        TK_CHECK(s2 > 55.0, "note-sequence null SNR too low (%.1f dB)", s2);
        TK_CHECK(ons == 3, "expected exactly 3 onsets, got %d", ons);
    }

    // ---- 3. D-standard power chord (D2 + A2): octave down must land on D1/A1 harmonics
    if (tk::section("powerchord", 2)) for (int q = 1; q <= 2; ++q) {
        if (!tk::mine(q)) continue;
        std::vector<float> x((size_t)(fs * 4), 0.f);
        const double D2 = 73.42, A2 = 110.0;
        addNote(x, fs, D2, 4800, (size_t)(fs * 3.5), 0.5);
        addNote(x, fs, A2, 4800, (size_t)(fs * 3.5), 0.4);
        configure(core.get(), 0.f, 1.f, 0.f, q);
        core->reset();
        auto y = tk::run(core.get(), x);
        const size_t st = (size_t)(fs * 1.0) + L;
        std::vector<float> seg(y.begin() + st, y.begin() + st + (size_t)(fs * 1.5));
        const double D1 = tk::toneDb(seg, 0, D2 / 2, fs), A1 = tk::toneDb(seg, 0, A2 / 2, fs);
        const double D2o = tk::toneDb(seg, 0, D2, fs), oct5 = tk::toneDb(seg, 0, A2, fs);
        // off-grid probes: between true partials (would be filled by smearing / wrong shifts)
        double junk = -200;
        for (double f : {45.9, 64.2, 91.8, 128.5, 155.0, 201.0}) junk = std::max(junk, tk::toneDb(seg, 0, f, fs));
        std::printf("power chord %s: D1 %.1f  A1 %.1f  D2 %.1f  A2 %.1f | worst off-grid %.1f dB\n",
                    q == 1 ? "MIX" : "HQ ", D1, A1, D2o, oct5, junk);
        TK_CHECK(D1 > -30 && A1 > -32, "octave fundamentals missing");
        TK_CHECK(junk < std::min(D1, A1) - 25, "off-grid energy too high (smearing / mistuned partials)");
        TK_CHECK(tk::allFinite(y), "non-finite");
    }

    // ---- 4. note-change + pre-echo: octave of a new note must not start before the note
    if (tk::section("preecho")) {
        std::vector<float> x((size_t)(fs * 2), 0.f);
        const size_t on = (size_t)(fs * 1.0);
        addNote(x, fs, 82.4, on, (size_t)(fs * 0.8), 0.6);
        configure(core.get(), 0.f, 1.f, 0.f, 1);
        core->setParam(pAttack, 0.f);
        core->reset();
        auto y = tk::run(core.get(), x);
        const double pre = tk::rmsDb(y, on + L - (size_t)(fs * 0.060), on + L - (size_t)(fs * 0.005));
        const double body = tk::rmsDb(y, on + L + (size_t)(fs * 0.05), on + L + (size_t)(fs * 0.25));
        std::printf("pre-echo: %.1f dB before attack vs %.1f dB body (%.1f dB down)\n", pre, body, body - pre);
        TK_CHECK(body - pre > 40, "pre-echo too loud");
    }

    // ---- 5. palm-muted chugs at 16ths, 180 bpm: every hit detected, octave present in each
    if (tk::section("chugs")) {
        std::vector<float> x((size_t)(fs * 3), 0.f);
        const size_t step = (size_t)(fs * 60.0 / 180.0 / 4.0);
        int hits = 0;
        for (size_t p = 4800; p + step < x.size() - (size_t)fs * 0.3; p += step, ++hits) {
            addNote(x, fs, 73.42, p, step, 0.6, true);
            addNote(x, fs, 110.0, p, step, 0.45, true);
        }
        configure(core.get(), 0.f, 1.f, 0.f, 1);
        loadPreset(core.get(), 2); // Tight Chug
        core->setParam(pGate, 0.f);
        core->reset();
        const int before = eng->onsetsDetected();
        auto y = tk::run(core.get(), x);
        const int det = eng->onsetsDetected() - before;
        std::printf("chugs: %d hits, %d onsets detected\n", hits, det);
        TK_CHECK(std::abs(det - hits) <= 1, "onset detection missed/extra hits");
        int quiet = 0;
        for (int h = 1; h < hits - 1; ++h) {
            const size_t a = 4800 + h * step + L + (size_t)(fs * 0.01);
            if (tk::rmsDb(y, a, a + step / 2) < -45) ++quiet;
        }
        TK_CHECK(quiet == 0, "%d chugs had no octave", quiet);
        TK_CHECK(tk::allFinite(y), "non-finite");
    }

    // ---- 6. Mix and HQ must sound alike (same level, same spectrum shape)
    if (tk::section("mix-hq")) {
        std::vector<float> x((size_t)(fs * 3), 0.f);
        addNote(x, fs, 73.42, 4800, (size_t)(fs * 2.5), 0.5);
        addNote(x, fs, 110.0, 4800, (size_t)(fs * 2.5), 0.4);
        addNote(x, fs, 146.8, 4800, (size_t)(fs * 2.5), 0.3);
        std::vector<float> ym, yh;
        configure(core.get(), 0.f, 1.f, 0.f, 1); core->reset(); ym = tk::run(core.get(), x);
        configure(core.get(), 0.f, 1.f, 0.f, 2); core->reset(); yh = tk::run(core.get(), x);
        const size_t a = (size_t)(fs * 1.0) + L, b = a + (size_t)(fs * 1.0);
        const double lm = tk::rmsDb(ym, a, b), lh = tk::rmsDb(yh, a, b);
        double maxDiff = 0;
        for (double f : {36.7, 55.0, 73.4, 110.0, 146.8, 220.0}) {
            std::vector<float> sm(ym.begin() + a, ym.begin() + b), sh(yh.begin() + a, yh.begin() + b);
            maxDiff = std::max(maxDiff, std::fabs(tk::toneDb(sm, 0, f, fs) - tk::toneDb(sh, 0, f, fs)));
        }
        std::printf("mix vs hq: level %.2f vs %.2f dB, max partial difference %.2f dB\n", lm, lh, maxDiff);
        TK_CHECK(std::fabs(lm - lh) < 1.0, "mix/hq level mismatch");
        TK_CHECK(maxDiff < 3.0, "mix/hq spectra differ too much");
    }

    // ---- 7. -2 octave
    if (tk::section("oct2")) {
        std::vector<float> x((size_t)(fs * 3), 0.f);
        addNote(x, fs, 146.8, 4800, (size_t)(fs * 2.5), 0.5);
        configure(core.get(), 0.f, 0.f, 1.f, 1);
        core->reset();
        auto y = tk::run(core.get(), x);
        std::vector<float> seg(y.begin() + (size_t)fs + L, y.begin() + (size_t)fs * 2 + L);
        const double d0 = tk::toneDb(seg, 0, 36.7, fs);
        std::printf("-2 octave: 146.8 Hz -> 36.7 Hz at %.1f dB\n", d0);
        TK_CHECK(d0 > -35, "-2 octave missing");
    }

    // ---- 8. stress: random automation incl. quality + offline switching, noise/silence
    if (tk::section("stress")) {
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> u(0, 1);
        std::vector<float> l(256), r(256);
        bool ok = true;
        core->prepare(fs, 256);
        for (int b = 0; b < 3000; ++b) {
            if (b % 11 == 0) core->setParam(rng() % core->numParams(), u(rng));
            if (b % 300 == 0) core->setOffline((b / 300) % 2);
            const bool silent = (b / 150) % 3 == 2;
            for (int i = 0; i < 256; ++i) { l[i] = silent ? 0.f : (u(rng) * 2 - 1) * 0.9f; r[i] = l[i] * 0.7f; }
            const float* ins[2] = {l.data(), r.data()};
            float* outs[2] = {l.data(), r.data()};
            core->process(ins, outs, 256);
            for (int i = 0; i < 256; ++i) ok = ok && std::isfinite(l[i]) && std::fabs(l[i]) < 20.f;
        }
        TK_CHECK(ok, "stress produced bad output");
        core->setOffline(false);
    }

    // ---- 9. CPU (Mix budget: 2% of one core)
    if (tk::section("cpu", 1, tk::Exclusive)) for (int q = 1; q <= 2; ++q) {
        configure(core.get(), 0.3f, 1.f, 0.5f, q);
        core->prepare(fs, 256);
        const double cpu = tk::bench(core.get(), fs, {}, 256, 6, 2.0);
        std::printf("cpu %s: %.2f%% of one core (48k stereo, -1 and -2 active)\n", q == 1 ? "MIX" : "HQ ", cpu);
        if (q == 1) TK_CHECK(cpu < 2.0, "MIX engine over its 2%% CPU budget (%.2f%%)", cpu);
    }
    core->prepare(fs, 256);

    // ---- 11. attack consistency: the octave of an identical hit must not depend on where the
    //  pick lands relative to the frame grid (sweep the onset across one MIX hop)
    if (tk::section("grid", 4)) for (int pm = 0; pm <= 1; ++pm)
        for (int q = 1; q <= 2; ++q) {
            if (!tk::mine(pm * 2 + q - 1)) continue;
            double mn = 1e9, mx = -1e9;
            for (int off = 0; off < 1200; off += 100) {
                std::vector<float> x((size_t)(fs * 1.5), 0.f);
                const size_t t0 = 24000 + off, len = pm ? 4000 : 30000;
                addHit(x, fs, 73.42, t0, len, 0.55, pm ? 22 : 1);
                addHit(x, fs, 110.0, t0, len, 0.45, pm ? 22 : 1);
                loadPreset(core.get(), 0);
                core->setParam(pQuality, q * 0.5f);
                core->setParam(pGate, 0.f);
                core->reset();
                auto y = tk::run(core.get(), x);
                const double e20 = tk::rmsDb(y, t0 + L, t0 + L + 960);
                mn = std::min(mn, e20);
                mx = std::max(mx, e20);
            }
            std::printf("grid sweep %s %s: first-20ms octave level range %.2f dB\n", pm ? "palm-muted" : "open      ",
                        q == 1 ? "MIX" : "HQ ", mx - mn);
            TK_CHECK(mx - mn < 1.0, "attack level depends on frame-grid position (%.1f dB)", mx - mn);
        }

    // ---- 12. chugs: identical palm-muted hits at irregular positions come out at the same level,
    //  and onsets are placed accurately even for fast triplets (55.5 ms) and 16ths (83 ms)
    if (tk::section("random-chugs", 2)) for (int q = 1; q <= 2; ++q) {
        if (!tk::mine(q)) continue;
        std::mt19937 rng(1);
        std::vector<float> x((size_t)(fs * 4), 0.f);
        std::vector<size_t> pos;
        for (size_t p = 4800; p + 4000 < x.size() - (size_t)(0.4 * fs); p += 4000 + rng() % 601) {
            pos.push_back(p);
            addHit(x, fs, 73.42, p, 3940, 0.55, 22);
            addHit(x, fs, 110.0, p, 3940, 0.45, 22);
        }
        loadPreset(core.get(), 2); // Tight Chug
        core->setParam(pQuality, q * 0.5f);
        core->setParam(pGate, 0.f);
        core->reset();
        auto y = tk::run(core.get(), x);
        double mn = 1e9, mx = -1e9;
        for (size_t h = 1; h + 1 < pos.size(); ++h) {
            const double v = tk::rmsDb(y, pos[h] + L, pos[h] + L + 3000);
            mn = std::min(mn, v);
            mx = std::max(mx, v);
        }
        std::printf("random chugs %s: per-hit octave level range %.2f dB over %d hits\n", q == 1 ? "MIX" : "HQ ",
                    mx - mn, (int)pos.size() - 2);
        TK_CHECK(mx - mn < 1.5, "chug levels uneven (%.1f dB)", mx - mn);
    }
    if (tk::section("onset-timing")) for (double spacingMs : {83.33, 62.5, 55.55, 41.67}) {
        const size_t step = (size_t)(fs * spacingMs * 0.001);
        std::vector<float> x((size_t)(fs * 3), 0.f);
        std::vector<size_t> pos;
        for (size_t p = 4800; p + step < x.size() - (size_t)(0.3 * fs); p += step) {
            pos.push_back(p);
            addHit(x, fs, 73.42, p, step - 60, 0.55, 22);
            addHit(x, fs, 110.0, p, step - 60, 0.45, 22);
        }
        configure(core.get(), 0.f, 1.f, 0.f, 1);
        core->reset();
        tk::run(core.get(), x);
        const int n = eng->onsetCount();
        double eMin = 1e9, eMax = -1e9;
        int matched = 0;
        for (int j = 0; j < n; ++j) {
            const double o = (double)eng->onsetTime(j);
            double best = 1e9;
            for (size_t p : pos)
                if (std::fabs(o - (double)p) < std::fabs(best)) best = o - (double)p;
            best *= 1000.0 / fs;
            if (std::fabs(best) < 15.0) { ++matched; eMin = std::min(eMin, best); eMax = std::max(eMax, best); }
        }
        std::printf("onsets at %.1f ms spacing: %d/%d detected, timing error %+.1f..%+.1f ms\n", spacingMs, n,
                    (int)pos.size(), eMin, eMax);
        TK_CHECK(matched == n, "onset placed far from any pick");
        // (v1.1 found 1 of 62 at 41.7 ms, 32nds at 180 bpm)
        TK_CHECK(n == (int)pos.size(), "missed/extra onsets at %.1f ms spacing", spacingMs);
        TK_CHECK(eMin > -6.0 && eMax < 1.0, "onset timing off at %.1f ms spacing", spacingMs);
    }

    // ---- 13. quality switch mid-note (manual and Auto/offline): no dropout, no click.
    //  Compared window by window with the same run without a switch (the chord's octave beats).
    if (tk::section("quality-switch", 3)) for (int mode = 0; mode < 3; ++mode) {
        if (!tk::mine(mode)) continue;
        std::vector<float> x((size_t)(fs * 2.5), 0.f);
        addHit(x, fs, 73.42, 4800, x.size(), 0.55, 0.3);
        addHit(x, fs, 110.0, 4800, x.size(), 0.45, 0.3);
        const size_t sw = (size_t)(fs * 1.2) + 77;
        std::vector<float> y[2];
        for (int pass = 0; pass < 2; ++pass) {
            configure(core.get(), 0.f, 1.f, 0.f, mode == 2 ? 0 : 1 + mode);
            core->setOffline(false);
            core->reset();
            y[pass].assign(x.size(), 0.f);
            std::vector<float> l(256), r(256);
            for (size_t p = 0; p < x.size(); p += 256) {
                if (pass == 1 && p <= sw && sw < p + 256) {
                    if (mode == 2) core->setOffline(true);
                    else core->setParam(pQuality, mode == 0 ? 1.f : 0.5f);
                }
                const size_t n = std::min((size_t)256, x.size() - p);
                for (size_t i = 0; i < n; ++i) l[i] = r[i] = x[p + i];
                const float* ins[2] = {l.data(), r.data()};
                float* outs[2] = {l.data(), r.data()};
                core->process(ins, outs, (int)n);
                std::memcpy(&y[pass][p], l.data(), n * sizeof(float));
            }
            core->setOffline(false);
        }
        const size_t a = sw + L;
        double worst = 0;
        for (size_t s0 = a - (size_t)(fs * 0.05); s0 < a + (size_t)(fs * 0.2); s0 += (size_t)(fs * 0.005))
            worst = std::max(worst, tk::rmsDb(y[0], s0, s0 + (size_t)(fs * 0.010)) - tk::rmsDb(y[1], s0, s0 + (size_t)(fs * 0.010)));
        const double stepSw = tk::maxStep(y[1], a - (size_t)(fs * 0.05), a + (size_t)(fs * 0.2));
        const double stepRef = tk::maxStep(y[0], a - (size_t)(fs * 0.05), a + (size_t)(fs * 0.2));
        static const char* nm[3] = {"MIX->HQ", "HQ->MIX", "Auto, offline on"};
        std::printf("quality switch %-16s: worst 10 ms dip vs no switch %.1f dB, max step %.4f (no switch %.4f)\n", nm[mode],
                    worst, stepSw, stepRef);
        TK_CHECK(worst < 3.0, "octave drops out on quality switch (%.1f dB)", worst);
        TK_CHECK(stepSw < stepRef * 1.5 + 1e-4, "click on quality switch");
    }

    // ---- 14. a NaN/Inf from the host must not silence the plugin
    if (tk::section("nan")) for (int prog : {0, 3}) {
        std::vector<float> x((size_t)(fs * 3), 0.f);
        addHit(x, fs, 73.42, 4800, x.size(), 0.55, 0.3);
        addHit(x, fs, 110.0, 4800, x.size(), 0.45, 0.3);
        x[(size_t)fs] = std::nanf("");
        x[(size_t)fs + 100] = INFINITY;
        x[(size_t)fs + 200] = -INFINITY;
        loadPreset(core.get(), prog);
        core->setParam(pGate, 0.f);
        core->reset();
        auto y = tk::run(core.get(), x);
        const double after = tk::rmsDb(y, (size_t)(fs * 2.0), (size_t)(fs * 2.8));
        std::printf("NaN/Inf input (%s): level after %.1f dB\n", core->programName(prog), after);
        TK_CHECK(tk::allFinite(y), "non-finite output after NaN input");
        TK_CHECK(after > -40.0, "plugin stays silent after a NaN input sample");
    }
    if (tk::section("huge")) {   // absurd (finite) level: must stay bounded (v1.1: 23 dBFS) and recover
        std::vector<float> x((size_t)(fs * 3), 0.f);
        addHit(x, fs, 73.42, 4800, x.size(), 0.55, 0.3);
        for (size_t i = (size_t)fs; i < (size_t)fs + 64; ++i) x[i] = 1e30f;
        configure(core.get(), 0.f, 1.f, 0.5f, 1);
        core->reset();
        auto y = tk::run(core.get(), x);
        TK_CHECK(tk::allFinite(y), "non-finite output after huge input");
        TK_CHECK(tk::peakAbs(y, (size_t)(fs * 1.6)) < 4.0, "huge input rings on at %.1f dBFS", 20 * std::log10(tk::peakAbs(y, (size_t)(fs * 1.6))));
        TK_CHECK(tk::rmsDb(y, (size_t)(fs * 2.0), (size_t)(fs * 2.8)) > -40.0, "no recovery after huge input");
    }

    // ---- 15. block-size invariance (also with Tone/level automation at fixed sample times)
    if (tk::section("blocksize")) {
        std::vector<float> x((size_t)(fs * 1.5), 0.f);
        for (size_t p = 4800; p + 9000 < x.size(); p += 7001) {
            addHit(x, fs, 73.42, p, 6500, 0.55, 3);
            addHit(x, fs, 110.0, p, 6500, 0.45, 3);
        }
        const Events ev = {{20000, {pTone, 0.4f}}, {30001, {pTone, 0.8f}}, {41000, {pOct2, 0.6f}},
                           {52003, {pTone, 0.2f}}, {60000, {pDry, 0.5f}}};
        std::vector<float> y1, y2;
        for (int pass = 0; pass < 2; ++pass) {
            configure(core.get(), 0.f, 1.f, 0.f, 1);
            core->setParam(pTone, 0.6f);
            core->reset();
            (pass ? y2 : y1) = runAuto(core.get(), x, pass ? 4096 : 1, ev);
        }
        double d = 0;
        for (size_t i = 0; i < x.size(); ++i) d = std::max(d, (double)std::fabs(y1[i] - y2[i]));
        std::printf("block size 1 vs 4096 (with automation): max difference %.2g\n", d);
        TK_CHECK(d < 1e-5, "output depends on the host block size");
        // a Tone jump (one host block of 4096) must glide, not switch the filter instantly:
        // right after the jump the output still follows the old cutoff, ~100 ms later the new one
        auto toneRun = [&](float v0, float v1) {
            configure(core.get(), 0.f, 1.f, 0.f, 1);
            core->setParam(pTone, v0);
            core->reset();
            return runAuto(core.get(), x, 4096, {{24576, {pTone, v1}}});
        };
        const std::vector<float> yA = toneRun(0.7f, 0.7f), yB = toneRun(0.15f, 0.15f), yC = toneRun(0.7f, 0.15f);
        auto dist = [&](const std::vector<float>& u, const std::vector<float>& v, size_t a0, size_t b0) {
            double e = 0;
            for (size_t i = a0; i < b0; ++i) e += (double)(u[i] - v[i]) * (u[i] - v[i]);
            return e;
        };
        const size_t J = 24576;
        const double early = dist(yC, yA, J, J + 240) / (dist(yC, yB, J, J + 240) + 1e-20);
        const double late = dist(yC, yB, J + 4800, J + 9600) / (dist(yA, yB, J + 4800, J + 9600) + 1e-20);
        std::printf("tone jump: first 5 ms err(old)/err(new) %.3f, after 100 ms residual %.4f\n", early, late);
        TK_CHECK(early < 0.5, "Tone change steps (zipper): filter jumps instantly");
        TK_CHECK(late < 0.01, "Tone glide too slow");
    }

    // ---- 16. sample-rate change while running
    if (tk::section("ratechange")) {
        std::vector<float> x((size_t)(44100 * 0.5), 0.f);
        addNote(x, 44100, 82.4, 100, x.size(), 0.5);
        configure(core.get(), 0.2f, 1.f, 0.3f, 1);
        core->prepare(44100, 512);
        auto y1 = tk::run(core.get(), x, 512);
        core->prepare(96000, 512);
        TK_CHECK(core->latencySamples() == 14400, "latency after rate change %d", core->latencySamples());
        std::vector<float> x2((size_t)(96000 * 0.6), 0.f);
        addNote(x2, 96000, 82.4, 100, x2.size(), 0.5);
        auto y2 = tk::run(core.get(), x2, 512);
        TK_CHECK(tk::allFinite(y1) && tk::allFinite(y2), "non-finite after rate change");
        TK_CHECK(tk::rmsDb(y2, 14400 + 9600, x2.size()) > -40, "no output after rate change");
        core->prepare(fs, 256);
    }

    // ---- 17. state round-trip (every parameter and the program) + gate "Off" display range
    if (tk::section("state")) {
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> u(0, 1);
        loadPreset(core.get(), 3);
        float want[kNumParams];
        for (int i = 0; i < kNumParams; ++i) { core->setParam(i, u(rng)); want[i] = core->param(i); } // (steps snap)
        const std::vector<uint8_t> st = core->saveState();
        loadPreset(core.get(), 1);
        TK_CHECK(core->loadState(st.data(), st.size()), "loadState failed");
        int bad = 0;
        for (int i = 0; i < kNumParams; ++i)
            if (std::fabs(core->param(i) - want[i]) > 1e-6f) ++bad;
        TK_CHECK(bad == 0, "%d params not restored", bad);
        TK_CHECK(core->currentProgram() == 3, "program not restored (%d)", core->currentProgram());
        char b[32];
        core->formatParam(pGate, 0.005f, b, sizeof b);
        TK_CHECK(std::strcmp(b, "Off") == 0, "gate shows '%s' while disabled", b);
        core->formatParam(pGate, 1.0f / 3.0f, b, sizeof b);
        TK_CHECK(std::strcmp(b, "-70") == 0, "gate default shows '%s'", b);
        // GATE view scale: Off, -80..-60 in the first 15 %, then -60..-30 dB
        const struct { float u; const char* t; } gv[] = {{0.f, "Off"}, {0.019f, "Off"}, {0.02f, "-80"}, {0.085f, "-70"},
                                                          {0.15f, "-60"}, {0.575f, "-45"}, {1.f, "-30"}};
        for (const auto& g : gv) {
            core->formatParam(pGateView, g.u, b, sizeof b);
            TK_CHECK(std::strcmp(b, g.t) == 0, "GATE at %.3f shows '%s', want '%s'", g.u, b, g.t);
        }
        loadPreset(core.get(), 0);
    }

    // ---- 10. GUI screenshot with live data
    if (tk::section("gui")) {
        configure(core.get(), 0.f, 1.f, 0.4f, 2); // HQ (the default)
        core->prepare(fs, 256);
        std::vector<float> x((size_t)(fs * 1.5), 0.f);
        addNote(x, fs, 73.42, 100, x.size(), 0.5);
        addNote(x, fs, 110.0, 100, x.size(), 0.4);
        tk::run(core.get(), x);
        TK_CHECK(tk::screenshot(core.get(), shot), "screenshot failed");
        std::string tip(shot);
        tip.replace(tip.size() - 4, 4, "_tooltip.bmp");
        // OCT -1 hero tooltip
        TK_CHECK(tk::screenshot(core.get(), tip.c_str(), 50, 160), "tooltip screenshot failed");
        std::string act(shot), pre(shot);
        act.replace(act.size() - 4, 4, "_active.bmp");
        pre.replace(pre.size() - 4, 4, "_preset_tooltip.bmp");
        // hovered OCT -2 hero without tooltip: active label + readout state
        TK_CHECK(tk::screenshot(core.get(), act.c_str(), 110, 182, false), "active screenshot failed");
        TK_CHECK(tk::screenshot(core.get(), pre.c_str(), 270, 30), "preset tooltip screenshot failed");
        TK_CHECK(tk::knobsWithoutHelp(core.get()) == 0, "%d params without help text", tk::knobsWithoutHelp(core.get()));
        // HQ, Stereo and Drop are drawn by the editor, they are not toolkit controls.
        // The testkit wants one knob for each of params 0..9. Formant, Attack, Glide, Gate (old) and Quality (4..8)
        // are intentionally off the panel (their views 10..13 are on it), so exactly those 5 problems are expected
        // ("param N has 0 knobs"); any other layout problem makes the count larger.
        gui::Editor* e = core->createEditor();
        int cnt[kNumParams] = {};
        for (const auto& k : e->knobs()) ++cnt[k.param];
        delete e;
        for (int i = 0; i < kNumParams; ++i) {
            const bool hidden = (i >= pFormant && i <= pQuality) || i == pHq || i == pStereo || i == pDrop;
            TK_CHECK(cnt[i] == (hidden ? 0 : 1), "param %d has %d controls on the panel", i, cnt[i]);
        }
        const int layout = tk::checkKnobLayout(core.get());
        TK_CHECK(layout == 5, "knob layout problems (see above): %d, expected only the 5 hidden params", layout);
        // more screenshots: PUNCH active, HQ button tooltip, ADV LED tooltip with a v1.0-style hidden value
        std::string pk(shot), hq(shot), adv(shot);
        pk.replace(pk.size() - 4, 4, "_punch_active.bmp");
        hq.replace(hq.size() - 4, 4, "_hq_tooltip.bmp");
        adv.replace(adv.size() - 4, 4, "_adv_tooltip.bmp");
        TK_CHECK(tk::screenshot(core.get(), pk.c_str(), 230, 148, false), "punch screenshot failed");
        TK_CHECK(tk::screenshot(core.get(), hq.c_str(), 110, 238), "hq screenshot failed");
        core->setParam(pAttack, 0.6f);
        core->setParam(pGlide, 0.3f);
        octopussySyncViews(core.get());
        TK_CHECK(tk::screenshot(core.get(), adv.c_str(), 262, 262), "adv screenshot failed");
        loadPreset(core.get(), 0);
    }
    compatTests();
    punchTests();
    v12Tests();
    dropTests();
    return tk::finish("Octopussy");
}

// =====================================================================================================
// v1.1 compatibility: sets saved with v1.0 (10 params, no views) must load, render and automate exactly as
// before. The reference is the v1.0 core's process() (copied verbatim below) driving a fresh engine.
// =====================================================================================================
namespace {

const double kFs = 48000.0;
const int kBlock = 256;

// ---- v1.0 OctopussyCore mapping + process(), unchanged copy
struct V10 {
    static double toneHz(float v) { return v >= 0.98f ? 0.0 : 150.0 * std::pow(12000.0 / 150.0, v / 0.98); }
    static double gateDb(float v) { return v <= 0.001f ? -100.0 : -90.0 + 60.0 * v; }
    static double outDb(float v) { return -12.0 + 24.0 * v; }
    static float snap(int i, float v) { // PluginCore::setParam clamping / stepping for the v1.0 table
        if (!(v >= 0.f)) v = 0.f;
        if (v > 1.f) v = 1.f;
        if (i == pQuality) v = (float)((int)(v * 2 + 0.5f)) / 2.f;
        return v;
    }
    static octo::Settings settings(const float* p, bool offline) {
        octo::Settings s;
        s.dry = p[pDry];
        s.oct1 = p[pOct1];
        s.oct2 = p[pOct2];
        s.toneHz = (float)toneHz(p[pTone]);
        s.formant = p[pFormant];
        s.attack = p[pAttack];
        s.glide = p[pGlide];
        s.gateDb = (float)gateDb(p[pGate]);
        const int q = (int)(p[pQuality] * 2.0f + 0.5f);
        s.hq = q == 2 || (q == 0 && offline);
        s.outGain = (float)std::pow(10.0, outDb(p[pOut]) / 20.0);
        return s;
    }
};

// v1.0 factory presets exactly as v1.0 stored them (before the v1.1 preset fixes)
const float kV10Presets[6][10] = {
    {0.0f, 1.0f, 0.0f, 1.00f, 0.60f, 0.30f, 0.10f, 0.333f, 0.f, 0.50f},
    {0.0f, 1.0f, 0.0f, 0.85f, 0.85f, 0.45f, 0.05f, 0.333f, 0.f, 0.50f},
    {0.0f, 1.0f, 0.0f, 1.00f, 0.60f, 0.60f, 0.00f, 0.500f, 0.f, 0.50f},
    {1.0f, 0.8f, 0.0f, 0.75f, 0.40f, 0.20f, 0.10f, 0.333f, 0.f, 0.45f},
    {1.0f, 0.6f, 0.5f, 0.45f, 0.00f, 0.30f, 0.30f, 0.333f, 0.f, 0.45f},
    {0.5f, 1.0f, 0.7f, 0.50f, 0.30f, 0.10f, 0.70f, 0.250f, 0.f, 0.45f},
};

// the v1.0 state format: 'LVST', version 1, 10 params, program, 10 floats
std::vector<uint8_t> v10State(const float* p, int program) {
    std::vector<uint8_t> s(16 + 40);
    const uint32_t hdr[4] = {0x4C565354, 1, 10, (uint32_t)program};
    std::memcpy(s.data(), hdr, 16);
    std::memcpy(s.data() + 16, p, 40);
    return s;
}

// test material: picked chugs, a ringing chord, a hum-only gap, single notes; with hum + hiss throughout
std::vector<float> material() {
    std::vector<float> x((size_t)(kFs * 3.2), 0.f);
    const size_t st = (size_t)(kFs * 0.1);
    for (int k = 0; k < 10; ++k) {
        if (k == 3 || k == 6) continue;
        addHit(x, kFs, 82.41, 2400 + k * st, st - 100, k % 4 == 0 ? 0.6 : 0.42, 22);
        addHit(x, kFs, 123.47, 2400 + k * st, st - 100, k % 4 == 0 ? 0.45 : 0.3, 22);
    }
    addHit(x, kFs, 82.41, (size_t)(kFs * 1.1), (size_t)(kFs * 0.8), 0.5, 1.2);
    addHit(x, kFs, 123.47, (size_t)(kFs * 1.1), (size_t)(kFs * 0.8), 0.4, 1.2);
    addHit(x, kFs, 164.8, (size_t)(kFs * 1.1), (size_t)(kFs * 0.8), 0.3, 1.2);
    for (int k = 0; k < 4; ++k) addHit(x, kFs, k % 2 ? 98.0 : 87.31, (size_t)(kFs * (2.3 + 0.2 * k)), (size_t)(kFs * 0.19), 0.5, 4);
    std::mt19937 rng(11);
    std::normal_distribution<double> g(0, 1);
    for (size_t i = 0; i < x.size(); ++i)
        x[i] += (float)(0.0015 * (std::sin(2 * PI * 60 * i / kFs) + 0.5 * std::sin(2 * PI * 180 * i / kFs)) + 0.0004 * g(rng));
    return x;
}

// render through the v1.0 reference: events change the v1.0 params at sample positions (block split like runAuto)
std::vector<float> refRender(const float* p0, const std::vector<float>& x, bool offline, const Events& ev = {}) {
    std::unique_ptr<octo::Octopussy> e(new octo::Octopussy());
    e->prepare(kFs, kBlock);
    e->reset();
    float p[10];
    for (int i = 0; i < 10; ++i) p[i] = V10::snap(i, p0[i]);
    std::vector<float> l(kBlock), r(kBlock), y(x.size());
    size_t k = 0;
    for (size_t pos = 0; pos < x.size();) {
        while (k < ev.size() && ev[k].first <= pos) { p[ev[k].second.first] = V10::snap(ev[k].second.first, ev[k].second.second); ++k; }
        size_t n = std::min((size_t)kBlock, x.size() - pos);
        if (k < ev.size()) n = std::min(n, ev[k].first - pos);
        for (size_t i = 0; i < n; ++i) l[i] = r[i] = x[pos + i];
        const octo::Settings s = V10::settings(p, offline);
        e->process(l.data(), r.data(), l.data(), r.data(), (int)n, s);
        std::memcpy(&y[pos], l.data(), n * sizeof(float));
        pos += n;
    }
    return y;
}

std::vector<float> coreRender(PluginCore* c, const std::vector<float>& x, bool offline, const Events& ev = {}) {
    c->setOffline(offline);
    c->prepare(kFs, kBlock);
    c->reset();
    auto y = runAuto(c, x, kBlock, ev);
    c->setOffline(false);
    return y;
}

double maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
    double d = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) d = std::max(d, (double)std::fabs(a[i] - b[i]));
    return d;
}

bool viewsConsistent(PluginCore* c) {
    for (const ViewLink& l : kLinks)
        if (std::fabs(c->param(l.view) - rawToView(l.view, c->param(l.raw))) > 1e-4f) return false;
    return true;
}

} // namespace

void compatTests() {
    const std::vector<float> x = material();
    // v1.0 parameter sets: the six v1.0 factory presets plus values the v1.1 panel cannot show
    std::vector<std::vector<float>> sets;
    for (const auto& p : kV10Presets) sets.emplace_back(p, p + 10);
    sets.push_back({0.3f, 0.7f, 0.2f, 0.6f, 0.45f, 0.8f, 0.3f, 0.1f, 0.5f, 0.55f}); // Attack 80, Glide 30, Gate -84, Mix
    sets.push_back({0.0f, 1.0f, 0.4f, 0.9f, 0.6f, 0.0f, 1.0f, 0.7f, 1.0f, 0.5f});   // Attack 0, Glide 100, Gate -48, HQ
    sets.push_back({0.2f, 0.9f, 0.0f, 1.0f, 0.6f, 0.55f, 0.5f, 0.004f, 0.f, 0.5f}); // Attack 55, Glide 50, Gate off (0.004)
    const int customWant[9] = {0, 0, 1, 0, 1, 0, 5, 1, 2};

    // ---- 18a. VST3 / chunk restore of a v1.0 state: raw params bit-exact, views derived, audio bit-identical
    double worstState = 0, worstVst2 = 0, worstOffline = 0;
    if (tk::section("v10-states", (int)sets.size())) {
    for (size_t k = 0; k < sets.size(); ++k) {
        if (!tk::mine((int)k)) continue;
        const float* p = sets[k].data();
        const int prog = k < 6 ? (int)k : 0;
        std::unique_ptr<PluginCore> c(createPluginCore());
        c->loadProgram(3);
        const std::vector<uint8_t> st = v10State(p, prog);
        TK_CHECK(c->loadState(st.data(), st.size()), "v1.0 state rejected");
        int rawBad = 0;
        for (int i = 0; i < 10; ++i) rawBad += c->param(i) != V10::snap(i, p[i]);
        TK_CHECK(rawBad == 0, "v1.0 set %d: %d raw params changed on load", (int)k, rawBad);
        TK_CHECK(viewsConsistent(c.get()), "v1.0 set %d: views not derived from the raw params", (int)k);
        TK_CHECK(c->currentProgram() == prog, "v1.0 set %d: program index lost", (int)k);
        TK_CHECK(dropSemis(c->param(pDrop)) == 12, "v1.0 set %d: DROP is %d, not an octave", (int)k, dropSemis(c->param(pDrop)));
        char list[200];
        const int nc = octopussyHiddenCustom(c.get(), list, sizeof list);
        TK_CHECK(nc == customWant[k], "v1.0 set %d: ADV lists %d hidden values (%s), want %d", (int)k, nc, list, customWant[k]);
        const auto ref = refRender(p, x, false), got = coreRender(c.get(), x, false);
        worstState = std::max(worstState, maxDiff(ref, got));
        for (int i = 0; i < 10; ++i) rawBad += c->param(i) != V10::snap(i, p[i]);
        TK_CHECK(rawBad == 0, "v1.0 set %d: rendering changed raw params", (int)k);
        if (k == 0 || k == 6) { // export (offline): Auto/Mix/HQ resolve exactly as in v1.0
            worstOffline = std::max(worstOffline, maxDiff(refRender(p, x, true), coreRender(c.get(), x, true)));
        }
        // ---- 18b. VST2 hosts restore one value per parameter (no chunk): a new insert gets params 0..9 only
        std::unique_ptr<PluginCore> v(createPluginCore());
        for (int i = 0; i < 10; ++i) v->setParam(i, p[i]);
        const auto got2 = coreRender(v.get(), x, false);
        worstVst2 = std::max(worstVst2, maxDiff(ref, got2));
        TK_CHECK(viewsConsistent(v.get()), "VST2-style restore %d: views not derived", (int)k);
        rawBad = 0;
        for (int i = 0; i < 10; ++i) rawBad += v->param(i) != V10::snap(i, p[i]);
        TK_CHECK(rawBad == 0, "VST2-style restore %d: raw params changed", (int)k);
    }
    std::printf("v1.0 states (%d sets): max |new - v1.0| live %.3g, export %.3g; VST2 per-param restore %.3g\n",
                (int)sets.size(), worstState, worstOffline, worstVst2);
    TK_CHECK(worstState == 0.0 && worstOffline == 0.0, "v1.0 state does not render bit-identically");
    TK_CHECK(worstVst2 == 0.0, "VST2 per-param restore does not render bit-identically");
    }

    // ---- 18c. host automation of the v1.0 params (old automation lanes) plays back exactly as in v1.0
    if (tk::section("v10-automation")) {
        const Events ev = {{9000, {pAttack, 0.05f}},  {20001, {pAttack, 0.9f}}, {31000, {pGlide, 0.8f}},
                           {40000, {pGate, 0.62f}},   {52000, {pQuality, 1.f}},  {61000, {pFormant, 0.1f}},
                           {70000, {pTone, 0.5f}},    {80000, {pGlide, 0.2f}},   {90000, {pGate, 0.f}},
                           {101000, {pQuality, 0.5f}}, {115000, {pAttack, 0.3f}}, {130000, {pQuality, 0.f}}};
        const float* p = kV10Presets[0];
        std::unique_ptr<PluginCore> c(createPluginCore());
        const std::vector<uint8_t> st = v10State(p, 0);
        c->loadState(st.data(), st.size());
        const double d = maxDiff(refRender(p, x, false, ev), coreRender(c.get(), x, false, ev));
        std::printf("v1.0 automation of Attack/Glide/Gate/Quality/Formant/Tone: max |new - v1.0| %.3g\n", d);
        TK_CHECK(d == 0.0, "old automation does not play back identically");
        // the panel follows the automated raw values
        TK_CHECK(c->param(pAttack) == 0.3f && std::fabs(c->param(pPunch) - 0.4f) < 1e-6f, "PUNCH does not follow Attack");
        TK_CHECK(c->param(pHq) == 0.f && c->param(pLegato) == 0.f && c->param(pGateView) == 0.f, "views do not follow");
    }

    // ---- 18d. the panel controls drive the v1.0 params: automating a view == automating its raw param
    if (tk::section("views")) {
        const Events evView = {{9000, {pPunch, 1.f}},   {30000, {pLegato, 1.f}}, {45000, {pGateView, 0.15f}},
                               {60000, {pHq, 0.f}},     {75000, {pPunch, 0.1f}}, {90000, {pLegato, 0.f}},
                               {100000, {pGateView, 0.5f}}, {120000, {pHq, 1.f}}};
        Events evRaw;
        for (const auto& e : evView)
            for (const ViewLink& l : kLinks)
                if (l.view == e.second.first) evRaw.push_back({e.first, {l.raw, viewToRaw(l.view, e.second.second)}});
        std::unique_ptr<PluginCore> a(createPluginCore()), b(createPluginCore());
        const auto ya = coreRender(a.get(), x, false, evView), yb = coreRender(b.get(), x, false, evRaw);
        float p[10];
        for (int i = 0; i < 10; ++i) p[i] = a->programValue(0, i);
        const auto yr = refRender(p, x, false, evRaw);
        const double d1 = maxDiff(ya, yb), d2 = maxDiff(yb, yr);
        std::printf("panel automation (PUNCH/LEGATO/GATE/HQ) vs the same raw automation %.3g, vs v1.0 engine %.3g\n", d1, d2);
        TK_CHECK(d1 == 0.0 && d2 == 0.0, "views do not drive the raw params exactly");
        TK_CHECK(a->param(pAttack) == b->param(pAttack) && a->param(pGlide) == b->param(pGlide) &&
                     a->param(pGate) == b->param(pGate) && a->param(pQuality) == b->param(pQuality), "raw params differ");
        // mappings at the ends
        TK_CHECK(viewToRaw(pPunch, 0.f) == 0.5f && viewToRaw(pPunch, 1.f) == 0.f, "PUNCH range");
        TK_CHECK(viewToRaw(pLegato, 0.f) == 0.1f && viewToRaw(pLegato, 1.f) == 0.75f, "LEGATO values");
        TK_CHECK(std::fabs(V10::gateDb(viewToRaw(pGateView, 0.15f)) + 60.0) < 1e-3 &&
                     std::fabs(V10::gateDb(viewToRaw(pGateView, 1.f)) + 30.0) < 1e-3 && viewToRaw(pGateView, 0.f) == 0.f,
                 "GATE range");
        // GUI thread: moving a view in the editor updates the raw param even before the next audio block
        a->setParam(pPunch, 0.7f);
        octopussySyncViews(a.get());
        TK_CHECK(std::fabs(a->param(pAttack) - 0.15f) < 1e-6f, "GUI-side sync failed");
        // a raw value the view cannot show stays untouched until the view itself is moved
        a->setParam(pAttack, 0.8f);
        octopussySyncViews(a.get());
        octopussySyncViews(a.get());
        TK_CHECK(a->param(pAttack) == 0.8f && a->param(pPunch) == 0.f, "out-of-range Attack was rewritten");
        char b2[32];
        a->formatParam(pPunch, a->param(pPunch), b2, sizeof b2);
        TK_CHECK(std::strcmp(b2, "-60") == 0, "PUNCH shows '%s' for Attack 80%%", b2);
    }

    // ---- 18e. v1.1 state round trip keeps views and raw params (and the sound)
    if (tk::section("roundtrip")) {
        std::unique_ptr<PluginCore> a(createPluginCore()), b(createPluginCore());
        loadPreset(a.get(), 5);
        a->setParam(pPunch, 0.83f);
        a->setParam(pHq, 0.f);
        octopussySyncViews(a.get());
        const std::vector<uint8_t> st = a->saveState();
        TK_CHECK(st.size() == 16 + 4 * kNumParams, "state size");
        b->loadState(st.data(), st.size());
        int bad = 0;
        for (int i = 0; i < kNumParams; ++i) bad += a->param(i) != b->param(i);
        TK_CHECK(bad == 0, "v1.1 state round trip lost %d params", bad);
        TK_CHECK(maxDiff(coreRender(a.get(), x, false), coreRender(b.get(), x, false)) == 0.0, "round trip sound");
    }

    // ---- 18f. factory presets: views consistent, nothing hidden non-standard, the audit's fixes
    if (tk::section("presets")) {
        std::unique_ptr<PluginCore> c(createPluginCore());
        for (int p = 0; p < c->numPrograms(); ++p) {
            c->loadProgram(p);
            TK_CHECK(viewsConsistent(c.get()), "preset %d: views inconsistent", p);
            char list[200];
            TK_CHECK(octopussyHiddenCustom(c.get(), list, sizeof list) == 0, "preset %s lights ADV (%s)", c->programName(p), list);
            TK_CHECK(c->param(pHq) == 1.f, "preset %s not HQ", c->programName(p));
            for (int i = 0; i < 10 && p < 6; ++i)
                if (i != pQuality && !(p == 2 && i == pAttack) && !(p == 4 && i == pGlide))
                    TK_CHECK(c->param(i) == V10::snap(i, kV10Presets[p][i]), "preset %s param %d changed", c->programName(p), i);
        }
        // the first six keep the v1.2 parameters at their old sound: a host may restore an old set as "program, then 14 values"
        for (int p = 0; p < 6; ++p)
            for (int i = pGrit; i < kNumParams; ++i) TK_CHECK(c->programValue(p, i) == (i == pDrop ? 1.f : 0.f), "preset %d uses param %d", p, i);
        c->loadProgram(2);
        TK_CHECK(c->param(pAttack) == 0.05f && std::fabs(c->param(pPunch) - 0.9f) < 1e-5f, "Tight Chug punch");
        c->loadProgram(4);
        TK_CHECK(c->param(pGlide) == 0.1f && c->param(pLegato) == 0.f, "Sub Monster legato");
        c->loadProgram(5);
        TK_CHECK(c->param(pGlide) == 0.7f && c->param(pLegato) == 1.f, "Doom Drone legato");
    }

    // ---- 18g. VST2 restore order of a set without chunks: effSetProgram(p), then setParameter(0..9) with the
    // v1.0 values, and only then the first audio block. Every program x every v1.0 set, on a fresh instance and on
    // one whose PUNCH/LEGATO/HQ were moved first: the restored raw values must survive and render as in v1.0.
    // Known limit (documented): on a used instance, effSetProgram of the program it is ALREADY on is not visible
    // to the core (no program change), so a restored raw value equal to the user's own last edit loses to the
    // preset's view. Hosts restore sets into fresh instances, so that case is excluded here.
    if (tk::section("vst2-restore", 11 * 9)) {
        const std::vector<float> xs(x.begin(), x.begin() + (size_t)(kFs * 1.2));
        int bad = 0, cases = 0, total = 0;
        double worst = 0;
        for (int used = 0; used < 2; ++used)
            for (int prog = used ? 1 : 0; prog < 6; ++prog)
                for (size_t k = 0; k < sets.size(); ++k) {
                    if (!tk::mine(total++)) continue;
                    const float* p = sets[k].data();
                    std::unique_ptr<PluginCore> c(createPluginCore());
                    c->prepare(kFs, kBlock);
                    if (used) { // an instance the user already played with
                        c->setParam(pPunch, 0.93f);
                        c->setParam(pLegato, 1.f);
                        c->setParam(pHq, 0.f);
                        runAuto(c.get(), std::vector<float>(kBlock, 0.f), kBlock, {});
                    }
                    c->loadProgram(prog);
                    for (int i = 0; i < 10; ++i) c->setParam(i, p[i]);
                    runAuto(c.get(), std::vector<float>(kBlock, 0.f), kBlock, {});
                    int rawBad = 0;
                    for (int i = 0; i < 10; ++i) rawBad += c->param(i) != V10::snap(i, p[i]);
                    if (rawBad || !viewsConsistent(c.get())) {
                        ++bad;
                        std::printf("  VST2 restore prog %d set %d used %d: %d raw params overwritten\n", prog, (int)k, used, rawBad);
                    }
                    if (k == 0 || k == 4 || k == 5 || k == 6) {
                        worst = std::max(worst, maxDiff(refRender(p, xs, false), coreRender(c.get(), xs, false)));
                        ++cases;
                    }
                }
        std::printf("VST2 effSetProgram + per-param restore: %d of %d program/set cases changed, render max diff %.3g (%d renders)\n",
                    bad, total, worst, cases);
        TK_CHECK(bad == 0 && worst == 0.0, "VST2 restore after effSetProgram loses restored values");
        // a same-block preset load + host change of the same pair now keeps the host value too
        std::unique_ptr<PluginCore> c(createPluginCore());
        c->loadProgram(1);           // Bass VI: Attack .45
        c->setParam(pAttack, 0.3f);  // automation point = the value before the load
        octopussySyncViews(c.get());
        TK_CHECK(c->param(pAttack) == 0.3f && viewsConsistent(c.get()), "preset load + same-block automation");
    }

    // ---- the editor: pads, tooltips, preset browser, steady state, gestures
    if (tk::section("editor")) {
        struct Count : HostLink {
            int open = 0, bad = 0, edits = 0;
            void beginEdit(int) override { ++open; ++edits; }
            void performEdit(int, float) override { bad += open <= 0; }
            void endEdit(int) override { --open; }
        } host;
        std::unique_ptr<PluginCore> c(createPluginCore());
        c->host = &host;
        c->prepare(48000.0, 256);
        std::unique_ptr<gui::Editor> e(c->createEditor());
        e->renderFrame();
        const struct { int param, x, y; } pads[2] = {{pStereo, 50, 231}, {pHq, 110, 231}};
        for (const auto& p : pads) {
            const float was = c->param(p.param);
            e->simulatePress(p.x, p.y);
            e->simulateRelease();
            TK_CHECK(c->param(p.param) == 1.f - was, "pad of param %d does not switch", p.param);
            if (p.param == pHq) TK_CHECK(c->param(pQuality) == 0.f, "HQ pad did not reach Quality");
            e->undo();
            TK_CHECK(c->param(p.param) == was, "pad of param %d: no undo", p.param);
        }
        TK_CHECK(host.open == 0 && host.bad == 0 && host.edits >= 4, "pad gestures not balanced");
        // clicks on the octopus change no parameter
        std::vector<float> before;
        for (int i = 0; i < kNumParams; ++i) before.push_back(c->param(i));
        const int edits = host.edits;
        for (int k = 0; k < 20; ++k) { e->simulatePress(146, 66); e->simulateRelease(); e->simulateTicks(3); e->renderFrame(); }
        for (int i = 0; i < kNumParams; ++i) TK_CHECK(c->param(i) == before[i], "poking changed param %d", i);
        TK_CHECK(host.edits == edits, "poking sent edits to the host");
        for (int p = 0; p < c->numPrograms(); ++p) TK_CHECK(c->programCategory(p) != nullptr, "preset %d has no category", p);
        // every frame of a loud riff, and long after it: nothing outside its buffers, no allocation
        std::vector<float> x(48000 * 3, 0.f);
        for (int k = 0; k < 12; ++k) addNote(x, 48000.0, 82.41 * (1 + k % 3), (size_t)(k * 9600 + 100), 9600, 0.9);
        c->setParam(pOct2, 1.f); c->setParam(pOut, 1.f); c->setParam(pStereo, 1.f); c->setParam(pGrit, 1.f);
        long long allocs = 0;
        float inTop = 0.f, outTop = 0.f;
        Octopussy* eng = octopussyEngine(c.get());
        for (size_t at = 0; at + 1600 <= x.size(); at += 1600) {
            std::vector<float> l(x.begin() + (long)at, x.begin() + (long)at + 1600), rr = l;
            const float* src[2] = {l.data(), rr.data()};
            float* dst[2] = {l.data(), rr.data()};
            c->process(src, dst, 1600);
            inTop = std::max(inTop, eng->inLevel.load());
            outTop = std::max(outTop, eng->outLevel.load());
            e->simulateTicks(1);
            tk::AllocGuard guard;
            e->renderFrame();
            if (at > 48000) allocs += guard.count();
        }
        TK_CHECK(allocs == 0, "%lld allocations while painting", allocs);
        TK_CHECK(eng->overs.load() > 0 && inTop > 0.3f && outTop > 1.f, "level feeds: %d overs, in %.2f, out %.2f", eng->overs.load(), inTop, outTop);
        TK_CHECK(eng->inLevel.load() < 0.01f && eng->outLevel.load() < 0.1f, "level feeds stick after the riff");
    }

    // ---- 18h. editor edits of a panel control reach the host as edits of the hidden param it drives
    // (so Live shows an automation lane of the old param as overridden); raw automation that moves a
    // view makes the editor ask the host to refresh its parameter display (rate-limited)
    if (tk::section("editor-edits")) {
        struct FakeHost : HostLink {
            std::string log;
            int displays = 0;
            void beginEdit(int i) override { log += "b" + std::to_string(i) + " "; }
            void performEdit(int i, float v) override {
                char t[32];
                std::snprintf(t, sizeof t, "p%d=%.3f ", i, v);
                log += t;
            }
            void endEdit(int i) override { log += "e" + std::to_string(i) + " "; }
            void updateDisplay() override { ++displays; }
        } host;
        std::unique_ptr<PluginCore> c(createPluginCore());
        c->prepare(kFs, kBlock);
        c->host = &host;
        std::unique_ptr<gui::Editor> ed(c->createEditor());
        TK_CHECK(c->host != &host, "editor host link not installed");
        c->guiBegin(pPunch);
        c->guiSet(pPunch, 0.8f);
        c->guiEnd(pPunch);
        TK_CHECK(host.log == "b10 b5 p10=0.800 p5=0.100 e5 e10 ", "PUNCH edit sent as '%s'", host.log.c_str());
        TK_CHECK(std::fabs(c->param(pAttack) - 0.1f) < 1e-6f, "PUNCH edit did not set Attack at once");
        host.log.clear();
        c->guiBegin(pTone);
        c->guiSet(pTone, 0.5f);
        c->guiEnd(pTone);
        TK_CHECK(host.log == "b3 p3=0.500 e3 ", "plain edit sent as '%s'", host.log.c_str());
        // a preset whose raw value the view only approximates keeps it (Doom Drone Glide .70 under LEGATO on)
        host.log.clear();
        c->guiProgram(5);
        TK_CHECK(c->param(pGlide) == 0.7f && c->param(pLegato) == 1.f, "preset load through the host link changed Glide");
        // the editor frame: no sync while audio blocks arrive (deterministic), sync when idle
        runAuto(c.get(), std::vector<float>(kBlock, 0.f), kBlock, {});
        c->setParam(pPunch, 0.2f);  // host automation of the view, between blocks
        octopussyGuiFrame(c.get()); // audio ran since the last frame: the editor must not apply it
        TK_CHECK(c->param(pAttack) == 0.1f, "editor frame synced while audio runs");
        runAuto(c.get(), std::vector<float>(kBlock, 0.f), kBlock, {});
        TK_CHECK(std::fabs(c->param(pAttack) - 0.4f) < 1e-6f, "audio block did not apply the view");
        octopussyGuiFrame(c.get());
        c->setParam(pPunch, 0.6f);
        octopussyGuiFrame(c.get()); // no block since the last frame: idle, the editor syncs
        TK_CHECK(std::fabs(c->param(pAttack) - 0.2f) < 1e-6f, "idle editor frame did not sync");
        // raw automation moves a view -> one host display refresh, rate-limited
        host.displays = 0;
        for (int f = 0; f < 60; ++f) {
            c->setParam(pAttack, 0.01f * (float)(f % 30));
            octopussyGuiFrame(c.get());
        }
        for (int f = 0; f < 20; ++f) octopussyGuiFrame(c.get());
        TK_CHECK(host.displays >= 2 && host.displays <= 6, "host display refreshes: %d over 80 frames", host.displays);
        ed.reset();
        c->host = nullptr;
    }

    // ---- 18i. TONE leaving / returning to OPEN glides with live filter state (v1.0 switched a cold filter in: a click)
    if (tk::section("tone-open")) {
        std::vector<float> chord((size_t)(kFs * 2.0), 0.f);
        addHit(chord, kFs, 146.83, 0, chord.size(), 0.5, 0.4);
        addHit(chord, kFs, 220.0, 0, chord.size(), 0.4, 0.4);
        addHit(chord, kFs, 293.66, 0, chord.size(), 0.3, 0.4);
        auto maxStep = [](const std::vector<float>& y, size_t from) {
            double m = 0;
            for (size_t i = from + 1; i < y.size(); ++i) m = std::max(m, (double)std::fabs(y[i] - y[i - 1]));
            return m;
        };
        auto render = [&](const Events& ev) {
            std::unique_ptr<PluginCore> c(createPluginCore());
            c->setParam(pTone, 1.f);
            return coreRender(c.get(), chord, false, ev);
        };
        Events drag, round;
        for (int k = 0; k < 60; ++k) drag.push_back({(size_t)(kFs * 0.6) + (size_t)k * 768, {pTone, 0.99f - 0.01f * k}});
        for (int k = 0; k < 60; ++k) round.push_back({(size_t)(kFs * 0.6) + (size_t)k * 384, {pTone, k < 30 ? 1.f - 0.03f * k : 0.13f + 0.03f * (k - 30)}});
        round.push_back({(size_t)(kFs * 1.4), {pTone, 1.f}});
        const size_t from = (size_t)(kFs * 0.5);
        const double still = maxStep(render({}), from), sDrag = maxStep(render(drag), from), sRound = maxStep(render(round), from);
        std::printf("TONE from OPEN: max sample step still %.4f, hand drag %.4f, fast down/up through OPEN %.4f\n", still, sDrag, sRound);
        TK_CHECK(sDrag < 1.5 * still && sRound < 1.5 * still, "TONE clicks when it leaves or returns to OPEN");
    }
}

// =====================================================================================================
// PUNCH "ear check" proxy: more PUNCH = harder attacks (monotonic) and no clicks / overshoot at the top.
// =====================================================================================================
namespace {
struct Biquad {
    double a0, a1, a2, b1, b2, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    explicit Biquad(double f) {
        const double w = 2 * PI * f / kFs, c = std::cos(w), al = std::sin(w) / (2 * 0.7071), n = 1 + al;
        a0 = (1 + c) / 2 / n; a1 = -(1 + c) / n; a2 = (1 + c) / 2 / n; b1 = -2 * c / n; b2 = (1 - al) / n;
    }
    double tick(double x) { const double y = a0 * x + a1 * x1 + a2 * x2 - b1 * y1 - b2 * y2; x2 = x1; x1 = x; y2 = y1; y1 = y; return y; }
};
// HF content (4th-order high-pass at 2.5 kHz) peak, relative to the output peak (dB)
double hfPeakRel(const std::vector<float>& y, size_t a) {
    Biquad h1(2500), h2(2500);
    double pk = 0, hf = 0;
    for (size_t i = a; i < y.size(); ++i) {
        pk = std::max(pk, (double)std::fabs(y[i]));
        hf = std::max(hf, std::fabs(h2.tick(h1.tick(y[i]))));
    }
    return 20 * std::log10(hf / (pk + 1e-12) + 1e-12);
}
} // namespace

void punchTests() {
    std::unique_ptr<PluginCore> c(createPluginCore());
    c->prepare(kFs, kBlock);
    const int L = c->latencySamples();
    // (a) picked palm-muted chugs (16ths at 150 bpm): punch = peak 0-15 ms / rms 20-80 ms after each hit
    std::vector<float> chug((size_t)(kFs * 2.2), 0.f);
    std::vector<size_t> hits;
    for (int k = 0; k < 18; ++k) {
        if (k % 4 == 3) continue;
        const size_t p = 4800 + k * (size_t)(kFs * 0.1);
        hits.push_back(p);
        addHit(chug, kFs, 82.41, p, (size_t)(kFs * 0.095), 0.55, 22);
        addHit(chug, kFs, 123.47, p, (size_t)(kFs * 0.095), 0.42, 22);
    }
    // (b) the same rhythm with soft 4 ms onsets and no partials above 900 Hz: anything above 2.5 kHz the
    //     plugin puts out on these is a click it made itself
    std::vector<float> soft((size_t)(kFs * 2.2), 0.f);
    for (size_t p : hits)
        for (size_t i = 0; i < (size_t)(kFs * 0.095); ++i) {
            const double t = i / kFs, on = t < 0.004 ? 0.5 - 0.5 * std::cos(PI * t / 0.004) : 1.0;
            const double rem = 0.095 - t, off = rem < 0.006 ? rem / 0.006 : 1.0;
            double v = 0;
            for (int h = 1; h <= 7; ++h) v += std::sin(2 * PI * 82.41 * h * t) / h + std::sin(2 * PI * 123.47 * h * t) / h;
            soft[p + i] += (float)(0.25 * v * on * off * std::exp(-20 * t));
        }
    auto punchDb = [&](const std::vector<float>& y) {
        double s = 0;
        for (size_t p : hits) {
            const size_t a = p + L;
            double pk = 0;
            for (size_t i = a; i < a + (size_t)(kFs * 0.015); ++i) pk = std::max(pk, (double)std::fabs(y[i]));
            s += 20 * std::log10(pk + 1e-12) - tk::rmsDb(y, a + (size_t)(kFs * 0.02), a + (size_t)(kFs * 0.08));
        }
        return s / hits.size();
    };
    const float steps[5] = {0.f, 0.25f, 0.5f, 0.75f, 1.f};
    bool mono = true;
    double worstHf = -1e9, worstStep = 0, worstPeak = -1e9;
    int item = 0;
    if (!tk::section("punch", 6)) return;
    for (float dry : {0.f, 0.5f, 1.f})
        for (int hq = 0; hq <= 1; ++hq) {
            if (!tk::mine(item++)) continue;
            double pu[5], stepDef = 0, pkDef = 0;
            std::printf("punch dry %3.0f%% %s:", dry * 100, hq ? "HQ  " : "AUTO");
            auto setup = [&](float punch) {
                loadPreset(c.get(), 0);
                c->setParam(pDry, dry);
                c->setParam(pHq, (float)hq);
                c->setParam(pGateView, 0.f);
                c->setParam(pPunch, punch);
                c->reset();
            };
            setup(0.4f); // v1.0 default (Attack 30 %)
            {
                const auto y = tk::run(c.get(), soft);
                stepDef = tk::maxStep(y, L);
                pkDef = tk::peakAbs(y, L);
            }
            for (int s = 0; s < 5; ++s) {
                setup(steps[s]);
                pu[s] = punchDb(tk::run(c.get(), chug));
                std::printf(" %5.1f", pu[s]);
                // with dry guitar mixed in, dry and octave add up differently as the octave's attack moves
                if (s > 0 && pu[s] < pu[s - 1] - (dry > 0.f ? 0.5 : 0.2)) mono = false;
            }
            setup(1.f);
            const auto y = tk::run(c.get(), soft);
            const double hf = hfPeakRel(y, L), st = tk::maxStep(y, L) / stepDef, pk = 20 * std::log10(tk::peakAbs(y, L) / pkDef);
            std::printf(" dB | PUNCH 100 vs v1.0 default: HF %.1f dB below the peak, max step x%.2f, peak %+.1f dB\n", hf, st, pk);
            worstHf = std::max(worstHf, hf);
            worstStep = std::max(worstStep, st);
            worstPeak = std::max(worstPeak, pk);
            TK_CHECK(pu[4] - pu[0] > 1.0, "PUNCH range too small (%.1f dB) at dry %.1f", pu[4] - pu[0], dry);
        }
    TK_CHECK(mono, "PUNCH is not monotonic (more PUNCH must never soften the attack)");
    // the soft hits have nothing above 900 Hz: v1.1 put clicks at -28 dB there at every PUNCH setting
    TK_CHECK(worstHf < -45.0 && worstStep < 1.25 && worstPeak < 1.0,
             "PUNCH 100 adds clicks/overshoot: HF %+.1f dB, step x%.2f, peak %+.1f dB", worstHf, worstStep, worstPeak);
}

// =====================================================================================================
// v1.2: a regression test for every bug fixed (with the v1.1 figure), and the new parameters and presets.
// =====================================================================================================
namespace {
// sessions as v1.1 wrote them: program + 14 values (six factory presets, an edited one, one with hidden v1.0 values)
struct V11State { int program; float v[14]; };
const V11State kV11States[8] = {
    {0, {0.f, 1.f, 0.f, 1.f, 0.6f, 0.3f, 0.1f, 0.333f, 1.f, 0.5f, 0.399999976f, 0.0848700032f, 0.f, 1.f}},
    {1, {0.f, 1.f, 0.f, 0.85f, 0.85f, 0.45f, 0.05f, 0.333f, 1.f, 0.5f, 0.100000024f, 0.0848700032f, 0.f, 1.f}},
    {2, {0.f, 1.f, 0.f, 1.f, 0.6f, 0.05f, 0.f, 0.5f, 1.f, 0.5f, 0.899999976f, 0.150000006f, 0.f, 1.f}},
    {3, {1.f, 0.8f, 0.f, 0.75f, 0.4f, 0.2f, 0.1f, 0.333f, 1.f, 0.45f, 0.6f, 0.0848700032f, 0.f, 1.f}},
    {4, {1.f, 0.6f, 0.5f, 0.45f, 0.f, 0.3f, 0.1f, 0.333f, 1.f, 0.45f, 0.399999976f, 0.0848700032f, 0.f, 1.f}},
    {5, {0.5f, 1.f, 0.7f, 0.5f, 0.3f, 0.1f, 0.7f, 0.25f, 1.f, 0.45f, 0.8f, 0.0524999984f, 1.f, 1.f}},
    {0, {0.f, 1.f, 0.f, 1.f, 0.6f, 0.0850000083f, 0.1f, 0.764705896f, 0.f, 0.5f, 0.829999983f, 0.6f, 0.f, 0.f}},
    {1, {0.f, 1.f, 0.f, 0.85f, 0.85f, 0.8f, 0.3f, 0.1f, 1.f, 0.5f, 0.f, 0.0199999996f, 0.f, 1.f}},
};
std::vector<uint8_t> v11Bytes(const V11State& s) {
    std::vector<uint8_t> b(16 + 56);
    const uint32_t hdr[4] = {0x4C565354, 1, 14, (uint32_t)s.program};
    std::memcpy(b.data(), hdr, 16);
    std::memcpy(b.data() + 16, s.v, 56);
    return b;
}

double db(double v) { return 20 * std::log10(v + 1e-12); }
double hfPeakDb(const std::vector<float>& y, size_t a) { return hfPeakRel(y, a) + db(tk::peakAbs(y, a)); }

// two notes held for 2 s each with 4 ms attacks and nothing above 900 Hz: content above 2.5 kHz is made by the plugin
std::vector<float> softNotes() {
    std::vector<float> x((size_t)(kFs * 3), 0.f);
    const size_t len = (size_t)(kFs * 0.25);
    for (int k = 0; k < 10; ++k)
        for (size_t i = 0; i < len; ++i) {
            const double t = i / kFs, on = t < 0.004 ? 0.5 - 0.5 * std::cos(PI * t / 0.004) : 1.0, off = std::min(1.0, (0.25 - t) / 0.006);
            double v = 0;
            for (int h = 1; h <= 7; ++h) v += std::sin(2 * PI * 82.41 * h * t) / h + std::sin(2 * PI * 123.5 * h * t) / h;
            x[(size_t)(kFs * 0.3) + k * len + i] += (float)(0.15 * v * on * off);
        }
    return x;
}

// stereo run: returns left, fills right
std::vector<float> runStereo(PluginCore* c, const std::vector<float>& l, const std::vector<float>& r, std::vector<float>& outR) {
    std::vector<float> a(l), b(r);
    for (size_t p = 0; p < a.size(); p += kBlock) {
        const float* in[2] = {&a[p], &b[p]};
        float* out[2] = {&a[p], &b[p]};
        c->process(in, out, (int)std::min((size_t)kBlock, a.size() - p));
    }
    outR = b;
    return a;
}

// level (dB, mean and spread) of harmonic h of a gliding tone in y after the octave shift, against the source amplitude 1/h
void trackHarmonic(const std::vector<float>& y, const std::vector<double>& ph, int L, int h, double amp, size_t a, size_t b, double& mean, double& sd) {
    const size_t w = (size_t)(kFs * 0.030), hop = w / 2;
    double s = 0, s2 = 0;
    int n = 0;
    for (size_t p = a; p + w < b; p += hop, ++n) {
        double re = 0, im = 0, sw = 0;
        for (size_t i = 0; i < w; ++i) {
            const double g = 0.5 - 0.5 * std::cos(2 * PI * i / w), q = 0.5 * h * ph[p + i];
            re += g * y[p + i + L] * std::cos(q);
            im -= g * y[p + i + L] * std::sin(q);
            sw += g;
        }
        const double d = db(2 * std::sqrt(re * re + im * im) / sw / amp);
        s += d;
        s2 += d * d;
    }
    mean = s / n;
    sd = std::sqrt(std::max(0.0, s2 / n - mean * mean));
}
} // namespace

void v12Tests() {
    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    octo::Octopussy* eng = octopussyEngine(c);
    c->prepare(kFs, kBlock);
    const int L = c->latencySamples();
    auto fresh = [&](int preset, float gate) {
        loadPreset(c, preset);
        c->setParam(pGateView, gate);
        octopussySyncViews(c);
        c->reset();
    };

    // ---- 19. a chord picked again while it still rings: every pick restarts the octave
    if (tk::section("repicks")) {
        std::vector<float> x((size_t)(kFs * 4), 0.f);
        int picks = 0;
        for (int k = 0; k < 12; ++k, ++picks)
            for (double f : {82.41, 123.47, 164.81}) addHit(x, kFs, f * (1 + 0.0004 * (k % 3)), 4800 + (size_t)(k * kFs * 0.3), (size_t)(kFs * 1.5), 0.25, 1.0);
        fresh(0, 0.f);
        tk::run(c, x);
        int hit = 0;
        for (int k = 0; k < picks; ++k) {
            const double p = 4800 + k * kFs * 0.3;
            bool h = false;
            for (int j = 0; j < eng->onsetCount(); ++j) h = h || std::fabs((double)eng->onsetTime(j) - p) < 0.015 * kFs;
            hit += h;
        }
        std::printf("re-picks over the ringing chord: %d of %d found, %d onsets\n", hit, picks, eng->onsetCount());
        TK_CHECK(hit >= 10 && eng->onsetCount() <= picks, "re-picks missed (%d of %d) or false onsets (%d)", hit, picks, eng->onsetCount());
    }

    // ---- 20. one pick, two notes a semitone / tritone apart: their beating is not a new pick (v1.1: up to 15 onsets)
    if (tk::section("sustain")) {
        for (double f2 : {87.31, 116.54, 85.0}) {
            std::vector<float> x((size_t)(kFs * 3.8), 0.f);
            addHit(x, kFs, 82.41, 14400, x.size(), 0.35, 0.4);
            addHit(x, kFs, f2, 14400, x.size(), 0.35, 0.4);
            fresh(0, 0.f);
            tk::run(c, x);
            std::printf("held 82.4 + %.1f Hz: %d onset(s)\n", f2, eng->onsetCount());
            TK_CHECK(eng->onsetCount() == 1, "false onsets on a held chord: %d", eng->onsetCount());
        }
        // a chord choked by the hand, with the noise the fingers make: not a pick either
        std::vector<float> x((size_t)(kFs * 1.5), 0.f);
        for (double f : {82.41, 123.47}) addHit(x, kFs, f, 14400, x.size(), 0.4, 0.6);
        std::mt19937 g(5);
        std::uniform_real_distribution<float> u(-1, 1);
        const size_t m = (size_t)(kFs * 0.9);
        for (size_t i = m; i < x.size(); ++i) {
            const double t = (i - m) / kFs;
            x[i] = (float)(x[i] * std::exp(-t / 0.006) + 0.03 * u(g) * std::min(1.0, t / 0.002) * std::exp(-t / 0.008));
        }
        fresh(0, 0.f);
        tk::run(c, x);
        std::printf("chord choked by the hand: %d onset(s)\n", eng->onsetCount());
        TK_CHECK(eng->onsetCount() == 1, "a hand mute counts as a pick (%d onsets)", eng->onsetCount());
    }

    // ---- 21. no clicks at note changes. v1.1: LEGATO -17 dB, Doom Drone -33 dB, default -37 dB
    if (tk::section("clicks")) {
        const std::vector<float> x = softNotes();
        for (int mode = 0; mode < 3; ++mode) {
            fresh(mode == 2 ? 5 : 0, 0.f);
            if (mode == 1) c->setParam(pLegato, 1.f);
            octopussySyncViews(c);
            const double hf = hfPeakDb(tk::run(c, x), 0);
            std::printf("clicks at note changes, %-10s: %.1f dB above 2.5 kHz\n", mode == 0 ? "default" : mode == 1 ? "LEGATO" : "Doom Drone", hf);
            TK_CHECK(hf < -52.0, "the octave clicks at note changes (%.1f dB)", hf);
        }
    }

    // ---- 22. gate: switching it on is silent (v1.1: a step of 0.22), it only mutes (v1.1: -13 dB of treble while open)
    if (tk::section("gate")) {
        std::vector<float> x((size_t)(kFs * 2.5));
        for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(0.3 * std::sin(2 * PI * 220 * i / kFs));
        const size_t sw = (size_t)(kFs * 1.5) + 109; // the octave is at its peak
        for (int old = 0; old < 2; ++old) {
            fresh(0, 0.f);
            const auto y = runAuto(c, x, kBlock, {{sw, {old ? pGate : pGateView, 0.4f}}, {sw + 24000, {old ? pGate : pGateView, 0.f}}});
            const double still = tk::maxStep(y, sw - 9600, sw), step = tk::maxStep(y, sw, y.size());
            std::printf("gate switched on and off (%s): max step %.4f, before %.4f\n", old ? "Gate (old)" : "Gate", step, still);
            TK_CHECK(step < 1.2 * still, "switching the gate clicks (step %.4f)", step);
        }
        std::vector<float> n((size_t)(kFs * 3), 0.f);
        for (int k = 0; k < 6; ++k) { addHit(n, kFs, 82.41, 4800 + k * 19200, 19000, 0.35, 2.0); addHit(n, kFs, 123.47, 4800 + k * 19200, 19000, 0.3, 2.0); }
        fresh(0, 0.f);
        const auto off = tk::run(c, n);
        fresh(0, 0.f);
        c->setParam(pGate, 55.f / 60.f); // -35 dB
        const auto on = tk::run(c, n);
        double es = 0, ee = 0;
        for (size_t i = 0; i < on.size(); ++i) { es += off[i] * off[i]; ee += (on[i] - off[i]) * (on[i] - off[i]); }
        std::printf("open gate at -35 dB: differs from no gate by %.1f dB\n", 10 * std::log10(ee / es + 1e-20));
        TK_CHECK(ee < 1e-3 * es, "the open gate changes the sound (%.1f dB)", 10 * std::log10(ee / es));
        TK_CHECK(eng->gateOpen.load() >= 0.f && eng->gateOpen.load() <= 1.f, "gate display value");
        // and it closes: input 20 dB below the threshold
        std::vector<float> q((size_t)(kFs * 1.5));
        for (size_t i = 0; i < q.size(); ++i) q[i] = (float)(0.0018 * std::sin(2 * PI * 110 * i / kFs));
        fresh(0, 0.f);
        c->setParam(pGate, 55.f / 60.f);
        TK_CHECK(tk::rmsDb(tk::run(c, q), 24000, q.size()) < -100, "the gate does not close");
        TK_CHECK(eng->gateOpen.load() < 0.01f, "the gate display does not show it closed");
    }

    // ---- 23. bends and vibrato keep the upper partials (v1.1, 8th harmonic: bend -4.1 +- 8.9 dB, vibrato -2.5 +- 5.2 dB)
    if (tk::section("vibrato", 2)) for (int m = 0; m < 2; ++m) {
        if (!tk::mine(m)) continue;
        std::vector<float> x((size_t)(kFs * 3), 0.f);
        std::vector<double> ph(x.size());
        double p = 0;
        for (size_t i = 0; i < x.size(); ++i) {
            const double t = i / kFs, st = m ? 0.5 * std::sin(2 * PI * 5 * t) : 2 * std::min(1.0, std::max(0.0, (t - 1.5) / 0.2));
            ph[i] = p += 2 * PI * 196 * std::pow(2.0, st / 12) / kFs;
            double v = 0;
            for (int h = 1; h <= 16; ++h) v += std::sin(h * ph[i] + 0.37 * h * h) / h;
            x[i] = (float)(0.2 * v * std::min(1.0, t / 0.003));
        }
        fresh(0, 0.f);
        c->setParam(pFormant, 0.f);
        const auto y = tk::run(c, x);
        const size_t a = (size_t)(kFs * (m ? 0.8 : 1.45)), b = (size_t)(kFs * (m ? 2.6 : 1.8));
        for (int h : {2, 4, 8}) {
            double mean, sd;
            trackHarmonic(y, ph, L, h, 0.2 / h, a, b, mean, sd);
            std::printf("%s: harmonic %d at %+.1f dB +- %.1f\n", m ? "vibrato 50 cent" : "bend 2 semitones", h, mean, sd);
            TK_CHECK(std::fabs(mean) < 1.8 && sd < 1.5, "%s: harmonic %d flutters (%.1f +- %.1f dB)", m ? "vibrato" : "bend", h, mean, sd);
        }
        TK_CHECK(eng->onsetCount() == 1, "bend / vibrato counts as picks (%d)", eng->onsetCount());
    }

    // ---- 24. silence costs next to nothing (v1.1: 2.2-2.4 % of a core)
    if (tk::section("idle", 1, tk::Exclusive)) {
        fresh(0, 0.085f);
        std::vector<float> x((size_t)(kFs * 1), 0.f);
        addHit(x, kFs, 110, 100, 20000, 0.5, 2);
        tk::run(c, x);
        std::vector<float> a(kBlock), b(kBlock);
        const float* in[2] = {a.data(), b.data()};
        float* out[2] = {a.data(), b.data()};
        double best = 1e9;
        for (int r = 0; r < 6; ++r) {
            tk::CpuTimer tm;
            for (int k = 0; k < 375; ++k) {
                std::fill(a.begin(), a.end(), 0.f);
                std::fill(b.begin(), b.end(), 0.f);
                c->process(in, out, kBlock);
            }
            best = std::min(best, 100 * tm.seconds() / (375.0 * kBlock / kFs));
        }
        std::printf("cpu on silence: %.2f %%\n", best);
        TK_CHECK(best < 1.0, "silence costs %.2f %%", best);
    }

    // ---- 25. tail: after latency + tail nothing comes any more; silence clears the display
    if (tk::section("tail")) {
        for (double f : {44100.0, 48000.0, 96000.0}) {
            c->prepare(f, kBlock);
            fresh(0, 0.f);
            std::vector<float> x((size_t)(f * 1.5), 0.f);
            const size_t end = (size_t)(f * 0.8);
            for (size_t i = 0; i < end; ++i) x[i] = (float)(0.4 * std::sin(2 * PI * 110 * i / f));
            const auto y = tk::run(c, x);
            size_t last = 0;
            for (size_t i = 0; i < y.size(); ++i) if (std::fabs(y[i]) > 1e-4f) last = i;
            std::printf("tail at %.0f Hz: last output %.0f ms after the input ends, reported %.0f ms\n", f, 1000 * ((double)last - (double)end) / f, 1000.0 * c->tailSamples() / f);
            TK_CHECK((double)last <= (double)end + c->tailSamples(), "output after the reported tail");
        }
        float mx = -200.f;
        for (const auto& s : eng->spectrum) mx = std::max(mx, (float)s);
        TK_CHECK(mx < -120.f, "the spectrum display keeps %.0f dB on silence", mx);
        c->prepare(kFs, kBlock);
        fresh(0, 0.f);
        std::vector<float> x((size_t)kFs, 0.f);
        addHit(x, kFs, 110, 100, x.size(), 0.5, 1);
        const int q0 = eng->specSeq.load();
        tk::run(c, x);
        mx = -200.f;
        for (const auto& s : eng->spectrum) mx = std::max(mx, (float)s);
        TK_CHECK(mx > -40.f && eng->specSeq.load() > q0 + 10, "no spectrum for the editor");
        TK_CHECK(std::fabs(eng->strongestHz.load() / 110.0 - 1) < 0.03 || std::fabs(eng->strongestHz.load() / 220.0 - 1) < 0.03, "strongest partial %.1f Hz", eng->strongestHz.load());
        c->reset();
        mx = -200.f;
        for (const auto& s : eng->spectrum) mx = std::max(mx, (float)s);
        TK_CHECK(mx < -120.f, "reset() keeps the old spectrum");
    }

    // ---- 26. a preset or session loaded while audio runs: the audio thread must not put old view values back (v1.1: about 1 load in 4000)
    if (tk::section("load-race")) {
        std::atomic<bool> stop{false};
        std::atomic<unsigned> blocks{0};
        std::thread audio([&] {
            std::vector<float> a(32), b(32);
            const float* in[2] = {a.data(), b.data()};
            float* out[2] = {a.data(), b.data()};
            while (!stop.load()) { c->process(in, out, 32); blocks.fetch_add(1); }
        });
        std::mt19937 g(2);
        int bad = 0, n = 0;
        const double t0 = tk::now();
        while (tk::now() - t0 < 1.5) {
            const V11State& s = kV11States[g() % 6];
            if (n & 1) c->loadProgram(s.program);
            else { const auto st = v11Bytes(s); c->loadState(st.data(), st.size()); }
            const unsigned b0 = blocks.load(); // let the audio thread see it: one block under way, two new ones
            while (blocks.load() - b0 < 4 && tk::now() - t0 < 10) std::this_thread::yield();
            for (unsigned k = g() % 64; k > 0; --k) (void)tk::now(); // (the next load meets a block at any point)
            bool wrong = false;
            for (int i = 0; i < 14; ++i) wrong = wrong || std::fabs(c->param(i) - s.v[i]) > 1e-4f;
            bad += wrong;
            ++n;
        }
        stop = true;
        audio.join();
        std::printf("%d loads while audio runs: %d with wrong values\n", n, bad);
        // (the loading thread may be suspended in the middle of a load for longer than a block: very rare)
        TK_CHECK(bad <= 1 + n / 20000, "%d of %d loads were overwritten by the audio thread", bad, n);
    }

    // ---- 27. all sample rates sound the same (above 80 kHz the engine runs at a fraction of the rate)
    if (tk::section("rates", 5)) {
        const double rates[5] = {44100, 88200, 96000, 176400, 192000};
        auto level = [&](double f, double* tones) {
            c->prepare(f, kBlock);
            fresh(3, 0.f);
            c->setParam(pTone, 1.f);
            c->setParam(pDry, 0.f);
            std::vector<float> x((size_t)(f * 1.6), 0.f);
            addHit(x, f, 110.0, (size_t)(f * 0.1), x.size(), 0.5, 0.5);
            const auto y = tk::run(c, x);
            const std::vector<float> seg(y.begin() + (size_t)(f * 0.6), y.begin() + (size_t)(f * 1.4));
            for (int h = 0; h < 6; ++h) tones[h] = tk::toneDb(seg, 0, 55.0 * (h == 5 ? 16 : h + 1), f);
            TK_CHECK(eng->onsetCount() == 1 && std::fabs(eng->onsetTime(0) / f - 0.1) < 0.004, "onset at %.0f Hz: %d, %.4f s", f, eng->onsetCount(), eng->onsetTime(0) / f);
        };
        double ref[6];
        level(kFs, ref);
        for (int k = 0; k < 5; ++k) {
            if (!tk::mine(k)) continue;
            double t[6], d = 0;
            level(rates[k], t);
            for (int h = 0; h < 6; ++h) d = std::max(d, std::fabs(t[h] - ref[h]));
            std::printf("%.0f Hz against 48 kHz: partials within %.2f dB\n", rates[k], d);
            TK_CHECK(d < 0.6, "%.0f Hz sounds different (%.2f dB)", rates[k], d);
            // hostile input at this rate, both channels different, STEREO on
            fresh(0, 0.f);
            c->setParam(pStereo, 1.f);
            std::vector<float> l((size_t)(rates[k] * 1.5), 0.f), r;
            addHit(l, rates[k], 110.0, 100, l.size(), 0.4, 0.3);
            r = l;
            for (size_t i = 0; i < r.size(); ++i) r[i] *= -0.5f;
            const size_t at = (size_t)(rates[k] * 0.3);
            l[at] = std::nanf(""); r[at + 9] = INFINITY; l[at + 20] = 1e30f; r[at + 21] = -1e30f;
            std::vector<float> yr;
            const auto yl = runStereo(c, l, r, yr);
            TK_CHECK(tk::allFinite(yl) && tk::allFinite(yr), "non-finite output at %.0f Hz", rates[k]);
            TK_CHECK(tk::peakAbs(yl, (size_t)(rates[k] * 0.9)) < 2 && tk::rmsDb(yl, (size_t)(rates[k] * 0.9), yl.size()) > -40, "no recovery at %.0f Hz", rates[k]);
        }
        c->prepare(kFs, kBlock);
    }

    // ---- 28. STEREO
    if (tk::section("stereo")) {
        std::vector<float> l((size_t)(kFs * 2.5), 0.f), r(l.size(), 0.f), yr, y2r;
        for (int k = 0; k < 6; ++k) addHit(l, kFs, k & 1 ? 98.0 : 82.41, 4800 + k * 14400, 14300, 0.4, 2);
        // a mono track: exactly the same with STEREO on and off
        fresh(0, 0.f);
        const auto off = runStereo(c, l, l, yr);
        fresh(0, 0.f);
        c->setParam(pStereo, 1.f);
        const auto on = runStereo(c, l, l, y2r);
        TK_CHECK(maxDiff(off, on) == 0.0 && maxDiff(yr, y2r) == 0.0 && maxDiff(on, y2r) == 0.0, "STEREO changes a mono track");
        // opposite polarity: the mono octave cancels, the stereo octave does not
        std::vector<float> inv(l);
        for (auto& v : inv) v = -v;
        fresh(0, 0.f);
        const double mono = tk::rmsDb(runStereo(c, l, inv, yr), 12000, l.size());
        fresh(0, 0.f);
        c->setParam(pStereo, 1.f);
        const auto w = runStereo(c, l, inv, yr);
        const double wide = tk::rmsDb(w, 12000, l.size());
        std::printf("opposite polarity input: octave %.1f dB with STEREO off, %.1f dB on (mono input %.1f dB)\n", mono, wide, tk::rmsDb(off, 12000, l.size()));
        TK_CHECK(mono < -100 && wide > -40, "STEREO keeps no side signal");
        // different notes left and right: they stay on their side, the lows are in the middle
        std::vector<float> a(l.size(), 0.f), b(l.size(), 0.f);
        addHit(a, kFs, 146.8, 4800, a.size(), 0.4, 0.5);
        addHit(b, kFs, 220.0, 4800, b.size(), 0.4, 0.5);
        fresh(0, 0.f);
        c->setParam(pStereo, 1.f);
        const auto yl = runStereo(c, a, b, yr);
        const std::vector<float> sl(yl.begin() + 48000, yl.begin() + 96000), sr(yr.begin() + 48000, yr.begin() + 96000);
        const double hiSep = tk::toneDb(sl, 0, 73.4 * 5, kFs) - tk::toneDb(sr, 0, 73.4 * 5, kFs), loSep = tk::toneDb(sl, 0, 73.4, kFs) - tk::toneDb(sr, 0, 73.4, kFs);
        std::printf("left note: %.1f dB louder on the left at 367 Hz, %.1f dB at 73 Hz\n", hiSep, loSep);
        TK_CHECK(hiSep > 10 && std::fabs(loSep) < 8, "stereo image wrong (%.1f / %.1f dB)", hiSep, loSep);
        // switching it while a chord rings is clean
        fresh(0, 0.f);
        std::vector<float> still((size_t)(kFs * 2), 0.f);
        addHit(still, kFs, 146.8, 4800, still.size(), 0.4, 0.3);
        const auto s0 = tk::run(c, still);
        fresh(0, 0.f);
        const auto s1 = runAuto(c, still, kBlock, {{40000, {pStereo, 1.f}}, {70000, {pStereo, 0.f}}});
        TK_CHECK(maxDiff(s0, s1) == 0.0, "switching STEREO changes a mono track");
    }

    // ---- 29. GRIT and LOW CUT: useful over the whole range, never on the dry signal
    if (tk::section("grit")) {
        std::vector<float> x((size_t)(kFs * 2), 0.f);
        for (int k = 0; k < 4; ++k) { addHit(x, kFs, 82.41, 4800 + k * 21600, 21000, 0.4, 2); addHit(x, kFs, 123.47, 4800 + k * 21600, 21000, 0.3, 2); }
        double prev = -1e9, first = 0, level0 = 0, low0 = 0;
        for (int k = 0; k <= 4; ++k) {
            fresh(0, 0.f);
            c->setParam(pGrit, 0.25f * k);
            const auto y = tk::run(c, x);
            Biquad h1(1500), h2(1500);
            double e = 0;
            for (float v : y) { const double q = h2.tick(h1.tick(v)); e += q * q; }
            const double hf = 10 * std::log10(e / y.size() + 1e-20), lev = tk::rmsDb(y, 0, y.size());
            const double low = tk::toneDb(std::vector<float>(y.begin() + 36000, y.begin() + 48000), 0, 41.2, kFs);
            std::printf("GRIT %3d %%: level %.1f dB, above 1.5 kHz %.1f dB, 41 Hz %.1f dB\n", 25 * k, lev, hf, low);
            if (k == 0) { first = hf; level0 = lev; low0 = low; }
            else TK_CHECK(hf > prev + 1.0, "GRIT %d %% adds nothing over the step before", 25 * k);
            TK_CHECK(std::fabs(lev - level0) < 4.0 && std::fabs(low - low0) < 4.0, "GRIT %d %% changes the level by %.1f dB, the lows by %.1f dB", 25 * k, lev - level0, low - low0);
            prev = hf;
        }
        TK_CHECK(prev - first > 10, "GRIT range too small (%.1f dB)", prev - first);
        prev = 1e9;
        for (int k = 0; k <= 4; ++k) {
            fresh(0, 0.f);
            c->setParam(pLowCut, 0.25f * k);
            const auto y = tk::run(c, x);
            const double low = tk::toneDb(std::vector<float>(y.begin() + 36000, y.begin() + 48000), 0, 41.2, kFs);
            char t[32];
            c->formatParam(pLowCut, 0.25f * k, t, sizeof t);
            std::printf("LOW CUT %s: 41 Hz %.1f dB\n", t, low);
            TK_CHECK(low < prev - (k ? 0.2 : 0.0), "LOW CUT does nothing at %s", t);
            prev = low;
        }
        // the dry guitar passes untouched
        std::vector<float> y[2];
        for (int k = 0; k < 2; ++k) {
            fresh(0, 0.f);
            c->setParam(pDry, 1.f);
            c->setParam(pOct1, 0.f);
            c->setParam(pGrit, (float)k);
            c->setParam(pLowCut, (float)k);
            c->reset();
            y[k] = tk::run(c, x);
        }
        TK_CHECK(maxDiff(y[0], y[1]) < 1e-6, "GRIT / LOW CUT change the dry guitar");
    }

    // ---- 29b. STEREO treats both channels alike: swapped inputs give swapped outputs, and a guitar on the right is
    // heard as well as one on the left (the detector used to get 3/4 of the left channel and 1/4 of the right)
    if (tk::section("stereo-swap")) {
        // two parts that never pick together; the right one is a fifth higher
        std::vector<float> l((size_t)(kFs * 5), 0.f), r(l.size(), 0.f);
        std::vector<double> at[2];
        for (int k = 0; k < 11; ++k) {
            at[0].push_back(4800 + k * 19200);
            at[1].push_back(4800 + k * 19200 + 9600);
            addHit(l, kFs, k & 1 ? 98.0 : 82.41, (size_t)at[0].back(), 19000, 0.4, 3);
            addHit(r, kFs, k & 1 ? 146.8 : 123.5, (size_t)at[1].back(), 19000, 0.4, 3);
        }
        std::vector<float> ya[2], yb[2];
        int found[2][2] = {};
        for (int swap = 0; swap < 2; ++swap) {
            fresh(0, 0.f);
            c->setParam(pStereo, 1.f);
            c->reset();
            (swap ? yb : ya)[0] = runStereo(c, swap ? r : l, swap ? l : r, (swap ? yb : ya)[1]);
            for (int g = 0; g < 2; ++g)
                for (double p : at[g]) {
                    bool h = false;
                    for (int j = 0; j < eng->onsetCount(); ++j) h = h || std::fabs((double)eng->onsetTime(j) - p) < 0.015 * kFs;
                    found[swap][g] += h;
                }
        }
        const double d = std::max(maxDiff(ya[0], yb[1]), maxDiff(ya[1], yb[0]));
        std::printf("two guitars of 11 picks: left %d, right %d found; swapped %d and %d; swapped outputs differ by %.2g\n", found[0][0], found[0][1], found[1][0], found[1][1], d);
        TK_CHECK(d < 1e-5, "swapped inputs do not give swapped outputs (%.2g)", d);
        TK_CHECK(found[0][0] >= 9 && found[0][1] >= 9, "STEREO misses picks: left %d, right %d of 11", found[0][0], found[0][1]);
        // switching it while two different channels play
        fresh(0, 0.f);
        std::vector<float> sl(l), sr(r);
        for (size_t p = 0; p + kBlock <= sl.size(); p += kBlock) {
            const float* in[2] = {&sl[p], &sr[p]};
            float* out[2] = {&sl[p], &sr[p]};
            c->setParam(pStereo, (p / 30000) & 1 ? 1.f : 0.f);
            c->process(in, out, kBlock);
        }
        TK_CHECK(tk::allFinite(sl) && tk::allFinite(sr) && tk::peakAbs(sl) < 2 && tk::peakAbs(sr) < 2 && eng->onsetCount() <= 26, "switching STEREO: peaks %.2f / %.2f, %d note starts", tk::peakAbs(sl), tk::peakAbs(sr), eng->onsetCount());
    }

    // ---- 29c. the pick over a ringing string is an accent: at PUNCH 40 the fade-in used to swallow it (-2.7 dB, real guitar)
    if (tk::section("repick-accent")) {
        std::vector<float> x((size_t)(kFs * 4), 0.f);
        for (int k = 0; k < 12; ++k)
            for (double f : {82.41, 123.47, 164.81}) addHit(x, kFs, f * (1 + 0.0004 * (k % 3)), 4800 + (size_t)(k * kFs * 0.3), (size_t)(kFs * 1.5), 0.25, 1.0);
        fresh(0, 0.f);
        const auto y = tk::run(c, x);
        std::vector<double> head, rise;
        auto lev = [&](double at, double a, double b) { return tk::rmsDb(y, (size_t)(at + L + a * kFs), (size_t)(at + L + b * kFs)); };
        for (int k = 2; k < 12; ++k) {
            const double p = 4800 + k * kFs * 0.3;
            head.push_back(lev(p, 0, 0.012) - lev(p, 0.04, 0.09));
            rise.push_back(lev(p, 0, 0.012) - lev(p, -0.016, -0.004));
        }
        std::sort(head.begin(), head.end());
        std::sort(rise.begin(), rise.end());
        std::printf("re-pick at PUNCH 40: first 12 ms %+.1f dB against the note, %+.1f dB against the moment before (medians)\n", head[5], rise[5]);
        TK_CHECK(head[5] > -0.3 && rise[5] > 1.3, "a re-pick is no accent (%+.1f dB, rise %+.1f dB)", head[5], rise[5]);
    }

    // ---- 29d. the first part of the GRIT knob adds, it never takes away (it used to cost 3 dB at 2.5-5 kHz)
    if (tk::section("grit-low")) {
        // bright notes, new strings on a bridge pickup: partials up to 10 kHz that are not buried by the added ones
        std::vector<float> x((size_t)(kFs * 2), 0.f);
        for (int k = 0; k < 4; ++k)
            for (int h = 1; h * 164.8 < 10000; ++h)
                for (size_t i = 0; i < 21000; ++i) {
                    const double t = i / kFs;
                    x[4800 + k * 21600 + i] += (float)(0.12 * std::pow(h, -0.5) * std::exp(-2 * t) * std::min(1.0, (21000 - i) / 300.0) * std::sin(2 * PI * 164.8 * h * t + 2.4 * h * h));
                }
        const double edge[7] = {60, 150, 400, 1000, 2500, 5000, 9000};
        double ref[6] = {};
        for (float g : {0.f, 0.01f, 0.03f, 0.06f, 0.1f, 0.15f, 0.2f}) {
            fresh(0, 0.f);
            c->setParam(pGrit, g);
            c->reset();
            const auto y = tk::run(c, x);
            std::printf("GRIT %4.1f %%:", 100 * g);
            for (int b = 0; b < 6; ++b) {
                dsp::SVF h1, h2, l1, l2;
                h1.hp(edge[b], 0.7071, kFs); h2 = h1;
                l1.lp(edge[b + 1], 0.7071, kFs); l2 = l1;
                double e = 0;
                for (float v : y) { const double q = l2.tick(l1.tick(h2.tick(h1.tick(v)))); e += q * q; }
                const double d = 10 * std::log10(e / y.size() + 1e-20);
                if (g == 0.f) ref[b] = d;
                else {
                    std::printf(" %+.1f", d - ref[b]);
                    TK_CHECK(d - ref[b] > -1.0, "GRIT %.0f %% takes %.1f dB between %.0f and %.0f Hz", 100 * g, ref[b] - d, edge[b], edge[b + 1]);
                }
            }
            std::printf(" dB\n");
        }
        // switching it on and off under a low note makes no click
        std::vector<float> s((size_t)(kFs * 2), 0.f);
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float)(0.3 * std::sin(2 * PI * 220 * i / kFs) * std::min(1.0, i / 2400.0));
        fresh(0, 0.f);
        std::vector<float> d = tk::run(c, s);
        fresh(0, 0.f);
        const auto y = runAuto(c, s, kBlock, {{48000, {pGrit, 0.01f}}, {72000, {pGrit, 0.f}}});
        for (size_t i = 0; i < d.size(); ++i) d[i] = y[i] - d[i];
        const double click = hfPeakDb(d, 40000);
        std::printf("GRIT switched to 1 %% and off: %.1f dB above 2.5 kHz\n", click);
        TK_CHECK(click < -50, "GRIT clicks when it starts (%.1f dB)", click);
    }

    // ---- 29e. STEREO spreads its four transforms: never two in one sample (peak load with small blocks at high rates)
    if (tk::section("stages")) {
        for (int st = 0; st < 2; ++st) for (int q = 0; q < 2; ++q) {
            fresh(0, 0.f);
            c->setParam(pHq, (float)q);
            c->setParam(pStereo, (float)st);
            octopussySyncViews(c);
            c->reset();
            std::vector<float> l((size_t)(kFs * 0.9), 0.f), r(l.size(), 0.f);
            addHit(l, kFs, 110.0, 1000, l.size(), 0.4, 0.5);
            addHit(r, kFs, 164.8, 1000, r.size(), 0.4, 0.5);
            int most = 0, sum = 0;
            for (size_t i = 0; i < l.size(); ++i) {
                const float* in[2] = {&l[i], &r[i]};
                float* out[2] = {&l[i], &r[i]};
                const int was = eng->debugTransforms;
                c->process(in, out, 1);
                if (i > kFs * 0.3) { most = std::max(most, eng->debugTransforms - was); sum += eng->debugTransforms - was; }
            }
            std::printf("%s, STEREO %s: %d transforms in 0.6 s, at most %d in one sample\n", q ? "HQ" : "MIX", st ? "on" : "off", sum, most);
            TK_CHECK(most == 1 && sum > (st ? 80 : 40), "%d transforms in one sample, %d in all", most, sum);
        }
    }

    // ---- 29f. the -1 and -2 meters are levels on the scale of IN (they used the scale of the arms and stood at full)
    if (tk::section("meters")) {
        std::unique_ptr<PluginCore> p(createPluginCore());
        p->prepare(kFs, kBlock);
        int lit[3][3] = {}; // run, row
        for (int k = 0; k < 3; ++k) {
            loadPreset(p.get(), 0);
            p->setParam(pOct1, k == 1 ? 0.25f : 1.f);
            p->setParam(pOct2, k == 2 ? 0.25f : 1.f);
            p->reset();
            std::vector<float> x((size_t)(kFs * 1.2), 0.f);
            addHit(x, kFs, 196.0, 4800, x.size(), 0.5, 0.2); // its octave lands in the band where the arms are full first
            std::unique_ptr<gui::Editor> e(p->createEditor());
            const std::vector<uint32_t>* px = nullptr;
            for (size_t at = 0; at + 1600 <= x.size(); at += 1600) {
                std::vector<float> a(x.begin() + (long)at, x.begin() + (long)at + 1600), b = a;
                const float* in[2] = {a.data(), b.data()};
                float* out[2] = {a.data(), b.data()};
                p->process(in, out, 1600);
                e->simulateTicks(1);
                px = &e->renderFrame();
            }
            const int scale = e->width() / 400, x0 = gui::layout::kReadout.x0 + 22;
            for (int row = 0; row < 3; ++row)
                for (int s = 0; s < 13; ++s) { // 13 segments, 6 px apart; unlit ones are nearly black
                    const uint32_t v = (*px)[(size_t)((62 + 10 * row) * scale * e->width() + (x0 + s * 6 + 2) * scale)];
                    lit[k][row] += std::max((v >> 16) & 255, v & 255) > 0x60;
                }
        }
        std::printf("meters of 13: -1 %d, -2 %d, IN %d; OCT -1 at 25 %%: %d; OCT -2 at 25 %%: %d\n", lit[0][0], lit[0][1], lit[0][2], lit[1][0], lit[2][1]);
        TK_CHECK(lit[0][0] > 3 && lit[0][0] < 13 && lit[0][1] > 3 && lit[0][1] < 13, "octave meters pinned or dead (%d, %d)", lit[0][0], lit[0][1]);
        TK_CHECK(lit[0][0] <= lit[0][2] && lit[0][1] <= lit[0][2], "octave meters above the input (%d, %d, %d)", lit[0][0], lit[0][1], lit[0][2]);
        TK_CHECK(lit[1][0] < lit[0][0] && lit[2][1] < lit[0][1], "octave meters do not follow the knobs");
    }

    // ---- 30. sessions written by v1.1: same preset, same 14 values, the v1.2 parameters at their old sound
    if (tk::section("v11-states")) {
        for (int k = 0; k < 8; ++k) {
            const V11State& s = kV11States[k];
            for (int way = 0; way < 2; ++way) {
                std::unique_ptr<PluginCore> p(createPluginCore());
                p->prepare(kFs, kBlock);
                if (way == 0) { // chunk, into an instance that plays another v1.2 preset
                    p->loadProgram(9);
                    p->setParam(pStereo, 1.f);
                    p->setParam(pDrop, dropValue(5));
                    runAuto(p.get(), std::vector<float>(kBlock, 0.f), kBlock, {});
                    const auto st = v11Bytes(s);
                    TK_CHECK(p->loadState(st.data(), st.size()), "v1.1 state rejected");
                } else {        // VST2 without chunks: program, then the 14 values it knew
                    p->loadProgram(s.program);
                    for (int i = 0; i < 14; ++i) p->setParam(i, s.v[i]);
                }
                for (int b = 0; b < 3; ++b) runAuto(p.get(), std::vector<float>(kBlock, 0.f), kBlock, {});
                int bad = 0;
                for (int i = 0; i < 14; ++i) bad += p->param(i) != s.v[i];
                TK_CHECK(bad == 0, "v1.1 state %d (way %d): %d values changed", k, way, bad);
                TK_CHECK(p->currentProgram() == s.program, "v1.1 state %d: preset %d instead of %d", k, p->currentProgram(), s.program);
                TK_CHECK(p->param(pGrit) == 0.f && p->param(pLowCut) == 0.f && p->param(pStereo) == 0.f && p->param(pDrop) == 1.f, "v1.1 state %d: new parameters not neutral", k);
            }
        }
        // the first six presets are the ones v1.1 had, in name, order and values
        static const char* const names[6] = {"Baritone", "Bass VI", "Tight Chug", "Octave Blend", "Sub Monster", "Doom Drone"};
        for (int k = 0; k < 6; ++k) {
            TK_CHECK(std::strcmp(c->programName(k), names[k]) == 0, "preset %d is now '%s'", k, c->programName(k));
            for (int i = 0; i < 14; ++i) TK_CHECK(std::fabs(c->programValue(k, i) - kV11States[k].v[i]) < 1e-6f, "preset %d value %d changed", k, i);
        }
    }

    // ---- 31. presets: audible, no two alike, new ones near the level of the input
    if (tk::section("preset-levels")) {
        std::vector<float> x((size_t)(kFs * 3), 0.f);
        for (int k = 0; k < 7; ++k) {
            const double f = k % 3 == 2 ? 98.0 : 73.42;
            addHit(x, kFs, f, 4800 + k * 18000, 17600, 0.4, k % 2 ? 14 : 2);
            addHit(x, kFs, f * 1.498, 4800 + k * 18000, 17600, 0.3, k % 2 ? 14 : 2);
        }
        // levels above 60 Hz: what a speaker of ordinary size plays back
        auto level = [](const std::vector<float>& y) {
            Biquad h(60);
            double e = 0;
            for (float v : y) { const double q = h.tick(v); e += q * q; }
            return 10 * std::log10(e / y.size() + 1e-20);
        };
        const double in = level(x);
        std::vector<std::vector<float>> ys;
        for (int p = 0; p < c->numPrograms(); ++p) {
            loadPreset(c, p);
            c->reset();
            ys.push_back(tk::run(c, x));
            const double d = level(ys.back()) - in, pk = db(tk::peakAbs(ys.back()));
            std::printf("preset %-14s %+.1f dB against the input, peak %.1f dBFS\n", c->programName(p), d, pk);
            TK_CHECK(d > -6 && d < 4, "preset %s is %+.1f dB against the input", c->programName(p), d);
        }
        for (size_t a = 0; a < ys.size(); ++a)
            for (size_t b = 6; b < ys.size(); ++b)
                if (a < b) TK_CHECK(maxDiff(ys[a], ys[b]) > 0.02, "presets %s and %s sound alike", c->programName((int)a), c->programName((int)b));
    }
}

void dropTests() {
    std::unique_ptr<PluginCore> core(createPluginCore());
    PluginCore* c = core.get();
    octo::Octopussy* eng = octopussyEngine(c);
    c->prepare(kFs, kBlock);
    const int L = c->latencySamples();
    auto fresh = [&](int preset, int drop) {
        loadPreset(c, preset);
        c->setParam(pGateView, 0.f);
        c->setParam(pDrop, dropValue(drop));
        octopussySyncViews(c);
        c->reset();
    };

    // ---- 32. everything from before DROP is an octave, with exactly the old ratios
    if (tk::section("drop-old")) {
        for (int p = 0; p < 14; ++p) TK_CHECK(c->programValue(p, pDrop) == 1.f, "preset %s is no octave", c->programName(p));
        TK_CHECK(c->info(pDrop).defaultValue == 1.f && c->legacyValue(pDrop) == 1.f && dropSemis(1.f) == 12, "an old session is no octave");
        TK_CHECK(dropRatio(12) == 0.5 && 0.5 * dropRatio(12) == 0.25, "the octave is not exact");
        for (int n = 1; n <= 12; ++n) {
            char b[32];
            c->setParam(pDrop, dropValue(n));
            TK_CHECK(dropSemis(c->param(pDrop)) == n, "step %d reads as %d", n, dropSemis(c->param(pDrop)));
            c->formatParam(pDrop, c->param(pDrop), b, sizeof b);
            TK_CHECK(std::atoi(b) == -n, "step %d shows '%s'", n, b);
        }
    }

    // ---- 33. both voices at every step: the first n semitones down, the second an octave below it
    if (tk::section("drop", 2)) for (int hq = 0; hq < 2; ++hq) {
        if (!tk::mine(hq)) continue;
        double worst = 0, off = 1e9;
        for (int n = 1; n <= 12; ++n) {
            fresh(0, n);
            c->setParam(pQuality, hq ? 1.f : 0.5f);
            c->setParam(pFormant, 0.f);
            c->setParam(pOct2, 1.f);
            c->reset();
            std::vector<float> x((size_t)(kFs * 2.2));
            for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(0.2 * std::sin(2 * PI * 440 * i / kFs));
            const auto y = tk::run(c, x);
            const std::vector<float> seg(y.begin() + (long)(kFs * 0.7), y.end());
            for (int o = 0; o < 2; ++o) {
                const double f = 440 * std::pow(2.0, -n / 12.0) / (o + 1), at = tk::toneDb(seg, 0, f, kFs);
                worst = std::max(worst, std::fabs(at - db(0.2)));
                // 10 cents beside it there is clearly less: the pitch is right
                for (double e : {-10.0, 10.0}) off = std::min(off, at - tk::toneDb(seg, 0, f * std::pow(2.0, e / 1200.0), kFs));
            }
        }
        std::printf("DROP 1..12, %s: both voices within %.2f dB of the input, 10 cents beside them at least %.1f dB less\n", hq ? "HQ" : "MIX", worst, off);
        TK_CHECK(worst < 0.5, "a voice is missing or at the wrong pitch (%.1f dB)", worst);
        TK_CHECK(off > 2.0, "a voice is out of tune (%.1f dB)", off);
    }

    // ---- 34. DROP while notes ring: no click, no hole, and it starts with the note it was set at
    if (tk::section("drop-change")) {
        std::vector<float> x((size_t)(kFs * 3));
        for (size_t i = 0; i < x.size(); ++i) {
            double v = 0;
            for (int h = 1; h <= 7; ++h) v += std::sin(2 * PI * 110 * h * i / kFs) / h;
            x[i] = (float)(0.2 * v * std::min(1.0, i / 2400.0));
        }
        for (int hq = 0; hq < 2; ++hq) for (int mode = 0; mode < 3; ++mode) {
            Events ev;
            if (mode == 0) ev = {{72000, {pDrop, dropValue(5)}}};
            if (mode == 1) for (int k = 0; k < 12; ++k) ev.push_back({(size_t)(60000 + k * 1931), {pDrop, dropValue(12 - k)}}); // a hand over the frets
            if (mode == 2) for (int k = 0; k < 60; ++k) ev.push_back({(size_t)(60000 + k * 480), {pDrop, dropValue(k & 1 ? 12 : 1)}});
            fresh(0, 12);
            c->setParam(pQuality, hq ? 1.f : 0.5f);
            c->setParam(pOct2, 0.5f);
            c->reset();
            const auto y = runAuto(c, x, kBlock, ev);
            const double hf = hfPeakDb(y, 0);
            double low = 1e9;
            for (size_t p = 48000; p + 1440 < y.size(); p += 480) low = std::min(low, tk::rmsDb(y, p, p + 1440));
            low -= tk::rmsDb(y, 48000, 60000);
            std::printf("%s, DROP %s: %.1f dB above 2.5 kHz, quietest 30 ms %+.1f dB\n", hq ? "HQ" : "MIX", mode == 0 ? "12 > 5" : mode == 1 ? "12 .. 1" : "1 / 12 every 10 ms", hf, low);
            TK_CHECK(hf < -52.0, "changing DROP clicks (%.1f dB)", hf);
            if (mode < 2) TK_CHECK(low > -6.0, "changing DROP makes a hole (%.1f dB)", low);
        }
        // four notes, DROP set exactly where the third one begins
        std::vector<float> n((size_t)(kFs * 2), 0.f);
        for (int k = 0; k < 4; ++k) addHit(n, kFs, 220.0, 4800 + (size_t)k * 19200, 19200, 0.4, 1.0);
        fresh(0, 12);
        const auto y = runAuto(c, n, kBlock, {{4800 + 2 * 19200, {pDrop, dropValue(5)}}});
        for (int k = 0; k < 4; ++k) for (int part = 0; part < 2; ++part) { // the first and the last 80 ms of each note
            const size_t a = (size_t)(4800 + k * 19200 + L + (part ? 15000 : 400));
            const std::vector<float> s(y.begin() + (long)a, y.begin() + (long)a + 3840);
            const double oct = tk::toneDb(s, 0, 110.0, kFs), fourth = tk::toneDb(s, 0, 220.0 * dropRatio(5), kFs);
            TK_CHECK((k < 2 ? oct - fourth : fourth - oct) > 6.0, "note %d, %s: octave %.1f dB, DROP 5 %.1f dB", k, part ? "end" : "start", oct, fourth);
        }
        // the host block size changes nothing
        Events ev;
        for (int k = 1; k < 8; ++k) ev.push_back({(size_t)(k * 9001), {pDrop, dropValue(1 + (k * 5) % 12)}});
        fresh(0, 7);
        const auto y1 = runAuto(c, n, 1, ev);
        fresh(0, 7);
        TK_CHECK(maxDiff(y1, runAuto(c, n, 4096, ev)) < 1e-5, "DROP depends on the host block size");
    }

    // ---- 35. a single palm mute keeps its pick at a low PUNCH (the slow fade-in was longer than the hit: up to 15 dB softer
    //          than in v1.1); notes that ring are not touched
    if (tk::section("short-hits")) {
        auto hits = [](double fs, double dec) {
            std::vector<float> x((size_t)(fs * 2.4), 0.f);
            for (int k = 0; k < 4; ++k) for (double f : {82.41, 123.47}) addHit(x, fs, f, (size_t)(fs * (0.1 + 0.55 * k)), (size_t)(fs * 0.5), 0.3, dec);
            return x;
        };
        for (double fs : {48000.0, 192000.0}) {
            c->prepare(fs, kBlock);
            const int lat = c->latencySamples();
            const auto mute = hits(fs, 30), ring = hits(fs, 1.0);
            for (int preset = 0; preset < 2; ++preset) {
                std::vector<float> m[2], r[2];
                double pick[2] = {};
                for (int on = 0; on < 2; ++on) {
                    eng->percAccent = on ? octo::Octopussy().percAccent : 0.0;
                    fresh(preset, 12);
                    m[on] = tk::run(c, mute);
                    fresh(preset, 12);
                    r[on] = tk::run(c, ring);
                    for (int k = 0; k < 4; ++k) {
                        const size_t a = (size_t)(fs * (0.1 + 0.55 * k)) + (size_t)lat;
                        pick[on] += (tk::rmsDb(m[on], a, a + (size_t)(0.015 * fs)) - tk::rmsDb(m[on], a + (size_t)(0.04 * fs), a + (size_t)(0.09 * fs))) / 4;
                    }
                }
                std::printf("%s, %.0f kHz: pick of a palm mute %+.1f dB over its body, without the accent %+.1f dB\n", c->programName(preset), fs / 1000, pick[1], pick[0]);
                TK_CHECK(pick[1] - pick[0] > 2.0, "a palm mute loses its pick (%+.1f dB, %+.1f dB without the accent)", pick[1], pick[0]);
                TK_CHECK(maxDiff(r[0], r[1]) == 0.0, "the accent of short hits changes notes that ring");
            }
        }
        c->prepare(kFs, kBlock);
        const auto mute = hits(kFs, 30);
        fresh(0, 12);
        const auto y1 = runAuto(c, mute, 1, {});
        fresh(0, 12);
        TK_CHECK(maxDiff(y1, runAuto(c, mute, 4096, {})) < 1e-5, "the accent depends on the host block size");

    }

    // ---- 36. four palm mutes in a fast run: the next pick is not the body of the first one, which starts like a hit that
    //          stands alone (it came 5 to 8 dB too soft)
    if (tk::section("short-run", 3)) for (int part = 0; part < 3; ++part) {
        if (!tk::mine(part)) continue;
        const double fs = part == 0 ? 44100.0 : part == 1 ? 48000.0 : 192000.0;
        for (double gapMs : {50.0, 62.5, 70.0}) for (double dec : {30.0, 1.0}) {
            c->prepare(fs, kBlock);
            const size_t lat = (size_t)c->latencySamples(), first = (size_t)(fs * 0.1), gap = (size_t)(fs * gapMs / 1000);
            std::vector<float> alone((size_t)(fs * 0.9), 0.f), run = alone;
            for (double f : {82.41, 123.47}) {
                addHit(alone, fs, f, first, (size_t)(fs * 0.3), 0.3, dec);
                for (int k = 0; k < 4; ++k) addHit(run, fs, f, first + (size_t)k * gap, k < 3 ? gap : (size_t)(fs * 0.3), 0.3, dec);
            }
            for (int preset = 0; preset < 2; ++preset) {
                auto pick = [&](const std::vector<float>& x, double accent) {
                    eng->percAccent = accent;
                    fresh(preset, 12);
                    const auto y = tk::run(c, x);
                    eng->percAccent = octo::Octopussy().percAccent;
                    return tk::rmsDb(y, first + lat, first + lat + (size_t)(0.017 * fs));
                };
                const double on = octo::Octopussy().percAccent, a = pick(alone, on), r = pick(run, on), none = pick(run, 0.0);
                if (dec > 2.0) {
                    std::printf("%s, %.0f kHz, mutes %.1f ms apart: first hit %+.1f dB against a single one, without the accent %+.1f dB\n", c->programName(preset), fs / 1000, gapMs, r - a, none - a);
                    TK_CHECK(r - a > -1.5, "the first mute of a fast run is %.1f dB softer than a single one", a - r);
                    TK_CHECK(r - none > 1.0, "the first mute of a fast run has no accent (%+.1f dB)", r - none);
                } else TK_CHECK(std::fabs(r - none) < 0.1, "a fast run of ringing notes gets an accent (%+.1f dB)", r - none);
            }
        }
        c->prepare(kFs, kBlock);
        if (part > 0) continue;
        std::vector<float> run((size_t)(kFs * 0.9), 0.f);
        for (int k = 0; k < 4; ++k) addHit(run, kFs, 82.41, 4800 + (size_t)k * 3000, 3000, 0.3, 30);
        fresh(1, 12);
        const auto y2 = runAuto(c, run, 1, {});
        fresh(1, 12);
        TK_CHECK(maxDiff(y2, runAuto(c, run, 4096, {})) < 1e-5, "the accent in a fast run depends on the host block size");
    }

    // ---- 37. a double start: the pick touches the string, 24 to 32 ms later the note sounds. Both are found now, v1.1 found
    //          one. The note must not get a soft start of its own (4 to 10 dB too soft), and PUNCH must still move a plain pick
    if (tk::section("double-start", 4)) for (int part = 0; part < 4; ++part) {
        if (!tk::mine(part)) continue;
        const double fs = part == 0 ? 44100.0 : part == 1 ? 48000.0 : part == 2 ? 96000.0 : 192000.0;
        c->prepare(fs, kBlock);
        const size_t lat = (size_t)c->latencySamples(), gapN = (size_t)(fs * 0.55), first = (size_t)(fs * 0.15);
        auto notes = [&](double touchMs, double hitMs = 0) { // hitMs: a short muted hit that much before the touch
            std::vector<float> x((size_t)(fs * 1.9), 0.f);
            for (size_t k = 0; k < 3; ++k) for (double f : {82.41, 123.47}) {
                const size_t at = first + k * gapN;
                if (touchMs > 0) addHit(x, fs, 5 * f, at - (size_t)(fs * touchMs / 1000), (size_t)(fs * touchMs / 1000), 0.02, 40);
                if (hitMs > 0) addHit(x, fs, 5 * f, at - (size_t)(fs * (touchMs + hitMs) / 1000), (size_t)(fs * 0.012), 0.24, 60);
                addHit(x, fs, f, at, (size_t)(fs * 0.45), 0.3, 1.5);
            }
            return x;
        };
        auto start = [&](const std::vector<float>& y) {
            double s = 0;
            for (size_t k = 0; k < 3; ++k) s += tk::rmsDb(y, first + k * gapN + lat, first + k * gapN + lat + (size_t)(0.02 * fs)) / 3;
            return s;
        };
        const auto plain = notes(0);
        for (int preset = 0; preset < 2; ++preset) {
            auto run = [&](const std::vector<float>& x, float punch) {
                fresh(preset, 0.f);
                c->setParam(pPunch, punch);
                octopussySyncViews(c);
                c->reset();
                return tk::run(c, x);
            };
            const double knob = start(run(plain, 1.f)) - start(run(plain, 0.4f)), knob0 = start(run(plain, 1.f)) - start(run(plain, 0.f));
            TK_CHECK(knob > 2.0 && knob0 > knob + 1.5, "PUNCH does not move a plain pick (%.1f dB at 40, %.1f dB at 0)", knob, knob0);
            for (double touchMs : {24.0, 28.0, 32.0}) {
                const auto x = notes(touchMs);
                const auto hard = run(x, 1.f);
                const int found = eng->onsetCount();
                const auto mid = run(x, 0.4f), soft = run(x, 0.f);
                const double l40 = start(hard) - start(mid), l0 = start(hard) - start(soft);
                std::printf("%s, %.1f kHz, touch %.0f ms before the note, %d starts: the note loses %.1f dB at PUNCH 40, %.1f dB at 0 (a plain pick %.1f / %.1f)\n", c->programName(preset), fs / 1000, touchMs, found, l40, l0, knob, knob0);
                TK_CHECK(found == 6, "%d starts instead of 6", found);
                TK_CHECK(l40 < 1.5 && l0 < 3.0, "the second half of a double start swells in (%.1f dB at PUNCH 40, %.1f dB at 0)", l40, l0);
                TK_CHECK(tk::maxStep(soft, lat, soft.size()) < 1.2 * tk::maxStep(hard, lat, hard.size()), "a double start clicks");
            }
            // A short hit just before hides the touch from the level rule of v1.1: it fires only after the note has started,
            // and v1.1 then looked back to the touch. So the note is the second half here too.
            for (double touchMs : {24.0, 28.0, 32.0}) {
                const auto x = notes(touchMs, 46);
                const auto hard = run(x, 1.f), mid = run(x, 0.4f), soft = run(x, 0.f);
                const double l40 = start(hard) - start(mid), l0 = start(hard) - start(soft);
                std::printf("%s, %.1f kHz, a hit 46 ms before the touch, %.0f ms: the note loses %.1f dB at PUNCH 40, %.1f dB at 0\n", c->programName(preset), fs / 1000, touchMs, l40, l0);
                TK_CHECK(l40 < 1.5 && l0 < 3.0, "the note after a late trigger swells in (%.1f dB at PUNCH 40, %.1f dB at 0)", l40, l0);
            }
        }
        const auto x = notes(36.0);
        fresh(1, 0.f);
        const auto y1 = runAuto(c, x, 1, {});
        fresh(1, 0.f);
        TK_CHECK(maxDiff(y1, runAuto(c, x, 4096, {})) < 1e-5, "a double start depends on the host block size");
        c->prepare(kFs, kBlock);
    }

    // ---- 38. DROP on the panel: every fret is its semitone, the wheel steps, a right-click goes back, undo works
    if (tk::section("drop-panel")) {
        std::unique_ptr<PluginCore> p(createPluginCore());
        p->prepare(kFs, kBlock);
        std::unique_ptr<gui::Editor> e(p->createEditor());
        e->renderFrame();
        for (int n = 1; n <= 12; ++n) {
            e->simulatePress(46 + (n - 1) * 6 + 2, 217);
            e->simulateRelease();
            TK_CHECK(dropSemis(p->param(pDrop)) == n, "fret %d sets %d semitones", n, dropSemis(p->param(pDrop)));
        }
        e->simulatePress(46 + 4 * 6 + 2, 217);
        e->simulateRelease();
        e->simulateWheel(80, 217, 1.f);
        TK_CHECK(dropSemis(p->param(pDrop)) == 6, "one notch of the wheel goes from 5 to %d", dropSemis(p->param(pDrop)));
        e->undo();
        TK_CHECK(dropSemis(p->param(pDrop)) == 5, "undo goes to %d", dropSemis(p->param(pDrop)));
        e->simulateRightClick(80, 217);
        TK_CHECK(dropSemis(p->param(pDrop)) == 12, "a right-click goes to %d", dropSemis(p->param(pDrop)));
    }
}
