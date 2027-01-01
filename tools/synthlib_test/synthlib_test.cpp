// synthlib_test.cpp - objective tests for the header-only DSP library (common/synth, common/dsp).
//
// Build & run (from the repo root; the same command works on Windows and Linux):
//   g++ -std=c++17 -O2 -Wall -Wextra -pthread -I common tools/synthlib_test/synthlib_test.cpp -o build/synthlib_test
//   build/synthlib_test                 all sections, 4 at a time (about 5 s)
//   build/synthlib_test reverb limiter  only sections whose name contains one of the words
//   build/synthlib_test -j1 -list       one at a time / list the sections
//
// Every check prints PASS/FAIL with the measured value; the exit code is the number of failures.
// The cpu section always runs last and alone, and takes the best of several runs.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "synth/util.h"
#include "synth/envelope.h"
#include "synth/oscillators.h"
#include "synth/filters_va.h"
#include "synth/saturation.h"
#include "synth/effects.h"
#include "synth/lfo.h"
#include "synth/voice_alloc.h"
#include "synth/synth.h"   // umbrella (must compile too)
#include "synth/blocks.h"  // opt-in blocks
#include "dsp/fft.h"
#include "dsp/filters.h"

using namespace synth;

// Each section runs on its own thread and collects its text, so the report stays in order.
// Only a pointer is thread_local: MinGW frees thread_local storage before it runs the
// destructors of thread_local objects, which corrupts the heap at thread exit.
struct SectionLog { std::string text; int pass = 0, fail = 0; dsp::FFT fft; };
static thread_local SectionLog* g_log = nullptr;
#if defined(__MINGW32__)
#define PRINTF_LIKE(a, b) __attribute__((format(gnu_printf, a, b)))
#else
#define PRINTF_LIKE(a, b) __attribute__((format(printf, a, b)))
#endif
static void vsay(const char* fmt, va_list ap) {
    char buf[1024];
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    g_log->text += buf;
}
static void say(const char* fmt, ...) PRINTF_LIKE(1, 2);
static void say(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vsay(fmt, ap); va_end(ap); }
static void check(bool ok, const char* fmt, ...) PRINTF_LIKE(2, 3);
static void check(bool ok, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say("  [%s] ", ok ? "PASS" : "FAIL");
    vsay(fmt, ap);
    say("\n");
    va_end(ap);
    (ok ? g_log->pass : g_log->fail)++;
}

static const double FS = 48000.0;
static const double PI = 3.14159265358979323846;

// ---------------------------------------------------------------- analysis helpers
// magnitude spectrum (linear, amplitude-normalised so a full-scale sine ~ 1.0) with a
// 4-term Blackman-Harris window
struct Spectrum {
    int n;
    std::vector<double> mag;   // n/2 bins
    double binHz;
};
static Spectrum spectrum(const std::vector<float>& x, size_t start, int n, double fs) {
    dsp::FFT& fft = g_log->fft;
    if (fft.size() != n) fft.init(n);
    std::vector<dsp::Cf> buf(n);
    double wsum = 0;
    for (int i = 0; i < n; ++i) {
        const double t = 2.0 * PI * i / n;
        const double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        wsum += w;
        buf[i] = {(float)(x[start + i] * w), 0.0f};
    }
    fft.forward(buf.data());
    Spectrum s;
    s.n = n; s.binHz = fs / n;
    s.mag.resize(n / 2);
    for (int k = 0; k < n / 2; ++k) s.mag[k] = 2.0 * std::sqrt((double)buf[k].r * buf[k].r + (double)buf[k].i * buf[k].i) / wsum;
    return s;
}
// peak near f (search +-range Hz), parabolic interpolation on log magnitude -> Hz
static double peakHz(const Spectrum& s, double f, double range) {
    int lo = std::max(1, (int)((f - range) / s.binHz)), hi = std::min(s.n / 2 - 2, (int)((f + range) / s.binHz));
    int best = lo;
    for (int k = lo; k <= hi; ++k) if (s.mag[k] > s.mag[best]) best = k;
    const double a = std::log(s.mag[best - 1] + 1e-30), b = std::log(s.mag[best] + 1e-30), c = std::log(s.mag[best + 1] + 1e-30);
    const double p = 0.5 * (a - c) / (a - 2 * b + c);
    return (best + p) * s.binHz;
}
static double peakMag(const Spectrum& s, double f, int halfBins = 5) {
    const int k0 = (int)std::round(f / s.binHz);
    double m = 0;
    for (int k = std::max(0, k0 - halfBins); k <= std::min(s.n / 2 - 1, k0 + halfBins); ++k) m = std::max(m, s.mag[k]);
    return m;
}
// Goertzel amplitude (double) of a sine at f in x[start..end)
static double toneAmp(const std::vector<float>& x, size_t start, size_t end, double f, double fs) {
    // Hann window for leakage control
    const double w = 2.0 * PI * f / fs, c = 2.0 * std::cos(w);
    double s1 = 0, s2 = 0, wsum = 0;
    const size_t n = end - start;
    for (size_t i = 0; i < n; ++i) {
        const double win = 0.5 - 0.5 * std::cos(2.0 * PI * i / n);
        wsum += win;
        const double s = x[start + i] * win + c * s1 - s2;
        s2 = s1; s1 = s;
    }
    const double p = s1 * s1 + s2 * s2 - c * s1 * s2;
    return 2.0 * std::sqrt(std::max(p, 0.0)) / wsum;
}
static double db(double v) { return 20.0 * std::log10(v + 1e-30); }
static double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }
static double rms(const std::vector<float>& x, size_t a, size_t b) {
    double s = 0; b = std::min(b, x.size());
    for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return std::sqrt(s / std::max<size_t>(1, b - a));
}
using Clock = std::chrono::steady_clock;
static double secondsSince(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }
static volatile float g_sink = 0;
static const float NaN = std::numeric_limits<float>::quiet_NaN();
static const float kRates[] = {44100.0f, 48000.0f, 96000.0f, 192000.0f};

// ---------------------------------------------------------------- alias measurement
// For a periodic signal at f: strongest alias component and total alias energy in
// [20 Hz, bandHz], relative to the fundamental (dB).
struct AliasResult { double worstDb, totalDb; };
static AliasResult measureAliases(const std::vector<float>& x, double f, double fs, double bandHz, double relSpread = 0.0) {
    const int n = 1 << 16;
    Spectrum s = spectrum(x, x.size() - n, n, fs);
    const double fund = peakMag(s, f);
    const int guard = 8;   // BH main lobe is +-4 bins; generous guard
    std::vector<char> harm(s.n / 2, 0);
    for (int k = 1; k * f < fs / 2; ++k) {
        const int b = (int)std::round(k * f / s.binHz);
        const int g = guard + (int)std::ceil(k * f * relSpread / s.binHz);
        for (int j = b - g; j <= b + g; ++j) if (j >= 0 && j < s.n / 2) harm[j] = 1;
    }
    double worst = 0, energy = 0;
    const int lo = (int)(20.0 / s.binHz), hi = (int)(bandHz / s.binHz);
    for (int k = lo; k <= hi; ++k) {
        if (harm[k]) continue;
        worst = std::max(worst, s.mag[k]);
        energy += s.mag[k] * s.mag[k];
    }
    // window energy correction for the summed (noise-like) measure: BH ENBW ~ 2.0 bins
    return {db(worst / fund), 10.0 * std::log10(energy / 2.0 / (fund * fund) + 1e-30)};
}

// ================================================================ tests
static void testOscPitch() {
    say("\n== Oscillator pitch accuracy (FFT peak, must be within 1 cent)\n");
    const double freqs[] = {55.0, 261.6256, 440.0, 1234.5, 3520.0};
    const int n = 1 << 17;
    const int len = n + 4096;
    WavetableBank bank;
    bank.buildFromPartials(2, [](int fr, int h, float& a, float& p) { a = fr == 0 ? 1.0f / h : (h % 2 ? 1.0f / h : 0.0f); p = 0; });
    for (double f : freqs) {
        const float dt = (float)(f / FS);
        double worst = 0;
        const char* worstName = "";
        auto evalSig = [&](const char* name, auto&& gen) {
            std::vector<float> x(len);
            for (int i = 0; i < len; ++i) x[i] = gen();
            Spectrum s = spectrum(x, len - n, n, FS);
            const double pf = peakHz(s, f, std::max(5.0, f * 0.03));
            const double c = std::fabs(cents(pf, f));
            if (c > worst) { worst = c; worstName = name; }
        };
        for (Wave w : {Wave::Sine, Wave::Triangle, Wave::Saw, Wave::Square, Wave::Pulse}) {
            BlepOsc o; o.setWave(w); o.setPulseWidth(0.3f);
            static const char* names[] = {"sine", "tri", "saw", "square", "pulse"};
            evalSig(names[(int)w], [&] { return o.process(dt); });
        }
        { Supersaw ss; Rng r(7); ss.reset(r); ss.setDetune(0.0f); ss.setMix(0.0f); evalSig("supersaw", [&] { return ss.process(dt); }); }
        { PdOsc pd; pd.setShape(PdOsc::Saw); evalSig("pd-saw", [&] { return pd.process(dt, 0.6f); }); }
        { WavetableOsc wt; wt.setBank(&bank); evalSig("wavetable", [&] { return wt.process(dt, 0.3f); }); }
        { Fm4 fm; fm.setSampleRate((float)FS); fm.setAlgorithm(0); const float lv[4] = {1, 0.3f, 0.2f, 0.1f};
          evalSig("fm4", [&] { return fm.process(dt, lv); }); }
        check(worst < 1.0, "f=%8.3f Hz  worst error %.4f cents (%s)", f, worst, worstName);
    }
}

static void testAliasing() {
    say("\n== Alias suppression, 3.5 kHz at 48 kHz (aliases in 20 Hz..20 kHz vs fundamental)\n");
    const double f = 3500.0;
    const float dt = (float)(f / FS);
    const int len = (1 << 16) + 8192;
    auto run = [&](auto&& gen) { std::vector<float> x(len); for (int i = 0; i < len; ++i) x[i] = gen(); return x; };
    // naive saw reference
    {
        float p = 0;
        auto x = run([&] { p += dt; if (p >= 1) p -= 1; return 2 * p - 1; });
        AliasResult r = measureAliases(x, f, FS, 20000);
        say("  (reference) naive saw: worst alias %.1f dB, total %.1f dB\n", r.worstDb, r.totalDb);
    }
    // 2-point polyBLEP reference
    {
        float p = 0;
        auto blep = [](float t, float d) {
            if (t < d) { t /= d; return t + t - t * t - 1.0f; }
            if (t > 1.0f - d) { t = (t - 1.0f) / d; return t * t + t + t + 1.0f; }
            return 0.0f;
        };
        auto x = run([&] { p += dt; if (p >= 1) p -= 1; return 2 * p - 1 - blep(p, dt); });
        AliasResult r = measureAliases(x, f, FS, 20000);
        say("  (reference) 2-point polyBLEP saw: worst alias %.1f dB, total %.1f dB\n", r.worstDb, r.totalDb);
    }
    struct W { Wave w; const char* name; };
    for (W w : {W{Wave::Saw, "saw"}, W{Wave::Square, "square"}, W{Wave::Pulse, "pulse 25%"}, W{Wave::Triangle, "triangle"}}) {
        BlepOsc o; o.setWave(w.w); o.setPulseWidth(0.25f);
        auto x = run([&] { return o.process(dt); });
        AliasResult r = measureAliases(x, f, FS, 20000);
        AliasResult r16 = measureAliases(x, f, FS, 16000);
        check(r.worstDb < -40.0, "BLEP %-9s worst alias %.1f dB, total alias energy %.1f dB (below 16 kHz: worst %.1f dB)", w.name, r.worstDb, r.totalDb, r16.worstDb);
    }
    {
        // hard sync: slave at 2.37x master; aliasing measured relative to the master fundamental
        BlepOsc m, s; m.setWave(Wave::Saw); s.setWave(Wave::Saw);
        const double fm = 1234.5;   // not a divisor of 48k, so aliases fall between harmonics
        auto x = run([&] { m.process((float)(fm / FS)); return s.processSync((float)(fm * 2.37 / FS), m.wrapTau()); });
        AliasResult r = measureAliases(x, fm, FS, 20000);
        check(r.worstDb < -40.0, "BLEP hard-sync saw (1234.5 Hz master, ratio 2.37) worst alias %.1f dB, total %.1f dB", r.worstDb, r.totalDb);
    }
    {
        Supersaw ss; Rng rr(3); ss.reset(rr); ss.setDetune(0.0f); ss.setMix(0.0f);
        auto x = run([&] { return ss.process(dt); });
        // detune 0 still spreads the side saws by +-0.03 % (curve(0) = 0.003) -> widen the mask
        AliasResult r = measureAliases(x, f, FS, 20000, 0.0004);
        check(r.worstDb < -40.0, "supersaw (detune 0) worst alias %.1f dB", r.worstDb);
    }
    {
        WavetableBank bank;
        bank.buildFromPartials(1, [](int, int h, float& a, float& p) { a = 1.0f / h; p = 0; });
        WavetableOsc wt; wt.setBank(&bank);
        auto x = run([&] { return wt.process(dt, 0.0f); });
        AliasResult r = measureAliases(x, f, FS, 18000);
        check(r.worstDb < -40.0, "wavetable saw worst alias (20 Hz..18 kHz) %.1f dB", r.worstDb);
    }
    for (int sh = 0; sh < PdOsc::NumShapes; ++sh) {
        static const char* names[] = {"saw", "square", "pulse", "dblsine", "sawpulse", "reso1", "reso2", "reso3"};
        double worst[2];
        int i = 0;
        for (double fp : {880.0, 3500.0}) {
            PdOsc pd; pd.setShape((PdOsc::Shape)sh);
            auto x = run([&] { return pd.process((float)(fp / FS), 1.0f); });
            worst[i++] = measureAliases(x, fp, FS, 20000).worstDb;
        }
        const double lim = sh >= PdOsc::Reso1 ? -30.0 : -40.0;
        check(worst[0] < -40.0 && worst[1] < lim, "PD %-8s amount 1: worst alias %.1f dB at 880 Hz, %.1f dB at 3.5 kHz", names[sh], worst[0], worst[1]);
    }
    // passband droop of the BLEP saw: harmonic levels vs ideal 2/(pi k)
    {
        BlepOsc o; o.setWave(Wave::Saw);
        const double f0 = 1000.0;
        std::vector<float> x(len);
        for (int i = 0; i < len; ++i) x[i] = o.process((float)(f0 / FS));
        double worst = 0, at18 = 0;
        for (int k = 1; k <= 18; ++k) {
            const double a = toneAmp(x, 4096, len, k * f0, FS);
            const double ideal = 2.0 / (PI * k);
            const double d = db(a / ideal);
            worst = std::max(worst, std::fabs(d));
            if (k == 18) at18 = d;
        }
        check(worst < 1.5, "BLEP saw passband: harmonics up to 18 kHz within %.2f dB of ideal (18 kHz: %.2f dB)", worst, at18);
    }
    // supersaw detune curve sanity: monotonic over the knob
    {
        float prev = -1; bool mono = true;
        for (int i = 0; i <= 100; ++i) { const float v = Supersaw::detuneCurve(i / 100.0f); if (v < prev - 1e-4f) mono = false; prev = v; }
        check(mono && prev > 0.9f && prev < 1.1f, "supersaw detune curve monotonic, end value %.3f", prev);
    }
}

static void testLadder() {
    say("\n== Ladder filter\n");
    for (double fc : {150.0, 500.0, 1000.0, 3000.0, 8000.0}) {
        LadderFilter lf; lf.setSampleRate((float)FS); lf.setCutoff((float)fc); lf.setResonance(1.0f);
        const int n = 1 << 16, len = n + 48000;
        std::vector<float> y(len);
        for (int i = 0; i < len; ++i) y[i] = lf.process(i < 10 ? 0.1f : 0.0f);
        Spectrum s = spectrum(y, len - n, n, FS);
        const double pf = peakHz(s, fc, fc * 0.3);
        const double err = 100.0 * (pf / fc - 1.0);
        check(std::fabs(err) < 3.0 && rms(y, len - n, len) > 0.01,
              "self-oscillation fc=%6.0f Hz -> %8.2f Hz (%+.2f %%), level %.2f", fc, pf, err, rms(y, len - n, len) * 1.414);
    }
    // slope, resonance 0
    {
        const double fc = 250.0;
        auto gainAt = [&](double f) {
            LadderFilter lf; lf.setSampleRate((float)FS); lf.setCutoff((float)fc); lf.setResonance(0.0f); lf.setDrive(0.1f);
            const int len = 48000;
            std::vector<float> in(len), out(len);
            for (int i = 0; i < len; ++i) { in[i] = 0.1f * (float)std::sin(2 * PI * f * i / FS); out[i] = lf.process(in[i]); }
            return toneAmp(out, 8000, len, f, FS) / toneAmp(in, 8000, len, f, FS);
        };
        const double g4 = db(gainAt(4 * fc)), g8 = db(gainAt(8 * fc)), g16 = db(gainAt(16 * fc)), g0 = db(gainAt(25.0));
        check(std::fabs((g4 - g8) - 24.0) < 1.0 && std::fabs((g8 - g16) - 24.0) < 1.5 && std::fabs(g0) < 0.3,
              "LP24 (fc 250 Hz) slope: %.1f dB/oct (1-2 kHz), %.1f dB/oct (2-4 kHz); 25 Hz %.2f dB", g4 - g8, g8 - g16, g0);
    }
    // resonance peak exists and bass compensation restores passband
    {
        auto lowGain = [&](float comp) {
            LadderFilter lf; lf.setSampleRate((float)FS); lf.setCutoff(2000.0f); lf.setResonance(0.8f); lf.setBassComp(comp); lf.setDrive(0.1f);
            const int len = 48000; std::vector<float> in(len), out(len);
            for (int i = 0; i < len; ++i) { in[i] = 0.1f * (float)std::sin(2 * PI * 100.0 * i / FS); out[i] = lf.process(in[i]); }
            return db(toneAmp(out, 8000, len, 100.0, FS) / toneAmp(in, 8000, len, 100.0, FS));
        };
        const double g0 = lowGain(0.0f), g1 = lowGain(1.0f);
        check(g0 < -5.0 && std::fabs(g1) < 1.0, "bass loss at res 0.8: %.1f dB, with bass comp: %.2f dB", g0, g1);
    }
    // SVF cutoff accuracy (-3 dB at fc for Q=0.707 LP)
    {
        Svf sv; sv.setSampleRate((float)FS); sv.setMode(Svf::LP); sv.setQ(0.7071f); sv.setCutoff(1000.0f);
        const int len = 48000; std::vector<float> in(len), out(len);
        for (int i = 0; i < len; ++i) { in[i] = 0.5f * (float)std::sin(2 * PI * 1000.0 * i / FS); out[i] = sv.process(in[i]); }
        const double g = db(toneAmp(out, 8000, len, 1000.0, FS) / toneAmp(in, 8000, len, 1000.0, FS));
        check(std::fabs(g + 3.01) < 0.1, "SVF LP Q=0.707 gain at fc: %.2f dB (expect -3.01)", g);
    }
    // stress: ladder with modulated cutoff and loud input stays finite & bounded
    {
        LadderFilter lf; lf.setSampleRate((float)FS); lf.setResonance(1.0f); lf.setDrive(8.0f);
        Rng r(1); float mx = 0; bool fin = true;
        for (int i = 0; i < 480000; ++i) {
            lf.setCutoffFast(20.0f + 20000.0f * (0.5f + 0.5f * std::sin(i * 0.0007f)));
            const float y = lf.process(r.bipolar() * 4.0f);
            fin &= std::isfinite(y); mx = std::max(mx, std::fabs(y));
        }
        check(fin && mx < 20.0f, "ladder stress (modulated cutoff, drive 8, res 1): finite, peak %.2f", mx);
    }
}

static void testAdsr() {
    say("\n== ADSR\n");
    for (float t : {0.01f, 0.1f, 1.0f}) {
        Adsr e; e.setSampleRate((float)FS); e.setParams(t, t, 0.0f, t);
        e.noteOn(true);
        int n = 0; while (e.stage() == Adsr::Attack && n < 10000000) { e.process(); ++n; }
        const double aErr = 100.0 * (n / FS / t - 1.0);
        int d = 0; while (e.stage() == Adsr::Decay && d < 10000000) { e.process(); ++d; }
        const double dErr = 100.0 * (d / FS / t - 1.0);
        Adsr e2; e2.setSampleRate((float)FS); e2.setParams(0.001f, 0.1f, 1.0f, t);
        e2.noteOn(true); for (int i = 0; i < 9600; ++i) e2.process();
        e2.noteOff();
        int r = 0; while (e2.isActive() && r < 10000000) { e2.process(); ++r; }
        const double rErr = 100.0 * (r / FS / t - 1.0);
        check(std::fabs(aErr) < 5 && std::fabs(dErr) < 5 && std::fabs(rErr) < 5,
              "t=%.3fs: attack %+.2f%%, decay(1->0) %+.2f%%, release(1->0) %+.2f%%", t, aErr, dErr, rErr);
    }
    // click-free retrigger: from mid-release, from mid-decay, instant attack
    {
        for (float att : {0.0f, 0.003f}) {
            Adsr e; e.setSampleRate((float)FS); e.setParams(att, 0.2f, 0.6f, 0.5f);
            e.noteOn(true);
            float prev = 0, maxStep = 0, freshStep = 0;
            auto runN = [&](int n) { for (int i = 0; i < n; ++i) { const float v = e.process(); maxStep = std::max(maxStep, std::fabs(v - prev)); prev = v; } };
            runN(2400); freshStep = maxStep; maxStep = 0;   // largest step of a fresh attack from 0
            runN(9600); e.noteOff(); runN(4800);
            const float before = e.level();
            e.noteOn(); const float after = e.process(); maxStep = std::max(maxStep, std::fabs(after - prev)); prev = after;
            runN(4800);
            e.noteOff(); runN(100); e.kill(0.003f); runN(400);
            check(after >= before && maxStep <= freshStep && !e.isActive(),
                  "attack %.0f ms, retrigger from level %.2f: next %.3f (continues upward), max step %.4f <= fresh attack %.4f, kill -> idle",
                  att * 1000, before, after, maxStep, freshStep);
        }
    }
    // Declick ramp
    {
        Declick dc; dc.setSampleRate((float)FS, 0.002f); dc.start(1.0f, 0.0f);
        int n = 0; float mx = 0, p = 1; while (!dc.done()) { const float v = dc.next(); mx = std::max(mx, std::fabs(v - p)); p = v; ++n; }
        check(n == 97 && dc.value() == 0.0f, "declick: %d samples, max step %.4f", n, mx);
    }
}

static void testVoiceAlloc() {
    say("\n== Voice allocator\n");
    VoiceEvent ev[8];
    {
        VoiceAllocator<4> va;
        int voiceOf[128]; std::fill(voiceOf, voiceOf + 128, -1);
        for (int i = 0; i < 4; ++i) { int n = va.noteOn(60 + i, 0.8f, ev); voiceOf[60 + i] = ev[0].voice; check(n == 1 && !ev[0].stolen, "note %d -> voice %d (free)", 60 + i, ev[0].voice); }
        int n = va.noteOn(70, 0.8f, ev);
        check(n == 1 && ev[0].stolen && ev[0].voice == voiceOf[60], "5th note steals the oldest held voice (%d)", ev[0].voice);
        voiceOf[70] = ev[0].voice;
        n = va.noteOff(62, ev);
        check(n == 1 && ev[0].type == VoiceEvent::Release && ev[0].voice == voiceOf[62], "note off 62 releases voice %d", ev[0].voice);
        va.noteOff(63, ev);
        n = va.noteOn(72, 0.8f, ev);
        check(n == 1 && ev[0].voice == voiceOf[62], "next note steals the oldest RELEASED voice (%d) before held ones", ev[0].voice);
        n = va.noteOn(63, 0.5f, ev);
        check(n == 1 && ev[0].voice == voiceOf[63] && ev[0].stolen, "re-pressing a releasing note reuses its voice (%d)", ev[0].voice);
        // quietest held voice is stolen when levels are reported
        va.reset();
        for (int i = 0; i < 4; ++i) { va.noteOn(40 + i, 1, ev); for (int k = 0; k < 2; ++k) va.setVoiceLevel(ev[0].voice, i == 2 ? 0.1f : 0.8f); }
        n = va.noteOn(50, 1, ev);
        check(ev[0].voice == 2, "with levels reported, the quietest held voice (2) is stolen -> %d", ev[0].voice);
        va.voiceFinished(1);
        n = va.noteOn(51, 1, ev);
        check(ev[0].voice == 1 && !ev[0].stolen, "finished voice is free again");
    }
    {
        VoiceAllocator<4> va;
        va.sustainPedal(true, ev);
        va.noteOn(60, 1, ev); va.noteOn(64, 1, ev);
        int n = va.noteOff(60, ev);
        check(n == 0, "pedal down: note off produces no release");
        n = va.noteOn(60, 1, ev);
        check(n == 1 && ev[0].voice == 0, "pedal-sustained note re-pressed -> same voice");
        va.noteOff(60, ev); va.noteOff(64, ev);
        n = va.sustainPedal(false, ev);
        check(n == 2 && ev[0].type == VoiceEvent::Release, "pedal up releases the 2 sustained voices");
    }
    {
        VoiceAllocator<8> va; va.setUnison(3);
        int n = va.noteOn(60, 1, ev);
        check(n == 3 && ev[2].unison == 2 && ev[2].unisonCount == 3, "unison 3: one note -> 3 voices");
        n = va.noteOff(60, ev);
        check(n == 3, "unison note off releases 3 voices");
    }
    {
        VoiceAllocator<8> va; va.setMode(VoiceAllocator<8>::Mode::Legato);
        int n = va.noteOn(60, 1, ev);
        check(n == 1 && ev[0].type == VoiceEvent::Start, "legato: first note starts");
        n = va.noteOn(64, 1, ev);
        check(n == 1 && ev[0].type == VoiceEvent::Legato && ev[0].note == 64 && ev[0].prevNote == 60, "legato: 2nd note glides 60->64 without retrigger");
        va.noteOn(67, 1, ev);
        n = va.noteOff(67, ev);
        check(n == 1 && ev[0].type == VoiceEvent::Legato && ev[0].note == 64, "last-note priority: release 67 returns to 64");
        n = va.noteOff(60, ev);
        check(n == 0 && va.monoNote() == 64, "releasing a non-top held note changes nothing");
        n = va.noteOff(64, ev);
        check(n == 1 && ev[0].type == VoiceEvent::Release, "last key up releases");
        va.setMode(VoiceAllocator<8>::Mode::Mono);
        va.noteOn(60, 1, ev); n = va.noteOn(62, 1, ev);
        check(n == 1 && ev[0].type == VoiceEvent::Start && ev[0].stolen, "mono (retrigger) mode: new note restarts the envelope");
        va.setUnison(2);
        va.noteOff(62, ev); va.noteOff(60, ev);
        n = va.noteOn(48, 1, ev);
        check(n == 2 && ev[0].voice == 0 && ev[1].voice == 1, "mono + unison 2 uses voices 0,1");
        va.sustainPedal(true, ev);
        n = va.noteOff(48, ev);
        check(n == 0, "mono: pedal holds the note after key up");
        n = va.sustainPedal(false, ev);
        check(n == 2, "mono: pedal up releases");
    }
}

static void testOversampler() {
    say("\n== Oversampler (polyphase half-band IIR)\n");
    auto passband = [&](auto& os, int F, const char* name) {
        double worst = 0;
        for (double f : {50.0, 1000.0, 5000.0, 10000.0, 15000.0, 18000.0, 20000.0}) {
            os.reset();
            const int len = 32768;
            std::vector<float> in(len), out(len);
            float buf[4];
            for (int i = 0; i < len; ++i) {
                in[i] = 0.5f * (float)std::sin(2 * PI * f * i / FS);
                os.upsample(in[i], buf);
                out[i] = os.downsample(buf);
            }
            const double g = db(toneAmp(out, 4096, len, f, FS) / toneAmp(in, 4096, len, f, FS));
            worst = std::max(worst, std::fabs(g));
        }
        check(worst < 0.1, "%s round trip passband ripple 50 Hz..20 kHz: %.4f dB", name, worst);
        (void)F;
    };
    auto imaging = [&](auto& os, int F, const char* name) {
        // upsample a sine; images at k*FS +- f in the high-rate signal must be attenuated
        double worst = -300;
        for (double f : {1000.0, 6000.0, 12000.0, 18000.0}) {
            os.reset();
            const int len = 16384;
            std::vector<float> hi(len * F);
            float buf[4];
            for (int i = 0; i < len; ++i) {
                os.upsample(0.5f * (float)std::sin(2 * PI * f * i / FS), buf);
                for (int k = 0; k < F; ++k) hi[i * F + k] = buf[k];
            }
            const double fsH = FS * F, ref = toneAmp(hi, 4096, hi.size(), f, fsH);
            for (int m = 1; m < F; ++m) {
                for (double im : {m * FS - f, m * FS + f}) {
                    if (im >= fsH / 2) continue;
                    worst = std::max(worst, db(toneAmp(hi, 4096, hi.size(), im, fsH) / ref));
                }
            }
        }
        check(worst < -80.0, "%s upsampler image rejection (signals up to 18 kHz): %.1f dB", name, worst);
    };
    auto decim = [&](auto& os, int F, const char* name) {
        // high-rate tone above 30 kHz must not fold into the base band (would land below 18 kHz)
        double worst = -300;
        const double fsH = FS * F;
        for (double fh = 30000.0; fh < fsH / 2; fh += 2789.0) {
            os.reset();
            const int len = 16384;
            std::vector<float> out(len);
            float buf[4];
            for (int i = 0; i < len; ++i) {
                for (int k = 0; k < F; ++k) buf[k] = 0.5f * (float)std::sin(2 * PI * fh * (i * F + k) / fsH);
                out[i] = os.downsample(buf);
            }
            double fa = std::fmod(fh, FS); if (fa > FS / 2) fa = FS - fa;
            worst = std::max(worst, db(toneAmp(out, 4096, len, fa, FS) / 0.5));
        }
        check(worst < -80.0, "%s decimator stopband (tones 30 kHz..%.0f kHz): %.1f dB", name, fsH / 2000, worst);
    };
    Oversampler<2> o2; Oversampler<4> o4;
    passband(o2, 2, "2x"); imaging(o2, 2, "2x"); decim(o2, 2, "2x");
    passband(o4, 4, "4x"); imaging(o4, 4, "4x"); decim(o4, 4, "4x");
    // distortion through 4x: aliasing of a hard-clipped 5 kHz sine vs no oversampling
    {
        const double f = 4987.0;
        const int len = (1 << 16) + 4096;
        std::vector<float> a(len), b(len);
        Oversampler<4> os; float buf[4];
        for (int i = 0; i < len; ++i) {
            const float x = 0.9f * (float)std::sin(2 * PI * f * i / FS) * 4.0f;
            a[i] = hardClip(x) * 0.5f;
            os.upsample(x, buf); for (float& v : buf) v = hardClip(v) * 0.5f; b[i] = os.downsample(buf);
        }
        AliasResult ra = measureAliases(a, f, FS, 20000), rb = measureAliases(b, f, FS, 20000);
        check(rb.worstDb < ra.worstDb - 15.0, "hard clip 5 kHz: worst alias %.1f dB plain -> %.1f dB with 4x", ra.worstDb, rb.worstDb);
    }
}

// energy decay curve -> RT60 from the -5..-35 dB range
static double measureRt60(const std::vector<float>& l, const std::vector<float>& r, double fs) {
    const size_t n = l.size();
    std::vector<double> edc(n + 1, 0.0);
    for (size_t i = n; i-- > 0;) edc[i] = edc[i + 1] + (double)l[i] * l[i] + (double)r[i] * r[i];
    const double e0 = edc[0];
    double t5 = -1, t35 = -1;
    for (size_t i = 0; i < n; ++i) {
        const double d = 10.0 * std::log10(edc[i] / e0 + 1e-300);
        if (t5 < 0 && d <= -5.0) t5 = i / fs;
        if (t35 < 0 && d <= -35.0) { t35 = i / fs; break; }
    }
    if (t5 < 0 || t35 < 0) return -1;
    return (t35 - t5) * 2.0;
}

static void testReverb() {
    say("\n== Reverb (FDN8)\n");
    for (Reverb::Type type : {Reverb::Hall, Reverb::Plate})
        for (float target : {1.5f, 4.0f, 10.0f}) {
            Reverb rv; rv.prepare((float)FS); rv.setType(type); rv.setSize(0.8f); rv.setDecay(target); rv.setDamping(0.0f);
            rv.setModulation(0.5f); rv.setMix(1.0f); rv.setPreDelay(0.0f);
            const int len = (int)(FS * target * 1.6);
            std::vector<float> L(len), R(len);
            for (int i = 0; i < len; ++i) { float l = i == 0 ? 1.0f : 0.0f, r = l; rv.process(l, r); L[i] = l; R[i] = r; }
            const double rt = measureRt60(L, R, FS);
            check(rt > 0 && std::fabs(rt / target - 1.0) < 0.15, "%s RT60 target %.1fs -> measured %.2fs (%+.1f%%)",
                  type == Reverb::Hall ? "hall " : "plate", target, rt, 100.0 * (rt / target - 1.0));
        }
    // damping shortens the HF decay
    {
        Reverb rv; rv.prepare((float)FS); rv.setDecay(3.0f); rv.setDamping(0.7f); rv.setMix(1.0f);
        const int len = (int)(FS * 4);
        std::vector<float> L(len), R(len);
        for (int i = 0; i < len; ++i) { float l = i == 0 ? 1.0f : 0.0f, r = l; rv.process(l, r); L[i] = l; R[i] = r; }
        // compare energy at 6 kHz vs 300 Hz in 1.0..1.5 s
        const double hi = toneAmp(L, (size_t)FS, (size_t)(FS * 1.5), 6000.0, FS), lo = toneAmp(L, (size_t)FS, (size_t)(FS * 1.5), 300.0, FS);
        check(db(hi / lo) < -15.0, "damping 0.7: 6 kHz vs 300 Hz after 1 s: %.1f dB", db(hi / lo));
    }
    // echo density: after 50 ms the impulse response should look like noise (few empty samples)
    {
        Reverb rv; rv.prepare((float)FS); rv.setDecay(3.0f); rv.setDamping(0.2f); rv.setMix(1.0f); rv.setSize(0.7f);
        const int len = (int)(FS * 0.3);
        std::vector<float> L(len), R(len);
        for (int i = 0; i < len; ++i) { float l = i == 0 ? 1.0f : 0.0f, r = l; rv.process(l, r); L[i] = l; R[i] = r; }
        // fraction of samples in 100..300 ms whose |x| exceeds 1/10 of the local rms
        const size_t a = (size_t)(FS * 0.1);
        const double rl = rms(L, a, len);
        int busy = 0;
        for (int i = (int)a; i < len; ++i) busy += std::fabs(L[i]) > 0.1 * rl;
        const double frac = busy / (double)(len - a);
        check(frac > 0.85, "echo density 100-300 ms: %.1f %% of samples above 0.1 rms (Gaussian ~92%%)", 100 * frac);
    }
    // stability: max settings, 60 s
    {
        Reverb rv; rv.prepare((float)FS); rv.setType(Reverb::Hall); rv.setSize(1.0f); rv.setDecay(60.0f); rv.setDamping(0.0f);
        rv.setModulation(1.0f); rv.setDiffusion(1.0f); rv.setWidth(1.0f); rv.setMix(1.0f); rv.setPreDelay(0.25f);
        Rng rng(5);
        const int len = (int)(FS * 60);
        bool fin = true; float mx = 0; double e1 = 0, e2 = 0;
        for (int i = 0; i < len; ++i) {
            float l = i < FS ? rng.bipolar() * 0.5f : 0.0f, r = i < FS ? rng.bipolar() * 0.5f : 0.0f;
            rv.process(l, r);
            fin &= std::isfinite(l) && std::isfinite(r);
            mx = std::max(mx, std::max(std::fabs(l), std::fabs(r)));
            if (i >= 2 * FS && i < 3 * FS) e1 += l * l;
            if (i >= 59 * FS) e2 += l * l;
        }
        const double drop = 10.0 * std::log10(e2 / e1);
        // RT60 60 s -> expect about -56 dB*... 57 s of decay = -57 dB
        check(fin && mx < 10.0f && drop < -50.0 && drop > -65.0,
              "60 s at max settings (RT60 60 s, size 1, mod 1): finite, peak %.2f, level 2s->59s %.1f dB (expect ~-57)", mx, drop);
        // continuous full-scale input
        rv.reset(); fin = true; mx = 0;
        for (int i = 0; i < (int)(FS * 20); ++i) { float l = rng.bipolar(), r = rng.bipolar(); rv.process(l, r); fin &= std::isfinite(l); mx = std::max(mx, std::fabs(l)); }
        check(fin && mx < 50.0f, "20 s full-scale noise into RT60 60 s: finite, peak %.1f (energy build-up, no blow-up)", mx);
        // random parameter changes while running (size jumps, decay, damping, type, mod)
        Reverb r2; r2.prepare((float)FS); r2.setMix(1.0f);
        fin = true; mx = 0;
        for (int i = 0; i < (int)(FS * 30); ++i) {
            if (i % 4800 == 0) {
                r2.setSize(rng.uniform()); r2.setDecay(0.1f + 30.0f * rng.uniform()); r2.setDamping(rng.uniform());
                r2.setModulation(rng.uniform()); r2.setDiffusion(rng.uniform()); r2.setPreDelay(0.25f * rng.uniform());
                r2.setType(rng.uniform() > 0.5f ? Reverb::Hall : Reverb::Plate); r2.setWidth(rng.uniform());
            }
            float l = (i % 96000) < 24000 ? rng.bipolar() * 0.5f : 0.0f, r = l;
            r2.process(l, r);
            fin &= std::isfinite(l) && std::isfinite(r); mx = std::max(mx, std::fabs(l));
        }
        check(fin && mx < 20.0f, "30 s random parameter changes every 100 ms: finite, peak %.2f", mx);
    }
}

static void testFx() {
    say("\n== Chorus / ensemble / delay\n");
    Rng rng(9);
    {
        Chorus ch; ch.prepare((float)FS);
        bool fin = true; float mx = 0;
        for (int i = 0; i < (int)FS * 10; ++i) {
            if (i % 4800 == 0) { ch.setVoices(1 + (int)(rng.uniform() * 3)); ch.setRate(0.1f + rng.uniform() * 8); ch.setDepth(rng.uniform()); ch.setMix(rng.uniform()); ch.setDelayMs(1 + rng.uniform() * 11); }
            float l, r; ch.process(rng.bipolar(), l, r);
            fin &= std::isfinite(l) && std::isfinite(r); mx = std::max(mx, std::max(std::fabs(l), std::fabs(r)));
        }
        check(fin && mx < 2.0f, "chorus random params 10 s: finite, peak %.2f", mx);
        // stereo decorrelation with a sine
        ch.reset(); ch.setVoices(2); ch.setRate(0.5f); ch.setDepth(0.8f); ch.setMix(0.5f); ch.setDelayMs(3.5f);
        double sl = 0, sr = 0, slr = 0;
        for (int i = 0; i < (int)FS * 4; ++i) { float l, r; ch.process(0.5f * (float)std::sin(2 * PI * 440 * i / FS), l, r); if (i > FS) { sl += l * l; sr += r * r; slr += l * r; } }
        const double corr = slr / std::sqrt(sl * sr);
        check(corr < 0.95 && sl > 0, "chorus L/R correlation %.2f (stereo width present)", corr);
    }
    {
        Ensemble en; en.prepare((float)FS);
        bool fin = true; float mx = 0;
        for (int i = 0; i < (int)FS * 5; ++i) { if (i % 9600 == 0) { en.setDepth(rng.uniform()); en.setMix(rng.uniform()); } float l, r; en.process(rng.bipolar(), l, r); fin &= std::isfinite(l + r); mx = std::max(mx, std::fabs(l)); }
        check(fin && mx < 2.0f, "ensemble random params 5 s: finite, peak %.2f", mx);
    }
    {
        StereoDelay dl; dl.prepare((float)FS, 4.0f);
        dl.setTime(StereoDelay::syncSeconds(syncDivision(6).beats, 140.0)); dl.snapTime();
        dl.setFeedback(0.98f); dl.setDamping(0.0f); dl.setPingPong(true); dl.setMix(1.0f);
        bool fin = true; float mx = 0;
        for (int i = 0; i < (int)FS * 30; ++i) {
            if (i % 12000 == 0) { dl.setTime(0.01f + rng.uniform() * 2.0f); dl.setPingPong(rng.uniform() > 0.5f); dl.setDamping(rng.uniform()); }
            float l = rng.bipolar(), r = rng.bipolar(); dl.process(l, r);
            fin &= std::isfinite(l) && std::isfinite(r); mx = std::max(mx, std::max(std::fabs(l), std::fabs(r)));
        }
        check(fin && mx < 4.0f, "delay feedback 0.98, full-scale noise, random time 30 s: finite, peak %.2f", mx);
        // ping-pong: first echo on the left at the set time, second on the right
        StereoDelay d2; d2.prepare((float)FS); d2.setTime(0.1f); d2.snapTime(); d2.setFeedback(0.5f); d2.setDamping(0.0f); d2.setPingPong(true); d2.setMix(1.0f);
        int firstL = -1, firstR = -1;
        for (int i = 0; i < (int)FS; ++i) { float l = i == 0 ? 1.0f : 0.0f, r = l; d2.process(l, r); if (firstL < 0 && std::fabs(l) > 0.1f) firstL = i; if (firstR < 0 && std::fabs(r) > 0.1f) firstR = i; }
        check(std::abs(firstL - 4800) <= 2 && std::abs(firstR - 9600) <= 3, "ping-pong echoes: L at %d, R at %d samples (expect 4800, 9600)", firstL, firstR);
    }
    {
        // bit crusher + cabinet + shapers bounded
        BitCrusher bc; bc.setSampleRate((float)FS); bc.setBits(4.5f); bc.setRate(8000.0f);
        CabinetEq cab; cab.setSampleRate((float)FS); cab.setTone(0.5f);
        bool fin = true; float mx = 0;
        for (int i = 0; i < (int)FS * 2; ++i) {
            const float x = rng.bipolar() * 3.0f;
            const float y = cab.process(bc.process(softClip(x)) + tube(x, 0.4f) + foldback(x) + fuzz(x, 0.8f) + hardClip(x));
            fin &= std::isfinite(y); mx = std::max(mx, std::fabs(y));
        }
        check(fin && mx < 20.0f, "shapers + bitcrusher + cabinet: finite, peak %.2f", mx);
        // cabinet response shape: presence up, 9 kHz down
        auto g = [&](double f) {
            CabinetEq c; c.setSampleRate((float)FS); const int len = 24000; std::vector<float> in(len), out(len);
            for (int i = 0; i < len; ++i) { in[i] = 0.3f * (float)std::sin(2 * PI * f * i / FS); out[i] = c.process(in[i]); }
            return db(toneAmp(out, 6000, len, f, FS) / toneAmp(in, 6000, len, f, FS));
        };
        say("  (info) cabinet response: 50 Hz %.1f, 120 Hz %.1f, 450 Hz %.1f, 2.6 kHz %.1f, 5 kHz %.1f, 9 kHz %.1f dB\n",
                    g(50), g(120), g(450), g(2600), g(5000), g(9000));
    }
}

static void testLfoNoise() {
    say("\n== LFO / noise / drift\n");
    {
        Lfo lfo; lfo.setSampleRate((float)FS); lfo.setShape(Lfo::SawUp); lfo.setSync(true, 1.0f);
        // 120 bpm, block of 480 samples = 0.02 beats... jump to ppq 10.25 -> phase 0.25
        lfo.beginBlock(120.0, 10.25, true);
        const float v = lfo.process();
        check(std::fabs(v - (-0.5f)) < 1e-3f, "tempo-synced saw at ppq 10.25 (1 beat cycle): value %.4f (expect -0.5)", v);
        // free-run rate: count cycles
        Lfo l2; l2.setSampleRate((float)FS); l2.setShape(Lfo::Square); l2.setRateHz(5.0f);
        int edges = 0; float prev = l2.process();
        for (int i = 0; i < (int)FS * 10; ++i) { const float y = l2.process(); if (y > 0 && prev < 0) ++edges; prev = y; }
        check(std::abs(edges - 50) <= 1, "free LFO 5 Hz: %d cycles in 10 s", edges);
        // fade-in
        Lfo l3; l3.setSampleRate((float)FS); l3.setShape(Lfo::Square); l3.setRateHz(5.0f); l3.setFadeIn(0.5f); l3.retrigger();
        float early = 0, late = 0;
        for (int i = 0; i < (int)FS; ++i) { const float y = std::fabs(l3.process()); if (i < 2400) early = std::max(early, y); if (i > 30000) late = std::max(late, y); }
        check(early < 0.11f && late > 0.99f, "fade-in 0.5 s: |y| %.2f in first 50 ms, %.2f after 0.6 s", early, late);
        // all shapes bounded; sine accuracy
        double err = 0;
        for (int i = 0; i < 1000; ++i) err = std::max(err, (double)std::fabs(fastSin2Pi(i / 1000.0f) - (float)std::sin(2 * PI * i / 1000.0)));
        check(err < 2e-4, "fastSin2Pi max error %.2e", err);
    }
    {
        Noise nz; std::vector<float> p((size_t)FS * 4);
        for (auto& v : p) v = nz.pink();
        // band energy 200-400 vs 3200-6400 Hz: pink -> equal energy per octave
        Spectrum s = spectrum(p, 0, 1 << 17, FS);
        auto band = [&](double a, double b) { double e = 0; for (int k = (int)(a / s.binHz); k < (int)(b / s.binHz); ++k) e += s.mag[k] * s.mag[k]; return e; };
        const double d = 10 * std::log10(band(3200, 6400) / band(200, 400));
        check(std::fabs(d) < 1.5, "pink noise: octave 3.2-6.4 kHz vs 200-400 Hz %.2f dB (expect 0)", d);
    }
    {
        AnalogDrift dr; dr.setSampleRate((float)FS); dr.setAmount(5.0f); dr.setRate(0.5f); dr.seed(11);
        float mx = 0, maxStep = 0, prev = 0;
        for (int i = 0; i < (int)FS * 20; ++i) { const float v = dr.process(); mx = std::max(mx, std::fabs(v)); maxStep = std::max(maxStep, std::fabs(v - prev)); prev = v; }
        check(mx < 5.0f && mx > 0.5f && maxStep < 0.001f, "drift: peak %.2f cents (amount 5), max step %.5f cents/sample", mx, maxStep);
    }
    {
        // fast math sanity
        double e1 = 0, e2 = 0, e3 = 0;
        for (int i = -4000; i <= 4000; ++i) {
            const float x = i / 1000.0f;
            e1 = std::max(e1, (double)std::fabs(fastTanh(x) - std::tanh(x)));
            e2 = std::max(e2, (double)std::fabs(fastExp2(x * 5) / std::exp2(x * 5) - 1));
        }
        for (int i = 1; i < 1400; ++i) { const float x = i / 1000.0f; e3 = std::max(e3, (double)std::fabs(fastTan(x) / std::tan(x) - 1)); }
        check(e1 < 3e-4 && e2 < 1e-5 && e3 < 1e-4, "fastTanh err %.1e, fastExp2 rel err %.1e, fastTan rel err %.1e", e1, e2, e3);
    }
}

// ---------------------------------------------------------------- CPU
struct BenchVoice {
    BlepOsc o1, o2; LadderFilter f; Adsr amp, fenv; AnalogDrift drift;
    float note = 48;
    void init(int i) {
        o1.setWave(Wave::Saw); o2.setWave(Wave::Pulse); o2.setPulseWidth(0.4f);
        f.setSampleRate((float)FS); f.setResonance(0.6f); f.setDrive(1.5f);
        amp.setSampleRate((float)FS); amp.setParams(0.005f, 0.5f, 0.8f, 0.3f); amp.noteOn(true);
        fenv.setSampleRate((float)FS); fenv.setParams(0.002f, 0.4f, 0.3f, 0.3f); fenv.noteOn(true);
        drift.setSampleRate((float)FS); drift.seed(i + 1);
        note = 36.0f + 5.0f * i;
    }
    inline float process() {
        const float c = drift.process();
        const float dt = fastMidiToHz(note + c * 0.01f) * (float)(1.0 / FS);
        const float s = o1.process(dt) + 0.7f * o2.process(dt * 1.004f);
        f.setCutoffFast(200.0f + 6000.0f * fenv.process());
        return f.process(s) * amp.process();
    }
};

template <class F> static double benchPercent(int voices, double seconds, F&& perSample) {
    const int n = (int)(FS * seconds);
    double best = 1e9;
    for (int run = 0; run < 5; ++run) {          // the machine may be busy: keep the fastest run
        const auto t0 = Clock::now();
        float acc = 0;
        for (int i = 0; i < n; ++i) acc += perSample();
        g_sink = acc;
        best = std::min(best, secondsSince(t0));
    }
    return 100.0 * best / seconds / (voices > 0 ? voices : 1);
}

static void testCpu() {
    say("\n== CPU (one core, 48 kHz; %% of real time)\n");
    const double secs = 0.5;
    {
        BenchVoice v[8]; for (int i = 0; i < 8; ++i) v[i].init(i);
        const double p = benchPercent(8, secs, [&] { float s = 0; for (auto& x : v) s += x.process(); return s; });
        check(p * 8 < 8.0, "VA voice (2 BLEP osc + drift + ladder w/ per-sample cutoff + 2 ADSR): %.3f %%/voice, %.2f %% for 8", p, p * 8);
    }
    {
        Supersaw ss[8]; LadderFilter f[8]; Adsr a[8]; Rng r(1);
        for (int i = 0; i < 8; ++i) { ss[i].reset(r); ss[i].setDetune(0.5f); ss[i].setMix(0.6f); f[i].setSampleRate((float)FS); f[i].setCutoff(3000); a[i].setSampleRate((float)FS); a[i].noteOn(true); }
        const double p = benchPercent(8, secs, [&] { float s = 0; for (int i = 0; i < 8; ++i) s += f[i].process(ss[i].process(0.005f + i * 0.001f)) * a[i].process(); return s; });
        check(p * 8 < 8.0, "supersaw voice (7 saws + ladder + ADSR): %.3f %%/voice, %.2f %% for 8", p, p * 8);
    }
    {
        PdOsc pd[16]; Adsr a[16], d[16];
        for (int i = 0; i < 16; ++i) { pd[i].setShapes(PdOsc::Saw, PdOsc::Reso2); a[i].setSampleRate((float)FS); a[i].noteOn(true); d[i].setSampleRate((float)FS); d[i].noteOn(true); }
        const double p = benchPercent(16, secs, [&] { float s = 0; for (int i = 0; i < 16; ++i) s += pd[i].process(0.004f + i * 0.0005f, d[i].process()) * a[i].process(); return s; });
        check(p * 8 < 8.0, "PD voice (PD osc + 2 ADSR): %.3f %%/voice", p);
    }
    {
        Fm4 fm[8]; Adsr a[8];
        for (int i = 0; i < 8; ++i) { fm[i].setSampleRate((float)FS); fm[i].setAlgorithm(0); fm[i].setFeedback(0.2f); fm[i].setRatio(1, 2); fm[i].setRatio(2, 3); a[i].setSampleRate((float)FS); a[i].noteOn(true); }
        const float lv[4] = {1, 0.8f, 0.5f, 0.3f};
        const double p = benchPercent(8, secs, [&] { float s = 0; for (int i = 0; i < 8; ++i) s += fm[i].process(0.005f + i * 0.001f, lv) * a[i].process(); return s; });
        check(p * 8 < 8.0, "FM4 voice (4 ops + ADSR): %.3f %%/voice", p);
    }
    {
        WavetableBank bank; bank.buildFromPartials(16, [](int fr, int h, float& a, float& ph) { a = std::pow(1.0f / h, 1.0f + fr / 8.0f); ph = 0; });
        WavetableOsc w[16]; Svf f[16]; Adsr a[16];
        for (int i = 0; i < 16; ++i) { w[i].setBank(&bank); f[i].setSampleRate((float)FS); f[i].setCutoff(2000); a[i].setSampleRate((float)FS); a[i].noteOn(true); }
        float pos = 0;
        const double p = benchPercent(16, secs, [&] { pos += 1e-5f; if (pos > 1) pos = 0; float s = 0; for (int i = 0; i < 16; ++i) s += f[i].process(w[i].process(0.003f + i * 0.001f, pos)) * a[i].process(); return s; });
        check(p * 8 < 8.0, "wavetable voice (WT osc + SVF + ADSR): %.3f %%/voice", p);
    }
    {
        Oversampler<4> os[8]; BlepOsc o[8];
        for (auto& x : o) x.setWave(Wave::Saw);
        float buf[4];
        const double p = benchPercent(8, secs, [&] { float s = 0; for (int i = 0; i < 8; ++i) { os[i].upsample(o[i].process(0.004f) * 6.0f, buf); for (float& v : buf) v = fastTanh(foldback(v)); s += os[i].downsample(buf); } return s; });
        check(p * 8 < 12.0, "per-voice 4x oversampled drive (osc + up + fold/tanh + down): %.3f %%/voice, %.2f %% for 8", p, p * 8);
    }
    {
        Reverb rv; rv.prepare((float)FS); rv.setMix(0.3f);
        Chorus ch; ch.prepare((float)FS); ch.setVoices(3);
        StereoDelay dl; dl.prepare((float)FS);
        Rng r(2);
        const double pr = benchPercent(1, secs, [&] { float l = r.bipolar(), rr = r.bipolar(); rv.process(l, rr); return l + rr; });
        const double pc = benchPercent(1, secs, [&] { float l, rr; ch.process(r.bipolar(), l, rr); return l + rr; });
        const double pd = benchPercent(1, secs, [&] { float l = r.bipolar(), rr = r.bipolar(); dl.process(l, rr); return l + rr; });
        check(pr < 3.0 && pc < 1.0 && pd < 1.0, "effects (stereo): reverb %.3f %%, chorus(3 voices) %.3f %%, delay %.3f %%", pr, pc, pd);
    }
    {
        Rng r(2);
        SpaceReverb sp; sp.prepare((float)FS);
        SafetyLimiter lz, la; lz.prepare((float)FS); la.prepare((float)FS, 1.5f);
        const double ps = benchPercent(1, secs, [&] { float l = r.bipolar(), rr = r.bipolar(); sp.process(l, rr); return l + rr; });
        const double pq = benchPercent(1, secs, [&] { float l = 0.3f * r.bipolar(), rr = l; la.process(l, rr); return l + rr; });
        const double pz = benchPercent(1, secs, [&] { float l = 1.5f * r.bipolar(), rr = l; lz.process(l, rr); return l + rr; });
        const double pl = benchPercent(1, secs, [&] { float l = 1.5f * r.bipolar(), rr = l; la.process(l, rr); return l + rr; });
        check(ps < 3.0 && pl < 1.0, "SpaceReverb %.3f %%, limiter idle %.3f %%, zero-latency working %.3f %%, look-ahead working %.3f %%", ps, pq, pz, pl);
        AdaaDrive<ShapeTanh> dt; AdaaDrive<ShapeTanhR> dr; AdaaDrive<ShapeFold> df; ModDelay md; md.prepare((float)FS, 30.0f);
        StereoWidener sw; sw.prepare((float)FS); sw.setSpread(0.5f); VoiceVariation vv; vv.prepare((float)FS, 1);
        ColorNoise cn; cn.prepare((float)FS);
        const double a = benchPercent(1, secs, [&] { return dt.process(4.0f * r.bipolar()); });
        const double b = benchPercent(1, secs, [&] { return dr.process(4.0f * r.bipolar()); });
        const double c = benchPercent(1, secs, [&] { return df.process(4.0f * r.bipolar()); });
        const double d = benchPercent(1, secs, [&] { return md.process(r.bipolar(), 3.0f); });
        const double e = benchPercent(1, secs, [&] { float l = r.bipolar(), rr = l; sw.process(l, rr); return l + rr; });
        const double f = benchPercent(1, secs, [&] { return cn.process(); });
        int k = 0;
        const double g = benchPercent(1, secs, [&] { if (++k == 32) { k = 0; vv.tick(32); } return vv.cents(); });
        check(a < 2.0 && b < 2.0 && c < 2.0, "per channel: AdaaDrive tanh %.3f %%, tanhR %.3f %%, fold %.3f %%; ModDelay %.3f %%, widener %.3f %%, ColorNoise %.3f %%, VoiceVariation/32 %.4f %%", a, b, c, d, e, f, g);
    }
}

// ================================================================ regressions (bugs fixed 2026-12)
static void testRegressOsc() {
    say("\n== Regressions: oscillators, envelope, LFO\n");
    // PWM: the comparator edge must stay band-limited while the width moves (max step of a
    // band-limited +-1 edge is ~1.7 per sample, a raw edge shows as > 2)
    for (double f : {220.0, 880.0}) {
        BlepOsc o; o.setWave(Wave::Pulse); o.setPulseWidth(0.5f); o.reset();
        float mx = 0, p = 0;
        for (int i = 0; i < 96000; ++i) {
            o.setPulseWidth(0.5f + 0.4f * (float)std::sin(2 * PI * 6.0 * i / FS));
            const float y = o.process((float)(f / FS));
            if (i > 32) mx = std::max(mx, std::fabs(y - p));
            p = y;
        }
        check(mx < 1.9f, "PWM at 6 Hz, %.0f Hz: no raw edges (max step %.2f)", f, mx);
    }
    // the width crossing the phase backwards also needs a corrected edge
    {
        BlepOsc o; o.setWave(Wave::Pulse); Rng r(4); float mx = 0, p = 0;
        for (int i = 0; i < 48000; ++i) { if (i % 7 == 0) o.setPulseWidth(r.uniform()); const float y = o.process(0.003f); if (i > 32) mx = std::max(mx, std::fabs(y + 0.0f - p)); p = y; }
        check(std::isfinite(mx) && mx < 4.0f, "random pulse width every 7 samples: bounded (max step %.2f)", mx);
    }
    // wavetable read: imaging noise of a low saw
    {
        WavetableBank bank; bank.buildFromPartials(1, [](int, int h, float& a, float& p) { a = 1.0f / h; p = 0; });
        for (double f : {55.0, 110.0}) {
            WavetableOsc w; w.setBank(&bank); std::vector<float> x(1 << 17);
            for (auto& v : x) v = w.process((float)(f / FS), 0);
            const AliasResult r = measureAliases(x, f, FS, 18000);
            check(r.totalDb < (f < 60 ? -56.0 : -70.0), "wavetable saw %.0f Hz: total non-harmonic energy %.1f dB (linear reads: %s)", f, r.totalDb, f < 60 ? "-52.5" : "-61.6");
        }
    }
    {
        Fm4 fm; fm.setSampleRate((float)FS); fm.setAlgorithm(7); fm.setRatio(1, 14);
        const float lv[4] = {1, 1, 0, 0}; std::vector<float> x(1 << 17);
        for (auto& v : x) v = fm.process((float)(2093.0 / FS), lv);
        check(measureAliases(x, 2093.0, FS, 20000).worstDb < -80, "FM carrier at 14 x C7 (29 kHz) is silent instead of aliasing: %.1f dB", measureAliases(x, 2093.0, FS, 20000).worstDb);
    }
    {
        PdOsc pd; pd.setShapes(PdOsc::Saw, PdOsc::Reso2); std::vector<float> x(1 << 17);
        for (auto& v : x) v = pd.process((float)(220.0 / FS), 0.8f);
        const AliasResult r = measureAliases(x, 110.0, FS, 20000);
        check(r.worstDb < -80, "PD alternating saw / resonance: no step at the cycle boundary, worst alias %.1f dB", r.worstDb);
    }
    // NaN must neither crash (table index) nor stick
    {
        WavetableBank bank; bank.buildFromPartials(3, [](int, int h, float& a, float& p) { a = 1.0f / h; p = 0; });
        WavetableOsc w; w.setBank(&bank); BlepOsc s; s.setWave(Wave::Sine); BlepOsc q; Supersaw ss; PdOsc pd;
        w.process(0.01f, NaN); w.process(NaN, 0.5f); s.process(NaN); q.process(NaN); ss.process(NaN); pd.process(NaN, NaN);
        (void)sinLut(sineTable(), NaN); (void)sinLut(sineTable(), 1e20f);
        float sum = 0; for (int i = 0; i < 64; ++i) sum = w.process(0.01f, 0.5f) + s.process(0.01f) + q.process(0.01f) + ss.process(0.01f) + pd.process(0.01f, 0.5f);
        check(std::isfinite(sum), "oscillators recover from NaN pitch / position (%.3f)", sum);
    }
    // ADSR
    {
        Adsr e; e.setSampleRate((float)FS); e.setParams(0.001f, 0.5f, 0.2f, 0.3f); e.noteOn(true);
        for (int i = 0; i < 4800; ++i) e.process();
        float p = e.level(), mx = 0; e.setSustain(0.9f);
        for (int i = 0; i < 24000; ++i) { const float v = e.process(); mx = std::max(mx, std::fabs(v - p)); p = v; }
        check(mx < 0.002f && std::fabs(p - 0.9f) < 1e-3f, "raising the sustain during the decay glides (max step %.5f, arrives at %.3f)", mx, p);
        for (float fs : kRates) {
            Adsr a; a.setSampleRate(fs); a.setParams(30.0f, 30.0f, 0.0f, 1.0f); a.noteOn(true);
            double n = 0; while (a.stage() == Adsr::Attack && n < 1e7) { a.process(); ++n; }
            Adsr b; b.setSampleRate(fs); b.setParams(0.001f, 0.02f, 0.5f, 1.0f); b.noteOn(true);
            for (int i = 0; i < (int)fs / 4; ++i) b.process();
            b.setSustain(1.0f); int k = 0; while (b.process() < 0.81606f && k < 1000000) ++k;
            const double err = 100.0 * (n / fs / 30.0 - 1.0), tc = 1000.0 * k / fs;
            check(std::fabs(err) < 0.1 && std::fabs(tc - 20.8) < 0.3, "%6.0f Hz: 30 s attack error %+.3f %%, sustain follow %.1f ms", fs, err, tc);
        }
    }
    // LFO
    {
        Lfo l; l.setSampleRate(192000.0f); l.setShape(Lfo::SawUp); l.setRateHz(0.05f);
        long n = 0; float p = l.process();
        while (n < 100000000) { const float v = l.process(); ++n; if (v < p - 1) break; p = v; }
        const double hz = 192000.0 / n;
        check(std::fabs(hz / 0.05 - 1) < 1e-3, "LFO 0.05 Hz at 192 kHz: %.5f Hz", hz);
        // song position reported a hair late, block boundary exactly on the wrap (120 bpm, 1/4)
        for (Lfo::Shape sh : {Lfo::SmoothRandom, Lfo::SampleHold}) {
            Lfo s; s.setSampleRate((float)FS); s.setShape(sh); s.setSync(true, 1.0f);
            float pv = 0, mx = 0; int changes = 0;
            for (int b = 0; b < 2000; ++b) {
                s.beginBlock(120.0, b * 480 / 24000.0 - 1e-9 * (b % 3), true);
                for (int i = 0; i < 480; ++i) { const float v = s.process(); if (b > 1) { mx = std::max(mx, std::fabs(v - pv)); changes += v != pv; } pv = v; }
            }
            if (sh == Lfo::SmoothRandom) check(mx < 1e-3f, "synced smooth random with a jittery host clock: no jumps (max step %.5f)", mx);
            else check(changes >= 38 && changes <= 40, "synced sample & hold: one new value per beat (%d in 40 beats)", changes);
        }
    }
    {
        Smoother s; s.setTime(0.1f, 192000.0f); s.snap(0); s.setTarget(1); for (int i = 0; i < 400000; ++i) s.next();
        check(s.settled(), "slow Smoother reports settled() (stops %.1e short of the target)", 1 - s.cur);
    }
}

static void testRegressAlloc() {
    say("\n== Regressions: voice allocator\n");
    using VA = VoiceAllocator<8>;
    VoiceEvent ev[8];
    {
        VoiceAllocator<4> va;
        for (int i = 0; i < 4; ++i) va.noteOn(40 + i, 1, ev);
        const float lv[4] = {0.5f, 0.4f, 0.02f, 0.6f};
        for (int k = 0; k < 2; ++k) for (int i = 0; i < 4; ++i) va.setVoiceLevel(i, lv[i]);
        int used[4] = {}, first = -1;
        for (int i = 0; i < 3; ++i) { va.noteOn(60 + i, 1, ev); if (i == 0) first = ev[0].voice; used[ev[0].voice]++; }
        check(first == 2 && *std::max_element(used, used + 4) == 1, "a 3-note chord into full polyphony takes 3 different voices (first the quietest, %d)", first);
        // attack phase: a new voice reports a low but rising level and must not be the next victim
        va.reset();
        for (int i = 0; i < 4; ++i) { va.noteOn(40 + i, 1, ev); for (int k = 0; k < 3; ++k) va.setVoiceLevel(ev[0].voice, 0.7f); }
        va.noteOn(60, 1, ev); const int nv = ev[0].voice;
        va.setVoiceLevel(nv, 0.01f); va.setVoiceLevel(nv, 0.05f);
        va.noteOn(61, 1, ev);
        check(ev[0].voice != nv, "a voice in its attack is not stolen by the next note");
    }
    { VA va; for (int i = 0; i < 8; ++i) va.noteOn(40 + i, 1, ev); va.setMaxVoices(4); int r = 0; for (int i = 0; i < 8; ++i) r += va.noteOff(40 + i, ev); check(r == 8, "polyphony lowered with 8 keys down: %d of 8 released", r); }
    { VA va; va.sustainPedal(true, ev); for (int i = 0; i < 8; ++i) { va.noteOn(40 + i, 1, ev); va.noteOff(40 + i, ev); } va.setMaxVoices(4); const int r = va.sustainPedal(false, ev); check(r == 8, "polyphony lowered with 8 pedalled notes: %d of 8 released", r); }
    { VA va; va.noteOn(60, 1, ev); va.noteOn(64, 1, ev); va.setMode(VA::Mode::Mono); int r = va.noteOff(60, ev); r += va.noteOff(64, ev); check(r == 2, "poly -> mono with 2 keys down: %d of 2 released", r); }
    { VA va; va.setMode(VA::Mode::Legato); va.noteOn(60, 1, ev); va.noteOn(64, 1, ev); va.setMode(VA::Mode::Poly); int r = va.noteOff(60, ev); r += va.noteOff(64, ev); check(r == 1 && va.heldNotes() == 0, "legato -> poly: the sounding note is released, the key stack is empty"); }
    { VA va; va.setMode(VA::Mode::Mono); va.setUnison(4); va.noteOn(60, 1, ev); va.setUnison(2); const int r = va.noteOff(60, ev); check(r == 4, "mono unison 4 -> 2 while held: %d of 4 released", r); }
    {   // fuzz: whatever happens, after all keys and the pedal are up no gate may be left
        Rng r(77); int stuck = 0, over = 0;
        for (int run = 0; run < 300; ++run) {
            VA va; bool key[16] = {};
            for (int i = 0; i < 400; ++i) {
                const uint32_t a = r.nextU32() % 100; const int k = (int)(r.nextU32() % 16); int n = 0;
                if (a < 40) { n = va.noteOn(48 + k, 0.5f, ev); key[k] = true; }
                else if (a < 78) { n = va.noteOff(48 + k, ev); key[k] = false; }
                else if (a < 88) n = va.sustainPedal(r.uniform() < 0.5f, ev);
                else if (a < 91) va.setMaxVoices(1 + (int)(r.nextU32() % 8));
                else if (a < 93) va.setMode((VA::Mode)(r.nextU32() % 3));
                else if (a < 95) va.setUnison(1 + (int)(r.nextU32() % 4));
                else { const int v = (int)(r.nextU32() % 8); if (!va.voice(v).gate) va.voiceFinished(v); }
                over += n > 8;
            }
            for (int k = 0; k < 16; ++k) if (key[k]) va.noteOff(48 + k, ev);
            va.sustainPedal(false, ev);
            for (int v = 0; v < 8; ++v) stuck += va.voice(v).gate;
        }
        check(stuck == 0 && over == 0, "300 random sessions with mode / unison / polyphony changes: %d stuck notes", stuck);
    }
}

static void testRegressFx() {
    say("\n== Regressions: effects\n");
    // modulation of the reverb after a long session (the old phase accumulator froze after 9 min at
    // 48 kHz, 2 min at 192 kHz)
    {
        const float fs = 192000.0f;
        Reverb r; r.prepare(fs); r.setDecay(0.3f); r.setModulation(1); r.setMix(1); r.setDamping(0.2f);
        for (long i = 0; i < (long)fs * 150; ++i) { float a = 0, b = 0; r.process(a, b); }
        double mn = 1e9, mx = 0, s = 0, c = 0;
        for (int i = 0; i < (int)fs * 4; ++i) {
            const double ph = 2 * PI * (i % 192) / 192.0; float a = 0.3f * (float)std::sin(ph), b = a;
            r.process(a, b); s += a * std::sin(ph); c += a * std::cos(ph);
            if ((i + 1) % 19200 == 0) { const double A = std::hypot(s, c); s = c = 0; if (i > fs) { mn = std::min(mn, A); mx = std::max(mx, A); } }
        }
        check(db(mx / mn) > 1.0, "reverb modulation still moves after 2.5 min at 192 kHz (%.1f dB of level movement on a steady tone)", db(mx / mn));
    }
    // no interpolation noise: a 5 kHz tone through the modulated tank
    {
        Reverb r; r.prepare((float)FS); r.setDecay(2); r.setModulation(1); r.setMix(1); r.setDamping(0);
        std::vector<float> x((1 << 16) + 96000);
        for (size_t i = 0; i < x.size(); ++i) { float a = 0.3f * (float)std::sin(2 * PI * 5000.0 * i / FS), b = a; r.process(a, b); x[i] = a; }
        const Spectrum s = spectrum(x, x.size() - (1 << 16), 1 << 16, FS);
        double fu = 0, e = 0;
        for (int k = 40; k < s.n / 2 - 3000; ++k) { const double d = std::fabs(k * s.binHz - 5000); if (d < 200) fu = std::max(fu, s.mag[k]); else if (d > 600) e += s.mag[k] * s.mag[k]; }
        const double t = 10 * std::log10(e / 2 / (fu * fu));
        check(t < -80, "5 kHz through the reverb, modulation 1: noise %.1f dB (allpass interpolation: -47)", t);
    }
    // the decay must hold in the treble too
    {
        Reverb r; r.prepare((float)FS); r.setDecay(3); r.setModulation(0.5f); r.setMix(1); r.setDamping(0); r.setSize(0.8f);
        for (double f : {1000.0, 5000.0, 9000.0}) {
            r.reset(); OnePole dummy; (void)dummy;
            Svf bl, br; for (Svf* b : {&bl, &br}) { b->setSampleRate((float)FS); b->setMode(Svf::BP); b->setCutoff((float)f); b->setQ(4); }
            const int len = (int)FS * 5; std::vector<float> L(len), R(len); Rng n(3);
            for (int i = 0; i < len; ++i) { float a = i < 2400 ? n.bipolar() : 0, b = a; r.process(a, b); L[i] = bl.process(a); R[i] = br.process(b); }
            const double rt = measureRt60(L, R, FS);
            check(std::fabs(rt / 3.0 - 1) < (f < 6000 ? 0.05 : 0.15), "RT60 around %.0f Hz: %.2f s (target 3)", f, rt);
        }
    }
    for (float fs : {48000.0f, 192000.0f}) {
        StereoDelay d; d.prepare(fs, 4); d.setTime(3.0f); d.snapTime(); d.setTime(1.5f); d.setMix(1); d.setPingPong(false); d.setFeedback(0);
        for (int i = 0; i < (int)fs * 4; ++i) { float a = 0, b = 0; d.process(a, b); }
        int pk = 0; float mx = 0;
        for (int i = 0; i < (int)fs * 2; ++i) { float a = i == 0, b = a; d.process(a, b); if (std::fabs(a) > mx) { mx = std::fabs(a); pk = i; } }
        check(std::fabs(pk - 1.5 * fs) < 0.6, "%6.0f Hz: delay glided from 3 s to 1.5 s lands on the sample (%d)", fs, pk);
    }
    // settings made between reset() and the first sample count as the start values (repeatable renders)
    {
        std::vector<float> first; bool same = true; StereoDelay d; Chorus ch; Reverb rv; SpaceReverb sp;
        for (int run = 0; run < 2; ++run) {
            if (run == 0) { d.prepare((float)FS); ch.prepare((float)FS); rv.prepare((float)FS); sp.prepare((float)FS); }
            d.reset(); ch.reset(); rv.reset(); sp.reset();
            d.setTime(0.05f); d.setFeedback(0.7f); ch.setDepth(1); ch.setDelayMs(6); rv.setModulation(0.9f); rv.setDecay(2); sp.setModulation(1); sp.setSize(0.9f);
            Rng n(12); std::vector<float> out;
            for (int i = 0; i < 24000; ++i) { const float x = n.bipolar(); float a = x, b = x, c, e, f = x, g = x, h = x, k = x; d.process(a, b); ch.process(x, c, e); rv.process(f, g); sp.process(h, k); out.push_back(a + b + c + e + f + g + h + k); }
            if (run == 0) first = out; else same = out == first;
            d.setTime(0.3f); d.setFeedback(0.1f); ch.setDepth(0.1f); rv.setModulation(0.1f); sp.setSize(0.1f);
            for (int i = 0; i < 12000; ++i) { float a = 0.1f, b = 0.1f, c, e; d.process(a, b); rv.process(a, b); sp.process(a, b); ch.process(0.1f, c, e); }
        }
        check(same, "reset + settings + render twice: bit-identical (delay, chorus, reverbs)");
    }
    // reset() must be cheap (it runs on the audio thread at patch changes) and complete
    {
        const float fs = 192000.0f; StereoDelay d; d.prepare(fs, 4); d.setTime(1.0f); d.setFeedback(0.9f); d.setMix(1); d.snapTime();
        Reverb rv; rv.prepare(fs); rv.setMix(1); rv.setDecay(10); Rng n(8);
        double best = 1e9; float leak = 0;
        for (int k = 0; k < 6; ++k) {
            const int len = k == 3 ? 5000 : 120000;      // once in quick succession, before the spare buffer is wiped
            for (int i = 0; i < len; ++i) { float a = n.bipolar(), b = a, c = a, e = a; d.process(a, b); rv.process(c, e); }
            const auto t = Clock::now(); d.reset(); rv.reset(); best = std::min(best, secondsSince(t));
            for (int i = 0; i < (int)fs; ++i) { float a = 0, b = 0, c = 0, e = 0; d.process(a, b); rv.process(c, e); leak = std::max(leak, std::fabs(a) + std::fabs(b) + std::fabs(c) + std::fabs(e)); }
            if (k == 2) d.reset();                       // twice in a row
        }
        check(leak == 0.0f && best < 50e-6, "192 kHz: delay + reverb reset takes %.1f us and leaves nothing behind (%.1e)", best * 1e6, leak);
    }
    // parameter jumps while a 200 Hz sine runs through: no step larger than the sine's own slope x 2
    {
        const float own = 0.5f * (float)(2 * PI * 200 / FS);
        auto run = [&](const char* name, auto&& proc, auto&& poke) {
            float p = 0, mx = 0;
            for (int i = 0; i < (int)FS * 3; ++i) {
                if (i > 24000 && i % 4800 == 0) poke((i / 4800) % 2);
                const float y = proc(0.5f * (float)std::sin(2 * PI * 200 * i / FS));
                if (i > 9600) mx = std::max(mx, std::fabs(y - p));
                p = y;
            }
            check(mx < 2 * own, "%s: max step %.4f (the sine itself: %.4f)", name, mx, own);
        };
        Chorus ch; ch.prepare((float)FS); ch.setMix(1); ch.setDepth(0.2f);
        run("chorus depth jumps", [&](float x) { float l, r; ch.process(x, l, r); return l; }, [&](int k) { ch.setDepth(k ? 1.0f : 0.2f); });
        Chorus c1; c1.prepare((float)FS); c1.setMix(1); c1.setDepth(1); c1.setDelayMs(1); c1.setRate(1);
        run("chorus with 1 ms delay and full depth", [&](float x) { float l, r; c1.process(x, l, r); return l; }, [](int) {});
        Ensemble en; en.prepare((float)FS); en.setMix(1); en.setDepth(0.2f);
        run("ensemble depth jumps", [&](float x) { float l, r; en.process(x, l, r); return l; }, [&](int k) { en.setDepth(k ? 1.0f : 0.2f); });
        Reverb rv; rv.prepare((float)FS); rv.setMix(1); rv.setModulation(0); rv.setDecay(1);
        run("reverb modulation jumps", [&](float x) { float l = x, r = x; rv.process(l, r); return l; }, [&](int k) { rv.setModulation(k ? 1.0f : 0.0f); });
    }
    for (float damp : {0.0f, 0.5f, 0.8f}) {
        CombFilter c; c.prepare((float)FS, 0.1f); c.setFrequency(440); c.setFeedback(0.98f); c.setDamping(damp);
        std::vector<float> x(1 << 17); for (size_t i = 0; i < x.size(); ++i) x[i] = c.process(i < 50 ? 1.0f : 0.0f);
        const double f = peakHz(spectrum(x, 2000, 1 << 16, FS), 440, 60);
        check(std::fabs(cents(f, 440)) < 1.0, "comb tuned to 440 Hz, damping %.1f: %.2f Hz (%+.2f cents)", damp, f, cents(f, 440));
    }
    // one NaN sample must not kill anything that has memory
    {
        LadderFilter lf; lf.setSampleRate((float)FS); Svf sv; sv.setSampleRate((float)FS); OnePole op; op.setCutoff(500, (float)FS); DcBlocker dc;
        CombFilter cb; cb.prepare((float)FS, 0.02f); cb.setFrequency(300); cb.setFeedback(0.9f);
        Chorus ch; ch.prepare((float)FS); Ensemble en; en.prepare((float)FS); StereoDelay sd; sd.prepare((float)FS); sd.setTime(0.01f); sd.snapTime(); sd.setFeedback(0.9f);
        Reverb rv; rv.prepare((float)FS); Oversampler<4> os; CabinetEq cab; cab.setSampleRate((float)FS);
        auto all = [&](float x) {
            float b[4], l, r, l2, r2, a = x, c = x, d = x, e = x;
            os.upsample(x, b); ch.process(x, l, r); en.process(x, l2, r2); sd.process(a, c); rv.process(d, e);
            return lf.process(x) + sv.process(x) + op.lp(x) + dc.process(x) + cb.process(x) + os.downsample(b) + cab.process(x) + l + r + l2 + r2 + a + c + d + e;
        };
        for (int i = 0; i < 500; ++i) all(0.1f);
        all(NaN); all(std::numeric_limits<float>::infinity()); all(NaN);
        float y = 0; int bad = 0;
        for (int i = 0; i < 48000; ++i) { y = all(0.1f); if (i > 1000) bad += !std::isfinite(y); }
        check(bad == 0, "filters, delays, reverb, oversampler recover from NaN / Inf input (%d bad samples)", bad);
    }
}

static void testDsp() {
    say("\n== common/dsp: FFT and SVF\n");
    for (int n : {64, 4096, 65536}) {
        dsp::FFT f; f.init(n); std::vector<dsp::Cf> x(n), y; Rng r(1); double e = 0, p = 0;
        for (auto& c : x) c = {r.bipolar(), r.bipolar()};
        y = x; f.forward(y.data()); double pf = 0; for (auto& c : y) pf += (double)c.r * c.r + (double)c.i * c.i;
        f.inverse(y.data());
        for (int i = 0; i < n; ++i) { e += std::pow((double)y[i].r - x[i].r, 2) + std::pow((double)y[i].i - x[i].i, 2); p += (double)x[i].r * x[i].r + (double)x[i].i * x[i].i; }
        for (int i = 0; i < n; ++i) x[i] = {(float)std::cos(2 * PI * 5 * i / n), 0};
        f.forward(x.data());
        check(10 * std::log10(e / p) < -120 && std::fabs(pf / n / p - 1) < 1e-5 && std::fabs(x[5].r / n - 0.5) < 1e-5, "FFT %d: round trip error %.0f dB, Parseval and bin scaling exact", n, 10 * std::log10(e / p));
    }
    for (float fs : kRates) {
        dsp::SVF lp, hp, bell; const double fc = 1000; lp.lp(fc, 0.70710678, fs); hp.hp(fc, 0.70710678, fs); bell.bell(fc, 1.0, 6.0, fs);
        const int len = (int)fs / 2; std::vector<float> in(len), a(len), b(len), c(len);
        for (int i = 0; i < len; ++i) { in[i] = 0.5f * (float)std::sin(2 * PI * fc * i / fs); a[i] = (float)lp.tick(in[i]); b[i] = (float)hp.tick(in[i]); c[i] = (float)bell.tick(in[i]); }
        const double r = toneAmp(in, len / 4, len, fc, fs), ga = db(toneAmp(a, len / 4, len, fc, fs) / r), gb = db(toneAmp(b, len / 4, len, fc, fs) / r), gc = db(toneAmp(c, len / 4, len, fc, fs) / r);
        // hostile settings must stay finite
        dsp::SVF h; bool fin = true; Rng n(2);
        for (double q : {0.0, 1e-9, 1000.0}) for (double f : {-5.0, 0.0, 1e9, (double)NaN}) { h.reset(); h.lp(f, q, fs); for (int i = 0; i < 2000; ++i) fin &= std::isfinite(h.tick(n.bipolar())); h.bell(f, q, 24, fs); for (int i = 0; i < 2000; ++i) fin &= std::isfinite(h.tick(n.bipolar())); }
        check(std::fabs(ga + 3.01) < 0.02 && std::fabs(gb + 3.01) < 0.02 && std::fabs(gc - 6) < 0.02 && fin, "%6.0f Hz SVF at fc: LP %.2f, HP %.2f, bell %+.2f dB; finite at zero / negative / NaN settings", fs, ga, gb, gc);
    }
}

static void testRates() {
    say("\n== All sample rates: stability at the parameter extremes\n");
    for (float fs : kRates) {
        Rng r(3); bool fin = true; float ml = 0, ms = 0;
        LadderFilter lf; lf.setSampleRate(fs); lf.setResonance(1);
        Svf sv; sv.setSampleRate(fs); sv.setResonance(1);
        for (int i = 0; i < (int)fs * 2; ++i) {
            lf.setCutoffFast(i % 2000 < 1000 ? 22000.0f : 5.0f); sv.setCutoffFast(i % 777 < 388 ? 22000.0f : 20.0f);
            const float a = lf.process(r.bipolar()), b = sv.process(r.bipolar());
            fin &= std::isfinite(a) && std::isfinite(b); ml = std::max(ml, std::fabs(a)); ms = std::max(ms, std::fabs(b));
        }
        // ladder self-oscillation pitch
        LadderFilter lo; lo.setSampleRate(fs); lo.setCutoff(1000); lo.setResonance(1);
        std::vector<float> y((1 << 16) + 24000); for (size_t i = 0; i < y.size(); ++i) y[i] = lo.process(i < 10 ? 0.1f : 0.0f);
        const double pf = peakHz(spectrum(y, 24000, 1 << 16, fs), 1000, 200);
        Reverb rv; rv.prepare(fs); rv.setSize(1); rv.setDecay(30); rv.setModulation(1); rv.setMix(1);
        StereoDelay sd; sd.prepare(fs); sd.setTime(4.0f); sd.setFeedback(0.98f);
        Chorus ch; ch.prepare(fs); ch.setDelayMs(12); ch.setDepth(1); Ensemble en; en.prepare(fs); en.setDepth(1);
        SpaceReverb sp; sp.prepare(fs); sp.setSize(1); sp.setDecay(20); sp.setBassDecay(1.5f); sp.setModulation(1); sp.setPreDelay(0.2f); sp.setMix(1);
        float mx = 0;
        for (int i = 0; i < (int)fs * 3; ++i) {
            const float x = i < fs ? r.bipolar() : 0.0f; float a = x, b = -x, c = x, d = x, e, f, g = x, h = x, k, l;
            rv.process(a, b); sd.process(c, d); ch.process(x, e, f); en.process(x, k, l); sp.process(g, h);
            const float s = a + b + c + d + e + f + g + h + k + l; fin &= std::isfinite(s); mx = std::max(mx, std::fabs(s));
        }
        check(fin && ml < 3 && ms < 60 && mx < 60 && std::fabs(cents(pf, 1000)) < 2, "%6.0f Hz: finite; ladder peak %.1f, SVF Q 50 with cutoff jumps %.1f, effects %.1f, ladder tuning %+.2f cents", fs, ml, ms, mx, cents(pf, 1000));
        // oversampler: usable band and alias rejection scale with the rate
        Oversampler<2> os; double worst = 0;
        for (double f : {100.0, 0.25 * fs, 0.4535 * fs}) {
            os.reset(); std::vector<float> in(16384), out(16384); float b[2];
            for (int i = 0; i < 16384; ++i) { in[i] = 0.5f * (float)std::sin(2 * PI * f * i / fs); os.upsample(in[i], b); out[i] = os.downsample(b); }
            worst = std::max(worst, std::fabs(db(toneAmp(out, 4096, 16384, f, fs) / toneAmp(in, 4096, 16384, f, fs))));
        }
        check(worst < 0.03, "%6.0f Hz: 2x oversampler flat to %.0f Hz within %.4f dB", fs, 0.4535 * fs, worst);
    }
}

// ================================================================ opt-in blocks (blocks.h)
// true peak by 16x windowed-sinc interpolation (test-side reference, 64 taps)
static double truePeakRef(const std::vector<float>& x, size_t a, size_t b) {
    double mx = 0;
    static const std::vector<double> tab = [] {
        std::vector<double> t(16 * 64);
        for (int p = 0; p < 16; ++p) for (int k = 0; k < 64; ++k) {
            const double u = k - 32 + p / 16.0, w = 0.5 + 0.5 * std::cos(PI * u / 32.5);
            t[p * 64 + k] = (std::fabs(u) < 1e-12 ? 1.0 : std::sin(PI * u) / (PI * u)) * w;
        }
        return t; }();
    for (size_t i = std::max<size_t>(a, 40); i + 40 < b; ++i) {
        if (std::fabs(x[i]) < 0.4 && std::fabs(x[i + 1]) < 0.4) continue;
        for (int p = 0; p < 16; ++p) { double s = 0; for (int k = 0; k < 64; ++k) s += tab[p * 64 + k] * x[i + 32 - k]; mx = std::max(mx, std::fabs(s)); }
    }
    return mx;
}

static void testLimiter() {
    say("\n== SafetyLimiter\n");
    const double ceil = std::pow(10.0, -0.3 / 20);
    for (float la : {0.0f, 1.5f}) {
        const char* nm = la > 0 ? "look-ahead" : "zero latency";
        SafetyLimiter lim; lim.prepare((float)FS, la);
        const int D = lim.latencySamples();
        // transparent below -1 dBFS
        {
            Rng r(5); std::vector<float> in(48000), out(48000); OnePole lp; lp.setCutoff(6000, (float)FS); int diff = 0;
            for (int i = 0; i < 48000; ++i) { in[i] = clampf(1.5f * lp.lp(r.bipolar()), -0.5f, 0.5f); if (i > 24000) in[i] = 0.885f * (float)std::sin(2 * PI * 300 * i / FS) * std::min(1.0f, (i - 24000) / 2000.0f); float a = in[i], b = a; lim.process(a, b); out[i] = a; if (i >= D) diff += std::fabs(out[i] - in[i - D]) > 1e-14f; }
            check(diff == 0 && lim.gain() == 1.0f, "%s (%d samples): bit-exact below -1 dBFS (%d differing samples)", nm, D, diff);
        }
        // hot material: drums-like bursts + 12 kHz tone at +12 dB, ceiling and true peak
        {
            lim.reset(); Rng r(6); OnePole n1, n2; n1.setCutoff(14000, (float)FS); n2.setCutoff(14000, (float)FS); std::vector<float> out(96000), in(96000); float mx = 0;
            for (int i = 0; i < 96000; ++i) {
                const int k = i % 12000; const float env = std::exp(-k / 2500.0f);
                in[i] = 4.0f * env * (float)std::sin(2 * PI * 80 * k / FS) + 1.5f * env * n2.lp(n1.lp(r.bipolar())) + 0.9f * (float)std::sin(2 * PI * 11997.0 * i / FS + 0.7);
                float a = in[i], b = -a; lim.process(a, b); out[i] = a; mx = std::max(mx, std::max(std::fabs(a), std::fabs(b)));
            }
            const double tp = truePeakRef(out, 0, out.size());
            check(mx <= ceil + 1e-6 && (la == 0 || tp < ceil * 1.015), "%s: +12 dB material: sample peak %.2f dBFS, true peak %.2f dBTP (input %.1f)", nm, db(mx), db(tp), db(truePeakRef(in, 0, in.size())));
        }
        // inter-sample only: fs/4 sine at 45 degrees, samples at -1.5 dBFS, real peak +1.5 dBTP
        {
            lim.reset(); std::vector<float> out(24000);
            for (int i = 0; i < 24000; ++i) { float a = 1.19f * (float)std::sin(2 * PI * 0.25 * i + PI / 4), b = a; lim.process(a, b); out[i] = a; }
            const double tp = truePeakRef(out, 4800, out.size());
            check(tp < ceil * 1.01, "%s: hidden inter-sample peak +1.5 dBTP is brought to %.2f dBTP", nm, db(tp));
        }
        // clicks: a 100 Hz sine that swells through the threshold and back must stay smooth
        {
            lim.reset(); float p = 0, p1 = 0, mx = 0;
            for (int i = 0; i < 96000; ++i) {
                const float env = 0.5f + 1.5f * (0.5f - 0.5f * (float)std::cos(2 * PI * i / 48000.0));
                float a = env * (float)std::sin(2 * PI * 100 * i / FS), b = a; lim.process(a, b);
                const float d2 = a - 2 * p + p1; if (i > 200) mx = std::max(mx, std::fabs(d2)); p1 = p; p = a;   // curvature
            }
            check(mx < (la > 0 ? 0.004f : 0.02f), "%s: swell through the ceiling, largest curvature %.5f (sine alone %.5f)", nm, mx, 2.0 * std::pow(2 * PI * 100 / FS, 2));
        }
        // gain comes back to exactly 1, NaN / Inf are survivable
        {
            float a = 5, b = 5; for (int i = 0; i < 100; ++i) { a = b = 5; lim.process(a, b); }
            a = NaN; b = std::numeric_limits<float>::infinity(); lim.process(a, b);
            bool fin = true; int n = 0; for (int i = 0; i < 480000; ++i) { a = b = 0.1f; lim.process(a, b); fin &= std::isfinite(a + b); if (lim.gain() < 1.0f) n = i; }
            check(fin && lim.gain() == 1.0f && n < 200000 && a == 0.1f, "%s: recovers from NaN / Inf / overload to unity gain in %.2f s", nm, n / FS);
        }
    }
    {
        // THD of a -0.5 dBFS 1 kHz sine (just over the knee) vs hard clipping at the same level
        for (float amp : {0.94f, 1.41f}) {
            SafetyLimiter lim; lim.prepare((float)FS, 1.5f); std::vector<float> x(1 << 17);
            for (size_t i = 0; i < x.size(); ++i) { float a = amp * (float)std::sin(2 * PI * 1000 * i / FS), b = a; lim.process(a, b); x[i] = a; }
            double h = 0; for (int k = 2; k < 12; ++k) h += std::pow(toneAmp(x, 65536, x.size(), 1000.0 * k, FS), 2);
            const double thd = db(std::sqrt(h) / toneAmp(x, 65536, x.size(), 1000, FS));
            check(thd < -60, "look-ahead: %.1f dBFS sine comes out with THD %.1f dB", db(amp), thd);
        }
    }
    {
        DcFilter d; d.prepare((float)FS); float y = 0; for (int i = 0; i < 9600; ++i) y = d.process(0.5f);
        std::vector<float> in(96000), out(96000); DcFilter e; e.prepare((float)FS);
        for (int i = 0; i < 96000; ++i) { in[i] = 0.5f * (float)std::sin(2 * PI * 30 * i / FS); out[i] = e.process(in[i]); }
        const double g = db(toneAmp(out, 48000, 96000, 30, FS) / toneAmp(in, 48000, 96000, 30, FS));
        e.process(NaN); bool fin = true; for (int i = 0; i < 100; ++i) fin &= std::isfinite(e.process(0.1f)) || i < 1;
        check(std::fabs(y) < 0.005f && std::fabs(g) < 0.05 && fin, "DcFilter: DC 0.5 -> %.4f after 0.2 s, 30 Hz %.3f dB", y, g);
    }
}

static void testAdaa() {
    say("\n== ADAA shapers\n");
    const double f = 4987.0; const int len = (1 << 16) + 8192;
    auto sine = [&](double g, auto&& p) { std::vector<float> x(len); for (int i = 0; i < len; ++i) x[i] = p((float)(g * std::sin(2 * PI * f * i / FS))); return x; };
    auto one = [&](const char* name, double g, auto shape) {
        using S = decltype(shape);
        AdaaShaper<S> a; AdaaDrive<S> d; AdaaDrive<S, 4> d4; Oversampler<4> os; a.shape = shape; d.adaa.shape = shape; d4.adaa.shape = shape;
        const double n0 = measureAliases(sine(g, [&](float x) { return (float)shape.f(x); }), f, FS, 20000).totalDb;
        const double n1 = measureAliases(sine(g, [&](float x) { return a.process(x); }), f, FS, 20000).totalDb;
        const double n2 = measureAliases(sine(g, [&](float x) { return d.process(x); }), f, FS, 20000).totalDb;
        const double n5 = measureAliases(sine(g, [&](float x) { return d4.process(x); }), f, FS, 20000).totalDb;
        const double n4 = measureAliases(sine(g, [&](float x) { float b[4]; os.upsample(x, b); for (float& v : b) v = (float)shape.f(v); return os.downsample(b); }), f, FS, 20000).totalDb;
        check(n1 < n0 - 6 && n2 < n0 - 30 && n5 < n4 + 1.0, "%-10s x%.0f, 5 kHz: total alias %.1f dB plain, %.1f ADAA, %.1f AdaaDrive 2x, %.1f plain 4x, %.1f AdaaDrive 4x", name, g, n0, n1, n2, n4, n5);
        // antiderivative matches the function
        double e = 0; for (double x = -6; x < 6; x += 0.0137) e = std::max(e, std::fabs((shape.F(x + 1e-4) - shape.F(x - 1e-4)) / 2e-4 - shape.f(x)));
        check(e < 2e-3 || (std::string(name) == "fold" && e < 2e-2) || (std::string(name) == "hard clip" && e < 2e-2), "%-10s dF/dx = f within %.1e", name, e);
        // small signals: unity gain and flat
        double w = 0;
        for (double ff : {50.0, 1000.0, 10000.0, 20000.0}) {
            AdaaDrive<S> q; q.adaa.shape = shape; std::vector<float> in(16384), out(16384);
            for (int i = 0; i < 16384; ++i) { in[i] = 0.01f * (float)std::sin(2 * PI * ff * i / FS); out[i] = q.process(in[i]); }
            w = std::max(w, std::fabs(db(toneAmp(out, 4096, 16384, ff, FS) / toneAmp(in, 4096, 16384, ff, FS))));
        }
        check(w < 0.12, "%-10s AdaaDrive small-signal response within %.3f dB, 50 Hz - 20 kHz", name, w);
    };
    one("tanh", 6, ShapeTanh{}); one("tanhR", 6, ShapeTanhR{}); one("hard clip", 4, ShapeHardClip{}); one("fold", 3, ShapeFold{}); one("sine fold", 3, ShapeSineFold{});
    ShapeTube tb; tb.setBias(0.5f); one("tube", 5, tb);
    {
        AdaaTube t; t.prepare((float)FS); t.setBias(0.5f); std::vector<float> x(96000); double dc = 0;
        for (int i = 0; i < 96000; ++i) { x[i] = t.process(2.0f * (float)std::sin(2 * PI * 200 * i / FS)); if (i >= 48000) dc += x[i]; }
        const double h2 = db(toneAmp(x, 48000, 96000, 400, FS) / toneAmp(x, 48000, 96000, 200, FS));
        check(std::fabs(dc / 48000) < 1e-3 && h2 > -30, "AdaaTube: DC %.5f, 2nd harmonic %.1f dB", dc / 48000, h2);
        bool fin = true; Rng r(4); t.process(NaN); for (int i = 0; i < 48000; ++i) { if (i % 500 == 0) t.setBias(r.uniform()); fin &= std::isfinite(t.process(50.0f * r.bipolar())) ; }
        check(fin, "AdaaTube: finite after NaN, with +34 dB noise and moving bias");
    }
}

static void testSpace() {
    say("\n== SpaceReverb\n");
    static const char* names[] = {"room", "chamber", "plate"};
    for (int k = 0; k < 3; ++k) {
        double worst = 0;
        for (float rt : {0.4f, 1.2f, 4.0f}) {
            SpaceReverb r; r.prepare((float)FS); r.setKind((SpaceReverb::Kind)k); r.setDecay(rt); r.setDamping(0); r.setBassDecay(1); r.setMix(1); r.setEarly(0); r.setPreDelay(0); r.reset();
            const int len = (int)(FS * (rt * 1.5 + 0.2)); std::vector<float> L(len), R(len);
            for (int i = 0; i < len; ++i) { float a = i == 0 ? 1.0f : 0, b = a; r.process(a, b); L[i] = a; R[i] = b; }
            worst = std::max(worst, std::fabs(measureRt60(L, R, FS) / rt - 1));
        }
        // echo density right after 30 ms, against the hall
        SpaceReverb r; r.prepare((float)FS); r.setKind((SpaceReverb::Kind)k); r.setDecay(2); r.setMix(1); r.reset();
        std::vector<float> L((size_t)(FS * 0.1)); double cc = 0, ll = 0, rr = 0;
        for (size_t i = 0; i < L.size(); ++i) { float a = i == 0 ? 1.0f : 0, b = a; r.process(a, b); L[i] = a; if (i > 1440) { cc += a * b; ll += a * a; rr += b * b; } }
        const double rl = rms(L, 1440, L.size()); int busy = 0; for (size_t i = 1440; i < L.size(); ++i) busy += std::fabs(L[i]) > 0.1 * rl;
        const double dens = 100.0 * busy / (double)(L.size() - 1440), corr = cc / std::sqrt(ll * rr);
        check(worst < 0.1 && dens > 80 && std::fabs(corr) < 0.3, "%-7s RT60 within %.1f %% at 0.4 / 1.2 / 4 s, echo density 30-100 ms %.0f %%, L/R correlation %+.2f", names[k], 100 * worst, dens, corr);
    }
    {   // wet level stays in a usable range over the whole decay knob
        double lo = 1e9, hi = -1e9;
        for (float rt : {0.3f, 1.0f, 3.0f, 10.0f}) {
            SpaceReverb r; r.prepare((float)FS); r.setDecay(rt); r.setMix(1); Rng n(1); double e = 0; const int len = (int)FS * 8;
            for (int i = 0; i < len; ++i) { float a = 0.3f * n.bipolar(), b = 0.3f * n.bipolar(); r.process(a, b); if (i > len / 2) e += a * a; }
            const double d = 10 * std::log10(e / (len / 2) / (0.09 / 3)); lo = std::min(lo, d); hi = std::max(hi, d);
        }
        check(lo > -10 && hi < 4, "wet level for steady noise, decay 0.3..10 s: %.1f .. %.1f dB re input", lo, hi);
    }
    {   // live size sweep and random parameters: finite, no clicks on a sine
        SpaceReverb r; r.prepare((float)FS); r.setMix(1); r.setDecay(1.5f); float p = 0, mx = 0;
        for (int i = 0; i < (int)FS * 4; ++i) { if (i % 512 == 0) r.setSize(0.5f + 0.5f * (float)std::sin(i * 2e-5)); float a = 0.3f * (float)std::sin(2 * PI * 200 * i / FS), b = a; r.process(a, b); if (i > 4800) mx = std::max(mx, std::fabs(a - p)); p = a; }
        check(mx < 0.04f, "sweeping the size over a 200 Hz sine: max step %.4f", mx);
        Rng n(9); bool fin = true; mx = 0; r.process(p = NaN, p);
        for (int i = 0; i < (int)FS * 20; ++i) {
            if (i % 4000 == 0) { r.setSize(n.uniform()); r.setDecay(20 * n.uniform()); r.setDamping(n.uniform()); r.setBassDecay(1.5f * n.uniform()); r.setModulation(n.uniform()); r.setPreDelay(0.2f * n.uniform()); r.setKind((SpaceReverb::Kind)(n.nextU32() % 3)); r.setWidth(1.5f * n.uniform()); r.setEarly(n.uniform()); }
            float a = 0.5f * n.bipolar(), b = 0.5f * n.bipolar(); r.process(a, b); fin &= std::isfinite(a + b); mx = std::max(mx, std::fabs(a));
        }
        check(fin && mx < 10, "20 s random parameters after a NaN: finite, peak %.2f", mx);
        // silence decays to true zero-ish
        for (int i = 0; i < (int)FS * 30; ++i) { float a = 0, b = 0; r.setDecay(1); r.process(a, b); p = std::fabs(a); }
        check(p < 1e-6f, "tail dies out (%.1e after 30 s)", p);
    }
}

static void testSmallBlocks() {
    say("\n== BlockSmoother, VoiceVariation, ColorNoise, ModDelay, StereoWidener, MeterTap\n");
    {
        double v[3]; int k = 0;
        for (int n : {8, 64, 480}) { BlockSmoother s; s.prepare((float)FS, 20); s.snap(0); s.setTarget(1); for (int i = 0; i < 960; i += n) s.advance(n); v[k++] = s.value(); }
        BlockSmoother s; s.prepare((float)FS, 20); s.snap(0); const bool first = s.advance(32), second = s.advance(32); s.setTarget(1);
        int moves = 0; float p = 0, mx = 0; while (s.advance(32) && moves < 10000) { ++moves; for (int i = 0; i < 32; ++i) { const float y = s.next(); mx = std::max(mx, std::fabs(y - p)); p = y; } }
        check(std::fabs(v[0] - v[2]) < 0.02 && std::fabs(v[0] - 0.632) < 0.02 && first && !second && s.value() == 1.0f && mx < 0.0011f,
              "BlockSmoother: after 1 tau %.3f / %.3f / %.3f with chunks of 8 / 64 / 480; lands exactly after %d chunks; max gain step %.5f", v[0], v[1], v[2], moves, mx);
    }
    {
        double sd[2]; int k = 0;
        for (int n : {16, 256}) { VoiceVariation v; v.prepare((float)FS, 3); v.setAmount(1); double a = 0, b = 0; int c = 0; float base = v.cents(); (void)base; for (long i = 0; i < 48000L * 400; i += n) { v.tick(n); a += v.cents(); b += v.cents() * v.cents(); ++c; } sd[k++] = std::sqrt(b / c - a / c * a / c); }
        float lo = 1e9f, hi = -1e9f, mt = 0, step = 0, pr = 0; bool rep = true;
        for (uint32_t s = 0; s < 64; ++s) { VoiceVariation v, w; v.prepare((float)FS, s); w.prepare((float)FS, s); v.setAmount(1); w.setAmount(1); for (int i = 0; i < 200; ++i) { if (i % 50 == 0) { v.noteOn(); w.noteOn(); } v.tick(64); w.tick(64); if (i % 50) step = std::max(step, std::fabs(v.cents() - pr)); pr = v.cents(); rep &= v.cents() == w.cents(); lo = std::min(lo, v.cents()); hi = std::max(hi, v.cents()); mt = std::max(mt, std::fabs(v.timeMul() - 1)); } }
        VoiceVariation z; z.prepare((float)FS, 1); z.setAmount(0); z.noteOn(); z.tick(64);
        check(sd[0] > 0.8 && std::fabs(sd[0] / sd[1] - 1) < 0.25 && lo > -14 && hi < 14 && mt <= 0.1001f && rep && step < 0.2f && z.cents() == 0 && z.cutoffMul() == 1,
              "VoiceVariation: drift sd %.2f / %.2f cents at 16 / 256-sample ticks, 64 voices span %.1f..%.1f cents, max step %.3f, repeatable, amount 0 = off", sd[0], sd[1], lo, hi, step);
    }
    for (float tilt : {0.0f, -3.0f, -4.5f, -6.0f}) {
        double lv[2]; double slope[2]; int k = 0;
        for (float fs : {48000.0f, 192000.0f}) {
            ColorNoise c; c.setTilt(tilt); c.prepare(fs); const int n = 1 << 17; std::vector<double> pw(n / 2, 0.0);
            for (int a = 0; a < 6; ++a) { std::vector<float> x(n); for (auto& v : x) v = c.process(); const Spectrum s = spectrum(x, 0, n, fs); for (int i = 0; i < n / 2; ++i) pw[i] += s.mag[i] * s.mag[i] / 6; }
            const double bh = fs / n; auto band = [&](double a, double b) { double e = 0; int c2 = 0; for (int i = (int)(a / bh); i < (int)(b / bh); ++i, ++c2) e += pw[i]; return 10 * std::log10(e / c2); };
            slope[k] = (band(5120, 10240) - band(80, 160)) / 6; double e = 0; for (int i = (int)(20 / bh); i < (int)(20000 / bh); ++i) e += pw[i]; lv[k++] = 10 * std::log10(e / 4);
        }
        check(std::fabs(slope[0] - tilt) < 0.35 && std::fabs(slope[1] - tilt) < 0.35 && std::fabs(lv[0] - lv[1]) < 0.7, "ColorNoise tilt %+.1f: %.2f dB/oct at 48k, %.2f at 192k; level difference %.2f dB", tilt, slope[0], slope[1], lv[0] - lv[1]);
    }
    {
        ModDelay d; d.prepare((float)FS, 50); d.setDelaySamples(100); d.snap(); int pk = -1; for (int i = 0; i < 300; ++i) if (d.process(i == 0 ? 1.0f : 0.0f) > 0.5f) pk = i;
        double g[2]; int k = 0;
        for (auto q : {ModDelay::Normal, ModDelay::HQ}) { ModDelay m; m.prepare((float)FS, 50); m.setQuality(q); m.setDelaySamples(100.5); m.snap(); std::vector<float> in(16384), out(16384); for (int i = 0; i < 16384; ++i) { in[i] = 0.5f * (float)std::sin(2 * PI * 10000 * i / FS); out[i] = m.process(in[i]); } g[k++] = db(toneAmp(out, 4096, 16384, 10000, FS) / toneAmp(in, 4096, 16384, 10000, FS)); }
        check(pk == 100 && g[0] > -0.6 && g[1] > -0.25, "ModDelay: 100 samples -> %d; 10 kHz at half a sample: Hermite %.2f dB, Lagrange %.2f dB", pk, g[0], g[1]);
        float mx = 0, p = 0; ModDelay m; m.prepare((float)FS, 500); m.setDelayMs(50); m.snap(); Rng r(5);
        for (int i = 0; i < 96000; ++i) { if (i % 3000 == 0) m.jumpToMs(1 + 480 * r.uniform()); if (i % 7000 == 0) m.setDelayMs(1 + 480 * r.uniform()); const float y = m.process(0.5f * (float)std::sin(2 * PI * 200 * i / FS), 20.0f * (float)std::sin(i * 1e-3)); if (i > 24000) mx = std::max(mx, std::fabs(y - p)); p = y; }
        check(mx < 0.35f && std::isfinite(mx), "ModDelay: random jumps and glides over a sine stay bounded (max step %.3f)", mx);
        ModDelay j; j.prepare((float)FS, 500); j.setDelayMs(50); j.snap(); mx = 0; p = 0;
        for (int i = 0; i < 96000; ++i) { if (i % 3000 == 0) j.jumpToMs(1 + 480 * r.uniform()); const float y = j.process(0.5f * (float)std::sin(2 * PI * 200 * i / FS)); if (i > 24000) mx = std::max(mx, std::fabs(y - p)); p = y; }
        check(mx < 0.02f, "ModDelay: jumpToMs is click-free (max step %.4f, sine itself 0.0131)", mx);
    }
    {
        StereoWidener w; w.prepare((float)FS); w.setSpread(0.5f); w.setWidth(1.5f); Rng r(6); double err = 0, cc = 0, ll = 0, rr = 0;
        for (int i = 0; i < 96000; ++i) { const float x = r.bipolar(), y = 0.3f * r.bipolar(); float a = x + y, b = x - y; const float m = a + b; w.process(a, b); err = std::max(err, (double)std::fabs(a + b - m)); }
        w.setWidth(1); w.reset(); for (int i = 0; i < 96000; ++i) { float a = r.bipolar(), b = a; w.process(a, b); if (i > 4800) { cc += a * b; ll += a * a; rr += b * b; } }
        const double c1 = cc / std::sqrt(ll * rr); cc = ll = rr = 0;
        for (int i = 0; i < 96000; ++i) { float a = 0.5f * (float)std::sin(2 * PI * 50 * i / FS), b = a; w.process(a, b); if (i > 4800) { cc += a * b; ll += a * a; rr += b * b; } }
        StereoWidener id; id.prepare((float)FS); id.setBassMono(0); double e2 = 0; for (int i = 0; i < 4800; ++i) { const float x = r.bipolar(), y = r.bipolar(); float a = x, b = y; id.process(a, b); e2 = std::max(e2, (double)std::max(std::fabs(a - x), std::fabs(b - y))); }
        check(err < 1e-6 && c1 < 0.85 && cc / std::sqrt(ll * rr) > 0.97 && e2 < 1e-6, "StereoWidener: mono sum unchanged (%.1e), mono noise -> correlation %.2f, 50 Hz stays mono (%.3f), neutral setting = input", err, c1, cc / std::sqrt(ll * rr));
    }
    {
        double lv[2]; int k = 0;
        for (int n : {32, 960}) { MeterTap t; t.prepare((float)FS); std::vector<float> x(48000); for (int i = 0; i < 48000; ++i) x[i] = i < 24000 ? 0.8f * (float)std::sin(2 * PI * 500 * i / FS) : 0; for (int i = 0; i + n <= 48000; i += n) { t.push(&x[i], nullptr, n); if (i + n >= 28800) { lv[k++] = t.level(); break; } } }
        MeterTap t; t.prepare((float)FS); std::vector<float> b(480); int on = 0; float mxp = 0; bool sane = true;
        for (int h = 0; h < 8; ++h) for (int q = 0; q < 50; ++q) { for (int i = 0; i < 480; ++i) b[i] = 0.7f * std::exp(-(q * 480 + i) / 3000.0f) * (float)std::sin(2 * PI * 180 * i / FS); if (q == 3) b[7] = NaN; t.push(b.data(), b.data(), 480); on += t.takeOnsets(); mxp = std::max(mxp, t.peak()); sane &= std::isfinite(t.level()); }
        std::atomic<bool> stop{false}; std::thread gui([&] { while (!stop) { const float v = t.level() + t.peak(); if (!(v >= 0)) sane = false; t.takeOnsets(); } });
        for (int i = 0; i < 2000; ++i) t.push(b.data(), b.data(), 480);
        stop = true; gui.join();
        check(std::fabs(lv[0] - lv[1]) < 0.06 && on == 8 && mxp > 0.5f && sane, "MeterTap: release independent of the block size (%.3f / %.3f), %d onsets for 8 hits, NaN ignored", lv[0], lv[1], on);
    }
}

struct Section { const char* name; void (*fn)(); };
static const Section kSections[] = {
    {"pitch", testOscPitch}, {"aliasing", testAliasing}, {"ladder", testLadder}, {"adsr", testAdsr}, {"alloc", testVoiceAlloc},
    {"oversampler", testOversampler}, {"reverb", testReverb}, {"fx", testFx}, {"lfo-noise-math", testLfoNoise},
    {"regress-osc", testRegressOsc}, {"regress-alloc", testRegressAlloc}, {"regress-fx", testRegressFx}, {"dsp", testDsp}, {"rates", testRates},
    {"limiter", testLimiter}, {"adaa", testAdaa}, {"space", testSpace}, {"blocks", testSmallBlocks}, {"cpu", testCpu}};

int main(int argc, char** argv) {
    int jobs = 4;
    std::vector<const Section*> todo;
    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-list") { for (const Section& s : kSections) std::printf("%s\n", s.name); return 0; }
        if (a.compare(0, 2, "-j") == 0) jobs = std::max(1, std::atoi(a.c_str() + 2));
        else words.push_back(a);
    }
    for (const Section& s : kSections) {
        bool take = words.empty();
        for (const std::string& w : words) take |= std::string(s.name).find(w) != std::string::npos;
        if (take) todo.push_back(&s);
    }
    if (todo.empty()) { std::printf("no section matches (see -list)\n"); return 1; }
    const auto t0 = Clock::now();
    struct Result { std::string text; int pass = 0, fail = 0; bool done = false; };
    std::vector<Result> res(todo.size());
    std::mutex mu; size_t next = 0, printed = 0; int pass = 0, fail = 0;
    auto runOne = [&](size_t i) {
        ScopedFtz ftz;
        SectionLog log; g_log = &log;
        const auto t = Clock::now();
        todo[i]->fn();
        say("  (%s: %.1f s)\n", todo[i]->name, secondsSince(t));
        std::lock_guard<std::mutex> lk(mu);
        res[i].text = log.text; res[i].pass = log.pass; res[i].fail = log.fail; res[i].done = true; g_log = nullptr;
        for (; printed < res.size() && res[printed].done; ++printed) {
            std::fputs(res[printed].text.c_str(), stdout);
            pass += res[printed].pass; fail += res[printed].fail;
        }
        std::fflush(stdout);
    };
    const bool cpu = todo.back()->fn == testCpu;
    const size_t par = todo.size() - (cpu ? 1 : 0);
    std::vector<std::thread> th;
    for (int j = 0; j < jobs; ++j)
        th.emplace_back([&] {
            for (;;) {
                size_t i;
                { std::lock_guard<std::mutex> lk(mu); if (next >= par) return; i = next++; }
                runOne(i);
            }
        });
    for (auto& t : th) t.join();
    if (cpu) runOne(par);
    std::printf("\n%d passed, %d failed (%.1f s)\n", pass, fail, secondsSince(t0));
    return fail;
}
