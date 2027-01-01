#include "prism_tables.h"
#include <chrono>
#include <cmath>
#include <vector>
#include "dsp/fft.h"

namespace prism {
namespace {

constexpr int H = synth::WavetableBank::kMaxHarm;   // 512
constexpr double PI = 3.14159265358979323846;

struct Frame {
    float amp[H + 1];
    float ph[H + 1];
    void clear() { for (int h = 0; h <= H; ++h) { amp[h] = 0; ph[h] = 0; } }
};

// scale a frame to a common RMS, limited so the peak stays <= 1.2
void normalise(Frame& f, dsp::FFT& fft, std::vector<dsp::Cf>& buf) {
    const int N = synth::WavetableBank::kSize;
    double e = 0;
    for (int h = 1; h <= H; ++h) e += 0.5 * (double)f.amp[h] * f.amp[h];
    const double rms = std::sqrt(e);
    if (rms < 1e-9) return;
    for (auto& c : buf) c = {0.f, 0.f};
    for (int h = 1; h <= H; ++h) {
        const float a = f.amp[h] * 0.5f * N;
        buf[h] = {a * std::sin(f.ph[h]), -a * std::cos(f.ph[h])};
        buf[N - h] = {buf[h].r, -buf[h].i};
    }
    fft.inverse(buf.data());
    double pk = 0;
    for (int n = 0; n < N; ++n) pk = std::fmax(pk, std::fabs(buf[n].r));
    double g = 0.5 / rms;
    if (pk * g > 1.2) g = 1.2 / pk;
    for (int h = 1; h <= H; ++h) f.amp[h] *= (float)g;
}

void build(synth::WavetableBank& bank, std::vector<Frame>& fr) {
    dsp::FFT fft;
    fft.init(synth::WavetableBank::kSize);
    std::vector<dsp::Cf> buf(synth::WavetableBank::kSize);
    for (auto& f : fr) normalise(f, fft, buf);
    bank.buildFromPartials(kTableFrames, [&](int frame, int h, float& amp, float& ph) {
        amp = fr[frame].amp[h];
        ph = fr[frame].ph[h];
    }, false);
}

void pulseFrame(Frame& f, double d) {
    f.clear();
    for (int h = 1; h <= H; ++h) {
        f.amp[h] = (float)(4.0 / (h * PI) * std::sin(PI * h * d));
        f.ph[h] = (float)(PI / 2 - PI * h * d);
    }
}

// ---- T0 BASIC: sine, triangle, saw, square, pulse 30/18/10/5 %
void basic(std::vector<Frame>& fr) {
    fr[0].clear(); fr[0].amp[1] = 1;
    fr[1].clear();
    for (int h = 1; h <= H; h += 2) fr[1].amp[h] = (float)(8.0 / (PI * PI) * (((h - 1) / 2) % 2 ? -1 : 1) / ((double)h * h));
    fr[2].clear();
    for (int h = 1; h <= H; ++h) fr[2].amp[h] = 1.0f / h;
    pulseFrame(fr[3], 0.5);
    pulseFrame(fr[4], 0.30);
    pulseFrame(fr[5], 0.18);
    pulseFrame(fr[6], 0.10);
    pulseFrame(fr[7], 0.05);
}

// ---- T1 VOCAL: saw-ish source through vowel formants (voiced around C3)
void vocal(std::vector<Frame>& fr) {
    struct V { double f1, f2, f3; };
    const V A{730, 1090, 2440}, E{530, 1840, 2480}, I{270, 2290, 3010}, O{570, 840, 2410}, U{300, 870, 2240};
    auto mixv = [](V a, V b, double t) { return V{a.f1 + (b.f1 - a.f1) * t, a.f2 + (b.f2 - a.f2) * t, a.f3 + (b.f3 - a.f3) * t}; };
    const V vow[8] = {A, mixv(A, E, 0.5), E, I, O, mixv(O, U, 0.5), U, U};
    const double f0 = 130.8;
    uint32_t seed = 0x1234567u;
    for (int k = 0; k < 8; ++k) {
        Frame& f = fr[k];
        f.clear();
        const V v = vow[k];
        for (int h = 1; h <= H; ++h) {
            const double hz = h * f0;
            auto g = [&](double F, double B, double G) { const double x = (hz - F) / B; return G * std::exp(-x * x); };
            double env = 0.03 + 0.5 * std::exp(-hz / 350.0) + g(v.f1, 110, 1.0) + g(v.f2, 140, 0.55) + g(v.f3, 190, 0.3) + g(3350, 260, 0.12);
            if (hz > 5000) env *= std::exp(-(hz - 5000) / 2500.0);
            double a = env / std::pow((double)h, 0.6);
            if (k == 7 && h > 40) {   // breath: noisy upper partials
                seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
                a += 0.02 / std::sqrt((double)h) * (hz < 9000 ? 1.0 : 0.3);
                f.ph[h] = (float)((seed >> 8) * (2.0 * PI / 16777216.0));
            }
            f.amp[h] = (float)a;
        }
    }
}

// ---- T2 GLASS: Fibonacci partials, frame k holds the first k+1
void glass(std::vector<Frame>& fr) {
    const int P[10] = {1, 2, 3, 5, 8, 13, 21, 34, 55, 89};
    for (int k = 0; k < 8; ++k) {
        Frame& f = fr[k];
        f.clear();
        const int cnt = k == 7 ? 10 : k + 1;
        for (int i = 0; i < cnt; ++i) f.amp[P[i]] = (float)std::pow(0.7, i);
    }
}

// ---- T3 DIGI: saw plus a moving resonant band
void digi(std::vector<Frame>& fr) {
    const double hc[8] = {3, 6, 10, 15, 21, 28, 36, 45};
    for (int k = 0; k < 8; ++k) {
        Frame& f = fr[k];
        f.clear();
        for (int h = 1; h <= H; ++h) {
            const double x = (h - hc[k]) / 3.0;
            f.amp[h] = (float)(1.0 / h + 2.0 * std::exp(-x * x) / std::sqrt(hc[k]));
        }
    }
}

// ---- T4 GROWL: saw x comb, with a vowel-ish bump moving up (O -> A)
void growl(std::vector<Frame>& fr) {
    for (int k = 0; k < 8; ++k) {
        Frame& f = fr[k];
        f.clear();
        const double phi = 0.03 + (0.30 - 0.03) * k / 7.0;
        const double bump = 6.0 + 3.0 * k;
        for (int h = 1; h <= H; ++h) {
            const double comb = std::pow(std::fabs(std::cos(PI * h * phi)), 1.5);
            const double x = (h - bump) / 4.0;
            f.amp[h] = (float)((1.0 / h) * (0.25 + comb) * (1.0 + 1.5 * std::exp(-x * x)));
        }
    }
}

// ---- T5 SYNC: hard-sync saw spectra (slave ratio 1 .. 7)
void sync(std::vector<Frame>& fr) {
    const double r[8] = {1, 1.5, 2, 2.6, 3.3, 4.2, 5.4, 7};
    const int N = 16384;
    dsp::FFT fft;
    fft.init(N);
    std::vector<dsp::Cf> x(N);
    for (int k = 0; k < 8; ++k) {
        for (int n = 0; n < N; ++n) {
            const double t = (n + 0.5) / N;
            const double p = r[k] * t;
            x[n] = {(float)(2.0 * (p - std::floor(p)) - 1.0), 0.f};
        }
        fft.forward(x.data());
        Frame& f = fr[k];
        f.clear();
        for (int h = 1; h <= H; ++h) {
            const double re = x[h].r, im = x[h].i;
            f.amp[h] = (float)(2.0 * std::sqrt(re * re + im * im) / N);
            f.ph[h] = (float)std::atan2(re, -im);
        }
    }
}

// ---- T6 HARM: additive drawbar stacks
void harm(std::vector<Frame>& fr) {
    for (auto& f : fr) f.clear();
    fr[0].amp[1] = 1;
    fr[1].amp[1] = 1; fr[1].amp[2] = 1;
    fr[2].amp[1] = 1; fr[2].amp[2] = 1; fr[2].amp[3] = 1;
    fr[3].amp[1] = 1; fr[3].amp[2] = 1; fr[3].amp[4] = 1;
    fr[4].amp[1] = 1; fr[4].amp[3] = 1; fr[4].amp[5] = 1;
    for (int h = 1; h <= 6; ++h) fr[5].amp[h] = 1.0f / h;
    fr[6].amp[1] = 1; fr[6].amp[2] = 1; fr[6].amp[4] = 1; fr[6].amp[8] = 1;
    for (int h = 1; h <= 16; ++h) fr[7].amp[h] = 1.0f / std::sqrt((float)h);
}

struct Banks {
    synth::WavetableBank b[kNumTables];
    double ms = 0;
    Banks() {
        const auto t0 = std::chrono::high_resolution_clock::now();
        std::vector<Frame> fr(kTableFrames);
        basic(fr); build(b[T_BASIC], fr);
        vocal(fr); build(b[T_VOCAL], fr);
        glass(fr); build(b[T_GLASS], fr);
        digi(fr); build(b[T_DIGI], fr);
        growl(fr); build(b[T_GROWL], fr);
        sync(fr); build(b[T_SYNC], fr);
        harm(fr); build(b[T_HARM], fr);
        ms = std::chrono::duration<double, std::milli>(std::chrono::high_resolution_clock::now() - t0).count();
    }
};

const Banks& banks() { static const Banks b; return b; }

} // namespace

const synth::WavetableBank& wavetable(int id) {
    return banks().b[id < 0 ? 0 : (id >= kNumTables ? kNumTables - 1 : id)];
}
double wavetableBuildMs() { return banks().ms; }

} // namespace prism
