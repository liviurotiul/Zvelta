// Patina DSP.
#include "patina_dsp.h"
#include <algorithm>
#include <cstring>

namespace pat {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr float kOn = 0.0005f;   // Mix target below this = "off"
constexpr double kAmountTau = 0.015;

// Ceiling: soft knee from -4 dBFS to a -1 dBFS ceiling at w = 1. It comes down over the first quarter of MIX, starting as
// a plain 0 dBFS safety (knee from -0.45 dBFS): a setting of 1 % must not squash a loud master, but the phase of the
// filters raises its peaks by about 1 dB, and those must not leave the plugin above full scale.
// room: how far the device's ceiling sits below -1 dBFS (linear, see ceilingRoom); the knee starts at the same level.
inline float ceilingClip(float x, float w, float room) {
    const float T = 0.95f - 0.319f * w;
    const float ax = std::fabs(x);
    if (ax <= T) return x;
    const float R = 0.05f + (0.21f - room) * w; // ceiling - T
    const float y = T + R * synth::fastTanh((ax - T) / R);
    return x < 0 ? -y : y;
}
inline float ceilingRoom(const Device& d) { return d.ceilDb > 0.f ? 0.891f * (1.f - std::pow(10.f, -d.ceilDb / 20.f)) : 0.f; }
inline float ceilingDepth(float a) { return std::min(1.f, 4.f * a); }   // w
inline float ceilingBlend(float a) { return std::min(1.f, 100.f * a); } // between exactly clean and 1 % the safety fades in

inline float dbGain(float db) { return synth::fastExp2(db * 0.16609640474f); }

// Calibrated level match, measured per device row on a set of music at 6 input loudnesses (tests: `tune`).
//   comp / hf: average gain reduction of the compressor / the > 3 kHz compressor, dB per unit of slope
//   rest:      loudness difference that remains with those make-ups, dB at MIX 1
constexpr int kSeedLevels = 6;
constexpr float kSeedLo = -36.f, kSeedStep = 6.f; // LUFS (LevelTracker)
struct Seed { float comp[kSeedLevels], hf[kSeedLevels], rest[kSeedLevels]; };
#ifndef PATINA_TUNE
const
#endif
Seed kSeeds[kNumRows] = {
#include "patina_seeds.inc"
};
inline float seedAt(const float* t, float db) {
    const float x = std::clamp((db - kSeedLo) / kSeedStep, 0.f, (float)(kSeedLevels - 1) - 0.001f);
    const int i = (int)x;
    return t[i] + (t[i + 1] - t[i]) * (x - (float)i);
}

// BS.1770 K-weighting, analog approximation (shelf +4 dB around 1.7 kHz, RLB high-pass 38 Hz)
inline double kWeight2(double f) {
    const double A = std::pow(10.0, 4.0 / 40.0), u = f / 1681.0, q = 0.7071;
    // RBJ high shelf (analog): H = A (A s^2 + sqrt(A)/Q s + 1) / (s^2 + sqrt(A)/Q s + A)
    const double nr = 1.0 - A * u * u, ni = std::sqrt(A) / q * u;
    const double dr = A - u * u, di = std::sqrt(A) / q * u;
    const double shelf = A * A * (nr * nr + ni * ni) / (dr * dr + di * di);
    const double v = f / 38.0, hp = (v * v * v * v) / ((1 - v * v) * (1 - v * v) + (v / 0.5) * (v / 0.5));
    return shelf * hp;
}
inline float lufsOf(double e) { return (float)(-0.691 + 10.0 * std::log10(e + 1e-30)); }
} // namespace

#ifdef PATINA_TUNE
float* patinaSeed(int row, int what) { return what == 0 ? kSeeds[row].comp : what == 1 ? kSeeds[row].hf : kSeeds[row].rest; }
#endif

// ------------------------------------------------------------------ input level
void LevelTracker::prepare(double fs) {
    fs_ = fs;
    winLen_ = std::max(16, (int)(0.050 * fs / 16.0 + 0.5) * 16);
    for (int c = 0; c < 2; ++c) { k1_[c].highShelf(1681.0, 0.7071, 4.0, fs); k2_[c].hp(38.0, 0.5, fs); }
    reset();
}

void LevelTracker::reset() {
    for (int c = 0; c < 2; ++c) { k1_[c].reset(); k2_[c].reset(); }
    acc_ = winAcc_ = fastE_ = 0.0;
    winFill_ = seen_ = run_ = ringN_ = ringAt_ = 0;
    valid_ = settled_ = rising_ = part_ = false;
    slow_ = hold_ = level_ = kDefaultDb;
    fast_ = -120.f;
    noiseDb_ = 0.f;
}

// The transport starts. In silence that is a full reset; while something sounds the level glides to its new value.
bool LevelTracker::restart() {
    const bool silent = lufsOf(fastE_) < kGateDb;
    const float keep = level_, keepNoise = noiseDb_;
    reset();
    if (!silent) { level_ = keep; noiseDb_ = keepNoise; }
    return silent;
}

void LevelTracker::step(int m) {
    constexpr float kCrest = 6.f;       // the first note of a part is about this much louder than the part
    constexpr float kStep = 5.f;        // dB above the level so far: a new part
    const float dt = (float)(m / fs_);
    fastE_ += (acc_ / m - fastE_) * (1.0 - std::exp(-dt / 0.006));
    winAcc_ += acc_;
    acc_ = 0.0;
    winFill_ += m;
    const float inst = lufsOf(fastE_);
    // Far above everything in the last seconds it is a louder part: nearly the whole peak counts. (A chord struck again after
    // the last one has died away is not: that the device squashes its attack is the sound of it.)
    const float over = valid_ ? std::clamp(inst - hold_ - 10.f, 0.f, 5.f) : 0.f;
    fast_ = std::max(inst - kCrest + over, fast_ - 60.f * dt);
    if (winFill_ >= winLen_) {
        const float w = (float)(winAcc_ / winFill_);
        winAcc_ = 0.0;
        winFill_ = 0;
        rising_ = false;
        run_ = lufsOf(w) > kGateDb ? std::min(run_ + 1, 1000) : 0; // windows since the last pause
        if (run_ > 0) { // pauses do not count: the level holds
            ring_[ringAt_] = w;
            ringAt_ = (ringAt_ + 1) % kWins;
            ringN_ = std::min(ringN_ + 1, (int)kWins);
            seen_ = std::min(seen_ + 1, 1000);
            float v[kWins];
            std::copy(ring_, ring_ + ringN_, v);
            const int drop = ringN_ * kDrop / kWins;
            std::partial_sort(v, v + drop, v + ringN_, [](float a, float b) { return a > b; });
            double sum = 0.0;
            for (int k = drop; k < ringN_; ++k) sum += v[k];
            const float mean = std::min(0.f, lufsOf(sum / (ringN_ - drop))); // (an accident far above full scale counts as 0)
            // A new part. Its first 100 ms hold the fast level up until the slow one follows, and if it was only a hit that
            // is over at once. The slow level jumps when 250 of the last 400 ms are well above it (without the loudest 150 ms).
            const int nr = std::min(ringN_, (int)kRecent);
            for (int k = 1; k <= nr; ++k) v[k - 1] = ring_[(ringAt_ + kWins - k) % kWins];
            const float last = nr > 1 ? lufsOf(0.5 * ((double)v[0] + v[1])) : mean;
            rising_ = seen_ >= 8 && run_ >= 2 && last - hold_ > kStep + 2.f; // (the beats of a steady riff reach 6 dB)
            if (rising_) fast_ = std::max(fast_, last + 1.f);
            float now = mean;
            if (nr > kRecentDrop) {
                std::sort(v, v + nr);
                double recent = 0.0;
                for (int k = 0; k < nr - kRecentDrop; ++k) recent += v[k];
                now = std::min(0.f, lufsOf(recent / (nr - kRecentDrop)));
            }
            settled_ = std::fabs(mean - slow_) < 4.f && now - slow_ < kStep;
            if (!valid_ || seen_ < 8) slow_ = hold_ = mean;
            else if (now - slow_ > kStep) {
                slow_ += 0.7f * (now - 1.f - slow_);
                if (now - hold_ > kStep) part_ = !part_;
            }
            else if (mean > slow_) slow_ += 0.25f * (mean - slow_);
            else slow_ = std::max(mean, slow_ - 4.f * 0.05f);
            hold_ = std::max(slow_, hold_ - 1.2f * 0.05f);
            valid_ = true;
        }
    }
    float target = kDefaultDb;
    if (valid_) target = std::max(slow_, fast_);
    else if (inst > kGateDb) target = inst - 3.f; // the very first note after a start
    level_ += (std::min(target, 0.f) - level_) * (1.f - std::exp(-dt / 0.004f));
    // Beds sit at their table level for a -14 LUFS input and follow the music slowly (-15..+3 dB), so the hiss of
    // an intro does not duck when the guitar comes in. Downward much slower: a breakdown keeps the hiss of its song.
    if (valid_) {
        const float t = std::clamp(slow_ + 1.f + 14.f, -15.f, 3.f);
        const float tau = t < noiseDb_ && seen_ >= 100 ? 30.f : 2.5f; // (100 windows = the first 5 s of sound)
        noiseDb_ += (t - noiseDb_) * (1.f - std::exp(-dt / tau));
    }
}

// ------------------------------------------------------------------ Unit
Unit::Unit() { loadDevice(0); }

void Unit::prepare(double fs, const Tables* tables, Cal* cals) {
    fs_ = fs;
    tab_ = tables;
    cals_ = cals;
    for (auto& d : dl_) { d.prepare((int)(0.045 * fs) + 16); d.clear(); }
    slap_.prepare((int)(0.2 * fs) + 16);
    room_.prepare((float)fs);
    room_.setMix(1.0f);
    cA16_ = (float)(1.0 - std::exp(-(double)kSub / (kAmountTau * fs)));
    gateStep_ = (float)(1.0 / (0.05 * fs));
    spliceLen_ = std::max(1, (int)(0.020 * fs));
    winLen_ = std::max(64, (int)(0.050 * fs));
    winSkip_ = 0;
    humInc_ = 60.0 / fs;
    grainLp_.bp(1200.0, 0.35, fs);
    slapLp_.setHz(2600.0, fs);
    leakHp_.hp(1200.0, 0.7071, fs);
    leakLp_.lp(3000.0, 0.7071, fs);
    for (int c = 0; c < 2; ++c) { kOut1_[c].highShelf(1681.0, 0.7071, 4.0, fs); kOut2_[c].hp(38.0, 0.5, fs); }
    loadDevice(0);
    reset();
}

void Unit::buildTables(double fs, Tables& t) {
    fs_ = fs;
    tab_ = nullptr;
    const auto isHiss = [](const Device& d) { return d.hiss != HissNone; };
    // ---- noise bed normalisations (unit RMS for white uniform noise through each recipe)
    synth::Rng r(12345);
    const int N = (int)fs; // 1 s
    for (int i = 0; i < kNumRows; ++i) {
        t.hissNorm[i] = 1.f;
        if (!isHiss(row(i))) continue;
        if (i >= kNumDevices && row(i).lp == row(i - kNumDevices).lp && row(i).hp == row(i - kNumDevices).hp) {
            t.hissNorm[i] = t.hissNorm[i - kNumDevices]; // the voicings share this bed
            continue;
        }
        loadDevice(i);
        Svf h = hissHp_[0], l = hissLp_[0], l2 = hissLp2_[0];
        h.reset(); l.reset(); l2.reset();
        double s = 0;
        for (int k = 0; k < N; ++k) {
            const float y = l2.tick(l.tick(h.tick(r.bipolar())));
            if (k > N / 10) s += (double)y * y;
        }
        t.hissNorm[i] = (float)(1.0 / std::sqrt(s / (N - N / 10) + 1e-20));
    }
    {
        Svf lp; lp.lp(30.0, 0.7071, fs);
        double s = 0;
        for (int k = 0; k < 4 * N; ++k) { const float y = lp.tick(r.bipolar()); if (k > N) s += (double)y * y; }
        t.rumbleNorm = (float)(1.0 / std::sqrt(s / (3 * N)));
    }
    {
        Svf a, b; a.hp(1000.0, 0.7071, fs); b.lp(3000.0, 0.7071, fs);
        double s = 0;
        for (int k = 0; k < N; ++k) { const float y = b.tick(a.tick(r.bipolar())); if (k > N / 10) s += (double)y * y; }
        // envelope: value noise squared; E[env^2] measured over many segments
        double e2 = 0;
        const int M = 200000;
        for (int k = 0; k < M; ++k) {
            const float u = r.uniform(), v = r.uniform(), w = 0.5f - 0.5f * std::cos((float)kPi * r.uniform());
            const double env = (u + (v - u) * w) * (u + (v - u) * w);
            e2 += env * env;
        }
        t.staticNorm = (float)(1.0 / std::sqrt(s / (N - N / 10) * (e2 / M)));
    }
    {
        Svf lp; lp.lp(1000.0, 0.7071, fs);
        float pk = 0.f;
        for (int k = 0; k < 2000; ++k) pk = std::max(pk, std::fabs(lp.tick(k == 0 ? 1.f : 0.f)));
        t.popNorm = 1.f / pk;
    }
    // ---- loudness of the EQ on a pink spectrum, K-weighted
    const int NF = 240;
    double w[NF], fq[NF], den = 0;
    int nf = 0;
    for (; nf < NF; ++nf) {
        fq[nf] = 20.0 * std::pow(1000.0, (nf + 0.5) / NF);
        if (fq[nf] > 0.47 * fs_) break;
        w[nf] = kWeight2(fq[nf]);
        den += w[nf];
    }
    for (int d = 0; d < kNumRows; ++d) {
        for (int j = 0; j <= 32; ++j) {
            const double a = j / 32.0;
            const EqAt e = eqAt(row(d), a, fs_);
            double num = 0;
            for (int i = 0; i < nf; ++i) num += w[i] * std::pow(10.0, bandDb(row(d), e, fq[i]) / 10.0);
            t.eqComp[d][j] = (float)(-10.0 * std::log10(num / den));
        }
    }
}

double Unit::eqCompDb(int d, double a) const {
    d = std::clamp(d, 0, kNumRows - 1);
    const double x = std::clamp(a, 0.0, 1.0) * 32.0;
    const int i = std::min(31, (int)x);
    const double f = x - i;
    return tab_ ? tab_->eqComp[d][i] + (tab_->eqComp[d][i + 1] - tab_->eqComp[d][i]) * f : 0.0;
}

void Unit::reset() {
    state_ = Bypass;
    g_ = 0.f;
    a_ = 0.f;
    aCoef_ = -1.f;
    fresh_ = true;
    for (auto& d : dl_) d.clear();
    slap_.clear();
    room_.reset();
    wasPlaying_ = false;
    gate_ = 1.f;
    pumpPhase_ = 0.0;
    pumpXf_ = 0;
    modSplice_ = 0;
    incoming_ = snapA_ = gateInit_ = false;
    biasDb_ = 0.f;
    nOff0_ = nOff1_ = 1.f;
    reseed(0x51A7u + (uint32_t)(dev_ % kNumDevices));
    resetStates(false);
}

void Unit::startWarm() {
    reset();
    fresh_ = false;   // no instant start: Bypass -> Warmup (unheard) -> Active
    incoming_ = true;
    snapA_ = true;
    gateInit_ = true;
}

// Everything that is interpolated over a sub-block continues from the value it has now.
void Unit::rebase(int pos) {
    if (pos <= 0) return;
    const float t = (float)pos / (float)kSub;
    auto now = [t](float& x0, float& x1) { x1 = x0 + (x1 - x0) * t; x0 = x1; };
    now(trim0_, trim1_); now(res0_, res1_); now(ceil0_, ceil1_); now(clip0_, clip1_); now(noise0_, noise1_); now(nOff0_, nOff1_);
    now(fadeG0_, fadeG1_); now(az0_, az1_); now(M0_, M1_);
    now(comp_.mk0, comp_.mk1); now(hf_.mk0, hf_.mk1);
    for (int c = 0; c < 2; ++c) { now(dropG0_[c], dropG1_[c]); now(dropF0_[c], dropF1_[c]); }
}

// live = the chain is audible: keep every gain continuous (value noises go on from where they are, a running
// dropout ramps out) and crossfade the tape read position from the old offset to the new one (spliceLen_).
void Unit::reseed(uint32_t seed, bool live) {
    if (live && transport_) {
        frozenOff_ = s_ * M1_;
        modSplice_ = spliceLen_;
    }
    const float fade0 = fadeN_.value(), stat0 = staticEnv_.value();
    rng_.setSeed(seed * 2654435761u + 1u);
    rngN_[0].setSeed(seed * 2246822519u + 7u);
    rngN_[1].setSeed(seed * 3266489917u + 13u);
    driftN_.reset(rng_, false);
    jitN_.reset(rng_, false);
    fadeN_.reset(rng_, true);
    staticEnv_.reset(rng_, true);
    if (live) { fadeN_.from = fade0; staticEnv_.from = stat0; }
    synth::Rng more; // for what v1.1 added, so that the sequences of the v1.0 devices stay what they were
    more.setSeed(seed * 1597334677u + 29u);
    for (ValueNoise* v : {&wowRateN_, &scrapeN_, &whistleN_}) v->reset(more, false);
    for (ValueNoise* v : {&notchN_, &notchF_, &sideN_}) v->reset(more, true);
    whPh_ = 0.0;
    wowPh_ = 0.0;
    flPh_ = 0.0;
    humPh_ = 0.0;
    scheduleEvents();
    if (live) {
        for (auto& dr : drop_) {
            if (dr.t < 0) continue;
            if (dr.delay > 0) { dr = Drop{}; continue; } // not started yet
            const int down = (int)(0.005 * fs_), up = (int)(0.015 * fs_);
            const int t = dr.t, L = dr.len;
            const float env = t < down ? (float)t / down : t < L - up ? 1.f : (float)(L - t) / up;
            dr.out = true;
            dr.outFrom = env;
            dr.t = 0;
            dr.len = std::max(1, (int)(env * up));
        }
    } else {
        for (auto& dr : drop_) dr = Drop{};
    }
    M0_ = M1_ = modValue();
}

void Unit::scheduleEvents() {
    const Device& d = row(dev_);
    auto expo = [&](double rate) { return rate > 0 ? -std::log(std::max(1e-6f, rng_.uniform())) * fs_ / rate : 1e30; };
    nextCrackle_ = expo(d.crackleRate * (1.0 - d.revPart));
    nextPop_ = expo(d.popRate);
    nextStatic_ = expo(d.staticDb != 0 ? 4.0 : 0.0);
    // the scratches of this record: angles and strengths, the same every turn
    revN_ = 0;
    if (d.revPart > 0 && d.wow.hz > 0) {
        revN_ = std::min((int)kRevClicks, std::max(1, (int)(d.crackleRate * d.revPart / d.wow.hz + 0.5)));
        revInc_ = d.crackleRate * d.revPart / revN_ / fs_; // the rate of the table, at (close to) one turn per cycle
        for (int k = 0; k < revN_; ++k) {
            revAng_[k] = ((float)k + 0.15f + 0.7f * rng_.uniform()) / (float)revN_;
            revAmp_[k] = std::exp(0.5f * 1.7320508f * (rng_.uniform() + rng_.uniform() + rng_.uniform() + rng_.uniform() - 2.f));
        }
        revPh_ = rng_.uniform();
        revAt_ = 0;
        while (revAt_ < revN_ && revAng_[revAt_] < (float)revPh_) ++revAt_;
    }
}

float Unit::modValue() const {
    const float drift = driftN_.value();
    const float jit = jitN_.value();
    const float wj = row(dev_).wowJit;
    const double fl = std::sin(flPh_) * (1.0 + 0.3 * jit) / 1.3;
    if (wj <= 0.f) return (float)(Dw_ * std::sin(wowPh_) + Dd_ * drift + Df_ * fl);
    // v1.1: the flutter is half capstan, half random scrape, so it does not ring like a vibrato
    return (float)(Dw_ * std::sin(wowPh_) + Dd_ * drift + Df_ * ((1.0 - 0.5 * wj) * fl + 0.5 * wj * scrapeN_.value()));
}

void Unit::loadDevice(int di) {
    dev_ = std::clamp(di, 0, kNumRows - 1);
    const Device& d = row(dev_);
    const double fs = fs_;
    // transport depths: D = dev / (2 pi f), in samples
    auto D = [&](const ModSpec& m) { return m.pct > 0 && m.hz > 0 ? m.pct * 0.01 / (2.0 * kPi * m.hz) * fs : 0.0; };
    Dw_ = D(d.wow);
    Dd_ = D(d.drift);
    Df_ = D(d.flutter);
    Dc_ = Dw_ + Dd_ + Df_;
    transport_ = Dc_ > 0 || d.azUs > 0;
    wowInc_ = 2.0 * kPi * d.wow.hz / fs;
    flInc_ = 2.0 * kPi * d.flutter.hz / fs;
    driftN_.setRate(d.drift.hz > 0 ? 0.5 / d.drift.hz : 1.0, 1.0 / fs);
    jitN_.setRate(0.25, 1.0 / fs);
    fadeN_.setRate(d.fadeHz > 0 ? 0.5 / d.fadeHz : 1.0, 1.0 / fs);
    staticEnv_.setRate(0.5 / 0.3, 1.0 / fs);
    // slew: MIX movement may bend pitch by at most 1 %: |ds/dt| * Dc / fs <= 0.01
    slewPerSample_ = Dc_ > 0 ? (float)(0.01 * fs / Dc_ / fs) : 1.f;
    width_ = d.mono > 0 || d.bassMono > 0;
    if (d.bassMono > 0) bm_.lp(d.bassMono, 0.7071, fs);
    // compressors
    auto setComp = [&](Comp& c, const CompSpec& s) {
        c.on = s.ratio > 0;
        c.thr = s.thr;
        c.att = (float)(1.0 - std::exp(-1.0 / (std::max(0.1f, s.attMs) * 0.001 * fs)));
        c.rel = (float)(1.0 - std::exp(-1.0 / (std::max(1.f, s.relMs) * 0.001 * fs)));
    };
    setComp(comp_, d.comp);
    setComp(hf_, d.hfComp);
    for (auto& h : hfLo_) h.setHz(3000.0, fs);
    // saturation pre/de-emphasis (exact inverse shelves)
    for (int c = 0; c < 2; ++c) {
        emph_[c].highShelf(3000.0, 0.7, d.emph, fs);
        deemph_[c].highShelf(3000.0, 0.7, -d.emph, fs);
        dc_[c].setHz(5.0, fs);
        dropLp_[c].setHz(2000.0, fs);
    }
    // digital
    tickLen_ = d.rate > 0 ? std::max(1.0, fs / d.rate) : 0.0;
    ceilRoom_ = ceilingRoom(d);
    gridLen_ = d.rate > 0 && d.clockHz > 0 ? d.clockHz / d.rate : 0.0;
    levels_ = d.bits > 0 ? std::exp2((float)(d.bits - 1)) - (d.mulaw ? 1.f : 0.f) : 1.f;
    // v1.1 colour
    wowRateN_.setRate(3.0, 1.0 / fs);
    scrapeN_.setRate(1.0 / (2.2 * std::max(1.f, d.flutter.hz)), 1.0 / fs);
    notchN_.setRate(6.0, 1.0 / fs);
    notchF_.setRate(9.0, 1.0 / fs);
    whistleN_.setRate(4.0, 1.0 / fs);
    sideN_.setRate(3.5, 1.0 / fs);
    grain_ = d.grainDb != 0 ? std::pow(10.f, d.grainDb / 20.f) * 5.2f * std::sqrt((float)(fs / 48000.0)) : 0.f; // band-passed noise -> unit RMS
    slapG_ = d.slapDb != 0 ? std::pow(10.f, d.slapDb / 20.f) : 0.f;
    for (int c = 0; c < 2; ++c) slapN_[c] = std::max(1, (int)(d.slapMs[c] * 0.001 * fs));
    if (d.roomDb != 0) { // (allocation-free, the reverb is silent and reset at this point)
        const bool hall = d.hallSec > 0;
        room_.setType(hall ? synth::Reverb::Hall : synth::Reverb::Plate);
        room_.setSize(hall ? 0.85f : 0.25f);
        room_.setDecay(hall ? d.hallSec : 0.5f);
        room_.setPreDelay(d.hallPre);
        room_.setDamping(hall ? 0.6f : 0.85f);
        room_.setDiffusion(0.8f);
        room_.setWidth(hall ? 0.9f : 0.4f);
        room_.setModulation(hall ? 0.35f : 0.2f);
    }
    // noise beds
    const double Fmax = std::min(22000.0, 0.45 * fs);
    for (int c = 0; c < 2; ++c) {
        switch (d.hiss) {
        case HissTape:
            hissHp_[c].hp(500.0, 0.5, fs);
            hissLp_[c].lp(std::min(1.3 * (d.lp > 0 ? d.lp : 16000.0), 16000.0), 0.7071, fs);
            hissLp2_[c].set(0, 0, 1, 0, 0); // identity
            break;
        case HissFlat:
            hissHp_[c].hp(d.hp > 0 ? d.hp : 20.0, 0.7071, fs);
            hissLp_[c].lp(d.lp > 0 ? std::min((double)d.lp, Fmax) : Fmax, 0.7071, fs);
            hissLp2_[c].lp(d.lp > 0 ? std::min((double)d.lp, Fmax) : Fmax, 0.7071, fs);
            break;
        case HissSurface:
            hissHp_[c].hp(1000.0, 0.7071, fs);
            hissLp_[c].lp(6000.0, 0.7071, fs);
            hissLp2_[c].set(0, 0, 1, 0, 0);
            break;
        default:
            hissHp_[c].set(0, 0, 1, 0, 0);
            hissLp_[c].set(0, 0, 1, 0, 0);
            hissLp2_[c].set(0, 0, 1, 0, 0);
            break;
        }
        rumble_[c].lp(30.0, 0.7071, fs);
        pop_[c].lp(1000.0, 0.7071, fs);
    }
    statBp1_.hp(1000.0, 0.7071, fs);
    statBp2_.lp(3000.0, 0.7071, fs);
    auto lin = [](float db) { return db != 0 ? std::pow(10.f, db / 20.f) : 0.f; };
    const Tables one{};
    const Tables& tb = tab_ ? *tab_ : one;
    hissG_ = lin(d.hissDb) * tb.hissNorm[dev_];
    rumbleG_ = lin(d.rumbleDb) * tb.rumbleNorm;
    humG_ = lin(d.humDb) * (float)(1.0 / std::sqrt((1.0 + 0.25 + 0.126 + 0.04) / 2.0));
    staticG_ = lin(d.staticDb) * tb.staticNorm;
    whG_ = lin(d.whistleDb);
    crackleAmp_ = lin(d.crackleDb);
    popAmp_ = lin(d.popDb) * tb.popNorm;
    staticCrackleAmp_ = lin(d.staticDb != 0 ? d.staticDb + 6.f : 0.f);
    hasNoise_ = d.hiss != HissNone || d.crackleRate > 0 || d.popRate > 0 || d.rumbleDb != 0 || d.humDb != 0 || d.staticDb != 0 || d.whistleDb != 0;
    monoNoise_ = d.mono >= 0.9f;
    scheduleEvents();
    aCoef_ = -1.f;
    gui.device.store(dev_ % kNumDevices, std::memory_order_relaxed);
}

// prime: the input level is known, so the compressors start at their average gain reduction instead of letting the first
// 50 ms through at full make-up
void Unit::resetStates(bool prime) {
    for (int c = 0; c < 2; ++c) {
        for (auto& f : eq_[c]) f.reset();
        for (auto& f : post_[c]) f.reset();
        emph_[c].reset(); deemph_[c].reset();
        os_[c].reset();
        dc_[c].reset();
        hfLo_[c].reset();
        dropLp_[c].reset();
        hissHp_[c].reset(); hissLp_[c].reset(); hissLp2_[c].reset();
        rumble_[c].reset();
        pop_[c].reset();
        drop_[c] = Drop{};
        dropG0_[c] = dropG1_[c] = 1.f;
        dropF0_[c] = dropF1_[c] = 0.f;
    }
    bm_.reset();
    statBp1_.reset(); statBp2_.reset();
    comp_.env = hf_.env = 0.f;
    for (int c = 0; c < 2; ++c) {
        kOut1_[c].reset(); kOut2_[c].reset();
        for (auto& f : body_[c]) f.reset();
        notch_[c].reset();
        hold_[c].reset();
    }
    grainLp_.reset();
    leakHp_.reset(); leakLp_.reset();
    slapLp_.reset();
    slap_.clear();
    eInBlk_ = eOutBlk_ = 0.0;
    winFill_ = 0;
    skipLen_ = row(dev_).hallSec > 0 ? 10 : row(dev_).roomDb != 0 ? 6 : 2; // the filters and the room have to fill up first
    winSkip_ = skipLen_;
    gainWinSum_ = 0.0;
    fadeDbNow_ = 0.f;
    sideG_ = 1.f;
    ceil0_ = ceil1_ = ceilingDepth(a_);
    clip0_ = clip1_ = ceilingBlend(a_);
    tick_ = gridAt_ = 0.0;
    for (auto& r : crk_) r = Resonator{};
    room_.reset();
    s_ = sOld_ = aT_ < kOn ? 0.f : aT_;
    splice_ = 0;
    aCoef_ = -1.f;
    updateCoefs(a_);
    trim0_ = trim1_ = trimGain(a_);
    noise0_ = noise1_ = hasNoise_ ? a_ * a_ : 0.f;
    fadeG0_ = fadeG1_ = 1.f;
    M0_ = M1_ = modValue();
    az0_ = az1_ = (float)(a_ * row(dev_).azUs * 1e-6 * fs_);
    primed_ = prime;
    snapLevel_ = true;
}

float Unit::trimGain(float a) const {
    const double db = eqCompDb(dev_, a);
    return (float)std::pow(10.0, db / 20.0);
}

void Unit::updateCoefs(float a) {
    if (aCoef_ >= 0.f && std::fabs(a - aCoef_) < 1e-4f) return;
    aCoef_ = a;
    const Device& d = row(dev_);
    const double fs = fs_;
    const EqAt e = eqAt(d, a, fs);
    int n = 0;
    if (e.hp > 0) {
        if (d.hpOrd >= 4) { eq_[0][n++].hp(e.hp, 0.5412, fs); eq_[0][n++].hp(e.hp, 1.3066, fs); }
        else eq_[0][n++].hp(e.hp, 0.7071, fs);
    }
    if (e.lp > 0) {
        if (d.lpOrd >= 4) { eq_[0][n++].lp(e.lp, 0.5412, fs); eq_[0][n++].lp(e.lp, 1.3066, fs); }
        else eq_[0][n++].lp(e.lp, 0.7071, fs);
    }
    if (d.p1.db != 0) eq_[0][n++].bell(d.p1.f, d.p1.q, e.p1db, fs);
    if (d.p2.db != 0) eq_[0][n++].bell(d.p2.f, d.p2.q, e.p2db, fs);
    eqN_ = n;
    for (int k = 0; k < n; ++k) eq_[1][k].copyCoefs(eq_[0][k]);
    int m = 0;
    if (e.post > 0) {
        if (d.postOrd >= 4) { post_[0][m++].lp(e.post, 0.5412, fs); post_[0][m++].lp(e.post, 1.3066, fs); }
        else post_[0][m++].lp(e.post, 0.7071, fs);
    }
    postN_ = m;
    for (int k = 0; k < m; ++k) post_[1][k].copyCoefs(post_[0][k]);
    side_ = 1.f - a * d.mono;
    bmAmt_ = d.bassMono > 0 ? a : 0.f;
    satG_ = std::pow(10.f, a * d.drive / 20.f);
    satA_ = a;
    auto slope = [&](const CompSpec& s) { const float r = 1.f + a * (s.ratio - 1.f); return 1.f / r - 1.f; };
    comp_.slope = slope(d.comp);
    hf_.slope = slope(d.hfComp);
    roomG_ = d.roomDb != 0 ? a * std::pow(10.f, d.roomDb / 20.f) : 0.f;
    leakG_ = d.leakDb != 0 ? a * std::pow(10.f, d.leakDb / 20.f) : 0.f;
    int nb = 0;
    for (const Bell& b : d.body)
        if (b.db != 0 && b.f < 0.4 * fs) { body_[0][nb].bell(b.f, b.q, a * b.db, fs); body_[1][nb].copyCoefs(body_[0][nb]); ++nb; }
    bodyN_ = nb;
}

// A measurement made at one MIX is used at another: downward it shrinks with MIX. Upward it says little (the difference
// does not grow in proportion), so it is never scaled up and the new measurement takes over soon.
double Unit::calDb(const Cal& c) const { return 10.0 * std::log10(c.in / c.out) * std::min(1.f, a_ / c.a); }
float Unit::calTrust(const Cal& c) const {
    const float q = a_ > c.a ? c.a / a_ : 1.f;
    return q * q * q * q;
}

// The level match: make-up of the compressors and trim for the input loudness from the calibration table, plus what the
// measurement of this device on this material adds (biasDb_). Both forget the past within seconds.
void Unit::levelMatch(float level, float slow, uint8_t flags) {
    const Device& d = row(dev_);
    const Seed& sd = kSeeds[dev_];
    comp_.mk0 = comp_.mk1;
    hf_.mk0 = hf_.mk1;
    if (comp_.on) { comp_.mkDb = std::min(24.f, -comp_.slope * seedAt(sd.comp, level)); comp_.mk1 = dbGain(comp_.mkDb); }
    if (hf_.on) { hf_.mkDb = std::min(24.f, -hf_.slope * seedAt(sd.hf, level)); hf_.mk1 = dbGain(hf_.mkDb); }

    // the device's own offset, on purpose: the trim, and the middle of the AM fade
    const float offset = a_ * (d.trim + 0.5f * d.fadeDb);

    // Measured part: K-weighted energy in against out over the last seconds, without the gains it leads to, the offset
    // and the AM fade. Only windows within 10 dB of the present level count.
    Cal& c = cals_[dev_];
    // A new part is often other material (a riff after a clean intro), so half of the old measurement counts at most and the
    // new one takes over soon; during its first hits, which may still be a single one, the same without forgetting anything.
    if ((flags & LevelTracker::Parts) != part_) { part_ = flags & LevelTracker::Parts; c.n = std::min(c.n, 6); }
    if (winFill_ >= winLen_) {
        const double msIn = eInBlk_ / winFill_, msOut = eOutBlk_ / winFill_;
        const float eDb = lufsOf(msIn);
        if (!(flags & LevelTracker::Settled) || (flags & LevelTracker::Rising))
            winSkip_ = std::max(winSkip_, skipLen_ - 1); // a new part: wait until the room rings with the new level
        else if (winSkip_ > 0) --winSkip_;
        else if (slow > LevelTracker::kUnknown && a_ > 0.02f && msOut > 1e-30 && eDb > LevelTracker::kGateDb && std::fabs(eDb - slow) < 10.f) {
            const double raw = msOut * std::pow(10.0, -0.1 * (gainWinSum_ / winFill_ + offset));
            if (c.n == 0) c.in = c.out = 0.0;
            else if (std::fabs(a_ - c.a) > 0.01f) { // MIX has moved
                c.out = c.in * std::pow(10.0, -0.1 * calDb(c));
                c.n = (int)((float)c.n * calTrust(c));
            }
            c.a = a_;
            ++c.n;
            const double k = 1.0 / std::min(c.n, 100); // plain mean, from 5 s on a 5 s memory
            c.in += k * (msIn - c.in);
            c.out += k * (raw - c.out);
            c.n = std::min(c.n, 100);
        }
        eInBlk_ = eOutBlk_ = 0.0;
        gainWinSum_ = 0.0;
        winFill_ = 0;
    }
    float target = 0.f;
    if (c.n > 0) { const float n = (float)c.n * calTrust(c); target = (float)calDb(c) * n / (n + 6.f); }
    if (flags & LevelTracker::Rising) target *= std::min(1.f, 0.5f * ((float)c.n + 6.f) / (float)std::max(c.n, 1));
    target = std::clamp(target, -7.f, 7.f);
    const float mx = (c.n < 20 ? 40.f : 12.f) * (float)kSub / (float)fs_; // dB per sub-block, so it never clicks
    biasDb_ = snapLevel_ ? target : biasDb_ + std::clamp(target - biasDb_, -mx, mx);
    res0_ = res1_;
    res1_ = dbGain(a_ * seedAt(sd.rest, level) + offset + biasDb_);
    if (snapLevel_) {
        snapLevel_ = false;
        comp_.mk0 = comp_.mk1; hf_.mk0 = hf_.mk1; res0_ = res1_;
        if (primed_) { comp_.env = -comp_.mkDb; hf_.env = -hf_.mkDb; }
    }
    gainWinSum_ += (double)biasDb_ * kSub;
    winFill_ += kSub;
}

// per sub-block control: level, modulation, dropouts, fade, gains (targets at the end of the sub-block)
void Unit::control(const Block& b, int k) {
    constexpr int m = kSub;
    const Device& d = row(dev_);
    updateCoefs(a_);
    trim0_ = trim1_;
    trim1_ = trimGain(a_);
    ceil0_ = ceil1_;
    ceil1_ = ceilingDepth(a_);
    clip0_ = clip1_;
    clip1_ = ceilingBlend(a_);
    levelMatch(b.level[k], b.slow[k], b.flags[k]);
    nOff0_ = nOff1_;
    nOff1_ = b.noise[k];
    noise0_ = noise1_;
    noise1_ = hasNoise_ ? a_ * a_ : 0.f;
    // transport
    M0_ = M1_;
    az0_ = az1_;
    if (transport_) {
        wowPh_ += wowInc_ * m * (d.wowJit > 0 ? 1.0 + 0.15 * d.wowJit * wowRateN_.next(rng_, false, m) : 1.0);
        if (wowPh_ > 2.0 * kPi) wowPh_ -= 2.0 * kPi;
        flPh_ += flInc_ * m;
        if (flPh_ > 2.0 * kPi) flPh_ -= 2.0 * kPi;
        driftN_.next(rng_, false, m);
        jitN_.next(rng_, false, m);
        if (d.wowJit > 0) scrapeN_.next(rng_, false, m);
        M1_ = modValue();
        az1_ = (float)(a_ * d.azUs * 1e-6 * fs_);
        // AC depth s: slew-limited toward the Mix target; a jump becomes a 20 ms splice
        const float target = aT_ < kOn ? 0.f : aT_;
        if (splice_ == 0 && std::fabs(target - s_) > 0.25f) {
            sOld_ = s_;
            s_ = target;
            splice_ = spliceLen_;
        } else if (splice_ == 0) {
            const float mx = slewPerSample_ * m;
            s_ += std::clamp(target - s_, -mx, mx);
        }
    }
    // dropouts (start L, R follows 0..8 ms later with its own depth)
    if (d.dropRate > 0) {
        if (drop_[0].t < 0 && drop_[1].t < 0 && rng_.uniform() < d.dropRate / 60.0 * m / fs_) {
            const int len = (int)((0.020 + 0.130 * rng_.uniform()) * fs_);
            const float depth = 0.5f + 0.5f * rng_.uniform();
            drop_[0] = Drop{0, 0, len, depth};
            drop_[1] = Drop{(int)(0.008 * rng_.uniform() * fs_), 0, len, depth * (0.8f + 0.4f * rng_.uniform())};
        }
        const int down = (int)(0.005 * fs_), up = (int)(0.015 * fs_);
        for (int c = 0; c < 2; ++c) {
            Drop& dr = drop_[c];
            dropG0_[c] = dropG1_[c];
            dropF0_[c] = dropF1_[c];
            float env = 0.f;
            if (dr.t >= 0) {
                if (dr.delay > 0) dr.delay -= m;
                else if (dr.out) {
                    dr.t += m;
                    if (dr.t < dr.len) env = dr.outFrom * (float)(dr.len - dr.t) / (float)dr.len;
                    else dr = Drop{};
                } else {
                    dr.t += m;
                    const int t = dr.t, L = dr.len;
                    if (t < down) env = (float)t / down;
                    else if (t < L - up) env = 1.f;
                    else if (t < L) env = (float)(L - t) / up;
                    else { dr.t = -1; dr.delay = 0; }
                }
            }
            const float f = std::min(1.f, env * dr.depth);
            dropF1_[c] = f;
            dropG1_[c] = std::pow(10.f, f * d.dropDb * a_ / 20.f);
        }
    }
    // AM fade
    if (d.fadeDb > 0) {
        fadeG0_ = fadeG1_;
        const float u = fadeN_.next(rng_, true, m);
        fadeDbNow_ = -a_ * d.fadeDb * u;
        gainWinSum_ += (double)fadeDbNow_ * m;
        fadeG1_ = std::pow(10.f, fadeDbNow_ / 20.f);
    }
    // AM: a notch wanders through the band (two paths of the wave cancel), a carrier next door whistles
    if (d.notchDb != 0) {
        const double depth = notchN_.next(rng_, true, m), f = 500.0 * std::pow(6.0, (double)notchF_.next(rng_, true, m));
        notch_[0].bell(f, 1.6, a_ * d.notchDb * std::min(1.0, 1.4 * depth), fs_);
        notch_[1].copyCoefs(notch_[0]);
        whInc_ = (2650.0 + 450.0 * whistleN_.next(rng_, false, m)) / fs_;
    }
    if (d.sideFade > 0) { const float u = sideN_.next(rng_, true, m); sideG_ = 1.f - a_ * d.sideFade * u * u; }
}

float Unit::noiseSample(float& outR) {
    const Device& d = row(dev_);
    float l = 0.f, r = 0.f;
    if (d.hiss != HissNone) {
        const float wl = rngN_[0].bipolar();
        l = hissG_ * hissLp2_[0].tick(hissLp_[0].tick(hissHp_[0].tick(wl)));
        if (monoNoise_) r = l;
        else r = hissG_ * hissLp2_[1].tick(hissLp_[1].tick(hissHp_[1].tick(rngN_[1].bipolar())));
    }
    if (rumbleG_ > 0) {
        const float a = rumbleG_ * rumble_[0].tick(rngN_[0].bipolar());
        l += a;
        r += monoNoise_ ? a : rumbleG_ * rumble_[1].tick(rngN_[1].bipolar());
    }
    if (humG_ > 0) {
        humPh_ += humInc_;
        if (humPh_ >= 1.0) humPh_ -= 1.0;
        const float p = (float)humPh_;
        auto ph = [](float x) { return x - std::floor(x); };
        const float h = humG_ * (synth::fastSin2Pi(p) + 0.5f * synth::fastSin2Pi(ph(2.f * p)) + 0.355f * synth::fastSin2Pi(ph(3.f * p)) +
                                 0.2f * synth::fastSin2Pi(ph(5.f * p)));
        l += h;
        r += h;
    }
    if (staticG_ > 0) {
        const float env = staticEnv_.next(rng_, true, 1);
        const float s = staticG_ * env * env * statBp2_.tick(statBp1_.tick(rngN_[0].bipolar()));
        l += s;
        r += s;
        if ((nextStatic_ -= 1.0) <= 0.0) {
            nextStatic_ = -std::log(std::max(1e-6f, rng_.uniform())) * fs_ / 4.0;
            spawnCrackle(staticCrackleAmp_ * env * 2.f, true);
        }
    }
    if (d.whistleDb != 0) {
        whPh_ += whInc_;
        if (whPh_ >= 1.0) whPh_ -= 1.0;
        const float s = 1.41421356f * whG_ * synth::fastSin2Pi((float)whPh_);
        l += s;
        r += s;
    }
    if (crackleAmp_ > 0 && (nextCrackle_ -= 1.0) <= 0.0) {
        nextCrackle_ = -std::log(std::max(1e-6f, rng_.uniform())) * fs_ / (d.crackleRate * (1.f - d.revPart));
        // log-normal amplitude (sigma 0.5), Gaussian from 4 uniforms
        const float g = (rng_.uniform() + rng_.uniform() + rng_.uniform() + rng_.uniform() - 2.f) * 1.7320508f;
        spawnCrackle(crackleAmp_ * std::exp(0.5f * g), monoNoise_);
    }
    if (revN_ > 0) {
        revPh_ += revInc_;
        if (revAt_ < revN_ && revPh_ >= revAng_[revAt_]) spawnCrackle(crackleAmp_ * revAmp_[revAt_++], monoNoise_);
        if (revPh_ >= 1.0) { revPh_ -= 1.0; revAt_ = 0; }
    }
    if (popAmp_ > 0 && (nextPop_ -= 1.0) <= 0.0) {
        nextPop_ = -std::log(std::max(1e-6f, rng_.uniform())) * fs_ / d.popRate;
        const float g = (rng_.uniform() + rng_.uniform() + rng_.uniform() + rng_.uniform() - 2.f) * 1.7320508f;
        const float amp = popAmp_ * std::exp(0.4f * g) * (rng_.uniform() < 0.5f ? -1.f : 1.f);
        popKickL_ = amp;
        popKickR_ = monoNoise_ ? amp : amp * (0.6f + 0.4f * rng_.uniform());
        ++crackCount_;
    }
    if (popAmp_ > 0) {
        l += pop_[0].tick(popKickL_);
        r += pop_[1].tick(popKickR_);
        popKickL_ = popKickR_ = 0.f;
    }
    for (auto& c : crk_) {
        if (c.c1 == 0.f) continue;
        const float y = c.tick();
        l += y * c.panL;
        r += y * c.panR;
        if (std::fabs(c.y1) + std::fabs(c.y2) < 1e-7f) c = Resonator{};
    }
    outR = r;
    return l;
}

void Unit::spawnCrackle(float amp, bool mono) {
    Resonator& c = crk_[crkNext_];
    crkNext_ = (crkNext_ + 1) % 6;
    const double f = 2000.0 + 4000.0 * rng_.uniform();
    const double w = 2.0 * kPi * f / fs_, rr = std::exp(-kPi * f / (2.0 * fs_));
    c.c1 = (float)(2.0 * rr * std::cos(w));
    c.c2 = (float)(rr * rr);
    c.y1 = (rng_.uniform() < 0.5f ? -amp : amp) * (float)std::sin(w);
    c.y2 = 0.f;
    if (mono) { c.panL = c.panR = 1.f; }
    else {
        const float p = 0.6f * rng_.bipolar();
        c.panL = std::sqrt(0.5f * (1.f - p)) * 1.41421356f;
        c.panR = std::sqrt(0.5f * (1.f + p)) * 1.41421356f;
    }
    ++crackCount_;
}

void Unit::runChain(const float* inL, const float* inR, const float* kin, float* oL, float* oR, int n, int pos) {
    const Device& d = row(dev_);
    constexpr float invN = 1.f / (float)kSub;
    const bool sat = d.sat != SatNone, emph = d.emph != 0.f;
    const float satB = d.sat == SatTape ? 0.12f : 0.f;
    const float tb = std::tanh(satB), sech2 = 1.f - tb * tb;
    const bool dig = tickLen_ > 0.0, drops = d.dropRate > 0, fade = d.fadeDb > 0, pump = d.pumpDb > 0;
    const bool room = roomG_ > 0.f, slap = slapG_ > 0.f, leak = leakG_ > 0.f, notch = d.notchDb != 0, grain = grain_ > 0.f;
    const float side = side_ * sideG_;
    for (int i = 0; i < n; ++i) {
        const float t = (float)(pos + i + 1) * invN;
        float l = inL[i], r = inR[i];
        // 1 width
        if (width_) {
            const float m = 0.5f * (l + r);
            float s = 0.5f * (l - r) * side;
            if (bmAmt_ > 0.f) s -= bmAmt_ * bm_.tick(s);
            l = m + s;
            r = m - s;
        }
        const float under = leak ? leakG_ * leakLp_.tick(leakHp_.tick(0.5f * (l + r))) : 0.f;
        // 2 record EQ
        for (int k = 0; k < eqN_; ++k) { l = eq_[0][k].tick(l); r = eq_[1][k].tick(r); }
        l += under;
        r += under;
        // 3 saturation (blend inside the 2x domain)
        if (sat) {
            if (emph) { l = emph_[0].tick(l); r = emph_[1].tick(r); }
            float* io[2] = {&l, &r};
            for (int c = 0; c < 2; ++c) {
                float up[2];
                os_[c].upsample(*io[c], up);
                for (float& x : up) {
                    float y;
                    if (d.sat == SatTape) y = (synth::fastTanh(satG_ * x + satB) - tb) / (satG_ * sech2);
                    else {
                        const float u = satG_ * x, u2 = u * u;
                        y = x / std::sqrt(std::sqrt(1.f + u2 * u2));
                    }
                    x += satA_ * (y - x);
                }
                *io[c] = os_[c].downsample(up);
            }
            if (emph) { l = deemph_[0].tick(l); r = deemph_[1].tick(r); }
            if (d.sat == SatTape) { l = dc_[0].hp(l); r = dc_[1].hp(r); }
        }
        // 4 dynamics
        if (comp_.on) {
            const float g = comp_.gain(std::max(std::fabs(l), std::fabs(r))) * (comp_.mk0 + (comp_.mk1 - comp_.mk0) * t);
            l *= g; r *= g;
        }
        if (hf_.on) {
            const float lo0 = hfLo_[0].lp(l), lo1 = hfLo_[1].lp(r);
            const float h0 = l - lo0, h1 = r - lo1;
            const float g = hf_.gain(std::max(std::fabs(h0), std::fabs(h1))) * (hf_.mk0 + (hf_.mk1 - hf_.mk0) * t);
            l = lo0 + g * h0;
            r = lo1 + g * h1;
        }
        if (notch) { l = notch_[0].tick(l); r = notch_[1].tick(r); }
        if (fade) { const float g = fadeG0_ + (fadeG1_ - fadeG0_) * t; l *= g; r *= g; }
        if (pump) {
            auto shape = [](double p) {
                const double ph = p - std::floor(p);
                float env = ph < 0.02 ? (float)(ph / 0.02) : std::max(0.f, 1.f - (float)(ph - 0.02) / 0.60f);
                if (ph >= 0.02) env *= env;
                return env;
            };
            float env = shape(pumpPhase_);
            if (pumpXf_ > 0) { // re-locked to the song: crossfade from the old phase's envelope
                const float w = (float)pumpXf_ / (float)spliceLen_;
                env += w * (shape(pumpOld_) - env);
                pumpOld_ += pumpInc_;
                --pumpXf_;
            }
            pumpEnvNow_ = env;
            const float g = synth::fastExp2(-a_ * d.pumpDb * env * 0.16609640474f);
            l *= g; r *= g;
            pumpPhase_ += pumpInc_;
            if (pumpPhase_ >= 1e6) pumpPhase_ -= std::floor(pumpPhase_);
        }
        // 5 digital: sample & hold (no anti-alias filter) + quantiser, blended
        if (dig) {
            hold_[0].push(l);
            hold_[1].push(r);
            tick_ -= 1.0;
            while (tick_ <= 0.0) {
                const float back = (float)-tick_; // the clock ticked this many samples ago
                if (gridLen_ > 0.0) {
                    const double from = std::ceil(gridAt_);
                    gridAt_ += gridLen_;
                    tick_ += (std::ceil(gridAt_) - from) * tickLen_ / gridLen_;
                    if (gridAt_ > 1e6) gridAt_ -= 1e6;
                } else tick_ += tickLen_;
                for (Hold& h : hold_) {
                    const float x = h.at(back);
                    if (d.mulaw) {
                        const float ax = std::min(1.f, std::fabs(x));
                        float c = std::log1p(255.f * ax) * (1.f / 5.5451774f);
                        c = std::round(c * levels_) / levels_;
                        const float y = (std::exp2(8.f * c) - 1.f) * (1.f / 255.f);
                        h.step(x < 0 ? -y : y, back);
                    } else h.step(std::round(x * levels_) / levels_, back);
                }
            }
            l = hold_[0].dry() + a_ * (hold_[0].out() - hold_[0].dry());
            r = hold_[1].dry() + a_ * (hold_[1].out() - hold_[1].dry());
        }
        // 6 transport: one tape for both channels, R read later by the azimuth offset
        dl_[0].write(l);
        dl_[1].write(r);
        if (transport_) {
            const float M = M0_ + (M1_ - M0_) * t;
            const float az = az0_ + (az1_ - az0_) * t;
            const float base = 2.f + (float)Dc_;
            const float dd = base - s_ * M;
            float yl = dl_[0].readHermite(dd), yr = dl_[1].readHermite(dd + az);
            if (splice_ > 0) {
                const float w = (float)splice_ / (float)spliceLen_;
                const float d0 = base - sOld_ * M;
                yl = yl + w * (dl_[0].readHermite(d0) - yl);
                yr = yr + w * (dl_[1].readHermite(d0 + az) - yr);
                --splice_;
            }
            if (modSplice_ > 0) { // play-start reseed: from the old (frozen) read offset to the new modulation
                const float w = (float)modSplice_ / (float)spliceLen_;
                const float d0 = base - frozenOff_;
                yl = yl + w * (dl_[0].readHermite(d0) - yl);
                yr = yr + w * (dl_[1].readHermite(d0 + az) - yr);
                --modSplice_;
            }
            lastD_ = dd;
            l = yl;
            r = yr;
            if (grain) { // tape modulation noise: it is there only while there is something on the tape
                const float g = 1.f + a_ * grain_ * grainLp_.tick(rngN_[0].bipolar());
                l *= g;
                r *= g;
            }
        }
        // 7 dropouts: dip with HF loss
        if (drops) {
            const float g0 = dropG0_[0] + (dropG1_[0] - dropG0_[0]) * t, g1 = dropG0_[1] + (dropG1_[1] - dropG0_[1]) * t;
            const float f0 = dropF0_[0] + (dropF1_[0] - dropF0_[0]) * t, f1 = dropF0_[1] + (dropF1_[1] - dropF0_[1]) * t;
            const float lp0 = dropLp_[0].lp(l), lp1 = dropLp_[1].lp(r);
            l = g0 * (l + f0 * (lp0 - l));
            r = g1 * (r + f1 * (lp1 - r));
        }
        // 8 playback filter
        for (int k = 0; k < postN_; ++k) { l = post_[0][k].tick(l); r = post_[1][k].tick(r); }
        for (int k = 0; k < bodyN_; ++k) { l = body_[0][k].tick(l); r = body_[1][k].tick(r); }
        // 9 room (parallel, wet only)
        if (room) {
            float rl = l, rr = r;
            if (slap) { // echoes off the far walls, darker than the direct sound; they feed the hall too
                const float e0 = slapG_ * slap_.read(slapN_[0]), e1 = slapG_ * slap_.read(slapN_[1]);
                slap_.write(synth::flushDenorm(slapLp_.lp(0.5f * (l + r) + 0.35f * e1)));
                const float s0 = e0 + 0.4f * e1, s1 = e1 + 0.4f * e0;
                rl += s0; rr += s1;
                l += a_ * s0; r += a_ * s1;
            }
            room_.process(rl, rr);
            l += roomG_ * rl;
            r += roomG_ * rr;
        }
        // 10 trim: static EQ compensation, then the adaptive loudness residual
        const float tg = trim0_ + (trim1_ - trim0_) * t;
        const float cw = ceil0_ + (ceil1_ - ceil0_) * t, cb = clip0_ + (clip1_ - clip0_) * t;
        l *= tg;
        r *= tg;
        {
            const float rg = res0_ + (res1_ - res0_) * t;
            l *= rg;
            r *= rg;
            const float ko0 = kOut2_[0].tick(kOut1_[0].tick(l + cb * (ceilingClip(l, cw, ceilRoom_) - l)));
            const float ko1 = kOut2_[1].tick(kOut1_[1].tick(r + cb * (ceilingClip(r, cw, ceilRoom_) - r)));
            eInBlk_ += (double)kin[i];
            eOutBlk_ += (double)ko0 * ko0 + (double)ko1 * ko1;
        }
        // 11 noise beds
        if (hasNoise_) {
            gate_ += std::clamp(gateTarget_ - gate_, -gateStep_, gateStep_);
            const float gn = (noise0_ + (noise1_ - noise0_) * t) * (nOff0_ + (nOff1_ - nOff0_) * t) * gate_;
            float nr;
            const float nl = noiseSample(nr);
            l += gn * nl;
            r += gn * nr;
        }
        // 12 ceiling
        oL[i] = l + cb * (ceilingClip(l, cw, ceilRoom_) - l);
        oR[i] = r + cb * (ceilingClip(r, cw, ceilRoom_) - r);
    }
}

void Unit::process(const Block& b, float* outL, float* outR, int n, float mixTarget, int rowIdx) {
    const Transport& tr = *b.tr;
    aT_ = std::clamp(mixTarget, 0.f, 1.f);
    pending_ = std::clamp(rowIdx, 0, kNumRows - 1);
    // ---- transport: noise gate, reseed on play, pump phase lock
    const bool playing = tr.valid && tr.playing;
    gateTarget_ = (!tr.valid || tr.playing) ? 1.f : 0.f;
    const double bpm = tr.valid && tr.bpm > 1.0 ? tr.bpm : 120.0;
    pumpInc_ = bpm / (60.0 * fs_);
    const bool live = !fresh_ && state_ != Bypass; // the chain is audible (or warming) right now
    if (fresh_) {
        fresh_ = false;
        levelKnown_ = false;
        a_ = aT_;
        gate_ = gateTarget_;
        if (pending_ != dev_) loadDevice(pending_);
        if (aT_ >= kOn) { resetStates(levelKnown_); state_ = Active; g_ = 1.f; }
        else state_ = Bypass;
    }
    if (snapA_) { snapA_ = false; a_ = aT_; }
    if (gateInit_) { gateInit_ = false; gate_ = gateTarget_; }
    if (playing && !wasPlaying_) {
        reseed((uint32_t)(dev_ % kNumDevices) * 7919u + (uint32_t)(int64_t)std::floor(tr.ppq * 4.0) * 104729u + 17u, live);
    }
    if (playing) {
        const double ph = tr.ppq - std::floor(tr.ppq);
        double dph = std::fabs(ph - (pumpPhase_ - std::floor(pumpPhase_)));
        dph = std::min(dph, 1.0 - dph);
        if (live && dph > 0.002 && row(dev_).pumpDb > 0) { pumpOld_ = pumpPhase_; pumpXf_ = spliceLen_; }
        pumpPhase_ = ph;
    }
    wasPlaying_ = playing;
    const int switchFade = std::max(1, (int)(0.010 * fs_)), offFade = std::max(1, (int)(0.010 * fs_));
    const int warmLen = std::max(1, (int)(0.005 * fs_));

    for (int off = 0, k = 0, pos = b.pos; off < n; pos = 0) {
        const int m = std::min(kSub - pos, n - off);
        const float *dl = b.srcL + off, *dr = b.srcR + off;
        float *oL = outL + off, *oR = outR + off;
        if (pos == 0) {
            levelKnown_ = b.slow[k] > LevelTracker::kUnknown;
            a_ += (aT_ - a_) * cA16_;
            // ---- state decisions at the sub-block start
            if (state_ == Bypass) {
                if (pending_ != dev_) loadDevice(pending_);
                if (aT_ >= kOn) {
                    resetStates(levelKnown_);
                    state_ = Warmup;
                    warm_ = 0;
                    warmMin_ = warmLen;
                    g_ = 0.f;
                    gStep_ = 1.f / (float)offFade;
                }
            } else if (state_ == Active || state_ == FadeIn || state_ == Warmup) {
                if (pending_ != dev_) {
                    state_ = FadeOut; switching_ = true; gStep_ = 1.f / (float)switchFade;
                } else if (aT_ < kOn) {
                    // Mix off: fade to dry at once (10 ms). After a ramp the chain is nearly clean already; after a
                    // jump (automation slam) the clean sound lands on the automation point
                    state_ = FadeOut; switching_ = false; gStep_ = 1.f / (float)offFade;
                }
            } else if (state_ == FadeOut && !switching_ && aT_ >= kOn && pending_ == dev_) {
                state_ = FadeIn; gStep_ = 1.f / (float)offFade;
            }
            if (state_ != Bypass) control(b, k);
            ++k;
        }
        if (state_ == Bypass) { // (also the rest of a sub-block in which the fade to dry ended)
            for (int i = 0; i < m; ++i) { dl_[0].write(b.inL[off + i]); dl_[1].write(b.inR[off + i]); }
            std::memcpy(oL, dl, sizeof(float) * (size_t)m);
            std::memcpy(oR, dr, sizeof(float) * (size_t)m);
            off += m;
            continue;
        }
        {
            runChain(b.inL + off, b.inR + off, b.kin + off, wetL_, wetR_, m, pos);
            const float *wl = wetL_, *wr = wetR_;
            for (int i = 0; i < m; ++i) {
                switch (state_) {
                case Warmup:
                    ++warm_;
                    if (warm_ >= warmMin_ + (transport_ ? (int)lastD_ + 2 : 0)) {
                        if (incoming_) { incoming_ = false; g_ = 1.f; state_ = Active; } // unheard: no fade needed
                        else state_ = FadeIn;
                    }
                    break;
                case FadeIn:
                    g_ += gStep_;
                    if (g_ >= 1.f) { g_ = 1.f; state_ = Active; }
                    break;
                case FadeOut:
                    g_ -= gStep_;
                    if (g_ <= 0.f) {
                        g_ = 0.f;
                        if (switching_) {
                            switching_ = false;
                            loadDevice(pending_);
                            if (aT_ >= kOn) {
                                resetStates(levelKnown_);
                                state_ = Warmup;
                                warm_ = 0;
                                warmMin_ = warmLen;
                                gStep_ = 1.f / (float)switchFade;
                            } else state_ = Bypass;
                        } else state_ = Bypass;
                    }
                    break;
                default: break;
                }
                const float g = (state_ == Warmup || state_ == Bypass) ? 0.f : g_;
                const float xl = dl[i], xr = dr[i];
                oL[i] = g == 0.f ? xl : xl + g * (wl[i] - xl);
                oR[i] = g == 0.f ? xr : xr + g * (wr[i] - xr);
            }
        }
        off += m;
    }

    // ---- NaN / Inf guard (Chain keeps bad input out, so this is the second line of defence)
    float pk = 0.f;
    bool bad = false;
    for (int i = 0; i < n; ++i) {
        const float a = std::fabs(outL[i]), c = std::fabs(outR[i]);
        if (!(a <= 3.4e38f) || !(c <= 3.4e38f)) { bad = true; break; }
        pk = std::max(pk, std::max(a, c));
    }
    if (bad) {
        std::memset(outL, 0, sizeof(float) * (size_t)n);
        std::memset(outR, 0, sizeof(float) * (size_t)n);
        for (auto& d : dl_) d.clear();
        room_.reset();
        resetStates(false);
        cals_[dev_] = Cal{};
        if (state_ != Bypass) { state_ = Warmup; warm_ = 0; warmMin_ = warmLen; g_ = 0.f; gStep_ = 1.f / (float)offFade; }
        pk = 0.f;
    }

    // ---- GUI
    const Device& d = row(dev_);
    gui.a.store(state_ == Bypass ? 0.f : a_, std::memory_order_relaxed);
    gui.device.store(dev_ % kNumDevices, std::memory_order_relaxed);
    gui.active.store(state_ == Bypass ? 0 : 1, std::memory_order_relaxed);
    gui.out.store(pk, std::memory_order_relaxed);
    {
        const float dd = lastD_;
        const float pitch = transport_ ? (prevGuiD_ - dd) / (float)std::max(1, n) : 0.f;
        prevGuiD_ = dd;
        gui.pitch.store(state_ == Bypass ? 0.f : pitch, std::memory_order_relaxed);
    }
    gui.drop.store(d.dropRate > 0 ? std::max(dropF1_[0], dropF1_[1]) : 0.f, std::memory_order_relaxed);
    gui.gr.store(-(comp_.on ? comp_.env : 0.f) - (hf_.on ? 0.5f * hf_.env : 0.f) - fadeDbNow_, std::memory_order_relaxed);
    gui.fade.store(d.fadeDb > 0 ? std::max(0.f, -fadeDbNow_) : 0.f, std::memory_order_relaxed);
    gui.pump.store(d.pumpDb > 0 ? pumpEnvNow_ * a_ : 0.f, std::memory_order_relaxed);
    gui.noise.store(hasNoise_ && state_ != Bypass ? gate_ * a_ * a_ : 0.f, std::memory_order_relaxed);
    gui.crackles.store(crackCount_, std::memory_order_relaxed);
    if (playing) beatFree_ = std::fmod(tr.ppq, 16.0);
    else beatFree_ = std::fmod(beatFree_ + n * pumpInc_, 16.0); // no transport: the pads run at the host / 120 BPM
    gui.beat.store((float)beatFree_, std::memory_order_relaxed);
}

// ------------------------------------------------------------------ Chain: device-to-device switching
namespace {
// crossfade law between two devices at amount a: at MIX 1 halfway between linear and equal power (-4.4 dB each at the
// centre), as the two outputs are partly correlated (same source, different band and delay). At low MIX both are
// nearly the same signal, so the law turns linear.
inline float xfIn(float x, float a) {
    const float s = 0.5f - 0.5f * std::cos((float)kPi * x);
    return s + 0.5f * a * (std::sin(0.5f * (float)kPi * x) - s);
}
} // namespace

void Chain::prepare(double fs, int maxBlock) {
    maxBlock_ = std::max(kSwitchChunk, maxBlock);
    u_[0].buildTables(fs, tab_);
    for (auto& u : u_) u.prepare(fs, &tab_, cal_);
    level_.prepare(fs);
    scope.setRate(fs);
    for (auto* v : {&srcL_, &srcR_, &inL_, &inR_, &kin_}) v->assign((size_t)maxBlock_, 0.f);
    lev_.assign((size_t)(maxBlock_ / kSub + 2), 0.f);
    slow_.assign(lev_.size(), 0.f);
    noise_.assign(lev_.size(), 1.f);
    flags_.assign(lev_.size(), 0);
    for (int k = 0; k < kUnits; ++k) {
        bufL_[k].assign((size_t)maxBlock_, 0.f);
        bufR_[k].assign((size_t)maxBlock_, 0.f);
    }
    xfStep_ = (float)(1.0 / (0.020 * fs));
    reset();
}

void Chain::reset() {
    const int r = devArg_[cur_];
    for (auto& u : u_) u.reset();
    for (auto& c : cal_) c = Cal{};
    level_.reset();
    pos_ = 0;
    wasPlaying_ = false;
    cur_ = 0;
    warm_ = -1;
    xfading_ = false;
    xf_ = 0.f;
    for (int k = 0; k < kUnits; ++k) {
        gain_[k] = g0_[k] = k == 0 ? 1.f : 0.f;
        devArg_[k] = r;
    }
}

void Chain::process(const float* inL, const float* inR, float* outL, float* outR, int n, float mixTarget, int dev,
                    int voicing, const Transport& hostTr) {
    const float aT = mixTarget > 0.f ? std::min(mixTarget, 1.f) : 0.f; // NaN -> 0
    const int want = std::clamp(voicing, 0, kNumVoicings - 1) * kNumDevices + std::clamp(dev, 0, kNumDevices - 1);
    if (bufL_[0].empty()) prepare(48000.0, std::max(16, n));
    Transport tr = hostTr;
    if (!std::isfinite(tr.bpm) || !std::isfinite(tr.ppq) || std::fabs(tr.ppq) > 1e9) { tr.valid = false; tr.playing = false; tr.bpm = 120.0; tr.ppq = 0.0; }
    tr.bpm = tr.bpm > 1.0 ? std::min(tr.bpm, 1000.0) : 120.0;

    // ---- the transport starts: forget what was played before, so the same start always gives the same sound
    const bool playing = tr.valid && tr.playing;
    if (playing && !wasPlaying_) {
        for (auto& u : u_) u.rebase(pos_);
        pos_ = 0;
        for (auto& c : cal_) c = Cal{};
        if (level_.restart()) for (auto& u : u_) u.snapLevel();
    }
    wasPlaying_ = playing;

    for (int done = 0; done < n;) {
        // while a device change is wanted or running, decide on a fine grid: the switch then lands at the same time
        // whatever the host's block size
        const bool busy = warm_ >= 0 || xfading_ || want != devArg_[cur_];
        const int m = std::min(n - done, busy ? kSwitchChunk : maxBlock_);
        Transport t = tr;
        if (playing && done > 0) t.ppq += done * tr.bpm / (60.0 * u_[0].sampleRate());

        // ---- copy the input (the host may use one buffer for in and out), keep bad samples out, measure the level
        int nk = 0, pos = pos_;
        for (int i = 0; i < m;) {
            if (pos == 0) {
                lev_[(size_t)nk] = level_.level();
                slow_[(size_t)nk] = level_.slow();
                flags_[(size_t)nk] = level_.flags();
                noise_[(size_t)nk++] = dbGain(level_.noiseDb());
            }
            const int e = std::min(kSub - pos, m - i);
            for (int j = i; j < i + e; ++j) {
                float l = inL[done + j], r = inR[done + j];
                if (!std::isfinite(l)) l = 0.f;
                if (!std::isfinite(r)) r = 0.f;
                srcL_[(size_t)j] = l;
                srcR_[(size_t)j] = r;
                l = std::clamp(l, -16.f, 16.f);
                r = std::clamp(r, -16.f, 16.f);
                inL_[(size_t)j] = l;
                inR_[(size_t)j] = r;
                kin_[(size_t)j] = level_.tick(l, r);
            }
            i += e;
            pos += e;
            if (pos == kSub) { level_.step(kSub); pos = 0; }
        }
        const Block b{srcL_.data(), srcR_.data(), inL_.data(), inR_.data(), kin_.data(), lev_.data(), slow_.data(),
                      noise_.data(), flags_.data(), pos_, &t};
        pos_ = pos;

        // ---- switch decisions
        const Unit& c = u_[cur_];
        if (warm_ >= 0) {
            if (aT < kOn || want == devArg_[cur_]) warm_ = -1;          // Mix off, or back to the current device
            else if (want != devArg_[warm_]) { u_[warm_].startWarm(); devArg_[warm_] = want; }
        }
        if (warm_ < 0 && want != devArg_[cur_]) {
            if (aT < kOn || !c.wet()) {
                if (!xfading_) devArg_[cur_] = want; // dry, bypassed or warming: the unit switches by itself
            } else {
                int k = -1;
                for (int j = 0; j < kUnits && k < 0; ++j)
                    if (j != cur_ && gain_[j] <= 0.f) k = j;
                if (k >= 0) { u_[k].startWarm(); devArg_[k] = want; warm_ = k; }
            }
        }

        float* oL = outL + done;
        float* oR = outR + done;
        if (!xfading_ && warm_ < 0) {
            u_[cur_].process(b, oL, oR, m, aT, devArg_[cur_]); // one unit: straight through
            scope.push(srcL_.data(), srcR_.data(), oL, oR, m);
            done += m;
            continue;
        }

        // ---- run the units that are heard and the one warming up, each into its own buffer
        for (int k = 0; k < kUnits; ++k)
            if (k == cur_ || k == warm_ || gain_[k] > 0.f) u_[k].process(b, bufL_[k].data(), bufR_[k].data(), m, aT, devArg_[k]);

        if (!xfading_) {
            std::memcpy(oL, bufL_[cur_].data(), sizeof(float) * (size_t)m);
            std::memcpy(oR, bufR_[cur_].data(), sizeof(float) * (size_t)m);
        } else {
            // each unit is under its own -1 dBFS ceiling; the gain law can sum above it for a few ms, so the
            // crossfade has a soft safety knee from the ceiling up to 0 dBFS (identity below the ceiling)
            const float a = u_[cur_].amount(), w = ceilingDepth(a);
            auto safe = [w](float x) {
                const float C = 0.891f, H = 0.109f, ax = std::fabs(x);
                if (ax <= C) return x;
                const float y = C + H * synth::fastTanh((ax - C) / H);
                return x + w * ((x < 0 ? -y : y) - x);
            };
            float gin = 0.f, gout = 0.f;
            for (int i = 0; i < m; ++i) {
                xf_ = std::min(1.f, xf_ + xfStep_);
                gin = xfIn(xf_, a);
                gout = xfIn(1.f - xf_, a);
                float l = gin * bufL_[cur_][(size_t)i], r = gin * bufR_[cur_][(size_t)i];
                for (int k = 0; k < kUnits; ++k)
                    if (k != cur_ && g0_[k] > 0.f) {
                        l += g0_[k] * gout * bufL_[k][(size_t)i];
                        r += g0_[k] * gout * bufR_[k][(size_t)i];
                    }
                oL[i] = safe(l);
                oR[i] = safe(r);
            }
            for (int k = 0; k < kUnits; ++k) gain_[k] = k == cur_ ? gin : g0_[k] * gout;
            if (xf_ >= 1.f) {
                xfading_ = false;
                for (int k = 0; k < kUnits; ++k) gain_[k] = g0_[k] = k == cur_ ? 1.f : 0.f;
            }
        }

        // ---- the warming unit is ready: crossfade to it from the next chunk on
        if (warm_ >= 0 && u_[warm_].running()) {
            for (int k = 0; k < kUnits; ++k) g0_[k] = k == warm_ ? 0.f : gain_[k];
            gain_[warm_] = 0.f;
            cur_ = warm_;
            warm_ = -1;
            xfading_ = true;
            xf_ = 0.f;
        }
        scope.push(srcL_.data(), srcR_.data(), oL, oR, m);
        done += m;
    }
    gui.copyFrom(u_[cur_].gui);
    gui.playing.store(playing || !tr.valid ? 1 : 0, std::memory_order_relaxed);
}

} // namespace pat
