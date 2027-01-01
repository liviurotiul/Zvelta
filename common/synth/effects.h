#pragma once
// synth/effects.h - stereo effects for the synth library. All buffers are allocated in
// prepare(sampleRate); process() is allocation- and lock-free.
//
//  DelayLine    : power-of-two circular buffer; linear, 4-point Hermite or 6-point Lagrange
//                 fractional reads.
//  Chorus       : BBD-style chorus after the Juno-60/106 and CZ choruses: triangle LFO, 1-3
//                 voices, left/right taps modulated in anti-phase, ~9 kHz BBD bandwidth
//                 filters and a touch of BBD saturation. Mode-like defaults: 0.5 Hz / 3.5 ms.
//  Ensemble     : string-machine ensemble: 3 taps, each modulated by a slow (0.6 Hz) + fast
//                 (6.1 Hz) sine with 120 degree offsets -> the classic lush "string" shimmer.
//  StereoDelay  : stereo / ping-pong delay, smoothed (tape-like) time changes, damping LP and
//                 low-cut HP in the feedback, tanh-limited feedback, tempo-sync helper.
//  Reverb       : 8-line feedback delay network (Jot/Stautner-Puckette style) with Hadamard
//                 mixing, per-line exact RT60 gains (g = 10^(-3 L / (RT60 fs))), Jot first-
//                 order absorption filters (damping sets the HF/LF RT60 ratio), slow delay modulation
//                 with 6-point Lagrange reads on every line (lush, no metallic ringing, no
//                 interpolation noise), 4 Schroeder all-pass
//                 input diffusers per channel (Dattorro's lengths), pre-delay, size, width.
//                 Plate / Hall flavours via setType().
//  Widener      : mid/side width.
//
// Modulation depths, delay times and feedback glide when they are changed while running; mix is
// applied immediately (engines ramp it per sample). reset() makes the next sample start at the
// current settings without a glide.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>
#include "synth/util.h"
#include "synth/filters_va.h"

namespace synth {

// ------------------------------------------------------------------ delay line
class DelayLine {
public:
    void prepare(int maxSamples) {
        int n = 8;
        while (n < maxSamples + 4) n <<= 1;
        buf_.assign((size_t)n, 0.0f);
        spare_.assign((size_t)n, 0.0f);
        mask_ = n - 1;
        w_ = 0; dirty_ = 0;
    }
    // Constant time: swaps in a zeroed spare buffer; the old one is wiped 16 samples per write().
    // (Wiping it here stalled the audio thread on patch changes: 8 MB for a 4 s stereo delay at 192 kHz.)
    void clear() {
        if (dirty_ > 0) std::fill(spare_.begin(), spare_.begin() + dirty_, 0.0f);   // cleared twice in a row
        std::swap(buf_, spare_);
        dirty_ = mask_ + 1;
    }
    int maxDelay() const { return mask_ - 3; }
    inline void write(float x) {
        buf_[w_] = x;
        w_ = (w_ + 1) & mask_;
        if (dirty_ > 0) wipe();
    }
    // integer delay, d >= 1 (d = 1 -> last written sample)
    inline float read(int d) const { return buf_[(w_ - d) & mask_]; }
    inline float readLinear(float d) const {
        const int i = (int)d;
        const float f = d - (float)i;
        const float a = buf_[(w_ - i) & mask_], b = buf_[(w_ - i - 1) & mask_];
        return a + (b - a) * f;
    }
    // 4-point Hermite (Catmull-Rom), d >= 2
    inline float readHermite(float d) const { const int i = (int)d; return readHermite(i, d - (float)i); }
    // same with the delay split into integer i >= 2 and fraction f 0..1 (long delays: a float cannot
    // resolve fractions of a sample at 500000)
    inline float readHermite(int i, float f) const {
        const float xm1 = buf_[(w_ - i + 1) & mask_], x0 = buf_[(w_ - i) & mask_];
        const float x1 = buf_[(w_ - i - 1) & mask_], x2 = buf_[(w_ - i - 2) & mask_];
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
    // 6-point Lagrange, delay i + f with i >= 3, f 0..1. Flat to ~0.4 fs / 2: for feedback loops.
    inline float readLagrange6(int i, float f) const {
        const float a = f + 2.0f, b = f + 1.0f, d = f - 1.0f, e = f - 2.0f, g = f - 3.0f;
        const float ab = a * b, deg = d * e * g, fde = f * d * e, abf = ab * f;
        return buf_[(w_ - i + 2) & mask_] * (b * f * deg * (-1.0f / 120.0f))
             + buf_[(w_ - i + 1) & mask_] * (a * f * deg * (1.0f / 24.0f))
             + buf_[(w_ - i) & mask_] * (ab * deg * (-1.0f / 12.0f))
             + buf_[(w_ - i - 1) & mask_] * (abf * e * g * (1.0f / 12.0f))
             + buf_[(w_ - i - 2) & mask_] * (abf * d * g * (-1.0f / 24.0f))
             + buf_[(w_ - i - 3) & mask_] * (ab * fde * (1.0f / 120.0f));
    }
private:
    std::vector<float> buf_ = std::vector<float>(8, 0.0f), spare_ = std::vector<float>(8, 0.0f);
    int mask_ = 7, w_ = 0, dirty_ = 0;           // spare_[0 .. dirty_) still holds old samples
    void wipe() {
        const int from = dirty_ > 16 ? dirty_ - 16 : 0;
        std::fill(spare_.begin() + from, spare_.begin() + dirty_, 0.0f);
        dirty_ = from;
    }
};

// ------------------------------------------------------------------ chorus
class Chorus {
public:
    void prepare(float fs) {
        fs_ = fs;
        line_.prepare((int)(fs * 0.03f));
        for (auto* f : {&preL_, &postL_, &postR_}) { f->setSampleRate(fs); f->setMode(Svf::LP); f->setQ(0.6f); f->setCutoff(9000.0f); }
        hp_.setCutoff(60.0f, fs);
        glide_ = 1.0f - std::exp(-1.0f / (0.03f * fs));
        reset();
    }
    void reset() { line_.clear(); preL_.reset(); postL_.reset(); postR_.reset(); hp_.reset(); phase_ = 0; snap_ = true; }
    void setVoices(int v) { voices_ = v < 1 ? 1 : (v > 3 ? 3 : v); }
    void setRate(float hz) { rate_ = hz; }
    void setDepth(float d) { depth_ = clampf(d, 0.0f, 1.0f); }   // 1 = +-2.5 ms
    // centre delay; the modulation depth is limited so that the delay never gets negative
    void setDelayMs(float ms) { centreMs_ = clampf(ms, 1.0f, 12.0f); }
    void setMix(float m) { mix_ = clampf(m, 0.0f, 1.0f); }       // 0.5 = classic dry+wet

    // mono in, stereo out
    inline void process(float in, float& outL, float& outR) {
        const float x = preL_.process(hp_.hp(in));   // BBD input: low-cut + anti-alias LP
        line_.write(soften(x));
        phase_ += rate_ / fs_;
        if (phase_ >= 1.0f) phase_ -= 1.0f;
        const float c1 = centreMs_ * 0.001f * fs_;
        const float d1 = std::fmin(depth_ * 0.0025f * fs_, c1 - 2.0f);
        if (snap_) { centre_ = c1; dep_ = d1; snap_ = false; }
        centre_ += (c1 - centre_) * glide_;
        dep_ += (d1 - dep_) * glide_;
        const float centre = centre_, dep = dep_;
        float wl = 0, wr = 0;
        for (int v = 0; v < voices_; ++v) {
            // left voices spread over the cycle; right taps sit half a voice-spacing later
            // (1 voice: exact anti-phase like the Juno; 2-3 voices: interleaved)
            float p = phase_ + (float)v / (float)voices_;
            if (p >= 1.0f) p -= 1.0f;
            float q = p + 0.5f / (float)voices_;
            if (q >= 1.0f) q -= 1.0f;
            wl += line_.readLinear(centre + dep * tri(p));
            wr += line_.readLinear(centre + dep * tri(q));
        }
        const float g = 1.0f / (float)voices_;
        wl = postL_.process(wl * g);
        wr = postR_.process(wr * g);
        const float dry = in * (1.0f - mix_) * 2.0f, wet = mix_ * 2.0f;
        // normalise so mix 0.5 keeps ~unity loudness (dry + wet sum)
        outL = 0.5f * (dry + wl * wet);
        outR = 0.5f * (dry + wr * wet);
    }
    inline void processStereo(float& l, float& r) { process(0.5f * (l + r), l, r); }

private:
    DelayLine line_;
    Svf preL_, postL_, postR_;
    OnePole hp_;
    float fs_ = 48000, phase_ = 0, rate_ = 0.5f, depth_ = 0.7f, centreMs_ = 3.5f, mix_ = 0.5f;
    float glide_ = 0.001f, centre_ = 168.0f, dep_ = 0;
    int voices_ = 1;
    bool snap_ = true;
    static inline float tri(float p) { return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; }
    // gentle BBD-style compression: cubic up to its turning point (|x| = 2.04), flat beyond
    static inline float soften(float x) {
        if (x > 2.0412f) return 1.3608f;
        if (x < -2.0412f) return -1.3608f;
        return x - 0.08f * x * x * x;
    }
};

// ------------------------------------------------------------------ ensemble
class Ensemble {
public:
    void prepare(float fs) {
        fs_ = fs;
        line_.prepare((int)(fs * 0.04f));
        glide_ = 1.0f - std::exp(-1.0f / (0.03f * fs));
        reset();
    }
    void reset() { line_.clear(); slow_ = 0; fast_ = 0; snap_ = true; }
    void setDepth(float d) { depth_ = clampf(d, 0.0f, 1.0f); }
    void setMix(float m) { mix_ = clampf(m, 0.0f, 1.0f); }
    void setRates(float slowHz, float fastHz) { slowHz_ = slowHz; fastHz_ = fastHz; }

    inline void process(float in, float& outL, float& outR) {
        line_.write(in);
        slow_ += slowHz_ / fs_; if (slow_ >= 1.0f) slow_ -= 1.0f;
        fast_ += fastHz_ / fs_; if (fast_ >= 1.0f) fast_ -= 1.0f;
        if (snap_) { dep_ = depth_; snap_ = false; }
        dep_ += (depth_ - dep_) * glide_;
        const float base = 0.009f * fs_, ds = dep_ * 0.0022f * fs_, df = dep_ * 0.00035f * fs_;
        float t[3];
        for (int i = 0; i < 3; ++i) {
            const float o = (float)i / 3.0f;
            const float m = ds * fastSin2Pi(slow_ + o) + df * fastSin2Pi(fast_ + o);
            t[i] = line_.readHermite(base + m);
        }
        const float wl = (t[0] + 0.6f * t[1]) * (1.0f / 1.6f);
        const float wr = (t[2] + 0.6f * t[1]) * (1.0f / 1.6f);
        outL = in * (1.0f - mix_) + wl * mix_;
        outR = in * (1.0f - mix_) + wr * mix_;
    }

private:
    DelayLine line_;
    float fs_ = 48000, slow_ = 0, fast_ = 0, slowHz_ = 0.6f, fastHz_ = 6.1f, depth_ = 0.7f, mix_ = 0.6f;
    float glide_ = 0.001f, dep_ = 0.7f;
    bool snap_ = true;
};

// ------------------------------------------------------------------ stereo / ping-pong delay
class StereoDelay {
public:
    void prepare(float fs, float maxSec = 4.0f) {
        fs_ = fs;
        maxSamples_ = (int)(fs * maxSec);
        l_.prepare(maxSamples_ + 4); r_.prepare(maxSamples_ + 4);
        dampL_.setCutoff(dampHz_, fs); dampR_.setCutoff(dampHz_, fs);
        hpL_.setCutoff(120.0f, fs); hpR_.setCutoff(120.0f, fs);
        timeCoef_ = 1.0 - std::exp(-1.0 / (0.08 * (double)fs));   // 80 ms glide on time changes
        fbCoef_ = 1.0f - std::exp(-1.0f / (0.01f * fs));
        setTimes(secL_, secR_);                               // the times survive a sample-rate change
        reset();
    }
    void reset() { l_.clear(); r_.clear(); dampL_.reset(); dampR_.reset(); hpL_.reset(); hpR_.reset(); snapTime(); snap_ = true; }
    void setTime(float sec) { setTimes(sec, sec); }
    void setTimes(float secL, float secR) {
        secL_ = secL; secR_ = secR;
        tgtL_ = clampf(secL * fs_, 4.0f, (float)maxSamples_);
        tgtR_ = clampf(secR * fs_, 4.0f, (float)maxSamples_);
    }
    // tempo sync: beats (quarter notes, e.g. syncDivision(i).beats) at bpm
    static float syncSeconds(float beats, double bpm) { return beats * 60.0f / (float)(bpm > 1.0 ? bpm : 120.0); }
    void setFeedback(float fb) { fb_ = clampf(fb, 0.0f, 0.98f); }
    // 0 = bright (LP 16 kHz), 1 = dark (LP 1.2 kHz)
    void setDamping(float d) { dampHz_ = mapExp(1.0f - clampf(d, 0.0f, 1.0f), 1200.0f, 16000.0f); dampL_.setCutoff(dampHz_, fs_); dampR_.setCutoff(dampHz_, fs_); }
    void setPingPong(bool on) { ping_ = on; }
    void setMix(float m) { mix_ = clampf(m, 0.0f, 1.0f); }
    void snapTime() { curL_ = tgtL_; curR_ = tgtR_; }

    inline void process(float& l, float& r) {
        curL_ += (tgtL_ - curL_) * timeCoef_;
        curR_ += (tgtR_ - curR_) * timeCoef_;
        if (snap_) { snapTime(); fbCur_ = fb_; snap_ = false; }
        fbCur_ += (fb_ - fbCur_) * fbCoef_;
        const int il = (int)curL_, ir = (int)curR_;
        const float dl = l_.readHermite(il, (float)(curL_ - il)), dr = r_.readHermite(ir, (float)(curR_ - ir));
        const float fl = fastTanh(hpL_.hp(dampL_.lp(dl)) * fbCur_);
        const float fr = fastTanh(hpR_.hp(dampR_.lp(dr)) * fbCur_);
        if (ping_) {
            // mono input enters the left line; the lines feed each other
            l_.write(flushDenorm(0.5f * (l + r) + fr));
            r_.write(fl);
        } else {
            l_.write(flushDenorm(l + fl));
            r_.write(flushDenorm(r + fr));
        }
        l = l * (1.0f - mix_) + dl * mix_;
        r = r * (1.0f - mix_) + dr * mix_;
    }

private:
    DelayLine l_, r_;
    OnePole dampL_, dampR_, hpL_, hpR_;
    float fs_ = 48000, secL_ = 0.25f, secR_ = 0.25f;
    // read positions in double: a float one stops gliding up to 1.3 ms short of the target
    double tgtL_ = 12000, tgtR_ = 12000, curL_ = 12000, curR_ = 12000, timeCoef_ = 0.0003;
    float fbCoef_ = 0.002f, fbCur_ = 0.35f;
    float fb_ = 0.35f, dampHz_ = 6000, mix_ = 0.25f;
    int maxSamples_ = 96000;
    bool ping_ = true, snap_ = true;
};

// ------------------------------------------------------------------ reverb (FDN 8)
class Reverb {
public:
    enum Type { Hall, Plate };
    static constexpr int kLines = 8;

    void prepare(float fs) {
        fs_ = fs;
        const float sr = fs / 48000.0f;
        for (int i = 0; i < kLines; ++i)
            line_[i].prepare((int)(kHallMs[i] * 0.001f * fs * 1.05f) + (int)(kModMax * sr) + 8);
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j) diff_[c][j].prepare((int)(kDiffMs[j] * 0.001f * fs * 1.1f) + 4);
        pre_.prepare((int)(fs * 0.3f) + 4);
        loCut_[0].setCutoff(40.0f, fs); loCut_[1].setCutoff(40.0f, fs);
        for (int i = 0; i < kLines; ++i) modInc_[i] = kModHz[i] * (float)kModBlock / fs;
        modGlide_ = 1.0f - std::exp(-(float)kModBlock / (0.05f * fs));
        setPreDelay(preSec_);
        update();
        reset();
    }
    void reset() {
        for (auto& l : line_) l.clear();
        for (auto& c : diff_) for (auto& d : c) d.clear();
        pre_.clear();
        for (auto& d : absS_) d = 0.0f;
        loCut_[0].reset(); loCut_[1].reset();
        // the modulation restarts too, so a reset reverb renders the same whatever played before
        modCount_ = 0; snap_ = true;
        for (int i = 0; i < kLines; ++i) modPh_[i] = 0.125f * (float)i;
    }
    // the setters do nothing when the value is unchanged, so they can be called every block. Size and
    // type move the delay taps: change them between notes / behind a fade, not as a live sweep.
    void setType(Type t) { if (t != type_) { type_ = t; update(); } }
    void setSize(float s) { set(size_, clampf(s, 0.0f, 1.0f)); }        // 0 small .. 1 huge
    void setDecay(float sec) { set(rt60_, clampf(sec, 0.1f, 60.0f)); }   // RT60 at low/mid freqs
    void setDamping(float d) { set(damping_, clampf(d, 0.0f, 1.0f)); }   // 0 = none, 1 = dark
    void setPreDelay(float sec) { preSec_ = sec; preSamples_ = (int)clampf(sec * fs_, 0.0f, (float)pre_.maxDelay() - 1.0f); }
    void setModulation(float m) { set(mod_, clampf(m, 0.0f, 1.0f)); }             // 0..1 (0.5 = lush)
    void setDiffusion(float d) { set(diffusion_, clampf(d, 0.0f, 1.0f)); }
    void setWidth(float w) { width_ = clampf(w, 0.0f, 1.0f); }
    void setMix(float m) { mix_ = clampf(m, 0.0f, 1.0f); }                    // 1 = wet only (send)

    // stereo in/out (in place ok)
    inline void process(float& l, float& r) {
        // pre-delay on the mono-ish input (keeps stereo image via a small side component)
        pre_.write(0.5f * (l + r));
        const float pd = preSamples_ > 0 ? pre_.read(preSamples_) : 0.5f * (l + r);
        const float side = 0.5f * (l - r);
        float in[2] = {loCut_[0].hp(pd + side), loCut_[1].hp(pd - side)};
        // input diffusion (Schroeder all-passes)
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j) {
                const float d = diff_[c][j].read(diffLen_[c][j]);
                const float g = diffG_[j];
                const float v = in[c] - g * d;
                diff_[c][j].write(flushDenorm(v));
                in[c] = d + g * v;
            }
        // read the 8 lines. The modulation (one sine per line, each with its own wrapped phase) is
        // computed every 16 samples and ramped in between.
        if (--modCount_ < 0) {
            modCount_ = kModBlock - 1;
            if (snap_) { snap_ = false; modCur_ = mod_; for (int i = 0; i < kLines; ++i) modOff_[i] = modTarget(i); }
            modCur_ += (mod_ - modCur_) * modGlide_;
            for (int i = 0; i < kLines; ++i) {
                modPh_[i] += modInc_[i];
                if (modPh_[i] >= 1.0f) modPh_[i] -= 1.0f;
                modStep_[i] = (modTarget(i) - modOff_[i]) * (1.0f / (float)kModBlock);
            }
        }
        float y[kLines];
        for (int i = 0; i < kLines; ++i) {
            modOff_[i] += modStep_[i];
            // 6-point Lagrange: practically lossless where the reverb has energy (0.01 dB per pass at
            // 5 kHz), so the modulation does not shorten the decay, and unlike the first-order
            // allpass it has no phase jump when the read crosses a sample (-50 dB of crackle on a
            // 5 kHz tone at 48 kHz)
            const float p = lenF_[i] - modOff_[i];        // > 0, small: keeps the fraction exact
            const int n = (int)p;
            y[i] = line_[i].readLagrange6(lenI_[i] + n, p - (float)n);
        }
        // outputs before the feedback matrix (two decorrelated sign patterns)
        float wl = 0, wr = 0;
        for (int i = 0; i < kLines; ++i) { wl += kOutL[i] * y[i]; wr += kOutR[i] * y[i]; }
        wl *= 0.35f; wr *= 0.35f;
        // damping + decay gain, then Hadamard mix
        float v[kLines];
        for (int i = 0; i < kLines; ++i) {
            // Jot absorption filter: DC gain = gain_ (RT60), Nyquist gain = HF RT60 gain
            absS_[i] = flushDenorm(y[i] + (absS_[i] - y[i]) * absB_[i]);
            v[i] = absS_[i] * gain_[i];
        }
        hadamard8(v);
        for (int i = 0; i < kLines; ++i) {
            const float inj = (i & 1) ? in[1] : in[0];
            line_[i].write(flushDenorm(v[i] + inj * kInSign[i]));
        }
        // width
        const float m = 0.5f * (wl + wr), s = 0.5f * (wl - wr) * width_;
        wl = m + s; wr = m - s;
        l = l * (1.0f - mix_) + wl * mix_;
        r = r * (1.0f - mix_) + wr * mix_;
    }

private:
    // line lengths in ms at size 1 (mutually prime-ish, spread over 1:2.4), diffusers after Dattorro
    static constexpr float kHallMs[kLines] = {41.3f, 47.9f, 55.7f, 63.1f, 71.9f, 79.3f, 89.1f, 99.7f};
    static constexpr float kPlateMs[kLines] = {21.1f, 24.7f, 28.3f, 31.9f, 36.1f, 39.7f, 44.3f, 49.1f};
    static constexpr float kDiffMs[4] = {4.77f, 3.59f, 12.73f, 9.31f};
    static constexpr float kModHz[kLines] = {0.31f, 0.43f, 0.57f, 0.71f, 0.37f, 0.49f, 0.63f, 0.83f};
    static constexpr float kModMax = 14.0f;   // samples at 48 kHz (peak-to-peak)
    static constexpr float kOutL[kLines] = {1, -1, 1, -1, 1, 1, -1, -1};
    static constexpr float kOutR[kLines] = {1, 1, -1, -1, -1, 1, 1, -1};
    static constexpr float kInSign[kLines] = {1, 1, -1, 1, 1, -1, -1, -1};

    DelayLine line_[kLines];
    DelayLine diff_[2][4];
    DelayLine pre_;
    float absS_[kLines] = {}, absB_[kLines] = {};
    OnePole loCut_[2];
    float lenF_[kLines] = {}, gain_[kLines] = {};
    int lenI_[kLines] = {};
    int diffLen_[2][4] = {};
    float diffG_[4] = {0.75f, 0.75f, 0.625f, 0.625f};
    float fs_ = 48000, size_ = 0.7f, rt60_ = 3.0f, damping_ = 0.3f, mod_ = 0.5f, diffusion_ = 0.8f;
    float width_ = 1.0f, mix_ = 0.3f;
    static constexpr int kModBlock = 16;
    float modPh_[kLines] = {}, modInc_[kLines] = {}, modOff_[kLines] = {}, modStep_[kLines] = {};
    float modCur_ = 0.5f, modGlide_ = 0.007f, preSec_ = 0;
    int preSamples_ = 0, modCount_ = 0;
    bool snap_ = true;
    Type type_ = Hall;

    void set(float& v, float x) { if (x != v) { v = x; update(); } }
    // samples the read tap of line i moves towards the write head
    float modTarget(int i) const {
        return modCur_ * kModMax * (fs_ / 48000.0f) * (0.5f + 0.5f * fastSin2Pi(modPh_[i]));
    }

    void update() {
        const float* ms = type_ == Hall ? kHallMs : kPlateMs;
        const float scale = 0.35f + 0.65f * size_;
        const float sr = fs_ / 48000.0f;
        // damping 0 -> HF decays like LF; 1 -> RT60 at Nyquist = 6 % of RT60
        const float hfRatio = mapExp(1.0f - damping_, 0.06f, 1.0f);
        for (int i = 0; i < kLines; ++i) {
            // nominal loop length = delay minus the mean modulation offset
            const float L = ms[i] * 0.001f * fs_ * scale;
            const float len = L + kModMax * sr;     // read position without modulation
            // split it as lenI_ + lenF_ with lenF_ > the largest modulation offset
            const int k = (int)(kModMax * sr) + 1;
            lenI_[i] = (int)len - k;
            lenF_[i] = len - (float)(int)len + (float)k;
            const float Leff = len - 0.5f * mod_ * kModMax * sr;
            // Jot (1991): per-line first-order absorption H = g (1-b) / (1 - b z^-1), with the
            // DC gain from RT60 and the Nyquist gain from RT60_hf, so the HF/LF decay ratio is
            // the same for every line length (no "ringing" long lines).
            const float g = std::pow(10.0f, -3.0f * Leff / (rt60_ * fs_));
            const float gh = std::pow(10.0f, -3.0f * Leff / (rt60_ * hfRatio * fs_));
            gain_[i] = g;
            absB_[i] = (g - gh) / (g + gh);
        }
        const float g = 0.45f + 0.35f * diffusion_;
        diffG_[0] = diffG_[1] = g; diffG_[2] = diffG_[3] = g * 0.83f;
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j)
                diffLen_[c][j] = (int)(kDiffMs[j] * 0.001f * fs_ * (c ? 1.07f : 1.0f) * (type_ == Plate ? 0.8f : 1.0f));
    }
    static inline void hadamard8(float* v) {
        for (int h = 1; h < 8; h <<= 1)
            for (int i = 0; i < 8; i += h << 1)
                for (int j = i; j < i + h; ++j) {
                    const float a = v[j], b = v[j + h];
                    v[j] = a + b; v[j + h] = a - b;
                }
        const float s = 0.35355339f;   // 1/sqrt(8)
        for (int i = 0; i < 8; ++i) v[i] *= s;
    }
};

// ------------------------------------------------------------------ widener
struct Widener {
    float width = 1.0f;   // 0 = mono, 1 = unchanged, 2 = extra wide
    inline void process(float& l, float& r) const {
        const float m = 0.5f * (l + r), s = 0.5f * (l - r) * width;
        l = m + s; r = m - s;
    }
};

} // namespace synth
