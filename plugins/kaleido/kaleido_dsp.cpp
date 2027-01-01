// Kaleido DSP (see kaleido_dsp.h).
#include "kaleido_dsp.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace kal {

using dsp::kPi;

double grainMs(double t) { return 240.0 * std::pow(18.0 / 240.0, t); }
double preLagMs(double t) { return 200.0 * (1.0 - t) * (1.0 - t); }
double totalLagMs(double t) { return kD0Ms + preLagMs(t) + 0.5 * grainMs(t); }

void octaveGains(double o, double& P, double& S) {
    const double a = std::fabs(o);
    if (a <= 0.5) { P = 1.0; S = 2.0 * std::max(0.0, a - 0.02) / 0.96; }
    else { S = 1.0; P = 2.0 * (1.0 - std::min(1.0, a)); }
}

// Knob alone: always decays (0 .. 0.95; the top 20 % stretches into long, singing trails).
// HOLD: 0.8 + 0.7 k. Under HOLD the loop is not crossfade-compensated (see compEff) and a grain crossfade
// loses ~1.5 dB per pass on incoherent material, so the effective loop crosses unity around half the knob.
double loopGain(double k, double h) {
    const double gOff = 0.85 * k + 0.1 * k * k, gOn = 0.8 + 0.7 * k;
    return gOff + h * (gOn - gOff);
}

namespace {
constexpr int kBlep = Kaleido::kBlep, kBPhases = 64;
uint32_t nextPow2(uint32_t v) { uint32_t p = 1; while (p < v) p <<= 1; return p; }
inline double frac(double x) { return x - std::floor(x); }
constexpr int kSegMax = 128, kLagMax = 256;    // splice search at ~12 kHz: 8 ms = 96 samples, low notes up to 21 ms
constexpr double kSideWidth = 0.8;             // WIDE: L/R = M +- 0.8 * side copy
// grain floor in input periods: a grain shorter than ~3 periods of a low note cannot splice in tune
constexpr double kPerUp = 3.0, kPerDown = 4.0;
constexpr double kLagSlew = 0.04, kWSlew = 0.02; // max delay change per sample (Doppler <= ~100 cents)
constexpr int kPHop = 24;                       // period tracker: one estimate per 24 samples at ~4 kHz (6 ms)
// sin^2(pi p), p in [0, 1]: odd Taylor series to degree 9 on [0, pi/2] (error < 4e-6)
inline double sin2pi(double p) {
    const double u = (p < 0.5 ? p : 1.0 - p) * kPi, u2 = u * u;
    const double s = u * (1.0 + u2 * (-1.0 / 6 + u2 * (1.0 / 120 + u2 * (-1.0 / 5040 + u2 * (1.0 / 362880)))));
    return s * s;
}
// 2^(c/1200) for |c| < ~100 cents (series, error < 1e-9 at 50 cents)
inline double centsToRatio(double c) {
    const double a = c * (0.69314718055994531 / 1200.0);
    return 1.0 + a * (1.0 + a * (0.5 + a * (1.0 / 6 + a * (1.0 / 24))));
}
double sinc(double x) { return std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x); }

// Band-limited steps for the sample-and-hold at other rates than 48 kHz; built by the first prepare().
struct BlepTable {
    float interp[kBPhases + 1][kBlep];         // value of a signal at the exact S&H tick
    float blep[kBPhases + 1][kBlep];           // band-limited step minus ideal step
    BlepTable() {
        const int half = kBlep / 2;
        for (int ph = 0; ph <= kBPhases; ++ph) {
            double v[kBlep], sum = 0.0;
            for (int j = 0; j < kBlep; ++j) {
                const double x = j - half + ph / (double)kBPhases, wx = x / half;
                v[j] = std::fabs(wx) >= 1.0 ? 0.0 : sinc(x) * (0.5 + 0.5 * std::cos(kPi * wx));
                sum += v[j];
            }
            for (int j = 0; j < kBlep; ++j) interp[ph][j] = (float)(v[j] / sum);
        }
        // running integral of a windowed sinc on the phase grid
        const int N = kBlep * kBPhases, sub = 16;
        std::vector<double> S((size_t)N + 1, 0.0);
        auto kern = [&](double x) {
            const double wx = x / half;
            return std::fabs(wx) >= 1.0 ? 0.0 : 0.9 * sinc(0.9 * x) * (0.42 + 0.5 * std::cos(kPi * wx) + 0.08 * std::cos(2 * kPi * wx));
        };
        for (int i = 0; i < N; ++i) {
            double a = 0.0;
            for (int q = 0; q < sub; ++q) a += kern(-half + (i + (q + 0.5) / sub) / kBPhases);
            S[(size_t)i + 1] = S[(size_t)i] + a;
        }
        for (int ph = 0; ph <= kBPhases; ++ph)
            for (int j = 0; j < kBlep; ++j) {
                const int i = std::min(N, j * kBPhases + ph);
                blep[ph][j] = (float)(S[(size_t)i] / S[(size_t)N] - (i >= half * kBPhases ? 1.0 : 0.0));
            }
        // phase kBPhases of tap half-1 is "just before" the step in time: keep it on the old side
        blep[kBPhases][half - 1] += 1.0f;
    }
};
const BlepTable& blepTable() { static const BlepTable t; return t; }
} // namespace

void Kaleido::prepare(double fs, int maxBlock) {
    (void)maxBlock;
    (void)blepTable();
    fs_ = fs;
    native_ = std::fabs(fs - 48000.0) < 1.0;
    const uint32_t n = nextPow2((uint32_t)std::ceil(0.65 * fs));
    ring_.assign(n, 0.f);
    mask_ = n - 1;
    dec_ = std::max(1, (int)std::lround(fs / 12000.0));
    const uint32_t dn = nextPow2((uint32_t)std::ceil(0.65 * fs / dec_) + 8);
    dring_.assign(dn, 0.f);
    dmask_ = dn - 1;
    maxDelay_ = 0.6 * fs;
    minDelay_ = kD0Ms * 0.001 * fs;
    cSt_ = dsp::coefMs(30.0, fs);
    cFast_ = dsp::coefMs(15.0, fs);
    cW_ = dsp::coefMs(150.0, fs);
    cLag_ = dsp::coefMs(250.0, fs);
    cH_ = dsp::coefMs(25.0, fs);
    cK_ = dsp::coefMs(30.0, fs);
    cTone_ = dsp::coefMs(20.0, fs / 32.0);
    envA_ = dsp::coefMs(30.0, fs);
    envR_ = dsp::coefMs(700.0, fs); // power follower: the level falls ~6 dB/s after you stop
    dcA_ = std::exp(-2.0 * kPi * 10.0 / fs);
    static const double q8[4] = {0.5098, 0.6013, 0.9000, 2.5629}; // 8-pole Butterworth
    for (Post& p : post_) {
        p.blA.lp(16000.0, 0.7071, fs);
        for (int k = 0; k < 4; ++k) p.blB[k].lp(11000.0, q8[k], fs);
        p.hp.hp(35.0, 0.7071, fs);
        p.tone.lp(18000.0, 0.7071, fs);
    }
    loopHP_.hp(90.0, 0.7071, fs);
    loopLP_.lp(14000.0, 0.7071, fs);
    sh_[2].extra = sh_[3].extra = 0.007 * fs;
    sh_[0].extra = sh_[1].extra = 0.0;
    pdec_ = std::max(1, (int)std::lround(fs / 4000.0));
    pdA_.lp(1000.0, 0.5412, fs);
    pdB_.lp(1000.0, 1.3066, fs);
    perRel_ = 1.0 - std::exp(-(double)kPHop / (1.5 * fs / pdec_)); // the floor lets go over ~1.5 s
    wMax_ = 0.15 * fs;
    cRho_ = dsp::coefMs(20.0, fs);
    xfStep_ = 1.0 / (0.030 * fs);
    reset();
}

void Kaleido::reset() {
    std::fill(ring_.begin(), ring_.end(), 0.f);
    std::fill(dring_.begin(), dring_.end(), 0.f);
    w_ = dw_ = 0;
    dacc_ = 0.f;
    dcount_ = 0;
    for (Shifter& s : sh_) s.clear();
    for (Shifter& s : old_) s.clear();
    xf_ = 1.0;
    pdA_.reset();
    pdB_.reset();
    std::fill(std::begin(pbuf_), std::end(pbuf_), 0.f);
    pw_ = 0;
    pcount_ = phop_ = 0;
    perHold_ = 0.0;
    lastTone_ = lastLam_ = lastH_ = -1.0;
    for (Post& p : post_) p.reset();
    loopLP_.reset();
    loopHP_.reset();
    dcX_ = dcY_ = 0;
    sah_ = 0;
    sahN_ = 0;
    blepPos_ = 0;
    env2_ = 0;
    lagSeen_ = -1;
    first_ = true;
    rOffCount_ = 0;
    coefCount_ = 0;
    wc_ = 1; ws_ = 0; nPhase_ = 0; nA_ = nB_ = 0;
    cc_ = 1; cs_ = 0;
    rng_ = 0x9E3779B9u;
    histCount_ = 0;
    histAcc_ = 0.f;
    loopPeak = 0.0;
    for (auto& h : guiHist) h.store(0.f, std::memory_order_relaxed);
}

float Kaleido::nextRand() { // xorshift32 -> -1..1
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return (float)((double)rng_ / 2147483648.0 - 1.0);
}

double Kaleido::readHermite(double pos) const {
    const double fl = std::floor(pos);
    const double f = pos - fl;
    const uint32_t i = (uint32_t)(int64_t)fl;
    const double ym = ring_[(i - 1) & mask_], y0 = ring_[i & mask_], y1 = ring_[(i + 1) & mask_], y2 = ring_[(i + 2) & mask_];
    const double c1 = 0.5 * (y1 - ym);
    const double c2 = ym - 2.5 * y0 + 2.0 * y1 - 0.5 * y2;
    const double c3 = 0.5 * (y2 - ym) + 1.5 * (y0 - y1);
    return ((c3 * f + c2) * f + c1) * f + y0;
}

double Kaleido::readLinear(double pos) const {
    const double fl = std::floor(pos);
    const double f = pos - fl;
    const uint32_t i = (uint32_t)(int64_t)fl;
    const double y0 = ring_[i & mask_], y1 = ring_[(i + 1) & mask_];
    return y0 + (y1 - y0) * f;
}

double Kaleido::grainDelay(const Shifter& s, int k, double base) const {
    const double x = frac(s.phi + 0.5 * k);
    const double d = base + s.extra + s.W * x + s.delta[k];
    return std::min(maxDelay_, std::max(minDelay_, d));
}

// Low-note period: normalized square difference (McLeod) on the low-passed input at ~4 kHz,
// 45 ms window, 38..600 Hz. The first lobe within 85 % of the best one is the period (no octave-up
// errors from a strong 2nd harmonic). The held period only falls slowly, so a riff keeps one geometry.
void Kaleido::detectPeriod() {
    const double fs2 = fs_ / pdec_;
    const int N = std::min(200, (int)(0.045 * fs2));
    const int tMin = std::max(2, (int)(fs2 / 600.0)), tMax = std::min(511 - N, (int)(fs2 / 38.0));
    float x[512];
    const int len = N + tMax;
    for (int j = 0; j < len; ++j) x[j] = pbuf_[(pw_ - (uint32_t)(len - j)) & 511u];
    const float* cur = x + tMax;
    double e0 = 0.0;
    for (int j = 0; j < N; ++j) e0 += (double)cur[j] * cur[j];
    double per = 0.0;
    if (e0 > N * 1e-6) { // > -60 dBFS RMS
        double e1 = 0.0;
        for (int j = 0; j < N; ++j) e1 += (double)x[tMax - tMin + j] * x[tMax - tMin + j];
        // positive lobes after the first negative-going crossing: their maxima (the key maxima)
        double kv[64];
        int kt[64], nk = 0;
        bool neg = false;
        double best = 0.0;
        for (int t = tMin; t <= tMax; ++t) {
            const float* p = x + tMax - t;
            if (t > tMin) e1 += (double)p[0] * p[0] - (double)p[N] * p[N]; // window moved one sample back
            double r = 0.0;
            for (int j = 0; j < N; ++j) r += (double)cur[j] * p[j];
            const double v = 2.0 * r / (e0 + e1 + 1e-20);
            if (v < 0.0) {
                if (!neg) neg = true;
                else if (nk > 0 && kt[nk - 1] < 0) kt[nk - 1] = -kt[nk - 1]; // close the open lobe
            } else if (neg) {
                if (nk == 0 || kt[nk - 1] > 0) { // open a new lobe (stored negated while open)
                    if (nk == 64) break;
                    kv[nk] = v; kt[nk] = -t; ++nk;
                } else if (v > kv[nk - 1]) { kv[nk - 1] = v; kt[nk - 1] = -t; }
                if (v > best) best = v;
            }
        }
        if (best > 0.6)
            for (int k = 0; k < nk; ++k)
                if (kv[k] >= 0.85 * best) { per = (double)std::abs(kt[k]) * pdec_; break; }
    }
    if (per >= perHold_) perHold_ = per;
    else perHold_ += (per - perHold_) * perRel_;
}

double Kaleido::tickShifter(Shifter& s, double r, double Wtarget, double base, double lam, int align) {
    {   // grain length: 150 ms glide, never faster than kWSlew (the read position follows W)
        const double dW = (Wtarget - s.W) * cW_;
        s.W += std::min(kWSlew, std::max(-kWSlew, dW));
    }
    const double p0 = s.phi;
    double p1 = p0 + (1.0 - r) / s.W;
    p1 -= std::floor(p1);
    s.phi = p1;
    for (int k = 0; k < 2; ++k) {
        const double xo = frac(p0 + 0.5 * k), x = frac(p1 + 0.5 * k);
        if (std::fabs(x - xo) > 0.5) // wrapped: this grain's window is at 0 right now
            s.delta[k] = align ? alignGrain(s, k, base, align) : 0.0;
    }
    // windows of the two grains (offset by half a period; they always sum to 1)
    double w0 = lam >= 1.0 ? 0.0 : sin2pi(p1);
    if (lam > 0.0) {
        const double tri = 1.0 - std::fabs(2.0 * p1 - 1.0);
        w0 += lam * (tri - w0);
    }
    const double wk[2] = {w0, 1.0 - w0};
    double y = 0.0, vk[2] = {0.0, 0.0};
    for (int k = 0; k < 2; ++k) {
        if (wk[k] <= 0.0) continue;
        const double pos = (double)w_ - grainDelay(s, k, base);
        double v;
        if (lam <= 0.0) v = readHermite(pos);
        else if (lam >= 1.0) v = readLinear(pos);
        else { const double h = readHermite(pos); v = h + lam * (readLinear(pos) - h); }
        vk[k] = v;
        y += wk[k] * v;
    }
    // Crossfade level: two grains that do not line up (noise, chords, cascades) sum to
    // sqrt(w0^2 + w1^2 + 2 rho w0 w1) < 1. comp undoes that for the MAGIC loop only (+3 dB cap).
    if (wk[0] > 0.0 && wk[1] > 0.0) {
        s.c01 += (vk[0] * vk[1] - s.c01) * cRho_;
        s.e0 += (vk[0] * vk[0] - s.e0) * cRho_;
        s.e1 += (vk[1] * vk[1] - s.e1) * cRho_;
    }
    const double rho = std::min(1.0, std::max(0.0, s.c01 / std::sqrt(s.e0 * s.e1 + 1e-24)));
    const double pg = wk[0] * wk[0] + wk[1] * wk[1] + 2.0 * rho * wk[0] * wk[1];
    s.comp = std::min(1.4142, 1.0 / std::sqrt(std::max(0.5, pg)));
    return y;
}

// Splice alignment: grain k restarts where its window is 0; pick the offset that makes its
// recent past look most like the other (loud) grain's, so the two overlap in phase (in tune, less chord AM).
// step 1 = full resolution (clean), 2 = coarse (lo-fi: slightly imperfect on purpose, half the cost).
double Kaleido::alignGrain(const Shifter& s, int k, double base, int step) {
    // +-8 ms, or a whole period of a low note: next to the minimum delay only one side is free, and a
    // whole period on that side still finds the in-phase splice
    const double Dm = std::max(std::min(0.25 * s.W, 0.008 * fs_), 1.05 * perHold_);
    const int L = std::min(kSegMax, (int)(0.008 * fs_ / dec_));
    const int D = std::min(kLagMax, (int)(Dm / dec_));
    if (D < 1 || L < 8) return 0.0;
    const double dOther = grainDelay(s, k ^ 1, base);
    const double dNew = std::min(maxDelay_, std::max(minDelay_, base + s.extra + s.W * frac(s.phi + 0.5 * k)));
    // keep the whole grain inside [minDelay, maxDelay]: its delay sweeps base+extra .. base+extra+W
    const double lowest = base + s.extra, highest = base + s.extra + s.W;
    int lo = std::max(-D, (int)std::ceil((minDelay_ + dec_ - lowest) / dec_));
    int hi = std::min(D, (int)std::floor((maxDelay_ - highest) / dec_) - 1);
    if (hi < lo) return 0.0;
    // decimated delays (back from dw_): ring delay d -> (d + dcount_) / dec
    const int ddo = (int)std::lround((dOther + dcount_) / dec_);
    const int ddn = (int)std::lround((dNew + dcount_) / dec_);
    float A[kSegMax];
    double ea = 0.0;
    for (int j = 0; j < L; ++j) {
        A[j] = dring_[(dw_ - (uint32_t)(ddo + L - j)) & dmask_];
        ea += (double)A[j] * A[j];
    }
    if (ea < 1e-12) return 0.0;
    // B: oldest first, covers candidate offsets lo..hi; candidate c uses B[(hi - c) .. +L)
    float B[kSegMax + 2 * kLagMax + 2];
    const int nb = L + (hi - lo);
    for (int j = 0; j < nb; ++j) B[j] = dring_[(dw_ - (uint32_t)(ddn + hi + L - j)) & dmask_];
    double best = -1e30;
    int bestC = 0;
    const double bias = 1e-3 * std::sqrt(ea) / D; // tiny preference for small offsets (ties)
    for (int c = hi; c >= lo; c -= step) {
        const int o = hi - c;
        double dot = 0.0, eb = 0.0;
        for (int j = 0; j < L; ++j) { dot += (double)A[j] * B[o + j]; eb += (double)B[o + j] * B[o + j]; }
        const double score = dot / std::sqrt(eb + 1e-12) - bias * std::abs(c);
        if (score > best) { best = score; bestC = c; }
    }
    return (double)bestC * dec_;
}

// Sample-and-hold at its exact times (not at 48 kHz): the input is read between the samples and every step is
// band-limited, so the dirt is that of the converter and not of the host's sample rate.
double Kaleido::holdExact(Post& p, double x) {
    if (!p.bOn) {
        for (double& v : p.corr) v = 0.0;
        for (double& v : p.held) v = x;
        p.hold = x;
    }
    const BlepTable& tb = blepTable();
    for (int q = 0; q < sahN_; ++q) {
        const double f = sahT_[q] * kBPhases;
        const int ph = std::min(kBPhases - 1, (int)f);
        const float a = (float)(f - ph);
        const float *i0 = tb.interp[ph], *i1 = tb.interp[ph + 1], *b0 = tb.blep[ph], *b1 = tb.blep[ph + 1];
        double nv = 0.0;
        for (int j = 0; j < kBlep; ++j) nv += p.x[(blepPos_ + 1 + j) & (kBlep - 1)] * (double)(i0[j] + a * (i1[j] - i0[j]));
        const double stepv = nv - p.hold;
        for (int j = 0; j < kBlep; ++j) p.corr[(blepPos_ - kBlep / 2 + j) & 15] += stepv * (double)(b0[j] + a * (b1[j] - b0[j]));
        p.hold = nv;
    }
    p.held[blepPos_ & (kBlep - 1)] = p.hold;
    double& corr = p.corr[(blepPos_ - kBlep / 2) & 15];
    const double hv = p.held[(blepPos_ - kBlep / 2) & (kBlep - 1)] + corr;
    corr = 0.0;
    return hv;
}

double Kaleido::runPost(Post& p, double x, bool sahTick, double lam) {
    double hv;
    if (native_) {
        if (sahTick) p.hold = x;
        hv = p.hold;
    } else {
        p.x[blepPos_ & (kBlep - 1)] = x;
        hv = lam > 0.0 && fs_ > 32000.0 ? holdExact(p, x) : x;
    }
    const double xs = x + lam * (hv - x);
    double a = 0.0, b = 0.0;
    // an engine's band-limit filter only runs while it is heard; it restarts from rest (no stale ringing)
    if (lam < 1.0) { if (!p.aOn) { p.blA.reset(); p.aOn = true; } a = p.blA.tick(xs); } else p.aOn = false;
    if (lam > 0.0) {
        if (!p.bOn) { for (auto& f : p.blB) f.reset(); p.bOn = true; }
        b = p.blB[3].tick(p.blB[2].tick(p.blB[1].tick(p.blB[0].tick(xs))));
    } else p.bOn = false;
    const double bl = a + lam * (b - a);
    return p.hp.tick(p.tone.tick(bl));
}

// only when TONE, the engine crossfade or HOLD actually moved
void Kaleido::updateCoefs(double h) {
    if (tone_ != lastTone_) {
        lastTone_ = tone_;
        for (Post& p : post_) p.tone.lp(tone_, 0.7071, fs_);
    }
    if (std::fabs(lam_ - lastLam_) > 1e-4 || std::fabs(h - lastH_) > 1e-4 || (lam_ != lastLam_ && (lam_ == 0.0 || lam_ == 1.0))
        || (h != lastH_ && (h == 0.0 || h == 1.0))) {
        lastLam_ = lam_;
        lastH_ = h;
        double fl = 14000.0 + lam_ * (11000.0 - 14000.0);
        fl *= 1.0 + h;
        loopLP_.lp(std::min(fl, 0.45 * fs_), 0.7071, fs_);
    }
}

void Kaleido::process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s) {
    const double fs = fs_;
    // ---- block targets
    const bool hold = s.hold;

    const double tStTarget = std::min(12.0, std::max(-12.0, (double)s.pitchSt));
    const double tOct = std::min(1.0, std::max(-1.0, (double)s.octave));
    const double m = std::min(1.0, std::max(0.0, (double)s.mix));
    const double tDry = std::min(1.0, 2.0 * (1.0 - m)), tWet = std::min(1.0, 2.0 * m);
    const double tOut = s.outGain;
    const double trk = std::min(1.0, std::max(0.0, (double)s.tracking));
    const double tW = grainMs(trk) * 0.001 * fs, tLag = preLagMs(trk) * 0.001 * fs;
    const double tH = hold ? 1.0 : 0.0, tK = std::min(1.0, std::max(0.0, (double)s.magic));
    const double tLam = s.lofi ? 1.0 : 0.0, tSig = s.wide ? 1.0 : 0.0;
    const double tTone = s.toneHz <= 0.f ? 0.45 * fs : std::min(0.45 * fs, (double)s.toneHz);
    const double tWarb = std::min(1.0, std::max(0.0, (double)s.warble));
    const double W30 = 0.030 * fs;
    const double lamStep = 1.0 / (0.030 * fs), sigStep = 1.0 / (0.020 * fs);
    const double sahInc = 32000.0 / fs, sahInc3 = 48000.0 / fs;

    if (first_) {
        st_ = tStTarget; oct_ = tOct; dryG_ = tDry; wetG_ = tWet; outG_ = tOut; lag_ = tLag; h_ = tH; k_ = tK;
        lam_ = tLam; sig_ = tSig; tone_ = tTone; warb_ = tWarb;
        for (Shifter& sh : sh_) sh.W = tW;
        updateCoefs(h_);
        first_ = false;
    }
    auto approach = [](double& v, double t, double c, double eps) {
        v += (t - v) * c;
        if (std::fabs(t - v) < eps) v = t;
    };

    // warble (per block): depth 40 w^1.6 cents, rate 0.3 + 1.2 w Hz; smoothed 15 ms per block
    warb_ += (tWarb - warb_) * (1.0 - std::pow(1.0 - cFast_, (double)n));
    if (std::fabs(tWarb - warb_) < 1e-6) warb_ = tWarb;
    const double depth = 40.0 * std::pow(warb_, 1.6), rate = 0.3 + 1.2 * warb_;
    const double wRc = std::cos(2.0 * kPi * rate / fs), wRs = std::sin(2.0 * kPi * rate / fs);
    const double cRc = std::cos(2.0 * kPi * 0.5 / fs), cRs = std::sin(2.0 * kPi * 0.5 / fs);
    const double nInc = rate / fs;

    bool bad = false;
    double loopSq = 0.0;
    float histAcc = histAcc_;
    int histCount = histCount_;
    double lastPrimSt = 0.0, lastP = 1, lastS = 0;

    for (int i = 0; i < n; ++i) {
        float xl = inL[i], xr = inR[i];
        if (!std::isfinite(xl)) xl = 0.f;
        if (!std::isfinite(xr)) xr = 0.f;
        const double mono = 0.5 * ((double)xl + (double)xr);

        // ---- smoothing
        approach(st_, tStTarget, cSt_, 1e-9);
        approach(oct_, tOct, cFast_, 1e-9);
        approach(dryG_, tDry, cFast_, 1e-7);
        approach(wetG_, tWet, cFast_, 1e-7);
        approach(outG_, tOut, cFast_, 1e-7);
        {   // tape bend for small moves (250 ms glide, Doppler capped); big jumps re-seat below
            const double dl = (tLag - lag_) * cLag_;
            lag_ += std::min(kLagSlew, std::max(-kLagSlew, dl));
            if (std::fabs(tLag - lag_) < 1e-6) lag_ = tLag;
        }
        approach(h_, tH, cH_, 1e-7);
        approach(k_, tK, cK_, 1e-7);
        if (lam_ != tLam) lam_ = tLam > lam_ ? std::min(tLam, lam_ + lamStep) : std::max(tLam, lam_ - lamStep);
        if (sig_ != tSig) sig_ = tSig > sig_ ? std::min(tSig, sig_ + sigStep) : std::max(tSig, sig_ - sigStep);
        if (++coefCount_ >= 32) {
            coefCount_ = 0;
            approach(tone_, tTone, cTone_, 0.5);
            updateCoefs(h_);
        }

        // ---- input envelope (RMS: 30 ms attack, ~0.7 s release on the power)
        const double x2 = mono * mono;
        env2_ += (x2 - env2_) * (x2 > env2_ ? envA_ : envR_);
        const double envIn = std::sqrt(env2_);

        // ---- low-note period tracker (input only)
        {
            const double lp = pdB_.tick(pdA_.tick(mono));
            if (++pcount_ >= pdec_) {
                pcount_ = 0;
                pbuf_[pw_ & 511u] = (float)lp;
                ++pw_;
                if (++phop_ >= kPHop) { phop_ = 0; detectPeriod(); }
            }
        }

        // ---- warble + unison chorus (cents)
        {
            const double c = wc_ * wRc - ws_ * wRs;
            ws_ = ws_ * wRc + wc_ * wRs;
            wc_ = c;
        }
        nPhase_ += nInc;
        if (nPhase_ >= 1.0) { nPhase_ -= 1.0; nA_ = nB_; nB_ = nextRand(); }
        const double sm = nPhase_ * nPhase_ * (3.0 - 2.0 * nPhase_);
        const double nz = nA_ + (nB_ - nA_) * sm;
        const double driftM = depth * (0.6 * ws_ + 0.4 * nz);
        const double driftS = depth * (0.6 * wc_ + 0.4 * nz);
        double P, S;
        octaveGains(oct_, P, S);
        const double octMul = oct_ >= 0.0 ? 2.0 : 0.5;
        // unison chorus: from the pitch of the louder voice (an octave voice can land on unison too)
        double chorus = 0.0;
        const double effSt = S > P ? st_ + (oct_ >= 0.0 ? 12.0 : -12.0) : st_;
        const double chAmt = std::min(1.0, std::max(0.0, (0.5 - std::fabs(effSt)) / 0.25));
        {
            const double c = cc_ * cRc - cs_ * cRs;
            cs_ = cs_ * cRc + cc_ * cRs;
            cc_ = c;
        }
        if (chAmt > 0.0) chorus = chAmt * (6.0 + 3.0 * cs_);

        // ---- voices
        const double norm = 1.0 / std::sqrt(P * P + S * S);
        const int align = forceNoAlign ? 0 : lam_ < 0.5 ? 1 : 2;
        if (st_ != rBaseSt_) { rBaseSt_ = st_; rBase_ = std::exp2(st_ / 12.0); }
        const double rPM = rBase_ * centsToRatio(driftM + chorus), rSM = rPM * octMul;
        // grain length: TRACKING, at least 30 ms for big downward shifts, at least ~3 periods of a low note
        auto grainFor = [&](double r) {
            double w = tW < W30 && r < 0.71 ? W30 : tW;
            const double pf = std::min(wMax_, perHold_ * (r < 1.0 ? kPerDown : kPerUp));
            return std::max(w, pf);
        };
        const double WP = grainFor(rPM), WS = grainFor(rSM);
        // re-seat: a big jump of the lag or the grain length crossfades (30 ms) from the old geometry to
        // the new one instead of sweeping the read position (which would swoop the pitch by octaves)
        if (xf_ >= 1.0) {
            const double dWP = WP - sh_[0].W, dWS = S > 0.0 ? WS - sh_[1].W : 0.0;
            if (std::fabs(tLag - lag_) > 0.020 * fs || dWP > 0.008 * fs || dWS > 0.008 * fs || dWP < -0.025 * fs
                || dWS < -0.025 * fs) {
                for (int k = 0; k < 4; ++k) {
                    old_[k] = sh_[k];
                    sh_[k].delta[0] = sh_[k].delta[1] = 0.0;
                }
                oldBase_ = minDelay_ + lag_;
                lag_ = tLag;
                sh_[0].W = sh_[2].W = WP;
                sh_[1].W = sh_[3].W = WS;
                xf_ = 0.0;
                ++reseats;
            }
        }
        const double base = minDelay_ + lag_;
        double gNew = 1.0, gOld = 0.0;
        if (xf_ < 1.0) {
            xf_ = std::min(1.0, xf_ + xfStep_);
            gNew = xf_;
            gOld = 1.0 - xf_;
        }
        double wetM = P * tickShifter(sh_[0], rPM, WP, base, lam_, align);
        double compM = P * sh_[0].comp;
        if (S > 0.0) {
            wetM += S * tickShifter(sh_[1], rSM, WS, base, lam_, align);
            compM += S * sh_[1].comp;
        }
        if (gOld > 0.0) {
            double o = P * tickShifter(old_[0], rPM, old_[0].W, oldBase_, lam_, align);
            if (S > 0.0) o += S * tickShifter(old_[1], rSM, old_[1].W, oldBase_, lam_, align);
            wetM = gNew * wetM + gOld * o;
        }
        compM /= (P + S);
        wetM *= norm;
        lastPrimSt = st_ + (driftM + chorus) * 0.01; lastP = P; lastS = S;

        bool sahTick = false;
        if (native_) {
            sah_ += sahInc;
            sahTick = sah_ >= 1.0;
            if (sahTick) sah_ -= 1.0;
        } else {
            // the 32 kHz clock of the 48 kHz grid: uneven (2/3 and 1/3 of a period), that is what makes it fizz
            sahN_ = 0;
            const double a = sah_, b = a + sahInc3;
            if (a < 1.0 && b >= 1.0) sahT_[sahN_++] = (b - 1.0) / sahInc3;
            if (b >= 3.0) sahT_[sahN_++] = (b - 3.0) / sahInc3;
            if (b >= 4.0 && sahN_ < 2) sahT_[sahN_++] = (b - 4.0) / sahInc3;
            sah_ = b >= 3.0 ? b - 3.0 : b;
            blepPos_ = (blepPos_ + 1) & 15;
        }
        const double preM = runPost(post_[0], wetM, sahTick, lam_);

        // ---- WIDE: a side copy (+5 cents, +7 ms, warble 90 degrees apart); L/R = M +- 0.8 side.
        //  The mono sum is the main copy alone: no comb notch, only -1 dB.
        const bool rActive = sig_ > 0.0 || tSig > 0.0 || rOffCount_ > 0;
        double preL = preM, preR = preM;
        if (rActive) {
            if (tSig > 0.0 || sig_ > 0.0) rOffCount_ = (int)(0.060 * fs);
            else --rOffCount_;
            const double rPS = rBase_ * centsToRatio(driftS + chorus + 5.0), rSS = rPS * octMul;
            const double WPS = grainFor(rPS), WSS = grainFor(rSS);
            double wetS = P * tickShifter(sh_[2], rPS, WPS, base, lam_, align);
            if (S > 0.0) wetS += S * tickShifter(sh_[3], rSS, WSS, base, lam_, align);
            if (gOld > 0.0) {
                double o = P * tickShifter(old_[2], rPS, old_[2].W, oldBase_, lam_, align);
                if (S > 0.0) o += S * tickShifter(old_[3], rSS, old_[3].W, oldBase_, lam_, align);
                wetS = gNew * wetS + gOld * o;
            }
            wetS *= norm;
            const double side = runPost(post_[1], wetS, sahTick, lam_);
            if (sig_ != sideNormSig_) {
                sideNormSig_ = sig_;
                const double ws = kSideWidth * sig_;
                sideNorm_ = 1.0 / std::sqrt(std::sqrt(1.0 + ws * ws));
            }
            const double sd = kSideWidth * sig_ * side;
            preL = (preM + sd) * sideNorm_;
            preR = (preM - sd) * sideNorm_;
        }

        // ---- MAGIC loop: loop LP -> DC block -> HP 90 -> level-tracking clip -> x g (from the main copy)
        //  The knob's loop gets the level the grain crossfade loses back (comp, faded out under HOLD,
        //  whose own gain law already runs past unity), so the per-pass loss is the filters only.
        const double compEff = 1.0 + (compM - 1.0) * (1.0 - h_);
        double lx = loopLP_.tick(preM * compEff);
        dcY_ = lx - dcX_ + dcA_ * dcY_;
        dcX_ = lx;
        lx = loopHP_.tick(dcY_);
        const double Lc = std::min(0.5, std::max(0.1, 2.5 * envIn)); // silence: <= 0.05 peak while held
        const double drive = 1.0 + h_;
        const double clipped = Lc * dsp::softclip(drive * lx / Lc) / drive;
        const double g = loopGain(k_, h_);
        double fb = g * clipped;
        loopSq += fb * fb;
        if (std::fabs(clipped) > loopPeak) loopPeak = std::fabs(clipped);

        // ---- wet ceiling: a runaway guard for the loop. Out of the way (knee 0.9, limit 1.4) while the
        //  loop decays; back to knee 0.5 / limit 0.8 as the loop nears unity or HOLD engages.
        const double ca = std::min(1.0, std::max(h_, (g - 0.9) * 10.0));
        const double knee = 0.9 - 0.4 * ca, span = 0.5 - 0.2 * ca;
        auto ceilW = [knee, span](double v) {
            const double a = std::fabs(v);
            if (a <= knee) return v;
            const double y = knee + span * std::tanh((a - knee) / span);
            return v < 0 ? -y : y;
        };
        double oWL = ceilW(preL), oWR = rActive ? ceilW(preR) : oWL;

        if (!std::isfinite(oWL + oWR + fb)) bad = true;
        if (bad) { oWL = oWR = 0.0; fb = 0.0; }

        // ---- ring write (LO-FI: 12-bit, saturating like fixed point)
        double v = mono + fb;
        v = std::min(8.0, std::max(-8.0, v));
        float vw;
        if (lam_ <= 0.0) vw = (float)v;
        else {
            const double q = std::min(1.0, std::max(-1.0, std::floor(v * 2048.0 + 0.5) * (1.0 / 2048.0)));
            vw = lam_ >= 1.0 ? (float)q : (float)(v + lam_ * (q - v));
        }
        ring_[w_] = vw;
        w_ = (w_ + 1) & mask_;
        dacc_ += vw;
        if (++dcount_ >= dec_) {
            dring_[dw_] = dacc_ / (float)dec_;
            dw_ = (dw_ + 1) & dmask_;
            dacc_ = 0.f;
            dcount_ = 0;
        }

        // ---- output (dry first: in-place safe)
        const double dl = (double)xl * dryG_ + oWL * wetG_;
        const double dr = (double)xr * dryG_ + oWR * wetG_;
        outL[i] = (float)(dl * outG_);
        outR[i] = (float)(dr * outG_);

        histAcc += (float)oWL;
        if (++histCount >= 8) {
            const int hw = guiHistWrite.load(std::memory_order_relaxed);
            guiHist[hw & (kHist - 1)].store(histAcc * 0.125f, std::memory_order_relaxed);
            guiHistWrite.store((hw + 1) & (kHist - 1), std::memory_order_relaxed);
            histAcc = 0.f;
            histCount = 0;
        }
    }
    histAcc_ = histAcc;
    histCount_ = histCount;
    { // keep the oscillators on the unit circle
        const double a = 1.0 / std::sqrt(wc_ * wc_ + ws_ * ws_), b = 1.0 / std::sqrt(cc_ * cc_ + cs_ * cs_);
        wc_ *= a; ws_ *= a; cc_ *= b; cs_ *= b;
    }

    if (bad) {
        ++resets;
        reset(); // the next block starts from the current settings
    }

    // ---- GUI + tail info
    const double g = loopGain(k_, h_);
    const double heard = minDelay_ + lag_ + 0.5 * sh_[0].W;
    if (lagSeen_ < 0.0) lagSeen_ = heard;
    lagSeen_ += (heard - lagSeen_) * (1.0 - std::exp(-(double)n / (0.5 * fs)));
    guiPrimarySt.store((float)lastPrimSt, std::memory_order_relaxed);
    guiOctaveSt.store((float)(lastPrimSt + (oct_ >= 0.0 ? 12.0 : -12.0)), std::memory_order_relaxed);
    guiPrimaryLevel.store((float)lastP, std::memory_order_relaxed);
    guiOctaveLevel.store((float)lastS, std::memory_order_relaxed);
    guiInput.store((float)std::sqrt(env2_), std::memory_order_relaxed);
    guiLoopGain.store((float)g, std::memory_order_relaxed);
    guiLoopLevel.store((float)std::sqrt(n > 0 ? loopSq / n : 0.0), std::memory_order_relaxed);
    guiWarblePhase.store((float)std::atan2(ws_, wc_), std::memory_order_relaxed);
    guiLagMs.store((float)(lagSeen_ / fs * 1000.0), std::memory_order_relaxed);
    // tail: grain + one pass, plus the passes the loop needs to fall 60 dB (40 s cap; 20 s while held,
    // which the host re-reads once HOLD is released)
    const double Wu = std::max(tW, sh_[0].W), Ws = Wu / fs, period = (minDelay_ + lag_ + 0.5 * Wu) / fs;
    double T;
    if (hold || g >= 0.999) T = hold ? 20.0 : 40.0;
    else if (g < 1e-3) T = Ws + period;
    else T = std::min(40.0, Ws + period + period * 60.0 / (-20.0 * std::log10(g)));
    tail_.store((int)(T * fs), std::memory_order_relaxed);
}

int Kaleido::tailSamples() const { return tail_.load(std::memory_order_relaxed); }

} // namespace kal
