#pragma once
// synth/meter.h - MeterTap: level follower on the audio thread, readable from the GUI without locks.
//
//    audio:  tap.prepare(fs);             tap.push(outL, outR, n);        // once per block
//    GUI:    float v = tap.level();       // 0..1+, fast attack / smooth release: VU, glow, wobble
//            float p = tap.peak();        // peak with 1 s hold, then falling: clip lamp, peak tick
//            if (tap.takeOnsets()) ...    // number of transients since the last call: flash, bounce
//
// All ballistics are in seconds, independent of block size and sample rate. The GUI side may poll at
// any frame rate and never writes anything but the onset counter.
#include <atomic>
#include <cmath>
#include "synth/util.h"

namespace synth {

class MeterTap {
public:
    void prepare(float fs) { fs_ = fs; reset(); }
    // attack / release time constants in ms
    void setBallistics(float attackMs, float releaseMs) { att_ = attackMs * 0.001f; rel_ = releaseMs * 0.001f; }
    void reset() {
        env_ = fast_ = slow_ = pk_ = 0; hold_ = 0; armed_ = true;
        level_.store(0, std::memory_order_relaxed); peak_.store(0, std::memory_order_relaxed);
        onsets_.store(0, std::memory_order_relaxed);
    }
    // r may be null (mono)
    void push(const float* l, const float* r, int n) {
        for (int i = 0; i < n; i += kChunk) {
            const int c = n - i < kChunk ? n - i : kChunk;
            float p = 0;
            for (int k = i; k < i + c; ++k) { p = maxAbs(p, l[k]); if (r) p = maxAbs(p, r[k]); }
            step(p, (float)c / fs_);
        }
        publish();
    }
    // the same for one value covering n samples (gain reduction, envelope, filter activity...)
    void pushValue(float v, int n) { step(maxAbs(0.0f, v), (float)n / fs_); publish(); }

    float level() const { return level_.load(std::memory_order_relaxed); }
    float peak() const { return peak_.load(std::memory_order_relaxed); }
    int takeOnsets() { return onsets_.exchange(0, std::memory_order_relaxed); }

private:
    static constexpr int kChunk = 32;
    float fs_ = 48000, att_ = 0.003f, rel_ = 0.18f;
    float env_ = 0, fast_ = 0, slow_ = 0, pk_ = 0, hold_ = 0;
    bool armed_ = true;
    std::atomic<float> level_{0.0f}, peak_{0.0f};
    std::atomic<int> onsets_{0};

    static inline float maxAbs(float p, float x) { const float a = std::fabs(x); return a > p ? a : p; }   // NaN is ignored
    void step(float p, float dt) {
        if (p > 100.0f) p = 100.0f;
        env_ += (p - env_) * (1.0f - std::exp(-dt / (p > env_ ? att_ : rel_)));
        // onset: a fast envelope runs well ahead of a slow one; re-arm when it has fallen back
        fast_ += (p - fast_) * (1.0f - std::exp(-dt / (p > fast_ ? 0.001f : 0.03f)));
        slow_ += (p - slow_) * (1.0f - std::exp(-dt / 0.08f));
        if (armed_ && fast_ > 0.01f && fast_ > 1.6f * slow_) { armed_ = false; onsets_.fetch_add(1, std::memory_order_relaxed); }
        else if (fast_ < 1.1f * slow_ || fast_ < 0.005f) armed_ = true;
        if (p >= pk_) { pk_ = p; hold_ = 1.0f; }
        else if ((hold_ -= dt) <= 0) { hold_ = 0; pk_ += (p - pk_) * (1.0f - std::exp(-dt / 0.25f)); }
    }
    void publish() {
        level_.store(env_ > 1e-5f ? env_ : 0.0f, std::memory_order_relaxed);
        peak_.store(pk_ > 1e-5f ? pk_ : 0.0f, std::memory_order_relaxed);
    }
};

} // namespace synth
