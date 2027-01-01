#pragma once
// synth/smoothing.h - BlockSmoother: parameter smoothing for engines that update coefficients at
// control rate (every 8..64 samples) and still want no zipper noise on gains.
//
//    BlockSmoother cut;  cut.prepare(fs, 15.0f);  cut.snap(std::log2(1000.0f));
//    every chunk of n samples:
//        cut.setTarget(std::log2(hz));               // log2 for frequencies, plain for gains
//        if (cut.advance(n)) filter.setCutoff(std::exp2(cut.value()));   // only while it moves
//    a gain that must be smooth inside the chunk:
//        gain.advance(n);  for (...) y *= gain.next();    // linear from the old to the new value
//
// The time constant does not depend on the chunk size or sample rate (exact exponential per
// chunk), chunks may have any length, and it lands exactly on the target, so advance() goes back to
// false and settled parameters cost nothing.
#include <cmath>
#include "synth/util.h"

namespace synth {

class BlockSmoother {
public:
    void prepare(float fs, float timeMs) { tau_ = timeMs * 0.001f * fs; lastN_ = 0; }
    void snap(float v) { target_ = cur_ = ramp_ = v; step_ = 0; dirty_ = true; }
    void snap() { snap(target_); }
    void setTarget(float t) { target_ = t; }
    float target() const { return target_; }
    // moves n samples ahead; true if the value changed (or snap() was called since the last advance)
    inline bool advance(int n) {
        ramp_ = cur_;
        if (cur_ == target_) { step_ = 0; const bool d = dirty_; dirty_ = false; return d; }
        if (n != lastN_) { lastN_ = n; k_ = tau_ > 0 ? std::exp(-(float)n / tau_) : 0.0f; }
        cur_ = target_ + (cur_ - target_) * k_;
        if (!(std::fabs(cur_ - target_) > 1e-5f * std::fmax(1.0f, std::fabs(target_)))) cur_ = target_;
        step_ = n > 0 ? (cur_ - ramp_) / (float)n : 0.0f;
        dirty_ = false;
        return true;
    }
    float value() const { return cur_; }          // value at the end of the chunk
    // per-sample value inside the chunk: n calls after advance(n) walk linearly to value()
    inline float next() { ramp_ += step_; return ramp_; }
    bool settled() const { return cur_ == target_; }
private:
    float tau_ = 480, target_ = 0, cur_ = 0, ramp_ = 0, step_ = 0, k_ = 0;
    int lastN_ = 0;
    bool dirty_ = true;
};

} // namespace synth
