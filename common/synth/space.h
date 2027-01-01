#pragma once
// synth/space.h - SpaceReverb: small, dense spaces (room / chamber / plate). synth::Reverb is the big
// hall; this one is for glue, ambience and drums, where a hall's sparse start is audible as an echo.
//
// Signal path: low cut -> pre-delay -> early reflections (room, chamber) and 4 all-pass diffusers per
// channel -> 8-line feedback delay network with an all-pass inside every line (echo density grows
// twice as fast as with bare lines), Hadamard mixing, exact RT60 per line, separate bass and treble decay,
// slow random-phase delay modulation with 6-point Lagrange reads -> width.
//
//   setKind(Room / Chamber / Plate)  change it while silent (it moves the diffusers)
//   setSize(0..1)      0.4..1.6x the natural size. Glides, may be swept live
//   setDecay(sec)      RT60 at 1 kHz, 0.1..20 s. The wet level is partly compensated for the decay time
//   setDamping(0..1)   treble decay: 0 = as long as the mids, 1 = 5 %
//   setBassDecay(r)    bass RT60 relative to the mids, 0.3..1.5 (below ~200 Hz)
//   setModulation(0..1), setPreDelay(0..0.2 s), setWidth(0..1.5), setEarly(0..1), setLowCut(hz), setMix(0..1)
// prepare() allocates. All setters are cheap no-ops when the value has not changed.
// CPU: ~1.4 % of a core stereo at 48 kHz.
#include <cmath>
#include "synth/util.h"
#include "synth/filters_va.h"
#include "synth/effects.h"

namespace synth {

class SpaceReverb {
public:
    enum Kind { Room, Chamber, Plate };
    static constexpr int kLines = 8;

    void prepare(float fs) {
        fs_ = fs;
        const float ms = 0.001f * fs;
        for (int i = 0; i < kLines; ++i) {
            line_[i].prepare((int)(kLineMs[2][i] * 1.6f * ms + kModMs * ms) + 16);
            loop_[i].prepare((int)(kLoopMs[i] * ms) + 8);
            loopLen_[i] = (int)(kLoopMs[i] * ms) | 1;
            modInc_[i] = kModHz[i] * (float)kBlock / fs;
        }
        for (auto& c : diff_) for (int j = 0; j < 4; ++j) c[j].prepare((int)(kDiffMs[j] * 1.1f * ms) + 8);
        pre_.prepare((int)(0.2f * fs + 45.0f * ms) + 8);
        glide_ = 1.0f - std::exp(-(float)kBlock / (0.12f * fs));
        const float g = std::tan(kPi * 200.0f / fs);
        bassG_ = g / (1.0f + g);
        setLowCut(lowCut_);
        update();
        reset();
    }
    void reset() {
        for (auto& l : line_) l.clear();
        for (auto& l : loop_) l.clear();
        for (auto& c : diff_) for (auto& d : c) d.clear();
        pre_.clear();
        for (int i = 0; i < kLines; ++i) {
            hf_[i] = lf_[i] = 0;
            modPh_[i] = 0.137f * (float)i;
        }
        count_ = 0; snap_ = true;
        hp_[0].reset(); hp_[1].reset();
    }
    void setKind(Kind k) { if (k != kind_) { kind_ = k; update(); } }
    void setSize(float s) { set(size_, clampf(s, 0.0f, 1.0f)); }
    void setDecay(float sec) { set(rt_, clampf(sec, 0.1f, 20.0f)); }
    void setDamping(float d) { set(damp_, clampf(d, 0.0f, 1.0f)); }
    void setBassDecay(float r) { set(bass_, clampf(r, 0.3f, 1.5f)); }
    void setModulation(float m) { mod_ = clampf(m, 0.0f, 1.0f); }
    void setPreDelay(float sec) { set(preSec_, clampf(sec, 0.0f, 0.2f)); }
    void setWidth(float w) { width_ = clampf(w, 0.0f, 1.5f); }
    void setEarly(float e) { early_ = clampf(e, 0.0f, 1.0f); }
    void setLowCut(float hz) { lowCut_ = clampf(hz, 10.0f, 1000.0f); hp_[0].setCutoff(lowCut_, fs_); hp_[1].setCutoff(lowCut_, fs_); }
    void setMix(float m) { mix_ = clampf(m, 0.0f, 1.0f); }   // immediate: ramp it per sample if it is a knob

    inline void process(float& l, float& r) {
        float wl, wr;
        processWet(l, r, wl, wr);
        l += (wl - l) * mix_;
        r += (wr - r) * mix_;
    }
    // stereo in, wet signal only out
    inline void processWet(float inL, float inR, float& outL, float& outR) {
        if (--count_ < 0) control();
        const float a = hp_[0].hp(inL), b = hp_[1].hp(inR);
        const float mid = 0.5f * (a + b), side = 0.5f * (a - b);
        pre_.write(flushDenorm(mid));
        const float pd = pre_.read(preLen_ + 1);
        float in[2] = {pd + side, pd - side};
        // early reflections: 5 taps per side, off the pre-delay line
        float el = 0, er = 0;
        if (earlyOn_) {
            for (int j = 0; j < 5; ++j) { el += kErGain[j] * pre_.read(erL_[j]); er += kErGain[j] * pre_.read(erR_[j]); }
        }
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j) {
                const float d = diff_[c][j].read(diffLen_[c][j]);
                const float v = in[c] - kDiffG[j] * d;
                diff_[c][j].write(flushDenorm(v));
                in[c] = d + kDiffG[j] * v;
            }
        float v[kLines];
        float wl = 0, wr = 0;
        for (int i = 0; i < kLines; ++i) {
            pos_[i] += step_[i];
            const int n = (int)pos_[i];
            float y = line_[i].readLagrange6(n, pos_[i] - (float)n);
            // all-pass inside the loop
            const float d = loop_[i].read(loopLen_[i]);
            const float u = y - 0.5f * d;
            loop_[i].write(flushDenorm(u));
            y = d + 0.5f * u;
            wl += kOutL[i] * y; wr += kOutR[i] * y;
            // treble: first-order absorption, bass: shelf from a 200 Hz one-pole
            hf_[i] = flushDenorm(y + (hf_[i] - y) * hfB_[i]);
            const float t = bassG_ * (hf_[i] - lf_[i]), lo = t + lf_[i];
            lf_[i] = flushDenorm(lo + t);
            v[i] = (hf_[i] + lo * bassK_[i]) * gain_[i];
        }
        hadamard8(v);
        for (int i = 0; i < kLines; ++i) line_[i].write(flushDenorm(v[i] + kInSign[i] * in[i & 1]));
        wl = wl * norm_ + el * early_;
        wr = wr * norm_ + er * early_;
        const float m = 0.5f * (wl + wr), s = 0.5f * (wl - wr) * width_;
        outL = m + s; outR = m - s;
    }

private:
    static constexpr int kBlock = 16;
    static constexpr float kModMs = 0.45f;   // peak-to-peak
    static constexpr float kLineMs[3][kLines] = {
        {13.7f, 16.1f, 18.7f, 21.3f, 24.1f, 27.7f, 31.1f, 34.9f},     // room
        {17.9f, 21.1f, 24.7f, 28.1f, 31.7f, 36.1f, 40.3f, 45.1f},     // chamber
        {19.3f, 23.3f, 27.1f, 31.3f, 35.3f, 39.1f, 43.7f, 48.7f}};    // plate (longest: sizes the buffers)
    static constexpr float kLoopMs[kLines] = {3.1f, 7.3f, 4.3f, 8.9f, 3.7f, 6.1f, 5.3f, 7.9f};
    static constexpr float kDiffMs[4] = {1.63f, 4.27f, 2.71f, 6.83f};
    static constexpr float kDiffG[4] = {0.7f, 0.65f, 0.65f, 0.6f};
    static constexpr float kModHz[kLines] = {0.41f, 0.67f, 0.53f, 0.89f, 0.47f, 0.73f, 0.61f, 0.97f};
    static constexpr float kOutL[kLines] = {1, -1, 1, -1, 1, 1, -1, -1};
    static constexpr float kOutR[kLines] = {1, 1, -1, -1, -1, 1, 1, -1};
    static constexpr float kInSign[kLines] = {1, 1, -1, 1, 1, -1, -1, -1};
    static constexpr float kErL[5] = {4.3f, 9.7f, 14.9f, 22.3f, 31.1f}, kErR[5] = {5.9f, 8.3f, 17.3f, 20.1f, 34.7f};
    static constexpr float kErGain[5] = {0.5f, -0.42f, 0.36f, 0.27f, -0.2f};

    DelayLine line_[kLines], loop_[kLines], diff_[2][4], pre_;
    OnePole hp_[2];
    int loopLen_[kLines] = {}, diffLen_[2][4] = {}, erL_[5] = {}, erR_[5] = {}, preLen_ = 0, count_ = 0;
    float len_[kLines] = {}, lenT_[kLines] = {}, pos_[kLines] = {}, target_[kLines] = {}, step_[kLines] = {};
    float hf_[kLines] = {}, lf_[kLines] = {}, hfB_[kLines] = {}, bassK_[kLines] = {}, gain_[kLines] = {};
    float modPh_[kLines] = {}, modInc_[kLines] = {};
    float fs_ = 48000, size_ = 0.5f, rt_ = 1.2f, damp_ = 0.4f, bass_ = 0.9f, mod_ = 0.4f, modCur_ = 0.4f;
    float preSec_ = 0, width_ = 1, early_ = 0.6f, lowCut_ = 60, mix_ = 0.25f, norm_ = 0.3f, bassG_ = 0.01f, glide_ = 0.003f;
    bool earlyOn_ = true, snap_ = true;
    Kind kind_ = Room;

    void set(float& v, float x) { if (x != v) { v = x; update(); } }
    inline void mod_i(int i) { target_[i] = len_[i] - modCur_ * kModMs * 0.001f * fs_ * (0.5f + 0.5f * fastSin2Pi(modPh_[i])); }
    void control() {
        count_ = kBlock - 1;
        if (snap_) {
            snap_ = false; modCur_ = mod_;
            for (int i = 0; i < kLines; ++i) { len_[i] = lenT_[i]; mod_i(i); pos_[i] = target_[i]; }
        }
        modCur_ += (mod_ - modCur_) * glide_;
        for (int i = 0; i < kLines; ++i) {
            modPh_[i] += modInc_[i];
            if (modPh_[i] >= 1.0f) modPh_[i] -= 1.0f;
            len_[i] += (lenT_[i] - len_[i]) * glide_;
            mod_i(i);
            step_[i] = (target_[i] - pos_[i]) * (1.0f / (float)kBlock);
        }
    }
    void update() {
        const float ms = 0.001f * fs_, scale = 0.4f * std::pow(4.0f, size_);
        const float hfRatio = mapExp(1.0f - damp_, 0.05f, 1.0f);
        float loss = 0;
        for (int i = 0; i < kLines; ++i) {
            lenT_[i] = kLineMs[kind_][i] * scale * ms + kModMs * ms + 4.0f;
            const float T = (lenT_[i] - 0.5f * mod_ * kModMs * ms + (float)loopLen_[i]) / fs_;   // one trip
            const float g = std::pow(10.0f, -3.0f * T / rt_), gh = std::pow(10.0f, -3.0f * T / (rt_ * hfRatio));
            const float gl = std::fmin(std::pow(10.0f, -3.0f * T / (rt_ * bass_)), 0.9995f);
            gain_[i] = g;
            hfB_[i] = (g - gh) / (g + gh);
            bassK_[i] = gl / g - 1.0f;
            loss += 1.0f - g * g;
        }
        // a longer decay stores more energy: take back half of it (in dB)
        norm_ = 0.36f * std::pow(loss * (1.0f / (float)kLines), 0.25f);
        const float dk = kind_ == Plate ? 0.7f : (kind_ == Room ? 0.85f : 1.0f);
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 4; ++j) diffLen_[c][j] = (int)(kDiffMs[j] * dk * (c ? 1.09f : 1.0f) * ms) | 1;
        preLen_ = (int)(preSec_ * fs_);
        const float es = kind_ == Room ? 0.7f : 1.25f;
        for (int j = 0; j < 5; ++j) { erL_[j] = preLen_ + 1 + (int)(kErL[j] * es * ms); erR_[j] = preLen_ + 1 + (int)(kErR[j] * es * ms); }
        earlyOn_ = kind_ != Plate;               // a plate has no walls
    }
    static inline void hadamard8(float* v) {
        for (int h = 1; h < 8; h <<= 1)
            for (int i = 0; i < 8; i += h << 1)
                for (int j = i; j < i + h; ++j) { const float a = v[j], b = v[j + h]; v[j] = a + b; v[j + h] = a - b; }
        for (int i = 0; i < 8; ++i) v[i] *= 0.35355339f;
    }
};

} // namespace synth
