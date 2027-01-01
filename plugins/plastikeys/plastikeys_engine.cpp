// Plastikeys engine implementation. See plastikeys_engine.h for the signal flow.
#include "plastikeys_engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace pk {

using namespace synth;

namespace {
constexpr float kBiteDrive = 14.0f;   // into the tanh at 100 %, for a patch at its nominal level
constexpr float kBiteOut = 0.16f;     // level of the driven band when it is fully saturated
}

// ===================================================================== macro mappings
namespace macro {
float attackSec(float a, float sec, bool full) {
    if (a < 0.5f) { const float k = 2.0f * a; return sec * k * k * k; }
    const float x = 2.0f * (a - 0.5f);
    return sec * std::exp2(x * 3.0f) + 1.5f * (full ? x * x * x : x);
}
float decaySec(float d, float sec) { return sec * std::exp2((d - 0.5f) * 4.0f); }
float decaySustainMul(float d) { return d < 0.5f ? 0.25f + 1.5f * d : 1.0f; }
float releaseSec(float r, float sec, bool full) {
    if (r < 0.5f) { const float k = 2.0f * r; return std::max(sec * k * k, 0.005f); }
    const float x = 2.0f * (r - 0.5f);
    return std::min(sec * std::exp2(x * 2.5f) + 2.0f * (full ? x * x * x : x), 20.0f);
}
float detuneCents(float r, float c) { return c * 2.0f * r + std::max(0.0f, r - 0.5f) * 2.0f * 10.0f; }
float doubleLevel(const PatchDef& p, float r) { return p.lines == LineMode::Single ? std::max(0.0f, 2.0f * r - 1.0f) : 0.0f; }
float ringFineCents(float r) { return (r - 0.5f) * 2.0f * 50.0f; }
float spread(float r) { return clampf(0.25f + 0.5f * (r - 0.5f), 0.0f, 0.6f); }
float chorusMix(const PatchDef& p, float k) {
    const float m = p.chorusMix;
    if (k <= 0.5f) return m * 2.0f * k;
    const float top = std::max(m, p.chorusMode == ChorusMode::Ensemble ? 0.8f : 0.6f);
    return m + (2.0f * k - 1.0f) * (top - m);
}
float chorusDepthMul(float k) { return k > 0.5f ? 1.0f + 0.5f * (2.0f * k - 1.0f) : 1.0f; }
float crunchAmount(const PatchDef& p, float k) {
    const float c = p.crunch;
    return clampf(c + (k - 0.5f) * 2.0f * (k > 0.5f ? 1.0f - c : c), 0.0f, 1.0f);
}
float delayMix(const PatchDef& p, float s) { return std::min(0.6f, p.delayMix * 2.0f * s); }
float reverbMix(const PatchDef& p, float s) {
    if (s <= 0.5f) return p.revMix * 2.0f * s;
    const float top = std::min(0.6f, std::max(0.45f, p.revMix + 0.15f));
    return p.revMix + (2.0f * s - 1.0f) * (top - p.revMix);
}
float reverbRt(const PatchDef& p, float s) { return p.revRt * (s > 0.5f ? 1.0f + 0.5f * (2.0f * s - 1.0f) : 1.0f); }
float volumeGain(float v) {
    if (v <= 0.5f) { const float k = 2.0f * v; return k * k; }
    return dbToGain(12.0f * (v - 0.5f));
}
float brightTone(float b) { return std::exp2((b - 0.5f) * 2.0f); }
float bright(float e, float b) {
    if (b <= 0.5f) return e * 2.0f * b;
    return e + (1.0f - e) * 0.8f * (2.0f * b - 1.0f);
}
float sweepMul(float s) { return 2.0f * s; }
bool dcwStatic(const EnvDef& e) {
    for (int i = 0; i < e.n; ++i) if (std::fabs(e.st[i].tgt - e.start) > 0.2f) return false;
    return true;
}
float crunchRateHz(float c) { return 40000.0f * std::pow(9380.0f / 40000.0f, c); }
float crunchBits(float c) { return c <= 1.0f ? 16.0f - 8.0f * c : 8.0f - (c - 1.0f) * (2.5f / (kCrunchTop - 1.0f)); }
} // namespace macro

// ===================================================================== RESPONSE
namespace {
bool falls(const EnvDef& e) {
    float prev = e.start;
    for (int i = 0; i < e.n; ++i) { if (e.st[i].tgt < prev) return true; prev = e.st[i].tgt; }
    return false;
}
// FULL: CRUNCH and CHORUS are amounts from nothing to the top; the patch sits somewhere on the way
constexpr float kCrunchPow = 0.6f;
float chorusTop(const PatchDef& p) { return std::max(p.chorusMix, p.chorusMode == ChorusMode::Ensemble ? 0.85f : 0.65f); }
} // namespace

bool toneStatic(const PatchDef& p) {
    const bool two = p.lines == LineMode::Dual || p.lines == LineMode::Ring;
    return p.l1.dcw.n == 0 && (!two || p.l2.dcw.n == 0);
}
bool noDecay(const PatchDef& p) { return !falls(p.l1.dca) && !falls(p.l1.dcw) && (p.lines != LineMode::Dual || !falls(p.l2.dcw)); }
bool thickable(const PatchDef& p) { return p.lines == LineMode::Single || (p.lines == LineMode::Dual && p.detune <= 0.0f); }
bool isDry(const PatchDef& p) { return p.revMix <= 0.0f && p.delayMix <= 0.0f; }

float factoryKnob(const PatchDef& p, int k, bool full) {
    if (!full) return 0.5f;
    switch (k) {
    case kSweep: return toneStatic(p) ? 0.0f : 0.5f;
    case kDecay: return noDecay(p) ? 1.0f : 0.5f;
    case kDetune: return thickable(p) ? 0.0f : 0.5f;
    case kChorus: return p.chorusMix / chorusTop(p);
    case kCrunch: return p.crunch > 0.0f ? std::pow(p.crunch / macro::kCrunchTop, 1.0f / kCrunchPow) : 0.0f;
    case kSpace: return isDry(p) ? 0.0f : 0.5f;
    default: return 0.5f;
    }
}

MacroVals computeMacros(const PatchDef& p, const float* k, bool full) {
    MacroVals v;
    v.full = full;
    v.bright = k[kBright];
    // ---- SWEEP
    const bool flat = full && toneStatic(p);
    v.sweep = flat ? 0.5f + 0.5f * k[kSweep] : k[kSweep];
    v.blip = std::max(0.0f, 2.0f * v.sweep - 1.0f);
    // ---- envelope
    v.attack = k[kAttack];
    if (full && v.attack < 0.5f) {   // an attack that is already instant gets a pick transient instead
        float ms = 0.5f, prev = p.l1.dca.start;
        for (int i = 0; i < p.l1.dca.n; ++i) { if (p.l1.dca.st[i].tgt > prev) { ms = p.l1.dca.st[i].ms; break; } prev = p.l1.dca.st[i].tgt; }
        v.snap = (1.0f - 2.0f * v.attack) * clampf(1.0f - std::log10(std::max(ms, 3.0f) / 3.0f), 0.0f, 1.0f);
    }
    if (full && noDecay(p)) {
        v.decay = 0.5f * k[kDecay];
        v.susMul = 0.05f + 0.95f * k[kDecay];
    } else {
        v.decay = k[kDecay];
        v.susMul = macro::decaySustainMul(v.decay);
    }
    v.release = k[kRelease];
    // ---- DETUNE
    const float r = k[kDetune];
    v.spread = macro::spread(r);
    if (p.lines == LineMode::Ring) v.detCents = macro::ringFineCents(r);
    else if (full && thickable(p)) { v.dbl = r; v.dblCents = 5.0f + 11.0f * r; v.spread = 0.25f + 0.25f * r; }
    else if (p.lines == LineMode::Single) { v.dbl = macro::doubleLevel(p, r); v.dblCents = 10.0f * v.dbl; }
    else v.detCents = macro::detuneCents(r, p.detune);
    // ---- CHORUS, CRUNCH, SPACE
    if (full) {
        const float top = chorusTop(p), kd = p.chorusMix / top;
        v.chorusMix = k[kChorus] == kd ? p.chorusMix : top * k[kChorus];
        const float over = k[kChorus] > kd ? (k[kChorus] - kd) / (1.0f - kd) : 0.0f;
        v.chorusDepth = 1.0f + 0.5f * over;
        v.chorusRate = 1.0f + 0.7f * over;
        v.crunch = k[kCrunch] == factoryKnob(p, kCrunch, true) ? p.crunch : macro::kCrunchTop * std::pow(k[kCrunch], kCrunchPow);
    } else {
        v.chorusMix = macro::chorusMix(p, k[kChorus]);
        v.chorusDepth = macro::chorusDepthMul(k[kChorus]);
        v.crunch = macro::crunchAmount(p, k[kCrunch]);
    }
    const float s = full && isDry(p) ? 0.5f + 0.5f * k[kSpace] : k[kSpace];
    v.delayMix = p.delayBeats > 0 ? macro::delayMix(p, s) : 0.0f;
    v.revMix = macro::reverbMix(p, s);
    v.revRt = macro::reverbRt(p, s);
    v.volume = macro::volumeGain(k[kVolume]);
    return v;
}

float convertKnob(const PatchDef& p, int k, float v, bool toFull) {
    if (std::fabs(v - factoryKnob(p, k, !toFull)) < 1e-4f) return factoryKnob(p, k, toFull);
    float q[kNumMacros] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    q[k] = v;
    const MacroVals m = computeMacros(p, q, !toFull);
    // upper half of ATTACK and RELEASE: another curve through the same end points
    auto match = [&](float (*sec)(float, float, bool), float s) {
        const float want = sec(v, s, !toFull);
        float lo = 0.5f, hi = 1.0f;
        for (int i = 0; i < 24; ++i) { const float mid = 0.5f * (lo + hi); (sec(mid, s, toFull) < want ? lo : hi) = mid; }
        return 0.5f * (lo + hi);
    };
    // CLASSIC knob for an amount: the patch sits at the centre
    auto around = [](float amount, float own, float top) {
        if (amount <= own) return own > 0.0f ? 0.5f * amount / own : 0.5f;
        return top > own ? std::min(1.0f, 0.5f + 0.5f * (amount - own) / (top - own)) : 1.0f;
    };
    auto fromCentre = [&](bool startsAtZero) { return !startsAtZero ? v : toFull ? std::max(0.0f, 2.0f * v - 1.0f) : 0.5f + 0.5f * v; };
    switch (k) {
    case kSweep: return fromCentre(toneStatic(p));
    case kDetune: return fromCentre(thickable(p));
    case kSpace: return fromCentre(isDry(p));
    case kAttack: {
        float ms = 0.5f, prev = p.l1.dca.start;
        for (int i = 0; i < p.l1.dca.n; ++i) { if (p.l1.dca.st[i].tgt > prev) { ms = p.l1.dca.st[i].ms; break; } prev = p.l1.dca.st[i].tgt; }
        if (v > 0.5f) return match(macro::attackSec, ms * 0.001f);
        // FULL adds a pick click below the centre: not wanted where the attack was instant anyway
        return toFull && ms < 2.0f ? 0.5f : v;
    }
    case kRelease: return v > 0.5f ? match(macro::releaseSec, (p.l1.dca.relMs >= 0 ? p.l1.dca.relMs : p.relMs) * 0.001f) : v;
    case kDecay:
        if (!noDecay(p)) return v;
        return toFull ? clampf((m.susMul - 0.05f) / 0.95f, 0.0f, 1.0f) : clampf((m.susMul - 0.25f) / 1.5f, 0.0f, 0.5f);
    case kChorus:
        if (toFull) return clampf(m.chorusMix / chorusTop(p), 0.0f, 1.0f);
        return around(m.chorusMix, p.chorusMix, macro::chorusMix(p, 1.0f));
    case kCrunch:
        if (toFull) return clampf(std::pow(m.crunch / macro::kCrunchTop, 1.0f / kCrunchPow), 0.0f, 1.0f);
        return around(m.crunch, p.crunch, 1.0f);
    default: return v;
    }
}

// ===================================================================== ROM banks
namespace {
void quantise8(std::vector<float>& t) {
    float pk = 0;
    for (float v : t) pk = std::max(pk, std::fabs(v));
    if (pk < 1e-9f) return;
    for (float& v : t) v = std::round(v / pk * 127.0f) / 127.0f;
}
} // namespace

RomBanks::RomBanks() {
    const int N = WavetableBank::kSize;
    std::vector<double> cosT(N);
    for (int i = 0; i < N; ++i) cosT[i] = std::cos(2.0 * 3.14159265358979323846 * i / N);
    // ---- organ: drawbar-ish additive spectrum, all partials in (cosine) phase
    {
        static const int h[] = {1, 2, 3, 4, 6, 8, 10};
        static const float a[] = {1.0f, 0.70f, 0.50f, 0.35f, 0.25f, 0.20f, 0.10f};
        std::vector<float> t(N, 0.0f);
        for (int k = 0; k < 7; ++k)
            for (int i = 0; i < N; ++i) t[i] += a[k] * (float)cosT[(size_t)(h[k] * i) % N];
        quantise8(t);
        organ.buildFromWaveform(1, [&](int, float ph) { return t[(size_t)std::lround(ph * N) % N]; });
    }
    // ---- choir: three vowel formants (fixed in Hz) -> one frame per octave of f0
    {
        std::vector<std::vector<float>> fr(kChoirFrames, std::vector<float>(N, 0.0f));
        Rng rng(0xC401u);
        std::vector<int> phOff(513);
        for (int hh = 0; hh <= 512; ++hh) phOff[hh] = (int)(rng.uniform() * N);
        phOff[1] = 0;
        for (int f = 0; f < kChoirFrames; ++f) {
            const double f0 = 440.0 * std::pow(2.0, (24 + 12 * f - 69) / 12.0);
            const int hmax = std::min(512, (int)(19000.0 / f0));
            std::vector<float>& t = fr[f];
            for (int hh = 1; hh <= hmax; ++hh) {
                const double fh = hh * f0;
                double w = 0.12 / hh;
                const double F[3] = {700, 1220, 2600}, B[3] = {110, 120, 160}, G[3] = {1.0, 0.5, 0.2};
                for (int k = 0; k < 3; ++k) { const double x = (fh - F[k]) / B[k]; w += G[k] / (1.0 + x * x); }
                for (int i = 0; i < N; ++i) t[i] += (float)(w * cosT[((size_t)hh * i + phOff[hh]) % N]);
            }
            quantise8(t);
        }
        choir.buildFromWaveform(kChoirFrames, [&](int f, float ph) { return fr[f][(size_t)std::lround(ph * N) % N]; });
    }
}
const RomBanks& romBanks() { static const RomBanks b; return b; }

// ===================================================================== PD oscillator
namespace {
// PULSE squeezes a whole cosine cycle into its fast segment: keep that segment >= 9 samples at
// the 2x rate at high pitches (alias test), same as synth::PdOsc (3 * 0.004) at low pitches.
inline float pulseMinW(float dt) { return clampf(9.0f * dt, 0.012f, 1.0f); }
// DCW -> shape maps are exponential (constant octaves of "cutoff" per DCW step, like a VCF knob):
// the knee / pulse width / resonance multiple move geometrically between sine (0) and full shape (1).
inline float fastLog2(float x) {   // |err| < 2e-5 for normal x > 0
    union { float f; int32_t i; } u{x};
    const float e = (float)(((u.i >> 23) & 255) - 127);
    u.i = (u.i & 0x007FFFFF) | 0x3F800000;   // mantissa in [1, 2)
    const float t = (u.f - 1.0f) / (u.f + 1.0f), t2 = t * t;
    return e + 2.8853900818f * t * (1.0f + t2 * (0.3333333f + t2 * (0.2f + t2 * 0.1428571f)));
}
inline float expMap(float from, float to, float d) { return from * fastExp2(d * (fastLog2(to) - fastLog2(from))); }
inline float pulseW(float dt, float d) { return expMap(1.0f, pulseMinW(dt), d); }
inline float resoR(float dt, float d) {
    float r = fastExp2(4.0f * d);   // 1 .. 16
    const float rmax = dt > 0 ? 0.225f / dt : 16.0f;
    if (r > rmax) r = rmax < 1.0f ? 1.0f : rmax;
    return r;
}
} // namespace

inline float minWidth(float dt) { return clampf(2.0f * dt, 0.004f, 0.5f); }   // shortest fast segment

// same as param() with log2 of the 2x-rate increment supplied (minW = clamp(2h, 0.004, 0.5))
float PdLine::paramL(Wave s, float h, float log2h, float d, float rateOct) {
    switch (s) {
    case Saw:
    case Square: {
        const float l2w = clampf(1.0f + log2h, -7.9657843f, -1.0f);   // log2(minW)
        return 0.5f * fastExp2(d * (l2w + 1.0f));
    }
    case Pulse: {
        // the map ends where it ends at 48 kHz (every DCW value would follow the sample rate otherwise);
        // the anti-alias limit of the real rate still holds
        const float ref = clampf(3.169925f + log2h + rateOct, -6.3808217f, 0.0f);   // log2(clamp(9h, 0.012, 1))
        const float lim = clampf(3.169925f + log2h, -6.3808217f, 0.0f);
        return fastExp2(std::max(d * ref, lim));
    }
    default: return param(s, h, d);
    }
}

float PdLine::param(Wave s, float dt, float d) {
    switch (s) {
    case Saw:
    case Square: return expMap(0.5f, minWidth(dt), d);
    case Pulse: return pulseW(dt, d);
    case SawPulse: return 2.0f * minWidth(dt);
    case Reso1:
    case Reso2:
    case Reso3: return resoR(dt, d);
    default: return 0.0f;
    }
}

inline float pdShape(Wave s, float p, float prm, float d) {
    const SineTable& st = sineTable();
    switch (s) {
    case Saw: {
        const float k = prm;
        const float q = p < k ? 0.5f * p / k : 0.5f + 0.5f * (p - k) / (1.0f - k);
        return cosLut(st, q);
    }
    case Square: {
        const float w = prm;
        const float h = p < 0.5f ? p : p - 0.5f;
        const float q = 0.5f * (h < w ? h / w : 1.0f) + (p < 0.5f ? 0.0f : 0.5f);
        return cosLut(st, q);
    }
    case Pulse: return cosLut(st, p < prm ? p / prm : 1.0f);
    case DSine: {
        const float e = 0.75f * d;
        const float q = p < 0.5f ? lerpf(p, 2.0f * p, e) : lerpf(p, 2.0f * p - 1.0f, e);
        return cosLut(st, q);
    }
    case SawPulse: {
        float t;
        if (p < 0.5f) {
            const float pp = 2.0f * p, k = prm;
            t = pp < k ? 0.5f * pp / k : 0.5f + 0.5f * (pp - k) / (1.0f - k);
        } else t = 1.0f;
        return cosLut(st, lerpf(p, t, d));
    }
    default: {   // resonance: windowed cosine at r x pitch, reset every cycle, window mean removed
        const float r = prm;
        float w, meanW;
        if (s == Reso1) { w = 1.0f - p; meanW = 0.5f; }
        else if (s == Reso2) { w = p < 0.5f ? 2.0f * p : 2.0f - 2.0f * p; meanW = 0.5f; }
        else { w = p < 0.5f ? 1.0f : 2.0f - 2.0f * p; meanW = 0.75f; }
        const float y = 1.0f - w * (1.0f - cosLut(st, r * p));
        return (y - (1.0f - meanW)) * (1.0f / (0.5f + meanW));
    }
    }
}

// exact mean of each shape (cos over linear phase segments integrates to (sin(end) - sin(start)) /
// (2 pi slope)); SAW and SQUARE are zero-mean by construction.
inline float pdMean(Wave s, float prm, float d) {
    const SineTable& st = sineTable();
    switch (s) {
    case Pulse: return 1.0f - prm;
    case DSine: {
        const float e = 0.75f * d;
        return -sinLut(st, 0.5f * e) / (kPi * (1.0f + e));
    }
    case SawPulse: {
        if (d <= 0.0f) return 0.0f;
        const float k = prm;
        const float qA = 0.5f * (k * (1.0f - d) + d);
        const float sA = 1.0f - d + d / k;
        const float sB = (1.0f - d) + d / (1.0f - k);
        const float sinA = sinLut(st, qA);
        const float sinEndB = -sinLut(st, 0.5f * d);   // sin(pi + pi d)
        float m = sinA / (kTwoPi * sA) + (sinEndB - sinA) / (kTwoPi * sB);
        m += d > 0.999f ? 0.5f : sinLut(st, 0.5f * d) / (kTwoPi * (1.0f - d));
        return m;
    }
    case Reso1:
    case Reso2:
    case Reso3: {
        // shape() removes the window's mean; what is left is M(r) = int w(p) cos(2 pi r p) dp
        //   RESO1: (1 - cos w) / w^2;  RESO2: (4 cos(w/2) - 2 - 2 cos w) / w^2;
        //   RESO3: 2 (cos(w/2) - cos w) / w^2   (w = 2 pi r), scaled like the wave.
        const float r = prm;
        const float om = kTwoPi * r, inv = 1.0f / (om * om);
        const float cw = cosLut(st, r), ch = cosLut(st, 0.5f * r);
        if (s == Reso1) return (1.0f - cw) * inv;
        if (s == Reso2) return (4.0f * ch - 2.0f - 2.0f * cw) * inv;
        return 2.0f * (ch - cw) * inv * (1.0f / 1.25f);
    }
    default: return 0.0f;
    }
}

float PdLine::shapeP(Wave s, float p, float prm, float d) { return pdShape(s, p, prm, d); }
float PdLine::meanP(Wave s, float prm, float d) { return pdMean(s, prm, d); }
float PdLine::shape(Wave s, float p, float dt, float d) { return pdShape(s, p, param(s, dt, d), d); }
float PdLine::mean(Wave s, float dt, float d) { return pdMean(s, param(s, dt, d), d); }

void PdLine::process2x(float dt, float log2dt, float amount, float noiseOff, float& y0, float& y1) {
    const float h = 0.5f * clampf(dt, 0.0f, 0.45f);
    amount = clampf(amount, 0.0f, 1.0f);
    const Wave w = odd_ ? b_ : a_;
    if (w >= Organ) {
        const float* t0; const float* t1; float ff;
        romTables(w, dt, romPos_, t0, t1, ff);
        y0 = rom(phase_ + noiseOff, amount, t0, t1, ff);
        step(h);
        y1 = rom(phase_ + noiseOff, amount, t0, t1, ff);
        step(h);
    } else {
        const float log2h = log2dt - 1.0f;
        const float prm = paramL(w, h, log2h, amount, rateOct_);
        const float m = pdMean(w, prm, amount);
        y0 = pdShape(w, wrap(phase_ + noiseOff), prm, amount) - m;
        step(h);
        const Wave w2 = odd_ ? b_ : a_;
        if (w2 == w) y1 = pdShape(w, wrap(phase_ + noiseOff), prm, amount) - m;
        else {
            const float prm2 = paramL(w2, h, log2h, amount, rateOct_);
            y1 = pdShape(w2, wrap(phase_ + noiseOff), prm2, amount) - pdMean(w2, prm2, amount);
        }
        step(h);
    }
}

void PdLine::romTables(Wave w, float dt, float romPos, const float*& t0, const float*& t1, float& ff) {
    const RomBanks& rb = romBanks();
    const int lvl = WavetableBank::levelFor(dt);
    if (w == Organ) { t0 = rb.organ.table(0, lvl); t1 = nullptr; ff = 0; return; }
    const float pos = clampf(romPos, 0.0f, (float)(RomBanks::kChoirFrames - 1));
    int f0 = (int)pos;
    if (f0 >= RomBanks::kChoirFrames - 1) f0 = RomBanks::kChoirFrames - 1;
    ff = pos - (float)f0;
    t0 = rb.choir.table(f0, lvl);
    t1 = f0 + 1 < RomBanks::kChoirFrames ? rb.choir.table(f0 + 1, lvl) : nullptr;
}

float PdLine::romDisplay(Wave w, float p, float d, float note) {
    const float* t0; const float* t1; float ff;
    romTables(w, 0.004f, (note - 24.0f) / 12.0f, t0, t1, ff);
    return rom(p, d, t0, t1, ff);
}

// ===================================================================== envelope
void EnvRt::begin(int i, float from) {
    target = tgt[i];
    // CZ slope rule: a stage keeps its nominal slope (|target - nominal start| / time), but never
    // takes longer than its time from the actual level (a re-struck flat DCA would crawl back)
    const float span = std::max(std::fabs(tgt[i] - from), std::fabs(tgt[i] - level));
    rate = std::max(span, 0.002f) / std::max(len[i], 1.0f);
    hold = false;
    if (level == target) arrive();
}
void EnvRt::start(bool fresh, float startLevel) {
    if (fresh) level = startLevel;
    released = false;
    ended = false;
    stage = 0;
    if (n == 0) { hold = true; ended = true; if (fresh) level = startLevel; return; }
    begin(0, startLevel);
}
void EnvRt::arrive() {
    level = target;
    if (released) { hold = true; ended = true; return; }
    if (stage == sus) { hold = true; return; }
    ++stage;
    if (stage < n) begin(stage, tgt[stage - 1]);
    else { hold = true; ended = true; }
}
void EnvRt::release() {
    if (relHold) return;   // DCW without a release stage keeps doing what it does
    released = true;
    ended = false;
    hold = false;
    target = relTgt;
    rate = std::max(std::fabs(level - relTgt), 0.001f) / std::max(relLen, 1.0f);
    if (level == target) arrive();
}

// ===================================================================== crunch
void Crunch::prepare(float fs) {
    fs_ = fs;
    for (Svf* f : {&recL_, &recR_}) { f->setSampleRate(fs); f->setMode(Svf::LP); f->setQ(0.7071f); f->setCutoff(0.45f * fs); }
    mixStep_ = 1.0f / (0.01f * fs);
    reset();
}
void Crunch::reset() { acc_ = 1.0f; hl_ = hr_ = 0; recL_.reset(); recR_.reset(); mix_ = amount_ > 0.0f ? 1.0f : 0.0f; }
void Crunch::setAmount(float c) {
    if (c <= 1e-4f) { amount_ = 0.0f; return; }
    amount_ = std::min(c, macro::kCrunchTop);
    fsv_ = macro::crunchRateHz(amount_);
    ratio_ = std::min(1.0f, fsv_ / fs_);
    const float bits = macro::crunchBits(amount_);
    levels_ = std::exp2(bits - 1.0f);
    mu_ = 255.0f * clampf(2.0f - 2.0f * amount_, 0.0f, 1.0f);
    invLogMu_ = mu_ >= 1e-3f ? 1.0f / std::log1p(mu_) : 0.0f;
    // below 9.4 kHz the output filter opens: the images of the low rate are the grit
    const float over = clampf((amount_ - 1.0f) / (macro::kCrunchTop - 1.0f), 0.0f, 1.0f);
    const float fc = std::min((0.45f + 0.75f * over) * fsv_, 0.45f * fs_);
    recL_.setCutoffFast(fc);
    recR_.setCutoffFast(fc);
}
float Crunch::quant(float x) const {
    x = clampf(x, -1.0f, 1.0f);
    if (mu_ < 1e-3f) return std::round(x * levels_) / levels_;
    const float a = std::fabs(x);
    float y = std::log1p(mu_ * a) * invLogMu_;
    y = std::round(y * levels_) / levels_;
    const float e = std::expm1(y / invLogMu_) / mu_;
    return x < 0 ? -e : e;
}

// ===================================================================== BITE
void Bite::prepare(float fs) {
    for (Ch& c : c_) {
        // gentle slopes: steeper ones turn the phase so far that the sum dips around 400 Hz and 4 kHz
        c.h1.setSampleRate(4.0f * fs); c.h1.setMode(Svf::HP); c.h1.setQ(0.7071f); c.h1.setCutoff(210.0f);
        c.h2.setCutoff(170.0f, 4.0f * fs);
        c.lp.setSampleRate(4.0f * fs); c.lp.setMode(Svf::LP); c.lp.setQ(0.6f); c.lp.setCutoff(13000.0f);
    }
    dc_ = fastTanh(0.3f);
    reset();
}
void Bite::reset() { for (Ch& c : c_) { c.h1.reset(); c.h2.reset(); c.lp.reset(); c.os.reset(); } }
inline float Bite::one(Ch& c, float x, float drive, float out) {
    float u[4];
    c.os.upsample(x, u);
    for (float& v : u) v += c.h2.hp(c.lp.process(fastTanh(c.h1.process(v) * drive + 0.3f) - dc_)) * out;
    return c.os.downsample(u);
}
void Bite::process(float& l, float& r, float a, float norm, bool mono, float mix) {
    const float drive = norm * kBiteDrive * (0.3f + 0.7f * a), out = a * (mono ? 1.0f : 0.8f) * kBiteOut / norm;
    const float bl = one(c_[0], l, drive, out);
    const float br = mono ? bl : one(c_[1], r, drive, out);
    l += mix * (bl - l);
    r += mix * (br - r);
}

// ===================================================================== SPEAKER
void Speaker::prepare(float fs) {
    for (Ch& c : c_) {
        c.hp.setSampleRate(fs); c.hp.setMode(Svf::HP); c.hp.setQ(0.9f);
        c.lp.setSampleRate(fs); c.lp.setMode(Svf::LP); c.lp.setQ(0.8f);
        c.pk.setSampleRate(fs); c.pk.setMode(Svf::BP); c.pk.setQ(1.2f); c.pk.setCutoff(1300.0f);
    }
    set_ = -1;
    setAmount(0);
    reset();
}
void Speaker::reset() { for (Ch& c : c_) { c.hp.reset(); c.lp.reset(); c.pk.reset(); } }
float speakerLevelDb(const PatchDef& p, float s) {
    if (s <= 0.5f) return p.speakerDb[0] * 2.0f * std::max(s, 0.0f);
    const float x = 4.0f * std::min(s, 1.0f) - 2.0f;
    return x < 1.0f ? lerpf(p.speakerDb[0], p.speakerDb[1], x) : lerpf(p.speakerDb[1], p.speakerDb[2], x - 1.0f);
}
void Speaker::setAmount(float s, float levelDb) {
    if (s == set_ && levelDb == db_) return;
    set_ = s;
    db_ = levelDb;
    for (Ch& c : c_) { c.hp.setCutoffFast(20.0f * fastExp2(3.9f * s)); c.lp.setCutoffFast(17000.0f * fastExp2(-2.1f * s)); }
    peak_ = 1.2f * s;
    drive_ = 1.0f + 5.0f * s * s;
    gain_ = fastExp2((-1.15f + 0.65f * s) * s) / std::sqrt(drive_) * dbToGain(levelDb);
}
void Speaker::process(float& l, float& r, float s, float norm) {
    const float m = 0.5f * (l + r), sd = 0.5f * (l - r) * (1.0f - s);
    const float in[2] = {m + sd, m - sd};
    float y[2];
    for (int k = 0; k < 2; ++k) {
        Ch& c = c_[k];
        float x = c.lp.process(c.hp.process(in[k]));
        x += peak_ * c.pk.process(x);
        y[k] = fastTanh(x * norm * drive_) * gain_ / norm;
    }
    // the first 5 % blend the filters in, so that switching on does not step
    const float w = std::min(1.0f, 20.0f * s);
    l += (y[0] - l) * w;
    r += (y[1] - r) * w;
}

// ===================================================================== engine
namespace {
constexpr float kVoiceGain = 0.3f;
inline float safety(float x) {
    const float a = std::fabs(x);
    if (a <= 0.89f) return x;
    const float y = 0.89f + 0.1f * fastTanh((a - 0.89f) * 10.0f);
    return x < 0 ? -y : y;
}
inline float tri(float p) { return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f); }
} // namespace

Engine::Engine() {
    (void)romBanks();
    applyPatch(0);
}

void Engine::prepare(double fs, int maxBlock) {
    (void)maxBlock;
    fs_ = (float)fs;
    log2Ref_ = std::log2(440.0f / fs_);
    sBend_.setTime(0.005f, fs_);
    sMod_.setTime(0.020f, fs_);
    for (Smoother* s : {&sBright_, &sSweep_, &sDetune_, &sChorus_, &sDelay_, &sRev_, &sVol_, &sDouble_, &sSpread_, &sBite_, &sSpk_}) s->setTime(0.015f, fs_);
    sRt_.setTime(0.03f, fs_);
    const float rateOct = std::log2(fs_ / 48000.0f);
    scDec_ = std::max(1, (int)std::lround(fs_ / 24000.0f));
    for (Voice* arr : {v_, fade_})
        for (int i = 0; i < (arr == v_ ? kVoices : kFadeSlots); ++i)
        {
            Voice& v = arr[i];
            for (Line& l : v.l) { l.dc.setSampleRate(fs_, 8.0f); l.osc.setRateOct(rateOct); }
            v.thick.setRateOct(rateOct);
            v.thickDc.setSampleRate(fs_, 8.0f);
            v.ringDc.setSampleRate(fs_, 8.0f);
            v.lowLock.setSampleRate(fs_); v.lowLock.setMode(Svf::HP); v.lowLock.setQ(0.7071f);
        }
    crunch_.prepare(fs_);
    driveDcL_.setSampleRate(fs_, 5.0f);
    driveDcR_.setSampleRate(fs_, 5.0f);
    for (Svf* f : {&toneL_, &toneR_}) { f->setSampleRate(fs_); f->setMode(Svf::LP); f->setQ(0.6f); }
    for (Svf* f : {&chHpL_, &chHpR_}) { f->setSampleRate(fs_); f->setMode(Svf::HP); f->setQ(0.7071f); f->setCutoff(160.0f); }
    chL_.prepare(fs_); chR_.prepare(fs_);
    enL_.prepare(fs_); enR_.prepare(fs_);
    bite_.prepare(fs_);
    spk_.prepare(fs_);
    lim_.prepare(fs_);
    for (Svf* f : {&rvHpL_, &rvHpR_}) { f->setSampleRate(fs_); f->setMode(Svf::HP); f->setQ(0.7071f); f->setCutoff(150.0f); }
    delay_.prepare(fs_, 2.5f);
    reverb_.prepare(fs_);
    revRtSet_ = -1;
    applyPatch(cur_);
    reset();
}

void Engine::clearFx() {
    osL_.reset(); osR_.reset();
    driveDcL_.reset(); driveDcR_.reset();
    crunch_.reset();
    toneL_.reset(); toneR_.reset();
    chHpL_.reset(); chHpR_.reset();
    chL_.reset(); chR_.reset();
    enL_.reset(); enR_.reset();
    bite_.reset(); spk_.reset();
    spkOn_ = false;
    biteMix_ = ctl_.bite > 1e-4f ? 1.0f : 0.0f;
    rvHpL_.reset(); rvHpR_.reset();
    delay_.reset();
    delay_.snapTime();
    reverb_.reset();
    lim_.reset();
}

void Engine::reset() {
    for (int i = 0; i < kVoices; ++i) { v_[i].active = false; v_[i].rng.setSeed(0x1234567u + 7919u * (uint32_t)i); }
    for (Voice& f : fade_) f.active = false;
    alloc_.reset();
    pedal_ = false;
    bend_ = mod_ = 0;
    press_ = 0; expr_ = 1; tilt_ = 0;
    sBend_.snap(0); sMod_.snap(0);
    rng_.setSeed(0x5EED1234u);
    age_ = 0;
    numPend_ = 0;
    numHeld_ = 0;
    for (uint8_t& c : keyOns_) c = 0;
    if (pending_ >= 0) { applyPatch(pending_); pending_ = -1; }
    swGain_ = 1; swStep_ = 0;
    gate_ = 1; gateFree_ = 0; gateLastCoarse_ = 0; gateFast_ = gateFastWant_ = false;
    scCnt_ = 0; scAcc_ = 0;
    setupReverb();
    snapControls();
    controlTick();
    clearFx();
    idle_ = true;
    silent_ = 0;
    clock_ = 0;
    feed.idle.store(true, std::memory_order_relaxed);
}

void Engine::updateMacros() {
    const PatchDef& P = *P_;
    mv_ = computeMacros(P, ctl_.knob, ctl_.full);
    trim_ = dbToGain(mv_.full ? P.trimFull : P.trimDb);
    thick_ = mv_.full && P.lines == LineMode::Dual && thickable(P);
    // A bass with a detuned second line: two equal fundamentals a few cents apart cancel for seconds. Line 1
    // keeps the fundamental and the pitch, the other line only adds its beating above it.
    lock_ = bass_ && (P.lines == LineMode::Double || P.lines == LineMode::Single);
}
// FULL also listens to aftertouch (same target as the wheel), CC74 (BRIGHT, 64 = neutral) and CC11 (level)
float Engine::modTarget() const { return mv_.full ? std::max(mod_, press_) : mod_; }
float Engine::brightTarget() const { return mv_.full ? clampf(mv_.bright + tilt_, 0.0f, 1.0f) : mv_.bright; }
float Engine::volumeTarget() const {
    if (!mv_.full) return mv_.volume * trim_;
    const float* d = P_->brightDb;
    const float pts[5] = {d[0], d[1], 0.0f, d[2], d[3]};
    const float x = 4.0f * brightTarget();
    const int i = std::min(3, (int)x);
    return mv_.volume * trim_ * expr_ * expr_ * dbToGain(lerpf(pts[i], pts[i + 1], x - (float)i));
}

void Engine::snapControls() {
    sBright_.snap(brightTarget()); sSweep_.snap(mv_.sweep); sDetune_.snap(mv_.detCents);
    sChorus_.snap(mv_.chorusMix);
    sDelay_.snap(mv_.delayMix);
    sRev_.snap(mv_.revMix);
    sRt_.snap(mv_.revRt);
    sVol_.snap(volumeTarget());
    sDouble_.snap(mv_.dbl);
    sSpread_.snap(mv_.spread);
    sBite_.snap(ctl_.bite);
    biteMix_ = ctl_.bite > 1e-4f ? 1.0f : 0.0f;
    sSpk_.snap(ctl_.speaker);
    sBend_.snap(bend_ * 2.0f);
    sMod_.snap(modTarget());
    brightPrev_ = brightCur_ = sBright_.cur;
    sweepPrev_ = sweepCur_ = mv_.sweep;
}

void Engine::wake() {
    idle_ = false;
    silent_ = 0;
    snapControls();
    controlTick();
    clearFx();
    delay_.snapTime();
}

void Engine::setupReverb() {
    const PatchDef& P = *P_;
    reverb_.setType(Reverb::Hall);
    reverb_.setSize(P.revRt > 3.0f ? 0.75f : 0.55f);
    reverb_.setDamping(0.45f);
    reverb_.setPreDelay(0.02f);
    reverb_.setModulation(0.5f);
    reverb_.setDiffusion(0.8f);
    reverb_.setWidth(1.0f);
    revRtSet_ = -1;
}

void Engine::applyPatch(int p) {
    cur_ = std::max(0, std::min(numPatches() - 1, p));
    P_ = &patch(cur_);
    const PatchDef& P = *P_;
    bass_ = P.lowMono || std::strcmp(P.cat, "BASS") == 0;
    updateMacros();
    for (Voice& v : v_) v.active = false;
    for (Voice& f : fade_) f.active = false;
    alloc_.reset();
    alloc_.setMode(P.vmode == VMode::Poly ? VoiceAllocator<kVoices>::Mode::Poly
                   : P.vmode == VMode::Mono ? VoiceAllocator<kVoices>::Mode::Mono
                                            : VoiceAllocator<kVoices>::Mode::Legato);
    if (pedal_) { VoiceEvent ev[kVoices]; alloc_.sustainPedal(true, ev); }
    driveG_ = dbToGain(P.driveDb);
    driveComp_ = 1.0f / std::sqrt(driveG_);
    if (P.chorusMode == ChorusMode::CZ) {
        for (Chorus* c : {&chL_, &chR_}) { c->setVoices(1); c->setRate(0.55f); c->setDelayMs(6.5f); c->setDepth(0.72f); }
    } else {
        for (Ensemble* e : {&enL_, &enR_}) { e->setRates(0.6f, 5.8f); e->setDepth(0.68f); }
    }
    delay_.setPingPong(true);
    delay_.setFeedback(P.delayFb);
    delay_.setDamping(0.59f);
    setupReverb();
    revRtSet_ = -1;
    gateFast_ = gateFastWant_ = false;
    snapControls();
    controlTick();
    clearFx();
    delay_.snapTime();
    feed.patch.store(cur_, std::memory_order_relaxed);
}

int Engine::activeVoices() const {
    int c = 0;
    for (const Voice& v : v_) c += v.active;
    return c;
}

// ------------------------------------------------------------------ MIDI
void Engine::handleEvent(const MidiEvent& e) {
    switch (e.type()) {
    case 0x90:
        if (e.data2 > 0) {
            const int k = e.data1 & 127;
            if (keyOns_[k] < 255) ++keyOns_[k];
            keyDown(k, (float)e.data2 / 127.0f);
            noteOn(k, (float)e.data2 / 127.0f);
            break;
        }
        [[fallthrough]];
    case 0x80: {
        const int k = e.data1 & 127;
        // an overlapped repeat of the same key in mono / legato: this note-off belongs to the older
        // note-on, so the newer note keeps sounding until its own note-off
        if (P_->vmode != VMode::Poly && keyOns_[k] > 1) { --keyOns_[k]; break; }
        keyOns_[k] = 0;
        keyUp(k);
        noteOff(k);
        break;
    }
    case 0xB0: {
        VoiceEvent ev[kVoices];
        switch (e.data1) {
        case 1: mod_ = (float)e.data2 / 127.0f; break;
        case 11: expr_ = (float)e.data2 / 127.0f; break;
        case 74: tilt_ = 0.4f * clampf(((float)e.data2 - 64.0f) / 63.0f, -1.0f, 1.0f); break;
        case 64: {
            const bool down = e.data2 >= 64;
            if (down != pedal_) { pedal_ = down; applyVoiceEvents(ev, alloc_.sustainPedal(down, ev)); }
            break;
        }
        case 120: killAll(0.003f); break;
        case 121:
            bend_ = 0; mod_ = 0;
            press_ = 0; expr_ = 1; tilt_ = 0;
            if (pedal_) { pedal_ = false; applyVoiceEvents(ev, alloc_.sustainPedal(false, ev)); }
            break;
        case 123:
            applyVoiceEvents(ev, alloc_.allNotesOff(ev)); numPend_ = 0; numHeld_ = 0;
            for (uint8_t& c : keyOns_) c = 0;
            break;
        default: break;
        }
        break;
    }
    case 0xD0: press_ = (float)e.data1 / 127.0f; break;
    case 0xE0: bend_ = clampf(e.bend(), -1.0f, 1.0f); break;
    default: break;
    }
}

void Engine::keyDown(int note, float vel) {
    keyUp(note);
    if (numHeld_ == 16) { for (int i = 1; i < 16; ++i) held_[i - 1] = held_[i]; --numHeld_; }
    held_[numHeld_++] = {note, vel};
}
void Engine::keyUp(int note) {
    for (int i = 0; i < numHeld_; ++i)
        if (held_[i].note == note) { for (int k = i + 1; k < numHeld_; ++k) held_[k - 1] = held_[k]; --numHeld_; return; }
}

void Engine::noteOn(int note, float vel) {
    if (pending_ >= 0) {   // patch switch in progress: play it on the new patch
        for (int i = 0; i < numPend_; ++i) if (pend_[i].note == note) { pend_[i].vel = vel; return; }
        if (numPend_ < 16) pend_[numPend_++] = {note, vel};
        return;
    }
    idle_ = false;
    silent_ = 0;
    VoiceEvent ev[kVoices];
    applyVoiceEvents(ev, alloc_.noteOn(note, vel, ev));
    feed.lastKey.store(note, std::memory_order_relaxed);
    feed.notes.fetch_add(1, std::memory_order_relaxed);
}

void Engine::noteOff(int note) {
    for (int i = 0; i < numPend_; ++i)
        if (pend_[i].note == note) { pend_[i] = pend_[--numPend_]; break; }
    VoiceEvent ev[kVoices];
    applyVoiceEvents(ev, alloc_.noteOff(note, ev));
}

void Engine::applyVoiceEvents(const VoiceEvent* ev, int n) {
    for (int i = 0; i < n; ++i) {
        const VoiceEvent& e = ev[i];
        Voice& v = v_[e.voice];
        switch (e.type) {
        case VoiceEvent::Release: releaseVoice(v); break;
        case VoiceEvent::Legato: startVoice(v, e.note, e.velocity, false, true); break;
        case VoiceEvent::Start: {
            if (!v.active) { startVoice(v, e.note, e.velocity, true, false); break; }
            // re-strike / mono retrigger: fast-attack patches restart fresh (lines back in phase, so
            // every chug of a riff hits the same) while the old sound crossfades out over the attack;
            // slow-attack patches (pads) continue from the current level (CZ slope rule), no dip
            const float atk = attackNow();
            const bool restrike = P_->vmode != VMode::Poly || v.note == e.note;
            if (!v.killing && restrike && atk > 0.05f) { startVoice(v, e.note, e.velocity, false, false); break; }
            // otherwise (and for a poly steal of a different note): hand the old sound to a fade
            // slot (3 ms; a re-strike fades over the new attack), start fresh
            const float fadeSec = restrike ? clampf(atk, 0.003f, 0.03f) : 0.003f;
            int s = 0;
            for (int k = 0; k < kFadeSlots; ++k) {
                if (!fade_[k].active) { s = k; break; }
                if (fade_[k].kill < fade_[s].kill) s = k;
            }
            const bool wasKilling = v.killing;
            fade_[s] = v;
            fade_[s].killing = true;
            if (!wasKilling) fade_[s].killStep = std::max(fade_[s].kill, 1e-6f) / (fadeSec * fs_);
            startVoice(v, e.note, e.velocity, true, false);
            break;
        }
        }
    }
}

float Engine::attackNow() const {   // the current DCA attack time of line 1 (s)
    const EnvDef& d = P_->l1.dca;
    float prev = d.start;
    for (int i = 0; i < d.n; ++i) {
        if (d.st[i].tgt > prev) return std::max(macro::attackSec(mv_.attack, d.st[i].ms * 0.001f, mv_.full), 0.0005f);
        prev = d.st[i].tgt;
    }
    return 0.0005f;
}

void Engine::releaseVoice(Voice& v) {
    if (!v.active) return;
    v.gate = false;
    for (Line& l : v.l)
        for (EnvRt* e : {&l.dca, &l.dcw}) {   // RELEASE counts from now, not from the note-on
            e->relLen = macro::releaseSec(mv_.release, e->relSec, mv_.full) * e->relKf * fs_;
            e->release();
        }
}

void Engine::killAll(float sec) {
    for (int i = 0; i < kVoices; ++i) {
        Voice& v = v_[i];
        if (!v.active) continue;
        v.killing = true;
        v.killStep = std::max(v.kill, 1e-6f) / (sec * fs_);
    }
    for (Voice& f : fade_) if (f.active) f.killStep = std::max(f.killStep, f.kill / (sec * fs_));
    numPend_ = 0;
    numHeld_ = 0;
    for (uint8_t& c : keyOns_) c = 0;
}

void Engine::startVoice(Voice& v, int note, float vel, bool fresh, bool legato) {
    const PatchDef& P = *P_;
    const float key = (float)(note + 12 * ctl_.octave);
    if (legato && v.active) {
        v.note = note;
        v.key = key;
        v.pitchTarget = key;
        if (P.glideMs > 0.0f) v.glideStep = 12.0f / (P.glideMs * 0.001f * fs_);
        else v.pitch = key;
        v.gate = true;
        return;
    }
    if (!v.active) fresh = true;
    v.active = true;
    v.gate = true;
    v.killing = false;
    v.kill = 1.0f;
    v.note = note;
    v.vel = vel;
    v.key = key;
    v.pitchTarget = v.pitch = key;
    v.velAmp = (1.0f - P.velAmp) + P.velAmp * std::pow(vel, 1.6f);
    v.velDcw = P.velDcw * (vel - 0.75f);
    if (ctl_.touch != 0.5f) {   // TOUCH: 0 = every note as at velocity 100, 1 = the widest dynamics
        const float t = 2.0f * ctl_.touch;
        const float depth = t < 1.0f ? P.velAmp * t : lerpf(P.velAmp, std::max(P.velAmp, 0.97f), t - 1.0f);
        const float vc = std::pow(vel, 1.6f), v100 = 0.68215f;   // (100 / 127) ^ 1.6
        v.velAmp = (1.0f - P.velAmp + P.velAmp * v100) * (1.0f - depth + depth * vc) / (1.0f - depth + depth * v100);
        const float dd = t < 1.0f ? P.velDcw * t : lerpf(P.velDcw, std::max(1.6f * P.velDcw, 0.4f), t - 1.0f);
        const float at100 = 100.0f / 127.0f - 0.75f;
        v.velDcw = P.velDcw * at100 + dd * (vel - 100.0f / 127.0f);
    }
    v.velL2 = clampf(1.0f + P.velL2 * 2.0f * (vel - 0.75f), 0.0f, 2.0f);
    if (!dbgNoPitchEnv && P.pitchEnvMs > 0.0f && P.pitchEnvSt != 0.0f) {
        v.pe = P.pitchEnvSt;
        v.peLeft = std::max(1, (int)(P.pitchEnvMs * 0.001f * fs_));
        v.peStep = -P.pitchEnvSt / (float)v.peLeft;
    } else { v.pe = 0; v.peLeft = 0; v.peStep = 0; }
    v.lfoPhase = P.lfoRand ? v.rng.uniform() : 0.0f;
    v.lfoDelay = (int)(P.lfoDelayMs * 0.001f * fs_);
    const bool fadeIn = P.lfoDelayMs > 0.0f || P.lfoFadeMs > 0.0f;
    v.lfoFade = fadeIn ? 0.0f : 1.0f;
    v.lfoFadeStep = 1.0f / (std::max(P.lfoFadeMs, 50.0f) * 0.001f * fs_);

    if (fresh) {
        // both lines start in phase: every strike of a note has the same level and the same low end
        // (a random 1' phase made the bass fundamental cancel by up to 40 dB on some strikes)
        v.l[0].osc.reset(0.0f);
        v.l[1].osc.reset(0.0f);
        for (Line& l : v.l) { l.dc.reset(); l.dcw.level = 0; l.dca.level = 0; }
        v.ringDc.reset();
        v.ringHb.reset();
        v.thick.reset(0.0f);
        v.thickDc.reset();
        v.lowLock.reset();
        v.noiseAcc = 0; v.noiseVal = 0;
    }
    v.lowLock.setCutoffFast(2.5f * fastMidiToHz(key + P.l1.semis));
    v.l[0].osc.setShapes(P.l1.a, P.l1.b);
    v.l[1].osc.setShapes(P.l2.a, P.l2.b);
    v.thick.setShapes(P.l1.a, P.l1.b);
    v.l[0].osc.setRomPos((key + P.l1.semis - 24.0f) / 12.0f);
    v.l[1].osc.setRomPos((key + P.l2.semis - 24.0f) / 12.0f);
    v.thick.setRomPos((key + P.l1.semis - 24.0f) / 12.0f);
    setupEnvs(v, fresh);
    // SWEEP > 0.5 on a static-DCW patch: a note-on DCW blip (180 ms). It opens upwards, or, when the
    // patch already sits near full DCW, starts darker and opens up to it (a swell).
    if (mv_.blip > 0.0f) {
        const float lvl = v.l[0].dcwStaticLvl;
        v.blip = 1.0f;
        if (mv_.full) {   // longer (a slow attack would hide it), as far as there is room, always the same way
            v.blipStep = 1.0f / ((0.15f + 0.35f * mv_.blip + attackNow()) * fs_);
            v.blipAmt = lvl <= 0.6f ? mv_.blip * (1.0f - lvl) : -mv_.blip * 0.95f * lvl;
        } else {
            const float a = 0.6f * mv_.blip;
            v.blipStep = 1.0f / (0.18f * fs_);
            v.blipAmt = lvl + a <= 1.0f ? a : -a;
        }
    } else { v.blip = 0; v.blipStep = 0; v.blipAmt = 0; }
    v.snapAmt = mv_.snap;
    v.snap = mv_.snap > 0.0f ? 1.0f : 0.0f;
    v.age = ++age_;
}

void Engine::setupEnvs(Voice& v, bool fresh) {
    const PatchDef& P = *P_;
    const float A = mv_.attack, D = mv_.decay, R = mv_.release;
    const bool full = mv_.full;
    const float note = v.key;
    const float kfPos = clampf((note - 48.0f) / 48.0f, 0.0f, 1.0f);
    const float msToS = 0.001f * fs_;
    for (int k = 0; k < 2; ++k) {
        const LineDef& ld = k == 0 ? P.l1 : P.l2;
        Line& L = v.l[k];
        L.semis = ld.semis;
        L.kfW = 1.0f - 0.075f * ld.kfW * kfPos;
        const float kfA = std::exp2(-ld.kfA / 9.0f * (note - 60.0f) / 24.0f);
        // ---- DCA
        {
            EnvRt& e = L.dca;
            const EnvDef& d = ld.dca;
            e.n = 0;
            e.sus = d.sus;
            float prev = d.start;
            if (d.n == 0) { e.tgt[0] = d.start; e.len[0] = 0.003f * fs_; e.n = 1; e.sus = 0; }
            for (int i = 0; i < d.n; ++i) {
                const float tgt = d.st[i].tgt;
                float sec = d.st[i].ms * 0.001f;
                if (tgt > prev) {
                    if (d.sus < 0 || i <= d.sus) sec = macro::attackSec(A, sec, full);
                    if (i == 0) sec = std::max(sec, 0.0005f);
                } else sec = macro::decaySec(D, sec) * kfA;
                e.tgt[e.n] = tgt;
                e.len[e.n] = sec * fs_;
                ++e.n;
                prev = tgt;
            }
            if (e.sus >= 0 && D < 0.5f) {
                const float m = mv_.susMul;
                const float before = e.sus > 0 ? e.tgt[e.sus - 1] : d.start;
                if (e.tgt[e.sus] > before) {   // sustain reached by a rising stage: implicit decay
                    e.tgt[e.n] = e.tgt[e.sus] * m;
                    e.len[e.n] = macro::decaySec(D, 0.3f) * kfA * fs_;
                    e.sus = e.n;
                    ++e.n;
                } else e.tgt[e.sus] *= m;
            }
            const float rel = (d.relMs >= 0 ? d.relMs : P.relMs) * 0.001f;
            e.relTgt = 0;
            e.relSec = rel; e.relKf = kfA;
            e.relLen = macro::releaseSec(R, rel, full) * kfA * fs_;
            e.relHold = false;
            e.start(fresh, d.start);
        }
        // ---- DCW
        {
            EnvRt& e = L.dcw;
            const EnvDef& d = ld.dcw;
            e.n = 0;
            e.sus = d.sus;
            if (!fresh && std::fabs(e.level - d.start) > 0.01f) {   // retrigger: glide to the start level
                e.tgt[0] = d.start;
                e.len[0] = 3.0f * msToS;
                e.n = 1;
                if (e.sus >= 0) ++e.sus;
            }
            float prev = d.start;
            for (int i = 0; i < d.n; ++i) {
                const float tgt = d.st[i].tgt;
                float sec = d.st[i].ms * 0.001f;
                if (tgt > prev) { if (d.sus < 0 || i <= d.sus) sec = macro::attackSec(A, sec, full); }
                else sec = macro::decaySec(D, sec);
                e.tgt[e.n] = tgt;
                e.len[e.n] = std::max(sec, 0.0003f) * fs_;
                ++e.n;
                prev = tgt;
            }
            L.dcwStaticLvl = d.sus >= 0 ? d.st[d.sus].tgt : (d.n > 0 ? d.st[d.n - 1].tgt : d.start);
            L.dcwStatic = macro::dcwStatic(d);
            e.relHold = d.relMs < 0;
            e.relTgt = d.relTgt;
            e.relSec = std::max(d.relMs, 1.0f) * 0.001f; e.relKf = 1.0f;
            e.relLen = macro::releaseSec(R, e.relSec, full) * fs_;
            if (e.n == 0) { e.hold = true; e.ended = true; e.released = false; e.stage = 0; if (fresh) e.level = d.start; }
            else {
                const float from = (e.n > d.n) ? e.level : d.start;
                if (fresh) e.level = d.start;
                e.released = false; e.ended = false; e.stage = 0;
                e.begin(0, from);
            }
        }
    }
}

// ------------------------------------------------------------------ control rate (every 32 samples)
void Engine::controlTick() {
    const PatchDef& P = *P_;
    sBright_.setTarget(brightTarget());
    brightPrev_ = brightCur_;
    brightCur_ = sBright_.next(kCtl);
    sSweep_.setTarget(mv_.sweep);
    sweepPrev_ = sweepCur_;
    sweepCur_ = sSweep_.next(kCtl);
    sDetune_.setTarget(mv_.detCents);
    const float det = sDetune_.next(kCtl) * 0.01f;
    sDouble_.setTarget(mv_.dbl);
    dblLevel_ = sDouble_.next(kCtl);
    sSpread_.setTarget(mv_.spread);
    spread_ = sSpread_.next(kCtl);
    // detune split (semitones). Locked bass: line 1 stays in tune and owns the fundamental
    switch (P.lines) {
    case LineMode::Double:
    case LineMode::Dual: lineDet_[0] = lock_ ? 0.0f : -0.5f * det; lineDet_[1] = lock_ ? det : 0.5f * det; break;
    case LineMode::Single: {
        const float c = mv_.dblCents * 0.01f;
        // FULL: without the copy the line sits exactly on pitch
        lineDet_[0] = lock_ ? 0.0f : -0.5f * c * (mv_.full ? std::min(1.0f, 4.0f * mv_.dbl) : 1.0f);
        lineDet_[1] = lineDet_[0] + c;
        break;
    }
    case LineMode::Ring: lineDet_[0] = 0; lineDet_[1] = det; break;
    }
    thickDet_ = mv_.dblCents * 0.01f;
    sChorus_.setTarget(mv_.chorusMix);
    if (P.chorusMode == ChorusMode::CZ) for (Chorus* c : {&chL_, &chR_}) { c->setDepth(0.72f * mv_.chorusDepth); c->setRate(0.55f * mv_.chorusRate); }
    else for (Ensemble* c : {&enL_, &enR_}) { c->setDepth(0.68f * mv_.chorusDepth); c->setRates(0.6f * mv_.chorusRate, 5.8f); }
    sDelay_.setTarget(mv_.delayMix);
    sRev_.setTarget(mv_.revMix);
    sVol_.setTarget(volumeTarget());
    sBite_.setTarget(ctl_.bite);
    sSpk_.setTarget(ctl_.speaker);
    const float spk = sSpk_.cur < 1e-4f && ctl_.speaker <= 0.0f ? 0.0f : sSpk_.cur;
    spk_.setAmount(spk, speakerLevelDb(P, spk));
    crunch_.setAmount(mv_.crunch);
    const float fc = std::min(P.toneHz * macro::brightTone(brightCur_), 0.45f * fs_);
    toneL_.setCutoffFast(fc);
    toneR_.setCutoffFast(fc);
    if (P.delayBeats > 0) {
        delaySec_ = StereoDelay::syncSeconds(P.delayBeats, bpm_);
        delay_.setTime(delaySec_);
    }
    // the reverb time moves with a glide: its loop gains would step otherwise
    sRt_.setTarget(mv_.revRt);
    const float rt = std::fabs(sRt_.target - sRt_.cur) < 0.002f * sRt_.target ? (sRt_.snap(), sRt_.cur) : sRt_.next(kCtl);
    if (rt != revRtSet_) { reverb_.setDecay(rt); revRtSet_ = rt; }
    if (P.mod.gateSwitch) {
        const float mw = sMod_.cur;
        if (!gateFastWant_ && mw >= 0.55f) gateFastWant_ = true;
        else if (gateFastWant_ && mw <= 0.45f) gateFastWant_ = false;
    }
    // voice levels for quietest-voice stealing, GUI feed
    int newest = -1;
    for (int i = 0; i < kVoices; ++i) {
        const Voice& v = v_[i];
        if (!v.active) continue;
        alloc_.setVoiceLevel(i, voiceLevel(v));
        if (P.lfoVowel > 0.0f)
            v_[i].l[0].osc.setRomPos((v.key + P.l1.semis - 24.0f) / 12.0f + P.lfoVowel * tri(v.lfoPhase));
        if (newest < 0 || v.age > v_[newest].age) newest = i;
    }
    if (newest >= 0) {
        const Voice& v = v_[newest];
        const float e = clampf((v.l[0].dcw.level + v.velDcw) * v.l[0].kfW, 0.0f, 1.0f);
        feed.dcw.store(macro::bright(e, brightCur_), std::memory_order_relaxed);
        const float e2 = clampf((v.l[1].dcw.level + v.velDcw) * v.l[1].kfW, 0.0f, 1.0f);
        feed.dcw2.store(macro::bright(e2, brightCur_), std::memory_order_relaxed);
    }
}

// keys and meters for the editor, once per block
void Engine::feedVoices(int n) {
    for (int i = 0; i < kVoices; ++i) {
        const Voice& v = v_[i];
        uint32_t w = 0;
        if (v.active) {
            const uint32_t vel = (uint32_t)(clampf(v.vel, 0.0f, 1.0f) * 127.0f + 0.5f);
            const uint32_t lvl = (uint32_t)(clampf(voiceLevel(v), 0.0f, 1.0f) * 255.0f + 0.5f);
            w = (uint32_t)(v.note & 127) | vel << 7 | (v.gate ? 1u << 14 : 0u) | lvl << 15 | (v.age & 511u) << 23;
        }
        feed.voice[i].store(w, std::memory_order_relaxed);
    }
    const float fall = std::exp(-(float)n / (0.12f * fs_));
    feed.levL.store(pkL_, std::memory_order_relaxed);
    feed.levR.store(pkR_, std::memory_order_relaxed);
    feed.low.store(pkLow_, std::memory_order_relaxed);
    pkL_ *= fall; pkR_ *= fall; pkLow_ *= fall;
}

float Engine::voiceLevel(const Voice& v) const {
    const float a = v.l[0].dca.level;
    return a * a * v.kill;
}

bool Engine::voiceDone(const Voice& v) const {
    if (v.killing && v.kill <= 0.0f) return true;
    const LineMode lm = P_->lines;
    if (lm == LineMode::Ring || lm == LineMode::Single) return v.l[0].dca.silent();
    return v.l[0].dca.silent() && v.l[1].dca.silent();
}

// ------------------------------------------------------------------ voice render
void Engine::renderVoice(Voice& v, int n, float* L, float* R) {
    const PatchDef& P = *P_;
    const float invFs = 1.0f / fs_;
    const bool noLfo = dbgNoLfo;
    const float lfoInc = P.lfoHz * invFs;
    const LineMode lm = P.lines;
    const bool copy = lm == LineMode::Double || lm == LineMode::Single;
    const float dbl = dblLevel_;
    const bool useL2 = lm != LineMode::Single || dbl > 1e-4f;
    // stereo spread only for the same-timbre doubling (1+1' / 1'), never on BASS (mono low end).
    // DUAL lines are different sounds: spreading them would just pan the patch off centre.
    // The spread also fades out towards the bottom of the keyboard (C2 mono .. C5 full): low notes
    // stay centred and mono-compatible on any patch.
    // FULL: the spread comes in with the copy, or the line alone would sit on one side
    const float sp = (copy && !bass_) ? (mv_.full && lm == LineMode::Single ? dbl : 1.0f) * spread_ * clampf((v.key - 36.0f) * (1.0f / 36.0f), 0.0f, 1.0f) : 0.0f;
    const bool ring = lm == LineMode::Ring;
    const float lev1 = P.l1.level, lev2 = P.l2.level;
    float g1 = lev1, g2 = lev2;
    if (lm == LineMode::Double) g1 = g2 = 0.70710678f;
    else if (lm == LineMode::Single) { const float c = 1.0f / std::sqrt(1.0f + dbl * dbl); g1 = lev1 * c; g2 = lev1 * dbl * c; }
    const float gl = g1 + g2;                // locked bass
    const bool lock = lock_ && useL2;
    const bool thick = thick_ && dbl > 1e-4f;
    // the copy of line 1 (FULL): voices alternate sides, so a chord does not lean
    const float tc = thick ? 1.0f / std::sqrt(1.0f + dbl * dbl) : 1.0f;
    const float tsp = thick && !bass_ ? dbl * spread_ * clampf((v.key - 36.0f) * (1.0f / 36.0f), 0.0f, 1.0f) * ((v.age & 1) ? 1.0f : -1.0f) : 0.0f;
    const float snapC = v.snap > 0.0f ? std::exp(-invFs / 0.007f) : 0.0f;
    const float ringMix = P.ringMix;
    const int ph0 = (int)(clock_ % kCtl);
    const float bStep = (brightCur_ - brightPrev_) * (1.0f / kCtl);
    const float sStep = (sweepCur_ - sweepPrev_) * (1.0f / kCtl);
    const float d0 = lineDet_[0], d1 = lineDet_[1];

    for (int i = 0; i < n; ++i) {
        const float mw = modBuf_[i];
        const float b = brightPrev_ + bStep * (float)(ph0 + i);
        const float sw = macro::sweepMul(sweepPrev_ + sStep * (float)(ph0 + i));
        // ---- pitch
        if (v.pitch != v.pitchTarget) {
            if (v.pitch < v.pitchTarget) { v.pitch += v.glideStep; if (v.pitch > v.pitchTarget) v.pitch = v.pitchTarget; }
            else { v.pitch -= v.glideStep; if (v.pitch < v.pitchTarget) v.pitch = v.pitchTarget; }
        }
        if (v.peLeft > 0) { v.pe += v.peStep; if (--v.peLeft == 0) v.pe = 0; }
        float lfo = 0.0f, lfoRaw = 0.0f;
        if (!noLfo) {
            if (v.lfoDelay > 0) --v.lfoDelay;
            else if (v.lfoFade < 1.0f) { v.lfoFade += v.lfoFadeStep; if (v.lfoFade > 1.0f) v.lfoFade = 1.0f; }
            v.lfoPhase += lfoInc;
            if (v.lfoPhase >= 1.0f) v.lfoPhase -= 1.0f;
            lfoRaw = tri(v.lfoPhase);
            lfo = lfoRaw * v.lfoFade;
        }
        float snap = 0.0f;
        if (v.snap > 0.0f) { snap = v.snap * v.snapAmt; v.snap *= snapC; if (v.snap < 0.002f) v.snap = 0.0f; }
        const float base = v.pitch + bendBuf_[i] + v.pe + 5.0f * snap * v.snap + (lfo * P.lfoVib + lfoRaw * P.mod.vib * mw) * 0.01f;
        const float trem = 1.0f + lfo * P.lfoAmp + lfoRaw * P.mod.trem * mw;
        const float lfoDcw = (lfo * P.lfoDcw + lfoRaw * P.mod.lfoDcw * mw) * sw;
        float blip = 0.0f;
        if (v.blip > 0.0f) { blip = v.blipAmt * v.blip * v.blip; v.blip -= v.blipStep; }

        // ---- line 1
        Line& A = v.l[0];
        const float pA = base + A.semis + d0;
        const float dtA = fastMidiToHz(pA) * invFs;
        if ((P.l1.noise > 0.0f || P.mod.noise > 0.0f) && !dbgNoNoise) {
            v.noiseAcc += 4.0f * dtA;
            if (v.noiseAcc >= 1.0f) { v.noiseAcc -= std::floor(v.noiseAcc); v.noiseVal = 0.5f * v.rng.bipolar(); }
        }
        float e1 = A.dcw.next();
        e1 = A.dcwStaticLvl + (e1 - A.dcwStaticLvl) * sw;
        if (A.dcwStatic) e1 += blip;
        e1 += 0.8f * snap;
        e1 = (e1 + v.velDcw + P.mod.dcw * mw + lfoDcw) * A.kfW;
        const float L1 = macro::bright(clampf(e1, 0.0f, 1.0f), b);
        float a0x, a1x;   // line 1 at the 2x rate (kept for the ring product)
        A.osc.process2x(dtA, (pA - 69.0f) * (1.0f / 12.0f) + log2Ref_, L1, (P.l1.noise + P.mod.noise * mw) * v.noiseVal, a0x, a1x);
        float y1 = A.dc.process(A.osc.down(a0x, a1x));
        float a1 = A.dca.next();
        a1 *= a1;

        float outL, outR;
        if (useL2) {
            Line& B = v.l[1];
            const float pB = base + B.semis + d1 + P.mod.l2Pitch * mw;
            const float dtB = fastMidiToHz(pB) * invFs;
            float e2 = B.dcw.next();
            e2 = B.dcwStaticLvl + (e2 - B.dcwStaticLvl) * sw;
            if (B.dcwStatic) e2 += blip;
            e2 += 0.8f * snap;
            e2 = (e2 + v.velDcw + (copy ? P.mod.dcw : 0.0f) * mw + P.mod.dcwL2 * mw + lfoDcw) * B.kfW;
            // RING: v1.1 left line 2 out of BRIGHT, so the upper half could get darker
            const float L2 = ring ? (mv_.full && b > 0.5f ? macro::bright(clampf(e2, 0.0f, 1.0f), b) : clampf(e2, 0.0f, 1.0f)) : macro::bright(clampf(e2, 0.0f, 1.0f), b);
            const float l2dt = (pB - 69.0f) * (1.0f / 12.0f) + log2Ref_;
            float a2 = B.dca.next();
            a2 *= a2;
            if (P.mod.l2Floor > 0.0f) a2 = std::max(a2, P.mod.l2Floor * mw * a1);
            if (ring) {
                // multiply at the 2x rate, then decimate: the sum frequencies no longer fold back
                float b0x, b1x;
                B.osc.process2x(dtB, l2dt, L2, 0.0f, b0x, b1x);
                const float prod = v.ringHb.down(a0x * b0x, a1x * b1x);
                const float o = a1 * lev1 * (ringMix * v.ringDc.process(prod) * a2 + (1.0f - ringMix) * y1);
                outL = outR = o;
            } else {
                float y2 = B.osc.process(dtB, l2dt, L2, copy ? (P.l1.noise + P.mod.noise * mw) * v.noiseVal : 0.0f);
                y2 = B.dc.process(y2);
                float o1 = y1 * a1 * g1;
                float o2 = y2 * a2 * (g2 + (lm == LineMode::Dual ? P.mod.l2Level * mw : 0.0f)) * (lm == LineMode::Dual ? v.velL2 : 1.0f);
                if (lock) {
                    if (((ph0 + i) & 15) == 0) v.lowLock.setCutoffFast(2.5f * dtA * fs_);
                    o2 = v.lowLock.process(g2 * (y2 * a2 - y1 * a1));
                    o1 = gl * y1 * a1;
                }
                outL = o1 * (1.0f + sp) + o2 * (1.0f - sp);
                outR = o1 * (1.0f - sp) + o2 * (1.0f + sp);
                if (thick) {
                    const float pC = pA + thickDet_;
                    float y3 = v.thick.process(fastMidiToHz(pC) * invFs, (pC - 69.0f) * (1.0f / 12.0f) + log2Ref_, L1, 0.0f);
                    y3 = v.thickDc.process(y3) * a1 * g1;
                    if (bass_) {
                        if (((ph0 + i) & 15) == 0) v.lowLock.setCutoffFast(2.5f * dtA * fs_);
                        outL = outR = o1 + o2 + tc * dbl * v.lowLock.process(y3 - o1);
                    } else {
                        const float a = o1 * tc, b2 = y3 * dbl * tc;
                        outL = o2 + a * (1.0f + tsp) + b2 * (1.0f - tsp);
                        outR = o2 + a * (1.0f - tsp) + b2 * (1.0f + tsp);
                    }
                }
            }
        } else {
            v.l[1].dca.next();
            v.l[1].dcw.next();
            outL = outR = y1 * a1 * g1;
        }
        float g = v.velAmp * trem * kVoiceGain * (1.0f + 0.5f * snap);
        if (v.killing) {
            g *= v.kill;
            v.kill -= v.killStep;
            if (v.kill < 0.0f) v.kill = 0.0f;
        }
        L[i] += outL * g;
        R[i] += outR * g;
    }
}

// ------------------------------------------------------------------ segment render + FX
void Engine::renderSegment(int n, float* outL, float* outR) {
    const PatchDef& P = *P_;
    sBend_.setTarget(bend_ * 2.0f);
    sMod_.setTarget(modTarget());
    for (int i = 0; i < n; ++i) { bendBuf_[i] = sBend_.next(); modBuf_[i] = sMod_.next(); }
    std::memset(busL_, 0, sizeof(float) * (size_t)n);
    std::memset(busR_, 0, sizeof(float) * (size_t)n);
    for (int k = 0; k < kVoices; ++k) {
        Voice& v = v_[k];
        if (!v.active) continue;
        renderVoice(v, n, busL_, busR_);
        if (voiceDone(v)) { v.active = false; alloc_.voiceFinished(k); }
    }
    for (Voice& f : fade_) {
        if (!f.active) continue;
        renderVoice(f, n, busL_, busR_);
        if (f.kill <= 0.0f) f.active = false;
    }

    const bool full = mv_.full;
    const bool sendHp = full && bass_ && isDry(P);
    const bool drive = driveG_ > 1.0001f;
    const double ppqPerSample = bpm_ / 60.0 / fs_;
    const float gateSlew = 1.0f / (0.003f * fs_), biteStep = 1.0f / (0.010f * fs_);
    const bool fx = !dbgFxBypass;
    bool bad = false, switched = false;
    for (int i = 0; i < n; ++i) {
        // after a patch switch inside this segment the old voices are gone: their remaining bus
        // samples are dropped (the new patch's freshly cleared FX must not see them)
        float l = switched ? 0.0f : busL_[i], r = switched ? 0.0f : busR_[i];
        if (fx) {
            if (drive) {
                float u[2], d[2];
                osL_.upsample(l, u);
                d[0] = fastTanh(u[0] * driveG_) * driveComp_; d[1] = fastTanh(u[1] * driveG_) * driveComp_;
                l = osL_.downsample(d);
                osR_.upsample(r, u);
                d[0] = fastTanh(u[0] * driveG_) * driveComp_; d[1] = fastTanh(u[1] * driveG_) * driveComp_;
                r = osR_.downsample(d);
                l = driveDcL_.process(l);
                r = driveDcR_.process(r);
            }
            crunch_.process(l, r);
            l = toneL_.process(l);
            r = toneR_.process(r);
            const float ba = sBite_.next();
            const float bm = ba > 1e-4f ? 1.0f : 0.0f;
            if (biteMix_ > 0.0f || bm > 0.0f) {
                biteMix_ = bm > biteMix_ ? std::min(1.0f, biteMix_ + biteStep) : bm < biteMix_ ? std::max(0.0f, biteMix_ - biteStep) : bm;
                bite_.process(l, r, ba, trim_, bass_, biteMix_);
                if (biteMix_ <= 0.0f) bite_.reset();
            }
        }
        if (P.gateBeats > 0.0f && fx) {
            double q;   // position in cycles of the patch division
            if (playing_) { q = (ppq_ + (double)(blockPos_ + i) * ppqPerSample) / P.gateBeats + 1e-9; gateFree_ = q; }
            else { gateFree_ += ppqPerSample / P.gateBeats; if (gateFree_ > 1e6) gateFree_ -= 1e6; q = gateFree_; }
            const double cq = q - std::floor(q);
            if (cq < gateLastCoarse_) gateFast_ = gateFastWant_;   // switch division only on the grid
            gateLastCoarse_ = cq;
            const double fq = gateFast_ ? q * (double)(P.gateBeats / 0.125f) : q;
            const float ph = (float)(fq - std::floor(fq));
            const float tgt = ph < 0.55f ? 1.0f : 0.0f;
            if (gate_ < tgt) gate_ = std::min(tgt, gate_ + gateSlew);
            else if (gate_ > tgt) gate_ = std::max(tgt, gate_ - gateSlew);
            const float gg = 1.0f - P.gateDepth + P.gateDepth * gate_;
            l *= gg; r *= gg;
            if (dbgGate && dbgGatePos < dbgGateLen) dbgGate[dbgGatePos++] = gg;
        }
        if (fx) {
            // chorus / ensemble on the band above ~160 Hz only; the lows pass dry (no comb wobble,
            // mono-safe). At mix 0 the split sums back to the input exactly.
            const float cm = sChorus_.next();
            const float hl = chHpL_.process(l), hr = chHpR_.process(r);
            const float lowL = l - hl, lowR = r - hr;
            float a, b, junk;
            if (P.chorusMode == ChorusMode::CZ) {
                chL_.setMix(cm); chR_.setMix(cm);
                chL_.process(hl, a, junk);
                chR_.process(hr, junk, b);
            } else {
                enL_.setMix(cm); enR_.setMix(cm);
                enL_.process(hl, a, junk);
                enR_.process(hr, junk, b);
            }
            l = lowL + a; r = lowR + b;
            const float sa = sSpk_.next();
            if (sa > 1e-4f) { spk_.process(l, r, sa, trim_); spkOn_ = true; }
            else if (spkOn_) { spk_.reset(); spkOn_ = false; }
            if (P.delayBeats > 0.0f) { delay_.setMix(sDelay_.next()); delay_.process(l, r); }
            const float rm = sRev_.next();
            reverb_.setMix(rm);
            if (sendHp) {   // room for a dry bass: the signal stays whole, the lows stay out of the room
                float a2 = rvHpL_.process(l), b2 = rvHpR_.process(r);
                const float keepL = l - (1.0f - rm) * a2, keepR = r - (1.0f - rm) * b2;
                reverb_.process(a2, b2);
                l = keepL + a2; r = keepR + b2;
            } else reverb_.process(l, r);
        }
        float g = sVol_.next() * swGain_ * swGain_ * (3.0f - 2.0f * swGain_);
        if (swStep_ != 0.0f) {
            swGain_ += swStep_;
            if (swStep_ < 0.0f && swGain_ <= 0.0f) {
                swGain_ = 0.0f;
                const int target = pending_;
                pending_ = -1;
                // keys still held whose notes were sounding, plus keys pressed during the fade, play
                // on in the new patch (oldest first: a mono patch ends on the newest key). Decayed
                // plucks are not re-struck; pedal-held notes whose keys are up end with the old patch.
                PendingNote keys[16];
                int nk = 0;
                const bool monoNow = P_->vmode != VMode::Poly;
                bool anySounding = false;
                for (int k = 0; k < numHeld_; ++k) {
                    bool on = false;
                    for (const Voice& vv : v_) on |= vv.active && vv.gate && !vv.killing && vv.note == held_[k].note;
                    for (int q = 0; q < numPend_; ++q) on |= pend_[q].note == held_[k].note;
                    anySounding |= on;
                    if (on) keys[nk++] = held_[k];
                }
                if (monoNow && anySounding) { nk = numHeld_; for (int k = 0; k < nk; ++k) keys[k] = held_[k]; }
                applyPatch(target);
                switched = true;
                // everything old is cleared, so there is nothing to fade: the new notes keep their attack
                swGain_ = 1.0f;
                swStep_ = 0.0f;
                numPend_ = 0;
                for (int k = 0; k < nk; ++k) noteOn(keys[k].note, keys[k].vel);
            } else if (swStep_ > 0.0f && swGain_ >= 1.0f) { swGain_ = 1.0f; swStep_ = 0.0f; }
        }
        l *= g;
        r *= g;
        if (full) lim_.process(l, r);
        else { l = safety(l); r = safety(r); }
        if (!(std::fabs(l) < 10.0f) || !(std::fabs(r) < 10.0f)) { l = r = 0.0f; bad = true; }
        outL[i] = l;
        outR[i] = r;
    }
    int sp = feed.scopePos.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) {
        scAcc_ += outL[i] + outR[i];
        pkL_ = std::max(pkL_, std::fabs(outL[i]));
        pkR_ = std::max(pkR_, std::fabs(outR[i]));
        if (++scCnt_ < scDec_) continue;
        const float x = 0.5f * scAcc_ / (float)scDec_;
        lowSt_ += 0.04f * (x - lowSt_);   // 150 Hz at 24000 points/s
        pkLow_ = std::max(pkLow_, std::fabs(lowSt_));
        feed.scope[sp].store(x, std::memory_order_relaxed);
        sp = (sp + 1) & (GuiFeed::kScope - 1);
        scCnt_ = 0; scAcc_ = 0;
    }
    feed.scopePos.store(sp, std::memory_order_relaxed);
    if (bad) {   // never pass garbage on: silence and restart cleanly
        for (Voice& v : v_) v.active = false;
        for (Voice& f : fade_) f.active = false;
        alloc_.reset();
        clearFx();
    }
}

void Engine::process(const MidiEvent* ev, int nev, const Transport& tr, const Controls& ctl, int patchIdx,
                     float* outL, float* outR, int n) {
    if (n <= 0) {   // still apply events (flush calls) so nothing sticks
        for (int k = 0; k < nev; ++k) handleEvent(ev[k]);
        return;
    }
    ctl_ = ctl;
    for (float& k : ctl_.knob) k = clampf(k, 0.0f, 1.0f);
    updateMacros();
    patchIdx = std::max(0, std::min(numPatches() - 1, patchIdx));
    bpm_ = (tr.valid && tr.bpm > 1.0) ? tr.bpm : 120.0;
    ppq_ = tr.ppq;
    playing_ = tr.valid && tr.playing;
    feed.bend.store(bend_, std::memory_order_relaxed);
    feed.wheel.store(mod_, std::memory_order_relaxed);
    feed.beat.store(playing_ ? (float)(ppq_ - 4.0 * std::floor(ppq_ * 0.25)) : -1.0f, std::memory_order_relaxed);

    bool anyFade = false;
    for (const Voice& f : fade_) anyFade |= f.active;
    const bool silentNow = idle_ && activeVoices() == 0 && !anyFade;
    // ---- patch switching (click-free: fade out 8 ms, or 3 ms when no key is held, then switch)
    if (pending_ < 0) {
        if (patchIdx != cur_) {
            if (silentNow) applyPatch(patchIdx);
            else {   // a note on the change waits for this fade: keep it short when only tails ring
                bool held = false;
                for (const Voice& v : v_) held |= v.active && v.gate;
                pending_ = patchIdx;
                swStep_ = -1.0f / ((held ? 0.008f : 0.003f) * fs_);
            }
        }
    } else if (patchIdx == cur_) {   // switched back before the fade finished
        pending_ = -1;
        swStep_ = 1.0f / (0.005f * fs_);
        const int np = numPend_;
        numPend_ = 0;
        for (int k = 0; k < np; ++k) noteOn(pend_[k].note, pend_[k].vel);
    } else pending_ = patchIdx;

    // ---- idle: nothing sounding -> skip all DSP up to the first event, then wake up in a
    // canonical state (FX cleared, controls snapped), so the output never depends on block sizes
    int e = 0, i = 0;
    if (silentNow && pending_ < 0) {
        const int first = nev > 0 ? std::max(0, std::min(n - 1, (int)ev[0].offset)) : n;   // late events: still inside
        if (first > 0) {
            std::memset(outL, 0, sizeof(float) * (size_t)first);
            std::memset(outR, 0, sizeof(float) * (size_t)first);
            clock_ += (uint64_t)first;
            if (P_->gateBeats > 0.0f && !playing_) gateFree_ += (double)first * bpm_ / 60.0 / fs_ / P_->gateBeats;
        }
        if (first >= n) {
            feed.voices.store(0, std::memory_order_relaxed);
            feed.idle.store(true, std::memory_order_relaxed);
            lowSt_ = 0;
            feedVoices(n);
            return;
        }
        i = first;
        wake();
    }
    while (i < n) {
        while (e < nev && ev[e].offset <= i) handleEvent(ev[e++]);
        if ((clock_ % kCtl) == 0) controlTick();
        int seg = kCtl - (int)(clock_ % kCtl);
        seg = std::min(seg, n - i);
        if (e < nev) seg = std::min(seg, std::max(1, ev[e].offset - i));
        blockPos_ = i;
        renderSegment(seg, outL + i, outR + i);
        i += seg;
        clock_ += (uint64_t)seg;
    }
    while (e < nev) handleEvent(ev[e++]);   // offsets past the block (bad host): never drop note-offs

    // ---- idle detection (tails included)
    anyFade = false;
    for (const Voice& f : fade_) anyFade |= f.active;
    const int av = activeVoices();
    feed.voices.store(av, std::memory_order_relaxed);
    feedVoices(n);
    if (av == 0 && !anyFade && pending_ < 0 && swStep_ == 0.0f) {
        float pk = 0;
        for (int k = 0; k < n; ++k) pk = std::max(pk, std::max(std::fabs(outL[k]), std::fabs(outR[k])));
        if (pk < 1e-5f) silent_ += n; else silent_ = 0;
        const float window = 0.4f + (P_->delayBeats > 0 ? 4.0f * delaySec_ : 0.0f);
        if (!idle_ && silent_ > (int)(window * fs_)) { idle_ = true; clearFx(); }
    } else {
        silent_ = 0;
        idle_ = false;
    }
    feed.idle.store(idle_, std::memory_order_relaxed);
}

} // namespace pk
