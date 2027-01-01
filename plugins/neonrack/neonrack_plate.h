#pragma once
// NEON RACK plate: Dattorro's figure-of-eight plate tank, written from the paper
// (J. Dattorro, "Effect Design Part 1: Reverberator and Other Filters", JAES 45(9), 1997, Fig. 1, Tables 1-2).
// All lengths are given at the paper's 29761 Hz and scaled to the host rate. Decay is set from a target RT60.
// Every setting glides or crossfades, so a style change makes no click. BLOOM adds a second set of input diffusers,
// a longer decay and an octave-up feedback path; at 0 none of that runs.
// Allocation only in prepare(); process() is allocation-free.
#include <algorithm>
#include <cmath>
#include <vector>
#include "dsp/filters.h"

namespace neon {

// power-of-two circular buffer. read(d) = the sample pushed d pushes ago (d >= 1), so a delay of M samples is
// "y = read(M); push(x)".
struct DBuf {
    std::vector<float> b;
    int mask = 0, w = 0;
    void prepare(int maxLen) {
        int n = 1;
        while (n < maxLen + 8) n <<= 1;
        b.assign((size_t)n, 0.f);
        mask = n - 1;
        w = 0;
    }
    void clear() { std::fill(b.begin(), b.end(), 0.f); w = 0; }
    inline void push(float x) { b[(size_t)w] = x; w = (w + 1) & mask; }
    inline float read(int d) const { return b[(size_t)((w - d) & mask)]; }
    // fractional read (d >= 2), 4-point Hermite
    inline float readHermite(float d) const { return readHermite((int)d, d - (float)(int)d); }
    inline float readHermite(int i, float f) const { // for long delays, where a float has too few bits
        const float xm1 = read(i - 1), x0 = read(i), x1 = read(i + 1), x2 = read(i + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
};

// Schroeder allpass: w[n] = x[n] + g w[n-M]; y[n] = -g w[n] + w[n-M]
struct Allpass {
    DBuf d;
    int len = 1;
    float g = 0.5f;
    void prepare(int maxLen) { d.prepare(maxLen); }
    inline float tick(float x) {
        const float dl = d.read(len);
        const float w = x + g * dl;
        d.push(w);
        return dl - g * w;
    }
    inline float tickFrac(float x, float dlen) {
        const float dl = d.readHermite(dlen);
        const float w = x + g * dl;
        d.push(w);
        return dl - g * w;
    }
};

class Plate {
public:
    void prepare(double fs) {
        fs_ = fs;
        k_ = fs / 29761.0;
        auto L = [&](int n) { return std::max(2, (int)std::lround(n * k_)); };
        static const int inLen[4] = {142, 107, 379, 277};
        for (int i = 0; i < 4; ++i) { inAp_[i].len = L(inLen[i]); inAp_[i].prepare(inAp_[i].len); }
        inAp_[0].g = inAp_[1].g = 0.750f;
        inAp_[2].g = inAp_[3].g = 0.625f;
        exc_ = (float)(0.0004 * fs); // 0.40 ms peak excursion (design 3.6)
        apL1Len_ = (float)(672 * k_);
        apR1Len_ = (float)(908 * k_);
        apL1_.prepare((int)(apL1Len_ + exc_) + 4);
        apR1_.prepare((int)(apR1Len_ + exc_) + 4);
        apL1_.g = apR1_.g = -0.70f; // decay diffusion 1 (sign as in Fig. 1)
        dL1Len_ = L(4453); dL2Len_ = L(3720); dR1Len_ = L(4217); dR2Len_ = L(3163);
        apL2_.len = L(1800); apR2_.len = L(2656);
        dL1_.prepare(dL1Len_); dL2_.prepare(dL2Len_); dR1_.prepare(dR1Len_); dR2_.prepare(dR2Len_);
        apL2_.prepare(apL2_.len); apR2_.prepare(apR2_.len);
        pre_.prepare((int)(0.065 * fs) + 4);
        // Table 2 output taps
        static const int tl[7] = {266, 2974, 1913, 1996, 1990, 187, 1066};
        static const int tr[7] = {353, 3627, 1228, 2673, 2111, 335, 121};
        for (int i = 0; i < 7; ++i) { tapL_[i] = std::max(1, (int)std::lround(tl[i] * k_)); tapR_[i] = std::max(1, (int)std::lround(tr[i] * k_)); }
        hpC_ = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * 150.0 / fs));
        mCw_ = std::cos(6.283185307179586 / fs); // 1 Hz rotation
        mSw_ = std::sin(6.283185307179586 / fs);
        glide_ = (float)(1.0 - std::exp(-1.0 / (0.050 * fs)));
        preStep_ = (float)(1.0 / (0.030 * fs));
        // BLOOM: two more allpasses per tank half (different lengths left and right) and the octave-up reader
        static const double extMs[4] = {3.1, 7.3, 3.7, 8.9};
        for (int i = 0; i < 4; ++i) {
            extAp_[i].len = std::max(2, (int)std::lround(extMs[i] * 0.001 * fs));
            extAp_[i].prepare(extAp_[i].len);
            extAp_[i].g = 0.6f;
        }
        grain_ = 2 * std::max(32, (int)std::lround(kGrainMs * 0.0005 * fs));
        oct_.prepare(grain_ + 8);
        octHp_.hp(160.0, 0.7071, fs); // before the reader: 160 Hz .. 2.8 kHz comes out as 320 Hz .. 5.6 kHz
        octLp_[0].lp(2800.0, 0.5412, fs);
        octLp_[1].lp(2800.0, 1.3066, fs);
        setParams(1.2f, 10.f, 8000.f);
        reset();
    }
    void reset() {
        for (auto& a : inAp_) a.d.clear();
        apL1_.d.clear(); apR1_.d.clear(); apL2_.d.clear(); apR2_.d.clear();
        dL1_.clear(); dL2_.clear(); dR1_.clear(); dR2_.clear();
        pre_.clear();
        hpLp_ = bw_ = dampL_ = dampR_ = 0.f;
        endL_ = endR_ = 0.f;
        for (int k = 0; k < 2; ++k) { outLpL_[k].reset(); outLpR_[k].reset(); }
        clearBloom();
        lpCount_ = 0;
        snap();
        mS_ = 0.0;
        mC_ = 1.0;
        mN_ = 0;
    }
    // rt60 in s, predelay in ms, plateLP in Hz (input bandwidth; tank damping at 1.5x, output LP at min(1.25x, 11 kHz)).
    // Sets targets that process() glides to; snap() jumps (cold start).
    void setParams(float rt60, float preMs, float lpHz) {
        rt_ = rt60;
        setDecay();
        const int np = std::max(1, (int)std::lround(preMs * 0.001 * fs_));
        if (np != preLen_) { // a second predelay tap takes over in 30 ms
            if (preXf_ <= 0.f) preOld_ = preLen_;
            preLen_ = np;
            preXf_ = 1.f;
        }
        const double nyq = fs_ * 0.45;
        bwC_ = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * std::min((double)lpHz, nyq) / fs_));
        dampC_ = (float)(1.0 - std::exp(-2.0 * 3.14159265358979 * std::min(1.5 * lpHz, nyq) / fs_));
        fcT_ = std::min(std::min(1.25 * lpHz, 11000.0), nyq);
    }
    // BLOOM 0..1, already smoothed; once per control step
    void setBloom(float b) {
        if (b == bloom_) return;
        bloom_ = b;
        setDecay();
    }
    void snap() {
        decay_ = decayT_;
        dd2_ = dd2T_;
        preXf_ = 0.f;
        fc_ = fcT_;
        setOutLp();
    }
    float rt60() const { return rtEff_; }

    inline void process(float in, float& outL, float& outR) {
        // input: HP 150 Hz, predelay, bandwidth, 4 input diffusers
        hpLp_ += hpC_ * (in - hpLp_);
        const float x = in - hpLp_;
        float xd = pre_.read(preLen_);
        if (preXf_ > 0.f) {
            const float k = preXf_;
            xd += k * k * (3.f - 2.f * k) * (pre_.read(preOld_) - xd);
            preXf_ -= preStep_;
        }
        pre_.push(x);
        decay_ += glide_ * (decayT_ - decay_);
        dd2_ += glide_ * (dd2T_ - dd2_);
        apL2_.g = apR2_.g = dd2_;
        bw_ += bwC_ * (xd - bw_);
        float d = bw_;
        for (auto& a : inAp_) d = a.tick(d);
        float dL = d, dR = d;
        const bool bloom = bloom_ > 0.f;
        if (bloom) {
            bloomClean_ = false;
            const float k = std::min(1.f, 5.f * bloom_), v = d + octave() * bloom_ * kOctGain;
            dL += k * (extAp_[1].tick(extAp_[0].tick(v)) - dL);
            dR += k * (extAp_[3].tick(extAp_[2].tick(v)) - dR);
        } else if (!bloomClean_) {
            clearBloom(); // switched off: the next time starts from silence
        }

        // excursion: 1 Hz, quadrature
        {
            const double ns = mS_ * mCw_ + mC_ * mSw_, nc = mC_ * mCw_ - mS_ * mSw_;
            mS_ = ns;
            mC_ = nc;
            if (++mN_ >= 4096) { // renormalise the rotating phasor
                mN_ = 0;
                const double r = 1.0 / std::sqrt(mS_ * mS_ + mC_ * mC_);
                mS_ *= r;
                mC_ *= r;
            }
        }
        const float s = (float)mS_, c = (float)mC_;

        // left half
        const float lIn = dL + decay_ * endR_;
        const float a = apL1_.tickFrac(lIn, apL1Len_ + exc_ * s);
        const float b = dL1_.read(dL1Len_);
        dL1_.push(a);
        dampL_ += dampC_ * (b - dampL_) + 1e-18f;
        const float e = apL2_.tick(dampL_ * decay_);
        const float f = dL2_.read(dL2Len_);
        dL2_.push(e);
        // right half
        const float rIn = dR + decay_ * endL_;
        const float a2 = apR1_.tickFrac(rIn, apR1Len_ + exc_ * c);
        const float b2 = dR1_.read(dR1Len_);
        dR1_.push(a2);
        dampR_ += dampC_ * (b2 - dampR_) + 1e-18f;
        const float e2 = apR2_.tick(dampR_ * decay_);
        const float f2 = dR2_.read(dR2Len_);
        dR2_.push(e2);
        endL_ = f;
        endR_ = f2;

        // Table 2 taps (node24_30 = dL1, node31_33 = apL2, node33_39 = dL2, node48_54 = dR1, node55_59 = apR2,
        // node59_63 = dR2)
        float yL = dR1_.read(tapL_[0]) + dR1_.read(tapL_[1]) - apR2_.d.read(tapL_[2]) + dR2_.read(tapL_[3])
                   - dL1_.read(tapL_[4]) - apL2_.d.read(tapL_[5]) - dL2_.read(tapL_[6]);
        float yR = dL1_.read(tapR_[0]) + dL1_.read(tapR_[1]) - apL2_.d.read(tapR_[2]) + dL2_.read(tapR_[3])
                   - dR1_.read(tapR_[4]) - apR2_.d.read(tapR_[5]) - dR2_.read(tapR_[6]);
        yL *= 0.6f;
        yR *= 0.6f;
        if (bloom) {
            const double t = octLp_[1].tick(octLp_[0].tick(octHp_.tick(0.5 * (yL + yR))));
            oct_.push((float)(t > 1.5 ? 1.5 : t < -1.5 ? -1.5 : t)); // bounds the feedback path whatever comes in
        }
        // output LP: 4th-order Butterworth, like the steep anti-alias filters of 80s digital reverbs. State variable
        // filters, so the gliding cutoff makes no step.
        if (++lpCount_ >= 32) {
            lpCount_ = 0;
            if (std::fabs(fcT_ - fc_) > 0.5) {
                fc_ += 32.f * glide_ * (fcT_ - fc_);
                setOutLp();
            }
        }
        double zl = yL, zr = yR;
        for (int k = 0; k < 2; ++k) {
            zl = outLpL_[k].tick(zl);
            zr = outLpR_[k].tick(zr);
        }
        outL = (float)zl;
        outR = (float)zr;
    }

private:
    static constexpr double kGrainMs = 80.0; // octave-up grains (two, half a grain apart, sin^2 windows)
    static constexpr float kOctGain = 0.55f;

    void setDecay() {
        rtEff_ = rt_ * (1.f + 1.5f * bloom_);
        // -60 dB per RT60 over the 21589-sample figure-eight (4 decay multiplies): 10^(-0.544/RT). The x1.09 factor
        // calibrates for the extra loss-free energy the allpasses hold (measured: RT came out 7-11 % long without it).
        decayT_ = (float)std::pow(10.0, -0.544 * 1.09 / std::max(0.1f, rtEff_));
        dd2T_ = std::min(0.50f, std::max(0.25f, decayT_ + 0.15f));
    }
    void setOutLp() {
        static const double qs[2] = {0.5412, 1.3066};
        for (int k = 0; k < 2; ++k) { outLpL_[k].lp(fc_, qs[k], fs_); outLpR_[k].lp(fc_, qs[k], fs_); }
    }
    void clearBloom() {
        for (auto& a : extAp_) a.d.clear();
        oct_.clear();
        octHp_.reset();
        octLp_[0].reset();
        octLp_[1].reset();
        octPh_ = 0;
        bloomClean_ = true;
    }
    // reads the band-limited tank signal at double speed
    inline float octave() {
        const int half = grain_ / 2;
        if (++octPh_ >= half) octPh_ -= half;
        const float w = 0.5f - 0.5f * (float)std::cos(3.14159265358979 * octPh_ / half); // 0 -> 1 over half a grain
        return w * oct_.read(grain_ - octPh_ + 1) + (1.f - w) * oct_.read(half - octPh_ + 1);
    }

    double fs_ = 48000.0, k_ = 1.0;
    Allpass inAp_[4], apL1_, apR1_, apL2_, apR2_;
    DBuf dL1_, dL2_, dR1_, dR2_, pre_;
    int dL1Len_ = 1, dL2Len_ = 1, dR1Len_ = 1, dR2Len_ = 1, preLen_ = 1;
    float apL1Len_ = 2.f, apR1Len_ = 2.f, exc_ = 0.f;
    int tapL_[7] = {}, tapR_[7] = {};
    float decay_ = 0.5f, decayT_ = 0.5f, dd2_ = 0.5f, dd2T_ = 0.5f, glide_ = 0.01f, rt_ = 1.2f, rtEff_ = 1.2f, bwC_ = 0.5f, dampC_ = 0.5f, hpC_ = 0.02f;
    float hpLp_ = 0, bw_ = 0, dampL_ = 0, dampR_ = 0, endL_ = 0, endR_ = 0;
    dsp::SVF outLpL_[2], outLpR_[2];
    double fc_ = 8000.0, fcT_ = 8000.0;
    int lpCount_ = 0, preOld_ = 1;
    float preXf_ = 0.f, preStep_ = 0.001f;
    // BLOOM
    Allpass extAp_[4];
    DBuf oct_;
    dsp::SVF octHp_, octLp_[2];
    int grain_ = 64, octPh_ = 0;
    float bloom_ = 0.f;
    bool bloomClean_ = true;
    double mS_ = 0, mC_ = 1, mCw_ = 1, mSw_ = 0;
    int mN_ = 0;
};

} // namespace neon
