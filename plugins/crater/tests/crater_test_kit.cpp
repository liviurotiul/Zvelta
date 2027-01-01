#include "crater_test_kit.h"

#include <filesystem>
#include <fstream>
#include <random>

namespace crater_test {
namespace {
size_t at(const St& x, double sec) { return std::min(x.size(), secs(std::min(sec, kEnd))); }
const std::filesystem::path& snareDir() {                                         // one per process: the parts of the suite run side by side
    static const std::filesystem::path p = std::filesystem::temp_directory_path() / std::filesystem::u8path("crater_test_\xC3\xA9\xE9\xBC\x93_" + std::to_string(std::random_device{}()));
    return p;
}
} // namespace

double power(const St& x, double a, double b) {
    const size_t i = at(x, a), e = at(x, b);
    return e > i ? energy(x.L.data() + i, e - i) + energy(x.R.data() + i, e - i) : 0.0;
}
double levelDb(const St& x, double a, double b) { return 10 * std::log10(power(x, a, b) / (2.0 * std::max(1.0, (b - a) * FS)) + 1e-30); }
double decay(const St& x, double down) {
    std::vector<double> e;
    for (double t = 0; t + 0.05 <= (double)x.size() / FS; t += 0.01) e.push_back(levelDb(x, t, t + 0.05));
    const double top = *std::max_element(e.begin(), e.end());
    size_t k = 0;
    for (size_t i = 0; i < e.size(); ++i) if (e[i] > top - down) k = i;
    return 0.01 * (double)k;
}
double share(St x, double lo, double hi, double a, double b) {
    const double all = power(x, a, b);
    if (lo > 0) hpN(x, lo, 8);
    if (hi > 0) lpN(x, hi, 8);
    return 100 * power(x, a, b) / (all + 1e-30);
}
double sideDb(St x, double a, double b, double hp) {
    if (hp > 0) hpN(x, hp, 4);
    double m = 0, s = 0;
    for (size_t i = at(x, a); i < at(x, b); ++i) { const double p = x.L[i] + x.R[i], q = x.L[i] - x.R[i]; m += p * p; s += q * q; }
    return std::max(-99.0, 10 * std::log10((s + 1e-30) / (m + 1e-30)));
}
double lowCorr(St x) {
    lpN(x, 150, 8);
    double c = 0;
    for (size_t i = 0; i < x.size(); ++i) c += (double)x.L[i] * x.R[i];
    return c / std::sqrt(energy(x.L.data(), x.size()) * energy(x.R.data(), x.size()) + 1e-30);
}
double slopeHz(const St& x, double a, double b) {
    const Buf m = mid(x);
    double d = 0, p = 0;
    for (size_t i = at(x, a) + 1; i < at(x, b); ++i) { const double v = m[i] - m[i - 1]; d += v * v; p += (double)m[i] * m[i]; }
    return std::asin(std::min(1.0, 0.5 * std::sqrt(d / (p + 1e-30)))) * FS / kPi;
}
double bump(const St& x) {
    St t = sliceFrom(x, secs(0.3)); t.resize(std::min(t.size(), secs(1.7)));
    std::vector<double> band;
    for (int k = 0; k < 19; ++k) {                                                  // 99 Hz .. 6.3 kHz
        St y = t; const double f = 1000 * std::exp2((k - 10) / 3.0);
        hpN(y, f * std::exp2(-1 / 6.0), 8); lpN(y, f * std::exp2(1 / 6.0), 8);
        band.push_back(10 * std::log10(power(y) + 1e-30));
    }
    double b = -99;
    for (size_t k = 1; k + 1 < band.size(); ++k) b = std::max(b, band[k] - 0.5 * (band[k - 1] + band[k + 1]));
    return b;
}
double keyRoot(int key, double lo) { double f = midiHz(24 + key); while (f < lo) f *= 2; while (f >= 2 * lo) f *= 0.5; return f; }
double centsOff(const St& x, double hz, double a, double b) {
    // shifted down by hz and averaged over 64 samples: what is left of +-90 cents needs no more
    constexpr size_t kHop = 64;
    const Buf m = mid(x);
    const size_t i0 = at(x, a), n = (at(x, b) - i0) / kHop;
    std::vector<double> re(n), im(n);
    const double w = 2 * kPi * hz / FS, kr = std::cos(w), ki = -std::sin(w);
    double cr = 1, ci = 0;
    for (size_t j = 0; j < n; ++j) {
        const double g = 0.5 - 0.5 * std::cos(2 * kPi * ((double)j + 0.5) / (double)n);
        for (size_t i = 0; i < kHop; ++i) { const double v = g * m[i0 + j * kHop + i], t = cr * kr - ci * ki; re[j] += v * cr; im[j] += v * ci; ci = cr * ki + ci * kr; cr = t; }
    }
    double best = -1, off = 0;
    for (int c = -90; c <= 90; ++c) {
        const double v = 2 * kPi * hz * (std::exp2(c / 1200.0) - 1) * kHop / FS;
        double sr = 0, si = 0;
        for (size_t j = 0; j < n; ++j) { const double cs = std::cos(v * (double)j), sn = std::sin(v * (double)j); sr += re[j] * cs + im[j] * sn; si += im[j] * cs - re[j] * sn; }
        if (sr * sr + si * si > best) { best = sr * sr + si * si; off = c; }
    }
    return off;
}
Step stepIn(const Buf& L, const Buf& R, double from) {
    const size_t w = secs(0.02), n = std::min(L.size(), R.size());
    std::vector<float> d(w);
    Step s;
    const auto edge = [](const float* x) { return std::fabs(x[0] - 4 * x[-1] + 6 * x[-2] - 4 * x[-3] + x[-4]); };
    for (size_t a = std::max<size_t>(4, secs(from)); a + w <= n; a += w) {
        for (size_t i = 0; i < w; ++i) d[i] = std::max(edge(L.data() + a + i), edge(R.data() + a + i));
        const float top = *std::max_element(d.begin(), d.end());
        std::nth_element(d.begin(), d.begin() + (ptrdiff_t)w / 2, d.end());
        const double r = top > 1e-4f ? todb(top / (d[w / 2] + 1e-6f)) : 0;
        if (r > s.db) s = {r, (double)a / FS};
    }
    return s;
}

std::string writeTestSnare(const char* name, int rate, int bits) {
    std::filesystem::create_directories(snareDir());
    const auto p = snareDir() / std::filesystem::u8path(name);
    std::ofstream f(p, std::ios::binary);
    const uint32_t n = (uint32_t)(rate * 0.4), ba = (uint32_t)bits / 8, bytes = n * ba;
    const auto w32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    const auto w16 = [&](uint32_t v) { f.write((const char*)&v, 2); };
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8); w32(16); w16(bits == 32 ? 3 : 1); w16(1); w32((uint32_t)rate); w32((uint32_t)rate * ba); w16(ba); w16((uint32_t)bits);
    f.write("data", 4); w32(bytes);
    Rng r(9);
    for (uint32_t i = 0; i < n; ++i) {
        const double t = (double)i / rate, v = 0.8 * std::exp(-t / 0.05) * (0.6 * std::sin(2 * kPi * 190 * t) + 0.4 * r.bip());
        if (bits == 32) { const float x = (float)v; f.write((const char*)&x, 4); }
        else { const int32_t x = (int32_t)(v * ((1 << (bits - 1)) - 1)); f.write((const char*)&x, (std::streamsize)ba); }
    }
    return p.u8string();
}
void removeTestSnares() { std::error_code ec; std::filesystem::remove_all(snareDir(), ec); }

} // namespace crater_test
