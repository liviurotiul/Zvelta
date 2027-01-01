#pragma once
// synth/lfo.h - low-frequency oscillator, free-running or locked to the host tempo.
//
// Shapes: Sine, Triangle, SawUp, SawDown, Square, SampleHold, SmoothRandom. Output -1..1
// (use unipolar() for 0..1). Fade-in ramps the depth from 0 after retrigger() (delayed
// vibrato). Tempo sync: call beginBlock(bpm, ppq, playing) once per process() block; while the
// transport plays the phase is derived from the song position, so the LFO stays locked to the
// grid after seeking/looping. When stopped it free-runs at the tempo rate.
// syncDivision(i) gives musical lengths in beats with short names for the UI.
#include <cmath>
#include "synth/util.h"

namespace synth {

struct SyncDivision { float beats; const char* name; };
// 16 divisions, short names (<= 5 chars) for an 8-char LCD
inline const SyncDivision& syncDivision(int i) {
    static constexpr SyncDivision d[] = {
        {0.125f, "1/32"}, {1.0f / 6.0f, "1/16T"}, {0.25f, "1/16"}, {0.375f, "1/16D"},
        {1.0f / 3.0f, "1/8T"}, {0.5f, "1/8"}, {0.75f, "1/8D"}, {2.0f / 3.0f, "1/4T"},
        {1.0f, "1/4"}, {1.5f, "1/4D"}, {2.0f, "1/2"}, {3.0f, "1/2D"},
        {4.0f, "1 BAR"}, {8.0f, "2 BAR"}, {16.0f, "4 BAR"}, {32.0f, "8 BAR"}};
    const int n = (int)(sizeof(d) / sizeof(d[0]));
    return d[i < 0 ? 0 : (i >= n ? n - 1 : i)];
}
constexpr int kNumSyncDivisions = 16;

class Lfo {
public:
    enum Shape { Sine, Triangle, SawUp, SawDown, Square, SampleHold, SmoothRandom };

    void setSampleRate(float fs) { fs_ = fs; updateInc(); setFadeIn(fadeSec_); }
    void setShape(Shape s) { shape_ = s; }
    void setRateHz(float hz) { rateHz_ = hz > 0.0f ? hz : 0.0f; updateInc(); }
    // tempo sync on/off; beats = cycle length in quarter notes (see syncDivision())
    void setSync(bool on, float beats = 1.0f) { sync_ = on; beats_ = beats > 1e-3f ? beats : 1e-3f; updateInc(); }
    void setFadeIn(float sec) { fadeSec_ = sec; fadeStep_ = sec > 0.0005f ? 1.0f / (sec * fs_) : 1.0f; }
    void setPhaseOffset(float p) { offset_ = p - std::floor(p); }   // e.g. stereo / per-voice spread
    void seed(uint32_t s) { rng_.setSeed(s); }

    // restart the cycle (key-triggered LFO) and the fade-in
    void retrigger(float phase = 0.0f) { phase_ = phase - std::floor(phase); fade_ = fadeSec_ > 0.0005f ? 0.0f : 1.0f; newRandom(); }

    // host transport, once per block before processing
    void beginBlock(double bpm, double ppqPos, bool playing) {
        bpm_ = bpm > 1.0 ? (float)bpm : 120.0f;
        updateInc();
        if (sync_ && playing) {
            const double cyc = ppqPos / (double)beats_;
            double p = cyc - std::floor(cyc);
            // hosts report the song position with a rounding error. If it is a hair behind a wrap we
            // already made, stay on the new cycle: going back would draw a second random value and
            // make SampleHold / SmoothRandom jump.
            if (p > 0.999 && phase_ < 0.001) p = 0.0;
            // new cycle crossed by the jump -> keep random shapes moving
            else if (p < phase_ - 0.5) newRandom();
            phase_ = p;
        }
    }

    inline float process() {
        const float y = value();
        advance(inc_);
        if (fade_ < 1.0f) { fade_ += fadeStep_; if (fade_ > 1.0f) fade_ = 1.0f; }
        return y * fade_;
    }
    // advance n samples at once and return the value (control-rate use, e.g. every 16 samples)
    inline float tick(int n) {
        advance(inc_ * (double)n);
        if (fade_ < 1.0f) { fade_ += fadeStep_ * (float)n; if (fade_ > 1.0f) fade_ = 1.0f; }
        return value() * fade_;
    }
    static float unipolar(float v) { return 0.5f * (v + 1.0f); }
    float phase() const { return (float)phase_; }

private:
    float fs_ = 48000, rateHz_ = 1, beats_ = 1, bpm_ = 120;
    // double: a float phase runs up to 4 % off speed at 0.05 Hz / 192 kHz (inc is only a few ulps)
    double phase_ = 0, inc_ = 1.0 / 48000.0;
    float offset_ = 0;
    float fadeSec_ = 0, fade_ = 1, fadeStep_ = 1;
    float rndPrev_ = 0, rndCur_ = 0;
    bool sync_ = false;
    Shape shape_ = Sine;
    Rng rng_{0xA5A5A5u};

    void updateInc() {
        const double hz = sync_ ? ((double)bpm_ / 60.0) / (double)beats_ : (double)rateHz_;
        inc_ = hz / (double)fs_;
    }
    void newRandom() { rndPrev_ = rndCur_; rndCur_ = rng_.bipolar(); }
    inline void advance(double d) {
        phase_ += d;
        if (phase_ >= 1.0) {
            phase_ -= std::floor(phase_);
            newRandom();
        }
    }
    inline float value() const {
        float p = (float)phase_ + offset_;
        if (p >= 1.0f) p -= 1.0f;
        switch (shape_) {
        case Sine: return fastSin2Pi(p);
        case Triangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
        case SawUp: return 2.0f * p - 1.0f;
        case SawDown: return 1.0f - 2.0f * p;
        case Square: return p < 0.5f ? 1.0f : -1.0f;
        case SampleHold: return rndCur_;
        default: {   // smooth random: cosine interpolation between successive random values
            const float t = 0.5f - 0.5f * fastSin2Pi((float)phase_ * 0.5f + 0.25f);
            return rndPrev_ + (rndCur_ - rndPrev_) * t;
        }
        }
    }
};

} // namespace synth
