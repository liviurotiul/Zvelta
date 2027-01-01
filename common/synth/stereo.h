#pragma once
// synth/stereo.h - StereoWidener: width that survives mono.
//
// Works on mid / side and only ever touches the side, so (L + R) / 2 of the output is exactly (L + R) / 2
// of the input: no comb filtering and no level change when the mix is folded to mono.
//   setWidth(w)     scales the existing side: 0 = mono, 1 = unchanged, 2 = extra wide
//   setSpread(s)    makes a side signal from the mid (four short all-passes): turns a mono synth into
//                   stereo, 0..1. 0.3-0.5 is a natural width
//   setBassMono(hz) no side below this frequency (default 120 Hz, 0 = off)
// prepare() allocates. With width 1, spread 0 and bassMono 0 the output is the input.
#include <cmath>
#include "synth/util.h"
#include "synth/filters_va.h"
#include "synth/effects.h"

namespace synth {

class StereoWidener {
public:
    void prepare(float fs) {
        fs_ = fs;
        for (int i = 0; i < 4; ++i) { ap_[i].prepare((int)(kMs[i] * 0.001f * fs) + 4); len_[i] = (int)(kMs[i] * 0.001f * fs) | 1; }
        glide_ = 1.0f - std::exp(-1.0f / (0.02f * fs));
        lp_.setCutoff(9000.0f, fs);
        setBassMono(bassHz_);
        reset();
    }
    void reset() { for (auto& a : ap_) a.clear(); hp1_.reset(); hp2_.reset(); lp_.reset(); w_ = width_; s_ = spread_; }
    void setWidth(float w) { width_ = clampf(w, 0.0f, 2.0f); }
    void setSpread(float s) { spread_ = clampf(s, 0.0f, 1.0f); }
    void setBassMono(float hz) {
        bassHz_ = clampf(hz, 0.0f, 1000.0f);
        if (bassHz_ > 0.0f) { hp1_.setCutoff(bassHz_, fs_); hp2_.setCutoff(bassHz_, fs_); }
    }
    inline void process(float& l, float& r) {
        w_ += (width_ - w_) * glide_;
        s_ += (spread_ - s_) * glide_;
        const float m = 0.5f * (l + r);
        float x = m;
        for (int i = 0; i < 4; ++i) {
            const float d = ap_[i].read(len_[i]), v = flushDenorm(x - 0.62f * d);
            ap_[i].write(v);
            x = d + 0.62f * v;
        }
        float side = 0.5f * (l - r) * w_ + 1.2f * s_ * lp_.lp(x);
        if (bassHz_ > 0.0f) side = hp2_.hp(hp1_.hp(side));
        l = m + side; r = m - side;
    }
private:
    static constexpr float kMs[4] = {1.31f, 2.17f, 3.79f, 5.93f};
    DelayLine ap_[4];
    int len_[4] = {1, 1, 1, 1};
    OnePole hp1_, hp2_, lp_;
    float fs_ = 48000, width_ = 1, spread_ = 0, bassHz_ = 120, glide_ = 0.001f, w_ = 1, s_ = 0;
};

} // namespace synth
