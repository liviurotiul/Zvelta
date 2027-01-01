#include "octopussy_dsp.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace octo {

namespace {
constexpr double kTwoPi = 6.283185307179586;
const EngineConfig kMixCfg = {0.100, 4, 1, false};
constexpr double kRingFloor = 0.7; // dip of 3 dB when the last note is as loud as the new one
constexpr double kAccent = 0.85;   // and then the fade-in is this much shorter: the pick itself must be heard
const EngineConfig kHqCfg = {0.100, 8, 2, true};

int nextPow2(int n) { int p = 1; while (p < n) p <<= 1; return p; }
inline double wrapPi(double a) { return a - kTwoPi * std::floor((a + 3.141592653589793) / kTwoPi); }
inline int64_t floorDiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
inline double smoothstep(double x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3.0 - 2.0 * x); }
} // namespace

// ---------------------------------------------------------------- setup
void Octopussy::setupEngine(Engine& e, const EngineConfig& c) {
    e.cfg = c;
    int Nw = std::max(8 * c.overlap, (int)std::lround(c.windowSec * fb_));
    Nw -= Nw % (2 * c.overlap);
    e.Nw = Nw;
    e.hop = Nw / c.overlap;
    e.nfft = nextPow2(Nw) * c.zeroPad;
    e.half = e.nfft / 2;
    e.fft.init(e.nfft);
    e.win.resize(Nw);
    e.dwin.resize(Nw);
    e.wm.resize(Nw);
    e.dwm.resize(Nw);
    double w2 = 0;
    for (int n = 0; n < Nw; ++n) {
        e.win[n] = (float)(0.5 - 0.5 * std::cos(kTwoPi * n / Nw)); // periodic Hann
        w2 += (double)e.win[n] * e.win[n];
    }
    for (int n = 0; n < Nw; ++n) {
        const float a = n > 0 ? e.win[n - 1] : 0.f, b = n + 1 < Nw ? e.win[n + 1] : 0.f;
        e.dwin[n] = 0.5f * (b - a);
    }
    e.nominalW = w2 / e.hop;
    e.buf.assign(e.nfft, {0, 0});
    e.A.assign(e.half + 1, {0, 0});
    e.S.assign(e.half + 1, {0, 0});
    e.mag.assign(e.half + 1, 0.f);
    e.ifr.assign(e.half + 1, 0.f);
    e.env.assign(e.half + 1, 0.f);
    e.prefix.assign(e.half + 2, 0.0);
    e.cur.reserve(1024);
    e.prev.reserve(1024);
    e.rot.reserve(2048);
    for (int i = 0; i <= kSpecCols; ++i)
        e.col[i] = std::max(1, std::min((int)(20.0 * std::pow(2.0, i / 16.0) * e.nfft / fb_), e.half - 1));
}

void Octopussy::resetEngine(Engine& e) {
    e.acc1.assign(ringSize_, 0.f);
    e.acc2.assign(ringSize_, 0.f);
    e.sacc1.assign(ringSize_, 0.f);
    e.sacc2.assign(ringSize_, 0.f);
    e.wsum.assign(ringSize_, 0.f);
    e.cur.clear();
    e.prev.clear();
    e.prevSeg = INT64_MIN;
    // first frame on the regular grid (centre multiple of hop, first one ending at or after tb_)
    e.nextCentre = ((tb_ + e.Nw / 2) / e.hop + 1) * e.hop;
    e.lastCentre = e.lastAnalysed = INT64_MIN / 2;
    e.stage = Engine::Idle;
}

void Octopussy::prepare(double fs, int) {
    fs_ = fs > 0 ? fs : 48000.0;
    L_ = (int)std::lround(kLatencySec * fs_);
    D_ = fs_ < 80000.0 ? 1 : fs_ < 160000.0 ? 2 : fs_ < 320000.0 ? 4 : 8;
    fb_ = fs_ / D_;
    decHalf_ = upHalf_ = 0;
    Lb_ = L_;
    if (D_ > 1) {
        // analysis: flat to 20 kHz, what folds back lands above 20 kHz. Octave voices end at 12 kHz, so the
        // interpolator can be short.
        const int hd = (int)std::ceil(0.00036 * fb_);
        decHalf_ = hd * D_;
        upHalf_ = 7;
        decM_.prepare(D_, decHalf_);
        decS_.prepare(D_, decHalf_);
        upTaps_ = designLowpass(upHalf_ * D_, 0.5 / D_, D_);
        Lb_ = -(hd + upHalf_ + (int)floorDiv(D_ - 1 - (int64_t)L_, D_));
    }
    setupEngine(mix_, kMixCfg);
    setupEngine(hq_, kHqCfg);
    wait_ = (int)(0.028 * fb_);
    ringSize_ = nextPow2(Lb_ + std::max(mix_.Nw, hq_.Nw) + std::max(mix_.hop, hq_.hop) + 64);
    ringMask_ = ringSize_ - 1;
    hist_.assign(ringSize_, 0.f);
    histS_.assign(ringSize_, 0.f);
    dropHist_.assign(ringSize_, 12);
    energyHist_.assign(ringSize_, 0.0);
    const int hostRing = nextPow2(L_ + 64);
    hostMask_ = hostRing - 1;
    dryL_.assign(hostRing, 0.f);
    dryR_.assign(hostRing, 0.f);
    gateEnv_.assign(hostRing, 0.f);
    detector_.prepare(fb_);
    levelStarts_.prepare(fs_);
    inHp_.hp(25.0, 0.7071, fs_);
    inHpS_.hp(25.0, 0.7071, fs_);
    sideHp_.hp(120.0, 0.7071, fs_);
    trHpL_.hp(700.0, 0.7071, fs_);
    trHpR_.hp(700.0, 0.7071, fs_);
    gritL_.prepare(fs_);
    gritR_.prepare(fs_);
    smoothC_ = dsp::coefMs(10.0, fs_);
    reset();
}

void Octopussy::reset() {
    t_ = tb_ = 0;
    std::fill(hist_.begin(), hist_.end(), 0.f);
    std::fill(histS_.begin(), histS_.end(), 0.f);
    std::fill(energyHist_.begin(), energyHist_.end(), 0.0);
    energy_ = 0;
    lastLoud_ = lastLoudS_ = INT64_MIN / 2;
    std::fill(dryL_.begin(), dryL_.end(), 0.f);
    std::fill(dryR_.begin(), dryR_.end(), 0.f);
    std::fill(gateEnv_.begin(), gateEnv_.end(), 0.f);
    if (D_ > 1) { decM_.reset(); decS_.reset(); }
    for (auto& u : up_) std::fill(u, u + kUpRing, 0.f);
    resetEngine(mix_);
    resetEngine(hq_);
    active_ = &mix_;
    onsetWrite_ = onsetRead_ = onsetSettled_ = 0;
    noteStart_ = INT64_MIN / 2;
    noteRinging_ = notePerc_ = 0;
    detector_.reset();
    levelStarts_.reset();
    gEnv_ = 0;
    inHp_.reset(); inHpS_.reset(); trHpL_.reset(); trHpR_.reset();
    toneLp_.reset(); subHp_.reset(); toneLpS_.reset(); subHpS_.reset(); sideHp_.reset();
    gritL_.reset(); gritR_.reset();
    sideHold_ = 0;
    sideOn_ = false;
    gateGain_ = 0;
    toneWarm_ = false;
    toneTick_ = 0;
    needReset_ = false;
    firstBlock_ = true;
    for (auto& v : spectrum) v.store(-180.f, std::memory_order_relaxed);
    strongestHz.store(0.f, std::memory_order_relaxed);
    octavePeak.store(0.f, std::memory_order_relaxed);
    inLevel.store(0.f, std::memory_order_relaxed);
    outLevel.store(0.f, std::memory_order_relaxed);
    outEnv_ = 0;
    specSeq.fetch_add(1, std::memory_order_release);
}

// ---------------------------------------------------------------- onsets
int64_t Octopussy::lastOnsetAtOrBefore(int64_t t) const {
    for (int j = onsetWrite_ - 1; j >= 0 && j >= onsetWrite_ - kOnsetRing; --j) {
        const int64_t o = onsets_[j % kOnsetRing];
        if (o <= t) return o;
    }
    return INT64_MIN;
}

// How fast does note j die? Its pick (3..18 ms after the start) against its body (43..83 ms): 2 dB = a note, 6 dB = a hit.
// Asked when the octave of the note is due, 150 ms later, so all of it is known, also the next pick: in a fast run the
// body ends there, or the next pick would pass for a note that rings. Less than 30 ms say nothing: no hit.
double Octopussy::percussive(int j) const {
    const int64_t onset = onsets_[j % kOnsetRing];
    double end = 0.083;
    if (j + 1 < onsetWrite_) end = std::min(end, (double)(onsets_[(j + 1) % kOnsetRing] - onset) / fb_);
    const double begin = std::min(0.043, end - 0.012);
    if (begin < 0.018) return 0.0;
    auto power = [&](double from, double to) {
        const int64_t a = onset + (int64_t)(from * fb_), b = onset + (int64_t)(to * fb_);
        return (energyHist_[b & ringMask_] - energyHist_[a & ringMask_]) / (double)(b - a) + 1e-12;
    };
    return smoothstep((10.0 * std::log10(power(0.003, 0.018) / power(begin, end)) - 2.0) / 4.0);
}

// Many picks are two starts: the pick touches the string, 20 to 50 ms later it lets go. And over a ringing chord the next
// pick hardly changes the level. Up to v1.1 such a start was missed and sounded at full level. It is found now, but must not
// swell in from nothing: it gets the short dip of a pick over a ringing note, and the fade-in before it simply runs on.
// Decided 60 ms after the start, when the old rule has had its say; it is heard after 150 ms.
void Octopussy::settleOnsets() {
    while (onsetSettled_ < onsetWrite_ && tb_ - onsets_[onsetSettled_ % kOnsetRing] > (int64_t)(0.060 * fb_)) {
        const int j = onsetSettled_++;
        second_[j % kOnsetRing] = !levelStarts_.near(onsets_[j % kOnsetRing] * D_);
        if (second_[j % kOnsetRing]) ringing_[j % kOnsetRing] = 1.f;
    }
}

// ---------------------------------------------------------------- frame
void Octopussy::finishFrame(Engine& e) {
    while (e.stage != Engine::Idle) nextStage(e);
}

// Runs the stage that is due and says when the next one is: thirds of a hop, or fifths when the side signal takes part.
void Octopussy::nextStage(Engine& e) {
    const bool side = e.fSide && !e.fSilent;
    switch (e.stage) {
        case Engine::Idle: return;
        case Engine::SideAnalysed: analyseFrame(e); e.stageDue = e.fStart + 2 * e.hop / 5; break;
        case Engine::Analysed: synthFrame(e); e.stageDue = e.fStart + (side ? 3 * e.hop / 5 : 2 * e.hop / 3); break;
        case Engine::Synthesised: olaFrame(e); e.stageDue = e.fStart + 4 * e.hop / 5; break;
        case Engine::MidDone: olaSide(e); break;
    }
}

// ---- stage 1: segmentation, then the analysis (with a side signal its transform comes first, the rest later)
void Octopussy::beginFrame(Engine& e, int64_t tEnd) {
    const int Nw = e.Nw;
    e.fStart = tEnd + wait_;
    const int64_t t0 = tEnd - Nw + 1, center = t0 + Nw / 2;
    e.fT0 = t0;
    e.fCenter = center;
    e.lastAnalysed = center;
    const float floorG = std::min(1.f, std::max(0.f, cur_.glide));

    // ---- onset segmentation: each frame only "sees" the note at its centre
    int64_t segL = INT64_MIN, segR = INT64_MAX;
    for (int j = onsetWrite_ - 1; j >= 0 && j >= onsetWrite_ - kOnsetRing; --j) {
        const int64_t o = onsets_[j % kOnsetRing];
        if (o <= t0) break;
        if (o > tEnd) continue;
        if (o <= center) segL = std::max(segL, o);
        else segR = std::min(segR, o);
    }
    e.fSegmented = (segL != INT64_MIN || segR != INT64_MAX) && floorG < 0.999f;
    if (e.fSegmented) {
        const double R = std::max(8.0, 0.002 * fb_);
        for (int n = 0; n < Nw; ++n) {
            const int64_t s = t0 + n;
            double m = 1.0;
            if (segL != INT64_MIN) m *= smoothstep(((double)(s - segL) + R * 0.5) / R);
            if (segR != INT64_MAX) m *= smoothstep(((double)(segR - s) + R * 0.5) / R);
            e.wm[n] = e.win[n] * (float)(floorG + (1.0 - floorG) * m);
        }
        for (int n = 0; n < Nw; ++n) {
            const float a = n > 0 ? e.wm[n - 1] : 0.f, b = n + 1 < Nw ? e.wm[n + 1] : 0.f;
            e.dwm[n] = 0.5f * (b - a);
        }
    }
    const int64_t seg = lastOnsetAtOrBefore(center);
    e.fPhaseReset = floorG < 0.5f && seg != e.prevSeg;
    e.prevSeg = seg;

    e.fFormant = false;
    e.cur.clear();
    // silence in the whole window: nothing to transform (the frame still counts in the overlap-add weights)
    e.fSide = cur_.stereo && lastLoudS_ >= t0;
    e.fSilent = lastLoud_ < t0 && !e.fSide;
    if (e.fSide) {
        analyseSide(e);
        e.stageDue = e.fStart + e.hop / 5;
    } else {
        analyseFrame(e);
        e.stageDue = e.fStart + e.hop / 3;
    }
}

// Spectrum of one windowed frame, left in e.buf: x*w packed into the real part and x*w' into the imaginary part.
void Octopussy::transform(Engine& e, const std::vector<float>& h) {
    using dsp::Cf;
    const int Nw = e.Nw, hc = Nw / 2, fm = e.nfft - 1;
    const int64_t t0 = e.fT0;
    const float* w = e.fSegmented ? e.wm.data() : e.win.data();
    const float* dw = e.fSegmented ? e.dwm.data() : e.dwin.data();
    Cf* buf = e.buf.data();
    std::memset(buf, 0, sizeof(Cf) * e.nfft);
    for (int n = 0; n < Nw; ++n) {
        const float x = h[(t0 + n) & ringMask_];
        Cf& b = buf[(n - hc) & fm]; // zero-phase: frame centre at index 0
        b.r = x * w[n];
        b.i = x * dw[n];
    }
    e.fft.forward(buf);
    ++debugTransforms;
}

namespace {
// Bin k of both spectra in a packed transform: X itself, and the numerator of the frequency correction.
inline float unpack(const dsp::Cf* buf, int k, int nfft, dsp::Cf& x) {
    const dsp::Cf z = buf[k], n = buf[(nfft - k) & (nfft - 1)], zc = {n.r, -n.i};
    x = {0.5f * (z.r + zc.r), 0.5f * (z.i + zc.i)};
    const float br = 0.5f * (z.i - zc.i), bi = -0.5f * (z.r - zc.r); // B = (Z - Zc) / 2j
    return bi * x.r - br * x.i;
}
} // namespace

// The side signal (STEREO) gets a transform of its own. Peaks are then found in the energy of both, and their
// frequency is the energy-weighted mean, so a mono input gives exactly the mono result.
void Octopussy::analyseSide(Engine& e) {
    e.stage = Engine::SideAnalysed;
    transform(e, histS_);
    for (int k = 0; k <= e.half; ++k) { // energy and numerator wait here for the mid
        e.ifr[k] = unpack(e.buf.data(), k, e.nfft, e.S[k]);
        e.mag[k] = e.S[k].r * e.S[k].r + e.S[k].i * e.S[k].i;
    }
}

// ---- stage 1, main part: analysis FFT, peaks, spectral envelope
void Octopussy::analyseFrame(Engine& e) {
    const int Nw = e.Nw, half = e.half, nfft = e.nfft;
    const bool segmented = e.fSegmented;
    e.stage = Engine::Analysed;
    if (e.fSilent) {
        debugPeakW = 0.0;
        if (&e == active_) publishSpectrum(e);
        return;
    }
    const double binW = kTwoPi / nfft;
    float maxMag = 0.f;
    transform(e, hist_);
    for (int k = 0; k <= half; ++k) {
        float num = unpack(e.buf.data(), k, nfft, e.A[k]);
        float m2 = e.A[k].r * e.A[k].r + e.A[k].i * e.A[k].i;
        if (e.fSide) { m2 += e.mag[k]; num += e.ifr[k]; }
        e.mag[k] = std::sqrt(m2);
        // reassignment: exact instantaneous frequency within this frame
        e.ifr[k] = m2 > 1e-24f ? (float)(binW * k - (double)num / m2) : (float)(binW * k);
        if (k > 0 && k < half && e.mag[k] > maxMag) maxMag = e.mag[k];
    }
    if (&e == active_) publishSpectrum(e);

    // ---- peaks
    const double ampScale = Nw * 0.25; // Hann: sine amplitude a -> peak |X| = a * Nw/4
    double thr = maxMag * (e.cfg.refined ? 1e-4 : 3.2e-4); // -80 / -70 dB below the max
    // (up to v1.1 the gate level was a lower limit here too: a hidden low-pass that took the quiet upper partials)
    thr = std::max(thr, 1e-7 * ampScale);
    const double lobeHalf = 2.0 * kTwoPi / Nw;          // Hann main-lobe half width (rad/sample)
    // normal frames: keep +-4 main lobes around each peak (drops noise between partials);
    // segmented frames have wider leakage, so let regions run to the neighbour boundary
    const int spanBins = segmented ? half : (int)std::ceil(4.0 * 2.0 * nfft / Nw);
    for (int k = 2; k < half - 2 && e.cur.size() < 1000; ++k) {
        const float m = e.mag[k];
        if (m <= thr || m <= e.mag[k - 1] || m < e.mag[k + 1] || m <= e.mag[k - 2] || m < e.mag[k + 2]) continue;
        double wp = e.ifr[k];
        if (std::fabs(wp - binW * k) > lobeHalf || wp <= 0.0) wp = binW * k;
        Peak p;
        p.k = k; p.lo = 1; p.hi = half - 1; p.w = wp;
        p.th[0] = p.th[1] = 0; p.wt[0] = p.wt[1] = 0; p.ref = 0;
        e.cur.push_back(p);
    }
    { float bm = 0; for (const Peak& p : e.cur) if (e.mag[p.k] > bm) { bm = e.mag[p.k]; debugPeakW = p.w; } }
    const int np = (int)e.cur.size();
    for (int i = 0; i + 1 < np; ++i) {
        const int ka = e.cur[i].k, kb = e.cur[i + 1].k;
        int b = (ka + kb) / 2;
        if (e.cfg.refined) {
            float mn = e.mag[b];
            for (int k = ka + 1; k < kb; ++k) if (e.mag[k] < mn) { mn = e.mag[k]; b = k; }
        }
        e.cur[i].hi = b;
        e.cur[i + 1].lo = b + 1;
    }
    for (Peak& p : e.cur) {
        p.lo = std::max(p.lo, p.k - spanBins);
        p.hi = std::min(p.hi, p.k + spanBins);
    }

    // ---- spectral envelope for formant preservation
    const bool useFormant = cur_.formant > 0.01f && ratioOverride <= 0.0;
    e.fFormant = useFormant;
    if (useFormant) {
        e.prefix[0] = 0.0;
        for (int k = 0; k <= half; ++k) e.prefix[k + 1] = e.prefix[k] + (double)e.mag[k] * e.mag[k];
        const int minW = std::max(1, (int)(80.0 * nfft / fb_));
        for (int k = 1; k < half; ++k) {
            int lo = std::min((int)(k * 0.84), k - minW), hi = std::max((int)(k * 1.19), k + minW);
            lo = std::max(lo, 1);
            hi = std::min(hi, half - 1);
            e.env[k] = (float)std::sqrt((e.prefix[hi + 1] - e.prefix[lo]) / (hi - lo + 1)) + 1e-9f;
        }
    }
}

// ---- stage 2: shift each peak region to its octave with identity phase locking.
// Octave -1 goes to the real part, -2 to the imaginary part of one packed IFFT.
// The side signal gets the same shifts and rotations, so the stereo picture moves down in one piece.
void Octopussy::synthFrame(Engine& e) {
    using dsp::Cf;
    e.stage = Engine::Synthesised;
    if (e.fSilent) {
        e.prev.clear();
        e.lastCentre = e.fCenter;
        return;
    }
    const int half = e.half, nfft = e.nfft;
    const double binW = kTwoPi / nfft;
    const double lobeHalf = 2.0 * kTwoPi / e.Nw;
    const bool useFormant = e.fFormant, phaseReset = e.fPhaseReset;
    const double dT = (double)(e.fCenter - e.lastCentre); // frame spacing (not always one hop)
    Cf* buf = e.buf.data();
    std::memset(buf, 0, sizeof(Cf) * nfft);
    const bool act[2] = {cur_.oct1 > 1e-4f || sO1_.cur > 1e-4, cur_.oct2 > 1e-4f || sO2_.cur > 1e-4};
    // DROP as it was when the middle of this frame was played. The second voice stays an octave below the first, so the
    // two never clash. Phases run on through a change: the frames before and after it cross-fade.
    const int drop = dropHist_[e.fCenter & ringMask_];
    const double down = dropRatio(drop);
    const double ratio[2] = {ratioOverride > 0.0 ? ratioOverride : down, 0.5 * down};
    const double tol0 = (e.cfg.refined ? 0.5 : 1.0) * lobeHalf;
    size_t j = 0;
    e.rot.clear();
    for (Peak& p : e.cur) {
        const Peak* match = nullptr;
        if (!phaseReset && !e.prev.empty()) {
            while (j + 1 < e.prev.size() && e.prev[j + 1].w <= p.w) ++j;
            const Peak* best = &e.prev[j];
            if (j + 1 < e.prev.size() && std::fabs(e.prev[j + 1].w - p.w) < std::fabs(best->w - p.w)) best = &e.prev[j + 1];
            // 2 % of the frequency: the upper partials of a bend or vibrato move by more than the fixed limit
            if (std::fabs(best->w - p.w) < std::max(tol0, 0.02 * p.w)) match = best;
        }
        const Cf am = e.A[p.k];
        const double phiM = std::atan2((double)am.i, (double)am.r);
        double phiK = phiM, refJump = 0.0;
        if (e.fSide) {
            // phases are read from the channel in which this partial is strong; it may only change with a clear
            // margin, and then the phase track is carried over
            const Cf as = e.S[p.k];
            const double phiS = std::atan2((double)as.i, (double)as.r);
            const float pm = am.r * am.r + am.i * am.i, ps = as.r * as.r + as.i * as.i;
            p.ref = match ? match->ref : (ps > pm ? 1 : 0);
            if (p.ref == 0 && ps > 4.f * pm) { p.ref = 1; refJump = phiS - phiM; }
            else if (p.ref == 1 && pm > 4.f * ps) { p.ref = 0; refJump = phiM - phiS; }
            phiK = p.ref ? phiS : phiM;
        }
        const double fSrc = p.w * fb_ / kTwoPi;
        for (int o = 0; o < 2; ++o) {
            const double wt = ratio[o] * p.w;
            double th = (match && !lockPhaseToAnalysis) ? match->th[o] + dT * 0.5 * (match->wt[o] + wt) + refJump : phiK;
            th = wrapPi(th);
            if (o == 0 && p.w == debugPeakW) debugPhaseErr = wrapPi(th - phiK);
            p.th[o] = th;
            p.wt[o] = wt;
            if (!act[o]) continue;
            const int kt = p.k + (int)std::lround((wt - p.w) / binW); // the shift nearest to the wanted one
            if (kt < 1 || kt >= half) continue;
            double g = 1.0;
            if (useFormant) {
                // keep the guitar's body/pickup resonances in place (only above ~250 Hz target,
                // so the new sub fundamental is never thinned out)
                const double fT = fSrc * ratio[o];
                const double wgt = cur_.formant * smoothstep((fT - 250.0) / 450.0);
                if (wgt > 0.0) {
                    const double r = e.env[kt] / e.env[p.k];
                    g = std::pow(std::min(std::max(r, 0.125), 4.0), wgt);
                }
            }
            Move m;
            m.shift = kt - p.k;
            m.lo = std::max(p.lo, 1 - m.shift);
            m.hi = std::min(p.hi, half - 1 - m.shift);
            m.c = std::cos(th - phiK) * g;
            m.s = std::sin(th - phiK) * g;
            m.octave = o;
            e.rot.push_back(m); // reserved for every peak: no allocation
        }
    }
    applyMoves(e, e.A.data());
    std::swap(e.prev, e.cur);
    e.lastCentre = e.fCenter;
}

// add every shifted and rotated peak region to the spectrum in e.buf
void Octopussy::applyMoves(Engine& e, const dsp::Cf* spec) {
    using dsp::Cf;
    Cf* buf = e.buf.data();
    const int nfft = e.nfft;
    for (const Move& m : e.rot) {
        const double c = m.c, s = m.s;
        for (int k = m.lo; k <= m.hi; ++k) {
            const Cf a = spec[k];
            const float yr = (float)(a.r * c - a.i * s), yi = (float)(a.r * s + a.i * c);
            const int kk = k + m.shift;
            Cf& z = buf[kk];
            Cf& zn = buf[nfft - kk];
            if (m.octave == 0) { z.r += yr; z.i += yi; zn.r += yr; zn.i -= yi; } // Y1, Hermitian
            else { z.r -= yi; z.i += yr; zn.r += yi; zn.i += yr; }               // j*Y2, Hermitian
        }
    }
}

// ---- stage 3: IFFT and weighted overlap-add. The side signal follows in a stage of its own.
void Octopussy::olaFrame(Engine& e) {
    using dsp::Cf;
    const int Nw = e.Nw, hc = Nw / 2, fm = e.nfft - 1;
    const int64_t t0 = e.fT0;
    const float* w = e.fSegmented ? e.wm.data() : e.win.data();
    Cf* buf = e.buf.data();
    if (!e.fSilent) { e.fft.inverse(buf); ++debugTransforms; }
    for (int n = 0; n < Nw; ++n) {
        const int ri = (int)((t0 + n) & ringMask_);
        const float ws = w[n];
        e.wsum[ri] += ws * ws;
        if (e.fSilent) continue;
        const Cf v = buf[(n - hc) & fm];
        e.acc1[ri] += v.r * ws;
        e.acc2[ri] += v.i * ws;
    }
    e.stage = e.fSide && !e.fSilent ? Engine::MidDone : Engine::Idle;
}

void Octopussy::olaSide(Engine& e) {
    using dsp::Cf;
    const int Nw = e.Nw, hc = Nw / 2, fm = e.nfft - 1;
    const float* w = e.fSegmented ? e.wm.data() : e.win.data();
    Cf* buf = e.buf.data();
    std::memset(buf, 0, sizeof(Cf) * e.nfft);
    applyMoves(e, e.S.data());
    e.fft.inverse(buf);
    ++debugTransforms;
    for (int n = 0; n < Nw; ++n) {
        const int ri = (int)((e.fT0 + n) & ringMask_);
        const Cf v = buf[(n - hc) & fm];
        e.sacc1[ri] += v.r * w[n];
        e.sacc2[ri] += v.i * w[n];
    }
    sideHold_ = L_ + (int)(0.5 * fs_); // until this frame has been played and the filters are empty
    e.stage = Engine::Idle;
}

// Put a frame centre a fixed 2 ms after every onset, independent of the hop grid, so every
// attack gets the same analysis (otherwise its octave level depends on where the pick lands).
void Octopussy::alignFrames(Engine& e) {
    if (onsetWrite_ == 0) return;
    const int64_t o = onsets_[(onsetWrite_ - 1) % kOnsetRing];
    const int64_t want = o + (int64_t)(0.002 * fb_);
    if (o > e.lastAnalysed && e.nextCentre >= o && e.nextCentre != want && want + e.Nw / 2 - 1 + wait_ > tb_)
        e.nextCentre = want;
}

// Quality change while running: the old engine's pending output stays in its rings and is
// drained at the output (both engines are always read), and its phase state is handed over, so
// the octave continues without a dropout.
void Octopussy::switchEngine(Engine& to) {
    Engine& from = *active_;
    finishFrame(from);
    to.stage = Engine::Idle;
    to.prev.assign(from.prev.begin(), from.prev.end()); // capacity reserved: no allocation
    to.cur.clear();
    to.lastCentre = from.lastCentre;
    to.lastAnalysed = from.lastAnalysed;
    to.prevSeg = from.prevSeg;
    to.nextCentre = std::max(from.lastAnalysed + to.hop, tb_ - wait_ - to.Nw / 2 + 1);
    active_ = &to;
}

void Octopussy::publishSpectrum(const Engine& e) {
    const double ampScale = e.Nw * 0.25;
    for (int c = 0; c < kSpecCols; ++c) {
        float m = 0.f;
        if (!e.fSilent) {
            for (int k = e.col[c]; k < std::max(e.col[c] + 1, e.col[c + 1]); ++k) m = std::max(m, e.mag[k]);
        }
        spectrum[c].store((float)(20.0 * std::log10(m / ampScale + 1e-9)), std::memory_order_relaxed);
    }
    specSeq.fetch_add(1, std::memory_order_release);
}

// ---------------------------------------------------------------- audio
// One sample at the engine rate: analysis and frames up to now, voices of Lb_ samples ago.
void Octopussy::engineTick(double mid, double side, double* out) {
    Engine& e = *active_;
    const int64_t t = tb_;
    const int ti = (int)(t & ringMask_);
    hist_[ti] = (float)mid;
    histS_[ti] = (float)side;
    dropHist_[ti] = (uint8_t)cur_.drop;
    energy_ += mid * mid + (cur_.stereo ? side * side : 0.0);
    energyHist_[ti] = energy_;
    if (std::fabs(mid) > 1e-7) lastLoud_ = t;
    if (std::fabs(side) > 1e-7) lastLoudS_ = t;
    int64_t start = 0;
    if (cur_.stereo ? detector_.tick(mid + side, mid - side, start) : detector_.tick(mid, start)) {
        onsets_[onsetWrite_ % kOnsetRing] = start;
        ringing_[onsetWrite_ % kOnsetRing] = detector_.ringing();
        ++onsetWrite_;
        ++onsetTotal_;
        onsetCounter.fetch_add(1, std::memory_order_relaxed);
    }
    settleOnsets();

    // ---- frames. A frame's output is first needed about 50 ms after it ends. 28 ms of that are left to the
    // onset detector, so a frame knows about every pick inside its window; the other stages follow
    // within one hop (the last one at most 20 ms later): the work is spread over blocks.
    if (e.stage != Engine::Idle && t >= e.stageDue) nextStage(e);
    alignFrames(e);
    if (t == e.nextCentre + e.Nw / 2 - 1 + wait_) {
        finishFrame(e);
        beginFrame(e, t - wait_);
        e.nextCentre += e.hop;
        alignFrames(e);
    }

    // ---- output (everything about its surroundings is already known).
    // Both engines are read: after a quality switch the old one still holds pending frames.
    const int qi = (int)((t - Lb_) & ringMask_);
    const float wsM = mix_.wsum[qi], wsH = hq_.wsum[qi];
    out[0] = out[1] = out[2] = out[3] = 0.0;
    if (wsM + wsH > 1e-12f) {
        const double inv1 = 1.0 / mix_.nominalW, inv2 = 1.0 / hq_.nominalW;
        const double ws = wsM * inv1 + wsH * inv2;
        const double d = ws > 0.1 ? ws : 0.1; // weight floor: 10% of nominal coverage
        out[0] = (mix_.acc1[qi] * inv1 + hq_.acc1[qi] * inv2) / d;
        out[1] = (mix_.acc2[qi] * inv1 + hq_.acc2[qi] * inv2) / d;
        if (sideHold_ > 0) {
            out[2] = (mix_.sacc1[qi] * inv1 + hq_.sacc1[qi] * inv2) / d;
            out[3] = (mix_.sacc2[qi] * inv1 + hq_.sacc2[qi] * inv2) / d;
        }
    }
    if (sideHold_ > 0) mix_.sacc1[qi] = mix_.sacc2[qi] = hq_.sacc1[qi] = hq_.sacc2[qi] = 0.f;
    mix_.acc1[qi] = mix_.acc2[qi] = mix_.wsum[qi] = 0.f;
    hq_.acc1[qi] = hq_.acc2[qi] = hq_.wsum[qi] = 0.f;
    ++tb_;
}

void Octopussy::process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s) {
    cur_ = s;
    Engine* want = s.hq ? &hq_ : &mix_;
    if (want != active_) switchEngine(*want);
    runningHQ.store(s.hq, std::memory_order_relaxed);

    sDry_.target = s.dry; sO1_.target = s.oct1; sO2_.target = s.oct2; sOut_.target = s.outGain;
    if (firstBlock_) { sDry_.snap(); sO1_.snap(); sO2_.snap(); sOut_.snap(); std::fill(dropHist_.begin(), dropHist_.end(), (uint8_t)s.drop); firstBlock_ = false; }
    const bool toneOn = s.toneHz > 0.f;
    // Tone cutoff glides in log frequency (coefficients updated every 32 samples): no zipper
    // steps when Tone is automated, whatever the host block size.
    // OPEN (v1.1 fix): the low-pass keeps running at the top cutoff (0.45 fs) with its output unused,
    // so leaving OPEN glides down from there with live filter state instead of switching a cold
    // filter in at the new cutoff (a click), and returning to OPEN glides up before it is bypassed.
    // The first block after a reset snaps exactly as v1.0 did, so static renders are unchanged.
    // Low Cut and Grit glide in the same steps.
    const double openLog = std::log(0.45 * fs_);
    const double toneTarget = toneOn ? std::log((double)s.toneHz) : openLog;
    const double cutTarget = std::log(std::max(5.0, (double)s.lowCutHz));
    const double gritTarget = std::min(1.f, std::max(0.f, s.grit));
    auto setTone = [this] {
        const double f = std::exp(toneLog_);
        toneLp_.lp(f, 0.7071, fs_);
        toneLpS_.lp(f, 0.7071, fs_);
    };
    auto setCut = [this] {
        const double f = std::exp(cutLog_);
        subHp_.hp(f, 0.7071, fs_);
        subHpS_.hp(f, 0.7071, fs_);
    };
    auto setGrit = [this] { gritL_.setAmount((float)gritAmt_); gritR_.setAmount((float)gritAmt_); };
    if (!toneWarm_) {
        toneLog_ = toneTarget; cutLog_ = cutTarget; gritAmt_ = gritTarget;
        setTone(); setCut(); setGrit();
        toneTick_ = 0;
        toneWarm_ = true;
    }
    const double toneC = 1.0 - std::exp(-32.0 / (0.015 * fs_));

    const double gRel = std::exp(-1.0 / (0.060 * fs_));
    const bool gateOn = s.gateDb > -89.5f;
    const double gThr = std::pow(10.0, s.gateDb / 20.0);
    const double gAtt = dsp::coefMs(1.0, fs_), gRelC = dsp::coefMs(40.0, fs_);
    const int64_t gateLook = (int64_t)(0.005 * fs_);
    const double Ta = (2.0 + 60.0 * s.attack) * 0.001 * fs_;
    const double Tpre = 0.004 * fs_, Ttr = 0.001 * fs_, Trel = 0.003 * fs_;
    const double legato = smoothstep((s.glide - 0.1) / 0.4);
    const double trAmt = s.attack;
    const double quiet = gateOn ? std::max(0.001, 0.5 * gThr) : 0.001; // -60 dBFS
    detector_.setThreshold(quiet);
    levelStarts_.setThreshold(quiet);
    const bool nullTest = ratioOverride > 0.0;
    double peakOut = 0;
    float peakAll = 0.f;

    for (int i = 0; i < n; ++i) {
        // a NaN/Inf from the host must not poison any state; +40 dBFS is as loud as a sound can get
        const float xl = std::isfinite(inL[i]) ? std::min(100.f, std::max(-100.f, inL[i])) : 0.f;
        const float xr = std::isfinite(inR[i]) ? std::min(100.f, std::max(-100.f, inR[i])) : 0.f;
        const int64_t t = t_;
        const int ti = (int)(t & hostMask_);
        dryL_[ti] = xl;
        dryR_[ti] = xr;
        const double x = 0.5 * ((double)xl + xr), sd = 0.5 * ((double)xl - xr);
        const double ax = s.stereo ? std::max(std::fabs(x), std::fabs(sd)) : std::fabs(x);
        gEnv_ = ax > gEnv_ ? ax : gEnv_ * gRel;
        gateEnv_[ti] = (float)gEnv_;
        if (s.stereo) levelStarts_.tick(xl, xr); else levelStarts_.tick(x);
        const double xm = nullTest ? x : inHp_.tick(x), xs = inHpS_.tick(sd);

        // ---- the two voices for time q = t - L
        const int64_t q = t - L_;
        double v[4];
        if (D_ == 1) engineTick(xm, xs, v);
        else {
            decM_.push((float)xm);
            decS_.push((float)xs);
            if (t >= decHalf_ && t % D_ == 0) {
                engineTick(decM_.value(), decS_.value(), v);
                const int u = (int)((tb_ - 1 - Lb_) & (kUpRing - 1));
                for (int c = 0; c < 4; ++c) up_[c][u] = (float)v[c];
            }
            const int64_t j = floorDiv(q, D_);
            const int r = (int)(q - j * D_), centre = upHalf_ * D_;
            const int voices = sideHold_ > 0 ? 4 : 2;
            v[0] = v[1] = v[2] = v[3] = 0.0;
            for (int k = r > 0 ? 1 - upHalf_ : -upHalf_; k <= upHalf_; ++k) {
                const float h = upTaps_[centre + r - k * D_];
                const int u = (int)((j + k) & (kUpRing - 1));
                for (int c = 0; c < voices; ++c) v[c] += h * up_[c][u];
            }
        }

        while (onsetRead_ < onsetWrite_ && onsets_[onsetRead_ % kOnsetRing] * D_ <= q) {
            const int j = onsetRead_ % kOnsetRing;
            if (!second_[j]) {
                noteStart_ = onsets_[j] * D_;
                noteRinging_ = ringing_[j];
                notePerc_ = percussive(onsetRead_);
            }
            ++onsetRead_;
        }
        const double since = onsetRead_ > 0 ? (double)(q - onsets_[(onsetRead_ - 1) % kOnsetRing] * D_) : 1e12;
        const double until = onsetRead_ < onsetWrite_ ? (double)(onsets_[onsetRead_ % kOnsetRing] * D_ - q) : 1e12;
        // Before a new note the octave dips to a floor of `glide` and then fades in (v1.2: from the floor; it used to
        // jump to 0, a click). How much of the floor stays under the fade-in: all of it with LEGATO, little without,
        // so notes start as they always did. When the last note rings into the new one the floor is higher: a pick
        // over a ringing chord is an accent, not a gap. A short hit (palm mute) is over before a slow fade-in is: it starts
        // as if the last note rang at 70 %.
        auto rise = [&](double age, double ringing, double perc) {
            if (age >= Ta && age >= Trel) return 1.0;
            const double ring = ringing * kRingFloor;
            const double Tn = std::max(Trel, Ta * (1.0 - kAccent * std::max(ringing, percAccent * perc)));
            const double stay = std::max(ring, (double)s.glide * legato), start = std::max(ring, (double)s.glide);
            return std::max(stay + (1.0 - stay) * smoothstep(age / Tn), start * (1.0 - smoothstep(age / Trel)));
        };
        // A second start (settleOnsets) only dips; the fade-in of the note before it runs on.
        const double sinceNote = (double)(q - noteStart_), note = rise(sinceNote, noteRinging_, notePerc_);
        const double dip = onsetRead_ > 0 && second_[(onsetRead_ - 1) % kOnsetRing] ? rise(since, 1.0, 0.0) : 1.0;
        const double fadeIn = note * dip;
        double fadeOut = 1.0;
        if (until < Tpre) {
            const double f = std::max((double)s.glide, ringing_[onsetRead_ % kOnsetRing] * kRingFloor);
            fadeOut = f + (1.0 - f) * smoothstep(until / Tpre);
        }

        double gateTarget = 1.0;
        if (gateOn) {
            const double lvl = gateEnv_[(q + gateLook) & hostMask_];
            gateTarget = lvl > gThr ? 1.0 : (lvl < gThr * 0.5 ? 0.0 : (gateGain_ > 0.5 ? 1.0 : 0.0));
        }
        gateGain_ += (gateTarget - gateGain_) * (gateTarget > gateGain_ ? gAtt : gRelC); // also while OFF: no jump on a switch
        const double gate = gateGain_;

        const double g1 = sO1_.next(smoothC_), g2 = sO2_.next(smoothC_), g = fadeIn * fadeOut * gate;
        if ((toneLog_ != toneTarget || cutLog_ != cutTarget || gritAmt_ != gritTarget) && ++toneTick_ >= 32) {
            toneTick_ = 0;
            auto glide = [toneC](double& v2, double target, double eps) {
                v2 += (target - v2) * toneC;
                if (std::fabs(target - v2) < eps) v2 = target;
            };
            if (toneLog_ != toneTarget) { glide(toneLog_, toneTarget, 1e-3); setTone(); }
            if (cutLog_ != cutTarget) { glide(cutLog_, cutTarget, 1e-3); setCut(); }
            if (gritAmt_ != gritTarget) { glide(gritAmt_, gritTarget, 1e-3); setGrit(); }
        }
        const bool tonePass = toneOn || toneLog_ != openLog; // OPEN: bypassed once the cutoff is all the way up
        // GRIT comes before the fades and the gate, so it cannot fill the gap in front of a new note
        double wl, wr;
        const double mid = v[0] * g1 + v[1] * g2;
        if (sideHold_ == 0) {
            double wet = gritL_.process(mid) * g;
            if (!nullTest) wet = subHp_.tick(wet);
            const double lpOut = toneLp_.tick(wet);
            wl = wr = tonePass ? lpOut : wet;
        } else {
            if (!sideOn_) { sideOn_ = true; gritR_ = gritL_; } // same past on both sides
            // the octave of the side signal has no lows (< 120 Hz): the bottom stays in the middle
            const double side = sideHp_.tick(v[2] * g1 + v[3] * g2);
            const double l = gritL_.process(mid + side), rr = gritR_.process(mid - side);
            double m = subHp_.tick(0.5 * (l + rr) * g), d = subHpS_.tick(0.5 * (l - rr) * g);
            const double lm = toneLp_.tick(m), ld = toneLpS_.tick(d);
            if (tonePass) { m = lm; d = ld; }
            wl = m + d;
            wr = m - d;
            if (--sideHold_ == 0) { sideOn_ = false; subHpS_.reset(); sideHp_.reset(); toneLpS_.reset(); }
        }
        peakOut = std::max(peakOut, std::max(std::fabs(wl), std::fabs(wr)));

        const int qi = (int)(q & hostMask_);
        const double dl = dryL_[qi], dr = dryR_[qi];
        const double tl = trHpL_.tick(dl), tr = trHpR_.tick(dr);
        const double dryG = sDry_.next(smoothC_), outG = sOut_.next(smoothC_);
        // pick transient only fills in what the dry signal doesn't already provide. The note start is placed 3 ms
        // early, so the 1 ms fade-in of the layer is over before the pick.
        const double layer = trAmt * smoothstep(sinceNote / Ttr) * (1.0 - note) + trAmt * smoothstep(since / Ttr) * (note - fadeIn);
        const double trG = layer * gate * (1.0 - std::min(1.0, dryG));
        double yl = (dl * dryG + wl + tl * trG) * outG;
        double yr = (dr * dryG + wr + tr * trG) * outG;
        if (!std::isfinite(yl) || !std::isfinite(yr)) { yl = yr = 0.0; needReset_ = true; }
        outL[i] = (float)yl;
        outR[i] = (float)yr;
        peakAll = std::max(peakAll, std::max(std::fabs(outL[i]), std::fabs(outR[i])));
        ++t_;
    }
    gateOpen.store((float)gateGain_, std::memory_order_relaxed);
    strongestHz.store((float)(debugPeakW * fb_ / kTwoPi), std::memory_order_relaxed);
    octavePeak.store((float)peakOut, std::memory_order_relaxed);
    outEnv_ = std::max(peakAll, outEnv_ * (float)std::exp(-n / (0.1 * fs_)));
    outLevel.store(outEnv_, std::memory_order_relaxed);
    inLevel.store((float)gEnv_, std::memory_order_relaxed);
    if (peakAll > 1.f) overs.fetch_add(1, std::memory_order_relaxed);
    // backstop: internal state went non-finite (e.g. absurd input levels) -> clear and recover
    if (needReset_) reset();
}

} // namespace octo
