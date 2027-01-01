// Prism engine implementation. Signal flow per voice:
//   layer A + layer B + noise -> pre-drive -> SVF filter (+ notch) -> VCA -> pan -> voice bus
//   sub sine -> VCA -> clean sub bus (bypasses drive and filter)
// global: voice bus -> drive (2x, ADAA) -> + sub -> pump/gate -> chorus -> delay -> plate
//         -> EQ (low-cut, shelf, mono bass) -> trim, volume -> safety limiter
#include "prism_engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include "prism_tables.h"

namespace prism {

using namespace synth;

namespace {

constexpr float kVoiceGain = 0.22f;
constexpr float kSqrt2 = 1.41421356f;
constexpr float kVelRef = 100.0f / 127.0f;   // velocity the patches are voiced at: TOUCH leaves it alone
// Szabo's measured JP unison offsets (multiples of f0 * detuneCurve)
constexpr float kOff[7] = {-0.11002313f, -0.06288439f, -0.01952356f, 0.0f, 0.01991221f, 0.06216538f, 0.10745242f};
// which offsets a smaller unison uses (outermost + centre when odd)
constexpr int kSel[8][7] = {{3}, {3}, {0, 6}, {0, 3, 6}, {0, 1, 5, 6}, {0, 1, 3, 5, 6}, {0, 1, 2, 4, 5, 6}, {0, 1, 2, 3, 4, 5, 6}};
// FM modulator -> carrier it feeds (synth::Fm4 numbering), for the Carson-rule index limiter
constexpr int kFmTarget[8][4] = {{-1, 0, 1, 2}, {-1, 0, 1, 1}, {-1, 0, 0, 2}, {-1, 0, -1, 2},
                                 {-1, -1, -1, 0}, {-1, 0, 1, 2}, {-1, 0, -1, -1}, {-1, -1, -1, -1}};

inline float centreGain(float mix) { return -0.55366f * mix + 0.99785f; }
inline float sideGain(float mix) { return -0.73764f * mix * mix + 1.2841f * mix + 0.044372f; }

inline double logCosh(double x) {
    const double a = std::fabs(x);
    return a + std::log1p(std::exp(-2.0 * a)) - 0.69314718055994531;
}

inline float interpTab(const float* t, int n, float x) {
    if (x <= 0) return t[0];
    if (x >= (float)(n - 1)) return t[n - 1];
    const int i = (int)x;
    const float f = x - (float)i;
    return t[i] + (t[i + 1] - t[i]) * f;
}

inline float limiter(float x) {
    const float T = 0.84f;
    const float a = std::fabs(x);
    if (a <= T) return x;
    const float y = T + (1.0f - T) * fastTanh((a - T) / (1.0f - T));
    return x < 0 ? -y : y;
}

// sets up the unison offsets and stereo gains of a layer
template <class U> void setupGains(U& u, const Osc& o, float mix, float width) {
    const int n = u.n;
    const bool centre = (n & 1) != 0;
    float g = 1.0f;
    float c = 1.0f, s = 1.0f;
    if (n > 1) {
        c = o.sideOnly ? 0.0f : centreGain(mix); s = sideGain(mix);
        const float norm = 1.0f / std::sqrt((centre ? c * c : 0.0f) + (float)(n - (centre ? 1 : 0)) * s * s);
        c *= norm; s *= norm;
    }
    for (int i = 0; i < n; ++i) {
        const float off = u.off[i];
        g = (n == 1) ? 1.0f : (off == 0.0f ? c : s);
        float p = n == 1 ? 0.0f : width * off / 0.11002313f;
        p = clampf(p, -1.0f, 1.0f);
        const float th = (p + 1.0f) * 0.25f * kPi;
        u.gl[i] = g * o.level * kSqrt2 * std::cos(th);
        u.gr[i] = g * o.level * kSqrt2 * std::sin(th);
    }
}

} // namespace

// ======================================================================== oscillators
void UniOsc::render(float dt, float pw, float* L, float* R, int ns) {
    float d[kMax], inv[kMax];
    for (int i = 0; i < n; ++i) {
        d[i] = clampf(dt * ratio[i], 1e-7f, 0.45f);
        inv[i] = 1.0f / d[i];
    }
    if (!pulse) {
        for (int s = 0; s < ns; ++s) {
            float sl = 0, sr = 0;
            for (int i = 0; i < n; ++i) {
                float p = ph[i] + d[i];
                if (p >= 1.0f) {
                    p -= 1.0f;
                    const float tau = p * inv[i];
                    bl.addStep(tau, -2.0f * gl[i]);
                    br.addStep(tau, -2.0f * gr[i]);
                }
                ph[i] = p;
                const float v = 2.0f * p - 1.0f;
                sl += gl[i] * v;
                sr += gr[i] * v;
            }
            L[s] = bl.process(sl);
            R[s] = br.process(sr);
        }
    } else {
        const float w = clampf(pw, 0.05f, 0.95f);
        const float dc = 2.0f * w - 1.0f;
        for (int s = 0; s < ns; ++s) {
            float sl = 0, sr = 0;
            for (int i = 0; i < n; ++i) {
                float p = ph[i] + d[i];
                if (p >= 1.0f) {
                    p -= 1.0f;
                    if (!hi[i]) {
                        const float tau = p * inv[i];
                        bl.addStep(tau, 2.0f * gl[i]);
                        br.addStep(tau, 2.0f * gr[i]);
                        hi[i] = true;
                    }
                }
                if (hi[i] && p >= w) {
                    float tau = (p - w) * inv[i];
                    if (tau > 0.999f) tau = 0.999f;
                    bl.addStep(tau, -2.0f * gl[i]);
                    br.addStep(tau, -2.0f * gr[i]);
                    hi[i] = false;
                }
                ph[i] = p;
                const float v = (hi[i] ? 1.0f : -1.0f) - dc;
                sl += gl[i] * v;
                sr += gr[i] * v;
            }
            L[s] = bl.process(sl);
            R[s] = br.process(sr);
        }
    }
}

void UniWt::render(float dt, float pos, float* L, float* R, int ns) {
    for (int s = 0; s < ns; ++s) {
        float sl = 0, sr = 0;
        for (int i = 0; i < n; ++i) {
            const float v = o[i].process(dt * ratio[i], pos);
            sl += gl[i] * v;
            sr += gr[i] * v;
        }
        L[s] = sl;
        R[s] = sr;
    }
}

// ======================================================================== chorus
void StereoChorus::prepare(float sampleRate) {
    fs = sampleRate;
    l.prepare((int)(fs * 0.02f) + 8);
    r.prepare((int)(fs * 0.02f) + 8);
    hpL.setCutoff(150.0f, fs);
    hpR.setCutoff(150.0f, fs);
    reset();
}
void StereoChorus::reset() { l.clear(); r.clear(); hpL.reset(); hpR.reset(); p1 = 0; p2 = 0.37f; }
inline void StereoChorus::process(float& L, float& R, float mix) {
    l.write(L);
    r.write(R);
    p1 += 0.33f * rateMul / fs; if (p1 >= 1.0f) p1 -= 1.0f;
    p2 += 0.51f * rateMul / fs; if (p2 >= 1.0f) p2 -= 1.0f;
    const float ms = 0.001f * fs, dep = 1.8f * ms;
    const float a = 7.0f * ms, b = 11.0f * ms;
    const float wl = 0.5f * (l.readHermite(a + dep * fastSin2Pi(p1)) + r.readHermite(b + dep * fastSin2Pi(p2)));
    const float wr = 0.5f * (r.readHermite(a + dep * fastSin2Pi(p1 + 0.25f)) + l.readHermite(b + dep * fastSin2Pi(p2 + 0.25f)));
    L += mix * hpL.hp(wl);
    R += mix * hpR.hp(wr);
}

// ======================================================================== drive
void DriveFx::prepare(float fs) {
    for (int c = 0; c < 2; ++c) {
        dc[c].setSampleRate(2.0f * fs, 10.0f);
        lp[c].setCutoff(9000.0f, 2.0f * fs);
    }
    reset();
}
void DriveFx::reset() {
    for (int c = 0; c < 2; ++c) { os[c].reset(); dc[c].reset(); lp[c].reset(); u1[c] = 0; F1[c] = logCosh(0.2); }
}
// one oversampled sample of the biased tanh with first-order ADAA (input already gained)
inline float DriveFx::shape(int ch, float u, float) {
    const double b = 0.2, tb = 0.19737532022490401;   // tanh(0.2)
    const double un = u, du = un - u1[ch];
    const double Fn = logCosh(un + b);   // antiderivative, cached for the next sample
    double y;
    if (std::fabs(du) > 1e-4) y = (Fn - F1[ch]) / du - tb;
    else y = std::tanh(0.5 * (un + u1[ch]) + b) - tb;
    u1[ch] = un;
    F1[ch] = Fn;
    return (float)y;
}

// ======================================================================== engine
float patchDefault(int i, int param, bool full) {
    const Patch& p = patch(i, full);
    switch (param) {
    case kMorph: return p.defMorph;
    case kSpread: return p.defSpread;
    case kMotion: return p.defMotion;
    case kDrive: return p.defDrive;
    case kPump: return p.defPump;
    case kSpace: return p.defSpace;
    case kVolume: return 0.708f;
    case kPatch: return patchValue(i);
    case kPatchMap: case kResponse: return full ? 1.0f : 0.0f;
    case kTouch: return full ? p.defTouch : 0.0f;
    default: return 0.5f;   // BRIGHT, ATTACK, LENGTH, RATE
    }
}

Engine::Engine() {
    wavetable(0);   // build the shared tables now (never in process)
    measureCompTables();
    for (int i = 0; i < kMaxVoices; ++i) {
        v_[i].rng.setSeed(0x9E3779B9u * (uint32_t)(i + 1) + 12345u);
        v_[i].rngR.setSeed(0x7F4A7C15u * (uint32_t)(i + 1) + 777u);
        v_[i].lfo.seed(0xBEEF00u + (uint32_t)i * 7919u);
    }
    prepare(48000.0, 512);
}

void Engine::measureCompTables() {
    // level compensation, measured once: saw through the shaper, rms_in / rms_out
    const int N = 4800;
    std::vector<float> x(N);
    for (int i = 0; i < N; ++i) {
        const double p = std::fmod(i * 110.0 / 48000.0, 1.0);
        x[i] = (float)(2.0 * p - 1.0);
    }
    auto rms = [&](auto f, float amp) {
        double si = 0, so = 0, mo = 0;
        std::vector<double> y(N);
        for (int i = 0; i < N; ++i) { y[i] = f(amp * x[i]); mo += y[i]; }
        mo /= N;
        for (int i = 0; i < N; ++i) { si += (double)amp * x[i] * amp * x[i]; so += (y[i] - mo) * (y[i] - mo); }
        return std::sqrt(si / std::max(so, 1e-12));
    };
    for (int db = 0; db <= 18; ++db) {
        const float g = dbToGain((float)db);
        preCompTab_[db] = (float)rms([&](float v) { return (double)fastTanh(g * v); }, 1.0f);
    }
    // drive of the sub sine (SUB DROP): the harmonics are far louder to the ear than the fundamental, so the
    // compensation is the K-weighted one of a 45 Hz sine through the shaper
    for (int db = 0; db <= 36; ++db) {
        const double g = dbToGain((float)db);
        const int M = 256;
        double y[M], in = 0, out = 0;
        for (int i = 0; i < M; ++i) y[i] = std::tanh(g * std::sin(2.0 * 3.14159265358979 * i / M));
        for (int h = 1; h <= 31; h += 2) {
            double im = 0;
            for (int i = 0; i < M; ++i) im += y[i] * std::sin(2.0 * 3.14159265358979 * h * i / M);
            const double f = 45.0 * h, w = f * f / (f * f + 38.0 * 38.0);   // the high-pass of the K curve
            const double a = im * 2.0 / M * w * (f > 1500 ? 1.5 : 1.0);
            out += a * a;
            if (h == 1) in = w * w;
        }
        subCompTab_[db] = (float)std::sqrt(in / std::max(out, 1e-12));
    }
    // global drive: loudness (K-weighted, BS.1770) gain of the shaper + its 9 kHz LP for a
    // band-limited 220 Hz saw with rms u (dB -60..+40), measured at the 2x rate (96 kHz).
    // Matching K-weighted loudness rather than RMS keeps DRIVE level-neutral to the ear.
    {
        const double fs2 = 96000.0, PI = 3.14159265358979;
        const int M = 9600, skip = 2400;
        std::vector<double> saw(M);
        for (int n = 0; n < M; ++n) {
            double v = 0;
            for (int h = 1; h * 220.0 < 20000.0; ++h) v += std::sin(2.0 * PI * h * 220.0 * n / fs2) / h;
            saw[n] = v * (2.0 / PI);
        }
        double ss = 0;
        for (int n = 0; n < M; ++n) ss += saw[n] * saw[n];
        const double sawRms = std::sqrt(ss / M);
        struct BQ { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double t(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
        auto kw = [&](BQ& s1, BQ& s2) {
            double K = std::tan(PI * 1681.974450955533 / fs2), Q = 0.7071752369554196;
            const double Vh = std::pow(10.0, 3.999843853973347 / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
            double a0 = 1.0 + K / Q + K * K;
            s1 = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
            K = std::tan(PI * 38.13547087602444 / fs2); Q = 0.5003270373238773;
            a0 = 1.0 + K / Q + K * K;
            s2 = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
        };
        const double g9 = std::tan(PI * 9000.0 / fs2), G9 = g9 / (1.0 + g9);
        for (int i = 0; i <= 100; ++i) {
            const double u = std::pow(10.0, (i - 60) / 20.0) / sawRms;
            BQ a1, a2, b1, b2;
            kw(a1, a2); kw(b1, b2);
            double ein = 0, eout = 0, lpS = 0, dcX = 0, dcY = 0;
            const double R = 1.0 - 2.0 * PI * 10.0 / fs2;
            for (int n = 0; n < M; ++n) {
                const double x = u * saw[n];
                double y = std::tanh(x + 0.2) - std::tanh(0.2);
                const double d = y - dcX + R * dcY; dcX = y; dcY = d; y = d;
                const double v = G9 * (y - lpS); y = v + lpS; lpS = y + v;
                const double ki = a2.t(a1.t(x)), ko = b2.t(b1.t(y));
                if (n >= skip) { ein += ki * ki; eout += ko * ko; }
            }
            fxCompTab_[i] = (float)std::sqrt(eout / std::max(ein, 1e-30));
        }
    }
}

void Engine::prepare(double fs, int) {
    fs_ = fs > 1000 ? fs : 48000.0;
    uiFs_.store(fs_, std::memory_order_relaxed);
    invFs_ = (float)(1.0 / fs_);
    const float f = (float)fs_;
    for (auto& v : v_) {
        v.amp.setSampleRate(f); v.mod.setSampleRate(f);
        for (auto& e : v.opEnv) e.setSampleRate(f);
        v.amp.setCurves(0.3f, 0.001f);
        v.mod.setCurves(0.3f, 0.001f);
        v.lfo.setSampleRate(f);
        v.vib.setSampleRate(f);
        v.vib.setShape(Lfo::Sine); v.vib.setRateHz(5.5f); v.vib.setFadeIn(0.3f);
        v.fm.setSampleRate(2.0f * f);
    }
    glfo_.setSampleRate(f);
    for (int i = 0; i < kNumParams; ++i) sm_[i].setTime(0.02f, f);
    chorus_.prepare(f);
    delay_.prepare(f, 4.0f);
    delay_.setPingPong(true);
    delay_.setMix(1.0f);
    delay_.setDamping(0.49f);
    reverb_.prepare(f);
    reverb_.setType(Reverb::Plate);
    reverb_.setMix(1.0f);
    reverb_.setModulation(0.5f);
    reverb_.setDiffusion(0.8f);
    reverb_.setWidth(1.0f);
    drive_.prepare(f);
    stealLen_ = std::max(16, (int)(0.002 * fs_));
    applyPatch(patchIdx_, patchFull_);
    reset();
}

void Engine::reset() {
    for (int i = 0; i < kMaxVoices; ++i) {
        v_[i].rng.setSeed(0x9E3779B9u * (uint32_t)(i + 1) + 12345u);
        v_[i].rngR.setSeed(0x7F4A7C15u * (uint32_t)(i + 1) + 777u);
        v_[i].lfo.seed(0xBEEF00u + (uint32_t)i * 7919u);
        // twice: an LFO remembers its last two random values, and those come from what played before
        v_[i].lfo.retrigger(0);
        v_[i].lfo.seed(0xBEEF00u + (uint32_t)i * 7919u);
        v_[i].lfo.retrigger(0);
    }
    for (int k = 0; k < 2; ++k) { glfo_.seed(0x51A5EEDu); glfo_.retrigger(0); }
    freeBeats_ = 0;
    serial_ = 0;
    for (auto& v : v_) {
        v.on = false; v.pending = false; v.killed = false; v.amp.reset(); v.mod.reset();
        for (auto& e : v.opEnv) e.reset();
    }
    alloc_.reset();
    alloc_.setMode(P_->vmode == V_POLY ? VoiceAllocator<kMaxVoices>::Mode::Poly
                                        : (P_->vmode == V_MONO ? VoiceAllocator<kMaxVoices>::Mode::Mono
                                                                : VoiceAllocator<kMaxVoices>::Mode::Legato));
    alloc_.setMaxVoices(P_->poly);
    arpClear();
    arp_.sounding = -1;
    arp_.pos = 0;
    pedal_ = false;
    bend_ = bendSm_ = 0;
    mw_ = mwSm_ = 0;
    press_ = 0; cc74_ = 0;
    expr_ = exprSm_ = 1;
    wasPlaying_ = false;
    chorus_.reset(); delay_.reset(); reverb_.reset(); drive_.reset();
    for (auto& s : lcS_) s.reset();
    msS_.reset();
    shelfHp_[0].reset(); shelfHp_[1].reset();
    rvS_[0].reset(); rvS_[1].reset();
    revIdle_ = dlyIdle_ = 1LL << 40;
    agIn_ = agIn1_ = agOn_ = 0; ag_ = 1;
    pumpG_ = gateG_ = 1;
    outGain_ = -1.0f;   // snap to the volume target on the next block
    for (auto& v : v_) { v.panL = v.panR = 1.0f; v.lfoVal = 1.0f; v.nLpS[0] = v.nLpS[1] = v.nLpS2[0] = v.nLpS2[1] = 0; }
    driveMix_ = -1.0f;            // take the target at once
    swState_ = 0; swGain_ = 1; numDeferred_ = 0;
    limEnv_ = 0; limMaxGrDb = 0;
    quiet_ = 0;
    lastNote_ = -1;
    activeVoices.store(0);
    needSnap_ = true;
    silentSamples_ = 1LL << 40;   // FX are cleared: nothing to ring out
    for (auto& x : scope) x.store(0.0f, std::memory_order_relaxed);
    for (auto& x : uiVoice) x.store(0, std::memory_order_relaxed);
    uiPump.store(1.0f); uiLimit.store(0.0f);
    outPeak.store(0.0f);
}

int Engine::voicesSounding() const {
    int c = 0;
    for (const auto& v : v_) c += v.on ? 1 : 0;
    return c;
}

// ---------------------------------------------------------------- macro helpers
float Engine::attackFor(const Patch& p, float a0, float m, double bpm, bool rise) {
    if (rise && p.riseBars) {
        static const float bars[4] = {1, 2, 4, 8};
        const int i = std::min(3, (int)(m * 4.0f));
        return bars[i] * 4.0f * 60.0f / (float)(bpm > 1 ? bpm : 120);
    }
    const float lo = 0.0005f;
    a0 = std::max(a0, lo);
    if (m <= 0.5f) return lo * std::pow(a0 / lo, 2.0f * m);
    const float amax = clampf(8.0f * a0, 1.5f, 8.0f);
    return a0 * std::pow(amax / a0, 2.0f * m - 1.0f);
}
float Engine::snapFor(const Patch& p, float m) {
    return p.full && !p.riseBars && p.amp.a <= 0.012f ? std::max(0.0f, 1.0f - 2.0f * m) : 0.0f;
}
float Engine::driveDbFor(const Patch& p, float m) {
    const float db = m < 0.005f ? 0.0f : 36.0f * std::pow(m, 1.5f);
    return p.full ? db : std::min(18.0f, db * p.preShare) + std::min(30.0f, db * (1.0f - p.preShare));
}
float Engine::lengthFactor(float m) {
    return m <= 0.5f ? std::pow(0.15f, 1.0f - 2.0f * m) : std::pow(6.0f, 2.0f * m - 1.0f);
}
float Engine::cutoffAtC4(const Patch& p, float m) {
    return clampf(p.cutoff * std::exp2((m - 0.5f) * 72.0f / 12.0f), 20.0f, 20000.0f);
}
float Engine::outerCents(const Patch& p, const Osc& o, float m) {
    (void)p;
    if (o.fixedCt > 0) return o.fixedCt * 2.0f * m;
    const float d = clampf(o.detune * (0.15f + 1.7f * m), 0.0f, 0.85f);
    const float dc = Supersaw::detuneCurve(d);
    return 1200.0f * std::log2(1.0f + kOff[6] * dc);
}

// ---------------------------------------------------------------- patch
void Engine::applyPatch(int idx, bool full) {
    patchIdx_ = wantPatch_ = idx;
    patchFull_ = wantFull_ = full;
    P_ = &patch(idx, full);
    const Patch& p = *P_;
    const float f = (float)fs_;
    for (auto& v : v_) {
        v.on = false; v.pending = false; v.killed = false;
        v.amp.reset(); v.mod.reset();
        for (auto& e : v.opEnv) e.reset();
        auto setupUni = [&](UniOsc& u, const Osc& o) {
            u.n = std::min(7, std::max(1, o.n));
            u.pulse = o.type == O_PULSE;
            for (int i = 0; i < u.n; ++i) { u.off[i] = kOff[kSel[u.n][i]]; u.ratio[i] = 1; }
        };
        auto setupWt = [&](UniWt& u, const Osc& o) {
            u.n = std::min(5, std::max(1, o.n));
            for (int i = 0; i < u.n; ++i) {
                u.off[i] = kOff[kSel[u.n][i]];
                u.ratio[i] = 1;
                u.o[i].setBank(&wavetable(o.table));
            }
        };
        setupUni(v.sa, p.a); setupUni(v.sb, p.b);
        setupWt(v.wa, p.a); setupWt(v.wb, p.b);
        v.lastWidthA = v.lastWidthB = -1;
        v.fm.setAlgorithm(p.fm.alg);
        for (int i = 0; i < 4; ++i) {
            v.fm.setRatio(i, p.fm.op[i].ratio * centsToRatio(p.fm.op[i].detCt));
            v.fm.setDetuneHz(i, 0);
            v.opEnv[i].setCurves(0.3f, 0.001f);
        }
        v.fm.setFeedback(p.fm.fbRad / kTwoPi);
        v.lfo.setShape((Lfo::Shape)p.l1.shape);
        v.lfo.setSync(p.l1.beats > 0, p.l1.beats > 0 ? p.l1.beats : 1.0f);
        v.lfo.setRateHz(p.l1.hz);
        v.lfo.setFadeIn(p.l1.fade);
        for (auto& e : v.envKey) e = -1;
        for (auto& k : v.opKey) k[0] = k[1] = k[2] = -1;
    }
    glfo_.setShape((Lfo::Shape)p.l1.shape);
    glfo_.setSync(p.l1.beats > 0, p.l1.beats > 0 ? p.l1.beats : 1.0f);
    glfo_.setRateHz(p.l1.hz);
    glfo_.setFadeIn(0);
    glfo_.retrigger(0);
    alloc_.reset();
    alloc_.setMode(p.vmode == V_POLY ? VoiceAllocator<kMaxVoices>::Mode::Poly
                                     : (p.vmode == V_MONO ? VoiceAllocator<kMaxVoices>::Mode::Mono
                                                          : VoiceAllocator<kMaxVoices>::Mode::Legato));
    alloc_.setMaxVoices(p.poly);
    if (pedal_ && p.arp == A_OFF) alloc_.sustainPedal(true, vev_);
    arpClear();
    arp_.sounding = -1;
    arp_.pos = 0;
    lastNote_ = -1;
    // FX
    reverb_.setSize(p.revSize);
    reverb_.setDamping(p.revDamp);
    reverb_.setPreDelay(p.revPre);
    reverb_.setDecay(p.revDecay);
    revDecaySet_ = p.revDecay;
    reverb_.reset();
    delay_.setFeedback(p.dlyFb);
    delay_.reset();
    chorus_.reset();
    drive_.reset();
    float g = std::tan(kPi * clampf(p.lowCut, 10.0f, 0.4f * f) / f);
    lcC_.set(g, 1.41421f);
    g = std::tan(kPi * 120.0f / f);
    msC_.set(g, 1.41421f);
    g = std::tan(kPi * (p.monoBass ? 250.0f : 160.0f) / f);
    rvC_.set(g, 1.41421f);
    rvS_[0].reset(); rvS_[1].reset();
    for (auto& s : lcS_) s.reset();
    msS_.reset();
    shelfHp_[0].setCutoff(6000.0f, f); shelfHp_[1].setCutoff(6000.0f, f);
    shelfHp_[0].reset(); shelfHp_[1].reset();
    pumpG_ = gateG_ = 1;
    agIn_ = agIn1_ = agOn_ = 0; ag_ = 1;
    driveMix_ = -1.0f;
    revIdle_ = dlyIdle_ = 1LL << 40;   // both were cleared above
    // pre-drive compensation for this patch's typical layer level (saw-like test signal)
    {
        auto layerRms = [](const Osc& o) {
            switch (o.type) {
            case O_SAW: return 0.577f * o.level;
            case O_PULSE: return 2.0f * std::sqrt(o.pw * (1.0f - o.pw)) * o.level;
            case O_WT: return 0.5f * o.level;
            case O_FM: return 0.8f * o.level;
            default: return 0.0f;
            }
        };
        const float ra = layerRms(p.a), rb = layerRms(p.b), rn = 0.6f * p.noiseLevel;
        const float rms = std::max(0.05f, std::sqrt(ra * ra + rb * rb + rn * rn));
        const float amp = rms * 1.7320508f;
        for (int db = 0; db <= 18; ++db) {
            const float g = dbToGain((float)db);
            double si = 0, so = 0;
            for (int i = 0; i < 240; ++i) {
                const float x = amp * (2.0f * ((float)i + 0.5f) / 240.0f - 1.0f);
                const float y = fastTanh(g * x);
                si += (double)x * x; so += (double)y * y;
            }
            preCompTab_[db] = (float)std::sqrt(si / std::max(so, 1e-12));
        }
    }
    for (int i = 0; i < kNumParams; ++i) { sm_[i].snap(); m_[i] = sm_[i].cur; }
}

// ---------------------------------------------------------------- control values
void Engine::computeCtl(const Transport& tr, int offset, int n) {
    const Patch& p = *P_;
    for (int i = 0; i < kNumParams; ++i) m_[i] = sm_[i].next(n);
    const float cMw = 1.0f - std::exp(-(float)n / (0.01f * (float)fs_));
    const float cBend = 1.0f - std::exp(-(float)n / (0.002f * (float)fs_));
    mwSm_ += (wheel() - mwSm_) * cMw;
    bendSm_ += (bend_ - bendSm_) * cBend;
    exprSm_ += (expr_ - exprSm_) * (1.0f - std::exp(-(float)n / (0.015f * (float)fs_)));
    c_.bendSt = bendSm_ * p.bend;
    c_.mw = mwSm_;
    c_.bpm = tr.valid && tr.bpm > 1.0 ? tr.bpm : 120.0;
    c_.playing = tr.valid && tr.playing;
    c_.ppq = tr.ppq + (double)offset * invFs_ * c_.bpm / 60.0;

    // BRIGHT
    // CC74 (brightness on many controllers) moves it by up to +-24 st
    const float b = p.full && cc74_ != 0.0f ? clampf(m_[kBright] + cc74_ / 3.0f, 0.0f, 1.0f) : m_[kBright];
    c_.cutSt = (b - 0.5f) * 72.0f;
    c_.fmBright = std::exp2((b - 0.5f) * 2.0f);
    c_.shelfDb = p.shelfDb + (b > 0.8f ? (b - 0.8f) / 0.2f * 3.0f : 0.0f);
    if (p.full && (p.fmode == F_LP12 || p.fmode == F_LP24)) {
        // where the filter is wide open (20 kHz) the shelf takes over, so that the top of the knob is never dead
        const float open = 0.5f + std::log2(20000.0f / p.cutoff) / 6.0f;
        if (b > open) c_.shelfDb = std::max(c_.shelfDb, p.shelfDb + 6.0f * (b - open) / std::max(0.05f, 1.0f - open));
    }
    // SPREAD
    const float s = m_[kSpread];
    c_.dEffA = clampf(p.a.detune * (0.15f + 1.7f * s), 0.0f, 0.85f);
    c_.dEffB = clampf(p.b.detune * (0.15f + 1.7f * s), 0.0f, 0.85f);
    c_.widthA = std::min(1.0f, p.a.width * 2.0f * s);
    c_.widthB = std::min(1.0f, p.b.width * 2.0f * s);
    c_.fixedScale = 2.0f * s;
    const bool unison = p.a.n > 1 || p.b.n > 1;
    c_.chorusMix = unison ? p.chorus * (0.5f + s) : clampf(p.chorus * 2.0f * s + 0.45f * std::max(0.0f, 2.0f * s - 1.0f), 0.0f, 0.7f);
    if (p.spreadFromZero) c_.chorusMix = 0.6f * s;
    // per-note pan only for poly non-unison patches (keys); mono leads / basses stay centred
    c_.panSpread = (unison || p.vmode != V_POLY || p.monoBass) ? 0.0f : 0.4f * s;
    // MOTION
    const float mo = m_[kMotion];
    c_.motion = std::pow(mo, 1.3f);
    c_.gate = p.arpGateMotion ? 0.1f + 0.9f * mo : p.arpGate;
    // DRIVE
    const float dr = m_[kDrive];
    const float driveDb = dr < 0.005f ? 0.0f : 36.0f * std::pow(dr, 1.5f);
    const float pre = std::min(18.0f, driveDb * p.preShare);
    // FULL: what the pre-filter stage cannot take goes on to the drive behind the voices
    const float fx = p.full ? driveDb - pre : std::min(30.0f, driveDb * (1.0f - p.preShare));
    const float subDb = p.subDrive * driveDb;
    c_.subG0 = c_.subG; c_.subMix0 = c_.subMix;
    c_.subG = dbToGain(subDb);
    c_.subMix = clampf(subDb / 1.5f, 0.0f, 1.0f);
    if (n == 0) { c_.subG0 = c_.subG; c_.subMix0 = c_.subMix; }
    c_.preG = dbToGain(pre);
    c_.preComp = pre > 0.0f ? interpTab(preCompTab_, 19, pre) : 1.0f;

    c_.fxDb = fx;
    c_.fxWet = clampf(fx / 1.5f, 0.0f, 1.0f);

    // ATTACK / LENGTH
    const float at = m_[kAttack];
    c_.atk = attackFor(p, p.amp.a, at, c_.bpm, false);
    c_.matk = attackFor(p, p.mod.a, at, c_.bpm, false);
    c_.rise = p.riseBars ? attackFor(p, 0, at, c_.bpm, true) : 0.0f;
    // FULL: on patches that already start at once, the lower half adds a transient instead
    c_.snap = snapFor(p, at);
    c_.touch = m_[kTouch];
    if (p.riseBars) c_.matk = c_.rise;
    const float lf = lengthFactor(m_[kLength]);
    c_.decF = (p.lenMode & LEN_D) ? lf : 1.0f;
    c_.relF = (p.lenMode & LEN_R) ? lf : 1.0f;
    // SPACE
    const float sp = m_[kSpace];
    c_.revMix = 0.4f * std::pow(sp, 1.5f);
    // echo send: first echo about -12 dB re dry at SPACE 0.55 for dlyRatio 1 (design 3: 0.5 m^1.5 scale)
    c_.dlyMix = std::min(0.35f, 0.8f * p.dlyRatio * std::pow(sp, 1.5f));
    c_.dryG = 1.0f - (p.monoBass ? 0.1f : 0.4f) * sp * sp - 0.4f * c_.dlyMix * sp;
    c_.revDecay = p.revDecay * (sp > 0.7f ? 1.0f + 0.25f * (sp - 0.7f) / 0.3f : 1.0f);
    c_.morph = m_[kMorph];
    c_.glideC = p.glide > 0 ? 1.0f - std::exp(-(float)n / (p.glide / 3.0f * (float)fs_)) : 1.0f;

    lastDetuneEffA = c_.dEffA;
    lastOuterCentsA = outerCents(p, p.a, s);
    lastAttackSec = c_.atk;
    lastDecaySec = p.amp.d * c_.decF;
    lastReleaseSec = p.amp.r * c_.relF;
    lastRiseSec = c_.rise;
}

// ---------------------------------------------------------------- voice parameters
void Engine::updateVoiceParams(Voice& v) {
    const Patch& p = *P_;
    auto clampT = [](float t) { return clampf(t, 0.003f, 12.0f); };
    const float k[6] = {c_.atk, clampT(p.amp.d * c_.decF), clampT(p.amp.r * c_.relF),
                        c_.matk, clampT(p.mod.d * c_.decF), clampT(p.mod.r * c_.relF)};
    auto diff = [](float a, float b) { return std::fabs(a - b) > 0.002f * std::fabs(b) + 1e-6f; };
    if (diff(k[0], v.envKey[0]) || diff(k[1], v.envKey[1]) || diff(k[2], v.envKey[2])) {
        v.amp.setParams(k[0], k[1], p.amp.s, k[2]);
        v.envKey[0] = k[0]; v.envKey[1] = k[1]; v.envKey[2] = k[2];
    }
    if (diff(k[3], v.envKey[3]) || diff(k[4], v.envKey[4]) || diff(k[5], v.envKey[5])) {
        v.mod.setParams(k[3], k[4], p.mod.s, k[5]);
        v.envKey[3] = k[3]; v.envKey[4] = k[4]; v.envKey[5] = k[5];
    }
    if (p.a.type == O_FM || p.b.type == O_FM) {
        const float rsF = std::exp2(-p.fm.rs * (float)(v.note - 60) / 24.0f);
        for (int i = 0; i < 4; ++i) {
            const FmOpP& o = p.fm.op[i];
            const float a = clampf(o.a * rsF, 0.0005f, 10.0f);
            const float d = clampf(o.d * rsF * c_.decF, 0.003f, p.fm.maxT);
            const float r = clampf(o.r * rsF * c_.relF, 0.003f, p.fm.maxT);
            if (diff(a, v.opKey[i][0]) || diff(d, v.opKey[i][1]) || diff(r, v.opKey[i][2])) {
                v.opEnv[i].setParams(a, d, o.s, r);
                v.opKey[i][0] = a; v.opKey[i][1] = d; v.opKey[i][2] = r;
            }
        }
    }
}

// ---------------------------------------------------------------- voice start / stop
// Random start phases of a detuned stack sometimes cancel the lowest partials of a short note, more on one
// side than on the other (measured on TRANCE PLUCK: 3.8 dB from hit to hit, 3.7 dB left to right). So draw a few
// sets and keep the one whose first 0.2 s come closest to the average level on both sides, without lining up to a spike
// at the start (four such notes at once would push the limiter).
void Engine::balancePhases(UniOsc& u, float f0, Rng& rng) {
    constexpr int kTries = 12, kHarm = 5, kTimes = 5, kPoints = 24;
    static constexpr float at[kTimes] = {0.005f, 0.03f, 0.07f, 0.13f, 0.2f}, tw[kTimes] = {2.0f, 1.5f, 1.2f, 0.9f, 0.6f};
    float best[UniOsc::kMax] = {}, bestErr = 1e9f, eL = 0, eR = 0;
    for (int i = 0; i < u.n; ++i) { eL += u.gl[i] * u.gl[i]; eR += u.gr[i] * u.gr[i]; }
    float hpRe[kHarm], hpIm[kHarm];
    for (int h = 0; h < kHarm; ++h) {   // H = -x^2 / (1 - x^2 + j k x), x = f / 120 Hz
        const float x = f0 * (float)(h + 1) / 120.0f, a = 1.0f - x * x, b = kSqrt2 * x, q = -x * x / (a * a + b * b);
        hpRe[h] = q * a; hpIm[h] = -q * b;
    }
    for (int t = 0; t < kTries; ++t) {
        float ph[UniOsc::kMax], sumL = 0, sumR = 0, wsum = 0;
        for (int i = 0; i < u.n; ++i) ph[i] = u.off[i] == 0.0f ? u.ph[i] : rng.uniform();
        for (int k = 0; k < kTimes; ++k) {
            float cl[kHarm] = {}, sl[kHarm] = {}, cr[kHarm] = {}, sr[kHarm] = {};
            for (int i = 0; i < u.n; ++i) {
                float p = ph[i] + f0 * (u.ratio[i] - 1.0f) * at[k];
                p -= std::floor(p);
                const float s1 = fastSin2Pi(p), c1 = fastSin2Pi(p < 0.75f ? p + 0.25f : p - 0.75f);
                float s = s1, c = c1;
                for (int h = 0; h < kHarm; ++h) {
                    cl[h] += u.gl[i] * c; sl[h] += u.gl[i] * s; cr[h] += u.gr[i] * c; sr[h] += u.gr[i] * s;
                    const float c2 = c * c1 - s * s1;
                    s = s * c1 + c * s1; c = c2;
                }
            }
            for (int h = 0; h < kHarm; ++h) {
                const float w = tw[k] / (float)((h + 1) * (h + 1));
                // the side high-pass at the output takes level from the side and turns its phase
                const float mc = 0.5f * (cl[h] + cr[h]), ms = 0.5f * (sl[h] + sr[h]), dc = 0.5f * (cl[h] - cr[h]), ds = 0.5f * (sl[h] - sr[h]);
                const float sc = dc * hpRe[h] + ds * hpIm[h], ss = ds * hpRe[h] - dc * hpIm[h];
                cl[h] = mc + sc; sl[h] = ms + ss; cr[h] = mc - sc; sr[h] = ms - ss;
                sumL += w * (cl[h] * cl[h] + sl[h] * sl[h]); sumR += w * (cr[h] * cr[h] + sr[h] * sr[h]); wsum += w;
            }
        }
        const float dl = std::log(sumL / (wsum * eL) + 1e-6f), dr = std::log(sumR / (wsum * eR) + 1e-6f);
        float pk = 0, start = 0;
        for (int k = 0; k < kPoints; ++k) {
            float l = 0, r = 0;
            for (int i = 0; i < u.n; ++i) {
                float p = ph[i] + (float)k * (1.0f / kPoints);
                p -= std::floor(p);
                l += u.gl[i] * (2.0f * p - 1.0f); r += u.gr[i] * (2.0f * p - 1.0f);
            }
            pk = std::max(pk, std::max(l * l / eL, r * r / eR));
            if (k == 0) start = pk;   // the note fades in over 0.5 ms: begin near zero
        }
        // peak against the one a single saw of the same power would have: 1.8 is normal for a random stack
        const float spike = std::max(0.0f, 0.5f * std::log(pk / 3.2f + 1e-6f));
        const float err = std::fabs(dl + dr) + 1.5f * std::fabs(dl - dr) + 4.0f * spike + 0.5f * start;
        if (err < bestErr) { bestErr = err; for (int i = 0; i < u.n; ++i) best[i] = ph[i]; }
        if (bestErr < 0.35f) break;   // about 1 dB: good enough, and a chord costs less
    }
    for (int i = 0; i < u.n; ++i) u.ph[i] = best[i];
}

void Engine::startVoice(Voice& v, int note, float vel, bool, int prevNote) {
    const Patch& p = *P_;
    v.on = true;
    v.pending = false;
    v.killed = false;
    v.pendingRelease = false;
    v.relLeft = v.late = 0;
    v.fade = 0;
    v.note = note;
    v.vel = vel;
    v.velGain = 1.0f - p.velSens * (1.0f - vel * vel);
    v.noteTgt = (float)note;
    // poly portamento glides from the last played note; mono glides only on legato events
    const int from = p.vmode == V_POLY && p.glide > 0 ? (prevNote >= 0 ? prevNote : lastNote_) : -1;
    v.noteCur = from >= 0 ? (float)from : (float)note;
    v.lfoVal = 1.0f;
    v.serial = ++serial_;
    // oscillators: random side phases (free-running feel), centre at 0 for percussive patches
    auto startUni = [&](UniOsc& u, const Osc& o) {
        for (int i = 0; i < u.n; ++i) {
            const bool centre = u.off[i] == 0.0f || u.n == 1;
            // phase-reset saws start at their zero crossing (no onset step), pulses at the edge
            u.ph[i] = (centre && o.phaseReset) ? (u.pulse ? 0.0f : 0.5f) : v.rng.uniform();
        }
        if (p.keySeeds && o.phaseReset && u.n > 1) {
            // every key has its own fixed set, picked by measuring the finished sound (see prism_patches.h)
            Rng key;
            key.setSeed((uint32_t)p.keySeeds[note & 127] * 0x9E3779B9u + (uint32_t)note + 1u);
            for (int i = 0; i < u.n; ++i) if (u.off[i] != 0.0f) u.ph[i] = key.uniform();
        } else if (o.phaseReset && u.n > 1 && p.vmode == V_POLY) {
            // the gains and detune of this note, so that the choice is made for what will sound
            const float s = m_[kSpread], dc = Supersaw::detuneCurve(clampf(o.detune * (0.15f + 1.7f * s), 0.0f, 0.85f));
            for (int i = 0; i < u.n; ++i) u.ratio[i] = 1.0f + u.off[i] * dc;
            setupGains(u, o, o.mix, std::min(1.0f, o.width * 2.0f * s));
            balancePhases(u, fastMidiToHz((float)note + o.semi), v.rng);
        }
        for (int i = 0; i < u.n; ++i) u.hi[i] = u.ph[i] < o.pw;
        u.bl.clear(); u.br.clear();
    };
    auto startWt = [&](UniWt& u, const Osc& o) {
        for (int i = 0; i < u.n; ++i) {
            const bool centre = u.off[i] == 0.0f || u.n == 1;
            u.o[i].reset((centre && o.phaseReset) ? 0.0f : v.rng.uniform());
        }
    };
    startUni(v.sa, p.a); startUni(v.sb, p.b);
    startWt(v.wa, p.a); startWt(v.wb, p.b);
    v.fm.reset();
    v.fmDn.reset();
    v.subPh = 0;
    v.nEnv = 1;
    for (int c = 0; c < 2; ++c) {
        v.nLpS[c] = v.nLpS2[c] = 0;
        v.f1[c].reset(); v.f2[c].reset(); v.hpA[c].reset(); v.hpB[c].reset(); v.preOs[c].reset();
        for (auto& nt : v.nt) nt[c].reset();
    }
    v.age = 0;
    v.velCur = vel;
    v.subTouch = subTouchDb(vel);
    v.gCur = -1;
    v.fromLeft = 0;
    v.peT = 0;
    v.lfo.retrigger(0);
    v.lfoTurn = 0;
    v.vib.retrigger(0);
    v.lastWidthA = v.lastWidthB = -1;
    for (auto& e : v.envKey) e = -1;
    for (auto& k : v.opKey) k[0] = k[1] = k[2] = -1;
    updateVoiceParams(v);
    v.amp.noteOn(true);
    v.mod.noteOn(true);
    for (int i = 0; i < 4; ++i) {
        v.opEnv[i].noteOn(true);
        v.opVel[i] = dbToGain(-p.fm.op[i].vsDb * (1.0f - vel));
        v.opKs[i] = dbToGain(p.fm.op[i].ksDb * std::max(0.0f, (float)(note - 60) / 12.0f));
        v.opGain[i] = v.opVel[i] * v.opKs[i];
        v.opVelNow[i] = -1;
    }
    driveOnset(v);
    lastNote_ = note;
}

// what playing strength, BRIGHT and MORPH add to the drive of the sub (dB)
float Engine::subTouchDb(float vel) const {
    const Patch& p = *P_;
    if (!p.full || p.subDrive <= 0) return 0.0f;
    return 24.0f * m_[kTouch] * (vel - kVelRef) + c_.cutSt / 3.0f + p.subMorphDb * (2.0f * m_[kMorph] - 1.0f);
}

// A voice struck again in place goes on with its running phase. The attack (0.5 ms on most basses) then lifts it from
// the level it had fallen to back to the top, in the middle of a wave. On SUB DROP, WOBBLE and REESE, which have few highs
// of their own to cover it, that is a click: there the old level crosses into the new attack.
void Engine::smoothRestrike(Voice& v) {
    if (P_->restrikeTime <= 0) return;
    v.ampFrom = v.ampOut;
    v.fromLeft = v.fromLen = std::max(16, (int)(P_->restrikeTime * (float)fs_));
}

void Engine::softRetrigger(Voice& v, int note, float vel) {
    const Patch& p = *P_;
    smoothRestrike(v);
    v.relLeft = v.late = 0;
    v.note = note;
    v.noteTgt = (float)note;
    v.noteCur = (float)note;
    v.vel = vel;
    v.velGain = 1.0f - p.velSens * (1.0f - vel * vel);
    v.age = 0;
    driveOnset(v);
    v.peT = 0;
    if (!p.l1.global) { v.lfo.retrigger(0); v.lfoTurn = 0; }
    updateVoiceParams(v);
    v.amp.noteOn(false);
    v.mod.noteOn(false);
    for (int i = 0; i < 4; ++i) {
        v.opEnv[i].noteOn(false);
        v.opVel[i] = dbToGain(-p.fm.op[i].vsDb * (1.0f - vel));
        v.opKs[i] = dbToGain(p.fm.op[i].ksDb * std::max(0.0f, (float)(note - 60) / 12.0f));
    }
    lastNote_ = note;
}

void Engine::releaseVoice(Voice& v) {
    if (v.pending) { v.pendingRelease = true; v.heldFor = std::max(1, v.late); return; }
    if (v.late > 0) { v.relLeft = v.late; v.late = 0; return; }
    v.relLeft = 0;
    v.amp.noteOff();
    v.mod.noteOff();
    for (auto& e : v.opEnv) e.noteOff();
}

void Engine::restrike(Voice& v, float vel) {
    const Patch& p = *P_;
    smoothRestrike(v);
    v.vel = vel;
    v.velGain = 1.0f - p.velSens * (1.0f - vel * vel);
    v.age = 0;
    driveOnset(v);
    updateVoiceParams(v);
    v.amp.noteOn(false);
    v.mod.noteOn(false);
}

// The level follower of DRIVE has to be fast where a note starts from silence. Under a held chord that would make the
// whole chord jump, so the new note only counts by its share of what sounds.
void Engine::driveOnset(const Voice& nv) {
    const Patch& p = *P_;
    const bool fm = p.a.type == O_FM;
    float others = 0;
    for (const auto& v : v_) {
        if (!v.on || &v == &nv) continue;
        float g = v.amp.level() * v.velGain;
        if (fm) g *= std::max(v.opEnv[0].level(), p.fm.alg == 3 ? v.opEnv[2].level() : 0.0f);
        others += g * g;
    }
    const float own = nv.velGain * nv.velGain;
    agOn_ = std::max(agOn_, own / (own + others + 1e-9f));
}

void Engine::applyVoiceEvents(int n, bool newKey) {
    const Patch& p = *P_;
    for (int i = 0; i < n; ++i) {
        const VoiceEvent& e = vev_[i];
        Voice& v = v_[e.voice];
        switch (e.type) {
        case VoiceEvent::Start:
            if (!v.on) {
                startVoice(v, e.note, e.velocity, true, e.prevNote);
            } else if (p.vmode != V_POLY) {
                softRetrigger(v, e.note, e.velocity);
            } else if (v.note == e.note && !v.pending && !p.keySeeds &&
                       1.0f - p.velSens * (1.0f - e.velocity * e.velocity) > 0.5f * v.velGain) {
                // same key again: retrigger in place. (A much softer one takes the way of a stolen voice below:
                // its new attack would otherwise start at the old level. So do patches with fixed start phases
                // per key: in place the old phases would run on, and equal notes would differ by 6 dB again.)
                softRetrigger(v, e.note, e.velocity);
            } else if (v.amp.level() < 0.002f && !v.pending) {
                startVoice(v, e.note, e.velocity, true, e.prevNote);
            } else {
                // steal: 2 ms fade of the old note, then a fresh start
                if (!v.pending) v.fade = stealLen_;
                v.pending = true;
                v.killed = false;
                v.pendingRelease = false;
                v.relLeft = v.late = 0;
                v.pNote = e.note;
                v.pVel = e.velocity;
            }
            break;
        case VoiceEvent::Legato:
            v.note = e.note;
            v.noteTgt = (float)e.note;
            if (p.glide <= 0) v.noteCur = (float)e.note;
            lastNote_ = e.note;
            // a voice without sustain would fade away under overlapping notes: every new key strikes it again. It only
            // glides, without the pitch envelope. (Going back to a key that is still held is not a new stroke.)
            if (p.amp.s == 0.0f && newKey) restrike(v, e.velocity);
            break;
        case VoiceEvent::Release:
            releaseVoice(v);
            break;
        }
    }
}

void Engine::voiceNoteOn(int note, float vel) { applyVoiceEvents(alloc_.noteOn(note, vel, vev_), true); }
void Engine::voiceNoteOff(int note) { applyVoiceEvents(alloc_.noteOff(note, vev_)); }

void Engine::noteOn(int note, float vel) {
    midiCounter.fetch_add(1, std::memory_order_relaxed);
    if (!c_.playing && voicesSounding() == 0) {   // host stopped: the pump / gate bar starts with the player
        freeBeats_ = 0;
        if (P_->l1.global && P_->l1.beats > 0) glfo_.retrigger(0);
    }
    if (P_->arp != A_OFF) arpNoteOn(note, vel);
    else voiceNoteOn(note, vel);
}
void Engine::noteOff(int note) {
    if (P_->arp != A_OFF) arpNoteOff(note);
    else voiceNoteOff(note);
}

void Engine::allNotesOff(bool hard) {
    applyVoiceEvents(alloc_.allNotesOff(vev_));
    arpClear();
    if (hard) {
        for (auto& v : v_) {
            if (!v.on) continue;
            // a voice inside its steal fade keeps fading, then stops instead of restarting
            if (v.pending) v.killed = true;
            else v.amp.kill(0.002f);
        }
    }
}

void Engine::handleEvent(const MidiEvent& e) {
    const int t = e.type();
    if (t == 0xE0) { bend_ = e.bend(); return; }
    if (t == 0xD0) { press_ = (float)std::min<int>(e.data1, 127) / 127.0f; return; }
    if (t == 0xB0 && e.data1 == 1) { mw_ = e.data2 / 127.0f; return; }
    if (t == 0xB0 && e.data1 == 11) { const float x = e.data2 / 127.0f; expr_ = x * x; if (voicesSounding() == 0) exprSm_ = expr_; return; }
    if (t == 0xB0 && e.data1 == 74) { cc74_ = clampf(((float)e.data2 - 64.0f) / 63.0f, -1.0f, 1.0f); return; }
    if (swState_ == 1) {   // patch switch in progress: replay after the switch
        if (numDeferred_ < 256) deferred_[numDeferred_++] = e;
        return;
    }
    if (t == 0x90 && e.data2 > 0) noteOn(e.data1, e.data2 / 127.0f);
    else if (t == 0x80 || t == 0x90) noteOff(e.data1);
    else if (t == 0xB0) {
        switch (e.data1) {
        case 64: {
            const bool down = e.data2 >= 64;
            if (down == pedal_) break;
            pedal_ = down;
            if (P_->arp != A_OFF) { if (!down) arpPedalUp(); }
            else applyVoiceEvents(alloc_.sustainPedal(down, vev_));
            break;
        }
        case 120:
            allNotesOff(true);
            if (swState_ != 1) { swState_ = 1; swStep_ = 1.0f / (0.002f * (float)fs_); wantPatch_ = patchIdx_; }
            break;
        case 123: allNotesOff(false); break;
        case 121:
            mw_ = 0; bend_ = 0; press_ = 0; expr_ = 1; cc74_ = 0;
            if (pedal_) {
                pedal_ = false;
                if (P_->arp != A_OFF) arpPedalUp();
                else applyVoiceEvents(alloc_.sustainPedal(false, vev_));
            }
            break;
        default: break;
        }
    }
}

// ---------------------------------------------------------------- arpeggiator
void Engine::arpRebuild() {
    struct Key { int note; float vel; } sorted[16];
    const int n = arp_.nHeld;
    for (int i = 0; i < n; ++i) sorted[i] = {arp_.held[i], arp_.heldVel[i]};
    std::sort(sorted, sorted + n, [](const Key& a, const Key& b) { return a.note < b.note; });
    const int oct = std::min(3, P_->arpOct + (P_->mwArpOct && c_.mw > 0.5f ? 1 : 0));
    arp_.octs = oct;
    int len = 0;
    for (int o = 0; o < oct; ++o)
        for (int i = 0; i < n && len < 48; ++i) {
            arp_.seqVel[len] = sorted[i].vel;   // every step plays its own key's velocity
            arp_.seq[len++] = std::min(127, sorted[i].note + 12 * o);
        }
    if (P_->arp == A_UPDOWN && len > 2) {
        for (int i = len - 2; i >= 1 && len < 64; --i) { arp_.seqVel[len] = arp_.seqVel[i]; arp_.seq[len++] = arp_.seq[i]; }
    }
    arp_.seqLen = len;
    if (arp_.pos >= len) arp_.pos = 0;
}
void Engine::arpNoteOn(int note, float vel) {
    for (int i = 0; i < arp_.nHeld; ++i)
        if (arp_.held[i] == note) { arp_.heldSus[i] = false; arp_.heldVel[i] = vel; arpRebuild(); return; }
    if (arp_.nHeld >= 16) return;
    const bool first = arp_.nHeld == 0;
    arp_.held[arp_.nHeld] = note;
    arp_.heldVel[arp_.nHeld] = vel;
    arp_.heldSus[arp_.nHeld] = false;
    ++arp_.nHeld;
    arpRebuild();
    if (first) {
        arp_.running = true;
        arp_.pos = 0;
        if (!c_.playing) arp_.toStep = 0;   // free-running: start right away
        else if (P_->full) {
            // a chord played a little late (up to a quarter step) still gets the step it was meant for
            const double step = arpStepSamples(), gone = step - arp_.toStep;
            if (arp_.toStep > 0.5 && gone > 0 && gone < 0.25 * step) { arp_.late = gone; arp_.toStep = 0; }
        }
    }
}
void Engine::arpNoteOff(int note) {
    int w = 0;
    for (int i = 0; i < arp_.nHeld; ++i) {
        if (arp_.held[i] == note) {
            if (pedal_) { arp_.heldSus[i] = true; }
            else continue;
        }
        arp_.held[w] = arp_.held[i]; arp_.heldVel[w] = arp_.heldVel[i]; arp_.heldSus[w] = arp_.heldSus[i]; ++w;
    }
    arp_.nHeld = w;
    arpRebuild();
    if (arp_.nHeld == 0) arp_.running = false;
}
void Engine::arpPedalUp() {
    int w = 0;
    for (int i = 0; i < arp_.nHeld; ++i) {
        if (arp_.heldSus[i]) continue;
        arp_.held[w] = arp_.held[i]; arp_.heldVel[w] = arp_.heldVel[i]; arp_.heldSus[w] = false; ++w;
    }
    arp_.nHeld = w;
    arpRebuild();
    if (arp_.nHeld == 0) arp_.running = false;
}
void Engine::arpClear() {
    if (arp_.sounding >= 0 && P_ && P_->arp != A_OFF) voiceNoteOff(arp_.sounding);
    arp_.sounding = -1;
    arp_.nHeld = 0;
    arp_.seqLen = 0;
    arp_.running = false;
    arp_.offPending = false;
    arp_.toOff = 0;
    arp_.toStep = 0;
    arp_.late = 0;
    arp_.stepIdx = Arp::kNoStep;
}
double Engine::arpNextEvent() const {
    double t = 1e18;
    if (arp_.running && arp_.seqLen > 0) t = std::min(t, arp_.toStep);
    if (arp_.sounding >= 0 && arp_.offPending) t = std::min(t, arp_.toOff);
    return t;
}
void Engine::arpAdvance(int n) {
    arp_.toStep -= n;
    if (arp_.offPending) arp_.toOff -= n;
    if (!arp_.running) {
        // idle: keep the grid phase while the transport plays, start at once when stopped
        const double stepSamples = arpStepSamples();
        if (c_.playing) { while (arp_.toStep < 0) arp_.toStep += stepSamples; }
        else arp_.toStep = 0;
    }
}
bool Engine::arpFire() {
    const double stepSamples = arpStepSamples();
    if (arp_.sounding >= 0 && arp_.offPending && arp_.toOff <= 0.5) {
        voiceNoteOff(arp_.sounding);
        arp_.sounding = -1;
        arp_.offPending = false;
    }
    if (arp_.running && arp_.seqLen > 0 && arp_.toStep <= 0.5) {
        if (arp_.sounding >= 0) { voiceNoteOff(arp_.sounding); arp_.sounding = -1; arp_.offPending = false; }
        const int note = arp_.seq[arp_.pos % arp_.seqLen];
        const float vel = arp_.seqVel[arp_.pos % arp_.seqLen];
        arp_.pos = (arp_.pos + 1) % arp_.seqLen;
        voiceNoteOn(note, vel);
        arp_.sounding = note;
        arp_.toOff = std::max(1.0, c_.gate * stepSamples);
        arp_.offPending = true;
        arp_.toStep += stepSamples - arp_.late;
        arp_.late = 0;
        if (arp_.toStep < 0.5) arp_.toStep = stepSamples;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- voice rendering
void Engine::renderVoice(Voice& v, int vi, float* L, float* R, float* S, int n) {
    (void)vi;
    const Patch& p = *P_;
    const float fs = (float)fs_;
    updateVoiceParams(v);

    // ---- pitch
    v.noteCur += (v.noteTgt - v.noteCur) * c_.glideC;
    const float slew3 = 1.0f - std::exp(-(float)n * invFs_ / 0.003f);
    v.velCur += (v.vel - v.velCur) * slew3;
    v.age += (float)n * invFs_;
    // ATTACK below the centre (FULL): a short extra kick of brightness and level
    const float snap = c_.snap > 0.0f ? c_.snap * std::exp(-v.age / 0.025f) : 0.0f;
    float mwD[19] = {};
    for (int k = 0; k < 2; ++k) if (p.mw.dest[k] != D_NONE) mwD[p.mw.dest[k]] += p.mw.amt[k] * c_.mw;
    float pe = 0;
    {
        const float T = p.pe.rise ? c_.rise : p.pe.time * (p.pe.lengthScales ? lengthFactor(m_[kLength]) : 1.0f);
        if (T > 0) {
            const float x = clampf(v.peT / T, 0.0f, 1.0f);
            float to = p.pe.to + mwD[D_PEDEPTH];
            if (p.peFloorHz > 0) to = std::max(to, std::min(p.pe.from, 12.0f * std::log2(p.peFloorHz / fastMidiToHz(v.noteCur + p.subSemi))));
            const float e = p.pe.exp ? (1.0f - x) * (1.0f - x) * (1.0f - x) : 1.0f - x;
            pe = to + (p.pe.from - to) * e;
            v.peT += (float)n * invFs_;
        }
    }
    // ---- mod env (control rate)
    float me = 0;
    for (int s = 0; s < n; ++s) me = v.mod.process();
    // ---- LFO1
    float lfoRaw;
    if (p.l1.global) lfoRaw = glfoVal_;
    else {
        float beats = p.l1.beats;
        if (beats > 0) {
            static const float div[4] = {1.0f, 1.5f, 2.0f, 4.0f};
            beats /= div[std::min(3, std::max(0, (int)(mwD[D_LFODIV] * 3.99f)))] * c_.rate;
            v.lfo.setSync(true, beats);
        }
        if (beats <= 0) v.lfo.setRateHz(p.l1.hz * (1.0f + mwD[D_LFORATE]) * (1.0f + p.l1.rateEnv * me));
        v.lfo.beginBlock(c_.bpm, c_.ppq, c_.playing && p.l1.ppqLock);
        const float ph0 = v.lfo.phase();
        lfoRaw = v.lfo.tick(n);
        if (v.lfo.phase() < ph0) v.lfoTurn = (v.lfoTurn + 1) & 3;
    }
    const float lfoV = p.l1.unipolar ? 0.5f * (lfoRaw + 1.0f) : lfoRaw;
    const float depth = c_.motion + mwD[D_LFODEPTH];
    float lD[19] = {};
    for (int k = 0; k < 2; ++k) if (p.l1.dest[k] != D_NONE) lD[p.l1.dest[k]] += p.l1.amt[k] * depth;
    const float vib = mwD[D_VIB] > 0 ? mwD[D_VIB] * 0.01f * v.vib.tick(n) : 0.0f;

    const float pitch = v.noteCur + c_.bendSt + pe + lD[D_PITCH] * lfoV + mwD[D_PITCH] + vib;
    const float morph = c_.morph;

    // ---- layer gains (MORPH / MOTION / MW)
    float levA = 1.0f, levB = 1.0f, levN = p.noiseLevel;
    if (p.morph == MO_BLEND) {
        levB *= 2.0f * morph;
        if (p.morphFade > 0 && morph > 0.5f) {
            const float x = p.morphFade * (2.0f * morph - 1.0f);
            levB *= 1.0f + x; levA *= 1.0f - 0.6f * x;
        }
    }
    if (p.morph == MO_ALEVEL) levA *= 2.0f * morph;
    if (p.morph == MO_NOISE) { levN *= kSqrt2 * std::sin(morph * kHalfPi); levA *= kSqrt2 * std::cos(morph * kHalfPi); }
    levA *= std::max(0.0f, 1.0f + lD[D_ALEVEL] * lfoV + mwD[D_ALEVEL]);
    if (p.morphEven) {   // two unrelated layers: keep the sum of their powers
        auto power = [](const Osc& o) { return o.level * o.level * (o.type == O_PULSE ? 4.0f * o.pw * (1.0f - o.pw) : 0.333f); };
        const float wa = power(p.a), wb = power(p.b);
        const float g = std::sqrt((wa + wb) / std::max(0.01f, wa * levA * levA + wb * levB * levB));
        levA *= g; levB *= g;
    }
    if (p.morphLevelDb != 0) { const float g = dbToGain(-p.morphLevelDb * (2.0f * morph - 1.0f)); levA *= g; levB *= g; }

    float aL[kCtl], aR[kCtl], bL[kCtl], bR[kCtl];
    std::memset(aL, 0, sizeof aL); std::memset(aR, 0, sizeof aR);
    std::memset(bL, 0, sizeof bL); std::memset(bR, 0, sizeof bR);

    float wtMorph = p.morph == MO_WTPOS ? (morph - 0.5f) * p.morphRange : 0.0f;
    if (p.full && p.morph == MO_WTPOS) {
        // keep both halves of the knob inside the table; what one side lacks goes to the other
        const float pos0 = p.a.type == O_WT ? p.a.pos : p.b.pos;
        const float up = std::min(1.0f - pos0, std::max(0.5f * p.morphRange, p.morphRange - pos0));
        const float dn = std::min(pos0, std::max(0.5f * p.morphRange, p.morphRange - (1.0f - pos0)));
        // where the patch sits at the start of the table there is no lower half: the whole knob goes up
        wtMorph = p.defMorph <= 0.0f ? morph * std::min(1.0f - pos0, p.morphRange) : (2.0f * morph - 1.0f) * (morph > 0.5f ? up : dn);
    }
    const float wtMod = wtMorph + lD[D_WTPOS] * lfoV + mwD[D_WTPOS] + p.meWt * me;
    const float pwLfo = lD[D_PWM] * lfoV + p.mePwm * me;
    const float mixMod = p.morphMix * (morph - 0.5f);

    auto renderLayer = [&](const Osc& o, UniOsc& u, UniWt& w, float dEff, float width, float& lastWidth,
                           float* oL, float* oR, float lev) {
        if (o.type == O_OFF || lev <= 0.0f) return false;
        float pw = o.pw;
        if (o.type == O_PULSE && p.morph == MO_PWM) {
            if (!p.full) pw += (morph - 0.5f) * 0.8f;
            else {
                // width 50 % and 50 % -+ x sound alike, so go one way only: hollow at the bottom (or, for a layer
                // that already is a square, faded out), thin and nasal at the top, at an even level
                const float x = 2.0f * morph - 1.0f;
                if (x > 0) pw += (0.06f - pw) * x;
                else if (std::fabs(pw - 0.5f) < 0.01f) lev *= 1.0f + x;
                else pw -= (0.5f - pw) * x;
                lev *= std::min(1.8f, std::sqrt(o.pw * (1.0f - o.pw) / (pw * (1.0f - pw))));
                if (lev <= 0.0f) return false;
            }
        }
        const float mix = clampf(o.mix + mixMod, 0.05f, 1.0f);
        const float f0 = fastMidiToHz(pitch + o.semi);
        const float dt = f0 * invFs_;
        if (o.type == O_SAW || o.type == O_PULSE || o.type == O_WT) {
            const int nn = o.type == O_WT ? w.n : u.n;
            float* ratio = o.type == O_WT ? w.ratio : u.ratio;
            const float* off = o.type == O_WT ? w.off : u.off;
            if (o.fixedCt > 0) {
                for (int i = 0; i < nn; ++i) ratio[i] = centsToRatio(o.fixedCt * c_.fixedScale * off[i] / 0.11002313f);
            } else {
                const float dc = Supersaw::detuneCurve(dEff);
                for (int i = 0; i < nn; ++i) ratio[i] = 1.0f + off[i] * dc;
            }
            const float key = width + 4.0f * mix;
            if (std::fabs(key - lastWidth) > 1e-3f) {
                if (o.type == O_WT) setupGains(w, o, mix, width); else setupGains(u, o, mix, width);
                lastWidth = key;
            }
            if (o.type == O_WT) w.render(dt, clampf(o.pos + wtMod, 0.0f, 1.0f), oL, oR, n);
            else u.render(dt, pw + pwLfo, oL, oR, n);
        } else if (o.type == O_FM) {
            // ---- 4-op FM at 2x with a per-voice half-band decimator
            const FmP& fm = p.fm;
            const float fs2 = 2.0f * fs;
            float base[4], base0[4];
            bool ramp = false;
            const float fmMul = 1.0f + lD[D_FMIDX] * lfoV + mwD[D_FMIDX];
            // TOUCH and the ATTACK kick work on the index where there is no filter
            const float fmTouch = p.fmode == F_OFF ? std::exp2(1.6f * c_.touch * (v.velCur - kVelRef)) * (1.0f + 1.2f * snap) : 1.0f;
            for (int i = 0; i < 4; ++i) {
                const FmOpP& op = fm.op[i];
                const bool car = Fm4::isCarrier(fm.alg, i);
                if (car) { base[i] = base0[i] = op.level; continue; }
                v.opGain[i] += (v.opVel[i] * v.opKs[i] - v.opGain[i]) * slew3;
                const float now = v.opGain[i] * fmTouch, last = v.opVelNow[i] < 0.0f ? now : v.opVelNow[i];
                v.opVelNow[i] = now;
                float idx = op.level * v.opGain[i] * fmTouch;
                if (fm.morphMask & (1 << i)) idx *= std::exp2((morph - 0.5f) * 3.0f);
                if (p.fmode == F_OFF && (fm.brightMask & (1 << i))) idx *= c_.fmBright;
                if (fm.lfoMask & (1 << i)) idx *= std::max(0.0f, fmMul);
                // Carson limiter: keep the sideband spread inside the 2x band
                const float fm_ = f0 * op.ratio;
                const int tg = kFmTarget[fm.alg][i];
                const float fc = tg >= 0 ? f0 * fm.op[tg].ratio : f0;
                const float imax = (0.45f * fs2 - fc) / std::max(fm_, 1.0f) - 1.0f;
                // after a strike at another velocity the index moves inside the block too: in steps it would buzz at 6 kHz
                float idx0 = last != now ? idx * last / std::max(now, 1e-9f) : idx;
                if (idx > imax) idx = std::max(0.0f, imax);
                if (idx0 > imax) idx0 = std::max(0.0f, imax);
                if (fm_ > 0.45f * fs2) idx = idx0 = 0.0f;
                base[i] = idx * (1.0f / kTwoPi);   // radians -> cycles
                base0[i] = idx0 * (1.0f / kTwoPi);
                ramp = ramp || base0[i] != base[i];
            }
            const float dtH = 0.5f * dt;
            float lev4[4];
            for (int s = 0; s < n; ++s) {
                const float t = ramp ? (float)(s + 1) / (float)n : 1.0f;
                for (int i = 0; i < 4; ++i) lev4[i] = (ramp ? base0[i] + (base[i] - base0[i]) * t : base[i]) * v.opEnv[i].process();
                const float y0 = v.fm.process(dtH, lev4);
                const float y1 = v.fm.process(dtH, lev4);
                const float y = v.fmDn.down(y0, y1) * o.level * 1.6f;
                oL[s] = y; oR[s] = y;
            }
        }
        // per-layer high-pass (JP-style at f0, or absolute for bass layers)
        const float hpf = std::max(o.hpRatio * f0, o.hpHz);
        if (hpf > 0.0f) {
            SvfC& hc = (&u == &v.sa) ? v.hcA : v.hcB;
            SvfS* hs = (&u == &v.sa) ? v.hpA : v.hpB;
            hc.set(std::tan(kPi * clampf(hpf, 10.0f, 0.4f * fs) * invFs_), 1.41421f);
            for (int s = 0; s < n; ++s) {
                float lp, bp;
                hs[0].tick(hc, oL[s], lp, bp); oL[s] = oL[s] - hc.k * bp - lp;
                hs[1].tick(hc, oR[s], lp, bp); oR[s] = oR[s] - hc.k * bp - lp;
            }
        }
        if (lev != 1.0f) for (int s = 0; s < n; ++s) { oL[s] *= lev; oR[s] *= lev; }
        return true;
    };
    renderLayer(p.a, v.sa, v.wa, c_.dEffA, c_.widthA, v.lastWidthA, aL, aR, levA);
    const bool hasB = renderLayer(p.b, v.sb, v.wb, c_.dEffB, c_.widthB, v.lastWidthB, bL, bR, levB);
    if (hasB) for (int s = 0; s < n; ++s) { aL[s] += bL[s]; aR[s] += bR[s]; }

    // ---- noise
    if (levN > 0.0f) {
        const float g = std::tan(kPi * clampf(p.noiseLp, 100.0f, 0.45f * fs) * invFs_);
        const float G = g / (1.0f + g);
        const float dec = p.noiseDecay > 0 ? std::exp(-6.9f / (p.noiseDecay * fs)) : 1.0f;
        // constant in-band noise density at any sample rate (white noise power spreads over fs/2)
        const float nScale = std::sqrt(fs * (1.0f / 48000.0f));
        // above 48 kHz an extra 20 kHz pole stands in for the Nyquist roll-off of the colour filter
        const bool hiRate = fs > 50000.0f;
        const float g2 = std::tan(kPi * 20000.0f * invFs_), G2 = g2 / (1.0f + g2);
        const int nCh = p.noiseStereo ? 2 : 1;
        for (int s = 0; s < n; ++s) {
            v.nEnv *= dec;
            const float lev = levN * v.nEnv * 1.7f;
            float y[2];
            for (int c = 0; c < nCh; ++c) {
                const float w = (c ? v.rngR : v.rng).bipolar() * nScale;
                const float vv = G * (w - v.nLpS[c]);
                y[c] = vv + v.nLpS[c];
                v.nLpS[c] = flushDenorm(y[c] + vv);
                if (hiRate) {
                    const float v2 = G2 * (y[c] - v.nLpS2[c]);
                    y[c] = v2 + v.nLpS2[c];
                    v.nLpS2[c] = flushDenorm(y[c] + v2);
                }
            }
            if (nCh == 2) { aL[s] += (0.8f * y[0] + 0.6f * y[1]) * lev; aR[s] += (0.8f * y[0] - 0.6f * y[1]) * lev; }
            else { aL[s] += y[0] * lev; aR[s] += y[0] * lev; }
        }
    }

    // ---- pre-filter drive, 2x oversampled. Patches that have this stage always run through it: the resampling
    // filters turn the phase a little, so switching them in with the knob would click.
    if (p.preShare > 0.0f) {
        const float g = c_.preG, comp = c_.preComp;
        const float w = clampf(gainToDb(g) / 1.5f, 0.0f, 1.0f);
        for (int c = 0; c < 2; ++c) {
            float* x = c ? aR : aL;
            for (int s = 0; s < n; ++s) {
                float up[2];
                v.preOs[c].upsample(x[s], up);
                if (w > 0.0f) for (float& u : up) u += w * (fastTanh(g * u) * comp - u);
                x[s] = v.preOs[c].downsample(up);
            }
        }
    }

    // ---- filter
    if (p.fmode != F_OFF) {
        const float res = clampf(p.res + mwD[D_RES], 0.0f, 0.95f);
        const float st = c_.cutSt + (p.envSt + mwD[D_ENVAMT]) * me + p.kt * (v.noteCur + c_.bendSt - 60.0f) +
                         lD[D_CUTOFF] * lfoV + mwD[D_CUTOFF] + p.velSt * (v.velCur - 0.5f) +
                         c_.touch * p.touchSt * (v.velCur - kVelRef) + 12.0f * snap + p.morphCutSt * (2.0f * morph - 1.0f);
        const float fc = clampf(p.cutoff * fastExp2(st * (1.0f / 12.0f)), 20.0f, std::min(20000.0f, 0.45f * fs));
        const float g = std::tan(kPi * fc * invFs_);
        switch (p.fmode) {
        case F_LP12: case F_HP: case F_BP: v.fc1.set(g, 2.0f - 1.98f * res); break;
        case F_LP24: v.fc1.set(g, 1.848f); v.fc2.set(g, 0.765f - 0.745f * res); break;
        case F_LPBP: v.fc1.set(g, 2.0f - 1.9f * res); break;
        default: break;
        }
        for (int c = 0; c < 2; ++c) {
            float* x = c ? aR : aL;
            SvfS& s1 = v.f1[c];
            SvfS& s2 = v.f2[c];
            for (int s = 0; s < n; ++s) {
                float lp, bp;
                s1.tick(v.fc1, x[s], lp, bp);
                switch (p.fmode) {
                case F_LP12: x[s] = lp; break;
                case F_HP: x[s] = x[s] - v.fc1.k * bp - lp; break;
                case F_BP: x[s] = bp * v.fc1.k; break;
                case F_LPBP: x[s] = 0.5f * lp + 0.5f * bp * v.fc1.k * 2.0f; break;
                case F_LP24: { float lp2, bp2; s2.tick(v.fc2, lp, lp2, bp2); x[s] = lp2; break; }
                default: break;
                }
            }
            // bounded resonance: keep the integrators sane at extreme settings
            if (!(std::fabs(s1.ic1) < 50.0f)) s1.reset();
            if (!(std::fabs(s2.ic1) < 50.0f)) s2.reset();
        }
    }
    // ---- swept notch (REESE morph)
    if (p.morph == MO_NOTCH) {
        const float nd = clampf(morph + mwD[D_NOTCH], 0.0f, 1.0f);
        if (nd > 0.001f) {
            const float fcn = clampf(700.0f * fastExp2(1.3f * lfoRaw + (v.noteCur - 36.0f) / 24.0f), 80.0f, 0.4f * fs);
            const int num = p.notchStack && nd > 0.5f ? 3 : 1;
            for (int k = 0; k < num; ++k) {
                static constexpr float ratio[3] = {1.0f, 0.42f, 2.1f};
                const float d = k ? 2.0f * nd - 1.0f : nd;
                v.ncC[k].set(std::tan(kPi * std::min(fcn * ratio[k], 0.4f * fs) * invFs_), 0.6f);
                for (int c = 0; c < 2; ++c) {
                    float* x = c ? aR : aL;
                    for (int s = 0; s < n; ++s) {
                        float lp, bp;
                        v.nt[k][c].tick(v.ncC[k], x[s], lp, bp);
                        x[s] -= d * bp * v.ncC[k].k;
                    }
                }
            }
        }
    }

    // ---- VCA, tremolo, pan, steal fade
    const float tremD = clampf(lD[D_AMP], 0.0f, 1.0f);
    const float trem = 1.0f - tremD * (0.5f - 0.5f * lfoRaw);
    float pan = clampf(lD[D_PAN] * lfoRaw, -1.0f, 1.0f);
    if (c_.panSpread > 0) pan = clampf(pan + c_.panSpread * clampf((float)(v.note - 60) / 24.0f, -1.0f, 1.0f), -1.0f, 1.0f);
    const float th = (pan + 1.0f) * 0.25f * kPi;
    const float tpl = kSqrt2 * std::cos(th), tpr = kSqrt2 * std::sin(th);
    const float pl0 = v.panL, pr0 = v.panR;
    const float invN = 1.0f / (float)n;
    // tremolo / stutter is slewed (about 2 ms) so square shapes stay click-free
    const float tremTarget = trem;
    const float subF = p.subLevel > 0 ? fastMidiToHz(pitch + p.subSemi) * invFs_ : 0.0f;
    // risers swell on a squared curve so the level keeps climbing up to the drop
    const float meA = p.riseBars ? me * me : me;
    const float g0 = kVoiceGain * v.velGain * (1.0f - p.meAmp + p.meAmp * meA) * (1.0f - p.meFall * me) *
                     (c_.snap > 0.0f ? 1.0f + 0.6f * c_.snap * std::exp(-v.age / 0.008f) : 1.0f);
    if (v.gCur < 0) v.gCur = g0;
    const float slew = 1.0f - std::exp(-1.0f / (0.002f * fs));
    const SineTable& st = sineTable();
    const bool subDrv = subF > 0 && (c_.subMix > 0.0f || c_.subMix0 > 0.0f);
    // where the patch is mostly sub there is no top to filter: TOUCH and BRIGHT work on its drive instead (hard notes
    // growl, soft ones stay round)
    const float st0 = v.subTouch, st1 = subTouchDb(v.velCur);
    v.subTouch = st1;
    const float subDb0 = subDrv ? clampf(gainToDb(c_.subG0) + st0, 0.0f, 36.0f) : 0.0f;
    const float subDb1 = subDrv ? clampf(gainToDb(c_.subG) + st1, 0.0f, 36.0f) : 0.0f;
    const float subGain0 = dbToGain(subDb0), subGain1 = dbToGain(subDb1);
    const float subComp0 = subDrv ? interpTab(subCompTab_, 37, subDb0) : 1.0f;
    const float subComp1 = subDrv ? interpTab(subCompTab_, 37, subDb1) : 1.0f;
    for (int s = 0; s < n; ++s) {
        float a = v.amp.process();
        v.lfoVal += (tremTarget - v.lfoVal) * slew;
        v.gCur += (g0 - v.gCur) * slew;
        a *= v.lfoVal * v.gCur;
        if (v.pending) {
            a *= (float)v.fade / (float)stealLen_;
            if (v.fade > 0) --v.fade;
        }
        if (v.fromLeft > 0) {
            const float x = (float)v.fromLeft-- / (float)v.fromLen;
            a += (v.ampFrom - a) * x * x * (3.0f - 2.0f * x);
        }
        v.ampOut = a;
        const float t = (float)(s + 1) * invN;
        const float pl = pl0 + (tpl - pl0) * t, pr = pr0 + (tpr - pr0) * t;
        L[s] += aL[s] * a * pl;
        R[s] += aR[s] * a * pr;
        if (subF > 0) {
            float y = sinLut(st, v.subPh);
            if (subDrv) {
                const float gs = subGain0 + (subGain1 - subGain0) * t;
                y += (c_.subMix0 + (c_.subMix - c_.subMix0) * t) * (fastTanh(gs * y) * (subComp0 + (subComp1 - subComp0) * t) - y);
            }
            S[s] += y * a * p.subLevel;
            v.subPh += subF;
            if (v.subPh >= 1.0f) v.subPh -= 1.0f;
        }
    }
    v.panL = tpl; v.panR = tpr;
    // guard against numerical blow-ups inside one voice
    if (!std::isfinite(L[n - 1]) || !std::isfinite(R[n - 1])) {
        for (int c = 0; c < 2; ++c) { v.f1[c].reset(); v.f2[c].reset(); v.hpA[c].reset(); v.hpB[c].reset(); v.preOs[c].reset(); for (auto& nt : v.nt) nt[c].reset(); }
    }
}

void Engine::renderChunk(float* L, float* R, int n) {
    const Patch& p = *P_;
    float bl[kCtl] = {}, br[kCtl] = {}, sb[kCtl] = {};
    // global LFO1
    if (p.l1.global) {
        float hz = p.l1.hz;
        for (int k = 0; k < 2; ++k) if (p.mw.dest[k] == D_LFORATE) hz *= 1.0f + p.mw.amt[k] * c_.mw;
        if (p.l1.beats <= 0) glfo_.setRateHz(hz);
        else glfo_.setSync(true, p.l1.beats / c_.rate);
        const bool lock = c_.playing && p.l1.ppqLock;
        glfo_.beginBlock(c_.bpm, c_.ppq, lock);
        glfoVal_ = glfo_.tick(n);
        if (lock && p.l1.shape == L_SH) {
            // "random" steps that belong to their place in the bar: every pass and the export play the same ones
            const long long step = (long long)std::floor(c_.ppq * c_.rate / p.l1.beats + 1e-6);
            uint32_t h = (uint32_t)(((step % 16) + 16) % 16) * 0x9E3779B9u + 0x5EEDu;
            h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
            glfoVal_ = (float)(h >> 8) * (2.0f / 16777216.0f) - 1.0f;
        }
    }
    int active = 0;
    for (int vi = 0; vi < kMaxVoices; ++vi) {
        Voice& v = v_[vi];
        if (!v.on) continue;
        renderVoice(v, vi, bl, br, sb, n);
        if (v.pending) v.late += n;
        if (v.pending && v.fade <= 0 && v.killed) {
            v.on = false; v.pending = v.killed = false;
            alloc_.voiceFinished(vi);
        } else if (v.pending && v.fade <= 0) {
            const bool rel = v.pendingRelease;
            const int late = v.late;
            startVoice(v, v.pNote, v.pVel, true, -1);
            // Patches with start phases per key come this way at every repeat: there the note keeps its length, or one of
            // 1 or 2 ms would be over before it is heard. (Elsewhere only stolen voices do, as in v1.1.)
            if (!p.keySeeds) { if (rel) releaseVoice(v); }
            else if (rel) v.relLeft = v.heldFor;
            else v.late = late;
        } else if (v.relLeft > 0 && (v.relLeft -= n) <= 0) {
            releaseVoice(v);
        } else if (!v.pending && (!v.amp.isActive() ||
                                  (p.amp.s == 0.0f && v.amp.stage() == Adsr::Sustain && v.amp.level() < 1e-5f))) {
            // finished; a pluck that has died away under a held key is finished too
            v.on = false;
            v.amp.reset();
            alloc_.voiceFinished(vi);
        }
        alloc_.setVoiceLevel(vi, v.amp.level());
        active += v.on ? 1 : 0;
    }
    activeVoices.store(active, std::memory_order_relaxed);

    // ---- per-chunk FX parameters
    const float bpm = (float)c_.bpm;
    const float spb = 60.0f / bpm;
    if (p.dlyRatio > 0) delay_.setTime(p.dlyBeats * spb);
    if (std::fabs(c_.revDecay - revDecaySet_) > 0.01f * revDecaySet_) { reverb_.setDecay(c_.revDecay); revDecaySet_ = c_.revDecay; }
    chorus_.rateMul = 1.0f + (p.morph == MO_BLEND && p.a.n == 7 ? c_.motion : 0.0f);
    const float pumpM = m_[kPump];
    const float duckFloor = dbToGain(-30.0f * pumpM);
    const float duckDiv = (p.pump == P_DUCK8 ? 0.5f : 1.0f) / c_.rate;
    // FULL: above two thirds the duck cannot get audibly deeper, so it gets longer
    const float duckLen = 0.55f + (p.full ? 0.3f * std::max(0.0f, (pumpM - 0.65f) / 0.35f) : 0.0f);
    const double gateRate = 4.0 * c_.rate;
    const bool pumpOn = pumpM > 0.001f;
    const float beatsPerSample = bpm / 60.0f * invFs_;
    const double beat0 = c_.playing ? c_.ppq : freeBeats_;
    const float driveTarget = c_.fxDb > 0.0f ? 1.0f : 0.0f;
    if (driveMix_ < 0.0f) driveMix_ = driveTarget;   // a new patch or a reset: no fade into the first note
    const float driveStep = invFs_ / 0.01f;
    // The level follower takes 10 ms so that it does not ripple on bass notes. At a note start that is too slow: it
    // would apply the gain for the quiet moment before to the attack. So it starts at 0.3 ms and slows down in 30 ms.
    agOn_ = std::max(0.0f, agOn_ - (float)n / (0.03f * (float)fs_));
    const float agA = 1.0f - std::exp(-1.0f / ((0.01f - 0.0097f * agOn_) * (float)fs_));
    const float fxG = dbToGain(c_.fxDb);
    const float shelfG = dbToGain(c_.shelfDb) - 1.0f;
    // FULL: the top of BRIGHT tilts the sound instead of only adding level (a single hard note would reach the limiter)
    const float brightG = p.full ? dbToGain(-0.5f * (c_.shelfDb - p.shelfDb)) : 1.0f;
    const float vol = m_[kVolume];
    const float volTarget = vol < 0.005f ? 0.0f : dbToGain(6.0f + 40.0f * std::log10(vol)) * dbToGain(p.trimDb) * brightG;
    const float volC = 1.0f - std::exp(-1.0f / (0.015f * (float)fs_));
    const float fallC = 1.0f - std::exp(-1.0f / (0.0007f * (float)fs_));
    const float gRise = 1.0f - std::exp(-1.0f / (0.002f * (float)fs_));
    const float gFall = 1.0f - std::exp(-1.0f / (0.008f * (float)fs_));
    const float limRel = std::exp(-1.0f / (0.06f * (float)fs_));
    constexpr float kLimT = 0.835f;   // -1.57 dBFS, just under the soft clip
    float limGrMin = 1.0f;
    // With SPACE at 0 reverb and echo go on with silence at the input until they have rung out. Frozen lines would
    // play the tail of an old chord when SPACE comes back.
    const float revIn = c_.revMix > 1e-4f ? 1.0f : 0.0f, dlyIn = c_.dlyMix > 1e-5f ? 1.0f : 0.0f;
    if (revIn > 0) revIdle_ = 0; else revIdle_ += n;
    if (dlyIn > 0) dlyIdle_ = 0; else dlyIdle_ += n;
    const bool doRev = revIdle_ < (long long)(1.6 * c_.revDecay * fs_);
    const bool doDly = p.dlyRatio > 0 && dlyIdle_ < (long long)(12.0 * fs_) && !testNoDelay;

    if (active == 0) silentSamples_ += n; else silentSamples_ = 0;
    {
        const double fbTail = p.dlyRatio > 0 && p.dlyFb > 0.01f ? p.dlyBeats * spb * std::log(1e-5) / std::log(p.dlyFb) : 0.0;
        const double tail = std::max((double)c_.revDecay * 1.4, fbTail) + 0.5;
        if (silentSamples_ > (long long)(tail * fs_) && swState_ == 0) {
            for (int s = 0; s < n; ++s) L[s] = R[s] = 0.0f;
            outGain_ = volTarget;
            if (!c_.playing) freeBeats_ += (double)n * beatsPerSample;
            else freeBeats_ = c_.ppq + (double)n * beatsPerSample;
            return;
        }
    }
    for (int s = 0; s < n; ++s) {
        float l = bl[s], r = br[s];
        // ---- drive FX (2x oversampled, ADAA)
        if (driveTarget > 0.0f || driveMix_ > 0.0f) {
            // level-matched drive: a fast RMS follower of the input looks up the shaper's RMS gain
            // at that level, so the output keeps the input's loudness and envelope (timbre only)
            // mean square, two cascaded 10 ms one-poles (low ripple even on 30 Hz bass)
            const float e2 = 0.5f * (l * l + r * r);
            agIn1_ += (e2 - agIn1_) * agA;
            agIn_ += (agIn1_ - agIn_) * agA;
            const float u = fxG * std::sqrt(agIn_);
            const float uDb = u > 1e-6f ? 20.0f * std::log10(u) : -120.0f;
            ag_ = 1.0f / (fxG * interpTab(fxCompTab_, 101, uDb + 60.0f));
            driveMix_ += driveTarget > driveMix_ ? std::min(driveStep, driveTarget - driveMix_) : -std::min(driveStep, driveMix_);
            float io[2] = {l, r};
            for (int c = 0; c < 2; ++c) {
                float up[2];
                drive_.os[c].upsample(io[c], up);
                for (int k = 0; k < 2; ++k) {
                    float y = drive_.shape(c, up[k] * fxG, 0);
                    y = drive_.lp[c].lp(drive_.dc[c].process(y));
                    up[k] += c_.fxWet * (y * ag_ - up[k]);
                }
                const float o = drive_.os[c].downsample(up);
                io[c] += driveMix_ * (o - io[c]);
            }
            l = io[0]; r = io[1];
        }
        // ---- clean sub joins after the drive
        l += sb[s]; r += sb[s];
        // ---- expression (CC11)
        if (p.full) { l *= exprSm_; r *= exprSm_; }
        // ---- pump / gate (tempo locked)
        const double beat = beat0 + (double)s * beatsPerSample;
        if (pumpOn) {
            if (p.pump == P_GATE) {
                const long long step = (long long)std::floor(beat * gateRate);
                const int st16 = (int)(((step % 16) + 16) % 16);
                const bool onStep = (p.gatePattern >> (15 - st16)) & 1;
                const float tgt = onStep ? 1.0f : 1.0f - pumpM;
                gateG_ += (tgt - gateG_) * (tgt > gateG_ ? gRise : gFall);
                l *= gateG_; r *= gateG_;
            } else {
                const double ph = beat / duckDiv;
                const float t = (float)(ph - std::floor(ph));
                const float x = clampf(t / duckLen, 0.0f, 1.0f);
                const float tgt = duckFloor + (1.0f - duckFloor) * x * x * (3.0f - 2.0f * x);
                pumpG_ += (tgt - pumpG_) * (tgt < pumpG_ ? fallC : gRise);   // the rise is only fast after a jump of the song position
                l *= pumpG_; r *= pumpG_;
            }
        } else {
            pumpG_ = gateG_ = 1.0f;
        }
        // new patches can let the pump breathe through the echo and the reverb as well
        const float wetG = p.pumpWet > 0.0f ? 1.0f - p.pumpWet * (1.0f - pumpG_ * gateG_) : 1.0f;
        // ---- chorus
        chorus_.process(l, r, c_.chorusMix);
        // ---- ping-pong delay (send)
        if (doDly) {
            float dl = l * dlyIn, dr = r * dlyIn;
            delay_.process(dl, dr);
            const float g = c_.dlyMix * wetG;
            l += dl * g;
            r += dr * g;
        }
        // ---- plate (send)
        if (doRev) {
            // send high-passed: the plate never smears the low end / sub
            float rl, rr, lp, bp;
            rvS_[0].tick(rvC_, l, lp, bp); rl = l - rvC_.k * bp - lp;
            rvS_[1].tick(rvC_, r, lp, bp); rr = r - rvC_.k * bp - lp;
            rl *= revIn; rr *= revIn;
            reverb_.process(rl, rr);
            const float g = c_.revMix * wetG;
            l = l * c_.dryG + rl * g;
            r = r * c_.dryG + rr * g;
        }
        // ---- EQ: low-cut, shelf, mono bass
        {
            float lp, bp;
            lcS_[0].tick(lcC_, l, lp, bp); l = l - lcC_.k * bp - lp;
            lcS_[1].tick(lcC_, r, lp, bp); r = r - lcC_.k * bp - lp;
            if (shelfG != 0.0f) { l += shelfG * shelfHp_[0].hp(l); r += shelfG * shelfHp_[1].hp(r); }
            {   // side high-pass (120 Hz) on every patch: the low end stays mono-compatible
                const float m = 0.5f * (l + r);
                float sd = 0.5f * (l - r);
                msS_.tick(msC_, sd, lp, bp);
                sd = sd - msC_.k * bp - lp;
                l = m + sd; r = m - sd;
            }
        }
        // ---- output
        if (outGain_ < 0.0f) outGain_ = volTarget;
        outGain_ += (volTarget - outGain_) * volC;
        l *= outGain_; r *= outGain_;
        if (swState_ == 1) { swGain_ -= swStep_; if (swGain_ < 0) swGain_ = 0; }
        else if (swState_ == 2) { swGain_ += swStep_; if (swGain_ >= 1) { swGain_ = 1; swState_ = 0; } }
        {   // peak limiter at -1.5 dBFS (instant attack, smooth release); the soft clip stays as a backstop
            const float pk = std::max(std::fabs(l), std::fabs(r));
            limEnv_ = pk > limEnv_ ? pk : limEnv_ * limRel + (1.0f - limRel) * pk;
            if (limEnv_ > kLimT) {
                const float g = kLimT / limEnv_;
                l *= g; r *= g;
                limGrMin = std::min(limGrMin, g);
            }
        }
        l = limiter(l) * swGain_;
        r = limiter(r) * swGain_;
        L[s] = l; R[s] = r;
    }
    limGrMin_ = std::min(limGrMin_, limGrMin);
    if (limGrMin < 1.0f) limMaxGrDb = std::max(limMaxGrDb, -20.0f * std::log10(limGrMin));
    if (!c_.playing) freeBeats_ += (double)n * beatsPerSample;
    else freeBeats_ = c_.ppq + (double)n * beatsPerSample;
}

// ---------------------------------------------------------------- process
float Engine::wheel() const { return P_->full ? std::max(mw_, press_) : mw_; }

void Engine::process(float* outL, float* outR, int n, const MidiEvent* ev, int numEv, const Transport& host, const float* params) {
    Transport tr = host;
    if (!std::isfinite(tr.bpm) || !std::isfinite(tr.ppq) || std::fabs(tr.ppq) > 1e9) tr = Transport();   // broken host clock: run free
    tr.bpm = std::min(tr.bpm, 999.0);
    for (int i = 0; i < kNumParams; ++i) sm_[i].setTarget(params[i]);
    const bool fresh = needSnap_;
    if (needSnap_) {
        for (int i = 0; i < kNumParams; ++i) { sm_[i].snap(); m_[i] = sm_[i].cur; }
        needSnap_ = false;
    }
    const int before = patchIdx_;
    const bool beforeFull = patchFull_;
    c_.bpm = tr.valid && tr.bpm > 1.0 ? tr.bpm : 120.0;
    c_.playing = tr.valid && tr.playing;
    const float rate = rateFactor(rateIndexOf(params[kRate]));
    if (rate != c_.rate) { c_.rate = rate; arp_.stepIdx = Arp::kNoStep; }
    // where the host jumped (loop, locate, start) the step at the new place has not been played yet
    if (c_.playing) {
        if (!wasPlaying_ || std::fabs(tr.ppq - expectPpq_) > 0.01) arp_.stepIdx = Arp::kNoStep;
        expectPpq_ = tr.ppq + (double)n * invFs_ * c_.bpm / 60.0;
    }
    wasPlaying_ = c_.playing;
    const int want = patchIndexOf(params[kPatch], params[kPatchMap], params[kResponse]);
    const bool wantFull = params[kResponse] >= 0.5f;
    if ((want != patchIdx_ || wantFull != patchFull_) && swState_ != 1) {
        wantPatch_ = want;
        wantFull_ = wantFull;
        if (voicesSounding() == 0 && quiet_ < 1e-5f) {
            applyPatch(want, wantFull);
        } else {
            swState_ = 1;
            swStep_ = 1.0f / (0.006f * (float)fs_);
        }
    } else if (swState_ == 1) {
        wantPatch_ = want;
        wantFull_ = wantFull;
    }

    // the notes of this block start before the first control update: they need the values of this patch
    if (fresh || patchIdx_ != before || patchFull_ != beforeFull) computeCtl(tr, 0, 0);

    // arp: lock to the song position while the transport plays
    const double bpm = tr.valid && tr.bpm > 1.0 ? tr.bpm : 120.0;
    if (P_->arp != A_OFF && tr.valid && tr.playing) {
        const double div = P_->arpBeats / rate;
        const double q = tr.ppq / div;
        const double cur = std::floor(q + 1e-7);
        const double frac = q - cur;
        const double spb = div * 60.0 / bpm * fs_;
        // (a step in the last half sample of a block is left to the next one, which then begins just after it)
        if (frac * spb <= 0.51 && (long long)cur != arp_.stepIdx) arp_.toStep = 0;
        else arp_.toStep = (cur + 1.0 - q) * spb;
    }

    // idle fast path: nothing sounding, tails rung out, no events -> silence at ~zero cost
    if (numEv == 0 && swState_ == 0 && !arp_.running && arp_.sounding < 0 && voicesSounding() == 0 &&
        silentSamples_ > (long long)(12.0 * fs_)) {
        for (int i = 0; i < n; ++i) outL[i] = outR[i] = 0.0f;
        for (int i = 0; i < kNumParams; ++i) sm_[i].snap();
        mwSm_ = wheel(); bendSm_ = bend_; exprSm_ = expr_;
        computeCtl(tr, 0, n);   // keeps the derived values current (cheap: once per block)
        if (P_->arp != A_OFF) arpAdvance(n);
        if (!c_.playing) freeBeats_ += (double)n * c_.bpm / 60.0 * invFs_;
        sampleClock += n;
        quiet_ *= 0.5f;
        outPeak.store(0.0f, std::memory_order_relaxed);
        activeVoices.store(0, std::memory_order_relaxed);
        int sp = scopePos.load(std::memory_order_relaxed);
        for (int i = 0; i < n; ++i) { scope[sp].store(0.0f, std::memory_order_relaxed); sp = (sp + 1) & (kScopeSize - 1); }
        scopePos.store(sp, std::memory_order_release);
        publish();
        return;
    }
    int pos = 0, ei = 0;
    float peak = 0;
    while (pos < n) {
        // events at this position
        while (ei < numEv && ev[ei].offset <= pos) handleEvent(ev[ei++]);
        if (P_->arp != A_OFF) {
            if (arpNextEvent() <= 0.5) {
                const double stepIdxPpq = (tr.ppq + (double)pos * invFs_ * bpm / 60.0) / P_->arpBeats * rate;
                if (arpFire()) {
                    if (tr.valid && tr.playing) arp_.stepIdx = (long long)std::floor(stepIdxPpq + 0.5);
                    if (arpLogCount < 256) arpLog[arpLogCount++] = sampleClock + pos;
                }
            }
        }
        int len = std::min(kCtl, n - pos);
        if (ei < numEv) len = std::min(len, std::max(1, ev[ei].offset - pos));
        if (P_->arp != A_OFF) {
            const double t = arpNextEvent();
            if (t < (double)len) len = std::max(1, (int)std::ceil(t - 0.5));
        }
        computeCtl(tr, pos, len);
        if (P_->mwArpOct && arp_.nHeld > 0 && arp_.octs != std::min(3, P_->arpOct + (c_.mw > 0.5f ? 1 : 0))) arpRebuild();
        renderChunk(outL + pos, outR + pos, len);
        if (P_->arp != A_OFF) arpAdvance(len);
        for (int s = 0; s < len; ++s) {
            const float a = std::fabs(outL[pos + s]) + std::fabs(outR[pos + s]);
            if (!(a < 100.0f)) { peak = 1e9f; break; }
            peak = std::max(peak, a);
        }
        pos += len;
        // patch switch point (after the fade-out reached silence)
        if (swState_ == 1 && swGain_ <= 0.0f) {
            applyPatch(wantPatch_, wantFull_);
            computeCtl(tr, pos, 0);
            swState_ = 2;
            swGain_ = 0;
            const int nd = numDeferred_;
            numDeferred_ = 0;
            for (int i = 0; i < nd; ++i) handleEvent(deferred_[i]);
        }
    }
    while (ei < numEv) handleEvent(ev[ei++]);
    if (peak > 1e8f) {   // NaN / runaway guard: silence and reset
        for (int i = 0; i < n; ++i) outL[i] = outR[i] = 0;
        applyPatch(patchIdx_, patchFull_);
        reset();
        peak = 0;
    }
    sampleClock += n;
    quiet_ = std::max(peak, quiet_ * 0.5f);
    outPeak.store(peak * 0.5f, std::memory_order_relaxed);
    // scope feed (mono, lock-free ring)
    int sp = scopePos.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) { scope[sp].store(0.5f * (outL[i] + outR[i]), std::memory_order_relaxed); sp = (sp + 1) & (kScopeSize - 1); }
    scopePos.store(sp, std::memory_order_release);
    publish();
}

// display values, once per block
void Engine::publish() {
    const auto rl = std::memory_order_relaxed;
    uiBeat.store((float)(freeBeats_ - 24.0 * std::floor(freeBeats_ / 24.0)), rl);
    uiPump.store(P_->pump == P_GATE ? gateG_ : pumpG_, rl);
    uiLimit.store(limGrMin_ < 1.0f ? -20.0f * std::log10(limGrMin_) : 0.0f, rl);
    limGrMin_ = 1.0f;
    const Voice* newest = nullptr;
    for (const auto& v : v_) if (v.on && (!newest || v.serial > newest->serial)) newest = &v;
    if (newest) uiLfo.store((float)newest->lfoTurn + newest->lfo.phase(), rl);
    for (int i = 0; i < kMaxVoices; ++i)
        uiVoice[i].store(v_[i].on ? (v_[i].note + 1) * 256 + (int)(255.0f * clampf(v_[i].amp.level(), 0.0f, 1.0f)) : 0, rl);
}

} // namespace prism
