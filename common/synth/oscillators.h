#pragma once
// synth/oscillators.h - band-limited oscillators for the synth library.
//
//  BlepBuffer  : table-based BLEP/BLAMP corrector (Kaiser-windowed sinc, 16 taps, 64x table
//                oversampling). Oscillators write their naive sample and register every value
//                step (BLEP) or slope change (BLAMP) at its exact sub-sample time; the buffer
//                outputs the corrected signal kBlepLatency samples later. This is the classic
//                "BLEP with lookahead" approach: unlike 2-point polyBLEP it reaches >60 dB alias
//                rejection with a flat passband up to ~18 kHz, and because corrections are
//                registered after the fact it handles hard sync, PWM and FM as well.
//  BlepOsc     : sine / triangle / saw / square / pulse (PWM) with hard sync (slave+master).
//  Supersaw    : 7 detuned saws sharing one BlepBuffer, detune/mix curves after Adam Szabo,
//                "How to Emulate the Super Saw" (2010).
//  PdOsc       : phase-distortion oscillator (8 shapes incl. 3 resonance windows) built so the
//                output is C1-continuous wherever possible and the fast segments never get
//                shorter than ~2 samples, computed at 2x and decimated with a half-band IIR.
//  FmOp / Fm4  : sine operator with phase modulation and DX-style averaged self-feedback, and a
//                4-operator voice with 8 algorithms.
//  WavetableBank / WavetableOsc : mipmapped (1 table per octave), built from partials with the
//                FFT at prepare time, frame morphing.
//                4-point Hermite reads on low notes.
//  Noise, AnalogDrift : white/pink noise; slow random per-voice pitch drift in cents.
//
// Latency: BlepOsc, Supersaw use a BlepBuffer and are delayed by kBlepLatency (8) samples.
// PdOsc, FmOp, Fm4, WavetableOsc, Noise have no latency. Within one voice that only matters if
// you sync/FM between the two families (then delay the other path or use the same family).
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "synth/util.h"
#include "synth/saturation.h"   // Halfband2x (PdOsc runs at 2x)
#include "dsp/fft.h"

namespace synth {

// ======================================================================== sine lookup table
struct SineTable {
    static constexpr int kSize = 4096;
    float t[kSize + 1];
    SineTable() {
        for (int i = 0; i <= kSize; ++i) t[i] = (float)std::sin(2.0 * 3.14159265358979323846 * i / kSize);
    }
};
inline const SineTable& sineTable() { static const SineTable s; return s; }

// sin(2*pi*phase), phase in cycles (any value). ~-130 dB error (linear interpolation, 4096 pts).
// NaN / huge phases return 0 instead of reading outside the table.
inline float sinLut(const SineTable& st, float phase) {
    if (!(std::fabs(phase) < 1e9f)) return 0.0f;
    phase -= (float)(int)phase;
    if (phase < 0) phase += 1.0f;
    const float x = phase * (float)SineTable::kSize;
    const int i = (int)x;
    if (i >= SineTable::kSize) return 0.0f;      // a tiny negative phase rounded up to 1.0
    const float f = x - (float)i;
    return st.t[i] + (st.t[i + 1] - st.t[i]) * f;
}
inline float cosLut(const SineTable& st, float phase) { return sinLut(st, phase + 0.25f); }

// ======================================================================== BLEP tables
constexpr int kBlepZ = 8;              // zero crossings each side = latency in samples
constexpr int kBlepLatency = kBlepZ;
constexpr int kBlepTaps = 2 * kBlepZ;  // 16
constexpr int kBlepOS = 64;            // table resolution (fractional positions per sample)

struct BlepTables {
    // step[p][j] = residual at x = j - Z + p/OS (x = time from the discontinuity to the sample)
    float step[kBlepOS + 1][kBlepTaps];
    float ramp[kBlepOS + 1][kBlepTaps];

    BlepTables() {
        // Kaiser-windowed sinc lowpass, cutoff fc (relative to fs). Integrated once -> band-limited
        // step, twice -> band-limited ramp. Residual = band-limited minus naive.
        const double fc = 0.47, beta = 8.0, pi = 3.14159265358979323846;
        const int sub = 32;                                  // integration sub-steps per table point
        const int total = kBlepTaps * kBlepOS * sub;         // points over [-Z, Z]
        const double h = 1.0 / (kBlepOS * sub);              // step in samples
        auto bessel0 = [](double x) {
            double s = 1, t = 1;
            for (int k = 1; k < 50; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; if (t < 1e-20 * s) break; }
            return s;
        };
        const double i0b = bessel0(beta);
        auto kernel = [&](double t) {
            const double u = t / kBlepZ;
            if (u <= -1.0 || u >= 1.0) return 0.0;
            const double w = bessel0(beta * std::sqrt(1.0 - u * u)) / i0b;
            const double a = 2.0 * pi * fc * t;
            const double s = std::fabs(a) < 1e-12 ? 1.0 : std::sin(a) / a;
            return 2.0 * fc * s * w;
        };
        // first pass: normalisation of the kernel area
        double area = 0;
        for (int n = 0; n < total; ++n) {
            const double t0 = -kBlepZ + n * h;
            area += 0.5 * (kernel(t0) + kernel(t0 + h)) * h;
        }
        // second pass: S(t) = integral of the kernel (band-limited step), R(t) = integral of S
        // (band-limited ramp). Residuals: S - u(t), R - max(t, 0). Both are continuous to
        // integrate; the naive jump is only subtracted at the table points.
        std::vector<double> stepRes((size_t)kBlepTaps * kBlepOS + 1), rampRes((size_t)kBlepTaps * kBlepOS + 1);
        double S = 0, R = 0;
        stepRes[0] = 0; rampRes[0] = 0;
        for (int n = 0; n < total; ++n) {
            const double t0 = -kBlepZ + n * h, t1 = t0 + h;
            const double Sprev = S;
            S += 0.5 * (kernel(t0) + kernel(t1)) * h / area;
            R += 0.5 * (Sprev + S) * h;
            if ((n + 1) % sub == 0) {
                const int idx = (n + 1) / sub;
                const double t = -kBlepZ + (double)idx / kBlepOS;
                stepRes[idx] = S - (t >= -1e-12 ? 1.0 : 0.0);
                rampRes[idx] = R - (t > 0 ? t : 0.0);
            }
        }
        // remove the tiny numeric drift so both residuals end exactly at zero
        const int last = kBlepTaps * kBlepOS;
        const double driftR = rampRes[last];
        for (int i = 0; i <= last; ++i) rampRes[i] -= driftR * (double)i / last;
        stepRes[last] = 0;
        for (int p = 0; p <= kBlepOS; ++p)
            for (int j = 0; j < kBlepTaps; ++j) {
                const int idx = j * kBlepOS + p;        // x = j - Z + p/OS  ->  (x + Z) * OS
                double sv = idx <= last ? stepRes[idx] : 0.0;
                // row j = Z-1 ends at x -> 0 from the LEFT: use the pre-step limit there, or the
                // linear interpolation would cut across the naive jump (-57 dB alias floor)
                if (j == kBlepZ - 1 && p == kBlepOS) sv += 1.0;
                step[p][j] = (float)sv;
                ramp[p][j] = (float)(idx <= last ? rampRes[idx] : 0.0);
            }
    }
};
inline const BlepTables& blepTables() { static const BlepTables t; return t; }

// Ring buffer that applies BLEP/BLAMP corrections with kBlepLatency samples of lookahead.
// Per sample: register discontinuities of the interval (previous sample, current sample],
// then call process(naiveCurrentSample).
class BlepBuffer {
public:
    BlepBuffer() : tab_(&blepTables()) { clear(); }
    void clear() { std::memset(ring_, 0, sizeof(ring_)); pos_ = 0; }

    // Value step of height h that happened tau samples before the current sample (0 <= tau < 1).
    inline void addStep(float tau, float h) {
        const float* a; const float* b; float f;
        locate(tau, tab_->step, a, b, f);
        int idx = pos_ - kBlepZ;
        for (int j = 0; j < kBlepTaps; ++j, ++idx) ring_[idx & kMask] += h * (a[j] + (b[j] - a[j]) * f);
    }
    // Slope change of d (units per SAMPLE) that happened tau samples before the current sample.
    inline void addRamp(float tau, float d) {
        const float* a; const float* b; float f;
        locate(tau, tab_->ramp, a, b, f);
        int idx = pos_ - kBlepZ;
        for (int j = 0; j < kBlepTaps; ++j, ++idx) ring_[idx & kMask] += d * (a[j] + (b[j] - a[j]) * f);
    }
    // Adds the naive sample, returns the corrected sample from kBlepLatency samples ago.
    inline float process(float naive) {
        ring_[pos_] += naive;
        const int o = (pos_ + kBlepZ) & kMask;   // == pos - Z
        const float out = ring_[o];
        ring_[o] = 0.0f;
        pos_ = (pos_ + 1) & kMask;
        return out;
    }

private:
    static constexpr int kMask = kBlepTaps - 1;  // ring of 2Z = 16
    const BlepTables* tab_;
    float ring_[kBlepTaps];
    int pos_ = 0;

    static inline void locate(float tau, const float (*tab)[kBlepTaps], const float*& a, const float*& b, float& f) {
        float x = tau * (float)kBlepOS;
        if (x < 0) x = 0;
        int p = (int)x;
        if (p >= kBlepOS) { p = kBlepOS - 1; x = (float)kBlepOS; }
        f = x - (float)p;
        a = tab[p]; b = tab[p + 1];
    }
};

// ======================================================================== BlepOsc
enum class Wave { Sine, Triangle, Saw, Square, Pulse };

class BlepOsc {
public:
    BlepOsc() : st_(&sineTable()) {}
    void setWave(Wave w) { wave_ = w; }
    Wave wave() const { return wave_; }
    // pulse width 0..1 (0.5 = square); clamped to [0.02, 0.98]. Used by Wave::Pulse. May change every
    // sample: the comparator edge is found with the width moving linearly over the sample.
    void setPulseWidth(float pw) { pw_ = clampf(pw, 0.02f, 0.98f); }
    void setPhase(float p) { phase_ = p - std::floor(p); }
    float phase() const { return phase_; }
    // reset phase and clear the correction buffer (only for a silent voice)
    void reset(float phase = 0.0f) { setPhase(phase); buf_.clear(); wrapTau_ = -1; wPrev_ = pulseW(); }

    // Free-running. dt = freq / fs (clamped to 0.45). Output delayed by kBlepLatency.
    inline float process(float dt) { return processSync(dt, -1.0f); }

    // Hard-sync slave: syncTau >= 0 means the master wrapped syncTau samples before this sample
    // (pass master.wrapTau() of the same sample). syncTau < 0 = no reset.
    inline float processSync(float dt, float syncTau) {
        dt = clampf(dt, 0.0f, 0.45f);
        wrapTau_ = -1.0f;
        float a = phase_;
        const float w0 = wPrev_, w1 = pulseW();
        wPrev_ = w1;
        if (syncTau >= 0.0f && dt > 0.0f) {
            // advance to the reset instant
            const float pr = a + dt * (1.0f - syncTau);
            const float wr = w1 + (w0 - w1) * syncTau;
            crossings(a, pr, dt, syncTau, w0, wr);
            const float prw = pr - std::floor(pr);
            const float vm = naive(prw, wr), vp = naive(0.0f, wr);
            buf_.addStep(syncTau, vp - vm);
            const float sm = slope(prw), sp = slope(0.0f);
            if (sm != sp) buf_.addRamp(syncTau, (sp - sm) * dt);
            a = 0.0f;
            const float b = dt * syncTau;
            crossings(a, b, dt, 0.0f, wr, w1);
            phase_ = b;
        } else {
            const float b = a + dt;
            crossings(a, b, dt, 0.0f, w0, w1);
            if (b >= 1.0f) { wrapTau_ = (b - 1.0f) / (dt > 0 ? dt : 1.0f); phase_ = b - 1.0f; }
            else phase_ = b;
        }
        return buf_.process(naive(phase_, w1) - dcOffset());
    }
    // after process(): tau of a natural wrap in this sample (>=0), or -1. Feed to a sync slave.
    float wrapTau() const { return wrapTau_; }

private:
    const SineTable* st_;
    BlepBuffer buf_;
    Wave wave_ = Wave::Saw;
    float phase_ = 0, pw_ = 0.5f, wrapTau_ = -1, wPrev_ = 0.5f;   // wPrev_: width at the previous sample

    float pulseW() const { return wave_ == Wave::Square ? 0.5f : pw_; }
    float dcOffset() const { return (wave_ == Wave::Pulse) ? (2.0f * pw_ - 1.0f) : 0.0f; }
    inline float naive(float p, float w) const {
        switch (wave_) {
        case Wave::Sine: return sinLut(*st_, p);
        case Wave::Triangle: return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
        case Wave::Saw: return 2.0f * p - 1.0f;
        default: return p < w ? 1.0f : -1.0f;
        }
    }
    // derivative per cycle (used for sync BLAMP)
    inline float slope(float p) const {
        switch (wave_) {
        case Wave::Sine: return kTwoPi * cosLut(*st_, p);
        case Wave::Triangle: return p < 0.5f ? 4.0f : -4.0f;
        case Wave::Saw: return 2.0f;
        default: return 0.0f;
        }
    }
    // register natural discontinuities with phase in (a, b]; tauEnd = tau of position b.
    // w0, w1 = pulse width at a and at b
    inline void crossings(float a, float b, float dt, float tauEnd, float w0, float w1) {
        if (dt <= 0.0f || b <= a) return;
        const float inv = 1.0f / dt;
        switch (wave_) {
        case Wave::Sine: break;
        case Wave::Saw:
            if (a < 1.0f && b >= 1.0f) buf_.addStep(tauEnd + (b - 1.0f) * inv, -2.0f);
            break;
        case Wave::Triangle: {
            const float d = 8.0f * dt;
            if (a < 0.5f && b >= 0.5f) buf_.addRamp(tauEnd + (b - 0.5f) * inv, -d);
            if (a < 1.0f && b >= 1.0f) buf_.addRamp(tauEnd + (b - 1.0f) * inv, d);
            if (a < 1.5f && b >= 1.5f) buf_.addRamp(tauEnd + (b - 1.5f) * inv, -d);
            break;
        }
        default: {
            // the edge sits where phase - width crosses zero. For a constant width that is the plain
            // phase crossing; when the width moves, it can also be crossed backwards (the width
            // overtakes the phase), which needs a rising step.
            const float span = (b - a) * inv;            // segment length in samples
            const float ga = a - w0, gb = b - w1;
            if (ga < 0.0f && gb >= 0.0f) buf_.addStep(tauEnd + span * gb / (gb - ga), -2.0f);
            else if (ga >= 0.0f && gb < 0.0f) buf_.addStep(tauEnd + span * gb / (gb - ga), 2.0f);
            if (a < 1.0f && b >= 1.0f) {
                buf_.addStep(tauEnd + (b - 1.0f) * inv, 2.0f);
                const float gb1 = (b - 1.0f) - w1;       // and past the next falling edge already?
                if (gb1 >= 0.0f) buf_.addStep(tauEnd + span * gb1 / (gb1 - (a - 1.0f - w0)), -2.0f);
            }
            break;
        }
        }
    }
};

// ======================================================================== Supersaw
// 7 saws, detune spread and centre/side mix after the JP-8000 measurements in Szabo (2010).
class Supersaw {
public:
    static constexpr int kVoices = 7;
    // random start phases (the original is free-running: every note starts differently)
    void reset(Rng& rng) {
        for (int i = 0; i < kVoices; ++i) ph_[i] = rng.uniform();
        buf_.clear();
    }
    void setDetune(float x) { detune_ = detuneCurve(clampf(x, 0.0f, 1.0f)); }  // 0..1 knob
    void setMix(float x) {                                                       // 0..1 knob
        x = clampf(x, 0.0f, 1.0f);
        centre_ = -0.55366f * x + 0.99785f;
        side_ = -0.73764f * x * x + 1.2841f * x + 0.044372f;
        const float p = std::sqrt(centre_ * centre_ + 6.0f * side_ * side_);
        norm_ = 1.0f / p;   // keeps RMS close to one saw for any mix
    }
    inline float process(float dt) {
        float naiveSum = 0;
        for (int i = 0; i < kVoices; ++i) {
            const float g = (i == 3 ? centre_ : side_) * norm_;
            const float d = clampf(dt * (1.0f + kOffsets[i] * detune_), 0.0f, 0.45f);
            float p = ph_[i] + d;
            if (p >= 1.0f) {
                p -= 1.0f;
                buf_.addStep(p / (d > 0 ? d : 1.0f), -2.0f * g);
            }
            ph_[i] = p;
            naiveSum += g * (2.0f * p - 1.0f);
        }
        return buf_.process(naiveSum);
    }
    // Szabo's 11th-order fit of the JP-8000 detune knob -> spread (0..~1)
    static float detuneCurve(float x) {
        const double c[12] = {0.0030115596, 0.6717417634, -24.1878824391, 404.2703938388, -3425.0836591318,
                              17019.9518580080, -53046.9642751875, 106649.6679158292, -138150.6761080548,
                              111363.4808729368, -50818.8652045924, 10028.7312891634};
        double y = 0, xp = 1;
        for (int i = 0; i < 12; ++i) { y += c[i] * xp; xp *= x; }
        return (float)y;
    }

private:
    static constexpr float kOffsets[kVoices] = {-0.11002313f, -0.06288439f, -0.01952356f, 0.0f,
                                                0.01991221f, 0.06216538f, 0.10745242f};
    BlepBuffer buf_;
    float ph_[kVoices] = {0.1f, 0.5f, 0.3f, 0.0f, 0.7f, 0.2f, 0.9f};
    float detune_ = 0.2f, centre_ = 0.7f, side_ = 0.4f, norm_ = 1.0f;
};

// ======================================================================== PdOsc
// Phase distortion: out = cos(2*pi*phi'), where phi' is a distorted phase. amount 0 = pure
// (co)sine, 1 = full shape. Shapes after the classic PD synths: saw, square, pulse, double sine,
// saw-pulse and three "resonance" waves (a cosine at 1..16x the pitch inside a saw, triangle or
// trapezoid window). Optional second shape: alternates every cycle (the classic "1+2" combos).
// Anti-aliasing: the knees of saw/square/pulse sit at cosine extrema so the waveform is
// C1-continuous, the fast segments are never shorter than ~2 samples at the internal 2x rate
// (widened with pitch), the resonance carrier is limited to 0.45 fs, and the oscillator runs
// at 2x with an 8-coefficient half-band decimator (content 24..72 kHz never folds back).
// Group delay ~2 samples (IIR); no BlepBuffer.
// Alternating a resonance shape with another one keeps every cycle starting and ending at +1 (no
// step at the cycle boundary); that leaves a little DC, so follow it with a DcBlocker.
class PdOsc {
public:
    enum Shape { Saw, Square, Pulse, DoubleSine, SawPulse, Reso1, Reso2, Reso3, NumShapes };
    PdOsc() : st_(&sineTable()) {}
    void setShape(Shape s) { a_ = b_ = s; }
    void setShapes(Shape first, Shape second) { a_ = first; b_ = second; }
    void reset(float phase = 0.0f) { phase_ = phase; odd_ = false; hb_.reset(); }
    float phase() const { return phase_; }

    // dt = f/fs, amount 0..1 (the "DCW" amount, usually driven by an envelope)
    inline float process(float dt, float amount) {
        const float h = 0.5f * clampf(dt, 0.0f, 0.45f);   // increment at the internal 2x rate
        amount = clampf(amount, 0.0f, 1.0f);
        const float y0 = shape(odd_ ? b_ : a_, phase_, h, amount);
        step(h);
        const float y1 = shape(odd_ ? b_ : a_, phase_, h, amount);
        step(h);
        return hb_.down(y0, y1);
    }

private:
    const SineTable* st_;
    Halfband2x<8> hb_{0.0406};
    float phase_ = 0;
    inline void step(float h) {
        phase_ += h;
        if (phase_ >= 1.0f) { phase_ -= 1.0f; if (a_ != b_) odd_ = !odd_; }
    }
    Shape a_ = Saw, b_ = Saw;
    bool odd_ = false;

    inline float c(float ph) const { return cosLut(*st_, ph); }
    inline float shape(Shape s, float p, float dt, float d) const {
        const float minW = clampf(2.0f * dt, 0.004f, 0.5f);   // shortest fast segment (phase units)
        switch (s) {
        case Saw: {
            const float k = lerpf(0.5f, minW, d);
            const float q = p < k ? 0.5f * p / k : 0.5f + 0.5f * (p - k) / (1.0f - k);
            return c(q);
        }
        case Square: {
            const float w = lerpf(0.5f, minW, d);                      // transition width
            const float h = p < 0.5f ? p : p - 0.5f;
            const float q = 0.5f * (h < w ? h / w : 1.0f) + (p < 0.5f ? 0.0f : 0.5f);
            return c(q);
        }
        case Pulse: {
            const float w = lerpf(1.0f, 3.0f * minW, d);   // a full cosine cycle lives in w
            return c(p < w ? p / w : 1.0f);
        }
        case DoubleSine: {
            // at most 75 % so it never collapses into a plain octave-up sine
            const float e = 0.75f * d;
            const float q = p < 0.5f ? lerpf(p, 2.0f * p, e) : lerpf(p, 2.0f * p - 1.0f, e);
            return c(q);
        }
        case SawPulse: {
            float t;
            if (p < 0.5f) {
                const float pp = 2.0f * p, k = minW * 2.0f;
                t = pp < k ? 0.5f * pp / k : 0.5f + 0.5f * (pp - k) / (1.0f - k);
            } else t = 1.0f;
            return c(lerpf(p, t, d));
        }
        default: {   // resonance: dips from +1 of a windowed cosine at r x pitch
            float r = 1.0f + 15.0f * d;
            const float rmax = dt > 0 ? 0.225f / dt : 16.0f;   // dt is the 2x-rate increment
            if (r > rmax) r = rmax < 1.0f ? 1.0f : rmax;
            float w, meanW;
            if (s == Reso1) { w = 1.0f - p; meanW = 0.5f; }
            else if (s == Reso2) { w = p < 0.5f ? 2.0f * p : 2.0f - 2.0f * p; meanW = 0.5f; }
            else { w = p < 0.5f ? 1.0f : 2.0f - 2.0f * p; meanW = 0.75f; }
            const float y = 1.0f - w * (1.0f - c(r * p));
            if (a_ != b_) return y;
            return (y - (1.0f - meanW)) * (1.0f / (0.5f + meanW));
        }
        }
    }
};

// ======================================================================== FM
// Sine operator, phase modulation. pm and feedback in CYCLES (1.0 = 2*pi rad).
// Feedback uses the average of the last two outputs (DX7 trick) which stops the self-modulated
// operator from chattering; feedback ~0.15-0.3 turns the sine into a saw-ish wave.
struct FmOp {
    float phase = 0, y1 = 0, y2 = 0;
    void reset(float p = 0) { phase = p; y1 = y2 = 0; }
    inline float process(const SineTable& st, float dt, float pm, float feedback = 0.0f) {
        const float fb = feedback != 0.0f ? 0.5f * (y1 + y2) * feedback : 0.0f;
        const float y = sinLut(st, phase + pm + fb);
        y2 = y1; y1 = y;
        phase += dt;
        phase -= (float)(int)phase;
        return y;
    }
};

// 4-operator FM voice. Operators 0..3; op 3 has self-feedback.
// Algorithms ("a->b" = a modulates b; carriers summed and normalised):
//  0: 3->2->1->0                1: (2+3)->1->0            2: 3->2->0, 1->0
//  3: 3->2, 1->0 (2 stacks)     4: 3->(0,1,2) (1 mod, 3 carriers)
//  5: 3->2->1, 0 (stack + sine) 6: 1->0, 2, 3 (one pair + 2 sines)   7: all carriers (organ)
class Fm4 {
public:
    static constexpr int kAlgorithms = 8;
    Fm4() : st_(&sineTable()) {}
    void reset() { for (auto& o : op_) o.reset(); }
    void setAlgorithm(int a) { alg_ = a < 0 ? 0 : (a >= kAlgorithms ? kAlgorithms - 1 : a); }
    void setRatio(int i, float r) { ratio_[i] = r; }        // frequency ratio to the note
    void setDetuneHz(int i, float hz) { detuneHz_[i] = hz; } // fixed offset (beating)
    void setFeedback(float fbCycles) { fb_ = fbCycles; }
    void setSampleRate(float fs) { invFs_ = 1.0f / fs; }
    static bool isCarrier(int alg, int i) {
        static const bool tab[kAlgorithms][4] = {
            {1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 1, 0},
            {1, 1, 1, 0}, {1, 0, 0, 0}, {1, 0, 1, 1}, {1, 1, 1, 1}};
        return tab[alg][i];
    }
    // An operator above 0.4 fs fades out and is silent from 0.5 fs, where it could only alias.
    // level[i]: carriers -> output gain (0..1), modulators -> modulation index in cycles
    // (0..~2). The engine multiplies per-operator envelopes in before calling.
    inline float process(float dt, const float lev[4]) {
        const SineTable& s = *st_;
        float d[4], level[4];
        for (int i = 0; i < 4; ++i) {
            d[i] = dt * ratio_[i] + detuneHz_[i] * invFs_;
            level[i] = lev[i] * clampf(5.0f - 10.0f * d[i], 0.0f, 1.0f);
        }
        float o3, o2, o1, o0;
        switch (alg_) {
        case 0:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], o3) * level[2];
            o1 = op_[1].process(s, d[1], o2) * level[1];
            return op_[0].process(s, d[0], o1) * level[0];
        case 1:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], 0) * level[2];
            o1 = op_[1].process(s, d[1], o2 + o3) * level[1];
            return op_[0].process(s, d[0], o1) * level[0];
        case 2:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], o3) * level[2];
            o1 = op_[1].process(s, d[1], 0) * level[1];
            return op_[0].process(s, d[0], o1 + o2) * level[0];
        case 3:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], o3) * level[2];
            o1 = op_[1].process(s, d[1], 0) * level[1];
            o0 = op_[0].process(s, d[0], o1) * level[0];
            return 0.5f * (o0 + o2);
        case 4:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], o3) * level[2];
            o1 = op_[1].process(s, d[1], o3) * level[1];
            o0 = op_[0].process(s, d[0], o3) * level[0];
            return (o0 + o1 + o2) * (1.0f / 3.0f);
        case 5:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], o3) * level[2];
            o1 = op_[1].process(s, d[1], o2) * level[1];
            o0 = op_[0].process(s, d[0], 0) * level[0];
            return 0.5f * (o0 + o1);
        case 6:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], 0) * level[2];
            o1 = op_[1].process(s, d[1], 0) * level[1];
            o0 = op_[0].process(s, d[0], o1) * level[0];
            return (o0 + o2 + o3) * (1.0f / 3.0f);
        default:
            o3 = op_[3].process(s, d[3], 0, fb_) * level[3];
            o2 = op_[2].process(s, d[2], 0) * level[2];
            o1 = op_[1].process(s, d[1], 0) * level[1];
            o0 = op_[0].process(s, d[0], 0) * level[0];
            return 0.25f * (o0 + o1 + o2 + o3);
        }
    }

private:
    const SineTable* st_;
    FmOp op_[4];
    float ratio_[4] = {1, 1, 1, 1}, detuneHz_[4] = {0, 0, 0, 0};
    float fb_ = 0, invFs_ = 1.0f / 48000.0f;
    int alg_ = 0;
};

// ======================================================================== wavetables
// Bank of single-cycle frames, each stored as 10 band-limited mip levels (one per octave):
// level k holds harmonics 1..(512 >> k). Tables are 2048 samples (+1 guard) and read with
// 4-point Hermite interpolation in the two richest levels (notes below ~A2; linear reads left
// -52 dB of imaging noise on a 55 Hz saw) and linearly above (< -80 dB). Level choice keeps every harmonic below 0.625 fs, i.e. any alias lands
// above 0.375 fs (18 kHz at 48k) while the top octave of the table stays bright.
// build*() allocates: call it from prepare()/the constructor, never from process().
class WavetableBank {
public:
    static constexpr int kSize = 2048, kLevels = 10, kMaxHarm = 512;

    // partial(frame, harmonic (1..512), float& amp, float& phaseRad): x(t) = sum amp*sin(2 pi h t + phase)
    template <class F> void buildFromPartials(int numFrames, F&& partial, bool normalize = true) {
        alloc(numFrames);
        std::vector<dsp::Cf> spec(kSize);
        for (int fr = 0; fr < numFrames; ++fr) {
            std::vector<float> amp(kMaxHarm + 1, 0.0f), ph(kMaxHarm + 1, 0.0f);
            for (int h = 1; h <= kMaxHarm; ++h) partial(fr, h, amp[h], ph[h]);
            synthFrame(fr, amp.data(), ph.data(), spec);
        }
        if (normalize) normalizeFrames();
    }
    // wave(frame, phase01) -> sample. The cycle is analysed with the FFT and re-synthesised
    // band-limited for each level (so any drawn shape is alias-free).
    template <class F> void buildFromWaveform(int numFrames, F&& wave, bool normalize = true) {
        alloc(numFrames);
        std::vector<dsp::Cf> spec(kSize);
        std::vector<float> amp(kMaxHarm + 1), ph(kMaxHarm + 1);
        for (int fr = 0; fr < numFrames; ++fr) {
            for (int n = 0; n < kSize; ++n) spec[n] = {wave(fr, (float)n / kSize), 0.0f};
            fft_.forward(spec.data());
            amp[0] = ph[0] = 0;
            for (int h = 1; h <= kMaxHarm; ++h) {
                // X[h] = N a/2 (sin ph - j cos ph)
                const float re = spec[h].r, im = spec[h].i;
                amp[h] = 2.0f * std::sqrt(re * re + im * im) / kSize;
                ph[h] = std::atan2(re, -im);
            }
            synthFrame(fr, amp.data(), ph.data(), spec);
        }
        if (normalize) normalizeFrames();
    }
    int numFrames() const { return frames_; }
    const float* table(int frame, int level) const {
        return data_.data() + ((size_t)frame * kLevels + level) * (kSize + 1);
    }
    // mip level for a phase increment dt
    static inline int levelFor(float dt) {
        const float x = dt * (kMaxHarm / 0.625f);   // top harmonic / 0.625 fs
        if (x <= 1.0f) return 0;
        int e;
        const float m = std::frexp(x, &e);          // x = m * 2^e, m in [0.5, 1)
        int k = (m == 0.5f) ? e - 1 : e;
        return k >= kLevels ? kLevels - 1 : k;
    }

private:
    int frames_ = 0;
    std::vector<float> data_;
    dsp::FFT fft_;

    void alloc(int numFrames) {
        frames_ = numFrames < 1 ? 1 : numFrames;
        data_.assign((size_t)frames_ * kLevels * (kSize + 1), 0.0f);
        fft_.init(kSize);
    }
    void synthFrame(int fr, const float* amp, const float* ph, std::vector<dsp::Cf>& spec) {
        for (int k = 0; k < kLevels; ++k) {
            const int maxH = kMaxHarm >> k;
            for (auto& c : spec) c = {0.0f, 0.0f};
            for (int h = 1; h <= maxH; ++h) {
                const float a = amp[h] * 0.5f * kSize;
                const float re = a * std::sin(ph[h]), im = -a * std::cos(ph[h]);
                spec[h] = {re, im};
                spec[kSize - h] = {re, -im};
            }
            fft_.inverse(spec.data());
            float* t = data_.data() + ((size_t)fr * kLevels + k) * (kSize + 1);
            for (int n = 0; n < kSize; ++n) t[n] = spec[n].r;
            t[kSize] = t[0];
        }
    }
    void normalizeFrames() {
        for (int fr = 0; fr < frames_; ++fr) {
            const float* t0 = table(fr, 0);
            float pk = 0;
            for (int n = 0; n < kSize; ++n) pk = std::fmax(pk, std::fabs(t0[n]));
            if (pk < 1e-9f) continue;
            const float g = 1.0f / pk;
            for (int k = 0; k < kLevels; ++k) {
                float* t = data_.data() + ((size_t)fr * kLevels + k) * (kSize + 1);
                for (int n = 0; n <= kSize; ++n) t[n] *= g;
            }
        }
    }
};

class WavetableOsc {
public:
    void setBank(const WavetableBank* b) { bank_ = b; }
    void reset(float phase = 0.0f) { phase_ = phase - std::floor(phase); }
    float phase() const { return phase_; }
    // position 0..1 morphs through the frames (linear crossfade between neighbours)
    inline float process(float dt, float position) {
        if (!bank_) return 0.0f;
        dt = clampf(dt, 0.0f, 0.45f);
        const int lvl = WavetableBank::levelFor(dt);
        const int nf = bank_->numFrames();
        const float fp = clampf(position, 0.0f, 1.0f) * (float)(nf - 1);
        int f0 = (int)fp;
        if (f0 >= nf - 1) f0 = nf > 1 ? nf - 2 : 0;
        const float ff = nf > 1 ? fp - (float)f0 : 0.0f;
        const float x = phase_ * (float)WavetableBank::kSize;
        int i = (int)x;
        if (i >= WavetableBank::kSize) i = WavetableBank::kSize - 1;
        const float fr = x - (float)i;
        const float* t0 = bank_->table(f0, lvl);
        // low notes: up to 512 harmonics in 2048 samples need the 4-point read
        const bool fine = lvl < 2;
        const float a = fine ? hermite(t0, i, fr) : t0[i] + (t0[i + 1] - t0[i]) * fr;
        float y = a;
        if (ff > 0.0f) {
            const float* t1 = bank_->table(f0 + 1, lvl);
            const float b = fine ? hermite(t1, i, fr) : t1[i] + (t1[i + 1] - t1[i]) * fr;
            y = a + (b - a) * ff;
        }
        phase_ += dt;
        if (phase_ >= 1.0f) phase_ -= 1.0f;
        return y;
    }

private:
    const WavetableBank* bank_ = nullptr;
    float phase_ = 0;
    static float hermite(const float* t, int i, float f) {
        const float xm = t[(i - 1) & (WavetableBank::kSize - 1)], x0 = t[i], x1 = t[i + 1], x2 = t[(i + 2) & (WavetableBank::kSize - 1)];
        const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
};

// ======================================================================== noise & drift
class Noise {
public:
    void seed(uint32_t s) { rng_.setSeed(s); }       // keeps the pink filter state
    void reset() { b0_ = b1_ = b2_ = b3_ = b4_ = b5_ = b6_ = 0; }
    inline float white() { return rng_.bipolar(); }
    // Paul Kellet's refined pink filter (-3 dB/oct within +-0.05 dB above 10 Hz), ~unit RMS*0.25
    inline float pink() {
        const float w = rng_.bipolar();
        b0_ = 0.99886f * b0_ + w * 0.0555179f;
        b1_ = 0.99332f * b1_ + w * 0.0750759f;
        b2_ = 0.96900f * b2_ + w * 0.1538520f;
        b3_ = 0.86650f * b3_ + w * 0.3104856f;
        b4_ = 0.55000f * b4_ + w * 0.5329522f;
        b5_ = -0.7616f * b5_ - w * 0.0168980f;
        const float p = b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + w * 0.5362f;
        b6_ = w * 0.115926f;
        return p * 0.11f;
    }
private:
    Rng rng_{0x1234567u};
    float b0_ = 0, b1_ = 0, b2_ = 0, b3_ = 0, b4_ = 0, b5_ = 0, b6_ = 0;
};

// Slow random pitch wander, like an analog VCO warming up. Output in CENTS, roughly within
// +-amount. Seed each voice differently. process() per sample or tick(n) at control rate.
class AnalogDrift {
public:
    void setSampleRate(float fs) { fs_ = fs; setRate(rate_); }
    void setAmount(float cents) { amount_ = cents; }
    void setRate(float hz) {      // how often a new random target is picked (0.2..2 Hz typical)
        rate_ = hz;
        period_ = (int)(fs_ / (hz > 0.01f ? hz : 0.01f));
        coef_ = 1.0f - std::exp(-kTwoPi * hz * 0.7f / fs_);
    }
    // seed() changes the random sequence only; reset() also returns the drift to 0 cents, for
    // renders that must not depend on what played before.
    void seed(uint32_t s) { rng_.setSeed(s); target_ = rng_.bipolar(); }
    void reset() { s1_ = s2_ = target_ = 0; count_ = 0; }
    inline float process() {
        if (--count_ <= 0) { count_ = period_; target_ = rng_.bipolar(); }
        s1_ += (target_ - s1_) * coef_;
        s2_ += (s1_ - s2_) * coef_;
        return s2_ * amount_;
    }
    inline float tick(int n) {
        count_ -= n;
        if (count_ <= 0) { count_ += period_; target_ = rng_.bipolar(); }
        if (n != tickN_ || coef_ != tickCoef_) { tickN_ = n; tickCoef_ = coef_; tickC_ = 1.0f - std::pow(1.0f - coef_, (float)n); }
        s1_ += (target_ - s1_) * tickC_;
        s2_ += (s1_ - s2_) * tickC_;
        return s2_ * amount_;
    }
private:
    Rng rng_{0xC0FFEEu};
    float fs_ = 48000, rate_ = 0.5f, amount_ = 3.0f, coef_ = 0.0001f;
    float target_ = 0, s1_ = 0, s2_ = 0;
    int period_ = 96000, count_ = 0;
    int tickN_ = 0;                                 // tick(): smoothing for the last n
    float tickCoef_ = -1.0f, tickC_ = 0;
};

} // namespace synth
