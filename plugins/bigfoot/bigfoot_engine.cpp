// Bigfoot engine implementation. See bigfoot_engine.h for the signal flow.
#include "bigfoot_engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace bigfoot {

using synth::clampf;

namespace {

constexpr float kMixScale = 0.5f;      // mixer sum -> pre-saturation scale
constexpr float kLadderIn = 0.7f;      // saturator output -> ladder input scale (LADDER_IN)
constexpr float kOutTrim = 1.0f;       // global output trim
constexpr float kSwellJoinSec = 0.02f;  // slow attacks with fixed start phases: old and new voice cross in this time
constexpr float kFadeSec = 0.006f;     // patch-switch fade out / in
constexpr int kPanSlots = 12;
const float kPolyPan[kPanSlots] = {-0.35f, 0.35f, -0.12f, 0.12f, -0.6f, 0.6f, -0.24f, 0.24f, -0.48f, 0.48f, -0.06f, 0.06f};
constexpr float kSubAmp = 0.30f;       // SUB 100 %: sine peak at the output for a full-velocity note
constexpr float kTickAmp = 0.32f;      // attack noise tick at snap 1 (before its band-pass)
constexpr float kChordSec = 0.030f;    // notes this close together are one chord (poly glide)

// rational saturator, C1 at +-3
inline float sat(float x) {
    x = x > 3.0f ? 3.0f : (x < -3.0f ? -3.0f : x);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
inline float smoothstep(float a, float b, float x) {
    const float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float pulseW(int s) { return s == SQR ? 0.5f : (s == P30 ? 0.3f : 0.15f); }

// naive (aliased) shapes, phase p in [0,1)
inline float naive(int s, float p) {
    switch (s) {
    case SAW: return 2.0f * p - 1.0f;
    case RSAW: return 1.0f - 2.0f * p;
    case TRI: return p < 0.5f ? 1.0f - 4.0f * p : 4.0f * p - 3.0f;
    case SHARK: return 0.5f * ((p < 0.5f ? 1.0f - 4.0f * p : 4.0f * p - 3.0f) + 2.0f * p - 1.0f);
    default: {
        const float w = pulseW(s);
        return (p < w ? 1.0f : -1.0f) - (2.0f * w - 1.0f);   // zero mean
    }
    }
}
// slope in units per cycle
inline float slope(int s, float p) {
    switch (s) {
    case SAW: return 2.0f;
    case RSAW: return -2.0f;
    case TRI: return p < 0.5f ? -4.0f : 4.0f;
    case SHARK: return p < 0.5f ? -1.0f : 3.0f;
    default: return 0.0f;
    }
}
// register the discontinuities of shape s while the phase moves through (a, b]; tauEnd = how many
// samples before the current sample position b is. g = level.
inline void crossings(int s, float a, float b, float dt, float tauEnd, float g, synth::BlepBuffer& buf) {
    if (dt <= 0.0f || b <= a) return;
    const float inv = 1.0f / dt;
    switch (s) {
    case SAW:
        if (a < 1.0f && b >= 1.0f) buf.addStep(tauEnd + (b - 1.0f) * inv, -2.0f * g);
        break;
    case RSAW:
        if (a < 1.0f && b >= 1.0f) buf.addStep(tauEnd + (b - 1.0f) * inv, 2.0f * g);
        break;
    case TRI: {
        const float d = 8.0f * dt * g;
        if (a < 0.5f && b >= 0.5f) buf.addRamp(tauEnd + (b - 0.5f) * inv, d);
        if (a < 1.0f && b >= 1.0f) buf.addRamp(tauEnd + (b - 1.0f) * inv, -d);
        if (a < 1.5f && b >= 1.5f) buf.addRamp(tauEnd + (b - 1.5f) * inv, d);
        break;
    }
    case SHARK: {
        const float d = 4.0f * dt * g;
        if (a < 0.5f && b >= 0.5f) buf.addRamp(tauEnd + (b - 0.5f) * inv, d);
        if (a < 1.0f && b >= 1.0f) {
            const float t = tauEnd + (b - 1.0f) * inv;
            buf.addStep(t, -g);
            buf.addRamp(t, -d);
        }
        if (a < 1.5f && b >= 1.5f) buf.addRamp(tauEnd + (b - 1.5f) * inv, d);
        break;
    }
    default: {
        const float w = pulseW(s);
        if (a < w && b >= w) buf.addStep(tauEnd + (b - w) * inv, -2.0f * g);
        if (a < 1.0f && b >= 1.0f) buf.addStep(tauEnd + (b - 1.0f) * inv, 2.0f * g);
        if (a < 1.0f + w && b >= 1.0f + w) buf.addStep(tauEnd + (b - 1.0f - w) * inv, -2.0f * g);
        break;
    }
    }
}
// phase of a sine that runs in step with the fundamental of a shape
inline float sinePhase(int s) {
    switch (s) {
    case SAW: return 0.5f;
    case RSAW: return 0.0f;
    case TRI: case SHARK: return 0.25f;
    default: return 0.25f - 0.5f * pulseW(s);
    }
}
// free-running oscillator step; returns the naive sample (corrections go to buf). wrapTau >= 0 if
// the phase wrapped in this sample.
inline float tickFree(Vco& o, synth::BlepBuffer& buf, float& wrapTau) {
    const float a = o.phase;
    float b = a + o.dt;
    crossings(o.shape, a, b, o.dt, 0.0f, o.gain, buf);
    if (b >= 1.0f) { wrapTau = (b - 1.0f) / o.dt; b -= 1.0f; }
    o.phase = b;
    return o.gain * naive(o.shape, b);
}
// hard-sync slave: the master wrapped t samples before the current sample
inline float tickSync(Vco& o, synth::BlepBuffer& buf, float t) {
    const float dt = o.dt, g = o.gain;
    const float a = o.phase;
    const float pr = a + dt * (1.0f - t);
    crossings(o.shape, a, pr, dt, t, g, buf);
    const float prw = pr - std::floor(pr);
    const float vm = naive(o.shape, prw), vp = naive(o.shape, 0.0f);
    if (vp != vm) buf.addStep(t, g * (vp - vm));
    const float sm = slope(o.shape, prw), sp = slope(o.shape, 0.0f);
    if (sm != sp) buf.addRamp(t, g * (sp - sm) * dt);
    const float b = dt * t;
    crossings(o.shape, 0.0f, b, dt, 0.0f, g, buf);
    o.phase = b;
    return g * naive(o.shape, b);
}

synth::Lfo::Shape lfoShape(int s) {
    switch (s) {
    case LS_TRI: return synth::Lfo::Triangle;
    case LS_SQUARE: return synth::Lfo::Square;
    case LS_SH: return synth::Lfo::SampleHold;
    case LS_SAWDOWN: return synth::Lfo::SawDown;
    default: return synth::Lfo::Sine;
    }
}

float clampAtk(float s) { return clampf(s, 0.0005f, 10.0f); }
float clampDec(float s) { return clampf(s, 0.004f, 30.0f); }


} // namespace

void Ctx::setRate(float f) {
    fsOS = f;
    smC = 1.0f - std::exp(-1.0f / (0.0003f * f));
    fbC = 1.0f - std::exp(-2.0f * synth::kPi * 6000.0f / f);
    slewC = 1.0f - std::exp(-(float)kCtl / (0.002f * f));
    agcC = 1.0f - std::exp(-1.0f / (0.03f * f));
    subC = 1.0f - std::exp(-1.0f / (0.008f * f));
    subLock = 1.0f - std::exp(-(float)kCtl / (0.060f * f));
    tickC = std::exp(-1.0f / (0.002f * f));
    snapC = std::exp(-(float)kCtl / (0.004f * f));
}

// ======================================================================== Voice
void Voice::init(int index, float fsOS) {
    index_ = index;
    fsOS_ = fsOS;
    lad_.setSampleRate(fsOS);
    lad_.setDrive(1.0f);
    preLp1_.setCutoff(18000.0f, fsOS);
    preLp2_.setCutoff(18000.0f, fsOS);
    noiseHp_.setCutoff(30.0f, fsOS);
    tickHp_.setCutoff(1800.0f, fsOS);
    tickLp_.setCutoff(6000.0f, fsOS);
    for (auto& h : postHp_) h.setCutoff(30.0f, fsOS);
    fenv_.setSampleRate(fsOS);
    amp_.setSampleRate(fsOS);
    fenv_.setCurves(0.3f, 0.01f);   // attack aims at 1.3; decay/release reach 0 (-40 dB point ~T)
    amp_.setCurves(0.3f, 0.01f);
    for (auto& d : drift_) { d.setSampleRate(fsOS); d.setRate(1.25f); }
    lfo_.setSampleRate(fsOS);
    hardReset();
}

void Voice::seed(uint32_t s) {
    // full re-init of every stateful generator, so renders after reset() are bit-identical
    noise_ = synth::Noise();
    lfo_ = synth::Lfo();
    lfo_.setSampleRate(fsOS_);
    for (auto& d : drift_) { d = synth::AnalogDrift(); d.setSampleRate(fsOS_); d.setRate(1.25f); }
    rng_.setSeed(s * 2654435761u + 12345u);
    noise_.seed(s * 7919u + 17u);
    for (int i = 0; i < 3; ++i) drift_[i].seed(s * 31u + (uint32_t)i * 977u + 5u);
    lfo_.seed(s * 101u + 3u);
    dither_ = s * 69069u + 1u;
    tolPitch_ = rng_.bipolar() * 1.5f;
    tolCutOct_ = std::log2(1.0f + 0.02f * rng_.bipolar());
    tolEnv_ = 1.0f + 0.03f * rng_.bipolar();
}

void Voice::hardReset() {
    active = false;
    slot = -1;
    note = -1;
    panSlot = -1;
    amp_.reset();
    fenv_.reset();
    lad_.reset();
    hp_.reset();
    preLp1_.reset();
    preLp2_.reset();
    noiseHp_.reset();
    for (auto& h : postHp_) h.reset();
    blep_.clear();
    ampSm_ = 0;
    penvAll_ = 0;
    fbState_ = 0;
    subG_ = subIc1_ = subIc2_ = 0;
    snap_ = snapSt_ = tick_ = 0;
    riseV_ = 0;
    pIn_ = pOut_ = 0;
    agc_ = agcT_ = 1;
    penv_ = 0;
    first_ = true;
    ctlLeft_ = 0;
}

void Voice::updateEnvParams(const Ctx& c, const Patch& P) {
    const float mwF = P.mwDest == MW_FENVDECAY ? 1.0f + (P.mwAmt - 1.0f) * c.mw : 1.0f;
    const float mwD = P.mwDest == MW_DECAY ? 1.0f + (P.mwAmt - 1.0f) * c.mw : 1.0f;
    const float key[4] = {c.mv.attMul, c.mv.decMul, mwF * mwD, accent_ ? 1.0f : 0.0f};
    bool same = true;
    for (int i = 0; i < 4; ++i)
        if (std::fabs(key[i] - envKey_[i]) > 1e-3f * (1.0f + std::fabs(key[i]))) same = false;
    if (same) return;
    for (int i = 0; i < 4; ++i) envKey_[i] = key[i];
    const float aMul = c.mv.attMul * tolEnv_ * 0.001f, dMul = c.mv.decMul * tolEnv_ * 0.001f;
    const float aAdd = c.mv.attAdd * tolEnv_ * 0.001f;
    if (P.riseBeats > 0) {   // tempo-synced riser: filter, pitch and level climb together and then hold
        const float sec = c.mv.riseBeats * 60.0f / c.bpm;
        fenv_.setParams(sec, clampDec(P.fd * dMul), P.fsus, clampDec(P.fr * dMul));
        amp_.setParams(sec * 0.8f, clampDec(P.ad * dMul), P.as, clampDec(P.ar * dMul));
        return;
    }
    fenv_.setParams(clampAtk(P.fa * aMul + aAdd), clampDec(P.fd * dMul * mwF * mwD * (accent_ ? P.accDec : 1.0f)), P.fsus,
                    clampDec(P.fr * dMul));
    amp_.setParams(clampAtk(P.aa * aMul + aAdd), clampDec(P.ad * dMul * std::sqrt(mwD)), P.as, clampDec(P.ar * dMul));
}

void Voice::start(const Ctx& c, const Patch& P, int nt, float vel, int uni, int uniCount, float fromPitch, bool glide,
                  int panS, bool panFlip) {
    const bool fresh = !active || !amp_.isActive();
    note = nt;
    target_ = (float)nt;
    pitch_ = glide ? fromPitch : (float)nt;
    vel_ = vel;
    const float v15 = vel * std::sqrt(vel);
    velGain_ = 1.0f - P.velAmp * (1.0f - v15);
    velF_ = 1.0f - P.velF * (1.0f - vel);
    accent_ = P.accent && vel > 100.5f / 127.0f;
    join_ = 1;
    if (accent_ && P.accDb != 0) velGain_ *= synth::dbToGain(P.accDb);
    panSlot = panS;
    uniCount_ = uniCount;
    if (uniCount > 1) {
        static const float pos4[4] = {-1.0f, -1.0f / 3.0f, 1.0f / 3.0f, 1.0f};
        uniPos_ = uniCount == 4 ? pos4[uni & 3] : (uniCount == 1 ? 0.0f : 2.0f * (float)uni / (float)(uniCount - 1) - 1.0f);
        panPos_ = uniPos_ * P.uniSpread;
        velGain_ *= 1.0f / std::sqrt((float)uniCount);
    } else {
        uniPos_ = 0;
        panPos_ = P.mode == POLY && panS >= 0 ? kPolyPan[panS % kPanSlots] * P.polySpread * (panFlip ? -1.0f : 1.0f) : 0.0f;
    }
    penv_ = P.penvSt;
    penvAll_ = c.mv.envPitchSt;
    snap_ = c.mv.snap;
    snapSt_ = 7.0f * snap_;
    tick_ = kTickAmp * snap_ * velGain_ * velF_ * c.invGain;
    lfoAge_ = 0;
    if (fresh) {
        const bool coherent = P.coherent(c.mv.tight);
        for (int i = 0; i < 3; ++i) {
            o_[i].shape = P.o[i].shape;
            o_[i].phase = P.startPhases ? P.startPhases[uni][i] : coherent ? 0.0f : rng_.uniform();
            o_[i].dt = o_[i].dtStep = o_[i].gain = o_[i].gainStep = 0;
        }
        ghost_ = 0;
        if (P.o[1].shape == OFF && P.o[0].shape != OFF) { o_[1].shape = P.o[0].shape; ghost_ = 1; }
        blep_.clear();
        preLp1_.reset();
        preLp2_.reset();
        lad_.reset();
        lad_.setMode(P.lp12 ? synth::LadderFilter::LP12 : synth::LadderFilter::LP24);
        lad_.setBassComp(P.bassComp);
        if (P.hpHz > 0) hp_.setCutoff(P.hpHz, fsOS_);
        hp_.reset();
        for (auto& h : postHp_) h.reset();
        fenv_.reset();
        amp_.reset();
        fbState_ = 0;
        ampSm_ = 0;
        pIn_ = pOut_ = 0;
        agc_ = agcT_ = 1;
        lfoSlew_ = 0;
        subPh_ = subDt_ = 0;
        subG_ = subIc1_ = subIc2_ = 0;
        tickHp_.reset();
        tickLp_.reset();
        riseV_ = 0;
        // a riser climbs in a straight line, everything else has the usual RC attack
        fenv_.setCurves(P.riseBeats > 0 ? 6.0f : 0.3f, 0.01f);
        amp_.setCurves(P.riseBeats > 0 ? 6.0f : 0.3f, 0.01f);
        first_ = true;
        ctlLeft_ = 0;
    }
    lfo_.setShape(lfoShape(P.lfoShape));
    lfo_.setRateHz(P.lfoHz);
    lfo_.retrigger(P.lfoDest == LD_CUTOFF ? rng_.uniform() : 0.0f);
    active = true;
    envKey_[0] = -1;
    updateEnvParams(c, P);
    fenv_.noteOn(fresh);
    amp_.noteOn(fresh);
}

void Voice::swellFrom(const Ctx& c, const Patch& P, const Voice& old, float sec) {
    amp_ = old.amp_;
    fenv_ = old.fenv_;
    envKey_[0] = -1;   // the times are this voice's own
    updateEnvParams(c, P);
    fenv_.noteOn();
    amp_.noteOn();
    join_ = 0;
    joinStep_ = 1.0f / (sec * fsOS_);
}

void Voice::legato(const Ctx& c, int nt, bool glide) {
    (void)c;
    note = nt;
    target_ = (float)nt;
    if (!glide) pitch_ = (float)nt;
}

void Voice::release() {
    fenv_.noteOff();
    amp_.noteOff();
}

void Voice::kill(float sec) {
    amp_.kill(sec);
}

void Voice::control(const Ctx& c, const Patch& P) {
    const MacroValues& mv = c.mv;
    if (c.glideOn) pitch_ += (target_ - pitch_) * c.glideCoef;
    else pitch_ = target_;
    updateEnvParams(c, P);

    // ---- LFO
    float lv = 0, lw = 0;
    if (P.lfoDest != LD_NONE) {
        float raw = P.lfoBeats > 0 ? c.lfoGlobal : lfo_.tick(kCtl);
        if (P.lfoUnipolar) raw = 0.5f * (raw + 1.0f);
        if (P.lfoShape == LS_SQUARE || P.lfoShape == LS_SH) lfoSlew_ += (raw - lfoSlew_) * c.slewC;
        else lfoSlew_ = raw;
        lv = lfoSlew_;
        lfoAge_ += (float)kCtl / fsOS_;
        float w = 1.0f;
        if (P.lfoFade > 0 || P.lfoDelay > 0) w = clampf((lfoAge_ - P.lfoDelay) / (P.lfoFade > 1e-3f ? P.lfoFade : 1e-3f), 0.0f, 1.0f);
        lw = (P.lfoDepth + P.lfoMw * c.mw) * w;
    }

    // ---- pitch envelope (osc 1)
    if (penv_ != 0.0f) {
        float ms = P.penvMs;
        if (P.mwDest == MW_PENVTIME) ms *= 1.0f + (P.mwAmt - 1.0f) * c.mw;
        const float tau = ms * 0.001f / 4.6f;
        penv_ *= std::exp(-(float)kCtl / (tau * fsOS_));
        if (std::fabs(penv_) < 1e-4f) penv_ = 0;
    }
    if (penvAll_ != 0.0f) {   // ENV AMT pitch thump (all oscillators)
        const float tau = P.penvMs * 0.001f / 4.6f;
        penvAll_ *= std::exp(-(float)kCtl / (tau * fsOS_));
        if (std::fabs(penvAll_) < 1e-4f) penvAll_ = 0;
    }

    if (snapSt_ != 0.0f) {    // attack chirp
        snapSt_ *= c.snapC;
        if (snapSt_ < 1e-3f) snapSt_ = 0;
    }
    if (P.riseSt != 0.0f && !fenv_.isReleasing()) riseV_ = P.riseSt * (fenv_.level() - 1.0f);

    // ---- oscillator pitches
    const float det = mv.detMul;
    float base = pitch_ + c.bendSt + tolPitch_ * det * 0.01f + penvAll_ + snapSt_ + riseV_;
    if (uniCount_ > 1) base += uniPos_ * P.uniCents * (det > 0.15f ? det : 0.15f) * 0.01f;
    if (P.lfoDest == LD_PITCH) base += lv * lw * 0.01f;
    const float dAmt = 1.7320508f * P.drift * 3.0f * det;
    // DETUNE above 12 o'clock also spreads osc 2 / 3 apart (so in-tune patches can be fattened)
    const float spread = clampf((det - 1.0f) / 1.5f, 0.0f, 1.0f) * P.detSpread;
    float semis1 = 0;
    const float inv = 1.0f / fsOS_;
    auto setOsc = [&](int i, float semis, float level, bool sub) {
        Vco& o = o_[i];
        float f = synth::fastMidiToHz(semis);
        if (f > 0.45f * fsOS_) f = 0.45f * fsOS_;
        const float dt = f * inv;
        const float g = level * kMixScale * (sub ? smoothstep(20.0f, 32.0f, f) : 1.0f);
        if (first_) { o.dt = dt; o.gain = g; o.dtStep = 0; o.gainStep = 0; }
        else { o.dtStep = (dt - o.dt) * (1.0f / kCtl); o.gainStep = (g - o.gain) * (1.0f / kCtl); }
    };
    for (int i = 0; i < 3; ++i) drift_[i].setAmount(dAmt);
    // osc 2 first (it is the sync master)
    if (o_[1].shape != OFF) {
        if (ghost_ > 0) {
            semis1 = base + drift_[1].tick(kCtl) * 0.01f + (7.0f * det + spread) * 0.01f + penv_;
            setOsc(1, semis1, mv.detMul > 1.0f ? 0.7f * clampf((det - 1.0f) / 1.5f, 0.0f, 1.0f) : 0.0f, false);
        } else {
            const OscDef& d = P.o[1];
            semis1 = base + d.oct * 12.0f + d.semi + (d.cents * det + spread) * 0.01f + drift_[1].tick(kCtl) * 0.01f;
            setOsc(1, semis1, d.level, d.oct < 0);
        }
    }
    if (o_[0].shape != OFF) {
        const OscDef& d = P.o[0];
        float s;
        if (P.sync) s = semis1 + P.syncSemi + (P.mwDest == MW_SYNC ? P.mwAmt * c.mw : 0.0f) + penv_;
        else s = base + d.oct * 12.0f + d.semi + d.cents * det * 0.01f + drift_[0].tick(kCtl) * 0.01f + penv_;
        setOsc(0, s, d.level, d.oct < 0);
    }
    if (o_[2].shape != OFF) {
        const OscDef& d = P.o[2];
        const float s = base + d.oct * 12.0f + d.semi + (d.cents * det - spread) * 0.01f + drift_[2].tick(kCtl) * 0.01f;
        setOsc(2, s, d.level, d.oct < 0);
    }
    noiseGain_ = P.noise * kMixScale;

    if (c.subGain > 0 || subG_ > 0) {
        // the sine follows glide, bend and the pitch thump
        const int oct = target_ > 36.5f ? -1 : 0;
        const float f = std::min(400.0f, synth::fastMidiToHz(pitch_ + c.bendSt + penvAll_ + riseV_ + 12.0f * (float)oct));
        subDt_ = f * inv;
        // It takes the place of a fundamental, so it has to run in step with it, or the two would cancel. It starts in
        // phase with the oscillator at its own pitch (the least detuned one) and is then pulled along gently, by half a
        // semitone at most.
        int ref = -1;
        for (int i = 0; i < 3; ++i) {
            const OscDef& d = P.o[i];
            if (d.shape == OFF || d.level <= 0 || d.oct != oct || d.semi != 0 || (P.sync && i == 0)) continue;
            if (ref < 0 || std::fabs(d.cents) < std::fabs(P.o[ref].cents)) ref = i;
        }
        if (ref >= 0) {
            float e = o_[ref].phase + sinePhase(o_[ref].shape) - subPh_;
            e -= std::floor(e + 0.5f);
            if (first_) { subPh_ += e; subPh_ -= std::floor(subPh_); }
            else subDt_ += clampf(e * c.subLock * (1.0f / kCtl), -0.03f * subDt_, 0.03f * subDt_);
        }
        const float g = std::tan(synth::kPi * std::min(0.2f, 1.25f * subDt_)), kq = 1.4142136f;
        subA1_ = 1.0f / (1.0f + g * (g + kq));
        subA2_ = g * subA1_;
        subA3_ = g * subA2_;
    }

    // ---- cutoff (log2 Hz), interpolated across the control period; the envelope is per sample
    float oct = std::log2(P.fc) + mv.cutOct + c.cc74Oct + P.kt * (pitch_ + c.bendSt - 60.0f) * (1.0f / 12.0f) + tolCutOct_;
    if (P.mwDest == MW_CUTOFF) oct += P.mwAmt * c.mw;
    if (P.mwDest == MW_GROWL) oct += 1.5f * c.mw;
    if (P.lfoDest == LD_CUTOFF) oct += lv * lw;
    if (o_[0].shape == OFF) {   // noise-only patch: DETUNE = random cutoff gusts (+-0.25 oct at 100 %)
        drift_[0].setAmount(0.25f * det);
        oct += drift_[0].tick(kCtl);
    }
    if (first_) { ctlOct_ = oct; ctlOctStep_ = 0; }
    else ctlOctStep_ = (oct - ctlOct_) * (1.0f / kCtl);
    envOctV_ = mv.envOct * velF_ * (accent_ ? P.accEnv : 1.0f);

    // ---- resonance (thinned at very high cutoff, halved for the 12 dB tap)
    float k = mv.k + (P.mwDest == MW_RESO ? P.mwAmt * c.mw : 0.0f);
    k = clampf(k, 0.0f, 4.2f);
    const float fcNow = synth::fastExp2(oct + envOctV_ * fenv_.level());
    k *= 1.0f - 0.25f * smoothstep(5000.0f, 16000.0f, fcNow);
    if (P.lp12) k *= 0.5f;
    lad_.setFeedbackK(k);
    cutNow_ = fcNow;
    kNow_ = k;

    // ---- amp modulation and pan
    float am = 1.0f;
    if (P.lfoDest == LD_AMP) am = 1.0f - clampf(lw, 0.0f, 1.0f) * (0.5f + 0.5f * lv);
    float pan = panPos_;
    if (P.mode == POLY) pan *= clampf(det, 0.0f, 1.5f);
    if (P.lfoDest == LD_PAN) pan += lv * lw * clampf(det, 0.0f, 1.6f);
    pan = clampf(pan, -1.0f, 1.0f);
    const float ang = (pan + 1.0f) * (synth::kPi * 0.25f);
    const float pl = std::cos(ang), pr = std::sin(ang);
    if (first_) {
        ampMod_ = am; ampModStep_ = 0;
        panL_ = pl; panR_ = pr; panLStep_ = panRStep_ = 0;
    } else {
        ampModStep_ = (am - ampMod_) * (1.0f / kCtl);
        panLStep_ = (pl - panL_) * (1.0f / kCtl);
        panRStep_ = (pr - panR_) * (1.0f / kCtl);
    }
    first_ = false;
}

void Voice::render(const Ctx& c, const Patch& P, int sub, float* L, float* R, int n) {
    float gPre = c.mv.gPre, preNorm = c.mv.preNorm * c.ladderIn;
    const bool post = c.mv.postDb > 0.001f || (c.ramp && c.prev.postDb > 0.001f);
    // fade the post stage in over its first 2 dB, so switching it on/off is continuous
    float wPost = clampf(c.mv.postDb * 0.5f, 0.0f, 1.0f);
    float gPost = c.mv.gPost, postNorm = c.mv.postNorm, asym = 0.08f * gPost * c.mv.asym;
    float agcW = c.mv.agc; const float agcC = c.agcC;
    if (agcW <= 0.0f && !c.ramp) agc_ = agcT_ = 1.0f;
    const float fb = P.fb;
    const bool hpOn = P.hpHz > 0;
    const bool noiseOnly = P.o[0].shape == OFF;
    const float fcMax = 0.42f * fsOS_;
    const bool sync = P.sync;
    float y = 0;
    const float subTgt = sub ? c.subGain : 0.0f;
    if (sub) subRole_ = sub;
    const float subOut = subRole_ == 1 ? std::sqrt((float)uniCount_) : 0.0f;   // velGain_ carries 1 / sqrt(stack)
    const bool subOn = subTgt > 0 || subG_ > 0;
    const float subRoom = P.locked() && P.o[0].shape == TRI ? 0.0f : c.subNorm;   // a triangle is nearly the same sine: they add up
    const MacroValues& q = c.prev;
    for (int i = 0; i < n; ++i) {
        if (c.ramp) {
            const float t = (float)(i + 1) * c.invN;
            auto lp = [t](float a, float b) { return a + (b - a) * t; };
            gPre = lp(q.gPre, c.mv.gPre); preNorm = lp(q.preNorm, c.mv.preNorm) * c.ladderIn;
            gPost = lp(q.gPost, c.mv.gPost); postNorm = lp(q.postNorm, c.mv.postNorm);
            asym = 0.08f * gPost * lp(q.asym, c.mv.asym);
            wPost = clampf(lp(q.postDb, c.mv.postDb) * 0.5f, 0.0f, 1.0f); agcW = lp(q.agc, c.mv.agc);
        }
        if (ctlLeft_ <= 0) { control(c, P); ctlLeft_ = kCtl; }
        --ctlLeft_;
        // ---- oscillators (one shared BLEP corrector)
        float sum = 0, wrap = -1.0f, dummy = -1.0f;
        Vco& m = o_[1];
        if (m.shape != OFF) { m.dt += m.dtStep; m.gain += m.gainStep; sum += tickFree(m, blep_, wrap); }
        Vco& s = o_[0];
        if (s.shape != OFF) {
            s.dt += s.dtStep; s.gain += s.gainStep;
            sum += (sync && wrap >= 0.0f) ? tickSync(s, blep_, wrap) : tickFree(s, blep_, dummy);
        }
        Vco& t = o_[2];
        if (t.shape != OFF) { t.dt += t.dtStep; t.gain += t.gainStep; sum += tickFree(t, blep_, dummy); }
        float x = blep_.process(sum);
        if (noiseGain_ > 0) x += noiseGain_ * noiseHp_.hp(noise_.pink()) * 4.0f;
        if (fb > 0) x += fb * fbState_;
        // ---- mixer overload, high-pass, ladder
        x = sat(preLp2_.lp(preLp1_.lp(x)) * gPre) * preNorm;
        if (hpOn) x = hp_.hp(x);
        const float fe = fenv_.process();
        float hz = synth::fastExp2(ctlOct_ + envOctV_ * fe);
        ctlOct_ += ctlOctStep_;
        hz = hz < 16.0f ? 16.0f : (hz > fcMax ? fcMax : hz);
        lad_.setCutoffFast(hz);
        dither_ = dither_ * 1664525u + 1013904223u;
        y = lad_.process(x + (float)(int32_t)dither_ * 4.6566e-16f);
        if (post) {
            const float z = y + wPost * (sat(gPost * y + asym * y * y) * postNorm - y);
            pIn_ += (y * y - pIn_) * agcC;   // power followers (30 ms)
            pOut_ += (z * z - pOut_) * agcC;
            if (agcW > 0.0f) {   // keep the level of the driven signal near the clean one
                if (ctlLeft_ == 0) {
                    float r = std::sqrt((pIn_ + 1e-9f) / (pOut_ + 1e-9f));
                    r = clampf(r, 0.25f, 2.0f);
                    agcT_ = 1.0f + agcW * (r - 1.0f);
                }
                agc_ += (agcT_ - agc_) * 0.02f;
                y = z * agc_;
            } else {
                y = z;
            }
        }
        if (noiseOnly) y = postHp_[1].hp(postHp_[0].hp(y));   // asymmetric drive of noise makes sub rumble
        // ---- VCA
        float a = amp_.process() * velGain_ * ampMod_;
        if (join_ < 1.0f) { a *= join_; join_ += joinStep_; }
        ampMod_ += ampModStep_;
        ampSm_ += (a - ampSm_) * c.smC;
        if (subOn) {
            subG_ += (subTgt - subG_) * c.subC;
            // the body steps back where the sine is (12 dB/oct at 1.25 x its pitch), or the two would beat
            // In step they add up, so equal power is enough: a straight w would take more away than the sine gives.
            const float w0 = std::min(1.0f, subG_ * subRoom), w = 1.0f - std::sqrt(1.0f - w0 * w0);
            const float v3 = y - subIc2_, v1 = subA1_ * subIc1_ + subA2_ * v3, v2 = subIc2_ + subA2_ * subIc1_ + subA3_ * v3;
            subIc1_ = 2.0f * v1 - subIc1_;
            subIc2_ = 2.0f * v2 - subIc2_;
            y -= w * (1.4142136f * v1 + v2);
            subPh_ += subDt_;
            if (subPh_ >= 1.0f) subPh_ -= 1.0f;
            const float sb = subOut * subG_ * synth::fastSin2Pi(subPh_) * ampSm_;
            L[i] += sb;
            R[i] += sb;
        }
        const float out = y * ampSm_;
        if (fb > 0) fbState_ += (out - fbState_) * c.fbC;
        L[i] += out * panL_;
        R[i] += out * panR_;
        if (tick_ > 0.0f) {   // pick noise: 2-6 kHz, about 5 ms, past the ladder and the VCA
            const float t2 = tick_ * tickHp_.hp(tickLp_.lp(noise_.white()));
            L[i] += t2 * panL_;
            R[i] += t2 * panR_;
            tick_ *= c.tickC;
            if (tick_ < 1e-5f) tick_ = 0;
        }
        panL_ += panLStep_;
        panR_ += panRStep_;
    }
    if (subOn && subTgt <= 0 && subG_ < 1e-5f) subG_ = subIc1_ = subIc2_ = 0;
    if (!std::isfinite(y) || !std::isfinite(ampSm_) || !std::isfinite(fbState_) || !std::isfinite(subIc1_)) {
        hardReset();   // NaN guard: silence this voice
        return;
    }
    // finished: the envelope ran out, or it sits on a sustain level of zero (a held key that has died away)
    if ((!amp_.isActive() || (amp_.stage() == synth::Adsr::Sustain && P.as <= 0.0f)) && ampSm_ < 1e-6f) active = false;
}

// ======================================================================== EDGE
namespace {
constexpr float kEdgeHz = 250.0f;       // 4-pole high-pass in front of the drive
constexpr float kEdgeLpHz = 6500.0f;    // two one-poles behind the drive, like a speaker
constexpr float kEdgeHpHz = 150.0f;     // one pole behind it: the difference tones of a chord stay out of the lows
constexpr float kEdgeGain = 20.0f;      // drive into the tanh at 100 %
constexpr float kEdgeOut = 0.18f;       // level of the driven band when it is fully saturated
constexpr float kEdgeBias = 0.35f;      // asymmetry: even harmonics
}
void EdgeDrive::setSampleRate(float f) {
    const float g = std::tan(synth::kPi * kEdgeHz / f), kq = 1.4142136f;
    a1_ = 1.0f / (1.0f + g * (g + kq));
    a2_ = g * a1_;
    a3_ = g * a2_;
    lpC_ = 1.0f - std::exp(-2.0f * synth::kPi * kEdgeLpHz / f);
    hpC_ = 1.0f - std::exp(-2.0f * synth::kPi * kEdgeHpHz / f);
    dc_ = synth::fastTanh(kEdgeBias);
    reset();
}
void EdgeDrive::reset() { c_[0] = Ch{}; c_[1] = Ch{}; }
void EdgeDrive::process(float* L, float* R, int n, float e0, float e1) {
    float* io[2] = {L, R};
    const float inv = 1.0f / (float)n;
    for (int k = 0; k < 2; ++k) {
        Ch& c = c_[k];
        float* x = io[k];
        for (int i = 0; i < n; ++i) {
            const float e = e0 + (e1 - e0) * (float)(i + 1) * inv;
            // two 2-pole high-passes
            float h = x[i];
            for (int s = 0; s < 4; s += 2) {
                const float v3 = h - c.ic[s + 1], v1 = a1_ * c.ic[s] + a2_ * v3, v2 = c.ic[s + 1] + a2_ * c.ic[s] + a3_ * v3;
                c.ic[s] = synth::flushDenorm(2.0f * v1 - c.ic[s]);
                c.ic[s + 1] = synth::flushDenorm(2.0f * v2 - c.ic[s + 1]);
                h -= 1.4142136f * v1 + v2;
            }
            float d = (synth::fastTanh(kEdgeGain * (0.25f + 0.75f * e) * h + kEdgeBias) - dc_) * kEdgeOut;
            c.lp[0] += (d - c.lp[0]) * lpC_;
            c.lp[1] += (c.lp[0] - c.lp[1]) * lpC_;
            c.lp[1] = synth::flushDenorm(c.lp[1]);
            c.hp += (c.lp[1] - c.hp) * hpC_;
            c.hp = synth::flushDenorm(c.hp);
            x[i] += e * (c.lp[1] - c.hp);
        }
    }
}

// ======================================================================== Engine
Engine::Engine() {
    for (auto& s : scope) s.store(0.0f, std::memory_order_relaxed);
    for (auto& s : voiceHz) s.store(0.0f, std::memory_order_relaxed);
    for (auto& s : voiceLevel) s.store(0.0f, std::memory_order_relaxed);
    P_ = &patch(0);
    for (int i = 0; i < kLogical; ++i) phys_[i] = -1;
    prepare(48000.0, 512);
}

void Engine::prepare(double fs, int maxBlock) {
    (void)maxBlock;
    fs_ = fs;
    baseOs_ = fs < 64000.0 ? 2 : 1;
    os_ = baseOs_ * (P_ && P_->os4 ? 2 : 1);
    fsOS_ = (float)(fs * os_);
    ctx_.setRate(fsOS_);
    ctx_.ladderIn = kLadderIn;
    edge_.setSampleRate(fsOS_);
    for (int v = 0; v < kMaxVoices; ++v) voices_[v].init(v, fsOS_);
    const float f = (float)fs;
    globalLfo_.setSampleRate(f);
    dcL_.setSampleRate(f, 8.0f);
    dcR_.setSampleRate(f, 8.0f);
    chorus_.prepare(f);
    chorus_.setVoices(1);
    delay_.prepare(f, 2.5f);
    delay_.setMix(1.0f);
    delay_.setDamping(0.49f);   // ~4.5 kHz LP in the loop
    reverb_.prepare(f);
    reverb_.setType(synth::Reverb::Hall);
    reverb_.setSize(0.75f);
    reverb_.setDamping(0.45f);
    reverb_.setModulation(0.5f);
    reverb_.setDiffusion(0.8f);
    reverb_.setWidth(1.0f);
    reverb_.setPreDelay(0.015f);
    reverb_.setMix(1.0f);
    for (auto& h : sideHp_) { h.setSampleRate(f); h.setQ(0.70710678f); h.setCutoff(280.0f); }
    panHp_.setCutoff(260.0f, f);
    panW_.setTime(0.03f, f);
    duckAtk_ = 1.0f - std::exp(-1.0f / (0.005f * f));
    duckRel_ = 1.0f - std::exp(-1.0f / (0.250f * f));
    revHpL_.setCutoff(200.0f, f);
    revHpR_.setCutoff(200.0f, f);
    for (int i = 0; i < 10; ++i) macroSm_[i].setTime(i == mCutoff ? 0.015f : 0.010f, f);
    mwSm_.setTime(0.010f, f);
    bendSm_.setTime(0.005f, f);
    exprSm_.setTime(0.015f, f);
    cc74Sm_.setTime(0.015f, f);
    subSm_.setTime(0.015f, f);
    edgeSm_.setTime(0.015f, f);
    chorusMix_.setTime(0.05f, f);
    dlyGain_.setTime(0.05f, f);
    revGain_.setTime(0.05f, f);
    volSm_.setTime(0.015f, f);
    reset();
}

void Engine::reset() {
    for (int v = 0; v < kMaxVoices; ++v) { voices_[v].hardReset(); voices_[v].seed((uint32_t)v + 1u); }
    for (int i = 0; i < kLogical; ++i) phys_[i] = -1;
    alloc_.reset();
    pedal_ = false;
    lastNote_ = -1;
    panFlip_ = false;
    chordN_ = lastChordN_ = 0;
    chordAt_ = -1000000;
    now_ = 0;
    clearKeys();
    walkPpq_ = -1e30;
    for (auto& h : sideHp_) h.reset();
    panHp_.reset();
    edge_.reset();
    duckEnv_ = duckAmt_ = 0;
    fxKillFade_.snap(1.0f);
    fxKillPending_ = false;
    fxKillHold_ = 0;
    polyG_.snap(1.0f);
    mwRaw_ = pressRaw_ = bendRaw_ = 0;
    exprRaw_ = 1;
    cc74Raw_ = 0;
    exprSm_.snap(1);
    cc74Sm_.snap(0);
    mwSm_.snap(0);
    bendSm_.snap(0);
    decL_.reset();
    decR_.reset();
    dec4L_.reset();
    dec4R_.reset();
    dcL_.reset();
    dcR_.reset();
    clearFx();
    revHpL_.reset();
    revHpR_.reset();
    globalLfo_ = synth::Lfo();
    globalLfo_.setSampleRate((float)fs_);
    globalLfo_.seed(0x5EEDu);
    globalLfo_.retrigger(0);
    busRamp_.snap(1.0f);
    dlyFade_.snap(1.0f);
    switchState_ = 0;
    queueN_ = 0;
    fxSilent_ = 0;
    dlyPendingClear_ = false;
    curDlyBeats_ = -1;
    fresh_ = true;
}

// constant-time resets, safe on the audio thread
void Engine::clearFx() {
    delay_.reset();
    reverb_.reset();
    chorus_.reset();
}

int Engine::fxHold() const {
    const float d = std::min(2.5f, 60.0f * std::max(curDlyBeats_, 0.0f) / lastBpm_);
    return (int)(fs_ * std::max(1.0f, d + 0.1f));
}

void Engine::applyPatch(int idx) {
    cur_ = idx < 0 ? 0 : (idx >= kNumPatches ? kNumPatches - 1 : idx);
    P_ = &patch(cur_);
    const Patch& P = *P_;
    // voice rate: 2x (4x for the heavily driven patches); voices are silent here, so re-init them
    const int os = baseOs_ * (P.os4 ? 2 : 1);
    if (os != os_) {
        os_ = os;
        fsOS_ = (float)(fs_ * os_);
        ctx_.setRate(fsOS_);
        for (int v = 0; v < kMaxVoices; ++v) voices_[v].init(v, fsOS_);
        edge_.setSampleRate(fsOS_);
        decL_.reset(); decR_.reset(); dec4L_.reset(); dec4R_.reset();
        macroDirty_ = true;   // glide coefficient depends on the rate
    }
    using M = synth::VoiceAllocator<kLogical>::Mode;
    alloc_.setMaxVoices(kLogical);
    switch (P.mode) {
    case POLY: alloc_.setMode(M::Poly); alloc_.setUnison(1); alloc_.setMaxVoices(P.voices); break;
    case MONO: alloc_.setMode(M::Mono); alloc_.setUnison(1); break;
    case LEGATO: alloc_.setMode(M::Legato); alloc_.setUnison(1); break;
    default: alloc_.setMode(M::Legato); alloc_.setUnison(P.voices); break;
    }
    globalLfo_.setShape(lfoShape(P.lfoShape));
    globalLfo_.setSync(P.lfoBeats > 0, P.lfoBeats > 0 ? P.lfoBeats : 1.0f);
    chorus_.setRate(P.chorusHz);
    chorus_.setDepth(clampf(P.chorusMs / 2.5f, 0.0f, 1.0f));
    chorus_.setDelayMs(5.0f);
    const bool hasDly = P.dlySend > 0;
    const float beats = hasDly ? P.dlyBeats : 0.75f;
    dlyFb_ = hasDly ? P.dlyFb : 0.3f;
    delay_.setFeedback(dlyFb_);
    delay_.setPingPong(hasDly ? P.ping : true);
    if (beats != curDlyBeats_) {
        dlyBeats_ = beats;
        if (curDlyBeats_ < 0 || fxSilent_ >= fxHold()) {
            if (curDlyBeats_ >= 0) { delay_.reset(); dlyFade_.snap(1.0f); dlyPendingClear_ = false; }   // first patch: set directly
            delay_.setTime(synth::StereoDelay::syncSeconds(beats, lastBpm_));
            delay_.snapTime();
            curDlyBeats_ = beats;
        } else {
            dlyPendingClear_ = true;
            dlyFade_.rampTo(0.0f, (int)(0.02 * fs_));
        }
    }
    reverb_.setDecay(P.revSend > 0 ? P.revDecay : 2.2f);
    patchGain_ = std::pow(10.0f, P.gainDb * 0.05f) * kOutTrim;
    ctx_.invGain = 1.0f / patchGain_;
}

int Engine::freeVoice() {
    for (int v = 0; v < kMaxVoices; ++v)
        if (!voices_[v].active && voices_[v].slot < 0) return v;
    for (int v = 0; v < kMaxVoices; ++v)
        if (!voices_[v].active) { voices_[v].hardReset(); return v; }
    // all busy: take the quietest detached (fading) voice
    int best = -1;
    for (int v = 0; v < kMaxVoices; ++v)
        if (voices_[v].slot < 0 && (best < 0 || voices_[v].level() < voices_[best].level())) best = v;
    if (best < 0) best = 0;
    if (voices_[best].slot >= 0) phys_[voices_[best].slot] = -1;
    voices_[best].hardReset();
    return best;
}

void Engine::applyVoiceEvents(const synth::VoiceEvent* ev, int n, bool wasHeld) {
    const Patch& P = *P_;
    const bool poly = P.mode == POLY;
    for (int i = 0; i < n; ++i) {
        const synth::VoiceEvent& e = ev[i];
        const int slot = e.voice;
        if (slot < 0 || slot >= kLogical) continue;
        int pv = phys_[slot];
        if (pv >= 0 && !voices_[pv].active) { voices_[pv].slot = -1; phys_[slot] = pv = -1; }
        if (e.type == synth::VoiceEvent::Release) {
            if (pv >= 0) voices_[pv].release();
            continue;
        }
        if (e.type == synth::VoiceEvent::Legato && pv >= 0) {
            voices_[pv].legato(ctx_, e.note, ctx_.glideOn);
            continue;
        }
        // Start (or a Legato for a voice that is gone)
        const bool sounding = pv >= 0 && voices_[pv].active;
        const float prevPitch = sounding ? voices_[pv].curPitch() : (float)e.note;
        // steal: fade the old voice out on its own, start the new note on a fresh voice. Phase-locked patches (and
        // DETUNE 0) do the same when a note is struck again before its release is over, or the attack would start
        // wherever the old phase happens to be. Not with slow attacks: there the new note has to swell from the old level.
        // With fixed start phases it does both: the fresh voice takes over the envelopes, the two cross in 20 ms.
        const bool coherent = P.coherent(ctx_.mv.tight);
        const bool fast = P.riseBeats <= 0 && P.aa * ctx_.mv.attMul + ctx_.mv.attAdd < 12.0f;
        const int swell = sounding && !poly && !fast && P.startPhases ? pv : -1;
        if (swell >= 0 || (sounding && ((poly && voices_[pv].note != e.note) || (coherent && fast)))) {
            voices_[pv].kill(swell >= 0 ? kSwellJoinSec : 0.003f);
            voices_[pv].slot = -1;
            phys_[slot] = pv = -1;
        }
        int pan = -1;
        if (poly) {   // lowest free stereo position; a note that starts from silence alternates sides
            bool used[kPanSlots] = {}, any = false;
            for (const auto& v : voices_)
                if (v.active) { any = true; if (v.slot >= 0 && v.panSlot >= 0) used[v.panSlot] = true; }
            if (pv >= 0 && voices_[pv].active) pan = voices_[pv].panSlot;   // struck again: stays where it is
            else {
                if (!any) panFlip_ = !panFlip_;
                pan = 0;
                while (pan < kPanSlots - 1 && used[pan]) ++pan;
            }
        }
        if (pv < 0) {
            pv = freeVoice();
            phys_[slot] = pv;
            voices_[pv].slot = slot;
        }
        bool glide = false;
        float from = (float)e.note;
        if (ctx_.glideOn) {
            if (poly) {   // the k-th note of a chord comes from the k-th note of the chord before
                if (now_ - chordAt_ > (int64_t)(kChordSec * fs_)) {
                    for (int k = 0; k < chordN_; ++k) lastChord_[k] = chord_[k];
                    lastChordN_ = chordN_;
                    chordN_ = 0;
                    chordAt_ = now_;
                }
                if (lastChordN_ > 0 && !(sounding && voices_[pv].active)) {
                    glide = true;
                    from = (float)lastChord_[chordN_ < lastChordN_ ? chordN_ : lastChordN_ - 1];
                }
            } else if (sounding && (!P.glideLegato || wasHeld)) {
                glide = true;
                from = prevPitch;
            }
        }
        if (poly && !ctx_.glideOn && now_ - chordAt_ > (int64_t)(kChordSec * fs_)) { chordN_ = 0; chordAt_ = now_; }
        if (poly && chordN_ < kLogical) chord_[chordN_++] = e.note;
        voices_[pv].start(ctx_, P, e.note, e.velocity, e.unison, e.unisonCount, from, glide, pan, panFlip_);
        if (swell >= 0) voices_[pv].swellFrom(ctx_, P, voices_[swell], kSwellJoinSec);
    }
}

// low-note priority (Model D style) on top of the allocator's last-note stack: the allocator only
// ever holds the lowest key; higher keys are remembered and take over when the low one is released
void Engine::noteOn(int note, int vel) {
    if (!P_->lowPriority || P_->mode == POLY) { allocOn(note, vel); return; }
    held_[note] = true;
    heldVel_[note] = (uint8_t)vel;
    if (lowCur_ < 0 || note <= lowCur_) {
        const int old = lowCur_;
        lowCur_ = note;
        allocOn(note, vel);
        if (old >= 0 && old != note) allocOff(old);
    }
}

void Engine::noteOff(int note) {
    if (!P_->lowPriority || P_->mode == POLY) { allocOff(note); return; }
    held_[note] = false;
    if (note != lowCur_) return;
    int lo = -1;
    for (int k = 0; k < 128; ++k) if (held_[k]) { lo = k; break; }
    lowCur_ = lo;
    if (lo >= 0) allocOn(lo, heldVel_[lo]);
    allocOff(note);
}

void Engine::allocOn(int note, int vel) {
    const bool wasHeld = alloc_.heldNotes() > 0;
    const int n = alloc_.noteOn(note, (float)vel / 127.0f, evBuf_);
    applyVoiceEvents(evBuf_, n, wasHeld);
    lastNote_ = note;
    lastVelocity.store(vel, std::memory_order_relaxed);
    noteCounter.fetch_add(1, std::memory_order_relaxed);
}

void Engine::allocOff(int note) {
    const int n = alloc_.noteOff(note, evBuf_);
    applyVoiceEvents(evBuf_, n, true);
}

// ------------------------------------------------------------------ keys and WALK
// The keys are tracked at all times. With WALK off they go straight on to noteOn / noteOff. With a pattern on, the
// keys only say WHAT is played; the pattern decides when, how long, how loud and how far from the key.
void Engine::keyOn(int note, int vel) {
    Key& k = keys_[note];
    if (!k.down && !k.pedal) ++keyCount_;
    k.down = true;
    k.pedal = false;
    k.vel = (uint8_t)vel;
    k.order = ++keyOrder_;
    if (walk_ == 0) { noteOn(note, vel); return; }
    if (keyCount_ == 1 && walkN_ == 0) {   // first key
        const WalkPattern& W = walkPattern(walk_);
        if (!walkPlaying_) {               // host stopped: the pattern starts with the key
            walkBase_ = walkNext_ = (int64_t)std::ceil(walkBeat_ / W.stepBeats - 1e-6);
            walkBeat_ = (double)walkNext_ * W.stepBeats;
            walkGateOff_ = walkBeat_;
        } else {                           // played a little late: join the running step at once
            const double late = walkBeat_ - (double)(walkNext_ - 1) * W.stepBeats;
            if (late >= 0 && late < 0.4 * W.stepBeats) walkFire(walkNext_ - 1);
        }
    }
}

void Engine::keyOff(int note) {
    Key& k = keys_[note];
    if (k.down) {
        k.down = false;
        if (pedal_) k.pedal = true;
        else --keyCount_;
    }
    if (walk_ == 0) noteOff(note);
}

void Engine::keysPedal(bool down) {
    if (down) return;
    for (Key& k : keys_)
        if (k.pedal) { k.pedal = false; --keyCount_; }
}

void Engine::clearKeys() {
    for (Key& k : keys_) k = Key{};
    keyCount_ = 0;
    walkN_ = 0;
    for (auto& h : held_) h = false;
    lowCur_ = -1;
}

// pattern switched on / off / over while keys may be down: what sounds is released, a new pattern picks the keys up
void Engine::walkSet(int pattern) {
    if (pattern == walk_) return;
    for (auto& h : held_) h = false;
    lowCur_ = -1;
    walkN_ = 0;
    const int n = alloc_.allNotesOff(evBuf_);
    applyVoiceEvents(evBuf_, n, true);
    walk_ = pattern;
    alloc_.sustainPedal(walk_ == 0 && pedal_, evBuf_);   // with a pattern on, the pedal holds the keys, not the steps
    walkStep.store(-1, std::memory_order_relaxed);
    if (walk_ > 0) {
        const double sb = walkPattern(walk_).stepBeats;
        walkNext_ = (int64_t)std::ceil(walkBeat_ / sb - 1e-6);
        walkBase_ = walkPlaying_ ? 0 : walkNext_;
        return;
    }
    // switched off: the keys that are still held play on, struck in their old order (not when a new patch is about
    // to load, which ends every note anyway)
    if (switchState_ == 1 || patchIndexFromParam(params_[pPatch]) != cur_) return;
    for (uint32_t last = 0;;) {
        int k = -1;
        for (int i = 0; i < 128; ++i)
            if ((keys_[i].down || keys_[i].pedal) && keys_[i].order > last && (k < 0 || keys_[i].order < keys_[k].order)) k = i;
        if (k < 0) break;
        last = keys_[k].order;
        noteOn(k, keys_[k].vel);
        if (!keys_[k].down) noteOff(k);   // only the pedal holds it
    }
}

// once per process(): where are we in the song
void Engine::walkSync(const Transport& tr) {
    // a host that plays but does not tell the position leaves ppq where it is: then the pattern runs on its own
    const bool play = tr.valid && tr.playing && std::isfinite(tr.ppq) && std::fabs(tr.ppq) < 1e9 && tr.ppq != walkPpq_;
    walkPpq_ = tr.ppq;
    if (walk_ == 0) { walkPlaying_ = play; if (play) walkBeat_ = tr.ppq; return; }
    const double sb = walkPattern(walk_).stepBeats;
    if (play) {
        const double jump = tr.ppq - walkBeat_;
        if (!walkPlaying_ || std::fabs(jump) > 0.02) {   // start, loop or locate: carry on at the new place
            if (walkN_ > 0) walkGateOff_ = std::min(walkGateOff_ + jump, tr.ppq + sb);
            walkNext_ = (int64_t)std::ceil(tr.ppq / sb - 1e-3);
            walkBase_ = 0;
        }
        walkBeat_ = tr.ppq;
    } else if (walkPlaying_) {
        walkNext_ = (int64_t)std::ceil(walkBeat_ / sb - 1e-6);
        walkBase_ = walkNext_;
    }
    walkPlaying_ = play;
}

// release the notes of the running step, except the first `keep` ones (they were just started)
void Engine::walkRelease(int keep) {
    const int from = keep < 0 ? 0 : keep;
    int old[kLogical], n = 0;
    for (int i = from; i < walkN_; ++i) old[n++] = walkNotes_[i];
    walkN_ = from;
    for (int i = 0; i < n; ++i) {
        bool again = false;
        for (int k = 0; k < walkN_; ++k) again = again || walkNotes_[k] == old[i];
        if (!again) allocOff(old[i]);
    }
}

void Engine::walkFire(int64_t step) {
    const WalkPattern& W = walkPattern(walk_);
    int64_t i64 = (step - walkBase_) % W.len;
    const int idx = (int)(i64 < 0 ? i64 + W.len : i64);
    const WalkStep& st = W.s[idx];
    walkStep.store(idx, std::memory_order_relaxed);
    if (st.gate == 0 || keyCount_ <= 0) return;   // rest: a long step before it rings on until its gate ends
    // the keys to play: all of them on poly patches, otherwise the last (or lowest) one
    int ns[kLogical], vs[kLogical], n = 0;
    const bool poly = P_->mode == POLY;
    if (poly) {
        for (int k = 0; k < 128 && n < kLogical; ++k)
            if (keys_[k].down || keys_[k].pedal) { ns[n] = k; vs[n++] = keys_[k].vel; }
    } else {
        int best = -1;
        for (int k = 0; k < 128; ++k) {
            if (!keys_[k].down && !keys_[k].pedal) continue;
            if (best < 0 || (!P_->lowPriority && keys_[k].order > keys_[best].order)) best = k;
        }
        if (best >= 0) { ns[n] = best; vs[n++] = keys_[best].vel; }
    }
    const bool slide = walkN_ > 0;   // the step before is still down: legato
    if (slide && poly) walkRelease();
    int old[kLogical];
    const int oldN = walkN_;
    for (int i = 0; i < oldN; ++i) old[i] = walkNotes_[i];
    walkN_ = 0;
    for (int i = 0; i < n; ++i) {
        const int note = std::min(127, std::max(0, ns[i] + st.semi));
        const float v = (float)vs[i] * (st.accent ? 1.18f : 0.86f);
        const int vel = std::min(127, std::max(1, (int)(v + 0.5f)));
        allocOn(note, vel);
        walkNotes_[walkN_++] = note;
    }
    for (int i = 0; i < oldN; ++i) {
        bool again = false;
        for (int k = 0; k < walkN_; ++k) again = again || walkNotes_[k] == old[i];
        if (!again) allocOff(old[i]);
    }
    walkGateOff_ = ((double)step + (double)st.gate * 0.01) * W.stepBeats;
}

// everything that is due at the current sample
void Engine::walkRun() {
    if (walk_ == 0 || switchState_ == 1) return;
    const double sb = walkPattern(walk_).stepBeats, eps = 0.5 * lastBpm_ / (60.0 * fs_);
    if (walkN_ > 0 && (keyCount_ <= 0 || walkBeat_ + eps >= walkGateOff_)) walkRelease();
    if (keyCount_ <= 0) {
        walkStep.store(-1, std::memory_order_relaxed);
        const int64_t next = (int64_t)std::ceil((walkBeat_ - eps) / sb);
        if (next > walkNext_) walkNext_ = next;
        return;
    }
    while (walkBeat_ + eps >= (double)walkNext_ * sb) walkFire(walkNext_++);
}

// samples until the next pattern event, at most n
int Engine::walkSamples(int n) const {
    if (walk_ == 0 || switchState_ == 1 || keyCount_ <= 0) return n;
    double next = (double)walkNext_ * walkPattern(walk_).stepBeats;
    if (walkN_ > 0) next = std::min(next, walkGateOff_);
    const double d = std::ceil((next - walkBeat_) * 60.0 * fs_ / lastBpm_ - 0.5);
    return d < 1.0 ? 1 : (d < (double)n ? (int)d : n);
}

void Engine::killAll(bool hard) {
    for (auto& v : voices_) {
        if (hard) v.hardReset();
        else { v.kill(0.003f); v.slot = -1; }
    }
    for (int i = 0; i < kLogical; ++i) phys_[i] = -1;
    alloc_.reset();
    for (auto& h : held_) h = false;
    lowCur_ = -1;
    walkN_ = 0;
    if (pedal_ && walk_ == 0) alloc_.sustainPedal(true, evBuf_);
}

// events that arrive while the old patch fades out are replayed on the new one. The queue never
// loses a note-off for a queued note-on: when it is full, a note-off cancels its queued note-on
// (or another event makes room by dropping the oldest queued note-on).
void Engine::enqueue(const MidiEvent& e) {
    if (queueN_ < kQueue) { queue_[queueN_++] = e; return; }
    const int type = e.type();
    const bool on = type == 0x90 && e.data2 > 0;
    if (on) return;   // full: drop new notes (never stuck)
    const bool off = type == 0x80 || type == 0x90;
    int victim = -1;
    for (int i = queueN_ - 1; i >= 0 && off; --i)
        if (queue_[i].type() == 0x90 && queue_[i].data2 > 0 && queue_[i].data1 == e.data1) { victim = i; break; }
    if (victim >= 0) {
        for (int i = victim; i + 1 < queueN_; ++i) queue_[i] = queue_[i + 1];
        --queueN_;
        return;   // the note never sounds: drop its note-off too
    }
    if (off) return;   // its note-on was before the fade: the switch kills it anyway
    for (int i = 0; i < queueN_; ++i)
        if (queue_[i].type() == 0x90 && queue_[i].data2 > 0) { victim = i; break; }
    if (victim < 0) return;
    for (int i = victim; i + 1 < queueN_; ++i) queue_[i] = queue_[i + 1];
    queue_[queueN_ - 1] = e;
}

void Engine::handleEvent(const MidiEvent& e) {
    const int type = e.type();
    const bool queueable = type == 0x90 || type == 0x80 || (type == 0xB0 && (e.data1 == 64 || e.data1 == 120 || e.data1 == 123));
    if (switchState_ == 1 && queueable) {
        enqueue(e);
        return;
    }
    switch (type) {
    case 0x90:
        if (e.data2 > 0) keyOn(e.data1 & 127, e.data2);
        else keyOff(e.data1 & 127);
        break;
    case 0x80: keyOff(e.data1 & 127); break;
    case 0xB0:
        switch (e.data1) {
        case 1: mwRaw_ = (float)e.data2 / 127.0f; break;
        case 64: {
            const bool down = e.data2 >= 64;
            if (down != pedal_) {
                pedal_ = down;
                keysPedal(down);
                if (walk_ == 0 || !down) {   // WALK: the pedal holds the keys, not the steps
                    const int n = alloc_.sustainPedal(down, evBuf_);
                    applyVoiceEvents(evBuf_, n, true);
                }
            }
            break;
        }
        case 120:   // all sound off: voices and the effect tails
            killAll(false);
            clearKeys();
            if (fxSilent_ >= fxHold()) { clearFx(); break; }   // asleep: nothing to fade, and no fade left over for the next note
            fxKillPending_ = true;
            fxKillHold_ = (int)(0.04 * fs_);
            fxKillFade_.rampTo(0.0f, (int)(0.005 * fs_));
            break;
        case 11: exprRaw_ = (float)e.data2 / 127.0f; break;
        case 74: cc74Raw_ = clampf(((float)e.data2 - 64.0f) / 63.0f, -1.0f, 1.0f); break;
        case 121:
            mwRaw_ = pressRaw_ = bendRaw_ = 0;
            exprRaw_ = 1;
            if (pedal_) { pedal_ = false; keysPedal(false); const int n = alloc_.sustainPedal(false, evBuf_); applyVoiceEvents(evBuf_, n, true); }
            break;
        case 123: { clearKeys(); const int n = alloc_.allNotesOff(evBuf_); applyVoiceEvents(evBuf_, n, true); break; }
        default: break;
        }
        break;
    case 0xD0: pressRaw_ = (float)e.data1 / 127.0f; break;
    case 0xE0: bendRaw_ = e.bend(); break;
    default: break;
    }
}

void Engine::updateMacros(int n) {
    bool changed = macroDirty_;
    for (int i = 0; i < 10; ++i) {
        macroSm_[i].setTarget(params_[i]);
        const float v = macroSm_[i].settled(1e-6f) ? (macroSm_[i].snap(), macroSm_[i].cur) : macroSm_[i].next(n);
        if (v != m_[i]) { m_[i] = v; changed = true; }
    }
    mwSm_.setTarget(mwRaw_ > 0.5f * pressRaw_ ? mwRaw_ : 0.5f * pressRaw_);
    const float mwPrev = mwSm_.cur;
    const float mw = mwSm_.settled(1e-6f) ? (mwSm_.snap(), mwSm_.cur) : mwSm_.next(n);
    const Patch& P = *P_;
    if ((P.mwDest == MW_PREDRIVE || P.mwDest == MW_GROWL) && mw != mwPrev) changed = true;
    if (changed) {
        computeMacros(P, m_, full_, ctx_.mv);
        if (P.mwDest == MW_PREDRIVE && mw > 0) {
            MacroValues& mv = ctx_.mv;
            mv.preDb = clampf(mv.preDb + P.mwAmt * mw, -6.0f, 30.0f);
            mv.gPre = std::pow(10.0f, mv.preDb * 0.05f);
            mv.preNorm = driveNorm(mv.gPre);
        }
        if (P.mwDest == MW_GROWL && mw > 0) {   // wheel = post-ladder growl
            MacroValues& mv = ctx_.mv;
            mv.postDb += P.mwAmt * mw;
            mv.gPost = std::pow(10.0f, mv.postDb * 0.05f);
            mv.postNorm = driveNorm(mv.gPost, 0.3f);
            mv.agc = std::max(mv.agc, mw);
        }
        ctx_.glideOn = ctx_.mv.glideMs > 0.0f;
        if (ctx_.glideOn) {
            const float tau = ctx_.mv.glideMs * 0.001f / 4.6f;
            ctx_.glideCoef = 1.0f - std::exp(-(float)kCtl / (tau * fsOS_));
        }
        macroDirty_ = false;
    }
    ctx_.mw = mw;
    const float b = bendRaw_ >= 0 ? bendRaw_ * P.bendUp : bendRaw_ * P.bendDown;
    bendSm_.setTarget(b);
    ctx_.bendSt = bendSm_.settled(1e-6f) ? (bendSm_.snap(), bendSm_.cur) : bendSm_.next(n);
    // CC74 (brightness, 64 = neutral) and CC11 (expression): version 1.0 ignored them, so do sessions saved with it
    cc74Sm_.setTarget(full_ ? 2.0f * cc74Raw_ : 0.0f);
    ctx_.cc74Oct = cc74Sm_.settled(1e-6f) ? (cc74Sm_.snap(), cc74Sm_.cur) : cc74Sm_.next(n);
    exprSm_.setTarget(full_ ? exprRaw_ * exprRaw_ : 1.0f);
    subSm_.setTarget(params_[pSub]);
    const float sub = subSm_.settled(1e-6f) ? (subSm_.snap(), subSm_.cur) : subSm_.next(n);
    ctx_.subGain = sub * kSubAmp * ctx_.invGain;
    ctx_.subNorm = patchGain_ / kSubAmp;
}

int Engine::activeVoiceCount() const {
    int c = 0;
    for (const auto& v : voices_) c += v.active;
    return c;
}

// click-free patch switching: fade the voice bus out, swap, fade back in. Called before the events of a block are
// handled and before every chunk: a note that arrives together with a patch change belongs to the new patch.
void Engine::switchPatch() {
    full_ = params_[pResponse] >= 0.5f;
    if (full_ != wasFull_) { wasFull_ = full_; macroDirty_ = true; }
    const int want = patchIndexFromParam(params_[pPatch]);
    const int fadeLen = (int)(kFadeSec * fsOS_);
    if (switchState_ == 0 && want != cur_) {
        if (activeVoiceCount() == 0) {
            killAll(true);
            applyPatch(want);
            macroDirty_ = true;
        } else {
            switchState_ = 1;
            busRamp_.rampTo(0.0f, fadeLen);
        }
    }
    if (switchState_ == 1 && busRamp_.done()) {
        killAll(true);
        applyPatch(want);
        for (int i = 0; i < 10; ++i) macroSm_[i].snap(params_[i]);
        macroDirty_ = true;
        switchState_ = 2;
        busRamp_.rampTo(1.0f, fadeLen);
        updateMacros(0);
        const int qn = queueN_;
        queueN_ = 0;
        for (int i = 0; i < qn; ++i) handleEvent(queue_[i]);
    }
    if (switchState_ == 2 && busRamp_.done()) switchState_ = 0;
}

void Engine::renderChunk(float* L, float* R, int n) {
    switchPatch();
    ctx_.prev = ctx_.mv;
    updateMacros(n);
    ctx_.ramp = ctx_.prev.gPre != ctx_.mv.gPre || ctx_.prev.gPost != ctx_.mv.gPost;   // DRIVE moves: per sample
    ctx_.invN = 1.0f / (float)(n * os_);
    ctx_.lfoGlobal = globalLfo_.tick(n);

    const Patch& P = *P_;
    {   // polyNorm: 1 / (number of sounding notes), ramped in 1.5 ms (zaps have a 3 ms attack)
        float g = 1.0f;
        if (P.polyNorm) {
            int cnt = 0;
            for (const auto& v : voices_)
                if (v.active && v.level() > (v.isReleasing() ? 0.1f : 0.03f)) ++cnt;
            g = cnt > 1 ? 1.0f / (float)cnt : 1.0f;
        }
        if (g != polyG_.target) polyG_.rampTo(g, (int)(0.0015 * fs_));
    }
    const int nOS = n * os_;
    std::memset(busL_, 0, sizeof(float) * (size_t)nOS);
    std::memset(busR_, 0, sizeof(float) * (size_t)nOS);
    // SUB sits on the lowest note that is held (one voice of a unison stack)
    int subVoice = -1;
    if (ctx_.subGain > 0)
        for (int vi = 0; vi < kMaxVoices; ++vi) {
            const Voice& v = voices_[vi];
            if (v.active && v.slot >= 0 && !v.isReleasing() && (subVoice < 0 || v.note < voices_[subVoice].note)) subVoice = vi;
        }
    int nActive = 0;
    for (int vi = 0; vi < kMaxVoices; ++vi) {
        Voice& v = voices_[vi];
        if (!v.active) continue;
        const int sub = vi == subVoice ? 1
                        : v.isReleasing() ? v.subRole()
                        : subVoice >= 0 && v.unisonCount() > 1 && v.note == voices_[subVoice].note ? 2 : 0;
        v.render(ctx_, P, sub, busL_, busR_, nOS);
        if (!v.active) {
            if (v.slot >= 0) { alloc_.voiceFinished(v.slot); phys_[v.slot] = -1; v.slot = -1; }
        } else {
            ++nActive;
            if (v.slot >= 0) alloc_.setVoiceLevel(v.slot, v.level());
        }
    }
    voicesActive.store(nActive, std::memory_order_relaxed);
    // The patch gain sits in front of the effects, so the tail of the old patch keeps its level when a new one loads
    // (the bus is silent at that moment, the gain may step).
    for (int i = 0; i < nOS; ++i) { busL_[i] *= patchGain_; busR_[i] *= patchGain_; }
    {
        edgeSm_.setTarget(params_[pEdge]);
        const float e0 = edgeSm_.cur;
        const float e1 = edgeSm_.settled(1e-5f) ? (edgeSm_.snap(), edgeSm_.cur) : edgeSm_.next(n);
        if (e0 > 0 || e1 > 0) edge_.process(busL_, busR_, nOS, e0, e1);
        else if (edgeOn_) edge_.reset();
        edgeOn_ = e0 > 0 || e1 > 0;
    }
    if (!busRamp_.done() || busRamp_.cur != 1.0f)
        for (int i = 0; i < nOS; ++i) { const float g = busRamp_.next(); busL_[i] *= g; busR_[i] *= g; }

    // ---- back to the host rate
    if (os_ == 4) {
        for (int i = 0; i < n; ++i) { L[i] = dec4L_.downsample(busL_ + 4 * i); R[i] = dec4R_.downsample(busR_ + 4 * i); }
    } else if (os_ == 2) {
        for (int i = 0; i < n; ++i) { L[i] = decL_.downsample(busL_ + 2 * i); R[i] = decR_.downsample(busR_ + 2 * i); }
    } else {
        std::memcpy(L, busL_, sizeof(float) * (size_t)n);
        std::memcpy(R, busR_, sizeof(float) * (size_t)n);
    }

    // ---- global FX
    const MacroValues& mv = ctx_.mv;
    chorusMix_.setTarget(P.chorus * mv.chorusMul);
    dlyGain_.setTarget(mv.dlySend + mv.dlyFallback);
    revGain_.setTarget(mv.revSend + mv.revFallback);
    volSm_.setTarget(mv.volGain);
    if (dlyPendingClear_ && dlyFade_.done()) {
        delay_.reset();
        delay_.setTime(synth::StereoDelay::syncSeconds(dlyBeats_, lastBpm_));
        delay_.snapTime();
        curDlyBeats_ = dlyBeats_;
        dlyPendingClear_ = false;
        dlyFade_.rampTo(1.0f, (int)(0.02 * fs_));
    } else if (!dlyPendingClear_) {
        delay_.setTime(synth::StereoDelay::syncSeconds(curDlyBeats_, lastBpm_));
    }
    delay_.setFeedback(dlyFb_);
    if (fxKillPending_ && fxKillFade_.done() && (fxKillHold_ -= n) <= 0) {   // CC120: returns muted -> clear
        clearFx();
        fxKillPending_ = false;
        fxKillFade_.rampTo(1.0f, (int)(0.005 * fs_));
    }
    const bool useChorus = P.chorus > 0 || chorusMix_.cur > 1e-4f;
    float peak = outPeak.load(std::memory_order_relaxed);
    bool limited = false;
    int w = scopeWrite.load(std::memory_order_relaxed);
    const int hold = fxHold();
    // the depth belongs to the patch: it glides over when another one loads while an echo is still ducked
    const float duckTgt = P.duck > 0 ? 1.0f - synth::dbToGain(-P.duck) : 0.0f;
    if (fxSilent_ >= hold) duckDepth_ = duckTgt;
    panW_.setTarget(P.mode == POLY ? 1.0f : 0.0f);
    for (int i = 0; i < n; ++i) {
        const float pg = polyG_.next();
        float l = dcL_.process(L[i] * pg), r = dcR_.process(R[i] * pg);
        const float inMag = std::fabs(l) + std::fabs(r);
        const float panned = panW_.next() * 0.5f * (l - r);
        if (useChorus) {
            chorus_.setMix(chorusMix_.next());
            const float mid = 0.5f * (l + r), side = 0.5f * (l - r);
            float cl, cr;
            chorus_.process(mid, cl, cr);
            l = cl + side;
            r = cr - side;
        }
        float dg = dlyGain_.next(), rg = revGain_.next();
        float wetMag = 0;
        if (fxSilent_ < hold) {
            float dl = l * dg, dr = r * dg;
            delay_.process(dl, dr);
            const float kf = fxKillFade_.next();
            const float df = dlyFade_.next() * kf;
            dl *= df; dr *= df;
            float rl = revHpL_.hp(l) * rg, rr = revHpR_.hp(r) * rg;
            reverb_.process(rl, rr);
            rl *= kf; rr *= kf;
            if (P.duck > 0 || duckDepth_ > 1e-4f) {   // the returns step back while the dry sound plays
                duckEnv_ += (inMag - duckEnv_) * (inMag > duckEnv_ ? duckAtk_ : duckRel_);
                duckAmt_ += ((duckEnv_ < 0.2f ? duckEnv_ * 5.0f : 1.0f) - duckAmt_) * duckAtk_;
                duckDepth_ += (duckTgt - duckDepth_) * duckRel_;
                const float g = 1.0f - duckAmt_ * duckDepth_;
                dl *= g; dr *= g; rl *= g; rr *= g;
            }
            wetMag = std::fabs(dl) + std::fabs(dr) + std::fabs(rl) + std::fabs(rr);
            l += dl + rl;
            r += dr + rr;
        }
        {   // mono maker: chorus, voice panning and the effect returns leave the low end mono (safe in a metal mix)
            const float mid = 0.5f * (l + r), side = 0.5f * (l - r) - panned;
            float lp, bp, hp;
            sideHp_[0].processAll(side, lp, bp, hp);
            sideHp_[1].processAll(hp, lp, bp, hp);
            hp += panHp_.hp(panned);
            l = mid + hp;
            r = mid - hp;
        }
        if (inMag < 3e-5f && wetMag < 3e-5f) ++fxSilent_;
        else fxSilent_ = 0;
        if (fxSilent_ > hold) fxSilent_ = hold;
        const float g = volSm_.next() * exprSm_.next();
        l *= g; r *= g;
        limited = limited || std::fabs(l) > 0.891f || std::fabs(r) > 0.891f;
        // safety soft clip, knee at -1 dBFS
        auto safety = [](float x) {
            const float knee = 0.891f, room = 0.099f;
            const float ax = std::fabs(x);
            if (ax <= knee) return x;
            const float y = knee + room * synth::fastTanh((ax - knee) / room);
            return x < 0 ? -y : y;
        };
        l = safety(l);
        r = safety(r);
        if (!std::isfinite(l) || !std::isfinite(r)) { l = r = 0; chorus_.reset(); delay_.reset(); reverb_.reset(); }
        L[i] = l;
        R[i] = r;
        const float mono = 0.5f * (l + r);
        scope[w].store(mono, std::memory_order_relaxed);
        w = (w + 1) & (kScopeSize - 1);
        const float am = std::fabs(mono);
        peak = am > peak ? am : peak * 0.99995f;
    }
    scopeWrite.store(w, std::memory_order_release);
    outPeak.store(peak, std::memory_order_relaxed);
    if (limited) limitCounter.fetch_add(1, std::memory_order_relaxed);
}

void Engine::publish() {
    // lowest sounding pitch for the scope's timebase
    float lo = 1000.0f;
    for (const auto& v : voices_)
        if (v.active && !v.isReleasing() && v.curPitch() < lo) lo = v.curPitch();
    if (lo < 999.0f) scopeHz.store(synth::midiToHz(lo), std::memory_order_relaxed);
    const Voice* newest = nullptr;
    for (int s = 0; s < kLogical; ++s) {
        const Voice* v = phys_[s] >= 0 && voices_[phys_[s]].active ? &voices_[phys_[s]] : nullptr;
        voiceHz[s].store(v ? synth::midiToHz(v->curPitch()) : 0.0f, std::memory_order_relaxed);
        voiceLevel[s].store(v ? v->level() : 0.0f, std::memory_order_relaxed);
        if (v && (!newest || (v->note == lastNote_ && newest->note != lastNote_))) newest = v;
    }
    cutoffNow.store(newest ? newest->cutoffNow() : 0.0f, std::memory_order_relaxed);
    if (newest) feedbackNow.store(newest->feedbackNow(), std::memory_order_relaxed);
}

void Engine::process(float* outL, float* outR, int n, const MidiEvent* ev, int numEv, const Transport& tr,
                     const float* params) {
    for (int i = 0; i < kNumParams; ++i) params_[i] = params[i];
    if (tr.valid && tr.bpm > 1.0) lastBpm_ = (float)std::min(tr.bpm, 1000.0);
    ctx_.bpm = lastBpm_;   // notes that start in this block already use it
    if (fresh_) {
        fresh_ = false;
        applyPatch(patchIndexFromParam(params_[pPatch]));
        for (int i = 0; i < 10; ++i) { macroSm_[i].snap(params_[i]); m_[i] = params_[i]; }
        full_ = wasFull_ = params_[pResponse] >= 0.5f;
        computeMacros(*P_, m_, full_, ctx_.mv);
        macroDirty_ = true;
        const MacroValues& mv = ctx_.mv;
        chorusMix_.snap(P_->chorus * mv.chorusMul);
        subSm_.snap(params_[pSub]);
        edgeSm_.snap(params_[pEdge]);
        panW_.snap(P_->mode == POLY ? 1.0f : 0.0f);
        duckDepth_ = P_->duck > 0 ? 1.0f - synth::dbToGain(-P_->duck) : 0.0f;
        dlyGain_.snap(mv.dlySend + mv.dlyFallback);
        revGain_.snap(mv.revSend + mv.revFallback);
        volSm_.snap(mv.volGain);
    }
    walkSync(tr);
    walkSet(walkFromParam(params_[pWalk]));   // before the events: a key in this block belongs to the new pattern
    globalLfo_.beginBlock(lastBpm_, tr.valid ? tr.ppq : 0.0, tr.valid && tr.playing);
    if (n > 0) switchPatch();
    int pos = 0, e = 0;
    while (pos < n) {
        while (e < numEv && ev[e].offset <= pos) handleEvent(ev[e++]);
        int end = n;
        if (e < numEv && ev[e].offset < end) end = ev[e].offset;
        if (end - pos > kChunk) end = pos + kChunk;
        if (end <= pos) end = pos + 1;
        walkRun();
        end = pos + walkSamples(end - pos);
        renderChunk(outL + pos, outR + pos, end - pos);
        now_ += end - pos;
        walkBeat_ += (double)(end - pos) * lastBpm_ / (60.0 * fs_);
        pos = end;
    }
    while (e < numEv) handleEvent(ev[e++]);
    publish();
}

} // namespace bigfoot
