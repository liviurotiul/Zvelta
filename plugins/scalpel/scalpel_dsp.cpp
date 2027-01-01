#include "scalpel_dsp.h"
#include <algorithm>
#include <cstring>

namespace scl {

namespace {
const double kPi = 3.14159265358979323846;
const double kSqrtHalf = 0.70710678118654752;
const char* const kTuningNames[kNumTunings] = {"E2", "D#2", "D2", "C#2", "C2", "B1", "A#1", "A1",
                                               "G#1", "G1", "F#1", "F1", "E1", "D#1", "D1"};
// TONE stage
const double kLpOffHz = 5000.0, kLpOnHz = 11000.0, kShelfHz = 1500.0, kShelfDb = 6.0;
const double kDcHz = 5.0;
inline double warp(double f, double fs) { const double w = kPi * f / fs; return std::tan(w < 1.5 ? w : 1.5); }
} // namespace

const char* tuningName(int n) { return kTuningNames[n < 0 ? 0 : n >= kNumTunings ? kNumTunings - 1 : n]; }

// ------------------------------------------------------------------ biquad
// Matched 2nd-order low-pass (M. Vicanek, "Matched Second Order Digital Filters", 2016): poles by impulse
// invariance, zeros chosen so the magnitude matches the analog prototype at DC, at fc and at Nyquist. Unlike
// the bilinear version it does not cramp near Nyquist, so the tone is the same at 44.1 and 96 kHz.
void Biquad::lowpass(double fs, double f, double q) {
    const double w0 = 2.0 * kPi * std::min(f, fs * 0.45) / fs, zeta = 1.0 / (2.0 * q);
    const double e = std::exp(-zeta * w0);
    const double A1 = zeta <= 1.0 ? -2.0 * e * std::cos(std::sqrt(1.0 - zeta * zeta) * w0)
                                  : -2.0 * e * std::cosh(std::sqrt(zeta * zeta - 1.0) * w0);
    const double A2 = e * e;
    const double s2 = std::sin(w0 / 2.0) * std::sin(w0 / 2.0);
    const double p0 = 1.0 - s2, p1 = s2, p2 = 4.0 * p0 * p1;
    const double C0 = (1.0 + A1 + A2) * (1.0 + A1 + A2), C1 = (1.0 - A1 + A2) * (1.0 - A1 + A2), C2 = -4.0 * A2;
    const double R1 = (C0 * p0 + C1 * p1 + C2 * p2) * q * q;
    const double B0 = C0, B1 = (R1 - B0 * p0) / p1;
    const double sb0 = std::sqrt(B0), sb1 = std::sqrt(std::max(0.0, B1));
    b0 = (float)(0.5 * (sb0 + sb1));
    b1 = (float)(sb0 - 0.5 * (sb0 + sb1));
    b2 = 0.f;
    a1 = (float)A1;
    a2 = (float)A2;
}

void Biquad::highShelf(double fs, double f, double db) {
    const double A = std::pow(10.0, db / 40.0), w = 2.0 * kPi * std::min(f, fs * 0.45) / fs;
    const double cw = std::cos(w), sw = std::sin(w);
    const double al = sw / 2.0 * std::sqrt(2.0); // shelf slope S = 1
    const double sa = 2.0 * std::sqrt(A) * al;
    const double a0 = (A + 1) - (A - 1) * cw + sa;
    b0 = (float)(A * ((A + 1) + (A - 1) * cw + sa) / a0);
    b1 = (float)(-2 * A * ((A - 1) + (A + 1) * cw) / a0);
    b2 = (float)(A * ((A + 1) + (A - 1) * cw - sa) / a0);
    a1 = (float)(2 * ((A - 1) - (A + 1) * cw) / a0);
    a2 = (float)(((A + 1) - (A - 1) * cw - sa) / a0);
}
double Biquad::magDb(double f, double fs) const {
    const double w = 2.0 * kPi * f / fs;
    const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
    const double dr = 1.0 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
    return 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
}

void designTone(double fs, Biquad& lpOff, Biquad& lpOn, Biquad& shelfOn) {
    lpOff.lowpass(fs, kLpOffHz, kSqrtHalf);
    lpOff.scale(std::pow(10.0, -lpOff.magDb(2000.0, fs) / 20.0));
    lpOn.lowpass(fs, kLpOnHz, kSqrtHalf);
    shelfOn.highShelf(fs, kShelfHz, kShelfDb);
    shelfOn.scale(std::pow(10.0, -(lpOn.magDb(2000.0, fs) + shelfOn.magDb(2000.0, fs)) / 20.0));
}

float AdaaClip::invSlope() {
    const double b = kBias, num = 27.0 + b * b, den = 27.0 + 9.0 * b * b;
    const double d = ((27.0 + 3.0 * b * b) * den - b * num * 18.0 * b) / (den * den);
    return (float)(1.0 / d);
}

// rms of the static clipper for a sine of peak a
static double clipRms(double a) {
    double acc = 0;
    const int N = 512;
    for (int i = 0; i < N; ++i) {
        const double y = AdaaClip::shape((float)(a * std::sin(2.0 * kPi * (i + 0.5) / N)));
        acc += y * y;
    }
    return std::sqrt(acc / N);
}
namespace {
constexpr int kTrimSteps = 4;   // table points per dB
struct TrimTable {
    float v[(int)kDriveRangeDb * kTrimSteps + 2];
    TrimTable() {
        const double r0 = clipRms(kTrimRefPeak);
        for (int i = 0; i < (int)kDriveRangeDb * kTrimSteps + 2; ++i)
            v[i] = (float)(r0 / clipRms(kTrimRefPeak * std::pow(10.0, (double)i / kTrimSteps / 20.0)));
    }
};
} // namespace
double driveTrim(double gD) {
    static const TrimTable t;   // thread-safe static init; Engine::prepare() builds it off the audio thread
    double x = 20.0 * std::log10(std::max(1.0, gD)) * kTrimSteps;
    const double xMax = kDriveRangeDb * kTrimSteps;
    if (x > xMax) x = xMax;
    const int i = (int)x;
    const double f = x - i;
    return t.v[i] + (t.v[i + 1] - t.v[i]) * f;
}

// ------------------------------------------------------------------ analytic response
// magnitude of dsp::SVF::bell(kMidHz, kMidQ, gain)
static double bellDb(double f, double gain, double fs) {
    const double A = std::pow(10.0, gain / 40.0), w = warp(f, fs) / warp(kMidHz, fs);
    const double re = (1.0 - w * w) * (1.0 - w * w), n = w * A / kMidQ, d = w / (kMidQ * A);
    return 10.0 * std::log10((re + n * n) / (re + d * d));
}

double responseDb(const Settings& s, double f, double fs) {
    const double f0 = tuningHz(s.tuning);
    double db = 0.0;
    // LOW CUT: 2nd-order Butterworth (bilinear, prewarped) at 0.6 f0 or higher
    const double r = warp(f, fs) / warp(lowCutHz(s.lowCut, f0), fs), r4 = r * r * r * r;
    db += 10.0 * std::log10(r4 / (1.0 + r4) + 1e-30);
    // push shelf at 4 fs, normalised to 0 dB at 2 kHz, times BOOST
    const double fs4 = 4.0 * fs, fc = cornerHz(s.tight, f0), A = 1.0 + pushAmount(s.tight);
    auto shelf2 = [&](double ff) {
        const double W = warp(ff, fs4), Wc = warp(fc, fs4);
        return (A * A * W * W + Wc * Wc) / (A * A * (W * W + Wc * Wc));
    };
    db += 10.0 * std::log10(shelf2(f) / shelf2(2000.0));
    db += boostDb(s.boost);
    // MID bell, 0 dB at 2 kHz
    if (midDb(s.mid) != 0.0) db += bellDb(f, midDb(s.mid), fs) - bellDb(2000.0, midDb(s.mid), fs);
    // DC blocker
    const double R = std::exp(-2.0 * kPi * kDcHz / fs), w = 2.0 * kPi * f / fs;
    const double nr = 1.0 - std::cos(w), ni = std::sin(w), dr = 1.0 - R * std::cos(w), di = R * std::sin(w);
    db += 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
    // tone
    Biquad off, on, sh;
    designTone(fs, off, on, sh);
    db += s.bright ? on.magDb(f, fs) + sh.magDb(f, fs) : off.magDb(f, fs);
    return db;
}

// ------------------------------------------------------------------ engine
void Engine::Channel::reset() {
    subHp.reset();
    mid.reset();
    os.reset();
    hpS = 0;
    clip.reset();
    dcX = dcY = 0;
    lpOff.reset();
    lpOn.reset();
    shelfOn.reset();
}

void Engine::prepare(double fs, int maxBlock) {
    (void)maxBlock;
    fs_ = fs;
    const int cap = (int)std::ceil(fs / tuningHz(kNumTunings - 1) * 1.05) + 16;
    for (int c = 0; c < 2; ++c) { gate_.mx[c].init(cap); gate_.mn[c].init(cap); }
    cSub_ = 1.0 - std::exp(-(double)kSub / (0.030 * fs));
    cGain_ = 1.0 - std::exp(-1.0 / (0.020 * fs));
    toneStep_ = (float)(1.0 / (0.020 * fs));
    attackInc_ = (float)(1.0 / (kGateAttackMs * 0.001 * fs));
    holdN_ = (int)std::lround(kGateHoldMs * 0.001 * fs);
    floor_ = (float)std::pow(10.0, kGateFloorDb / 20.0);
    dcR_ = (float)std::exp(-2.0 * kPi * kDcHz / fs);
    (void)driveTrim(1.0);   // build the trim table here, not on the audio thread
    tb_ = AdaaClip::Tb();
    inv_ = AdaaClip::invSlope();
    for (Channel& c : ch_) designTone(fs, c.lpOff, c.lpOn, c.shelfOn);
    learnDiv_ = std::max(1, (int)std::lround(fs / 6000.0));
    learnRate_.store(fs / learnDiv_, std::memory_order_relaxed);
    learnLp_.lp(500.0, kSqrtHalf, fs);   // enough harmonics of the lowest string, little pick noise
    learnWas_ = false;
    tapDiv_ = std::max(1, (int)std::lround(fs / 48000.0));
    tapRate_.store(fs / tapDiv_, std::memory_order_relaxed);
    tapCount_ = 0;
    tapAcc_ = 0.f;
    sliceN_ = std::max(kChunk, (int)std::lround(kSliceSeconds * fs));
    sliceCount_ = 0;
    now_ = Slice{{1e9f, 1e9f}, {-1e9f, -1e9f}, 0.f};
    reset();
}

void Engine::reset() {
    for (Channel& c : ch_) c.reset();
    gate_.reset();
    snap_ = true;
    coefValid_ = false;
    midOn_ = false;
    subPhase_ = 0;
    trimFor_ = -1.0;
    wasMono_ = true;
    monoRun_ = 0;
    guiInPeak.store(0.f, std::memory_order_relaxed);
    guiOutPeak.store(0.f, std::memory_order_relaxed);
    guiClip.store(0.f, std::memory_order_relaxed);
    guiGateGain.store(1.f, std::memory_order_relaxed);
    guiMuting.store(false, std::memory_order_relaxed);
}

void Engine::process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s) {
    if (n <= 0) return;
    Targets t;
    t.f0 = tuningHz(s.tuning);
    t.logFc = std::log(cornerHz(s.tight, t.f0));
    t.gp = pushAmount(s.tight);
    t.logF0 = std::log(t.f0);
    t.logCut = std::log(lowCutRatio(s.lowCut) / kSubHpRatio);   // exactly 0 at LOW CUT 0
    t.midDb = midDb(s.mid);
    t.boost = std::pow(10.0, boostDb(s.boost) / 20.0);
    t.drive = std::pow(10.0, driveDb(s.drive) / 20.0);
    if (snap_) {
        brightTarget_ = s.bright;
        tonePos_ = s.bright ? 1.f : 0.f;
    }
    if (s.bright != brightTarget_) {   // a chain that was not running starts from rest; one still fading out just turns round
        for (Channel& C : ch_) {
            if (s.bright && tonePos_ <= 0.f) { C.lpOn.reset(); C.shelfOn.reset(); }
            if (!s.bright && tonePos_ >= 1.f) C.lpOff.reset();
        }
    }
    brightTarget_ = s.bright;
    // Mono fast path: only while R's state is known to equal L's. When distinct stereo turns identical (e.g. both
    // sides go to digital silence) both channels keep running until their outputs have been bit-identical for
    // 0.5 s, so each channel's tail finishes on its own state; then R is dropped and later restarts from L's.
    const bool identical = std::memcmp(inL, inR, sizeof(float) * (size_t)n) == 0;
    const bool mono = identical && wasMono_;
    float peak = 0.f;
    bool sane = true;                  // false for NaN, Inf and absurd levels: they must never reach a filter state
    for (int i = 0; i < n; ++i) {
        const float a = std::fabs(inL[i]), b = std::fabs(inR[i]);
        sane = sane && a <= kInputLimit && b <= kInputLimit;
        peak = std::max(peak, std::max(a, b));
    }
    if (learnOn_.load(std::memory_order_acquire)) { if (sane) record(inL, inR, n); }
    else learnWas_ = false;
    hot_ = 0.f;
    for (int o = 0; o < n; o += kChunk) {
        const int m = std::min(kChunk, n - o);
        const float *l = inL + o, *r = inR + o;
        float cl[kChunk], cr[kChunk];
        if (!sane) {
            auto clean = [](float x) { return std::fabs(x) <= kInputLimit ? x : 0.f; };   // (false for NaN)
            for (int i = 0; i < m; ++i) { cl[i] = clean(l[i]); cr[i] = clean(r[i]); }
            l = cl;
            r = cr;
        }
        tapInput(l, r, m);
        processChunk(l, r, outL + o, outR + o, m, mono, s, t);
        tapOutput(outL + o, outR + o, m);
    }
    if (identical && !mono) {
        monoRun_ = std::memcmp(outL, outR, sizeof(float) * (size_t)n) == 0 ? monoRun_ + n : 0;
        if (monoRun_ >= (int)(0.5 * fs_)) { wasMono_ = true; monoRun_ = 0; }
    } else {
        monoRun_ = 0;
    }
    // second line of defence: nothing above should be able to produce NaN / Inf
    float acc = 0.f, outPeak = 0.f;
    for (int i = 0; i < n; ++i) {
        acc += outL[i] * 0.f + outR[i] * 0.f;
        outPeak = std::max(outPeak, std::max(std::fabs(outL[i]), std::fabs(outR[i])));
    }
    if (!(acc == 0.f)) {
        reset();
        std::memset(outL, 0, sizeof(float) * (size_t)n);
        std::memset(outR, 0, sizeof(float) * (size_t)n);
        return;
    }
    const float fall = (float)std::exp(-n / (0.3 * fs_));
    auto meter = [fall](std::atomic<float>& a, float v) {
        a.store(std::max(a.load(std::memory_order_relaxed) * fall, v), std::memory_order_relaxed);
    };
    meter(guiInPeak, std::min(peak, kInputLimit));
    meter(guiOutPeak, outPeak);
    meter(guiClip, hot_ > 1e-3f ? std::max(0.f, 1.f - (AdaaClip::T(hot_) / hot_)) : 0.f);
    guiGateGain.store(gate_.g, std::memory_order_relaxed);
    guiMuting.store(gateOn(s.gate) && !gate_.open, std::memory_order_relaxed);
}

// one step of the 30 ms glides (log fc, push, log f0, log cut, MID dB) and the coefficients that follow from them
void Engine::updateCoefs(const Targets& t) {
    logFc_ += (t.logFc - logFc_) * cSub_;
    gp_ += (t.gp - gp_) * cSub_;
    logF0_ += (t.logF0 - logF0_) * cSub_;
    logCut_ += (t.logCut - logCut_) * cSub_;
    midDb_ += (t.midDb - midDb_) * cSub_;
    if (std::fabs(t.logFc - logFc_) < 1e-6 && std::fabs(t.gp - gp_) < 1e-6 && std::fabs(t.logF0 - logF0_) < 1e-6 &&
        std::fabs(t.logCut - logCut_) < 1e-6 && std::fabs(t.midDb - midDb_) < 1e-5) {
        logFc_ = t.logFc; gp_ = t.gp; logF0_ = t.logF0; logCut_ = t.logCut; midDb_ = t.midDb;
    }
    const double fs4 = 4.0 * fs_, W2k = warp(2000.0, fs4);
    const double g = warp(std::exp(logFc_), fs4);
    G1_ = (float)(g / (1.0 + g));
    const double A = 1.0 + gp_;
    const double mag2 = (A * A * W2k * W2k + g * g) / (A * A * (W2k * W2k + g * g));
    norm_ = (float)(1.0 / std::sqrt(mag2) / A);
    gpf_ = (float)gp_;
    const double hz = kSubHpRatio * std::exp(logF0_) * std::exp(logCut_);
    for (Channel& C : ch_) C.subHp.hp(hz, kSqrtHalf, fs_);
    const bool on = midDb_ != 0.0;         // settled at 0 dB: the filter is out of the path, bit for bit
    if (on) {
        for (Channel& C : ch_) C.mid.bell(kMidHz, kMidQ, midDb_, fs_);
        midNorm_ = std::pow(10.0, -bellDb(2000.0, midDb_, fs_) / 20.0);
    } else if (midOn_) {
        for (Channel& C : ch_) C.mid.reset();
    }
    midOn_ = on;
    coefValid_ = true;
}

void Engine::processChunk(const float* inL, const float* inR, float* outL, float* outR, int n, bool mono,
                          const Settings& s, const Targets& t) {
    if (snap_) {
        logFc_ = t.logFc;
        gp_ = t.gp;
        logF0_ = t.logF0;
        logCut_ = t.logCut;
        midDb_ = t.midDb;
        boost_ = t.boost;
        drive_ = t.drive;
        if (gateOn(s.gate)) {                  // start closed: hum and hiss must not get through until the first note
            gate_.open = false;                // (which opens it in 0.7 ms)
            gate_.g = gate_.g0 = floor_;
        }
        snap_ = false;
    }
    if (!mono && wasMono_) {                   // L/R were identical so far: R continues from L's state
        ch_[1] = ch_[0];
        gate_.mx[1].copyFrom(gate_.mx[0]);
        gate_.mn[1].copyFrom(gate_.mn[0]);
    }
    wasMono_ = mono;
    const int nch = mono ? 1 : 2;
    // ---- gate key, before any output is written (the buffers may be in-place): half the peak-to-peak of the
    // clean input over one low-string period, max of L/R. Immune to DC and needs no high-pass in the key path,
    // so nothing rings after the note stops.
    if (gateOn(s.gate)) {
        const uint32_t window = (uint32_t)std::max(1L, std::lround(fs_ / t.f0));
        Gate& G = gate_;
        for (int i = 0; i < n; ++i) {
            float k = 0.5f * (G.mx[0].push(inL[i], G.t, window) + G.mn[0].push(-inL[i], G.t, window));
            if (!mono) k = std::max(k, 0.5f * (G.mx[1].push(inR[i], G.t, window) + G.mn[1].push(-inR[i], G.t, window)));
            key_[i] = k;
            ++G.t;
        }
    } else {
        for (int c = 0; c < 2; ++c) { gate_.mx[c].clear(); gate_.mn[c].clear(); }
    }
    // per-sample smoothed gains and tone crossfade for this chunk
    float bArr[kChunk], dArr[kChunk], tArr[kChunk], xArr[kChunk];
    const double bT = t.boost, dT = t.drive;
    if (std::fabs(dT - drive_) > 1e-7 * dT || std::fabs(bT - boost_) > 1e-7 * bT) {
        for (int i = 0; i < n; ++i) {
            boost_ += (bT - boost_) * cGain_;
            drive_ += (dT - drive_) * cGain_;
            bArr[i] = (float)boost_;
            dArr[i] = (float)drive_;
            tArr[i] = (float)driveTrim(drive_);   // the trim follows the smoothed drive
        }
        if (std::fabs(bT - boost_) <= 1e-7 * bT && std::fabs(dT - drive_) <= 1e-7 * dT) { boost_ = bT; drive_ = dT; }
        trimFor_ = -1.0;
    } else {
        if (trimFor_ != dT) { trim_ = (float)driveTrim(dT); trimFor_ = dT; }
        for (int i = 0; i < n; ++i) { bArr[i] = (float)bT; dArr[i] = (float)dT; tArr[i] = trim_; }
    }
    const float toneTarget = brightTarget_ ? 1.f : 0.f;
    const bool toneMoving = tonePos_ != toneTarget;
    if (toneMoving) {
        for (int i = 0; i < n; ++i) {
            if (tonePos_ < toneTarget) tonePos_ = std::min(toneTarget, tonePos_ + toneStep_);
            else if (tonePos_ > toneTarget) tonePos_ = std::max(toneTarget, tonePos_ - toneStep_);
            xArr[i] = tonePos_;
        }
    }
    for (int s0 = 0, m = 0; s0 < n; s0 += m) {
        m = std::min(kSub - subPhase_, n - s0);
        // coefficients: recomputed only while something glides, and only on the running grid of kSub samples, so the
        // glide takes the same time at every block size
        const bool moving = t.logFc != logFc_ || t.gp != gp_ || t.logF0 != logF0_ || t.logCut != logCut_ || t.midDb != midDb_;
        if (!coefValid_ || (moving && subPhase_ == 0)) updateCoefs(t);
        subPhase_ = (subPhase_ + m) % kSub;
        const float G1 = G1_, norm = norm_, gp = gpf_;
        float hot = hot_;
        for (int c = 0; c < nch; ++c) {
            Channel& C = ch_[c];
            const float* in = c == 0 ? inL : inR;
            float* out = c == 0 ? outL : outR;
            for (int i = s0; i < s0 + m; ++i) {
                const float u = (float)C.subHp.tick(in[i]);
                float b4[4];
                C.os.upsample(u, b4);
                const float d = dArr[i], tr = tArr[i], nb = norm * bArr[i];
                for (int k = 0; k < 4; ++k) {
                    const float x = b4[k];
                    const float v = (x - C.hpS) * G1;
                    const float lp = v + C.hpS;
                    C.hpS = lp + v;
                    const float push = C.clip.process((x - lp) * d, tb_, inv_) * tr;
                    b4[k] = (x + gp * push) * nb;
                }
                const float y = C.os.downsample(b4);
                float yd = y - C.dcX + dcR_ * C.dcY;
                C.dcX = y;
                C.dcY = yd;
                hot = std::max(hot, std::fabs(C.clip.xp));
                if (midOn_) yd = (float)(C.mid.tick(yd) * midNorm_);
                if (toneMoving) {
                    const float off = C.lpOff.process(yd);
                    const float on = C.shelfOn.process(C.lpOn.process(yd));
                    out[i] = off + (on - off) * xArr[i];
                } else if (toneTarget > 0.5f) {
                    out[i] = C.shelfOn.process(C.lpOn.process(yd));
                } else {
                    out[i] = C.lpOff.process(yd);
                }
            }
        }
        hot_ = hot;
    }
    if (mono) std::memcpy(outR, outL, sizeof(float) * (size_t)n);

    // ---- gate (linked key, applied to both channels)
    if (!gateOn(s.gate)) {
        gate_.open = true;
        if (gate_.g >= 1.f) return;       // bit-exact pass-through
        for (int i = 0; i < n; ++i) {
            if (gate_.phase < 1.f) gate_.phase = std::min(1.f, gate_.phase + attackInc_);
            else { gate_.g0 = gate_.g; gate_.phase = attackInc_; }
            gate_.g = gate_.g0 + (1.f - gate_.g0) * 0.5f * (1.f - (float)std::cos(kPi * gate_.phase));
            if (gate_.phase >= 1.f) gate_.g = 1.f;
            outL[i] *= gate_.g;
            outR[i] *= gate_.g;
        }
        return;
    }
    const float thrOpen = (float)std::pow(10.0, gateThresholdDb(s.gate) / 20.0);
    const float thrClose = thrOpen * (float)std::pow(10.0, -kGateHystDb / 20.0);
    const double tau = gateReleaseMs(s.gate, t.f0) * 0.001 / 6.907755;
    decay_ = (float)std::exp(-1.0 / (tau * fs_));
    Gate& G = gate_;
    for (int i = 0; i < n; ++i) {
        const float det = key_[i];
        if (!G.open) {
            if (det >= thrOpen) { G.open = true; G.g0 = G.g; G.phase = 0.f; }
        } else if (det < thrClose) {
            G.open = false;
            G.hold = holdN_;
        }
        if (G.open) {
            if (G.phase < 1.f) {
                G.phase = std::min(1.f, G.phase + attackInc_);
                G.g = G.g0 + (1.f - G.g0) * 0.5f * (1.f - (float)std::cos(kPi * G.phase));
            } else {
                G.g = 1.f;
            }
        } else if (G.hold > 0) {
            --G.hold;
        } else {
            G.g = std::max(floor_, G.g * decay_);
        }
        outL[i] *= G.g;
        outR[i] *= G.g;
    }
}

// ------------------------------------------------------------------ display tap
void Engine::tapInput(const float* l, const float* r, int n) {
    float a = now_.lo[0], b = now_.hi[0], c = now_.lo[1], d = now_.hi[1];
    for (int i = 0; i < n; ++i) {
        a = std::min(a, l[i]);
        b = std::max(b, l[i]);
        c = std::min(c, r[i]);
        d = std::max(d, r[i]);
    }
    now_.lo[0] = a; now_.hi[0] = b; now_.lo[1] = c; now_.hi[1] = d;
}

void Engine::tapOutput(const float* l, const float* r, int n) {
    uint32_t pos = tapPos_.load(std::memory_order_relaxed);
    float p = now_.out;
    const float g = 0.5f / (float)tapDiv_;
    for (int i = 0; i < n; ++i) {
        p = std::max(p, std::max(std::fabs(l[i]), std::fabs(r[i])));
        tapAcc_ += l[i] + r[i];
        if (++tapCount_ < tapDiv_) continue;
        tapBuf_[pos++ % kTapSize].store(tapAcc_ * g, std::memory_order_relaxed);
        tapCount_ = 0;
        tapAcc_ = 0.f;
    }
    tapPos_.store(pos, std::memory_order_release);
    now_.out = p;
    sliceCount_ += n;
    if (sliceCount_ < sliceN_) return;
    sliceCount_ -= sliceN_;                // sliceN_ >= kChunk: at most one slice per chunk, exact on average
    const uint32_t k = slicePos_.load(std::memory_order_relaxed);
    const float v[5] = {now_.lo[0], now_.lo[1], now_.hi[0], now_.hi[1], now_.out};
    for (int i = 0; i < 5; ++i) slices_[k % kSlices].v[i].store(v[i], std::memory_order_relaxed);
    slicePos_.store(k + 1, std::memory_order_release);
    now_ = Slice{{1e9f, 1e9f}, {-1e9f, -1e9f}, 0.f};
}

// (what the writer overwrites while the GUI reads is only newer sound: harmless for a picture)
Engine::Slice Engine::slice(uint32_t i) const {
    const AtomicSlice& a = slices_[i % kSlices];
    auto get = [&a](int k) { return a.v[k].load(std::memory_order_relaxed); };
    return Slice{{get(0), get(1)}, {get(2), get(3)}, get(4)};
}

void Engine::tapRead(float* out, int n) const {
    const uint32_t pos = tapPos_.load(std::memory_order_acquire);
    n = std::min(n, kTapSize / 2);
    for (int i = 0; i < n; ++i) {
        const float v = tapBuf_[(pos - (uint32_t)n + (uint32_t)i) % kTapSize].load(std::memory_order_relaxed);
        out[i] = std::fabs(v) < 1e4f ? v : 0.f;                // (false for NaN)
    }
}

// ------------------------------------------------------------------ LEARN
void Engine::record(const float* inL, const float* inR, int n) {
    if (!learnWas_) {
        learnWas_ = true;
        learnLp_.reset();
        learnCount_ = 0;
        learnPos_.store(0, std::memory_order_release);
    }
    uint32_t pos = learnPos_.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) {
        const float v = (float)learnLp_.tick(0.5f * (inL[i] + inR[i]));
        if (++learnCount_ < learnDiv_) continue;
        learnCount_ = 0;
        learnBuf_[pos % kLearnSize].store(v, std::memory_order_relaxed);
        ++pos;
    }
    learnPos_.store(pos, std::memory_order_release);
}

int Engine::learnRead(float* out) const {
    const uint32_t pos = learnPos_.load(std::memory_order_acquire);
    const int n = (int)std::min<uint32_t>(pos, kLearnSize);
    // the writer may overwrite the oldest few samples meanwhile: harmless for a pitch estimate
    for (int i = 0; i < n; ++i) out[i] = learnBuf_[(pos - (uint32_t)n + (uint32_t)i) % kLearnSize].load(std::memory_order_relaxed);
    return n;
}

int detectTuning(const float* x, int n, double fs, double* hz) {
    // YIN (cumulative mean normalised difference) between A0 and F2; needs no fundamental in the signal, which on a
    // bridge pickup is often 20-30 dB below the harmonics
    const int lo = std::max(2, (int)(fs / 90.0)), top = std::max(2, (int)(fs / 400.0)), hi = (int)std::ceil(fs / 26.5);
    const int w = n - hi - 1;
    if (w < hi) return -1;
    double e = 0;
    for (int i = 0; i < n; ++i) e += (double)x[i] * x[i];
    if (!(e / n > 1e-6)) return -1;            // below -60 dBFS: nobody is playing
    double few[512];                           // enough at the recorder's rate: no allocation in the editor
    std::vector<double> many;
    double* d = few;
    if (hi + 2 > 512) { many.resize((size_t)hi + 2); d = many.data(); }
    std::fill(d, d + hi + 2, 1.0);
    double sum = 0;
    for (int k = 1; k <= hi + 1; ++k) {
        double a = 0;
        for (int i = 0; i < w; ++i) { const double q = (double)x[i] - x[i + k]; a += q * q; }
        sum += a;
        d[(size_t)k] = sum > 0 ? a * k / sum : 1.0;
    }
    // d[] at the bottom of the dip around k (parabola: at 6 kHz the period falls between two samples)
    auto depth = [&](int k, double* at) {
        const double a = d[(size_t)k - 1], b = d[(size_t)k], c = d[(size_t)k + 1], den = a - 2 * b + c;
        const double x0 = den > 0 ? 0.5 * (a - c) / den : 0.0;
        if (at) *at = k + x0;
        return b - 0.25 * (a - c) * x0;
    };
    // first dip that is nearly as deep as the deepest one (a later one is a multiple of the period)
    auto isDip = [&](int k) { return d[(size_t)k] <= d[(size_t)k - 1] && d[(size_t)k] <= d[(size_t)k + 1]; };
    double best = 1.0, at = 0;
    for (int k = lo; k <= hi; ++k) if (isDip(k)) best = std::min(best, depth(k, nullptr));
    if (best > 0.25) return -1;
    for (int k = top; k < lo; ++k) if (isDip(k) && depth(k, nullptr) <= best + 0.05) return -1;   // a higher note
    int k = lo;
    while (k <= hi && !(isDip(k) && depth(k, &at) <= best + 0.1)) ++k;
    if (k > hi) return -1;
    const double f = fs / at;
    // A power chord repeats an octave or more below its root: such a "string" would have no harmonics of its own (1, 5, 7,
    // 11, 13), only multiples of 2 and 3. Measured: 3 .. 13 dB below the total for one string, more than 30 for chords.
    double own = 0, all = 0;
    for (int h = 1; h <= 13 && h * f < 0.43 * fs; ++h) {
        const double step = 6.283185307179586 * h * f / fs, win = 6.283185307179586 / n;
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i) {
            const double v = x[i] * (0.5 - 0.5 * std::cos(win * i));
            re += v * std::cos(step * i);
            im += v * std::sin(step * i);
        }
        const double p = re * re + im * im;
        all += p;
        if (h % 2 != 0 && h % 3 != 0) own += p;
    }
    if (own < 0.006 * all) return -1;          // -22 dB
    if (hz) *hz = f;
    const int t = (int)std::lround(12.0 * std::log2(kE2 / f));
    return t >= kNumTunings ? kBelowTunings : t >= 0 ? t : -1;
}

} // namespace scl
