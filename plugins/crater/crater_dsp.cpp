// CRATER offline DSP toolkit: see crater_dsp.h. Plain SSE2, no allocation tricks beyond the block pool.
#include "crater_dsp.h"

#include <emmintrin.h>
#include <list>
#include <map>
#include <mutex>
#include <new>

namespace crater {

// ================================================================== block pool
namespace {
struct Pool {
    std::mutex m;
    std::multimap<size_t, void*> free;
    size_t held = 0;
};
Pool& pool() { static Pool* p = new Pool; return *p; }      // never destroyed: buffers may outlive static destruction
constexpr size_t kPoolMin = 32768, kPoolMax = 96u << 20;
size_t roundUp(size_t b) {                                   // 1/8-octave size classes: any block is reusable by a similar one
    size_t p = kPoolMin;
    while (p < b) p <<= 1;
    if (p == kPoolMin) return p;
    const size_t q = p / 16;
    return (b + q - 1) / q * q;
}
} // namespace

void* blockAlloc(size_t bytes) {
    if (bytes < kPoolMin) return ::operator new(bytes, std::align_val_t(32));
    const size_t cls = roundUp(bytes);
    {
        std::lock_guard<std::mutex> g(pool().m);
        auto it = pool().free.find(cls);
        if (it != pool().free.end()) { void* p = it->second; pool().free.erase(it); pool().held -= cls; return p; }
    }
    return ::operator new(cls, std::align_val_t(32));
}
void blockFree(void* p, size_t bytes) {
    if (bytes < kPoolMin) { ::operator delete(p, std::align_val_t(32)); return; }
    const size_t cls = roundUp(bytes);
    {
        std::lock_guard<std::mutex> g(pool().m);
        if (pool().held + cls <= kPoolMax) {
            try { pool().free.emplace(cls, p); pool().held += cls; return; } catch (...) {}
        }
    }
    ::operator delete(p, std::align_val_t(32));
}
void blockTrim() {
    std::multimap<size_t, void*> f;
    { std::lock_guard<std::mutex> g(pool().m); f.swap(pool().free); pool().held = 0; }
    for (auto& b : f) ::operator delete(b.second, std::align_val_t(32));
}
void Cancel::check() const { if (flag && flag->load(std::memory_order_relaxed)) throw Cancelled(); }

// ================================================================== random numbers
void fillGauss(Rng& r, float* out, size_t n) {
    constexpr size_t B = 256;
    alignas(32) float a[B], b[B];
    uint64_t s = r.s;
    auto next = [&s]() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 2685821657736338717ull; };
    for (size_t p = 0; p < n; p += B) {
        const size_t m = std::min(B, n - p);
        for (size_t i = 0; i < m; ++i) {
            const uint64_t u = next(), v = next();
            a[i] = (float)((double)(u >> 11) * (1.0 / 9007199254740992.0)); b[i] = (float)((double)(v >> 11) * (1.0 / 9007199254740992.0));
        }
        for (size_t i = 0; i < m; ++i) {
            const float u = a[i] < 1e-30f ? 1e-30f : a[i];
            const float q = -1.38629436f * flog2(u);          // -2 ln u
            out[p + i] = std::sqrt(q < 0.f ? 0.f : q) * fcos2pi(b[i]);
        }
    }
    r.s = s;
}

// ================================================================== basics
double peakAbs(const Buf& b) {
    __m128 m = _mm_setzero_ps();
    const __m128 absm = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    size_t i = 0;
    for (; i + 4 <= b.size(); i += 4) m = _mm_max_ps(m, _mm_and_ps(_mm_loadu_ps(b.data() + i), absm));
    float t[4]; _mm_storeu_ps(t, m);
    float p = std::max(std::max(t[0], t[1]), std::max(t[2], t[3]));
    for (; i < b.size(); ++i) p = std::max(p, std::fabs(b[i]));
    return p;
}
double energy(const float* x, size_t n) {
    double e = 0;
    for (size_t p = 0; p < n; p += 256) {
        const size_t m = std::min<size_t>(256, n - p);
        __m128 s = _mm_setzero_ps();
        size_t i = 0;
        for (; i + 4 <= m; i += 4) { const __m128 v = _mm_loadu_ps(x + p + i); s = _mm_add_ps(s, _mm_mul_ps(v, v)); }
        float t[4]; _mm_storeu_ps(t, s);
        double q = (double)t[0] + t[1] + t[2] + t[3];
        for (; i < m; ++i) q += (double)x[p + i] * x[p + i];
        e += q;
    }
    return e;
}
double rms(const Buf& b, size_t a, size_t e) { e = std::min(e, b.size()); return e <= a ? 0.0 : std::sqrt(energy(b.data() + a, e - a) / (double)(e - a)); }
void scale(Buf& b, double g) { const float k = (float)g; float* p = b.data(); for (size_t i = 0, n = b.size(); i < n; ++i) p[i] *= k; }
void addTo(Buf& dst, const Buf& src, double g, size_t off) {
    if (dst.size() < off + src.size()) dst.resize(off + src.size());
    float* d = dst.data() + off; const float* s = src.data(); const float k = (float)g;
    for (size_t i = 0, n = src.size(); i < n; ++i) d[i] += k * s[i];
}
Buf mid(const St& s) { Buf m = Buf::raw(s.size()); for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * (s.L[i] + s.R[i]); return m; }
Buf delayed(const Buf& x, double sec) {
    const size_t d = secs(sec);
    Buf y = Buf::raw(x.size() + d);
    if (d) std::memset(y.data(), 0, d * sizeof(float));
    if (x.size()) std::memcpy(y.data() + d, x.data(), x.size() * sizeof(float));
    return y;
}
St sliceFrom(const St& x, size_t a) {
    St y;
    const size_t n = x.size() > a ? x.size() - a : 0;
    y.L = Buf::raw(n); y.R = Buf::raw(n);
    if (n) { std::memcpy(y.L.data(), x.L.data() + a, n * sizeof(float)); std::memcpy(y.R.data(), x.R.data() + a, n * sizeof(float)); }
    return y;
}
void rampMul(float* x, size_t n, float g0, float g1) {
    if (n == kCtl) {
        static const float idx[kCtl] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        const float d = (g1 - g0) * (1.f / kCtl);
        for (size_t i = 0; i < kCtl; ++i) x[i] *= g0 + d * idx[i];
    } else if (n) { const float d = (g1 - g0) / (float)n; for (size_t i = 0; i < n; ++i) x[i] *= g0 + d * (float)i; }
}
void fadeIn(St& x, double sec) {
    const size_t n = std::min(x.size(), secs(sec));
    for (size_t i = 0; i < n; ++i) { const float g = (float)(0.5 - 0.5 * std::cos(kPi * (double)i / (double)n)); x.L[i] *= g; x.R[i] *= g; }
}
void fadeOutAt(St& x, size_t end, double sec) {
    const size_t f = std::min(end, secs(sec));
    for (size_t i = 0; i < f; ++i) { const float g = (float)(0.5 + 0.5 * std::cos(kPi * (i + 1.0) / (double)f)); x.L[end - f + i] *= g; x.R[end - f + i] *= g; }
}
void Curve::apply(Buf& x) const {
    for (size_t j = 0, i = 0; i < x.size(); ++j, i += hop) {
        const size_t n = std::min(hop, x.size() - i);
        const float g0 = v[j], g1 = v[j + 1], d = (g1 - g0) / (float)hop;
        float* p = x.data() + i;
        for (size_t k = 0; k < n; ++k) p[k] *= g0 + d * (float)(int)k;
    }
}
Curve rmsCurve(const St& x, size_t n, double half, size_t hop) {
    n = std::min(n, x.size());
    Curve c(n, hop, 0.f);
    const size_t nb = (n + hop - 1) / hop, h = std::max<size_t>(1, (size_t)std::llround(half * FS / (double)hop));
    std::vector<double> cum(nb + 1, 0.0);
    for (size_t b = 0; b < nb; ++b) { const size_t a = b * hop, m = std::min(hop, n - a); cum[b + 1] = cum[b] + 0.5 * (energy(x.L.data() + a, m) + energy(x.R.data() + a, m)); }
    for (size_t j = 0; j < c.v.size(); ++j) {
        const size_t jj = std::min(j, nb), a = jj > h ? jj - h : 0, b = std::min(nb, jj + h);
        const double len = (double)(std::min(b * hop, n) - std::min(a * hop, n));
        c.v[j] = (float)std::sqrt((cum[b] - cum[a]) / std::max(1.0, len));
    }
    return c;
}
void onePole(Curve& c, double tau, bool backward) {
    const float a = (float)std::exp(-(double)c.hop / (tau * FS));
    const size_t n = c.v.size();
    if (!n) return;
    float y = backward ? c.v[n - 1] : c.v[0];
    for (size_t k = 0; k < n; ++k) { float& v = c.v[backward ? n - 1 - k : k]; y = a * y + (1 - a) * v; v = y; }
}

// ================================================================== biquads
Biquad Biquad::lp(double f, double Q) { const double c = std::cos(w(f)), al = std::sin(w(f)) / (2 * Q); return make((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al); }
Biquad Biquad::hp(double f, double Q) { const double c = std::cos(w(f)), al = std::sin(w(f)) / (2 * Q); return make((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al); }
Biquad Biquad::bp(double f, double Q) { const double c = std::cos(w(f)), al = std::sin(w(f)) / (2 * Q); return make(al, 0, -al, 1 + al, -2 * c, 1 - al); }
Biquad Biquad::peak(double f, double Q, double db) {
    const double A = std::pow(10, db / 40), c = std::cos(w(f)), al = std::sin(w(f)) / (2 * Q);
    return make(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
}
Biquad Biquad::lowShelf(double f, double db, double Q) {
    const double A = std::pow(10, db / 40), c = std::cos(w(f)), s = std::sin(w(f)), al = s / (2 * Q), sa = 2 * std::sqrt(A) * al;
    return make(A * ((A + 1) - (A - 1) * c + sa), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sa),
                (A + 1) + (A - 1) * c + sa, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sa);
}
Biquad Biquad::highShelf(double f, double db, double Q) {
    const double A = std::pow(10, db / 40), c = std::cos(w(f)), s = std::sin(w(f)), al = s / (2 * Q), sa = 2 * std::sqrt(A) * al;
    return make(A * ((A + 1) + (A - 1) * c + sa), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sa),
                (A + 1) - (A - 1) * c + sa, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sa);
}
namespace {
struct BqV { __m128d b0, b1, b2, a1, a2, z1, z2; };
inline BqV bqv(const Biquad& q) { return {_mm_set1_pd(q.b0), _mm_set1_pd(q.b1), _mm_set1_pd(q.b2), _mm_set1_pd(q.a1), _mm_set1_pd(q.a2), _mm_setzero_pd(), _mm_setzero_pd()}; }
inline __m128d bqTick(BqV& q, __m128d x) {
    const __m128d y = _mm_add_pd(_mm_mul_pd(q.b0, x), q.z1);
    q.z1 = _mm_add_pd(_mm_sub_pd(_mm_mul_pd(q.b1, x), _mm_mul_pd(q.a1, y)), q.z2);
    q.z2 = _mm_sub_pd(_mm_mul_pd(q.b2, x), _mm_mul_pd(q.a2, y));
    return y;
}
// N sections in one pass over a pair of channels (l may equal r); dir -1 runs backwards
template <int N> void cascade(float* l, float* r, size_t n, const Biquad* q, int dir) {
    BqV s[N];
    for (int k = 0; k < N; ++k) s[k] = bqv(q[k]);
    ptrdiff_t i = dir > 0 ? 0 : (ptrdiff_t)n - 1;
    for (size_t c = 0; c < n; ++c, i += dir) {
        __m128d v = _mm_cvtps_pd(_mm_unpacklo_ps(_mm_load_ss(l + i), _mm_load_ss(r + i)));
        for (int k = 0; k < N; ++k) v = bqTick(s[k], v);
        const __m128 o = _mm_cvtpd_ps(v);
        _mm_store_ss(l + i, o);
        _mm_store_ss(r + i, _mm_shuffle_ps(o, o, 1));
    }
}
void runCascade(float* l, float* r, size_t n, const Biquad* q, int m, int dir) {
    while (m > 0) {
        const int k = std::min(m, 4);
        if (k == 1) cascade<1>(l, r, n, q, dir); else if (k == 2) cascade<2>(l, r, n, q, dir); else if (k == 3) cascade<3>(l, r, n, q, dir); else cascade<4>(l, r, n, q, dir);
        q += k; m -= k;
    }
}
} // namespace
void filt(Buf& x, const Biquad* q, int n) { runCascade(x.data(), x.data(), x.size(), q, n, 1); }
void filt(St& x, const Biquad* q, int n) { runCascade(x.L.data(), x.R.data(), x.size(), q, n, 1); }
void filtBack(Buf& x, const Biquad* q, int n) { runCascade(x.data(), x.data(), x.size(), q, n, -1); }
static std::vector<double> bwQs(int order) {
    if (order <= 2) return {0.7071};
    if (order <= 4) return {0.5412, 1.3066};
    return {0.5098, 0.6013, 0.9000, 2.5629};
}
std::vector<Biquad> lpStages(double f, int order, double qMul) {
    std::vector<Biquad> o; const auto q = bwQs(order);
    for (size_t i = 0; i < q.size(); ++i) o.push_back(Biquad::lp(f, q[i] * (i + 1 == q.size() ? qMul : 1.0)));
    return o;
}
std::vector<Biquad> hpStages(double f, int order) { std::vector<Biquad> o; for (double q : bwQs(order)) o.push_back(Biquad::hp(f, q)); return o; }
void hpZero(Buf& x, double f, int order) { const auto q = hpStages(f, order); filt(x, q); filtBack(x, q.data(), (int)q.size()); }

void lr4Split(const Buf& x, double f, Buf& lo, Buf& hi) {
    // the RBJ low-pass and high-pass share their poles: run both in the two lanes of one vector
    const Biquad L = Biquad::lp(f, 0.7071), H = Biquad::hp(f, 0.7071);
    BqV s[2];
    for (auto& q : s) q = {_mm_set_pd(H.b0, L.b0), _mm_set_pd(H.b1, L.b1), _mm_set_pd(H.b2, L.b2), _mm_set1_pd(L.a1), _mm_set1_pd(L.a2), _mm_setzero_pd(), _mm_setzero_pd()};
    const size_t n = x.size();
    Buf a = Buf::raw(n), b = Buf::raw(n);
    for (size_t i = 0; i < n; ++i) {
        const __m128d v = bqTick(s[1], bqTick(s[0], _mm_set1_pd(x[i])));
        const __m128 o = _mm_cvtpd_ps(v);
        _mm_store_ss(a.data() + i, o); _mm_store_ss(b.data() + i, _mm_shuffle_ps(o, o, 1));
    }
    lo = std::move(a); hi = std::move(b);
}
void lr4Split(const St& x, double f, St& lo, St& hi) { Buf a, b, c, d; lr4Split(x.L, f, a, b); lr4Split(x.R, f, c, d); lo.L = std::move(a); lo.R = std::move(c); hi.L = std::move(b); hi.R = std::move(d); }
void monoBelow(St& s, double f) {
    const size_t n = s.size();
    Buf S = Buf::raw(n);
    float mx = 0;
    for (size_t i = 0; i < n; ++i) { S[i] = 0.5f * (s.L[i] - s.R[i]); mx = std::max(mx, std::fabs(S[i])); }
    if (mx == 0.f) return;
    hpZero(S, f, 4);
    for (size_t i = 0; i < n; ++i) { const float m = 0.5f * (s.L[i] + s.R[i]), d = S[i]; s.L[i] = m + d; s.R[i] = m - d; }
}
void svfRun(float* l, float* r, size_t n, const SvfCoef& c, SvfMode m, SvfState& st, int stages) {
    float* r2 = r ? r : l;
    const __m128d a1 = _mm_set1_pd(c.a1), a2 = _mm_set1_pd(c.a2), a3 = _mm_set1_pd(c.a3), k = _mm_set1_pd(c.k), two = _mm_set1_pd(2.0);
    __m128d i1[4], i2[4];
    stages = std::min(stages, 4);
    for (int s = 0; s < stages; ++s) { i1[s] = _mm_loadu_pd(st.ic[s]); i2[s] = _mm_loadu_pd(st.ic[s] + 2); }
    for (size_t i = 0; i < n; ++i) {
        __m128d x = _mm_cvtps_pd(_mm_unpacklo_ps(_mm_load_ss(l + i), _mm_load_ss(r2 + i)));
        for (int s = 0; s < stages; ++s) {
            const __m128d v3 = _mm_sub_pd(x, i2[s]);
            const __m128d v1 = _mm_add_pd(_mm_mul_pd(a1, i1[s]), _mm_mul_pd(a2, v3));
            const __m128d v2 = _mm_add_pd(_mm_add_pd(i2[s], _mm_mul_pd(a2, i1[s])), _mm_mul_pd(a3, v3));
            i1[s] = _mm_sub_pd(_mm_mul_pd(two, v1), i1[s]);
            i2[s] = _mm_sub_pd(_mm_mul_pd(two, v2), i2[s]);
            x = m == SV_LP ? v2 : m == SV_BP ? _mm_mul_pd(k, v1) : _mm_sub_pd(_mm_sub_pd(x, _mm_mul_pd(k, v1)), v2);
        }
        const __m128 o = _mm_cvtpd_ps(x);
        _mm_store_ss(l + i, o); _mm_store_ss(r2 + i, _mm_shuffle_ps(o, o, 1));
    }
    for (int s = 0; s < stages; ++s) { _mm_storeu_pd(st.ic[s], i1[s]); _mm_storeu_pd(st.ic[s] + 2, i2[s]); }
}
void tanhDrive(Buf& x, double driveDb, double ref) {
    const double gd = dbg(driveDb);
    const float g = (float)(gd / ref), k = (float)(ref / std::tanh(gd));
    float* p = x.data();
    for (size_t i = 0, n = x.size(); i < n; ++i) p[i] = k * ftanh(g * p[i]);
}

// 128-tap Kaiser low-pass at 192 kHz (flat to 20 kHz, -80 dB from 28 kHz), as 4 phases of 32 taps
namespace {
constexpr int kOsT = 32;
struct OsTab {
    alignas(16) float up[4][kOsT], dn[4 * kOsT];
    OsTab() {
        const auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= x / (2.0 * k) * (x / (2.0 * k)); s += t; } return s; };
        for (int n = -64; n < 64; ++n) {               // h[n], centre at n = 0
            const double t = n / 4.0, w = std::fabs(n / 64.0), a = kPi * t;
            const double h = (n == 0 ? 1.0 : std::sin(a) / a) * i0(8.0 * std::sqrt(std::max(0.0, 1 - w * w))) / i0(8.0);
            dn[n + 64] = (float)(h / 4.0);
            const int p = ((n % 4) + 4) % 4, k = (n - p) / 4;      // u[4 i + p] = sum x[i - k] h[4 k + p]
            up[p][kOsT / 2 - 1 - k] = (float)h;                     // tap order: x[i - 15 .. i + 16]
        }
    }
};
const OsTab& osTab() { static const OsTab* t = new OsTab; return *t; }
inline float dot(const float* a, const float* b, int n) {
    __m128 s = _mm_setzero_ps();
    for (int k = 0; k < n; k += 4) s = _mm_add_ps(s, _mm_mul_ps(_mm_loadu_ps(a + k), _mm_loadu_ps(b + k)));
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    return _mm_cvtss_f32(_mm_add_ss(s, _mm_shuffle_ps(s, s, 1)));
}
} // namespace
Buf up4(const Buf& x, size_t a, size_t e) {
    const OsTab& t = osTab();
    const size_t m = e - a + 64;
    Buf pad(m + 2 * kOsT), u = Buf::raw(4 * m);             // pad[i] = x[a - 32 - 16 + i]
    for (size_t i = 0; i < pad.size(); ++i) { const ptrdiff_t j = (ptrdiff_t)(a + i) - 48; if (j >= 0 && j < (ptrdiff_t)x.size()) pad[i] = x[(size_t)j]; }
    for (size_t i = 0; i < m; ++i) {
        const float* s = pad.data() + i + 1;                // x[i' - 15]
        u[4 * i] = pad[i + 16];
        for (int p = 1; p < 4; ++p) u[4 * i + (size_t)p] = dot(s, t.up[p], kOsT);
    }
    return u;
}
void down4(const Buf& u, Buf& x, size_t a, size_t e) {
    const OsTab& t = osTab();
    for (size_t i = a; i < e; ++i) x[i] = dot(u.data() + 4 * (i - a + 32) - 64, t.dn, 4 * kOsT);
}

// ================================================================== FFT (Stockham, radix 4, split float)
struct FftPlan {
    size_t n = 0;
    struct Stage { size_t n, s; int radix; std::vector<float> w; };   // w: [c1 s1 c2 s2 c3 s3] planes of n/4
    std::vector<Stage> st;
};
namespace {
FftPlan* makePlan(size_t N) {
    FftPlan* p = new FftPlan; p->n = N;
    size_t n = N, s = 1;
    while (n > 1) {
        FftPlan::Stage t; t.n = n; t.s = s; t.radix = n >= 4 ? 4 : 2;
        if (t.radix == 4) {
            const size_t m = n / 4;
            t.w.resize(6 * m);
            for (size_t k = 0; k < m; ++k)
                for (int j = 1; j <= 3; ++j) { const double a = -2.0 * kPi * (double)(j * k) / (double)n; t.w[(size_t)(2 * (j - 1)) * m + k] = (float)std::cos(a); t.w[(size_t)(2 * (j - 1) + 1) * m + k] = (float)std::sin(a); }
            n /= 4; s *= 4;
        } else { n /= 2; s *= 2; }
        p->st.push_back(std::move(t));
    }
    return p;
}
#define V(x) _mm_loadu_ps(x)
#define ADD _mm_add_ps
#define SUB _mm_sub_ps
#define MUL _mm_mul_ps
// first stage (stride 1): vector over p, outputs interleaved by a 4x4 transpose
void stageFirst(const FftPlan::Stage& t, const float* xr, const float* xi, float* yr, float* yi) {
    const size_t m = t.n / 4; const float* w = t.w.data();
    for (size_t p = 0; p < m; p += 4) {
        const __m128 ar = V(xr + p), ai = V(xi + p), br = V(xr + p + m), bi = V(xi + p + m), cr = V(xr + p + 2 * m), ci = V(xi + p + 2 * m), dr = V(xr + p + 3 * m), di = V(xi + p + 3 * m);
        const __m128 s0r = ADD(ar, cr), s0i = ADD(ai, ci), s1r = SUB(ar, cr), s1i = SUB(ai, ci), s2r = ADD(br, dr), s2i = ADD(bi, di), s3r = SUB(br, dr), s3i = SUB(bi, di);
        __m128 o0r = ADD(s0r, s2r), o0i = ADD(s0i, s2i);
        const __m128 u1r = ADD(s1r, s3i), u1i = SUB(s1i, s3r), u2r = SUB(s0r, s2r), u2i = SUB(s0i, s2i), u3r = SUB(s1r, s3i), u3i = ADD(s1i, s3r);
        const __m128 c1 = V(w + p), n1 = V(w + m + p), c2 = V(w + 2 * m + p), n2 = V(w + 3 * m + p), c3 = V(w + 4 * m + p), n3 = V(w + 5 * m + p);
        __m128 o1r = SUB(MUL(u1r, c1), MUL(u1i, n1)), o1i = ADD(MUL(u1r, n1), MUL(u1i, c1));
        __m128 o2r = SUB(MUL(u2r, c2), MUL(u2i, n2)), o2i = ADD(MUL(u2r, n2), MUL(u2i, c2));
        __m128 o3r = SUB(MUL(u3r, c3), MUL(u3i, n3)), o3i = ADD(MUL(u3r, n3), MUL(u3i, c3));
        _MM_TRANSPOSE4_PS(o0r, o1r, o2r, o3r); _MM_TRANSPOSE4_PS(o0i, o1i, o2i, o3i);
        float* r = yr + 4 * p; float* i = yi + 4 * p;
        _mm_storeu_ps(r, o0r); _mm_storeu_ps(r + 4, o1r); _mm_storeu_ps(r + 8, o2r); _mm_storeu_ps(r + 12, o3r);
        _mm_storeu_ps(i, o0i); _mm_storeu_ps(i + 4, o1i); _mm_storeu_ps(i + 8, o2i); _mm_storeu_ps(i + 12, o3i);
    }
}
void stage4(const FftPlan::Stage& t, const float* xr, const float* xi, float* yr, float* yi) {
    const size_t m = t.n / 4, s = t.s; const float* w = t.w.data();
    for (size_t p = 0; p < m; ++p) {
        const __m128 c1 = _mm_set1_ps(w[p]), n1 = _mm_set1_ps(w[m + p]), c2 = _mm_set1_ps(w[2 * m + p]), n2 = _mm_set1_ps(w[3 * m + p]), c3 = _mm_set1_ps(w[4 * m + p]), n3 = _mm_set1_ps(w[5 * m + p]);
        const float *ar_ = xr + s * p, *ai_ = xi + s * p; float *or_ = yr + s * 4 * p, *oi_ = yi + s * 4 * p;
        const size_t q1 = s * m, q2 = 2 * q1, q3 = 3 * q1;
        for (size_t q = 0; q < s; q += 4) {
            const __m128 ar = V(ar_ + q), ai = V(ai_ + q), br = V(ar_ + q1 + q), bi = V(ai_ + q1 + q), cr = V(ar_ + q2 + q), ci = V(ai_ + q2 + q), dr = V(ar_ + q3 + q), di = V(ai_ + q3 + q);
            const __m128 s0r = ADD(ar, cr), s0i = ADD(ai, ci), s1r = SUB(ar, cr), s1i = SUB(ai, ci), s2r = ADD(br, dr), s2i = ADD(bi, di), s3r = SUB(br, dr), s3i = SUB(bi, di);
            const __m128 u1r = ADD(s1r, s3i), u1i = SUB(s1i, s3r), u2r = SUB(s0r, s2r), u2i = SUB(s0i, s2i), u3r = SUB(s1r, s3i), u3i = ADD(s1i, s3r);
            _mm_storeu_ps(or_ + q, ADD(s0r, s2r)); _mm_storeu_ps(oi_ + q, ADD(s0i, s2i));
            _mm_storeu_ps(or_ + s + q, SUB(MUL(u1r, c1), MUL(u1i, n1))); _mm_storeu_ps(oi_ + s + q, ADD(MUL(u1r, n1), MUL(u1i, c1)));
            _mm_storeu_ps(or_ + 2 * s + q, SUB(MUL(u2r, c2), MUL(u2i, n2))); _mm_storeu_ps(oi_ + 2 * s + q, ADD(MUL(u2r, n2), MUL(u2i, c2)));
            _mm_storeu_ps(or_ + 3 * s + q, SUB(MUL(u3r, c3), MUL(u3i, n3))); _mm_storeu_ps(oi_ + 3 * s + q, ADD(MUL(u3r, n3), MUL(u3i, c3)));
        }
    }
}
void stage2(size_t s, const float* xr, const float* xi, float* yr, float* yi) {    // last stage, n = 2
    for (size_t q = 0; q < s; q += 4) {
        const __m128 ar = V(xr + q), ai = V(xi + q), br = V(xr + s + q), bi = V(xi + s + q);
        _mm_storeu_ps(yr + q, ADD(ar, br)); _mm_storeu_ps(yi + q, ADD(ai, bi)); _mm_storeu_ps(yr + s + q, SUB(ar, br)); _mm_storeu_ps(yi + s + q, SUB(ai, bi));
    }
}
#undef V
#undef ADD
#undef SUB
#undef MUL
} // namespace
const FftPlan& fftPlan(size_t n) {
    static std::atomic<FftPlan*> plans[32];
    static std::mutex m;
    int lg = 0; while (((size_t)1 << lg) < n) ++lg;
    FftPlan* p = plans[lg].load(std::memory_order_acquire);
    if (!p) { std::lock_guard<std::mutex> g(m); p = plans[lg].load(); if (!p) { p = makePlan(n); plans[lg].store(p, std::memory_order_release); } }
    return *p;
}
void fft(const FftPlan& p, float* re, float* im, float* wre, float* wim) {
    // p.n >= 16 (first stage works on 4 butterflies at a time)
    float *xr = re, *xi = im, *yr = wre, *yi = wim;
    for (size_t k = 0; k < p.st.size(); ++k) {
        const auto& t = p.st[k];
        if (k == 0) stageFirst(t, xr, xi, yr, yi);
        else if (t.radix == 4) stage4(t, xr, xi, yr, yi);
        else stage2(t.s, xr, xi, yr, yi);
        std::swap(xr, yr); std::swap(xi, yi);
    }
    if (xr != re) { std::memcpy(re, xr, p.n * sizeof(float)); std::memcpy(im, xi, p.n * sizeof(float)); }
}

// ------------------------------------------------------------------ real FFT helpers on top (size 2M via complex M)
namespace {
struct RealFft {
    size_t M; const FftPlan& p; std::vector<float> c, s;          // twiddles exp(-i pi k / M)
    explicit RealFft(size_t m) : M(m), p(fftPlan(m)), c(m + 1), s(m + 1) { for (size_t k = 0; k <= m; ++k) { c[k] = (float)std::cos(kPi * (double)k / (double)m); s[k] = (float)std::sin(kPi * (double)k / (double)m); } }
    struct Work { Buf re, im, a, b; explicit Work(size_t m) : re(m), im(m), a(m), b(m) {} };
    // x[0..n) (n <= 2M, zero padded) -> X[0..M]
    void fwd(const float* x, size_t n, float* Xr, float* Xi, Work& w) const {
        float *re = w.re.data(), *im = w.im.data();
        const size_t h = n / 2;
        for (size_t i = 0; i < h; ++i) { re[i] = x[2 * i]; im[i] = x[2 * i + 1]; }
        for (size_t i = h; i < M; ++i) { re[i] = 0; im[i] = 0; }
        if (n & 1) re[h] = x[n - 1];
        fft(p, re, im, w.a.data(), w.b.data());
        Xr[0] = re[0] + im[0]; Xi[0] = 0; Xr[M] = re[0] - im[0]; Xi[M] = 0;
        for (size_t k = 1; k < M; ++k) {
            const float zr = re[k], zi = im[k], yr = re[M - k], yi = -im[M - k];
            const float er = 0.5f * (zr + yr), ei = 0.5f * (zi + yi), dr = 0.5f * (zr - yr), di = 0.5f * (zi - yi);   // even, i * odd
            const float or_ = di, oi = -dr;
            Xr[k] = er + c[k] * or_ + s[k] * oi; Xi[k] = ei + c[k] * oi - s[k] * or_;
        }
    }
    // X[0..M] -> x[0..2M), scaled by 1 / (2M) * 2M = exact inverse
    void inv(const float* Xr, const float* Xi, float* x, Work& w) const {
        float *re = w.re.data(), *im = w.im.data();
        const float g = 1.f / (float)M;
        for (size_t k = 0; k < M; ++k) {
            const float ar = Xr[k], ai = Xi[k], br = Xr[M - k], bi = -Xi[M - k];
            const float er = 0.5f * (ar + br), ei = 0.5f * (ai + bi), tr = 0.5f * (ar - br), ti = 0.5f * (ai - bi);
            const float or_ = c[k] * tr - s[k] * ti, oi = c[k] * ti + s[k] * tr;
            re[k] = (er - oi) * g; im[k] = (ei + or_) * g;
        }
        ifft(p, re, im, w.a.data(), w.b.data());
        for (size_t i = 0; i < M; ++i) { x[2 * i] = re[i]; x[2 * i + 1] = im[i]; }
    }
};
const RealFft& rfftB() { static const RealFft* r = new RealFft(Ir::kBlock); return *r; }
} // namespace

Ir makeIrSpectra(const St& h) {
    constexpr size_t B = Ir::kBlock;
    Ir r; r.len = h.size(); r.parts = (h.size() + B - 1) / B; r.peak = peakAbs(h);
    r.spec = Buf::raw(r.parts * 4 * (B + 1));
    const RealFft& F = rfftB();
    RealFft::Work w(B);
    for (size_t p = 0; p < r.parts; ++p) {
        float* o = r.spec.data() + p * 4 * (B + 1);
        const size_t a = p * B, n = std::min(B, h.size() - a);
        F.fwd(h.L.data() + a, n, o, o + (B + 1), w);
        F.fwd(h.R.data() + a, n, o + 2 * (B + 1), o + 3 * (B + 1), w);
    }
    return r;
}
St convolve(const Buf& x, const Ir& h, size_t maxOut, const Cancel* cancel) {
    constexpr size_t B = Ir::kBlock, K = B + 1;
    if (x.empty() || !h.len) return St(0);
    const size_t full = x.size() + h.len - 1, outN = maxOut ? std::min(maxOut, full) : full;
    const RealFft& F = rfftB();
    RealFft::Work w(B);
    const size_t xb = (x.size() + B - 1) / B, ob = (outN + B - 1) / B;
    std::vector<bool> on(xb, false);
    Buf X = Buf::raw(xb * 2 * K);
    for (size_t b = 0; b < xb; ++b) {
        const size_t a = b * B, n = std::min(B, x.size() - a);
        bool any = false;
        for (size_t i = 0; i < n && !any; ++i) any = std::fabs(x[a + i]) > 1e-12f;
        on[b] = any;
        if (any) F.fwd(x.data() + a, n, X.data() + b * 2 * K, X.data() + b * 2 * K + K, w);
    }
    St y(outN);
    Buf acc = Buf::raw(4 * K), t = Buf::raw(2 * B), carryL(B), carryR(B);
    for (size_t o = 0; o < ob; ++o) {
        if (cancel) cancel->check();
        std::memset(acc.data(), 0, 4 * K * sizeof(float));
        bool any = false;
        for (size_t b = 0; b <= o && b < xb; ++b) {
            const size_t p = o - b;
            if (!on[b] || p >= h.parts) continue;
            any = true;
            const float *xr = X.data() + b * 2 * K, *xi = xr + K, *H = h.spec.data() + p * 4 * K;
            for (int c = 0; c < 2; ++c) {
                const float *hr = H + (size_t)c * 2 * K, *hi = hr + K;
                float *ar = acc.data() + (size_t)c * 2 * K, *ai = ar + K;
                size_t k = 0;
                for (; k + 4 <= K; k += 4) {
                    const __m128 a = _mm_loadu_ps(xr + k), e = _mm_loadu_ps(xi + k), g = _mm_loadu_ps(hr + k), q = _mm_loadu_ps(hi + k);
                    _mm_storeu_ps(ar + k, _mm_add_ps(_mm_loadu_ps(ar + k), _mm_sub_ps(_mm_mul_ps(a, g), _mm_mul_ps(e, q))));
                    _mm_storeu_ps(ai + k, _mm_add_ps(_mm_loadu_ps(ai + k), _mm_add_ps(_mm_mul_ps(a, q), _mm_mul_ps(e, g))));
                }
                for (; k < K; ++k) { ar[k] += xr[k] * hr[k] - xi[k] * hi[k]; ai[k] += xr[k] * hi[k] + xi[k] * hr[k]; }
            }
        }
        for (int c = 0; c < 2; ++c) {
            Buf& ca = c ? carryR : carryL; Buf& out = c ? y.R : y.L;
            const size_t a = o * B, n = std::min(B, outN - a);
            if (any) {
                F.inv(acc.data() + (size_t)c * 2 * K, acc.data() + (size_t)c * 2 * K + K, t.data(), w);
                for (size_t i = 0; i < n; ++i) out[a + i] = t[i] + ca[i];
                std::memcpy(ca.data(), t.data() + B, B * sizeof(float));
            } else {
                for (size_t i = 0; i < n; ++i) out[a + i] = ca[i];
                std::memset(ca.data(), 0, B * sizeof(float));
            }
        }
    }
    return y;
}
St convolve(const Buf& x, const St& h, size_t maxOut, const Cancel* cancel) { return convolve(x, makeIrSpectra(h), maxOut, cancel); }

// ================================================================== generated IR
static double rtAt(const IrSpec& s, double f) {
    const double lf = std::log2(std::max(f, 20.0)), l100 = std::log2(100.0), l1k = std::log2(1000.0), l8k = std::log2(8000.0);
    const double rt = lf <= l100 ? s.rt100 : lf <= l1k ? s.rt100 + (s.rt1k - s.rt100) * (lf - l100) / (l1k - l100) : s.rt1k + (s.rt8k - s.rt1k) * (lf - l1k) / (l8k - l1k);
    return std::max(rt, 0.05);
}
St makeIR(const IrSpec& s, const Cancel* cancel) {
    constexpr size_t N = 2048, hop = 512, H = N / 2;
    constexpr int NB = 16;
    const double len = s.lenSec > 0 ? s.lenSec : std::max(s.rt100, std::max(s.rt1k, s.rt8k)) * 1.6;
    const size_t n = secs(len) + N;
    Rng rng(s.seed * 7919 + 17);
    double ph1[NB], ph2[NB], fr1[NB], fr2[NB];
    for (int b = 0; b < NB; ++b) {
        ph1[b] = rng.uni() * 2 * kPi; ph2[b] = rng.uni() * 2 * kPi;
        fr1[b] = s.modHz * (0.5 + rng.uni()); fr2[b] = s.modHz * (0.3 + 1.4 * rng.uni());
    }
    alignas(32) float amp[H], dec[H], bfr[H], env[H], g0[H], g1[H], g2[H], g3[H], win[N];
    int b0[H];
    for (size_t k = 0; k < H; ++k) {
        const double f = std::max(1.0, k * FS / N), rt = rtAt(s, f);
        const double tone = 1.0 / std::sqrt(1.0 + std::pow(f / s.lpHz, 4.0)) / std::sqrt(1.0 + std::pow(s.hpHz / f, 4.0));
        amp[k] = (float)(tone * std::exp(-6.9078 * (N / 2) / FS / rt));
        dec[k] = (float)std::exp(-6.9078 * hop / FS / rt);
        const double pos = std::max(0.0, std::min(NB - 1.001, std::log2(f / 40.0) * (NB - 1) / 9.0));
        b0[k] = (int)pos; bfr[k] = (float)(pos - (int)pos);
    }
    for (size_t i = 0; i < N; ++i) win[i] = (float)(0.5 - 0.5 * std::cos(2 * kPi * i / N));
    St ir(n);
    Buf re(N), im(N), wa(N), wb(N);
    const FftPlan& plan = fftPlan(N);
    float gb[NB];
    size_t frame = 0;
    for (size_t pos = 0; pos + N <= n; pos += hop, ++frame) {
        if (cancel && (frame & 63) == 0) cancel->check();
        const double t = (pos + N / 2) / FS;
        for (int b = 0; b < NB; ++b) gb[b] = (float)dbg(s.modDb * 0.5 * (std::sin(2 * kPi * fr1[b] * t + ph1[b]) + std::sin(2 * kPi * fr2[b] * t + ph2[b])));
        uint64_t q = rng.s;
        auto next = [&q]() { q ^= q >> 12; q ^= q << 25; q ^= q >> 27; return (float)((double)((q * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0)); };
        for (size_t k = 1; k < H; ++k) { g0[k] = next(); g1[k] = next(); g2[k] = next(); g3[k] = next(); }
        rng.s = q;
        for (size_t k = 1; k < H; ++k) env[k] = amp[k] * (gb[b0[k]] * (1 - bfr[k]) + gb[b0[k] + 1] * bfr[k]);
        for (size_t k = 0; k < H; ++k) { amp[k] *= dec[k]; }
        for (size_t k = 1; k < H; ++k) {   // two Gaussian pairs (Box-Muller): the L and R bins
            const float ua = g0[k] < 1e-30f ? 1e-30f : g0[k], ub = g2[k] < 1e-30f ? 1e-30f : g2[k];
            const float la = -1.38629436f * flog2(ua), lb = -1.38629436f * flog2(ub);
            const float ra = env[k] * std::sqrt(la < 0.f ? 0.f : la), rb = env[k] * std::sqrt(lb < 0.f ? 0.f : lb);
            const float a = g1[k], b = g3[k];
            g0[k] = ra * fcos2pi(a); g1[k] = ra * fsin2pi(a); g2[k] = rb * fcos2pi(b); g3[k] = rb * fsin2pi(b);
        }
        re[0] = im[0] = re[H] = im[H] = 0;
        for (size_t k = 1; k < H; ++k) { re[k] = g0[k] - g3[k]; im[k] = g1[k] + g2[k]; }
        for (size_t k = 1; k < H; ++k) { re[N - k] = g0[k] + g3[k]; im[N - k] = g2[k] - g1[k]; }
        ifft(plan, re.data(), im.data(), wa.data(), wb.data());
        float *L = ir.L.data() + pos, *R = ir.R.data() + pos;
        for (size_t i = 0; i < N; ++i) { L[i] += re[i] * win[i]; R[i] += im[i] * win[i]; }
    }
    const float c = (float)s.coherence, d = (float)std::sqrt(std::max(0.0, 1 - s.coherence * s.coherence));
    for (size_t i = 0; i < n; ++i) ir.R[i] = c * ir.L[i] + d * ir.R[i];
    // the overlap-add starts at the frame centre: shift so the IR begins at 0 with the build-up
    ir = sliceFrom(ir, N / 2 - hop / 2);
    const double att = std::max(0.2, s.attackMs) * 1e-3;
    envMulX(ir, [att](double t) { return 1.0 - std::exp(-t / att); }, att * 20);
    const size_t m = ir.size();
    fadeOutAt(ir, m, (double)(m / 20) / FS);
    scale(ir, 1.0 / std::sqrt(std::max(0.5 * (energy(ir.L.data(), m) + energy(ir.R.data(), m)), 1e-30)));
    if (cancel) cancel->check();
    if (s.regular) regularizeIR(ir);
    if (s.er > 0) {
        Rng r(s.erSeed);
        const double pk = peakAbs(ir);
        for (int i = 0; i < s.er; ++i) {
            const double g = pk * dbg(s.erDb) * (1.0 - 0.7 * i / s.er) * (r.uni() < 0.5 ? -1.0 : 1.0);
            const size_t a = secs(s.erT0 + (s.erT1 - s.erT0) * r.uni()), b = secs(s.erT0 + (s.erT1 - s.erT0) * r.uni());
            if (a < m) ir.L[a] += (float)g;
            if (b < m) ir.R[b] += (float)(g * (r.uni() < 0.3 ? -1.0 : 1.0));
        }
    }
    return ir;
}
// Pulls a band's 40 ms RMS envelope onto its own least-squares exponential decay (at most +-12 dB, 10 ms smoothing):
// same RT and spectrum, no random clumps that would bloom back up in a long tail.
static void regularizeBand(Buf& x) {
    const size_t n = x.size(), H = 32, h = secs(0.02) / H;
    if (n < 8 * h * H) return;
    const size_t nb = n / H;
    std::vector<double> c(nb + 1, 0.0);
    std::vector<float> e(nb);
    for (size_t b = 0; b < nb; ++b) c[b + 1] = c[b] + energy(x.data() + b * H, H);
    for (size_t j = 0; j < nb; ++j) { const size_t a = j > h ? j - h : 0, b = std::min(nb, j + h); e[j] = (float)(10 * std::log10((c[b] - c[a]) / (double)((b - a) * H) + 1e-30)); }
    float mx = -1e30f;
    for (size_t i = 0; i < std::min(nb, secs(0.3) / H); ++i) mx = std::max(mx, e[i]);
    size_t p = 0;
    while (p + 1 < nb && e[p] < mx - 6.f) ++p;
    size_t q = p;
    while (q + 1 < nb && e[q] > e[p] - 60.f) ++q;
    if (q < p + 4 * h) return;
    double sx = 0, sy = 0, sxx = 0, sxy = 0, m = 0;
    for (size_t i = p; i < q; ++i) { const double t = (double)((i - p) * H) / FS; sx += t; sy += e[i]; sxx += t * t; sxy += t * e[i]; m += 1; }
    const double sl = (m * sxy - sx * sy) / std::max(1e-12, m * sxx - sx * sx), ic = (sy - sl * sx) / m;
    Curve g(n, H, 0.f);
    for (size_t i = p; i < g.v.size(); ++i) {
        const double t = (double)((i - p) * H) / FS, w = clamp01(t / 0.05);
        g.v[i] = (float)(w * std::max(-12.0, std::min(12.0, 0.5 * ((ic + sl * t) - e[std::min(i, q)]))));
    }
    onePole(g, 0.01); onePole(g, 0.01, true);
    for (auto& v : g.v) v = fexp2(v * 0.33219281f);           // 10^(v / 10)
    g.apply(x);
}
void regularizeIR(St& ir) {
    for (Buf* ch : {&ir.L, &ir.R}) {
        Buf rest = *ch, lo, hi, sum(ch->size());
        for (double f : {150.0, 400.0, 1000.0, 2500.0, 6000.0}) { lr4Split(rest, f, lo, hi); regularizeBand(lo); addTo(sum, lo); rest = std::move(hi); }
        regularizeBand(rest); addTo(sum, rest);
        *ch = std::move(sum);
    }
}
namespace {
struct IrCache {
    std::mutex m;
    struct E { std::string key; std::shared_ptr<const Ir> ir; };
    std::list<E> lru;                                          // front = most recent
    size_t bytes = 0;
};
IrCache& irCache() { static IrCache* c = new IrCache; return *c; }
constexpr size_t kIrCacheMax = 72u << 20;
} // namespace
void irCacheTrim(size_t maxBytes) {
    std::list<IrCache::E> dead;
    IrCache& c = irCache();
    std::lock_guard<std::mutex> g(c.m);
    while (c.bytes > maxBytes && !c.lru.empty()) { c.bytes -= c.lru.back().ir->bytes(); dead.splice(dead.end(), c.lru, std::prev(c.lru.end())); }
}
std::shared_ptr<const Ir> irFor(const IrSpec& s, const Cancel* cancel) {
    const double d[] = {s.rt100, s.rt1k, s.rt8k, s.lpHz, s.hpHz, s.coherence, s.attackMs, s.modDb, s.modHz, s.lenSec, s.regular ? 1.0 : 0.0, (double)s.er, s.erT0, s.erT1, s.erDb};
    const uint64_t u[] = {s.seed, s.er ? s.erSeed : 0};
    std::string key((const char*)d, sizeof d); key.append((const char*)u, sizeof u);
    IrCache& c = irCache();
    {
        std::lock_guard<std::mutex> g(c.m);
        for (auto it = c.lru.begin(); it != c.lru.end(); ++it) if (it->key == key) { c.lru.splice(c.lru.begin(), c.lru, it); return it->ir; }
    }
    auto ir = std::make_shared<const Ir>(makeIrSpectra(makeIR(s, cancel)));
    {
        std::lock_guard<std::mutex> g(c.m);
        for (auto& e : c.lru) if (e.key == key) return e.ir;   // another thread was faster
        c.lru.push_front({key, ir}); c.bytes += ir->bytes();
    }
    irCacheTrim(kIrCacheMax);
    return ir;
}

// ================================================================== resampling (Blackman-windowed sinc, 2 x 32 taps)
Buf resample(const Buf& x, double ratio, size_t maxOut) {
    constexpr int half = 32, T = 2 * half, P = 1024;
    const double cutoff = std::min(1.0, ratio) * 0.95;
    const size_t full = (size_t)std::floor((double)x.size() * ratio), outN = maxOut ? std::min(maxOut, full) : full;
    // a phase table for this cutoff; varispeed uses a new one per ratio, so only the last few are kept
    static std::mutex tm;
    static std::list<std::pair<long long, std::shared_ptr<const std::vector<float>>>>* tabs = new std::list<std::pair<long long, std::shared_ptr<const std::vector<float>>>>;
    std::shared_ptr<const std::vector<float>> tb;
    const long long key = std::llround(cutoff * 1e9);
    { std::lock_guard<std::mutex> g(tm); for (auto& e : *tabs) if (e.first == key) { tb = e.second; break; } }
    if (!tb) {
        auto v = std::make_shared<std::vector<float>>((size_t)(P + 1) * T);
        for (int ph = 0; ph <= P; ++ph)
            for (int k = 0; k < T; ++k) {
                const double d = (double)ph / P + (half - 1 - k), a = kPi * d * cutoff, wx = d / half;
                const double sinc = std::fabs(a) < 1e-12 ? 1.0 : std::sin(a) / a;
                const double win = std::fabs(wx) >= 1 ? 0 : 0.42 + 0.5 * std::cos(kPi * wx) + 0.08 * std::cos(2 * kPi * wx);
                (*v)[(size_t)ph * T + (size_t)k] = (float)(sinc * win * cutoff);
            }
        tb = v;
        std::lock_guard<std::mutex> g(tm);
        tabs->emplace_front(key, tb);
        if (tabs->size() > 6) tabs->pop_back();
    }
    Buf pad(x.size() + 2 * T);                                  // zeros on both sides: no edge tests in the loop
    std::copy(x.begin(), x.end(), pad.data() + T);
    Buf y = Buf::raw(outN);
    for (size_t i = 0; i < outN; ++i) {
        const double t = (double)i / ratio;
        const size_t c = (size_t)t;
        const double fp = (t - (double)c) * P;
        const int ph = (int)fp;
        const __m128 fr = _mm_set1_ps((float)(fp - ph));
        const float *k0 = tb->data() + (size_t)ph * T, *k1 = tb->data() + (size_t)std::min(ph + 1, P) * T, *s = pad.data() + T + c - half + 1;
        __m128 a = _mm_setzero_ps();
        for (int k = 0; k < T; k += 4) { const __m128 u = _mm_loadu_ps(k0 + k); a = _mm_add_ps(a, _mm_mul_ps(_mm_loadu_ps(s + k), _mm_add_ps(u, _mm_mul_ps(fr, _mm_sub_ps(_mm_loadu_ps(k1 + k), u))))); }
        float q[4]; _mm_storeu_ps(q, a);
        y[i] = q[0] + q[1] + q[2] + q[3];
    }
    return y;
}

// ================================================================== measuring
double truePeak(const St& st) {
    constexpr int T = 24;
    static const std::vector<float>* tab = [] {
        auto* v = new std::vector<float>(3 * T);
        for (int p = 1; p < 4; ++p)
            for (int k = 0; k < T; ++k) {
                const double t = (T / 2 - 1 - k) + p / 4.0, wx = t / (T / 2.0);
                (*v)[(size_t)(p - 1) * T + (size_t)k] = (float)(std::sin(kPi * t) / (kPi * t) * (std::fabs(wx) >= 1 ? 0 : 0.5 + 0.5 * std::cos(kPi * wx)));
            }
        return v;
    }();
    double pk = peakAbs(st);
    const float thr = (float)(pk * 0.6);                        // an inter-sample peak needs a loud neighbour
    for (const Buf* xb : {&st.L, &st.R}) {
        const Buf& x = *xb;
        const long n = (long)x.size();
        for (long i = 0; i < n; ++i) {
            const float a = std::fabs(x[(size_t)i]), b = i + 1 < n ? std::fabs(x[(size_t)i + 1]) : 0.f;
            if (a < thr && b < thr) continue;
            for (int p = 0; p < 3; ++p) {
                double s = 0;
                for (int k = 0; k < T; ++k) { const long j = i - T / 2 + 1 + k; if (j >= 0 && j < n) s += (double)x[(size_t)j] * (*tab)[(size_t)p * T + (size_t)k]; }
                pk = std::max(pk, std::fabs(s));
            }
        }
        if (&st.L != &st.R && xb == &st.L && st.size() && std::memcmp(st.L.data(), st.R.data(), st.size() * sizeof(float)) == 0) break;
    }
    return pk;
}
void kWeight(St& s) {
    static const Biquad k[2] = {Biquad::make(1.53512485958697, -2.69169618940638, 1.19839281085285, 1.0, -1.69065929318241, 0.73248077421585),
                                Biquad::make(1.0, -2.0, 1.0, 1.0, -1.99004745483398, 0.99007225036621)};
    filt(s, k, 2);
}
double kLevel(const St& s, size_t a, size_t b) {
    b = std::min(b, s.size());
    if (b <= a) return -200.0;
    St w; w.L = Buf::raw(b); w.R = Buf::raw(b);
    std::memcpy(w.L.data(), s.L.data(), b * sizeof(float)); std::memcpy(w.R.data(), s.R.data(), b * sizeof(float));
    kWeight(w);
    return -0.691 + 10.0 * std::log10(std::max((energy(w.L.data() + a, b - a) + energy(w.R.data() + a, b - a)) / (double)(b - a), 1e-30));
}
double maxShortTerm(const St& s) {
    St w = s; kWeight(w);
    const size_t h = secs(0.1), W = 30, n = w.size(), nb = (n + h - 1) / h;
    std::vector<double> c(nb + 1, 0.0);
    for (size_t b = 0; b < nb; ++b) { const size_t a = b * h, m = std::min(h, n - a); c[b + 1] = c[b] + energy(w.L.data() + a, m) + energy(w.R.data() + a, m); }
    double best = 0;
    for (size_t a = 0; a == 0 || (a + W) * h <= n; ++a) { const size_t b = std::min(nb, a + W); best = std::max(best, (c[b] - c[a]) / (double)(W * h)); if (b == nb) break; }
    return -0.691 + 10.0 * std::log10(std::max(best, 1e-30));
}
void trimTail(St& s, double floorDb, double fadeMs) {
    const double pk = peakAbs(s), lim = pk * dbg(floorDb);
    const size_t win = secs(0.02);
    size_t end = s.size();
    for (size_t e = s.size(); e > win; e -= win) {
        float a = 0;
        for (size_t i = e - win; i < e; ++i) a = std::max(a, std::max(std::fabs(s.L[i]), std::fabs(s.R[i])));
        if (a > lim) { end = e; break; }
    }
    end = std::min(s.size(), end + win);
    s.resize(end);
    fadeOutAt(s, end, fadeMs * 1e-3);
}
namespace {
// |spectrum|^2 of a windowed real frame, bins 0..N/2
std::vector<double> powerSpec(const float* x, size_t len, size_t N) {
    Buf re(N), im(N), a(N), b(N);
    for (size_t i = 0; i < len; ++i) re[i] = (float)(x[i] * (0.5 - 0.5 * std::cos(2 * kPi * i / len)));
    fft(fftPlan(N), re.data(), im.data(), a.data(), b.data());
    std::vector<double> P(N / 2 + 1);
    for (size_t k = 0; k <= N / 2; ++k) P[k] = (double)re[k] * re[k] + (double)im[k] * im[k];
    return P;
}
} // namespace
std::vector<double> tonalPeaks(const Buf& x, double lo, double hi, int n, double win) {
    const size_t N = 1 << 15, len = std::min(x.size(), std::min(secs(win), N));
    const std::vector<double> P = powerSpec(x.data(), len, N);
    std::vector<std::pair<double, double>> pk;
    for (size_t k = 2; k + 2 < N / 2; ++k) {
        const double f = k * FS / N;
        if (f < lo || f > hi) continue;
        if (P[k] > P[k - 1] && P[k] >= P[k + 1] && P[k] > P[k - 2] && P[k] >= P[k + 2]) pk.push_back({P[k], f});
    }
    std::sort(pk.begin(), pk.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<double> out;
    for (auto& p : pk) {
        bool apart = true;
        for (double o : out) if (std::fabs(std::log2(p.second / o)) < 0.25) apart = false;
        if (apart) out.push_back(p.second);
        if ((int)out.size() >= n) break;
    }
    return out;
}
std::vector<double> tailResonances(const St& x, double a, double b, double lo, double hi, int n) {
    const size_t N = 16384, i1 = std::min(x.size(), secs(b));
    std::vector<double> P(N / 2 + 1, 0.0), out;
    int frames = 0;
    Buf m = Buf::raw(N);
    for (size_t p = secs(a); p + N <= i1; p += N / 2, ++frames) {
        for (size_t i = 0; i < N; ++i) m[i] = 0.5f * (x.L[p + i] + x.R[p + i]);
        const auto q = powerSpec(m.data(), N, N);
        for (size_t k = 0; k <= N / 2; ++k) P[k] += q[k];
    }
    if (!frames) return out;
    std::vector<std::pair<double, double>> pk;
    std::vector<double> nb;
    for (size_t k = 3; k + 3 < N / 2; ++k) {
        const double f = k * FS / N;
        if (f < lo || f > hi || !(P[k] > P[k - 1] && P[k] >= P[k + 1])) continue;
        nb.clear();
        for (size_t j = (size_t)std::max(1.0, f / 1.122 * N / FS); j < N / 2; ++j) { const double fj = j * FS / N; if (fj >= f * 1.122) break; if (fj > f / 1.122) nb.push_back(P[j]); }
        std::nth_element(nb.begin(), nb.begin() + (ptrdiff_t)(nb.size() / 2), nb.end());
        const double d = 10 * std::log10(P[k] / std::max(nb[nb.size() / 2], 1e-30));
        if (d >= 3.0) pk.push_back({d, f});
    }
    std::sort(pk.begin(), pk.end(), [](auto& u, auto& v) { return u.first > v.first; });
    for (auto& p : pk) {
        bool apart = true;
        for (double o : out) if (std::fabs(std::log2(p.second / o)) < 1.0 / 6.0) apart = false;
        if (apart) out.push_back(p.second);
        if ((int)out.size() >= n) break;
    }
    return out;
}
double shiftToKey(double f, int key, double lo, double hi, double prefer) {
    double best = prefer, bd = 1e9;
    for (int oct = -4; oct <= 4; ++oct)
        for (double iv : {0.0, 7.0}) {
            const double s = 12.0 * std::log2(midiHz(24 + key + iv + 12 * oct) / f);
            if (s >= lo && s <= hi && std::fabs(s - prefer) < bd) { bd = std::fabs(s - prefer); best = s; }
        }
    return best;
}

// ================================================================== layers
Buf body(double f0, double st1, double tau1, double st2, double tau2, double hold, double dec40, double len, double fadeInMs) {
    Buf b = Buf::raw(secs(len));
    double ph = 0, e1 = st1 / 12.0, e2 = st2 / 12.0;
    const double k1 = std::exp(-1.0 / (tau1 * FS)), k2 = std::exp(-1.0 / (tau2 * FS)), k = std::log(0.01) / std::max(1e-3, dec40 - hold);
    double a = 1.0; const double ka = std::exp(k / FS);
    const size_t nh = (size_t)std::ceil(hold * FS), nf = fadeInMs > 0 ? secs(fadeInMs * 1e-3) : 0;
    for (size_t i = 0; i < b.size(); ++i) {
        ph += f0 * (double)fexp2((float)(e1 + e2)) / FS;
        ph -= std::floor(ph);
        e1 *= k1; e2 *= k2;
        if (i >= nh) a = i == nh ? std::exp(k * ((double)i / FS - hold)) : a * ka;
        double g = a;
        if (i < nf) g *= 0.5 - 0.5 * std::cos(kPi * ((double)i / FS) / (fadeInMs * 1e-3));
        b[i] = (float)((double)fsin2pi((float)ph) * g);
    }
    return b;
}
Buf subLayer(double fStart, double fEnd, double tau, double attackS, double dec60, double len) {
    Buf b = Buf::raw(secs(len));
    double ph = 0, e = std::log2(fStart / fEnd), at = 1.0, d = 1.0;
    const double ke = std::exp(-1.0 / (tau * FS)), kat = std::exp(-1.0 / (std::max(attackS, 1e-4) * FS)), kd = std::exp(-6.9078 / (dec60 * FS));
    for (size_t i = 0; i < b.size(); ++i) {
        ph += fEnd * (double)fexp2((float)e) / FS; ph -= std::floor(ph);
        b[i] = (float)((double)fsin2pi((float)ph) * (1.0 - at) * d);
        e *= ke; at *= kat; d *= kd;
    }
    hpN(b, 25.0, 2);
    return b;
}
Buf crack(Rng& r, double ms, double hpHz, double lpHz) {
    Buf b = gaussBuf(r, secs(ms * 1e-3 * 3 + 0.002));
    envMulX(b, [ms](double t) { return std::exp(-t / (ms * 1e-3)); });
    if (!b.empty()) b[0] += 2.0f;
    hpN(b, hpHz, 2); lpN(b, lpHz, 2);
    normalize(b);
    return b;
}
St modal(const std::vector<Mode>& modes, double len, double attackMs) {
    // Groups of 4 modes in SSE lanes. The rotation runs in float and is re-seeded from the exact phase every 256
    // samples, so a 10 s ring stays in tune to 1e-6 and cannot drift in level.
    constexpr size_t R = 256;
    const size_t n = secs(len);
    St out(n);
    std::vector<Mode> md;
    for (const auto& m : modes) if (m.f < FS * 0.45) md.push_back(m);
    const double aT = attackMs * 1e-3;
    for (size_t g = 0; g < md.size(); g += 4) {
        const size_t c = std::min<size_t>(4, md.size() - g);
        alignas(16) float gl[4] = {0}, gr[4] = {0}, rc[4] = {0}, rs[4] = {0}, rcR[4] = {0}, rsR[4] = {0}, kb[4] = {0};
        double maxT60 = 0;
        bool bloom = false, two = false;
        for (size_t j = 0; j < c; ++j) {
            const Mode& m = md[g + j];
            const double d = std::exp(-6.9078 / (m.t60 * FS)), w = 2 * kPi * m.f / FS, wR = 2 * kPi * (m.fR > 0 ? m.fR : m.f) / FS;
            rc[j] = (float)(d * std::cos(w)); rs[j] = (float)(d * std::sin(w)); rcR[j] = (float)(d * std::cos(wR)); rsR[j] = (float)(d * std::sin(wR));
            gl[j] = (float)(m.amp * std::sqrt(0.5 * (1 - m.pan))); gr[j] = (float)(m.amp * std::sqrt(0.5 * (1 + m.pan)));
            kb[j] = m.bloom > 0 ? (float)std::exp(-1.0 / (m.bloom * FS)) : 0.f;
            maxT60 = std::max(maxT60, m.t60); bloom |= m.bloom > 0; two |= m.fR > 0 && m.fR != m.f;
        }
        const size_t end = std::min(n, secs(maxT60 * 2.34 + 0.05));     // -140 dB
        const __m128 GL = _mm_load_ps(gl), GR = _mm_load_ps(gr), C = _mm_load_ps(rc), S = _mm_load_ps(rs), CR = _mm_load_ps(rcR), SR = _mm_load_ps(rsR), KB = _mm_load_ps(kb), one = _mm_set1_ps(1.f);
        const __m128 KA = _mm_set1_ps((float)std::exp(-1.0 / (aT * FS)));
        for (size_t p = 0; p < end; p += R) {
            alignas(16) float zc[4] = {0}, zs[4] = {0}, yc[4] = {0}, ys[4] = {0}, bl[4] = {0};
            const double t = (double)p / FS;
            for (size_t j = 0; j < c; ++j) {
                const Mode& m = md[g + j];
                const double d = std::exp(-6.9078 * t / m.t60), a = 2 * kPi * std::fmod(m.f * t, 1.0), b = 2 * kPi * std::fmod((m.fR > 0 ? m.fR : m.f) * t, 1.0);
                zc[j] = (float)(-d * std::sin(a)); zs[j] = (float)(d * std::cos(a)); yc[j] = (float)(-d * std::sin(b)); ys[j] = (float)(d * std::cos(b));   // cosine phase, like the prototype
                bl[j] = m.bloom > 0 ? (float)std::exp(-t / m.bloom) : 0.f;
            }
            __m128 zr = _mm_load_ps(zc), zi = _mm_load_ps(zs), yr = _mm_load_ps(yc), yi = _mm_load_ps(ys), B = _mm_load_ps(bl), A = _mm_set1_ps((float)std::exp(-t / aT));
            const size_t e = std::min(end, p + R);
            for (size_t i = p; i < e; ++i) {
                __m128 a = _mm_sub_ps(one, A);
                if (bloom) { const __m128 b = _mm_sub_ps(one, B); a = _mm_mul_ps(a, _mm_mul_ps(b, b)); B = _mm_mul_ps(B, KB); }
                A = _mm_mul_ps(A, KA);
                const __m128 l = _mm_mul_ps(_mm_mul_ps(zi, a), GL), r = _mm_mul_ps(_mm_mul_ps(two ? yi : zi, a), GR);
                const __m128 lo = _mm_unpacklo_ps(l, r), hi = _mm_unpackhi_ps(l, r), s = _mm_add_ps(lo, hi), q = _mm_add_ps(s, _mm_movehl_ps(s, s));
                out.L[i] += _mm_cvtss_f32(q); out.R[i] += _mm_cvtss_f32(_mm_shuffle_ps(q, q, 1));
                const __m128 tr = _mm_sub_ps(_mm_mul_ps(zr, C), _mm_mul_ps(zi, S)); zi = _mm_add_ps(_mm_mul_ps(zr, S), _mm_mul_ps(zi, C)); zr = tr;
                if (two) { const __m128 u = _mm_sub_ps(_mm_mul_ps(yr, CR), _mm_mul_ps(yi, SR)); yi = _mm_add_ps(_mm_mul_ps(yr, SR), _mm_mul_ps(yi, CR)); yr = u; }
            }
        }
    }
    return out;
}
void tailDrift(St& x, double depthDb, double fcHz, uint64_t seed, size_t nominal) {
    Rng r(seed * 977 + 31);
    constexpr size_t K = 64;
    const double a = std::exp(-2.0 * kPi * fcHz * K / FS);
    for (Buf* ch : {&x.L, &x.R}) {
        const size_t nc = std::max(nominal, ch->size()) / K + 2;
        Buf b[4], rest = std::move(*ch), hi;
        for (int k = 0; k < 3; ++k) { lr4Split(rest, k == 0 ? 300.0 : k == 1 ? 800.0 : 2000.0, b[k], hi); rest = std::move(hi); }
        b[3] = std::move(rest);
        for (int k = 0; k < 4; ++k) {
            const Buf g = gaussBuf(r, 4000 + nc);
            Curve c(b[k].size(), K, 0.f);
            double y1 = 0, y2 = 0, mu = 0, sd = 0;
            std::vector<double> q(nc);
            for (size_t w = 0; w < g.size(); ++w) { y1 = a * y1 + (1 - a) * g[w]; y2 = a * y2 + (1 - a) * y1; if (w >= 4000) q[w - 4000] = y2; }
            for (double v : q) mu += v;
            mu /= (double)nc;
            for (double v : q) sd += (v - mu) * (v - mu);
            sd = std::sqrt(sd / (double)nc) + 1e-12;
            for (size_t j = 0; j < c.v.size(); ++j) { const double t = (double)(j * K) / FS, w = t < 0.12 ? 0.0 : std::min(1.0, (t - 0.12) / 0.38); c.v[j] = (float)dbg(w * depthDb * (q[std::min(j, nc - 1)] - mu) / sd); }
            c.apply(b[k]);
        }
        for (int k = 1; k < 4; ++k) addTo(b[0], b[k]);
        *ch = std::move(b[0]);
    }
}

} // namespace crater
