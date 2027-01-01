// Hellforge engine implementation. See hellforge_engine.h.
#include "hellforge_engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace hf {

using synth::clampf;
using synth::dbToGain;
using synth::fastExp2;
using synth::fastTan;
using synth::sinLut;
using synth::sineTable;

namespace {
// DOUBLE: below kDoubleFull the second take would only be half there. Two half takes partly cancel each other (up to
// 4.5 dB down), so every setting above 0 starts at kDoubleFull and only the way there and back passes the blend.
constexpr float kDoubleFull = 0.1f;
inline float doubleAmount(float knob) { return doubleOn(knob) ? kDoubleFull + (1.0f - kDoubleFull) * knob : 0.0f; }
// Two takes side by side lose level against one in the middle, and the less the more of their difference is heard
// (side: 0.5 .. 1, measured)
inline float doubleMakeupDb(float side) { return 3.7f - 2.6f * side; }
constexpr float kDoubleCents = 5.0f;   // DOUBLE at 1: the takes are detuned by -+ this much
constexpr float kPunchDb = 7.0f, kPunchDuckDb = 1.5f, kClickGain = 0.12f;   // PUNCH at 1
const double kPiD = 3.14159265358979323846;
constexpr float kPiF = 3.14159265358979323846f;

// formant table, order A O U E I (so the sweeps A-O-U are neighbours)
const float kF1[5] = {730, 570, 300, 530, 270};
const float kF2[5] = {1090, 840, 870, 1840, 2290};
const float kF3[5] = {2440, 2410, 2240, 2480, 3010};

inline float knee(float x) {   // x / (1 + x^4)^(1/4): smooth hard knee
    const float x2 = x * x;
    return x / std::sqrt(std::sqrt(1.0f + x2 * x2));
}
const float kFuzzBias = tanhR(0.25f), kTubeBias = tanhR(0.12f);   // exact, so silence stays silent
// makeup so that a typical-level input keeps its level whatever the drive
inline float makeup(float G) { const float a = 0.3f; return a / std::max(1e-4f, tanhR(G * a)); }

// DRIVE below centre also eases the comp off ("almost clean" is also "not squashed")
inline float driveCompScale(float drive) { return drive < 0.5f ? 0.3f + 1.4f * drive : 1.0f; }

inline float coefFor(float sec, int len, float fs) {   // one-pole smoothing coefficient for a chunk
    if (sec <= 0.0f) return 1.0f;
    return 1.0f - std::exp(-(float)len / (sec * fs));
}

// soft clip: transparent below 0.85 (the limiter keeps normal output under -2 dBFS), smooth
// knee to a -0.3 dBFS ceiling
inline float safetyClip(float x) {
    const float c = 0.96605f, t = 0.85f;
    const float a = std::fabs(x);
    if (a <= t) return x;
    const float y = t + (c - t) * synth::fastTanh((a - t) / (c - t));
    return x < 0 ? -y : y;
}

// ---- ROT tables: 16 stepped 256-entry tables (wavetable-crusher style), shared and const
struct RotTables {
    float t[16][256];
    RotTables() {
        auto rnd = [](uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s & 0xFFFFFF) / 8388607.5f - 1.0f; };
        uint32_t s1 = 1u * 2654435761u + 1u, s2 = 2u * 2654435761u + 7u;
        for (int i = 0; i < 256; ++i) {
            const float x = (float)i / 127.5f - 1.0f;
            auto toX = [](int c) { return (float)(c & 255) / 127.5f - 1.0f; };
            int rev = 0;
            for (int b = 0; b < 8; ++b) if (i & (1 << b)) rev |= 1 << (7 - b);
            const float x3 = x * x * x, x5 = x3 * x * x, x7 = x5 * x * x;
            t[0][i] = x;
            t[1][i] = std::sin(kPiF * x);                                   // 2x sine fold
            t[2][i] = std::sin(1.5f * kPiF * x);                            // 3x sine fold
            t[3][i] = std::floor((x + 1.0f) * 3.0f) / 3.0f - 1.0f + 1.0f / 6.0f;   // 6-step staircase
            t[3][i] = clampf(t[3][i] * 1.2f, -1.0f, 1.0f);
            t[4][i] = 4.0f * x3 - 3.0f * x;                                 // Chebyshev T3
            t[5][i] = 16.0f * x5 - 20.0f * x3 + 5.0f * x;                   // T5
            t[6][i] = 0.5f * ((4.0f * x3 - 3.0f * x) + (64.0f * x7 - 112.0f * x5 + 56.0f * x3 - 7.0f * x));   // T3 + T7
            t[7][i] = x > 0.0f ? 2.0f * x - 1.0f : -1.0f;                   // half-rect
            t[8][i] = toX(i ^ (i >> 1));                                    // gray code
            t[9][i] = toX(i ^ 0x55);                                        // XOR 0x55
            t[10][i] = toX(i ^ 0xA3);                                       // XOR 0xA3
            t[11][i] = toX(rev);                                            // bit reverse
            t[12][i] = rnd(s1);                                             // random LUT (seed 1)
            t[13][i] = rnd(s2);                                             // random LUT (seed 2)
            t[14][i] = std::fabs(x) < 0.5f ? 2.0f * x : 2.0f * ((x > 0 ? 1.0f : -1.0f) - x);   // inverted fold
            t[15][i] = clampf(3.0f * x, -1.0f, 1.0f);                       // square-ish clamp
        }
    }
};
const RotTables& rotTables() { static const RotTables r; return r; }
} // namespace

float rotTableValue(int table, int code) { return rotTables().t[std::max(0, std::min(15, table))][std::max(0, std::min(255, code))]; }

// ------------------------------------------------------------------ knob mappings
static float relTime(float v, float patchT, float lo, float hi) {
    patchT = clampf(patchT, lo, hi);
    v = clampf(v, 0.0f, 1.0f);
    if (v <= 0.5f) return lo * std::pow(patchT / lo, v * 2.0f);
    return patchT * std::pow(hi / patchT, (v - 0.5f) * 2.0f);
}
float attackSec(const Patch& p, float v) { return relTime(v, p.aenv.a, 0.0005f, 4.0f); }
float releaseSec(const Patch& p, float v) { return relTime(v, p.aenv.r, 0.005f, 10.0f); }
// capped at 42 dB: beyond that the fuzz is a square anyway and only adds aliasing
// below centre: from the patch value down to 0 dB (clean) at 0; above: up to the 42 dB cap at 1
float laneDriveDb(float patchDb, float v) {
    v = clampf(v, 0.0f, 1.0f);
    patchDb = clampf(patchDb, 0.0f, 42.0f);
    return v < 0.5f ? patchDb * 2.0f * v : patchDb + (42.0f - patchDb) * (2.0f * v - 1.0f);
}
int chopIndex(float v) { return std::min(7, std::max(0, (int)std::lround(v * 7.0f))); }
float chopBeats(int idx) {
    static const float b[8] = {0, 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f, 0.0625f};
    return b[std::min(7, std::max(0, idx))];
}
float volumeGain(float v) { const float t = v / 0.75f; return t * t * t; }
float subDbFor(const Patch& p, float v, bool& on) {
    if (p.subOn) {
        // the patch's own sub level sits at the patch's SUB default
        const float d = std::max(0.05f, p.def[K_SUB]);
        on = v > 0.002f;
        return on ? p.subDb + 20.0f * std::log10(v / d) : -120.0f;
    }
    // no sub in the patch: off at 0, then a clean sub rising from -18 to 0 dB
    on = v > 0.01f;
    return on ? -18.0f + 24.0f * v : -120.0f;
}
float spaceScale(const Patch& p, float v) { const float d = std::max(0.05f, p.def[K_SPACE]); return v / d; }
bool isStutterPatch(const Patch& p) { return p.stMask != 0; }
bool hasOwnFx(const Patch& p) { return p.echoMix > 0 || p.spring > 0 || p.plate > 0; }
bool hasMotion(const Patch& p) {
    return p.pmDriveDb != 0 || p.pmPhOct != 0 || p.pmCrushOct != 0 || p.pmCutOct != 0 || p.pmMorph != 0 || p.pmFmIdx != 0 ||
           p.pmFoldG != 0 || p.pmCombFb != 0 || p.pmHowlG != 0 || p.pmRot != 0 || p.pmCombRatioOct != 0 || p.phOn ||
           p.lfoCut != 0 || p.lfoIndex != 0 || p.lfoMorph != 0 || p.lfoVib != 0 || p.lfoPwm != 0 || p.lfoPitchSt != 0 ||
           p.lfoAmp != 0 || p.lfoO2St != 0 || p.lfoRing != 0;
}
int cabIndex(float v) { return std::min((int)kNumCabs - 1, std::max(0, (int)std::lround(v * (float)(kNumCabs - 1)))); }

// The first 32 patches sit on every 32nd step of a 992-step grid (p / 31 = 32p / 992), so every value a
// session has ever stored still selects the same patch. A later patch has only the single step half way
// between two of them; all other steps round to the nearest of the 32, as version 2.0 did. So an
// automation lane drawn freely between the steps keeps its patches too (all but 2 % of the range).
int patchForParam(float v) {
    const int s = std::min(kPatchGrid, std::max(0, (int)(clampf(v, 0.0f, 1.0f) * (float)kPatchGrid + 0.5f)));
    const int lo = s / kPatchStep, frac = s % kPatchStep;
    if (frac == kPatchStep / 2 && kFirstBank + lo < numPatches()) return kFirstBank + lo;
    return frac >= kPatchStep / 2 ? lo + 1 : lo;
}
float paramForPatch(int idx) {
    idx = std::max(0, std::min(numPatches() - 1, idx));
    const int s = idx < kFirstBank ? kPatchStep * idx : kPatchStep * (idx - kFirstBank) + kPatchStep / 2;
    return (float)s / (float)kPatchGrid;
}

// ------------------------------------------------------------------ antiderivative of tanhR
AdaaTable::AdaaTable() {
    const double h = 3.0 / kN;
    auto F = [](double a) { return (0.5 * a * a + 12.0 * std::log(a * a + 3.0)) / 9.0; };
    auto f = [](double a) { return a * (27.0 + a * a) / (27.0 + 9.0 * a * a); };
    for (int i = 0; i < kN; ++i) {
        const double a = i * h, b = (i + 1) * h, y0 = F(a), y1 = F(b), d0 = f(a) * h, d1 = f(b) * h;
        c[i][0] = y0; c[i][1] = d0;
        c[i][2] = 3.0 * (y1 - y0) - 2.0 * d0 - d1;
        c[i][3] = 2.0 * (y0 - y1) + d0 + d1;
    }
}
const AdaaTable kAdaaTable;

// ------------------------------------------------------------------ biquads
void Biquad::lowpass(double fs, double f, double q) {
    const double w = 2 * kPiD * f / fs, c = std::cos(w), s = std::sin(w), al = s / (2 * q), a0 = 1 + al;
    b0 = (float)((1 - c) / 2 / a0); b1 = (float)((1 - c) / a0); b2 = b0;
    a1 = (float)(-2 * c / a0); a2 = (float)((1 - al) / a0);
}
void Biquad::lowpass1(double fs, double f) {
    const double k = std::tan(kPiD * f / fs);
    b0 = b1 = (float)(k / (1 + k)); b2 = a2 = 0; a1 = (float)((k - 1) / (k + 1));
}
void Biquad::highpass1(double fs, double f) {
    const double k = std::tan(kPiD * f / fs);
    b0 = (float)(1 / (1 + k)); b1 = -b0; b2 = a2 = 0; a1 = (float)((k - 1) / (k + 1));
}
void Biquad::highpass(double fs, double f, double q) {
    const double w = 2 * kPiD * f / fs, c = std::cos(w), s = std::sin(w), al = s / (2 * q), a0 = 1 + al;
    b0 = (float)((1 + c) / 2 / a0); b1 = (float)(-(1 + c) / a0); b2 = b0;
    a1 = (float)(-2 * c / a0); a2 = (float)((1 - al) / a0);
}
void Biquad::peak(double fs, double f, double q, double db) {
    const double A = std::pow(10.0, db / 40.0), w = 2 * kPiD * f / fs, c = std::cos(w), s = std::sin(w), al = s / (2 * q);
    const double a0 = 1 + al / A;
    b0 = (float)((1 + al * A) / a0); b1 = (float)(-2 * c / a0); b2 = (float)((1 - al * A) / a0);
    a1 = (float)(-2 * c / a0); a2 = (float)((1 - al / A) / a0);
}
void Biquad::highShelf(double fs, double f, double db) {
    const double A = std::pow(10.0, db / 40.0), w = 2 * kPiD * f / fs, c = std::cos(w), s = std::sin(w);
    const double al = s / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * al;
    const double a0 = (A + 1) - (A - 1) * c + sa;
    b0 = (float)(A * ((A + 1) + (A - 1) * c + sa) / a0);
    b1 = (float)(-2 * A * ((A - 1) + (A + 1) * c) / a0);
    b2 = (float)(A * ((A + 1) + (A - 1) * c - sa) / a0);
    a1 = (float)(2 * ((A - 1) - (A + 1) * c) / a0);
    a2 = (float)(((A + 1) - (A - 1) * c - sa) / a0);
}
void Biquad::lowShelf(double fs, double f, double db) {
    const double A = std::pow(10.0, db / 40.0), w = 2 * kPiD * f / fs, c = std::cos(w), s = std::sin(w);
    const double al = s / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * al;
    const double a0 = (A + 1) + (A - 1) * c + sa;
    b0 = (float)(A * ((A + 1) - (A - 1) * c + sa) / a0);
    b1 = (float)(2 * A * ((A - 1) - (A + 1) * c) / a0);
    b2 = (float)(A * ((A + 1) - (A - 1) * c - sa) / a0);
    a1 = (float)(-2 * ((A - 1) + (A + 1) * c) / a0);
    a2 = (float)(((A + 1) + (A - 1) * c - sa) / a0);
}

// ------------------------------------------------------------------ miked cabinets
// Kinds: H high-pass, L low-pass, P peak. The right channel's resonances sit 2.5 % higher (a second
// microphone), which gives a mono riff a little width.
void CabModel::set(int t, double fs) {
    struct Sec { char kind; float f, q, db; };
    static const Sec modern[] = {{'H', 75, 0.9f, 0}, {'P', 115, 1.4f, 3}, {'P', 420, 1.0f, -5}, {'P', 900, 3.0f, -3}, {'P', 1700, 2.5f, 4},
                                 {'P', 2600, 3.0f, 6}, {'P', 3500, 5.0f, -7}, {'P', 4300, 5.0f, 4}, {'L', 5400, 0.5412f, 0}, {'L', 5400, 1.3066f, 0}};
    static const Sec dark[] = {{'H', 70, 0.8f, 0}, {'P', 105, 1.2f, 4}, {'P', 520, 1.2f, -3}, {'P', 1200, 1.5f, 2}, {'P', 2100, 2.0f, 4},
                               {'P', 2900, 4.0f, -8}, {'P', 3600, 4.0f, 2}, {'L', 3800, 0.5412f, 0}, {'L', 3800, 1.3066f, 0}};
    static const Sec open[] = {{'H', 90, 0.7f, 0}, {'P', 170, 1.0f, 2}, {'P', 380, 1.2f, -3}, {'P', 1000, 1.5f, 2}, {'P', 2900, 1.8f, 5},
                               {'P', 4200, 4.0f, -5}, {'P', 5200, 3.0f, 4}, {'L', 7200, 0.5412f, 0}, {'L', 7200, 1.3066f, 0}};
    static const Sec bass[] = {{'H', 40, 0.8f, 0}, {'P', 85, 1.0f, 3}, {'P', 320, 0.8f, -4}, {'P', 900, 1.2f, 3}, {'P', 2200, 2.0f, 3},
                               {'P', 3000, 3.0f, -4}, {'L', 4200, 0.5412f, 0}, {'L', 4200, 1.3066f, 0}};
    static const Sec radio[] = {{'H', 420, 0.5412f, 0}, {'H', 420, 1.3066f, 0}, {'P', 750, 3.0f, -4}, {'P', 1450, 2.0f, 8}, {'P', 2300, 4.0f, -4},
                                {'L', 3300, 0.5412f, 0}, {'L', 3300, 1.3066f, 0}};
    static const float mk[kNumCabs] = {0, 0, 0, 0, 0, 0, 1.5f};   // loudness match (dB)
    type = t;
    const Sec* s = nullptr;
    n = 0;
    switch (t) {
    case CAB_MODERN: s = modern; n = (int)(sizeof(modern) / sizeof(Sec)); break;
    case CAB_DARK: s = dark; n = (int)(sizeof(dark) / sizeof(Sec)); break;
    case CAB_OPEN: s = open; n = (int)(sizeof(open) / sizeof(Sec)); break;
    case CAB_BASS: s = bass; n = (int)(sizeof(bass) / sizeof(Sec)); break;
    case CAB_RADIO: s = radio; n = (int)(sizeof(radio) / sizeof(Sec)); break;
    default: break;
    }
    gain = dbToGain(mk[std::max(0, std::min((int)kNumCabs - 1, t))]);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i) {
            const double f = s[i].f * (ch && s[i].kind == 'P' && s[i].f > 300 ? 1.025 : 1.0);
            if (s[i].kind == 'H') bq[ch][i].highpass(fs, f, s[i].q);
            else if (s[i].kind == 'L') bq[ch][i].lowpass(fs, f, s[i].q);
            else bq[ch][i].peak(fs, f, s[i].q, s[i].db);
        }
    reset();
}
inline float Engine::cabStage(int ch, float y) {
    auto run = [&](CabModel& m) { return m.type == CAB_PATCH ? (P_->cab ? cab_[ch].process(y) : y) : m.process(ch, y); };
    const float a = run(cabM_[cabCur_]);
    if (cabXf_ >= 1.0f) return a;
    const float b = run(cabM_[cabCur_ ^ 1]);
    return b + (a - b) * cabXf_;
}

// ------------------------------------------------------------------ spring
void SpringTank::prepare(double fs, float loopMs) {
    K_ = std::max(1, (int)std::lround(fs / (2.0 * 4300.0)));
    ap_.assign((size_t)kSections * (size_t)K_, 0.0f);
    loopLen_ = (int)(loopMs * 0.001 * fs);
    loop_.prepare(loopLen_ + 8);
    lp_.setCutoff(4500.0f, (float)fs);
    hp_.setCutoff(200.0f, (float)fs);
    hp2_.setCutoff(200.0f, (float)fs);
    reset();
}
void SpringTank::reset() {
    std::fill(ap_.begin(), ap_.end(), 0.0f);
    loop_.clear();
    lp_.reset(); hp_.reset(); hp2_.reset();
    fbState_ = 0; pos_ = 0;
}
inline float SpringTank::process(float x) {
    float v = hp2_.hp(hp_.hp(x)) + 0.78f * fbState_;   // springs carry no bass
    const float a = 0.6f;
    float* cell = ap_.data() + pos_;
    for (int s = 0; s < kSections; ++s, cell += K_) {
        const float old = *cell;
        const float w = v - a * old;
        v = a * w + old;
        *cell = w;
    }
    if (++pos_ >= K_) pos_ = 0;
    loop_.write(v);
    fbState_ = synth::flushDenorm(lp_.lp(loop_.read(loopLen_)));
    return v;
}

// ------------------------------------------------------------------ engine
Engine::Engine() {
    (void)patch(0);    // build the patch table outside the audio thread
    (void)sineTable();
    (void)rotTables();
    prepare(48000.0, 512);
}

int Engine::unisonFor(const Patch& p, int osc) const {
    const OscP& o = osc == 0 ? p.o1 : p.o2;
    const int cap = osc == 0 ? 7 : 3;
    int u = std::max(1, std::min(cap, o.uni));
    // budget rule: unison copies x voices <= 24 (per oscillator)
    const int voices = p.vmode == VM_POLY ? std::max(1, std::min(p.voices, kVoices)) : 1;
    u = std::min(u, std::max(1, kUniBudget / voices));
    return u;
}

void Engine::prepare(double fs, int maxBlock) {
    (void)maxBlock;
    fs_ = fs;
    invFs_ = (float)(1.0 / fs);
    const float f = (float)fs;
    for (int i = 0; i < kVoices + kTails; ++i) {
        Voice& v = v_[i];
        v.aenv.setSampleRate(f);
        v.fenv.setSampleRate(f);
        v.lfo.setSampleRate(f);
        v.lfo.seed(0x1234u + 77u * (uint32_t)i);
        v.drift.setSampleRate(f);
        v.drift.setAmount(3.0f);
        v.drift.setRate(0.5f);
        v.drift.seed(0xBEEF00u + 991u * (uint32_t)i);
        v.drift2.setSampleRate(f);
        v.drift2.setAmount(2.0f);
        v.drift2.setRate(0.4f);
        v.rng.setSeed(0xACE1u + 7919u * (uint32_t)i);
    }
    pmod_.setSampleRate(f);
    declickCoef_ = 1.0f - std::exp(-1.0f / (0.00025f * f));
    postCoef_ = 1.0f - std::exp(-1.0f / (0.001f * f));
    limRel_ = 1.0f - std::exp(-1.0f / (0.08f * f));
    limAtk_ = 1.0f - std::exp(-1.0f / (0.0001f * f));
    detCoef_ = 1.0f - std::exp(-1.0f / (0.01f * f));
    envAtk_ = 1.0f - std::exp(-1.0f / (0.001f * f));
    envRel_ = 1.0f - std::exp(-1.0f / (0.06f * f));
    sendK_ = 1.0f - std::exp(-1.0f / (0.005f * f));
    laneAtk_ = 1.0f - std::exp(-1.0f / (0.0005f * 4.0f * f));
    laneRel_ = 1.0f - std::exp(-1.0f / (0.03f * 4.0f * f));
    // the hum generator's per-sample constants, designed at 48 kHz
    humGateK_ = (float)(1.0 - std::pow(1.0 - 0.004, 48000.0 / fs));
    crackleK_ = (float)std::pow(0.77, 48000.0 / fs);
    {   // STARVE jitter: low-passed control-rate noise, scaled to the depth it has at 48 kHz
        const float hz60 = 1.0f / (2.0f * kPiF * 60.0f);
        const float a = coefFor(hz60, kChunk, f), aRef = coefFor(hz60, kChunk, 48000.0f);
        starveMk_ = std::sqrt((2.0f - a) / a * aRef / (2.0f - aRef));
    }
    punchDec_ = std::exp(-1.0f / (0.014f * f));
    punchAtk_ = 1.0f - std::exp(-1.0f / (0.00015f * f));
    clickDec_ = std::exp(-1.0f / (0.0013f * f));
    clickInc_ = 1800.0f / f;
    scopeDiv_ = std::max(1, (int)(fs / 44000.0));
    pmod_.seed(0x600Du);
    humBp_.setSampleRate(f); humBp_.setMode(synth::Svf::BP); humBp_.setQ(0.6f); humBp_.setCutoff(2000.0f);
    for (int c = 0; c < 2; ++c) {
        dcA_[c].setSampleRate(f, 10.0f); dcB_[c].setSampleRate(f, 10.0f); dcOut_[c].setSampleRate(f, 8.0f);
        crush_[c].setSampleRate(f); crush2_[c].setSampleRate(f);
        warmB_[c].setCutoff(5500.0f, f);
        cab_[c].setSampleRate(f);
        spring_[c].prepare(fs, c ? 41.0f : 33.0f);
        echoLp_[c].setCutoff(3200.0f, f);
        echoHp_[c].setCutoff(150.0f, f);
        // feedback resonator: room for a 15 Hz loop at any rate (power of two)
        int n = 8;
        while (n < (int)(fs / 15.0) + 8) n <<= 1;
        fbrBuf_[c].assign((size_t)n, 0.0f);
        fbrMask_ = n - 1;
        // stutter: 2 s ring
        int m = 8;
        while (m < (int)(fs * 2.0) + 8) m <<= 1;
        stBuf_[c].assign((size_t)m, 0.0f);
        stMask_ = m - 1;
        stWrite_ = stValidFrom_ = stSoundFrom_ = 0;
    }
    stXfStep_ = 1.0f / (0.001f * f);
    echoDirty_ = springDirty_ = plateDirty_ = fbrDirty_ = true;
    echo_.prepare(f, 2.0f);
    echo_.setMix(1.0f);
    echo_.setDamping(0.646f);   // loop LP ~3 kHz
    plate_.prepare(f);
    plate_.setType(synth::Reverb::Plate);
    plate_.setSize(0.65f);
    plate_.setDamping(0.35f);
    plate_.setModulation(0.45f);
    plate_.setDiffusion(0.8f);
    plate_.setMix(1.0f);
    applyPatch(patchIdx_);
    reset();
}

void Engine::killAllVoices() {
    for (int i = 0; i < kVoices + kTails; ++i) {
        Voice& v = v_[i];
        v.active = false;
        v.aenv.reset(); v.fenv.reset();
        v.level = 0;
    }
    alloc_.reset();
    voicesActive.store(0, std::memory_order_relaxed);
}

void Engine::clearFx() {
    for (int c = 0; c < 2; ++c) {
        preHp_[c].reset(); hump_[c].reset(); eqHp_[c].reset(); eqDip_[c].reset(); eqShelf_[c].reset(); lowShelf_[c].reset(); postHp_[c].reset(); postHp2_[c].reset();
        osUp_[c].reset(); osA_[c].reset(); osB_[c].reset();
        dcA_[c].reset(); dcB_[c].reset(); dcOut_[c].reset();
        crush_[c].reset(); crush2_[c].reset();
        phaser_[c].reset(); disp_[c].reset(); wah_[c].reset(); warmB_[c].reset(); toneShelf_[c].reset();
        cab_[c].reset();
        if (springDirty_) spring_[c].reset();
        echoLp_[c].reset(); echoHp_[c].reset();
        adA_[c].reset(); adR_[c].reset(); adB_[c].reset(); adF_[c].reset(); adS_[c].reset(); ampSat_[c].reset();
        puls_[c].reset();
        laneEnv_[c] = 0;
        crushLp_[c].reset(); crush2Lp_[c].reset();
        if (fbrDirty_) std::fill(fbrBuf_[c].begin(), fbrBuf_[c].end(), 0.0f);
        fbrLp_[c].reset(); howlBp_[c].reset(); howlState_[c] = 0;
    }
    fbrW_ = 0; fbrEnv_ = 0; howlGate_ = 0; idleSec_ = 10.0f;   // silent from here on: the howl loop opens with the first note, patterns start with it
    stValidFrom_ = stWrite_; stStep_ = -1; stCur_ = StReader{}; stOld_ = StReader{}; stRep_ = 0; stXf_ = 1; stActive_ = false;
    stSoundFrom_ = stWrite_;
    stRng_.setSeed(0x5713u);
    crushLpHz_ = crush2LpHz_ = -1;
    post_ = postTarget_ = 1;
    amLfo_ = amCur_ = 1;
    limEnv_ = 0;
    starveN_ = starveNs_ = 0;
    dblSplit_ = false;   // (its filters start clean when DOUBLE comes on)
    sideHp_.reset(); sideHp2_.reset(); plateHp_[0].reset(); plateHp_[1].reset();
    if (echoDirty_) echo_.reset();
    if (plateDirty_) plate_.reset();
    echoDirty_ = springDirty_ = plateDirty_ = fbrDirty_ = false;
    echoS_ = springS_ = plateS_ = -1;
    echoHold_ = springHold_ = plateHold_ = 0;
    compDet_ = 0; compGainDb_ = 0; compGain_ = 1; compQuietT_ = 1.0f;
    punchEnv_ = punchCur_ = clickEnv_ = clickEnvB_ = clickPhB_ = clickPh_ = clickHp_ = clickX1_ = 0;
    cabM_[0].reset(); cabM_[1].reset(); cabXf_ = 1;
    chopGate_ = 1;
}

void Engine::reset() {
    killAllVoices();
    clearFx();
    fade_ = Fade::None; fadeGain_ = 1; pendingPatch_ = -1; pendingPanic_ = false;
    bend_ = bendTarget_ = 0; mw_ = mwTarget_ = 0; pedal_ = false;   // reset all controllers (power-on state)
    ppq_ = ppqChunk_ = 0;
    for (auto& v : scope) v.store(0.0f, std::memory_order_relaxed);   // the editor starts over, too
    scopeAcc_ = 0; scopeN_ = 0; tapHowl_ = tapLim_ = 0;
    chunkPos_ = 0; prevLen_ = kChunk; chunkIdle_ = false; active_ = 0;
    // free-running phases and random generators restart, so every render is reproducible
    shepPhase_ = phPhase_ = wowPh_ = 0;
    humPh_ = 0; humGate_ = humGateT_ = 0.5f; humGateCnt_ = 0; crackleHp_ = crackleX1_ = 0;
    nzRng_.setSeed(0x51ED27u);
    starveRng_.setSeed(0x57A2Eu);
    clickRng_.setSeed(0xC11Cu);
    humPink_.seed(0x1234567u);
    humBp_.reset();
    pmod_.seed(0x600Du);
    pmod_.retrigger(0.0f); pmod_.seed(0x600Du); pmod_.retrigger(0.0f);   // (twice: the random shapes keep two values)
    lfoGlobal_ = 0;
    pmSmooth_ = 0; rampT_ = 0; rampRun_ = false;
    for (int i = 0; i < kVoices + kTails; ++i) {
        v_[i].rng.setSeed(0xACE1u + 7919u * (uint32_t)i);
        // synth::AnalogDrift::seed() keeps its smoothed value and countdown: start a fresh one, or
        // the drift of earlier renders leaks into this one (renders were not reproducible)
        v_[i].drift = synth::AnalogDrift{};
        v_[i].drift.setSampleRate((float)fs_);
        v_[i].drift.setAmount(3.0f);
        v_[i].drift.setRate(0.5f);
        v_[i].drift.seed(0xBEEF00u + 991u * (uint32_t)i);
        v_[i].drift2.reset();
        v_[i].drift2.seed(0xD0B1E5u + 1597u * (uint32_t)i);
        const uint32_t ls = 0x1234u + 77u * (uint32_t)i;
        v_[i].lfo.seed(ls); v_[i].lfo.retrigger(0.0f);
        v_[i].lfo.seed(ls); v_[i].lfo.retrigger(0.0f);
        v_[i].lastLfo = 0;
        v_[i].dblOn = v_[i].fresh = false;
    }
    lastVel_ = 0.79f;
    lastNote_ = 48; lastNoteHz_ = 130.8f;
    keyHz_ = lastNoteHz_;
    for (int i = 0; i < kNumKnobs; ++i) knob_[i].snap(knobRaw_[i]);
    cabM_[cabCur_].set(cabIndex(knobRaw_[K_CAB]), fs_);
    volume_.snap(volumeGain(knobRaw_[K_VOLUME]));
    blend_.snap(P_->blend);
    blendBase_ = P_->blend;
    rotPos_ = (float)std::max(0, P_->rotTable);
    fbrHzCur_ = lastNoteHz_;
    fbrDelay_[0] = fbrDelay_[1] = -1;   // snap on first use
    quietCount_ = 0; idle_ = false;
}

void Engine::sync(const float* macros) {
    takeKnobs(macros);
    const int want = patchForParam(macros[K_PATCH]);
    if (want != patchIdx_) applyPatch(want);   // also leaves the hidden test patch
    reset();
}

void Engine::forcePatch(int idx) {
    killAllVoices();
    applyPatch(idx);
    clearFx();
    chunkPos_ = 0; prevLen_ = kChunk;
    fade_ = Fade::None; fadeGain_ = 1; pendingPatch_ = -1;
}

void Engine::testSetPatch(const Patch& tp) {
    killAllVoices();
    testPatch_ = tp;
    patchIdx_ = numPatches();
    P_ = &testPatch_;
    setupPatch();
    clearFx();
    chunkPos_ = 0; prevLen_ = kChunk;
    fade_ = Fade::None; fadeGain_ = 1; pendingPatch_ = -1;
}

void Engine::applyPatch(int idx) {
    patchIdx_ = std::max(0, std::min(idx, numPatches()));
    P_ = &patch(patchIdx_);
    setupPatch();
}

void Engine::setupPatch() {
    const Patch& p = *P_;
    const double fs = fs_;
    enginePatch.store(patchIdx_, std::memory_order_relaxed);
    alloc_.setMode(p.vmode == VM_POLY ? synth::VoiceAllocator<kVoices>::Mode::Poly
                   : p.vmode == VM_MONO ? synth::VoiceAllocator<kVoices>::Mode::Mono
                                        : synth::VoiceAllocator<kVoices>::Mode::Legato);
    alloc_.setUnison(1);
    alloc_.setMaxVoices(p.vmode == VM_POLY ? std::max(1, std::min(p.voices, kVoices)) : 1);
    const bool step16 = p.lfoShape == SHP_STEP16;
    for (auto& v : v_) {
        v.active = false;
        v.lfo.setShape(step16 ? synth::Lfo::SawUp : (synth::Lfo::Shape)p.lfoShape);
        v.lfo.setRateHz(p.lfoHz);
        const float lb = step16 ? 16.0f * std::max(0.01f, p.lfoBeats) : p.lfoBeats;
        v.lfo.setSync(lb > 0, lb > 0 ? lb : 1.0f);
        v.lfo.setFadeIn(p.lfoFadeMs * 0.001f);
        v.post[0].setCutoff(p.postLpHz > 0 ? p.postLpHz : 20000.0f, (float)fs);
        v.post[1].setCutoff(p.postLpHz > 0 ? p.postLpHz : 20000.0f, (float)fs);
    }
    lfoBeatsCur_ = p.lfoBeats;
    lfoHzCur_ = p.lfoHz;
    // PMOD: patch's own, or (MOTION > 0.5 on patches without one) a 1/8 triangle on drive
    echoBeatsCur_ = p.echoMix > 0 ? p.echoBeats : 0.75f;   // (patches without an echo get a dotted-eighth slap from SPACE)
    hasPmod_ = p.pmDriveDb != 0 || p.pmPhOct != 0 || p.pmCrushOct != 0 || p.pmCutOct != 0 || p.pmMorph != 0 || p.pmFmIdx != 0 ||
               p.pmFoldG != 0 || p.pmCombFb != 0 || p.pmHowlG != 0 || p.pmRot != 0 || p.pmCombRatioOct != 0;
    if (hasPmod_ && p.pmShape == SHP_SEQ) {
        pmod_.setShape(synth::Lfo::SawUp);
        pmod_.setSync(true, 16.0f * std::max(0.01f, p.pmBeats));
    } else if (hasPmod_ && p.pmShape == SHP_RAMP) {
        pmod_.setShape(synth::Lfo::SawUp);
        pmod_.setSync(true, 4.0f);
    } else {
        pmod_.setShape(hasPmod_ ? (synth::Lfo::Shape)p.pmShape : synth::Lfo::Triangle);
        pmod_.setRateHz(p.pmHz > 0 ? p.pmHz : 1.0f);
        pmod_.setSync(hasPmod_ ? p.pmHz <= 0 : true, hasPmod_ ? (p.pmBeats > 0 ? p.pmBeats : 1.0f) : 0.5f);
    }
    // chain filters
    for (int c = 0; c < 2; ++c) {
        if (p.hpf > 0) preHp_[c].highpass(fs, p.hpf, 0.7071); else preHp_[c].identity();
        if (p.humpDb > 0) hump_[c].peak(fs, p.humpHz, 0.7, p.humpDb); else hump_[c].identity();
        eqHp_[c].highpass(fs, 30.0, 0.7071);
        if (p.dipDb > 0) eqDip_[c].peak(fs, 400.0, 0.8, -p.dipDb); else eqDip_[c].identity();
        if (std::fabs(p.lowShelfDb) > 0.01f) lowShelf_[c].lowShelf(fs, 45.0, p.lowShelfDb); else lowShelf_[c].identity();
        // post-HPF: 4th-order Butterworth (the lanes regenerate the fundamental by intermodulation)
        if (p.postHpf > 0) { postHp_[c].highpass(fs, p.postHpf, 0.5412); postHp2_[c].highpass(fs, p.postHpf, 1.3066); }
        else { postHp_[c].identity(); postHp2_[c].identity(); }
        for (int k = 0; k < Disperser::kN; ++k) {
            const double fk = k < 4 ? 250.0 : (k < 8 ? 700.0 : 1800.0);
            const double t = std::tan(kPiD * fk / fs);
            disp_[c].a[k] = (float)((t - 1.0) / (t + 1.0));
        }
        fbrLp_[c].setCutoff(p.fbrDampHz, (float)fs);
    }
    fbrDampCur_ = p.fbrDampHz;
    shelfDbCur_ = -99;   // recomputed in controlUpdate
    plateHp_[0].highpass(fs, 300.0, 0.7071); plateHp_[1].highpass(fs, 300.0, 0.7071);   // the plate carries no low end
    dblLow_[0].lowpass(fs, 280.0, 1.0); dblLow_[1].lowpass1(fs, 280.0);
    for (auto& b : dblHigh_) { b[0].highpass(fs, 280.0, 1.0); b[1].highpass1(fs, 280.0); }
    sideHp_.highpass(fs, 200.0, 0.5412);    // 4th-order Butterworth (two sections): mono below ~200 Hz
    sideHp2_.highpass(fs, 200.0, 1.3066);
    echo_.setPingPong(p.echoPing);
    echo_.setFeedback(p.echoMix > 0 ? p.echoFb : 0.3f);
    echoSec_ = synth::StereoDelay::syncSeconds(p.echoBeats > 0 ? p.echoBeats : 0.75f, bpm_);
    echo_.setTime(echoSec_);
    echo_.snapTime();
    plate_.setDecay(p.rt60);
    rt60Cur_ = p.rt60;
    lastAtk_ = lastRel_ = lastFdec_ = -1;
    blend_.snap(p.blend);
    blendBase_ = p.blend;
    rotPos_ = (float)std::max(0, p.rotTable);
    fbrDelay_[0] = fbrDelay_[1] = -1;
    // dry patches (SPACE above its default adds a slapback): let the low body through to the echo
    const bool hasFx = hasOwnFx(p);
    for (int c = 0; c < 2; ++c) echoHp_[c].setCutoff(hasFx ? 150.0f : 90.0f, (float)fs);
}

// ------------------------------------------------------------------ MIDI
void Engine::startVoice(int vi, int note, float vel, bool legato) {
    const Patch& p = *P_;
    Voice& v = v_[vi];
    if (!legato && v.active && p.vmode == VM_POLY && v.note != note) {
        // poly steal: move the old note into a tail slot (3 ms fade) and start the new one clean,
        // immediately (no added latency)
        int t = -1;
        for (int k = kVoices; k < kVoices + kTails; ++k) if (!v_[k].active) { t = k; break; }
        if (t < 0) {   // every tail busy (cannot happen with kTails = kVoices): reuse the quietest
            t = kVoices;
            for (int k = kVoices + 1; k < kVoices + kTails; ++k) if (v_[k].env2 < v_[t].env2) t = k;
        }
        v_[t] = v;
        v_[t].aenv.kill(0.003f);
        v.active = false;
    }
    // PMOD RAMP: a one-shot riser starts with the first note after silence
    bool anyActive = false;
    for (int i = 0; i < kVoices; ++i) if (v_[i].active && i != vi) anyActive = true;
    if (!anyActive && !v.active) {
        rampT_ = 0; rampRun_ = true;
        if (idleSec_ > 0.2f) {   // after a rest the random stutter starts over with the new phrase
            stSoundFrom_ = stWrite_;
            if (p.stRand) stStep_ = -1;
        }
        // The comp's make-up falls back to 0 dB in a rest. Start the phrase with the make-up a running
        // riff has (measured per patch), or the first hit after every rest is 6-12 dB too quiet.
        if (p.comp > 0 && compQuietT_ > 0.05f) {
            const float g = p.compRestDb * driveCompScale(knob_[K_DRIVE].cur);
            if (g > compGainDb_) { compGainDb_ = g; compGain_ = dbToGain(g); }
            compQuietT_ = 0;
        }
        // host stopped: after a rest, gate patterns and pedal sequences start on beat 1 with the note
        if (!playing_ && idleSec_ > 0.25f) {
            ppqChunk_ = 0;
            ppq_ = -(double)evPos_ * bpm_ / 60.0 / fs_;
            pmod_.retrigger(0.0f);
        }
    }
    v.note = note;
    v.target = (float)note;
    lastNote_ = note;
    lastNoteHz_ = synth::midiToHz((float)note);
    lastVel_ = vel;
    if (legato && v.active) {
        v.glide = p.glideMs > 0;
        if (!v.glide) v.pitch = (float)note;
        return;
    }
    v.vel = vel;
    v.velGain = dbToGain(-p.velAmp * 30.0f * (1.0f - vel));
    // the saturating chain flattens the pre-chain velocity, so part of it is re-applied after the
    // chain (0 dB at velocity 100, the calibration velocity)
    v.velPost = p.chainOn ? dbToGain(std::min(1.5f, p.velAmp * 30.0f * 0.5f * (vel - 100.0f / 127.0f))) : 1.0f;
    v.envOff = 1;
    v.blendBias = clampf(p.blend + p.velBlend * (vel - 0.5f) * 2.0f, 0.0f, 1.0f);
    v.lfoMul = p.lfoVelRate ? 0.8f + 0.8f * vel : 1.0f;
    v.glide = false;
    v.pitch = (float)note;
    v.age = 0;
    v.penvProg = 0;
    v.fresh = true;
    punchEnv_ = clickEnv_ = clickEnvB_ = 0.4f + 0.6f * vel;
    clickPh_ = clickPhB_ = 0;
    clickWaitB_ = (int)(0.0014f * (float)fs_);
    if (!v.active) {
        // start from silence: deterministic phases on riffs and basses (sine at 0, saw/pulse at mid-ramp)
        auto& rng = v.rng;
        for (int u = 0; u < 7; ++u) {
            const float r = p.randomPhase ? rng.uniform() : 0.0f;
            v.o1[u].blep.reset(p.randomPhase ? r : 0.5f);
            v.o1[u].ph = r; v.o1[u].mph = 0; v.o1[u].y1 = v.o1[u].y2 = 0;
        }
        for (int u = 0; u < 3; ++u) {
            const float r2 = p.randomPhase ? rng.uniform() : 0.0f;
            // a sync slave restarts with its master
            v.o2[u].blep.reset(p.o2.sync ? 0.0f : (p.randomPhase ? r2 : 0.5f));
            v.o2[u].ph = r2; v.o2[u].mph = 0; v.o2[u].y1 = v.o2[u].y2 = 0;
        }
        if (p.o2.sync) for (int u = 0; u < 7; ++u) v.o1[u].blep.reset(0.0f);
        for (int k = 0; k < 8; ++k) v.shep[k] = p.randomPhase ? rng.uniform() : 0.0f;
        v.dblOn = false;
        v.subPh = 0;
        for (int c = 0; c < 2; ++c) {
            v.fl[c].reset(); v.fl2[c].reset(); v.fmA[c].reset(); v.fmB[c].reset(); v.fmC[c].reset(); v.fmLp[c].reset();
            v.post[c].reset(); v.pre[c].reset(); v.tone[c] = 0;
            v.nzF[c].reset(); v.nzFb[c].reset(); v.gatePh[c] = 0; v.gateV[c] = 0;
        }
        v.aenv.reset(); v.fenv.reset();
        v.env1 = v.env2 = 0;
        v.gInit = false;
        v.stepV = p.lfoShape == SHP_STEP16 ? p.step16[0] : 0.0f;
    }
    v.lfo.retrigger(0.0f);
    v.aenv.noteOn();
    v.fenv.noteOn();
    v.active = true;
    idle_ = false;
}

void Engine::applyVoiceEvents(int n) {
    for (int i = 0; i < n; ++i) {
        const synth::VoiceEvent& e = evBuf_[i];
        if (e.voice < 0 || e.voice >= kVoices) continue;
        switch (e.type) {
        case synth::VoiceEvent::Start: startVoice(e.voice, e.note, e.velocity, false); break;
        case synth::VoiceEvent::Legato: startVoice(e.voice, e.note, e.velocity, true); break;
        case synth::VoiceEvent::Release:
            v_[e.voice].envOff = std::max(1e-6f, std::max(v_[e.voice].env2, v_[e.voice].aenv.level()));
            v_[e.voice].aenv.noteOff(); v_[e.voice].fenv.noteOff();
            break;
        }
    }
}

void Engine::handleEvent(const MidiEvent& e) {
    const int t = e.type();
    if (t == 0x90 && e.data2 > 0) {
        applyVoiceEvents(alloc_.noteOn(e.data1 & 127, (float)e.data2 / 127.0f, evBuf_));
        noteVel.store((float)e.data2 / 127.0f, std::memory_order_relaxed);
        noteHz.store(synth::midiToHz((float)(e.data1 & 127)), std::memory_order_relaxed);
        noteCount.store(noteCount.load(std::memory_order_relaxed) + 1, std::memory_order_release);   // (one writer)
    } else if (t == 0x80 || (t == 0x90 && e.data2 == 0)) {
        applyVoiceEvents(alloc_.noteOff(e.data1 & 127, evBuf_));
    } else if (t == 0xB0) {
        const int cc = e.data1, val = e.data2;
        if (cc == 1) mwTarget_ = (float)val / 127.0f;
        else if (cc == 64) { pedal_ = val >= 64; applyVoiceEvents(alloc_.sustainPedal(pedal_, evBuf_)); }
        else if (cc == 121) {   // reset all controllers
            mwTarget_ = 0; bendTarget_ = 0;
            if (pedal_) { pedal_ = false; applyVoiceEvents(alloc_.sustainPedal(false, evBuf_)); }
        }
        else if (cc == 123) applyVoiceEvents(alloc_.allNotesOff(evBuf_));
        else if (cc == 120) {
            applyVoiceEvents(alloc_.allNotesOff(evBuf_));
            pendingPanic_ = true;
            fade_ = Fade::Out;
            fadeStep_ = 1.0f / (0.003f * (float)fs_);
        }
    } else if (t == 0xE0) {
        bendTarget_ = e.bend();
    }
}

void Engine::takeKnobs(const float* macros) {
    for (int i = 0; i < kNumKnobs; ++i) knobRaw_[i] = macros[i];
    knobRaw_[K_DOUBLE] = doubleAmount(macros[K_DOUBLE]);
}

// ------------------------------------------------------------------ control rate
// The values are for the end of the chunk that starts now; adv = samples since the last update
// (16, or less when an event cut the last chunk short).
void Engine::controlUpdate(int adv) {
    const Patch& p = *P_;
    const float fs = (float)fs_;
    const float kc = coefFor(0.015f, adv, fs);
    for (int i = 0; i < kNumKnobs; ++i) {
        if (i == K_CHOP || i == K_PATCH || i == K_CAB) continue;
        float d = (knobRaw_[i] - knob_[i].cur) * kc;
        if (i == K_DOUBLE) d = clampf(d, -5.0f * (float)adv / fs, 5.0f * (float)adv / fs);   // the second take is fully there at kDoubleFull: 20 ms, or it clicks on a pad
        knob_[i].cur += d;
    }
    for (int i : {(int)K_DOUBLE, (int)K_PUNCH}) if (knobRaw_[i] <= 0.0f && knob_[i].cur < 1e-3f) knob_[i].cur = 0;
    mw_ += (mwTarget_ - mw_) * coefFor(0.02f, adv, fs);
    bend_ += (bendTarget_ - bend_) * coefFor(0.005f, adv, fs);
    keyHz_ += (lastNoteHz_ - keyHz_) * coefFor(0.005f, adv, fs);
    volume_.target = volumeGain(knobRaw_[K_VOLUME]);
    volume_.coef = 1.0f - std::exp(-1.0f / (0.015f * fs));

    const float tone = knob_[K_TONE].cur, drive = knob_[K_DRIVE].cur, grit = knob_[K_GRIT].cur;
    const float motionK = knob_[K_MOTION].cur, space = knob_[K_SPACE].cur;
    Ctl& c = c_;
    c.motion = 2.0f * motionK;
    c.toneOct = (tone - 0.5f) * 5.0f;
    c.toneMk = tone < 0.5f ? dbToGain((0.5f - tone) * 8.0f) : (p.flt == FLT_OFF ? dbToGain((tone - 0.5f) * 6.0f) : 1.0f);
    c.toneFm = std::exp2((tone - 0.5f) * 2.0f);
    c.toneFold = std::exp2(tone - 0.5f);
    c.toneFormant = 0.8f * std::pow(1.25f / 0.8f, tone);
    c.inTrim = dbToGain(p.inTrimDb);
    // auto makeup for the DRIVE knob: the lanes' own makeup assumes a fixed input level, but the
    // knob also moves the per-voice pre-drive (and with it what the pre-HPF lets through), so the
    // remaining level change is calibrated per patch at both ends and interpolated
    c.driveMk = dbToGain(drive < 0.5f ? p.driveLoDb * (1.0f - 2.0f * drive) : p.driveHiDb * (2.0f * drive - 1.0f));
    const float mw = mw_;

    // PMOD
    pmod_.beginBlock(bpm_, ppqChunk_, playing_);
    const bool pmSynced = !hasPmod_ || p.pmShape == SHP_SEQ || p.pmShape == SHP_RAMP || p.pmHz <= 0;
    const int pmAdv = pmSynced && playing_ ? kChunk : adv;   // (a locked phase was just set to the chunk's start)
    float pm;
    if (hasPmod_ && p.pmShape == SHP_SEQ) {
        const float beats = std::max(0.01f, p.pmBeats) * ((p.mw.pmDivHalf && mw > 0.5f) ? 0.5f : 1.0f);
        pmod_.setSync(true, 16.0f * beats);
        pmod_.tick(pmAdv);
        const int idx = std::max(0, std::min(15, (int)(pmod_.phase() * 16.0f)));
        stepPedal.store(idx, std::memory_order_relaxed);
        pmSmooth_ += (p.pmSeq[idx] - pmSmooth_) * coefFor(0.004f, adv, fs);
        pm = pmSmooth_;
    } else if (hasPmod_ && p.pmShape == SHP_RAMP) {
        if (rampRun_) rampT_ += (float)adv * invFs_ * (1.0f + (p.mw.riseMul - 1.0f) * mw);
        const float T = std::max(0.05f, p.pmBars * 4.0f * 60.0f / (float)bpm_);
        pm = std::min(1.0f, rampT_ / T);
    } else {
        pm = pmod_.tick(pmAdv);
    }
    c.pmodVal = pm;
    const float pmM = c.motion * pm;   // MOTION-scaled modulation value
    const float pmDrive = hasPmod_ ? p.pmDriveDb * pmM : (motionK > 0.5f ? 4.0f * (2.0f * motionK - 1.0f) * pm : 0.0f);
    // a drive sweep alone vanishes in a saturated lane: the "pedal knob" also moves the voice
    // filter and the lane blend, which survive the saturation
    const float pmAmt = hasPmod_ ? p.pmDriveDb * pmM * (1.0f / 6.0f) : 0.0f;
    c.cutMod = p.pmCutOct * pmM + mw * p.mw.cutOct + 0.6f * pmAmt;
    c.morphAdd = p.pmMorph * pmM;
    c.fmIdxAdd = p.pmFmIdx * pmM;
    // motorised pedal: MOTION above 0.5 fades in a tempo-synced wah sweep on the chain
    c.wahAmt = std::max(0.0f, 2.0f * motionK - 1.0f);
    if (hasPmod_ && (p.pmDriveDb != 0 || p.pmCutOct != 0)) c.wahAmt = std::min(1.0f, std::max(c.wahAmt, 0.3f * c.motion));
    if (c.wahAmt > 0.001f) {
        const float wf = 350.0f * fastExp2(3.0f * (0.5f + 0.5f * pm));   // 350 Hz .. 2.8 kHz
        for (int ch = 0; ch < 2; ++ch) wah_[ch].peak(fs_, std::min(wf, 0.4f * fs), 2.5, 15.0 * c.wahAmt);
    }

    // drive
    const float velDb = p.velDrive * (lastVel_ - 0.5f) * 2.0f;
    const float dv = 0.5f + (drive - 0.5f) * p.driveSpan / 48.0f;
    const float sA = laneDriveDb(p.fuzzDb, dv) + velDb + mw * p.mw.driveDb, sB = laneDriveDb(p.tubeDb, dv) + velDb + mw * p.mw.driveDb;
    c.driveA = dbToGain(std::max(0.0f, sA + pmDrive));
    c.driveB = dbToGain(std::max(0.0f, sB + pmDrive));
    // makeup follows the static drive only, so the PMOD sweep moves level and density like a real pedal knob
    c.mkA = makeup(dbToGain(std::max(0.0f, sA)));
    c.mkB = makeup(dbToGain(std::max(0.0f, sB)));
    if (p.preDb > 0) {
        const float pd = clampf(p.preDb + (drive - 0.5f) * 24.0f + mw * p.mw.preDb, 0.0f, 30.0f);
        c.preGain = dbToGain(pd);
        c.preMk = 0.5f / std::max(1e-3f, synth::fastTanh(c.preGain * 0.5f));
    } else {
        c.preGain = 0;
    }
    c.octMix = clampf(p.rectOct + mw * (p.mw.octMixTo > 0 ? p.mw.octMixTo - p.rectOct : 0.0f), 0.0f, 1.0f);
    // the octave-up fuzz is a low-note effect: fade it out from 1 kHz up (it only aliases up there)
    c.octMix *= clampf(1.0f - (keyHz_ - 1000.0f) / 1500.0f, 0.0f, 1.0f);

    // grit
    const float lo = std::min(1.0f, 2.0f * grit), hi = std::max(0.0f, 2.0f * grit - 1.0f);
    const float f0 = keyHz_;
    if (p.crushMix > 0) {
        c.crushWet = grit < 0.5f ? p.crushMix * lo : p.crushMix + (1.0f - p.crushMix) * hi;
        c.crushWet = clampf(c.crushWet + mw * p.mw.crushMix, 0.0f, 1.0f);
        c.crushBits = p.crushBits - (p.crushBits - 4.0f) * hi + mw * p.mw.bits;
        float keyMul = p.crushKey;
        if (keyMul > 0 && p.mw.crushKeyTo > 0) keyMul += (p.mw.crushKeyTo - keyMul) * mw;
        float rate = keyMul > 0 ? keyMul * f0 : p.crushHz;
        rate *= (1.0f - 0.75f * hi) * std::exp2(p.pmCrushOct * pmM);
        c.crushRate = clampf(rate, 200.0f, fs);
    } else {
        c.crushWet = 0;
    }
    // GRIT above centre also adds a key-tracked crusher in front of the lanes (chain-2 order: its
    // aliasing gets distorted, which is audible even where the lanes end in a square)
    c.addCrushWet = (p.crushMix > 0 ? 0.5f : 0.8f) * hi;
    c.addCrushBits = 10.0f - 5.0f * hi;
    c.addCrushRate = clampf(std::max(2500.0f, 24.0f * f0) * (1.0f - 0.6f * hi), 1000.0f, fs);
    // ROT table shaper: GRIT above centre moves 4 tables on, the wheel / PMOD morph it
    if (p.rotTable >= 0) {
        float rt = (float)p.rotTable;
        if (p.mw.rotTo >= 0) rt += (p.mw.rotTo - rt) * mw;
        rt += 4.0f * hi + p.pmRot * pmM;
        c.rotTarget = clampf(rt, 0.0f, 15.0f);
        c.rotMix = p.rotMix;
        rotPos_ += (c.rotTarget - rotPos_) * coefFor(0.005f, adv, fs);
    } else {
        // no table in the patch: GRIT above centre brings in the XOR tables (on the patch's crusher
        // or on the one GRIT adds), so "nastier" is audible even on a saturated square
        c.rotMix = 0.6f * hi;
        c.rotTarget = 9.0f + 2.0f * hi;
        rotPos_ += (c.rotTarget - rotPos_) * coefFor(0.005f, adv, fs);
    }
    for (int s = 0; s < 2; ++s) {
        const NoiseP& nz = p.nz[s];
        c.noiseGain[s] = nz.type != NZ_OFF ? dbToGain(nz.db + 12.0f * hi + (nz.type == NZ_HUM ? mw * p.mw.humDb : 0.0f)) * lo : 0.0f;
    }
    c.snarlRes = p.snarl != SN_NONE ? clampf(p.res * lo + 0.25f * hi + mw * p.mw.res, 0.0f, 1.0f) : clampf(p.res + mw * p.mw.res, 0.0f, 1.0f);
    // lane-A modes
    c.foldG = std::max(0.5f, (p.foldG + p.pmFoldG * pmM) * c.toneFold);
    c.starveJit = lo;
    c.starveS = clampf(p.starveS + (p.mw.starveTo >= 0 ? (p.mw.starveTo - p.starveS) * mw : 0.0f), 0.0f, 1.0f);
    c.pulserMix = p.pulserMix * lo;
    {
        float wms = p.pulserMs;
        if (p.mw.pulserMsTo > 0) wms += (p.mw.pulserMsTo - wms) * mw;
        c.pulserSamples = std::max(1.0f, wms * 0.001f * fs * 4.0f);
    }
    // feedback resonator
    if (p.fbr == FBR_COMB) {
        float fb = p.fbrFb;
        if (p.mw.combFbTo != 0) fb += (p.mw.combFbTo - fb) * mw;
        const float sgn = fb < 0 ? -1.0f : 1.0f;
        float mag = std::fabs(fb) * lo + 0.15f * hi + p.pmCombFb * pmM * sgn;
        c.combFb = sgn * clampf(mag, 0.0f, 0.97f);
        c.combIe = p.fbrIe;
        c.combMix = clampf(p.fbrMix + mw * p.mw.combMix, 0.0f, 1.0f);
        float ratio = p.fbrRatio * std::exp2(p.pmCombRatioOct * pmM);
        if (p.lfoCombSteps > 0) ratio += std::floor(synth::Lfo::unipolar(lfoGlobal_) * (p.lfoCombSteps + 0.999f));
        c.combRatio = ratio;
    } else if (p.fbr == FBR_HOWL) {
        const float gFloor = 0.85f;
        float gmax = p.howlGmax + mw * p.mw.howlG + p.pmHowlG * pmM;
        gmax = gFloor + (gmax - gFloor) * lo + 0.25f * hi;
        c.howlGmax = std::min(1.5f, gmax);
        float H = p.howlH;
        if (p.mw.howlHTo > 0) H += (p.mw.howlHTo - H) * mw;
        c.howlH = std::max(1.0f, std::round(H));
        c.howlLevel = dbToGain(p.howlDb);
    }

    // sub
    const float sdb = subDbFor(p, knob_[K_SUB].cur, c.subOn);
    c.subGain = c.subOn ? dbToGain(sdb) : 0.0f;

    // phaser
    if (p.phOn) {
        float rateMul = 1.0f + (p.mw.phRateMul - 1.0f) * mw;
        if (p.phBeats > 0 && playing_ && rateMul == 1.0f) {
            const double cyc = ppqChunk_ / (double)p.phBeats;
            phPhase_ = (float)(cyc - std::floor(cyc));
        } else {
            const float hz = p.phBeats > 0 ? (float)(bpm_ / 60.0) / p.phBeats : p.phHz;
            phPhase_ += hz * rateMul * (float)adv * invFs_;
            phPhase_ -= std::floor(phPhase_);
        }
        const float depth = clampf(p.phDepth * c.motion + mw * p.mw.phDepth, 0.0f, 1.0f);
        for (int ch = 0; ch < 2; ++ch) {
            const float l = synth::fastSin2Pi(phPhase_ + 0.25f * (float)ch);
            const float oct = 0.5f + 0.5f * depth * l;   // 0..1 across 300 Hz..2.5 kHz
            float fc = 300.0f * fastExp2(oct * 3.0589f + p.pmPhOct * pmM);
            fc = clampf(fc, 40.0f, 0.4f * fs);
            const float t = fastTan(kPiF * fc * invFs_);
            c.phA[ch] = (t - 1.0f) / (t + 1.0f);
        }
        c.phFb = p.phFb;
    }

    // space (sends scale with SPACE relative to the patch default)
    const float s2 = spaceScale(p, space);
    const bool hasFx = hasOwnFx(p);
    c.echoSend = std::min(0.7f, p.echoMix * s2);
    c.plateSend = std::min(0.7f, p.plate * s2);
    c.springSend = std::min(0.7f, p.spring * s2);
    c.echoSat = p.echoSatDb > 0 ? dbToGain(p.echoSatDb) : 1.0f;
    float echoBeats = p.echoBeats;   // kept while the send is off, so a tail in the line does not change speed
    const float sdef = p.def[K_SPACE];
    const float above = space > sdef ? (space - sdef) / std::max(0.05f, 1.0f - sdef) : 0.0f;
    if (!hasFx && above > 0) {
        // a dry patch: SPACE above its default adds a spring and a dotted-eighth slapback
        c.springSend = 0.5f * above;
        c.echoSend = 0.4f * above;
        echoBeats = 0.75f;
    } else if (p.echoMix <= 0 && above > 0) {
        // no echo in the patch: SPACE above its default adds the dotted-eighth tape slap
        c.echoSend = 0.35f * above;
        echoBeats = 0.75f;
    }
    if (c.echoSend > 0) echoBeatsCur_ = echoBeats;
    {   // more SPACE = more repeats
        const float fb0 = p.echoMix > 0 ? p.echoFb : 0.3f;
        const float fb = fb0 + (0.62f - fb0) * 0.8f * above;
        echo_.setFeedback(fb);
        echoSec_ = echoBeatsCur_ > 0 ? synth::StereoDelay::syncSeconds(echoBeatsCur_, bpm_) : 0.3f;
        const float reps = 1.0f + (fb > 0.01f ? std::log(1e-6f) / std::log(fb) : 0.0f);
        echoTail_ = (int)(std::min(12.0f, std::min(2.0f, echoSec_) * reps + 0.05f) * fs);
    }
    springTail_ = (int)(1.9f * fs);
    plateTail_ = (int)(2.0f * p.rt60 * std::max(1.0f, p.mw.revMul) * fs);
    if (echoS_ < 0) { echoS_ = c.echoSend; springS_ = c.springSend; plateS_ = c.plateSend; }
    if (c.echoSend > 0 || echoHold_ > 0) {
        wowPh_ += 0.5f * (float)adv * invFs_;
        wowPh_ -= std::floor(wowPh_);
        const float wow = p.echoWow * (1.0f + (p.mw.wowMul - 1.0f) * mw);
        const float w = 0.0008f * wow * synth::fastSin2Pi(wowPh_);
        echo_.setTimes(std::max(0.002f, echoSec_ + w), std::max(0.002f, echoSec_ + w * 0.8f + 0.0003f * wow));
    }
    if (c.plateSend > 0 || plateHold_ > 0) {
        const float rt = p.rt60 * (1.0f + (p.mw.revMul - 1.0f) * mw);
        if (std::fabs(rt - rt60Cur_) > 0.02f * rt60Cur_) { plate_.setDecay(rt); rt60Cur_ = rt; }
    }

    // air shelf (patch value, 9 kHz) + TONE as a post-distortion tilt: +-4 dB, +-6 dB at 2.5 kHz
    const float shelf = p.shelfDb + (tone - 0.5f) * 8.0f;
    if (std::fabs(shelf - shelfDbCur_) > 0.05f) {
        shelfDbCur_ = shelf;
        // the extra 2.5 kHz tilt only where TONE has no filter to move
        const float tilt = (tone - 0.5f) * (p.flt == FLT_OFF ? 12.0f : 6.0f);
        for (int ch = 0; ch < 2; ++ch) {
            if (std::fabs(shelf) > 0.01f) eqShelf_[ch].highShelf(fs_, 9000.0, shelf); else eqShelf_[ch].identity();
            if (std::fabs(tilt) > 0.01f) toneShelf_[ch].highShelf(fs_, 2500.0, tilt); else toneShelf_[ch].identity();
            cab_[ch].setTone(clampf(0.5f + (tone - 0.5f) * 0.8f, 0.0f, 1.0f));
        }
    }

    // chop / stutter
    c.chopIdx = chopIndex(knobRaw_[K_CHOP]);
    if (isStutterPatch(p)) {
        const int idx = c.chopIdx > 0 ? c.chopIdx : (p.stAlways ? std::max(1, chopIndex(p.def[K_CHOP])) : 0);
        c.stOn = idx > 0;
        c.stStepBeats = chopBeats(idx);
        float sl = p.stSlice;
        if (p.mw.sliceMul != 1.0f) {   // stepped: 1, sqrt, full multiplier at thirds of the wheel
            const int k = std::min(2, (int)(mw * 2.999f));
            sl *= std::pow(p.mw.sliceMul, (float)k * 0.5f);
        }
        c.stSliceBeats = std::max(1.0f / 64.0f, sl);
        c.stRevProb = p.stRev + (p.mw.revProbTo >= 0 ? (p.mw.revProbTo - p.stRev) * mw : 0.0f);
    } else {
        c.stOn = false;
    }

    // DOUBLE, PUNCH, CAB
    c.dbl = knob_[K_DOUBLE].cur;
    c.dblSide = p.doubleSide + (1.0f - p.doubleSide) * c.dbl;   // the knob is also the width
    c.dblMk = dbToGain(doubleMakeupDb(c.dblSide) * std::min(1.0f, c.dbl / kDoubleFull));
    c.punch = knob_[K_PUNCH].cur;
    // a pick that nobody heard must not wait for the knob: it would click long after the note
    if (c.punch <= 0) punchEnv_ = punchCur_ = clickEnv_ = clickEnvB_ = 0;
    if (c.dbl <= 0) clickEnvB_ = 0;
    {
        const int want = cabIndex(knobRaw_[K_CAB]);
        if (want != cabM_[cabCur_].type && cabXf_ >= 1.0f) {
            cabCur_ ^= 1;
            cabM_[cabCur_].set(want, fs_);
            if (want == CAB_PATCH) for (auto& f : cab_) f.reset();
            cabXf_ = 0.0f;
        }
    }

    // blend (velocity-steered, voice-level weighted)
    float wsum = 0, bsum = 0;
    for (int i = 0; i < kVoices; ++i) { const Voice& v = v_[i]; if (v.active) { wsum += v.level; bsum += v.level * v.blendBias; } }
    if (wsum > 1e-4f) blendBase_ = bsum / wsum;   // holds the last value while nothing sounds
    blend_.target = clampf(blendBase_ + mw * p.mw.blend + 0.25f * pmAmt, 0.0f, 1.0f);

    // post-chain VCA: velocity, and on PRE-comp patches the release envelope (a saturated lane
    // would otherwise hold the level up and turn the release into a gate)
    if (p.chainOn) {
        // only as strong as the chain is saturated (a clean lane already follows the envelope)
        const float useA = (p.blend > 0 || p.velBlend > 0) ? 1.0f : 0.0f, useB = p.blend < 1 || p.velBlend > 0 ? 1.0f : 0.0f;
        const float bl = clampf(blend_.cur, 0.0f, 1.0f);
        const float wA = useA * (useB > 0 ? bl : 1.0f), wB = useB * (useA > 0 ? 1.0f - bl : 1.0f);
        const float dEff = std::max(wA * sA + wB * sB, p.preDb > 0 ? 0.5f * (p.preDb + (drive - 0.5f) * 24.0f) : 0.0f);
        const float ex = clampf((dEff - 6.0f) / 24.0f, 0.0f, 1.0f);
        float pt = -1.0f;
        const float atkSec = attackSec(p, knob_[K_ATTACK].cur);
        for (int i = 0; i < kVoices; ++i) {
            const Voice& v = v_[i];
            if (!v.active) continue;
            // velocity: at least half of it again after the chain (the comp flattens even clean lanes)
            float g = std::pow(v.velPost, 0.5f + 0.5f * ex);
            const auto stg = v.aenv.stage();
            if (ex > 0.0f && !p.compPost && (stg == synth::Adsr::Release || stg == synth::Adsr::Idle || stg == synth::Adsr::Kill))
                g *= std::pow(std::max(1e-9f, std::min(1.0f, std::max(0.0f, v.env2) / v.envOff)), ex);
            // a slow ATTACK likewise: the saturated lane reaches full level within the first few
            // percent of the ramp, so the ramp is applied again after the chain (only from 20 ms up,
            // so fast attacks keep their punch)
            const float slowA = clampf((atkSec - 0.02f) / 0.05f, 0.0f, 1.0f);
            if (ex > 0.0f && slowA > 0.0f && !p.compPost && stg == synth::Adsr::Attack)
                g *= std::pow(std::max(1e-9f, std::min(1.0f, std::max(0.0f, v.env2))), ex * slowA);
            pt = std::max(pt, g);
        }
        if (pt >= 0.0f) postTarget_ = pt;
    } else {
        postTarget_ = 1.0f;
    }
    blend_.cur += (blend_.target - blend_.cur) * coefFor(0.02f, adv, fs);

    // global LFO1 amplitude modulation (after the chain, so the saturation cannot flatten it)
    {
        const float depth = clampf(p.lfoAmp * c.motion + p.mw.lfoAmp * mw, 0.0f, 0.95f);
        amLfo_ = depth > 0 ? 1.0f - depth * 0.5f * (1.0f - lfoGlobal_) : 1.0f;
    }

    // envelopes follow ATTACK / RELEASE (absolute times around the patch values)
    const float atk = attackSec(p, knob_[K_ATTACK].cur), rel = releaseSec(p, knob_[K_RELEASE].cur);
    const float fdec = p.fenv.d * (1.0f + (p.mw.fdecMul - 1.0f) * mw);
    if (std::fabs(atk - lastAtk_) > 0.003f * lastAtk_ || std::fabs(rel - lastRel_) > 0.003f * lastRel_ ||
        std::fabs(fdec - lastFdec_) > 0.003f * lastFdec_) {
        lastAtk_ = atk; lastRel_ = rel; lastFdec_ = fdec;
        const float ar = atk / std::max(0.0005f, p.aenv.a), rr = rel / std::max(0.005f, p.aenv.r);
        // the knob shows the time to -1 dB (attack) and to -60 dB (release); the RC segments
        // reach those points at 0.789 / 0.899 of their nominal length
        for (auto& v : v_) {
            // percussive patches (no sustain): RELEASE also sets the ring-out (decay) time
            const float dec = p.aenv.s <= 0.001f ? std::max(0.005f, p.aenv.d * rr) : p.aenv.d;
            v.aenv.setParams(atk / 0.789f, dec, p.aenv.s, rel / 0.899f);
            v.fenv.setParams(std::max(0.0005f, p.fenv.a * ar), fdec, p.fenv.s, std::max(0.003f, p.fenv.r * rr));
        }
    }

    // per-voice LFO rate / shape changes from the mod wheel and MOTION
    float lb = p.lfoBeats;
    if (p.mw.lfoSteps && lb > 0) {
        static const float steps[4] = {0.5f, 1.0f / 3.0f, 0.25f, 0.125f};
        lb = steps[std::min(3, (int)(mw * 3.999f))];
    }
    float lhz = p.lfoHz;
    if (p.mw.lfoRateMul != 1.0f) {
        const float m = 1.0f + (p.mw.lfoRateMul - 1.0f) * mw;
        if (lb > 0) lb /= m; else lhz *= m;
    }
    if (std::fabs(lb - lfoBeatsCur_) > 1e-4f || std::fabs(lhz - lfoHzCur_) > 1e-4f) {
        lfoBeatsCur_ = lb; lfoHzCur_ = lhz;
        const float sb = p.lfoShape == SHP_STEP16 ? 16.0f * lb : lb;
        for (auto& v : v_) { v.lfo.setSync(sb > 0, sb > 0 ? sb : 1.0f); v.lfo.setRateHz(lhz * v.lfoMul); }
    }
    if (p.lfoFixed && p.lfoShape != SHP_STEP16) {   // the siren turns two-tone with MOTION up
        const synth::Lfo::Shape sh = motionK > 0.75f ? synth::Lfo::Square : (synth::Lfo::Shape)p.lfoShape;
        for (auto& v : v_) v.lfo.setShape(sh);
    }
}

// ------------------------------------------------------------------ voice rendering
// everything that is constant (or ramps) over one chunk
void Engine::voiceControl(Voice& v, int gAdv) {
    const Patch& p = *P_;
    const Ctl& c = c_;
    VoiceCtl& k = v.k;
    const float fs = (float)fs_;
    const float mw = mw_;
    const int adv = v.fresh ? kChunk : gAdv;
    v.fresh = false;

    if (p.lfoVelRate && p.lfoBeats <= 0) v.lfo.setRateHz(lfoHzCur_ * v.lfoMul);
    v.lfo.beginBlock(bpm_, ppqChunk_, playing_);
    const bool lfoSynced = lfoBeatsCur_ > 0 || p.lfoShape == SHP_STEP16;
    float lv = v.lfo.tick(lfoSynced && playing_ ? kChunk : adv);
    if (p.lfoShape == SHP_STEP16) {
        const int idx = std::max(0, std::min(15, (int)(v.lfo.phase() * 16.0f)));
        stepVowel.store(idx, std::memory_order_relaxed);
        v.stepV += (p.step16[idx] - v.stepV) * coefFor(0.002f, adv, fs);
        lv = v.stepV;
    }
    v.lastLfo = lv;
    k.lv = lv;
    // depth scale of LFO1: MOTION x2v, or (fixed patches) never below the design depth
    const float lm = p.lfoFixed ? std::max(1.0f, c.motion) : c.motion;
    k.lm = lm;
    const float driftC = testNoDrift ? 0.0f : v.drift.tick(adv);
    if (v.glide) {
        const float tau = std::max(0.0005f, p.glideMs * 0.001f / 5.5f);
        v.pitch += (v.target - v.pitch) * coefFor(tau, adv, fs);
        if (std::fabs(v.target - v.pitch) < 1e-4f) { v.pitch = v.target; v.glide = false; }
    } else {
        v.pitch = v.target;
    }
    // pitch envelope (progress-based so the wheel can change its speed mid-way)
    float pe = 0, peProg = 0;
    if (p.penv != PE_NONE) {
        const float T = std::max(0.001f, p.penvBars > 0 ? p.penvBars * 4.0f * 60.0f / (float)bpm_ : p.penvMs * 0.001f);
        if (v.age * 1000.0f >= p.penvHoldMs)
            v.penvProg = std::min(1.0f, v.penvProg + (float)adv * invFs_ / T * (1.0f + (p.mw.riseMul - 1.0f) * mw));
        const float velS = p.velPenvLo + (p.velPenvHi - p.velPenvLo) * v.vel;
        const float stv = (p.penvSt + mw * p.mw.penvSt) * velS;
        if (p.penv == PE_DROP) { peProg = std::pow(1.0f - v.penvProg, p.penvCurve); }
        else { peProg = std::pow(v.penvProg, p.penvCurve); }
        pe = stv * peProg;
    }
    v.age += (float)adv * invFs_;
    const float vibC = p.lfoVib * lm * lv + p.mw.vibCents * mw * lv;
    const float lfoSt = p.lfoShape == SHP_STEP16 ? 0.0f : p.lfoPitchSt * lm * lv;
    const float semi = v.pitch + bend_ * p.pbRange + (p.penvDest == PD_BOTH ? pe : 0.0f) + lfoSt + (driftC + vibC) * 0.01f;
    const float f = std::min(fastExp2((semi - 69.0f) * (1.0f / 12.0f)) * 440.0f, 0.45f * fs);
    k.f = v.fCur = f;
    const float fenvL = v.fenv.level();
    k.fenvL = fenvL;

    // DOUBLE: a second take of the oscillators for the right side, detuned against the first one and
    // drifting on its own. It fades in over the first tenth of the knob.
    const float dbl = c.dbl;
    k.dblW = std::min(1.0f, dbl / kDoubleFull);
    float mulA = 1, mulB = 1;
    k.shB = 1;
    if (dbl > 0) {
        const float d2 = testNoDrift ? 0.0f : v.drift2.tick(adv);
        mulA = std::exp2(-kDoubleCents * dbl * (1.0f / 1200.0f));
        mulB = std::exp2((kDoubleCents + d2) * dbl * (1.0f / 1200.0f));
        k.shB = mulB / mulA;
    }

    // oscillator increments (unison: linear detune spread +-d, pan spread to match)
    k.nu = p.o1.algo == OSC_SHEPARD ? 1 : unisonFor(p, 0);
    k.nu2 = unisonFor(p, 1);
    k.g1 = p.o1.db <= -99.0f ? 0.0f : dbToGain(p.o1.db);
    {
        const float base = f * std::exp2((p.o1.semis + (testNoDrift ? 0.0f : p.o1.cents) * 0.01f) * (1.0f / 12.0f)) * invFs_;
        const float d = testNoDrift ? 0.0f : p.o1.uniCents;
        const float g = k.g1 / std::sqrt((float)k.nu);
        for (int u = 0; u < k.nu; ++u) {
            const float x = k.nu > 1 ? 2.0f * (float)u / (float)(k.nu - 1) - 1.0f : 0.0f;
            const float dt = base * std::exp2(x * d * (1.0f / 1200.0f));
            k.dt1[0][u] = dt * mulA; k.dt1[1][u] = dt * mulB;
            const float pan = clampf(p.o1.pan + x * p.o1.spread, -1.0f, 1.0f);
            k.pan1L[u] = g * std::sqrt(1.0f - pan);
            k.pan1R[u] = g * std::sqrt(1.0f + pan);
        }
    }
    k.g2 = p.o2.algo != OSC_OFF ? dbToGain(p.o2.db) : 0.0f;
    {
        const float o2st = p.o2.semis + (p.penvDest == PD_O2 ? pe : 0.0f) + p.lfoO2St * lm * lv + p.mw.o2St * mw;
        const float base = f * std::exp2((o2st + (testNoDrift ? 0.0f : p.o2.cents) * 0.01f) * (1.0f / 12.0f)) * invFs_;
        const float d = testNoDrift ? 0.0f : p.o2.uniCents;
        const float g = 1.0f / std::sqrt((float)k.nu2);
        for (int u = 0; u < k.nu2; ++u) {
            const float x = k.nu2 > 1 ? 2.0f * (float)u / (float)(k.nu2 - 1) - 1.0f : 0.0f;
            const float dt = base * std::exp2(x * d * (1.0f / 1200.0f));
            k.dt2[0][u] = std::min(0.45f, dt * mulA); k.dt2[1][u] = std::min(0.45f, dt * mulB);
            const float pan = clampf(p.o2.pan + x * p.o2.spread, -1.0f, 1.0f);
            k.pan2L[u] = g * std::sqrt(1.0f - pan);
            k.pan2R[u] = g * std::sqrt(1.0f + pan);
        }
    }
    if (dbl > 0 && !v.dblOn) {
        // the second take starts a few milliseconds into the same waveform: a different pick attack
        // from the first note on (detune alone needs seconds to drift apart on a low chug)
        const float shift = (0.002f + 0.007f * v.rng.uniform()) * fs;
        for (int u = 0; u < k.nu; ++u) {
            v.o1b[u] = v.o1[u];
            const float a = shift * k.dt1[1][u];
            v.o1b[u].blep.reset(v.o1[u].blep.phase() + a);
            v.o1b[u].ph = v.o1[u].ph + a; v.o1b[u].ph -= std::floor(v.o1b[u].ph);
            v.o1b[u].mph = v.o1[u].mph + a * p.o1.ratio; v.o1b[u].mph -= std::floor(v.o1b[u].mph);
        }
        for (int u = 0; u < k.nu2; ++u) {
            v.o2b[u] = v.o2[u];
            const float a = shift * k.dt2[1][u];
            v.o2b[u].blep.reset(p.o2.sync ? 0.0f : v.o2[u].blep.phase() + a);
            v.o2b[u].ph = v.o2[u].ph + a; v.o2b[u].ph -= std::floor(v.o2b[u].ph);
            v.o2b[u].mph = v.o2[u].mph + a * p.o2.ratio; v.o2b[u].mph -= std::floor(v.o2b[u].mph);
        }
        for (float& s : v.shepB) s = v.rng.uniform();
        v.nzFb[0] = v.nzF[0]; v.nzFb[1] = v.nzF[1];
    }
    v.dblOn = dbl > 0;

    if (p.o1.algo == OSC_SHEPARD) {
        // 8 octave-spaced partials under a raised-cosine window: endless glissando
        // The window is fixed over [0, 8] octaves (zero at both ends, so a partial that wraps from
        // the top to the bottom is silent); TONE tilts it, power-normalised. Phases are rotated
        // with the partials on a wrap (beginChunk), so the sum stays continuous.
        const float fb = f / 16.0f;
        const float ph = shepPhase_;
        float pw = 0;
        const float slope = 0.25f * c.toneOct;
        for (int i = 0; i < 8; ++i) {
            const float pos = (float)i + ph;
            const float hn = 0.5f * (1.0f - synth::fastSin2Pi(pos / 8.0f + 0.25f));
            // no infrasonic partials (they would only pump the chain): fade 25..60 Hz
            const float lowFade = clampf((fb * fastExp2(pos) - 25.0f) * (1.0f / 35.0f), 0.0f, 1.0f);
            k.shW[i] = hn * fastExp2(slope * (pos - 4.0f)) * lowFade;
            pw += k.shW[i] * k.shW[i];
        }
        const float wn = std::sqrt(3.0f / std::max(1e-6f, pw));   // sum of hann^2 over 8 shifts = 3
        for (int i = 0; i < 8; ++i) {
            const float fk = fb * fastExp2((float)i + ph);
            k.shW[i] *= wn;
            const float lim = 0.45f * fs;
            if (fk > lim * 0.7937f) k.shW[i] *= clampf((lim - fk) / (lim * 0.2063f), 0.0f, 1.0f);   // 1/3-oct fade
            k.shD[i] = fk * invFs_;
        }
    }

    // pre-drive: above ~800 Hz it is scaled down (in dB), so high notes stay clean
    k.preG = c.preGain; k.preMk = c.preMk;
    if (c.preGain > 0) {
        const float ks = clampf(1.0f - (f - 800.0f) / 1600.0f, 0.3f, 1.0f);
        if (ks < 1.0f) { k.preG = std::pow(k.preG, ks); k.preMk = 0.5f / std::max(1e-3f, synth::fastTanh(k.preG * 0.5f)); }
    }

    // ---- filter
    if (p.flt == FLT_FORMANT) {
        // FORMANT3 + DEMON: three band-passes, shifted down (bigger mouth) with rising Q
        const float lfoMorph = p.lfoShape == SHP_STEP16 ? p.lfoMorph * c.motion * lv : p.lfoMorph * lm * synth::Lfo::unipolar(lv);
        const float morph = clampf(p.vowel + lfoMorph + p.velVowel * v.vel + mw * p.mw.vowel + c.morphAdd, 0.0f, 4.0f);
        const int i0 = std::min(3, (int)morph);
        const float fr = morph - (float)i0;
        float F1 = kF1[i0] * std::pow(kF1[i0 + 1] / kF1[i0], fr);
        float F2 = kF2[i0] * std::pow(kF2[i0 + 1] / kF2[i0], fr);
        float F3 = kF3[i0] * std::pow(kF3[i0 + 1] / kF3[i0], fr);
        const float s = clampf(p.demon + mw * p.mw.demon + p.fenvDemon * fenvL, 0.45f, 1.2f);
        const float Q = 8.0f + 4.0f * clampf((1.0f - s) / 0.4f, 0.0f, 1.0f);
        const float sc = c.toneFormant * fastExp2(c.cutMod * 0.5f) * s;
        F1 = clampf(F1 * sc, 80.0f, 0.4f * fs);
        F2 = clampf(F2 * sc, 150.0f, 0.4f * fs);
        F3 = clampf(F3 * sc, 300.0f, 0.4f * fs);
        k.ga = fastTan(kPiF * F1 * invFs_); k.gb = fastTan(kPiF * F2 * invFs_); k.gc = fastTan(kPiF * F3 * invFs_);
        k.gl = fastTan(kPiF * std::min(5000.0f, 0.4f * fs) * invFs_);
        k.k = 1.0f / Q;
        k.da = 1.0f / (1.0f + k.ga * (k.k + k.ga)); k.db = 1.0f / (1.0f + k.gb * (k.k + k.gb)); k.dc = 1.0f / (1.0f + k.gc * (k.k + k.gc));
        k.dl = 1.0f / (1.0f + k.gl * (1.414f + k.gl));
        k.gn = 0.55f * std::sqrt(Q);   // narrow bands pass fewer harmonics: keep the level
    } else if (p.flt != FLT_OFF) {
        const float keyOct = p.key * (v.pitch - 60.0f) * (1.0f / 12.0f);
        const float velF = p.velFenvLo + (p.velFenvHi - p.velFenvLo) * v.vel;
        // TONE never pushes a cutoff below 180 Hz, nor (opening up) above max(patch cutoff, 12 kHz):
        // beyond that it only lets noise and fizz into the fuzz
        const float toneTop = p.flt == FLT_BP ? 6000.0f : 12000.0f;
        const float toneOct = clampf(c.toneOct, std::min(0.0f, std::log2(180.0f / p.fc)), std::max(0.0f, std::log2(toneTop / p.fc)));
        const float penvCut = p.penvCutOct * peProg;
        const float oct = toneOct + keyOct + fenvL * (p.envOct + mw * p.mw.envOct) * velF + p.lfoCut * lm * lv + p.mw.lfoCut * mw * lv + c.cutMod + penvCut;
        const float fc = clampf(p.fc * fastExp2(oct) * (1.0f + driftC * 0.0067f), 20.0f, 0.45f * fs);
        const float gNew = fastTan(kPiF * fc * invFs_);
        const bool snarl = p.snarl != SN_NONE;
        const float res = c.snarlRes;
        const float kNew = std::max(snarl ? 0.0f : 0.05f, 2.0f - (p.flt == FLT_LP24 ? 1.4f : 2.0f) * res);
        if (!v.gInit) { v.gPrev = gNew; v.kPrev = kNew; v.gInit = true; }
        k.gs = (gNew - v.gPrev) * (1.0f / (float)kChunk); k.ks = (kNew - v.kPrev) * (1.0f / (float)kChunk);
    }

    // ---- sub oscillator (f/2 phase; oct -1 = sin(2 pi ph), oct 0 = sin(4 pi ph))
    k.sa = k.sb = 0;
    float sfade = 1;
    if (c.subOn) {
        if (p.subFollow) {
            if (p.subOct == 0) k.sb = 1; else k.sa = 1;
            const float fs0 = p.subOct == 0 ? f : 0.5f * f;
            sfade = clampf((fs0 - 18.0f) / 7.0f, 0.0f, 1.0f);
        } else if (p.subOct == 0) {
            k.sb = 1;
        } else {
            const float t = clampf((36.0f - 0.5f * f) / 6.0f, 0.0f, 1.0f);
            k.sa = std::cos(t * 1.5707963f); k.sb = std::sin(t * 1.5707963f);
        }
    }
    k.dSub = 0.5f * f * invFs_;
    // sub level is referenced to the distorted body's typical post-chain level (~0.3 peak)
    k.subG = 0.42f * c.subGain * sfade * v.velGain;
    k.vg = v.velGain * 0.5f * c.toneMk;
}

void Engine::voiceAudio(Voice& v, int len, float* bL, float* bR, float* sub) {
    const Patch& p = *P_;
    const Ctl& c = c_;
    const VoiceCtl& k = v.k;
    const float fs = (float)fs_;
    const float mw = mw_, lv = k.lv, lm = k.lm, f = k.f;
    const synth::SineTable& st = sineTable();
    const int nu = k.nu, nu2 = k.nu2;
    const float g1 = k.g1, g2 = k.g2;

    // ---- sources: osc 1 -> a (stereo) + m1 (mono, normalised), osc 2 -> b + m2; one or two takes
    float aL[kChunk] = {}, aR[kChunk] = {}, m1[kChunk] = {}, cL[kChunk] = {}, cR[kChunk] = {}, m2[kChunk] = {};
    float shp[kChunk] = {}, shpB[kChunk] = {}, dR[kChunk] = {}, dM[kChunk] = {};
    const float n1 = 1.0f / std::sqrt((float)nu), n2 = 1.0f / std::sqrt((float)nu2);
    auto runOsc = [&](const OscP& op, OscState& os, float dt, float gL, float gR, float* oL, float* oR, float* om, float nrm) {
        switch (op.algo) {
        case OSC_SINE:
            for (int i = 0; i < len; ++i) {
                const float s = sinLut(st, os.ph);
                os.ph += dt; os.ph -= (float)(int)os.ph;
                oL[i] += s * gL; oR[i] += s * gR; om[i] += s * nrm;
            }
            break;
        case OSC_SAW:
        case OSC_PULSE:
        case OSC_PULSR: {
            os.blep.setWave(op.algo == OSC_SAW ? synth::Wave::Saw : synth::Wave::Pulse);
            if (op.algo == OSC_PULSE) {
                float pw = op.pw;
                if (&op == &p.o1 && p.lfoPwm > 0) pw += p.lfoPwm * lm * lv * (1.0f + (p.mw.pwmMul - 1.0f) * mw);
                os.blep.setPulseWidth(clampf(pw, 0.05f, 0.95f));
            } else if (op.algo == OSC_PULSR) {
                // fixed pulse width in ms: a pitch-independent formant (spectral nulls at k / W)
                os.blep.setPulseWidth(clampf(op.pulsrMs * 0.001f * dt * fs, 0.02f, 0.5f));
            }
            for (int i = 0; i < len; ++i) {
                const float s = os.blep.process(dt);
                oL[i] += s * gL; oR[i] += s * gR; om[i] += s * nrm;
            }
            break;
        }
        case OSC_FM2: {
            float I = op.index * c.toneFm;
            if (p.fmIdxEnv) I *= k.fenvL;
            I += p.fenvIndex * k.fenvL + p.lfoIndex * lm * lv + mw * p.mw.fmIndex + c.fmIdxAdd;
            const float fHz = dt * fs;
            I = clampf(I, 0.0f, std::max(0.0f, 0.45f * fs / (op.ratio * fHz) - 1.0f));
            const float ic = I * (1.0f / (2.0f * kPiF)), fbc = op.fb * (1.0f / (2.0f * kPiF));
            const float dm = dt * op.ratio;
            for (int i = 0; i < len; ++i) {
                const float m = sinLut(st, os.mph + fbc * os.y1);
                os.y1 = m;
                os.mph += dm; os.mph -= (float)(int)os.mph;
                const float s = sinLut(st, os.ph + ic * m);
                os.ph += dt; os.ph -= (float)(int)os.ph;
                oL[i] += s * gL; oR[i] += s * gR; om[i] += s * nrm;
            }
            break;
        }
        case OSC_FMFB: {
            const float fHz = dt * fs;
            const float beta = std::min(1.5f, op.fb * std::min(1.0f, 2000.0f / std::max(1.0f, fHz)));
            const float bc = beta * (1.0f / (2.0f * kPiF)) * 0.5f;
            for (int i = 0; i < len; ++i) {
                const float s = sinLut(st, os.ph + bc * (os.y1 + os.y2));
                os.y2 = os.y1; os.y1 = s;
                os.ph += dt; os.ph -= (float)(int)os.ph;
                oL[i] += s * gL; oR[i] += s * gR; om[i] += s * nrm;
            }
            break;
        }
        case OSC_FOLD: {
            float G = op.fold * c.toneFold;
            if (p.mw.foldTo > 0) G += (p.mw.foldTo - op.fold) * mw;
            const float fHz = dt * fs;
            G = clampf(G, 0.0f, std::max(0.0f, (0.45f * fs / std::max(1.0f, fHz) - 1.0f) * (2.0f / kPiF)));
            const float gq = 0.25f * G;
            for (int i = 0; i < len; ++i) {
                const float s = sinLut(st, gq * sinLut(st, os.ph));
                os.ph += dt; os.ph -= (float)(int)os.ph;
                oL[i] += s * gL; oR[i] += s * gR; om[i] += s * nrm;
            }
            break;
        }
        default: break;
        }
    };
    const bool sync = p.o2.sync && g2 > 0 && (p.o1.algo == OSC_SAW || p.o1.algo == OSC_PULSE || p.o1.algo == OSC_PULSR) &&
                      (p.o2.algo == OSC_SAW || p.o2.algo == OSC_PULSE || p.o2.algo == OSC_PULSR);
    const float ring = clampf(p.ring + p.lfoRing * lm * synth::Lfo::unipolar(lv), 0.0f, 1.0f);
    if (p.o1.algo == OSC_SHEPARD)
        for (int j = 0; j < 8; ++j) {
            float& sp = v.shep[j];
            const float w = k.shW[j], dk = k.shD[j];
            for (int i = 0; i < len; ++i) {
                shp[i] += w * sinLut(st, sp);
                sp += dk; sp -= (float)(int)sp;
            }
            if (!v.dblOn) continue;
            float& sq = v.shepB[j];
            const float dq = std::min(0.45f, dk * k.shB);
            for (int i = 0; i < len; ++i) {
                shpB[i] += w * sinLut(st, sq);
                sq += dq; sq -= (float)(int)sq;
            }
        }
    const int takes = v.dblOn ? 2 : 1;
    for (int t = takes - 1; t >= 0; --t) {   // (take 0 last: its buffers go on to the noise and the filter)
        OscState* o1 = t ? v.o1b : v.o1;
        OscState* o2 = t ? v.o2b : v.o2;
        const float* dt1 = k.dt1[t];
        const float* dt2 = k.dt2[t];
        if (p.o1.algo == OSC_SHEPARD) {
            const float* sh = t ? shpB : shp;
            for (int i = 0; i < len; ++i) { aL[i] = aR[i] = 0.5f * sh[i]; m1[i] = sh[i]; }
            if (g2 > 0) for (int u = 0; u < nu2; ++u) runOsc(p.o2, o2[u], dt2[u], k.pan2L[u] * g2, k.pan2R[u] * g2, cL, cR, m2, n2);
        } else if (sync) {
            // hard sync: each osc-2 copy follows its own master copy (band-limited resets)
            for (int u = 0; u < nu; ++u) o1[u].blep.setWave(p.o1.algo == OSC_SAW ? synth::Wave::Saw : synth::Wave::Pulse);
            for (int u = 0; u < nu2; ++u) {
                o2[u].blep.setWave(p.o2.algo == OSC_SAW ? synth::Wave::Saw : synth::Wave::Pulse);
                if (p.o2.algo == OSC_PULSR) o2[u].blep.setPulseWidth(clampf(p.o2.pulsrMs * 0.001f * dt2[u] * fs, 0.02f, 0.5f));
            }
            float tau[7];
            for (int i = 0; i < len; ++i) {
                for (int u = 0; u < nu; ++u) {
                    const float s = o1[u].blep.process(dt1[u]);
                    tau[u] = o1[u].blep.wrapTau();
                    aL[i] += s * k.pan1L[u]; aR[i] += s * k.pan1R[u]; m1[i] += s * n1;
                }
                for (int u = 0; u < nu2; ++u) {
                    const float s = o2[u].blep.processSync(dt2[u], tau[std::min(u, nu - 1)]);
                    cL[i] += s * k.pan2L[u] * g2; cR[i] += s * k.pan2R[u] * g2; m2[i] += s * n2;
                }
            }
        } else {
            for (int u = 0; u < nu; ++u) runOsc(p.o1, o1[u], dt1[u], k.pan1L[u], k.pan1R[u], aL, aR, m1, n1);
            if (g2 > 0) for (int u = 0; u < nu2; ++u) runOsc(p.o2, o2[u], dt2[u], k.pan2L[u] * g2, k.pan2R[u] * g2, cL, cR, m2, n2);
        }
        // mix: (1 - r) (o1 + o2) + r 2 o1 o2 (ring)
        if (ring > 0.0f) {
            const float dry = 1.0f - ring;
            for (int i = 0; i < len; ++i) {
                const float rm = 2.0f * ring * m1[i] * g1 * m2[i];
                aL[i] = dry * (aL[i] + cL[i]) + rm;
                aR[i] = dry * (aR[i] + cR[i]) + rm;
            }
        } else {
            for (int i = 0; i < len; ++i) { aL[i] += cL[i]; aR[i] += cR[i]; }
        }
        if (t) {
            for (int i = 0; i < len; ++i) {
                dR[i] = aR[i]; dM[i] = m1[i];
                aL[i] = aR[i] = m1[i] = cL[i] = cR[i] = m2[i] = 0;
            }
        }
    }
    const float dw = v.dblOn ? k.dblW : 0.0f;
    if (dw > 0) for (int i = 0; i < len; ++i) aR[i] += (dR[i] - aR[i]) * dw;

    // noise (two slots)
    for (int s = 0; s < 2; ++s) {
        const NoiseP& nzp = p.nz[s];
        if (c.noiseGain[s] <= 0) continue;
        float nz[kChunk], nzR[kChunk] = {};
        const bool two = dw > 0 && nzp.type != NZ_HUM;   // each take has its own noise
        float ng = c.noiseGain[s];
        if (nzp.burstMs > 0) {
            const float t = clampf(1.0f - v.age * 1000.0f / nzp.burstMs, 0.0f, 1.0f);
            ng *= t * t;
            if (ng <= 0) continue;
        }
        if (nzp.type == NZ_GATED) {
            // white noise through a square gate (Hz, or a multiple of the note), 0.3 ms ramps
            const float rate = (nzp.rateMul > 0 ? nzp.rateMul * f : nzp.rateHz) * (1.0f + (p.mw.nzRateMul - 1.0f) * mw);
            const float inc = std::min(0.45f, rate * invFs_), ramp = 1.0f / (0.0003f * fs);
            float ph = v.gatePh[s], gv = v.gateV[s];
            for (int i = 0; i < len; ++i) {
                ph += inc; ph -= (float)(int)ph;
                const float tgt = ph < 0.5f ? 1.0f : 0.0f;
                gv = gv < tgt ? std::min(tgt, gv + ramp) : std::max(tgt, gv - ramp);
                nz[i] = v.rng.bipolar() * 0.6f * gv * ng;
                if (two) nzR[i] = v.rng.bipolar() * 0.6f * gv * ng;
            }
            v.gatePh[s] = ph; v.gateV[s] = gv;
        } else {
            for (int i = 0; i < len; ++i) {
                float n;
                if (nzp.type == NZ_HUM) n = hum_[i];
                else if (nzp.type == NZ_RING) n = m1[i] * v.rng.bipolar();
                else n = v.rng.bipolar() * 0.6f;
                nz[i] = n * ng;
                if (two) nzR[i] = (nzp.type == NZ_RING ? dM[i] * v.rng.bipolar() : v.rng.bipolar() * 0.6f) * ng;
            }
        }
        if (nzp.bpHz > 0 || nzp.hpHz > 0) {
            const bool bp = nzp.bpHz > 0;
            const float fc = (bp ? nzp.bpHz : nzp.hpHz) * fastExp2(c.toneOct * 0.5f);
            const float g = fastTan(kPiF * std::min(fc, 0.4f * fs) * invFs_);
            const float kn = bp ? 2.0f - 2.0f * nzp.res : 1.414f, d = 1.0f / (1.0f + g * (kn + g));
            float lp, bpo, hp;
            for (int i = 0; i < len; ++i) { v.nzF[s].tick(nz[i], g, kn, d, SN_NONE, lp, bpo, hp); nz[i] = bp ? bpo * kn : hp; }
            if (two) for (int i = 0; i < len; ++i) { v.nzFb[s].tick(nzR[i], g, kn, d, SN_NONE, lp, bpo, hp); nzR[i] = bp ? bpo * kn : hp; }
        }
        for (int i = 0; i < len; ++i) { aL[i] += nz[i]; aR[i] += two ? nz[i] + (nzR[i] - nz[i]) * dw : nz[i]; }
    }

    if (k.preG > 0)
        for (int i = 0; i < len; ++i) {
            aL[i] = v.pre[0].process(aL[i] * k.preG) * k.preMk;
            aR[i] = v.pre[1].process(aR[i] * k.preG) * k.preMk;
        }

    // ---- filter
    if (p.flt == FLT_FORMANT) {
        for (int ch = 0; ch < 2; ++ch) {
            float* a = ch ? aR : aL;
            for (int i = 0; i < len; ++i) {
                float lp, bp, hp, y;
                v.fmA[ch].tick(a[i], k.ga, k.k, k.da, SN_NONE, lp, bp, hp);
                y = bp * k.k;
                v.fmB[ch].tick(a[i], k.gb, k.k, k.db, SN_NONE, lp, bp, hp);
                y += bp * k.k * 0.7f;
                v.fmC[ch].tick(a[i], k.gc, k.k, k.dc, SN_NONE, lp, bp, hp);
                y += bp * k.k * 0.4f;
                v.fmLp[ch].tick(y * k.gn, k.gl, 1.414f, k.dl, SN_NONE, lp, bp, hp);
                a[i] = lp;
            }
        }
    } else if (p.flt != FLT_OFF) {
        const int mode = p.flt, sn = p.snarl;
        const float inGain = sn == SN_HARD ? 2.0f : 1.0f;
        float g = v.gPrev, kk = v.kPrev;
        for (int ch = 0; ch < 2; ++ch) {
            float* a = ch ? aR : aL;
            g = v.gPrev; kk = v.kPrev;
            for (int i = 0; i < len; ++i) {
                g += k.gs; kk += k.ks;
                const float d = 1.0f / (1.0f + g * (kk + g));
                float lp, bp, hp, y;
                v.fl[ch].tick(a[i] * inGain, g, kk, d, sn, lp, bp, hp);
                if (mode == FLT_LP24) { v.fl2[ch].tick(lp, g, kk, d, sn, lp, bp, hp); y = lp; }
                else if (mode == FLT_LP12) y = lp;
                else if (mode == FLT_BP) y = bp * kk;
                else y = hp;
                if (sn != SN_NONE) y = tanhR(y * 0.8f / inGain) * (1.0f / 0.8f);
                a[i] = y;
            }
        }
        v.gPrev = g; v.kPrev = kk;
    }
    if (p.postLpHz > 0) for (int i = 0; i < len; ++i) { aL[i] = v.post[0].lp(aL[i]); aR[i] = v.post[1].lp(aR[i]); }
    if (p.flt == FLT_OFF && std::fabs(c.toneOct) > 0.01f) {
        // no voice filter: TONE is a tilt (darker below 0.5, thinner/brighter above)
        float* a2[2] = {aL, aR};
        const bool dark = c.toneOct < 0;
        const float fc = dark ? 16000.0f * fastExp2(c.toneOct * 1.7f) : 20.0f * fastExp2(c.toneOct * 1.0f);
        const float g = fastTan(kPiF * std::min(0.4f * fs, fc) * invFs_), G = g / (1.0f + g);
        for (int ch = 0; ch < 2; ++ch) {
            float stt = v.tone[ch];
            for (int i = 0; i < len; ++i) {
                const float w = G * (a2[ch][i] - stt);
                const float y = w + stt;
                stt = y + w;
                a2[ch][i] = dark ? y : a2[ch][i] - y;
            }
            v.tone[ch] = synth::flushDenorm(stt);
        }
    }

    // ---- amp envelope, output
    const float vg = k.vg, subG = k.subG;
    const float dcf = declickCoef_;
    for (int i = 0; i < len; ++i) {
        // 2-pole smoothing of the RC envelope rounds its corners (no clicks even at 0.5 ms)
        const float ae = v.aenv.process();
        v.env1 += (ae - v.env1) * dcf;
        v.env2 += (v.env1 - v.env2) * dcf;
        const float e = v.env2;
        v.fenv.process();
        bL[i] += aL[i] * e * vg;
        bR[i] += aR[i] * e * vg;
        if (subG > 0) {
            const float s = k.sa * sinLut(st, v.subPh) + k.sb * sinLut(st, 2.0f * v.subPh);
            sub[i] += s * e * subG;
        }
        v.subPh += k.dSub; v.subPh -= (float)(int)v.subPh;
    }
    v.level = std::max(v.aenv.level(), v.env2);
}

// ------------------------------------------------------------------ hum generator
void Engine::humChunk(int len) {
    const float fs = (float)fs_;
    for (int i = 0; i < len; ++i) {
        humPh_ += 50.0f * invFs_;
        if (humPh_ >= 1.0f) humPh_ -= 1.0f;
        // (a) mains buzz: a soft 50 Hz pulse train, band-passed to 1-4 kHz
        const float pulse = synth::sinLut(sineTable(), humPh_);
        const float buzzRaw = pulse * pulse * pulse * pulse * pulse * pulse * pulse * (pulse > 0 ? 1.0f : 0.6f);
        const float buzz = humBp_.process(buzzRaw) * 3.0f;
        // (b) random gating by a smoothed sample-and-hold at 3..30 Hz
        if (--humGateCnt_ <= 0) {
            humGateT_ = 0.25f + 0.75f * nzRng_.uniform();
            humGateCnt_ = (int)(fs / (3.0f + 27.0f * nzRng_.uniform()));
        }
        humGate_ += (humGateT_ - humGate_) * humGateK_;
        // (c) crackle: Poisson impulses (~40/s) through a 2 kHz high-pass
        float imp = 0;
        if (nzRng_.uniform() < 40.0f * invFs_) imp = nzRng_.bipolar() * 1.5f;
        const float hpOut = imp - crackleX1_ + crackleK_ * crackleHp_;
        crackleX1_ = imp; crackleHp_ = synth::flushDenorm(hpOut);
        // (d) pink bed at -12 dB
        const float pink = humPink_.pink();
        hum_[i] = 0.7f * (buzz * humGate_ + 0.6f * hpOut + 1.0f * pink);
    }
}

// ------------------------------------------------------------------ chain blocks
// crusher (+ ROT table shaper): the input is scaled by kin to roughly full scale, so "bits" and
// the table positions mean the same in the PRE (1x, before the lanes) and POST positions
inline float Engine::crushStage(int ch, float x, float kin) {
    const float q = rot(crush_[ch].process(x * kin));
    const float wet = crushLp_[ch].lp(q) / kin;
    return x + (wet - x) * c_.crushWet;
}

// ROT table shaper on a crushed value (code = the quantised level rescaled to 8 bits)
inline float Engine::rot(float q) const {
    if (c_.rotMix > 0) {
        const int code = std::max(0, std::min(255, (int)std::lround((clampf(q, -1.0f, 1.0f) + 1.0f) * 127.5f)));
        const int t0 = std::min(15, (int)rotPos_), t1 = std::min(15, t0 + 1);
        const float fr = rotPos_ - (float)t0;
        const RotTables& R = rotTables();
        // relative to the table's value at the zero code, so silence stays silent
        const float tv = (R.t[t0][code] - R.t[t0][128]) + ((R.t[t1][code] - R.t[t1][128]) - (R.t[t0][code] - R.t[t0][128])) * fr;
        q += (tv - q) * c_.rotMix;
    }
    return q;
}

// lane A (4 oversampled samples in, 4 out)
inline float Engine::laneA(int ch, const float* up, float* a) {
    const Patch& p = *P_;
    const float GA = c_.driveA;
    AdaaTanhR& fa = adA_[ch];
    switch (p.laneA) {
    case LA_RECT: {
        // mix(fuzz(x), fuzz(1.4 |x| - off), oct): the octave branch is anti-aliased with the
        // rectifier inside the antiderivative, and its zero-input offset is removed (silence stays silent)
        AdaaRect& fr = adR_[ch];
        const float oct = c_.octMix;
        const float rOff = 0.35f * std::min(1.0f, 3.0f / GA);
        const float ra = 1.4f * GA, rb = 0.25f - GA * rOff, rBias = tanhR(rb);
        for (int k = 0; k < 4; ++k)
            a[k] = knee(fa.process(GA * up[k] + 0.25f) - kFuzzBias) * (1.0f - oct) + knee(fr.process(up[k], ra, rb) - rBias) * oct;
        break;
    }
    case LA_ASYM: {
        // positive half: fuzz; negative half: k-scaled drive, r-scaled output (r = 0: half-wave)
        const float r = p.asymR, kk = p.asymK;
        for (int k = 0; k < 4; ++k) {
            const float u = up[k] >= 0.0f ? GA * up[k] : GA * kk * up[k];
            float y = fa.process(u + 0.25f) - kFuzzBias;
            if (y < 0.0f) y *= r;
            a[k] = knee(y);
        }
        break;
    }
    case LA_FOLD: {
        // triangle wavefolder (ADAA) into the fuzz
        AdaaFold& ff = adF_[ch];
        const float G = c_.foldG * 4.0f;
        for (int k = 0; k < 4; ++k) {
            const float fo = ff.process(G * up[k]);
            a[k] = knee(fa.process(GA * 0.25f * fo + 0.25f) - kFuzzBias);
        }
        break;
    }
    case LA_STARVE: {
        // "electrically starved": a jittering dead zone (decays sputter) and sag with the level
        const float s = c_.starveS;
        const float t = 0.06f * s * (1.0f + 0.8f * c_.starveJit * starveN_);   // GRIT sets the jitter
        const float atk = laneAtk_, rel = laneRel_;
        float& env = laneEnv_[ch];
        // sag follows the level (updated once per base-rate sample, so the ADAA history stays valid)
        const float G = std::max(1.0f, GA * (1.0f - 0.5f * s * std::min(1.0f, env * 4.0f)));
        AdaaDeadFuzz& fs4 = adS_[ch];
        for (int k = 0; k < 4; ++k) {
            const float ax = std::fabs(up[k]);
            env += (ax - env) * (ax > env ? atk : rel);
            a[k] = knee(fs4.process(up[k], G, t) - kFuzzBias);
        }
        break;
    }
    case LA_PULSER: {
        // monostable retriggered by the waveform: +1 for W, -1 until the next upward crossing of
        // +h; both edges band-limited (2-point BLEP, interpolated crossing), gated by the level
        Pulser& P = puls_[ch];
        const float h = 0.04f, W = c_.pulserSamples, mix = c_.pulserMix;
        const float atk = laneAtk_, rel = laneRel_;
        for (int k = 0; k < 4; ++k) {
            const float x = up[k];
            const float ax = std::fabs(x);
            P.env += (ax - P.env) * (ax > P.env ? atk : rel);
            float corrBefore = 0, corrAfter = 0;
            auto edge = [&](float d, float H) {   // step H at fraction d (0..1] after the previous sample
                corrBefore += 0.5f * H * (1.0f - d) * (1.0f - d);
                corrAfter -= 0.5f * H * d * d;
            };
            float fallAt = 2.0f;
            if (P.high) {
                if (P.tHigh <= 1.0) { fallAt = (float)std::max(1e-4, P.tHigh); edge(fallAt, -2.0f); P.high = false; }
                else P.tHigh -= 1.0;
            }
            if (!P.high && P.xPrev < h && x >= h) {
                const float d = clampf((h - P.xPrev) / std::max(1e-9f, x - P.xPrev), 1e-4f, 1.0f);
                if (fallAt > 1.5f || d > fallAt) {
                    edge(d, 2.0f);
                    P.high = true;
                    P.tHigh = (double)W - (1.0 - d);   // remaining time after this sample
                    if (P.tHigh < 0.0) P.tHigh = 0.0;
                }
            }
            P.xPrev = x;
            const float naive = P.high ? 1.0f : -1.0f;
            const float outPrev = P.naivePrev + P.corrPrev + corrBefore;   // one sample late
            P.naivePrev = naive; P.corrPrev = corrAfter;
            const float gate = std::min(1.0f, P.env * (1.0f / 0.03f));
            const float fz = knee(fa.process(GA * x + 0.25f) - kFuzzBias);
            a[k] = fz + (outPrev * gate * 0.7f - fz) * mix;
        }
        break;
    }
    default:
        for (int k = 0; k < 4; ++k) a[k] = knee(fa.process(GA * up[k] + 0.25f) - kFuzzBias);
        break;
    }
    return 0.0f;
}

// Grid step a position lies in. Notes, steps and block borders often fall on the same sample; the
// position there carries rounding of either sign, and without the margin (far less than a sample) a
// step could be entered twice.
static inline long long gridStep(double beats, double stepBeats) { return (long long)std::floor(beats / stepBeats + 1e-6); }

// buffer-repeat stutter: on an R step the first slice plays live, then [S, S+L) loops until the
// step ends (pitch drop / roll / reverse per repeat); RAND picks a start in the last bar
inline void Engine::stutter(float& l, float& r, double ppq, bool playing) {
    const Patch& p = *P_;
    const Ctl& c = c_;
    const int m = stMask_;
    stBuf_[0][(size_t)(stWrite_ & m)] = l;
    stBuf_[1][(size_t)(stWrite_ & m)] = r;
    const double w = (double)stWrite_;
    ++stWrite_;
    const double spb = 60.0 / bpm_ * fs_;   // samples per beat
    const double minLen = std::max(8.0, spb / 64.0);   // 1/256 note
    // furthest a read may reach behind the write head: the 1.9 s design limit, always inside the ring
    const double maxBack = std::min(1.9 * fs_, (double)(m - 1024));
    const double validFrom = (double)stValidFrom_, soundFrom = (double)std::max(stValidFrom_, stSoundFrom_);
    auto readAt = [&](double pos, float& ol, float& orr) {
        pos = std::min(pos, w);
        testStutterMaxBack = std::max(testStutterMaxBack, w - pos);
        // before the last clear (the ring is not zeroed on a patch switch) or already overwritten
        if (pos < validFrom || pos < w - (double)(m - 8)) { ol = orr = 0.0f; return; }
        const long long i0 = (long long)std::floor(pos);
        const float fr = (float)(pos - (double)i0);
        const size_t a = (size_t)(i0 & m), b = (size_t)((i0 + 1) & m);
        const bool last = (double)(i0 + 1) > w;
        ol = stBuf_[0][a] + (last ? 0.0f : (stBuf_[0][b] - stBuf_[0][a]) * fr);
        orr = stBuf_[1][a] + (last ? 0.0f : (stBuf_[1][b] - stBuf_[1][a]) * fr);
    };
    auto readerValue = [&](StReader& rd, float& ol, float& orr) {
        if (!rd.on) { readAt(w, ol, orr); return; }
        const double pos = rd.rev ? rd.start + rd.len - rd.ph : rd.start + rd.ph;
        readAt(pos, ol, orr);
    };
    auto advance = [&](StReader& rd) { if (rd.on) rd.ph += rd.rate; };
    // a held slice whose next pass would read further back than maxBack moves up to recent audio
    // (only when one step lasts longer than ~1.9 s, e.g. CHOP 1/4 below ~32 bpm). A pass at rate r
    // reaches at most (w - start) + len / r behind the write head, forward or reversed.
    auto bound = [&](StReader& rd) {
        rd.len = std::min(rd.len, 0.3 * maxBack);
        // (+ the 1 ms crossfade: the reader keeps going while it fades out after the next seam)
        const double pass = rd.len / std::max(0.05, (double)rd.rate) + 1.0 / (double)stXfStep_ + 2.0;
        if ((w - rd.start) + pass <= maxBack) return;
        if (p.stRand) {
            const double lo = std::max(soundFrom, w - maxBack + pass), hi = std::max(lo, w - rd.len);
            rd.start = lo + (hi - lo) * stRng_.uniform();
        } else {
            rd.start = std::max(validFrom, w - rd.len);
        }
    };

    if (c.stOn && playing) {
        const long long step = gridStep(ppq, (double)c.stStepBeats);
        if (step != stStep_) {
            stStep_ = step;
            const int idx = (int)(step & 15);
            stepStutter.store(idx, std::memory_order_relaxed);
            const bool rep = (p.stMask >> idx) & 1;
            stOld_ = stCur_;
            stXf_ = 0.0f;
            ++testStutterSeams;
            stCur_ = StReader{};
            stRep_ = 0;
            stActive_ = rep;
            if (rep) {
                stCur_.on = true;
                stCur_.len = std::max(minLen, (double)c.stSliceBeats * spb);
                stCur_.rate = 1.0f;
                stCur_.ph = 0;
                if (p.stRand) {
                    // random start from the last min(1 bar, 1.9 s), never reading the future
                    // (the loop keeps the read point fixed while the write head moves on for one step,
                    // and a reversed slice reads one slice further back)
                    const double span = std::min(4.0 * spb, 1.9 * fs_) - (double)c.stStepBeats * spb - 2.0 * stCur_.len;
                    const double lo = std::max(soundFrom, w - std::max(stCur_.len, span)), hi = std::max(lo, w - stCur_.len);
                    stCur_.start = lo + (hi - lo) * stRng_.uniform();
                    stCur_.rev = stRng_.uniform() < c.stRevProb;
                } else {
                    stCur_.start = w;   // first slice plays live
                }
                bound(stCur_);
            }
        } else if (stCur_.on && stCur_.ph >= stCur_.len) {
            // loop seam: crossfade into the next repeat
            const int idx = (int)(stStep_ & 15);
            stOld_ = stCur_;
            stXf_ = 0.0f;
            ++testStutterSeams;
            ++stRep_;
            stCur_.ph = 0;
            stCur_.rate = (float)std::exp2((double)p.stPitch * stRep_ / 12.0);
            if ((p.stRollMask >> idx) & 1) stCur_.len = std::max(minLen, stCur_.len * 0.5);
            stCur_.rev = stRng_.uniform() < c.stRevProb;
            if (stCur_.rev && !p.stRand) stCur_.rev = stCur_.rev && stRep_ > 0;
            bound(stCur_);
        }
    } else if (stCur_.on || stActive_) {
        stOld_ = stCur_; stXf_ = 0.0f; stCur_ = StReader{}; stActive_ = false; stStep_ = -1;
    }
    float cl, cr;
    readerValue(stCur_, cl, cr);
    if (stXf_ < 1.0f) {
        float ol, orr;
        readerValue(stOld_, ol, orr);
        l = ol + (cl - ol) * stXf_;
        r = orr + (cr - orr) * stXf_;
        stXf_ = std::min(1.0f, stXf_ + stXfStep_);
        advance(stOld_);
    } else {
        l = cl; r = cr;
    }
    advance(stCur_);
}

// ------------------------------------------------------------------ chunk
// control values, voices' control part and everything of the chain that is constant for 16 samples
void Engine::beginChunk() {
    const Patch& p = *P_;
    const int adv = prevLen_;
    controlUpdate(adv);
    const Ctl& c = c_;
    if (p.o1.algo == OSC_SHEPARD) {
        const float mul = 1.0f + (p.mw.riseMul - 1.0f) * mw_;
        shepPhase_ += mul * (float)(bpm_ / 60.0 / 8.0) * (float)adv * invFs_;   // +1 octave per 2 bars
        int wrap = 0;
        if (shepPhase_ >= 1.0f) { shepPhase_ -= 1.0f; wrap = 1; }
        if (shepPhase_ >= 1.0f || shepPhase_ < 0.0f) shepPhase_ = 0.0f;
        if (wrap != 0) {
            // every partial moves one slot: keep its oscillator phase with it (the slot that
            // receives the wrapped partial has zero window weight)
            for (auto& v : v_) {
                for (float* sp : {v.shep, v.shepB}) {
                    const float t = sp[7];
                    for (int k = 7; k > 0; --k) sp[k] = sp[k - 1];
                    sp[0] = t;
                }
            }
        }
    }

    int active = 0;
    float tuneHz = -1;
    for (int vi = 0; vi < kVoices + kTails; ++vi) {
        Voice& v = v_[vi];
        if (!v.active) continue;
        voiceControl(v, adv);
        if (vi >= kVoices) continue;
        ++active;
        lfoGlobal_ = v.lastLfo;
        if (v.note == lastNote_ || tuneHz < 0) tuneHz = v.fCur;
    }
    active_ = active;
    voicesActive.store(active, std::memory_order_relaxed);
    if (active > 0) { idle_ = false; quietCount_ = 0; idleSec_ = 0; }
    else idleSec_ += (float)adv * invFs_;
    chunkIdle_ = idle_ && fade_ == Fade::None;
    if (chunkIdle_) {   // nothing is rendered: what glides per sample goes straight to its setting, or the next note starts with the old one
        volume_.snap();
        echoS_ = c.echoSend; springS_ = c.springSend; plateS_ = c.plateSend;
        return;
    }

    // crusher settings
    if (c.crushWet > 0) {
        for (int ch = 0; ch < 2; ++ch) { crush_[ch].setBits(c.crushBits); crush_[ch].setRate(c.crushRate); }
        const float lpHz = std::max(0.45f * c.crushRate, 7000.0f);   // keeps the grit, tames the top images
        if (std::fabs(lpHz - crushLpHz_) > 0.01f * lpHz) { crushLpHz_ = lpHz; for (auto& f : crushLp_) f.setCutoff(lpHz, (float)fs_); }
    }
    if (c.addCrushWet > 0) {
        for (int ch = 0; ch < 2; ++ch) { crush2_[ch].setBits(c.addCrushBits); crush2_[ch].setRate(c.addCrushRate); }
        const float lpHz = std::max(0.45f * c.addCrushRate, 7000.0f);
        if (std::fabs(lpHz - crush2LpHz_) > 0.01f * lpHz) { crush2LpHz_ = lpHz; for (auto& f : crush2Lp_) f.setCutoff(lpHz, (float)fs_); }
    }

    // STARVE threshold jitter: white noise low-passed at 60 Hz (control rate), +-1
    if (p.laneA == LA_STARVE) {
        const float a = coefFor(1.0f / (2.0f * kPiF * 60.0f), adv, (float)fs_);
        starveNs_ += (starveRng_.bipolar() * 3.0f * starveMk_ - starveNs_) * a;
        starveN_ = clampf(starveNs_, -1.0f, 1.0f);
    }

    // feedback resonator tuning + loop gain for this chunk
    const float fs = (float)fs_;
    Chain& q = q_;
    q.howlG = 0;
    if (p.fbr != FBR_NONE && p.chainOn) {
        const float hz = p.fbrHz > 0 ? p.fbrHz : (p.vmode != VM_POLY && tuneHz > 0 ? tuneHz : keyHz_);
        fbrHzCur_ += (hz - fbrHzCur_) * coefFor(0.02f, adv, fs);
        const float maxD = (float)(fbrMask_ - 8);
        const float det = std::exp2(p.fbrDetune * (1.0f / 1200.0f));
        float target[2];
        if (p.fbr == FBR_COMB) {
            const float fc = std::max(15.0f, fbrHzCur_ * c.combRatio);
            target[0] = clampf(fs / (fc / det), 2.0f, maxD);
            target[1] = clampf(fs / (fc * det), 2.0f, maxD);
            if (std::fabs(p.fbrDampHz - fbrDampCur_) > 1.0f) { fbrDampCur_ = p.fbrDampHz; for (auto& lp : fbrLp_) lp.setCutoff(p.fbrDampHz, fs); }
        } else {
            // howl: f_h = H f, folded up by octaves to >= 300 Hz; delay = N periods >= 2 ms ("mic distance")
            float fh = std::max(1.0f, c.howlH * fbrHzCur_);
            const float floorHz = 300.0f * std::exp2(2.0f * (knob_[K_TONE].cur - 0.5f));   // TONE: darker / brighter howl
            while (fh < floorHz) fh *= 2.0f;
            fh = std::min(fh, 0.3f * fs);
            const float per = fs / fh;
            const float N = std::ceil(0.002f * fs / per);
            target[0] = clampf(N * per / det, 2.0f, maxD);
            target[1] = clampf(N * per * det, 2.0f, maxD);
            q.howlGb = fastTan(kPiF * fh * invFs_);
            q.howlKb = 1.0f / 8.0f;
            q.howlDb = 1.0f / (1.0f + q.howlGb * (q.howlKb + q.howlGb));
            // loop gain: swells as the sound decays (env from the resonator input)
            const float e = 1.0f - std::min(1.0f, fbrEnv_ / 0.25f);
            q.howlG = 0.85f + (c.howlGmax - 0.85f) * e * e;
            // safety: once every voice has been idle for RELEASE + 300 ms, fade the loop out
            const float relS = releaseSec(p, knob_[K_RELEASE].cur);
            const float gt = (idleSec_ > relS + 0.3f || (active == 0 && howlGate_ <= 0.0f)) ? 0.0f : 1.0f;
            howlGate_ += gt > howlGate_ ? std::min(gt - howlGate_, (float)adv * invFs_ / 0.02f)
                                        : std::max(gt - howlGate_, -(float)adv * invFs_ / 0.3f);
            q.howlG *= howlGate_;
            testHowlGain = q.howlG;
        }
        for (int ch = 0; ch < 2; ++ch) {
            if (fbrDelay_[ch] < 0) fbrDelay_[ch] = target[ch];
            fbrDelay_[ch] += (target[ch] - fbrDelay_[ch]) * coefFor(0.02f, adv, fs);
            q.fbrD[ch] = fbrDelay_[ch];
        }
    }

    // compressor gain for this chunk (from the detector so far)
    q.gStep = 0;
    if (p.comp > 0) {
        const float level = std::sqrt(compDet_);
        const float lvlDb = synth::gainToDb(level);
        const float ceil = 18.0f;
        const float compAmt = p.comp * driveCompScale(knob_[K_DRIVE].cur);
        float tgt = clampf(-8.0f - lvlDb, -20.0f, ceil) * compAmt;
        compQuietT_ = level < 0.001f ? compQuietT_ + (float)adv * invFs_ : 0.0f;
        const bool gated = compQuietT_ > 0.1f;
        if (gated) tgt = std::min(tgt, 0.0f);
        float relSec = clampf((float)(60.0 / bpm_ / 4.0), 0.04f, 0.4f);
        // 30 ms attack, but a big overshoot (a chug hitting the gain the gap pumped up) is caught in 3 ms
        const float tsec = tgt < compGainDb_ ? (gated ? 0.2f : (tgt < compGainDb_ - 6.0f ? 0.003f : 0.03f)) : relSec;
        compGainDb_ += (tgt - compGainDb_) * coefFor(tsec, adv, fs);
        q.gStep = (dbToGain(compGainDb_) - compGain_) * (1.0f / (float)kChunk);
        compDb.store(compGainDb_, std::memory_order_relaxed);
    }

    q.trim = dbToGain(p.trimDb) * c.dblMk;
    q.stepBeats = chopBeats(c.chopIdx) * ((p.mw.chopX2 && mw_ > 0.5f) ? 0.5f : 1.0f);
    q.gateOn = c.chopIdx > 0 && (!isStutterPatch(p) || p.chopOwn);
    q.hasAm = amLfo_ < 1.0f || amCur_ < 1.0f;
    q.amStep = (amLfo_ - amCur_) * (1.0f / (float)kChunk);
}

// voices that have run out (after a full chunk, or when an event cuts it)
void Engine::endChunk() {
    prevLen_ = chunkPos_;
    chunkPos_ = 0;
    for (int vi = 0; vi < kVoices + kTails; ++vi) {
        Voice& v = v_[vi];
        if (!v.active) continue;
        const bool tail = vi >= kVoices;
        if (!tail) alloc_.setVoiceLevel(vi, v.level);
        // the declick smoother runs out first; a stolen tail (3 ms kill) ends at -80 dB, so a chord
        // change that steals all 8 voices does not render 16 voices for long (CPU)
        if (!v.aenv.isActive() && v.env2 < (tail ? 1e-4f : 1e-6f)) {
            v.active = false; v.env1 = v.env2 = 0;
            if (!tail) alloc_.voiceFinished(vi);
        }
    }
}

// len samples of the current chunk
void Engine::renderPart(float* L, float* R, int len) {
    const Patch& p = *P_;
    const double beatPerSample = bpm_ / 60.0 * invFs_;
    if (chunkIdle_) {
        std::memset(L, 0, sizeof(float) * (size_t)len);
        std::memset(R, 0, sizeof(float) * (size_t)len);
        for (int i = 0; i < len; ++i) scopePush(0.0f);
        ppqChunk_ += (double)len * beatPerSample;
        return;
    }
    const Ctl& c = c_;
    const Chain& q = q_;
    const float fs = (float)fs_;
    const int active = active_;
    float bL[kChunk] = {}, bR[kChunk] = {}, sb[kChunk] = {};
    if (p.nz[0].type == NZ_HUM || p.nz[1].type == NZ_HUM) humChunk(len);
    for (Voice& v : v_) if (v.active) voiceAudio(v, len, bL, bR, sb);

    const float bl = clampf(blend_.cur, 0.0f, 1.0f);
    const bool useA = p.chainOn && (p.blend > 0 || p.velBlend > 0);
    const bool useB = p.chainOn && (p.blend < 1 || p.velBlend > 0);
    const float GB = c.driveB, mkA = c.mkA, mkB = c.mkB;
    const float gateStep = 1.0f / (0.0015f * fs);
    const float fbrMix = c.combMix;
    const float combFb = c.combFb, combIe = c.combIe;
    const bool crushPre = p.crushPre && c.crushWet > 0, crushPost = !p.crushPre && c.crushWet > 0;
    const int fm = fbrMask_;
    const bool punchOn = c.punch > 0;
    const float punchUp = kPunchDb * c.punch * (1.0f / 6.0206f), punchDn = -kPunchDuckDb * c.punch * (1.0f / 6.0206f);
    const float clickG = kClickGain * c.punch * std::sqrt(c.punch);
    const float dblW = std::min(1.0f, 10.0f * c.dbl);
    const float cabStep = 1.0f / (0.01f * fs);

    if (dblW > 0 && !dblSplit_) { for (auto& b : dblLow_) b.reset(); for (auto& a : dblHigh_) for (auto& b : a) b.reset(); }
    dblSplit_ = dblW > 0;

    for (int i = 0; i < len; ++i) {
        float x[2] = {bL[i], bR[i]};
        post_ += (postTarget_ - post_) * postCoef_;
        float howlOut[2] = {0, 0};
        float click = 0, clickB = 0;   // left and right hand of a double-tracked riff
        if (punchOn) {
            punchCur_ += (punchEnv_ - punchCur_) * punchAtk_;
            punchEnv_ *= punchDec_;
            if (clickEnv_ > 1e-4f) {   // pick click: a damped 1.8 kHz cycle and a little noise, into the lanes
                const float n = clickRng_.bipolar();
                clickHp_ = 0.7f * (clickHp_ + n - clickX1_); clickX1_ = n;
                click = clickG * clickEnv_ * (synth::fastSin2Pi(clickPh_) + 0.4f * clickHp_);
                clickPh_ += clickInc_; if (clickPh_ >= 1.0f) clickPh_ -= 1.0f;
                clickEnv_ *= clickDec_;
            }
            clickB = click;
            if (dblW > 0 && clickEnvB_ > 1e-4f) {
                float b = 0;
                if (clickWaitB_ > 0) --clickWaitB_;
                else {
                    b = clickG * clickEnvB_ * (synth::fastSin2Pi(clickPhB_) + 0.4f * clickRng_.bipolar());
                    clickPhB_ += 1.2f * clickInc_; if (clickPhB_ >= 1.0f) clickPhB_ -= 1.0f;
                    clickEnvB_ *= clickDec_;
                }
                clickB += (b - click) * dblW;
            }
        }
        if (p.chainOn) {
            float fbrIn = 0;
            float y2[2];
            for (int ch = 0; ch < 2; ++ch) {
                float s = preHp_[ch].process(x[ch] * c.inTrim + (ch ? clickB : click));
                s = hump_[ch].process(s);
                const float as = std::fabs(s);
                if (as > testShaperPeak) testShaperPeak = as;
                if (crushPre) s = crushStage(ch, s, 4.0f);
                if (c.addCrushWet > 0) s += (crush2Lp_[ch].lp(rot(crush2_[ch].process(s * 4.0f))) * 0.25f - s) * c.addCrushWet;
                float up[4];
                osUp_[ch].upsample(s, up);
                float yA = 0, yB = 0;
                if (useA) {
                    float a[4];
                    laneA(ch, up, a);
                    yA = dcA_[ch].process(osA_[ch].downsample(a)) * mkA;
                    if (crushPost) yA = crushStage(ch, yA, 3.0f);
                }
                if (useB) {
                    float b[4];
                    AdaaTanhR& fb = adB_[ch];
                    for (int k = 0; k < 4; ++k) b[k] = fb.process(GB * up[k] + 0.12f) - kTubeBias;
                    yB = warmB_[ch].lp(dcB_[ch].process(osB_[ch].downsample(b))) * mkB;   // tube lane rolls off gently
                    if (p.phOn) yB = phaser_[ch].process(yB, c.phA[ch], c.phFb);
                }
                float y = (yA * bl + yB * (1.0f - bl)) * c.driveMk;
                if (c.wahAmt > 0.001f) y = wah_[ch].process(y) * (1.0f - 0.45f * c.wahAmt);
                y2[ch] = y;
                if (ch == 0) { testStagePk[0] = std::max(testStagePk[0], (double)std::fabs(y)); testStageSq[0] += (double)y * y; }
                fbrIn = std::max(fbrIn, std::fabs(y * post_));
            }
            if (p.fbr != FBR_NONE) {
                fbrEnv_ += (fbrIn - fbrEnv_) * (fbrIn > fbrEnv_ ? envAtk_ : envRel_);
                auto readD = [&](int ch, float d) {   // Hermite read d samples back (d >= 2)
                    const std::vector<float>& B = fbrBuf_[ch];
                    const int ii = (int)d;
                    const float f = d - (float)ii;
                    const float xm1 = B[(size_t)((fbrW_ - ii + 1) & fm)], x0 = B[(size_t)((fbrW_ - ii) & fm)];
                    const float x1 = B[(size_t)((fbrW_ - ii - 1) & fm)], x2 = B[(size_t)((fbrW_ - ii - 2) & fm)];
                    const float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
                    return ((c3 * f + c2) * f + c1) * f + x0;
                };
                if (p.fbr == FBR_COMB) {
                    // insert comb; inverse-envelope feedback raises |fb| as the input decays
                    const float mag = std::min(0.97f, std::fabs(combFb) + combIe * (1.0f - std::min(1.0f, fbrEnv_ / 0.25f)));
                    const float fbe = combFb < 0 ? -mag : mag;
                    for (int ch = 0; ch < 2; ++ch) {
                        const float d = readD(ch, q.fbrD[ch]);
                        const float yc = y2[ch] + fbe * tanhR(fbrLp_[ch].lp(d));
                        fbrBuf_[ch][(size_t)(fbrW_ & fm)] = yc;
                        const float wet = yc * (1.0f - 0.5f * mag);
                        y2[ch] += (wet - y2[ch]) * fbrMix;
                    }
                } else {
                    // howl loop (parallel): u = 0.1 in + g tanh(BP(u[n-D])); fed from the post-VCA signal
                    for (int ch = 0; ch < 2; ++ch) {
                        const float d = readD(ch, q.fbrD[ch]);
                        float lp, bp, hp;
                        howlBp_[ch].tick(d, q.howlGb, q.howlKb, q.howlDb, SN_NONE, lp, bp, hp);
                        const float u = 0.1f * y2[ch] * post_ + q.howlG * tanhR(bp * q.howlKb);
                        fbrBuf_[ch][(size_t)(fbrW_ & fm)] = u;
                        howlOut[ch] = u * c.howlLevel * c.driveMk;   // (the DRIVE makeup covers the howl too, or DRIVE 0 was howl only)
                        testHowlPeak = std::max(testHowlPeak, std::fabs(u));
                    }
                }
                fbrW_ = (fbrW_ + 1) & fm;
                fbrDirty_ = true;
            }
            for (int ch = 0; ch < 2; ++ch) {
                float y = cabStage(ch, y2[ch]);
                y = postHp2_[ch].process(postHp_[ch].process(y));
                // the steep low cut turns the fuzz edges into spikes (+6 dB crest): a gentle power-amp
                // soft clip (ADAA tanh, 3x / 3) rounds them, so the output limiter stays a safety
                x[ch] = p.postHpf > 0 ? ampSat_[ch].process(3.0f * disp_[ch].process(y)) * (1.0f / 3.0f) : y;
                if (ch == 0) { testStagePk[1] = std::max(testStagePk[1], (double)std::fabs(x[0])); testStageSq[1] += (double)x[0] * x[0]; }
            }
            if (cabXf_ < 1.0f) cabXf_ = std::min(1.0f, cabXf_ + cabStep);
        } else {
            for (int ch = 0; ch < 2; ++ch) {
                if (c.addCrushWet > 0) x[ch] += (crush2Lp_[ch].lp(crush2_[ch].process(x[ch])) - x[ch]) * c.addCrushWet;
                if (c.wahAmt > 0.001f) x[ch] = wah_[ch].process(x[ch]) * (1.0f - 0.45f * c.wahAmt);
            }
        }
        // Comp, PRE position (detector = RMS of the louder channel, at the comp's input)
        compGain_ += q.gStep;
        if (p.comp > 0 && !p.compPost) {
            compDet_ += (std::max(x[0] * x[0], x[1] * x[1]) - compDet_) * detCoef_;
            x[0] *= compGain_; x[1] *= compGain_;
        }
        testStagePk[2] = std::max(testStagePk[2], (double)std::fabs(x[0])); testStageSq[2] += (double)x[0] * x[0]; ++testStageN;
        // post-chain VCA (velocity + release on saturated patches); the howl blooms past it
        // (POST-comp patches get it after the comp instead, so the comp cannot flatten the velocity)
        const float pv = p.compPost ? 1.0f : post_;
        x[0] = x[0] * pv + howlOut[0];
        x[1] = x[1] * pv + howlOut[1];
        if (punchOn) {
            const float g = fastExp2(punchUp * punchCur_ + punchDn);
            x[0] *= g; x[1] *= g;
        }
        // EQ: low cut, low-mid dip, air shelf, TONE tilt
        for (int ch = 0; ch < 2; ++ch) x[ch] = toneShelf_[ch].process(eqShelf_[ch].process(eqDip_[ch].process(eqHp_[ch].process(x[ch]))));
        if (q.hasAm) { amCur_ += q.amStep; x[0] *= amCur_; x[1] *= amCur_; }
        // clean mono sub (kept out of the echo / reverb sends), then the low shelf on the sum
        float snd[2] = {x[0], x[1]};
        const float s = 1.2f * tanhR(sb[i] * (1.0f / 1.2f));
        x[0] = lowShelf_[0].process(x[0] + s);
        x[1] = lowShelf_[1].process(x[1] + s);
        // chop gate (before the FX so the tails ring)
        const double pq = ppqChunk_ + (double)i * beatPerSample;
        float gt = 1.0f;
        if (q.gateOn) {
            const int step = (int)(gridStep(pq, (double)q.stepBeats) & 15);
            gt = (p.chopPattern >> step) & 1 ? 1.0f : 1.0f - p.chopDepth;
            if (i == 0) stepChop.store(step, std::memory_order_relaxed);
        }
        if (chopGate_ < gt) chopGate_ = std::min(gt, chopGate_ + gateStep);
        else if (chopGate_ > gt) chopGate_ = std::max(gt, chopGate_ - gateStep);
        x[0] *= chopGate_; x[1] *= chopGate_;
        snd[0] *= chopGate_; snd[1] *= chopGate_;
        // stutter (buffer repeat; after the gate, before the echo so the tails are not stuttered)
        if (isStutterPatch(p)) {
            stutter(x[0], x[1], pq, active > 0);
            snd[0] = x[0]; snd[1] = x[1];
        }
        // tape echo (send, with a saturating tape input). Each effect is gated by its input: it runs on
        // until its line has decayed, whatever SPACE does meanwhile.
        echoS_ += (c.echoSend - echoS_) * sendK_;
        springS_ += (c.springSend - springS_) * sendK_;
        plateS_ += (c.plateSend - plateS_) * sendK_;
        {
            float el = snd[0] * echoS_, er = snd[1] * echoS_;
            if (std::fabs(el) + std::fabs(er) > 1e-6f) echoHold_ = echoTail_;
            if (echoHold_ > 0) {
                --echoHold_;
                el = echoHp_[0].hp(echoLp_[0].lp(el));
                er = echoHp_[1].hp(echoLp_[1].lp(er));
                if (c.echoSat > 1.0f) {
                    const float g = c.echoSat, gi = 1.0f / std::sqrt(g);
                    el = tanhR(g * el) * gi; er = tanhR(g * er) * gi;
                }
                echo_.process(el, er);
                echoDirty_ = true;
                x[0] += el; x[1] += er; snd[0] += el; snd[1] += er;
            }
        }
        // spring + plate (sends)
        {
            const float in = 0.5f * (snd[0] + snd[1]) * springS_;
            if (std::fabs(in) > 1e-6f) springHold_ = springTail_;
            if (springHold_ > 0) {
                --springHold_;
                const float s0 = spring_[0].process(in) * 0.7f, s1 = spring_[1].process(in) * 0.7f;
                springDirty_ = true;
                x[0] += s0; x[1] += s1; snd[0] += s0; snd[1] += s1;
            }
        }
        {
            float pl = snd[0] * plateS_, pr = snd[1] * plateS_;
            if (std::fabs(pl) + std::fabs(pr) > 1e-6f) plateHold_ = plateTail_;
            if (plateHold_ > 0) {
                --plateHold_;
                pl = plateHp_[0].process(pl); pr = plateHp_[1].process(pr);
                plate_.process(pl, pr);
                plateDirty_ = true;
                x[0] += pl; x[1] += pr;
            }
        }
        // POST position: after echo + reverb, so the tails get lifted instead of fading
        if (p.comp > 0 && p.compPost) {
            compDet_ += (std::max(x[0] * x[0], x[1] * x[1]) - compDet_) * detCoef_;
            x[0] *= compGain_; x[1] *= compGain_;
        }
        if (p.compPost) { x[0] *= post_; x[1] *= post_; }
        // keep the low end mono: high-pass the side channel at 150 Hz
        const float mid = 0.5f * (x[0] + x[1]);
        const float sd = 0.5f * (x[0] - x[1]);
        const float side = sideHp2_.process(sideHp_.process(sd));
        float md = mid, sw = side;
        if (dblW > 0) {
            // DOUBLE: two takes would partly cancel each other in the bass, so the low end is the first take
            // alone. (Butterworth, 3rd order: low + high is an allpass, and for two different signals the
            // powers add up to one, so both sides stay equally loud through the crossover.)
            const float lo = dblLow_[1].process(dblLow_[0].process(x[0]));
            const float h0 = dblHigh_[0][1].process(dblHigh_[0][0].process(x[0])), h1 = dblHigh_[1][1].process(dblHigh_[1][0].process(x[1]));
            md += (lo + 0.5f * (h0 + h1) - md) * dblW;
            sw += (0.5f * (h0 - h1) * c.dblSide - sw) * dblW;
        }
        x[0] = md + sw; x[1] = md - sw;
        // quiet = nothing left before the volume knob (so VOLUME 0 cannot freeze a tail)
        if (active == 0 && fade_ == Fade::None && std::max(std::fabs(x[0]), std::fabs(x[1])) * q.trim < 1e-6f) ++quietCount_;
        else quietCount_ = 0;
        // output
        volume_.cur += (volume_.target - volume_.cur) * volume_.coef;
        if (fade_ != Fade::None) {
            if (fade_ == Fade::Out) fadeGain_ = std::max(0.0f, fadeGain_ - fadeStep_);
            else { fadeGain_ = std::min(1.0f, fadeGain_ + fadeStep_); if (fadeGain_ >= 1.0f) fade_ = Fade::None; }
        }
        testStagePk[3] = std::max(testStagePk[3], (double)std::fabs(x[0])); testStageSq[3] += (double)x[0] * x[0];
        const float og = q.trim * volume_.cur * fadeGain_;
        tapHowl_ = std::max(tapHowl_, std::fabs(howlOut[0] * og));
        float l = dcOut_[0].process(x[0]) * og;
        float r = dcOut_[1].process(x[1]) * og;
        // peak limiter at -2 dBFS (0.1 ms attack, 80 ms release, no look-ahead): the gain holds
        // after a peak instead of clipping every cycle; the soft clip below only rounds the
        // first fraction of a millisecond of a transient
        const float pkIn = std::max(std::fabs(l), std::fabs(r));
        limEnv_ = synth::flushDenorm(limEnv_ + (pkIn - limEnv_) * (pkIn > limEnv_ ? limAtk_ : limRel_));
        // the part of a transient that would reach the soft-clip knee (0.85) is caught at once
        // (a fuzzed chug onset is a one-sample step) and then held by the normal release
        limEnv_ = std::max(limEnv_, pkIn * (0.794f / 0.85f));
        if (limEnv_ > 0.794f) {
            const float lg = 0.794f / limEnv_; l *= lg; r *= lg;
            const float gr = -synth::gainToDb(lg);
            testLimGrSum += gr; testLimGrMax = std::max(testLimGrMax, gr);
            tapLim_ = std::max(tapLim_, gr);
        }
        ++testLimN;
        l = safetyClip(l);
        r = safetyClip(r);
        if (!std::isfinite(l) || !std::isfinite(r)) { l = r = 0; nanFlag_ = true; }
        L[i] = l; R[i] = r;
        scopePush(0.5f * (l + r));
    }
    chopGate.store(chopGate_, std::memory_order_relaxed);
    ppqChunk_ += (double)len * beatPerSample;

    // idle: all voices done and 0.3 s below -120 dB (with an echo, long enough for its next repeat)
    if (quietCount_ > (int)(0.3 * fs_) && (echoHold_ <= 0 || quietCount_ > (int)((1.1 * (double)std::min(2.0f, echoSec_) + 0.05) * fs_)))
        idle_ = true;
}

inline void Engine::scopePush(float y) {
    scopeAcc_ += y;
    if (++scopeN_ < scopeDiv_) return;
    scope[scopeW_].store(scopeAcc_ / (float)scopeDiv_, std::memory_order_relaxed);
    scopeAcc_ = 0; scopeN_ = 0;
    scopeW_ = (scopeW_ + 1) & (kScope - 1);
}

void Engine::retriggerHeld(const int* notes, const float* vels, int n) {
    for (int i = 0; i < n; ++i) applyVoiceEvents(alloc_.noteOn(notes[i], vels[i], evBuf_));
}

// ------------------------------------------------------------------ block
void Engine::process(float* L, float* R, int n, const MidiEvent* ev, int numEv, const Transport& tr, const float* macros) {
    // transport (a broken host may send NaN or infinity)
    if (tr.valid && std::isfinite(tr.bpm) && tr.bpm > 1.0) bpm_ = std::min(tr.bpm, 999.0);
    playing_ = tr.valid && tr.playing && std::isfinite(tr.ppq) && std::fabs(tr.ppq) < 1e9;
    if (playing_) ppq_ = tr.ppq;
    ppqChunk_ = ppq_;

    takeKnobs(macros);
    const int want = patchForParam(macros[K_PATCH]);
    if (patchIdx_ < numPatches() && want != patchIdx_ && pendingPatch_ != want) {
        pendingPatch_ = want;
        fade_ = Fade::Out;
        fadeStep_ = 1.0f / (0.008f * (float)fs_);
        idle_ = false;
        if (chunkIdle_) cutChunk();
    }

    int pos = 0, e = 0;
    while (pos < n) {
        while (e < numEv && ev[e].offset <= pos) { evPos_ = pos; cutChunk(); handleEvent(ev[e++]); }
        int end = n;
        if (e < numEv && ev[e].offset < end) end = std::max(pos + 1, (int)ev[e].offset);
        if (chunkPos_ == 0) beginChunk();
        int len = std::min(kChunk - chunkPos_, end - pos);
        // a pending switch happens exactly when the fade-out reaches zero
        if (fade_ == Fade::Out && fadeGain_ > 0.0f) {
            const int toZero = (int)std::ceil(fadeGain_ / fadeStep_);
            if (toZero > 0) len = std::min(len, toZero);
        }
        renderPart(L + pos, R + pos, len);
        pos += len;
        chunkPos_ += len;
        if (chunkPos_ >= kChunk) endChunk();
        if (fade_ == Fade::Out && fadeGain_ <= 0.0f) {
            cutChunk();
            evPos_ = pos;
            if (pendingPanic_) {
                killAllVoices();
                clearFx();
                pendingPanic_ = false;
                if (pendingPatch_ >= 0) { applyPatch(pendingPatch_); pendingPatch_ = -1; }
            } else if (pendingPatch_ >= 0) {
                // remember held keys, switch, replay them in the new patch
                int notes[kVoices + 16]; float vels[kVoices + 16]; int nh = 0;
                int sus[kVoices]; float susV[kVoices]; int ns = 0;   // held only by the pedal
                if (alloc_.mode() != synth::VoiceAllocator<kVoices>::Mode::Poly) {
                    for (int i = 0; i < alloc_.heldNotes() && nh < 16; ++i) { notes[nh] = alloc_.stackNote(i); vels[nh] = lastVel_; ++nh; }
                } else {
                    for (int vi = 0; vi < kVoices; ++vi) {
                        const auto& s = alloc_.voice(vi);
                        if (s.active && s.gate && !s.sustained && s.note >= 0) { notes[nh] = s.note; vels[nh] = s.velocity; ++nh; }
                        else if (s.active && s.sustained && s.note >= 0 && pedal_) { sus[ns] = s.note; susV[ns] = s.velocity; ++ns; }
                    }
                }
                const bool ped = pedal_;
                killAllVoices();
                applyPatch(pendingPatch_);
                clearFx();
                pendingPatch_ = -1;
                if (ped) alloc_.sustainPedal(true, evBuf_);
                retriggerHeld(notes, vels, nh);
                // pedal-held notes: start them and let go of the key again, so the pedal keeps them
                for (int i = 0; i < ns; ++i) {
                    applyVoiceEvents(alloc_.noteOn(sus[i], susV[i], evBuf_));
                    applyVoiceEvents(alloc_.noteOff(sus[i], evBuf_));
                }
            }
            fade_ = Fade::In;
            fadeStep_ = 1.0f / (0.008f * (float)fs_);
        }
    }
    while (e < numEv) { evPos_ = n; cutChunk(); handleEvent(ev[e++]); }
    if (nanFlag_) {   // something blew up: silence and clear all state
        nanFlag_ = false;
        echoDirty_ = springDirty_ = plateDirty_ = fbrDirty_ = true;
        for (auto& v : v_) {
            v.aenv.reset(); v.fenv.reset(); v.active = false;
            for (int c = 0; c < 2; ++c) { v.fl[c].reset(); v.fl2[c].reset(); v.fmA[c].reset(); v.fmB[c].reset(); v.fmC[c].reset(); v.fmLp[c].reset(); v.pre[c].reset(); v.nzF[c].reset(); }
        }
        alloc_.reset();
        clearFx();
        chunkPos_ = 0; prevLen_ = kChunk;
    }
    if (!playing_) ppq_ += (double)n * bpm_ / 60.0 / fs_;
    scopePos.store(scopeW_, std::memory_order_release);
    float pk = 0;
    for (int i = 0; i < n; ++i) pk = std::max(pk, std::fabs(L[i]));
    outPeak.store(pk, std::memory_order_relaxed);
    howlPeak.store(tapHowl_, std::memory_order_relaxed);
    limitDb.store(tapLim_, std::memory_order_relaxed);
    wheel.store(mw_, std::memory_order_relaxed);
    const float fall = std::exp(-(float)n * invFs_ / 0.05f);   // the editor looks 30 times a second
    tapHowl_ *= fall; tapLim_ *= fall;
}

} // namespace hf
