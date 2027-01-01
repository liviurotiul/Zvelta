#pragma once
// Epoch global FX: HEAT (split-band 4x drive), AIR (high-band exciter), CLOUD (granular shimmer), ECHO, the two
// shimmer reverbs (ShimmerVerb: 8 lines, version 1.0; HallVerb: 16 lines and early reflections), output limiter.
// Everything allocates in prepare() only.
#include <cmath>
#include <cstring>
#include <vector>
#include "synth/synth.h"
#include "synth/stereo.h"

namespace epoch {

using synth::clampf;

// ------------------------------------------------------------------ HEAT
// Linkwitz-Riley 4th-order split at the patch crossover: lo = LP2*LP2, hi = HP2*HP2, so lo + hi
// is an allpass (flat magnitude) and the band below the crossover really stays clean. The bus
// always runs through the split (heat on or off: no phase jump when HEAT engages). The high band
// is driven at 4x through a biased tanh, DC-blocked, tone-filtered and level-matched to its own
// input by an RMS follower (40 ms), so DRIVE changes the character, not the loudness.
// DRIVE is absolute: a fast level follower (5 ms attack, 120 ms release) normalises the high band
// to about -10 dBFS peak before the gain, so the same knob value means the same amount of saturation on
// every patch, whatever its level or spectrum (max +24 dB of normalisation gain).
class Heat {
public:
    static constexpr float kRefDb = 0.0f, kRefLevel = 0.3f;   // follower is peak-ish (fast attack): ~ -10 dBFS peaks
    void prepare(float fs) {
        fs_ = fs;
        for (int c = 0; c < 2; ++c) {
            for (int j = 0; j < 2; ++j) {
                lp_[c][j].setSampleRate(fs); lp_[c][j].setMode(synth::Svf::LP); lp_[c][j].setQ(0.70710678f);
                hp_[c][j].setSampleRate(fs); hp_[c][j].setMode(synth::Svf::HP); hp_[c][j].setQ(0.70710678f);
            }
            tone_[c].setSampleRate(fs); tone_[c].setMode(synth::Svf::LP); tone_[c].setQ(0.707f);
        }
        envA_ = 1.0f - std::exp(-1.0f / (0.040f * fs));
        agcA_ = 1.0f - std::exp(-1.0f / (0.005f * fs));
        agcR_ = 1.0f - std::exp(-1.0f / (0.120f * fs));
        setVoicing(120, 5000);
        reset();
    }
    void reset() {
        for (int c = 0; c < 2; ++c) {
            for (int j = 0; j < 2; ++j) { lp_[c][j].reset(); hp_[c][j].reset(); }
            tone_[c].reset(); os_[c].reset(); dc_[c].reset();
        }
        eIn_ = eOut_ = agc_ = 0.0f;
    }
    void setVoicing(float xoverHz, float toneHz) {
        toneHz_ = toneNow_ = toneHz;
        mixSeen_ = -1;
        for (int c = 0; c < 2; ++c) {
            for (int j = 0; j < 2; ++j) { lp_[c][j].setCutoff(xoverHz); hp_[c][j].setCutoff(xoverHz); }
            tone_[c].setCutoff(toneHz);
            dc_[c].setCutoff(xoverHz * 0.25f, fs_);
        }
    }
    // tone LP modulation (per chunk): octaves relative to the patch tone
    void setToneOct(float oct) {
        toneNow_ = synth::clampf(toneHz_ * std::exp2(oct), 200.0f, 0.45f * fs_);
        mixSeen_ = -1;
    }
    // 0: the tone filter is a low-pass (version 1.0: DRIVE takes the top octave away); towards 1 it becomes a shelf
    void setOpen(float o) { open_ = o; }
    // drive in dB (0..48, knob scale) -> shaper input gain
    static float gainFor(float db) { return synth::dbToGain(db + kRefDb); }

    // active = false: the split only (allpass dry path). mix 0..1 (the first 1.5 dB of DRIVE) goes from linear to
    // shaped INSIDE the oversampled path, and its tone filter closes from 20 kHz to the patch tone. Mixing the clean
    // band with the delayed, filtered one was a comb filter (up to -19 dB at 11 kHz at 1 dB of drive); that direct
    // crossfade is now over at mix 1/8, where both are still the same signal apart from 2-3 samples of delay.
    inline void process(float& l, float& r, float g, float mix, bool active) {
        float lo[2], hi[2];
        split(0, l, lo[0], hi[0]);
        split(1, r, lo[1], hi[1]);
        if (!active) { l = lo[0] + hi[0]; r = lo[1] + hi[1]; return; }
        const float e2 = 0.5f * (hi[0] * hi[0] + hi[1] * hi[1]);
        agc_ = synth::flushDenorm(agc_ + (e2 - agc_) * (e2 > agc_ ? agcA_ : agcR_));
        const float pre = synth::clampf(kRefLevel / std::sqrt(agc_ + 1e-12f), 0.1f, 16.0f);
        const float gp = g * pre;
        const float lin = (1.0f - mix) * gp * 0.9778f;      // 0.9778: slope of the biased tanh at 0
        const float xf = synth::clampf(mix * 8.0f, 0.0f, 1.0f);
        if (mix != mixSeen_) {
            mixSeen_ = mix;
            const float hz = mix >= 0.9999f ? toneNow_ : synth::clampf(toneNow_ * std::pow(20000.0f / toneHz_, 1.0f - mix), 200.0f, 0.45f * fs_);
            tone_[0].setCutoffFast(hz); tone_[1].setCutoffFast(hz);
        }
        float y[2];
        for (int c = 0; c < 2; ++c) {
            float up[4];
            os_[c].upsample(hi[c], up);
            const float tb = 0.14888f;   // tanh(0.15)
            if (mix >= 0.9999f) for (int k = 0; k < 4; ++k) up[k] = synth::fastTanh(gp * up[k] + 0.15f) - tb;
            else for (int k = 0; k < 4; ++k) up[k] = lin * up[k] + mix * (synth::fastTanh(gp * up[k] + 0.15f) - tb);
            float v = os_[c].downsample(up);
            v = dc_[c].hp(v);
            const float t = tone_[c].process(v);
            y[c] = t + open_ * (v - t);
        }
        eIn_ = synth::flushDenorm(eIn_ + (hi[0] * hi[0] + hi[1] * hi[1] - eIn_) * envA_);
        eOut_ = synth::flushDenorm(eOut_ + (y[0] * y[0] + y[1] * y[1] - eOut_) * envA_);
        const float mk = synth::clampf(std::sqrt((eIn_ + 1e-12f) / (eOut_ + 1e-12f)), 0.003f, 4.0f);
        l = lo[0] + hi[0] + xf * (mk * y[0] - hi[0]);
        r = lo[1] + hi[1] + xf * (mk * y[1] - hi[1]);
    }

private:
    float fs_ = 48000, toneHz_ = 5000, envA_ = 0.0005f, eIn_ = 0, eOut_ = 0;
    float agcA_ = 0.004f, agcR_ = 0.0002f, agc_ = 0;
    float toneNow_ = 5000, mixSeen_ = -1, open_ = 0;
    synth::Svf lp_[2][2], hp_[2][2], tone_[2];
    synth::Oversampler<4> os_[2];
    synth::OnePole dc_[2];
    inline void split(int c, float x, float& lo, float& hi) {
        lo = lp_[c][1].process(lp_[c][0].process(x));
        hi = hp_[c][1].process(hp_[c][0].process(x));
    }
};

// ------------------------------------------------------------------ AIR
// Presence and air for dark patches. The band above 1.5 kHz is levelled, driven (tanh, 2x) and high-passed at 5 kHz;
// what comes out follows the loudness of the whole sound, so the same knob value gives the same amount of air on a
// dark brass and on a bright pad. The levelling gain is limited: a sound without any highs (a sub) stays a sub.
class AirBand {
public:
    void prepare(float fs) {
        for (int c = 0; c < 2; ++c) {
            in_[c].setSampleRate(fs); in_[c].setMode(synth::Svf::HP); in_[c].setQ(0.707f); in_[c].setCutoff(1500.0f);
            out_[c].setSampleRate(fs); out_[c].setMode(synth::Svf::HP); out_[c].setQ(0.707f); out_[c].setCutoff(5000.0f);
            shelf_[c].setCutoff(6000.0f, fs);
        }
        att_ = 1.0f - std::exp(-1.0f / (0.005f * fs));
        rel_ = 1.0f - std::exp(-1.0f / (0.120f * fs));
        reset();
    }
    void reset() { for (int c = 0; c < 2; ++c) { in_[c].reset(); out_[c].reset(); os_[c].reset(); shelf_[c].reset(); } eb_ = et_ = 0; }
    inline void process(float& l, float& r, float amt) {
        const float x[2] = {l, r};
        float b[2];
        for (int c = 0; c < 2; ++c) b[c] = in_[c].process(x[c]);
        const float e = b[0] * b[0] + b[1] * b[1], t = l * l + r * r;
        eb_ = synth::flushDenorm(eb_ + (e - eb_) * (e > eb_ ? att_ : rel_));
        et_ = synth::flushDenorm(et_ + (t - et_) * (t > et_ ? att_ : rel_));
        const float lvl = std::sqrt(et_ + 1e-12f);
        // at most 34 dB of levelling below the whole sound
        const float pre = 1.0f / std::fmax(std::sqrt(eb_ + 1e-12f), 0.02f * lvl);
        float y[2];
        for (int c = 0; c < 2; ++c) {
            float up[2];
            os_[c].upsample(b[c], up);
            // only what the drive adds: its copy of the band itself comes late (the 2x filters) and would cancel around 5 kHz
            for (float& v : up) { const float u = 2.5f * pre * v; v = synth::fastTanh(u + 0.2f) - 0.19738f - 1.4f * synth::fastTanh(u * 0.2857f); }
            y[c] = out_[c].process(os_[c].downsample(up)) * lvl * amt;
        }
        l += y[0]; r += y[1];
    }
    // At the end of the chain: a plain treble shelf (+6 dB at most). New harmonics alone do little for a sound that is
    // bright already, or whose top comes from the shimmer. First order: its phase never turns against the sound.
    inline void shelf(float& l, float& r, float amt) {
        l += 2.0f * amt * shelf_[0].hp(l);
        r += 2.0f * amt * shelf_[1].hp(r);
    }

private:
    synth::Svf in_[2], out_[2];
    synth::OnePole shelf_[2];
    synth::Oversampler<2> os_[2];
    float att_ = 0.004f, rel_ = 0.0002f, eb_ = 0, et_ = 0;
};

// ------------------------------------------------------------------ CLOUD (granular)
class Cloud {
public:
    static constexpr int kGrains = 10;
    void prepare(float fs) {
        fs_ = fs;
        size_ = 1;
        while (size_ < (int)(2.0f * fs) + 8) size_ <<= 1;
        buf_.assign((size_t)size_, 0.0f);   // zeroed once here (prepare may allocate)
        mask_ = size_ - 1;
        maxDelay_ = 2.0f * fs - 8.0f;
        reset();
    }
    // no buffer clear (2 MB at 192 kHz would stall the audio thread on every patch switch): grains
    // only read samples written since the reset (written_), older positions read as silence
    void reset() {
        for (auto& g : g_) g.on = false;
        w_ = 0; acc_ = 0; written_ = 0;
        rng_.setSeed(0x5EEDC10Du);
    }
    void setPitches(const float* p, int n) {
        n_ = n < 1 ? 1 : (n > 3 ? 3 : n);
        for (int i = 0; i < n_; ++i) pitch_[i] = p[i];
    }
    // amount 0..1 (spawn rate 8..30 per second); returns stereo grain sum
    inline void process(float in, float amount, float& outL, float& outR) {
        buf_[w_] = in;
        w_ = (w_ + 1) & mask_;
        if (written_ < size_) ++written_;
        outL = outR = 0.0f;
        if (amount <= 0.0005f) { anyOn_ = anyOn_ && active(); if (!anyOn_) return; }
        else {
            acc_ += (8.0f + 22.0f * amount) / fs_;
            if (acc_ >= 1.0f) { acc_ -= 1.0f; spawn(); }
        }
        for (auto& g : g_) {
            if (!g.on) continue;
            const float u = g.t * g.invLen;              // 0..1
            const float s = synth::fastSin2Pi(0.5f * u); // sin(pi u)
            const float win = s * s;
            float d = g.d0 - (g.r - 1.0f) * g.t;         // current read delay (>= 15 ms by construction)
            if (d < 2.0f) d = 2.0f;
            if (d > maxDelay_) d = maxDelay_;
            float rp = (float)w_ - d;
            if (rp < 0) rp += (float)size_;
            const int i0 = (int)rp;
            const float f = rp - (float)i0;
            const bool valid = d + 1.0f < (float)written_;   // both taps written since the reset
            const float a = valid ? buf_[i0 & mask_] : 0.0f, b = valid ? buf_[(i0 + 1) & mask_] : 0.0f;
            const float y = (a + (b - a) * f) * win * g.gain;
            outL += y * g.pl;
            outR += y * g.pr;
            g.t += 1.0f;
            if (g.t >= g.len) g.on = false;
            if (testMinLag_ > d) testMinLag_ = d;
        }
    }
    // test hook: smallest read lag (samples) seen since the last call
    float takeMinLag() { const float v = testMinLag_; testMinLag_ = 1e9f; return v; }

private:
    struct Grain { bool on = false; float t = 0, len = 1, invLen = 1, r = 1, d0 = 0, pl = 0, pr = 0, gain = 1; };
    std::vector<float> buf_;
    int size_ = 1, mask_ = 0, w_ = 0, n_ = 2, written_ = 0;
    float fs_ = 48000, acc_ = 0, maxDelay_ = 1000, pitch_[3] = {1, 2, 2};
    float testMinLag_ = 1e9f;
    bool anyOn_ = false;
    Grain g_[kGrains];
    synth::Rng rng_{0x5EEDC10Du};
    bool active() const { for (const auto& g : g_) if (g.on) return true; return false; }
    void spawn() {
        for (auto& g : g_) {
            if (g.on) continue;
            g.on = true; anyOn_ = true;
            g.t = 0;
            g.len = (0.08f + 0.14f * rng_.uniform()) * fs_;
            g.invLen = 1.0f / g.len;
            g.r = pitch_[(int)(rng_.uniform() * (float)n_) % n_];
            const float start = (0.03f + 0.57f * rng_.uniform()) * fs_;
            const float need = (g.r - 1.0f) * g.len + 0.015f * fs_;
            g.d0 = start > need ? start : need;
            if (g.r < 1.0f) {   // slower grains drift away from the write head; keep them in the buffer
                const float maxStart = maxDelay_ - (1.0f - g.r) * g.len;
                if (g.d0 > maxStart) g.d0 = maxStart;
            }
            const float pan = 0.8f * rng_.bipolar();
            g.pl = std::sqrt(0.5f * (1.0f - pan));
            g.pr = std::sqrt(0.5f * (1.0f + pan));
            g.gain = 0.55f;
            return;
        }
    }
};

// ------------------------------------------------------------------ ECHO (stereo / ping-pong)
// synth::StereoDelay re-implemented locally (same sound) with an O(1) reset: StereoDelay::reset() clears
// both whole lines (4 MB at 192 kHz), which stalled the audio thread on every patch switch. Here the
// lines read as silence beyond the samples written since the reset (written_), so nothing is cleared.
class EchoDelay {
public:
    void prepare(float fs, float maxSec) {
        fs_ = fs;
        maxSamples_ = (int)(fs * maxSec);
        int n = 8;
        while (n < maxSamples_ + 8) n <<= 1;
        l_.assign((size_t)n, 0.0f); r_.assign((size_t)n, 0.0f);
        mask_ = n - 1;
        dampL_.setCutoff(dampHz_, fs); dampR_.setCutoff(dampHz_, fs);
        hpL_.setCutoff(120.0f, fs); hpR_.setCutoff(120.0f, fs);
        timeCoef_ = 1.0f - std::exp(-1.0f / (0.08f * fs));   // 80 ms glide on time changes
        reset();
    }
    void reset() { written_ = 0; dampL_.reset(); dampR_.reset(); hpL_.reset(); hpR_.reset(); curL_ = tgtL_; curR_ = tgtR_; }
    void setTimes(float secL, float secR) {
        tgtL_ = clampf(secL * fs_, 4.0f, (float)maxSamples_);
        tgtR_ = clampf(secR * fs_, 4.0f, (float)maxSamples_);
    }
    void setFeedback(float fb) { fb_ = clampf(fb, 0.0f, 0.98f); }
    // 0 = bright (LP 16 kHz), 1 = dark (LP 1.2 kHz)
    void setDamping(float d) { dampHz_ = synth::mapExp(1.0f - clampf(d, 0.0f, 1.0f), 1200.0f, 16000.0f); dampL_.setCutoff(dampHz_, fs_); dampR_.setCutoff(dampHz_, fs_); }
    void setPingPong(bool on) { ping_ = on; }
    void setMix(float m) { mix_ = clampf(m, 0.0f, 1.0f); }
    void snapTime() { curL_ = tgtL_; curR_ = tgtR_; }

    inline void process(float& l, float& r) {
        curL_ += (tgtL_ - curL_) * timeCoef_;   // double: a float glide stops up to 15 samples short of its target
        curR_ += (tgtR_ - curR_) * timeCoef_;
        const float dl = read(l_, curL_), dr = read(r_, curR_);
        const float fl = synth::fastTanh(hpL_.hp(dampL_.lp(dl)) * fb_);
        const float fr = synth::fastTanh(hpR_.hp(dampR_.lp(dr)) * fb_);
        if (ping_) {   // mono input enters the left line; the lines feed each other
            l_[w_] = 0.5f * (l + r) + fr;
            r_[w_] = fl;
        } else {
            l_[w_] = l + fl;
            r_[w_] = r + fr;
        }
        w_ = (w_ + 1) & mask_;
        if (written_ <= mask_) ++written_;
        l = l * (1.0f - mix_) + dl * mix_;
        r = r * (1.0f - mix_) + dr * mix_;
    }

private:
    std::vector<float> l_ = std::vector<float>(8, 0.0f), r_ = std::vector<float>(8, 0.0f);
    int mask_ = 7, w_ = 0, written_ = 0, maxSamples_ = 4;
    synth::OnePole dampL_, dampR_, hpL_, hpR_;
    float fs_ = 48000, tgtL_ = 12000, tgtR_ = 12000;
    double curL_ = 12000, curR_ = 12000, timeCoef_ = 0.0003;
    float fb_ = 0.35f, dampHz_ = 6000, mix_ = 0.25f;
    bool ping_ = true;
    // 4-point Hermite read d samples back (d = 1: last written); taps older than the reset read as silence.
    // (Linear interpolation took 2 dB at 10 kHz away with every repeat.)
    inline float read(const std::vector<float>& b, double d) const {
        const int i = (int)d;
        if (i > written_) return 0.0f;   // offsets 1..written_ hold samples written since the reset
        const float f = (float)(d - (double)i);
        auto at = [&](int k) { return k >= 1 && k <= written_ ? b[(size_t)((w_ - k) & mask_)] : 0.0f; };
        const float xm1 = at(i - 1), x0 = at(i), x1 = at(i + 1), x2 = at(i + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
};

// ------------------------------------------------------------------ pitch shifter (2 heads)
class PitchShifter {
public:
    void prepare(float fs, float windowSec) {
        int n = 1;
        win_ = windowSec * fs;
        while (n < (int)win_ + 16) n <<= 1;
        buf_.assign((size_t)n, 0.0f);
        mask_ = n - 1;
        hp_.setCutoff(250.0f, fs);
        lp_.setCutoff(7000.0f, fs);
        reset();
    }
    void reset() { std::fill(buf_.begin(), buf_.end(), 0.0f); w_ = 0; d_ = 0; hp_.reset(); lp_.reset(); }
    void setRatio(float r) { step_ = 1.0f - r; }
    inline float process(float x) {
        buf_[w_] = x;
        d_ += step_;
        if (d_ >= win_) d_ -= win_;
        if (d_ < 0.0f) d_ += win_;
        float d2 = d_ + 0.5f * win_;
        if (d2 >= win_) d2 -= win_;
        const float s = synth::fastSin2Pi(0.5f * d_ / win_);   // sin(pi d / W)
        const float w1 = s * s;
        const float y = w1 * read(d_ + 2.0f) + (1.0f - w1) * read(d2 + 2.0f);
        w_ = (w_ + 1) & mask_;
        const float o = lp_.lp(hp_.hp(y));
        const float a = std::fabs(o);
        if (a > peak_) peak_ = a;
        // safety only: the loop gain is <= the RT60 gain, the clip acts on runaway levels (|o| > ~8)
        return 8.0f * synth::softClip(0.125f * o);
    }
    float takePeak() { const float p = peak_; peak_ = 0; return p; }

private:
    std::vector<float> buf_ = std::vector<float>(16, 0.0f);
    int mask_ = 15, w_ = 0;
    float win_ = 4000, d_ = 0, step_ = -1, peak_ = 0;
    synth::OnePole hp_, lp_;
    inline float read(float d) const {
        float rp = (float)w_ - d;
        const int i0 = (int)std::floor(rp);
        const float f = rp - (float)i0;
        const float a = buf_[i0 & mask_], b = buf_[(i0 + 1) & mask_];
        return a + (b - a) * f;
    }
};

// ------------------------------------------------------------------ shimmer reverb
// The shared synth::Reverb (8-line FDN, Hadamard, Jot damping, allpass-interpolated modulation)
// re-implemented locally with two additions it does not expose: a configurable input low-cut,
// and in-loop shimmer: on 2 of the 8 lines the post-damping signal s becomes (1-m) s + m PS(s),
// where PS is a gain<=1 two-head pitch shifter with in-loop HP/LP. The loop gain therefore stays
// <= the RT60 gain, so the reverb is stable by construction and RT60 keeps its meaning.
class ShimmerVerb {
public:
    static constexpr int kLines = 8;
    void prepare(float fs) {
        fs_ = fs;
        const float sr = fs / 48000.0f;
        for (int i = 0; i < kLines; ++i)
            line_[i].prepare((int)(kHallMs[i] * 0.001f * fs * 1.05f) + (int)(kModMax * sr) + 8);
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j) diff_[c][j].prepare((int)(kDiffMs[j] * 0.001f * fs * 1.1f) + 4);
        pre_.prepare((int)(fs * 0.3f) + 4);
        for (auto& p : ps_) p.prepare(fs, 0.09f);
        setLowCut(150);
        for (int i = 0; i < kLines; ++i) modIncL_[i] = kModHz[i] / fs;
        update();
        reset();
    }
    void reset() {
        for (auto& l : line_) l.clear();
        for (auto& c : diff_) for (auto& d : c) d.clear();
        pre_.clear();
        for (auto& d : absS_) d = 0.0f;
        for (auto& f : lc_) f.reset();
        for (auto& p : ps_) p.reset();
        // a reset reverb is the same reverb whatever played before (repeatable renders)
        for (auto& ph : modPh_) ph = 0.0f;
    }
    void setSize(float s) { size_ = clampf(s, 0.0f, 1.0f); update(); }
    void setDecay(float sec) { rt60_ = clampf(sec, 0.1f, 40.0f); update(); }
    void setDamping(float d) { damping_ = clampf(d, 0.0f, 1.0f); update(); }
    void setPreDelay(float sec) { preSamples_ = (int)clampf(sec * fs_, 0.0f, (float)pre_.maxDelay() - 1.0f); }
    void setLowCut(float hz) { for (auto& f : lc_) f.setCutoff(hz, fs_); }
    void setShimmer(float m, float semis) {
        shim_ = clampf(m, 0.0f, 0.5f);
        // power-normalised crossfade: a^2 + b^2 = 1 (s and PS(s) are uncorrelated)
        const float a = 1.0f - shim_, b = shim_;
        const float k = 1.0f / std::sqrt(a * a + b * b);
        shimA_ = a * k; shimB_ = b * k * 1.22f;   // 1.22: the two-head shifter loses 1.3-2.9 dB of power
        const float r = synth::semiToRatio(semis);
        for (auto& p : ps_) p.setRatio(r);
    }
    float decay() const { return rt60_; }
    // test hook: largest pitch-shifter output (before its safety clip) since the last call
    float takePsPeak() { float p = 0; for (auto& s : ps_) p = std::fmax(p, s.takePeak()); return p; }
    // test hook: modulation phase of line i (0..1)
    float modPhase(int i) const { return modPh_[i]; }

    // stereo in -> wet only
    inline void process(float inL, float inR, float& outL, float& outR) {
        pre_.write(0.5f * (inL + inR));
        const float pd = preSamples_ > 0 ? pre_.read(preSamples_) : 0.5f * (inL + inR);
        const float side = 0.5f * (inL - inR);
        float in[2] = {lc_[1].hp(lc_[0].hp(pd + side)), lc_[3].hp(lc_[2].hp(pd - side))};
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j) {
                const float d = diff_[c][j].read(diffLen_[c][j]);
                const float g = diffG_[j];
                const float v = in[c] - g * d;
                diff_[c][j].write(v);
                in[c] = d + g * v;
            }
        float y[kLines];
        const float depth = 0.6f * kModMax * (fs_ / 48000.0f);
        for (int i = 0; i < kLines; ++i) {
            // one phase per line, kept in [0, 1): a single seconds accumulator lost float precision and
            // stopped advancing after a few minutes (the modulation froze, tails went metallic)
            modPh_[i] += modIncL_[i];
            if (modPh_[i] >= 1.0f) modPh_[i] -= 1.0f;
            const float m = depth * (0.5f + 0.5f * synth::fastSin2Pi(modPh_[i] + 0.125f * (float)i));
            // 6-point Lagrange instead of the first-order allpass of 1.0: that one crackled at every sample it crossed
            const float d = len_[i] - m;
            const int n = (int)d;
            y[i] = line_[i].readLagrange6(n, d - (float)n);
        }
        float wl = 0, wr = 0;
        for (int i = 0; i < kLines; ++i) { wl += kOutL[i] * y[i]; wr += kOutR[i] * y[i]; }
        outL = wl * 0.35f; outR = wr * 0.35f;
        float v[kLines];
        for (int i = 0; i < kLines; ++i) {
            absS_[i] = synth::flushDenorm(y[i] + (absS_[i] - y[i]) * absB_[i]);
            v[i] = absS_[i] * gain_[i];
        }
        if (shim_ > 0.0005f) {
            for (int k = 0; k < kShim; ++k) {
                const int i = kShimLines[k];
                v[i] = shimA_ * v[i] + shimB_ * ps_[k].process(v[i]);
            }
        }
        hadamard8(v);
        for (int i = 0; i < kLines; ++i) {
            const float inj = (i & 1) ? in[1] : in[0];
            line_[i].write(synth::flushDenorm(v[i] + inj * kInSign[i]));
        }
    }

private:
    static constexpr float kHallMs[kLines] = {41.3f, 47.9f, 55.7f, 63.1f, 71.9f, 79.3f, 89.1f, 99.7f};
    static constexpr float kDiffMs[4] = {4.77f, 3.59f, 12.73f, 9.31f};
    static constexpr float kModHz[kLines] = {0.31f, 0.43f, 0.57f, 0.71f, 0.37f, 0.49f, 0.63f, 0.83f};
    static constexpr float kModMax = 14.0f;
    static constexpr float kOutL[kLines] = {1, -1, 1, -1, 1, 1, -1, -1};
    static constexpr float kOutR[kLines] = {1, 1, -1, -1, -1, 1, 1, -1};
    static constexpr float kInSign[kLines] = {1, 1, -1, 1, 1, -1, -1, -1};
    static constexpr int kShim = 2;                  // shifters on 2 of 8 lines: octaves build up, the body survives
    static constexpr int kShimLines[kShim] = {0, 5};

    synth::DelayLine line_[kLines];
    synth::DelayLine diff_[2][4];
    synth::DelayLine pre_;
    PitchShifter ps_[kShim];
    synth::OnePole lc_[4];
    float absS_[kLines] = {}, absB_[kLines] = {};
    float len_[kLines] = {}, gain_[kLines] = {};
    int diffLen_[2][4] = {};
    float diffG_[4] = {0.75f, 0.75f, 0.625f, 0.625f};
    float fs_ = 48000, size_ = 0.7f, rt60_ = 3.0f, damping_ = 0.3f, shim_ = 0, shimA_ = 1, shimB_ = 0;
    float modPh_[kLines] = {}, modIncL_[kLines] = {};
    int preSamples_ = 0;

    void update() {
        const float scale = 0.35f + 0.65f * size_;
        const float sr = fs_ / 48000.0f;
        const float hfRatio = synth::mapExp(1.0f - damping_, 0.06f, 1.0f);
        for (int i = 0; i < kLines; ++i) {
            const float L = kHallMs[i] * 0.001f * fs_ * scale;
            len_[i] = L + kModMax * sr;
            const float Leff = len_[i] - 0.5f * 0.6f * kModMax * sr;
            const float g = std::pow(10.0f, -3.0f * Leff / (rt60_ * fs_));
            const float gh = std::pow(10.0f, -3.0f * Leff / (rt60_ * hfRatio * fs_));
            gain_[i] = g;
            absB_[i] = (g - gh) / (g + gh);
        }
        const float g = 0.45f + 0.35f * 0.85f;
        diffG_[0] = diffG_[1] = g; diffG_[2] = diffG_[3] = g * 0.83f;
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j)
                diffLen_[c][j] = (int)(kDiffMs[j] * 0.001f * fs_ * (c ? 1.07f : 1.0f) * (0.6f + 0.4f * size_));
    }
    static inline void hadamard8(float* v) {
        for (int h = 1; h < 8; h <<= 1)
            for (int i = 0; i < 8; i += h << 1)
                for (int j = i; j < i + h; ++j) {
                    const float a = v[j], b = v[j + h];
                    v[j] = a + b; v[j + h] = a - b;
                }
        const float s = 0.35355339f;
        for (int i = 0; i < 8; ++i) v[i] *= s;
    }
};

// ------------------------------------------------------------------ hall reverb (ERA = MODERN)
// The same structure as ShimmerVerb with 16 lines instead of 8 (twice the modes: an even, dense tail instead of single
// ringing notes), six early reflections per side for depth, and a calmer shimmer (four shifters that splice where the
// signal repeats). Decay, damping, size and level match ShimmerVerb.
class HallVerb {
public:
    static constexpr int kLines = 16;
    void prepare(float fs) {
        fs_ = fs;
        const float sr = fs / 48000.0f;
        for (int i = 0; i < kLines; ++i)
            line_[i].prepare((int)(kMs[i] * 0.001f * fs * 1.05f) + (int)(kModMax * sr) + 12);
        for (int c = 0; c < 2; ++c) {
            for (int j = 0; j < 4; ++j) diff_[c][j].prepare((int)(kDiffMs[j] * 0.001f * fs * 1.1f) + 4);
            pre_[c].prepare((int)(fs * 0.4f) + 4);
            early_[c].setCutoff(7000.0f, fs);
        }
        for (int k = 0; k < kShim; ++k) ps_[k].prepare(fs, kWin[k]);
        setLowCut(150);
        update();
        reset();
    }
    void reset() {
        for (auto& l : line_) l.clear();
        for (auto& c : diff_) for (auto& d : c) d.clear();
        for (auto& p : pre_) p.clear();
        for (auto& d : absS_) d = 0.0f;
        for (auto& f : lc_) f.reset();
        for (auto& f : early_) f.reset();
        for (auto& p : ps_) p.reset();
        for (int i = 0; i < kLines; ++i) { modPh_[i] = (float)((i * 7) % kLines) / (float)kLines; mod_[i] = modAt(i); }
        modCount_ = 0;
    }
    void setSize(float s) { size_ = clampf(s, 0.0f, 1.0f); update(); }
    void setDecay(float sec) { rt60_ = clampf(sec, 0.1f, 40.0f); update(); }
    void setDamping(float d) { damping_ = clampf(d, 0.0f, 1.0f); update(); }
    void setPreDelay(float sec) { preSamples_ = (int)clampf(sec * fs_, 0.0f, 0.3f * fs_); update(); }
    void setLowCut(float hz) { for (auto& f : lc_) f.setCutoff(hz, fs_); }
    void setShimmer(float m, float semis) {
        shim_ = clampf(m, 0.0f, 0.5f);
        const float a = 1.0f - shim_, b = shim_;
        const float k = 1.0f / std::sqrt(a * a + b * b);
        shimA_ = a * k; shimB_ = b * k * kShimGain;
        const float r = synth::semiToRatio(semis);
        for (auto& p : ps_) p.setRatio(r);
    }
    float takePsPeak() { float p = 0; for (auto& s : ps_) p = std::fmax(p, s.takePeak()); return p; }

    // stereo in -> wet only
    inline void process(float inL, float inR, float& outL, float& outR) {
        pre_[0].write(inL); pre_[1].write(inR);
        float in[2] = {lc_[1].hp(lc_[0].hp(pre_[0].read(preSamples_ + 1))), lc_[3].hp(lc_[2].hp(pre_[1].read(preSamples_ + 1)))};
        float er[2];
        for (int c = 0; c < 2; ++c) {
            float e = 0;
            for (int k = 0; k < kEarly; ++k) e += kEarlyG[k] * pre_[(k + c) & 1].read(earlyLen_[c][k]);
            er[c] = early_[c].lp(e);
            for (int j = 0; j < 4; ++j) {
                const float d = diff_[c][j].read(diffLen_[c][j]);
                const float g = diffG_[j];
                const float v = in[c] - g * d;
                diff_[c][j].write(v);
                in[c] = d + g * v;
            }
        }
        if (--modCount_ < 0) {   // the modulation runs in steps of 16 samples, ramped in between
            modCount_ = kModBlock - 1;
            for (int i = 0; i < kLines; ++i) {
                modPh_[i] += kModHz[i] * (float)kModBlock / fs_;
                if (modPh_[i] >= 1.0f) modPh_[i] -= 1.0f;
                modStep_[i] = (modAt(i) - mod_[i]) * (1.0f / (float)kModBlock);
            }
        }
        float y[kLines], v[kLines];
        float wl = 0, wr = 0;
        for (int i = 0; i < kLines; ++i) {
            mod_[i] += modStep_[i];
            const float p = lenF_[i] - mod_[i];       // > 0
            const int n = (int)p;
            y[i] = line_[i].readLagrange6(lenI_[i] + n, p - (float)n);
            wl += kOutL[i] * y[i]; wr += kOutR[i] * y[i];
            absS_[i] = synth::flushDenorm(y[i] + (absS_[i] - y[i]) * absB_[i]);
            v[i] = absS_[i] * gain_[i];
        }
        // a little of the other side (correlation 0.2): a sparse high note lost up to 3.7 dB in mono
        const float a = wl * kOutGain + er[0], b = wr * kOutGain + er[1];
        outL = 0.995f * a + 0.1f * b; outR = 0.995f * b + 0.1f * a;
        if (shim_ > 0.0005f)
            for (int k = 0; k < kShim; ++k) {
                const int i = kShimLines[k];
                v[i] = shimA_ * v[i] + shimB_ * ps_[k].process(v[i]);
            }
        for (int h = 1; h < kLines; h <<= 1)
            for (int i = 0; i < kLines; i += h << 1)
                for (int j = i; j < i + h; ++j) {
                    const float a = v[j], b = v[j + h];
                    v[j] = a + b; v[j + h] = a - b;
                }
        for (int i = 0; i < kLines; ++i)
            line_[i].write(synth::flushDenorm(0.25f * v[i] + in[i & 1] * kInSign[i]));
    }

private:
    // Pitch shifter with one read head. Near the end of its window it crossfades (25 ms) to a second position where the
    // recent signal looks the same (best match over 8 ms), so a held tone keeps its level: the two fixed heads of the
    // older shifter beat against each other (3-5 dB of flutter on a single note).
    class Shifter {
    public:
        void prepare(float fs, float windowSec) {
            win_ = windowSec * fs;
            fade_ = 0.025f * fs;
            fadeInc_ = 1.0f / fade_;
            stride_ = std::max(1, (int)(fs / 12000.0f));
            span_ = (int)(0.008f * fs);
            line_.prepare((int)(win_ + fade_) + span_ + kPoints * stride_ + 16);
            hp_.setCutoff(250.0f, fs); lp_.setCutoff(7000.0f, fs);
            reset();
        }
        void reset() { line_.clear(); d_ = 0.5 * (double)win_; d2_ = d_; x_ = -1.0f; hp_.reset(); lp_.reset(); }
        void setRatio(float r) { step_ = 1.0 - (double)r; }
        inline float process(float x) {
            line_.write(x);
            d_ += step_;
            float y;
            if (x_ < 0.0f) {
                y = read(d_);
                const double reserve = 8.0 + (double)fade_ * std::fabs(step_);
                if (step_ < 0.0 ? d_ < reserve : d_ > (double)win_) splice(reserve);
            } else {
                d2_ += step_;
                const float s = synth::fastSin2Pi(0.25f * x_), w = s * s;
                y = (1.0f - w) * read(d_) + w * read(d2_);
                x_ += fadeInc_;
                if (x_ >= 1.0f) { d_ = d2_; x_ = -1.0f; }
            }
            const float o = lp_.lp(hp_.hp(y));
            const float a = std::fabs(o);
            if (a > peak_) peak_ = a;
            return 8.0f * synth::softClip(0.125f * o);       // safety only, see PitchShifter
        }
        float takePeak() { const float p = peak_; peak_ = 0; return p; }

    private:
        static constexpr int kPoints = 96;
        synth::DelayLine line_;
        synth::OnePole hp_, lp_;
        double d_ = 1000, d2_ = 1000, step_ = 0;     // read delays in samples
        float win_ = 4000, fade_ = 1200, fadeInc_ = 0.001f, x_ = -1, peak_ = 0;
        int stride_ = 4, span_ = 384;
        inline float read(double d) const { const int i = (int)d; return line_.readHermite(i, (float)(d - (double)i)); }
        void splice(double reserve) {
            const int from = (int)d_, base = step_ < 0.0 ? (int)win_ : (int)reserve;
            float ref[kPoints];
            for (int i = 0; i < kPoints; ++i) ref[i] = line_.read(from + i * stride_);
            auto match = [&](int k) {
                float c = 0, e = 1e-9f;
                for (int i = 0; i < kPoints; ++i) { const float v = line_.read(base + k + i * stride_); c += v * ref[i]; e += v * v; }
                return c > 0.0f ? c * c / e : 0.0f;
            };
            int best = 0;
            float bv = -1.0f;
            for (int k = 0; k < span_; k += stride_) { const float v = match(k); if (v > bv) { bv = v; best = k; } }
            const int mid = best;
            for (int k = std::max(0, mid - stride_ + 1); k < mid + stride_; ++k) { const float v = match(k); if (v > bv) { bv = v; best = k; } }
            d2_ = (double)(base + best) + (d_ - (double)from);
            x_ = 0.0f;
        }
    };

    static constexpr float kMs[kLines] = {31.3f, 34.7f, 38.9f, 43.1f, 47.7f, 52.9f, 58.1f, 63.7f,
                                          69.1f, 75.5f, 81.7f, 88.3f, 95.9f, 104.3f, 113.9f, 125.3f};
    static constexpr float kDiffMs[4] = {4.77f, 3.59f, 12.73f, 9.31f};
    static constexpr float kModHz[kLines] = {0.31f, 0.43f, 0.57f, 0.71f, 0.37f, 0.49f, 0.63f, 0.83f,
                                             0.29f, 0.41f, 0.53f, 0.67f, 0.34f, 0.46f, 0.61f, 0.77f};
    static constexpr float kModMax = 14.0f;
    static constexpr int kModBlock = 16;
    static constexpr float kOutL[kLines] = {1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1, -1, -1, 1, -1};
    static constexpr float kOutR[kLines] = {1, 1, -1, -1, -1, 1, 1, -1, -1, 1, 1, -1, -1, 1, 1, -1};
    static constexpr float kInSign[kLines] = {1, 1, -1, 1, 1, -1, -1, -1, 1, -1, 1, 1, -1, 1, -1, -1};
    static constexpr float kOutGain = 0.35f * 0.70710678f;    // twice the lines
    static constexpr int kShim = 4;
    static constexpr int kShimLines[kShim] = {0, 5, 10, 15};
    static constexpr float kWin[kShim] = {0.083f, 0.109f, 0.095f, 0.123f};
    static constexpr float kShimGain = 1.12f;
    static constexpr int kEarly = 6;
    static constexpr float kEarlyMs[2][kEarly] = {{7.9f, 15.1f, 23.3f, 33.7f, 45.1f, 58.3f}, {9.7f, 17.9f, 26.9f, 37.3f, 49.9f, 62.3f}};
    static constexpr float kEarlyG[kEarly] = {0.20f, -0.17f, 0.15f, 0.13f, -0.11f, 0.09f};

    synth::DelayLine line_[kLines], diff_[2][4], pre_[2];
    Shifter ps_[kShim];
    synth::OnePole lc_[4], early_[2];
    float absS_[kLines] = {}, absB_[kLines] = {}, gain_[kLines] = {}, lenF_[kLines] = {};
    int lenI_[kLines] = {}, diffLen_[2][4] = {}, earlyLen_[2][kEarly] = {};
    float diffG_[4] = {0.75f, 0.75f, 0.625f, 0.625f};
    float fs_ = 48000, size_ = 0.7f, rt60_ = 3.0f, damping_ = 0.3f, shim_ = 0, shimA_ = 1, shimB_ = 0;
    float modPh_[kLines] = {}, mod_[kLines] = {}, modStep_[kLines] = {};
    int preSamples_ = 0, modCount_ = 0;

    // samples the read tap of line i moves towards the write head
    float modAt(int i) const { return 0.6f * kModMax * (fs_ / 48000.0f) * (0.5f + 0.5f * synth::fastSin2Pi(modPh_[i])); }
    void update() {
        const float scale = 0.35f + 0.65f * size_, sr = fs_ / 48000.0f;
        const float hfRatio = synth::mapExp(1.0f - damping_, 0.06f, 1.0f);
        for (int i = 0; i < kLines; ++i) {
            const float len = kMs[i] * 0.001f * fs_ * scale + kModMax * sr;
            const int k = (int)(0.6f * kModMax * sr) + 1;
            lenI_[i] = (int)len - k;
            lenF_[i] = len - (float)(int)len + (float)k;
            const float leff = len - 0.3f * kModMax * sr;
            const float g = std::pow(10.0f, -3.0f * leff / (rt60_ * fs_));
            const float gh = std::pow(10.0f, -3.0f * leff / (rt60_ * hfRatio * fs_));
            gain_[i] = g;
            absB_[i] = (g - gh) / (g + gh);
        }
        const float g = 0.45f + 0.35f * 0.85f;
        diffG_[0] = diffG_[1] = g; diffG_[2] = diffG_[3] = g * 0.83f;
        for (int c = 0; c < 2; ++c) {
            for (int j = 0; j < 4; ++j)
                diffLen_[c][j] = (int)(kDiffMs[j] * 0.001f * fs_ * (c ? 1.07f : 1.0f) * (0.6f + 0.4f * size_));
            for (int k = 0; k < kEarly; ++k)
                earlyLen_[c][k] = preSamples_ + 1 + (int)(kEarlyMs[c][k] * 0.001f * fs_ * (0.4f + 0.6f * size_));
        }
    }
};

// ------------------------------------------------------------------ output limiter
// peak limiter at -1 dBFS (0.5 ms attack, 120 ms release), then a soft clip to |y| <= 0.944 (-0.5 dBFS)
class Limiter {
public:
    void prepare(float fs) {
        att_ = 1.0f - std::exp(-1.0f / (0.0005f * fs));
        rel_ = 1.0f - std::exp(-1.0f / (0.120f * fs));
        reset();
    }
    void reset() { g_ = 1.0f; }
    void setCeiling(float gain) { out_ = gain; in_ = 1.0f / gain; }   // moves the whole curve; what stays below it does not change
    inline void process(float& l, float& r) {
        l *= in_; r *= in_;
        const float pk = std::fmax(std::fabs(l), std::fabs(r));
        const float thr = 0.891f;   // -1 dBFS
        const float target = pk > thr ? thr / pk : 1.0f;
        g_ += (target - g_) * (target < g_ ? att_ : rel_);
        l = clip(l * g_) * out_;
        r = clip(r * g_) * out_;
    }
    float gain() const { return g_; }

private:
    float att_ = 0.04f, rel_ = 0.0002f, g_ = 1.0f, in_ = 1.0f, out_ = 1.0f;
    static inline float clip(float x) {
        // linear to 0.86, smooth knee to 0.944 (-0.5 dBFS)
        const float a = std::fabs(x);
        if (a <= 0.86f) return x;
        const float over = a - 0.86f;
        const float y = 0.86f + 0.084f * synth::fastTanh(over / 0.084f);
        return x < 0 ? -y : y;
    }
};

} // namespace epoch
