#pragma once
// synth/variation.h - the small imperfections that make a digital synth sound like hardware.
//
//  VoiceVariation : one per voice. A fixed character per voice (component tolerances), a new small
//                   offset for every note (the capacitor never starts at the same charge) and a slow
//                   drift (temperature). Everything scales with setAmount(): 0 = perfectly digital,
//                   0.3 = well-kept analog, 1 = needs a service.
//                   prepare(fs, seed) allocates nothing; same seed = same voice, so renders repeat.
//        v.prepare(fs, voiceIndex);  v.setAmount(0.3f);
//        on note:            v.noteOn();
//        every n samples:    v.tick(n);
//        pitch  += v.cents() * 0.01f;    // within +-12 cents at amount 1
//        cutoff *= v.cutoffMul();        // +-8 %
//        attack, decay *= v.timeMul();   // +-10 %, read at note on
//        gain   *= v.gainMul();          // +-0.7 dB
//        pan    += 0.2f * v.pan();       // -1..1, not scaled by the amount
//        pulse width / wavetable position += v.shape() * 0.02f;   // -1..1 slow wander, scaled by amount
//  ColorNoise     : white / pink / brown and everything between (setTilt in dB per octave), with
//                   the same loudness and colour at every sample rate. synth::Noise gets 6 dB quieter in the
//                   audio band at 192 kHz and its pink filter shifts up two octaves.
#include <cmath>
#include "synth/util.h"

namespace synth {

class VoiceVariation {
public:
    void prepare(float fs, uint32_t seed) {
        fs_ = fs;
        // spread neighbouring seeds (splitmix-style hash)
        uint32_t h = seed + 0x9E3779B9u;
        h = (h ^ (h >> 16)) * 0x85EBCA6Bu; h = (h ^ (h >> 13)) * 0xC2B2AE35u; h ^= h >> 16;
        rng_.setSeed(h);
        for (float& f : fixed_) f = gauss();
        for (float& n : note_) n = 0;
        for (Walk& w : walk_) { w.a = gauss(); w.b = w.a; }
        update();
    }
    void setAmount(float a) { amount_ = clampf(a, 0.0f, 1.0f); update(); }
    // how fast the drift moves: time constant in seconds (default 4 s)
    void setDriftTime(float sec) { driftSec_ = sec > 0.05f ? sec : 0.05f; }
    void noteOn() { for (float& n : note_) n = gauss(); update(); }
    // Ornstein-Uhlenbeck walk (keeps its spread for ever), smoothed; exact for any n
    void tick(int n) {
        if (n != lastN_ || driftSec_ != lastSec_) {
            lastN_ = n; lastSec_ = driftSec_;
            keep_ = std::exp(-(float)n / (driftSec_ * fs_));
            kick_ = std::sqrt(1.0f - keep_ * keep_);
            smooth_ = 1.0f - std::exp(-(float)n / (0.25f * driftSec_ * fs_));
        }
        for (Walk& w : walk_) { w.a = w.a * keep_ + kick_ * gauss(); w.b += (w.a - w.b) * smooth_; }
        update();
    }
    float cents() const { return cents_; }
    float cutoffMul() const { return cutoff_; }
    float timeMul() const { return time_; }
    float gainMul() const { return gain_; }
    float pan() const { return fixed_[4]; }
    float shape() const { return shape_; }
private:
    struct Walk { float a = 0, b = 0; };
    Rng rng_{1};
    float fs_ = 48000, amount_ = 0.3f, driftSec_ = 4.0f;
    float fixed_[5] = {}, note_[4] = {};
    Walk walk_[3];
    int lastN_ = 0;
    float lastSec_ = 0, keep_ = 1, kick_ = 0, smooth_ = 0;
    float cents_ = 0, cutoff_ = 1, time_ = 1, gain_ = 1, shape_ = 0;

    // roughly normal, strictly within +-1 (standard deviation 0.41)
    float gauss() { return (rng_.bipolar() + rng_.bipolar()) * 0.5f; }
    void update() {
        const float a = amount_;
        cents_ = a * (5.0f * fixed_[0] + 2.0f * note_[0] + 5.0f * walk_[0].b);
        cutoff_ = 1.0f + a * (0.04f * fixed_[1] + 0.02f * note_[1] + 0.02f * walk_[1].b);
        time_ = 1.0f + a * (0.07f * fixed_[2] + 0.03f * note_[2]);
        gain_ = 1.0f + a * (0.05f * fixed_[3] + 0.03f * note_[3]);
        shape_ = a * walk_[2].b;
    }
};

class ColorNoise {
public:
    void prepare(float fs) { fs_ = fs; design(); reset(); }
    void seed(uint32_t s) { rng_.setSeed(s); }
    void reset() { for (float& s : s_) s = 0; }
    // 0 = white, -3 = pink, -6 = brown (dB per octave, clamped to that range)
    void setTilt(float dbPerOct) { const float t = clampf(dbPerOct, -6.0f, 0.0f); if (t != tilt_) { tilt_ = t; design(); } }
    // RMS about 0.25 in the audio band for every tilt and sample rate
    inline float process() {
        float x = rng_.bipolar() * gain_;
        if (tilt_ < 0.0f)
            for (int i = 0; i < kSec; ++i) {     // one-pole / one-zero shelves, transposed form
                const float y = b0_[i] * x + s_[i];
                s_[i] = flushDenorm(b1_[i] * x - a1_[i] * y);
                x = y;
            }
        return x;
    }
private:
    static constexpr int kSec = 7;
    Rng rng_{0x51ED270Bu};
    float fs_ = 48000, tilt_ = -3.0f, gain_ = 0.25f;
    float b0_[kSec] = {}, b1_[kSec] = {}, a1_[kSec] = {}, s_[kSec] = {};

    // Poles spread evenly (in octaves) from 20 Hz to 20 kHz, every zero a fraction tilt/-6 of the way to
    // the next pole: the average slope is the tilt.
    void design() {
        const double pi = 3.14159265358979323846, ratio = std::pow(1000.0, 1.0 / kSec), top = 0.49 * (double)fs_;
        for (int i = 0; i < kSec; ++i) {
            const double fp = 20.0 * std::pow(ratio, i), fz = fp * std::pow(ratio, (double)tilt_ / -6.0);
            const double p = std::tan(pi * (fp < top ? fp : top) / (double)fs_), z = std::tan(pi * (fz < top ? fz : top) / (double)fs_);
            // unity gain at DC: H = (p / z) (s + z) / (s + p), bilinear
            const double n = p / z / (1.0 + p);
            b0_[i] = (float)(n * (1.0 + z)); b1_[i] = (float)(n * (z - 1.0)); a1_[i] = (float)((p - 1.0) / (1.0 + p));
        }
        // level: integrate the power response over 20 Hz .. 20 kHz
        double pw = 0; const int steps = 512; double prev = 20.0;
        const double hiF = 20000.0 < top ? 20000.0 : top;
        for (int k = 1; k <= steps; ++k) {
            const double f = 20.0 * std::pow(hiF / 20.0, (double)k / steps), w = 2.0 * pi * std::sqrt(f * prev) / (double)fs_;
            double g = 1.0;
            if (tilt_ < 0.0f)
                for (int i = 0; i < kSec; ++i) {
                    const double b0 = b0_[i], b1 = b1_[i], a1 = a1_[i], c = std::cos(w);
                    g *= (b0 * b0 + b1 * b1 + 2 * b0 * b1 * c) / (1.0 + a1 * a1 + 2 * a1 * c);
                }
            pw += g * (f - prev);
            prev = f;
        }
        // uniform white noise has power 1/3 spread over 0 .. fs/2
        gain_ = (float)(0.25 / std::sqrt((1.0 / 3.0) * pw / (0.5 * (double)fs_)));
    }
};

} // namespace synth
