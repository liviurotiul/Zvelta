#pragma once
// Allocation-free (after init) iterative radix-2 complex FFT, float precision.
// Manual complex math (no std::complex) so it stays fast without -ffast-math.
// The size must be a power of two. forward() is unscaled, inverse() divides by N, so
// inverse(forward(x)) == x (round-trip error about -135 dB at 4096 points).
#include <cmath>
#include <vector>

namespace dsp {

struct Cf { float r, i; };

class FFT {
public:
    void init(int n) {
        n_ = n;
        tw_.resize(n / 2);
        for (int k = 0; k < n / 2; ++k) {
            const double a = -2.0 * 3.14159265358979323846 * k / n;
            tw_[k] = {(float)std::cos(a), (float)std::sin(a)};
        }
        rev_.resize(n);
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev_[i] = r;
        }
    }
    int size() const { return n_; }

    // X[k] = sum x[n] e^{-j 2 pi k n / N}
    void forward(Cf* x) const { transform(x); }
    // x[n] = (1/N) sum X[k] e^{+j 2 pi k n / N}
    void inverse(Cf* x) const {
        for (int i = 0; i < n_; ++i) x[i].i = -x[i].i;
        transform(x);
        const float s = 1.0f / (float)n_;
        for (int i = 0; i < n_; ++i) { x[i].r *= s; x[i].i = -x[i].i * s; }
    }

private:
    int n_ = 0;
    std::vector<Cf> tw_;
    std::vector<int> rev_;

    void transform(Cf* x) const {
        const int n = n_;
        for (int i = 0; i < n; ++i) {
            const int r = rev_[i];
            if (r > i) { Cf t = x[i]; x[i] = x[r]; x[r] = t; }
        }
        for (int len = 2; len <= n; len <<= 1) {
            const int half = len >> 1, step = n / len;
            for (int i = 0; i < n; i += len) {
                Cf* a = x + i;
                Cf* b = x + i + half;
                for (int j = 0, t = 0; j < half; ++j, t += step) {
                    const Cf w = tw_[t];
                    const float vr = b[j].r * w.r - b[j].i * w.i;
                    const float vi = b[j].r * w.i + b[j].i * w.r;
                    b[j].r = a[j].r - vr; b[j].i = a[j].i - vi;
                    a[j].r += vr; a[j].i += vi;
                }
            }
        }
    }
};

} // namespace dsp
