// NEON RACK DSP.
#include "neonrack_dsp.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace neon {

namespace {
constexpr double kPi = 3.14159265358979323846;
inline double onePoleC(double hz, double fs) { return 1.0 - std::exp(-2.0 * kPi * std::min(hz, fs * 0.45) / fs); }
inline double coefN(double ms, double fs, int n) { return 1.0 - std::exp(-(double)n / (ms * 0.001 * fs)); }
// soft limiter for the echo loop: transparent below 0.6, never above 1
inline float lim(float x) {
    const float a = std::fabs(x);
    if (a <= 0.6f) return x;
    const float y = 0.6f + 0.4f * std::tanh((a - 0.6f) / 0.4f);
    return x < 0.f ? -y : y;
}
// Cytomic shelves on the shared SVF (filters.h has lp/hp/bp/bell only)
void lowShelf(dsp::SVF& f, double fc, double q, double db, double fs) {
    const double A = std::pow(10.0, db / 40.0), k = 1.0 / q;
    f.core(dsp::SVF::prewarp(fc, fs) / std::sqrt(A), k);
    f.m0 = 1.0; f.m1 = k * (A - 1.0); f.m2 = A * A - 1.0;
}
void highShelf(dsp::SVF& f, double fc, double q, double db, double fs) {
    const double A = std::pow(10.0, db / 40.0), k = 1.0 / q;
    f.core(dsp::SVF::prewarp(fc, fs) * std::sqrt(A), k);
    f.m0 = A * A; f.m1 = k * (1.0 - A) * A; f.m2 = 1.0 - A * A;
}
// the anti-phase (L-side) copy reads 1.6 ms later than the R copy, so the mono comb notches of the two copies
// fall in different places and fill each other in (matters for the quasi-static shimmer mode)
constexpr double kTap2Ms = 1.6;
// LINE output trim: keeps the RMS of LINE on/off within 1 dB on the DI fixture
constexpr double kLineTrim = 0.9066; // -0.85 dB
inline float pow15(float s) { return s * std::sqrt(std::max(0.f, s)); }
// LINE saturation: x - 0.06 x^2 + 0.04 x^3 up to 0.5, from there a tanh knee with the same value and slope (it used
// to run into a hard clip at +-1)
inline double lineSat(double h) {
    constexpr double k0 = 0.5;
    if (h > k0) {
        constexpr double y0 = k0 - 0.06 * k0 * k0 + 0.04 * k0 * k0 * k0, d0 = 1.0 - 0.12 * k0 + 0.12 * k0 * k0, r = 1.18 - y0;
        return y0 + r * std::tanh((h - k0) * d0 / r);
    }
    if (h < -k0) {
        constexpr double y0 = -k0 - 0.06 * k0 * k0 - 0.04 * k0 * k0 * k0, d0 = 1.0 + 0.12 * k0 + 0.12 * k0 * k0, r = 1.30 + y0;
        return y0 - r * std::tanh((-k0 - h) * d0 / r);
    }
    return h - 0.06 * h * h + 0.04 * h * h * h;
}
// ---- compressor constants
constexpr double kPeakHoldMs = 10.0;  // detector: loudest chunk of the last 10 ms, so the gain does not follow the waveform
constexpr double kRefRiseMs = 30.0;   // glide of the reference to a louder level
constexpr double kRefShare = 0.05;    // the reference = the level reached in the loudest 5 % of the last seconds, and for
constexpr double kRefMinS = 0.070;    // at least this long: a pop is too short to count. At the very start (until
constexpr double kRefLockS = 0.36;    // this much was played) the loudest quarter, free to move both ways
constexpr double kRefOffDb = 2.2;     // peaks of normal playing go a little over that level
constexpr double kRefHoldS = 2.0;     // it holds ...
constexpr double kRefFallDbS = 0.25;  // ... and falls slowly: a soft verse after a loud chorus is not re-normalised
constexpr double kMakeFall = 0.2;     // the makeup follows a falling reference at a fifth of its speed, so that a soft part
constexpr double kMakeCatchDbS = 2.0; // does not creep up; it catches up while something is played at the new level
constexpr double kHistTauS = 3.0;     // makeup = energy-weighted GR of the last few seconds of playing
constexpr double kHistGateDb = 12.0;  // only levels within 12 dB below the reference count (tails, soft parts frozen) ...
constexpr double kHistTopDb = 6.0;    // ... and 6 dB above it (a pop is not playing)
constexpr double kLearnS = 0.6;       // of playing until the measured makeup has replaced the starting guess
constexpr double kCorrTauS = 1.5;     // memory of the attack / release correction (only loud moments count)
inline double makePrior(const Style& st, double sq, double fullGr) { // the guess before anything was measured
    // fitted to where the makeup settles on real playing; at a high SQUASH it stays 1-2 dB below, so no start is too loud
    return (st.atkMs < 6.f ? 0.475 + 0.25 * sq : 0.40 + 0.60 * sq - 0.36 * sq * sq) * fullGr;
}
constexpr double kOverDb = 1.0;       // no peak is squashed harder than one this far above normal peaks
constexpr double kNewS = 0.090;       // a level heard for less than this is a note that still builds up: squash it less
constexpr double kHissDb = 36.0;      // the makeup fades out 36..48 dB under the reference, so pauses do not hiss
constexpr double kCapDb = 3.0;        // onset cap: mix peak <= loudest recent input peak + 3 dB ...
constexpr double kCapAbsDb = -1.2;    // ... and <= -1.2 dBFS after the style trim (the ceiling starts at -1 dBFS)
// ---- REPEATS and BLOOM: what they add at 100 % on top of SPACE
constexpr float kRepGain = 0.75f, kRepFb = 0.66f, kBloomWet = 0.40f;
// their knobs open early: everything inside follows this curve, so the level goes with knob^0.8 and 10 % is audible
inline float opened(float v) { return std::pow(std::max(0.f, v), 8.f / 15.f); }
inline double compD(double sq) { return 6.0 + 18.0 * sq; }   // threshold distance below the reference (dB)
inline double compR(double sq) { return 2.0 + 4.0 * sq; }    // ratio
inline double kneeGr(double over, double slope) {             // 6 dB soft knee
    constexpr double W = 6.0;
    if (over >= W * 0.5) return slope * over;
    if (over > -W * 0.5) return slope * (over + W * 0.5) * (over + W * 0.5) / (2.0 * W);
    return 0.0;
}
inline float smooth(float x) { return x * x * (3.f - 2.f * x); } // fade without corners
inline float sanitize(float x) { return std::isfinite(x) ? std::min(4.f, std::max(-4.f, x)) : 0.f; }
} // namespace

// clang-format off
//  name       atk  relF  relS   rate  sine   base swing bleed wetLP  wetHP  ping   fb    echoLP duck echoMax  RT60 pre  plateLP plateMax hpLo hpHi trim makeK
const Style kStyles[kNumStyles] = {
    {"Cutting", 12,  80,  500,  0.50f, false, 6.0f, 2.4f, 0.00f, 7000, 120, false, 0.15f, 5000, 10, 0.30f, 0.9f,  8,  8000, 0.35f, 40, 180, -0.50f, 1.03f},
    {"Night",    8, 150, 1000,  0.83f, false, 5.0f, 1.9f, 0.35f, 7000, 120, true,  0.32f, 4500,  8, 0.45f, 1.8f, 20,  7000, 0.40f, 38, 160, 0.55f, 0.97f},
    {"Ballad",  15, 200, 1200,  0.50f, false, 6.0f, 2.4f, 0.15f, 6500, 120, false, 0.25f, 5500,  6, 0.35f, 2.4f, 30,  7500, 0.50f, 38, 160, 0.20f, 1.03f},
    {"Split",   10, 120,  800,  0.60f, false, 6.5f, 2.8f, 0.00f, 7000, 100, false, 0.20f, 5000,  8, 0.30f, 1.2f, 12,  8000, 0.35f, 38, 160,  0.35f, 1.03f},
    {"Fusion",   4, 250, 1500,  0.83f, false, 5.0f, 1.6f, 0.25f, 7500, 120, false, 0.35f, 6000, 12, 0.45f, 1.6f, 25,  8000, 0.40f, 38, 150, 1.45f, 0.85f},
    {"Anime",   10, 200, 1000,  9.00f, true,  3.5f, 0.10f,0.50f, 7500, 120, true,  0.30f, 5000,  6, 0.40f, 2.8f, 35,  7000, 0.55f, 38, 160, 0.20f, 1.00f},
    {"Math",    15, 120,  600,  0.60f, false, 5.5f, 1.5f, 0.20f, 8500, 120, false, 0.22f, 7000, 10, 0.35f, 1.4f, 15, 10000, 0.40f, 40, 180, -0.15f, 1.03f},
    {"Bass",     3, 100,  500,  0.50f, false, 6.0f, 1.6f, 0.30f, 6000, 250, false, 0.15f, 4000, 12, 0.25f, 0.8f, 10,  7000, 0.25f, 12,  30,  1.40f, 0.93f},
};
// clang-format on

const float kTimeBeats[kNumTimes] = {0.25f, 1.f / 3.f, 0.5f, 2.f / 3.f, 0.75f, 1.f, 1.5f, 2.f};
const char* const kTimeNames[kNumTimes] = {"1/16", "1/8 T", "1/8", "1/4 T", "1/8 D", "1/4", "1/4 D", "1/2"};

const char* const kModeNames[kNumModes] = {"Style", "Duo", "Trio", "Rotor"};

const char* chorusModeName(int style) {
    const Style& s = kStyles[std::min(std::max(style, 0), kNumStyles - 1)];
    if (s.rateHz > 3.f) return "SHIMMER";
    if (s.bleed <= 0.f) return "SPLIT";
    return "WIDE";
}

// ------------------------------------------------------------------------------------------------ setup
void Rack::prepare(double fs, int /*maxBlock*/) {
    fs_ = fs;
    cSq_ = dsp::coefMs(30, fs);
    cCh_ = dsp::coefMs(18, fs); // twice
    cOut_ = dsp::coefMs(12, fs); // twice
    cLine_ = dsp::coefMs(20, fs);
    cTrim_ = dsp::coefMs(50, fs);
    cDuck_ = dsp::coefMs(30, fs);
    cN30_ = coefN(30, fs, kChunk);
    cN50_ = coefN(50, fs, kChunk);
    cN100_ = coefN(100, fs, kChunk);
    cN500_ = coefN(500, fs, kChunk);
    cN1000_ = coefN(1000, fs, kChunk);
    cDip_ = 1.0 / (0.015 * fs);
    cE20_ = dsp::coefMs(20, fs);
    ringN_ = std::min((int)kRing, std::max(1, (int)std::lround(kPeakHoldMs * 0.001 * fs / kChunk)));
    cUp_ = coefN(kRefRiseMs, fs, kChunk);
    cGateDn_ = coefN(300, fs, kChunk);
    cHist_ = coefN(kHistTauS * 1000.0, fs, kChunk);
    holdChunks_ = (int)(kRefHoldS * fs / kChunk);
    fallPerChunk_ = (float)(kRefFallDbS * kChunk / fs);
    echoStep_ = (float)(1.0 / (0.030 * fs));
    modeStepC_ = (float)(1.0 / (0.015 * fs));
    cCapRel_ = (float)dsp::coefMs(20, fs);
    lnHpC_ = onePoleC(40, fs);
    lnDcC_ = onePoleC(10, fs);
    for (int c = 0; c < 2; ++c) {
        lowShelf(lnShelf_[c], 180, 0.7, -3.0, fs);
        lnPeak_[c].bell(2400, 0.8, 2.5, fs);
        lnLp_[c].lp(6500, 0.5412, fs);
        lnLp2_[c].lp(6500, 1.3066, fs);
    }
    chLine_.prepare((int)(0.020 * fs) + 8);
    chPre_.lp(9000, 0.6, fs);
    for (int c = 0; c < 2; ++c) rotHp_[c].hp(800, 0.5, fs);
    rotLp_.lp(800, 0.5, fs);
    eL_.prepare((int)(1.6 * fs) + 8);
    eR_.prepare((int)(1.6 * fs) + 8);
    xfLen_ = std::max(1, (int)(0.040 * fs));
    eHpC_ = onePoleC(150, fs);
    envA_ = dsp::coefMs(3, fs);
    envR_ = dsp::coefMs(250, fs);
    plate_.prepare(fs);
    histN_ = std::max(1, (int)std::lround(fs / 24000.0));
    guiHistRate.store((float)(fs / histN_), std::memory_order_relaxed);
    for (int i = 0; i < kHist; ++i) { histL[i].store(0.f, std::memory_order_relaxed); histR[i].store(0.f, std::memory_order_relaxed); }
    reset();
    storeTail();
}

void Rack::clearChorus() {
    chLine_.clear();
    chPre_.reset(); chPostA_.reset(); chPostB_.reset(); chPostC_.reset();
    for (int c = 0; c < 2; ++c) { xoLp1_[c].reset(); xoLp2_[c].reset(); xoHp1_[c].reset(); xoHp2_[c].reset(); rotHp_[c].reset(); }
    rotLp_.reset();
    chStale_ = false;
}

void Rack::reset() {
    for (int c = 0; c < 2; ++c) {
        lnShelf_[c].reset(); lnPeak_[c].reset(); lnLp_[c].reset(); lnLp2_[c].reset();
        lnHp_[c] = lnDc_[c] = 0;
        eqHp_[c].reset(); eqLow_[c].reset(); eqPres_[c].reset(); eqAir_[c].reset();
    }
    lref_ = lrefMax_ = mkRef_ = -50.f;
    holdLeft_ = holdMaxLeft_ = 0;
    primed_ = locked_ = false;
    for (float& v : ring_) v = 0.f;
    ringW_ = 0;
    grFast_ = grSlow_ = grDb_ = makeGate_ = 0.f;
    compPk_ = 0.f;
    compE_ = compEo_ = 0.0;
    aMod_ = aAct_ = 0.0;
    makeApplied_ = 0.f;
    gCur_ = 1.f;
    gStep_ = 0.f;
    compBypass_ = true;
    capLin_ = capG_ = 1.f;
    for (int b = 0; b < kBins; ++b) tHist_[b] = eHist_[b] = 0.0;
    tSum_ = corrN_ = 0.0;
    wNow_ = 1.0;
    ctlPos_ = 0;
    clearChorus();
    wetHPLast_ = -1.0; // the filters may have been set for another sample rate
    dipStep_ = 0;
    dip_ = 1.0;
    engageSm_.cur = 0.0;
    lfoPh_ = 0;
    lfoTri_ = 1.0;
    ph1_ = ph2_ = 0;
    rotHz_ = 0.8;
    rotHz2_ = 0.7;
    driftPh_ = drift_ = driftStep_ = 0;
    eL_.clear(); eR_.clear();
    written_ = 0;
    xf_ = 0;
    eLpL_ = eLpR_ = eHpL_ = eHpR_ = 0;
    env_ = 0;
    lrefE_ = -50.0;
    duckPk_ = 0.f;
    modeGain_ = 1.f;
    modeStep_ = 0;
    echoOffSamples_ = 0;
    echoStale_ = false;
    plate_.reset();
    first_ = true;
    style_ = -1;
    glassLast_ = 1e9;
}

void Rack::setGlass(double g, double lo, double hi) {
    const double f = lo * std::pow(hi / lo, (g + 1.0) * 0.5);
    for (int c = 0; c < 2; ++c) {
        eqHp_[c].hp(f, 0.7071, fs_);
        eqLow_[c].bell(320, 0.8, -3.5 * g, fs_);
        eqPres_[c].bell(4200, 1.0, 4.0 * g, fs_);
        highShelf(eqAir_[c], 9000, 0.7, 1.5 * g, fs_);
    }
    glassLast_ = g;
    hpLoLast_ = lo;
    hpHiLast_ = hi;
}

int Rack::computeDelay(const Settings& s, const Transport& t, double& bpm, bool& host, int& halved) const {
    host = t.valid && std::isfinite(t.bpm) && t.bpm >= 20.0 && t.bpm <= 400.0;
    bpm = host ? t.bpm : 120.0;
    double sec = kTimeBeats[std::min(std::max(s.time, 0), kNumTimes - 1)] * 60.0 / bpm;
    halved = 0;
    while (sec > 1.5) { sec *= 0.5; ++halved; }
    while (sec < 0.04) sec *= 2.0;
    return std::max(2, (int)std::lround(sec * fs_));
}

void Rack::storeTail() {
    double sec = (1.2 + 0.2 * bloomSm_.target) * plate_.rt60() + 0.035; // BLOOM's octave loop rings on longer
    if (echoOnTail_) {
        const double fb = std::max(0.05, (double)fbSm_.target);
        const double echo = curT_ / fs_ * std::log(0.001) / std::log(fb) + 0.035;
        sec = std::max(sec, echo) + 0.2 * std::min(sec, echo); // the echoes ring on in the plate
    }
    tail_.store((int)(std::min(30.0, sec) * fs_), std::memory_order_relaxed); // the longest echo (1.5 s) takes 25 s
}

// ------------------------------------------------------------------------------------------------ process
void Rack::process(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s,
                   const Transport& t) {
    // ---- style (targets; smoothers glide)
    const int si = std::min(std::max(s.style, 0), kNumStyles - 1);
    if (si != style_) {
        const Style& st = kStyles[si];
        trimSm_.target = dsp::dbToLin(st.trimDb);
        wetHPSm_.target = st.wetHP;
        echoMaxSm_.target = st.echoMax;
        plateMaxSm_.target = st.plateMax;
        hpLoSm_.target = st.hpLo;
        hpHiSm_.target = st.hpHi;
        eLpC_ = onePoleC(st.echoLP, fs_);
        cAtk_ = coefN(st.atkMs, fs_, kChunk);
        cRelF_ = coefN(st.relFastMs, fs_, kChunk);
        cAtkS_ = coefN(10.0 * st.atkMs, fs_, kChunk);
        cRelS_ = coefN(st.relSlowMs, fs_, kChunk);
        pingTarget_ = st.ping;
        plate_.setParams(st.rt60, st.preMs, st.plateLP);
        if (first_) {
            for (dsp::Smoothed* m : {&trimSm_, &wetHPSm_, &echoMaxSm_, &plateMaxSm_, &hpLoSm_, &hpHiSm_})
                m->snap();
            plate_.snap();
            ping_ = pingTarget_;
        } else if (pingTarget_ != ping_) {
            modeStep_ = -1; // dip the echo return, switch, come back
        }
        style_ = si;
    }
    squashSm_.target = s.squash;
    chW1_.target = std::sqrt(std::max(0.f, s.chorus));
    spaceSm_.target = s.space;
    glassSm_.target = s.glass;
    lineSm_.target = s.line ? 1.0 : 0.0;
    outSm_.target = dsp::dbToLin(s.outDb);
    echoOnTail_ = s.echo;
    const float bloom = opened(s.bloom), repeats = opened(s.repeats);
    bloomSm_.target = bloom;
    repSm_.target = repeats;
    fbSm_.target = kStyles[si].fb + repeats * std::max(0.f, kRepFb - kStyles[si].fb);
    repGain_.target = kRepGain * pow15(repeats);
    bloomGain_.target = kBloomWet * pow15(bloom);
    chStyleNew_ = si;
    chModeNew_ = std::min(std::max(s.mode, 0), kNumModes - 1);
    engageSm_.target = s.chorus > 0.f ? 1.0 : 0.0;
    if (first_) {
        for (dsp::Smoothed* m : {&squashSm_, &chW1_, &spaceSm_, &glassSm_, &lineSm_, &outSm_, &engageSm_, &bloomSm_, &repSm_, &repGain_, &bloomGain_,
                                 &fbSm_}) m->snap();
        chW2_.cur = chW1_.cur;
        outG_ = outSm_.cur;
        setChorusVoice();
        duckSm_.cur = duckSm_.target = 1.0;
        echoGain_ = s.echo ? 1.f : 0.f;
        plate_.setBloom((float)bloomSm_.cur);
        plate_.snap();
        const double sq = squashSm_.cur;
        makeSm_ = (float)makePrior(kStyles[si], sq, compD(sq) * (1.0 - 1.0 / compR(sq)));
    }

    // ---- echo time (host tempo, fallback 120 BPM)
    double bpm = 120.0;
    bool host = false;
    int halved = 0;
    const int T = computeDelay(s, t, bpm, host, halved);
    if (first_ || echoStale_) {
        curT_ = newT_ = T;
        xf_ = 0;
    } else if (xf_ == 0 && std::abs(T - curT_) > 0.005 * curT_) {
        newT_ = T; // a second tap crossfades in over 40 ms (80s digital delays jumped; no tape glide)
        xf_ = 1;
    }
    // ECHO off for over 2 s: stop running the lines; on re-enable they read as silence (O(1) clear)
    if (!s.echo && echoGain_ <= 0.f) {
        echoOffSamples_ += n;
        if (echoOffSamples_ > (long long)(2.0 * fs_)) echoStale_ = true;
    } else {
        echoOffSamples_ = 0;
        if (echoStale_) {
            echoStale_ = false;
            written_ = 0;
            eLpL_ = eLpR_ = eHpL_ = eHpR_ = 0;
            curT_ = newT_ = T;
            xf_ = 0;
        }
    }
    first_ = false;
    storeTail();

    // ---- audio: segments end on the continuous kChunk grid of the stream, so every host block size
    //      (1, ragged, split at automation points) gives the same output
    float pkL = 0.f, pkR = 0.f, pkIn = 0.f;
    wetPk_ = 0.f;
    for (int p = 0; p < n;) {
        if (ctlPos_ == 0) control(s);
        const int m = std::min(kChunk - ctlPos_, n - p);
        for (int i = p; i < p + m; ++i) pkIn = std::max(pkIn, std::max(std::fabs(inL[i]), std::fabs(inR[i]))); // first: may be in place
        segment(inL + p, inR + p, outL + p, outR + p, m, s);
        for (int i = p; i < p + m; ++i) {
            pkL = std::max(pkL, std::fabs(outL[i]));
            pkR = std::max(pkR, std::fabs(outR[i]));
        }
        ctlPos_ += m;
        if (ctlPos_ >= kChunk) ctlPos_ = 0;
        p += m;
    }

    // ---- GUI
    auto storeMax = [](std::atomic<float>& a, float v) {
        if (v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed);
    };
    storeMax(guiGr, grDb_);
    storeMax(guiPeakL, pkL);
    storeMax(guiPeakR, pkR);
    storeMax(guiInPeak, pkIn);
    storeMax(guiWetPeak, wetPk_ * (float)outG_);
    clockMs_ += n * 1000.0 / fs_;
    if (clockMs_ >= 4294967296.0) clockMs_ -= 4294967296.0;
    guiClockMs.store((uint32_t)clockMs_, std::memory_order_relaxed);
    guiDuck.store((float)duckSm_.cur, std::memory_order_relaxed);
    guiEchoMs.store((float)(curT_ * 1000.0 / fs_), std::memory_order_relaxed);
    guiBpm.store((float)bpm, std::memory_order_relaxed);
    guiHostTempo.store(host ? 1 : 0, std::memory_order_relaxed);
    guiPlaying.store(t.valid && t.playing ? 1 : 0, std::memory_order_relaxed);
    guiFb.store((float)fbSm_.cur, std::memory_order_relaxed);
    guiEchoHalved.store(halved, std::memory_order_relaxed);
    guiChorusLfo.store((float)(chMode_ == kModeStyle ? lfoTri_ : std::sin(2.0 * kPi * ph1_)), std::memory_order_relaxed);
    guiEchoLevel.store(s.echo ? (float)echoMaxSm_.cur * pow15((float)spaceSm_.cur) + kRepGain * pow15((float)repSm_.cur) : 0.f, std::memory_order_relaxed);
    const double beatsT = curT_ / fs_ * bpm / 60.0;
    if (t.valid && t.playing && std::isfinite(t.ppq)) {
        const double ppqEnd = t.ppq + n / fs_ * bpm / 60.0;
        guiPpq.store((float)std::fmod(std::max(0.0, ppqEnd), 4.0), std::memory_order_relaxed);
        echoPhase_ = (float)std::fmod(std::max(0.0, ppqEnd) / beatsT, 1.0);
    } else {
        echoPhase_ += (float)(n / (double)curT_);
        echoPhase_ -= std::floor(echoPhase_);
    }
    if (!std::isfinite(echoPhase_)) echoPhase_ = 0.f;
    guiEchoPhase.store(echoPhase_, std::memory_order_relaxed);
}

// ------------------------------------------------------------------------------------------------ control rate
// Compressor: reference, gain computer, program-dependent makeup
void Rack::compressor(const Style& st, const Settings& s) {
    ring_[ringW_] = compPk_;
    if (++ringW_ >= ringN_) ringW_ = 0;
    float held = 0.f;
    for (int k = 0; k < ringN_; ++k) held = std::max(held, ring_[k]);
    const double pdb = 20.0 * std::log10(held + 1e-9);
    // energy into and out of the gain stage (before the onset cap: its loss in the makeup would be a loop that creeps)
    const double e = compE_ / kChunk, eo = compEo_ / kChunk;
    compPk_ = 0.f;
    compE_ = compEo_ = 0.0;
    const double dt = kChunk / fs_;

    // ---- history of the playing levels. It stands still in silence and in parts far below the reference.
    const bool active = pdb > -60.0 && (!locked_ || pdb > lref_ - kHistGateDb);
    if (active) {
        wNow_ /= 1.0 - cHist_;
        if (wNow_ > 1e9) {
            for (int b = 0; b < kBins; ++b) { tHist_[b] /= wNow_; eHist_[b] /= wNow_; }
            tSum_ /= wNow_;
            wNow_ = 1.0;
        }
        const int b = std::min(kBins - 1, std::max(0, (int)((pdb - kBin0) * 2.0)));
        tHist_[b] += wNow_ * dt;
        eHist_[b] += wNow_ * e;
        tSum_ += wNow_ * dt;
    }

    // ---- reference: a high percentile of the levels played lately
    double fresh = 1.0; // share of kNewS that this level has been heard for
    if (tSum_ > 0.0) {
        const double heard = tSum_ / wNow_, need = wNow_ * std::min(0.25 * heard, std::max(kRefMinS, kRefShare * heard));
        double acc = 0.0, q = kBin0;
        for (int b = kBins - 1; b >= 0; --b) {
            if (acc + tHist_[b] >= need) { q = kBin0 + 0.5 * (b + 1) - 0.5 * (need - acc) / tHist_[b]; break; }
            acc += tHist_[b];
        }
        q = std::max(q, -50.0);
        if (!primed_) {
            primed_ = true;
            lref_ = lrefMax_ = mkRef_ = (float)q;
            holdLeft_ = holdMaxLeft_ = holdChunks_;
        } else if (!locked_) {
            lref_ += (float)((q - lref_) * cUp_);
            locked_ = heard >= kRefLockS;
        } else if (q > lref_ && pdb > lref_) {
            lref_ += (float)((q - lref_) * cUp_);
            holdLeft_ = holdChunks_;
        } else if (pdb > lref_ - 1.0) holdLeft_ = holdChunks_;
        else if (holdLeft_ > 0) --holdLeft_;
        else if (pdb > lref_ - 40.0) lref_ -= fallPerChunk_;
        // loudest recent peak (instant up, half a second of hold): the onset cap reference
        if (pdb >= lrefMax_) { lrefMax_ = (float)pdb; holdMaxLeft_ = holdChunks_ / 4; }
        else if (holdMaxLeft_ > 0) --holdMaxLeft_;
        else if (lrefMax_ > lref_ + 4.f) lrefMax_ = std::max(lref_ + 4.f, lrefMax_ - 80.f * fallPerChunk_);
        else if (pdb > lref_ - 40.0 && lrefMax_ > lref_) lrefMax_ -= fallPerChunk_;
        lref_ = std::max(lref_, -50.f);
        lrefMax_ = std::max(lrefMax_, lref_);
        mkRef_ -= pdb > lref_ - 3.0 ? (float)(kMakeCatchDbS * dt) : pdb > lref_ - 40.0 ? (float)kMakeFall * fallPerChunk_ : 0.f;
        mkRef_ = locked_ ? std::max(mkRef_, lref_) : lref_;
        double above = 0.0;
        const double enough = kNewS * wNow_;
        for (int b = kBins - 1, b1 = std::max(0, (int)((pdb - 6.0 - kBin0) * 2.0)); b >= b1 && above < enough; --b) above += tHist_[b];
        fresh = std::min(1.0, above / enough);
    }

    // ---- gain computer
    squashSm_.next(cN30_);
    const double sq = squashSm_.cur;
    const double D = compD(sq), slope = 1.0 - 1.0 / compR(sq);
    const double ref = lref_ + kRefOffDb;
    const double gr = primed_ ? std::min(kneeGr(pdb - (ref - D), slope), kneeGr(D + kOverDb, slope)) * (0.1 + 0.9 * fresh) : 0.0;
    grFast_ += (float)((gr - grFast_) * (gr > grFast_ ? cAtk_ : cRelF_));
    grSlow_ += (float)((gr - grSlow_) * (gr > grSlow_ ? cAtkS_ : cRelS_));
    const double G = std::max((double)grFast_, 0.6 * grSlow_);

    // ---- makeup: energy-weighted average GR of the recent playing, read off the current curve, so a SQUASH move is
    // answered at once. Soft passages, tails and pops do not move it.
    if (std::fabs(sq - tabSq_) > 1e-4) {
        for (int k = 0; k <= kTab; ++k) grTab_[k] = std::pow(10.0, -kneeGr(-kHistGateDb + 0.5 * k - kRefOffDb + D, slope) / 10.0);
        tabSq_ = sq;
    }
    auto tab = [&](double rel) { // rel = level above lref_, dB
        const double x = (rel + kHistGateDb) * 2.0;
        const int k = std::min(kTab - 1, std::max(0, (int)x));
        return grTab_[k] + (x - k) * (grTab_[k + 1] - grTab_[k]);
    };
    const double rel = pdb - lref_;
    if (active && locked_ && fresh >= 1.0 && !compBypass_ && rel < kHistTopDb && e > 1e-12) {
        // learned correction: the histogram model ignores attack / release (tails held down by the slow release,
        // transients passing before the attack); compare it with the energy that really came out
        const double c = std::max(dt / kCorrTauS, 1.0 / (corrN_ + 0.1 / dt)), k = std::pow(10.0, -lref_ / 10.0);
        corrN_ += 1.0;
        aMod_ += c * (k * e * tab(rel) - aMod_); // relative to the reference, so a loud moment has no extra say
        aAct_ += c * (k * eo * std::pow(10.0, -makeApplied_ / 10.0) - aAct_);
    }
    double num = 0.0, den = 0.0, sec = 0.0;
    const int b0 = std::max(0, (int)std::ceil((mkRef_ - kHistGateDb - kBin0) * 2.0 - 0.5));
    for (int b = b0; b < kBins; ++b) {
        const double r = kBin0 + 0.5 * (b + 0.5) - mkRef_;
        if (r >= kHistTopDb) break;
        if (eHist_[b] <= 0.0) continue;
        num += eHist_[b] * tab(r);
        den += eHist_[b];
        sec += tHist_[b];
    }
    const double prior = makePrior(st, sq, D * slope);
    const double corr = aMod_ > 1e-20 && aAct_ > 1e-20 ? std::min(6.0, std::max(-6.0, 10.0 * std::log10(aMod_ / aAct_))) : 0.0;
    const double meas = den > 1e-20 * wNow_ ? st.makeK * (-10.0 * std::log10(num / den + 1e-30) + corr) : prior;
    sec /= wNow_;
    const double conf = rel < kHistTopDb ? std::min(1.0, sec / kLearnS) : 0.0;
    const double mk = std::min(D * slope, std::max(0.0, conf * meas + (1.0 - conf) * prior));
    makeSm_ += (float)((mk - makeSm_) * cN50_);
    // no makeup for what is only hiss between the notes
    const double gateT = primed_ ? std::min(1.0, std::max(0.0, (rel + kHissDb + 12.0) / 12.0)) : 0.0;
    makeGate_ = (float)std::max(gateT, makeGate_ + (gateT - makeGate_) * cGateDn_);

    const double w = std::min(1.0, sq * 20.0);
    grDb_ = (float)(G * w);
    compBypass_ = s.squash <= 0.f && sq < 1e-5;
    if (compBypass_) {
        gCur_ = 1.f;
        gStep_ = 0.f;
        capG_ = 1.f;
    } else {
        makeApplied_ = (float)(w * makeSm_ * makeGate_);
        const float gNew = (float)std::pow(10.0, (makeApplied_ - w * G) / 20.0);
        gStep_ = (gNew - gCur_) / (float)kChunk;
        capLin_ = (float)std::pow(10.0, std::min((double)lrefMax_ + kCapDb, kCapAbsDb - st.trimDb) / 20.0);
    }
}

// The running chorus voice: filters and LFO of the style, or the start values of the other modes. Called while the wet
// signal is silent (cold start, bypassed, bottom of the dip).
void Rack::setChorusVoice() {
    chStyle_ = chStyleNew_;
    chMode_ = chModeNew_;
    const Style& st = kStyles[chStyle_];
    for (dsp::SVF* f : {&chPostA_, &chPostB_, &chPostC_}) f->lp(st.wetLP, 0.6, fs_);
    lfoInc_ = st.rateHz / fs_;
    lfoTriC_ = onePoleC(6.0 * st.rateHz, fs_);
    if (chMode_ != kModeStyle) modeLfo(true);
}

// Next straight-line pieces for the delays (ms) and gains of DUO, TRIO and ROTOR
void Rack::modeLfo(bool jump) {
    double t[7] = {};
    const double c = chW2_.cur * chW2_.cur, dt = kChunk / fs_, tau = 2.0 * kPi;
    auto wrap = [](double& p) { if (p >= 1.0) p -= 1.0; };
    if (chMode_ == kModeDuo) { // two slow copies in opposite motion
        ph1_ += 0.40 * dt; wrap(ph1_);
        const double s = std::sin(tau * ph1_), tri = s * (1.18 - 0.18 * s * s); // between sine and triangle: even pitch
        const double sw = 0.6 + 0.9 * c;
        t[0] = 5.6 + sw * tri;
        t[1] = 6.9 - sw * tri;
    } else if (chMode_ == kModeTrio) { // three copies a third of a turn apart, a slow and a fast sweep
        ph1_ += 0.55 * dt; wrap(ph1_);
        ph2_ += 6.1 * dt; wrap(ph2_);
        const double sw = 0.7 + 1.1 * c, fast = 0.04 + 0.07 * c;
        for (int k = 0; k < 3; ++k) t[k] = 5.5 + 1.3 * k + sw * std::sin(tau * (ph1_ + k / 3.0)) + fast * std::sin(tau * (ph2_ + k / 3.0));
    } else if (chMode_ == kModeRotor) { // horn and drum turning against each other; CHORUS runs them up from slow to fast
        double x = std::min(1.0, std::max(0.0, (c - 0.35) / 0.3));
        x = x * x * (3.0 - 2.0 * x);
        rotHz_ += (0.8 + 5.9 * x - rotHz_) * (jump ? 1.0 : cN500_);
        rotHz2_ += (0.7 + 5.1 * x - rotHz2_) * (jump ? 1.0 : cN1000_);
        ph1_ += rotHz_ * dt; wrap(ph1_);
        ph2_ += rotHz2_ * dt; wrap(ph2_);
        // delays as short as the sweep allows: the wet copy has to stay in phase with the dry lows and mids
        const double am = 0.25 + 0.30 * c, aL = tau * ph1_, aR = aL + 1.9, d = -tau * ph2_;
        t[0] = 0.5 + 0.26 * std::sin(aL);
        t[1] = 0.5 + 0.26 * std::sin(aL + 1.0); // closer together than the levels: the mono sum keeps its top
        t[2] = 0.45 + 0.10 * std::sin(d);
        t[3] = 1.0 + am * std::cos(aL);
        t[4] = 1.0 + am * std::cos(aR);
        t[5] = 1.0 + 0.75 * am * std::cos(d);
        t[6] = 1.0 + 0.75 * am * std::cos(d + 2.4);
    }
    for (int k = 0; k < 7; ++k) {
        if (jump) mv_[k] = t[k];
        mvStep_[k] = (t[k] - mv_[k]) / kChunk;
    }
}

// Runs once every kChunk samples of the stream; detectors read the previous kChunk samples (causal).
void Rack::control(const Settings& s) {
    const Style& st = kStyles[style_];

    // ---- 2. compressor
    compressor(st, s);

    // ---- 3. GLASS EQ coefficients (only while something moves)
    glassSm_.next(cN30_);
    hpLoSm_.next(cN100_);
    hpHiSm_.next(cN100_);
    if (std::fabs(glassSm_.cur - glassLast_) > 1e-4 || std::fabs(hpLoSm_.cur - hpLoLast_) > 0.05 ||
        std::fabs(hpHiSm_.cur - hpHiLast_) > 0.05)
        setGlass(glassSm_.cur, hpLoSm_.cur, hpHiSm_.cur);

    // ---- 4. chorus
    wetHPSm_.next(cN100_);
    if (std::fabs(wetHPSm_.cur - wetHPLast_) > 0.1) {
        for (int c = 0; c < 2; ++c) {
            xoLp1_[c].lp(wetHPSm_.cur, 0.7071, fs_);
            xoLp2_[c].lp(wetHPSm_.cur, 0.7071, fs_);
            xoHp1_[c].hp(wetHPSm_.cur, 0.7071, fs_);
            xoHp2_[c].hp(wetHPSm_.cur, 0.7071, fs_);
        }
        wetHPLast_ = wetHPSm_.cur;
    }
    if (chMode_ != kModeStyle && !chStale_) modeLfo(false);

    // ---- 5. ducking reference (instant up, 2 dB/s down, frozen in silence) and target
    {
        const double pdb = 20.0 * std::log10(duckPk_ + 1e-9);
        duckPk_ = 0.f;
        if (pdb > lrefE_) lrefE_ = pdb;
        else if (pdb > lrefE_ - 40.0) lrefE_ -= 2.0 * kChunk / fs_;
        lrefE_ = std::max(lrefE_, -50.0);
        const double envDb = 20.0 * std::log10(env_ + 1e-9);
        const double amt = std::min(1.0, std::max(0.0, (envDb - (lrefE_ - 20.0)) / 14.0));
        const double duckDb = st.duckDb * (1.0 - 0.5 * repSm_.cur); // REPEATS wants to be heard
        duckSm_.target = 1.0 - (1.0 - std::pow(10.0, -duckDb / 20.0)) * amt;
    }
    fbSm_.next(cN50_);
    echoMaxSm_.next(cN50_);
    plateMaxSm_.next(cN50_);

    // ---- 6. BLOOM and REPEATS (exactly 0 when off: nothing extra runs)
    for (dsp::Smoothed* m : {&bloomSm_, &repSm_}) {
        m->next(cN50_);
        if (m->target == 0.0 && m->cur < 1e-4) m->cur = 0.0;
    }
    plate_.setBloom((float)bloomSm_.cur);
    if (repSm_.cur > 0.0 || drift_ != 0.0) {
        driftPh_ += 0.31 * kChunk / fs_;
        if (driftPh_ >= 1.0) driftPh_ -= 1.0;
        const double d = 0.00025 * fs_ * std::min(1.0, 2.0 * repSm_.cur) * std::sin(2.0 * kPi * driftPh_);
        driftStep_ = (d - drift_) / kChunk;
        if (repSm_.cur == 0.0 && std::fabs(drift_) < 1e-3) drift_ = driftStep_ = 0.0;
    }
}

// ------------------------------------------------------------------------------------------------ audio
void Rack::segment(const float* inL, const float* inR, float* outL, float* outR, int n, const Settings& s) {
    float xL[kChunk], xR[kChunk], dryL[kChunk], dryR[kChunk];
    // non-finite input becomes silence and the input is clamped to +-4 (+12 dBFS): nothing upstream can poison the state
    for (int i = 0; i < n; ++i) {
        dryL[i] = xL[i] = sanitize(inL[i]);
        dryR[i] = xR[i] = sanitize(inR[i]);
    }

    // ---- 1. LINE voicing (crossfaded 20 ms)
    if (s.line || lineSm_.cur > 1e-6) {
        if (!lineRunning_) {
            for (int c = 0; c < 2; ++c) { lnShelf_[c].reset(); lnPeak_[c].reset(); lnLp_[c].reset(); lnLp2_[c].reset(); lnHp_[c] = lnDc_[c] = 0; }
            lineRunning_ = true;
        }
        for (int i = 0; i < n; ++i) {
            const double lm = lineSm_.next(cLine_);
            float* xs[2] = {xL, xR};
            for (int c = 0; c < 2; ++c) {
                const double x = xs[c][i];
                lnHp_[c] += lnHpC_ * (x - lnHp_[c]);
                const double h = lnPeak_[c].tick(lnShelf_[c].tick(x - lnHp_[c]));
                double y = lineSat(h);
                lnDc_[c] += lnDcC_ * (y - lnDc_[c]);
                y = lnLp2_[c].tick(lnLp_[c].tick(y - lnDc_[c])) * kLineTrim;
                xs[c][i] = (float)(x + lm * (y - x));
            }
        }
    } else {
        lineRunning_ = false;
        lineSm_.cur = 0.0;
    }

    // ---- 2. compressor: detector accumulation, per-sample gain ramp
    {
        float pk = compPk_;
        double e = compE_;
        for (int i = 0; i < n; ++i) {
            pk = std::max(pk, std::max(std::fabs(xL[i]), std::fabs(xR[i])));
            e += 0.5 * ((double)xL[i] * xL[i] + (double)xR[i] * xR[i]);
        }
        compPk_ = pk;
        compE_ = e;
        if (!compBypass_) {
            double eo = compEo_;
            for (int i = 0; i < n; ++i) {
                gCur_ += gStep_;
                xL[i] *= gCur_;
                xR[i] *= gCur_;
                eo += 0.5 * ((double)xL[i] * xL[i] + (double)xR[i] * xR[i]);
            }
            compEo_ = eo;
        }
    }

    // ---- 3. GLASS EQ
    for (int i = 0; i < n; ++i) {
        xL[i] = (float)eqAir_[0].tick(eqPres_[0].tick(eqLow_[0].tick(eqHp_[0].tick(xL[i]))));
        xR[i] = (float)eqAir_[1].tick(eqPres_[1].tick(eqLow_[1].tick(eqHp_[1].tick(xR[i]))));
    }

    // ---- 4. chorus: everything happens above an LR4 crossover, the lows stay dry and in phase
    float yL[kChunk], yR[kChunk];
    if (engageSm_.target == 0.0 && engageSm_.cur < 1e-6 && !testWetOnly) {
        engageSm_.cur = 0.0; // bypassed: the stage passes the signal untouched
        chW1_.cur = chW2_.cur = chW1_.target;
        chStale_ = true;
        for (int i = 0; i < n; ++i) { yL[i] = xL[i]; yR[i] = xR[i]; }
    } else {
        if (chStale_) { // switched on again: no old audio from the line
            clearChorus();
            dipStep_ = 1; // the voice comes in from the bottom of its dip
            dip_ = 0.0;
            setChorusVoice();
        } else if ((chStyleNew_ != chStyle_ || chModeNew_ != chMode_) && dipStep_ >= 0) dipStep_ = -1;
        const double msToS = fs_ * 0.001;
        auto soften = [](double v) { v = v > 2.0 ? 2.0 : v < -2.0 ? -2.0 : v; return v - 0.08 * v * v * v; };
        auto line = [&](dsp::SVF& f, double ms) { return f.tick(soften(chLine_.readHermite((float)(ms * msToS)))); };
        for (int i = 0; i < n; ++i) {
            const double wk = chW2_.cur += (chW1_.next(cCh_) - chW2_.cur) * cCh_;
            double w = wk;
            if (dipStep_ != 0) {
                dip_ += dipStep_ * cDip_;
                if (dip_ <= 0.0) { dip_ = 0.0; dipStep_ = 1; setChorusVoice(); }
                else if (dip_ >= 1.0) { dip_ = 1.0; dipStep_ = 0; }
                w *= dip_ * dip_ * (3.0 - 2.0 * dip_);
            }
            const double c = w * w; // wet share of the power
            const double e = engageSm_.next(cE20_);
            const double loL = xoLp2_[0].tick(xoLp1_[0].tick(xL[i])), hiL = xoHp2_[0].tick(xoHp1_[0].tick(xL[i]));
            const double loR = xoLp2_[1].tick(xoLp1_[1].tick(xR[i])), hiR = xoHp2_[1].tick(xoHp1_[1].tick(xR[i]));
            chLine_.push((float)chPre_.tick(0.5 * (hiL + hiR)));
            double l, r;
            if (chMode_ == kModeStyle) {
                // dry L / chorused R (JC-style split), rounded-triangle or sine LFO
                const Style& cs = kStyles[chStyle_];
                lfoPh_ += lfoInc_;
                if (lfoPh_ >= 1.0) lfoPh_ -= 1.0;
                const double tri = 4.0 * std::fabs(lfoPh_ - 0.5) - 1.0;
                lfoTri_ += lfoTriC_ * (tri - lfoTri_);
                const double sweep = cs.swingMs * (0.4 + 0.6 * wk * wk) * (cs.sine ? std::sin(2.0 * kPi * lfoPh_) : lfoTri_);
                const double v = line(chPostA_, cs.baseMs + sweep), v2 = line(chPostB_, cs.baseMs + kTap2Ms - sweep);
                if (testWetOnly) {
                    yR[i] = (float)v;
                    yL[i] = (float)v2;
                    continue;
                }
                // equal-power dry/wet on the R high band (dry and wet are uncorrelated on average), and the L
                // bleed normalised to constant power, so CHORUS does not change the loudness
                const double bw = cs.bleed * w;
                r = loR + std::sqrt(std::max(0.0, 1.0 - c)) * hiR + w * v;
                l = loL + (hiL + bw * v2) / std::sqrt(1.0 + bw * bw);
            } else {
                for (int k = 0; k < 7; ++k) mv_[k] += mvStep_[k];
                const double lo = 1.0 + 0.15 * c; // the copies do not add up with the dry lows at the crossover: a touch more low end
                if (chMode_ == kModeDuo) {
                    // each side gets one copy and some of the other one inverted: wide, and little left in mono
                    const double a = line(chPostA_, mv_[0]), b = line(chPostB_, mv_[1]), nrm = 1.0 / std::sqrt(1.0 + 1.25 * c);
                    l = lo * loL + (hiL + w * (a - 0.5 * b)) * nrm;
                    r = lo * loR + (hiR + w * (b - 0.5 * a)) * nrm;
                } else if (chMode_ == kModeTrio) {
                    const double a = line(chPostA_, mv_[0]), b = 0.6 * line(chPostB_, mv_[1]), d = line(chPostC_, mv_[2]);
                    const double dry = 1.0 - 0.45 * c, nrm = 1.0 / std::sqrt(dry * dry + 1.36 * c);
                    l = lo * loL + (dry * hiL + w * (a + b)) * nrm;
                    r = lo * loR + (dry * hiR + w * (d + b)) * nrm;
                } else {
                    // horn (above 800 Hz) heard by two microphones, drum below; 2nd-order crossover, horn inverted
                    const double hL = rotHp_[0].tick(line(chPostA_, mv_[0])), hR = rotHp_[1].tick(line(chPostB_, mv_[1]));
                    const double dr = rotLp_.tick(line(chPostC_, mv_[2])), q = dip_ * dip_ * (3.0 - 2.0 * dip_);
                    // no dry sound at any CHORUS setting, as in the real thing: blended, the two cancel around 600 Hz
                    // (-10 dB). CHORUS turns it deeper and faster; only a change of voice passes through dry
                    const double dry = 1.0 - q, wr = q * (2.0 - q); // both arrive without a corner
                    l = loL + dry * hiL + wr * (dr * mv_[5] - 1.2 * hL * mv_[3]);
                    r = loR + dry * hiR + wr * (dr * mv_[6] - 1.2 * hR * mv_[4]);
                }
            }
            yR[i] = (float)(xR[i] + e * (r - xR[i]));
            yL[i] = (float)(xL[i] + e * (l - xL[i]));
        }
    }

    // ---- 5. echo (synced, ducked) + 6. plate, 7. output
    {
        const float fb = (float)fbSm_.cur;
        const bool runEcho = !echoStale_ && !testMuteEcho;
        const long long cap = (long long)eL_.mask;
        float dpk = duckPk_;
        for (int i = 0; i < n; ++i) {
            const float eIn = 0.5f * (yL[i] + yR[i]);
            const double a = std::fabs(eIn);
            dpk = std::max(dpk, (float)a);
            env_ += (a > env_ ? envA_ : envR_) * (a - env_);
            const double duck = duckSm_.next(cDuck_);
            if (s.echo) echoGain_ = std::min(1.f, echoGain_ + echoStep_);
            else echoGain_ = std::max(0.f, echoGain_ - echoStep_);
            const double eOn = echoGain_;
            const double sp = spaceSm_.next(cSq_);
            const float sp15 = pow15((float)sp);
            const double repG = repGain_.next(cSq_);
            const float bloomG = (float)bloomGain_.next(cSq_);
            float eoL = 0.f, eoR = 0.f;
            if (runEcho) {
                if (modeStep_ < 0) {
                    modeGain_ -= modeStepC_;
                    if (modeGain_ <= 0.f) {
                        modeGain_ = 0.f;
                        ping_ = pingTarget_;
                        modeStep_ = 1;
                        if (ping_) eLpR_ = eHpR_ = 0.0; // stood still while the echo was centred
                    }
                } else if (modeStep_ > 0) {
                    modeGain_ += modeStepC_;
                    if (modeGain_ >= 1.f) { modeGain_ = 1.f; modeStep_ = 0; }
                }
                const float k = xf_ ? smooth((float)xf_ / (float)xfLen_) : 0.f;
                const bool moving = drift_ != 0.0 || driftStep_ != 0.0;
                if (moving) drift_ += driftStep_;
                const int dInt = (int)std::floor(drift_);
                const float dFrac = (float)(drift_ - dInt);
                auto tap = [&](const DBuf& d, int T) {
                    if (moving) return T + dInt + 3 <= written_ ? d.readHermite(T + dInt, dFrac) : 0.f;
                    return T <= written_ ? d.read(T) : 0.f;
                };
                auto rd = [&](const DBuf& d) {
                    const float v0 = tap(d, curT_);
                    return xf_ ? v0 + k * (tap(d, newT_) - v0) : v0;
                };
                // the feedback dips as well: the paths change over, and a step written into the loop would come back
                const float dip = smooth(modeGain_), fbk = fb * dip;
                float rL, rR;
                if (!ping_) {
                    const float y = rd(eL_);
                    eLpL_ += eLpC_ * (y - eLpL_);
                    eHpL_ += eHpC_ * (eLpL_ - eHpL_);
                    rL = rR = (float)(eLpL_ - eHpL_);
                    eL_.push(eIn + fbk * lim(rL));
                    eR_.push(0.f);
                } else {
                    const float yl = rd(eL_), yr = rd(eR_);
                    eLpL_ += eLpC_ * (yl - eLpL_);
                    eHpL_ += eHpC_ * (eLpL_ - eHpL_);
                    eLpR_ += eLpC_ * (yr - eLpR_);
                    eHpR_ += eHpC_ * (eLpR_ - eHpR_);
                    rL = (float)(eLpL_ - eHpL_);
                    rR = (float)(eLpR_ - eHpR_);
                    eL_.push(eIn + fbk * lim(rR));
                    eR_.push(fbk * lim(rL));
                }
                if (written_ < cap) ++written_;
                if (xf_ && ++xf_ > xfLen_) { curT_ = newT_; xf_ = 0; }
                const float gE = (float)((echoMaxSm_.cur * sp15 + repG) * eOn * duck) * dip;
                eoL = rL * gE;
                eoR = rR * gE;
            } else if (modeStep_ != 0) {
                ping_ = pingTarget_;
                modeStep_ = 0;
                modeGain_ = 1.f;
            }
            float pL = 0.f, pR = 0.f;
            if (!testMutePlate) {
                plate_.process(0.5f * (yL[i] + yR[i] + eoL + eoR), pL, pR);
                const float gP = (float)plateMaxSm_.cur * sp15 + bloomG;
                pL *= gP;
                pR *= gP;
                wetPk_ = std::max(wetPk_, std::max(std::fabs(pL), std::fabs(pR)));
            }
            float sL = yL[i] + eoL + pL, sR = yR[i] + eoR + pR;
            // onset cap: while the compressor is on, the mix peak stays within kCapDb of the loudest recent input
            // peak (minus a positive style trim). It catches the few ms before the attack has grabbed a pick, so
            // makeup never pushes a transient into the safety ceiling.
            if (!compBypass_) {
                const float a = std::max(std::fabs(sL), std::fabs(sR));
                capG_ += cCapRel_ * (1.f - capG_);
                if (a * capG_ > capLin_) capG_ = capLin_ / a;
                capCount_ += capG_ < 0.989f; // more than 0.1 dB
                sL *= capG_;
                sR *= capG_;
            }
            const double g = trimSm_.next(cTrim_) * (outG_ += (outSm_.next(cOut_) - outG_) * cOut_);
            float oL = (float)(sL * g), oR = (float)(sR * g);
            // safety ceiling: identity below -1 dBFS, soft above, never over 0.98
            auto ceil = [](float x) {
                const float a2 = std::fabs(x);
                if (a2 <= 0.891f) return x;
                const float y = 0.891f + 0.089f * std::tanh((a2 - 0.891f) / 0.089f);
                return x < 0 ? -y : y;
            };
            outL[i] = ceil(oL);
            outR[i] = ceil(oR);
            if (++histDec_ >= histN_) {
                histDec_ = 0;
                const int w = histW.load(std::memory_order_relaxed);
                histL[w].store(outL[i], std::memory_order_relaxed);
                histR[w].store(outR[i], std::memory_order_relaxed);
                histW.store((w + 1) & (kHist - 1), std::memory_order_relaxed);
            }
        }
        duckPk_ = dpk;
    }

    // ---- NaN / Inf guard (internal blow-up only; the input is sanitised above): reset, pass the clean dry
    bool ok = true;
    for (int i = 0; i < n; ++i) ok = ok && std::isfinite(outL[i]) && std::isfinite(outR[i]);
    ok = ok && std::isfinite(grFast_) && std::isfinite(env_);
    if (!ok) {
        const int st = style_;
        const int pos = ctlPos_;
        reset();
        style_ = st;
        first_ = false;
        ctlPos_ = pos;
        for (int i = 0; i < n; ++i) { outL[i] = std::min(0.98f, std::max(-0.98f, dryL[i])); outR[i] = std::min(0.98f, std::max(-0.98f, dryR[i])); }
    }
}

} // namespace neon
