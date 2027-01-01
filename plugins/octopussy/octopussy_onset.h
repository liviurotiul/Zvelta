#pragma once
// Note-start detector (v1.2). It works on the mono analysis signal (44.1 .. 56 kHz) and may take its time:
// the octave is played 150 ms late, so a decision 10-20 ms after the pick is still early.
//
// Two rules look at 2 ms blocks:
//  level     the peak of the last 30 ms is 4 dB above the 30 ms before (v1.0 rule: every hit after a gap or a
//            palm mute). New in v1.2: the spectrum has to rise too. Beating chords only swell, they are not picked.
//  spectrum  the level of most of 20 log bands (200 Hz .. 9 kHz) jumps at the same moment. This finds the next
//            pick while the last note still rings, where the peak level hardly changes.
// A hit is confirmed 16 ms later: if the sound has collapsed by then it was the click of a hand muting the strings,
// not a note. Its position comes from the highs (> 1.5 kHz), where a pick stands out most.
// With STEREO it listens to both channels: levels are the louder one, band energies the mean of both. Swapping the
// inputs changes nothing, and two equal channels give exactly the mono result.
// The comparison spans (30 ms, 12 .. 30 ms) are longer than the period of a low power chord, so its pulses do not
// look like picks. Thresholds were tuned on clean and distorted guitar.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "dsp/fft.h"
#include "dsp/filters.h"

namespace octo {

class OnsetDetector {
public:
    void prepare(double fs) {
        fs_ = fs;
        block_ = std::max(16, (int)(0.002 * fs));
        nfft_ = 128;
        while (nfft_ < 0.0085 * fs) nfft_ *= 2;     // 512 points at 48 kHz: 10.7 ms
        fft_.init(nfft_);
        buf_.assign(nfft_, {0.f, 0.f});
        win_.resize(nfft_);
        for (int i = 0; i < nfft_; ++i) win_[i] = (float)(0.5 - 0.5 * std::cos(6.283185307179586 * i / nfft_));
        ring_ = nfft_;
        while (ring_ < (int)(0.12 * fs)) ring_ *= 2;
        x_.assign(ring_, 0.f);
        y_.assign(ring_, 0.f);
        abs_.assign(ring_, 0.f);
        absHi_.assign(ring_, 0.f);
        hp_.hp(150.0, 0.7071, fs);
        hi_.hp(1500.0, 0.7071, fs);
        hpY_ = hp_;
        hiY_ = hi_;
        for (int b = 0; b <= kBands; ++b) {
            const int k = (int)std::lround(200.0 * std::pow(9000.0 / 200.0, (double)b / kBands) * nfft_ / fs);
            edge_[b] = std::min(nfft_ / 2, std::max(b > 0 ? edge_[b - 1] + 1 : 1, k));
        }
        reset();
    }

    void reset() {
        hp_.reset();
        hi_.reset();
        hpY_.reset();
        hiY_.reset();
        two_ = false;
        std::fill(x_.begin(), x_.end(), 0.f);
        std::fill(y_.begin(), y_.end(), 0.f);
        std::fill(abs_.begin(), abs_.end(), 0.f);
        std::fill(absHi_.begin(), absHi_.end(), 0.f);
        for (int i = 0; i < kRing; ++i) {
            peak_[i] = rise_[i] = part_[i] = 0.f;
            for (float& v : bands_[i]) v = kFloorDb;
        }
        t_ = blocks_ = 0;
        blockPos_ = 0;
        blockMax_ = 0;
        armed_ = true;
        pending_ = 0;
        lastFire_ = lastPos_ = lastLoud_ = lastDiff_ = kLongAgo;
    }

    // Notes quieter than this (peak, linear) are ignored.
    void setThreshold(double lin) { thr_ = lin; }

    // How much of the last note still rang when the newest start was found: 0 = nothing (or a muted
    // chug that has died away), 1 = as loud as the new one.
    float ringing() const { return ringing_; }

    // One sample. True when a note start was found; pos = its sample index (0 = first sample after reset),
    // 3 ms before the attack.
    bool tick(double x, int64_t& pos) {
        two_ = false;
        x_[t_ & (ring_ - 1)] = y_[t_ & (ring_ - 1)] = (float)x;
        return step(std::fabs(x), std::fabs(hp_.tick(x)), std::fabs(hi_.tick(x)), pos);
    }

    // The same for two channels.
    bool tick(double x, double y, int64_t& pos) {
        if (!two_) { // up to now both channels were the mono signal
            two_ = true;
            hpY_ = hp_;
            hiY_ = hi_;
        }
        x_[t_ & (ring_ - 1)] = (float)x;
        y_[t_ & (ring_ - 1)] = (float)y;
        if (x != y) lastDiff_ = t_;
        return step(std::max(std::fabs(x), std::fabs(y)), std::max(std::fabs(hp_.tick(x)), std::fabs(hpY_.tick(y))),
                    std::max(std::fabs(hi_.tick(x)), std::fabs(hiY_.tick(y))), pos);
    }

private:
    // levels of one sample: full range, above 150 Hz, above 1.5 kHz
    bool step(double all, double a, double high, int64_t& pos) {
        const int i = (int)(t_ & (ring_ - 1));
        abs_[i] = (float)a;
        absHi_[i] = (float)high;
        if (all > 1e-7) lastLoud_ = t_;
        if (a > blockMax_) blockMax_ = a;
        ++t_;
        if (++blockPos_ < block_) return false;
        blockPos_ = 0;
        peak_[blocks_ & kMask] = (float)blockMax_;
        blockMax_ = 0;
        analyse();
        ++blocks_;
        return decide(pos);     // (what lies before the first sample counts as silence)
    }

    static constexpr int kBands = 20, kRing = 64, kMask = kRing - 1;
    static constexpr int kWin = 15;                 // blocks per comparison window of the level rule: 30 ms
    static constexpr int kSkip = 6, kRef = 9;       // spectrum rule: now against the maximum of blocks 6 .. 14 ago
    static constexpr int kConfirm = 8;              // blocks from the candidate to the decision: 16 ms
    static constexpr float kFloorDb = -80.f;
    static constexpr int64_t kLongAgo = -((int64_t)1 << 40);

    float peak(int back) const { return peak_[(blocks_ - back) & kMask]; } // 1 = the newest block
    float rise(int back) const { return rise_[(blocks_ - back) & kMask]; }
    float part(int back) const { return part_[(blocks_ - back) & kMask]; }
    float novelty(int back) const { return part(back) >= 0.4f ? rise(back) : 0.f; }
    float peakBefore(int back) const {
        float m = 0.f;
        for (int c = back + 1; c <= back + kWin; ++c) m = std::max(m, peak(c));
        return m;
    }

    // mean rise of the bands that hold sound (dB, each 0 .. 12) and the share of them that rises by more than 2 dB
    void analyse() {
        float* now = bands_[blocks_ & kMask];
        rise_[blocks_ & kMask] = part_[blocks_ & kMask] = 0.f;
        if (lastLoud_ < t_ - nfft_) {
            for (int b = 0; b < kBands; ++b) now[b] = kFloorDb;
            return;
        }
        const bool two = lastDiff_ >= t_ - nfft_;   // both channels in one transform: x + jy
        for (int i = 0; i < nfft_; ++i) {
            const int64_t s = (t_ - nfft_ + i) & (ring_ - 1);
            buf_[i] = {x_[s] * win_[i], two ? y_[s] * win_[i] : 0.f};
        }
        fft_.forward(buf_.data());
        const float scale = 16.f / ((float)nfft_ * (float)nfft_);
        float sum = 0.f;
        int up = 0, active = 0;
        for (int b = 0; b < kBands; ++b) {
            float e = 0.f;
            for (int k = edge_[b]; k < edge_[b + 1]; ++k) e += buf_[k].r * buf_[k].r + buf_[k].i * buf_[k].i;
            if (two) { // |Z(k)|^2 + |Z(-k)|^2 = 2 |X|^2 + 2 |Y|^2
                for (int k = edge_[b]; k < edge_[b + 1]; ++k) {
                    const dsp::Cf z = buf_[nfft_ - k];
                    e += z.r * z.r + z.i * z.i;
                }
                e *= 0.25f;
            }
            now[b] = 10.f * std::log10(e * scale + 1e-8f);
            float ref = kFloorDb;
            for (int d = kSkip; d < kSkip + kRef; ++d) ref = std::max(ref, bands_[(blocks_ - d) & kMask][b]);
            const float r = std::min(12.f, std::max(0.f, now[b] - ref));
            const bool sounds = now[b] > kFloorDb + 10.f;
            sum += r;
            up += sounds && r > 2.f;
            active += sounds;
        }
        active = std::max(active, kBands * 3 / 5); // a dark sound has nothing in the upper bands: do not count those
        rise_[blocks_ & kMask] = sum / active;
        part_[blocks_ & kMask] = (float)up / active;
    }

    bool decide(int64_t& pos) {
        float mNow = 0.f;
        for (int b = 1; b <= kWin; ++b) mNow = std::max(mNow, peak(b));
        const double jump = 20.0 * std::log10((mNow + 1e-9) / (peakBefore(kWin) + 1e-9));
        const int64_t since = t_ - 1 - lastFire_;
        if (pending_ == 0 && mNow > thr_) {
            bool fire = false;
            if (armed_ && jump > 4.0 && since > (int64_t)(0.032 * fs_)) {
                float r = 0.f, p = 0.f;
                for (int b = 1; b <= kWin + 2; ++b) { r = std::max(r, rise(b)); p = std::max(p, part(b)); }
                fire = p >= 0.4f && r >= 1.5f;
            }
            const float n = novelty(2);      // one block late, to see that it is a local maximum
            if (!fire && n > 3.f && n >= novelty(3) && n > novelty(1) && since > (int64_t)(0.030 * fs_)) {
                float m[51];
                for (int b = 0; b < 51; ++b) m[b] = rise(b + 2);
                std::nth_element(m, m + 25, m + 51);
                fire = n > 1.5f * m[25] + 2.f;
            }
            if (fire) {
                pending_ = kConfirm;
                before_ = peakBefore(8);
                lastFire_ = t_ - 1;
                armed_ = false;
                return false;
            }
        }
        if (!armed_ && jump < 1.5 && since > (int64_t)kWin * block_) armed_ = true; // the last rise has left the window
        if (pending_ == 0 || --pending_ > 0) return false;
        float after = 0.f;
        for (int b = 1; b <= 5; ++b) after = std::max(after, peak(b));
        if (after < 0.35f * before_) return false;
        const float r = std::min(1.f, std::max(0.f, (before_ / (after + 1e-9f) - 0.3f) / 0.5f)); // -10 .. -2 dB
        ringing_ = r * r * (3.f - 2.f * r);
        pos = std::max(std::max(locate(), (int64_t)0), lastPos_ + (int64_t)(0.010 * fs_)); // sorted, and notes at least 10 ms long
        lastPos_ = pos;
        return true;
    }

    // First sample of the attack minus a margin of 3 ms. The search ends at the block after the candidate.
    int64_t locate() const {
        const int64_t end = lastFire_ + block_ / 2, start = end - (int64_t)(0.018 * fs_);
        const int64_t margin = (int64_t)(0.003 * fs_);
        for (const std::vector<float>* h : {&absHi_, &abs_}) {
            float old = 0.f, top = 0.f; // highest level in the 26 ms before the search range, and inside it
            for (int64_t s = start - (int64_t)(0.026 * fs_); s < start; ++s) old = std::max(old, (*h)[s & (ring_ - 1)]);
            for (int64_t s = start; s < end; ++s) top = std::max(top, (*h)[s & (ring_ - 1)]);
            const float thr = std::max(1.25f * old, 0.2f * top);
            if (top > 1.5f * old)
                for (int64_t s = start; s < end; ++s)
                    if ((*h)[s & (ring_ - 1)] > thr) return s - margin;
        }
        return end - (int64_t)(0.008 * fs_) - margin; // no edge to see: where the spectrum changed
    }

    double fs_ = 48000.0, thr_ = 0.001;
    int block_ = 96, nfft_ = 512, ring_ = 0;
    dsp::FFT fft_;
    std::vector<dsp::Cf> buf_;
    std::vector<float> win_, x_, y_, abs_, absHi_;  // the last samples and their level above 150 Hz / 1.5 kHz
    dsp::SVF hp_, hi_, hpY_, hiY_;
    bool two_ = false;                              // the last sample had two channels
    int edge_[kBands + 1] = {};
    float peak_[kRing] = {}, rise_[kRing] = {}, part_[kRing] = {}, bands_[kRing][kBands] = {};
    int64_t t_ = 0, blocks_ = 0, lastFire_ = 0, lastPos_ = 0, lastLoud_ = 0, lastDiff_ = 0;
    int blockPos_ = 0;
    double blockMax_ = 0;
    float before_ = 0.f, ringing_ = 0.f;            // peak level ahead of the candidate; against the one after it
    int pending_ = 0;                               // blocks until the candidate is confirmed
    bool armed_ = true;
};

// The note starts of v1.1, found the way v1.1 found them: on the level alone, 4 dB up, then deaf for 32 ms and until the
// level stops rising. It misses a pick over a ringing note and one half of a double start. Nothing is cut or retuned by it:
// it only tells which starts had a soft start of their own in v1.1 (Octopussy::settleOnsets). It hears what v1.1 heard, the
// input at the host rate; with STEREO the louder channel.
class LevelStarts {
public:
    void prepare(double fs) {
        fs_ = fs;
        block_ = std::max(16, (int)(0.002 * fs));
        int ring = 64;
        while (ring < (int)(0.04 * fs)) ring *= 2;
        abs_.assign(ring, 0.f);
        mask_ = ring - 1;
        hpL_.hp(150.0, 0.7071, fs);
        hpR_ = hpL_;
        reset();
    }

    void reset() {
        hpL_.reset();
        hpR_.reset();
        two_ = false;
        std::fill(abs_.begin(), abs_.end(), 0.f);
        for (float& p : peak_) p = 0.f;
        t_ = blocks_ = 0;
        blockPos_ = count_ = 0;
        blockMax_ = 0;
        armed_ = true;
        lastFire_ = lastStart_ = -((int64_t)1 << 40);
    }

    void setThreshold(double lin) { thr_ = lin; }

    // Is there a start within 12 ms of this time? Ask 50 ms later: the rule can fire long after the attack.
    bool near(int64_t t) const {
        for (int j = count_ - 1; j >= 0 && j >= count_ - kRing; --j)
            if (std::abs(starts_[j % kRing] - t) <= (int64_t)(0.012 * fs_)) return true;
        return false;
    }

    void tick(double x) {
        two_ = false;
        step(std::fabs(hpL_.tick(x)));
    }

    void tick(double l, double r) {
        if (!two_) hpR_ = hpL_; // up to now both channels were the mono signal
        two_ = true;
        const double a = std::fabs(hpL_.tick(l)), b = std::fabs(hpR_.tick(r));
        step(std::max(a, b));
    }

private:
    static constexpr int kWin = 15, kPeaks = 64, kRing = 16;    // windows of 15 blocks: 30 ms

    float peak(int back) const { return peak_[(blocks_ - back) & (kPeaks - 1)]; } // 1 = the newest block
    float peakBefore(int back) const {
        float m = 0.f;
        for (int c = back + 1; c <= back + kWin; ++c) m = std::max(m, peak(c));
        return m;
    }

    void step(double a) {
        abs_[t_ & mask_] = (float)a;
        blockMax_ = std::max(blockMax_, a);
        ++t_;
        if (++blockPos_ < block_) return;
        blockPos_ = 0;
        peak_[blocks_++ & (kPeaks - 1)] = (float)blockMax_;
        blockMax_ = 0;
        if (blocks_ < 2 * kWin) return;
        float now = 0.f;
        for (int b = 1; b <= kWin; ++b) now = std::max(now, peak(b));
        const double rise = 20.0 * std::log10((now + 1e-9) / (peakBefore(kWin) + 1e-9));
        if (armed_ && rise > 4.0 && now > thr_ && t_ - lastFire_ > (int64_t)(0.032 * fs_)) {
            lastStart_ = std::max(locate(), lastStart_ + (int64_t)(0.010 * fs_));
            starts_[count_++ % kRing] = lastStart_;
            lastFire_ = t_;
            armed_ = false;
        }
        if (!armed_ && rise < 1.5) armed_ = true;
    }

    // The first block that rises almost as much as the strongest one, in it the first loud sample, minus 3 ms.
    int64_t locate() const {
        double up[kWin + 1], best = 0.0;
        for (int b = 1; b <= kWin; ++b) best = std::max(best, up[b] = (peak(b) + 1e-9) / (peakBefore(b) + 1e-9));
        int b = kWin;
        while (up[b] < 0.89 * best) --b;
        const int64_t from = t_ - (int64_t)b * block_;
        const float loud = std::max(peakBefore(b) * 1.12f, (float)thr_ * 0.5f);
        int64_t s = from - block_;
        while (s < from + block_ && abs_[s & mask_] <= loud) ++s;
        return (s < from + block_ ? s : from) - (int64_t)(0.003 * fs_);
    }

    double fs_ = 48000.0, thr_ = 0.001;
    int block_ = 96, mask_ = 0;
    std::vector<float> abs_;                        // the last samples above 150 Hz
    dsp::SVF hpL_, hpR_;
    bool two_ = false;
    float peak_[kPeaks] = {};
    int64_t t_ = 0, blocks_ = 0, lastFire_ = 0, lastStart_ = 0;
    int blockPos_ = 0, count_ = 0;
    double blockMax_ = 0;
    bool armed_ = true;
    int64_t starts_[kRing] = {};
};

} // namespace octo
